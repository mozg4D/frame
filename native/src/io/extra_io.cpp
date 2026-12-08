#include "io/extra_io.hpp"

#include "core/utf8_path.hpp"
#include "geometry/spline_edit.hpp"
#include "io/gltf_io.hpp"
#include "io/gzip_codec.hpp"
#include "io/hash_codec.hpp"
#ifndef __EMSCRIPTEN__
#include "io/player_overlay.hpp"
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
#include <fstream>
#include <iomanip>
#include <limits>
#include <new>
#include <stdexcept>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

#if defined(_WIN32) && !defined(__EMSCRIPTEN__)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace frame::io {

namespace {

bool readFileBytes(const std::filesystem::path& path, std::vector<u8>& out, std::string* outError) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f.is_open()) {
        if (outError) *outError = "Cannot open file: " + pathToUtf8(path);
        return false;
    }
    const auto sz = f.tellg();
    if (sz < 0 || static_cast<u64>(sz) > out.max_size()) {
        if (outError) *outError = "Invalid file size: " + pathToUtf8(path);
        return false;
    }
    out.resize(static_cast<size_t>(sz));
    f.seekg(0, std::ios::beg);
    if (sz > 0) f.read(reinterpret_cast<char*>(out.data()), sz);
    if (!f.good()) {
        out.clear();
        if (outError) *outError = "Truncated file: " + pathToUtf8(path);
        return false;
    }
    return true;
}

bool finitePosition(Vec3d p) {
    constexpr f64 limit = static_cast<f64>(std::numeric_limits<f32>::max());
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) &&
           std::abs(p.x) <= limit && std::abs(p.y) <= limit && std::abs(p.z) <= limit;
}

bool readNonnegativeCount(std::istream& in, size_t& value, size_t maximum) {
    std::string token;
    if (!(in >> token) || token.empty() || token[0] == '-') return false;
    u64 parsed = 0;
    const auto r = std::from_chars(token.data(), token.data() + token.size(), parsed);
    if (r.ec != std::errc{} || r.ptr != token.data() + token.size() || parsed > maximum) return false;
    value = static_cast<size_t>(parsed);
    return true;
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
u64 readU64LE(const u8* p) { return static_cast<u64>(readU32LE(p)) | (static_cast<u64>(readU32LE(p+4)) << 32); }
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
void collectExportableGeometry(const SceneStore& scene,
                               std::span<const CanonicalMesh> meshes,
                               f64 sceneToMmScale,
                               std::vector<Position>& outPos,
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
            using Scalar = decltype(Position{}.x);
            outPos.push_back({static_cast<Scalar>(wp.x), static_cast<Scalar>(wp.y), static_cast<Scalar>(wp.z)});
        }
        for (size_t t = 0; t + 2 < cm.indices.size(); t += 3) {
            outIdx.push_back(base + cm.indices[t + 0]);
            outIdx.push_back(base + cm.indices[t + (flip ? 2 : 1)]);
            outIdx.push_back(base + cm.indices[t + (flip ? 1 : 2)]);
        }
    }
}

// =============================================================================
// Base64 encoding for self-contained glTF and HTML resources.
// =============================================================================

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

bool finiteXmlNumber(std::string_view tag, std::string_view attr, f64& value) {
    std::string text;
    if (!extractXmlAttr(tag,attr,text)) return false;
    char* end=nullptr;
    value=std::strtod(text.c_str(),&end);
    if (end==text.c_str() || !std::isfinite(value)) return false;
    while (*end && std::isspace(static_cast<unsigned char>(*end))) ++end;
    return *end=='\0';
}

bool validXmlEnvelope(std::string_view xml, std::string_view root) {
    std::vector<std::string_view> stack;
    bool found=false,closed=false;
    size_t pos=xml.starts_with("\xef\xbb\xbf")?3:0;
    while (pos<xml.size()) {
        const size_t lt=xml.find('<',pos);
        if (lt==std::string_view::npos) {
            if (stack.empty()) for (char c:xml.substr(pos)) if (!std::isspace(static_cast<unsigned char>(c))) return false;
            break;
        }
        if (stack.empty()) for (char c:xml.substr(pos,lt-pos)) if (!std::isspace(static_cast<unsigned char>(c))) return false;
        if (xml.substr(lt).starts_with("<!--")) { const size_t end=xml.find("-->",lt+4); if(end==std::string_view::npos)return false;pos=end+3;continue; }
        if (xml.substr(lt).starts_with("<![CDATA[")) { const size_t end=xml.find("]]>",lt+9);if(end==std::string_view::npos || stack.empty())return false;pos=end+3;continue; }
        size_t gt=lt+1; char quote=0; int subset=0;
        for (;gt<xml.size();++gt) {
            const char c=xml[gt];
            if(quote) {if(c==quote)quote=0;continue;}
            if(c=='\'' || c=='"')quote=c;
            else if(c=='[')++subset;
            else if(c==']' && subset)--subset;
            else if(c=='>' && !subset)break;
        }
        if(gt==xml.size())return false;
        std::string_view tag=xml.substr(lt+1,gt-lt-1);pos=gt+1;
        if(tag.starts_with("?") || tag.starts_with("!DOCTYPE"))continue;
        const bool ending=tag.starts_with("/");
        size_t a=ending?1:0,b=a;
        while(b<tag.size() && !std::isspace(static_cast<unsigned char>(tag[b])) && tag[b]!='/')++b;
        const auto name=tag.substr(a,b-a);
        if(name.empty())return false;
        if(ending) {
            if(stack.empty() || stack.back()!=name)return false;
            stack.pop_back(); if(stack.empty())closed=true;
        } else {
            if(stack.empty()) {
                const auto colon=name.rfind(':');
                if(found || closed || (colon==std::string_view::npos?name:name.substr(colon+1))!=root)return false;
                found=true;
            }
            if(!tag.ends_with("/")) {if(stack.size()>=512)return false;stack.push_back(name);}
            else if(stack.empty())closed=true;
        }
    }
    return found && closed && stack.empty();
}

} // namespace

// =============================================================================
// 1. PLY (ASCII & Binary Little-Endian Import + Export)
// =============================================================================

static bool importPlyBytesImpl(std::span<const u8> bytes, const std::string& name, SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes, JobSystem& jobs, MeshImportResult& outResult,
                    bool merge, f64 mmToSceneScale, std::string* outError, size_t meshBase) {
    outResult = MeshImportResult{};
    auto fail = [&](const char* why) { if (outError) *outError = why; return false; };
    if (!std::isfinite(mmToSceneScale) || mmToSceneScale <= 0.0) return fail("Invalid PLY unit scale");
    const std::string_view sv(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    const size_t endHdrPos = sv.find("end_header");
    // Header metadata is bounded independently of model geometry.
    if (!sv.starts_with("ply\n") && !sv.starts_with("ply\r\n")) return fail("Not a PLY file");
    if (endHdrPos == std::string_view::npos || endHdrPos > 1024 * 1024) return fail("Missing or oversized PLY header");
    const size_t nl = sv.find('\n', endHdrPos);
    if (nl == std::string_view::npos) return fail("Truncated PLY header");
    const size_t bodyStart = nl + 1, bodySize = bytes.size() - bodyStart;
    bool binary = false, bigEndian = false, haveFormat = false;
    auto typeBytes = [](std::string_view t) -> size_t {
        if (t == "char" || t == "uchar" || t == "int8" || t == "uint8") return 1;
        if (t == "short" || t == "ushort" || t == "int16" || t == "uint16") return 2;
        if (t == "int" || t == "uint" || t == "int32" || t == "uint32" || t == "float" || t == "float32") return 4;
        if (t == "double" || t == "float64") return 8;
        return 0;
    };
    auto integerType = [&](std::string_view t) { return typeBytes(t) && t != "float" && t != "float32" && t != "double" && t != "float64"; };
    struct Prop { std::string type, name, countType; bool list = false; };
    struct Element { std::string name; size_t count = 0; std::vector<Prop> props; };
    std::vector<Element> elements;
    size_t vertCount = 0;
    bool haveVertices = false, haveFaces = false;
    std::istringstream hdr(std::string(sv.substr(0, endHdrPos)));
    std::string line;
    while (std::getline(hdr, line)) {
        std::istringstream ls(line);
        std::string word;
        ls >> word;
        if (word == "format") {
            std::string fmt, version;
            if (haveFormat || !(ls >> fmt >> version) || version != "1.0") return fail("Invalid PLY format");
            haveFormat = true;
            if (fmt == "binary_little_endian") binary = true;
            else if (fmt == "binary_big_endian") binary = bigEndian = true;
            else if (fmt != "ascii") return fail("Unsupported PLY format");
        } else if (word == "element") {
            Element el;
            if (!(ls >> el.name) || !readNonnegativeCount(ls, el.count, std::min<size_t>(bodySize, kInvalidU32))) return fail("PLY element count exceeds available data");
            if (el.name == "vertex") {
                if (haveVertices) return fail("Duplicate PLY vertex element");
                haveVertices = true; vertCount = el.count;
            } else if (el.name == "face") {
                if (haveFaces) return fail("Duplicate PLY face element");
                haveFaces = true;
            }
            elements.push_back(std::move(el));
        } else if (word == "property") {
            if (elements.empty()) return fail("PLY property without element");
            Prop p;
            if (!(ls >> p.type)) return fail("Truncated PLY property");
            if (p.type == "list") {
                p.list = true;
                if (!(ls >> p.countType >> p.type >> p.name) || !integerType(p.countType)) return fail("Invalid PLY list property");
            } else if (!(ls >> p.name)) return fail("Truncated PLY property");
            if (!typeBytes(p.type)) return fail("Unsupported PLY scalar type");
            elements.back().props.push_back(std::move(p));
        }
    }
    if (!haveFormat || !haveVertices || !vertCount) return fail("PLY has no vertices or format");
    size_t minimumBody = 0;
    for (const auto& el : elements) {
        size_t rowSize = 0;
        bool x = false, y = false, z = false;
        for (const auto& p : el.props) {
            rowSize += binary ? typeBytes(p.list ? p.countType : p.type) : 1;
            if (!p.list) { x |= p.name == "x"; y |= p.name == "y"; z |= p.name == "z"; }
        }
        if (el.name == "vertex" && (!x || !y || !z)) return fail("PLY vertex coordinates are missing");
        if (el.count && (!rowSize || el.count > (bodySize - minimumBody) / rowSize)) return fail("PLY element count exceeds available data");
        minimumBody += el.count * rowSize;
    }
    CanonicalMesh cm{};
    cm.positions.resize(vertCount);
    std::istringstream body(binary ? std::string{} : std::string(sv.substr(bodyStart)));
    size_t at = bodyStart;
    auto scalar = [&](std::string_view t, f64& v) -> bool {
        if (!binary) return static_cast<bool>(body >> v) && std::isfinite(v);
        const size_t n = typeBytes(t);
        if (n > bytes.size() - at) return false;
        const u8* p = bytes.data() + at; at += n;
        if (t == "float" || t == "float32") { if (bigEndian) v = readF32BE(p); else { f32 f; std::memcpy(&f,p,4); v=f; } }
        else if (t == "double" || t == "float64") { if (bigEndian) v = readF64BE(p); else std::memcpy(&v,p,8); }
        else if (t == "uchar" || t == "uint8") v = *p;
        else if (t == "char" || t == "int8") v = static_cast<i8>(*p);
        else if (t == "ushort" || t == "uint16") v = bigEndian ? readU16BE(p) : readU16LE(p);
        else if (t == "short" || t == "int16") v = static_cast<i16>(bigEndian ? readU16BE(p) : readU16LE(p));
        else if (t == "uint" || t == "uint32") v = bigEndian ? readU32BE(p) : readU32LE(p);
        else v = static_cast<i32>(bigEndian ? readU32BE(p) : readU32LE(p));
        return std::isfinite(v);
    };
    for (const auto& el : elements) for (size_t row = 0; row < el.count; ++row) {
        Vec3d pos{};
        for (const auto& p : el.props) {
            f64 value = 0;
            if (!p.list) {
                if (!scalar(p.type, value)) return fail("Invalid or truncated PLY scalar");
                if (el.name == "vertex") {
                    if (p.name == "x") pos.x = value;
                    else if (p.name == "y") pos.y = value;
                    else if (p.name == "z") pos.z = value;
                }
                continue;
            }
            if (!scalar(p.countType, value) || value < 0 || value != std::floor(value) || value > kInvalidU32) return fail("Invalid PLY list count");
            const size_t n = static_cast<size_t>(value);
            const size_t remaining = binary ? bytes.size() - at : static_cast<size_t>(body.rdbuf()->in_avail());
            const size_t itemSize = binary ? typeBytes(p.type) : 1;
            if (n > remaining / itemSize) return fail("PLY list exceeds available data");
            const bool face = el.name == "face" && (p.name == "vertex_indices" || p.name == "vertex_index");
            std::vector<u32> poly;
            if (face) poly.reserve(n);
            for (size_t k = 0; k < n; ++k) {
                if (!scalar(p.type, value)) return fail("Truncated PLY list");
                if (face) {
                    if (value < 0 || value >= vertCount || value != std::floor(value)) return fail("PLY face index out of range");
                    poly.push_back(static_cast<u32>(value));
                }
            }
            if (face) {
                if (n < 3 || n - 2 > (kInvalidU32 - cm.indices.size()) / 3) return fail("Invalid PLY polygon size");
                for (size_t k = 1; k + 1 < n; ++k) cm.indices.insert(cm.indices.end(), {poly[0],poly[k],poly[k+1]});
            }
        }
        if (el.name == "vertex") {
            pos = pos * mmToSceneScale;
            if (!finitePosition(pos)) return fail("PLY coordinate outside finite Float32 range");
            cm.positions[row] = {static_cast<f32>(pos.x),static_cast<f32>(pos.y),static_cast<f32>(pos.z)};
        }
    }
    if (cm.indices.size() < 3) return fail("PLY produced zero triangles");
    finalizeImportedMesh(std::move(cm), name.empty() ? "PLY_Mesh" : name, scene, meshes, jobs, outResult, merge, meshBase);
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
        body << std::setprecision(std::numeric_limits<f32>::max_digits10);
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

static bool importVtkBytesImpl(std::span<const u8> bytes, const std::string& name, SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes, JobSystem& jobs, MeshImportResult& outResult,
                    bool merge, f64 mmToSceneScale, std::string* outError, size_t meshBase) {
    outResult = MeshImportResult{};
    auto fail = [&](const char* why) { if (outError) *outError = why; return false; };
    if (!std::isfinite(mmToSceneScale) || mmToSceneScale <= 0.0) return fail("Invalid VTK unit scale");
    size_t off = 0;
    auto lineAt = [&](std::string& line) {
        if (off >= bytes.size()) return false;
        size_t end = off;
        while (end < bytes.size() && bytes[end] != '\n') ++end;
        if (end - off > 1024 * 1024) return false;
        line.assign(reinterpret_cast<const char*>(bytes.data() + off),end-off);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        off = end < bytes.size() ? end+1 : end;
        return true;
    };
    std::string magic,title,format,dataset;
    if (!lineAt(magic) || !magic.starts_with("# vtk DataFile Version ") || !lineAt(title) || !lineAt(format) || !lineAt(dataset)) return fail("Invalid VTK header");
    while (dataset.find_first_not_of(" \t\r") == std::string::npos) if (!lineAt(dataset)) return fail("Missing VTK dataset");
    const bool binary = format == "BINARY";
    if ((!binary && format != "ASCII") || dataset != "DATASET POLYDATA") return fail("Unsupported VTK format or dataset");
    CanonicalMesh cm{};
    auto integerWidth = [](std::string_view type) -> size_t {
        if (type=="vtktypeint64" || type=="long" || type=="unsigned_long" || type=="int64" || type=="uint64") return 8;
        if (type=="int" || type=="unsigned_int" || type=="int32" || type=="uint32" || type=="vtktypeint32") return 4;
        if (type=="short" || type=="unsigned_short" || type=="int16" || type=="uint16") return 2;
        if (type=="char" || type=="unsigned_char" || type=="int8" || type=="uint8") return 1;
        return 0;
    };
    auto readBeInt = [&](std::string_view type, u64& value) {
        const size_t width=integerWidth(type);
        if (!width || width > bytes.size()-off) return false;
        const u8* p=bytes.data()+off; off+=width;
        value=width==8?readU64BE(p):width==4?readU32BE(p):width==2?readU16BE(p):p[0];
        return true;
    };
    auto point = [&](f64 x,f64 y,f64 z) {
        const Vec3d p=Vec3d{x,y,z}*mmToSceneScale;
        if (!finitePosition(p)) return false;
        cm.positions.push_back({static_cast<f32>(p.x),static_cast<f32>(p.y),static_cast<f32>(p.z)});
        return true;
    };
    auto polygon = [&](std::span<const u32> ids, bool strip, bool emit) {
        for (u32 id:ids) if (id>=cm.positions.size()) return false;
        if (!emit) return true;
        if (ids.size()<3 || ids.size()-2>(kInvalidU32-cm.indices.size())/3) return false;
        for (size_t j=0;j+2<ids.size();++j) {
            cm.indices.push_back(strip?ids[j]:ids[0]);
            cm.indices.push_back(strip && (j&1)?ids[j+2]:ids[j+1]);
            cm.indices.push_back(strip && (j&1)?ids[j+1]:ids[j+2]);
        }
        return true;
    };
    auto cells = [&](const std::vector<u64>& offsets, const std::vector<u32>& conn, bool strip,bool emit) {
        if (offsets.size()<2 || offsets.front()!=0 || offsets.back()!=conn.size()) return false;
        for (size_t c=0;c+1<offsets.size();++c) {
            const u64 a=offsets[c], b=offsets[c+1];
            if (a>b || b>conn.size() || !polygon(std::span<const u32>(conn).subspan(static_cast<size_t>(a),static_cast<size_t>(b-a)),strip,emit)) return false;
        }
        return true;
    };
    if (!binary) {
        std::istringstream ss(std::string(reinterpret_cast<const char*>(bytes.data()+off),bytes.size()-off));
        std::string kw;
        while (ss>>kw) {
            if (kw=="POINT_DATA" || kw=="CELL_DATA") break;
            if (kw=="POINTS") {
                size_t n=0; std::string type;
                if (!cm.positions.empty() || !readNonnegativeCount(ss,n,std::min<size_t>(kInvalidU32,bytes.size()/3)) || !(ss>>type)) return fail("Invalid VTK point count");
                if (type!="float" && type!="double" && type!="float32" && type!="float64") return fail("Unsupported VTK point type");
                cm.positions.reserve(n);
                for (size_t i=0;i<n;++i) {
                    f64 x,y,z;
                    if (!(ss>>x>>y>>z) || !point(x,y,z)) return fail("Invalid or truncated VTK point");
                }
            } else if (kw=="POLYGONS" || kw=="TRIANGLE_STRIPS" || kw=="VERTICES" || kw=="LINES") {
                const bool strip=kw=="TRIANGLE_STRIPS", emit=strip || kw=="POLYGONS";
                size_t count=0,total=0;
                if (cm.positions.empty() || !readNonnegativeCount(ss,count,bytes.size()) || !readNonnegativeCount(ss,total,bytes.size())) return fail("Invalid VTK cell counts");
                const auto saved=ss.tellg(); std::string sub;
                if (!(ss>>sub)) return fail("Truncated VTK cell data");
                if (sub=="OFFSETS") {
                    std::string type;
                    if (!(ss>>type) || !integerWidth(type) || count<2) return fail("Invalid VTK offset type/count");
                    std::vector<u64> offsets; offsets.reserve(count);
                    for (size_t i=0;i<count;++i) { size_t v; if (!readNonnegativeCount(ss,v,total)) return fail("Invalid VTK offset"); offsets.push_back(v); }
                    if (!(ss>>sub>>type) || sub!="CONNECTIVITY" || !integerWidth(type)) return fail("Missing VTK connectivity");
                    std::vector<u32> conn; conn.reserve(total);
                    for (size_t i=0;i<total;++i) { size_t v; if (!readNonnegativeCount(ss,v,cm.positions.size()-1)) return fail("Invalid VTK connectivity"); conn.push_back(static_cast<u32>(v)); }
                    if (!cells(offsets,conn,strip,emit)) return fail("Invalid VTK cell offsets or indices");
                } else {
                    ss.clear(); ss.seekg(saved);
                    size_t consumed=0;
                    for (size_t i=0;i<count;++i) {
                        size_t n=0;
                        if (consumed>=total || !readNonnegativeCount(ss,n,total-consumed-1)) return fail("Invalid VTK polygon count");
                        consumed+=n+1;
                        std::vector<u32> ids; ids.reserve(n);
                        for (size_t j=0;j<n;++j) { size_t v; if (!readNonnegativeCount(ss,v,cm.positions.size()-1)) return fail("Invalid or truncated VTK polygon"); ids.push_back(static_cast<u32>(v)); }
                        if (!polygon(ids,strip,emit)) return fail("Invalid VTK polygon");
                    }
                    if (consumed!=total) return fail("VTK polygon size mismatch");
                }
            }
        }
    } else {
        std::string line;
        while (off<bytes.size()) {
            while (off<bytes.size() && (bytes[off]=='\n' || bytes[off]=='\r')) ++off;
            if (!lineAt(line)) break;
            std::istringstream ls(line); std::string kw;
            if (!(ls>>kw)) continue;
            if (kw=="POINT_DATA" || kw=="CELL_DATA") break;
            if (kw=="POINTS") {
                size_t n=0; std::string type;
                if (!cm.positions.empty() || !readNonnegativeCount(ls,n,kInvalidU32) || !(ls>>type)) return fail("Invalid VTK point count");
                const bool dbl=type=="double" || type=="float64";
                if (!dbl && type!="float" && type!="float32") return fail("Unsupported VTK point type");
                const size_t width=dbl?8:4;
                if (n>(bytes.size()-off)/(3*width)) return fail("Truncated VTK points");
                cm.positions.reserve(n);
                for (size_t i=0;i<n;++i) {
                    const u8* p=bytes.data()+off; off+=3*width;
                    if (!point(dbl?readF64BE(p):readF32BE(p),dbl?readF64BE(p+width):readF32BE(p+width),dbl?readF64BE(p+2*width):readF32BE(p+2*width))) return fail("Nonfinite VTK point");
                }
            } else if (kw=="POLYGONS" || kw=="TRIANGLE_STRIPS" || kw=="VERTICES" || kw=="LINES") {
                const bool strip=kw=="TRIANGLE_STRIPS", emit=strip || kw=="POLYGONS";
                size_t count=0,total=0;
                if (cm.positions.empty() || !readNonnegativeCount(ls,count,bytes.size()) || !readNonnegativeCount(ls,total,bytes.size())) return fail("Invalid VTK cell counts");
                const bool v51=bytes.size()-off>=7 && std::memcmp(bytes.data()+off,"OFFSETS",7)==0;
                if (v51) {
                    if (!lineAt(line)) return fail("Truncated VTK offsets");
                    std::istringstream os(line); std::string sub,type; os>>sub>>type;
                    const size_t width=integerWidth(type);
                    if (!width || count<2 || count>(bytes.size()-off)/width) return fail("Invalid VTK offset count/type");
                    std::vector<u64> offsets(count);
                    for (u64& value:offsets) if (!readBeInt(type,value) || value>total) return fail("Invalid VTK offset");
                    while (off<bytes.size() && (bytes[off]=='\n' || bytes[off]=='\r')) ++off;
                    if (!lineAt(line)) return fail("Missing VTK connectivity");
                    std::istringstream cs(line); cs>>sub>>type;
                    const size_t cw=integerWidth(type);
                    if (sub!="CONNECTIVITY" || !cw || total>(bytes.size()-off)/cw) return fail("Invalid VTK connectivity count/type");
                    std::vector<u32> conn; conn.reserve(total);
                    for (size_t i=0;i<total;++i) { u64 v; if (!readBeInt(type,v) || v>=cm.positions.size()) return fail("VTK connectivity index out of range"); conn.push_back(static_cast<u32>(v)); }
                    if (!cells(offsets,conn,strip,emit)) return fail("Invalid VTK cell offsets or indices");
                } else {
                    if (total>(bytes.size()-off)/4) return fail("Truncated VTK polygon buffer");
                    const size_t end=off+4*total;
                    for (size_t i=0;i<count;++i) {
                        if (end-off<4) return fail("Truncated VTK polygon count");
                        const u32 n=readU32BE(bytes.data()+off); off+=4;
                        if (n>(end-off)/4) return fail("VTK polygon exceeds buffer");
                        std::vector<u32> ids(n);
                        for (u32& id:ids) {id=readU32BE(bytes.data()+off);off+=4;}
                        if (!polygon(ids,strip,emit)) return fail("VTK polygon index out of range");
                    }
                    if (off!=end) return fail("VTK polygon size mismatch");
                }
            }
        }
    }
    if (cm.indices.size()<3) return fail("VTK contains no valid POLYDATA geometry");
    finalizeImportedMesh(std::move(cm),name.empty()?"VTK_Mesh":name,scene,meshes,jobs,outResult,merge,meshBase);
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

ThreeMfAffine parse3mfTransform(const std::string& s, bool& valid) {
    ThreeMfAffine t{};
    if (s.empty()) { valid=false; return t; }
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
    while (*p && std::isspace(static_cast<unsigned char>(*p))) ++p;
    if (n != 12 || *p) valid=false;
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

static bool import3mfBytesImpl(std::span<const u8> bytes, const std::string& name, SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes, JobSystem& jobs, MeshImportResult& outResult,
                    bool merge, f64 mmToSceneScale, std::string* outError, size_t meshBase) {
    outResult = MeshImportResult{};

    auto fail = [&](const char* why) { if (outError) *outError = why; return false; };
    if (!std::isfinite(mmToSceneScale) || mmToSceneScale <= 0.0) return fail("Invalid 3MF unit scale");
    // The central directory is authoritative, including streamed and ZIP64
    // members. Resolve size sentinels only from bounded, validated metadata.
    std::unordered_map<std::string,std::string> zipTextFiles;
    size_t eocd = std::string::npos;
    if (bytes.size() >= 22) {
        const size_t first = bytes.size() > 65557 ? bytes.size() - 65557 : 0;
        for (size_t p = bytes.size() - 22;; --p) {
            if (readU32LE(bytes.data()+p) == 0x06054B50u &&
                readU16LE(bytes.data()+p+20) == bytes.size()-p-22) { eocd = p; break; }
            if (p == first) break;
        }
    }
    if (eocd == std::string::npos) return fail("3MF ZIP end record is missing");
    const u16 diskEntries = readU16LE(bytes.data()+eocd+8);
    const u16 totalEntries = readU16LE(bytes.data()+eocd+10);
    const u32 size32 = readU32LE(bytes.data()+eocd+12), start32 = readU32LE(bytes.data()+eocd+16);
    if (readU16LE(bytes.data()+eocd+4) || readU16LE(bytes.data()+eocd+6)) return fail("Split 3MF ZIP archives are unsupported");
    u64 entryCount = totalEntries, directorySize = size32, directoryStart = start32;
    size_t directoryEnd = eocd;
    const bool needsZip64 = diskEntries == 0xFFFFu || totalEntries == 0xFFFFu ||
                            size32 == 0xFFFFFFFFu || start32 == 0xFFFFFFFFu;
    const bool hasZip64 = eocd >= 20 && readU32LE(bytes.data()+eocd-20) == 0x07064B50u;
    if (needsZip64 && !hasZip64) return fail("3MF ZIP64 locator is missing");
    if (hasZip64) {
        const size_t locator = eocd - 20;
        const u64 record = readU64LE(bytes.data()+locator+8);
        if (readU32LE(bytes.data()+locator+4) || readU32LE(bytes.data()+locator+16) != 1 ||
            record > locator || locator - record < 56) return fail("Invalid 3MF ZIP64 locator");
        const size_t z64 = static_cast<size_t>(record);
        const u64 length = readU64LE(bytes.data()+z64+4);
        if (readU32LE(bytes.data()+z64) != 0x06064B50u || length < 44 || length != locator-z64-12 ||
            readU32LE(bytes.data()+z64+16) || readU32LE(bytes.data()+z64+20)) return fail("Invalid 3MF ZIP64 end record");
        const u64 diskCount64 = readU64LE(bytes.data()+z64+24);
        entryCount = readU64LE(bytes.data()+z64+32);
        directorySize = readU64LE(bytes.data()+z64+40);
        directoryStart = readU64LE(bytes.data()+z64+48);
        if (diskCount64 != entryCount ||
            (diskEntries != 0xFFFFu && diskEntries != entryCount) ||
            (totalEntries != 0xFFFFu && totalEntries != entryCount) ||
            (size32 != 0xFFFFFFFFu && size32 != directorySize) ||
            (start32 != 0xFFFFFFFFu && start32 != directoryStart)) return fail("Inconsistent 3MF ZIP64 end records");
        directoryEnd = z64;
    } else if (diskEntries != totalEntries) return fail("Invalid 3MF ZIP entry count");
    if (directoryStart > directoryEnd || directorySize != directoryEnd-directoryStart ||
        entryCount > directorySize/46) return fail("Invalid 3MF ZIP directory");
    const size_t cdStart = static_cast<size_t>(directoryStart);

    auto zip64Fields = [](std::span<const u8> extra, bool needRaw, bool needComp, bool needOffset, bool needDisk,
                          u64& raw, u64& comp, u64& offset, u64& disk) {
        bool found = false;
        size_t pos = 0;
        while (pos < extra.size()) {
            if (extra.size()-pos < 4) return false;
            const u16 tag = readU16LE(extra.data()+pos), length = readU16LE(extra.data()+pos+2);
            pos += 4;
            if (length > extra.size()-pos) return false;
            const size_t end = pos+length;
            if (tag == 1) {
                if (found) return false;
                found = true;
                auto field64 = [&](bool needed, u64& value) {
                    if (!needed) return true;
                    if (end-pos < 8) return false;
                    value = readU64LE(extra.data()+pos); pos += 8; return true;
                };
                if (!field64(needRaw,raw) || !field64(needComp,comp) || !field64(needOffset,offset)) return false;
                if (needDisk) {
                    if (end-pos < 4) return false;
                    disk = readU32LE(extra.data()+pos); pos += 4;
                }
            }
            pos = end;
        }
        return found || !(needRaw || needComp || needOffset || needDisk);
    };

    size_t at = cdStart;
    std::unordered_set<std::string> entryNames;
    std::vector<std::pair<size_t,size_t>> memberRanges;
    for (u64 e = 0; e < entryCount; ++e) {
        if (directoryEnd-at < 46 || readU32LE(bytes.data()+at) != 0x02014B50u) return fail("Truncated 3MF ZIP directory entry");
        const u16 flags = readU16LE(bytes.data()+at+8), method = readU16LE(bytes.data()+at+10);
        const u32 checksum = readU32LE(bytes.data()+at+16);
        const u32 comp32 = readU32LE(bytes.data()+at+20), raw32 = readU32LE(bytes.data()+at+24);
        const size_t nlen = readU16LE(bytes.data()+at+28), xlen = readU16LE(bytes.data()+at+30), clen = readU16LE(bytes.data()+at+32);
        const u16 disk32 = readU16LE(bytes.data()+at+34);
        const u32 offset32 = readU32LE(bytes.data()+at+42);
        if (nlen+xlen+clen > directoryEnd-at-46 || (flags & 0x2041u) || (method != 0 && method != 8)) return fail("Unsupported or truncated 3MF ZIP member");
        u64 raw = raw32, comp = comp32, offset = offset32, disk = disk32;
        const bool raw64 = raw32 == 0xFFFFFFFFu, comp64 = comp32 == 0xFFFFFFFFu;
        if (!zip64Fields(bytes.subspan(at+46+nlen,xlen), raw64, comp64, offset32 == 0xFFFFFFFFu, disk32 == 0xFFFFu,
                         raw,comp,offset,disk) || disk) return fail("Invalid 3MF ZIP64 member metadata");
        const std::string member(reinterpret_cast<const char*>(bytes.data()+at+46),nlen);
        const std::string norm = normalizeZipPath(member);
        if (norm.empty() || !entryNames.insert(norm).second || offset > cdStart || cdStart-offset < 30) return fail("Invalid or duplicate 3MF ZIP member");
        const size_t loc = static_cast<size_t>(offset);
        if (readU32LE(bytes.data()+loc) != 0x04034B50u) return fail("Missing 3MF ZIP local header");
        const size_t ln = readU16LE(bytes.data()+loc+26), lx = readU16LE(bytes.data()+loc+28);
        if (ln+lx > cdStart-loc-30 || ln != nlen || std::memcmp(bytes.data()+loc+30,member.data(),ln) ||
            flags != readU16LE(bytes.data()+loc+6) || method != readU16LE(bytes.data()+loc+8)) return fail("3MF ZIP local header mismatch");
        const u32 localComp32 = readU32LE(bytes.data()+loc+18), localRaw32 = readU32LE(bytes.data()+loc+22);
        u64 localRaw = localRaw32, localComp = localComp32, unusedOffset = 0, unusedDisk = 0;
        if (!zip64Fields(bytes.subspan(loc+30+ln,lx), localRaw32 == 0xFFFFFFFFu, localComp32 == 0xFFFFFFFFu, false, false,
                         localRaw,localComp,unusedOffset,unusedDisk)) return fail("Invalid 3MF ZIP64 local metadata");
        const u32 localCrc = readU32LE(bytes.data()+loc+14);
        const bool descriptor = (flags & 8u) != 0;
        if ((!descriptor && (localCrc != checksum || localComp != comp || localRaw != raw)) ||
            (descriptor && ((localCrc && localCrc != checksum) || (localComp && localComp != comp) || (localRaw && localRaw != raw)))) return fail("3MF ZIP length or checksum header mismatch");
        const size_t data = loc+30+ln+lx;
        if (comp > cdStart-data || raw > std::vector<u8>{}.max_size()) return fail("3MF ZIP member exceeds available storage");
        const size_t packedSize = static_cast<size_t>(comp);
        size_t memberEnd = data+packedSize;
        if (descriptor) {
            const bool wide = raw64 || comp64 || localRaw32 == 0xFFFFFFFFu || localComp32 == 0xFFFFFFFFu;
            const size_t width = wide ? 8 : 4;
            if (cdStart-memberEnd >= 4 && readU32LE(bytes.data()+memberEnd) == 0x08074B50u) memberEnd += 4;
            if (cdStart-memberEnd < 4+2*width || readU32LE(bytes.data()+memberEnd) != checksum) return fail("Invalid 3MF ZIP data descriptor");
            const u64 dc = wide ? readU64LE(bytes.data()+memberEnd+4) : readU32LE(bytes.data()+memberEnd+4);
            const u64 dr = wide ? readU64LE(bytes.data()+memberEnd+4+width) : readU32LE(bytes.data()+memberEnd+4+width);
            if (dc != comp || dr != raw) return fail("3MF ZIP data descriptor size mismatch");
            memberEnd += 4+2*width;
        }
        memberRanges.emplace_back(loc,memberEnd);
        const auto packed = bytes.subspan(data,packedSize);
        std::vector<u8> unpacked;
        std::span<const u8> content = packed;
        if (method == 8) {
            // A deflate match emits at most 258 bytes per length/distance code.
            const u64 maxExpanded = comp > (std::numeric_limits<u64>::max()-258u)/1032u ?
                                    std::numeric_limits<u64>::max() : comp*1032u+258u;
            if (raw > maxExpanded || !rawDeflateDecompress(packed,unpacked,static_cast<size_t>(raw ? raw : 1),outError)) return fail("Invalid 3MF deflate payload");
            content = unpacked;
        }
        if (content.size() != raw || crc32(content) != checksum) return fail("3MF ZIP CRC or uncompressed size mismatch");
        if (norm.ends_with(".model") || norm.ends_with(".rels")) zipTextFiles.emplace(norm,std::string(reinterpret_cast<const char*>(content.data()),content.size()));
        at += 46+nlen+xlen+clen;
    }
    if (at != directoryEnd) return fail("3MF ZIP directory size mismatch");
    std::sort(memberRanges.begin(),memberRanges.end());
    for (size_t i = 1; i < memberRanges.size(); ++i) if (memberRanges[i].first < memberRanges[i-1].second) return fail("Overlapping 3MF ZIP members");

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
                if (k.ends_with(".model") && (rootModelPath.empty() || k < rootModelPath)) rootModelPath = k;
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
        const u32 a = hex.size() == 9 ? ((hv(hex[7]) << 4) | hv(hex[8])) : 255u;
        return packRgba8(static_cast<u8>(r), static_cast<u8>(g), static_cast<u8>(b), static_cast<u8>(a));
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
        std::string                 propertyGroup;
        std::vector<Vec3d>          rawVertsZUp;
        std::vector<u32>            indices;
        std::vector<i32>            triMats;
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
    bool modelValid = true;

    auto parseModelDoc = [&](const std::string& pathKey, const std::string& xml) -> ThreeMfDoc {
        ThreeMfDoc doc{};
        if (!validXmlEnvelope(xml, "model")) { modelValid = false; return doc; }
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
        std::unordered_map<std::string,std::pair<size_t,size_t>> palettes;
        // Resource IDs are scoped to one model document, not to ZIP iteration order.
        auto elementName=[](std::string_view tag) {
            size_t end=0;
            while(end<tag.size() && !std::isspace(static_cast<unsigned char>(tag[end])) && (end==0 || tag[end]!='/'))++end;
            auto full=tag.substr(0,end);
            const bool closing=full.starts_with("/");
            if(closing)full.remove_prefix(1);
            if(const auto colon=full.find(':');colon!=std::string_view::npos)full.remove_prefix(colon+1);
            return std::pair{full,closing};
        };
        std::string paletteId;
        for(size_t bp=0;(bp=xml.find('<',bp))!=std::string::npos;) {
            const size_t gt=xml.find('>',bp);if(gt==std::string::npos){modelValid=false;return doc;}
            const auto tag=std::string_view(xml).substr(bp+1,gt-bp-1);bp=gt+1;
            const auto [element,closing]=elementName(tag);
            if(element=="basematerials" || element=="colorgroup") {
                if(closing){paletteId.clear();continue;}
                if(!extractXmlAttr(tag,"id",paletteId) || paletteId.empty() || palettes.contains(paletteId)){modelValid=false;return doc;}
                palettes[paletteId]={baseColors.size(),0};
            } else if(!closing && !paletteId.empty() && (element=="base" || element=="color")) {
                std::string col,bn;
                if(!extractXmlAttr(tag,element=="base"?"displaycolor":"color",col)){modelValid=false;return doc;}
                if((col.size()!=7 && col.size()!=9) || col[0]!='#' || !std::all_of(col.begin()+1,col.end(),[](char c){return std::isxdigit(static_cast<unsigned char>(c));})){modelValid=false;return doc;}
                extractXmlAttr(tag,"name",bn);
                baseColors.push_back(parseHexColor(col));baseNames.push_back(bn.empty()?"3MF_Mat_"+std::to_string(baseColors.size()):bn);
                ++palettes[paletteId].second;
            }
        }
        auto materialIndex = [&](std::string_view tag,std::string_view indexName,i32 fallback) {
            std::string raw;
            if(!extractXmlAttr(tag,indexName,raw))return fallback;
            f64 index=0;
            if(!finiteXmlNumber(tag,indexName,index) || index<0 || index!=std::floor(index) || index>kInvalidU32) {modelValid=false;return fallback;}
            std::string pid;
            if(!extractXmlAttr(tag,"pid",pid) && curObj) {
                // A triangle without pid inherits its object's property group.
                pid=curObj->propertyGroup;
            }
            const auto it=palettes.find(pid);
            if(it==palettes.end() || index>=it->second.second) {modelValid=false;return fallback;}
            return static_cast<i32>(it->second.first+static_cast<size_t>(index));
        };
        size_t pos = 0;
        while (pos < xml.size()) {
            size_t lt = xml.find('<', pos); if (lt == std::string::npos) break;
            size_t gt = xml.find('>', lt); if (gt == std::string::npos) break;
            std::string_view tag(xml.data() + lt + 1, gt - lt - 1);
            pos = gt + 1;
            const auto [elName,closing]=elementName(tag);
            if(closing) {
                if(elName=="object")curObj=nullptr;
                if(elName=="build")inBuild=false;
                continue;
            }

            if (elName == "base") {
                continue;
            } else if (elName == "object") {
                ThreeMfObjDef obj{};
                extractXmlAttr(tag, "id", obj.id);
                if (obj.id.empty() || doc.objects.contains(obj.id)) {modelValid=false;return doc;}
                extractXmlAttr(tag, "name", obj.name);
                extractXmlAttr(tag,"pid",obj.propertyGroup);
                obj.matIdx=materialIndex(tag,"pindex",-1);
                doc.objOrder.push_back(obj.id);
                doc.objects[obj.id] = std::move(obj);
                curObj = &doc.objects[doc.objOrder.back()];
            } else if (elName == "/object") {
                curObj = nullptr;
            } else if (elName == "vertex") {
                Vec3d v;
                if(!curObj || !finiteXmlNumber(tag,"x",v.x) || !finiteXmlNumber(tag,"y",v.y) || !finiteXmlNumber(tag,"z",v.z) || !finitePosition(v*(doc.unitToMm*mmToSceneScale))) {modelValid=false;return doc;}
                curObj->rawVertsZUp.push_back(v);
            } else if (elName == "triangle") {
                f64 a,b,c;
                if(!curObj || !finiteXmlNumber(tag,"v1",a) || !finiteXmlNumber(tag,"v2",b) || !finiteXmlNumber(tag,"v3",c)) {modelValid=false;return doc;}
                for(f64 v:{a,b,c}) if(v<0 || v!=std::floor(v) || v>=curObj->rawVertsZUp.size()) {modelValid=false;return doc;}
                curObj->indices.insert(curObj->indices.end(),{static_cast<u32>(a),static_cast<u32>(b),static_cast<u32>(c)});
                const i32 mi=materialIndex(tag,"p1",curObj->matIdx);
                // Native polygon material masks cannot represent interpolated vertex colours.
                if(materialIndex(tag,"p2",mi)!=mi || materialIndex(tag,"p3",mi)!=mi) {modelValid=false;return doc;}
                curObj->triMats.push_back(mi);
            } else if (elName == "component" && curObj) {
                ThreeMfCompRef cr{};
                extractXmlAttr(tag, "objectid", cr.objectId);
                std::string pth, tf;
                if (!extractXmlAttr(tag, "p:path", pth)) extractXmlAttr(tag, "path", pth);
                if (!pth.empty()) cr.partPath = normalizeZipPath(pth);
                if (extractXmlAttr(tag, "transform", tf)) cr.transform = parse3mfTransform(tf,modelValid);
                if (cr.objectId.empty()) {modelValid=false;return doc;}
                curObj->components.push_back(std::move(cr));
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
                if (extractXmlAttr(tag, "transform", tf)) itm.transform = parse3mfTransform(tf,modelValid);
                if (itm.objectId.empty()) {modelValid=false;return doc;}
                doc.buildItems.push_back(std::move(itm));
            }
        }
        (void)pathKey;
        return doc;
    };

    std::vector<std::string> modelPaths;
    for (const auto& [pathKey,xmlStr]:zipTextFiles) if(pathKey.ends_with(".model"))modelPaths.push_back(pathKey);
    std::sort(modelPaths.begin(),modelPaths.end());
    for(const auto& pathKey:modelPaths) docs[pathKey]=parseModelDoc(pathKey,zipTextFiles.at(pathKey));
    if(!modelValid) return fail("Invalid 3MF model geometry or material references");

    struct ThreeMfPart {
        std::string   name;
        i32           matIdx = -1;
        CanonicalMesh mesh;
        std::vector<i32> triMats;
    };
    std::vector<ThreeMfPart> validParts;
    const f64 rootSc = docs[rootModelPath].unitToMm * mmToSceneScale;

    std::unordered_set<std::string> activeObjects;
    bool graphValid = true;
    auto emitObjectInstance = [&](auto& self,
                                  const std::string& docKey,
                                  const std::string& objId,
                                  const ThreeMfAffine& xf,
                                  const std::string& inheritedName,
                                  int depth) -> void {
        const std::string key=docKey+"#"+objId;
        if (depth>512 || !activeObjects.insert(key).second) {graphValid=false;return;}
        auto dit = docs.find(docKey);
        if (dit == docs.end()) {graphValid=false;activeObjects.erase(key);return;}
        auto oit = dit->second.objects.find(objId);
        if (oit == dit->second.objects.end()) {graphValid=false;activeObjects.erase(key);return;}
        const ThreeMfObjDef& obj = oit->second;
        if(!obj.indices.empty() && !obj.components.empty()) {graphValid=false;activeObjects.erase(key);return;}
        const std::string effName = !obj.name.empty() ? obj.name
                                  : (!inheritedName.empty() ? inheritedName : ("Part_" + std::to_string(validParts.size() + 1)));
        const f64 sc = dit->second.unitToMm * mmToSceneScale;

        if (!obj.rawVertsZUp.empty() && obj.indices.size() >= 3) {
            ThreeMfPart pt{};
            pt.name   = effName;
            pt.matIdx = obj.matIdx;
            pt.triMats = obj.triMats;
            pt.mesh.positions.reserve(obj.rawVertsZUp.size());
            for (const Vec3d& rv : obj.rawVertsZUp) {
                const Vec3d tv = xf.transformPoint(rv);
                if(!finitePosition(tv*sc)) {graphValid=false;activeObjects.erase(key);return;}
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
            if(!graphValid)break;
        }
        activeObjects.erase(key);
    };

    const ThreeMfDoc& rootDoc = docs[rootModelPath];
    if (!rootDoc.buildItems.empty()) {
        for (const auto& itm : rootDoc.buildItems) {
            const std::string targetDoc = itm.partPath.empty() ? rootModelPath : itm.partPath;
            emitObjectInstance(emitObjectInstance, targetDoc, itm.objectId, itm.transform, "", 0);
        }
    }
    if(!graphValid) return fail("3MF contains a cyclic or missing object reference");
    (void)rootSc;

    if (validParts.empty()) {
        if (outError) *outError = "3MF model contained zero triangles";
        return false;
    }

    for (const auto& part : validParts) {
        std::unordered_set<i32> palette;
        for (i32 index : part.triMats) if (index >= 0) palette.insert(index);
        if (palette.size() > std::numeric_limits<u16>::max()) return fail("3MF material palette exceeds native addressing");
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
        mr.uid = nextImportGuid();
        mr.name = baseNames[i];
        mr.h = h; mr.s = s * 100.0; mr.l = l * 100.0;
        mr.opac = 100.0 * (1.0 - static_cast<f64>((c >> 24) & 255u) / 255.0);
        createdMats.push_back(scene.addMaterial(std::move(mr)));
    }

    HistoryEntry mergeHist{};
    mergeHist.label = "Import 3MF";
    EntityId parentGroup = EntityId::invalid();
    if (validParts.size() > 1) {
        EntityCreateDesc gd{};
        gd.guid = nextImportGuid();
        gd.name = name.empty() ? "3MF_Assembly" : name;
        gd.kind = EntityKind::Group;
        parentGroup = scene.createEntity(gd);
        if (merge) mergeHist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(parentGroup)});
        outResult.rootEntities.push_back(parentGroup);
        ++outResult.importedEntities;
    }

    Aabb3f totalBounds{};
    for (auto& pt : validParts) {
        for(i32 index:pt.triMats) {
            if(index<0) {pt.mesh.triMaterialIds.push_back(0);continue;}
            const u32 material=createdMats[static_cast<size_t>(index)];
            auto it=std::find(pt.mesh.materialPalette.begin(),pt.mesh.materialPalette.end(),material);
            if(it==pt.mesh.materialPalette.end()) {
                pt.mesh.materialPalette.push_back(material);it=pt.mesh.materialPalette.end()-1;
            }
            pt.mesh.triMaterialIds.push_back(static_cast<u16>(it-pt.mesh.materialPalette.begin()+1));
        }
        pt.mesh.name = (validParts.size() == 1 && !name.empty()) ? name : pt.name;
        pt.mesh.computeCreaseNormals();
        pt.mesh.recomputeBounds();
        const u32 meshIdx = static_cast<u32>(meshBase + meshes.size());
        const BoundingSphere4f sp = pt.mesh.sphere;
        totalBounds.expand(pt.mesh.bounds.min);
        totalBounds.expand(pt.mesh.bounds.max);
        meshes.push_back(std::move(pt.mesh));

        EntityCreateDesc desc{};
        desc.guid = nextImportGuid();
        desc.name        = (validParts.size() == 1 && !name.empty()) ? name : pt.name;
        desc.kind        = EntityKind::Mesh;
        desc.parent      = parentGroup;
        desc.meshIndex   = meshIdx;
        desc.localSphere = sp;
        if (pt.matIdx >= 0 && static_cast<size_t>(pt.matIdx) < createdMats.size()) {
            desc.materialId = createdMats[static_cast<size_t>(pt.matIdx)];
            desc.colorRgba8 = baseColors[static_cast<size_t>(pt.matIdx)];
        }
        const EntityId eid = scene.createEntity(desc);
        if (merge) mergeHist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(eid)});
        if (!parentGroup.isValid()) outResult.rootEntities.push_back(eid);
        ++outResult.importedEntities;
        ++outResult.importedMeshes;
    }
    if (merge && !mergeHist.ops.empty()) scene.commitHistory(std::move(mergeHist));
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
        std::vector<u32>   triMaterials;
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
            u32 material = occ.materialId;
            const size_t triangle = t / 3;
            if (triangle < cm.triMaterialIds.size()) {
                const u16 slot = cm.triMaterialIds[triangle];
                if (slot && slot <= cm.materialPalette.size()) material = cm.materialPalette[slot - 1];
            }
            po.triMaterials.push_back(material < scene.materials().size()
                ? findOrAddMat(scene.materials()[material].previewRgba8(), scene.materials()[material].name)
                : po.pindex);
            po.idx.push_back(cm.indices[t + 0]);
            po.idx.push_back(cm.indices[t + (flip ? 2 : 1)]);
            po.idx.push_back(cm.indices[t + (flip ? 1 : 2)]);
        }
        parts.push_back(std::move(po));
    }
    if (parts.empty()) return false;

    std::ostringstream xml;
    xml << std::setprecision(std::numeric_limits<f32>::max_digits10);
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
            xml << "   <triangle v1=\"" << po.idx[t] << "\" v2=\"" << po.idx[t + 1] << "\" v3=\"" << po.idx[t + 2]
                << "\" pid=\"1\" p1=\"" << po.triMaterials[t / 3] << "\"/>\n";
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

SvgMat2D parseSvgTransform(std::string_view input, bool& valid) {
    const std::string source(input);
    const std::string_view s(source);
    SvgMat2D result{};
    size_t i=0;
    while(i<s.size()) {
        while(i<s.size() && (std::isspace(static_cast<unsigned char>(s[i])) || s[i]==','))++i;
        if(i==s.size())break;
        const size_t start=i;
        while(i<s.size() && std::isalpha(static_cast<unsigned char>(s[i])))++i;
        const auto fn=s.substr(start,i-start);
        while(i<s.size() && std::isspace(static_cast<unsigned char>(s[i])))++i;
        if(i==s.size() || s[i++]!='(') {valid=false;return {};}
        const size_t close=s.find(')',i);
        if(close==std::string_view::npos) {valid=false;return {};}
        std::vector<f64> args;
        while(i<close) {
            while(i<close && (std::isspace(static_cast<unsigned char>(s[i])) || s[i]==','))++i;
            if(i==close)break;
            char* end=nullptr;
            const f64 value=std::strtod(s.data()+i,&end);
            if(end==s.data()+i || end>s.data()+close || !std::isfinite(value) || args.size()>=6) {valid=false;return {};}
            args.push_back(value);i=static_cast<size_t>(end-s.data());
        }
        i=close+1;
        SvgMat2D t{};
        if(fn=="translate" && (args.size()==1 || args.size()==2)) {t.e=args[0];t.f=args.size()==2?args[1]:0;}
        else if(fn=="scale" && (args.size()==1 || args.size()==2)) {t.a=args[0];t.d=args.size()==2?args[1]:args[0];}
        else if(fn=="rotate" && (args.size()==1 || args.size()==3)) {
            const f64 radians=args[0]*kPiD/180.0;t.a=t.d=std::cos(radians);t.b=std::sin(radians);t.c=-t.b;
            if(args.size()==3)t=SvgMat2D::mul({1,0,0,1,args[1],args[2]},SvgMat2D::mul(t,{1,0,0,1,-args[1],-args[2]}));
        } else if(fn=="matrix" && args.size()==6)t={args[0],args[1],args[2],args[3],args[4],args[5]};
        else if(fn=="skewX" && args.size()==1)t.c=std::tan(args[0]*kPiD/180.0);
        else if(fn=="skewY" && args.size()==1)t.b=std::tan(args[0]*kPiD/180.0);
        else {valid=false;return {};}
        result=SvgMat2D::mul(result,t);
        for(f64 value:{result.a,result.b,result.c,result.d,result.e,result.f})if(!std::isfinite(value)){valid=false;return {};}
    }
    return result;
}

} // namespace

static bool importSvgBytesImpl(std::span<const u8> bytes, const std::string& name, SceneStore& scene,
                    JobSystem& jobs, MeshImportResult& outResult,
                    bool merge, f64 mmToSceneScale, std::string* outError) {
    outResult = MeshImportResult{};
    std::string_view xml(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    if (!validXmlEnvelope(xml,"svg") || !std::isfinite(mmToSceneScale) || mmToSceneScale<=0) {
        if(outError)*outError="Invalid SVG document or scale";
        return false;
    }
    bool svgValid=true;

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
                    else svgValid=false;
                }
                std::string wStr, hStr;
                bool okW = false, okH = false;
                f64 widthMm  = hasVb ? (vb[2] * kPxToMm) : (300.0 * kPxToMm);
                f64 heightMm = hasVb ? (vb[3] * kPxToMm) : (150.0 * kPxToMm);
                if (extractXmlAttr(t, "width", wStr)) {
                    const f64 v = parseCssLength(wStr, 0.0, okW);
                    if (okW && v > 0.0) widthMm = v; else svgValid=false;
                }
                if (extractXmlAttr(t, "height", hStr)) {
                    const f64 v = parseCssLength(hStr, 0.0, okH);
                    if (okH && v > 0.0) heightMm = v; else svgValid=false;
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
        if (p >= raw.size()) {svgValid=false;return fallback;}
        char* end = nullptr;
        const f64 val = std::strtod(raw.data() + p, &end);
        if (end == raw.data() + p || !std::isfinite(val)) {svgValid=false;return fallback;}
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
        if(!ok){svgValid=false;return fallback;}
        return mm/kPxToMm;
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
            if (i >= d.size()) {svgValid=false;return false;}
            const char* start = d.data() + i;
            char* end = nullptr;
            out = std::strtod(start, &end);
            if (end == start || end>d.data()+d.size() || !std::isfinite(out)) {svgValid=false;return false;}
            i = static_cast<size_t>(end - d.data());
            return true;
        };
        auto readFlag = [&](int& out) -> bool {
            skipSep();
            if (i >= d.size() || (d[i] != '0' && d[i] != '1')) {svgValid=false;return false;}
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
            if(curVert==kInvalidU32 && ucmd!='M') {svgValid=false;break;}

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
                    if (!std::isfinite(t1) || !std::isfinite(dt) || !std::isfinite(cx) || !std::isfinite(cy)) { svgValid=false; break; }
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
                svgValid=false;break;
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
            if (extractXmlAttr(tag, "transform", tf)) m = SvgMat2D::mul(m, parseSvgTransform(tf,svgValid));
            if (!selfClose) xformStack.push_back(m);
            continue;
        }

        SvgMat2D localXf = xformStack.back();
        std::string ownTf;
        if (extractXmlAttr(tag, "transform", ownTf)) localXf = SvgMat2D::mul(localXf, parseSvgTransform(ownTf,svgValid));

        auto tagIs = [&](std::string_view kw) -> bool {
            return tag.starts_with(kw) &&
                   (tag.size() == kw.size() || std::isspace(static_cast<unsigned char>(tag[kw.size()])) || tag[kw.size()] == '/');
        };
        auto emitShapeD = [&](std::string_view dStr, std::string_view fallbackPrefix) {
            SplineCageData elemCage{};
            elemCage.version = 4;
            parsePathD(elemCage, dStr, localXf);
            if (!elemCage.segments.empty()) {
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
                ds << std::setprecision(std::numeric_limits<f64>::max_digits10);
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
                ds << std::setprecision(std::numeric_limits<f64>::max_digits10);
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
                ds << std::setprecision(std::numeric_limits<f64>::max_digits10);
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
                    if (end == pts.data() + p || !std::isfinite(v)) {svgValid=false;break;}
                    nums.push_back(v);
                    p = static_cast<size_t>(end - pts.data());
                }
                if(nums.size()%2)svgValid=false;
                if (nums.size() >= 4) {
                    std::ostringstream ds;
                ds << std::setprecision(std::numeric_limits<f64>::max_digits10);
                    ds << "M" << nums[0] << "," << nums[1];
                    for (size_t k = 2; k + 1 < nums.size(); k += 2) ds << " L" << nums[k] << "," << nums[k + 1];
                    if (tagIs("polygon")) ds << " Z";
                    emitShapeD(ds.str(), tagIs("polygon") ? "Polygon" : "Polyline");
                }
            }
        }
    }

    for(const auto& part:parts) {
        for(const auto& v:part.cage.vertices)if(!finitePosition(v.pos))svgValid=false;
        for(const auto& e:part.cage.segments)if(!finitePosition(e.ha) || !finitePosition(e.hb))svgValid=false;
    }
    if (!svgValid) {if(outError)*outError="Malformed or nonfinite SVG geometry";return false;}
    if (parts.empty()) {
        if (outError) *outError = "SVG contained no supported contours";
        return false;
    }

    if (!merge) scene.clear();

    Aabb3f totalBounds{};
    if (parts.size() == 1) {
        EntityCreateDesc desc{};
        desc.guid = nextImportGuid();
        desc.name            = !name.empty() ? name : parts[0].name;
        desc.kind            = EntityKind::Spline;
        desc.splineData.cage = std::move(parts[0].cage);
        desc.localSphere     = spline_edit::computeCageSphere(desc.splineData.cage);
        const EntityId eid   = merge ? scene.createEntityWithUndo(desc, "Import SVG") : scene.createEntity(desc);
        totalBounds          = spline_edit::computeCageAabb(scene.splineData(eid)->cage);
        outResult.importedEntities = 1;
        outResult.rootEntities     = {eid};
    } else {
        HistoryEntry mergeHist{};
        mergeHist.label = "Import SVG";
        EntityCreateDesc gd{};
        gd.guid = nextImportGuid();
        gd.name = name.empty() ? "SVG" : name;
        gd.kind = EntityKind::Group;
        const EntityId parentGroup = scene.createEntity(gd);
        if (merge) mergeHist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(parentGroup)});
        outResult.rootEntities     = {parentGroup};
        outResult.importedEntities = 1;
        for (auto& pt : parts) {
            EntityCreateDesc desc{};
            desc.guid = nextImportGuid();
            desc.name            = pt.name;
            desc.kind            = EntityKind::Spline;
            desc.parent          = parentGroup;
            desc.splineData.cage = std::move(pt.cage);
            desc.localSphere     = spline_edit::computeCageSphere(desc.splineData.cage);
            const EntityId eid   = scene.createEntity(desc);
            if (merge) mergeHist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(eid)});
            const Aabb3f b       = spline_edit::computeCageAabb(scene.splineData(eid)->cage);
            totalBounds.expand(b.min);
            totalBounds.expand(b.max);
            ++outResult.importedEntities;
        }
        if (merge && !mergeHist.ops.empty()) scene.commitHistory(std::move(mergeHist));
    }
    scene.evaluateHierarchy(jobs);
    outResult.worldBounds = totalBounds;
    return true;
}

bool exportSceneToSvgBytes(const SceneStore& scene, std::span<const CanonicalMesh> meshes,
                           std::vector<u8>& outBytes, f64 sceneToMmScale) {
    outBytes.clear();
    std::ostringstream paths;
    paths << std::setprecision(std::numeric_limits<f64>::max_digits10);
    f64 minX = 1e30, minY = 1e30, maxX = -1e30, maxY = -1e30;
    auto expand2 = [&](f64 x, f64 y) {
        minX = std::min(minX, x); maxX = std::max(maxX, x);
        minY = std::min(minY, y); maxY = std::max(maxY, y);
    };
    u32 exportedCount = 0;

    // 1. Export all visible editable Splines & ParamSplines as exact cubic Bezier paths (XZ plane, SVG Y-down)!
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
            expand2(pa.x, -pa.z); expand2(pb.x, -pb.z);
            expand2(c1.x, -c1.z); expand2(c2.x, -c2.z);
            paths << "M" << pa.x << "," << (-pa.z) << " C" << c1.x << "," << (-c1.z) << " "
                  << c2.x << "," << (-c2.z) << " " << pb.x << "," << (-pb.z) << " ";
            ++exportedCount;
        }
        paths << "\"/>\n";
    }

    // 2. Also project triangle mesh wireframe outlines (XZ projection) when meshes are present!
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
            expand2(wa.x, -wa.z); expand2(wb.x, -wb.z); expand2(wc.x, -wc.z);
            paths << "M" << wa.x << "," << (-wa.z) << " L" << wb.x << "," << (-wb.z)
                  << " L" << wc.x << "," << (-wc.z) << " Z ";
            ++exportedCount;
        }
        paths << "\"/>\n";
    }

    if (exportedCount == 0) return false;
    const f64 pad = std::max(5.0, std::max(maxX - minX, maxY - minY) * 0.05);
    const f64 vx = 0.0, vy = 0.0;
    const f64 vw = std::max(1.0, maxX + pad);
    const f64 vh = std::max(1.0, maxY + pad);
    std::ostringstream svg;
    svg << std::setprecision(std::numeric_limits<f64>::max_digits10);
    svg << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        << "<svg xmlns=\"http://www.w3.org/2000/svg\" overflow=\"visible\" width=\"" << vw << "mm\" height=\"" << vh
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
    if (c >= 1000 && c <= 1009 && c != 1004) return true;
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

bool tokenizeDxf(std::span<const u8> bytes, std::vector<DxfPair>& outPairs) {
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
                if (off + 2 > bytes.size()) return false;
                code = static_cast<i16>(readU16LE(bytes.data() + off));
                off += 2;
            } else {
                const u8 b = bytes[off++];
                if (b == 0xFFu) {
                    if (off + 2 > bytes.size()) return false;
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
                if(end==bytes.size())return false;
                p.str.assign(reinterpret_cast<const char*>(bytes.data() + off), end - off);
                off = (end < bytes.size()) ? (end + 1) : bytes.size();
            } else if (isDxfDoubleCode(code)) {
                if (off + 8 > bytes.size()) return false;
                f64 d = 0.0;
                std::memcpy(&d, bytes.data() + off, 8);
                off += 8;
                if(!std::isfinite(d))return false;
                p.num = d;
                p.isNum = true;
            } else if (isDxfInt16Code(code)) {
                if (off + 2 > bytes.size()) return false;
                p.num = static_cast<f64>(static_cast<i16>(readU16LE(bytes.data() + off)));
                off += 2;
                p.isNum = true;
            } else if (isDxfInt32Code(code)) {
                if (off + 4 > bytes.size()) return false;
                p.num = static_cast<f64>(static_cast<i32>(readU32LE(bytes.data() + off)));
                off += 4;
                p.isNum = true;
            } else if (isDxfInt64Code(code)) {
                if (off + 8 > bytes.size()) return false;
                i64 v = 0;
                std::memcpy(&v, bytes.data() + off, 8);
                off += 8;
                p.num = static_cast<f64>(v);
                p.isNum = true;
            } else if (isDxfBoolCode(code)) {
                if (off + 1 > bytes.size()) return false;
                p.num = static_cast<f64>(bytes[off++]);
                p.isNum = true;
            } else if (isDxfBinaryChunkCode(code)) {
                if (off + 1 > bytes.size()) return false;
                const u8 len = bytes[off++];
                if(len>bytes.size()-off)return false;
                off += len;
            } else {
                // Unknown code fallback: treat as null-terminated string
                size_t end = off;
                while (end < bytes.size() && bytes[end] != 0) ++end;
                if(end==bytes.size())return false;
                p.str.assign(reinterpret_cast<const char*>(bytes.data() + off), end - off);
                off = (end < bytes.size()) ? (end + 1) : bytes.size();
            }
            outPairs.push_back(std::move(p));
            if (code == 0 && outPairs.back().str == "EOF") break;
        }
        return !outPairs.empty() && outPairs.back().code==0 && outPairs.back().str=="EOF";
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
    while (readLine(cLine)) {
        trim(cLine);
        if (cLine.empty()) continue;
        if(!readLine(vLine))return false;
        DxfPair p{};
        const auto codeResult=std::from_chars(cLine.data(),cLine.data()+cLine.size(),p.code);
        if(codeResult.ec!=std::errc{} || codeResult.ptr!=cLine.data()+cLine.size() || p.code<0 || p.code>1071)return false;
        trim(vLine);
        p.str = vLine;
        if (isDxfDoubleCode(p.code) || isDxfInt16Code(p.code) || isDxfInt32Code(p.code) || isDxfInt64Code(p.code) || isDxfBoolCode(p.code)) {
            char* end = nullptr;
            const f64 d = std::strtod(vLine.c_str(), &end);
            if (end==vLine.c_str() || *end || !std::isfinite(d))return false;
            if(!isDxfDoubleCode(p.code) && d!=std::floor(d))return false;
            if(isDxfInt16Code(p.code) && (d<-32768 || d>32767))return false;
            if(isDxfInt32Code(p.code) && (d<std::numeric_limits<i32>::min() || d>std::numeric_limits<i32>::max()))return false;
            if(isDxfBoolCode(p.code) && d!=0 && d!=1)return false;
            if (end != vLine.c_str() && std::isfinite(d)) {
                p.num = d;
                p.isNum = true;
            }
        }
        outPairs.push_back(std::move(p));
    }
    return !outPairs.empty() && outPairs.back().code==0 && outPairs.back().str=="EOF";
}

bool appendDxfSpline(const std::vector<Vec3d>& controls,const std::vector<f64>& knots,
                     const std::vector<f64>& weights,u32 degree,bool closed,
                     const Mat4d& frame,f64 scale,SplineCageData& cage) {
    if(degree<1 || degree>64 || controls.size()<=degree || knots.size()!=controls.size()+degree+1 ||
       (!weights.empty() && weights.size()!=controls.size()))return false;
    for(size_t i=0;i<knots.size();++i) if(!std::isfinite(knots[i]) || (i && knots[i]<knots[i-1]))return false;
    if(knots[degree]>=knots[controls.size()])return false;
    struct Homogeneous {Vec3d p{};f64 w=0;};
    std::vector<Homogeneous> cp,derivative;
    cp.reserve(controls.size());
    for(size_t i=0;i<controls.size();++i) {
        const f64 w=weights.empty()?1:weights[i];
        if(!std::isfinite(w) || w<=0 || !finitePosition(controls[i]*w))return false;
        cp.push_back({controls[i]*w,w});
    }
    derivative.reserve(cp.size()-1);
    for(size_t i=0;i+1<cp.size();++i) {
        const f64 den=knots[i+degree+1]-knots[i+1];
        const f64 factor=den>0?degree/den:0;
        derivative.push_back({(cp[i+1].p-cp[i].p)*factor,(cp[i+1].w-cp[i].w)*factor});
    }
    const std::span<const f64> dk(knots.data()+1,knots.size()-2);
    auto deBoor=[](f64 u,u32 p,const std::vector<Homogeneous>& values,std::span<const f64> ks,size_t span) {
        std::vector<Homogeneous> d(p+1);
        for(u32 j=0;j<=p;++j)d[j]=values[span-p+j];
        for(u32 r=1;r<=p;++r) for(u32 j=p;j>=r;--j) {
            const f64 den=ks[span+j-r+1]-ks[span-p+j];
            const f64 a=den>0?(u-ks[span-p+j])/den:0;
            d[j]={d[j-1].p*(1-a)+d[j].p*a,d[j-1].w*(1-a)+d[j].w*a};
        }
        return d[p];
    };
    auto evaluate=[&](f64 u,size_t span,Vec3d& point,Vec3d& tangent) {
        const auto h=deBoor(u,degree,cp,knots,span);
        const auto d=deBoor(u,degree-1,derivative,dk,span-1);
        if(!std::isfinite(h.w) || h.w<=0)return false;
        point=h.p*(1.0/h.w);tangent=(d.p-point*d.w)*(1.0/h.w);
        return finitePosition(point) && finitePosition(tangent);
    };
    SplineSequence seq{};seq.id="q"+std::to_string(cage.sequences.size());seq.closed=closed;
    size_t pieces=0;
    const f64 tolerance=std::max(1e-10,1e-8/scale);
    auto spanCubic=[&](auto& self,size_t span,f64 a,f64 b,int depth)->bool {
        Vec3d p0,p3,d0,d3;
        if(!evaluate(a,span,p0,d0) || !evaluate(b,span,p3,d3))return false;
        const Vec3d p1=p0+d0*((b-a)/3),p2=p3-d3*((b-a)/3);
        bool close=true;
        for(f64 t:{.25,.5,.75}) {
            Vec3d actual,unused;
            if(!evaluate(a+(b-a)*t,span,actual,unused))return false;
            const f64 v=1-t;
            const Vec3d cubic=p0*(v*v*v)+p1*(3*v*v*t)+p2*(3*v*t*t)+p3*(t*t*t);
            if(length(actual-cubic)>tolerance)close=false;
        }
        if(!close) {
            if(depth>=16)return false;
            const f64 middle=a+(b-a)*.5;
            if(middle==a || middle==b)return false;
            return self(self,span,a,middle,depth+1) && self(self,span,middle,b,depth+1);
        }
        if(++pieces>65536 || cage.vertices.size()>kInvalidU32-2 || cage.segments.size()>=kInvalidU32)return false;
        const Vec3d wa=frame.transformPoint(p0)*scale,wb=frame.transformPoint(p3)*scale;
        const Vec3d ha=frame.transformVector(p1-p0)*scale,hb=frame.transformVector(p2-p3)*scale;
        if(!finitePosition(wa) || !finitePosition(wb) || !finitePosition(ha) || !finitePosition(hb))return false;
        const u32 first=static_cast<u32>(cage.vertices.size());
        cage.vertices.push_back({"v"+std::to_string(cage.nextId++),wa});
        cage.vertices.push_back({"v"+std::to_string(cage.nextId++),wb});
        SplineSegment edge{};edge.id="e"+std::to_string(cage.nextId++);edge.a=first;edge.b=first+1;edge.ha=ha;edge.hb=hb;edge.sequence=seq.id;
        if(seq.segments.empty())seq.first=first;
        seq.segments.push_back(static_cast<u32>(cage.segments.size()));cage.segments.push_back(std::move(edge));
        return true;
    };
    for(size_t span=degree;span<controls.size();++span) if(knots[span]<knots[span+1] && !spanCubic(spanCubic,span,knots[span],knots[span+1],0))return false;
    if(seq.segments.empty())return false;
    cage.sequences.push_back(std::move(seq));
    return true;
}


} // namespace

static bool importDxfBytesImpl(std::span<const u8> bytes, const std::string& name, SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes, JobSystem& jobs, MeshImportResult& outResult,
                    bool merge, f64 mmToSceneScale, std::string* outError, size_t meshBase) {
    outResult = MeshImportResult{};
    std::vector<DxfPair> pairs;
    if (!tokenizeDxf(bytes, pairs) || !std::isfinite(mmToSceneScale) || mmToSceneScale<=0) {
        if (outError) *outError = "DXF contained no supported geometry";
        return false;
    }

    bool sectionOpen=false;
    for(size_t i=0;i<pairs.size();++i) {
        if(pairs[i].code==0 && pairs[i].str=="SECTION") {
            if(sectionOpen || i+1>=pairs.size() || pairs[i+1].code!=2) {if(outError)*outError="Invalid DXF section";return false;}
            sectionOpen=true;
        } else if(pairs[i].code==0 && pairs[i].str=="ENDSEC") {
            if(!sectionOpen){if(outError)*outError="Unbalanced DXF section";return false;}sectionOpen=false;
        }
        if(pairs[i].code==9 && pairs[i].str=="$INSUNITS" && i+1<pairs.size()) {
            static constexpr f64 toMm[]={1,25.4,304.8,1609344,1,10,1000,1000000,.0000254,.0254,914.4,.0000001,.000001,.001,100,10000,100000,1e12,149597870700000.0,9.4607304725808e18,3.0856775814913673e19,1200000.0/3937.0,100000.0/3937.0,3600000.0/3937.0,6336000000.0/3937.0};
            const f64 unit=pairs[i+1].num;
            if(pairs[i+1].code!=70 || unit<0 || unit>=std::size(toMm)) {if(outError)*outError="Unsupported DXF units";return false;}
            mmToSceneScale*=toMm[static_cast<size_t>(unit)];
        }
    }
    if(sectionOpen){if(outError)*outError="Unclosed DXF section";return false;}
    bool dxfValid=true;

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

    auto addEllipseArc = [&](Vec3d center, Vec3d major, Vec3d normal, f64 ratio,
                             f64 start, f64 end, bool counterclockwise, const Mat4d& xf) {
        constexpr f64 turn = 2.0 * kPiD;
        f64 sweep = end - start;
        // Bound the parameter interval before converting a segment count to an
        // integer. Finite endpoints alone do not guarantee a finite difference.
        if (!std::isfinite(start) || !std::isfinite(end) || !std::isfinite(sweep) ||
            !std::isfinite(ratio) || ratio <= 0.0 || std::abs(sweep) > turn + 1e-9) {
            dxfValid = false;
            return;
        }
        if (std::abs(std::abs(sweep) - turn) <= 1e-9) {
            sweep = counterclockwise ? turn : -turn;
        } else {
            if (counterclockwise && sweep <= 0.0) sweep += turn;
            if (!counterclockwise && sweep >= 0.0) sweep -= turn;
        }
        if (!std::isfinite(sweep) || sweep == 0.0 || std::abs(sweep) > turn + 1e-9) {
            dxfValid = false;
            return;
        }
        const f64 majorLength = std::hypot(major.x, major.y, major.z);
        Vec3d minor = cross(normal, major);
        const f64 minorLength = std::hypot(minor.x, minor.y, minor.z);
        if (!std::isfinite(majorLength) || !std::isfinite(minorLength) ||
            majorLength <= 0.0 || minorLength <= 0.0) {
            dxfValid = false;
            return;
        }
        minor = minor * (majorLength * ratio / minorLength);
        const u32 segments = std::max(1u, static_cast<u32>(std::ceil(std::abs(sweep) / (kPiD * 0.5))));
        const bool full = std::abs(std::abs(sweep) - turn) <= 1e-9;
        const u32 vertexCount = full ? segments : segments + 1u;
        if (vertexCount >= kInvalidU32 - cage.vertices.size() ||
            segments >= kInvalidU32 - cage.segments.size()) {
            dxfValid = false;
            return;
        }
        const u32 base = static_cast<u32>(cage.vertices.size());
        const f64 dt = sweep / segments;
        const f64 alpha = (4.0 / 3.0) * std::tan(dt * 0.25);
        start = std::fmod(start, turn);
        for (u32 j = 0; j < vertexCount; ++j) {
            const f64 t = start + dt * j;
            const Vec3d position = xf.transformPoint(center + major * std::cos(t) + minor * std::sin(t)) * mmToSceneScale;
            if (!finitePosition(position)) { dxfValid = false; return; }
            cage.vertices.push_back({"v" + std::to_string(cage.nextId++), position});
        }
        for (u32 j = 0; j < segments; ++j) {
            const f64 a0 = start + dt * j, a1 = start + dt * (j + 1u);
            SplineSegment segment{};
            segment.id = "e" + std::to_string(cage.nextId++);
            segment.a = base + j;
            segment.b = base + (full ? (j + 1u) % segments : j + 1u);
            segment.ha = xf.transformVector((major * -std::sin(a0) + minor * std::cos(a0)) * alpha) * mmToSceneScale;
            segment.hb = xf.transformVector((major * -std::sin(a1) + minor * std::cos(a1)) * -alpha) * mmToSceneScale;
            if (!finitePosition(segment.ha) || !finitePosition(segment.hb)) { dxfValid = false; return; }
            cage.segments.push_back(std::move(segment));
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

    std::unordered_set<size_t> activeRanges;
    auto processRange = [&](auto& self, size_t rStart, size_t rEnd, const Mat4d& xf, int depth) -> void {
        if (depth > 512) {dxfValid=false;return;}
        if (rStart >= rEnd) return;
        if(!activeRanges.insert(rStart).second){dxfValid=false;return;}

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
                if (isPolyface) {
                    for (const auto& face : pfFaces) {
                        std::vector<Vec3d> points;
                        bool ended = false;
                        for (int index : face) {
                            const size_t absolute = static_cast<size_t>(std::abs(index));
                            if (absolute == 0) { ended = true; continue; }
                            if (ended || absolute > vPts.size()) { dxfValid = false; break; }
                            points.push_back(vPts[absolute-1]);
                        }
                        if (!dxfValid || points.size() < 3) { dxfValid = false; break; }
                        addQuadOrTriFace(points[0], points[1], points[2],
                                         points.size() == 4 ? points[3] : points[2], points.size() == 4, xf);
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
                Vec3d center{}, major{}, normal{0, 0, 1};
                f64 ratio = 1.0, start = 0.0, end = 2.0 * kPiD;
                for (size_t k = i + 1; k < next; ++k) {
                    const int code = pairs[k].code; const f64 value = pairs[k].num;
                    if (code == 10) center.x = value; else if (code == 20) center.y = value; else if (code == 30) center.z = value;
                    else if (code == 11) major.x = value; else if (code == 21) major.y = value; else if (code == 31) major.z = value;
                    else if (code == 210) normal.x = value; else if (code == 220) normal.y = value; else if (code == 230) normal.z = value;
                    else if (code == 40) ratio = value;
                    else if (code == 41) start = value; else if (code == 42) end = value;
                }
                addEllipseArc(center, major, normal, ratio, start, end, true, xf);
            } else if (ent == "SPLINE") {
                std::vector<Vec3d> ctrlPts, fitPts;
                bool closed = false;
                u32 degree=3;
                std::vector<f64> knots,weights;
                bool explicitBasis=false;
                i32 declaredKnots=-1,declaredControls=-1,declaredFits=-1;
                for (size_t k = i + 1; k < next; ++k) {
                    const int c = pairs[k].code; const f64 v = pairs[k].num;
                    if(c==71) {explicitBasis=true;if(v<1 || v>64){dxfValid=false;break;} degree=static_cast<u32>(v);}
                    else if(c==72) {explicitBasis=true;if(v<0){dxfValid=false;break;}declaredKnots=static_cast<i32>(v);}
                    else if(c==73) {explicitBasis=true;if(v<0){dxfValid=false;break;}declaredControls=static_cast<i32>(v);}
                    else if(c==74) {explicitBasis=true;if(v<0){dxfValid=false;break;}declaredFits=static_cast<i32>(v);}
                    else if(c==40) {explicitBasis=true;knots.push_back(v);}
                    else if(c==41) {explicitBasis=true;weights.push_back(v);}
                    else if (c == 70) closed = (static_cast<int>(v) & 1) != 0;
                    else if (c == 10) ctrlPts.push_back({v, 0.0, 0.0});
                    else if (c == 20 && !ctrlPts.empty()) ctrlPts.back().y = v;
                    else if (c == 30 && !ctrlPts.empty()) ctrlPts.back().z = v;
                    else if (c == 11) fitPts.push_back({v, 0.0, 0.0});
                    else if (c == 21 && !fitPts.empty()) fitPts.back().y = v;
                    else if (c == 31 && !fitPts.empty()) fitPts.back().z = v;
                }
                if ((declaredKnots>=0 && static_cast<size_t>(declaredKnots)!=knots.size()) ||
                    (declaredControls>=0 && static_cast<size_t>(declaredControls)!=ctrlPts.size()) ||
                    (declaredFits>=0 && static_cast<size_t>(declaredFits)!=fitPts.size())) {dxfValid=false;break;}
                if(ctrlPts.size()>=2) {
                    // A control-only minimal record has no declared knot spans.
                    // Keep the existing accepted input as one clamped Bezier;
                    // its control points are never fabricated interpolation sites.
                    // Partial explicit bases still reject below.
                    if(!explicitBasis && fitPts.empty() && ctrlPts.size()<=65) {
                        degree=static_cast<u32>(ctrlPts.size()-1);
                        knots.assign(degree+1,0.0);
                        knots.insert(knots.end(),degree+1,1.0);
                    }
                    if(!appendDxfSpline(ctrlPts,knots,weights,degree,closed,xf,mmToSceneScale,cage))dxfValid=false;
                    i=next; if(!dxfValid)break; continue;
                }
                const auto& pts = fitPts;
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
                                    Vec3d center{}, major{};
                                    f64 ratio = 1.0, a0 = 0.0, a1 = 360.0;
                                    bool counterclockwise = true;
                                    while (k < next && pairs[k].code != 72 && pairs[k].code != 92 && pairs[k].code != 97) {
                                        if (pairs[k].code == 10) center.x = pairs[k].num; else if (pairs[k].code == 20) center.y = pairs[k].num;
                                        else if (pairs[k].code == 11) major.x = pairs[k].num; else if (pairs[k].code == 21) major.y = pairs[k].num;
                                        else if (pairs[k].code == 40) ratio = pairs[k].num;
                                        else if (pairs[k].code == 50) a0 = pairs[k].num; else if (pairs[k].code == 51) a1 = pairs[k].num;
                                        else if (pairs[k].code == 73) {
                                            if (pairs[k].num != 0.0 && pairs[k].num != 1.0) dxfValid = false;
                                            counterclockwise = pairs[k].num != 0.0;
                                        }
                                        ++k;
                                    }
                                    addEllipseArc(center, major, {0, 0, 1}, ratio,
                                                  a0 * (kPiD / 180.0), a1 * (kPiD / 180.0), counterclockwise, xf);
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
            if(!dxfValid)break;
        }
        activeRanges.erase(rStart);
    };

    if (entEnd > entStart) {
        processRange(processRange, entStart, entEnd, Mat4d::identity(), 0);
    }

    for(auto& vertex:cage.vertices) {
        vertex.pos={vertex.pos.x,vertex.pos.z,-vertex.pos.y};
        if(!finitePosition(vertex.pos))dxfValid=false;
    }
    for(auto& edge:cage.segments) {
        edge.ha={edge.ha.x,edge.ha.z,-edge.ha.y};edge.hb={edge.hb.x,edge.hb.z,-edge.hb.y};
        if(!finitePosition(edge.ha) || !finitePosition(edge.hb))dxfValid=false;
    }
    for(auto& point:faceMesh.positions) {
        point={point.x,point.z,-point.y};
        if(!finitePosition({point.x,point.y,point.z}))dxfValid=false;
    }
    if(!dxfValid){if(outError)*outError="Invalid or cyclic DXF geometry";return false;}
    if (cage.vertices.empty() && faceMesh.indices.empty()) {
        if (outError) *outError = "DXF contained no supported geometry";
        return false;
    }

    if (!merge) { scene.clear(); meshes.clear(); }
    if (!cage.vertices.empty()) {
        EntityCreateDesc desc{};
        desc.guid = nextImportGuid();
        desc.name            = name.empty() ? "DXF_Spline" : name;
        desc.kind            = EntityKind::Spline;
        desc.splineData.cage = std::move(cage);
        desc.localSphere     = spline_edit::computeCageSphere(desc.splineData.cage);
        const EntityId eid = merge ? scene.createEntityWithUndo(desc, "Import DXF") : scene.createEntity(desc);
        outResult.rootEntities.push_back(eid);
        outResult.worldBounds=spline_edit::computeCageAabb(scene.splineData(eid)->cage);
        ++outResult.importedEntities;
    }
    if (faceMesh.indices.size() >= 3) {
        MeshImportResult mr{};
        finalizeImportedMesh(std::move(faceMesh), (name.empty() ? "DXF" : name) + "_Faces", scene, meshes, jobs, mr, true, meshBase);
        outResult.worldBounds.expand(mr.worldBounds.min);
        outResult.worldBounds.expand(mr.worldBounds.max);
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

// =============================================================================
// Unified File Dispatch Wrappers
// =============================================================================

bool importPlyBytes(std::span<const u8> bytes, const std::string& name, SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes, JobSystem& jobs, MeshImportResult& outResult,
                    bool merge, f64 mmToSceneScale, std::string* outError) {
    return importMeshTransaction(scene, meshes, outResult, merge, outError,
        [&](SceneStore& staged, std::vector<CanonicalMesh>& imported, MeshImportResult& result, size_t meshBase) {
            return importPlyBytesImpl(bytes, name, staged, imported, jobs, result, merge,
                                      mmToSceneScale, outError, meshBase);
        });
}

bool importVtkBytes(std::span<const u8> bytes, const std::string& name, SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes, JobSystem& jobs, MeshImportResult& outResult,
                    bool merge, f64 mmToSceneScale, std::string* outError) {
    return importMeshTransaction(scene, meshes, outResult, merge, outError,
        [&](SceneStore& staged, std::vector<CanonicalMesh>& imported, MeshImportResult& result, size_t meshBase) {
            return importVtkBytesImpl(bytes, name, staged, imported, jobs, result, merge,
                                      mmToSceneScale, outError, meshBase);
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
                         bool merge, f64 mmToSceneScale, std::string* outError) {
    return checkedExtraImport([&] {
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
    }, outResult, outError);
}

bool exportSceneToVtkBytes(const SceneStore& scene, std::span<const CanonicalMesh> meshes,
                           std::vector<u8>& outBytes, f64 sceneToMmScale) {
    outBytes.clear();
    std::vector<Vec3d> pos;
    std::vector<u32> idx;
    collectExportableGeometry(scene, meshes, sceneToMmScale, pos, idx);
    if (pos.empty() || idx.size() < 3) return false;
    const size_t tc = idx.size() / 3;

    std::ostringstream ss;
    ss << std::setprecision(std::numeric_limits<f64>::max_digits10);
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
    ss << std::setprecision(std::numeric_limits<f64>::max_digits10);
    auto toDxf=[](Vec3d p){return Vec3d{p.x,-p.z,p.y};};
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
            const Vec3d pa = toDxf(w.transformPoint(sd->cage.vertices[seg.a].pos) * sceneToMmScale);
            const Vec3d pb = toDxf(w.transformPoint(sd->cage.vertices[seg.b].pos) * sceneToMmScale);
            const bool curved = (length(seg.ha)>0.0 || length(seg.hb)>0.0);
            if (!curved) {
                ss << "0\nLINE\n8\n0\n"
                   << "10\n" << pa.x << "\n20\n" << pa.y << "\n30\n" << pa.z << "\n"
                   << "11\n" << pb.x << "\n21\n" << pb.y << "\n31\n" << pb.z << "\n";
            } else {
                const Vec3d c1 = toDxf(w.transformPoint(sd->cage.vertices[seg.a].pos + seg.ha) * sceneToMmScale);
                const Vec3d c2 = toDxf(w.transformPoint(sd->cage.vertices[seg.b].pos + seg.hb) * sceneToMmScale);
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
    collectExportableGeometry(scene, meshes, sceneToMmScale, pos, idx);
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
        wchar_t exeBuf[MAX_PATH * 4]{};
        const DWORD n = GetModuleFileNameW(nullptr, exeBuf, static_cast<DWORD>(std::size(exeBuf)));
        if (n > 0 && n < std::size(exeBuf)) {
            selfExePath = std::filesystem::path(exeBuf);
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
    const std::string source(reinterpret_cast<const char*>(templateBytes.data()), templateBytes.size());
    const size_t head = source.find("<head");
    const size_t startAt = head == std::string::npos ? std::string::npos : source.find('>', head);
    const size_t headEnd = startAt == std::string::npos ? std::string::npos : source.find("</head>", startAt);
    if (startAt == std::string::npos || headEnd == std::string::npos ||
        source.find("<!doctype html>") == std::string::npos || source.find("</html>") == std::string::npos)
        return fail("Incomplete or already packaged Frame application source");

    // Inspect real markup only; strings inside the pristine scripts and styles
    // are not resource tags. Remove the editor's icon/manifest links in the head.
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
        std::string tag = source.substr(at + 1, pos - at - 1);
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
            cursor = source.find('>', close);
            if (cursor == std::string::npos) return fail("Unterminated application script or style");
            ++cursor;
        }
    }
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
    std::unordered_set<std::string> embedded;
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
        const std::string pathPart = resource.substr(0, query);
        std::string decoded;
        auto hex = [](char ch) -> int {
            if (ch >= '0' && ch <= '9') return ch - '0';
            if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
            if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
            return -1;
        };
        for (size_t i = 0; i < pathPart.size(); ++i) {
            unsigned char ch = pathPart[i];
            if (ch == '%') {
                if (i + 2 >= pathPart.size() || hex(pathPart[i + 1]) < 0 || hex(pathPart[i + 2]) < 0)
                    return fail("Invalid escape in Player resource path");
                ch = static_cast<unsigned char>(hex(pathPart[i + 1]) * 16 + hex(pathPart[i + 2])); i += 2;
            }
            if (ch < 32 || ch == '\\' || ch == ':' || ch == '#') return fail("Invalid Player resource path");
            decoded.push_back(static_cast<char>(ch));
        }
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
        if (!embedded.insert(key).second) return true;
        std::vector<u8> bytes;
        if (!readResourceBytes(relative, bytes)) return fail("Cannot embed Player resource: " + resource);
        blobs.push_back({key, mimeFor(genericRel), std::move(bytes)});
        return true;
    };
    auto addText = [&](const std::string& path, const std::string& text) {
        embedded.insert(path);
        blobs.push_back({path, "application/json", std::vector<u8>(text.begin(), text.end())});
    };
    // The core module is a runtime dependency even for scenes without plugins.
    if (!embed("wasm/frame-core.wasm")) return false;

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

    // Embed ONLY plugins actually used or declared by the scene (e.g. atomic from disk or detachable FRMP plugin:atomic block).
    auto jsonString = [](std::string_view text) {
        std::string escaped;
        constexpr char hex[] = "0123456789abcdef";
        for (unsigned char ch : text) {
            if (ch == '"' || ch == '\\') { escaped.push_back('\\'); escaped.push_back(static_cast<char>(ch)); }
            else if (ch < 32 || ch == '<' || ch == '&' || ch == '>') {
                escaped += "\\u00"; escaped.push_back(hex[ch >> 4]); escaped.push_back(hex[ch & 15]);
            } else escaped.push_back(static_cast<char>(ch));
        }
        return escaped;
    };
    auto extractTopJsonString = [](std::string_view json, std::string_view key, std::string& outVal) -> bool {
        outVal.clear();
        const std::string needle = "\"" + std::string(key) + "\"";
        size_t p = json.find(needle);
        if (p == std::string_view::npos) return false;
        p += needle.size();
        while (p < json.size() && std::isspace(static_cast<unsigned char>(json[p]))) ++p;
        if (p >= json.size() || json[p] != ':') return false;
        ++p;
        while (p < json.size() && std::isspace(static_cast<unsigned char>(json[p]))) ++p;
        if (p >= json.size() || json[p] != '"') return false;
        ++p;
        while (p < json.size()) {
            const char ch = json[p++];
            if (ch == '"') return true;
            if (ch == '\\' && p < json.size()) { outVal.push_back(json[p++]); continue; }
            outVal.push_back(ch);
        }
        return false;
    };
    auto extractJsonStringArray = [](std::string_view json, std::string_view key, std::vector<std::string>& outArr) {
        outArr.clear();
        const std::string needle = "\"" + std::string(key) + "\"";
        size_t p = json.find(needle);
        if (p == std::string_view::npos) return;
        p += needle.size();
        while (p < json.size() && std::isspace(static_cast<unsigned char>(json[p]))) ++p;
        if (p >= json.size() || json[p] != ':') return;
        ++p;
        while (p < json.size() && std::isspace(static_cast<unsigned char>(json[p]))) ++p;
        if (p >= json.size() || json[p] != '[') return;
        ++p;
        while (p < json.size()) {
            while (p < json.size() && (std::isspace(static_cast<unsigned char>(json[p])) || json[p] == ',')) ++p;
            if (p >= json.size() || json[p] == ']') break;
            if (json[p] != '"') break;
            ++p;
            std::string item;
            while (p < json.size() && json[p] != '"') {
                if (json[p] == '\\' && p + 1u < json.size()) ++p;
                item.push_back(json[p++]);
            }
            if (p < json.size() && json[p] == '"') { ++p; outArr.push_back(std::move(item)); }
        }
    };

    std::vector<std::string> neededPlugins = usage.usedPlugins;
    for (const auto& dp : usage.declaredPlugins) {
        if (std::find(neededPlugins.begin(), neededPlugins.end(), dp) == neededPlugins.end()) {
            neededPlugins.push_back(dp);
        }
    }
    std::sort(neededPlugins.begin(), neededPlugins.end());

    std::ostringstream pluginIndexOss, pluginIconsOss;
    pluginIndexOss << '[';
    pluginIconsOss << '[';
    bool firstPlug = true;
    for (const std::string& pid : neededPlugins) {
        const bool validPid = !pid.empty() && pid.size() <= 128u &&
                              ((pid[0] >= 'a' && pid[0] <= 'z') || (pid[0] >= '0' && pid[0] <= '9')) &&
                              std::all_of(pid.begin(), pid.end(), [](char c) {
                                  return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
                              });
        if (!validPid) return fail("Used Player plugin resources are unavailable: " + pid);
        const std::string manifestRel = "plugins/" + pid + "/plugin.json";
        std::vector<u8> manifestBytes;
        if (!readResourceBytes(pathFromUtf8(manifestRel), manifestBytes) || manifestBytes.empty()) {
            return fail("Used Player plugin resources are unavailable to the native exporter: " + pid);
        }
        const std::string_view mJson(reinterpret_cast<const char*>(manifestBytes.data()), manifestBytes.size());
        std::string pName, pModule, pIcon;
        if (!extractTopJsonString(mJson, "name", pName) || pName.empty()) pName = pid;
        if (!extractTopJsonString(mJson, "module", pModule) || pModule.empty()) {
            return fail("Invalid Player plugin manifest (missing module): " + pid);
        }
        if (!extractTopJsonString(mJson, "icon", pIcon) || pIcon.empty()) {
            return fail("Invalid Player plugin manifest (missing icon): " + pid);
        }
        if (!embed(manifestRel)) return false;
        if (!embed("plugins/" + pid + "/" + pModule)) return false;
        if (!embed("plugins/" + pid + "/" + pIcon)) return false;
        std::vector<std::string> extraAssets;
        extractJsonStringArray(mJson, "assets", extraAssets);
        for (const std::string& assetRel : extraAssets) {
            if (!embed("plugins/" + pid + "/" + assetRel)) return false;
        }
        if (!firstPlug) { pluginIndexOss << ','; pluginIconsOss << ','; }
        firstPlug = false;
        pluginIndexOss << '"' << jsonString(pid + "/plugin.json") << '"';
        pluginIconsOss << "{\"id\":\"" << jsonString(pid)
                       << "\",\"name\":\"" << jsonString(pName)
                       << "\",\"icon\":\"" << jsonString(pid + "/" + pIcon) << "\"}";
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
    std::ostringstream metadata;
    metadata << "{\"name\":\"" << jsonString(sceneName)
             << "\",\"sourceURL\":\"https://frame.local/index.html\",\"links\":null,\"files\":[";
    for (size_t i = 0; i < blobs.size(); ++i) {
        if (i) metadata << ',';
        metadata << "{\"path\":";
        if (i == 0) metadata << "null";
        else metadata << '"' << jsonString(blobs[i].path) << '"';
        metadata << ",\"type\":\"" << blobs[i].mime << "\",\"size\":" << blobs[i].data.size() << '}';
    }
    metadata << "]}";
                static constexpr const char* kPolicy =
                    "default-src 'none'; script-src 'unsafe-inline' 'unsafe-eval' blob: data:; "
                    "style-src 'unsafe-inline' blob: data:; img-src blob: data:; font-src blob: data:; "
                    "media-src blob: data:; connect-src blob: data:; worker-src blob: data:; "
                    "frame-src blob: data:; base-uri 'none'; object-src 'none'; form-action 'none'";
                static constexpr const char* kBootJs =
                    "(function(){"
                    "const manifest=document.getElementById('frame-player-manifest'),info=JSON.parse(manifest.textContent),"
                    "parts=info.files.map(()=>[]),urls=new Map(),files=new Map(),base=new URL('.',location.href),original=new URL('.',info.sourceURL);"
                    "function canonical(path){return decodeURIComponent(path).split('/').map(p=>encodeURIComponent(p).replace(/[!'()*]/g,c=>'%'+c.charCodeAt(0).toString(16).toUpperCase())).join('/');}"
                    "function key(value){const raw=String(value),url=new URL(raw,base);"
                    "for(const root of [base,original])if(url.origin===root.origin&&url.pathname.startsWith(root.pathname))return canonical(url.pathname.slice(root.pathname.length))+url.search;"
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
    out << source.substr(0, startAt + 1)
        << "\n<meta charset=\"utf-8\">\n<meta name=\"frame-player\" content=\"1\">\n"
        << "<meta http-equiv=\"Content-Security-Policy\" content=\"" << kPolicy << "\">\n"
        << "<link rel=\"icon\" href=\"data:,\">\n<script id=\"frame-player-manifest\" type=\"application/json\">"
        << metadata.str() << "</script>\n";
    constexpr size_t blockBytes = 192u * 1024u;
    for (size_t i = 0; i < blobs.size(); ++i) {
        const auto& data = blobs[i].data;
        for (size_t offset = 0; offset < data.size(); offset += blockBytes) {
            const size_t size = std::min(blockBytes, data.size() - offset);
            out << "<script type=\"application/octet-stream\" data-frame-player-bytes=\"" << i << "\">"
                << encodeBase64(std::span<const u8>(data.data() + offset, size)) << "</script>\n";
        }
    }
    out << "<script>" << kBootJs << "</script>\n" << cleanHead << source.substr(headEnd);
    const std::string result = out.str();
    outBytes.assign(result.begin(), result.end());
    return true;
#if defined(__cpp_exceptions)
    } catch (const std::exception& e) { return fail(std::string("HTML Player export failed: ") + e.what()); }
#endif
#endif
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
        if (!exportSceneToHtmlPlayerBytes(scene, meshes, out, pathToUtf8(path.stem()), nullptr, outError)) return false;
        return writeFileBytes(path, out, outError);
    }
    if (outError) *outError = "Unsupported export format: " + ext;
    return false;
}

} // namespace frame::io

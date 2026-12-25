#include "io/mesh_io.hpp"
#include "core/utf8_path.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <fstream>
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
    if (ext.empty() || ext.size() > 8 || ext.find_first_not_of(".abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") != std::string::npos) ext = ".bin";
    return pathToUtf8(pathFromUtf8(std::string(mtlName)).stem()) + "_texture_" + std::to_string(index) + ext;
}

constexpr const char* objMapKeys[kMapSlotCount] = {"map_Kd", "map_d", "map_Ke", "map_ORM", "map_Pr", "map_Pm", "norm", "map_AO"};

bool readFileAllBytes(const std::filesystem::path& path, std::vector<u8>& out, std::string* err) {
    const bool success = checkedImport([&]() -> bool {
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
    const u64 byteCount = static_cast<u64>(static_cast<std::streamoff>(sz));
    if (byteCount > std::numeric_limits<size_t>::max() ||
        byteCount > static_cast<u64>(std::numeric_limits<std::streamsize>::max()) ||
        byteCount > out.max_size()) {
        if (err) *err = "File size exceeds addressable storage";
        return false;
    }
    out.resize(static_cast<size_t>(byteCount));
    f.seekg(0, std::ios::beg);
    if (byteCount > 0 && !f.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()))) {
        if (err) *err = "Truncated file read";
        out.clear();
        return false;
    }
    return true;
    }, err);
    if (!success) out.clear();
    return success;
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
        curMat.uid = nextImportGuid();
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
        } else if (hasCur) {
            for (u32 slot = 0; slot < kMapSlotCount; ++slot) {
                if (tok != objMapKeys[slot] && !(slot == kMapNormal && (tok == "map_Bump" || tok == "bump"))) continue;
                std::string rel;
                std::getline(iss >> std::ws, rel);
                while (!rel.empty() && (rel.back() == '\r' || rel.back() == ' ')) rel.pop_back();
                // A plain map path is lossless; unsupported MTL map options are not filenames.
                if (rel.empty() || rel.front() == '-') break;
                if (rel.size() >= 2 && rel.front() == '"' && rel.back() == '"') rel = rel.substr(1, rel.size() - 2);
                TextureAssetRecord asset{};
                asset.uid = nextImportGuid();
                asset.path = rel;
                // A missing external image is still an authored map reference.
                // Keep its URI and binding, while available companions inside the MTL
                // directory become bytes-backed assets independent of the MTL location.
                std::filesystem::path safeMapPath;
                if (!resolveSafeRelativePath(mtlPath.parent_path(), rel, safeMapPath) ||
                    !readFileAllBytes(safeMapPath, asset.encodedBytes, nullptr))
                    asset.encodedBytes.clear();
                const u32 ai = scene.addTextureAsset(std::move(asset));
                curMat.mapAssets[slot] = ai;
                curMat.mapGuids[slot] = scene.textureAssets()[ai].uid;
                break;
            }
        }
    }
    flush();
    return true;
}

} // namespace

// =============================================================================
// STL Import / Export
// =============================================================================

bool decodeStlGeometry(std::span<const u8> bytes, f64 mmToSceneScale, StlPolicy policy,
                       std::vector<Vec3f>& positions, std::vector<u32>& indices, std::string* outError) {
    positions.clear();
    indices.clear();
    const bool strict = policy == StlPolicy::CompleteFile;
    if (!std::isfinite(mmToSceneScale)) { if (outError) *outError = "Non-finite STL scale"; return false; }
    if (bytes.size() < 15) {
        if (outError) *outError = "STL file is too short.";
        return false;
    }

    // Binary STL check: exact size match (84 + triCount * 50), or padded binary when header is not ASCII `solid ... facet`
    auto looksLikeAsciiStlHeader = [](std::span<const u8> b) -> bool {
        const size_t n = std::min<size_t>(256u, b.size());
        auto isWs = [](u8 c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f'; };
        auto isWord = [](u8 c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
        };
        auto ieq = [&](size_t pos, const char* lit, size_t len) {
            if (pos + len > n) return false;
            for (size_t i = 0; i < len; ++i) {
                u8 c = b[pos + i];
                if (c >= 'A' && c <= 'Z') c = static_cast<u8>(c + 32u);
                if (c != static_cast<u8>(lit[i])) return false;
            }
            return true;
        };
        size_t i = 0u;
        while (i < n && isWs(b[i])) ++i;
        if (!ieq(i, "solid", 5u) || (i + 5u < n && isWord(b[i + 5u]))) return false;
        for (size_t j = i + 5u; j + 5u <= n; ++j) {
            if (!isWord(b[j - 1u]) && ieq(j, "facet", 5u) && (j + 5u == n || !isWord(b[j + 5u]))) return true;
        }
        return false;
    };

    bool isBinary = false;
    u32 binaryTriCount = 0;
    if (bytes.size() >= 84) {
        std::memcpy(&binaryTriCount, bytes.data() + 80, 4);
        const u64 expected = 84ull + static_cast<u64>(binaryTriCount) * 50ull;
        if (expected == bytes.size()) {
            isBinary = true;
        } else if (binaryTriCount > 0 && expected < bytes.size() && !looksLikeAsciiStlHeader(bytes)) {
            isBinary = true;
        }
    }

    if (isBinary && !binaryTriCount) {
        if (outError) *outError = "STL contains no triangles.";
        return false;
    }
    // Flat open-addressed Float32 bit-exact weld table (zero per-vertex heap node allocations)
    struct FlatPosWeldTable {
        std::vector<u32> slots; // 0 = empty, else vertIndex + 1
        size_t mask = 0;

        void init(size_t expectedVerts) {
            size_t cap = 64u;
            const size_t target = std::max<size_t>(64u, expectedVerts * 2u);
            while (cap < target) cap <<= 1u;
            slots.assign(cap, 0u);
            mask = cap - 1u;
        }

        static u32 hashBits(u32 x, u32 y, u32 z) {
            u32 h = (x * 0x8da6b343u) ^ (y * 0xd8163841u) ^ (z * 0xcb1ab31fu);
            h = (h ^ (h >> 16)) * 0x85ebca6bu;
            return h ^ (h >> 13);
        }

        void grow(const std::vector<Vec3f>& positions) {
            const size_t newCap = slots.empty() ? 64u : (slots.size() * 2u);
            slots.assign(newCap, 0u);
            mask = newCap - 1u;
            for (u32 idx = 0; idx < static_cast<u32>(positions.size()); ++idx) {
                const ExactVec3Key k = makeExactPosKey(positions[idx]);
                size_t s = hashBits(k.x, k.y, k.z) & mask;
                while (slots[s] != 0u) s = (s + 1u) & mask;
                slots[s] = idx + 1u;
            }
        }

        u32 findOrInsert(Vec3f p, std::vector<Vec3f>& positions) {
            if (p.x == 0.0f) p.x = 0.0f;
            if (p.y == 0.0f) p.y = 0.0f;
            if (p.z == 0.0f) p.z = 0.0f;
            if ((positions.size() + 1u) * 10u >= slots.size() * 7u) {
                grow(positions);
            }
            const auto k = makeExactPosKey(p);
            size_t s = hashBits(k.x, k.y, k.z) & mask;
            while (true) {
                const u32 entry = slots[s];
                if (entry == 0u) {
                    const u32 id = static_cast<u32>(positions.size());
                    positions.push_back(p);
                    slots[s] = id + 1u;
                    return id;
                }
                const u32 idx = entry - 1u;
                const auto cur = makeExactPosKey(positions[idx]);
                if (cur == k) return idx;
                s = (s + 1u) & mask;
            }
        }
    } vertWeld;
    vertWeld.init(isBinary ? binaryTriCount : 256u);

    auto addWeldedVert = [&](f32 sx, f32 sy, f32 sz) -> u32 {
        // Frame contract: STL Z-up -> Frame Y-up: (x, y, z)_stl -> (x, z, -y)_frame
        Vec3f p{};
        if (positions.size() >= kInvalidU32) return kInvalidU32;
        if (mmToSceneScale == 1.0) p = {sx, sz, -sy};
        else if (!scaledPosition(sx, sz, -sy, mmToSceneScale, p)) return kInvalidU32;
        return vertWeld.findOrInsert(p, positions);
    };

    if (isBinary) {
        positions.reserve(binaryTriCount);
        indices.reserve(static_cast<size_t>(binaryTriCount) * 3u);
        const u8* ptr = bytes.data() + 84;
        for (u32 t = 0; t < binaryTriCount; ++t) {
            // Skip 12-byte STL stored normal (Frame contract: stored STL normals are not authoritative!)
            f32 v[9]{};
            std::memcpy(v, ptr + 12, 36);
            ptr += 50;
            bool finite = true;
            for (f32 f : v) if (!std::isfinite(f)) { finite = false; break; }
            if (!finite) {
                // As in convertBinarySTL, small web imports skip a bad facet.
                if (!strict && binaryTriCount < 8192u) continue;
                if (outError) *outError = "STL contains a NaN or infinite coordinate.";
                return false;
            }
            const u32 i0 = addWeldedVert(v[0], v[1], v[2]);
            const u32 i1 = addWeldedVert(v[3], v[4], v[5]);
            const u32 i2 = addWeldedVert(v[6], v[7], v[8]);
            if (i0 == kInvalidU32 || i1 == kInvalidU32 || i2 == kInvalidU32) {
                if (outError) *outError = "STL coordinate or index exceeds storage range";
                return false;
            }
            if (strict && (i0 == i1 || i1 == i2 || i2 == i0)) continue;
            indices.push_back(i0);
            indices.push_back(i1);
            indices.push_back(i2);
        }
    } else if (strict) {
        // A facet is published only after its complete grammar has been read.
        std::istringstream iss(std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
        std::string tok, tail;
        auto token = [&](std::string_view expected) { return (iss >> tok) && tok == expected; };
        auto malformed = [&]() { if (outError) *outError = "Malformed or truncated ASCII STL"; return false; };
        bool haveSolid = false;
        while (iss >> tok) {
            if (tok != "solid") return malformed();
            haveSolid = true;
            std::getline(iss, tail);
            bool ended = false;
            while (iss >> tok) {
                if (tok == "endsolid") { std::getline(iss, tail); ended = true; break; }
                if (tok != "facet" || !token("normal")) return malformed();
                f64 nx, ny, nz;
                if (!(iss >> nx >> ny >> nz) || !token("outer") || !token("loop")) return malformed();
                u32 tri[3]{};
                for (u32 c = 0; c < 3; ++c) {
                    f32 x, y, z;
                    if (!token("vertex") || !(iss >> x >> y >> z) ||
                        !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return malformed();
                    tri[c] = addWeldedVert(x, y, z);
                    if (tri[c] == kInvalidU32) return malformed();
                }
                if (!token("endloop") || !token("endfacet")) return malformed();
                if (tri[0] != tri[1] && tri[1] != tri[2] && tri[0] != tri[2])
                    indices.insert(indices.end(), tri, tri + 3);
            }
            if (!ended) return malformed();
        }
        if (!haveSolid) return malformed();
    } else {
        // The PWA can recover unwrapped ASCII vertex triples. Match its decimal
        // grammar (including exponents) without copying the entire source.
        const auto ws = [](u8 c) { return c == ' ' || (c >= 9 && c <= 13); };
        const auto digit = [](u8 c) { return c >= '0' && c <= '9'; };
        const auto word = [&](u8 c) { return digit(c) || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_'; };
        const size_t n = bytes.size();
        auto number = [&](size_t& i, f32& value) {
            if (i >= n || !ws(bytes[i])) return false;
            while (i < n && ws(bytes[i])) ++i;
            const size_t start = i;
            if (i < n && (bytes[i] == '+' || bytes[i] == '-')) ++i;
            size_t before = i;
            while (i < n && digit(bytes[i])) ++i;
            bool any = i > before;
            if (i < n && bytes[i] == '.') {
                before = ++i;
                while (i < n && digit(bytes[i])) ++i;
                any |= i > before;
            }
            if (!any) return false;
            if (i < n && (bytes[i] == 'E' || bytes[i] == 'e')) {
                size_t end = i + 1;
                if (end < n && (bytes[end] == '+' || bytes[end] == '-')) ++end;
                if (end < n && digit(bytes[end])) {
                    while (end < n && digit(bytes[end])) ++end;
                    i = end;
                }
            }
            const auto* data = reinterpret_cast<const char*>(bytes.data() + start);
            const std::string token(data, i - start);
            value = static_cast<f32>(std::strtod(token.c_str(), nullptr));
            return true;
        };
        Vec3f tri[3]{};
        size_t count = 0;
        for (size_t pos = 0; pos + 6 < n; ++pos) {
            if (pos && word(bytes[pos - 1])) continue;
            size_t i = pos;
            for (char c : std::string_view("vertex")) {
                if ((bytes[i] | 32) != c) break;
                ++i;
            }
            auto& p = tri[count];
            if (i != pos + 6 || !number(i, p.x) || !number(i, p.y) || !number(i, p.z)) continue;
            pos = i - 1;
            if (++count != 3) continue;
            count = 0;
            bool finite = true;
            for (auto v : tri) finite &= std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
            if (!finite) continue;
            for (auto v : tri) {
                const auto id = addWeldedVert(v.x, v.y, v.z);
                if (id == kInvalidU32) { if (outError) *outError = "STL vertex out of range"; return false; }
                indices.push_back(id);
            }
        }
    }

    if (indices.size() < 3) {
        if (outError) *outError = isBinary ? "STL contains no valid triangles." : "Invalid STL: no valid triangles found.";
        return false;
    }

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
    if (!decodeStlGeometry(bytes, mmToSceneScale, StlPolicy::CompleteFile, cm.positions, cm.indices, outError)) return false;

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
    desc.colorRgba8  = packRgba8(186, 198, 214, 255);
    const EntityId eid = merge ? scene.createEntityWithUndo(desc, "Import STL") : scene.createEntity(desc);
    scene.evaluateHierarchy(jobs);

    outResult.importedEntities = 1;
    outResult.importedMeshes   = 1;
    outResult.rootEntities.push_back(eid);
    outResult.worldBounds = box;
    return true;
    }, outError);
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
    if (!scene.collectEvaluatedOccurrences(occs, false)) return false;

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

        auto toStlZUp = [&](const Vec3f& lp, Vec3f& outP) -> bool {
            const Vec3d wp = occ.world.transformPoint({lp.x, lp.y, lp.z}) * sceneToMmScale;
            if (!std::isfinite(wp.x) || !std::isfinite(wp.y) || !std::isfinite(wp.z)) return false;
            const f32 x = static_cast<f32>(wp.x);
            const f32 y = static_cast<f32>(-wp.z);
            const f32 z = static_cast<f32>(wp.y);
            if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return false;
            // Inverse of STL Z-up -> Frame Y-up: (x, y, z)_frame -> (x, -z, y)_stl
            outP = {x, y, z};
            return true;
        };

        for (size_t t = 0; t < tc; ++t) {
            const u32 i0 = m.indices[t * 3 + 0];
            const u32 i1 = m.indices[t * 3 + (flipWinding ? 2 : 1)];
            const u32 i2 = m.indices[t * 3 + (flipWinding ? 1 : 2)];
            if (i0 >= m.positions.size() || i1 >= m.positions.size() || i2 >= m.positions.size()) {
                outBytes.clear();
                return false;
            }
            Vec3f p0{}, p1{}, p2{};
            if (!toStlZUp(m.positions[i0], p0) ||
                !toStlZUp(m.positions[i1], p1) ||
                !toStlZUp(m.positions[i2], p2)) {
                outBytes.clear();
                return false;
            }
            Vec3f fn = normalize(cross(p1 - p0, p2 - p0));
            if (!std::isfinite(fn.x) || !std::isfinite(fn.y) || !std::isfinite(fn.z)) {
                outBytes.clear();
                return false;
            }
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

static bool importObjBytesImpl(std::span<const u8> bytes,
                    const std::string& baseName,
                    const std::filesystem::path& searchDir,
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

    if (!std::isfinite(mmToSceneScale)) { if (outError) *outError = "Non-finite OBJ scale"; return false; }
    auto malformed = [&](const char* reason) { if (outError) *outError = reason; return false; };
    std::vector<std::filesystem::path> mtlPaths;
    size_t normalCount = 0;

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
            // Validate before narrowing: size_t is only 32 bits in WASM.
            if (static_cast<u64>(raw) > count) return kInvalidU32;
            return static_cast<u32>(raw - 1);
        }
        if (raw < 0) {
            const i64 idx = static_cast<i64>(count) + raw;
            return (idx >= 0 && static_cast<size_t>(idx) < count) ? static_cast<u32>(idx) : kInvalidU32;
        }
        return kInvalidU32;
    };

    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        // Wavefront exporters such as Rhino split long faces with an explicit
        // backslash-newline. Validate the complete logical record together.
        auto stripContinuation = [](std::string& part) {
            const size_t last = part.find_last_not_of(" \t\r");
            if (last == std::string::npos || part[last] != '\\' || part.find('#') != std::string::npos) return false;
            part.resize(last);
            return true;
        };
        bool continued = stripContinuation(line);
        while (continued) {
            std::string continuation;
            if (!std::getline(stream, continuation)) return malformed("Truncated OBJ line continuation");
            if (!continuation.empty() && continuation.back() == '\r') continuation.pop_back();
            continued = stripContinuation(continuation);
            line.push_back(' ');
            line += continuation;
        }
        size_t first = line.find_first_not_of(" \t");
        if (first == std::string::npos || line[first] == '#') continue;

        std::istringstream iss(line.substr(first));
        std::string tok;
        iss >> tok;

        if (tok == "v") {
            f64 x = 0, y = 0, z = 0;
            if (!(iss >> x >> y >> z)) return malformed("Invalid OBJ vertex");
            Vec3f p{};
            if (!scaledPosition(x, y, z, mmToSceneScale, p) || allPos.size() >= kInvalidU32) return malformed("OBJ vertex exceeds finite storage range");
            allPos.push_back(p);
        } else if (tok == "vt") {
            f32 u = 0, v = 0;
            if (!(iss >> u)) return malformed("Invalid OBJ texture coordinate");
            iss >> std::ws;
            if (iss.peek() != std::char_traits<char>::eof() && iss.peek() != '#' && !(iss >> v)) return malformed("Invalid OBJ texture coordinate");
            if (!std::isfinite(u) || !std::isfinite(v) || allUv.size() >= kInvalidU32) return malformed("Non-finite OBJ texture coordinate");
            allUv.push_back({u, 1.0f - v});
        } else if (tok == "vn") {
            f64 x, y, z;
            if (!(iss >> x >> y >> z) || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || normalCount >= kInvalidU32) return malformed("Invalid OBJ normal");
            ++normalCount;
        } else if (tok == "mtllib" && !searchDir.empty()) {
#ifndef __EMSCRIPTEN__
            std::string mtlRel;
            std::getline(iss >> std::ws, mtlRel);
            while (!mtlRel.empty() && (mtlRel.back() == '\r' || mtlRel.back() == ' ')) mtlRel.pop_back();
            if (mtlRel.size() >= 2 && mtlRel.front() == '"' && mtlRel.back() == '"') {
                mtlRel = mtlRel.substr(1, mtlRel.size() - 2);
            }
            std::filesystem::path safeMtl;
            if (!mtlRel.empty() && resolveSafeRelativePath(searchDir, mtlRel, safeMtl)) {
                mtlPaths.push_back(std::move(safeMtl));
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
                if (!corner.empty() && corner[0] == '#') break;
                auto parseIndex = [](std::string_view v, i64& out) {
                    if (!v.empty() && v.front() == '+') v.remove_prefix(1);
                    if (v.empty()) return false;
                    const auto r = std::from_chars(v.data(), v.data()+v.size(), out);
                    return r.ec == std::errc{} && r.ptr == v.data()+v.size() && out != 0;
                };
                i64 vi = 0, ti = 0, ni = 0;
                const size_t s1 = corner.find('/');
                const size_t s2 = s1 == std::string::npos ? std::string::npos : corner.find('/', s1 + 1);
                if (!parseIndex(std::string_view(corner).substr(0, s1), vi)) return malformed("Invalid OBJ vertex index");
                u32 rt = kInvalidU32;
                if (s1 != std::string::npos) {
                    const auto uv = std::string_view(corner).substr(s1 + 1, s2 == std::string::npos ? s2 : s2-s1-1);
                    if (!uv.empty()) {
                        if (!parseIndex(uv, ti) || (rt = resolveIndex(ti, allUv.size())) == kInvalidU32) return malformed("OBJ UV index out of range");
                    } else if (s2 == std::string::npos) return malformed("Incomplete OBJ corner");
                    // Some exporters spell absent optional fields as v// or
                    // v/vt/. Only a supplied normal index needs a record.
                    if (s2 != std::string::npos && s2 + 1 < corner.size() &&
                        (!parseIndex(std::string_view(corner).substr(s2+1), ni) || resolveIndex(ni, normalCount) == kInvalidU32))
                        return malformed("OBJ normal index out of range");
                }
                const u32 rp = resolveIndex(vi, allPos.size());
                if (rp == kInvalidU32) return malformed("OBJ vertex index out of range");
                polyP.push_back(rp);
                polyT.push_back(rt);
            }
            if (polyP.size() < 3) return malformed("OBJ face has fewer than three corners");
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

    if (std::none_of(parts.begin(), parts.end(), [](const ObjPart& p) { return p.posIdx.size() >= 3; }))
        return malformed("OBJ contains no valid geometry");
    // Parsing/validation above never mutates the loaded document.
    if (!merge) { scene.clear(); meshes.clear(); }
    const size_t texBefore  = merge ? scene.textureAssets().size() : 0u;
    const size_t matsBefore = merge ? scene.materials().size() : 0u;
    for (const auto& path : mtlPaths) parseMtlFile(path, scene, matByName, addedMats);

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
        if (!importObjBytesImpl(bytes, baseName, searchDir, staged, importedMeshes, jobs,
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
    if (!scene.collectEvaluatedOccurrences(occs, false)) return false;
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

    auto sanitizeDirectiveToken = [](std::string_view raw) -> std::string {
        std::string out;
        out.reserve(raw.size());
        for (char c : raw) {
            const unsigned char uc = static_cast<unsigned char>(c);
            out.push_back((uc < 0x20u || uc == 0x7Fu) ? '_' : c);
        }
        return out;
    };

    std::ostringstream obj;
    obj << std::setprecision(std::numeric_limits<f64>::max_digits10);
    obj << "# Frame Native OBJ Export (mm)\n";
    if (!mtlFileName.empty()) obj << "mtllib " << sanitizeDirectiveToken(mtlFileName) << "\n";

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
                    if (!path.empty()) mtl << objMapKeys[slot] << ' ' << sanitizeDirectiveToken(path) << "\n";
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
            if (!writeFileAllBytes(path.parent_path() / pathFromUtf8(objTextureName(asset, ai, pathToUtf8(mtlPath.filename()))), asset.encodedBytes, outError)) return false;
        }
        if (!writeFileAllBytes(mtlPath, {reinterpret_cast<const u8*>(mtlText.data()), mtlText.size()}, outError)) return false;
    }
    return writeFileAllBytes(path, {reinterpret_cast<const u8*>(objText.data()), objText.size()}, outError);
}

} // namespace frame::io

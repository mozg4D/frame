#include "frame_wasm_abi.hpp"

#include "core/job_system.hpp"
#include "geometry/canonical_mesh.hpp"
#include "geometry/mesh_boolean.hpp"
#include "io/extra_io.hpp"
#include "io/gltf_io.hpp"
#include "io/gzip_codec.hpp"
#include "io/hash_codec.hpp"
#include "io/mesh_io.hpp"
#include "io/step_io.hpp"
#include "scene/scene_store.hpp"

#include <cmath>
#include <cstring>
#include <memory>
#include <limits>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#include <emscripten/heap.h>
#define FRAME_WASM_EXPORT extern "C" EMSCRIPTEN_KEEPALIVE
#else
#define FRAME_WASM_EXPORT extern "C"
#endif

namespace frame::wasm_abi {

namespace {

struct FlatSceneSlot {
    SceneStore                   scene;
    std::vector<CanonicalMesh>   meshes;
    std::vector<WasmMeshHeader>  meshHeaders;
    WasmFlatSceneHeader          header{};
};

uint32_t gNextSceneHandle = 1u;
std::unordered_map<uint32_t, std::unique_ptr<FlatSceneSlot>> gScenes;

inline uint32_t ptrToU32(const void* p) {
    return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(p));
}

bool validInputBytes(const void* p, size_t size) {
    if (!p) return size == 0;
#ifdef __EMSCRIPTEN__
    const uintptr_t start = reinterpret_cast<uintptr_t>(p);
    const size_t heapSize = emscripten_get_heap_size();
    return start <= heapSize && size <= heapSize - start;
#else
    return size <= UINTPTR_MAX - reinterpret_cast<uintptr_t>(p);
#endif
}

bool importFormatIntoScene(uint32_t fmt, std::span<const u8> bytes, double mmScale,
                           SceneStore& scene, std::vector<CanonicalMesh>& meshes,
                           JobSystem& jobs, WasmFlatSceneHeader& outMeta, std::string& err) {
    outMeta = WasmFlatSceneHeader{};
    const f64 s = mmScale > 0.0 ? mmScale : 0.001;

    if (fmt == kFormatHash) {
        hash::HashDocument doc{};
        if (!hash::decodeHashBytes(bytes, doc, &err)) return false;
        hash::HashImportResult res{};
        if (!hash::importHashToScene(doc, scene, meshes, jobs, res, s, nullptr)) {
            err = "HASH scene import failed";
            return false;
        }
        outMeta.entityCount       = scene.count();
        outMeta.meshCount         = static_cast<uint32_t>(meshes.size());
        outMeta.materialCount     = static_cast<uint32_t>(scene.materials().size());
        outMeta.assetCount        = res.importedAssets;
        outMeta.evaluatedSplines  = res.evaluatedSplines;
        outMeta.importedFaceMasks = res.importedFaceMasks;
        outMeta.boundsMin[0] = res.worldBounds.min.x; outMeta.boundsMin[1] = res.worldBounds.min.y; outMeta.boundsMin[2] = res.worldBounds.min.z;
        outMeta.boundsMax[0] = res.worldBounds.max.x; outMeta.boundsMax[1] = res.worldBounds.max.y; outMeta.boundsMax[2] = res.worldBounds.max.z;
        return true;
    }

    io::MeshImportResult mr{};
    bool ok = false;
    switch (fmt) {
    case kFormatStl:  ok = io::importStlBytes(bytes, "Import", scene, meshes, jobs, mr, false, s, &err); break;
    case kFormatObj:  ok = io::importObjBytes(bytes, "Import", {}, scene, meshes, jobs, mr, false, s, &err); break;
    case kFormatGlb:  ok = io::importGlbBytes(bytes, "Import", scene, meshes, jobs, mr, false, &err); break;
    case kFormatStep: ok = io::importStepBytes(bytes, "Import", scene, meshes, jobs, mr, false, &err); break;
    case kFormatPly:  ok = io::importPlyBytes(bytes, "Import", scene, meshes, jobs, mr, false, s, &err); break;
    case kFormatVtk:  ok = io::importVtkBytes(bytes, "Import", scene, meshes, jobs, mr, false, s, &err); break;
    case kFormat3mf:  ok = io::import3mfBytes(bytes, "Import", scene, meshes, jobs, mr, false, s, &err); break;
    case kFormatSvg:  ok = io::importSvgBytes(bytes, "Import", scene, jobs, mr, false, s, &err); break;
    case kFormatDxf:  ok = io::importDxfBytes(bytes, "Import", scene, meshes, jobs, mr, false, s, &err); break;
    default:
        err = "Unsupported import format ID";
        return false;
    }
    if (!ok) return false;

    outMeta.entityCount   = scene.count();
    outMeta.meshCount     = static_cast<uint32_t>(meshes.size());
    outMeta.materialCount = static_cast<uint32_t>(scene.materials().size());
    outMeta.assetCount    = mr.importedAssets;
    outMeta.boundsMin[0] = mr.worldBounds.min.x; outMeta.boundsMin[1] = mr.worldBounds.min.y; outMeta.boundsMin[2] = mr.worldBounds.min.z;
    outMeta.boundsMax[0] = mr.worldBounds.max.x; outMeta.boundsMax[1] = mr.worldBounds.max.y; outMeta.boundsMax[2] = mr.worldBounds.max.z;
    return true;
}

bool exportSceneToFormat(uint32_t fmt, const SceneStore& scene, std::span<const CanonicalMesh> meshes,
                         double sceneToMmScale, std::vector<u8>& outBytes, std::string& err) {
    const f64 s = sceneToMmScale > 0.0 ? sceneToMmScale : 1000.0;
    outBytes.clear();
    switch (fmt) {
    case kFormatHash: return hash::exportSceneToHash(scene, meshes, outBytes, s, true, nullptr);
    case kFormatStl:  return io::exportSceneToStlBytes(scene, meshes, outBytes, s);
    case kFormatObj: {
        std::string objText;
        if (!io::exportSceneToObjText(scene, meshes, objText, nullptr, "", s)) return false;
        outBytes.assign(objText.begin(), objText.end());
        return true;
    }
    case kFormatGlb:  return io::exportSceneToGlbBytes(scene, meshes, outBytes);
    case kFormatStep: return io::exportSceneToStepBytes(scene, meshes, outBytes, s);
    case kFormatPly:  return io::exportSceneToPlyBytes(scene, meshes, outBytes, true, s);
    case kFormatVtk:  return io::exportSceneToVtkBytes(scene, meshes, outBytes, s);
    case kFormat3mf:  return io::exportSceneTo3mfBytes(scene, meshes, outBytes, s);
    case kFormatSvg:  return io::exportSceneToSvgBytes(scene, meshes, outBytes, s);
    case kFormatDxf:  return io::exportSceneToDxfBytes(scene, meshes, outBytes, s);
    case kFormatGltf: return io::exportSceneToGltfJsonBytes(scene, meshes, outBytes);
    default:
        err = "Unsupported export format ID";
        return false;
    }
}

} // namespace

} // namespace frame::wasm_abi

using namespace frame;
using namespace frame::wasm_abi;

// Universal in-memory converter across all 11 Frame formats (e.g. STEP -> HASH, HASH -> GLB, 3MF -> HASH)
FRAME_WASM_EXPORT uint32_t frame_wasm_io_convert(
    uint32_t srcFormat, const uint8_t* srcPtr, uint32_t srcLen,
    uint32_t dstFormat, double mmToSceneScale) {
    setLastError("");
    if (!srcPtr || srcLen == 0u) {
        setLastError("Empty input bytes");
        return 0u;
    }
    if (!validInputBytes(srcPtr, srcLen)) {
        setLastError("Out-of-bounds input bytes");
        return 0u;
    }
    if (!std::isfinite(mmToSceneScale)) {
        setLastError("Import scale must be finite");
        return 0u;
    }
    // Conversion is content-addressed. Normal editor imports still receive fresh
    // identities, and an existing HASH keeps its authored GUIDs unchanged.
    std::optional<io::ScopedImportIdentity> identity;
    if (srcFormat != kFormatHash) identity.emplace(srcFormat, std::span<const u8>(srcPtr, srcLen));
    JobSystem jobs(0);
    SceneStore scene;
    std::vector<CanonicalMesh> meshes;
    WasmFlatSceneHeader meta{};
    std::string err;
    const double s = mmToSceneScale > 0.0 ? mmToSceneScale : 0.001;
    if (!importFormatIntoScene(srcFormat, std::span<const u8>(srcPtr, srcLen), s, scene, meshes, jobs, meta, err)) {
        setLastError(err.empty() ? "Import failed" : err);
        return 0u;
    }
    scene.evaluateHierarchy(jobs);

    std::vector<u8> outBytes;
    if (!exportSceneToFormat(dstFormat, scene, meshes, 1.0 / s, outBytes, err)) {
        setLastError(err.empty() ? "Export failed" : err);
        return 0u;
    }
    return storeBytesResult(std::move(outBytes));
}

// Direct import into zero-copy flat scene memory (avoids re-encoding HASH when uploading straight to WebGPU!)
FRAME_WASM_EXPORT uint32_t frame_wasm_io_import_flat(
    uint32_t srcFormat, const uint8_t* srcPtr, uint32_t srcLen, double mmToSceneScale) {
    setLastError("");
    if (!srcPtr || srcLen == 0u) {
        setLastError("Empty input bytes");
        return 0u;
    }
    if (!validInputBytes(srcPtr, srcLen)) {
        setLastError("Out-of-bounds input bytes");
        return 0u;
    }
    if (!std::isfinite(mmToSceneScale)) {
        setLastError("Import scale must be finite");
        return 0u;
    }
    std::optional<io::ScopedImportIdentity> identity;
    if (srcFormat != kFormatHash) identity.emplace(srcFormat, std::span<const u8>(srcPtr, srcLen));
    auto slot = std::make_unique<FlatSceneSlot>();
    JobSystem jobs(0);
    std::string err;
    if (!importFormatIntoScene(srcFormat, std::span<const u8>(srcPtr, srcLen), mmToSceneScale,
                               slot->scene, slot->meshes, jobs, slot->header, err)) {
        setLastError(err.empty() ? "Import failed" : err);
        return 0u;
    }
    slot->scene.evaluateHierarchy(jobs);
    slot->meshHeaders.resize(slot->meshes.size());
    for (size_t i = 0; i < slot->meshes.size(); ++i) {
        CanonicalMesh& m = slot->meshes[i];
        if (m.normals.size() != m.positions.size()) m.computeCreaseNormals();
        m.recomputeBounds();
        WasmMeshHeader& h = slot->meshHeaders[i];
        h = WasmMeshHeader{};
        h.vertexCount     = static_cast<uint32_t>(m.positions.size());
        h.triCount        = static_cast<uint32_t>(m.indices.size() / 3u);
        h.posPtr          = m.positions.empty() ? 0u : ptrToU32(m.positions.data());
        h.normPtr         = m.normals.empty() ? 0u : ptrToU32(m.normals.data());
        h.uvPtr           = (m.uvs.size() == m.positions.size() && !m.uvs.empty()) ? ptrToU32(m.uvs.data()) : 0u;
        h.idxPtr          = m.indices.empty() ? 0u : ptrToU32(m.indices.data());
        h.triEdgeFlagsPtr = (m.triEdgeFlags.size() == h.triCount && !m.triEdgeFlags.empty()) ? ptrToU32(m.triEdgeFlags.data()) : 0u;
        h.triCellIdsPtr   = (m.triCellIds.size() == h.triCount && !m.triCellIds.empty()) ? ptrToU32(m.triCellIds.data()) : 0u;
        h.triMatIdsPtr    = (m.triMaterialIds.size() == h.triCount && !m.triMaterialIds.empty()) ? ptrToU32(m.triMaterialIds.data()) : 0u;
        h.flags           = (m.hasAuthoredUv ? 1u : 0u)
                          | (h.triEdgeFlagsPtr ? 2u : 0u)
                          | (h.triCellIdsPtr ? 4u : 0u)
                          | (h.triMatIdsPtr ? 8u : 0u);
        h.boundsMin[0] = m.bounds.min.x; h.boundsMin[1] = m.bounds.min.y; h.boundsMin[2] = m.bounds.min.z;
        h.boundsMax[0] = m.bounds.max.x; h.boundsMax[1] = m.bounds.max.y; h.boundsMax[2] = m.bounds.max.z;
        h.signedVolume = cad::computeSignedMeshVolume(m);
    }

    const uint32_t id = gNextSceneHandle++;
    gScenes.emplace(id, std::move(slot));
    return id;
}

FRAME_WASM_EXPORT const WasmFlatSceneHeader* frame_wasm_flat_scene_header(uint32_t sceneHandle) {
    auto it = gScenes.find(sceneHandle);
    return it != gScenes.end() ? &it->second->header : nullptr;
}

FRAME_WASM_EXPORT const WasmMeshHeader* frame_wasm_flat_scene_mesh(uint32_t sceneHandle, uint32_t meshIndex) {
    auto it = gScenes.find(sceneHandle);
    if (it == gScenes.end() || meshIndex >= it->second->meshHeaders.size()) return nullptr;
    return &it->second->meshHeaders[meshIndex];
}

FRAME_WASM_EXPORT void frame_wasm_flat_scene_free(uint32_t sceneHandle) {
    gScenes.erase(sceneHandle);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_hash_to_share_url(const uint8_t* hashPtr, uint32_t hashLen) {
    setLastError("");
    if (!hashPtr || hashLen == 0u || !validInputBytes(hashPtr, hashLen)) {
        setLastError("Empty HASH bytes");
        return 0u;
    }
    hash::HashDocument doc{};
    std::string err;
    if (!hash::decodeHashBytes(std::span<const u8>(hashPtr, hashLen), doc, &err)) {
        setLastError(err.empty() ? "HASH decode failed" : err);
        return 0u;
    }
    JobSystem jobs(0);
    SceneStore scene;
    std::vector<CanonicalMesh> meshes;
    hash::HashImportResult res{};
    if (!hash::importHashToScene(doc, scene, meshes, jobs, res, 0.001, nullptr)) {
        setLastError("HASH import failed");
        return 0u;
    }
    std::string url;
    if (!hash::encodeSceneToShareUrl(scene, meshes, url)) {
        setLastError("Share URL encode failed");
        return 0u;
    }
    std::vector<uint8_t> out(url.begin(), url.end());
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_share_url_to_hash(const uint8_t* urlPtr, uint32_t urlLen) {
    setLastError("");
    if (!urlPtr || urlLen == 0u || !validInputBytes(urlPtr, urlLen)) {
        setLastError("Empty Share URL");
        return 0u;
    }
    JobSystem jobs(0);
    SceneStore scene;
    std::vector<CanonicalMesh> meshes;
    hash::HashImportResult res{};
    std::string_view sv(reinterpret_cast<const char*>(urlPtr), urlLen);
    if (!hash::importShareUrlToScene(sv, scene, meshes, jobs, res, 0.001, nullptr)) {
        setLastError("Share URL decode failed");
        return 0u;
    }
    std::vector<u8> outBytes;
    if (!hash::exportSceneToHash(scene, meshes, outBytes, 1000.0, true, nullptr)) {
        setLastError("HASH encode failed");
        return 0u;
    }
    return storeBytesResult(std::move(outBytes));
}

// =============================================================================
// Fused HASH v1 Codec & RFC 1952 Gzip Accelerators (shared with Web FrameHash)
// =============================================================================

namespace {

inline bool isPrecompressedBytes(std::span<const u8> raw) {
    if (raw.size() < 12) return false;
    if (raw[0] == 0x89 && raw[1] == 0x50 && raw[2] == 0x4E && raw[3] == 0x47 &&
        raw[4] == 0x0D && raw[5] == 0x0A && raw[6] == 0x1A && raw[7] == 0x0A) return true; // PNG
    if (raw[0] == 0xFF && raw[1] == 0xD8 && raw[2] == 0xFF) return true; // JPEG
    if (raw[0] == 0x52 && raw[1] == 0x49 && raw[2] == 0x46 && raw[3] == 0x46 &&
        raw[8] == 0x57 && raw[9] == 0x45 && raw[10] == 0x42 && raw[11] == 0x50) return true; // WebP
    return false;
}

inline uint32_t hashTypeWidth(uint32_t t) {
    switch (t) {
    case 0: return 1u;  // Bytes
    case 3: return 4u;  // Uint32
    case 4: return 16u; // Ids
    case 5: return 4u;  // Float32
    case 6: return 8u;  // Float64
    case 7: return 1u;  // Text
    case 8: return 1u;  // Value
    default: return 0u;
    }
}

// Exact Web-parity restorePredict supporting optional checkFinite (bit0), trackMax (bit1), hasMaxExclusive (bit2)
bool restorePredictWebParity(std::span<const u8> encoded, uint32_t recordType,
                             uint32_t valFlags, uint32_t maxExclusive,
                             std::vector<u8>& out, int64_t* outMax, std::string& err) {
    out.clear();
    if (encoded.size() < 4) { err = "Truncated HASH prediction"; return false; }
    uint32_t n = 0;
    std::memcpy(&n, encoded.data(), 4);
    if (n > (std::numeric_limits<size_t>::max() - 4u) / 4u) {
        err = "HASH prediction exceeds addressable storage";
        return false;
    }

    if (recordType == 5u) { // Float32
        if (encoded.size() != 4u + static_cast<size_t>(n) * 4u) {
            err = "Invalid HASH Float32 prediction length";
            return false;
        }
        out.resize(static_cast<size_t>(n) * 4u);
        const size_t o0 = 4, o1 = 4 + n, o2 = 4 + n * 2, o3 = 4 + n * 3;
        const bool checkFinite = (valFlags & 1u) != 0u;
        uint32_t p0 = 0, p1 = 0, p2 = 0;
        uint32_t nonFinite = 0;
        uint32_t* dst = reinterpret_cast<uint32_t*>(out.data());
        uint32_t i = 0;
        const uint32_t limit = n >= 2u ? (n - 2u) : 0u;
        for (; i < limit; i += 3u) {
            p0 ^= static_cast<uint32_t>(encoded[o0 + i]) |
                  (static_cast<uint32_t>(encoded[o1 + i]) << 8) |
                  (static_cast<uint32_t>(encoded[o2 + i]) << 16) |
                  (static_cast<uint32_t>(encoded[o3 + i]) << 24);
            p1 ^= static_cast<uint32_t>(encoded[o0 + i + 1]) |
                  (static_cast<uint32_t>(encoded[o1 + i + 1]) << 8) |
                  (static_cast<uint32_t>(encoded[o2 + i + 1]) << 16) |
                  (static_cast<uint32_t>(encoded[o3 + i + 1]) << 24);
            p2 ^= static_cast<uint32_t>(encoded[o0 + i + 2]) |
                  (static_cast<uint32_t>(encoded[o1 + i + 2]) << 8) |
                  (static_cast<uint32_t>(encoded[o2 + i + 2]) << 16) |
                  (static_cast<uint32_t>(encoded[o3 + i + 2]) << 24);
            dst[i] = p0; dst[i + 1] = p1; dst[i + 2] = p2;
            if (checkFinite) {
                nonFinite |= static_cast<uint32_t>(((p0 & 0x7F800000u) == 0x7F800000u) |
                                                   ((p1 & 0x7F800000u) == 0x7F800000u) |
                                                   ((p2 & 0x7F800000u) == 0x7F800000u));
            }
        }
        uint32_t prev[3] = {p0, p1, p2};
        for (; i < n; ++i) {
            const uint32_t a = i % 3u;
            const uint32_t w = prev[a] ^ (static_cast<uint32_t>(encoded[o0 + i]) |
                                          (static_cast<uint32_t>(encoded[o1 + i]) << 8) |
                                          (static_cast<uint32_t>(encoded[o2 + i]) << 16) |
                                          (static_cast<uint32_t>(encoded[o3 + i]) << 24));
            prev[a] = w;
            dst[i] = w;
            if (checkFinite && (w & 0x7F800000u) == 0x7F800000u) nonFinite = 1u;
        }
        if (nonFinite) { err = "Invalid HASH geometry"; return false; }
        return true;
    }

    if (recordType == 3u) { // Uint32
        if (n > encoded.size() - 4u) { err = "Truncated HASH integer prediction"; return false; }
        out.resize(static_cast<size_t>(n) * 4u);
        uint32_t* dst = reinterpret_cast<uint32_t*>(out.data());
        const bool trackMax = (valFlags & 2u) != 0u;
        const bool hasCap   = (valFlags & 4u) != 0u;
        size_t at = 4u;
        const size_t len = encoded.size();
        uint32_t lastAnchor = 0, anchor = 0, phase = 0, maxV = 0, bad = 0;
        for (uint32_t i = 0; i < n; ++i) {
            if (at >= len) { err = "Truncated HASH integer prediction"; return false; }
            uint32_t b = encoded[at++];
            uint32_t z = b;
            if (b >= 128u) {
                if (at >= len) { err = "Truncated HASH integer prediction"; return false; }
                const uint32_t b1 = encoded[at++];
                if (b1 < 128u) {
                    if (b1 == 0u) { err = "Noncanonical HASH integer prediction"; return false; }
                    z = (b & 127u) | (b1 << 7);
                } else {
                    z = (b & 127u) | ((b1 & 127u) << 7);
                    bool done = false;
                    for (uint32_t k = 2u; k < 5u; ++k) {
                        if (at >= len) { err = "Truncated HASH integer prediction"; return false; }
                        const uint32_t bk = encoded[at++];
                        if (k == 4u && (bk & 0xF0u)) { err = "HASH integer prediction overflow"; return false; }
                        z |= (bk & 127u) << (k * 7u);
                        if (bk < 128u) {
                            if (bk == 0u) { err = "Noncanonical HASH integer prediction"; return false; }
                            done = true;
                            break;
                        }
                    }
                    if (!done) { err = "Invalid HASH integer prediction"; return false; }
                }
            }
            const uint32_t word = (phase ? anchor : lastAnchor) + ((z >> 1) ^ (~(z & 1u) + 1u));
            dst[i] = word;
            if (trackMax && word > maxV) maxV = word;
            if (hasCap && word >= maxExclusive) bad = 1u;
            if (phase == 0u) { anchor = lastAnchor = word; phase = 1u; }
            else if (phase == 1u) phase = 2u;
            else phase = 0u;
        }
        if (at != len) { err = "Trailing HASH integer prediction"; return false; }
        if (bad) { err = "Invalid HASH geometry"; return false; }
        if (trackMax && outMax) *outMax = n ? static_cast<int64_t>(maxV) : -1;
        return true;
    }

    err = "Unsupported HASH prediction type";
    return false;
}

} // namespace

FRAME_WASM_EXPORT uint32_t frame_wasm_gzip_compress(const uint8_t* rawPtr, uint32_t rawLen) {
    setLastError("");
    if (!validInputBytes(rawPtr, rawLen)) { setLastError("Invalid gzip input range"); return 0u; }
    std::vector<u8> out;
    if (!io::gzipCompress(std::span<const u8>(rawPtr, rawLen), out)) {
        setLastError("Gzip compression failed");
        return 0u;
    }
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_gzip_decompress(const uint8_t* gzPtr, uint32_t gzLen, uint32_t maxDecoded) {
    setLastError("");
    if (!validInputBytes(gzPtr, gzLen)) { setLastError("Invalid gzip input range"); return 0u; }
    std::vector<u8> out;
    std::string err;
    if (!io::gzipDecompress(std::span<const u8>(gzPtr, gzLen), out, static_cast<u64>(maxDecoded), &err)) {
        setLastError(err.empty() ? "Gzip decompression failed" : err);
        return 0u;
    }
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_hash_prepare_predict(const uint8_t* rawPtr, uint32_t rawLen, uint32_t recordType) {
    setLastError("");
    if (!validInputBytes(rawPtr, rawLen)) { setLastError("Invalid HASH input range"); return 0u; }
    std::vector<u8> out;
    if (!hash::preparePredict(std::span<const u8>(rawPtr, rawLen), static_cast<hash::RecordType>(recordType), out)) {
        setLastError("Unsupported or invalid HASH prediction input");
        return 0u;
    }
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_hash_restore_predict(
    const uint8_t* encPtr, uint32_t encLen, uint32_t recordType,
    uint32_t valFlags, uint32_t maxExclusive, int64_t* outMaxPtr) {
    setLastError("");
    if (!validInputBytes(encPtr, encLen) || (outMaxPtr && !validInputBytes(outMaxPtr, sizeof(*outMaxPtr)))) {
        setLastError("Invalid HASH prediction buffer range"); return 0u;
    }
    std::vector<u8> out;
    std::string err;
    if (!restorePredictWebParity(std::span<const u8>(encPtr, encLen), recordType, valFlags, maxExclusive, out, outMaxPtr, err)) {
        setLastError(err.empty() ? "HASH prediction restore failed" : err);
        return 0u;
    }
    return storeBytesResult(std::move(out));
}

// Fused HASH block decode: optional RFC1952 gunzip -> optional restorePredict -> finite/bounds/width checks.
// Returns bytesHandle on success, 0 on error (check frame_wasm_last_error_*).
FRAME_WASM_EXPORT uint32_t frame_wasm_hash_decode_block(
    const uint8_t* packedPtr, uint32_t packedLen,
    uint32_t recordType, uint32_t encodingFlags,
    uint32_t maxDecoded, uint32_t valFlags,
    uint32_t maxExclusive, int64_t* outMaxPtr) {
    setLastError("");
    if (!validInputBytes(packedPtr, packedLen) || (outMaxPtr && !validInputBytes(outMaxPtr, sizeof(*outMaxPtr)))) {
        setLastError("Invalid HASH decode buffer range"); return 0u;
    }
    const uint32_t width = hashTypeWidth(recordType);
    if (width == 0u) {
        setLastError("Unsupported HASH record type");
        return 0u;
    }
    const bool isZip     = (encodingFlags & hash::kFlagZip) != 0u;
    const bool isPredict = (encodingFlags & hash::kFlagPredict) != 0u;
    const uint64_t gunzipLimit = maxDecoded > 0u
        ? (isPredict ? (static_cast<uint64_t>(maxDecoded) * 2ull + 64ull) : static_cast<uint64_t>(maxDecoded))
        : 0ull;

    std::vector<u8> inflated;
    std::span<const u8> stage(packedPtr, packedLen);
    if (isZip) {
        std::string err;
        if (!io::gzipDecompress(stage, inflated, gunzipLimit, &err)) {
            setLastError(err.empty() ? "HASH record exceeds decoded limit" : err);
            return 0u;
        }
        stage = inflated;
    }

    std::vector<u8> out;
    if (isPredict) {
        std::string err;
        if (maxDecoded > 0u && stage.size() >= sizeof(uint32_t)) {
            uint32_t values = 0;
            std::memcpy(&values, stage.data(), sizeof(values));
            if (static_cast<uint64_t>(values) * 4u > maxDecoded) {
                setLastError("HASH decoded record limit"); return 0u;
            }
        }
        if (!restorePredictWebParity(stage, recordType, valFlags, maxExclusive, out, outMaxPtr, err)) {
            setLastError(err.empty() ? "HASH prediction restore failed" : err);
            return 0u;
        }
        if (maxDecoded > 0u && out.size() > maxDecoded) {
            setLastError("HASH decoded record limit");
            return 0u;
        }
        if ((out.size() % width) != 0u) {
            setLastError("Invalid HASH typed length");
            return 0u;
        }
        return storeBytesResult(std::move(out));
    }

    if (maxDecoded > 0u && stage.size() > maxDecoded) {
        setLastError("HASH decoded record limit");
        return 0u;
    }
    if ((stage.size() % width) != 0u) {
        setLastError("Invalid HASH typed length");
        return 0u;
    }

    if (isZip) {
        out = std::move(inflated);
    } else {
        out.assign(stage.begin(), stage.end());
    }

    const bool checkFinite = (valFlags & 1u) != 0u;
    const bool trackMax    = (valFlags & 2u) != 0u;
    const bool hasCap      = (valFlags & 4u) != 0u;
    if (checkFinite || trackMax || hasCap) {
        const size_t wc = out.size() / 4u;
        const uint32_t* words = reinterpret_cast<const uint32_t*>(out.data());
        uint32_t maxV = 0u;
        for (size_t i = 0; i < wc; ++i) {
            const uint32_t w = words[i];
            if (checkFinite && (w & 0x7F800000u) == 0x7F800000u) {
                setLastError("Invalid HASH geometry");
                return 0u;
            }
            if (trackMax && w > maxV) maxV = w;
            if (hasCap && w >= maxExclusive) {
                setLastError("Invalid HASH geometry");
                return 0u;
            }
        }
        if (trackMax && outMaxPtr) *outMaxPtr = wc ? static_cast<int64_t>(maxV) : -1;
    }
    return storeBytesResult(std::move(out));
}

// Fused HASH block encode: picks smallest among uncompressed, gzip(raw), and gzip(preparePredict(raw)).
// Writes winning encoding flags (0, ZIP=256, or ZIP|PREDICT=768) into *outFlagsPtr.
FRAME_WASM_EXPORT uint32_t frame_wasm_hash_encode_block(
    const uint8_t* rawPtr, uint32_t rawLen, uint32_t recordType, uint32_t* outFlagsPtr) {
    setLastError("");
    if (!validInputBytes(rawPtr, rawLen) || (outFlagsPtr && !validInputBytes(outFlagsPtr, sizeof(*outFlagsPtr)))) {
        setLastError("Invalid HASH encode buffer range"); return 0u;
    }
    std::span<const u8> raw(rawPtr, rawLen);
    uint32_t bestFlags = 0u;
    std::vector<u8> bestBytes;
    size_t bestSize = raw.size();

    const bool skipCompress = (raw.size() < 128u) || (recordType == 0u && isPrecompressedBytes(raw));
    if (!skipCompress) {
        std::vector<u8> gzRaw;
        if (io::gzipCompress(raw, gzRaw) && gzRaw.size() < bestSize) {
            bestSize = gzRaw.size();
            bestBytes = std::move(gzRaw);
            bestFlags = hash::kFlagZip;
        }
        if (recordType == 3u || recordType == 5u) {
            std::vector<u8> pred, gzPred;
            if (hash::preparePredict(raw, static_cast<hash::RecordType>(recordType), pred) &&
                io::gzipCompress(pred, gzPred) && gzPred.size() < bestSize) {
                bestSize = gzPred.size();
                bestBytes = std::move(gzPred);
                bestFlags = hash::kFlagZip | hash::kFlagPredict;
            }
        }
    }

    if (bestFlags == 0u) {
        bestBytes.assign(raw.begin(), raw.end());
    }
    if (outFlagsPtr) *outFlagsPtr = bestFlags;
    return storeBytesResult(std::move(bestBytes));
}

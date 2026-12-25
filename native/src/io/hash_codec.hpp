#pragma once

#include "core/job_system.hpp"
#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"
#include "geometry/spline_patch.hpp"
#include "scene/scene_store.hpp"
#include "scene/viewport_camera.hpp"

#include <array>
#include <cmath>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

namespace frame::hash {

// Canonical Frame HASH v1 record base types (matches index.html FrameHash.T exactly)
enum class RecordType : u16 {
    Bytes   = 0,
    Uint32  = 3,
    Ids     = 4,
    Float32 = 5,
    Float64 = 6,
    Text    = 7,
    Value   = 8,
};

constexpr u16 kFlagZip     = 256u;
constexpr u16 kFlagPredict = 512u;
constexpr u16 kFlagChunked = 1024u;
constexpr u32 kChunkBytes  = 1572864u; // 1.5 MiB

// All 26 canonical 128-bit XOR property keys (exact match to index.html FrameHash.K)
namespace K {
inline constexpr Guid128 spline     = Guid128::fromHexLiteral("60ff567f12db4fbea03cf36d8170f725");
inline constexpr Guid128 version    = Guid128::fromHexLiteral("630553d3ae7e273caf69b0142abbe596");
inline constexpr Guid128 all        = Guid128::fromHexLiteral("b8a4755d5309d591a5331571e7ec726f");
inline constexpr Guid128 type       = Guid128::fromHexLiteral("7f520c9eb59d464e8cb97745b94a0082");
inline constexpr Guid128 name       = Guid128::fromHexLiteral("a11b9816f756a800d1fcbc6a5f4a7ff1");
inline constexpr Guid128 parent     = Guid128::fromHexLiteral("cc401e4abe821287039fbd452905dcbd");
inline constexpr Guid128 flags      = Guid128::fromHexLiteral("e31b5e0613f7442ca57583cd3c2c4231");
inline constexpr Guid128 positions  = Guid128::fromHexLiteral("dbc9f1fb6ce11c3a310e012c48d1c08e");
inline constexpr Guid128 indices    = Guid128::fromHexLiteral("7191d6b8934c1d0fe9d738501a1cb3ea");
inline constexpr Guid128 camera     = Guid128::fromHexLiteral("e232a3221094350ce29ff0d8c1a7e26e");
inline constexpr Guid128 matrix     = Guid128::fromHexLiteral("c4a7409e07c753d0cb865587fc5852e1");
inline constexpr Guid128 pivot      = Guid128::fromHexLiteral("c65c7e6852bff6990eb3c19f31d5b745");
inline constexpr Guid128 units      = Guid128::fromHexLiteral("acf0aee8c0d8335dc09a04216227dfb1");
inline constexpr Guid128 zero       = Guid128::fromHexLiteral("00000000000000000000000000000000");
inline constexpr Guid128 materials  = Guid128::fromHexLiteral("67d164dbd101f5ca0db1add13beaeef7");
inline constexpr Guid128 assets     = Guid128::fromHexLiteral("749425fe251c3a91968b8650fd7cce4f");
inline constexpr Guid128 tags       = Guid128::fromHexLiteral("8661478063a177cfb0e5cda17d195267");
inline constexpr Guid128 parameters = Guid128::fromHexLiteral("e0da267de292f3ab1d79f94f29af87e7");
inline constexpr Guid128 maps       = Guid128::fromHexLiteral("de3d12e5d4132cd1def76275430be98b");
inline constexpr Guid128 path       = Guid128::fromHexLiteral("419e3c7b10852fc1416e551978b20b7d");
inline constexpr Guid128 image      = Guid128::fromHexLiteral("e6e0d442a151c3076d84b74d9f7051c3");
inline constexpr Guid128 material   = Guid128::fromHexLiteral("b8d7c9e881c4aa1855aa13e2d5352839");
inline constexpr Guid128 faces      = Guid128::fromHexLiteral("9b3809c5b3567cbc61b7590eec26ecc2");
inline constexpr Guid128 projection = Guid128::fromHexLiteral("8a8a6c569a2b820b3cbe45b497a0016c");
inline constexpr Guid128 uv         = Guid128::fromHexLiteral("3e64885f6f32cce52badd0c106a30cbb");
inline constexpr Guid128 light      = Guid128::fromHexLiteral("6d1e2923a88b638b178c6653fdb6eead");
} // namespace K

constexpr Guid128 address(Guid128 owner, Guid128 field) { return owner ^ field; }

// Consume authored rows directly. Hosts may pass a window of the list.
// Never traverse the tree or sort by GUID, parent or recycled handle here.
template<class ReadOwner>
bool writeOwnerIds(std::span<u8> wire, size_t count, ReadOwner readOwner) {
    if (wire.size() % 16 || wire.size() / 16 != count) return false;
    for (size_t i = 0; i < count; ++i) {
        const std::optional<Guid128> owner = readOwner(i);
        if (!owner) return false;
        owner->toWireBytes(wire.data() + i * 16);
    }
    return true;
}

// Structured binary FrameValue tree (RecordType::Value = 8, tags 0..14)
struct FrameValue {
    enum class Kind : u8 {
        Null = 0,
        Undefined = 1,
        Bool = 2,
        Int = 3,
        Double = 4,
        String = 5,
        Array = 6,
        Object = 7,
        TypedBytes = 8,
    };

    struct TypedPayload {
        u8              arrayKind = 0; // 0=u8,1=i8,2=u16,3=i16,4=u32,5=i32,6=f32,7=f64,8=u8c
        std::vector<u8> bytes;
    };

    Kind kind = Kind::Null;
    bool boolVal = false;
    i64  intVal  = 0;
    f64  dblVal  = 0.0;
    std::string strVal;
    std::vector<FrameValue> arrayVal;
    std::vector<std::pair<std::string, FrameValue>> objectVal;
    TypedPayload typedVal;

    const FrameValue* findKey(std::string_view key) const {
        if (kind != Kind::Object) return nullptr;
        for (const auto& [k, v] : objectVal) {
            if (k == key) return &v;
        }
        return nullptr;
    }

    f64 asNumber(f64 fallback = 0.0) const {
        if (kind == Kind::Int) return static_cast<f64>(intVal);
        if (kind == Kind::Double) return std::isfinite(dblVal) ? dblVal : fallback;
        return fallback;
    }
};

bool decodeFrameValue(std::span<const u8> bytes, FrameValue& out, std::string* outError = nullptr);
bool encodeFrameValue(const FrameValue& value, std::vector<u8>& outBytes, std::string* outError = nullptr);

// Low-level HASH prediction transforms (exact match to FrameHash.prepare / FrameHash.restore)
bool preparePredict(std::span<const u8> raw, RecordType type, std::vector<u8>& out);
bool restorePredict(std::span<const u8> encoded, RecordType type, std::vector<u8>& out, std::string* outError = nullptr);

constexpr u32 typeWidth(RecordType t) {
    switch (t) {
        case RecordType::Bytes:   return 1;
        case RecordType::Uint32:  return 4;
        case RecordType::Ids:     return 16;
        case RecordType::Float32: return 4;
        case RecordType::Float64: return 8;
        case RecordType::Text:    return 1;
        case RecordType::Value:   return 1;
    }
    return 0;
}

enum OwnerField : u8 {
    WriteType = 1, WriteName = 2, WriteParent = 4, WriteFlags = 8, WriteMatrix = 16, WritePivot = 32
};
u8 ownerFields(u8 type, std::string_view name, bool hasParent, u8 flags,
               const std::array<f64, 12>* local, bool hasPivot);
constexpr bool writeUnits(u32 display, u32 rescale) { return display != 2 || rescale != 2; }

// A sink consumes one field at a time. Windows supplies the addressed
// payload immediately. WASM compiles the same finite sequences once so
// the browser can bind values without copying full names or matrices.
enum HeaderField : u8 { VersionField, OwnersField, UnitsField, CameraField };

template<class Emit>
constexpr void writeDocumentHeader(bool units, bool camera, Emit&& put) {
    put(VersionField, K::version, RecordType::Uint32);
    put(OwnersField, K::all, RecordType::Ids);
    if (units) put(UnitsField, K::units, RecordType::Bytes);
    if (camera) put(CameraField, K::camera, RecordType::Float64);
}

template<class Emit>
constexpr void writeOwnerFields(u8 fields, Emit&& put) {
    if (fields & WriteType) put(WriteType, K::type, RecordType::Bytes);
    if (fields & WriteName) put(WriteName, K::name, RecordType::Text);
    if (fields & WriteParent) put(WriteParent, K::parent, RecordType::Ids);
    if (fields & WriteFlags) put(WriteFlags, K::flags, RecordType::Bytes);
    if (fields & WriteMatrix) put(WriteMatrix, K::matrix, RecordType::Float64);
    if (fields & WritePivot) put(WritePivot, K::pivot, RecordType::Float64);
}

// A zero flag uses the caller's raw bytes. Chunk slices have already
// passed the eligibility checks on the complete record.
u16 encodeHashBlock(RecordType type, std::span<const u8> raw, std::vector<u8>& encoded, bool chunk = false);
bool appendHashRecord(std::vector<u8>& out, Guid128 id, RecordType type, std::span<const u8> raw, bool compress);

struct RawHashRecord {
    Guid128    id{};
    RecordType type     = RecordType::Bytes;
    u16        encoding = 0;
    std::vector<u8> payload; // Decoded (uncompressed, unpredicted) raw typed bytes
};

struct HashAsset {
    Guid128         uid{};
    std::string     path;
    std::vector<u8> imageBytes; // Raw PNG/JPEG/WebP bytes from K::image
};

struct HashMaterial {
    Guid128              uid{};
    std::string          name;
    std::vector<f64>     params; // frameMaterialKeys[0..19]
    std::vector<Guid128> maps;   // frameMapFields[0..7]: color, opacity, emission, metalRough, rough, metal, normal, ao
};

struct HashMaterialTag {
    Guid128         tagUid{};
    Guid128         materialUid{};
    std::vector<u8> faceMaskBits; // Optional K::faces bitmask (empty = whole object)
};

struct HashObject {
    Guid128     id{};
    u8          type  = 1; // 0=Group/Scene, 1=Mesh/Spline, 2=Light
    std::string name;
    Guid128     parent{};
    u8          flags = 3; // bit0=visible, bit1=enabled, bit2=folded
    Mat4d       matrix = Mat4d::identity();
    Mat4d       pivot  = Mat4d::identity();
    bool        hasMatrix = false;
    bool        hasPivot  = false;
    std::vector<f64> projection;
    std::vector<f64> light;

    std::vector<f32> positions; // 3 * vertexCount
    std::vector<u32> indices;   // 3 * triCount
    std::vector<f32> uv;        // 6 * triCount (face-varying corner UVs)
    Guid128          uvTagUid{}; // Identity of the authored corner-UV tag

    std::optional<SplineAuthoringBlob> spline;
    std::optional<FrameValue>          parameters; // Object authoring: creaseAngle, patchUV, physics, curvature/morph tags, library, authorData
    std::vector<HashMaterialTag>       materialTags; // Material tags (ordered, with optional K::faces bitmask)
    std::unordered_map<Guid128, std::vector<u8>, Guid128Hash> curvatureTagMasks; // Binary bitmasks at address(curvTagUid, K::faces)
};

struct HashDocument {
    u32                       schemaVersion = 1;
    std::vector<HashObject>   objects;
    std::vector<HashMaterial> materials;
    std::vector<HashAsset>    assets;
    std::vector<f64>          camera;
    std::array<u8, 2>         units{2, 2}; // Default mm
    bool                      hasUnits = false;
    std::optional<FrameValue>     globalParameters;
    std::vector<UnknownHashRecord> unknownRecords; // Unrecognized records preserved verbatim on round-trip
    size_t                        totalRecordCount = 0;
};

// Reads & validates a binary HASH byte stream or file into a structured HashDocument.
bool decodeHashBytes(std::span<const u8> bytes, HashDocument& outDoc, std::string* outError = nullptr);
bool loadHashFile(const std::filesystem::path& path, HashDocument& outDoc, std::string* outError = nullptr);

// Writes a binary HASH byte stream or file (with ZIP+PREDICT compression on geometry).
bool encodeHashRecords(std::span<const RawHashRecord> records, std::vector<u8>& outBytes, bool compress = true);
bool saveHashFile(const std::filesystem::path& path, std::span<const RawHashRecord> records, bool compress = true, std::string* outError = nullptr);

// High-level SceneStore <-> HASH bridges
struct HashImportResult {
    u32                   importedEntities   = 0;
    u32                   importedMeshes     = 0;
    u32                   evaluatedSplines   = 0;
    u32                   skippedEmptyNodes  = 0;
    u32                   importedMaterials  = 0;
    u32                   importedAssets     = 0;
    u32                   importedFaceMasks  = 0;
    bool                  importedCamera     = false;
    std::vector<EntityId> rootEntities;
    Aabb3f                worldBounds{};
};

// Imports a decoded HashDocument into SceneStore + CanonicalMesh list (replaces current scene).
// `mmToSceneScale`: Frame HASH stores world coordinates in mm; 0.001 converts mm -> meters (matching native kRebaseRadius=128m),
// or 1.0 preserves exact millimeters.
bool importHashToScene(const HashDocument& doc,
                       SceneStore& scene,
                       std::vector<CanonicalMesh>& outMeshes,
                       JobSystem& jobs,
                       HashImportResult& outResult,
                       f64 mmToSceneScale = 0.001,
                       ViewportCamera* outCamera = nullptr);

// Non-destructive HASH Merge: appends incoming objects, meshes, materials & assets into current scene
// (remapping colliding GUIDs cleanly) in ONE Undo transaction without reloading destination scene!
bool mergeHashToScene(const HashDocument& doc,
                      SceneStore& scene,
                      std::vector<CanonicalMesh>& meshes,
                      JobSystem& jobs,
                      HashImportResult& outResult,
                      f64 mmToSceneScale = 0.001,
                      bool recordUndo = true);

// Extend transient import provenance after a normal pass appends shading
// aliases. The exact index correspondence is validated; authored geometry is
// not copied or inferred from coordinates. No provenance is written to HASH.
void extendImportedMeshAliases(SceneStore& scene, EntityId owner,
                               size_t beforeVertexCount, std::span<const u32> beforeIndices,
                               const CanonicalMesh& after, std::span<const u32> afterVertexToBefore);

// The public physics.inspect and HASH records use the same millimetre-based configuration.
FrameValue physicsConfig(const SceneStore& scene, EntityId owner, const SplinePhysicsTag& tag, f64 sceneToMmScale);

u8 webShadingIndexToNative(u8 webIdx);

// The main perspective, layout and shading have the same wire values
// for inspect, view.set and HASH. Empty means no camera was supplied.
struct CameraRecord {
    std::array<f64, 27> data{};
    size_t count = 0;
    bool customShading = false;
    std::span<const f64> values() const { return {data.data(), count}; }
};
CameraRecord cameraRecord(const SceneStore& scene, const ViewportCamera* perspective,
                          f64 sceneToMmScale = 1000.0);

// Exports a native SceneStore + CanonicalMesh list into a canonical binary HASH v1 byte stream.
bool exportSceneToHash(const SceneStore& scene,
                       std::span<const CanonicalMesh> meshes,
                       std::vector<u8>& outBytes,
                       f64 sceneToMmScale = 1000.0,
                       bool compress = true,
                       const ViewportCamera* perspectiveCamera = nullptr);

// Helper: convert Frame material HSL (h:0..360, s:0..100, l:0..100) to RGBA8 color
u32 frameHslToRgba8(f64 hDeg, f64 sPct, f64 lPct, f64 opacityPct = 0.0);

// API data and embedded binary resources use standard padded Base64.
std::string encodeBase64(std::span<const u8> bytes);

// Share links use canonical unpadded base64url(gzip(HASH)) under #scene=v1.
// Import validates the fragment-local version, alphabet/pad bits and gzip header
// before replacing the scene; limits are 16 MiB packed and 512 MiB decoded.
// Legacy #hash= accepts raw HASH or gzip. Generic decodeBase64Url additionally
// accepts standard base64 (for native binary API payloads) without Share limits.
std::string encodeBase64Url(std::span<const u8> bytes);
bool decodeBase64Url(std::string_view input, std::vector<u8>& outBytes);
bool encodeSceneToShareUrl(const SceneStore& scene,
                           std::span<const CanonicalMesh> meshes,
                           std::string& outUrl,
                           const ViewportCamera* perspectiveCamera = nullptr,
                           std::string_view baseUrl = "https://mozg4d.github.io/frame/");
bool importShareUrlToScene(std::string_view urlOrHash,
                           SceneStore& scene,
                           std::vector<CanonicalMesh>& outMeshes,
                           JobSystem& jobs,
                           HashImportResult& outResult,
                           f64 mmToSceneScale = 0.001,
                           ViewportCamera* outCamera = nullptr);

#ifndef __EMSCRIPTEN__
// Configure host fallback asset roots (exeDir, repo root, embedded bundle dir) for stock HASH loading.
void setFallbackAssetRoots(std::vector<std::filesystem::path> roots);

// Authoritative single-node StockAsset (Car / Human) loader shared by UI, frameAI, and HASH import.
std::string resolveStockAssetRelPath(const StockAssetParams& sap);

struct LoadedStockAsset {
    CanonicalMesh                         mesh;
    u32                                   baseMaterialId = kInvalidU32;
    std::vector<MaterialFaceTag>          materialTags;
    std::vector<plants::PlantLibrarySlot> librarySlots;
    bool                                  hasAuthoredCarPaint = false;
    std::array<f32, 3>                    authoredPaintHsl{217.0f, 40.0f, 42.0f};
    bool                                  hasAuthoredCarSeams = false;
    std::array<f32, 3>                    authoredSeamsHsl{217.0f, 40.0f, 10.0f};
};

bool loadStockAssetCombinedMesh(const StockAssetParams& sap,
                                SceneStore& targetScene,
                                LoadedStockAsset& outAsset,
                                std::string* outError = nullptr,
                                f64 mmToSceneScale = 0.001,
                                const std::vector<std::filesystem::path>* extraSearchRoots = nullptr);
#endif

} // namespace frame::hash

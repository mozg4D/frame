#pragma once

#include "core/frame_value.hpp"
#include "core/job_system.hpp"
#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"
#include "geometry/spline_patch.hpp"
#include "scene/scene_store.hpp"
#include "scene/viewport_camera.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

namespace frame::editor::physics_edit { struct PhysicsConfigMm; }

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

// In SPL1, omitted environment is off. Newly created cameras use the editor default.
inline constexpr std::string_view kOmittedCameraEnvironment = "off";

// Canonical 128-bit XOR keys, also published as FrameHash.K.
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

// Global record slots and owner field bits have different orders on the wire.
struct Key {
    Guid128          id;
    std::string_view name;
};

inline constexpr std::array<Key, 26> canonicalKeys = {{
    {spline,     "spline"},
    {version,    "version"},
    {all,        "all"},
    {type,       "type"},
    {name,       "name"},
    {parent,     "parent"},
    {flags,      "flags"},
    {positions,  "positions"},
    {indices,    "indices"},
    {camera,     "camera"},
    {matrix,     "matrix"},
    {pivot,      "pivot"},
    {units,      "units"},
    {zero,       "zero"},
    {materials,  "materials"},
    {assets,     "assets"},
    {tags,       "tags"},
    {parameters, "parameters"},
    {maps,       "maps"},
    {path,       "path"},
    {image,      "image"},
    {material,   "material"},
    {faces,      "faces"},
    {projection, "projection"},
    {uv,         "uv"},
    {light,      "light"},
}};

static_assert(canonicalKeys.size() <= 255);
constexpr u8 keySlot(Guid128 id) noexcept {
    for (size_t i = 0; i < canonicalKeys.size(); ++i)
        if (canonicalKeys[i].id == id) return static_cast<u8>(i);
    return 255;
}

inline constexpr std::array ownerSlots{
    keySlot(type), keySlot(name), keySlot(parent), keySlot(flags), keySlot(matrix), keySlot(pivot),
    keySlot(parameters), keySlot(spline), keySlot(tags), keySlot(positions), keySlot(indices),
    keySlot(projection), keySlot(light)
};
inline constexpr auto ownerFields = [] {
    std::array<Guid128, ownerSlots.size()> ids{};
    for (size_t i = 0; i < ids.size(); ++i) ids[i] = canonicalKeys[ownerSlots[i]].id;
    return ids;
}();
inline constexpr std::array materialFields{name, parameters, maps};
inline constexpr std::array assetFields{image, path};
inline constexpr std::array tagFields{material, faces, uv};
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

// Low-level HASH prediction transforms
bool preparePredict(std::span<const u8> raw, RecordType type, std::vector<u8>& out);
struct PredictionChecks {
    bool finite = true;
    std::optional<u32> maxExclusive;
    i64* maximum = nullptr;
};
bool restorePredict(std::span<const u8> encoded, RecordType type, std::vector<u8>& out,
                    std::string* outError = nullptr, PredictionChecks checks = {});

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
constexpr bool writeUnits(u32 display, u32 rescale) { return display != kMillimeters || rescale != kMillimeters; }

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

// The reader may see only a header page and the total bytes left in the file.
constexpr size_t kHeaderBytes = sizeof(u16) + 16 + sizeof(u64);
struct HashHeader {
    Guid128 id;
    u64 length;
    u16 encoding;
    RecordType type;
    bool unsupported;
};
const char* readHashHeader(std::span<const u8> page, u64 remaining, HashHeader& row);

constexpr u64 hashBlockCount(u64 bytes, u32 block) { return bytes ? 1 + (bytes - 1) / block : 0; }
struct HashChunk { u32 storedBytes, flags; };
struct HashChunkTable {
    u64 rawBytes;
    u32 blockBytes, count;
    u64 bytes() const { return sizeof(*this) + u64(count) * sizeof(HashChunk); }
    u64 rawLength(u64 i) const { return std::min<u64>(blockBytes, rawBytes - i * blockBytes); }
};
const char* readHashChunkTable(std::span<const u8> head, RecordType type, u64 length, u64 limit, HashChunkTable& table);
const char* readHashChunk(const u8* entry, RecordType type, u64 raw, u64 available, HashChunk& part);
// A single payload uses its stored length. Block plans provide the raw length.
// The returned prefix excludes payloads and omits tables for entirely raw data.
size_t writeHashPrefix(std::span<u8> dst, Guid128 id, u16 encoding, u64 length,
                       u32 blockBytes = 0, std::span<const HashChunk> chunks = {});

// 0 keeps raw bytes, 1 encodes one block, otherwise the result is a chunk size.
// For image detection the first 12 bytes suffice.
u32 hashBlockLayout(RecordType type, u64 bytes, std::span<const u8> prefix);
// Raw bytes remain borrowed after validation. Compressed data goes into out.
bool readHashBlock(RecordType type, u16 encoding, std::span<const u8> input, u64 limit,
                     std::vector<u8>& out, PredictionChecks checks, std::string* error = nullptr);
u16 encodeHashBlock(RecordType type, std::span<const u8> raw, std::vector<u8>& encoded);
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
    std::array<u8, 2>         units{kMillimeters, kMillimeters};
    bool                      hasUnits = false;
    std::optional<FrameValue>     globalParameters;
    std::vector<UnknownHashRecord> unknownRecords; // Unrecognized records preserved verbatim on round-trip
    size_t                        totalRecordCount = 0;
};

// A UI history snapshot can be treated as a single parameters record only
// when it contains no additional records.
bool readParametersSnapshot(std::span<const u8> bytes, FrameValue& value);

// Unwrap `__frameHashOpaqueAuthoring` when stored alongside `__frameHashImportLayout`.
FrameValue* unwrapOpaqueAuthoring(FrameValue& value);
const FrameValue* unwrapOpaqueAuthoring(const FrameValue& value);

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
    AuthorTransferError   authorError;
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

// Decode the same analytic collider from an API argument or a HASH value.
bool physicsVertexIds(const FrameValue* rows, std::vector<std::string_view>& ids);
bool readPhysicsColliders(const FrameValue& rows, std::vector<PhysicsCollider>& out, std::string& error);
bool readPhysicsMasses(const FrameValue& rows, std::vector<std::pair<std::string, f64>>& out, std::string& error);
bool readPhysicsConfig(const FrameValue& value, editor::physics_edit::PhysicsConfigMm& out, std::string& error);
FrameValue physicsConfig(const editor::physics_edit::PhysicsConfigMm& cfg);
// The public physics.inspect and HASH records use the same millimetre-based configuration.
FrameValue physicsConfig(const SceneStore& scene, EntityId owner, const SplinePhysicsTag& tag, f64 sceneToMmScale);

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

// API data and embedded binary resources use standard padded Base64.
std::string encodeBase64(std::span<const u8> bytes);

// Share links use canonical unpadded base64url(gzip(HASH)) under #scene=v1.
// Legacy #hash= also accepts raw HASH. An optional prefix is written directly
// into the encoded output so the full base64 payload never needs a second copy.
std::string encodeBase64Url(std::span<const u8> bytes, std::string_view prefix = {});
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

#ifndef __EMSCRIPTEN__
// Configure host fallback asset roots (exeDir, repo root, embedded bundle dir) for stock HASH loading.
void setFallbackAssetRoots(std::vector<std::filesystem::path> roots);

// Authoritative single-node StockAsset (Car / Human) loader shared by UI, frameAI, and HASH import.
std::string resolveStockAssetRelPath(const StockAssetParams& sap);

bool loadStockAssetCombinedMesh(const StockAssetParams& sap,
                                SceneStore& targetScene,
                                LoadedStockAsset& outAsset,
                                std::string* outError = nullptr,
                                f64 mmToSceneScale = 0.001,
                                const std::vector<std::filesystem::path>* extraSearchRoots = nullptr);
#endif

} // namespace frame::hash

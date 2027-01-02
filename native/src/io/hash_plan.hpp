#pragma once

#include "core/frame_value.hpp"
#include "core/math.hpp"
#include "core/types.hpp"
#include "editor/author_contract.hpp"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace frame::hash::plan {

enum class Status : u32 {
    Ok                   = 0,
    InvalidArgument      = 1,
    UnsupportedSchema    = 2,
    InvalidObjects       = 3,
    InvalidMetadata      = 4,
    InvalidTransform     = 5,
    HierarchyCycle       = 6,
    PluginAddressOverlap = 7,
    InvalidShareLink     = 8,
    StorageUnavailable   = 9,
    NotFound             = 10,
};

const char* statusErrorCode(Status st) noexcept;

// =============================================================================
// 1. Unified HASH v1 Document Metadata, Hierarchy & XOR Overlap Validation
// =============================================================================

// ObjectMetaRow bit flags
inline constexpr u16 kObjHasType        = 1u << 0;
inline constexpr u16 kObjHasParent      = 1u << 1;
inline constexpr u16 kObjHasFlags       = 1u << 2;
inline constexpr u16 kObjHasMatrix      = 1u << 3;
inline constexpr u16 kObjHasPivot       = 1u << 4;
inline constexpr u16 kObjHasProjection  = 1u << 5;
inline constexpr u16 kObjHasLight       = 1u << 6;
inline constexpr u16 kObjHasPositions   = 1u << 7;
inline constexpr u16 kObjHasIndices     = 1u << 8;
inline constexpr u16 kObjHasSpline      = 1u << 9;
inline constexpr u16 kObjDroppedSpline  = 1u << 10;
inline constexpr u16 kObjHasCreaseAngle = 1u << 11;
inline constexpr u16 kObjHasPlugin      = 1u << 12;
inline constexpr u16 kObjHasLibrary     = 1u << 13;
inline constexpr u16 kObjHasEmptyMesh   = 1u << 14;
inline constexpr u16 kObjHasNameNul     = 1u << 15;

// ObjectMetaRow secondary validation flags
inline constexpr u8 kObjPosTypeInvalid  = 1u << 0;
inline constexpr u8 kObjIdxTypeInvalid  = 1u << 1;
inline constexpr u8 kObjTypeLenInvalid  = 1u << 2;
inline constexpr u8 kObjParentLenBad    = 1u << 3;
inline constexpr u8 kObjFlagsLenBad     = 1u << 4;
inline constexpr u8 kObjMatrixLenBad    = 1u << 5;
inline constexpr u8 kObjPivotLenBad     = 1u << 6;
inline constexpr u8 kObjProjLenBad      = 1u << 7;

struct PluginRecordDecl {
    Guid128 key{};
    u8      type         = 0u;
    bool    valuesFinite = true;
};

struct ObjectMetaRow {
    Guid128 id{};
    Guid128 parent{};
    u8      rawType        = 1u;
    u8      flags          = 3u;
    u16     bits           = 0u;
    u8      badLengths     = 0u;
    u8      lightCount     = 0u;
    bool    pointRadius    = false;
    Mat4d   matrixMm       = Mat4d::identity();
    Mat4d   pivotMm        = Mat4d::identity();
    Mat4d   projectionMm   = Mat4d::identity();
    f64     light[3]{0.0, 6500.0, 0.0};
    u32     pluginRecStart = 0u;
    u32     pluginRecCount = 0u;
};

struct GlobalMeta {
    bool hasSchemaVersion        = true;
    u32  schemaVersion           = 1u;
    bool hasGlobalParams         = false;
    bool globalParamsUnsupported = false;
    i64  globalParamsVersion     = 1;
    f64  frame                   = 0.0;
    f64  total                   = 120.0;
    bool materialsListValid      = true;
    bool docStringOrAbsent       = true;
    bool hasUnits                = false;
    bool unitsUnsupported        = false;
    u8   unitLen                 = 0u;
    u8   unit0                   = 2u;
    u8   unit1                   = 2u;
    bool allowExternalMapRefs    = false;
};

enum class IgnoredFeatureKind : u8 {
    ObjectType = 0,
    Parameters = 1,
    Units      = 2,
};

struct IgnoredFeatureRow {
    Guid128            owner{};
    IgnoredFeatureKind kind  = IgnoredFeatureKind::ObjectType;
    u8                 code  = 0u; // 0=unsupported-record, 1=unsupported-version, 2=unrecognized-units, 3=unknown-object-type
    u32                extra = 0u;
};

struct MaterialMeta {
    Guid128 id{};
    std::string_view name;
    std::span<const Guid128> maps;
    bool hasMaps = false;
};
struct AssetMeta {
    Guid128 id{};
    std::optional<std::string_view> path;
    std::optional<u64> imageBytes;
};
struct TagMeta {
    Guid128 id{};
    u32 owner = 0;
    Guid128 material{};
    std::optional<u32> references;
    std::optional<u64> maskBytes;
    u8 maskTail = 0;
    std::optional<u8> uvType;
};
enum class TagRole : u8 { Missing, Material, Masked, UV };

// Validate the same compact geometry summary for resident and streaming readers.
// A negative UV byte count denotes an absent field. Streams check indices per block.
const char* meshLayoutError(u64 positionBytes, u64 indexBytes, i64 uvBytes,
                            i64 maxIndex, u64 requiredTriangles) noexcept;

struct ValidationResult {
    u32                            failedObjectIndex = kInvalidU32;
    std::vector<u8>                resolvedTypes;
    std::vector<IgnoredFeatureRow> ignoredFeatures;
    std::vector<TagRole>           tagRoles;
    std::vector<u64>               requiredTriangles;
};

bool validLightRecord(std::span<const f64> light, bool pointRadius);

Status validateHashDocumentPlan(const GlobalMeta& global,
                                std::span<const ObjectMetaRow> objects,
                                std::span<const PluginRecordDecl> pluginRecords,
                                std::span<const MaterialMeta> materials,
                                std::span<const AssetMeta> assets,
                                std::span<const TagMeta> tags,
                                ValidationResult& out,
                                std::string* outError = nullptr);

// =============================================================================
// 2. Deterministic HASH File Index Version & Owner/Field Diff
// =============================================================================

struct RecordSignatureRow {
    Guid128     id{};
    std::string signature;
};

enum class DiffAction : u8 {
    Added    = 0,
    Removed  = 1,
    Modified = 2,
    Record   = 3,
};

// Record indices use K::canonicalKeys. Owner mask bits use K::ownerSlots.
struct IndexDiffRow {
    Guid128    id{};
    DiffAction action         = DiffAction::Modified;
    u8         globalFieldIdx = 255u; // 0..25 matching canonical K:: table, or 255 for asset/property
    u32        fieldMask      = 0u;
};

std::string_view ownerDiffFieldName(u32 bitIndex) noexcept;
std::string_view globalKeyFieldName(u8 globalIdx) noexcept;

// Exact parity with JS createFrameFileIndex().finish(): sorts by 32-hex id, chunks of 2048 lines
// `id=sig` joined by '\n', SHA-256 hex of each chunk concatenated, final SHA-256 hex.
std::string computeIndexVersion(std::span<const RecordSignatureRow> records);

void diffFileIndexes(std::span<const RecordSignatureRow> beforeRecs,
                     std::span<const Guid128> beforeOwners,
                     std::span<const RecordSignatureRow> afterRecs,
                     std::span<const Guid128> afterOwners,
                     std::vector<IndexDiffRow>& outDiff);

// =============================================================================
// 3. Unified Partial HASH Export Dependency Closure (scene.export / saveAs ids)
// =============================================================================

inline constexpr u32 kExportNodeSplineError = 1u << 0;
inline constexpr u32 kExportNodeOwnMaterial = 1u << 1;

struct ExportNodeRow {
    Guid128 id{};
    u32     parent         = kInvalidU32;
    u32     instanceSource = kInvalidU32;
    u32     targetRef      = kInvalidU32;
    u32     clonerTarget   = kInvalidU32;
    u32     flags          = 0u;
    u32     extraRefOffset = 0u; // slice into extraRefs (physics colliders, instanceCloud, plugin reference fields)
    u32     extraRefCount  = 0u;
};

struct ExportSubsetResult {
    std::vector<u32>         keptSlots;     // sorted in authored slot order
    std::vector<u32>         visitOrder;    // BFS/DFS discovery order (for single-resolve hosts)
    std::vector<u32>         promotedRoots; // kept slots whose parent is outside keptSlots
    std::vector<u32>         inheritMatFor; // promotedRoots lacking own material tag
    std::vector<std::string> keptRootAuthorRecordIds;
    std::vector<std::string> keptRootRetiredIds;
};

Status planExportSubset(std::span<const ExportNodeRow> nodes,
                        std::span<const u32> extraRefs,
                        std::span<const u32> requestedSlots,
                        const frame::AuthorEnvelope* rootAuthor,
                        std::span<const frame::AuthorEnvelope* const> objectAuthors,
                        ExportSubsetResult& out,
                        std::string* outError = nullptr);

// =============================================================================
// 4. Unified Share URL v1 & Legacy #hash= Binary Codec
// =============================================================================

Status encodeShareUrl(std::span<const u8> rawHashBytes,
                      std::string_view baseUrl,
                      std::string& outUrl,
                      std::string* outError = nullptr);

// Decodes a share link:
// mode=0: full URL or fragment (`#scene=v1.<tok>`, `#hash=<tok>`, `v1.<tok>`, or raw legacy `<tok>`)
// mode=1: strict bare legacy `#hash=` token (raw HASH or gzip; no `#`/`&` parsing)
// mode=2: strict bare `#scene=` v1 token (requires `v1.` prefix + canonical base64url + gzip; no `#`/`&`)
Status decodeShareUrl(std::string_view input,
                      u8 mode,
                      std::vector<u8>& outRawHashBytes,
                      std::string* outError = nullptr);

} // namespace frame::hash::plan

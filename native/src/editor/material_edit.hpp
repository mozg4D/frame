#pragma once

#include "core/frame_value.hpp"
#include "core/types.hpp"
#include "scene/material.hpp"
#include "scene/material_aliases.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace frame::editor::material {

enum class Status : u32 {
    Ok               = 0,
    InvalidArgument  = 1,
    NotFound         = 2,
    ImmutableDefault = 3,
    Unsupported      = 4,
    Ambiguous        = 5,
    OutOfRange       = 6,
    Overflow         = 7,
};

constexpr const char* statusErrorCode(Status st) noexcept {
    switch (st) {
    case Status::Ok:               return "OK";
    case Status::NotFound:         return "NOT_FOUND";
    case Status::Unsupported:      return "UNSUPPORTED";
    case Status::InvalidArgument:
    case Status::ImmutableDefault:
    case Status::Ambiguous:
    case Status::OutOfRange:
    case Status::Overflow:
    default:                       return "INVALID_ARGUMENT";
    }
}

// Canonical UI numeric range & scrubbing metadata for the 20 material parameters.
struct NumericOptions {
    f64  min          = 0.0;
    f64  max          = 100.0;
    f64  minStep      = 1.0;
    f64  stepFixed    = 1.0;
    u32  prec         = 1;
    bool hasStepFixed = true;
    bool valid        = false;
};

NumericOptions numericOptions(std::string_view key) noexcept;

// Apply one borrowed material.create field. Stop at the first error.
Status setCreateParameter(std::string_view key, f64 value, MaterialRecord& out, std::string& outError);

// Canonical material.create parameter & name validator (zero host drift).
// Accepts all MaterialRecord::setNumber keys & aliases. Empty/omitted name defaults
// to "Material" (API) or "mat<existingCount>" (shelfDefault=true).
Status validateCreate(const hash::FrameValue* paramsObj,
                      std::optional<std::string_view> rawName,
                      bool shelfDefault,
                      u32 existingCount,
                      MaterialRecord& out,
                      std::string& outError);

// Canonical material.rename validator: trims whitespace, rejects Default/empty,
// and validates UTF-8/UTF-16 well-formedness via fields::validateNativeNameUtf8.
Status validateRename(std::string_view rawName,
                      bool isDefault,
                      std::string& outTrimmed,
                      std::string& outError);

// Single-source material reference lookup (UID hex -> strict decimal index -> exact name).
struct LookupRow {
    Guid128          uid{};
    std::string_view name;
};
u32 resolveMaterialToken(std::span<const LookupRow> materials, std::string_view token) noexcept;

// Canonical texture slot & channel parsing + preflight + MaterialRecord::editMap execution.
bool parseTextureSlot(std::string_view raw, u32& outSlot, bool& outNumeric) noexcept;
bool parseTextureChannel(std::string_view raw, u32& outChannel) noexcept;

struct TextureEditRequest {
    u32     slot        = kInvalidU32;
    bool    numeric     = false;
    bool    isDefault   = false;
    bool    remove      = false;
    bool    packed      = false;
    bool    hasChannel  = false;
    u32     channel     = kInvalidU32;
    u32     sourceCount = 0;
    bool    hasUv       = false;
    bool    load        = false;
    bool    alpha       = false;
    u32     imageToken  = kInvalidU32;
    Guid128 imageGuid{};
};

Status planAndApplyTextureEdit(MaterialRecord& mat,
                               const TextureEditRequest& req,
                               bool& outChanged,
                               bool& outInitBump,
                               std::string& outError);

// Canonical patch cell key helpers & ambiguity-safe lookup index (retires duplicate C++ & JS copies).
std::string canonicalPatchCellKey(std::span<const std::string_view> edges);
std::string stripPatchCellKeyPrefix(std::string_view key);
bool remapPatchCellKey(std::string& key,
                       const std::unordered_map<Guid128, Guid128, Guid128Hash>& guidRemap);
bool remapPatchCellKeys(std::vector<std::string>& keys,
                        const std::unordered_map<Guid128, Guid128, Guid128Hash>& guidRemap);

struct PatchCellIndex {
    std::vector<std::string>             keys;
    std::unordered_map<std::string, u32> byKey;

    PatchCellIndex() = default;
    explicit PatchCellIndex(std::vector<std::string> source);
    u32 find(std::string_view key) const;
};

struct NamedSurfaceSpec {
    std::string_view               name;
    std::span<const u32>           cellIndices;
    std::span<const std::string_view> cellKeys;
};

struct ResolvedTagCells {
    std::vector<u32>         cellIndices;
    std::vector<std::string> missingSurfaces;
    std::vector<std::string> missingKeys;
    std::vector<u32>         outOfRangeCells;
};

void resolveTagCells(const PatchCellIndex& index,
                     std::span<const NamedSurfaceSpec> namedSurfaces,
                     std::string_view surfaceName,
                     std::span<const std::string_view> surfaceNames,
                     std::span<const u32> cellIndices,
                     std::span<const std::string_view> cellKeys,
                     ResolvedTagCells& out);

// Validates a mixed array of integer cell indices and string canonical cell keys.
struct CellArgItem {
    bool             isString = false;
    i64              intVal   = -1;
    std::string_view strVal;
};

Status resolveCellsArgument(const PatchCellIndex& index,
                            std::span<const CellArgItem> items,
                            std::vector<u32>& outCells,
                            std::vector<std::string>& outKeys,
                            std::string& outError);

// Validates named patch surface names (rejects empty and JS prototype pollution keys on both hosts).
bool validateNamedSurfaceName(std::string_view name, std::string& outError);

// Single-source material/surface/mask diagnostic validator (diagnostics.materials,
// material.surfaces validate, scene.save strictMaterials:true).
struct DiagnosticTagInput {
    std::string_view                  tagUid;
    bool                              validMaterial      = true;
    bool                              hasPersistentCells = false;
    std::string_view                  surfaceName;
    std::span<const std::string_view> surfaceNames;
    std::span<const u32>              cellIndices;
    std::span<const std::string_view> cellKeys;
    bool                              hasFaceMask        = false;
    bool                              stalePatch         = false;
    bool                              anyFaceOob         = false;
    u32                               maskActualBytes    = 0;
    u32                               maskTriangleCount  = 0;
};

struct DiagnosticObjectInput {
    std::string_view                     entityHash;
    std::string_view                     entityName;
    bool                                 hasMesh       = false;
    u32                                  triangleCount = 0;
    const PatchCellIndex*                cellIndex     = nullptr;
    std::span<const NamedSurfaceSpec>    surfaces;
    std::span<const DiagnosticTagInput>  tags;
};

struct DiagnosticWarning {
    std::string              entityHash;
    std::string              entityName;
    std::string              kind;
    std::string              tagUid;
    std::string              surface;
    std::string              message;
    std::vector<std::string> missingKeys;
    std::vector<u32>         outOfRangeCells;
};

struct DiagnosticReport {
    bool                           ok              = true;
    u32                            checkedObjects  = 0;
    u32                            checkedTags     = 0;
    u32                            checkedSurfaces = 0;
    std::vector<DiagnosticWarning> warnings;
};

DiagnosticReport diagnoseMaterials(std::span<const DiagnosticObjectInput> objects);

enum class ShelfCommand : u32 { None, SelectAll, Copy, Paste, Duplicate, Delete, Add };
ShelfCommand shelfShortcut(u32 key, bool ctrl, bool active, bool hovered) noexcept;
enum class ShelfScope : u32 { Hit, Selected, All };

// Copies insert after slot zero unless the user provided a drop target.
// The name counter belongs to the editor session, independent of document slots.
struct ShelfInsert {
    u32 first;
    u64 serial;
    std::string name(u32 offset) const;
};
ShelfInsert shelfInsert(u32 count, u32 requested, u64 serial) noexcept;

// Shelf handles use material slots. The implicit Default, if present, has
// no display card. Coordinates are local to the scrollable shelf viewport.
struct ShelfPick {
    u32 count = 0, hidden = kInvalidU32, clicked = kInvalidU32;
    bool shift = false, ctrl = false;
    u32 columns = 0;
    double left = 0, top = 0, cardWidth = 0, cardHeight = 0;
    double x = 0, y = 0, px = 0, py = 0, width = 0, height = 0;
    ShelfScope scope = ShelfScope::Hit;
};
struct ShelfFocus { u32 active, anchor; };
ShelfFocus selectShelf(const ShelfPick& input, std::vector<u32>& members, ShelfFocus focus);

// Material shelf lifecycle: aliases, auto-split/rejoin, unused+duplicate cleanup & effective inheritance.
struct ShelfAliasRow {
    material_aliases::Params params{};
    u32                      bindingGroup = 0;
    u32                      used = 0;
};
static_assert(sizeof(ShelfAliasRow) == 168);

struct AutoSplitInput {
    bool isDefault      = false;
    bool ongoingEdit    = false;
    bool inBatch        = false;
    bool hasTargetOwner = false;
    bool hasTargetTag   = false;
    u32  userCount      = 0;
    u32  targetCount    = 0;
};

bool shouldAutoSplitMaterial(const AutoSplitInput& in) noexcept;

struct CleanupPlan {
    std::vector<u32> remap;    // Maps old material index -> surviving canonical index (or itself)
    std::vector<u8>  toDelete; // 1 if material index should be removed
};

// Compacts unused materials & aliases duplicates onto first canonical match (preserving Default at defaultIdx).
void planMaterialCleanup(std::span<const ShelfAliasRow> allRows,
                         u32 defaultIdx,
                         CleanupPlan& out, bool aliasesOnly = false);

// Effective material inheritance precedence: own -> replicaSource -> ancestor with unmasked tag.
enum class EffectiveSourceKind : u8 {
    None          = 0,
    Own           = 1,
    ReplicaSource = 2,
    Inherited     = 3,
};

struct EffectiveOwnerRow {
    u32 parentIdx        = kInvalidU32;
    u32 replicaSourceIdx = kInvalidU32;
    u8  hasOwnTags       = 0;
    u8  hasUnmaskedTags  = 0;
};

struct EffectiveResolution {
    EffectiveSourceKind kind      = EffectiveSourceKind::None;
    u32                 sourceRow = kInvalidU32;
};

void resolveEffectiveMaterialChains(std::span<const EffectiveOwnerRow> rows,
                                    std::vector<EffectiveResolution>& out);

// Unified diagnostics.appearance builder (exact UV corners + SHA-256 + sampled corners
// and per-tag masked triangle popcounts + sampled face booleans).
struct AppearanceTagInput {
    std::string_view     tagUid;
    std::string_view     materialUid;
    bool                 hasMask = false;
    std::span<const u32> maskWords;
};

struct AppearanceTagReport {
    std::string     tagUid;
    std::string     materialUid;
    u32             triangles = 0;
    std::vector<u8> faceSamples;
};

struct AppearanceReport {
    bool                           hasUv     = false;
    u32                            uvCorners = 0;
    std::string                    uvSha256;
    std::vector<std::array<f32,2>> uvSamples;
    std::vector<AppearanceTagReport> materials;
};

Status buildAppearanceReport(u32 meshCornerCount,
                             u32 meshTriangleCount,
                             std::span<const f32> cornerUvs,
                             std::span<const u32> reqCorners,
                             std::span<const u32> reqFaces,
                             std::span<const AppearanceTagInput> tags,
                             AppearanceReport& out,
                             std::string& outError);

} // namespace frame::editor::material

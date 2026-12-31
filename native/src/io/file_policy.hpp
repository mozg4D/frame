#pragma once

#include "core/frame_value.hpp"
#include "core/types.hpp"
#include "editor/author_contract.hpp"

#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace frame::io::policy {

enum class FileError : u32 {
    Ok                   = 0,
    InvalidArgument      = 1,
    OutsideContainment   = 2,
    ReservedDeviceName   = 3,
    UnsupportedScheme    = 4,
    UnsupportedExtension = 5,
    CyclicDependency     = 6,
    FileTargetRequired   = 7,
    FileExists           = 8,
    FileConflict         = 9,
    Busy                 = 10,
    MaterialUnresolved   = 11,
    InvalidPlayerAssets  = 12,
};

const char* fileErrorCode(FileError err) noexcept;

// One extension list drives the file pickers and both hosts' import and export checks.
inline constexpr std::string_view modelExtensions[]{
    ".hash", ".stl", ".obj", ".gltf", ".glb", ".ply",
    ".vtk", ".3mf", ".svg", ".step", ".stp", ".dxf",
};

// Parser name for an extension or URL, with aliases resolved. Views point into static storage.
std::string_view modelParser(std::string_view filename) noexcept;
inline bool isSupportedModelExtension(std::string_view filename) noexcept { return !modelParser(filename).empty(); }

// Rejects empty, NUL/control (<0x20), leading separators, drive/ADS `:`, Windows DOS reserved
// device names (CON/PRN/AUX/NUL/COM1..9/LPT1..9), and `..` escaping containment root.
FileError normalizeContainedRelativePath(std::string_view rel,
                                         bool allowLeadingDotDot,
                                         std::string& outNormalized,
                                         std::string* outError = nullptr);

// Canonical FNV-1a 64-bit framed dependency version digest over sorted (path, signature) pairs.
std::string computeDependencyDigest(std::span<const std::pair<std::string_view, std::string_view>> pairs);

// Iterative 3-color cycle detector for nested FileInstance dependency graphs.
FileError validateFileGraphCycles(u32 nodeCount,
                                  std::span<const std::pair<u32, u32>> edges,
                                  std::string* outError = nullptr);

// Canonical export format, filename, ids filter and strictMaterials preflight.
FileError validateExportRequest(std::string_view format,
                                std::string_view filename,
                                bool hasIds,
                                bool strictMaterials,
                                u32 materialWarningCount,
                                bool allowNonHashPartExport,
                                std::string* outError = nullptr);

// Overflow-safe chunk read range check for scene.export.read.
FileError validateExportReadRange(u64 totalBytes,
                                  i64 offset,
                                  i64 length,
                                  u64& outEnd,
                                  std::string* outError = nullptr);

// Canonical scene.file.request action check (open|save|saveAs|export).
FileError validateFileRequest(std::string_view action, std::string* outError = nullptr);

struct SyncDecision {
    FileError error         = FileError::Ok;
    u8        nextState     = 0u; // 0=unbound, 1=current, 2=updating, 3=conflict, 4=error
    bool      shouldReload  = false;
    bool      isConflict    = false;
};

SyncDecision evaluateProjectSync(bool bound,
                                 bool localDirty,
                                 bool externalDirty,
                                 bool isReload,
                                 std::string_view openBaseVer,
                                 std::string_view diskVer,
                                 std::string_view reqBaseVer,
                                 std::string_view reqDiskVer,
                                 std::string* outError = nullptr);

// Unified `frame.player-assets` v1 parser across Desktop player_overlay and Web framePlayerAssets.
struct PlayerAssetsSpec {
    std::vector<std::string> resources;
    std::vector<std::string> plugins;
    std::vector<std::string> stock;
    bool                     needCar   = false;
    bool                     needHuman = false;
};

struct PlayerAssetsRecordRef {
    std::string_view name;
    f64              version = 0.0;
    const hash::FrameValue* value = nullptr;
};

FileError parsePlayerAssetsRecords(std::span<const PlayerAssetsRecordRef> records,
                                   PlayerAssetsSpec& out,
                                   std::string* outError = nullptr);

FileError parsePlayerAssetsEnvelopes(std::span<const frame::AuthorEnvelope* const> envelopes,
                                     PlayerAssetsSpec& out,
                                     std::string* outError = nullptr);

} // namespace frame::io::policy

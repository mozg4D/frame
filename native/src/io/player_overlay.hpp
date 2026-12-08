#pragma once

#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"
#include "scene/scene_store.hpp"
#include "scene/viewport_camera.hpp"

#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace frame::io {

// =============================================================================
// FRMP Modular PE Overlay & EXE Player Container v1 (100% WASM-clean C++23!)
//
// Appended cleanly after a Win32 PE executable's base image [0 .. basePeSize):
//   - Base PE: engine + FRMB RCDATA (DXIL shaders, Agility 621, stock models,
//     built-in textures, frame.ico). Never mapped/loaded beyond basePeSize by OS.
//   - Detachable Editor Blocks (attached to editor Frame.exe, stripped on EXE export):
//       * "web-exporter"  : index.html + wasm/frame-core.wasm
//       * "plugin:atomic" : plugins/index.json, plugins/icons.json,
//                           plugins/atomic/{plugin.json, icon.svg, plugin.js}
//   - EXE Player Payload (attached by Save as EXE; only includes plugin:atomic
//     when the exported scene actually uses the atomic plugin):
//       * "player"        : manifest.json, scene.hash, files/* (external textures,
//                           HDRI environments, linked File Instances + companions,
//                           and frame.player-assets resources)
//       * "plugin:atomic" : optional, verbatim-copied only if scene uses atomic
// =============================================================================

constexpr u32 kOverlayVersion = 1u;
constexpr u64 kOverlayFooterSize = 64u;

constexpr u32 kOverlayFlagPlayerMode      = 1u << 0;
constexpr u32 kOverlayFlagHasWebExporter  = 1u << 1;
constexpr u32 kOverlayFlagHasPluginAtomic = 1u << 2;

constexpr u32 kBlockFlagDetachableEditor  = 1u << 0;
constexpr u32 kBlockFlagPlugin            = 1u << 1;
constexpr u32 kBlockFlagPlayerPayload     = 1u << 2;

constexpr u32 kEntryFlagGzip              = 1u << 0;

struct OverlayEntryDesc {
    std::string path;
    u32         entryFlags  = 0u;
    u64         dataOffset  = 0u; // Relative to owning block's dataOffset
    u64         storedSize  = 0u;
    u64         rawSize     = 0u;
    u64         contentHash = 0u; // FNV-1a 64-bit of uncompressed bytes
};

struct OverlayBlockDesc {
    std::string name;
    u32         blockFlags = 0u;
    u64         dataOffset = 0u; // Relative to basePeSize
    u64         dataSize   = 0u;
    u32         firstEntry = 0u;
    u32         entryCount = 0u;
};

struct OverlayInfo {
    bool                          valid           = false;
    u64                           fileSize        = 0u;
    u64                           basePeSize      = 0u;
    u64                           overlaySize     = 0u;
    u64                           dirOffset       = 0u;
    u64                           dirSize         = 0u;
    u32                           overlayFlags    = 0u;
    u64                           payloadChecksum = 0u;
    u64                           dirChecksum     = 0u;
    std::vector<OverlayBlockDesc> blocks;
    std::vector<OverlayEntryDesc> entries;

    bool isPlayerMode() const { return valid && (overlayFlags & kOverlayFlagPlayerMode) != 0u; }
    bool hasBlock(std::string_view blockName) const;
    const OverlayBlockDesc* findBlock(std::string_view blockName) const;
    const OverlayEntryDesc* findEntry(std::string_view path, const OverlayBlockDesc** outBlock = nullptr) const;
    const OverlayEntryDesc* findEntryInBlock(std::string_view blockName, std::string_view path,
                                             const OverlayBlockDesc** outBlock = nullptr) const;
};

struct PlayerManifest {
    u32                      version   = 1u;
    std::string              title     = "Frame";
    std::string              sceneFile = "scene.hash";
    bool                     hasAtomic = false;
    std::vector<std::string> playerAssets;
};

struct OverlayWriteEntry {
    std::string     path;
    std::vector<u8> rawBytes;
    bool            compress = true;
};

struct OverlayWriteBlock {
    std::string                    name;
    u32                            blockFlags = 0u;
    std::vector<OverlayWriteEntry> entries;
};

// Optional pre-built raw block (e.g. verbatim-copied from host Frame.exe without recompression).
struct OverlayVerbatimBlock {
    std::string                   name;
    u32                           blockFlags = 0u;
    std::vector<u8>               payloadSlice;
    std::vector<OverlayEntryDesc> entries; // dataOffset relative to payloadSlice[0]
};

// Host overlay registration (set at startup by main.cpp; used by autonomous HTML/EXE export).
void setHostOverlayExecutablePath(const std::filesystem::path& path);
std::filesystem::path hostOverlayExecutablePath();

// Optional callback for reading built-in FRMB assets (models/*, textures/*) from frame_gpu.
using EmbeddedAssetLookupFn = std::function<bool(std::string_view relPath, std::vector<u8>& outBytes)>;
void setEmbeddedAssetLookup(EmbeddedAssetLookupFn fn);
bool lookupEmbeddedAsset(std::string_view relPath, std::vector<u8>& outBytes);

// Deterministic FNV-1a 64-bit checksum helper.
u64 overlayFnv1a64(std::span<const u8> data, u64 seed = 14695981039346656037ull);

// Computes the end of the PE image sections [0 .. peEnd) if the file starts with MZ/PE headers.
// Returns false if the file is not a PE image (does not fail raw synthetic container tests).
bool detectPeSectionsEnd(const std::filesystem::path& filePath, u64& outPeEnd);

// Returns the clean base executable byte size (stripping any valid FRMP overlay if present).
bool detectCleanBasePeSize(const std::filesystem::path& exePath, u64& outBaseSize, std::string* outError = nullptr);

// Copies ONLY the clean base PE bytes [0 .. basePeSize) from srcExe to dstExe.
bool copyCleanBasePeFile(const std::filesystem::path& srcExe,
                         const std::filesystem::path& dstExe,
                         u64* outCopiedBytes = nullptr,
                         std::string* outError = nullptr);

// Inspects the FRMP footer and directory of an executable without decompressing payloads.
// If verifyFullChecksum is true, streams and verifies the full payloadChecksum as well.
bool inspectPlayerOverlay(const std::filesystem::path& exePath,
                          OverlayInfo& outInfo,
                          bool verifyFullChecksum = false,
                          std::string* outError = nullptr);

// Reads and decompresses a single entry from a FRMP overlay (optionally restricted to one block).
bool readOverlayEntry(const std::filesystem::path& exePath,
                      std::string_view entryPath,
                      std::vector<u8>& outBytes,
                      std::string_view blockName = {},
                      std::string* outError = nullptr);

// Copies a complete block slice verbatim (without re-compressing) from a source FRMP overlay.
bool readOverlayVerbatimBlock(const std::filesystem::path& exePath,
                              std::string_view blockName,
                              OverlayVerbatimBlock& outBlock,
                              std::string* outError = nullptr);

// Extracts all entries under `pathPrefix` (e.g. "files/") from a block into `dstDir`.
// Existing files with matching rawSize are skipped for fast repeat launches.
bool extractOverlayEntries(const std::filesystem::path& exePath,
                           std::string_view blockName,
                           std::string_view pathPrefix,
                           const std::filesystem::path& dstDir,
                           std::string* outError = nullptr);

// Parses manifest.json stored in a FRMP "player" block.
bool parsePlayerManifestJson(std::string_view jsonText, PlayerManifest& outManifest);

// Writes a clean base PE [0 .. basePeSize) + new FRMP overlay blocks into dstExePath.
bool writeExecutableWithOverlay(const std::filesystem::path& srcBaseExePath,
                                const std::filesystem::path& dstExePath,
                                u32 overlayFlags,
                                std::span<const OverlayWriteBlock> blocks,
                                std::span<const OverlayVerbatimBlock> verbatimBlocks,
                                std::string* outError = nullptr);

// Inspects a SceneStore (including wrapped __frameHashOpaqueAuthoring and frame.player-assets)
// to list all referenced plugin IDs, declared resources, and stock assets.
struct SceneAssetUsage {
    std::vector<std::string> usedPlugins;
    std::vector<std::string> declaredPlugins;
    std::vector<std::string> declaredResources;
    bool                     needCar    = false;
    bool                     needHuman  = false;
    bool                     usesAtomic = false;
};

bool analyzeSceneAssetUsage(const SceneStore& scene,
                            SceneAssetUsage& outUsage,
                            std::string* outError = nullptr);

struct ExePlayerExportOptions {
    std::filesystem::path hostExePath;     // Defaults to hostOverlayExecutablePath()
    std::filesystem::path sceneBaseDir;    // Directory of opened .hash for relative textures/HDRI/FileInstances
    std::filesystem::path appRootDir;      // Optional repo/app root fallback for dev builds
    std::string           title = "Frame";
    const ViewportCamera* perspectiveCamera = nullptr;
};

// Exports a self-contained single-file EXE Player (.exe) containing ONLY:
//   - Clean base PE [0 .. basePeSize) (never copies web-exporter!)
//   - "player" FRMP block (manifest.json + scene.hash + all external textures,
//     HDRI environments, linked File Instances recursively with companions,
//     and frame.player-assets resources)
//   - "plugin:atomic" FRMP block ONLY if the scene actually uses the atomic plugin
bool exportSceneToExePlayerFile(const SceneStore& scene,
                                std::span<const CanonicalMesh> meshes,
                                const std::filesystem::path& dstExePath,
                                const ExePlayerExportOptions& opts,
                                std::string* outError = nullptr);

bool exportSceneToExePlayerBytes(const SceneStore& scene,
                                 std::span<const CanonicalMesh> meshes,
                                 std::vector<u8>& outBytes,
                                 const ExePlayerExportOptions& opts,
                                 std::string* outError = nullptr);

} // namespace frame::io

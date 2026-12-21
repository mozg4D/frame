#pragma once

#include "core/types.hpp"

#include <filesystem>
#include <string_view>
#include <vector>

namespace frame::gpu {

// Reads and decompresses a file from the embedded FRMB RCDATA resource (e.g. "shaders/visbuf_ms.dxil").
// Returns false if no embedded bundle is linked or the entry does not exist.
bool readEmbeddedFile(std::string_view key, std::vector<u8>& outBytes);

// Returns true if an embedded FRMB resource bundle is linked into this executable.
bool hasEmbeddedBundle();

// Ensures Agility SDK 621 DLLs are available when running as a standalone single-file Frame.exe.
// If <exeDir>/D3D12/D3D12Core.dll already exists on disk, returns an empty path (use default PE export).
// Otherwise extracts embedded D3D12Core.dll + D3D12StateObjectCompiler.dll once into
// %LOCALAPPDATA%\Frame\runtime_621\D3D12\ and returns that absolute directory path.
std::filesystem::path ensureEmbeddedAgilitySdk(const std::filesystem::path& exeDir);

// On Windows 10 / Windows 11 builds that lack ID3D12SDKConfiguration1::CreateDeviceFactory,
// transparently mirrors ONLY the clean base PE [0 .. basePeSize) into %LOCALAPPDATA%\Frame\runtime_621_<hash>\Frame.exe
// (beside D3D12\D3D12Core.dll) and forwards execution with identical CLI args, CWD, stdio handles, and
// --player-payload="<origExe>" whenever origExe carries a FRMP overlay (EXE Player or modular editor blocks).
// Returns true if execution was forwarded (outExitCode holds child exit code and caller should immediately return).
bool relaunchFromAgilityCacheIfNeeded(const std::filesystem::path& exePath,
                                      const std::filesystem::path& agilitySdkDir,
                                      int& outExitCode);

// Helper used by relaunchFromAgilityCacheIfNeeded (and unit-testable on any Windows build):
// copies ONLY the clean base PE [0 .. basePeSize) (stripping any FRMP0001 overlay) into runtimeRoot/Frame.exe.
bool prepareCleanAgilityCachedExe(const std::filesystem::path& exePath,
                                  const std::filesystem::path& runtimeRoot,
                                  std::filesystem::path& outCachedExe,
                                  bool& outHasOverlay);

// Ensures embedded stock models (models/*.hash) and built-in textures (textures/*) are extracted once
// into %LOCALAPPDATA%\Frame\runtime_621\assets\ when not already present beside the executable.
// Returns the extracted root directory (or empty path if no embedded assets exist).
std::filesystem::path ensureEmbeddedAssets(const std::filesystem::path& exeDir);

// Returns a per-user cache root under %LOCALAPPDATA%\Frame (or temp fallback).
std::filesystem::path getFrameAppCacheRoot();

// Extracts embedded (or sibling dev-build) frame-hub.exe to %LOCALAPPDATA%\Frame\frame-hub.exe
// and silently triggers `frame-hub.exe --install-mcp` once so installed AI clients
// (Antigravity, Claude Code, Codex, Cursor) discover Frame automatically regardless of Frame.exe's path.
std::filesystem::path ensureEmbeddedMcpHub(const std::filesystem::path& exeDir);

} // namespace frame::gpu

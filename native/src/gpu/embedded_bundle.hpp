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
// transparently mirrors the single-file exe into %LOCALAPPDATA%\Frame\runtime_621\ (beside D3D12\D3D12Core.dll)
// and forwards execution with identical CLI args, CWD, and stdio handles so Agility SDK 621 loads via PE export.
// Returns true if execution was forwarded (outExitCode holds child exit code and caller should immediately return).
bool relaunchFromAgilityCacheIfNeeded(const std::filesystem::path& exePath,
                                      const std::filesystem::path& agilitySdkDir,
                                      int& outExitCode);

// Ensures embedded stock models (models/*.hash) and built-in textures (textures/*) are extracted once
// into %LOCALAPPDATA%\Frame\runtime_621\assets\ when not already present beside the executable.
// Returns the extracted root directory (or empty path if no embedded assets exist).
std::filesystem::path ensureEmbeddedAssets(const std::filesystem::path& exeDir);

} // namespace frame::gpu

#include "gpu/embedded_bundle.hpp"

#include "io/gzip_codec.hpp"
#include "io/player_overlay.hpp"

#include <d3d12.h>
#include <windows.h>
#include <wrl/client.h>

#include <cstdio>
#include <cstring>
#include <cwchar>
#include <fstream>
#include <mutex>
#include <span>
#include <string>
#include <unordered_map>

namespace frame::gpu {

namespace {

constexpr WORD kBundleResId = 101;

struct BundleEntry {
    u32 rawSize    = 0u;
    u32 gzSize     = 0u;
    u64 dataOffset = 0u;
};

struct BundleIndex {
    bool initialized = false;
    const u8* base   = nullptr;
    size_t    size   = 0u;
    std::wstring bundleTag = L"runtime_621";
    std::unordered_map<std::string, BundleEntry> entries;
};

std::mutex  gBundleMutex;
BundleIndex gBundle;

void ensureIndexLocked() {
    if (gBundle.initialized) return;
    gBundle.initialized = true;

    HMODULE mod = GetModuleHandleW(nullptr);
    HRSRC res = FindResourceW(mod, MAKEINTRESOURCEW(kBundleResId), RT_RCDATA);
    if (!res) return;
    const DWORD resSize = SizeofResource(mod, res);
    if (resSize < 8u) return;
    HGLOBAL loaded = LoadResource(mod, res);
    if (!loaded) return;
    const u8* ptr = static_cast<const u8*>(LockResource(loaded));
    if (!ptr || std::memcmp(ptr, "FRMB", 4) != 0) return;

    u32 count = 0u;
    std::memcpy(&count, ptr + 4, sizeof(u32));
    size_t pos = 8u;
    if (count > (resSize - pos) / 20u) return;
    gBundle.base = ptr;
    gBundle.size = static_cast<size_t>(resSize);
    gBundle.entries.reserve(count);

    for (u32 i = 0u; i < count; ++i) {
        if (pos + 20u > gBundle.size) {
            gBundle.entries.clear();
            gBundle.base = nullptr;
            return;
        }
        u32 nameLen = 0u, rawSz = 0u, gzSz = 0u;
        u64 dataOff = 0u;
        std::memcpy(&nameLen, ptr + pos + 0u, 4u);
        std::memcpy(&rawSz,   ptr + pos + 4u, 4u);
        std::memcpy(&gzSz,    ptr + pos + 8u, 4u);
        std::memcpy(&dataOff, ptr + pos + 12u, 8u);
        pos += 20u;
        if (nameLen > gBundle.size - pos || dataOff > gBundle.size || gzSz > gBundle.size - dataOff) {
            gBundle.entries.clear();
            gBundle.base = nullptr;
            return;
        }
        std::string key(reinterpret_cast<const char*>(ptr + pos), nameLen);
        pos += nameLen;
        gBundle.entries.emplace(std::move(key), BundleEntry{rawSz, gzSz, dataOff});
    }
    const u64 digest = io::overlayFnv1a64({ptr, gBundle.size});
    wchar_t hexBuf[32]{};
    std::swprintf(hexBuf, 32, L"runtime_621_%016llx", static_cast<unsigned long long>(digest));
    gBundle.bundleTag = hexBuf;
}

std::filesystem::path getFrameAppCacheRootImpl() {
    wchar_t buf[MAX_PATH]{};
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
    if (n > 0u && n < MAX_PATH) {
        return std::filesystem::path(buf) / L"Frame";
    }
    const DWORD tn = GetTempPathW(MAX_PATH, buf);
    if (tn > 0u && tn < MAX_PATH) {
        return std::filesystem::path(buf) / L"Frame";
    }
    return std::filesystem::temp_directory_path() / L"Frame";
}

std::filesystem::path getFrameRuntimeCacheDir() {
    std::wstring tag = gBundle.bundleTag.empty() ? L"runtime_621" : gBundle.bundleTag;
    return getFrameAppCacheRootImpl() / tag;
}

bool copyPrefixBytesAtomically(const std::filesystem::path& srcPath, u64 byteCount, const std::filesystem::path& dstPath) {
    std::error_code ec;
    std::filesystem::create_directories(dstPath.parent_path(), ec);
    std::filesystem::path tmpPath = dstPath;
    tmpPath += L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    u64 copied = 0;
    if (!io::copyCleanBasePeFile(srcPath, tmpPath, &copied) || copied != byteCount) {
        std::filesystem::remove(tmpPath, ec);
        return false;
    }
    if (!MoveFileExW(tmpPath.c_str(), dstPath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        std::filesystem::remove(tmpPath, ec);
        const auto existSz = std::filesystem::file_size(dstPath, ec);
        return (!ec && existSz == static_cast<uintmax_t>(byteCount));
    }
    return true;
}

bool unpackEntry(std::string_view key, const BundleEntry& ent, const u8* base, std::vector<u8>& out) {
    std::string error;
    out.clear();
    out.reserve(ent.rawSize);
    if (io::gzipDecompress({base + ent.dataOffset, ent.gzSize}, out, ent.rawSize, &error) &&
        out.size() == ent.rawSize) return true;
    std::fprintf(stderr, "[FrameBundle] Cannot unpack %.*s: %s\n", static_cast<int>(key.size()), key.data(),
                 error.empty() ? "size differs from directory" : error.c_str());
    out.clear();
    return false;
}

bool extractEntryIfNeeded(const std::string& key, const BundleEntry& ent, const u8* base, const std::filesystem::path& dstPath) {
    std::error_code ec;
    if (std::filesystem::exists(dstPath, ec) && !ec) {
        const auto existingSz = std::filesystem::file_size(dstPath, ec);
        if (!ec && existingSz == static_cast<uintmax_t>(ent.rawSize)) {
            return true;
        }
    }
    std::filesystem::create_directories(dstPath.parent_path(), ec);

    std::vector<u8> raw;
    if (!unpackEntry(key, ent, base, raw)) return false;

    // Write atomically via sibling temp file so concurrent launches never see a half-written DLL
    std::filesystem::path tmpPath = dstPath;
    tmpPath += L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    {
        std::ofstream f(tmpPath, std::ios::binary | std::ios::trunc);
        if (!f.is_open()) return false;
        f.write(reinterpret_cast<const char*>(raw.data()), static_cast<std::streamsize>(raw.size()));
        if (!f.good()) return false;
    }
    if (!MoveFileExW(tmpPath.c_str(), dstPath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        // On Windows a running EXE cannot be overwritten in-place, but it CAN be renamed aside.
        std::filesystem::path oldPath = dstPath;
        oldPath += L".old";
        MoveFileExW(dstPath.c_str(), oldPath.c_str(), MOVEFILE_REPLACE_EXISTING);
        if (!MoveFileExW(tmpPath.c_str(), dstPath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            // Another concurrent instance may already have extracted & locked the DLL — verify target size
            std::filesystem::remove(tmpPath, ec);
            const auto existingSz = std::filesystem::file_size(dstPath, ec);
            return (!ec && existingSz == static_cast<uintmax_t>(ent.rawSize));
        }
    }
    return true;
}

} // namespace

bool hasEmbeddedBundle() {
    std::lock_guard<std::mutex> lk(gBundleMutex);
    ensureIndexLocked();
    return gBundle.base != nullptr && !gBundle.entries.empty();
}

bool readEmbeddedFile(std::string_view key, std::vector<u8>& outBytes) {
    const u8* base = nullptr;
    BundleEntry ent{};
    {
        std::lock_guard<std::mutex> lk(gBundleMutex);
        ensureIndexLocked();
        if (!gBundle.base) return false;
        auto it = gBundle.entries.find(std::string(key));
        if (it == gBundle.entries.end()) return false;
        base = gBundle.base;
        ent  = it->second;
    }
    return unpackEntry(key, ent, base, outBytes);
}

std::filesystem::path ensureEmbeddedAgilitySdk(const std::filesystem::path& exeDir) {
    std::error_code ec;
    // If local D3D12\D3D12Core.dll sits beside the exe (dev builds), use the standard PE export path!
    if (std::filesystem::exists(exeDir / "D3D12" / "D3D12Core.dll", ec) && !ec) {
        return {};
    }

    const u8* base = nullptr;
    std::vector<std::pair<std::string, BundleEntry>> dllEntries;
    {
        std::lock_guard<std::mutex> lk(gBundleMutex);
        ensureIndexLocked();
        if (!gBundle.base) return {};
        base = gBundle.base;
        for (const auto& [k, v] : gBundle.entries) {
            if (k.starts_with("D3D12/")) dllEntries.push_back({k, v});
        }
    }
    if (dllEntries.empty()) return {};

    const std::filesystem::path d3dDir = getFrameRuntimeCacheDir() / L"D3D12";
    bool coreOk = false;
    for (const auto& [k, ent] : dllEntries) {
        const std::string fname = k.substr(6u);
        const std::filesystem::path dst = d3dDir / std::filesystem::path(fname);
        const bool ok = extractEntryIfNeeded(k, ent, base, dst);
        if (fname == "D3D12Core.dll" && ok) coreOk = true;
    }
    return coreOk ? d3dDir : std::filesystem::path{};
}

bool prepareCleanAgilityCachedExe(const std::filesystem::path& exePath,
                                  const std::filesystem::path& runtimeRoot,
                                  std::filesystem::path& outCachedExe,
                                  bool& outHasOverlay) {
    outCachedExe.clear();
    outHasOverlay = false;
    u64 cleanPeBytes = 0u;
    if (!io::detectCleanBasePeSize(exePath, cleanPeBytes) || cleanPeBytes == 0u) return false;
    std::error_code ec;
    const auto fileBytes = std::filesystem::file_size(exePath, ec);
    if (ec || fileBytes < cleanPeBytes) return false;
    outHasOverlay = fileBytes != cleanPeBytes;
    const std::filesystem::path cachedExe = runtimeRoot / L"Frame.exe";
    if (std::filesystem::exists(cachedExe, ec) && !ec) {
        const auto dstSz = std::filesystem::file_size(cachedExe, ec);
        if (!ec && dstSz == static_cast<uintmax_t>(cleanPeBytes)) {
            // If exePath has no overlay and mtime differs (e.g. local rebuild with identical size), refresh it.
            if (outHasOverlay) {
                outCachedExe = cachedExe;
                return true;
            }
            const auto srcTm = std::filesystem::last_write_time(exePath, ec);
            const auto dstTm = std::filesystem::last_write_time(cachedExe, ec);
            if (!ec && srcTm == dstTm) {
                outCachedExe = cachedExe;
                return true;
            }
        }
    }

    if (copyPrefixBytesAtomically(exePath, cleanPeBytes, cachedExe)) {
        if (!outHasOverlay) {
            const auto srcTm = std::filesystem::last_write_time(exePath, ec);
            if (!ec) std::filesystem::last_write_time(cachedExe, srcTm, ec);
        }
        outCachedExe = cachedExe;
        return true;
    }

    // Fallback if Frame.exe is locked by another running instance of a different base size
    const std::filesystem::path altExe = runtimeRoot / (L"Frame_" + std::to_wstring(cleanPeBytes) + L".exe");
    if (std::filesystem::exists(altExe, ec) && !ec &&
        std::filesystem::file_size(altExe, ec) == static_cast<uintmax_t>(cleanPeBytes) && !ec) {
        outCachedExe = altExe;
        return true;
    }
    if (copyPrefixBytesAtomically(exePath, cleanPeBytes, altExe)) {
        outCachedExe = altExe;
        return true;
    }
    return false;
}

bool relaunchFromAgilityCacheIfNeeded(const std::filesystem::path& exePath,
                                      const std::filesystem::path& agilitySdkDir,
                                      int& outExitCode) {
    outExitCode = 0;
    if (agilitySdkDir.empty()) return false;

    // If OS natively supports ID3D12SDKConfiguration1 (Windows 11 23H2/24H2+), no relaunch is needed!
    Microsoft::WRL::ComPtr<ID3D12SDKConfiguration1> sdkConfig;
    if (SUCCEEDED(D3D12GetInterface(CLSID_D3D12SDKConfiguration, IID_PPV_ARGS(&sdkConfig))) && sdkConfig) {
        return false;
    }

    const std::filesystem::path runtimeRoot = agilitySdkDir.parent_path();
    std::error_code ec;
    if (std::filesystem::equivalent(exePath.parent_path(), runtimeRoot, ec) && !ec) {
        return false; // Already running from the Agility cache directory (avoid recursion)
    }

    std::filesystem::path cachedExe;
    bool hasOverlay = false;
    if (!prepareCleanAgilityCachedExe(exePath, runtimeRoot, cachedExe, hasOverlay)) {
        return false;
    }

    // Extract original command-line arguments after argv[0]
    std::wstring rawCmd = GetCommandLineW();
    std::wstring tail;
    if (!rawCmd.empty()) {
        size_t p = 0;
        if (rawCmd[0] == L'"') {
            const size_t q = rawCmd.find(L'"', 1);
            p = (q == std::wstring::npos) ? rawCmd.size() : q + 1;
        } else {
            while (p < rawCmd.size() && rawCmd[p] != L' ' && rawCmd[p] != L'\t') ++p;
        }
        tail = rawCmd.substr(p);
    }
    const bool origHasArgs = tail.find_first_not_of(L" \t") != std::wstring::npos;

    // Forward original executable path as --player-payload so the cached base PE reads FRMP
    // (either EXE Player scene/assets or editor detachable blocks) without duplicating heavy payloads!
    std::wstring payloadArg;
    if (hasOverlay && tail.find(L"--player-payload=") == std::wstring::npos) {
        payloadArg = L" --player-payload=\"" + exePath.wstring() + L"\"";
    }
    std::wstring cmdLine = L"\"" + cachedExe.wstring() + L"\"" + payloadArg + tail;

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(cachedExe.c_str(), cmdLine.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) {
        return false;
    }
    // Wait for child process when invoked with CLI flags (headless/pipe/screenshot), or return immediately on GUI double-click!
    if (origHasArgs) {
        WaitForSingleObject(pi.hProcess, INFINITE);
        DWORD code = 0;
        GetExitCodeProcess(pi.hProcess, &code);
        outExitCode = static_cast<int>(code);
    } else {
        outExitCode = 0;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

std::filesystem::path getFrameAppCacheRoot() {
    return getFrameAppCacheRootImpl();
}

std::filesystem::path ensureEmbeddedAssets(const std::filesystem::path& exeDir) {
    (void)exeDir;
    const u8* base = nullptr;
    std::vector<std::pair<std::string, BundleEntry>> assetEntries;
    {
        std::lock_guard<std::mutex> lk(gBundleMutex);
        ensureIndexLocked();
        if (!gBundle.base) return {};
        base = gBundle.base;
        for (const auto& [k, v] : gBundle.entries) {
            if (k.starts_with("models/") || k.starts_with("textures/")) {
                assetEntries.push_back({k, v});
            }
        }
    }
    if (assetEntries.empty()) return {};

    const std::filesystem::path assetsRoot = getFrameRuntimeCacheDir() / L"assets";
    for (const auto& [k, ent] : assetEntries) {
        const std::filesystem::path dst = assetsRoot / std::filesystem::path(k);
        extractEntryIfNeeded(k, ent, base, dst);
    }
    return assetsRoot;
}

std::filesystem::path ensureEmbeddedMcpHub(const std::filesystem::path& exeDir) {
    const std::filesystem::path dstPath = getFrameAppCacheRootImpl() / L"frame-hub.exe";
    std::error_code ec;
    std::filesystem::create_directories(dstPath.parent_path(), ec);

    bool ready = false;
    // Prefer embedded FRMB bin/frame-hub.exe; fall back to sibling dev-build frame-hub.exe
    const u8* base = nullptr;
    BundleEntry ent{};
    bool hasEmbeddedHub = false;
    {
        std::lock_guard<std::mutex> lk(gBundleMutex);
        ensureIndexLocked();
        if (gBundle.base) {
            auto it = gBundle.entries.find("bin/frame-hub.exe");
            if (it != gBundle.entries.end()) {
                base = gBundle.base;
                ent  = it->second;
                hasEmbeddedHub = true;
            }
        }
    }

    if (hasEmbeddedHub) {
        ready = extractEntryIfNeeded("bin/frame-hub.exe", ent, base, dstPath);
        if (!ready && std::filesystem::exists(dstPath, ec) && !ec) {
            // Existing frame-hub.exe is currently running & locked by an active AI chat — keep using it.
            ready = true;
        }
    } else {
        const std::filesystem::path devHub = exeDir / L"frame-hub.exe";
        if (std::filesystem::exists(devHub, ec) && !ec) {
            const auto srcSz = std::filesystem::file_size(devHub, ec);
            const auto dstSz = std::filesystem::exists(dstPath, ec) ? std::filesystem::file_size(dstPath, ec) : 0ull;
            if (dstSz != srcSz) {
                std::filesystem::copy_file(devHub, dstPath, std::filesystem::copy_options::overwrite_existing, ec);
            }
            ready = std::filesystem::exists(dstPath, ec) && !ec;
        } else {
            ready = std::filesystem::exists(dstPath, ec) && !ec;
        }
    }

    if (!ready) return {};

    // Run `frame-hub.exe --install-mcp` silently in background (no console window, idempotent)
    std::wstring cmdLine = L"\"" + dstPath.wstring() + L"\" --install-mcp";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(dstPath.c_str(), cmdLine.data(), nullptr, nullptr, FALSE,
                       CREATE_NO_WINDOW | DETACHED_PROCESS, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    return dstPath;
}

} // namespace frame::gpu

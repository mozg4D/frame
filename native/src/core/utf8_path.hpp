#pragma once

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>
#include <string_view>

namespace frame {

// Platform-agnostic UTF-8 <-> std::filesystem::path helpers.
// Avoids MSVC ANSI code-page conversion failures (e.g. Cyrillic/Unicode filenames on Windows).
inline std::filesystem::path pathFromUtf8(std::string_view utf8) {
    return std::filesystem::path(
        std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

inline std::string pathToUtf8(const std::filesystem::path& p) {
    const std::u8string u8s = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8s.data()), u8s.size());
}

// Reject Windows reserved DOS device names (CON, PRN, AUX, NUL, COM1..COM9, LPT1..LPT9),
// ignoring trailing spaces/dots and extensions (e.g. "sub/NUL.png", "COM1.txt").
inline bool isReservedWindowsDeviceName(std::string_view seg) noexcept {
    while (!seg.empty() && (seg.back() == ' ' || seg.back() == '.')) seg.remove_suffix(1u);
    if (const size_t dot = seg.find('.'); dot != std::string_view::npos) seg = seg.substr(0, dot);
    if (seg.size() < 3u || seg.size() > 4u) return false;
    char upper[4]{};
    for (size_t i = 0; i < seg.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(seg[i]);
        if (c >= 0x80u) return false;
        upper[i] = (c >= 'a' && c <= 'z') ? static_cast<char>(c - ('a' - 'A')) : static_cast<char>(c);
    }
    const std::string_view stem(upper, seg.size());
    if (stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL") return true;
    if (stem.size() == 4u && (stem.starts_with("COM") || stem.starts_with("LPT")) &&
        stem[3] >= '1' && stem[3] <= '9') {
        return true;
    }
    return false;
}

// Reject unsafe relative asset paths: empty, NUL, ':', leading slashes, reserved DOS device
// names, and optionally `..` segments.
inline bool hasUnsafeRelativePathSyntax(std::string_view relUtf8, bool allowDotDot) {
    if (relUtf8.empty() || relUtf8.find('\0') != std::string_view::npos) return true;
    if (relUtf8.find(':') != std::string_view::npos) return true;
    if (relUtf8.front() == '/' || relUtf8.front() == '\\') return true;
    size_t start = 0;
    while (start <= relUtf8.size()) {
        size_t end = start;
        while (end < relUtf8.size() && relUtf8[end] != '/' && relUtf8[end] != '\\') ++end;
        const std::string_view seg = relUtf8.substr(start, end - start);
        if (!seg.empty()) {
            if (!allowDotDot && seg == "..") return true;
            if (isReservedWindowsDeviceName(seg)) return true;
        }
        if (end >= relUtf8.size()) break;
        start = end + 1u;
    }
    return false;
}

#ifndef __EMSCRIPTEN__
// Returns true iff canonical path `candCanon` lies strictly inside `rootCanon`.
inline bool isPathContainedIn(const std::filesystem::path& candCanon,
                              const std::filesystem::path& rootCanon) {
    const std::filesystem::path rel = candCanon.lexically_relative(rootCanon);
    if (rel.empty() || rel == "." || rel.is_absolute()) return false;
    for (const auto& part : rel) {
        if (part == "..") return false;
    }
    return true;
}
#endif

// Resolve a companion asset path strictly within `baseDir` (blocks absolute paths,
// drive-prefixed paths, NTFS ADS ':', reserved DOS device names, NUL bytes,
// `..` traversal, and symlinks escaping `baseDir`).
inline bool resolveSafeRelativePath(const std::filesystem::path& baseDir,
                                    std::string_view relUtf8,
                                    std::filesystem::path& outResolved) {
#ifdef __EMSCRIPTEN__
    (void)baseDir; (void)relUtf8; (void)outResolved;
    return false;
#else
    if (hasUnsafeRelativePathSyntax(relUtf8, false)) return false;
    std::string norm(relUtf8);
    std::replace(norm.begin(), norm.end(), '\\', '/');
    const std::filesystem::path relPath = pathFromUtf8(norm);
    if (relPath.is_absolute() || relPath.has_root_name() || relPath.has_root_directory()) return false;
    for (const auto& part : relPath) {
        if (part == "..") return false;
    }
    std::error_code ec;
    const std::filesystem::path effectiveBase = baseDir.empty() ? std::filesystem::current_path(ec) : baseDir;
    if (ec || effectiveBase.empty()) return false;
    const std::filesystem::path baseNorm = std::filesystem::weakly_canonical(effectiveBase, ec);
    if (ec || baseNorm.empty()) return false;
    const std::filesystem::path cand = std::filesystem::weakly_canonical(baseNorm / relPath, ec);
    if (ec || cand.empty()) return false;
    if (!isPathContainedIn(cand, baseNorm)) return false;
    outResolved = cand;
    return true;
#endif
}

} // namespace frame

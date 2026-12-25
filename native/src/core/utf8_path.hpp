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

// Resolve a companion asset path strictly within `baseDir` (blocks absolute paths,
// drive-prefixed paths, NUL bytes, `..` traversal, and symlinks escaping `baseDir`).
inline bool resolveSafeRelativePath(const std::filesystem::path& baseDir,
                                    std::string_view relUtf8,
                                    std::filesystem::path& outResolved) {
    if (relUtf8.empty() || relUtf8.find('\0') != std::string_view::npos) return false;
    std::string norm(relUtf8);
    std::replace(norm.begin(), norm.end(), '\\', '/');
    if (norm.front() == '/' ||
        (norm.size() >= 2u && std::isalpha(static_cast<unsigned char>(norm[0])) && norm[1] == ':')) {
        return false;
    }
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
    const std::filesystem::path back = cand.lexically_relative(baseNorm);
    if (back.empty() || back == "." || back.is_absolute()) return false;
    for (const auto& part : back) {
        if (part == "..") return false;
    }
    outResolved = cand;
    return true;
}

} // namespace frame

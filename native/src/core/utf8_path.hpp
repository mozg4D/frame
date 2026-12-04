#pragma once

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

} // namespace frame

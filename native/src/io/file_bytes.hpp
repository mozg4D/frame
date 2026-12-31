#pragma once

#include "core/expansion_budget.hpp"
#include "core/utf8_path.hpp"

#include <filesystem>
#include <functional>
#ifndef __EMSCRIPTEN__
#include <fstream>
#endif
#include <limits>
#include <new>
#include <span>
#include <stdexcept>
#include <string>
#include <type_traits>

namespace frame::io {

using FileReadObserver = std::function<void(const std::filesystem::path&, std::span<const u8>, bool)>;

struct ImportFiles {
    std::filesystem::path directory;
    const FileReadObserver& observe;
};

#ifndef __EMSCRIPTEN__
// File-backed imports share sizing and short-read checks. A caller may supply
// the encoded field width of a format such as GLB, independent of free RAM.
template<class Buffer>
bool readFileBytes(const std::filesystem::path& path, Buffer& out, std::string* error = nullptr,
                   const ImportFiles* files = nullptr, u64 formatMax = UINT64_MAX) {
    static_assert(std::is_same_v<Buffer, std::vector<u8>> || std::is_same_v<Buffer, std::string>);
    out.clear();
    const auto fail = [&](const char* why) {
        if (files && files->observe) files->observe(path, {}, false);
        if (error) *error = std::string(why) + ": " + pathToUtf8(path);
        return false;
    };
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) return fail("Failed to open file");
    const std::streamoff size = file.tellg();
    if (size < 0 || !file.seekg(0)) return fail("Failed to measure file");
    const auto n = static_cast<u64>(size);
    if (n > formatMax || n > out.max_size() || n > static_cast<u64>(std::numeric_limits<std::streamsize>::max()))
        return fail("File size exceeds addressable storage");
    if (n > out.capacity() && n > ExpansionBudget::remainingBytes()) return fail("Insufficient memory to read file");
#if defined(__cpp_exceptions)
    try {
#endif
        if constexpr (std::is_same_v<Buffer, std::string>) {
            out.resize_and_overwrite(static_cast<size_t>(n), [&](char* data, size_t count) {
                if (count) file.read(data, static_cast<std::streamsize>(count));
                return file ? count : 0;
            });
        } else {
            out.resize(static_cast<size_t>(n));
            if (n) file.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(n));
        }
#if defined(__cpp_exceptions)
    } catch (const std::bad_alloc&) {
        return fail("Insufficient memory to read file");
    } catch (const std::length_error&) {
        return fail("File size exceeds addressable storage");
    }
#endif
    if (file) {
        if (files && files->observe) files->observe(path, {reinterpret_cast<const u8*>(out.data()), out.size()}, true);
        return true;
    }
    out.clear();
    return fail("Truncated file");
}

inline bool writeFileBytes(std::ofstream& file, std::span<const u8> bytes) {
    if (bytes.size() > static_cast<u64>(std::numeric_limits<std::streamsize>::max()))
        file.setstate(std::ios::failbit);
    else if (!bytes.empty())
        file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return file.good();
}

inline bool writeFileBytes(const std::filesystem::path& path, std::span<const u8> bytes, std::string* error) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (file.is_open()) {
        writeFileBytes(file, bytes);
        file.close();
        if (file.good()) return true;
    }
    if (error) *error = "Failed to write file: " + pathToUtf8(path);
    return false;
}

#endif

} // namespace frame::io

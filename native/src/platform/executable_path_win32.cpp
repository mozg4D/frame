#include "platform/executable_path.hpp"

#include <windows.h>
#include <string>

namespace frame::platform {

std::filesystem::path executablePath() {
    std::wstring name(MAX_PATH, L'\0');
    for (;;) {
        const auto length = GetModuleFileNameW(nullptr, name.data(), static_cast<DWORD>(name.size()));
        if (!length) return {};
        if (length < name.size()) {
            name.resize(length);
            return std::filesystem::path(std::move(name));
        }
        name.resize(2 * name.size());
    }
}

} // namespace frame::platform

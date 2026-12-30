#include "io/file_policy.hpp"
#include "scene/scene_data.hpp"

#include "core/frame_value.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <limits>
#include <unordered_set>

namespace frame::io::policy {

namespace {

inline constexpr std::array<std::string_view, 12> kModelExts = {
    ".hash", ".stl", ".obj", ".gltf", ".glb", ".ply",
    ".vtk",  ".3mf", ".svg", ".step", ".stp", ".dxf",
};

inline constexpr std::array<std::string_view, 14> kExportFormats = {
    "hash", "stl", "obj", "glb", "gltf", "ply", "vtk",
    "3mf",  "step", "stp", "svg", "dxf", "html", "exe",
};

inline std::string toLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) out.push_back(static_cast<char>(std::tolower(c)));
    return out;
}

bool isReservedWindowsDevice(std::string_view seg) noexcept {
    while (!seg.empty() && (seg.back() == ' ' || seg.back() == '.')) seg.remove_suffix(1u);
    if (const size_t dot = seg.find('.'); dot != std::string_view::npos) seg = seg.substr(0, dot);
    if (seg.size() < 3u || seg.size() > 4u) return false;
    char up[5]{};
    for (size_t i = 0; i < seg.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(seg[i]);
        if (c >= 0x80u) return false;
        up[i] = static_cast<char>(std::toupper(c));
    }
    const std::string_view sv(up, seg.size());
    if (sv == "CON" || sv == "PRN" || sv == "AUX" || sv == "NUL") return true;
    if (sv.size() == 4u && (sv.starts_with("COM") || sv.starts_with("LPT")) &&
        sv[3] >= '1' && sv[3] <= '9') {
        return true;
    }
    return false;
}

bool isValidPluginId(std::string_view s) noexcept {
    if (s.empty()) return false;
    const auto isAlnumLower = [](unsigned char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
    };
    if (!isAlnumLower(static_cast<unsigned char>(s[0]))) return false;
    for (size_t i = 1; i < s.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (!isAlnumLower(c) && c != '-') return false;
    }
    return true;
}

bool hasControlOrBackslash(std::string_view s) noexcept {
    for (unsigned char c : s) {
        if (c < 0x20u || c == '\\') return true;
    }
    return false;
}

std::string hexU64(u64 v) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(16u, '0');
    for (int i = 15; i >= 0; --i) {
        out[static_cast<size_t>(i)] = kHex[v & 0xFu];
        v >>= 4u;
    }
    return out;
}

} // namespace

const char* fileErrorCode(FileError err) noexcept {
    switch (err) {
    case FileError::Ok:                   return "OK";
    case FileError::InvalidArgument:      return "INVALID_ARGUMENT";
    case FileError::OutsideContainment:   return "SOURCE_OUTSIDE_FOLDER";
    case FileError::ReservedDeviceName:   return "INVALID_ARGUMENT";
    case FileError::UnsupportedScheme:    return "INVALID_ARGUMENT";
    case FileError::UnsupportedExtension: return "INVALID_ARGUMENT";
    case FileError::CyclicDependency:     return "INVALID_ARGUMENT";
    case FileError::FileTargetRequired:   return "INVALID_ARGUMENT";
    case FileError::FileExists:           return "FILE_EXISTS";
    case FileError::FileConflict:         return "FILE_CONFLICT";
    case FileError::Busy:                 return "BUSY";
    case FileError::MaterialUnresolved:   return "INVALID_STATE";
    case FileError::InvalidPlayerAssets:  return "INVALID_ARGUMENT";
    }
    return "INVALID_ARGUMENT";
}

bool isSupportedModelExtension(std::string_view filename) noexcept {
    if (filename.empty()) return false;
    const size_t cut = filename.find_first_of("?#");
    if (cut != std::string_view::npos) filename = filename.substr(0, cut);
    const size_t dot = filename.rfind('.');
    if (dot == std::string_view::npos) return false;
    const std::string ext = toLowerAscii(filename.substr(dot));
    for (std::string_view ok : kModelExts) {
        if (ext == ok) return true;
    }
    return false;
}

FileError normalizeContainedRelativePath(std::string_view rel,
                                         bool allowLeadingDotDot,
                                         std::string& outNormalized,
                                         std::string* outError) {
    outNormalized.clear();
    if (rel.empty()) {
        if (outError) *outError = "Relative path must not be empty";
        return FileError::InvalidArgument;
    }
    for (unsigned char c : rel) {
        if (c < 0x20u) {
            if (outError) *outError = "Path contains control characters";
            return FileError::InvalidArgument;
        }
        if (c == ':') {
            if (outError) *outError = "Relative path must not contain drive or scheme colons";
            return FileError::UnsupportedScheme;
        }
    }
    if (rel[0] == '/' || rel[0] == '\\') {
        if (outError) *outError = "Expected a relative path";
        return FileError::InvalidArgument;
    }

    std::vector<std::string_view> stack;
    u32 leadingUp = 0u;
    size_t pos = 0u;
    while (pos < rel.size()) {
        size_t next = rel.find_first_of("/\\", pos);
        if (next == std::string_view::npos) next = rel.size();
        const std::string_view seg = rel.substr(pos, next - pos);
        pos = next + 1u;
        if (seg.empty() || seg == ".") continue;
        if (seg == "..") {
            if (!stack.empty()) {
                stack.pop_back();
            } else if (allowLeadingDotDot) {
                ++leadingUp;
            } else {
                if (outError) *outError = "Choose a project folder containing the linked file";
                return FileError::OutsideContainment;
            }
            continue;
        }
        if (isReservedWindowsDevice(seg)) {
            if (outError) *outError = "Reserved device name in path";
            return FileError::ReservedDeviceName;
        }
        stack.push_back(seg);
    }

    if (leadingUp == 0u && stack.empty()) {
        if (outError) *outError = "Path resolves to empty";
        return FileError::InvalidArgument;
    }

    for (u32 i = 0u; i < leadingUp; ++i) {
        if (!outNormalized.empty()) outNormalized.push_back('/');
        outNormalized.append("..");
    }
    for (std::string_view s : stack) {
        if (!outNormalized.empty()) outNormalized.push_back('/');
        outNormalized.append(s);
    }
    return FileError::Ok;
}

std::string computeDependencyDigest(std::span<const std::pair<std::string_view, std::string_view>> pairs) {
    if (pairs.empty()) return {};
    if (pairs.size() == 1u) return std::string(pairs[0].second);
    std::vector<std::pair<std::string_view, std::string_view>> sorted(pairs.begin(), pairs.end());
    std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) {
        return a.first != b.first ? a.first < b.first : a.second < b.second;
    });
    u64 hash = 14695981039346656037ull;
    const auto mix = [&](std::string_view value) {
        for (const unsigned char c : value) {
            hash ^= c;
            hash *= 1099511628211ull;
        }
        hash ^= 0u;
        hash *= 1099511628211ull;
    };
    for (const auto& [path, sig] : sorted) {
        mix(path);
        mix(sig);
    }
    return "dependencies:" + hexU64(hash);
}

FileError validateFileGraphCycles(u32 nodeCount,
                                  std::span<const std::pair<u32, u32>> edges,
                                  std::string* outError) {
    if (edges.empty()) return FileError::Ok;
    if (nodeCount > (1u << 22)) {
        if (outError) *outError = "File graph node count exceeds safe limit";
        return FileError::InvalidArgument;
    }
    std::vector<std::vector<u32>> adj(nodeCount);
    for (const auto& [u, v] : edges) {
        if (u >= nodeCount || v >= nodeCount) {
            if (outError) *outError = "File graph edge out of range";
            return FileError::InvalidArgument;
        }
        if (u == v) {
            if (outError) *outError = "Cyclic linked file reference";
            return FileError::CyclicDependency;
        }
        adj[u].push_back(v);
    }

    // Iterative 3-color DFS (0=unvisited, 1=on-stack, 2=done).
    std::vector<u8> color(nodeCount, 0u);
    std::vector<std::pair<u32, size_t>> stack;
    for (u32 start = 0u; start < nodeCount; ++start) {
        if (color[start] != 0u) continue;
        color[start] = 1u;
        stack.emplace_back(start, 0u);
        while (!stack.empty()) {
            auto& [u, idx] = stack.back();
            if (idx < adj[u].size()) {
                const u32 v = adj[u][idx++];
                if (color[v] == 1u) {
                    if (outError) *outError = "Cyclic linked file reference";
                    return FileError::CyclicDependency;
                }
                if (color[v] == 0u) {
                    color[v] = 1u;
                    stack.emplace_back(v, 0u);
                }
            } else {
                color[u] = 2u;
                stack.pop_back();
            }
        }
    }
    return FileError::Ok;
}

FileError validateExportRequest(std::string_view format,
                                std::string_view filename,
                                bool hasIds,
                                bool strictMaterials,
                                u32 materialWarningCount,
                                bool allowNonHashPartExport,
                                std::string* outError) {
    if (!format.empty() && format[0] == '.') format.remove_prefix(1u);
    const std::string fmt = format.empty() ? std::string("hash") : toLowerAscii(format);
    bool fmtOk = false;
    for (std::string_view f : kExportFormats) {
        if (fmt == f) { fmtOk = true; break; }
    }
    if (!fmtOk) {
        if (outError) *outError = "Unsupported export format: " + fmt;
        return FileError::UnsupportedExtension;
    }
    if (!filename.empty()) {
        for (unsigned char c : filename) {
            if (c < 0x20u || c == '/' || c == '\\') {
                if (outError) *outError = "Expected a filename ending in ." + fmt;
                return FileError::InvalidArgument;
            }
        }
        const std::string lowName = toLowerAscii(filename);
        const std::string suffix = "." + fmt;
        if (lowName.size() <= suffix.size() || !lowName.ends_with(suffix)) {
            if (outError) *outError = "Expected a filename ending in ." + fmt;
            return FileError::InvalidArgument;
        }
    }
    if (hasIds && fmt != "hash" && !allowNonHashPartExport) {
        if (outError) *outError = "Part export currently requires HASH";
        return FileError::InvalidArgument;
    }
    if (strictMaterials && materialWarningCount > 0u) {
        if (outError) *outError = "Pre-save material check failed with unresolved material warning(s)";
        return FileError::MaterialUnresolved;
    }
    return FileError::Ok;
}

FileError validateExportReadRange(u64 totalBytes,
                                  i64 offset,
                                  i64 length,
                                  u64& outEnd,
                                  std::string* outError) {
    outEnd = 0u;
    if (offset < 0 || length <= 0 || static_cast<u64>(offset) > totalBytes) {
        if (outError) *outError = "Offset exceeds file size or length <= 0";
        return FileError::InvalidArgument;
    }
    const u64 offU = static_cast<u64>(offset);
    const u64 lenU = static_cast<u64>(length);
    const u64 rem = totalBytes - offU;
    outEnd = offU + std::min(lenU, rem);
    return FileError::Ok;
}

FileError validateFileRequest(std::string_view action, std::string* outError) {
    if (action == "open" || action == "save" || action == "saveAs" || action == "export") {
        return FileError::Ok;
    }
    if (outError) *outError = "Invalid file request action (expected open|save|saveAs|export)";
    return FileError::InvalidArgument;
}

SyncDecision evaluateProjectSync(bool bound,
                                 bool localDirty,
                                 bool externalDirty,
                                 bool isReload,
                                 std::string_view openBaseVer,
                                 std::string_view diskVer,
                                 std::string_view reqBaseVer,
                                 std::string_view reqDiskVer,
                                 std::string* outError) {
    SyncDecision d{};
    if (!bound) {
        d.nextState = 0u;
        if (isReload) {
            d.error = FileError::FileTargetRequired;
            if (outError) *outError = "No open file to reload";
        }
        return d;
    }
    if (isReload) {
        if (reqBaseVer != openBaseVer) {
            d.error = FileError::FileConflict;
            d.nextState = 3u;
            d.isConflict = true;
            if (outError) *outError = "CONFLICT: Stale baseVersion token; reread scene.file before reloading";
            return d;
        }
        if (reqDiskVer != diskVer) {
            d.error = FileError::FileConflict;
            d.nextState = 3u;
            d.isConflict = true;
            if (outError) *outError = "CONFLICT: Stale version token; reread scene.file.changes before reloading";
            return d;
        }
        d.nextState = 2u;
        d.shouldReload = true;
        return d;
    }
    if (externalDirty) {
        if (localDirty) {
            d.error = FileError::FileConflict;
            d.nextState = 3u;
            d.isConflict = true;
            if (outError) *outError = "CONFLICT: External disk modification detected while local changes exist; reload or saveAs";
            return d;
        }
        d.nextState = 2u;
        d.shouldReload = true;
        return d;
    }
    d.nextState = 1u;
    return d;
}

FileError parsePlayerAssetsRecords(std::span<const PlayerAssetsRecordRef> records,
                                   PlayerAssetsSpec& out,
                                   std::string* outError) {
    out = {};
    std::unordered_set<std::string> resSet, plugSet, stockSet;

    for (const auto& rec : records) {
        if (rec.version != 1.0 || !rec.value || rec.value->kind != hash::FrameValue::Kind::Object) {
            if (outError) *outError = "Invalid Player assets declaration: " + std::string(rec.name);
            return FileError::InvalidPlayerAssets;
        }
        for (const auto& [key, list] : rec.value->objectVal) {
            if (key != "resources" && key != "plugins" && key != "stock") {
                if (outError) *outError = "Invalid Player assets declaration: " + std::string(rec.name);
                return FileError::InvalidPlayerAssets;
            }
            if (list.kind == hash::FrameValue::Kind::Undefined) continue;
            if (list.kind != hash::FrameValue::Kind::Array) {
                if (outError) *outError = "Invalid Player assets declaration: " + std::string(rec.name);
                return FileError::InvalidPlayerAssets;
            }
            for (const auto& item : list.arrayVal) {
                if (item.kind != hash::FrameValue::Kind::String || item.strVal.empty() ||
                    hasControlOrBackslash(item.strVal)) {
                    if (outError) *outError = "Invalid Player " + key + ": " + std::string(rec.name);
                    return FileError::InvalidPlayerAssets;
                }
                if (key == "resources") {
                    if (item.strVal.starts_with("__frame_files__/")) {
                        if (outError) *outError = "Reserved Player resource path";
                        return FileError::InvalidPlayerAssets;
                    }
                    if (resSet.insert(item.strVal).second) out.resources.push_back(item.strVal);
                } else if (key == "plugins") {
                    if (!isValidPluginId(item.strVal)) {
                        if (outError) *outError = "Invalid Player plugins: " + std::string(rec.name);
                        return FileError::InvalidPlayerAssets;
                    }
                    if (plugSet.insert(item.strVal).second) out.plugins.push_back(item.strVal);
                } else {
                    if (item.strVal != "car" && item.strVal != "human") {
                        if (outError) *outError = "Invalid Player stock: " + std::string(rec.name);
                        return FileError::InvalidPlayerAssets;
                    }
                    if (item.strVal == "car") out.needCar = true;
                    if (item.strVal == "human") out.needHuman = true;
                    if (stockSet.insert(item.strVal).second) out.stock.push_back(item.strVal);
                }
            }
        }
    }
    return FileError::Ok;
}

FileError parsePlayerAssetsEnvelopes(std::span<const frame::AuthorEnvelope* const> envelopes,
                                     PlayerAssetsSpec& out,
                                     std::string* outError) {
    std::vector<hash::FrameValue> decoded;
    std::vector<PlayerAssetsRecordRef> refs;
    for (const auto* env : envelopes) {
        if (!env) continue;
        for (const auto& [id, rec] : env->records) {
            if (rec.kind != "opaque" || rec.format != "frame.player-assets") continue;
            hash::FrameValue val{};
            if (rec.rawDataValue.empty() || !hash::decodeFrameValue(rec.rawDataValue, val)) {
                if (outError) *outError = "Invalid Player assets declaration: " + id;
                return FileError::InvalidPlayerAssets;
            }
            decoded.push_back(std::move(val));
            refs.push_back({rec.name.empty() ? std::string_view(id) : std::string_view(rec.name), rec.payloadVersion, nullptr});
        }
    }
    for (size_t i = 0; i < decoded.size(); ++i) refs[i].value = &decoded[i];
    return parsePlayerAssetsRecords(refs, out, outError);
}

} // namespace frame::io::policy

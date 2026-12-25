#include "io/player_overlay.hpp"

#include "core/job_system.hpp"
#include "core/utf8_path.hpp"
#include "io/gzip_codec.hpp"
#include "io/hash_codec.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstring>
#include <fstream>
#include <mutex>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace frame::io {

namespace {

constexpr char kFooterMagic[8] = {'F', 'R', 'M', 'P', '0', '0', '0', '1'};
constexpr char kDirMagic[4]    = {'F', 'R', 'M', 'D'};
constexpr size_t kCopyChunkBytes = 64u * 1024u;
constexpr u32 kMaxOverlayBlocks  = 64u;
constexpr u32 kMaxOverlayEntries = 16384u;
constexpr u64 kMaxDirBytes            = 16ull * 1024ull * 1024ull;
constexpr u64 kMaxOverlayEntryRawBytes = 512ull * 1024ull * 1024ull;

std::mutex            gHostOverlayMutex;
std::filesystem::path gHostOverlayExePath;
EmbeddedAssetLookupFn gEmbeddedAssetLookup;

u16 rdU16LE(const u8* p) {
    return static_cast<u16>(static_cast<u16>(p[0]) | (static_cast<u16>(p[1]) << 8u));
}
u32 rdU32LE(const u8* p) {
    u32 v = 0u;
    std::memcpy(&v, p, 4u);
    return v;
}
u64 rdU64LE(const u8* p) {
    u64 v = 0u;
    std::memcpy(&v, p, 8u);
    return v;
}
void wrU32LE(std::vector<u8>& out, u32 v) {
    const size_t off = out.size();
    out.resize(off + 4u);
    std::memcpy(out.data() + off, &v, 4u);
}
void wrU64LE(std::vector<u8>& out, u64 v) {
    const size_t off = out.size();
    out.resize(off + 8u);
    std::memcpy(out.data() + off, &v, 8u);
}

std::string toLowerAscii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string normalizeForwardSlashes(std::string s) {
    for (char& c : s) {
        if (c == '\\') c = '/';
    }
    while (s.starts_with("./")) s.erase(0, 2);
    while (!s.empty() && s.front() == '/') s.erase(s.begin());
    return s;
}

bool readAllFileBytes(const std::filesystem::path& path, std::vector<u8>& out, std::string* outError = nullptr) {
    out.clear();
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f.is_open()) {
        if (outError) *outError = "Cannot open file: " + pathToUtf8(path);
        return false;
    }
    const auto sz = f.tellg();
    if (sz < 0) {
        if (outError) *outError = "Cannot measure file: " + pathToUtf8(path);
        return false;
    }
    out.resize(static_cast<size_t>(sz));
    f.seekg(0, std::ios::beg);
    if (sz > 0) f.read(reinterpret_cast<char*>(out.data()), sz);
    if (!f.good()) {
        out.clear();
        if (outError) *outError = "Read failed: " + pathToUtf8(path);
        return false;
    }
    return true;
}

std::string sanitizeFilenameSegment(std::string s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char ch : s) {
        if (ch < 32u || ch == '/' || ch == '\\' || ch == ':' || ch == '*' ||
            ch == '?' || ch == '"' || ch == '<' || ch == '>' || ch == '|') {
            out.push_back('_');
        } else {
            out.push_back(static_cast<char>(ch));
        }
    }
    if (out.empty() || out == "." || out == "..") out = "file";
    return out;
}

bool normalizeSafeRelativePath(std::string_view raw, std::string& outNorm) {
    outNorm.clear();
    if (raw.empty() || raw.find_first_of(":#") != std::string_view::npos) return false;
    std::string s(raw);
    for (char& c : s) {
        if (static_cast<unsigned char>(c) < 32u) return false;
        if (c == '\\') c = '/';
    }
    if (s.front() == '/') return false;
    const auto rel = pathFromUtf8(s).lexically_normal();
    if (rel.empty() || rel.is_absolute()) return false;
    for (const auto& part : rel) {
        const std::string seg = pathToUtf8(part);
        if (seg.empty() || seg == "." || seg == "..") return false;
    }
    outNorm = normalizeForwardSlashes(pathToUtf8(rel));
    return !outNorm.empty();
}

std::string jsonEscape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2u);
    out.push_back('"');
    constexpr char hex[] = "0123456789abcdef";
    for (unsigned char ch : s) {
        if (ch == '"' || ch == '\\') {
            out.push_back('\\');
            out.push_back(static_cast<char>(ch));
        } else if (ch == '\n') {
            out += "\\n";
        } else if (ch == '\r') {
            out += "\\r";
        } else if (ch == '\t') {
            out += "\\t";
        } else if (ch < 32u) {
            out += "\\u00";
            out.push_back(hex[ch >> 4u]);
            out.push_back(hex[ch & 15u]);
        } else {
            out.push_back(static_cast<char>(ch));
        }
    }
    out.push_back('"');
    return out;
}

std::string buildManifestJson(const PlayerManifest& m) {
    std::ostringstream oss;
    oss << "{\"version\":" << m.version
        << ",\"title\":" << jsonEscape(m.title)
        << ",\"sceneFile\":" << jsonEscape(m.sceneFile)
        << ",\"hasAtomic\":" << (m.hasAtomic ? "true" : "false")
        << ",\"playerAssets\":[";
    for (size_t i = 0; i < m.playerAssets.size(); ++i) {
        if (i) oss << ',';
        oss << jsonEscape(m.playerAssets[i]);
    }
    oss << "]}";
    return oss.str();
}

bool parseJsonStringAt(std::string_view text, size_t& pos, std::string& out) {
    out.clear();
    if (pos >= text.size() || text[pos] != '"') return false;
    ++pos;
    while (pos < text.size()) {
        const char ch = text[pos++];
        if (ch == '"') return true;
        if (ch == '\\') {
            if (pos >= text.size()) return false;
            const char e = text[pos++];
            switch (e) {
            case '"':  out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/':  out.push_back('/'); break;
            case 'n':  out.push_back('\n'); break;
            case 'r':  out.push_back('\r'); break;
            case 't':  out.push_back('\t'); break;
            case 'u': {
                if (pos + 4u > text.size()) return false;
                u32 cp = 0u;
                for (int k = 0; k < 4; ++k) {
                    const char h = text[pos++];
                    const int v = (h >= '0' && h <= '9') ? (h - '0')
                                : (h >= 'a' && h <= 'f') ? (h - 'a' + 10)
                                : (h >= 'A' && h <= 'F') ? (h - 'A' + 10) : -1;
                    if (v < 0) return false;
                    cp = (cp << 4u) | static_cast<u32>(v);
                }
                if (cp < 0x80u) out.push_back(static_cast<char>(cp));
                else if (cp < 0x800u) {
                    out.push_back(static_cast<char>(0xC0u | (cp >> 6u)));
                    out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
                } else {
                    out.push_back(static_cast<char>(0xE0u | (cp >> 12u)));
                    out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu)));
                    out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
                }
                break;
            }
            default: out.push_back(e); break;
            }
        } else {
            out.push_back(ch);
        }
    }
    return false;
}

const hash::FrameValue* unwrapOpaqueVal(const hash::FrameValue& v) {
    if (v.kind != hash::FrameValue::Kind::Object) return &v;
    if (v.findKey("__frameHashImportLayout")) {
        if (const auto* inner = v.findKey("__frameHashOpaqueAuthoring");
            inner && inner->kind == hash::FrameValue::Kind::Object) {
            return inner;
        }
    }
    return &v;
}

// Reads obj mtllib references and referenced texture paths inside .mtl files.
void collectObjCompanions(const std::filesystem::path& objPath,
                          std::vector<std::pair<std::filesystem::path, std::string>>& outCompanions) {
    std::ifstream in(objPath);
    if (!in.is_open()) return;
    std::unordered_set<std::string> seen;
    std::vector<std::filesystem::path> mtlPaths;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::istringstream ls(line);
        std::string tok;
        if (!(ls >> tok) || tok != "mtllib") continue;
        std::string rel;
        std::getline(ls >> std::ws, rel);
        if (rel.empty()) continue;
        std::string norm;
        if (!normalizeSafeRelativePath(rel, norm)) continue;
        std::filesystem::path full;
        if (!resolveSafeRelativePath(objPath.parent_path(), norm, full)) continue;
        std::error_code ec;
        if (std::filesystem::is_regular_file(full, ec) && !ec && seen.insert(norm).second) {
            outCompanions.emplace_back(full, norm);
            mtlPaths.push_back(full);
        }
    }
    for (const auto& mtlPath : mtlPaths) {
        std::ifstream mf(mtlPath);
        if (!mf.is_open()) continue;
        while (std::getline(mf, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            std::istringstream ls(line);
            std::string key;
            if (!(ls >> key)) continue;
            const std::string low = toLowerAscii(key);
            if (!(low.starts_with("map_") || low == "bump" || low == "norm" ||
                  low == "disp" || low == "decal" || low == "refl")) continue;
            std::string rest;
            std::getline(ls >> std::ws, rest);
            if (rest.empty()) continue;
            // Strip optional MTL map flags (-bm 1.0, -s 1 1 1, -o 0 0 0, -clamp on, etc.)
            std::istringstream rs(rest);
            std::string token, filePart;
            while (rs >> token) {
                if (token.starts_with("-")) {
                    // Skip known numeric/enum option arguments
                    const std::string opt = toLowerAscii(token);
                    std::string skip;
                    if (opt == "-bm" || opt == "-boost" || opt == "-texres" || opt == "-clamp" || opt == "-imfchan" || opt == "-type") {
                        rs >> skip;
                    } else if (opt == "-mm") {
                        rs >> skip >> skip;
                    } else if (opt == "-o" || opt == "-s" || opt == "-t") {
                        // 1..3 numbers
                        for (int k = 0; k < 3; ++k) {
                            const auto saved = rs.tellg();
                            std::string maybeNum;
                            if (!(rs >> maybeNum)) break;
                            char* endp = nullptr;
                            (void)std::strtod(maybeNum.c_str(), &endp);
                            if (endp == maybeNum.c_str() || *endp != '\0') {
                                rs.clear();
                                rs.seekg(saved);
                                break;
                            }
                        }
                    }
                    continue;
                }
                filePart = token;
                std::string tail;
                std::getline(rs, tail);
                if (!tail.empty()) filePart += tail;
                break;
            }
            while (!filePart.empty() && std::isspace(static_cast<unsigned char>(filePart.back()))) filePart.pop_back();
            if (filePart.empty()) continue;
            std::string norm;
            if (!normalizeSafeRelativePath(filePart, norm)) continue;
            // Relative to mtl directory, and must stay contained inside obj directory (blocks symlinks & traversal).
            std::filesystem::path full;
            if (!resolveSafeRelativePath(mtlPath.parent_path(), norm, full)) continue;
            std::error_code ec;
            if (!std::filesystem::is_regular_file(full, ec) || ec) continue;
            const auto objBase = std::filesystem::weakly_canonical(objPath.parent_path(), ec);
            if (ec || objBase.empty()) continue;
            const auto relToObj = full.lexically_relative(objBase);
            if (relToObj.empty() || relToObj == "." || relToObj.is_absolute()) continue;
            bool escapesObj = false;
            for (const auto& part : relToObj) {
                if (part == "..") { escapesObj = true; break; }
            }
            if (escapesObj) continue;
            std::string relKey;
            if (!normalizeSafeRelativePath(pathToUtf8(relToObj), relKey)) continue;
            if (seen.insert(relKey).second) {
                outCompanions.emplace_back(full, relKey);
            }
        }
    }
}

// Collects external buffer/image URIs referenced by a .gltf JSON file.
void collectGltfCompanions(const std::filesystem::path& gltfPath,
                           std::vector<std::pair<std::filesystem::path, std::string>>& outCompanions) {
    std::vector<u8> raw;
    if (!readAllFileBytes(gltfPath, raw)) return;
    const std::string_view sv(reinterpret_cast<const char*>(raw.data()), raw.size());
    std::unordered_set<std::string> seen;
    size_t pos = 0u;
    while (pos < sv.size()) {
        const size_t keyPos = sv.find("\"uri\"", pos);
        if (keyPos == std::string_view::npos) break;
        pos = keyPos + 5u;
        while (pos < sv.size() && (sv[pos] == ' ' || sv[pos] == '\t' || sv[pos] == '\r' || sv[pos] == '\n')) ++pos;
        if (pos >= sv.size() || sv[pos] != ':') continue;
        ++pos;
        while (pos < sv.size() && (sv[pos] == ' ' || sv[pos] == '\t' || sv[pos] == '\r' || sv[pos] == '\n')) ++pos;
        std::string uri;
        if (!parseJsonStringAt(sv, pos, uri)) continue;
        if (uri.empty() || uri.starts_with("data:") || uri.starts_with("http://") || uri.starts_with("https://")) continue;
        std::string norm;
        if (!normalizeSafeRelativePath(uri, norm)) continue;
        std::filesystem::path full;
        if (!resolveSafeRelativePath(gltfPath.parent_path(), norm, full)) continue;
        std::error_code ec;
        if (std::filesystem::is_regular_file(full, ec) && !ec && seen.insert(norm).second) {
            outCompanions.emplace_back(full, norm);
        }
    }
}

bool streamCopyRange(std::ifstream& src, std::ofstream& dst, u64 offset, u64 count, u64* ioChecksum = nullptr) {
    src.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!src.good()) return false;
    std::array<u8, kCopyChunkBytes> buf{};
    u64 rem = count;
    while (rem > 0u) {
        const size_t chunk = static_cast<size_t>(std::min<u64>(rem, buf.size()));
        src.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(chunk));
        if (!src.good()) return false;
        if (ioChecksum) *ioChecksum = overlayFnv1a64(std::span<const u8>(buf.data(), chunk), *ioChecksum);
        dst.write(reinterpret_cast<const char*>(buf.data()), static_cast<std::streamsize>(chunk));
        if (!dst.good()) return false;
        rem -= chunk;
    }
    return true;
}

} // namespace

// =============================================================================
// Host Registration & Checksum
// =============================================================================

void setHostOverlayExecutablePath(const std::filesystem::path& path) {
    std::lock_guard<std::mutex> lk(gHostOverlayMutex);
    gHostOverlayExePath = path;
}

std::filesystem::path hostOverlayExecutablePath() {
    std::lock_guard<std::mutex> lk(gHostOverlayMutex);
    return gHostOverlayExePath;
}

void setEmbeddedAssetLookup(EmbeddedAssetLookupFn fn) {
    std::lock_guard<std::mutex> lk(gHostOverlayMutex);
    gEmbeddedAssetLookup = std::move(fn);
}

bool lookupEmbeddedAsset(std::string_view relPath, std::vector<u8>& outBytes) {
    EmbeddedAssetLookupFn fn;
    {
        std::lock_guard<std::mutex> lk(gHostOverlayMutex);
        fn = gEmbeddedAssetLookup;
    }
    if (fn && fn(relPath, outBytes)) return true;
    const std::filesystem::path hostExe = hostOverlayExecutablePath();
    if (!hostExe.empty() && readOverlayEntry(hostExe, relPath, outBytes)) return true;
    return false;
}

u64 overlayFnv1a64(std::span<const u8> data, u64 seed) {
    u64 h = seed;
    for (u8 b : data) {
        h ^= static_cast<u64>(b);
        h *= 1099511628211ull;
    }
    return h;
}

bool OverlayInfo::hasBlock(std::string_view blockName) const {
    return findBlock(blockName) != nullptr;
}

const OverlayBlockDesc* OverlayInfo::findBlock(std::string_view blockName) const {
    if (!valid) return nullptr;
    for (const auto& b : blocks) {
        if (b.name == blockName) return &b;
    }
    return nullptr;
}

const OverlayEntryDesc* OverlayInfo::findEntry(std::string_view path, const OverlayBlockDesc** outBlock) const {
    if (!valid) return nullptr;
    const std::string norm = normalizeForwardSlashes(std::string(path));
    for (const auto& b : blocks) {
        for (u32 i = 0; i < b.entryCount; ++i) {
            const u32 idx = b.firstEntry + i;
            if (idx < entries.size() && entries[idx].path == norm) {
                if (outBlock) *outBlock = &b;
                return &entries[idx];
            }
        }
    }
    return nullptr;
}

const OverlayEntryDesc* OverlayInfo::findEntryInBlock(std::string_view blockName,
                                                      std::string_view path,
                                                      const OverlayBlockDesc** outBlock) const {
    const auto* blk = findBlock(blockName);
    if (!blk) return nullptr;
    const std::string norm = normalizeForwardSlashes(std::string(path));
    for (u32 i = 0; i < blk->entryCount; ++i) {
        const u32 idx = blk->firstEntry + i;
        if (idx < entries.size() && entries[idx].path == norm) {
            if (outBlock) *outBlock = blk;
            return &entries[idx];
        }
    }
    return nullptr;
}

// =============================================================================
// PE Geometry & FRMP Overlay Inspection / Extraction / Writing
// =============================================================================

bool detectPeSectionsEnd(const std::filesystem::path& filePath, u64& outPeEnd) {
    outPeEnd = 0u;
    std::ifstream f(filePath, std::ios::binary);
    if (!f.is_open()) return false;
    u8 dos[64]{};
    f.read(reinterpret_cast<char*>(dos), 64);
    if (!f.good() || dos[0] != 'M' || dos[1] != 'Z') return false;
    const u32 peOff = rdU32LE(dos + 60);
    if (peOff < 64u || peOff > 16u * 1024u * 1024u) return false;

    f.seekg(static_cast<std::streamoff>(peOff), std::ios::beg);
    u8 peHdr[24]{};
    f.read(reinterpret_cast<char*>(peHdr), 24);
    if (!f.good() || peHdr[0] != 'P' || peHdr[1] != 'E' || peHdr[2] != 0 || peHdr[3] != 0) return false;

    const u16 numSections = rdU16LE(peHdr + 6);
    const u16 optHdrSize  = rdU16LE(peHdr + 20);
    if (numSections == 0u || numSections > 256u) return false;

    u64 maxEnd = static_cast<u64>(peOff) + 24u + static_cast<u64>(optHdrSize) + static_cast<u64>(numSections) * 40u;

    // Inspect optional header Security Data Directory (certificate table, if signed)
    if (optHdrSize >= 144u) {
        std::vector<u8> opt(optHdrSize);
        f.read(reinterpret_cast<char*>(opt.data()), static_cast<std::streamsize>(optHdrSize));
        if (!f.good()) return false;
        const u16 optMagic = rdU16LE(opt.data());
        const size_t ddOff = (optMagic == 0x20Bu) ? 112u : ((optMagic == 0x10Bu) ? 96u : 0u);
        if (ddOff != 0u && ddOff + 5u * 8u <= opt.size()) {
            // Security directory is index 4; VirtualAddress is actually a raw file offset for certificates.
            const u32 secOff = rdU32LE(opt.data() + ddOff + 4u * 8u);
            const u32 secSz  = rdU32LE(opt.data() + ddOff + 4u * 8u + 4u);
            if (secOff > 0u && secSz > 0u) {
                maxEnd = std::max(maxEnd, static_cast<u64>(secOff) + static_cast<u64>(secSz));
            }
        }
    } else {
        f.seekg(static_cast<std::streamoff>(peOff + 24u + optHdrSize), std::ios::beg);
    }

    for (u16 i = 0; i < numSections; ++i) {
        u8 sh[40]{};
        f.read(reinterpret_cast<char*>(sh), 40);
        if (!f.good()) return false;
        const u32 rawSize = rdU32LE(sh + 16);
        const u32 rawPtr  = rdU32LE(sh + 20);
        if (rawSize > 0u) {
            maxEnd = std::max(maxEnd, static_cast<u64>(rawPtr) + static_cast<u64>(rawSize));
        }
    }
    outPeEnd = maxEnd;
    return true;
}

bool inspectPlayerOverlay(const std::filesystem::path& exePath,
                          OverlayInfo& outInfo,
                          bool verifyFullChecksum,
                          std::string* outError) {
    outInfo = OverlayInfo{};
    auto fail = [&](const std::string& msg) {
        if (outError) *outError = msg;
        return false;
    };

    std::ifstream f(exePath, std::ios::binary | std::ios::ate);
    if (!f.is_open()) return fail("Cannot open executable: " + pathToUtf8(exePath));
    const auto szPos = f.tellg();
    if (szPos < static_cast<std::streamoff>(kOverlayFooterSize)) {
        return false; // Normal small file without overlay
    }
    const u64 fileSize = static_cast<u64>(szPos);

    u8 footer[kOverlayFooterSize]{};
    f.seekg(static_cast<std::streamoff>(fileSize - kOverlayFooterSize), std::ios::beg);
    f.read(reinterpret_cast<char*>(footer), static_cast<std::streamsize>(kOverlayFooterSize));
    if (!f.good()) return fail("Failed reading FRMP footer");
    if (std::memcmp(footer, kFooterMagic, 8u) != 0) {
        return false; // No FRMP overlay present (not an error)
    }

    const u64 basePeSize      = rdU64LE(footer + 8u);
    const u64 overlaySize     = rdU64LE(footer + 16u);
    const u64 dirOffset       = rdU64LE(footer + 24u);
    const u64 dirSize         = rdU64LE(footer + 32u);
    const u32 overlayFlags    = rdU32LE(footer + 40u);
    const u32 footerVersion   = rdU32LE(footer + 44u);
    const u64 payloadChecksum = rdU64LE(footer + 48u);
    const u64 dirChecksum     = rdU64LE(footer + 56u);

    if (footerVersion != kOverlayVersion) return fail("Unsupported FRMP overlay version");
    if (basePeSize > fileSize || overlaySize > fileSize || basePeSize + overlaySize != fileSize) {
        return fail("Corrupt FRMP overlay size");
    }
    if (overlaySize < kOverlayFooterSize || dirSize < 24u || dirSize > kMaxDirBytes) {
        return fail("Corrupt FRMP directory bounds");
    }
    if (dirOffset > overlaySize - kOverlayFooterSize || dirSize > (overlaySize - kOverlayFooterSize) - dirOffset) {
        return fail("Corrupt FRMP directory offset");
    }
    if (dirOffset + dirSize + kOverlayFooterSize != overlaySize) {
        return fail("Misaligned FRMP directory");
    }

    u64 peEnd = 0u;
    if (detectPeSectionsEnd(exePath, peEnd) && basePeSize < peEnd) {
        return fail("FRMP basePeSize points inside PE sections");
    }

    std::vector<u8> dirBytes(static_cast<size_t>(dirSize));
    f.seekg(static_cast<std::streamoff>(basePeSize + dirOffset), std::ios::beg);
    f.read(reinterpret_cast<char*>(dirBytes.data()), static_cast<std::streamsize>(dirSize));
    if (!f.good()) return fail("Failed reading FRMP directory");

    if (overlayFnv1a64(dirBytes) != dirChecksum) {
        return fail("FRMP directory checksum mismatch");
    }
    if (std::memcmp(dirBytes.data(), kDirMagic, 4u) != 0) {
        return fail("Invalid FRMD directory magic");
    }

    const u32 dirVer     = rdU32LE(dirBytes.data() + 4u);
    const u32 dirFlags   = rdU32LE(dirBytes.data() + 8u);
    const u32 blockCount = rdU32LE(dirBytes.data() + 12u);
    const u32 entryCount = rdU32LE(dirBytes.data() + 16u);
    if (dirVer != kOverlayVersion || dirFlags != overlayFlags ||
        blockCount > kMaxOverlayBlocks || entryCount > kMaxOverlayEntries) {
        return fail("Invalid FRMD header counts/flags");
    }

    size_t pos = 24u;
    std::vector<OverlayBlockDesc> blocks;
    blocks.reserve(blockCount);
    for (u32 bi = 0; bi < blockCount; ++bi) {
        if (pos + 32u > dirBytes.size()) return fail("Truncated FRMD block table");
        OverlayBlockDesc blk{};
        const u32 nameLen = rdU32LE(dirBytes.data() + pos + 0u);
        blk.blockFlags    = rdU32LE(dirBytes.data() + pos + 4u);
        blk.dataOffset    = rdU64LE(dirBytes.data() + pos + 8u);
        blk.dataSize      = rdU64LE(dirBytes.data() + pos + 16u);
        blk.firstEntry    = rdU32LE(dirBytes.data() + pos + 24u);
        blk.entryCount    = rdU32LE(dirBytes.data() + pos + 28u);
        pos += 32u;
        if (nameLen == 0u || nameLen > 256u || pos + nameLen > dirBytes.size()) {
            return fail("Corrupt FRMD block name");
        }
        blk.name.assign(reinterpret_cast<const char*>(dirBytes.data() + pos), nameLen);
        pos += nameLen;
        if (blk.dataOffset > dirOffset || blk.dataSize > dirOffset - blk.dataOffset ||
            blk.firstEntry > entryCount || blk.entryCount > entryCount - blk.firstEntry) {
            return fail("FRMD block bounds exceed overlay");
        }
        blocks.push_back(std::move(blk));
    }

    std::vector<OverlayEntryDesc> entries;
    entries.reserve(entryCount);
    for (u32 ei = 0; ei < entryCount; ++ei) {
        if (pos + 40u > dirBytes.size()) return fail("Truncated FRMD entry table");
        OverlayEntryDesc ent{};
        const u32 pathLen = rdU32LE(dirBytes.data() + pos + 0u);
        ent.entryFlags    = rdU32LE(dirBytes.data() + pos + 4u);
        ent.dataOffset    = rdU64LE(dirBytes.data() + pos + 8u);
        ent.storedSize    = rdU64LE(dirBytes.data() + pos + 16u);
        ent.rawSize       = rdU64LE(dirBytes.data() + pos + 24u);
        ent.contentHash   = rdU64LE(dirBytes.data() + pos + 32u);
        pos += 40u;
        if (pathLen == 0u || pathLen > 4096u || pos + pathLen > dirBytes.size()) {
            return fail("Corrupt FRMD entry path");
        }
        if (ent.rawSize > kMaxOverlayEntryRawBytes) {
            return fail("FRMD entry rawSize exceeds safety limit");
        }
        if ((ent.entryFlags & kEntryFlagGzip) == 0u && ent.rawSize != ent.storedSize) {
            return fail("FRMD uncompressed entry size mismatch");
        }
        ent.path.assign(reinterpret_cast<const char*>(dirBytes.data() + pos), pathLen);
        pos += pathLen;
        entries.push_back(std::move(ent));
    }
    if (pos != dirBytes.size()) return fail("Trailing garbage in FRMD directory");

    for (const auto& b : blocks) {
        for (u32 i = 0; i < b.entryCount; ++i) {
            const auto& e = entries[b.firstEntry + i];
            if (e.dataOffset > b.dataSize || e.storedSize > b.dataSize - e.dataOffset) {
                return fail("FRMD entry exceeds owning block slice");
            }
        }
    }

    if (verifyFullChecksum) {
        u64 h = 14695981039346656037ull;
        const u64 checkBytes = overlaySize - 16u; // [basePeSize .. fileSize - 16)
        f.seekg(static_cast<std::streamoff>(basePeSize), std::ios::beg);
        std::array<u8, kCopyChunkBytes> buf{};
        u64 rem = checkBytes;
        while (rem > 0u) {
            const size_t chunk = static_cast<size_t>(std::min<u64>(rem, buf.size()));
            f.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(chunk));
            if (!f.good()) return fail("Read error while verifying FRMP checksum");
            h = overlayFnv1a64(std::span<const u8>(buf.data(), chunk), h);
            rem -= chunk;
        }
        if (h != payloadChecksum) return fail("FRMP payload checksum mismatch");
    }

    outInfo.valid           = true;
    outInfo.fileSize        = fileSize;
    outInfo.basePeSize      = basePeSize;
    outInfo.overlaySize     = overlaySize;
    outInfo.dirOffset       = dirOffset;
    outInfo.dirSize         = dirSize;
    outInfo.overlayFlags    = overlayFlags;
    outInfo.payloadChecksum = payloadChecksum;
    outInfo.dirChecksum     = dirChecksum;
    outInfo.blocks          = std::move(blocks);
    outInfo.entries         = std::move(entries);
    return true;
}

bool detectCleanBasePeSize(const std::filesystem::path& exePath, u64& outBaseSize, std::string* outError) {
    outBaseSize = 0u;
    OverlayInfo info{};
    std::string err;
    if (inspectPlayerOverlay(exePath, info, false, &err)) {
        outBaseSize = info.basePeSize;
        return true;
    }
    if (!err.empty()) {
        if (outError) *outError = err;
        return false;
    }
    std::error_code ec;
    const auto sz = std::filesystem::file_size(exePath, ec);
    if (ec || sz == 0u) {
        if (outError) *outError = "Cannot determine executable size: " + pathToUtf8(exePath);
        return false;
    }
    outBaseSize = static_cast<u64>(sz);
    return true;
}

bool copyCleanBasePeFile(const std::filesystem::path& srcExe,
                         const std::filesystem::path& dstExe,
                         u64* outCopiedBytes,
                         std::string* outError) {
    if (outCopiedBytes) *outCopiedBytes = 0u;
    u64 basePeSize = 0u;
    if (!detectCleanBasePeSize(srcExe, basePeSize, outError)) return false;

    std::ifstream in(srcExe, std::ios::binary);
    if (!in.is_open()) {
        if (outError) *outError = "Cannot open base executable: " + pathToUtf8(srcExe);
        return false;
    }
    std::error_code ec;
    if (dstExe.has_parent_path()) std::filesystem::create_directories(dstExe.parent_path(), ec);
    std::ofstream out(dstExe, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        if (outError) *outError = "Cannot create output file: " + pathToUtf8(dstExe);
        return false;
    }
    if (!streamCopyRange(in, out, 0u, basePeSize)) {
        if (outError) *outError = "Failed copying clean base PE bytes";
        return false;
    }
    out.flush();
    if (!out.good()) {
        if (outError) *outError = "Failed flushing clean base PE file";
        return false;
    }
    if (outCopiedBytes) *outCopiedBytes = basePeSize;
    return true;
}

bool readOverlayEntry(const std::filesystem::path& exePath,
                      std::string_view entryPath,
                      std::vector<u8>& outBytes,
                      std::string_view blockName,
                      std::string* outError) {
    outBytes.clear();
    OverlayInfo info{};
    if (!inspectPlayerOverlay(exePath, info, false, outError) || !info.valid) return false;

    const OverlayBlockDesc* blk = nullptr;
    const OverlayEntryDesc* ent = blockName.empty()
                                      ? info.findEntry(entryPath, &blk)
                                      : info.findEntryInBlock(blockName, entryPath, &blk);
    if (!ent || !blk) return false;

    std::ifstream f(exePath, std::ios::binary);
    if (!f.is_open()) {
        if (outError) *outError = "Cannot open overlay file: " + pathToUtf8(exePath);
        return false;
    }
    std::vector<u8> stored(static_cast<size_t>(ent->storedSize));
    f.seekg(static_cast<std::streamoff>(info.basePeSize + blk->dataOffset + ent->dataOffset), std::ios::beg);
    if (!stored.empty()) f.read(reinterpret_cast<char*>(stored.data()), static_cast<std::streamsize>(stored.size()));
    if (!f.good()) {
        if (outError) *outError = "Failed reading overlay entry: " + ent->path;
        return false;
    }
    if ((ent->entryFlags & kEntryFlagGzip) != 0u) {
        if (ent->rawSize > kMaxOverlayEntryRawBytes) {
            if (outError) *outError = "Overlay entry exceeds maximum decoded size: " + ent->path;
            return false;
        }
        const u64 maxDecoded = (ent->rawSize == 0u) ? 1024u : ent->rawSize;
        std::string gErr;
        if (!gzipDecompress(stored, outBytes, maxDecoded, &gErr)) {
            if (outError) *outError = "Failed decompressing overlay entry " + ent->path + ": " + gErr;
            return false;
        }
    } else {
        outBytes = std::move(stored);
    }
    if (outBytes.size() != ent->rawSize || overlayFnv1a64(outBytes) != ent->contentHash) {
        outBytes.clear();
        if (outError) *outError = "Overlay entry integrity check failed: " + ent->path;
        return false;
    }
    return true;
}

bool readOverlayVerbatimBlock(const std::filesystem::path& exePath,
                              std::string_view blockName,
                              OverlayVerbatimBlock& outBlock,
                              std::string* outError) {
    outBlock = OverlayVerbatimBlock{};
    OverlayInfo info{};
    if (!inspectPlayerOverlay(exePath, info, false, outError) || !info.valid) return false;
    const auto* blk = info.findBlock(blockName);
    if (!blk) return false;

    std::ifstream f(exePath, std::ios::binary);
    if (!f.is_open()) {
        if (outError) *outError = "Cannot open overlay file: " + pathToUtf8(exePath);
        return false;
    }
    outBlock.name       = blk->name;
    outBlock.blockFlags = blk->blockFlags;
    outBlock.payloadSlice.resize(static_cast<size_t>(blk->dataSize));
    f.seekg(static_cast<std::streamoff>(info.basePeSize + blk->dataOffset), std::ios::beg);
    if (!outBlock.payloadSlice.empty()) {
        f.read(reinterpret_cast<char*>(outBlock.payloadSlice.data()), static_cast<std::streamsize>(outBlock.payloadSlice.size()));
    }
    if (!f.good()) {
        outBlock = OverlayVerbatimBlock{};
        if (outError) *outError = "Failed reading verbatim overlay block: " + std::string(blockName);
        return false;
    }
    outBlock.entries.reserve(blk->entryCount);
    for (u32 i = 0; i < blk->entryCount; ++i) {
        outBlock.entries.push_back(info.entries[blk->firstEntry + i]);
    }
    return true;
}

bool extractOverlayEntries(const std::filesystem::path& exePath,
                           std::string_view blockName,
                           std::string_view pathPrefix,
                           const std::filesystem::path& dstDir,
                           std::string* outError) {
    OverlayInfo info{};
    if (!inspectPlayerOverlay(exePath, info, false, outError) || !info.valid) return false;
    const auto* blk = info.findBlock(blockName);
    if (!blk) return true; // Block absent -> nothing to extract

    std::ifstream f(exePath, std::ios::binary);
    if (!f.is_open()) {
        if (outError) *outError = "Cannot open overlay executable: " + pathToUtf8(exePath);
        return false;
    }
    const std::string normPrefix = normalizeForwardSlashes(std::string(pathPrefix));
    std::error_code ec;
    std::filesystem::create_directories(dstDir, ec);

    for (u32 i = 0; i < blk->entryCount; ++i) {
        const auto& ent = info.entries[blk->firstEntry + i];
        if (!normPrefix.empty() && !ent.path.starts_with(normPrefix)) continue;
        std::string relStr = ent.path.substr(normPrefix.size());
        std::string safeRel;
        if (!normalizeSafeRelativePath(relStr, safeRel)) continue;

        const std::filesystem::path dstPath = dstDir / pathFromUtf8(safeRel);
        if (std::filesystem::is_regular_file(dstPath, ec) && !ec) {
            const auto existSz = std::filesystem::file_size(dstPath, ec);
            if (!ec && existSz == static_cast<uintmax_t>(ent.rawSize)) {
                std::ifstream ef(dstPath, std::ios::binary);
                if (ef.is_open()) {
                    u64 existHash = 14695981039346656037ull;
                    std::array<u8, kCopyChunkBytes> hbuf{};
                    bool hashOk = true;
                    while (ef) {
                        ef.read(reinterpret_cast<char*>(hbuf.data()), static_cast<std::streamsize>(hbuf.size()));
                        const std::streamsize got = ef.gcount();
                        if (got > 0) {
                            existHash = overlayFnv1a64(std::span<const u8>(hbuf.data(), static_cast<size_t>(got)), existHash);
                        }
                        if (ef.bad()) { hashOk = false; break; }
                    }
                    if (hashOk && existHash == ent.contentHash) {
                        continue;
                    }
                }
            }
        }

        std::vector<u8> stored(static_cast<size_t>(ent.storedSize));
        f.seekg(static_cast<std::streamoff>(info.basePeSize + blk->dataOffset + ent.dataOffset), std::ios::beg);
        if (!stored.empty()) f.read(reinterpret_cast<char*>(stored.data()), static_cast<std::streamsize>(stored.size()));
        if (!f.good()) {
            if (outError) *outError = "Failed reading packed file: " + ent.path;
            return false;
        }
        std::vector<u8> raw;
        if ((ent.entryFlags & kEntryFlagGzip) != 0u) {
            if (ent.rawSize > kMaxOverlayEntryRawBytes) {
                if (outError) *outError = "Overlay entry exceeds maximum decoded size: " + ent.path;
                return false;
            }
            const u64 maxDecoded = (ent.rawSize == 0u) ? 1024u : ent.rawSize;
            std::string gErr;
            if (!gzipDecompress(stored, raw, maxDecoded, &gErr)) {
                if (outError) *outError = "Failed decompressing packed file " + ent.path + ": " + gErr;
                return false;
            }
        } else {
            raw = std::move(stored);
        }
        if (raw.size() != ent.rawSize || overlayFnv1a64(raw) != ent.contentHash) {
            if (outError) *outError = "Integrity failure extracting packed file: " + ent.path;
            return false;
        }

        std::filesystem::create_directories(dstPath.parent_path(), ec);
        std::filesystem::path tmpPath = dstPath;
        tmpPath += ".tmp";
        {
            std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
            if (!out.is_open()) {
                if (outError) *outError = "Cannot create extracted file: " + pathToUtf8(dstPath);
                return false;
            }
            if (!raw.empty()) out.write(reinterpret_cast<const char*>(raw.data()), static_cast<std::streamsize>(raw.size()));
            if (!out.good()) {
                if (outError) *outError = "Failed writing extracted file: " + pathToUtf8(dstPath);
                return false;
            }
        }
        std::filesystem::rename(tmpPath, dstPath, ec);
        if (ec) {
            std::filesystem::copy_file(tmpPath, dstPath, std::filesystem::copy_options::overwrite_existing, ec);
            std::filesystem::remove(tmpPath, ec);
        }
    }
    return true;
}

bool parsePlayerManifestJson(std::string_view jsonText, PlayerManifest& outManifest) {
    outManifest = PlayerManifest{};
    auto findStr = [&](std::string_view key, std::string& dst) {
        const std::string needle = "\"" + std::string(key) + "\"";
        size_t pos = jsonText.find(needle);
        if (pos == std::string_view::npos) return false;
        pos += needle.size();
        while (pos < jsonText.size() && std::isspace(static_cast<unsigned char>(jsonText[pos]))) ++pos;
        if (pos >= jsonText.size() || jsonText[pos] != ':') return false;
        ++pos;
        while (pos < jsonText.size() && std::isspace(static_cast<unsigned char>(jsonText[pos]))) ++pos;
        return parseJsonStringAt(jsonText, pos, dst);
    };
    findStr("title", outManifest.title);
    findStr("sceneFile", outManifest.sceneFile);
    if (const size_t p = jsonText.find("\"hasAtomic\""); p != std::string_view::npos) {
        const size_t t = jsonText.find("true", p);
        const size_t c = jsonText.find(',', p);
        outManifest.hasAtomic = (t != std::string_view::npos && (c == std::string_view::npos || t < c));
    }
    if (const size_t p = jsonText.find("\"playerAssets\""); p != std::string_view::npos) {
        size_t lb = jsonText.find('[', p);
        if (lb != std::string_view::npos) {
            size_t pos = lb + 1u;
            while (pos < jsonText.size()) {
                while (pos < jsonText.size() && (std::isspace(static_cast<unsigned char>(jsonText[pos])) || jsonText[pos] == ',')) ++pos;
                if (pos >= jsonText.size() || jsonText[pos] == ']') break;
                std::string item;
                if (!parseJsonStringAt(jsonText, pos, item)) break;
                outManifest.playerAssets.push_back(std::move(item));
            }
        }
    }
    return !outManifest.sceneFile.empty();
}

bool writeExecutableWithOverlay(const std::filesystem::path& srcBaseExePath,
                                const std::filesystem::path& dstExePath,
                                u32 overlayFlags,
                                std::span<const OverlayWriteBlock> blocks,
                                std::span<const OverlayVerbatimBlock> verbatimBlocks,
                                std::string* outError) {
    auto fail = [&](const std::string& msg) {
        if (outError) *outError = msg;
        return false;
    };

    u64 basePeSize = 0u;
    if (!detectCleanBasePeSize(srcBaseExePath, basePeSize, outError)) return false;

    std::error_code ec;
    if (std::filesystem::exists(dstExePath, ec) && !ec &&
        std::filesystem::equivalent(srcBaseExePath, dstExePath, ec) && !ec) {
        return fail("Cannot overwrite the running host executable in place");
    }

    std::ifstream in(srcBaseExePath, std::ios::binary);
    if (!in.is_open()) return fail("Cannot open base executable: " + pathToUtf8(srcBaseExePath));

    if (dstExePath.has_parent_path()) std::filesystem::create_directories(dstExePath.parent_path(), ec);
    std::filesystem::path tmpDst = dstExePath;
    tmpDst += ".tmp";

    std::ofstream out(tmpDst, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) return fail("Cannot create output executable: " + pathToUtf8(dstExePath));

    // 1. Copy ONLY the clean base PE [0 .. basePeSize)
    if (!streamCopyRange(in, out, 0u, basePeSize)) {
        out.close();
        std::filesystem::remove(tmpDst, ec);
        return fail("Failed copying clean base PE image");
    }

    // 2. Stream block payload slices after basePeSize while accumulating FNV-1a payloadChecksum
    u64 payloadHash = 14695981039346656037ull;
    u64 relCursor   = 0u;
    std::vector<OverlayBlockDesc> outBlocks;
    std::vector<OverlayEntryDesc> outEntries;

    for (const auto& wb : blocks) {
        OverlayBlockDesc bd{};
        bd.name       = wb.name;
        bd.blockFlags = wb.blockFlags;
        bd.dataOffset = relCursor;
        bd.firstEntry = static_cast<u32>(outEntries.size());
        bd.entryCount = static_cast<u32>(wb.entries.size());

        u64 blkRel = 0u;
        for (const auto& we : wb.entries) {
            OverlayEntryDesc ed{};
            ed.path        = normalizeForwardSlashes(we.path);
            ed.dataOffset  = blkRel;
            ed.rawSize     = we.rawBytes.size();
            ed.contentHash = overlayFnv1a64(we.rawBytes);

            std::vector<u8> gz;
            const std::span<const u8>* toWrite = nullptr;
            std::span<const u8> rawSpan(we.rawBytes);
            std::span<const u8> gzSpan;
            if (we.compress && !we.rawBytes.empty() && gzipCompress(we.rawBytes, gz) && gz.size() < we.rawBytes.size()) {
                ed.entryFlags = kEntryFlagGzip;
                ed.storedSize = gz.size();
                gzSpan        = gz;
                toWrite       = &gzSpan;
            } else {
                ed.entryFlags = 0u;
                ed.storedSize = we.rawBytes.size();
                toWrite       = &rawSpan;
            }

            if (!toWrite->empty()) {
                payloadHash = overlayFnv1a64(*toWrite, payloadHash);
                out.write(reinterpret_cast<const char*>(toWrite->data()), static_cast<std::streamsize>(toWrite->size()));
                if (!out.good()) {
                    out.close();
                    std::filesystem::remove(tmpDst, ec);
                    return fail("Failed writing overlay entry: " + ed.path);
                }
            }
            blkRel += ed.storedSize;
            outEntries.push_back(std::move(ed));
        }
        bd.dataSize = blkRel;
        relCursor += blkRel;
        outBlocks.push_back(std::move(bd));
    }

    for (const auto& vb : verbatimBlocks) {
        OverlayBlockDesc bd{};
        bd.name       = vb.name;
        bd.blockFlags = vb.blockFlags;
        bd.dataOffset = relCursor;
        bd.dataSize   = vb.payloadSlice.size();
        bd.firstEntry = static_cast<u32>(outEntries.size());
        bd.entryCount = static_cast<u32>(vb.entries.size());
        if (!vb.payloadSlice.empty()) {
            payloadHash = overlayFnv1a64(vb.payloadSlice, payloadHash);
            out.write(reinterpret_cast<const char*>(vb.payloadSlice.data()),
                      static_cast<std::streamsize>(vb.payloadSlice.size()));
            if (!out.good()) {
                out.close();
                std::filesystem::remove(tmpDst, ec);
                return fail("Failed writing verbatim overlay block: " + vb.name);
            }
        }
        for (const auto& e : vb.entries) outEntries.push_back(e);
        relCursor += bd.dataSize;
        outBlocks.push_back(std::move(bd));
    }

    // 3. Serialize FRMD directory table
    const u64 dirOffset = relCursor;
    std::vector<u8> dirBuf;
    dirBuf.insert(dirBuf.end(), kDirMagic, kDirMagic + 4u);
    wrU32LE(dirBuf, kOverlayVersion);
    wrU32LE(dirBuf, overlayFlags);
    wrU32LE(dirBuf, static_cast<u32>(outBlocks.size()));
    wrU32LE(dirBuf, static_cast<u32>(outEntries.size()));
    wrU32LE(dirBuf, 0u);

    for (const auto& b : outBlocks) {
        wrU32LE(dirBuf, static_cast<u32>(b.name.size()));
        wrU32LE(dirBuf, b.blockFlags);
        wrU64LE(dirBuf, b.dataOffset);
        wrU64LE(dirBuf, b.dataSize);
        wrU32LE(dirBuf, b.firstEntry);
        wrU32LE(dirBuf, b.entryCount);
        dirBuf.insert(dirBuf.end(), b.name.begin(), b.name.end());
    }
    for (const auto& e : outEntries) {
        wrU32LE(dirBuf, static_cast<u32>(e.path.size()));
        wrU32LE(dirBuf, e.entryFlags);
        wrU64LE(dirBuf, e.dataOffset);
        wrU64LE(dirBuf, e.storedSize);
        wrU64LE(dirBuf, e.rawSize);
        wrU64LE(dirBuf, e.contentHash);
        dirBuf.insert(dirBuf.end(), e.path.begin(), e.path.end());
    }

    const u64 dirChecksum = overlayFnv1a64(dirBuf);
    payloadHash = overlayFnv1a64(dirBuf, payloadHash);
    out.write(reinterpret_cast<const char*>(dirBuf.data()), static_cast<std::streamsize>(dirBuf.size()));

    // 4. Write 64-byte FRMP0001 footer
    const u64 dirSize     = dirBuf.size();
    const u64 overlaySize = dirOffset + dirSize + kOverlayFooterSize;
    std::vector<u8> footerPrefix;
    footerPrefix.reserve(48u);
    footerPrefix.insert(footerPrefix.end(), kFooterMagic, kFooterMagic + 8u);
    wrU64LE(footerPrefix, basePeSize);
    wrU64LE(footerPrefix, overlaySize);
    wrU64LE(footerPrefix, dirOffset);
    wrU64LE(footerPrefix, dirSize);
    wrU32LE(footerPrefix, overlayFlags);
    wrU32LE(footerPrefix, kOverlayVersion);
    payloadHash = overlayFnv1a64(footerPrefix, payloadHash);

    std::vector<u8> fullFooter = footerPrefix;
    wrU64LE(fullFooter, payloadHash);
    wrU64LE(fullFooter, dirChecksum);

    out.write(reinterpret_cast<const char*>(fullFooter.data()), static_cast<std::streamsize>(fullFooter.size()));
    out.flush();
    const bool good = out.good();
    out.close();
    if (!good) {
        std::filesystem::remove(tmpDst, ec);
        return fail("Failed finalizing output executable");
    }

    std::filesystem::remove(dstExePath, ec);
    ec.clear();
    std::filesystem::rename(tmpDst, dstExePath, ec);
    if (ec) {
        std::filesystem::copy_file(tmpDst, dstExePath, std::filesystem::copy_options::overwrite_existing, ec);
        std::filesystem::remove(tmpDst, ec);
        if (ec) return fail("Failed placing output executable: " + pathToUtf8(dstExePath));
    }
    return true;
}

// =============================================================================
// Scene Asset & Plugin Usage Analysis
// =============================================================================

bool analyzeSceneAssetUsage(const SceneStore& scene,
                            SceneAssetUsage& outUsage,
                            std::string* outError) {
    outUsage = SceneAssetUsage{};
    auto fail = [&](const std::string& msg) {
        if (outError) *outError = msg;
        return false;
    };

    std::unordered_set<std::string> usedPlugSet;
    std::unordered_set<std::string> declPlugSet;
    std::unordered_set<std::string> declResSet;

    auto collectDeclarations = [&](Guid128 owner) -> bool {
        const auto* env = scene.authorData().find(owner);
        if (!env) return true;
        for (const auto& [id, record] : env->records) {
            if (record.kind != "opaque" || record.format != "frame.player-assets") continue;
            hash::FrameValue val{};
            if (record.payloadVersion != 1.0 || record.rawDataValue.empty() ||
                !hash::decodeFrameValue(record.rawDataValue, val) || val.kind != hash::FrameValue::Kind::Object) {
                return fail("Invalid Player assets declaration: " + id);
            }
            for (const auto& [key, list] : val.objectVal) {
                if ((key != "resources" && key != "plugins" && key != "stock") ||
                    list.kind != hash::FrameValue::Kind::Array) {
                    return fail("Invalid Player assets declaration: " + id);
                }
                for (const auto& item : list.arrayVal) {
                    if (item.kind != hash::FrameValue::Kind::String || item.strVal.empty()) {
                        return fail("Invalid Player asset name");
                    }
                    if (key == "resources") {
                        if (item.strVal.starts_with("__frame_files__/")) {
                            return fail("Reserved Player resource path");
                        }
                        if (declResSet.insert(item.strVal).second) {
                            outUsage.declaredResources.push_back(item.strVal);
                        }
                    } else if (key == "plugins") {
                        if (declPlugSet.insert(item.strVal).second) {
                            outUsage.declaredPlugins.push_back(item.strVal);
                        }
                    } else if (item.strVal == "car") {
                        outUsage.needCar = true;
                    } else if (item.strVal == "human") {
                        outUsage.needHuman = true;
                    } else {
                        return fail("Unknown Player stock asset: " + item.strVal);
                    }
                }
            }
        }
        return true;
    };

    if (!collectDeclarations({})) return false;

    for (u32 i = 0; i < scene.count(); ++i) {
        const EntityId id = scene.entityIds()[i];
        if (!collectDeclarations(scene.guids()[i])) return false;

        if (const auto* stock = scene.stockAssetParams(id)) {
            if (stock->kind == "car") outUsage.needCar = true;
            else if (stock->kind == "human") outUsage.needHuman = true;
        }
        if (const auto* opaque = scene.opaqueObjectParams(id); opaque && !opaque->empty()) {
            hash::FrameValue val{};
            if (!hash::decodeFrameValue(*opaque, val)) {
                return fail("Invalid retained object authoring");
            }
            const hash::FrameValue* unwrapped = unwrapOpaqueVal(val);
            if (const auto* plug = unwrapped->findKey("plugin")) {
                std::string pid;
                if (plug->kind == hash::FrameValue::Kind::Object) {
                    if (const auto* idVal = plug->findKey("id");
                        idVal && idVal->kind == hash::FrameValue::Kind::String && !idVal->strVal.empty()) {
                        pid = idVal->strVal;
                    }
                }
                if (pid.empty()) pid = "__unknown__";
                if (usedPlugSet.insert(pid).second) {
                    outUsage.usedPlugins.push_back(pid);
                }
            }
        }
    }

    std::sort(outUsage.usedPlugins.begin(), outUsage.usedPlugins.end());
    std::sort(outUsage.declaredPlugins.begin(), outUsage.declaredPlugins.end());
    std::sort(outUsage.declaredResources.begin(), outUsage.declaredResources.end());

    outUsage.usesAtomic = usedPlugSet.contains("atomic") || declPlugSet.contains("atomic");
    return true;
}

// =============================================================================
// EXE Player Export (Clean Base PE + FRMP Player Block + Optional plugin:atomic)
// =============================================================================

namespace {

struct ExePackState {
    const ExePlayerExportOptions& opts;
    std::vector<OverlayWriteEntry> playerEntries;
    std::unordered_set<std::string> usedEntryPaths;
    std::unordered_map<std::string, std::string> packedByCanonicalSource; // canonical src -> rel under files/
    std::unordered_set<std::string> activeHashStack;                      // cycle detection for nested FileInstances
    u32 nextTexIdx  = 0u;
    u32 nextEnvIdx  = 0u;
    u32 nextLinkIdx = 0u;

    void addPlayerEntry(std::string entryPath, std::vector<u8> bytes, bool compress = true) {
        entryPath = normalizeForwardSlashes(std::move(entryPath));
        if (!usedEntryPaths.insert(entryPath).second) return;
        playerEntries.push_back({std::move(entryPath), std::move(bytes), compress});
    }

    bool resolveDiskFile(const std::string& rawPath,
                         const std::filesystem::path& baseDir,
                         std::filesystem::path& outResolved) const {
        if (rawPath.empty()) return false;
        std::error_code ec;
        std::vector<std::filesystem::path> roots;
        if (!baseDir.empty()) roots.push_back(baseDir);
        if (!opts.sceneBaseDir.empty() && opts.sceneBaseDir != baseDir) roots.push_back(opts.sceneBaseDir);
        if (!opts.appRootDir.empty()) roots.push_back(opts.appRootDir);
        if (roots.empty()) {
            const auto cwd = std::filesystem::current_path(ec);
            if (!ec && !cwd.empty()) roots.push_back(cwd);
        }
        for (const auto& r : roots) {
            if (r.empty()) continue;
            std::filesystem::path cand;
            if (resolveSafeRelativePath(r, rawPath, cand) &&
                std::filesystem::is_regular_file(cand, ec) && !ec) {
                outResolved = cand;
                return true;
            }
        }
        return false;
    }

    // Packs a single external file under files/<category>/<idx>_<filename> (deduplicated by canonical path).
    // Returns the path relative to files/ (e.g. "textures/0_wood.png").
    bool packExternalFile(const std::filesystem::path& resolvedPath,
                          std::string_view category,
                          u32& counter,
                          std::string& outRelUnderFiles,
                          std::string* outError) {
        const std::string key = pathToUtf8(resolvedPath);
        if (auto it = packedByCanonicalSource.find(key); it != packedByCanonicalSource.end()) {
            outRelUnderFiles = it->second;
            return true;
        }
        std::vector<u8> bytes;
        if (!readAllFileBytes(resolvedPath, bytes, outError)) return false;
        const std::string fname = sanitizeFilenameSegment(pathToUtf8(resolvedPath.filename()));
        outRelUnderFiles = std::string(category) + "/" + std::to_string(counter++) + "_" + fname;
        packedByCanonicalSource.emplace(key, outRelUnderFiles);
        addPlayerEntry("files/" + outRelUnderFiles, std::move(bytes), true);
        return true;
    }

    // Recursively packs an external File Instance (including .obj/.mtl/textures, .gltf/.bin/images, and nested .hash).
    bool packLinkedFileInstance(const std::filesystem::path& resolvedPath,
                                std::string& outRelUnderFiles,
                                std::string* outError) {
        const std::string key = pathToUtf8(resolvedPath);
        if (auto it = packedByCanonicalSource.find(key); it != packedByCanonicalSource.end()) {
            outRelUnderFiles = it->second;
            return true;
        }
        if (!activeHashStack.insert(key).second) {
            if (outError) *outError = "File Instance include cycle detected: " + pathToUtf8(resolvedPath.filename());
            return false;
        }

        const std::string ext = toLowerAscii(pathToUtf8(resolvedPath.extension()));
        const u32 groupId = nextLinkIdx++;
        const std::string fname = sanitizeFilenameSegment(pathToUtf8(resolvedPath.filename()));
        const std::string groupPrefix = "links/g" + std::to_string(groupId);
        const std::string mainRel = groupPrefix + "/" + fname;

        if (ext == ".hash") {
            hash::HashDocument doc{};
            if (!hash::loadHashFile(resolvedPath, doc, outError)) {
                activeHashStack.erase(key);
                return false;
            }
            SceneStore nestedScene;
            std::vector<CanonicalMesh> nestedMeshes;
            JobSystem jobs(2);
            hash::HashImportResult hr{};
            if (!hash::importHashToScene(doc, nestedScene, nestedMeshes, jobs, hr, 0.001, nullptr)) {
                activeHashStack.erase(key);
                if (outError) *outError = "Failed importing linked HASH: " + pathToUtf8(resolvedPath.filename());
                return false;
            }
            // Rewrite external dependencies inside nestedScene relative to `files/`!
            // Note: FileInstanceManager resolves nested InstanceParams::externalFile relative to nested .hash's directory,
            // i.e. `files/links/g<groupId>/`, so we prepend "../../" to reference sibling `files/...` cleanly.
            if (!rewriteAndPackSceneDependencies(nestedScene, resolvedPath.parent_path(), "../../", outError)) {
                activeHashStack.erase(key);
                return false;
            }
            std::vector<u8> reencoded;
            if (!hash::exportSceneToHash(nestedScene, nestedMeshes, reencoded, 1000.0, true, nullptr)) {
                activeHashStack.erase(key);
                if (outError) *outError = "Failed re-encoding linked HASH: " + pathToUtf8(resolvedPath.filename());
                return false;
            }
            packedByCanonicalSource.emplace(key, mainRel);
            addPlayerEntry("files/" + mainRel, std::move(reencoded), false);
            activeHashStack.erase(key);
            outRelUnderFiles = mainRel;
            return true;
        }

        // Non-HASH external asset (.obj, .gltf, .glb, .stl, .ply, .vtk, .3mf, .step, .svg, .dxf)
        std::vector<u8> mainBytes;
        if (!readAllFileBytes(resolvedPath, mainBytes, outError)) {
            activeHashStack.erase(key);
            return false;
        }
        packedByCanonicalSource.emplace(key, mainRel);
        addPlayerEntry("files/" + mainRel, std::move(mainBytes), true);

        std::vector<std::pair<std::filesystem::path, std::string>> companions;
        if (ext == ".obj") {
            collectObjCompanions(resolvedPath, companions);
        } else if (ext == ".gltf") {
            collectGltfCompanions(resolvedPath, companions);
        }
        for (const auto& [compFull, compRel] : companions) {
            std::vector<u8> compBytes;
            if (!readAllFileBytes(compFull, compBytes, outError)) {
                activeHashStack.erase(key);
                return false;
            }
            addPlayerEntry("files/" + groupPrefix + "/" + compRel, std::move(compBytes), true);
        }

        activeHashStack.erase(key);
        outRelUnderFiles = mainRel;
        return true;
    }

    // Rewrites external texture paths, camera HDRI paths, and FileInstance paths in `stagedScene`
    // and packs all referenced files into `files/`.
    bool rewriteAndPackSceneDependencies(SceneStore& stagedScene,
                                         const std::filesystem::path& baseDir,
                                         std::string_view relPrefixToFilesRoot,
                                         std::string* outError) {
        // 1. External textures without embedded bytes
        for (auto& asset : stagedScene.textureAssetsMut()) {
            if (!asset.encodedBytes.empty() || asset.path.empty() || asset.path.starts_with("data:")) continue;
            if (asset.path.starts_with("blob:")) {
                if (outError) *outError = "Temporary image is missing its embedded bytes: " + asset.path;
                return false;
            }
            std::filesystem::path resolved;
            if (resolveDiskFile(asset.path, baseDir, resolved)) {
                // Skip duplicating built-in FRMB textures if the exact relative key already exists in FRMB
                // AND was not loaded from an explicit absolute override outside built-in textures.
                const std::string normKey = normalizeForwardSlashes(asset.path);
                std::vector<u8> probe;
                const bool isBuiltinFrmb = !pathFromUtf8(asset.path).is_absolute() &&
                                           normKey.starts_with("textures/") &&
                                           lookupEmbeddedAsset(normKey, probe) && !probe.empty();
                if (!isBuiltinFrmb) {
                    std::string rel;
                    if (!packExternalFile(resolved, "textures", nextTexIdx, rel, outError)) return false;
                    asset.path = std::string(relPrefixToFilesRoot) + rel;
                }
            } else {
                // Check if built-in FRMB already owns this texture (e.g. standalone Frame.exe outside repo)
                const std::string normKey = normalizeForwardSlashes(asset.path);
                std::vector<u8> probe;
                if (!lookupEmbeddedAsset(normKey, probe) || probe.empty()) {
                    if (outError) *outError = "Missing external texture for EXE Player: " + asset.path;
                    return false;
                }
            }
        }

        // 2. Camera HDRI / Environment images + Linked File Instances
        for (u32 i = 0; i < stagedScene.count(); ++i) {
            const EntityId eid = stagedScene.entityIds()[i];
            if (const auto* cp = stagedScene.cameraParams(eid); cp && !cp->envImagePath.empty()) {
                const std::string& envPath = cp->envImagePath;
                const auto guid = Guid128::fromHex(envPath);
                const bool isEmbeddedGuid = guid && stagedScene.findTextureAssetByGuid(*guid) != kInvalidU32;
                if (!isEmbeddedGuid && !envPath.starts_with("data:")) {
                    if (envPath.starts_with("blob:")) {
                        if (outError) *outError = "Camera environment image is missing persistent bytes";
                        return false;
                    }
                    std::filesystem::path resolved;
                    if (resolveDiskFile(envPath, baseDir, resolved)) {
                        std::string rel;
                        if (!packExternalFile(resolved, "env", nextEnvIdx, rel, outError)) return false;
                        CameraParams updated = *cp;
                        updated.envImagePath = std::string(relPrefixToFilesRoot) + rel;
                        stagedScene.setCameraParams(eid, updated, false);
                    } else {
                        std::vector<u8> embBytes;
                        const std::string normKey = normalizeForwardSlashes(envPath);
                        if (!lookupEmbeddedAsset(normKey, embBytes) || embBytes.empty()) {
                            if (outError) *outError = "Missing camera environment image for EXE Player: " + envPath;
                            return false;
                        }
                        const std::string fname = sanitizeFilenameSegment(pathToUtf8(pathFromUtf8(normKey).filename()));
                        const std::string rel = "env/" + std::to_string(nextEnvIdx++) + "_" + fname;
                        addPlayerEntry("files/" + rel, std::move(embBytes), true);
                        CameraParams updated = *cp;
                        updated.envImagePath = std::string(relPrefixToFilesRoot) + rel;
                        stagedScene.setCameraParams(eid, updated, false);
                    }
                }
            }
            if (const auto* ip = stagedScene.instanceParams(eid); ip && !ip->externalFile.empty() && !ip->sourceGuid.isValid()) {
                std::filesystem::path resolved;
                if (!resolveDiskFile(ip->externalFile, baseDir, resolved)) {
                    if (outError) *outError = "Missing linked File Instance for EXE Player: " + ip->externalFile;
                    return false;
                }
                std::string rel;
                if (!packLinkedFileInstance(resolved, rel, outError)) return false;
                InstanceParams updated = *ip;
                updated.externalFile = std::string(relPrefixToFilesRoot) + rel;
                stagedScene.setInstanceParams(eid, updated, false);
            }
        }
        return true;
    }
};

// Builds a plugin:atomic block from disk (fallback when dev frame_native.exe has no FRMP plugin:atomic overlay).
bool buildAtomicBlockFromDisk(const std::filesystem::path& appRootDir,
                              OverlayWriteBlock& outBlock,
                              std::string* outError) {
    outBlock = OverlayWriteBlock{};
    outBlock.name = "plugin:atomic";
    outBlock.blockFlags = kBlockFlagPlugin;

    std::vector<std::filesystem::path> roots;
    if (!appRootDir.empty()) roots.push_back(appRootDir);
    std::error_code ec;
    roots.push_back(std::filesystem::current_path(ec));
    roots.push_back(std::filesystem::current_path(ec).parent_path());
    const auto hostExe = hostOverlayExecutablePath();
    if (!hostExe.empty()) {
        roots.push_back(hostExe.parent_path());
        roots.push_back(hostExe.parent_path().parent_path().parent_path());
    }

    std::filesystem::path atomicDir;
    for (const auto& r : roots) {
        if (r.empty()) continue;
        const auto cand = r / "plugins" / "atomic";
        if (std::filesystem::is_regular_file(cand / "plugin.json", ec) &&
            std::filesystem::is_regular_file(cand / "plugin.js", ec) &&
            std::filesystem::is_regular_file(cand / "icon.svg", ec)) {
            atomicDir = cand;
            break;
        }
    }
    if (atomicDir.empty()) {
        if (outError) *outError = "Atomic plugin resources are unavailable for EXE Player export";
        return false;
    }

    const std::string idxJson = "[\"atomic/plugin.json\"]\n";
    const std::string icoJson = "[{\"id\":\"atomic\",\"name\":\"Atomic\",\"icon\":\"atomic/icon.svg\"}]\n";
    outBlock.entries.push_back({"plugins/index.json", std::vector<u8>(idxJson.begin(), idxJson.end()), true});
    outBlock.entries.push_back({"plugins/icons.json", std::vector<u8>(icoJson.begin(), icoJson.end()), true});

    for (const char* fn : {"plugin.json", "icon.svg", "plugin.js"}) {
        std::vector<u8> bytes;
        if (!readAllFileBytes(atomicDir / fn, bytes, outError)) return false;
        outBlock.entries.push_back({std::string("plugins/atomic/") + fn, std::move(bytes), true});
    }
    return true;
}

} // namespace

bool exportSceneToExePlayerFile(const SceneStore& scene,
                                std::span<const CanonicalMesh> meshes,
                                const std::filesystem::path& dstExePath,
                                const ExePlayerExportOptions& opts,
                                std::string* outError) {
    auto fail = [&](const std::string& msg) {
        if (outError) *outError = msg;
        return false;
    };

    const std::filesystem::path hostExe = opts.hostExePath.empty() ? hostOverlayExecutablePath() : opts.hostExePath;
    if (hostExe.empty()) return fail("Host Frame executable path is unavailable for EXE Player export");

    std::error_code ec;
    if (!std::filesystem::is_regular_file(hostExe, ec) || ec) {
        return fail("Host Frame executable does not exist: " + pathToUtf8(hostExe));
    }

    SceneAssetUsage usage{};
    if (!analyzeSceneAssetUsage(scene, usage, outError)) return false;

    // Stage a clean copy of SceneStore so we can normalize external paths without mutating live editor state.
    SceneStore stagedScene = scene;
    stagedScene.setCanonicalMeshesRef(nullptr);
    stagedScene.setSurfaceClonerMeshes({});

    ExePackState pack{opts};
    if (!pack.rewriteAndPackSceneDependencies(stagedScene, opts.sceneBaseDir, "", outError)) {
        return false;
    }

    // Pack all frame.player-assets declared resources into files/assets/<normalized-rel-path>
    std::vector<std::string> packedAssets;
    for (const std::string& rawRes : usage.declaredResources) {
        std::string safeRel;
        if (!normalizeSafeRelativePath(rawRes, safeRel)) {
            return fail("Invalid frame.player-assets resource path: " + rawRes);
        }
        std::vector<u8> bytes;
        std::filesystem::path resolved;
        if (pack.resolveDiskFile(safeRel, opts.sceneBaseDir, resolved)) {
            if (!readAllFileBytes(resolved, bytes, outError)) return false;
        } else if (!lookupEmbeddedAsset(safeRel, bytes) || bytes.empty()) {
            return fail("Missing frame.player-assets resource for EXE Player: " + rawRes);
        }
        pack.addPlayerEntry("files/assets/" + safeRel, std::move(bytes), true);
        packedAssets.push_back(safeRel);
    }

    // Encode staged scene into binary HASH (preserving saved Perspective camera, shading, animation, Scene Control, etc.)
    std::vector<u8> hashBytes;
    if (!hash::exportSceneToHash(stagedScene, meshes, hashBytes, 1000.0, true, opts.perspectiveCamera)) {
        return fail("Failed encoding scene HASH for EXE Player");
    }

    PlayerManifest manifest{};
    manifest.version      = 1u;
    manifest.title        = opts.title.empty() ? "Frame" : opts.title;
    manifest.sceneFile    = "scene.hash";
    manifest.hasAtomic    = usage.usesAtomic;
    manifest.playerAssets = std::move(packedAssets);
    const std::string manifestStr = buildManifestJson(manifest);

    OverlayWriteBlock playerBlock{};
    playerBlock.name       = "player";
    playerBlock.blockFlags = kBlockFlagPlayerPayload;
    playerBlock.entries.push_back({"manifest.json", std::vector<u8>(manifestStr.begin(), manifestStr.end()), true});
    playerBlock.entries.push_back({"scene.hash", std::move(hashBytes), false}); // HASH is already gzip-compressed
    for (auto& e : pack.playerEntries) {
        playerBlock.entries.push_back(std::move(e));
    }

    std::vector<OverlayWriteBlock>    writeBlocks;
    std::vector<OverlayVerbatimBlock> verbatimBlocks;
    writeBlocks.push_back(std::move(playerBlock));

    u32 flags = kOverlayFlagPlayerMode;
    if (usage.usesAtomic) {
        // Include plugin:atomic ONLY when the scene actually uses atomic!
        // Prefer zero-recompression verbatim copy from host Frame.exe's FRMP overlay.
        OverlayVerbatimBlock atomicVerbatim{};
        if (readOverlayVerbatimBlock(hostExe, "plugin:atomic", atomicVerbatim)) {
            verbatimBlocks.push_back(std::move(atomicVerbatim));
            flags |= kOverlayFlagHasPluginAtomic;
        } else {
            OverlayWriteBlock atomicDisk{};
            if (!buildAtomicBlockFromDisk(opts.appRootDir, atomicDisk, outError)) {
                return false;
            }
            writeBlocks.push_back(std::move(atomicDisk));
            flags |= kOverlayFlagHasPluginAtomic;
        }
    }

    // Notice: web-exporter is NEVER copied into an exported EXE Player!
    return writeExecutableWithOverlay(hostExe, dstExePath, flags, writeBlocks, verbatimBlocks, outError);
}

bool exportSceneToExePlayerBytes(const SceneStore& scene,
                                 std::span<const CanonicalMesh> meshes,
                                 std::vector<u8>& outBytes,
                                 const ExePlayerExportOptions& opts,
                                 std::string* outError) {
    outBytes.clear();
    static std::atomic<u64> gTmpSeq{1ull};
    const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count()) ^
                      (gTmpSeq.fetch_add(1ull, std::memory_order_relaxed) * 1099511628211ull);
    std::error_code ec;
    const auto tmpPath = std::filesystem::temp_directory_path(ec) /
                         ("frame_exe_export_" + std::to_string(stamp) + ".exe");
    struct CleanupGuard {
        std::filesystem::path p;
        ~CleanupGuard() { std::error_code e; std::filesystem::remove(p, e); }
    } guard{tmpPath};

    if (!exportSceneToExePlayerFile(scene, meshes, tmpPath, opts, outError)) return false;
    return readAllFileBytes(tmpPath, outBytes, outError);
}

} // namespace frame::io

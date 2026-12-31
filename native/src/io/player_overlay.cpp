#include "io/field_reader.hpp"
#include "io/player_overlay.hpp"
#include "io/file_policy.hpp"
#include "io/file_bytes.hpp"

#include "core/expansion_budget.hpp"
#include "core/job_system.hpp"
#include "core/utf8_path.hpp"
#include "io/gzip_codec.hpp"
#include "io/hash_codec.hpp"
#include "core/protocol_json.hpp"
#include "io/polygon_import.hpp"
#include "io/uri.hpp"
#include "io/web_io.hpp"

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
constexpr u64 kFnvOffset = 14695981039346656037ull;

std::mutex            gHostOverlayMutex;
std::filesystem::path gHostOverlayExePath;
EmbeddedAssetLookupFn gEmbeddedAssetLookup;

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
    if (raw.find('#') != raw.npos || raw.ends_with('/') || raw.ends_with('\\')) return false;
    return policy::normalizeContainedRelativePath(raw, false, outNorm) == policy::FileError::Ok;
}

std::string buildManifestJson(const PlayerManifest& m) {
    std::ostringstream oss;
    oss << "{\"version\":" << m.version
        << ",\"title\":" << unicode::jsonEscape(m.title)
        << ",\"sceneFile\":" << unicode::jsonEscape(m.sceneFile)
        << ",\"hasAtomic\":" << (m.hasAtomic ? "true" : "false")
        << ",\"playerAssets\":[";
    for (size_t i = 0; i < m.playerAssets.size(); ++i) {
        if (i) oss << ',';
        oss << unicode::jsonEscape(m.playerAssets[i]);
    }
    oss << "]}";
    return oss.str();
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

// Read the already-loaded document once, retaining only safe local files.
// As in the importers, absent optional maps and embedded data need no file.
bool collectCompanions(std::span<const u8> bytes, const std::filesystem::path& directory,
                       std::string_view ext, std::vector<OverlayWriteEntry>& out, std::string* error) {
    std::unordered_set<std::string> seen;
    auto add = [&](const std::filesystem::path& base, std::string_view prefix, std::string_view name,
                   std::filesystem::path* source = nullptr) {
        std::string relative;
        std::filesystem::path path;
        if (!normalizeSafeRelativePath(name, relative) || !resolveSafeRelativePath(base, name, path)) return true;
        if (!prefix.empty()) relative.insert(0, prefix);
        std::error_code ec;
        if (!seen.insert(relative).second || !std::filesystem::is_regular_file(path, ec) || ec) return true;
        std::vector<u8> data;
        if (!readFileBytes(path, data, error)) return false;
        if (source) *source = std::move(path);
        out.push_back({std::move(relative), std::move(data)});
        return true;
    };
    if (ext == ".obj") {
        WavefrontReader obj({reinterpret_cast<const char*>(bytes.data()), bytes.size()});
        while (obj.next()) {
            const auto name = obj.library();
            if (name.empty()) continue;
            std::filesystem::path source;
            if (!add(directory, {}, name, &source)) return false;
            if (source.empty()) continue;
            const auto& library = out.back();
            const auto prefix = library.path.substr(0, library.path.rfind('/') + 1);
            WavefrontReader mtl({reinterpret_cast<const char*>(library.rawBytes.data()), library.rawBytes.size()});
            const auto folder = source.parent_path();
            while (mtl.next()) {
                const auto key = toLowerAscii(std::string(mtl.key));
                if ((key.starts_with("map_") || key == "bump" || key == "norm" || key == "disp" ||
                     key == "decal" || key == "refl") && !add(folder, prefix, mtl.mapPath())) return false;
            }
        }
    } else if (ext == ".gltf" || ext == ".glb") {
        GltfDocument document;
        if (!document.read(bytes, error)) return false;
        std::string decoded;
        for (const auto uri : document.externalUris())
            if (decodeUriComponent(uri, decoded) && !add(directory, {}, decoded)) return false;
    }
    return true;
}

bool visitFileRange(std::ifstream& src, u64 offset, u64 count, const GzipConsumer& consume) {
    src.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!src.good()) return false;
    std::array<u8, kCopyChunkBytes> buf;
    while (count) {
        const size_t chunk = static_cast<size_t>(std::min<u64>(count, buf.size()));
        src.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(chunk));
        if (!src.good() || !consume({buf.data(), chunk})) return false;
        count -= chunk;
    }
    return true;
}

bool copyBase(std::ifstream& src, std::ofstream& dst, u64 bytes) {
    return visitFileRange(src, 0, bytes, [&](auto part) { return writeFileBytes(dst, part); });
}

bool verifyRange(std::ifstream& src, u64 offset, u64 bytes, u64 expected) {
    u64 hash = kFnvOffset;
    return visitFileRange(src, offset, bytes, [&](auto part) {
        hash = overlayFnv1a64(part, hash);
        return true;
    }) && hash == expected;
}

// The consumer may see provisional output. Publish it only after verifying
// both the length and the checksum of the entire decoded entry.
bool visitEntry(std::ifstream& src, u64 blockOffset, const OverlayEntryDesc& ent,
                const GzipConsumer& consume, std::string* outError) {
    u64 hash = kFnvOffset, remaining = ent.rawSize;
    auto deliver = [&](std::span<const u8> part) {
        if (part.size() > remaining || !consume(part)) return false;
        remaining -= part.size();
        hash = overlayFnv1a64(part, hash);
        return true;
    };
    const u64 offset = blockOffset + ent.dataOffset;
    bool ok = false;
    if (ent.entryFlags & kEntryFlagGzip) {
        std::vector<u8> stored;
        if (ent.storedSize > stored.max_size() || ent.storedSize > ExpansionBudget::remainingBytes()) {
            if (outError) *outError = "Insufficient storage for packed entry: " + ent.path;
            return false;
        }
        stored.resize(static_cast<size_t>(ent.storedSize));
        src.seekg(static_cast<std::streamoff>(offset));
        if (!stored.empty()) src.read(reinterpret_cast<char*>(stored.data()), static_cast<std::streamsize>(stored.size()));
        ok = src.good() && visitGzip(stored, ent.rawSize, deliver);
    } else {
        ok = visitFileRange(src, offset, ent.storedSize, deliver);
    }
    if (ok && !remaining && hash == ent.contentHash) return true;
    if (outError) *outError = "Failed reading or verifying overlay entry: " + ent.path;
    return false;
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
    std::ifstream f(filePath, std::ios::binary | std::ios::ate);
    const auto end = f.tellg();
    if (end < 64) return false;
    const u64 bytes = static_cast<u64>(end);
    f.seekg(0);
    u8 dos[64]{};
    f.read(reinterpret_cast<char*>(dos), 64);
    if (!f.good() || dos[0] != 'M' || dos[1] != 'Z') return false;
    const u32 peOff = loadField<u32>(dos + 60);
    if (peOff < 64u || peOff > bytes - 24u) return false;

    f.seekg(static_cast<std::streamoff>(peOff), std::ios::beg);
    u8 peHdr[24]{};
    f.read(reinterpret_cast<char*>(peHdr), 24);
    if (!f.good() || peHdr[0] != 'P' || peHdr[1] != 'E' || peHdr[2] != 0 || peHdr[3] != 0) return false;

    const u16 numSections = loadField<u16>(peHdr + 6);
    const u16 optHdrSize  = loadField<u16>(peHdr + 20);
    if (numSections == 0u) return false;

    u64 maxEnd = static_cast<u64>(peOff) + 24u + static_cast<u64>(optHdrSize) + static_cast<u64>(numSections) * 40u;

    if (maxEnd > bytes) return false;
    // Inspect optional header Security Data Directory (certificate table, if signed)
    if (optHdrSize >= 96u + 5u * 8u) {
        std::vector<u8> opt(optHdrSize);
        f.read(reinterpret_cast<char*>(opt.data()), static_cast<std::streamsize>(optHdrSize));
        if (!f.good()) return false;
        const u16 optMagic = loadField<u16>(opt.data());
        const size_t ddOff = (optMagic == 0x20Bu) ? 112u : ((optMagic == 0x10Bu) ? 96u : 0u);
        if (ddOff != 0u && ddOff + 5u * 8u <= opt.size()) {
            // Security directory is index 4; VirtualAddress is actually a raw file offset for certificates.
            const u32 secOff = loadField<u32>(opt.data() + ddOff + 4u * 8u);
            const u32 secSz  = loadField<u32>(opt.data() + ddOff + 4u * 8u + 4u);
            if (secOff > 0u && secSz > 0u) {
                maxEnd = std::max(maxEnd, static_cast<u64>(secOff) + static_cast<u64>(secSz));
            }
        }
    } else {
        f.seekg(static_cast<std::streamoff>(peOff) + 24u + optHdrSize, std::ios::beg);
    }

    for (u16 i = 0; i < numSections; ++i) {
        u8 sh[40]{};
        f.read(reinterpret_cast<char*>(sh), 40);
        if (!f.good()) return false;
        const u32 rawSize = loadField<u32>(sh + 16);
        const u32 rawPtr  = loadField<u32>(sh + 20);
        if (rawSize > 0u) {
            maxEnd = std::max(maxEnd, static_cast<u64>(rawPtr) + static_cast<u64>(rawSize));
        }
    }
    if (maxEnd > bytes) return false;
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

    const u64 basePeSize      = loadField<u64>(footer + 8u);
    const u64 overlaySize     = loadField<u64>(footer + 16u);
    const u64 dirOffset       = loadField<u64>(footer + 24u);
    const u64 dirSize         = loadField<u64>(footer + 32u);
    const u32 overlayFlags    = loadField<u32>(footer + 40u);
    const u32 footerVersion   = loadField<u32>(footer + 44u);
    const u64 payloadChecksum = loadField<u64>(footer + 48u);
    const u64 dirChecksum     = loadField<u64>(footer + 56u);

    if (footerVersion != kOverlayVersion) return fail("Unsupported FRMP overlay version");
    if (!basePeSize || basePeSize > fileSize || overlaySize != fileSize - basePeSize) {
        return fail("Corrupt FRMP overlay size");
    }
    if (overlaySize < kOverlayFooterSize || dirSize < 24u) {
        return fail("Corrupt FRMP directory bounds");
    }
    if (dirOffset > overlaySize - kOverlayFooterSize || dirSize != overlaySize - kOverlayFooterSize - dirOffset) {
        return fail("Corrupt FRMP directory offset");
    }

    u64 peEnd = 0u;
    if (detectPeSectionsEnd(exePath, peEnd) && basePeSize < peEnd) {
        return fail("FRMP basePeSize points inside PE sections");
    }

    f.seekg(static_cast<std::streamoff>(basePeSize + dirOffset));
    u64 unread = dirSize, hash = kFnvOffset;
    ExpansionBudget memory{ExpansionBudget::remainingBytes()};
    auto readDir = [&](void* dst, size_t count) {
        if (count > unread || !f.read(static_cast<char*>(dst), static_cast<std::streamsize>(count))) return false;
        hash = overlayFnv1a64({static_cast<const u8*>(dst), count}, hash);
        unread -= count;
        return true;
    };
    auto readName = [&](std::string& name, u32 length) {
        if (!length || length > unread || length > name.max_size() || !memory.take(length)) return false;
        name.resize(length);
        return readDir(name.data(), length);
    };

    u8 row[40];
    if (!readDir(row, 24) || std::memcmp(row, kDirMagic, 4u) != 0 ||
        loadField<u32>(row + 4) != kOverlayVersion || loadField<u32>(row + 8) != overlayFlags)
        return fail("Invalid FRMD directory header");

    const u32 blockCount = loadField<u32>(row + 12), entryCount = loadField<u32>(row + 16);
    std::vector<OverlayBlockDesc> blocks;
    std::vector<OverlayEntryDesc> entries;
    // Each row includes a nonempty name or path in addition to the fixed fields.
    if (u64(blockCount) * 33u + u64(entryCount) * 41u > unread ||
        blockCount > blocks.max_size() || entryCount > entries.max_size() ||
        !memory.take(u64(blockCount) * sizeof(OverlayBlockDesc) + u64(entryCount) * sizeof(OverlayEntryDesc)))
        return fail("Invalid or unaddressable FRMD table");

    blocks.reserve(blockCount);
    for (u32 bi = 0; bi < blockCount; ++bi) {
        if (!readDir(row, 32)) return fail("Truncated FRMD block table");
        auto& blk = blocks.emplace_back();
        blk.blockFlags = loadField<u32>(row + 4);
        blk.dataOffset = loadField<u64>(row + 8);
        blk.dataSize   = loadField<u64>(row + 16);
        blk.firstEntry = loadField<u32>(row + 24);
        blk.entryCount = loadField<u32>(row + 28);
        if (blk.dataOffset > dirOffset || blk.dataSize > dirOffset - blk.dataOffset ||
            blk.firstEntry > entryCount || blk.entryCount > entryCount - blk.firstEntry)
            return fail("FRMD block bounds exceed overlay");
        if (!readName(blk.name, loadField<u32>(row))) return fail("Corrupt FRMD block name");
    }

    entries.reserve(entryCount);
    for (u32 ei = 0; ei < entryCount; ++ei) {
        if (!readDir(row, 40)) return fail("Truncated FRMD entry table");
        auto& ent = entries.emplace_back();
        ent.entryFlags  = loadField<u32>(row + 4);
        ent.dataOffset  = loadField<u64>(row + 8);
        ent.storedSize  = loadField<u64>(row + 16);
        ent.rawSize     = loadField<u64>(row + 24);
        ent.contentHash = loadField<u64>(row + 32);
        if (!(ent.entryFlags & kEntryFlagGzip) && ent.rawSize != ent.storedSize)
            return fail("FRMD uncompressed entry size mismatch");
        if (!readName(ent.path, loadField<u32>(row))) return fail("Corrupt FRMD entry path");
    }
    if (unread || hash != dirChecksum) return fail("FRMP directory length or checksum mismatch");

    for (const auto& b : blocks) {
        for (u32 i = 0; i < b.entryCount; ++i) {
            const auto& e = entries[b.firstEntry + i];
            if (e.dataOffset > b.dataSize || e.storedSize > b.dataSize - e.dataOffset)
                return fail("FRMD entry exceeds owning block slice");
        }
    }
    if (verifyFullChecksum && !verifyRange(f, basePeSize, overlaySize - 16u, payloadChecksum))
        return fail("FRMP payload checksum mismatch");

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
    if (!copyBase(in, out, basePeSize)) {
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
    ExpansionBudget memory{ExpansionBudget::remainingBytes()};
    const bool compressed = (ent->entryFlags & kEntryFlagGzip) != 0;
    if (ent->rawSize > outBytes.max_size() || (compressed && !memory.take(ent->storedSize)) ||
        (ent->rawSize > outBytes.capacity() && !memory.take(ent->rawSize))) {
        if (outError) *outError = "Insufficient storage for overlay entry: " + ent->path;
        return false;
    }
    // Never allocate an untrusted decoded length up front.
    if (!compressed) outBytes.reserve(static_cast<size_t>(ent->rawSize));
    const bool ok = visitEntry(f, info.basePeSize + blk->dataOffset, *ent, [&](auto part) {
        outBytes.insert(outBytes.end(), part.begin(), part.end());
        return true;
    }, outError);
    if (!ok) outBytes.clear();
    return ok;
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
    ExpansionBudget memory{ExpansionBudget::remainingBytes()};
    if (blk->dataSize > outBlock.payloadSlice.max_size() || !memory.take(blk->dataSize) ||
        !memory.take(u64(blk->entryCount) * sizeof(OverlayEntryDesc))) {
        if (outError) *outError = "Insufficient storage for overlay block: " + blk->name;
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
        outBlock.entries.push_back(std::move(info.entries[blk->firstEntry + i]));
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
                if (ef.is_open() && verifyRange(ef, 0, ent.rawSize, ent.contentHash)) continue;
            }
        }

        std::filesystem::create_directories(dstPath.parent_path(), ec);
        std::filesystem::path tmpPath = dstPath;
        tmpPath += ".tmp";
        std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            if (outError) *outError = "Cannot create extracted file: " + pathToUtf8(dstPath);
            return false;
        }
        const bool ok = visitEntry(f, info.basePeSize + blk->dataOffset, ent,
                                   [&](auto part) { return writeFileBytes(out, part); }, outError);
        out.close();
        if (ok && out.good()) {
            std::filesystem::rename(tmpPath, dstPath, ec);
            if (!ec) continue;
        }
        std::filesystem::remove(tmpPath, ec);
        if (ok && outError) *outError = "Failed placing extracted file: " + pathToUtf8(dstPath);
        return false;
    }
    return true;
}

bool parsePlayerManifestJson(std::string_view jsonText, PlayerManifest& outManifest) {
    outManifest = {};
    hash::FrameValue root;
    if (!protocol::JsonParser(jsonText).parse(root) || !root.isObject()) return false;
    const auto version = root.getNumber("version", 1);
    if (version < 1 || version > UINT32_MAX || std::trunc(version) != version) return false;
    PlayerManifest manifest;
    manifest.version = static_cast<u32>(version);
    manifest.title = root.getString("title", manifest.title);
    manifest.hasAtomic = root.getBool("hasAtomic");
    if (!normalizeSafeRelativePath(root.getString("sceneFile"), manifest.sceneFile)) return false;
    if (auto* assets = root.findKeyMut("playerAssets")) {
        if (!assets->isArray()) return false;
        for (auto& item : assets->arrayVal) {
            if (!item.isString()) return false;
            manifest.playerAssets.push_back(std::move(item.strVal));
        }
    }
    outManifest = std::move(manifest);
    return true;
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

    if (blocks.size() > UINT32_MAX || verbatimBlocks.size() > UINT32_MAX - blocks.size())
        return fail("FRMD block count exceeds its 32-bit field");
    const size_t blockCount = blocks.size() + verbatimBlocks.size();
    size_t entryCount = 0;
    std::vector<OverlayBlockDesc> outBlocks;
    std::vector<OverlayEntryDesc> outEntries;
    ExpansionBudget memory{ExpansionBudget::remainingBytes()};
    auto validBlock = [&](const auto& block) {
        if (block.name.empty() || block.name.size() > UINT32_MAX || !memory.take(block.name.size()) ||
            block.entries.size() > UINT32_MAX - entryCount) return false;
        entryCount += block.entries.size();
        for (const auto& ent : block.entries) {
            if (ent.path.empty() || ent.path.size() > UINT32_MAX || !memory.take(ent.path.size())) return false;
            if constexpr (requires { block.payloadSlice; }) {
                if (ent.dataOffset > block.payloadSlice.size() || ent.storedSize > block.payloadSlice.size() - ent.dataOffset ||
                    (!(ent.entryFlags & kEntryFlagGzip) && ent.rawSize != ent.storedSize)) return false;
            } else if (ent.path.find_first_not_of("./\\") == std::string::npos) return false;
        }
        return true;
    };
    if (!std::all_of(blocks.begin(), blocks.end(), validBlock) ||
        !std::all_of(verbatimBlocks.begin(), verbatimBlocks.end(), validBlock) ||
        blockCount > outBlocks.max_size() || entryCount > outEntries.max_size() ||
        !memory.take(u64(blockCount) * sizeof(OverlayBlockDesc) + u64(entryCount) * sizeof(OverlayEntryDesc)))
        return fail("Invalid or unaddressable FRMD directory");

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
    if (!copyBase(in, out, basePeSize)) {
        out.close();
        std::filesystem::remove(tmpDst, ec);
        return fail("Failed copying clean base PE image");
    }

    // 2. Stream block payload slices after basePeSize while accumulating FNV-1a payloadChecksum
    u64 payloadHash = kFnvOffset;
    u64 relCursor = 0;
    outBlocks.reserve(blockCount);
    outEntries.reserve(entryCount);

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
            std::span<const u8> stored = we.rawBytes;
            if (we.compress && !stored.empty() && gzipCompress(stored, gz) && gz.size() < stored.size()) {
                ed.entryFlags = kEntryFlagGzip;
                stored = gz;
            }
            ed.storedSize = stored.size();
            payloadHash = overlayFnv1a64(stored, payloadHash);
            if (!writeFileBytes(out, stored)) {
                out.close();
                std::filesystem::remove(tmpDst, ec);
                return fail("Failed writing overlay entry: " + ed.path);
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
        payloadHash = overlayFnv1a64(vb.payloadSlice, payloadHash);
        if (!writeFileBytes(out, vb.payloadSlice)) {
            out.close();
            std::filesystem::remove(tmpDst, ec);
            return fail("Failed writing verbatim overlay block: " + vb.name);
        }
        for (const auto& e : vb.entries) outEntries.push_back(e);
        relCursor += bd.dataSize;
        outBlocks.push_back(std::move(bd));
    }

    // 3. Serialize FRMD directory table
    const u64 dirOffset = relCursor;
    std::vector<u8> dirBuf;
    dirBuf.reserve(kOverlayFooterSize);
    u64 dirChecksum = kFnvOffset, dirSize = 0;
    auto writeDir = [&](std::span<const u8> part) {
        dirChecksum = overlayFnv1a64(part, dirChecksum);
        payloadHash = overlayFnv1a64(part, payloadHash);
        dirSize += part.size();
        writeFileBytes(out, part);
    };
    auto finishRow = [&](std::string_view name = {}) {
        writeDir(dirBuf);
        dirBuf.clear();
        if (!name.empty()) writeDir({reinterpret_cast<const u8*>(name.data()), name.size()});
    };
    dirBuf.insert(dirBuf.end(), kDirMagic, kDirMagic + 4u);
    wrU32LE(dirBuf, kOverlayVersion);
    wrU32LE(dirBuf, overlayFlags);
    wrU32LE(dirBuf, static_cast<u32>(outBlocks.size()));
    wrU32LE(dirBuf, static_cast<u32>(outEntries.size()));
    wrU32LE(dirBuf, 0u);
    finishRow();

    for (const auto& b : outBlocks) {
        wrU32LE(dirBuf, static_cast<u32>(b.name.size()));
        wrU32LE(dirBuf, b.blockFlags);
        wrU64LE(dirBuf, b.dataOffset);
        wrU64LE(dirBuf, b.dataSize);
        wrU32LE(dirBuf, b.firstEntry);
        wrU32LE(dirBuf, b.entryCount);
        finishRow(b.name);
    }
    for (const auto& e : outEntries) {
        wrU32LE(dirBuf, static_cast<u32>(e.path.size()));
        wrU32LE(dirBuf, e.entryFlags);
        wrU64LE(dirBuf, e.dataOffset);
        wrU64LE(dirBuf, e.storedSize);
        wrU64LE(dirBuf, e.rawSize);
        wrU64LE(dirBuf, e.contentHash);
        finishRow(e.path);
    }

    // 4. Write 64-byte FRMP0001 footer
    const u64 overlaySize = dirOffset + dirSize + kOverlayFooterSize;
    auto& footer = dirBuf;
    footer.insert(footer.end(), kFooterMagic, kFooterMagic + 8u);
    wrU64LE(footer, basePeSize);
    wrU64LE(footer, overlaySize);
    wrU64LE(footer, dirOffset);
    wrU64LE(footer, dirSize);
    wrU32LE(footer, overlayFlags);
    wrU32LE(footer, kOverlayVersion);
    payloadHash = overlayFnv1a64(footer, payloadHash);
    wrU64LE(footer, payloadHash);
    wrU64LE(footer, dirChecksum);
    writeFileBytes(out, footer);
    out.flush();
    const bool good = out.good();
    out.close();
    if (!good) {
        std::filesystem::remove(tmpDst, ec);
        return fail("Failed finalizing output executable");
    }

    std::filesystem::rename(tmpDst, dstExePath, ec);
    if (ec) {
        std::filesystem::remove(tmpDst, ec);
        return fail("Failed placing output executable: " + pathToUtf8(dstExePath));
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
    std::vector<const frame::AuthorEnvelope*> envelopes;
    envelopes.reserve(scene.count() + 1u);
    if (const auto* rootEnv = scene.authorData().find({})) envelopes.push_back(rootEnv);

    for (u32 i = 0; i < scene.count(); ++i) {
        const EntityId id = scene.entityIds()[i];
        if (const auto* env = scene.authorData().find(scene.guids()[i])) envelopes.push_back(env);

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

    policy::PlayerAssetsSpec spec{};
    std::string declErr;
    if (policy::parsePlayerAssetsEnvelopes(envelopes, spec, &declErr) != policy::FileError::Ok) {
        return fail(declErr);
    }
    outUsage.declaredResources = std::move(spec.resources);
    outUsage.declaredPlugins   = std::move(spec.plugins);
    if (spec.needCar)   outUsage.needCar   = true;
    if (spec.needHuman) outUsage.needHuman = true;

    std::sort(outUsage.usedPlugins.begin(), outUsage.usedPlugins.end());
    std::sort(outUsage.declaredPlugins.begin(), outUsage.declaredPlugins.end());
    std::sort(outUsage.declaredResources.begin(), outUsage.declaredResources.end());

    const bool declAtomic = std::binary_search(outUsage.declaredPlugins.begin(), outUsage.declaredPlugins.end(), std::string("atomic"));
    outUsage.usesAtomic = usedPlugSet.contains("atomic") || declAtomic;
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
        if (!readFileBytes(resolvedPath, bytes, outError)) return false;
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
        if (!readFileBytes(resolvedPath, mainBytes, outError)) {
            activeHashStack.erase(key);
            return false;
        }
        std::vector<OverlayWriteEntry> companions;
        if (!collectCompanions(mainBytes, resolvedPath.parent_path(), ext, companions, outError)) {
            activeHashStack.erase(key);
            return false;
        }
        packedByCanonicalSource.emplace(key, mainRel);
        addPlayerEntry("files/" + mainRel, std::move(mainBytes), true);
        for (auto& file : companions)
            addPlayerEntry("files/" + groupPrefix + "/" + file.path, std::move(file.rawBytes));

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
        if (!readFileBytes(atomicDir / fn, bytes, outError)) return false;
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
            if (!readFileBytes(resolved, bytes, outError)) return false;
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
    return readFileBytes(tmpPath, outBytes, outError);
}

} // namespace frame::io

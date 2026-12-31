#include "editor/command_service.hpp"
#include "io/hash_codec.hpp"
#include "core/utf8_path.hpp"
#include "core/expansion_budget.hpp"
#include "core/base64.hpp"
#include "editor/author_contract.hpp"
#include "geometry/frame_parametric.hpp"
#include "geometry/mesh_edit.hpp"
#include "geometry/patch_mask.hpp"
#include "geometry/procedural_plants.hpp"
#include "geometry/spline_edit.hpp"
#include "geometry/uv_tools.hpp"
#include "io/gzip_codec.hpp"
#include "io/hash_plan.hpp"

#include <algorithm>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#ifndef __EMSCRIPTEN__
#include <fstream>
#endif
#include <limits>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <unordered_set>

namespace frame::hash {

#ifndef __EMSCRIPTEN__
namespace {
std::vector<std::filesystem::path>& fallbackAssetRootsStorage() {
    static std::vector<std::filesystem::path> sRoots;
    return sRoots;
}
} // namespace

void setFallbackAssetRoots(std::vector<std::filesystem::path> roots) {
    fallbackAssetRootsStorage() = std::move(roots);
}
#endif

namespace {

bool validFrameRate(f64 fps) {
    return fps > 0.0 && std::isfinite(fps) && std::isfinite(1.0 / fps);
}

bool validSceneDocumentation(const FrameValue& global, std::string_view current = {}) {
    const auto* doc = global.findKey("documentation");
    return !doc || (doc->kind == FrameValue::Kind::String && SceneDocStore::canImport(doc->strVal, current));
}

bool isValidBaseType(u16 base) {
    return base == 0 || base == 3 || base == 4 || base == 5 || base == 6 || base == 7 || base == 8;
}

bool isPrecompressedImage(std::span<const u8> raw) {
    if (raw.size() < 12) return false;
    const bool png  = raw[0] == 0x89 && raw[1] == 0x50 && raw[2] == 0x4E && raw[3] == 0x47 &&
                      raw[4] == 0x0D && raw[5] == 0x0A && raw[6] == 0x1A && raw[7] == 0x0A;
    const bool jpg  = raw[0] == 0xFF && raw[1] == 0xD8 && raw[2] == 0xFF;
    const bool webp = raw[0] == 0x52 && raw[1] == 0x49 && raw[2] == 0x46 && raw[3] == 0x46 &&
                      raw[8] == 0x57 && raw[9] == 0x45 && raw[10] == 0x42 && raw[11] == 0x50;
    return png || jpg || webp;
}

u16 readU16LE(const u8* p) {
    u16 v = 0;
    std::memcpy(&v, p, 2);
    return v;
}
u32 readU32LE(const u8* p) {
    u32 v = 0;
    std::memcpy(&v, p, 4);
    return v;
}
u64 readU64LE(const u8* p) {
    u64 v = 0;
    std::memcpy(&v, p, 8);
    return v;
}

void writeU32LE(std::vector<u8>& out, u32 v) {
    const size_t at = out.size();
    out.resize(at + 4);
    std::memcpy(out.data() + at, &v, 4);
}
void writeU64LE(std::vector<u8>& out, u64 v) {
    const size_t at = out.size();
    out.resize(at + 8);
    std::memcpy(out.data() + at, &v, 8);
}

constexpr size_t kHeaderBytes = sizeof(u16) + 16 + sizeof(u64);

void writeHeader(std::vector<u8>& out, u16 encoding, Guid128 id, u64 length) {
    const size_t at = out.size();
    out.resize(at + kHeaderBytes);
    auto* wire = out.data() + at;
    std::memcpy(wire, &encoding, sizeof(encoding));
    id.toWireBytes(wire + sizeof(encoding));
    std::memcpy(wire + sizeof(encoding) + 16, &length, sizeof(length));
}

Mat4d unpackFrameMatrix12(std::span<const f64> v) {
    return v.size() < 12 ? Mat4d::identity() : Mat4d::unpackAffine(v.data());
}

constexpr std::array<f64, 12> identityFrame{1,0,0, 0,1,0, 0,0,1, 0,0,0};

// Extract optional PatchUvTable from FrameValue `parameters.patchUV`
bool extractPatchUv(const FrameValue* paramObj, PatchUvTable& outUv) {
    outUv = PatchUvTable{};
    if (!paramObj) return false;
    const FrameValue* puv = paramObj->findKey("patchUV");
    if (!puv || puv->kind != FrameValue::Kind::Object) return false;

    outUv.uid = Guid128::fromHex(puv->getString("uid")).value_or(Guid128{});
    const f64 rev = puv->getNumber("revision", 1);
    if (rev >= 0 && rev < 0x1p64 && std::floor(rev) == rev) outUv.revision = static_cast<u64>(rev);
    auto readLoop = [](const FrameValue& v, std::vector<Vec2d>& loop) -> bool {
        if (v.kind == FrameValue::Kind::Null || (v.isArray() && v.arrayVal.empty())) return true;
        if (!v.isArray() || v.arrayVal.size() < 2) return false;
        loop.reserve(v.arrayVal.size());
        for (const auto& pt : v.arrayVal) {
            if (!pt.isArray() || pt.arrayVal.size() != 2 || !pt.arrayVal[0].isNumber() || !pt.arrayVal[1].isNumber()) return false;
            const Vec2d uv{pt.arrayVal[0].asNumber(NAN), pt.arrayVal[1].asNumber(NAN)};
            if (!std::isfinite(uv.x) || !std::isfinite(uv.y)) return false;
            loop.push_back(uv);
        }
        return true;
    };

    if (const FrameValue* byIdx = puv->findKey("byIndex"); byIdx && byIdx->kind == FrameValue::Kind::Array) {
        outUv.byIndex.resize(byIdx->arrayVal.size());
        for (size_t i = 0; i < byIdx->arrayVal.size(); ++i) {
            if (!readLoop(byIdx->arrayVal[i], outUv.byIndex[i])) return false;
        }
    }
    if (const FrameValue* byKey = puv->findKey("byKey"); byKey && byKey->kind == FrameValue::Kind::Object) {
        for (const auto& [k, v] : byKey->objectVal) {
            if (!readLoop(v, outUv.byKey[k])) return false;
        }
    }
    return !outUv.byIndex.empty() || !outUv.byKey.empty();
}

} // namespace

static bool validateFiniteFloat32(std::span<const u8> raw, std::string* outError) {
    if ((raw.size() % 4u) != 0u) {
        if (outError) *outError = "Misaligned HASH Float32 payload";
        return false;
    }
    for (size_t i = 0; i < raw.size(); i += 4u) {
        const u32 w = readU32LE(raw.data() + i);
        if ((w & 0x7F800000u) == 0x7F800000u) {
            if (outError) *outError = "Non-finite Float32 in HASH geometry";
            return false;
        }
    }
    return true;
}

// ============================================================================
// Exact HASH Prediction Transforms (bit-exact match to index.html prepare/restore)
// ============================================================================

bool preparePredict(std::span<const u8> raw, RecordType type, std::vector<u8>& out) {
    out.clear();
    if (raw.size() % 4 || raw.size() / 4 > UINT32_MAX || raw.size() > out.max_size() - 4) return false;
    const u32 n = static_cast<u32>(raw.size() / 4);

    if (type == RecordType::Float32) {
        out.resize(4u + raw.size());
        std::memcpy(out.data(), &n, 4);
        const size_t o0 = 4, o1 = o0 + n, o2 = o1 + n, o3 = o2 + n;
        u32 prev[3]{0, 0, 0};
        for (u32 i = 0; i < n; ++i) {
            const u32 a = i % 3u;
            const u32 w = readU32LE(raw.data() + size_t(i) * 4);
            const u32 d = w ^ prev[a];
            prev[a] = w;
            out[o0 + i] = static_cast<u8>(d & 0xFFu);
            out[o1 + i] = static_cast<u8>((d >> 8) & 0xFFu);
            out[o2 + i] = static_cast<u8>((d >> 16) & 0xFFu);
            out[o3 + i] = static_cast<u8>((d >> 24) & 0xFFu);
        }
        return true;
    }

    if (type == RecordType::Uint32) {
        out.reserve(4u + size_t(n) * 2u);
        writeU32LE(out, n);
        u32 anchor = 0;
        for (u32 i = 0; i < n; ++i) {
            const u32 word = readU32LE(raw.data() + size_t(i) * 4);
            const i32 diff = static_cast<i32>(word - anchor);
            u32 z = (static_cast<u32>(diff) << 1) ^ static_cast<u32>(diff >> 31);
            while (z >= 128u) {
                out.push_back(static_cast<u8>((z & 0x7Fu) | 0x80u));
                z >>= 7;
            }
            out.push_back(static_cast<u8>(z));
            if (i % 3 == 0) anchor = word;
        }
        return true;
    }

    return false;
}

static bool predictionSize(RecordType type, u32 count, u64 bytes) {
    if (type == RecordType::Float32) return bytes == 4 + u64(count) * 4;
    return type == RecordType::Uint32 && bytes >= 4 + u64(count) && bytes <= 4 + u64(count) * 5;
}

static bool restorePrediction(std::span<const u8> encoded, RecordType type, std::span<u8> out,
                              std::string* outError, PredictionChecks checks = {}) {
    const auto fail = [&](const char* reason) {
        if (outError) *outError = reason;
        return false;
    };
    if (encoded.size() < 4) return fail("Truncated HASH prediction");
    const u32 n = readU32LE(encoded.data());
    if (!predictionSize(type, n, encoded.size()) || (!out.empty() && out.size() != u64(n) * 4))
        return fail("Invalid HASH prediction length");
    if (type == RecordType::Float32) {
        const u8* planes = encoded.data() + 4;
        bool nonFinite = false;
        u32 prev[3]{};
        auto next = [&](size_t i, u32 axis) {
            const auto* p = planes + i;
            const u32 w = prev[axis] ^= u32(p[0]) | (u32(p[n]) << 8) |
                          (u32(p[2*size_t(n)]) << 16) | (u32(p[3*size_t(n)]) << 24);
            nonFinite |= (w & 0x7F800000u) == 0x7F800000u;
            if (!out.empty()) std::memcpy(out.data() + i * 4, &w, 4);
        };
        size_t i = 0;
        for (; i + 2 < n; i += 3) {
            next(i, 0); next(i + 1, 1); next(i + 2, 2);
        }
        for (; i < n; ++i) next(i, u32(i % 3));
        return !checks.finite || !nonFinite || fail("Non-finite Float32 in HASH geometry");
    }

    // In each triangle, all three deltas use the previous or current first
    // vertex. Most differences fit in one byte.
    size_t at = 4;
    u32 anchor = 0, maximum = 0;
    for (u32 i = 0; i < n; ++i) {
        if (at == encoded.size()) return fail("Truncated HASH integer prediction");
        u32 z = encoded[at++];
        if (z >= 128u) {
            z &= 127u;
            for (u32 shift = 7;; shift += 7) {
                if (at == encoded.size()) return fail("Truncated HASH integer prediction");
                const u32 b = encoded[at++];
                if (shift == 28 && b >= 16u) return fail("HASH integer prediction overflow");
                if (!b) return fail("Noncanonical HASH integer prediction");
                z |= (b & 127u) << shift;
                if (b < 128u) break;
            }
        }
        const u32 word = anchor + ((z >> 1) ^ (0u - (z & 1u)));
        if (i % 3 == 0) anchor = word;
        maximum = std::max(maximum, word);
        if (!out.empty()) std::memcpy(out.data() + size_t(i) * 4, &word, 4);
    }
    if (at != encoded.size()) return fail("Trailing HASH integer prediction");
    if (n && checks.maxExclusive && maximum >= *checks.maxExclusive) return fail("Invalid HASH geometry");
    if (checks.maximum) *checks.maximum = n ? i64(maximum) : -1;
    return true;
}

bool restorePredict(std::span<const u8> encoded, RecordType type, std::vector<u8>& out,
                    std::string* outError, PredictionChecks checks) {
    out.clear();
    const u32 n = encoded.size() >= 4 ? readU32LE(encoded.data()) : 0;
    if (!predictionSize(type, n, encoded.size()) || n > out.max_size() / 4) {
        if (outError) *outError = "Invalid HASH prediction length";
        return false;
    }
    out.resize(size_t(n) * 4);
    if (restorePrediction(encoded, type, out, outError, checks)) return true;
    out.clear();
    return false;
}

// ============================================================================
// Binary HASH File Reader & Writer
// ============================================================================

namespace {
struct HashAuthorAdmission {
    author_rules::ReservationLedger ledger;

    bool accept(const std::optional<FrameValue>& parameters, std::string* outError = nullptr) {
        const FrameValue* data = parameters ? parameters->findKey("authorData") : nullptr;
        // FrameAuthorData.envelope treats null and undefined as absent.
        if (!data || data->kind == FrameValue::Kind::Null || data->kind == FrameValue::Kind::Undefined) return true;
        std::string error;
        if (!editor::author::validateHashAuthorEnvelope(*data, error)) {
            if (outError) *outError = std::move(error);
            return false;
        }
        // Validated live and retired IDs are unique per owner. Count them
        // directly, without materializing another copy of every payload.
        const auto* records = data->findKey("records");
        const auto* retired = data->findKey("retired");
        const bool map = records->kind == FrameValue::Kind::Object;
        const size_t live = map ? records->objectVal.size() : records->arrayVal.size();
        const size_t count = live + (retired ? retired->arrayVal.size() : 0u);
        const auto status = ledger.admit(0, count);
        if (status != author_rules::ReservationLedger::Status::Ok) {
            if (outError) *outError = author_rules::ReservationLedger::message(status);
            return false;
        }
        // Native record maps acquire typed payloads, names and refs on save.
        // Check the actual saved shape and its expanded budget before Open.
        if (!map) return true;
        const auto saved = editor::author::authorEnvelopeValue(editor::author::authorEnvelopeFromValue(*data));
        if (editor::author::validateHashAuthorEnvelope(saved, error)) return true;
        if (outError) *outError = std::move(error);
        return false;
    }
};
} // namespace

// Resolve a record into its final typed vector. Large compressed payloads
// are measured with a bounded deflate history before trusting any raw length.
// The second pass writes straight to the destination. Only predictions need
// their byte planes kept together, one block at a time.
static bool decodePayload(std::span<const u8> slice, RecordType type, u16 encoding, u64 limit,
                          ExpansionBudget& budget, const std::function<std::span<u8>(size_t)>& allocate,
                          std::string* error) {
    const u32 width = typeWidth(type);
    if (!width) return false;
    const bool chunked = (encoding & kFlagChunked) != 0;
    size_t count = 1, start = 0;
    u64 size = 0;
    u32 blockSize = 0;
    if (chunked) {
        if (slice.size() < 16) return false;
        size = readU64LE(slice.data());
        blockSize = readU32LE(slice.data() + 8);
        count = readU32LE(slice.data() + 12);
        if (size > limit || size % width || !blockSize || blockSize % width ||
            count != (size ? 1 + (size - 1) / blockSize : 0) || count > (slice.size() - 16) / 8) return false;
        start = 16 + 8 * count;
    }
    std::vector<u8> scratch;
    u64 scratchBytes = 0;
    bool cached = false;
    std::span<u8> target;
    auto blocks = [&](bool write) {
        size_t at = start, offset = 0;
        for (size_t i = 0; i < count; ++i) {
            const size_t len = chunked ? readU32LE(slice.data() + 16 + i * 8) : slice.size();
            const u32 flags = chunked ? readU32LE(slice.data() + 20 + i * 8) : encoding & (kFlagPredict | kFlagZip);
            if (len > slice.size() - at || (flags != 0 && flags != kFlagZip &&
                (flags != (kFlagZip | kFlagPredict) || (type != RecordType::Float32 && type != RecordType::Uint32)))) return false;
            const auto input = slice.subspan(at, len);
            at += len;
            const bool predict = flags & kFlagPredict;
            const u64 expected = chunked ? std::min<u64>(blockSize, size - offset) : limit;
            if (!write) {
                u64 decoded = 0;
                u32 words = 0;
                u64 complete = 0;
                unsigned shift = 0;
                auto inspect = [&](std::span<const u8> bytes) {
                    if (!predict && type == RecordType::Float32 && !validateFiniteFloat32(bytes, error)) return false;
                    const bool first = !decoded;
                    decoded += bytes.size();
                    if (!predict) return true;
                    if (first) {
                        if (bytes.size() < 4) return false;
                        words = readU32LE(bytes.data());
                        if (u64(words) * 4 > expected || (chunked && u64(words) * 4 != expected)) return false;
                        bytes = bytes.subspan(4);
                    }
                    if (type == RecordType::Uint32) for (u8 b : bytes) {
                        if (shift == 28 && (b & 0xf0)) return false;
                        if (b & 128) shift += 7;
                        else {
                            if ((shift && !b) || ++complete > words) return false;
                            shift = 0;
                        }
                    }
                    return true;
                };
                if (!flags) {
                    if (len > expected || !inspect(input)) return false;
                } else {
                    const u64 maxWords = std::min<u64>(UINT32_MAX, expected / 4);
                    const u64 bound = predict ? 4 + maxWords * (type == RecordType::Float32 ? 4 : 5) : expected;
                    // Small records need only one inflate. The compressed-size
                    // test rules out ISIZE wrap (deflate emits at most 1032:1).
                    cached = !chunked && len >= 18 && len <= kChunkBytes &&
                             readU32LE(input.data() + len - 4) <= kChunkBytes;
                    if (cached) {
                        if (!io::gzipDecompress(input, scratch, std::max<u64>(1, std::min<u64>(bound, kChunkBytes)), error) ||
                            !inspect(scratch)) return false;
                    } else if (!io::visitGzip(input, std::max<u64>(1, bound), inspect, error)) return false;
                    if (decoded > bound) return false;
                    if (predict) {
                        if (!predictionSize(type, words, decoded) ||
                            (type == RecordType::Uint32 && (shift || complete != words))) return false;
                        scratchBytes = std::max(scratchBytes, decoded);
                        decoded = u64(words) * 4;
                    }
                }
                if (decoded > expected || decoded % width || (chunked && decoded != expected)) return false;
                if (!chunked) size = decoded;
            } else {
                const size_t n = static_cast<size_t>(chunked ? expected : size);
                auto out = allocate ? target.subspan(offset, n) : std::span<u8>{};
                if (predict) {
                    if (!cached && !io::gzipDecompress(input, scratch, scratchBytes, error)) return false;
                    if (!restorePrediction(scratch, type, out, error)) return false;
                } else if (allocate && n) {
                    if (cached || !flags) std::memcpy(out.data(), cached ? scratch.data() : input.data(), n);
                    else if (!io::visitGzip(input, n, [&](std::span<const u8> bytes) {
                        if (bytes.size() > out.size()) return false;
                        std::memcpy(out.data(), bytes.data(), bytes.size());
                        out = out.subspan(bytes.size());
                        return true;
                    }, error) || !out.empty()) return false;
                }
            }
            offset += static_cast<size_t>(chunked ? expected : size);
        }
        return at == slice.size() && offset == size;
    };
    if (!blocks(false)) return false;
    if (!allocate && !scratchBytes) return true;
    if (allocate && !budget.take(size)) return false;
    if (std::max<u64>(scratch.capacity(), scratchBytes) > budget.remaining || scratchBytes > scratch.max_size()) return false;
    scratch.reserve(static_cast<size_t>(scratchBytes));
    if (allocate) {
        target = allocate(static_cast<size_t>(size));
        if (target.size() != size) return false;
    }
    return blocks(true);
}

static bool readHashDocument(std::span<const u8> bytes, HashDocument& outDoc, std::string* outError) {
    outDoc = HashDocument{};
    if (bytes.size() < kHeaderBytes) {
        if (outError) *outError = "Empty or truncated HASH file";
        return false;
    }

    struct IndexedRow {
        RecordType type     = RecordType::Bytes;
        u16        encoding = 0;
        size_t     offset   = 0;
        size_t     length   = 0;
        bool       unsupported = false, consumed = false;
    };

    // Desktop reports remaining physical and commit space. When the host
    // cannot query RAM, allow the resident input plus portable expansion.
    ExpansionBudget budget{ExpansionBudget::available(ExpansionBudget::portableBytes + bytes.size())};
#ifdef __EMSCRIPTEN__
    if (!budget.take(bytes.size())) return false;
#endif
    auto charge = [&](size_t count, size_t stride) {
        if (count <= budget.remaining / stride) return budget.take(u64(count) * stride);
        if (outError) *outError = "Insufficient memory for HASH records";
        return false;
    };
    std::unordered_map<Guid128, IndexedRow, Guid128Hash> index;
    size_t at = 0;
    while (at < bytes.size()) {
        if (bytes.size() - at < kHeaderBytes) {
            if (outError) *outError = "Truncated HASH header";
            return false;
        }
        const u16 enc = readU16LE(bytes.data() + at);
        const u16 base = enc & 0xFFu;
        const Guid128 id = Guid128::fromWireBytes(bytes.data() + at + 2);
        const u64 len64 = readU64LE(bytes.data() + at + 18);
        if (len64 > bytes.size() - at - kHeaderBytes) {
            if (outError) *outError = "Invalid HASH record size";
            return false;
        }
        if (index.contains(id)) {
            if (outError) *outError = "Duplicate HASH record ID";
            return false;
        }
        const bool chunkableBase = (base == 0 || base == 3 || base == 4 || base == 5 || base == 6);
        const bool unsupported =
            !isValidBaseType(base) ||
            (enc & ~(255u | kFlagZip | kFlagPredict | kFlagChunked)) != 0 ||
            ((enc & kFlagChunked) ? ((enc & (kFlagZip | kFlagPredict)) != 0 || !chunkableBase)
                                  : ((enc & kFlagPredict) && (!(enc & kFlagZip) || (base != 3 && base != 5))));
        if (!charge(1, sizeof(decltype(index)::value_type) + 3 * sizeof(void*))) return false;
        index.emplace(id, IndexedRow{
            static_cast<RecordType>(base), enc, at + kHeaderBytes, static_cast<size_t>(len64), unsupported
        });
        at += kHeaderBytes + static_cast<size_t>(len64);
    }
    outDoc.totalRecordCount = index.size();

    // No intermediate full-size copy of geometry, images, masks, or text.
    // Direct byte writes match the little-endian field representation.
    auto readTyped = [&](Guid128 id, RecordType expectedType, auto& out, u64 maxDecoded = UINT64_MAX) {
        auto it = index.find(id);
        if (it == index.end() || it->second.type != expectedType || it->second.unsupported) return false;
        auto& row = it->second;
        row.consumed = true;
        using T = typename std::remove_reference_t<decltype(out)>::value_type;
        static_assert(std::is_trivially_copyable_v<T>);
        const u64 limit = std::min({maxDecoded, budget.remaining, u64(out.max_size()) * sizeof(T)});
        return decodePayload(bytes.subspan(row.offset, row.length), row.type, row.encoding, limit, budget,
            [&](size_t n) -> std::span<u8> {
                if (n % sizeof(T)) return {};
                out.resize(n / sizeof(T));
                return {reinterpret_cast<u8*>(out.data()), n};
            }, outError);
    };
    auto readIds = [&](Guid128 id, std::vector<Guid128>& ids, u64 limit = UINT64_MAX) {
        static_assert(sizeof(Guid128) == 16 && std::endian::native == std::endian::little);
        return readTyped(id, RecordType::Ids, ids, limit);
    };
    auto readF64Vec = [&](Guid128 id, std::vector<f64>& values, u64 limit = UINT64_MAX) {
        return readTyped(id, RecordType::Float64, values, limit);
    };
    auto readValue = [&](Guid128 id, FrameValue& value) {
        auto& row = index.at(id);
        if (row.type != RecordType::Value || row.unsupported) return false;
        row.consumed = true;
        if (!(row.encoding & kFlagZip))
            return decodeFrameValue(bytes.subspan(row.offset, row.length), value, budget, outError);
        std::vector<u8> raw;
        if (!readTyped(id, RecordType::Value, raw) || !decodeFrameValue(raw, value, budget, outError)) return false;
        budget.remaining += raw.size(); // Only decoded nodes survive the call.
        return true;
    };

    // 1. Validate schema version == 1
    {
        std::vector<u8> verRaw;
        if (!readTyped(K::version, RecordType::Uint32, verRaw, 4u) || verRaw.size() != 4) {
            if (outError) *outError = "Missing or invalid HASH schema version";
            return false;
        }
        outDoc.schemaVersion = readU32LE(verRaw.data());
        if (outDoc.schemaVersion != 1) {
            if (outError) *outError = "Unsupported HASH schema version";
            return false;
        }
    }

    const u64 maxAllBytes = u64(index.size()) * 3 * 16;

    // 2. Global optional records
    HashAuthorAdmission authorInput;
    if (index.contains(K::camera)) {
        if (!readF64Vec(K::camera, outDoc.camera)) {
            if (outError) *outError = "Invalid HASH camera record";
            return false;
        }
        for (f64 v : outDoc.camera) {
            if (!std::isfinite(v)) {
                if (outError) *outError = "Non-finite value in HASH camera record";
                return false;
            }
        }
    }
    if (index.contains(K::units)) {
        std::vector<u8> uRaw;
        if (!readTyped(K::units, RecordType::Bytes, uRaw)) {
            if (outError) *outError = "Invalid HASH units record";
            return false;
        }
        if (uRaw.size() >= 2 && validUnit(uRaw[0]) && validUnit(uRaw[1])) {
            outDoc.units = {uRaw[0], uRaw[1]};
            outDoc.hasUnits = true;
        }
    }
    if (index.contains(K::parameters)) {
        FrameValue gv{};
        if (!readValue(K::parameters, gv)) {
            if (outError) *outError = "Invalid HASH global parameters record";
            return false;
        }
        if (!validSceneDocumentation(gv)) {
            if (outError) *outError = "Invalid HASH scene documentation";
            return false;
        }
        outDoc.globalParameters = std::move(gv);
        if (!authorInput.accept(outDoc.globalParameters, outError)) return false;
    }

    // 3. Materials library & texture assets (K::materials, K::assets)
    std::vector<Guid128> matIds;
    if (index.contains(K::materials)) {
        if (!readIds(K::materials, matIds)) {
            if (outError) *outError = "Invalid HASH materials list";
            return false;
        }
        if (!charge(matIds.size(), sizeof(HashMaterial))) return false;
        outDoc.materials.reserve(matIds.size());
        for (Guid128 uid : matIds) {
            HashMaterial m{};
            m.uid = uid;
            const Guid128 matNameId = address(uid, K::name);
            if (index.contains(matNameId) && !readTyped(matNameId, RecordType::Text, m.name)) {
                if (outError) *outError = "Invalid HASH material name record";
                return false;
            }
            const Guid128 matParamsId = address(uid, K::parameters);
            if (index.contains(matParamsId)) {
                if (!readF64Vec(matParamsId, m.params)) {
                    if (outError) *outError = "Invalid HASH material parameters record";
                    return false;
                }
                for (f64 v : m.params) {
                    if (!std::isfinite(v)) {
                        if (outError) *outError = "Non-finite value in HASH material parameters";
                        return false;
                    }
                }
            }
            const Guid128 matMapsId = address(uid, K::maps);
            if (index.contains(matMapsId) && !readIds(matMapsId, m.maps)) {
                if (outError) *outError = "Invalid HASH material maps record";
                return false;
            }
            outDoc.materials.push_back(std::move(m));
        }
    }

    std::vector<Guid128> assetIds;
    if (index.contains(K::assets)) {
        if (!readIds(K::assets, assetIds)) {
            if (outError) *outError = "Invalid HASH assets list";
            return false;
        }
        if (!charge(assetIds.size(), sizeof(HashAsset))) return false;
        outDoc.assets.reserve(assetIds.size());
        for (Guid128 aid : assetIds) {
            HashAsset a{};
            a.uid = aid;
            const Guid128 assetPathId = address(aid, K::path);
            if (index.contains(assetPathId) && !readTyped(assetPathId, RecordType::Text, a.path)) {
                if (outError) *outError = "Invalid HASH asset path record";
                return false;
            }
            const Guid128 assetImgId = address(aid, K::image);
            if (index.contains(assetImgId) && !readTyped(assetImgId, RecordType::Bytes, a.imageBytes)) {
                if (outError) *outError = "Invalid HASH asset image record";
                return false;
            }
            outDoc.assets.push_back(std::move(a));
        }
    }

    // 4. Objects list (K::all) — match PWA FrameHash.ownerIds bound (rows.size * 3 * 16, C-110 / C55-04).
    std::vector<Guid128> objIds;
    if (!readIds(K::all, objIds, maxAllBytes)) {
        if (outError && outError->empty()) *outError = "Missing HASH object list (K.all)";
        return false;
    }
    std::unordered_map<Guid128, size_t, Guid128Hash> objIdxById;
    if (!charge(objIds.size(), sizeof(HashObject) + sizeof(decltype(objIdxById)::value_type) +
                3 * sizeof(void*) + sizeof(size_t) + sizeof(u8))) return false;
    objIdxById.reserve(objIds.size());
    for (size_t i = 0; i < objIds.size(); ++i) {
        if (!objIdxById.emplace(objIds[i], i).second) {
            if (outError) *outError = "Duplicate object GUID in K.all";
            return false;
        }
    }
    outDoc.objects.reserve(objIds.size());

    for (Guid128 oid : objIds) {
        HashObject obj{};
        obj.id = oid;

        std::vector<u8> tmp;
        const Guid128 typeRecId = address(oid, K::type);
        if (index.contains(typeRecId)) {
            if (!readTyped(typeRecId, RecordType::Bytes, tmp, 1u) || tmp.size() != 1u) {
                if (outError) *outError = "Invalid HASH object type record";
                return false;
            }
            obj.type = tmp[0];
        }
        const Guid128 nameRecId = address(oid, K::name);
        if (index.contains(nameRecId)) {
            if (!readTyped(nameRecId, RecordType::Text, obj.name)) {
                if (outError) *outError = "Invalid HASH object name record";
                return false;
            }
        } else {
            obj.name = (obj.type == 0) ? "Scene" : "Mesh";
        }
        std::vector<Guid128> parents;
        const Guid128 parentRecId = address(oid, K::parent);
        if (index.contains(parentRecId)) {
            if (!readIds(parentRecId, parents, 16u) || parents.size() != 1) {
                if (outError) *outError = "Invalid HASH parent record";
                return false;
            }
            obj.parent = parents[0];
        }
        const Guid128 flagsRecId = address(oid, K::flags);
        if (index.contains(flagsRecId)) {
            if (!readTyped(flagsRecId, RecordType::Bytes, tmp, 1u) || tmp.size() != 1u) {
                if (outError) *outError = "Invalid HASH flags record";
                return false;
            }
            obj.flags = tmp[0];
        }

        std::vector<f64> f64buf;
        const Guid128 matrixRecId = address(oid, K::matrix);
        if (index.contains(matrixRecId)) {
            if (!readF64Vec(matrixRecId, f64buf, 96u) || f64buf.size() != 12) {
                if (outError) *outError = "Invalid HASH affine matrix record";
                return false;
            }
            for (f64 v : f64buf) {
                if (!std::isfinite(v)) {
                    if (outError) *outError = "Non-finite value in HASH affine matrix";
                    return false;
                }
            }
            obj.matrix = unpackFrameMatrix12(f64buf);
            obj.hasMatrix = true;
        }
        const Guid128 pivotRecId = address(oid, K::pivot);
        if (index.contains(pivotRecId)) {
            if (!readF64Vec(pivotRecId, f64buf, 96u) || f64buf.size() != 12) {
                if (outError) *outError = "Invalid HASH pivot matrix record";
                return false;
            }
            for (f64 v : f64buf) {
                if (!std::isfinite(v)) {
                    if (outError) *outError = "Non-finite value in HASH pivot matrix";
                    return false;
                }
            }
            obj.pivot = unpackFrameMatrix12(f64buf);
            obj.hasPivot = true;
        }
        const Guid128 projRecId = address(oid, K::projection);
        if (index.contains(projRecId)) {
            if (!readF64Vec(projRecId, obj.projection)) {
                if (outError) *outError = "Invalid HASH projection record";
                return false;
            }
            for (f64 v : obj.projection) {
                if (!std::isfinite(v)) {
                    if (outError) *outError = "Non-finite value in HASH projection";
                    return false;
                }
            }
        }
        const Guid128 lightRecId = address(oid, K::light);
        if (index.contains(lightRecId)) {
            if (!readF64Vec(lightRecId, obj.light, 6 * sizeof(f64)) || (obj.light.size() != 3u && obj.light.size() != 6u)) {
                if (outError) *outError = "Invalid HASH light record";
                return false;
            }
            for (f64 v : obj.light) {
                if (!std::isfinite(v)) {
                    if (outError) *outError = "Non-finite value in HASH light";
                    return false;
                }
            }
            if (obj.light.size() == 3u &&
                (obj.light[0] < 0.0 || obj.light[1] < 1000.0 || obj.light[1] > 40000.0 ||
                 obj.light[2] < 0.0 || obj.light[2] > 180.0)) {
                if (outError) *outError = "Out-of-range value in HASH light";
                return false;
            }
        }

        // Geometry positions + indices (strict alignment, finiteness and index-bounds validation)
        const Guid128 posRecId = address(oid, K::positions);
        if (index.contains(posRecId)) {
            if (!readTyped(posRecId, RecordType::Float32, obj.positions) || obj.positions.size() % 3) {
                if (outError) *outError = "Invalid or misaligned HASH positions payload";
                return false;
            }
        }
        const Guid128 idxRecId = address(oid, K::indices);
        if (index.contains(idxRecId)) {
            if (!readTyped(idxRecId, RecordType::Uint32, obj.indices) || obj.indices.size() % 3) {
                if (outError) *outError = "Invalid or misaligned HASH indices payload";
                return false;
            }
            const size_t vertexCount = obj.positions.size() / 3;
            for (u32 vi : obj.indices) if (vi >= vertexCount) {
                if (outError) *outError = "Out-of-range triangle vertex index in HASH";
                return false;
            }
        }

        // Spline blob (K::spline)
        const Guid128 splineRecId = address(oid, K::spline);
        if (index.contains(splineRecId)) {
            SplineAuthoringBlob sb{};
            if (!readTyped(splineRecId, RecordType::Bytes, tmp) || tmp.empty() ||
                !decodeSplineBlob(tmp, sb, outError)) {
                if (outError && outError->empty()) *outError = "Invalid HASH spline record";
                return false;
            }
            obj.spline = std::move(sb);
        }

        // Object parameters (RecordType::Value = 8)
        const Guid128 objParamsId = address(oid, K::parameters);
        if (index.contains(objParamsId)) {
            FrameValue pv{};
            if (!readValue(objParamsId, pv)) {
                if (outError) *outError = "Invalid HASH object parameters record";
                return false;
            }
            // Consume binary K::faces bitmasks for any authored curvature tags (index.html:40697!)
            if (const FrameValue* tagsV = pv.findKey("tags"); tagsV && tagsV->kind == FrameValue::Kind::Array) {
                for (const auto& tv : tagsV->arrayVal) {
                    if (tv.kind != FrameValue::Kind::Object) continue;
                    const FrameValue* kv = tv.findKey("kind");
                    const FrameValue* uv = tv.findKey("uid");
                    if (kv && kv->kind == FrameValue::Kind::String && kv->strVal == "curvature" &&
                        uv && uv->kind == FrameValue::Kind::String) {
                        if (auto tg = Guid128::fromHex(uv->strVal)) {
                            const Guid128 faceRecId = address(*tg, K::faces);
                            if (index.contains(faceRecId)) {
                                std::vector<u8> maskB;
                                if (!readTyped(faceRecId, RecordType::Bytes, maskB)) {
                                    if (outError) *outError = "Invalid HASH curvature tag faces record";
                                    return false;
                                }
                                if (!maskB.empty()) obj.curvatureTagMasks[*tg] = std::move(maskB);
                            }
                        }
                    }
                }
            }
            obj.parameters = std::move(pv);
            if (!authorInput.accept(obj.parameters, outError)) return false;
        }

        // Object tags (material references with optional K::faces masks, & imported UVs)
        std::vector<Guid128> tagIds;
        const Guid128 tagsRecId = address(oid, K::tags);
        if (index.contains(tagsRecId)) {
            if (!readIds(tagsRecId, tagIds)) {
                if (outError) *outError = "Invalid HASH object tags list";
                return false;
            }
            for (Guid128 tid : tagIds) {
                const Guid128 matRefId = address(tid, K::material);
                const Guid128 facesId  = address(tid, K::faces);
                const Guid128 uvId     = address(tid, K::uv);
                if (index.contains(matRefId)) {
                    std::vector<Guid128> matRefs;
                    if (!readIds(matRefId, matRefs, 16u) || matRefs.size() != 1) {
                        if (outError) *outError = "Invalid HASH material tag reference";
                        return false;
                    }
                    if (!charge(1, sizeof(HashMaterialTag))) return false;
                    HashMaterialTag tag{};
                    tag.tagUid      = tid;
                    tag.materialUid = matRefs[0];
                    if (index.contains(facesId) && !readTyped(facesId, RecordType::Bytes, tag.faceMaskBits)) {
                        if (outError) *outError = "Invalid HASH material tag faces record";
                        return false;
                    }
                    obj.materialTags.push_back(std::move(tag));
                } else if (obj.uv.empty() && index.contains(uvId)) {
                    if (!readTyped(uvId, RecordType::Float32, obj.uv)) {
                        if (outError) *outError = "Invalid HASH UV record";
                        return false;
                    }
                    if (!obj.uv.empty()) obj.uvTagUid = tid;
                }
            }
        }

        outDoc.objects.push_back(std::move(obj));
    }

    // Run unified portable HASH document validation (hierarchy cycles, affine invertibility,
    // flags/light/owner constraints, and XOR plugin-record address overlap across all native spaces).
    {
        plan::GlobalMeta gm{};
        gm.hasSchemaVersion  = true;
        gm.schemaVersion     = outDoc.schemaVersion;
        gm.maxLightIntensity = std::numeric_limits<f64>::infinity();

        std::vector<plan::ObjectMetaRow> metaRows;
        std::vector<plan::PluginRecordDecl> pluginDecls;
        std::vector<Guid128> allTagIds;
        metaRows.reserve(outDoc.objects.size());

        for (const auto& obj : outDoc.objects) {
            plan::ObjectMetaRow row{};
            row.id      = obj.id;
            row.parent  = obj.parent;
            row.rawType = obj.type;
            row.flags   = obj.flags;
            row.bits    = plan::kObjHasType | plan::kObjHasFlags;
            if (index.contains(address(obj.id, K::parent))) row.bits |= plan::kObjHasParent;
            if (obj.hasMatrix) { row.bits |= plan::kObjHasMatrix; row.matrixMm = obj.matrix; }
            if (obj.hasPivot)  { row.bits |= plan::kObjHasPivot;  row.pivotMm  = obj.pivot; }
            if (obj.projection.size() == 12u) {
                row.bits |= plan::kObjHasProjection;
                row.projectionMm = unpackFrameMatrix12(obj.projection);
            } else if (!obj.projection.empty()) {
                row.badLengths |= plan::kObjProjLenBad;
            }
            if (obj.light.size() == 3u) {
                row.bits |= plan::kObjHasLight;
                row.lightCount = 3u;
                row.light[0] = obj.light[0];
                row.light[1] = obj.light[1];
                row.light[2] = obj.light[2];
            }
            const bool hasPosRec = index.contains(address(obj.id, K::positions));
            const bool hasIdxRec = index.contains(address(obj.id, K::indices));
            if (hasPosRec) row.bits |= plan::kObjHasPositions;
            if (hasIdxRec) row.bits |= plan::kObjHasIndices;
            if (obj.spline.has_value()) row.bits |= plan::kObjHasSpline;
            // Preserve Desktop compatibility for legacy empty mesh nodes saved without K::positions/K::indices
            if (obj.type == 1u && !hasPosRec && !hasIdxRec && !obj.spline.has_value() && obj.projection.empty()) {
                row.bits |= plan::kObjDroppedSpline;
            }
            if (obj.name.find('\0') != std::string::npos) row.bits |= plan::kObjHasNameNul;
            const auto isTruthyField = [](const FrameValue* v) -> bool {
                if (!v) return false;
                if (v->kind == FrameValue::Kind::Null || v->kind == FrameValue::Kind::Undefined) return false;
                if (v->kind == FrameValue::Kind::Bool) return v->boolVal;
                return true;
            };
            if (obj.parameters.has_value() && obj.parameters->kind == FrameValue::Kind::Object) {
                if (isTruthyField(obj.parameters->findKey("library"))) row.bits |= plan::kObjHasLibrary;
                if (isTruthyField(obj.parameters->findKey("plugin")))  row.bits |= plan::kObjHasPlugin;
                if (isTruthyField(obj.parameters->findKey("emptyMesh"))) row.bits |= plan::kObjHasEmptyMesh;
                if (const auto* ca = obj.parameters->findKey("creaseAngle");
                    ca && ca->kind != FrameValue::Kind::Undefined) {
                    row.bits |= plan::kObjHasCreaseAngle;
                }
                if (const auto* prs = obj.parameters->findKey("pluginRecords")) {
                    if (prs->kind != FrameValue::Kind::Array) {
                        row.pluginRecStart = static_cast<u32>(pluginDecls.size());
                        pluginDecls.push_back(plan::PluginRecordDecl{{}, 255u, false});
                        row.pluginRecCount = 1u;
                    } else if (!prs->arrayVal.empty()) {
                        row.pluginRecStart = static_cast<u32>(pluginDecls.size());
                        for (const auto& pr : prs->arrayVal) {
                            plan::PluginRecordDecl d{};
                            if (pr.kind == FrameValue::Kind::Object) {
                                if (const auto* kv = pr.findKey("key"); kv && kv->kind == FrameValue::Kind::String) {
                                    if (auto g = Guid128::fromHex(kv->strVal)) d.key = *g;
                                }
                                if (const auto* tv = pr.findKey("type"); tv && tv->kind == FrameValue::Kind::Int) {
                                    d.type = (tv->intVal >= 0 && tv->intVal <= 255) ? static_cast<u8>(tv->intVal) : 255u;
                                } else if (tv && tv->kind == FrameValue::Kind::Double) {
                                    d.type = (std::isfinite(tv->dblVal) && std::floor(tv->dblVal) == tv->dblVal &&
                                              tv->dblVal >= 0.0 && tv->dblVal <= 255.0) ? static_cast<u8>(tv->dblVal) : 255u;
                                } else {
                                    d.type = 255u;
                                }
                            } else {
                                d.type = 255u;
                            }
                            pluginDecls.push_back(d);
                        }
                        row.pluginRecCount = static_cast<u32>(pluginDecls.size()) - row.pluginRecStart;
                    }
                }
            }
            const Guid128 tagsRecId = address(obj.id, K::tags);
            if (index.contains(tagsRecId)) {
                std::vector<Guid128> rawTagIds;
                if (readIds(tagsRecId, rawTagIds)) {
                    allTagIds.insert(allTagIds.end(), rawTagIds.begin(), rawTagIds.end());
                }
            }
            for (const auto& mt : obj.materialTags) allTagIds.push_back(mt.tagUid);
            if (obj.uvTagUid.isValid()) allTagIds.push_back(obj.uvTagUid);
            metaRows.push_back(row);
        }

        plan::ValidationResult vres{};
        std::string verr;
        if (plan::validateHashDocumentPlan(gm, metaRows, pluginDecls, matIds, assetIds, allTagIds, vres, &verr) != plan::Status::Ok) {
            if (outError) *outError = verr.empty() ? "Invalid HASH document" : verr;
            return false;
        }
    }

    // Preserve any unknown / future extension HASH records verbatim for lossless Save round-trip!
    for (const auto& [rid, row] : index) {
        if (row.consumed) continue;
        if (!charge(1, sizeof(UnknownHashRecord)) || !charge(row.length, 1)) return false;
        if (row.type == RecordType::Float32 && !row.unsupported &&
            !decodePayload(bytes.subspan(row.offset, row.length), row.type, row.encoding, budget.remaining,
                           budget, {}, outError)) return false;
        UnknownHashRecord ur{};
        ur.id       = rid;
        ur.type     = static_cast<u16>(row.type);
        ur.encoding = row.encoding;
        ur.rawPayload.assign(bytes.data() + row.offset, bytes.data() + row.offset + row.length);
        outDoc.unknownRecords.push_back(std::move(ur));
    }

    return true;
}

bool decodeHashBytes(std::span<const u8> bytes, HashDocument& outDoc, std::string* outError) {
    if (outError) outError->clear();
#if defined(__cpp_exceptions)
    try {
#endif
        if (readHashDocument(bytes, outDoc, outError)) return true;
#if defined(__cpp_exceptions)
    } catch (const std::bad_alloc&) {
        if (outError) *outError = "Insufficient memory to decode HASH";
    } catch (const std::length_error&) {
        if (outError) *outError = "HASH record exceeds addressable storage";
    }
#endif
    outDoc = {};
    if (outError && outError->empty()) *outError = "Invalid or oversized HASH record";
    return false;
}

bool loadHashFile(const std::filesystem::path& path, HashDocument& outDoc, std::string* outError) {
#ifdef __EMSCRIPTEN__
    (void)path; (void)outDoc;
    if (outError) *outError = "Filesystem HASH I/O unavailable in WASM";
    return false;
#else
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f.is_open()) {
        if (outError) *outError = "Cannot open HASH file: " + pathToUtf8(path);
        return false;
    }
    const auto sz = f.tellg();
    if (sz <= 0) {
        if (outError) *outError = "Empty HASH file: " + pathToUtf8(path);
        return false;
    }
    const u64 n = static_cast<u64>(sz);
    std::unique_ptr<u8[]> bytes;
    if (n <= static_cast<u64>(std::numeric_limits<std::ptrdiff_t>::max()) && n <= ExpansionBudget::available(SIZE_MAX))
        bytes.reset(new (std::nothrow) u8[static_cast<size_t>(n)]);
    if (!bytes) {
        if (outError) *outError = "Insufficient memory to read HASH file";
        return false;
    }
    f.seekg(0);
    f.read(reinterpret_cast<char*>(bytes.get()), sz);
    if (!f) {
        if (outError) *outError = "Failed to read HASH file: " + pathToUtf8(path);
        return false;
    }
    return decodeHashBytes({bytes.get(), static_cast<size_t>(n)}, outDoc, outError);
#endif
}

constexpr size_t kHashCompressionMin = 128;

u16 encodeHashBlock(RecordType type, std::span<const u8> raw, std::vector<u8>& encoded, bool chunk) {
    encoded.clear();
    if (!chunk && (raw.size() < kHashCompressionMin || (type == RecordType::Bytes && isPrecompressedImage(raw)))) return 0;
    u16 flags = 0;
    if (io::gzipCompress(raw, encoded) && encoded.size() < raw.size()) flags = kFlagZip;
    if (type == RecordType::Float32 || type == RecordType::Uint32) {
        std::vector<u8> predicted, zipped;
        if (preparePredict(raw, type, predicted) && io::gzipCompress(predicted, zipped) &&
            zipped.size() < (flags ? encoded.size() : raw.size())) {
            encoded = std::move(zipped);
            flags = kFlagZip | kFlagPredict;
        }
    }
    return flags;
}

u8 ownerFields(u8 type, std::string_view name, bool hasParent, u8 flags,
               const std::array<f64, 12>* local, bool hasPivot) {
    // Empty authored text is different from an omitted default. The
    // browser passes up to eight code units, preserving ASCII exactly.
    constexpr std::string_view group = "Scene", mesh = "Mesh";
    static_assert(group.size() < 8 && mesh.size() < 8);
    u8 fields = 0;
    if (type != 1) fields |= WriteType;
    if (name != (type == 0 ? group : mesh)) fields |= WriteName;
    if (hasParent) fields |= WriteParent;
    if (flags != 3) fields |= WriteFlags;
    // An arbitrarily small local offset is authored. The presence of
    // a pivot carries information even when its value is the identity.
    if (local && *local != identityFrame) fields |= WriteMatrix;
    if (hasPivot) fields |= WritePivot;
    return fields;
}

bool appendHashRecord(std::vector<u8>& out, Guid128 id, RecordType type, std::span<const u8> raw, bool compress) {
    const u32 width = typeWidth(type);
    if (!width || raw.size() % width) return false;
    // Stream each large typed binary array record into the destination.
    // Text (7) and Value (8) MUST NOT use kFlagChunked because PWA FrameHash.index
    // only allows chunked encoding on [Bytes, Uint32, Ids, Float32, Float64] (C-110 / C54-07).
    const bool chunkableType = (type == RecordType::Bytes || type == RecordType::Uint32 ||
                                type == RecordType::Ids || type == RecordType::Float32 ||
                                type == RecordType::Float64);
    if (compress && chunkableType && raw.size() > kChunkBytes &&
        !(type == RecordType::Bytes && isPrecompressedImage(raw))) {
        const u32 blockRaw = std::max(width, (kChunkBytes / width) * width);
        const auto blocks = 1 + (raw.size() - 1) / blockRaw;
        if (blocks > std::numeric_limits<u32>::max()) return false;
        const u32 blockCount = static_cast<u32>(blocks);
        writeHeader(out, static_cast<u16>(type) | kFlagChunked, id, 0);
        const auto begin = out.size();
        writeU64LE(out, static_cast<u64>(raw.size()));
        writeU32LE(out, blockRaw);
        writeU32LE(out, blockCount);
        auto entry = out.size();
        out.resize(entry + 8 * blocks);
        std::vector<u8> encoded;
        while (!raw.empty()) {
            const auto slice = raw.first(std::min<size_t>(blockRaw, raw.size()));
            const u32 flags = encodeHashBlock(type, slice, encoded, true);
            const auto payload = flags ? std::span<const u8>(encoded) : slice;
            const u32 length = static_cast<u32>(payload.size());
            std::memcpy(out.data() + entry, &length, sizeof(length));
            std::memcpy(out.data() + entry + 4, &flags, sizeof(flags));
            out.insert(out.end(), payload.begin(), payload.end());
            entry += 8;
            raw = raw.subspan(slice.size());
        }
        const u64 length = out.size() - begin;
        std::memcpy(out.data() + begin - sizeof(length), &length, sizeof(length));
        return true;
    }
    std::vector<u8> encoded;
    const u16 flags = compress ? encodeHashBlock(type, raw, encoded) : 0;
    const std::span<const u8> payload = flags ? std::span<const u8>(encoded) : raw;
    writeHeader(out, static_cast<u16>(type) | flags, id, payload.size());
    if (!payload.empty()) out.insert(out.end(), payload.begin(), payload.end());
    return true;
}

bool encodeHashRecords(std::span<const RawHashRecord> records, std::vector<u8>& outBytes, bool compress) {
    outBytes.clear();
    for (const auto& rec : records) {
        if (!appendHashRecord(outBytes, rec.id, rec.type, rec.payload, compress)) return false;
    }
    return true;
}

bool saveHashFile(const std::filesystem::path& path,
                  std::span<const RawHashRecord> records,
                  bool compress,
                  std::string* outError) {
#ifdef __EMSCRIPTEN__
    (void)path; (void)records; (void)compress;
    if (outError) *outError = "Filesystem HASH I/O unavailable in WASM";
    return false;
#else
    std::vector<u8> bytes;
    if (!encodeHashRecords(records, bytes, compress)) {
        if (outError) *outError = "Failed to encode HASH records";
        return false;
    }
    std::ofstream f(path, std::ios::binary);
    if (!f.is_open()) {
        if (outError) *outError = "Cannot open output HASH file: " + pathToUtf8(path);
        return false;
    }
    f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(f);
#endif
}

// ============================================================================
// High-level SceneStore <-> HASH Bridges
// ============================================================================

u32 frameHslToRgba8(f64 hDeg, f64 sPct, f64 lPct, f64 opacityPct) {
    const f64 h = std::fmod(std::fmod(hDeg, 360.0) + 360.0, 360.0) / 360.0;
    const f64 s = std::clamp(sPct * 0.01, 0.0, 1.0);
    const f64 l = std::clamp(lPct * 0.01, 0.0, 1.0);
    auto hue2rgb = [](f64 p, f64 q, f64 t) -> f64 {
        if (t < 0.0) t += 1.0;
        if (t > 1.0) t -= 1.0;
        if (t < 1.0 / 6.0) return p + (q - p) * 6.0 * t;
        if (t < 0.5) return q;
        if (t < 2.0 / 3.0) return p + (q - p) * (2.0 / 3.0 - t) * 6.0;
        return p;
    };
    f64 r = l, g = l, b = l;
    if (s > 1e-6) {
        const f64 q = l < 0.5 ? l * (1.0 + s) : l + s - l * s;
        const f64 p = 2.0 * l - q;
        r = hue2rgb(p, q, h + 1.0 / 3.0);
        g = hue2rgb(p, q, h);
        b = hue2rgb(p, q, h - 1.0 / 3.0);
    }
    const f64 a = 1.0 - std::clamp(opacityPct * 0.01, 0.0, 1.0);
    return packRgba8Float(static_cast<f32>(r), static_cast<f32>(g), static_cast<f32>(b), static_cast<f32>(a));
}

namespace {

void importAuthorDataEnvelope(const FrameValue& value, Guid128 owner, SceneStore& scene) {
    auto env = editor::author::authorEnvelopeFromValue(value);
    if (!env.records.empty() || !env.retired.empty() || env.revision)
        scene.authorData().restoreEnvelope(owner, std::move(env));

    // Only native declarative programs store source text in this field.
    // The Web format stores a reference index and remains inert here.
    const auto* records = value.findKey("records");
    if (!records) return;
    for (const auto& record : records->arrayVal) {
        const auto* payload = record.findKey("payload");
        const auto* format = payload->findKey("format");
        if (!format || format->strVal != "frame.scene-control") continue;
        const auto* d = payload->findKey("data");
        const auto* source = d ? d->findKey("source") : nullptr;
        if (!source || source->kind != FrameValue::Kind::String) continue;
        SceneControlProgram prog{};
        prog.id = record.findKey("id")->strVal;
        prog.title = record.findKey("name")->strVal;
        if (prog.title.empty()) prog.title = prog.id;
        if (const FrameValue* tv = d->findKey("title"); tv && tv->kind == FrameValue::Kind::String) prog.title = tv->strVal;
        prog.source = source->strVal;
        if (const FrameValue* ev = d->findKey("enabled"); ev && ev->kind == FrameValue::Kind::Bool) prog.enabled = ev->boolVal;
        if (const FrameValue* wArr = d->findKey("widgets"); wArr && wArr->kind == FrameValue::Kind::Array) {
            for (const auto& wv : wArr->arrayVal) {
                if (wv.kind != FrameValue::Kind::Object) continue;
                SceneControlWidget w{};
                if (const FrameValue* v = wv.findKey("id"); v && v->kind == FrameValue::Kind::String) w.id = v->strVal;
                if (const FrameValue* v = wv.findKey("label"); v && v->kind == FrameValue::Kind::String) w.label = v->strVal;
                if (const FrameValue* v = wv.findKey("kind"); v && v->kind == FrameValue::Kind::String) w.kind = v->strVal;
                if (const FrameValue* v = wv.findKey("min")) {
                    const f64 n = v->asNumber(0.0);
                    w.minVal = std::isfinite(n) ? n : 0.0;
                }
                if (const FrameValue* v = wv.findKey("max")) {
                    const f64 n = v->asNumber(100.0);
                    w.maxVal = std::isfinite(n) ? n : 100.0;
                }
                if (const FrameValue* v = wv.findKey("step")) {
                    const f64 n = v->asNumber(1.0);
                    w.step = (std::isfinite(n) && n > 0.0) ? n : 1.0;
                }
                if (const FrameValue* v = wv.findKey("value")) {
                    const f64 n = v->asNumber(0.0);
                    w.value = std::isfinite(n) ? n : 0.0;
                }
                if (const FrameValue* v = wv.findKey("boolVal"); v && v->kind == FrameValue::Kind::Bool) w.boolVal = v->boolVal;
                if (const FrameValue* v = wv.findKey("target"); v && v->kind == FrameValue::Kind::String) w.targetEntity = v->strVal;
                if (const FrameValue* v = wv.findKey("property"); v && v->kind == FrameValue::Kind::String) w.propertyPath = v->strVal;
                if (const FrameValue* v = wv.findKey("command"); v && v->kind == FrameValue::Kind::String) w.command = v->strVal;
                prog.widgets.push_back(std::move(w));
            }
        }
        scene.programs().set(std::move(prog));
    }
}

// Owner-specific tag and material identities live beside opaque authoring.
// Polygon row identity travels with the mesh, including through Undo.
constexpr std::string_view kImportLayout = "__frameHashImportLayout";
constexpr std::string_view kOpaqueAuthoring = "__frameHashOpaqueAuthoring";

FrameValue* unwrapOpaqueAuthoring(FrameValue& value) {
    for (auto& [key, child] : value.objectVal) {
        if (key == kOpaqueAuthoring && child.kind == FrameValue::Kind::Object && value.findKey(kImportLayout)) return &child;
    }
    return &value;
}

// Owner-scoped, inert AuthorData extension for authored native controls that
// the shared SPL1 schema does not declare. Web preserves AuthorData on load/save;
// it need not interpret these controls. No geometry, evaluated state or GUID
// references live in this record, so owner copy/remapping cannot stale a link.
constexpr std::string_view kNativeParametersFormat = "frame.native-parameters";

bool validNativeParameters(const FrameValue& data) {
    if (data.kind != FrameValue::Kind::Object) return false;
    const auto* kind = data.findKey("kind");
    if (!kind || kind->kind != FrameValue::Kind::String) return false;
    auto number = [](const FrameValue& v) {
        return (v.kind == FrameValue::Kind::Int || v.kind == FrameValue::Kind::Double) && std::isfinite(v.asNumber());
    };
    std::unordered_set<std::string_view> keys;
    for (const auto& [key, value] : data.objectVal) {
        if (!keys.insert(key).second) return false;
        if (key == "kind") continue;
        if (kind->strVal == "camera") {
            if (key == "projection") {
                if (value.kind != FrameValue::Kind::String || (value.strVal != "perspective" && value.strVal != "orthographic")) return false;
            } else if (key == "fov" || key == "near" || key == "far") {
                if (!number(value) || value.asNumber() <= 0.0 || (key == "fov" && value.asNumber() >= 180.0)) return false;
            } else return false;
        } else if (kind->strVal == "light") {
            if (key == "point" || key == "showHelper") { if (value.kind != FrameValue::Kind::Bool) return false; }
            else if (key == "rgb") {
                if (value.kind != FrameValue::Kind::Array || value.arrayVal.size() != 3u) return false;
                for (const auto& channel : value.arrayVal) if (!number(channel) || channel.asNumber() < 0.0 || channel.asNumber() > std::numeric_limits<f32>::max()) return false;
            } else return false;
        } else return false;
    }
    if (kind->strVal == "camera") {
        const auto* near = data.findKey("near");
        const auto* far = data.findKey("far");
        if ((far ? far->asNumber() : 10000.0) <= (near ? near->asNumber() : 0.05)) return false;
    }
    return kind->strVal == "camera" || kind->strVal == "light";
}

bool sameNativeParameters(const FrameValue& a, const FrameValue& b) {
    if (!validNativeParameters(a) || !validNativeParameters(b) || a.objectVal.size() != b.objectVal.size()) return false;
    for (const auto& [key, value] : a.objectVal) {
        const auto* other = b.findKey(key);
        if (!other) return false;
        if (value.kind == FrameValue::Kind::String) {
            if (other->kind != value.kind || other->strVal != value.strVal) return false;
        } else if (value.kind == FrameValue::Kind::Bool) {
            if (other->kind != value.kind || other->boolVal != value.boolVal) return false;
        } else if (value.kind == FrameValue::Kind::Array) {
            if (other->kind != value.kind || other->arrayVal.size() != value.arrayVal.size()) return false;
            for (size_t i = 0; i < value.arrayVal.size(); ++i) if (value.arrayVal[i].asNumber() != other->arrayVal[i].asNumber()) return false;
        } else if (value.asNumber() != other->asNumber()) return false;
    }
    return true;
}

std::string_view nativeParameterKind(EntityKind kind) {
    switch (kind) {
        case EntityKind::Camera: return "camera";
        case EntityKind::Lathe: return "lathe";
        case EntityKind::Sweep: return "sweep";
        case EntityKind::Light: return "light";
        default: return {};
    }
}

const FrameValue* nativeParameters(const HashObject& object, EntityKind entityKind) {
    if (!object.parameters) return nullptr;
    const auto* envelope = object.parameters->findKey("authorData");
    const auto* records = envelope ? envelope->findKey("records") : nullptr;
    if (!records || records->kind != FrameValue::Kind::Array) return nullptr;
    for (const auto& record : records->arrayVal) {
        const auto* kind = record.findKey("kind");
        const auto* payload = record.findKey("payload");
        const auto* format = payload ? payload->findKey("format") : nullptr;
        const auto* version = payload ? payload->findKey("version") : nullptr;
        const auto* data = payload ? payload->findKey("data") : nullptr;
        if (kind && kind->kind == FrameValue::Kind::String && kind->strVal == "opaque" &&
            format && format->kind == FrameValue::Kind::String && format->strVal == kNativeParametersFormat &&
            version && (version->kind == FrameValue::Kind::Int || version->kind == FrameValue::Kind::Double) && version->asNumber() == 1.0 &&
            data && validNativeParameters(*data) && data->findKey("kind")->strVal == nativeParameterKind(entityKind)) return data;
    }
    return nullptr;
}

bool importHashToSceneImpl(const HashDocument& doc,
                           SceneStore& scene,
                           std::vector<CanonicalMesh>& outMeshes,
                           JobSystem& jobs,
                           HashImportResult& outResult,
                           f64 mmToSceneScale,
                           bool merge,
                           bool recordUndo,
                           ViewportCamera* outCamera) {
    outResult = HashImportResult{};

    // HashDocument is mutable. Direct import and merge must also reject edits
    // made after decoding, before any scene, mesh or history changes.
    HashAuthorAdmission authorInput;
    if (!authorInput.accept(doc.globalParameters)) return false;
    const auto* tlVal = doc.globalParameters ? doc.globalParameters->findKey("timeline") : nullptr;
    const auto* rate = tlVal ? tlVal->findKey("fps") : nullptr;
    if (rate && !validFrameRate(rate->asNumber())) return false;
    // Preflight document invariants BEFORE clearing or mutating live scene/meshes (C-31, C-14.5).
    for (f64 v : doc.camera) if (!std::isfinite(v)) return false;
    for (const HashMaterial& mat : doc.materials) {
        for (f64 v : mat.params) if (!std::isfinite(v)) return false;
    }
    if (doc.globalParameters.has_value() && doc.globalParameters->kind == FrameValue::Kind::Object) {
        if (!validSceneDocumentation(*doc.globalParameters, merge ? std::string_view(scene.documentation().text()) : std::string_view{}))
            return false;
        if (const FrameValue* fArr = doc.globalParameters->findKey("fields"); fArr && fArr->kind == FrameValue::Kind::Array) {
            for (const auto& fv : fArr->arrayVal) {
                if (fv.kind != FrameValue::Kind::Object) continue;
                if (const FrameValue* v = fv.findKey("numVal"); v && !std::isfinite(v->asNumber(0.0))) return false;
            }
        }
        if (const FrameValue* pArr = doc.globalParameters->findKey("programs"); pArr && pArr->kind == FrameValue::Kind::Array) {
            for (const auto& pv : pArr->arrayVal) {
                if (pv.kind != FrameValue::Kind::Object) continue;
                if (const FrameValue* wArr = pv.findKey("widgets"); wArr && wArr->kind == FrameValue::Kind::Array) {
                    for (const auto& wv : wArr->arrayVal) {
                        if (wv.kind != FrameValue::Kind::Object) continue;
                        if (const FrameValue* v = wv.findKey("min"); v && !std::isfinite(v->asNumber(0.0))) return false;
                        if (const FrameValue* v = wv.findKey("max"); v && !std::isfinite(v->asNumber(100.0))) return false;
                        if (const FrameValue* v = wv.findKey("step"); v && !std::isfinite(v->asNumber(1.0))) return false;
                        if (const FrameValue* v = wv.findKey("value"); v && !std::isfinite(v->asNumber(0.0))) return false;
                    }
                }
            }
        }
        if (const FrameValue* ptArr = doc.globalParameters->findKey("pointTracks"); ptArr && ptArr->kind == FrameValue::Kind::Array) {
            for (const auto& pv : ptArr->arrayVal) {
                if (pv.kind != FrameValue::Kind::Object) continue;
                if (const FrameValue* kArr = pv.findKey("keys"); kArr && kArr->kind == FrameValue::Kind::Array) {
                    for (const auto& kv : kArr->arrayVal) {
                        if (kv.kind != FrameValue::Kind::Object) continue;
                        if (const FrameValue* v = kv.findKey("frame"); v && !std::isfinite(v->asNumber(0.0))) return false;
                        if (const FrameValue* pArr2 = kv.findKey("positions"); pArr2 && pArr2->kind == FrameValue::Kind::Array) {
                            for (const auto& el : pArr2->arrayVal) {
                                const f64 n = el.asNumber(0.0);
                                if (!std::isfinite(n) || !std::isfinite(static_cast<f32>(n * mmToSceneScale))) return false;
                            }
                        }
                    }
                }
            }
        }
    }
    for (const HashObject& obj : doc.objects) {
        if (!authorInput.accept(obj.parameters)) return false;
        if (const auto* ph = obj.parameters ? obj.parameters->findKey("physics") : nullptr) {
            const auto* steps = ph->findKey("substeps");
            if (!steps) steps = ph->findKey("iterations");
            if (steps && !SplinePhysicsTag::validSubsteps(steps->asNumber(0))) return false;
            if (const auto* ground = ph->findKey("groundY"); ground && ground->kind != FrameValue::Kind::Null &&
                ground->kind != FrameValue::Kind::Undefined &&
                !(std::abs(ground->asNumber(INFINITY)) <= SplinePhysicsTag::maxCoordinateMm)) return false;
            if (const auto* m = ph->findKey("defaultMass"); m && !SplinePhysicsTag::validMass(m->asNumber(-1))) return false;
            if (const auto* ms = ph->findKey("masses"))
                for (const auto& [id, m] : ms->objectVal) if (!SplinePhysicsTag::validMass(m.asNumber(-1))) return false;
        }
        // The normal builder consumes complete triangles. Check mutable
        // documents before it can shorten a trailing partial index list.
        if (obj.positions.size() % 3u || obj.indices.size() % 3u) return false;
        const size_t vertexCount = obj.positions.size() / 3u;
        for (u32 vi : obj.indices) if (vi >= vertexCount) return false;
        for (f64 v : obj.matrix.m) if (!std::isfinite(v)) return false;
        for (f64 v : obj.pivot.m) if (!std::isfinite(v)) return false;
        for (f64 v : obj.light) {
            if (!std::isfinite(v)) return false;
        }
    }

    std::unordered_map<Guid128, size_t, Guid128Hash> objIdxById;
    objIdxById.reserve(doc.objects.size());
    for (size_t i = 0; i < doc.objects.size(); ++i) {
        const auto id = doc.objects[i].id;
        // A duplicate assigned after decoding would create a fresh entity but
        // restore its records under the first owner. Merge reports its own error.
        const bool inserted = objIdxById.insert_or_assign(id, i).second;
        if (!merge && !inserted && id.isValid()) return false;
    }

    // Resolve identity collisions and admit all remapped author data before
    // creating even the first texture, material, mesh or object.
    AuthorTransfer author;
    if (merge) {
        if (objIdxById.size() != doc.objects.size() || objIdxById.contains(Guid128{})) {
            outResult.authorError = {"INVALID_ARGUMENT", "HASH Merge requires distinct object identities"};
            return false;
        }
        for (const auto& object : doc.objects) {
            if (scene.findByGuid(object.id).isValid() || scene.authorData().hasReservations(object.id)) {
                Guid128 fresh;
                do { fresh = scene.allocateFreshGuid(); } while (objIdxById.contains(fresh));
                author.owners.emplace(object.id, fresh);
            }
            const auto* data = object.parameters ? object.parameters->findKey("authorData") : nullptr;
            if (data && data->kind == FrameValue::Kind::Object)
                author.objects.emplace(object.id, editor::author::authorEnvelopeFromValue(*data));
        }
        const auto* data = doc.globalParameters ? doc.globalParameters->findKey("authorData") : nullptr;
        outResult.authorError = author.prepare(scene, data ? *data : FrameValue{});
        if (outResult.authorError.code) return false;
    }

    SceneStore::TransferRows transferRows(scene, merge && recordUndo ? doc.objects.size() : 0);

    // Atomic rollback watermarks for merge mode so any mid-import failure leaves live scene untouched (C-31).
    const size_t mergeMatsBefore   = merge ? scene.materials().size() : 0u;
    const size_t mergeTexBefore    = merge ? scene.textureAssets().size() : 0u;
    const size_t mergeMeshesBefore = merge ? outMeshes.size() : 0u;
    const std::vector<AnimationTrack>   mergeAnimBefore     = merge ? scene.animation().tracks() : std::vector<AnimationTrack>{};
    const std::vector<PointDeformTrack> mergePointBefore    = merge ? scene.animation().pointTracks() : std::vector<PointDeformTrack>{};
    const TimelineState                 mergeTimelineBefore = merge ? scene.animation().timeline() : TimelineState{};
    std::optional<std::string>          mergeDocBefore;
    std::vector<EntityId>               mergeCreatedEntities;
    std::vector<Guid128>                mergeAddedTextureUids;
    std::vector<Guid128>                mergeAddedMaterialUids;
    bool                                mergeCommitted = false;

    struct MergeRollbackGuard {
        bool&                               committed;
        bool                                active;
        SceneStore&                         scene;
        std::vector<CanonicalMesh>&         meshes;
        size_t                              meshesBefore;
        const std::vector<EntityId>&        createdEntities;
        const std::vector<Guid128>&         addedMatUids;
        const std::vector<Guid128>&         addedTexUids;
        const std::vector<AnimationTrack>&  animBefore;
        const std::vector<PointDeformTrack>& pointBefore;
        const TimelineState&                timelineBefore;
        const std::optional<std::string>&   docBefore;
        ~MergeRollbackGuard() {
            if (!active || committed) return;
            for (auto it = createdEntities.rbegin(); it != createdEntities.rend(); ++it) {
                if (scene.isAlive(*it)) {
                    scene.authorData().discardOwner(scene.guids()[scene.toDense(*it)]);
                    scene.destroyEntity(*it);
                }
            }
            if (meshes.size() > meshesBefore) meshes.resize(meshesBefore);
            for (auto it = addedMatUids.rbegin(); it != addedMatUids.rend(); ++it) {
                const u32 mid = scene.findMaterialByGuid(*it);
                if (mid < scene.materials().size()) scene.eraseMaterialAtAndRemap(mid, &meshes);
            }
            for (auto it = addedTexUids.rbegin(); it != addedTexUids.rend(); ++it) {
                scene.removeTextureAssetByGuid(*it);
            }
            scene.animation().tracksMut()      = animBefore;
            scene.animation().pointTracksMut() = pointBefore;
            scene.animation().timeline()       = timelineBefore;
            if (docBefore && scene.documentation().text() != *docBefore) scene.documentation().setText(*docBefore, false);
        }
    } mergeRollback{mergeCommitted, merge, scene, outMeshes, mergeMeshesBefore, mergeCreatedEntities,
                    mergeAddedMaterialUids, mergeAddedTextureUids, mergeAnimBefore, mergePointBefore,
                    mergeTimelineBefore, mergeDocBefore};

    if (!merge) {
        // An editor with an immutable Default keeps that slot. Install it
        // before resolving file ids, masks and generator operand palettes.
        const bool editorDefault = scene.isDefaultMaterial(0);
        scene.clear();
        if (editorDefault) scene.ensureDefaultMaterial();
        outMeshes.clear();
        scene.unknownHashRecords() = doc.unknownRecords;
        if (doc.hasUnits) {
            scene.setSavedDisplayUnit(doc.units[0]);
            scene.setSavedRescaleUnit(doc.units[1]);
        }
        scene.setSavedHashCamera(doc.camera);
        // The optional document shading setting belongs to the active view.
        // Select it before restoring that setting so an orthographic mode
        // cannot leak into the perspective view on the next save.
        if (doc.camera.size() >= 23u) {
            scene.setSavedActiveViewIndex(static_cast<u8>(std::clamp<i64>(std::llround(doc.camera[21]), 0, 3)));
            scene.setSavedSingleView(doc.camera[22] > 0.5);
            scene.setSavedShadingMode(scene.savedViewShading(scene.savedActiveViewIndex()));
        }
    }

    // 1. Import texture assets (K::assets)
    std::unordered_map<Guid128, u32, Guid128Hash> assetIdByGuid;
    for (const auto& a : doc.assets) {
        TextureAssetRecord rec{};
        rec.uid          = a.uid;
        rec.path         = a.path;
        rec.encodedBytes = a.imageBytes;
        if (merge && rec.uid.isValid()) {
            const u32 existingIdx = scene.findTextureAssetByGuid(rec.uid);
            if (existingIdx < scene.textureAssets().size()) {
                const auto& ex = scene.textureAssets()[existingIdx];
                if (ex.path == rec.path && ex.encodedBytes == rec.encodedBytes) {
                    assetIdByGuid[a.uid] = existingIdx;
                    continue;
                }
                rec.uid = scene.allocateFreshGuid();
            }
        }
        const size_t beforeTex = scene.textureAssets().size();
        const u32 aid = scene.addTextureAsset(std::move(rec));
        if (merge && scene.textureAssets().size() > beforeTex) {
            mergeAddedTextureUids.push_back(scene.textureAssets()[aid].uid);
        }
        assetIdByGuid[a.uid] = aid;
        ++outResult.importedAssets;
    }

    // 2. Import all 20-parameter Frame materials & 8 texture slot links (K::materials)
    std::unordered_map<Guid128, u32, Guid128Hash> matIdByGuid;
    for (const auto& hm : doc.materials) {
        MaterialRecord mr{};
        mr.uid  = hm.uid;
        mr.name = hm.name.empty() ? "Material" : hm.name;
        if (!mr.applyParamsArray(hm.params)) return false;
        const size_t mapCount = std::min<size_t>(hm.maps.size(), kMapSlotCount);
        for (size_t s = 0; s < mapCount; ++s) {
            if (hm.maps[s].isValid() && hm.maps[s] != K::zero) {
                auto ait = assetIdByGuid.find(hm.maps[s]);
                if (ait != assetIdByGuid.end() && ait->second < scene.textureAssets().size()) {
                    mr.mapAssets[s] = ait->second;
                    mr.mapGuids[s]  = scene.textureAssets()[ait->second].uid;
                } else {
                    mr.mapGuids[s] = hm.maps[s];
                }
            }
        }
        if (merge && mr.uid.isValid() && scene.findMaterialByGuid(mr.uid) != kInvalidU32) {
            mr.uid = scene.allocateFreshGuid();
        }
        const size_t beforeMat = scene.materials().size();
        const u32 mid = scene.addMaterial(std::move(mr));
        if (merge && scene.materials().size() > beforeMat) {
            mergeAddedMaterialUids.push_back(scene.materials()[mid].uid);
        }
        matIdByGuid[hm.uid] = mid;
        ++outResult.importedMaterials;
    }
    (void)mergeMatsBefore;
    (void)mergeTexBefore;

    // Identify children so spline_patch generators can consume their child spline cages
    std::unordered_map<Guid128, std::vector<const HashObject*>, Guid128Hash> childrenByParent;
    for (const auto& object : doc.objects) {
        if (object.parent.isValid()) childrenByParent[object.parent].push_back(&object);
    }

    // Stable depth-sorted topological order: parents precede children while siblings preserve exact K::all order (BUG-C018)
    // Iterative depth computation (O(1) stack on arbitrarily deep hierarchies, C-116 / C55-05)
    std::vector<u32> depths(doc.objects.size(), 0u);
    std::vector<u8> depthState(doc.objects.size(), 0u);
    std::vector<size_t> depthChain;
    for (size_t start = 0; start < doc.objects.size(); ++start) {
        if (depthState[start] == 2u) continue;
        depthChain.clear();
        size_t cur = start;
        u32 baseDepth = 0u;
        while (true) {
            if (depthState[cur] == 2u) { baseDepth = depths[cur] + 1u; break; }
            if (depthState[cur] == 1u) { baseDepth = 0u; break; } // Cycle guard
            depthState[cur] = 1u;
            depthChain.push_back(cur);
            const Guid128 p = doc.objects[cur].parent;
            if (p.isValid()) {
                auto it = objIdxById.find(p);
                if (it != objIdxById.end()) { cur = it->second; continue; }
            }
            baseDepth = 0u;
            break;
        }
        for (size_t ci = depthChain.size(); ci-- > 0;) {
            const size_t ni = depthChain[ci];
            depths[ni] = baseDepth++;
            depthState[ni] = 2u;
        }
    }
    std::vector<size_t> order(doc.objects.size());
    for (size_t i = 0; i < doc.objects.size(); ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        return depths[a] < depths[b];
    });

    // Preserve explicit per-object material tags strictly; do NOT bake ancestor materials onto untagged children (BUG-P033).
    // SceneStore::effectiveMaterialId dynamically resolves group/ancestor material inheritance at render/export time.
    auto resolveEffectiveTags = [&](const HashObject& obj) -> std::vector<HashMaterialTag> {
        return obj.materialTags;
    };

    auto applyMaterialMasksToMesh = [&](CanonicalMesh& cm,
                                        const std::vector<HashMaterialTag>& tags,
                                        u32& outBaseMatId) {
        outBaseMatId = kInvalidU32;
        if (tags.empty()) return true;

        for (const auto& t : tags) {
            auto mit = matIdByGuid.find(t.materialUid);
            if (mit == matIdByGuid.end()) continue;
            if (t.faceMaskBits.empty()) outBaseMatId = mit->second;
        }

        const size_t triCount = cm.indices.size() / 3;
        if (triCount == 0) return true;

        bool anyMasked = false;
        for (const auto& t : tags) {
            if (!t.faceMaskBits.empty()) { anyMasked = true; break; }
        }
        if (!anyMasked) return true;

        cm.triMaterialIds.assign(triCount, 0u);
        cm.materialPalette.clear();
        MaterialSlotMap matToLocalSlot;

        for (const auto& t : tags) {
            if (t.faceMaskBits.empty()) continue;
            auto mit = matIdByGuid.find(t.materialUid);
            if (mit == matIdByGuid.end()) continue;
            const auto localSlot = cm.materialSlot(mit->second, matToLocalSlot);
            if (!localSlot) return false;
            const size_t maxBits = std::min(triCount, t.faceMaskBits.size() * 8u);
            cm.triMaterialIds.write(localSlot, [&](auto& ids, auto value) {
                for (size_t b = 0; b < (maxBits + 7) / 8; ++b) {
                    for (unsigned bits = t.faceMaskBits[b]; bits; bits &= bits - 1) {
                        const size_t f = b * 8 + std::countr_zero(bits);
                        if (f < maxBits) ids[f] = value;
                    }
                }
            });
            ++outResult.importedFaceMasks;
        }
        return true;
    };

    HistoryEntry mergeHist{};
    mergeHist.label = "Merge HASH";

    // Enforce Camera mutual-exclusivity (at most 1 active Camera across import/merge, C-68)
    // and track existing MaterialFaceTag/MorphTag UIDs on merge to prevent collisions (C-79).
    editor::CameraTransfer cameras;
    std::unordered_set<Guid128, Guid128Hash> usedMatTagUids;
    std::unordered_set<std::string> usedMorphTagUids;
    if (merge) {
        for (u32 s = 0; s < scene.count(); ++s) {
            const EntityId existingId = scene.entityIds()[s];
            if (scene.kinds()[s] == EntityKind::Camera && (scene.flags()[s] & kEntityEnabled) != 0u) {
                cameras.occupied = true;
            }
            if (const auto* mts = scene.materialTags(existingId)) {
                for (const auto& t : *mts) if (t.tagUid.isValid()) usedMatTagUids.insert(t.tagUid);
            }
            if (const auto* mtag = scene.morphTag(existingId); mtag && !mtag->uid.empty()) {
                usedMorphTagUids.insert(mtag->uid);
            }
        }
    }

    std::unordered_map<Guid128, u32, Guid128Hash> importedPointMeshes;
    const auto* pointTracks = doc.globalParameters ? doc.globalParameters->findKey("pointTracks") : nullptr;
    const bool needPointAliases = !scene.animation().pointTracks().empty() ||
                                  (pointTracks && pointTracks->kind == FrameValue::Kind::Array && !pointTracks->arrayVal.empty());

    std::unordered_map<Guid128, EntityId, Guid128Hash> entityByGuid;
    for (size_t idx : order) {
        const HashObject& obj = doc.objects[idx];
        const std::vector<HashMaterialTag> effTags = resolveEffectiveTags(obj);
        u32 meshIdx = kInvalidU32;
        u32 baseMatId = kInvalidU32;
        BoundingSphere4f localSphere{0.0f, 0.0f, 0.0f, 0.0f};
        bool hasQuadPatch = false;
        if (obj.parameters) {
            if (const auto* tags = obj.parameters->findKey("tags"); tags && tags->kind == FrameValue::Kind::Array) {
                for (const auto& tag : tags->arrayVal) {
                    const auto* kind = tag.findKey("kind");
                    if (kind && kind->kind == FrameValue::Kind::String && kind->strVal == "quad_patch") hasQuadPatch = true;
                }
            }
        }

        if (!obj.positions.empty() && !obj.indices.empty()) {
            CanonicalMesh cm{};
            cm.name = obj.name;
            cm.assignScaledPositions(obj.positions, mmToSceneScale);
            cm.indices = obj.indices;
            if (obj.parameters) {
                if (const FrameValue* ca = obj.parameters->findKey("creaseAngle")) {
                    cm.creaseAngleDeg = ca->asNumber(44.0);
                }
            }

            if (!applyMaterialMasksToMesh(cm, effTags, baseMatId)) return false;
            // QuadPatch consumes authored topology. Splitting it for shading
            // before the non-destructive generator changes its source mesh.
            cm.captureSourceRows();
            if (hasQuadPatch && obj.uv.size() != (cm.indices.size() / 3) * 6) {
                cm.computeSmoothNormals();
            } else {
                cm.computeCreaseNormalsPreservingRows(obj.uv);
            }
            // Canonical web K::projection (12 Float64s in mm): local Cubic UV projection box matrix!
            // Keep hasAuthoredUv untouched so non-unwrapped meshes stay in GPU cubic projection mode.
            if (obj.projection.size() == 12) {
                Mat4d projM = unpackFrameMatrix12(obj.projection);
                for (int c = 0; c < 4; ++c) {
                    projM.m[c * 4 + 0] *= mmToSceneScale;
                    projM.m[c * 4 + 1] *= mmToSceneScale;
                    projM.m[c * 4 + 2] *= mmToSceneScale;
                }
                cm.uvProjectionMatrix    = projM;
                cm.hasCustomUvProjection = true;
            }
            cm.recomputeBounds();
            localSphere = cm.sphere;
            meshIdx = static_cast<u32>(outMeshes.size());
            outMeshes.push_back(std::move(cm));
            ++outResult.importedMeshes;
        } else if (obj.spline.has_value() && obj.spline->type == SplineShapeType::SplinePatch) {
            // Handled live by EntityKind::SplinePatch in SceneStore::evaluateCadGenerators (with SYNC-009 CAD/Organic & GPU ComputeQueue!).
            // If this SplinePatch has inline cage data or child spline cages AND material masks, we preserve tags so evaluateCadGenerators keeps them.
            if (obj.spline->data.has_value() && !effTags.empty()) {
                SplinePatchOptions opts{};
                if (!readSplinePatchSettings(*obj.spline, opts.mode, opts.subdiv, opts.autoLod)) return false;
                PatchUvTable puv{};
                const bool hasPuv = extractPatchUv(obj.parameters ? &(*obj.parameters) : nullptr, puv);
                opts.patchUV = hasPuv ? &puv : nullptr;
                CanonicalMesh cm{};
                if (evaluateSplinePatch(*obj.spline->data, opts, cm)) {
                    for (Vec3f& p : cm.positions) p = p * static_cast<f32>(mmToSceneScale);
                    cm.hasAuthoredUv = hasPuv;
                    if (!applyMaterialMasksToMesh(cm, effTags, baseMatId)) return false;
                    cm.recomputeBounds();
                    cm.name = obj.name;
                    localSphere = cm.sphere;
                    meshIdx = static_cast<u32>(outMeshes.size());
                    outMeshes.push_back(std::move(cm));
                    ++outResult.evaluatedSplines;
                    ++outResult.importedMeshes;
                }
            }
        }

        if (baseMatId == kInvalidU32 && !effTags.empty()) {
            for (const auto& t : effTags) {
                if (!t.faceMaskBits.empty()) continue; // Masked tags apply only to their K::faces bits (BUG-P025)!
                auto mit = matIdByGuid.find(t.materialUid);
                if (mit != matIdByGuid.end()) baseMatId = mit->second;
            }
        }

        const auto readFrame = [mmToSceneScale](Mat4d mm) {
            if (mmToSceneScale == .001) return SceneFrame::fromMm(mm);
            for (int k = 12; k < 15; ++k) mm.m[k] *= mmToSceneScale;
            return SceneFrame(mm);
        };

        EntityCreateDesc desc{};
        // Parent-first construction must not replace the authored flat K::all
        // ordering. Explicit browser reordering still takes precedence later.
        if (merge) desc.siblingOrder = transferRows.key(idx);
        else if (idx < static_cast<size_t>(std::numeric_limits<i32>::max() / 16 - 1)) desc.siblingOrder = static_cast<i32>(idx * 16);
        desc.name        = obj.name;
        desc.guid = obj.id;
        if (const auto it = author.owners.find(obj.id); it != author.owners.end()) desc.guid = it->second;
        desc.local            = readFrame(obj.matrix);
        desc.pivot            = readFrame(obj.pivot);
        desc.hasExplicitPivot = obj.hasPivot;
        desc.meshIndex   = meshIdx;
        desc.materialId  = baseMatId;
        desc.localSphere = localSphere;
        desc.flags       = static_cast<u8>(((obj.flags & 1u) ? kEntityVisible : 0u) | ((obj.flags & 2u) ? kEntityEnabled : 0u));
        desc.folded      = (obj.flags & 4u) != 0;

        std::vector<MaterialFaceTag> loadedStockTags;
        // Detect stock library objects (`parameters.library`: car / human / tree)
        const FrameValue* libVal = (obj.parameters && obj.parameters->kind == FrameValue::Kind::Object)
                                       ? obj.parameters->findKey("library")
                                       : nullptr;
        if (libVal && libVal->kind == FrameValue::Kind::Object) {
            const FrameValue* lt = libVal->findKey("type");
            const std::string ltype = (lt && lt->kind == FrameValue::Kind::String) ? lt->strVal : std::string{};
            const FrameValue* lp = libVal->findKey("params");
            auto parseLibrarySlots = [&](std::vector<plants::PlantLibrarySlot>& outSlots) {
                if (const FrameValue* slotsV = libVal->findKey("slots"); slotsV && slotsV->kind == FrameValue::Kind::Array) {
                    u32 ordinal = 0u;
                    for (const auto& sv : slotsV->arrayVal) {
                        if (sv.kind != FrameValue::Kind::Object) { ++ordinal; continue; }
                        const FrameValue* uv = sv.findKey("uid");
                        const FrameValue* mv = sv.findKey("materialUID");
                        if (!uv || uv->kind != FrameValue::Kind::String || !mv || mv->kind != FrameValue::Kind::String) {
                            ++ordinal;
                            continue;
                        }
                        plants::PlantLibrarySlot sl{};
                        sl.uid = uv->strVal;
                        sl.materialUid = mv->strVal;
                        if (const FrameValue* iv = sv.findKey("index")) {
                            sl.index = static_cast<u32>(std::clamp<i64>(std::llround(iv->asNumber(ordinal)), 0ll, 9999ll));
                        } else {
                            sl.index = ordinal;
                        }
                        if (const FrameValue* fv = sv.findKey("foliage"); fv && fv->kind == FrameValue::Kind::String) {
                            sl.foliage = fv->strVal;
                        }
                        outSlots.push_back(std::move(sl));
                        ++ordinal;
                    }
                }
            };
            if (ltype == "tree") {
                desc.kind = EntityKind::Plant;
                plants::PlantPreset preset = plants::PlantPreset::Oak;
                if (lp && lp->kind == FrameValue::Kind::Object) {
                    if (const FrameValue* pt = lp->findKey("type"); pt && pt->kind == FrameValue::Kind::String) {
                        preset = plants::parsePlantPreset(pt->strVal);
                    }
                }
                plants::PlantParams pp = plants::defaultPlantParams(preset, mmToSceneScale);
                if (lp && lp->kind == FrameValue::Kind::Object) {
                    if (const FrameValue* v = lp->findKey("detail"); v && v->kind == FrameValue::Kind::String) pp.detail = v->strVal;
                    if (const auto* v = lp->findKey("height")) pp.heightMm = v->asNumber(0);
                    const auto count = [&](const char* key, u32& out) {
                        const auto* value = lp->findKey(key);
                        if (!value) return true;
                        const f64 n = value->asNumber(-1);
                        if (!(n >= 0 && n <= UINT32_MAX && std::floor(n) == n)) return false;
                        out = static_cast<u32>(n);
                        return true;
                    };
                    if (!count("trunks", pp.trunks) || !count("seed", pp.seed)) return false;
                    if (const FrameValue* v = lp->findKey("spread"))           pp.spread          = std::clamp(v->asNumber(pp.spread), 0.0, 100.0);
                    if (const FrameValue* v = lp->findKey("conifer shape"))    pp.coniferShape    = std::clamp(v->asNumber(pp.coniferShape), 0.0, 100.0);
                    if (const FrameValue* v = lp->findKey("branching"))        pp.branching       = std::clamp(v->asNumber(pp.branching), 0.0, 100.0);
                    if (const FrameValue* v = lp->findKey("crookedness"))      pp.crookedness     = std::clamp(v->asNumber(pp.crookedness), 0.0, 100.0);
                    if (const FrameValue* v = lp->findKey("trunk thickness"))  pp.trunkThickness  = std::clamp(v->asNumber(pp.trunkThickness), 0.0, 100.0);
                    if (const FrameValue* v = lp->findKey("growth"))           pp.growth          = std::clamp(v->asNumber(pp.growth), 0.0, 100.0);
                    if (const FrameValue* v = lp->findKey("day of year"))      pp.dayOfYear       = std::clamp(v->asNumber(pp.dayOfYear), 1.0, 365.0);
                    if (const FrameValue* v = lp->findKey("twig thickness"))   pp.twigThickness   = std::clamp(v->asNumber(pp.twigThickness), 0.0, 100.0);
                    if (const FrameValue* v = lp->findKey("leaf density"))     pp.density         = std::clamp(v->asNumber(pp.density), 0.0, 100.0);
                    else if (const FrameValue* v2 = lp->findKey("density"))    pp.density         = std::clamp(v2->asNumber(pp.density), 0.0, 100.0);
                    if (const FrameValue* v = lp->findKey("leaf slenderness")) pp.leafSlenderness = std::clamp(v->asNumber(pp.leafSlenderness), 0.0, 100.0);
                }
                if (const auto* ca = obj.parameters->findKey("creaseAngle")) {
                    pp.creaseAngleDeg = std::clamp(ca->asNumber(44.0), 0.0, 180.0);
                }
                if (!plants::plantExpansionFits(pp)) return false;
                parseLibrarySlots(pp.librarySlots);
                desc.plantParams = pp;
            } else if (ltype == "car" || ltype == "human") {
                desc.kind = EntityKind::StockAsset;
                desc.stockAssetParams.kind = ltype;
                parseLibrarySlots(desc.stockAssetParams.librarySlots);
                if (obj.parameters) {
                    if (const FrameValue* ca = obj.parameters->findKey("creaseAngle")) {
                        desc.stockAssetParams.creaseAngleDeg = std::clamp(ca->asNumber(44.0), 0.0, 180.0);
                    }
                }
                if (ltype == "human") {
                    std::string gender = "male", pose = "standing";
                    if (lp && lp->kind == FrameValue::Kind::Object) {
                        if (const FrameValue* gv = lp->findKey("type"); gv && gv->kind == FrameValue::Kind::String) {
                            gender = (gv->strVal == "woman" || gv->strVal == "female") ? "female" : "male";
                        }
                        if (const FrameValue* pv = lp->findKey("pose"); pv && pv->kind == FrameValue::Kind::String) {
                            if (pv->strVal == "sit" || pv->strVal == "sitting") pose = "sitting";
                            else if (pv->strVal == "walk" || pv->strVal == "walking") pose = "walking";
                            else pose = "standing";
                        }
                    }
                    desc.stockAssetParams.preset = (gender == "female") ? "woman" : "man";
                    desc.stockAssetParams.pose   = (pose == "sitting") ? "sit" : (pose == "walking" ? "walk" : "stand");
                } else if (lp && lp->kind == FrameValue::Kind::Object) {
                    if (const FrameValue* cp = lp->findKey("color preset"); cp && cp->kind == FrameValue::Kind::String) {
                        desc.stockAssetParams.preset = cp->strVal;
                    }
                }
#ifndef __EMSCRIPTEN__
                if (meshIdx == kInvalidU32) {
                    LoadedStockAsset loadedStock{};
                    if (loadStockAssetCombinedMesh(desc.stockAssetParams, scene, loadedStock, nullptr, mmToSceneScale)) {
                        for (u32 mi = 0; mi < scene.materials().size(); ++mi) {
                            matIdByGuid[scene.materials()[mi].uid] = mi;
                        }
                        if (baseMatId == kInvalidU32 && loadedStock.baseMaterialId != kInvalidU32) {
                            baseMatId       = loadedStock.baseMaterialId;
                            desc.materialId = baseMatId;
                        }
                        if (desc.stockAssetParams.librarySlots.empty()) {
                            desc.stockAssetParams.librarySlots = std::move(loadedStock.librarySlots);
                        }
                        desc.stockAssetParams.hasAuthoredCarPaint = loadedStock.hasAuthoredCarPaint;
                        desc.stockAssetParams.authoredPaintHsl    = loadedStock.authoredPaintHsl;
                        desc.stockAssetParams.hasAuthoredCarSeams = loadedStock.hasAuthoredCarSeams;
                        desc.stockAssetParams.authoredSeamsHsl    = loadedStock.authoredSeamsHsl;
                        loadedStockTags = std::move(loadedStock.materialTags);
                        if (!obj.name.empty()) loadedStock.mesh.name = obj.name;
                        desc.localSphere = loadedStock.mesh.sphere;
                        desc.meshIndex   = static_cast<u32>(outMeshes.size());
                        meshIdx          = desc.meshIndex;
                        outMeshes.push_back(std::move(loadedStock.mesh));
                        ++outResult.importedMeshes;
                    }
                }
#endif
            }
        } else if (obj.type == 2u) {
            desc.kind = EntityKind::Light;
            LightParams lp{};
            if (obj.light.size() >= 6) {
                // Legacy native 6-Float64 layout: [kind, r, g, b, intensity, radius]
                lp.kind         = (obj.light[0] > 0.5) ? LightKind::Point : LightKind::Directional;
                lp.color        = {static_cast<f32>(obj.light[1]), static_cast<f32>(obj.light[2]), static_cast<f32>(obj.light[3])};
                if (!lp.setPercent(obj.light[4] * 100.0)) return false;
                lp.radius       = obj.light[5];
                lp.temperatureK = static_cast<f32>(linearRgbToKelvin(lp.color));
            } else if (obj.light.size() >= 3) {
                // Canonical web index.html layout: [intensityPct(100=1.0), kelvin(6500), angularSizeDeg(30)]
                lp.kind         = LightKind::Directional;
                if (!lp.setPercent(obj.light[0])) return false;
                lp.temperatureK = static_cast<f32>(std::clamp(obj.light[1], 1000.0, 40000.0));
                lp.color        = kelvinToLinearRgb(lp.temperatureK);
                lp.radius       = obj.light[2];
                if (obj.parameters) {
                    if (const FrameValue* lk = obj.parameters->findKey("lightKind"); lk && lk->kind == FrameValue::Kind::String && lk->strVal == "point") {
                        lp.kind = LightKind::Point;
                    }
                }
            } else if (obj.light.size() >= 1) {
                if (!lp.setPercent(obj.light[0])) return false;
            }
            if (!(lp.radius >= 0 && lp.radius <= LightParams::maxRadius(lp.kind))) return false;
            desc.lightParams = lp;
        } else if (obj.spline.has_value() && parametric::isParamSolidType(obj.spline->type)) {
            desc.kind           = EntityKind::ParamSolid;
            desc.paramSolidDesc = parametric::paramSolidFromSplineBlob(*obj.spline, mmToSceneScale);
            // SPL1 omits values equal to Web defaults; do not substitute the
            // unrelated native constructor defaults for those omitted fields.
            const auto shape = obj.spline->type;
            if (shape == SplineShapeType::Nut || shape == SplineShapeType::Washer || shape == SplineShapeType::Bolt) {
                if (!obj.spline->findNumberParam("angle approximation")) desc.paramSolidDesc.approxAngleDeg = 20.0;
                if (!obj.spline->findStringParam("type")) {
                    if (shape == SplineShapeType::Washer) desc.paramSolidDesc.hardwareType = "DIN 125";
                    if (shape == SplineShapeType::Bolt) desc.paramSolidDesc.hardwareType = "DIN 912";
                }
            }
        } else if (obj.spline.has_value() && parametric::isParamSplineType(obj.spline->type)) {
            desc.kind            = EntityKind::ParamSpline;
            desc.paramSplineDesc = parametric::paramSplineFromSplineBlob(*obj.spline, mmToSceneScale);
        } else if (obj.spline.has_value() && obj.spline->type == SplineShapeType::SplinePatch) {
            desc.kind = EntityKind::SplinePatch;
            if (!readSplinePatchSettings(*obj.spline, desc.splinePatchParams.mode, desc.splinePatchParams.subdiv, desc.splinePatchParams.autoLod)) return false;
            desc.splinePatchParams.hasPatchUV = extractPatchUv(obj.parameters ? &(*obj.parameters) : nullptr, desc.splinePatchParams.patchUV);
            if (desc.splinePatchParams.hasPatchUV && !desc.splinePatchParams.patchUV.uid.isValid())
                desc.splinePatchParams.patchUV.uid = scene.allocateFreshGuid();
            if (obj.projection.size() == 12) {
                Mat4d projM = unpackFrameMatrix12(obj.projection);
                for (int c = 0; c < 4; ++c) {
                    projM.m[c * 4 + 0] *= mmToSceneScale;
                    projM.m[c * 4 + 1] *= mmToSceneScale;
                    projM.m[c * 4 + 2] *= mmToSceneScale;
                }
                desc.splinePatchParams.uvProjectionMatrix    = projM;
                desc.splinePatchParams.hasCustomUvProjection = true;
            }
            if (obj.spline->data.has_value()) {
                SplineCageData scaled = *obj.spline->data;
                rescaleSplineCage(scaled, mmToSceneScale);
                desc.splineData.cage = std::move(scaled);
                desc.splineData.isSurfacePatch = true;
                desc.splineData.patchMode      = desc.splinePatchParams.mode;
                desc.splineData.subdiv         = desc.splinePatchParams.subdiv;
            }
        } else if (obj.spline.has_value() && obj.spline->type == SplineShapeType::Extrude) {
            desc.kind = EntityKind::Extrude;
            // HASH-authored Extrude defaults to 0 fillet and flat bevel unless explicitly authored (BUG-C020)
            desc.extrudeParams.bevelSize       = 0.0;
            desc.extrudeParams.startBevelSize  = 0.0;
            desc.extrudeParams.endBevelSize    = 0.0;
            desc.extrudeParams.startBevelRound = false;
            desc.extrudeParams.endBevelRound   = false;
            auto& ep = desc.extrudeParams;
            if (auto v = obj.spline->findNumberParam("offset"))        ep.exactDepth.assign(ep.depth, *v, mmToSceneScale);
            if (auto v = obj.spline->findNumberParam("start fillet"))  ep.exactStart.assign(ep.startBevelSize, *v, mmToSceneScale);
            if (auto v = obj.spline->findNumberParam("end fillet"))    ep.exactEnd.assign(ep.endBevelSize, *v, mmToSceneScale);
            if (auto s = obj.spline->findStringParam("start fillet type")) desc.extrudeParams.startBevelRound = (*s == "round");
            if (auto s = obj.spline->findStringParam("end fillet type"))   desc.extrudeParams.endBevelRound   = (*s == "round");
            if (auto v = obj.spline->findBoolParam("start cap")) desc.extrudeParams.capStart = *v;
            if (auto v = obj.spline->findBoolParam("end cap")) desc.extrudeParams.capEnd = *v;
            // Also read Web's authoritative `parameters.fillet` object when present (BUG-C020)
            if (obj.parameters.has_value() && obj.parameters->kind == FrameValue::Kind::Object) {
                if (const FrameValue* fv = obj.parameters->findKey("fillet"); fv && fv->kind == FrameValue::Kind::Object) {
                    auto isNum = [](const FrameValue* x) { return x && (x->kind == FrameValue::Kind::Int || x->kind == FrameValue::Kind::Double); };
                    if (const FrameValue* n = fv->findKey("offset"); isNum(n)) ep.exactDepth.assign(ep.depth, n->asNumber(), mmToSceneScale);
                    if (const FrameValue* n = fv->findKey("start fillet"); isNum(n)) ep.exactStart.assign(ep.startBevelSize, n->asNumber(), mmToSceneScale);
                    if (const FrameValue* n = fv->findKey("end fillet"); isNum(n))   ep.exactEnd.assign(ep.endBevelSize, n->asNumber(), mmToSceneScale);
                    if (const FrameValue* s = fv->findKey("start fillet type"); s && s->kind == FrameValue::Kind::String) desc.extrudeParams.startBevelRound = (s->strVal == "round");
                    if (const FrameValue* s = fv->findKey("end fillet type"); s && s->kind == FrameValue::Kind::String)   desc.extrudeParams.endBevelRound   = (s->strVal == "round");
                    if (const FrameValue* b = fv->findKey("start cap"); b && b->kind == FrameValue::Kind::Bool) desc.extrudeParams.capStart = b->boolVal;
                    if (const FrameValue* b = fv->findKey("end cap"); b && b->kind == FrameValue::Kind::Bool)   desc.extrudeParams.capEnd   = b->boolVal;
                }
            }
            if (!std::isfinite(ep.depth) || !std::isfinite(ep.startBevelSize) || !std::isfinite(ep.endBevelSize) ||
                ep.startBevelSize < 0 || ep.endBevelSize < 0) return false;
        } else if (obj.spline.has_value() && obj.spline->type == SplineShapeType::Lathe) {
            desc.kind = EntityKind::Lathe;
            if (auto v = obj.spline->findNumberParam("angle")) desc.latheParams.angleDeg = std::clamp(*v, 0.0, 360.0);
        } else if (obj.spline.has_value() && obj.spline->type == SplineShapeType::Sweep) {
            desc.kind = EntityKind::Sweep;
            if (auto v = obj.spline->findStringParam("movement")) desc.sweepParams.parallelMovement = *v == "parallel";
        } else if (obj.spline.has_value() && obj.spline->type == SplineShapeType::Boolean) {
            desc.kind = EntityKind::Boolean;
            if (auto s = obj.spline->findStringParam("op")) {
                if (*s == "union")          desc.booleanParams.op = cad::BooleanOp::Union;
                else if (*s == "intersect") desc.booleanParams.op = cad::BooleanOp::Intersect;
                else                        desc.booleanParams.op = cad::BooleanOp::Subtract;
            } else if (auto v = obj.spline->findNumberParam("op")) {
                desc.booleanParams.op = static_cast<cad::BooleanOp>(std::clamp(std::lround(*v), 0l, 2l));
            }
        } else if (obj.spline.has_value() && obj.spline->type == SplineShapeType::Unite) {
            desc.kind = EntityKind::Unite;
            if (auto v = obj.spline->findNumberParam("resolution")) {
                if (!unite_kernel::valid_resolution(*v)) return false;
                desc.uniteParams.resolution = static_cast<u32>(*v);
            }
            // Combine scale factors first so the normal mm-to-metre load is exact.
            if (auto v = obj.spline->findNumberParam("smoothing"))  desc.uniteParams.smoothingMm = *v * (mmToSceneScale * 1000.0);
            if (auto v = obj.spline->findNumberParam("optimize"))   desc.uniteParams.optimize   = static_cast<u32>(std::clamp(std::lround(*v), 0l, 100l));
            if (auto v = obj.spline->findBoolParam("fast"))         desc.uniteParams.fast       = *v;
        } else if (obj.spline.has_value() && obj.spline->type == SplineShapeType::Instance) {
            desc.kind = EntityKind::Instance;
            if (auto s = obj.spline->findStringParam("object")) {
                if (auto g = Guid128::fromHex(*s)) desc.instanceParams.sourceGuid = *g;
            }
            if (auto f = obj.spline->findStringParam("file")) desc.instanceParams.externalFile = *f;
        } else if (obj.spline.has_value() && obj.spline->type == SplineShapeType::Symmetry) {
            desc.kind = EntityKind::Symmetry;
            desc.symmetryParams.axisX = obj.spline->findBoolParam("X").value_or(true);
            desc.symmetryParams.axisY = obj.spline->findBoolParam("Y").value_or(false);
            desc.symmetryParams.axisZ = obj.spline->findBoolParam("Z").value_or(false);
            if (auto v = obj.spline->findBoolParam("Morph symmetry")) desc.symmetryParams.morphSymmetry = *v;
            if (auto v = obj.spline->findBoolParam("keepOriginal"))   desc.symmetryParams.keepOriginal = *v;
            if (auto v = obj.spline->findNumberParam("offset"))       desc.symmetryParams.offset = (*v) * mmToSceneScale;
            if (auto v = obj.spline->findBoolParam("weld"))           desc.symmetryParams.weld = *v;
            if (auto v = obj.spline->findNumberParam("weldTolerance")) desc.symmetryParams.weldTolerance = (*v) * mmToSceneScale;
        } else if (obj.spline.has_value() && obj.spline->type == SplineShapeType::Cloner) {
            desc.kind = EntityKind::Cloner;
            const std::string ctype = obj.spline->findStringParam("type").value_or("matrix");
            if (ctype == "radial")      desc.clonerParams.mode = ClonerMode::Radial;
            else if (ctype == "object") desc.clonerParams.mode = ClonerMode::Surface;
            else if (ctype == "linear") desc.clonerParams.mode = ClonerMode::Linear;
            else                        desc.clonerParams.mode = ClonerMode::Grid;
            for (const char* key : {"count", "count x", "count y", "count z", "seed"}) {
                if (auto v = obj.spline->findNumberParam(key); v &&
                    (std::trunc(*v) != *v || *v < (std::string_view(key) == "seed" ? 0 : 1) || *v > UINT32_MAX)) return false;
            }
            if (auto v = obj.spline->findNumberParam("count"))      desc.clonerParams.radialOrObjectCount = clonerCount(*v);
            else if (desc.clonerParams.mode == ClonerMode::Radial || desc.clonerParams.mode == ClonerMode::Surface) {
                desc.clonerParams.radialOrObjectCount = 5u;
            }
            if (auto v = obj.spline->findNumberParam("count x"))    desc.clonerParams.countX = clonerCount(*v);
            if (auto v = obj.spline->findNumberParam("count y"))    desc.clonerParams.countY = clonerCount(*v);
            if (auto v = obj.spline->findNumberParam("count z"))    desc.clonerParams.countZ = clonerCount(*v);
            if (auto v = obj.spline->findNumberParam("spacing x"))  desc.clonerParams.spacing.x = (*v) * mmToSceneScale;
            if (auto v = obj.spline->findNumberParam("spacing y"))  desc.clonerParams.spacing.y = (*v) * mmToSceneScale;
            if (auto v = obj.spline->findNumberParam("spacing z"))  desc.clonerParams.spacing.z = (*v) * mmToSceneScale;
            if (auto v = obj.spline->findNumberParam("radius"))     desc.clonerParams.radius = (*v) * mmToSceneScale;
            if (auto v = obj.spline->findNumberParam("angle"))      desc.clonerParams.endAngleDeg = *v;
            if (auto s = obj.spline->findStringParam("object")) {
                if (auto g = Guid128::fromHex(*s)) desc.clonerParams.targetGuid = *g;
            }
            if (auto v = obj.spline->findNumberParam("step")) {
                desc.clonerParams.splineStep = *v * mmToSceneScale;
                if (!(desc.clonerParams.splineStep > 0.0) || !std::isfinite(desc.clonerParams.splineStep)) return false;
            }
            if (auto v = obj.spline->findNumberParam("offset"))     desc.clonerParams.splineOffset = (*v) * mmToSceneScale;
            if (auto s = obj.spline->findStringParam("align"))      desc.clonerParams.splineAlignTangent = (*s == "tangent");
            if (auto v = obj.spline->findNumberParam("surfaceDistribution")) {
                desc.clonerParams.surfaceDistribution = static_cast<u8>(std::clamp(std::lround(*v), 0l, 3l));
            }
            if (auto v = obj.spline->findNumberParam("poissonRadius")) {
                desc.clonerParams.poissonRadius = (*v) * mmToSceneScale;
            }
            if (auto v = obj.spline->findNumberParam("random position x")) desc.clonerParams.randomPos.x = (*v) * mmToSceneScale;
            if (auto v = obj.spline->findNumberParam("random position y")) desc.clonerParams.randomPos.y = (*v) * mmToSceneScale;
            if (auto v = obj.spline->findNumberParam("random position z")) desc.clonerParams.randomPos.z = (*v) * mmToSceneScale;
            if (auto v = obj.spline->findNumberParam("random angle x"))    desc.clonerParams.randomAngleDeg.x = *v;
            if (auto v = obj.spline->findNumberParam("random angle y"))    desc.clonerParams.randomAngleDeg.y = *v;
            if (auto v = obj.spline->findNumberParam("random angle z"))    desc.clonerParams.randomAngleDeg.z = *v;
            if (auto v = obj.spline->findNumberParam("random scale x"))    desc.clonerParams.randomScale.x = *v;
            if (auto v = obj.spline->findNumberParam("random scale y"))    desc.clonerParams.randomScale.y = *v;
            if (auto v = obj.spline->findNumberParam("random scale z"))    desc.clonerParams.randomScale.z = *v;
            if (auto v = obj.spline->findBoolParam("uniform scale"))       desc.clonerParams.uniformScale = *v;
            if (auto v = obj.spline->findNumberParam("seed"))              desc.clonerParams.seed = clonerSeed(*v);
        } else if (obj.spline.has_value() && obj.spline->type == SplineShapeType::Target) {
            desc.kind = EntityKind::Target;
            if (auto s = obj.spline->findStringParam("object")) {
                if (auto g = Guid128::fromHex(*s)) desc.targetParams.targetGuid = *g;
            }
        } else if (obj.spline.has_value() && obj.spline->type == SplineShapeType::Render) {
            desc.kind = EntityKind::Camera;
            desc.cameraParams.environment = "off"; // Omitted SPL1 Web default.
            if (auto v = obj.spline->findNumberParam("resolution x")) desc.cameraParams.resX = CameraParams::clampSamples(*v);
            if (auto v = obj.spline->findNumberParam("resolution y")) desc.cameraParams.resY = CameraParams::clampSamples(*v);
            if (auto v = obj.spline->findNumberParam("samples"))      desc.cameraParams.samples = CameraParams::clampSamples(*v);
            if (auto s = obj.spline->findStringParam("renderer"))     desc.cameraParams.usePathTracer = (*s != "Viewport");
            if (auto s = obj.spline->findStringParam("realtime"))     desc.cameraParams.realtime = (*s != "off");
            else if (auto b = obj.spline->findBoolParam("realtime"))  desc.cameraParams.realtime = *b;
            if (auto s = obj.spline->findStringParam("realtime during navigation")) desc.cameraParams.realtimeDuringNav = (*s != "off");
            else if (auto b = obj.spline->findBoolParam("realtime during navigation")) desc.cameraParams.realtimeDuringNav = *b;
            if (auto s = obj.spline->findStringParam("environment"))  desc.cameraParams.environment = *s;
            if (auto s = obj.spline->findStringParam("environment image")) {
                desc.cameraParams.envImagePath = *s;
                if (merge) {
                    if (const auto id = Guid128::fromHex(*s)) {
                        const auto asset = assetIdByGuid.find(*id);
                        if (asset != assetIdByGuid.end() && asset->second < scene.textureAssets().size())
                            desc.cameraParams.envImagePath = scene.textureAssets()[asset->second].uid.toHex();
                    }
                }
            }
            if (auto v = obj.spline->findNumberParam("fov"); v && validFovDeg(*v)) desc.cameraParams.fovDeg = *v;
            else if (obj.projection.size() == 4 && validFovDeg(obj.projection[0])) {
                desc.cameraParams.fovDeg = obj.projection[0]; // Legacy native 4-double fallback
            }
            if (auto v = obj.spline->findNumberParam("near"); v && *v > 0) desc.cameraParams.nearClip = *v;
            if (auto v = obj.spline->findNumberParam("far"); v && *v > 0) desc.cameraParams.farClip = *v;
            if (auto s = obj.spline->findStringParam("projection"); s && (*s == "perspective" || *s == "orthographic")) {
                desc.cameraParams.projection = *s;
            }
        } else if (obj.spline.has_value() && obj.spline->data.has_value() &&
                   obj.spline->type == SplineShapeType::Spline) {
            desc.kind = EntityKind::Spline;
            SplineCageData scaled = *obj.spline->data;
            rescaleSplineCage(scaled, mmToSceneScale);
            desc.splineData.cage = std::move(scaled);
            desc.splineData.isSurfacePatch = false;
            if (meshIdx == kInvalidU32) {
                desc.localSphere = spline_edit::computeCageSphere(desc.splineData.cage);
            }
        } else if (obj.type == 0u && meshIdx == kInvalidU32 &&
                   !(obj.parameters && obj.parameters->findKey("emptyMesh") &&
                     obj.parameters->findKey("emptyMesh")->kind == FrameValue::Kind::Bool &&
                     obj.parameters->findKey("emptyMesh")->boolVal)) {
            desc.kind = EntityKind::Group;
        } else {
            desc.kind = EntityKind::Mesh;
            if (!obj.hasPivot) desc.pivot = polygonBoundsPivot(obj.positions, mmToSceneScale);
            if (meshIdx == kInvalidU32) {
                CanonicalMesh cm{};
                cm.name = obj.name;
                if (obj.parameters) {
                    if (const FrameValue* ca = obj.parameters->findKey("creaseAngle")) {
                        cm.creaseAngleDeg = ca->asNumber(44.0);
                    }
                }
                meshIdx = static_cast<u32>(outMeshes.size());
                outMeshes.push_back(std::move(cm));
                desc.meshIndex = meshIdx;
            }
        }

        if (desc.kind == EntityKind::Camera)
            desc.flags = cameras.admit(desc.flags, kEntityEnabled);

        if (const auto* native = nativeParameters(obj, desc.kind)) {
            const std::string& kind = native->findKey("kind")->strVal;
            auto readNum = [&](const char* key, auto& destination) {
                if (const auto* v = native->findKey(key)) destination = static_cast<std::remove_reference_t<decltype(destination)>>(v->asNumber());
            };
            if (kind == "camera" && desc.kind == EntityKind::Camera) {
                if (const auto* v = native->findKey("fov"); v && validFovDeg(v->asNumber())) desc.cameraParams.fovDeg = v->asNumber();
                readNum("near", desc.cameraParams.nearClip);
                readNum("far", desc.cameraParams.farClip);
                if (const auto* v = native->findKey("projection")) desc.cameraParams.projection = v->strVal;
            } else if (kind == "light" && desc.kind == EntityKind::Light) {
                if (const auto* rgb = native->findKey("rgb")) desc.lightParams.color = {
                    static_cast<f32>(rgb->arrayVal[0].asNumber()), static_cast<f32>(rgb->arrayVal[1].asNumber()), static_cast<f32>(rgb->arrayVal[2].asNumber())};
                if (const auto* point = native->findKey("point")) desc.lightParams.kind = point->boolVal ? LightKind::Point : LightKind::Directional;
                if (const auto* sh = native->findKey("showHelper")) desc.lightParams.showHelper = sh->boolVal;
            }
        }

        if (obj.parent.isValid()) {
            auto pit = entityByGuid.find(obj.parent);
            if (pit != entityByGuid.end()) desc.parent = pit->second;
        }

        const EntityId eid = scene.createEntity(desc);
        std::string previousMorphUid;
        entityByGuid[obj.id] = eid;
        // Binary appearance tags are authoring (including their identities and
        // precedence), even when their evaluated mesh will be rebuilt.
        if (!obj.materialTags.empty()) {
            std::vector<MaterialFaceTag> tags;
            for (const auto& authored : obj.materialTags) {
                const auto mat = matIdByGuid.find(authored.materialUid);
                if (mat == matIdByGuid.end()) continue;
                MaterialFaceTag tag{};
                tag.tagUid = authored.tagUid;
                if (merge && (!tag.tagUid.isValid() || usedMatTagUids.contains(tag.tagUid))) {
                    tag.tagUid = scene.allocateFreshGuid();
                }
                if (merge && tag.tagUid.isValid()) usedMatTagUids.insert(tag.tagUid);
                tag.materialId = mat->second;
                tag.authoredFaceMaskBytes = static_cast<u32>(authored.faceMaskBits.size());
                for (size_t byte = 0; byte < authored.faceMaskBits.size(); ++byte) {
                    for (u32 bit = 0; bit < 8u; ++bit) {
                        if (authored.faceMaskBits[byte] & (1u << bit)) tag.faceIndices.push_back(static_cast<u32>(byte * 8u + bit));
                    }
                }
                tags.push_back(std::move(tag));
            }
            scene.setMaterialTags(eid, std::move(tags));
        } else if (!loadedStockTags.empty()) {
            if (merge) {
                for (auto& st : loadedStockTags) {
                    if (!st.tagUid.isValid() || usedMatTagUids.contains(st.tagUid)) st.tagUid = scene.allocateFreshGuid();
                    usedMatTagUids.insert(st.tagUid);
                }
            }
            scene.setMaterialTags(eid, std::move(loadedStockTags));
        }

        // Restore per-object binary FrameValue authoring tags (Morph, Curvature, Physics, AuthorData)
        if (obj.parameters && obj.parameters->kind == FrameValue::Kind::Object) {
            if (const FrameValue* tagsArr = obj.parameters->findKey("tags"); tagsArr && tagsArr->kind == FrameValue::Kind::Array) {
                for (const auto& tv : tagsArr->arrayVal) {
                    if (tv.kind != FrameValue::Kind::Object) continue;
                    const FrameValue* kv = tv.findKey("kind");
                    if (!kv || kv->kind != FrameValue::Kind::String) continue;
                    if (kv->strVal == "morph") {
                        auto& mt = scene.ensureMorphTag(eid);
                        if (const FrameValue* uv = tv.findKey("uid"); uv && uv->kind == FrameValue::Kind::String) {
                            mt.uid = uv->strVal;
                        }
                        if (merge && !mt.uid.empty() && usedMorphTagUids.contains(mt.uid)) {
                            previousMorphUid = std::move(mt.uid);
                            mt.uid = scene.allocateFreshGuid().toHex();
                        }
                        if (merge && !mt.uid.empty()) usedMorphTagUids.insert(mt.uid);
                        if (const FrameValue* av = tv.findKey("active"); av && av->kind == FrameValue::Kind::String) {
                            mt.activePoseId = av->strVal;
                        }
                        if (const FrameValue* dom = tv.findKey("domain"); dom && dom->kind == FrameValue::Kind::String) {
                            mt.isSplineDomain = (dom->strVal == "spline");
                        }
                        if (const FrameValue* pr = tv.findKey("params"); pr && pr->kind == FrameValue::Kind::Object) {
                            if (const FrameValue* mv = pr->findKey("mode"); mv && mv->kind == FrameValue::Kind::String) {
                                if (mv->strVal == "Solve") mt.mode = MorphMode::Solve;
                                else if (mv->strVal == "Edit") mt.mode = MorphMode::Edit;
                                else mt.mode = MorphMode::Modelling;
                            }
                        }
                        if (const FrameValue* refV = tv.findKey("reference"); refV && refV->kind == FrameValue::Kind::Object && mt.isSplineDomain) {
                            SplineCageData rc{};
                            if (const FrameValue* vv = refV->findKey("version")) rc.version = static_cast<u16>(std::clamp<i64>(std::llround(vv->asNumber(2.0)), 1, 65535));
                            if (const FrameValue* nv = refV->findKey("next")) rc.nextId = static_cast<u32>(std::max<i64>(1, std::llround(nv->asNumber(1.0))));
                            if (const FrameValue* ap = refV->findKey("approximation"); ap && ap->kind == FrameValue::Kind::Object) {
                                if (const FrameValue* av = ap->findKey("angle")) rc.approxAngle = av->asNumber(10.0);
                            }
                            std::unordered_map<std::string, u32> vMap;
                            if (const FrameValue* verts = refV->findKey("vertices"); verts && verts->kind == FrameValue::Kind::Object) {
                                for (const auto& [vid, vval] : verts->objectVal) {
                                    if (vval.kind == FrameValue::Kind::Array && vval.arrayVal.size() >= 3) {
                                        vMap[vid] = static_cast<u32>(rc.vertices.size());
                                        rc.vertices.push_back({vid, {
                                            vval.arrayVal[0].asNumber(0.0) * mmToSceneScale,
                                            vval.arrayVal[1].asNumber(0.0) * mmToSceneScale,
                                            vval.arrayVal[2].asNumber(0.0) * mmToSceneScale
                                        }});
                                    }
                                }
                            }
                            std::unordered_map<std::string, u32> sMap;
                            if (const FrameValue* segs = refV->findKey("segments"); segs && segs->kind == FrameValue::Kind::Object) {
                                for (const auto& [sid, sval] : segs->objectVal) {
                                    if (sval.kind != FrameValue::Kind::Object) continue;
                                    const FrameValue* aV = sval.findKey("a");
                                    const FrameValue* bV = sval.findKey("b");
                                    if (!aV || !bV || aV->kind != FrameValue::Kind::String || bV->kind != FrameValue::Kind::String) continue;
                                    auto ita = vMap.find(aV->strVal);
                                    auto itb = vMap.find(bV->strVal);
                                    if (ita == vMap.end() || itb == vMap.end()) continue;
                                    SplineSegment seg{};
                                    seg.id = sid;
                                    seg.a = ita->second;
                                    seg.b = itb->second;
                                    if (const FrameValue* ha = sval.findKey("ha"); ha && ha->kind == FrameValue::Kind::Array && ha->arrayVal.size() >= 3) {
                                        seg.ha = {ha->arrayVal[0].asNumber(0.0) * mmToSceneScale, ha->arrayVal[1].asNumber(0.0) * mmToSceneScale, ha->arrayVal[2].asNumber(0.0) * mmToSceneScale};
                                    }
                                    if (const FrameValue* hb = sval.findKey("hb"); hb && hb->kind == FrameValue::Kind::Array && hb->arrayVal.size() >= 3) {
                                        seg.hb = {hb->arrayVal[0].asNumber(0.0) * mmToSceneScale, hb->arrayVal[1].asNumber(0.0) * mmToSceneScale, hb->arrayVal[2].asNumber(0.0) * mmToSceneScale};
                                    }
                                    if (const FrameValue* v = sval.findKey("soft"); v && v->kind == FrameValue::Kind::Bool) {
                                        seg.hasSoft = true;
                                        seg.soft = v->boolVal;
                                    }
                                    if (const FrameValue* v = sval.findKey("boundary"); v && v->kind == FrameValue::Kind::Bool) {
                                        seg.hasBoundary = true;
                                        seg.boundary = v->boolVal;
                                    }
                                    if (const FrameValue* sq = sval.findKey("sequence"); sq && sq->kind == FrameValue::Kind::String) seg.sequence = sq->strVal;
                                    if (const FrameValue* ap = sval.findKey("approximation"); ap && ap->kind == FrameValue::Kind::Object) {
                                        if (const FrameValue* av = ap->findKey("angle")) seg.approxAngle = av->asNumber(10.0);
                                    }
                                    sMap[sid] = static_cast<u32>(rc.segments.size());
                                    rc.segments.push_back(std::move(seg));
                                }
                            }
                            if (const FrameValue* seqs = refV->findKey("sequences"); seqs && seqs->kind == FrameValue::Kind::Array) {
                                for (const auto& qv : seqs->arrayVal) {
                                    if (qv.kind != FrameValue::Kind::Object) continue;
                                    SplineSequence sq{};
                                    if (const FrameValue* qid = qv.findKey("id"); qid && qid->kind == FrameValue::Kind::String) sq.id = qid->strVal;
                                    if (const FrameValue* cl = qv.findKey("closed"); cl && cl->kind == FrameValue::Kind::Bool) sq.closed = cl->boolVal;
                                    if (const FrameValue* fv = qv.findKey("first"); fv && fv->kind == FrameValue::Kind::String) {
                                        if (auto it = vMap.find(fv->strVal); it != vMap.end()) sq.first = it->second;
                                    }
                                    if (const FrameValue* sa = qv.findKey("segments"); sa && sa->kind == FrameValue::Kind::Array) {
                                        for (const auto& se : sa->arrayVal) {
                                            if (se.kind == FrameValue::Kind::String) {
                                                if (auto it = sMap.find(se.strVal); it != sMap.end()) sq.segments.push_back(it->second);
                                            }
                                        }
                                    }
                                    rc.sequences.push_back(std::move(sq));
                                }
                            }
                            if (const FrameValue* fhs = refV->findKey("freeHandles"); fhs && fhs->kind == FrameValue::Kind::Object) {
                                for (const auto& [vid, fhV] : fhs->objectVal) {
                                    if (fhV.kind != FrameValue::Kind::Object) continue;
                                    auto vit = vMap.find(vid);
                                    if (vit == vMap.end()) continue;
                                    SplineFreeHandle fh{};
                                    fh.vertex = vit->second;
                                    bool anyFh = false;
                                    if (const FrameValue* inV = fhV.findKey("in"); inV && inV->kind == FrameValue::Kind::Array && inV->arrayVal.size() >= 3) {
                                        fh.in = {inV->arrayVal[0].asNumber(0.0) * mmToSceneScale, inV->arrayVal[1].asNumber(0.0) * mmToSceneScale, inV->arrayVal[2].asNumber(0.0) * mmToSceneScale};
                                        anyFh = true;
                                    }
                                    if (const FrameValue* outV = fhV.findKey("out"); outV && outV->kind == FrameValue::Kind::Array && outV->arrayVal.size() >= 3) {
                                        fh.out = {outV->arrayVal[0].asNumber(0.0) * mmToSceneScale, outV->arrayVal[1].asNumber(0.0) * mmToSceneScale, outV->arrayVal[2].asNumber(0.0) * mmToSceneScale};
                                        anyFh = true;
                                    }
                                    if (anyFh) rc.freeHandles.push_back(fh);
                                }
                            }
                            mt.restCage = std::move(rc);
                        } else if (!mt.isSplineDomain && meshIdx < outMeshes.size()) {
                            mt.capturePolygonRest(outMeshes[meshIdx]);
                            const auto& rows = outMeshes[meshIdx].sourceRows;
                            mt.polygonLogicalAliases.resize(rows.count);
                            for (u32 v = 0; v < rows.count + rows.extra.size(); ++v)
                                mt.polygonLogicalAliases[rows.source(v)].push_back(v);
                        } else if (mt.isSplineDomain) {
                            if (const auto* sd = scene.splineData(eid)) mt.captureSplineRest(sd->cage);
                        }
                        if (!mt.isSplineDomain) {
                            if (const FrameValue* vids = tv.findKey("vertexIds"); vids && vids->kind == FrameValue::Kind::Array) {
                                mt.polygonVertexIds.reserve(vids->arrayVal.size());
                                for (const auto& iv : vids->arrayVal) {
                                    if (iv.kind == FrameValue::Kind::String) mt.polygonVertexIds.push_back(iv.strVal);
                                }
                            }
                        }
                        const FrameValue* paramsObj = tv.findKey("params");
                        if (const FrameValue* posesArr = tv.findKey("poses"); posesArr && posesArr->kind == FrameValue::Kind::Array) {
                            for (const auto& pv : posesArr->arrayVal) {
                                if (pv.kind != FrameValue::Kind::Object) continue;
                                MorphPose mp{};
                                if (const FrameValue* v = pv.findKey("id"); v && v->kind == FrameValue::Kind::String) mp.id = v->strVal;
                                if (const FrameValue* v = pv.findKey("name"); v && v->kind == FrameValue::Kind::String) mp.name = v->strVal;
                                if (const FrameValue* v = pv.findKey("weight")) mp.weight = v->asNumber(0.0);
                                else if (paramsObj && paramsObj->kind == FrameValue::Kind::Object && !mp.name.empty()) {
                                    if (const FrameValue* pw = paramsObj->findKey(mp.name)) mp.weight = pw->asNumber(0.0);
                                }
                                if (const FrameValue* v = pv.findKey("min")) mp.minWeight = v->asNumber(0.0);
                                if (const FrameValue* v = pv.findKey("max")) mp.maxWeight = v->asNumber(1.0);
                                if (!std::isfinite(mp.minWeight)) mp.minWeight = 0.0;
                                if (!std::isfinite(mp.maxWeight)) mp.maxWeight = 1.0;
                                if (!(mp.maxWeight > mp.minWeight)) {
                                    mp.minWeight = 0.0;
                                    mp.maxWeight = 1.0;
                                }
                                if (!std::isfinite(mp.weight)) mp.weight = mp.minWeight;
                                if (const FrameValue* v = pv.findKey("nativeCurves"); v && v->kind == FrameValue::Kind::Bool) mp.nativeCurves = v->boolVal;
                                if (const FrameValue* v = pv.findKey("interpolation"); v && v->kind == FrameValue::Kind::String) {
                                    if (v->strVal == "Arc") mp.interp = MorphInterp::Arc;
                                    else if (v->strVal == "Spline") mp.interp = MorphInterp::Spline;
                                }
                                auto decodeMorphFrame = [&](const FrameValue& frV, MorphRegionFrame& outF) {
                                    if (const FrameValue* axV = frV.findKey("axes"); axV && axV->kind == FrameValue::Kind::Array && axV->arrayVal.size() >= 3) {
                                        for (size_t ai = 0; ai < 3u; ++ai) {
                                            if (axV->arrayVal[ai].kind == FrameValue::Kind::String) outF.axes[ai] = axV->arrayVal[ai].strVal;
                                        }
                                    }
                                    if (const FrameValue* ancV = frV.findKey("anchor"); ancV && ancV->kind == FrameValue::Kind::Object) {
                                        if (const FrameValue* aIds = ancV->findKey("ids"); aIds && aIds->kind == FrameValue::Kind::Array) {
                                            for (const auto& aid : aIds->arrayVal) {
                                                if (aid.kind == FrameValue::Kind::String) outF.anchor.ids.push_back(aid.strVal);
                                            }
                                        }
                                        if (const FrameValue* aW = ancV->findKey("w"); aW && aW->kind == FrameValue::Kind::Array) {
                                            for (const auto& aw : aW->arrayVal) outF.anchor.w.push_back(aw.asNumber(0.0));
                                        }
                                        if (const FrameValue* aOff = ancV->findKey("offset"); aOff && aOff->kind == FrameValue::Kind::Array && aOff->arrayVal.size() >= 3) {
                                            outF.anchor.hasOffset = true;
                                            const f64 offScale = (outF.anchor.ids.size() <= 1u) ? mmToSceneScale : 1.0;
                                            outF.anchor.offset = {
                                                aOff->arrayVal[0].asNumber(0.0) * offScale,
                                                aOff->arrayVal[1].asNumber(0.0) * offScale,
                                                aOff->arrayVal[2].asNumber(0.0) * offScale,
                                            };
                                        }
                                    }
                                };
                                if (const FrameValue* keysVal = pv.findKey("keys")) {
                                    if (keysVal->kind == FrameValue::Kind::Array) {
                                        mp.hasKeysField = true;
                                        mp.keys.reserve(keysVal->arrayVal.size());
                                        for (const auto& kvItem : keysVal->arrayVal) {
                                            if (kvItem.kind != FrameValue::Kind::Object) continue;
                                            MorphKeyFrame kf{};
                                            if (const FrameValue* qv = kvItem.findKey("q")) kf.q = qv->asNumber(0.0);
                                            if (const FrameValue* si = kvItem.findKey("slopeIn")) { kf.hasSlopeIn = true; kf.slopeIn = si->asNumber(1.0); }
                                            if (const FrameValue* so = kvItem.findKey("slopeOut")) { kf.hasSlopeOut = true; kf.slopeOut = so->asNumber(1.0); }
                                            if (const FrameValue* regs = kvItem.findKey("regions"); regs && regs->kind == FrameValue::Kind::Array) {
                                                kf.regions.reserve(regs->arrayVal.size());
                                                for (const auto& rv : regs->arrayVal) {
                                                    if (rv.kind != FrameValue::Kind::Object) continue;
                                                    MorphRegionOp rop{};
                                                    if (const FrameValue* idsV = rv.findKey("ids"); idsV && idsV->kind == FrameValue::Kind::Array) {
                                                        rop.ids.reserve(idsV->arrayVal.size());
                                                        for (const auto& idV : idsV->arrayVal) {
                                                            if (idV.kind == FrameValue::Kind::String) {
                                                                if (!rop.supportKey.empty()) rop.supportKey.push_back('|');
                                                                rop.supportKey += idV.strVal;
                                                                rop.ids.push_back(idV.strVal);
                                                            }
                                                        }
                                                    }
                                                    if (const FrameValue* skV = rv.findKey("_key"); skV && skV->kind == FrameValue::Kind::String && !skV->strVal.empty()) {
                                                        rop.supportKey = skV->strVal;
                                                    }
                                                    if (const FrameValue* rfV = rv.findKey("referenceFrame"); rfV && rfV->kind == FrameValue::Kind::Bool) {
                                                        rop.referenceFrame = rfV->boolVal;
                                                    }
                                                    if (const FrameValue* frV = rv.findKey("frame"); frV && frV->kind == FrameValue::Kind::Object) {
                                                        decodeMorphFrame(*frV, rop.frame);
                                                    }
                                                    if (const FrameValue* rV = rv.findKey("r"); rV && rV->kind == FrameValue::Kind::Array && rV->arrayVal.size() >= 4) {
                                                        rop.r = {rV->arrayVal[0].asNumber(0.0), rV->arrayVal[1].asNumber(0.0),
                                                                 rV->arrayVal[2].asNumber(0.0), rV->arrayVal[3].asNumber(1.0)};
                                                    }
                                                    if (const FrameValue* tV = rv.findKey("t"); tV && tV->kind == FrameValue::Kind::Array && tV->arrayVal.size() >= 3) {
                                                        rop.t = {tV->arrayVal[0].asNumber(0.0), tV->arrayVal[1].asNumber(0.0), tV->arrayVal[2].asNumber(0.0)};
                                                    }
                                                    if (const FrameValue* sV = rv.findKey("s"); sV && sV->kind == FrameValue::Kind::Array && sV->arrayVal.size() >= 3) {
                                                        rop.s = {sV->arrayVal[0].asNumber(1.0), sV->arrayVal[1].asNumber(1.0), sV->arrayVal[2].asNumber(1.0)};
                                                    }
                                                    if (!rop.ids.empty()) kf.regions.push_back(std::move(rop));
                                                }
                                            }
                                            mp.keys.push_back(std::move(kf));
                                        }
                                    }
                                }
                                if (const FrameValue* cmv = pv.findKey("curveMeta"); cmv && cmv->kind == FrameValue::Kind::Object) {
                                    mp.curveMeta.reserve(cmv->objectVal.size());
                                    auto decodeAxisTriple = [](const FrameValue& v, f64 scale, bool& hasFlag, u8& mask, std::array<f64, 3>& arr) {
                                        hasFlag = true;
                                        mask = 0u;
                                        arr = {0.0, 0.0, 0.0};
                                        if (v.kind == FrameValue::Kind::Array) {
                                            for (size_t a = 0; a < 3u && a < v.arrayVal.size(); ++a) {
                                                if (v.arrayVal[a].kind == FrameValue::Kind::Int || v.arrayVal[a].kind == FrameValue::Kind::Double) {
                                                    const f64 num = v.arrayVal[a].asNumber(0.0) * scale;
                                                    if (std::isfinite(num)) {
                                                        arr[a] = num;
                                                        mask |= static_cast<u8>(1u << a);
                                                    }
                                                }
                                            }
                                        } else if (v.kind == FrameValue::Kind::Int || v.kind == FrameValue::Kind::Double) {
                                            const f64 num = v.asNumber(0.0) * scale;
                                            if (std::isfinite(num)) {
                                                arr = {num, num, num};
                                                mask = 7u;
                                            }
                                        }
                                    };
                                    for (const auto& [path, rowsV] : cmv->objectVal) {
                                        if (rowsV.kind != FrameValue::Kind::Array) continue;
                                        MorphCurveMetaEntry entry{};
                                        entry.path = path;
                                        entry.keys.reserve(rowsV.arrayVal.size());
                                        for (const auto& rowV : rowsV.arrayVal) {
                                            if (rowV.kind != FrameValue::Kind::Array || rowV.arrayVal.size() < 2u) continue;
                                            if (rowV.arrayVal[1].kind != FrameValue::Kind::Object) continue;
                                            MorphCurveKeyMeta km{};
                                            km.frame = static_cast<i32>(std::llround(rowV.arrayVal[0].asNumber(0.0)));
                                            const auto& ko = rowV.arrayVal[1];
                                            if (const FrameValue* av = ko.findKey("axes"); av && av->kind == FrameValue::Kind::Array) {
                                                km.hasAxes = true;
                                                for (const auto& ax : av->arrayVal) {
                                                    const i64 ai = static_cast<i64>(std::llround(ax.asNumber(-1.0)));
                                                    if (ai >= 0 && ai <= 2) km.axes.push_back(static_cast<u8>(ai));
                                                }
                                            }
                                            if (const FrameValue* iv = ko.findKey("interp"); iv && iv->kind == FrameValue::Kind::String) {
                                                km.hasInterp = true;
                                                km.interpSoft = (iv->strVal == "soft");
                                            }
                                            if (const FrameValue* mv = ko.findKey("modes"); mv && mv->kind == FrameValue::Kind::Array) {
                                                km.hasModes = true;
                                                for (size_t a = 0; a < 3u && a < mv->arrayVal.size(); ++a) {
                                                    km.modesSoft[a] = (mv->arrayVal[a].kind == FrameValue::Kind::String && mv->arrayVal[a].strVal == "soft");
                                                }
                                            }
                                            if (const FrameValue* auv = ko.findKey("auto"); auv && auv->kind == FrameValue::Kind::Array) {
                                                km.hasAuto = true;
                                                for (size_t a = 0; a < 3u && a < auv->arrayVal.size(); ++a) {
                                                    km.autoFlags[a] = (auv->arrayVal[a].kind == FrameValue::Kind::Bool && auv->arrayVal[a].boolVal);
                                                }
                                            }
                                            if (const FrameValue* v = ko.findKey("tin"))  decodeAxisTriple(*v, 1.0, km.hasTin, km.tinMask, km.tin);
                                            if (const FrameValue* v = ko.findKey("tout")) decodeAxisTriple(*v, 1.0, km.hasTout, km.toutMask, km.tout);
                                            if (const FrameValue* v = ko.findKey("hin"))  decodeAxisTriple(*v, mmToSceneScale, km.hasHin, km.hinMask, km.hin);
                                            if (const FrameValue* v = ko.findKey("hout")) decodeAxisTriple(*v, mmToSceneScale, km.hasHout, km.houtMask, km.hout);
                                            entry.keys.push_back(std::move(km));
                                        }
                                        mp.curveMeta.push_back(std::move(entry));
                                    }
                                }
                                if (const FrameValue* tgv = pv.findKey("transformGroups"); tgv && tgv->kind == FrameValue::Kind::Array) {
                                    mp.transformGroups.reserve(tgv->arrayVal.size());
                                    for (const auto& gV : tgv->arrayVal) {
                                        if (gV.kind != FrameValue::Kind::Object) continue;
                                        MorphTransformGroup grp{};
                                        if (const FrameValue* idsV = gV.findKey("ids"); idsV && idsV->kind == FrameValue::Kind::Array) {
                                            for (const auto& idV : idsV->arrayVal) {
                                                if (idV.kind == FrameValue::Kind::String) grp.ids.push_back(idV.strVal);
                                            }
                                        }
                                        if (const FrameValue* frV = gV.findKey("frame"); frV && frV->kind == FrameValue::Kind::Object) {
                                            decodeMorphFrame(*frV, grp.frame);
                                        }
                                        if (!grp.ids.empty()) mp.transformGroups.push_back(std::move(grp));
                                    }
                                }
                                if (const FrameValue* dArr = pv.findKey("deltas"); dArr && dArr->kind == FrameValue::Kind::Array) {
                                    for (const auto& row : dArr->arrayVal) {
                                        if (row.kind != FrameValue::Kind::Array || row.arrayVal.size() < 2) continue;
                                        u32 vi = 0;
                                        bool isHandleDelta = false;
                                        std::string handleKey;
                                        if (row.arrayVal[0].kind == FrameValue::Kind::Int) vi = static_cast<u32>(std::max<i64>(0, row.arrayVal[0].intVal));
                                        else if (row.arrayVal[0].kind == FrameValue::Kind::String && !row.arrayVal[0].strVal.empty()) {
                                            const std::string& idStr = row.arrayVal[0].strVal;
                                            if (idStr.rfind("ha:", 0) == 0 || idStr.rfind("hb:", 0) == 0 ||
                                                idStr.rfind("fi:", 0) == 0 || idStr.rfind("fo:", 0) == 0 ||
                                                idStr.rfind("h:", 0) == 0 || idStr.rfind("free:", 0) == 0) {
                                                isHandleDelta = true;
                                                handleKey = idStr;
                                            } else {
                                                std::string_view key = idStr;
                                                if (key.rfind("v:", 0) == 0) key.remove_prefix(2);
                                                bool matchedVert = false;
                                                if (!mt.isSplineDomain && !mt.polygonVertexIds.empty()) {
                                                    for (u32 k = 0; k < mt.polygonVertexIds.size(); ++k) {
                                                        if (mt.polygonVertexIds[k] == idStr || mt.polygonVertexIds[k] == key) {
                                                            vi = k;
                                                            matchedVert = true;
                                                            break;
                                                        }
                                                    }
                                                }
                                                for (u32 k = 0; !matchedVert && k < mt.restCage.vertices.size(); ++k) {
                                                    if (mt.restCage.vertices[k].id == key || mt.restCage.vertices[k].id == idStr) {
                                                        vi = k;
                                                        matchedVert = true;
                                                        break;
                                                    }
                                                }
                                                if (!matchedVert) {
                                                    size_t dig = 0;
                                                    while (dig < key.size() && !std::isdigit(static_cast<unsigned char>(key[dig]))) ++dig;
                                                    if (dig < key.size()) {
                                                        vi = static_cast<u32>(std::strtoul(std::string(key.substr(dig)).c_str(), nullptr, 10));
                                                        matchedVert = true;
                                                    }
                                                }
                                                if (!matchedVert) continue;
                                            }
                                        }
                                        const FrameValue& dv = row.arrayVal[1];
                                        if (dv.kind == FrameValue::Kind::Array && dv.arrayVal.size() >= 3) {
                                            const Vec3f delta{
                                                static_cast<f32>(dv.arrayVal[0].asNumber(0.0) * mmToSceneScale),
                                                static_cast<f32>(dv.arrayVal[1].asNumber(0.0) * mmToSceneScale),
                                                static_cast<f32>(dv.arrayVal[2].asNumber(0.0) * mmToSceneScale)
                                            };
                                            if (isHandleDelta) {
                                                mp.handleDeltas.emplace_back(std::move(handleKey), delta);
                                            } else if (!mt.isSplineDomain && vi < mt.polygonLogicalAliases.size()) {
                                                // Shading may reorder and split a logical source
                                                // vertex. Every alias must receive the same delta.
                                                for (u32 alias : mt.polygonLogicalAliases[vi]) mp.deltas.push_back({alias, delta});
                                            } else if (mt.isSplineDomain) {
                                                mp.deltas.push_back({vi, delta});
                                            }
                                        }
                                    }
                                }
                                if (!mt.activePoseId.empty() && mp.id == mt.activePoseId) {
                                    mt.activePoseIndex = static_cast<u32>(mt.poses.size());
                                }
                                mt.poses.push_back(std::move(mp));
                            }
                        }
                    } else if (kv->strVal == "curvature") {
                        CurvatureTag ct{};
                        if (const FrameValue* pv = tv.findKey("params"); pv && pv->kind == FrameValue::Kind::Object) {
                            if (const FrameValue* mv = pv->findKey("mode"); mv && mv->kind == FrameValue::Kind::String) {
                                ct.mode = (mv->strVal == "Gaussian") ? CurvatureMode::Gaussian : CurvatureMode::Bend;
                            }
                            if (const FrameValue* sv = pv->findKey("smooth")) {
                                if (!CurvatureTag::validDistance(sv->asNumber(-1), mmToSceneScale)) return false;
                                ct.smooth = sv->asNumber() * mmToSceneScale;
                            }
                            if (const FrameValue* rv = pv->findKey("retopology"); rv && rv->kind == FrameValue::Kind::Bool) ct.retopology = rv->boolVal;
                            if (const FrameValue* av = pv->findKey("angle")) {
                                ct.angleDeg = av->asNumber(-1);
                                if (!CurvatureTag::validAngle(ct.angleDeg)) return false;
                            }
                            if (const FrameValue* dv = pv->findKey("deviation")) {
                                if (!CurvatureTag::validDistance(dv->asNumber(-1), mmToSceneScale)) return false;
                                ct.deviation = dv->asNumber() * mmToSceneScale;
                            }
                        }
                        // Prefer canonical binary bitmask stored at address(t.uid, K::faces) (index.html:40697!)
                        bool loadedBinaryMask = false;
                        if (const FrameValue* uv = tv.findKey("uid"); uv && uv->kind == FrameValue::Kind::String) {
                            if (auto tg = Guid128::fromHex(uv->strVal)) {
                                if (auto mit = obj.curvatureTagMasks.find(*tg); mit != obj.curvatureTagMasks.end() && !mit->second.empty()) {
                                    const auto& bits = mit->second;
                                    for (size_t bi = 0; bi < bits.size(); ++bi) {
                                        if (bits[bi] == 0) continue;
                                        for (u32 b = 0; b < 8u; ++b) {
                                            if ((bits[bi] >> b) & 1u) ct.maskedFaces.push_back(static_cast<u32>(bi * 8u + b));
                                        }
                                    }
                                    loadedBinaryMask = true;
                                }
                            }
                        }
                        if (!loadedBinaryMask) {
                            if (const FrameValue* mf = tv.findKey("maskedFaces"); mf && mf->kind == FrameValue::Kind::Array) {
                                for (const auto& fv : mf->arrayVal) {
                                    ct.maskedFaces.push_back(static_cast<u32>(std::max<i64>(0, std::llround(fv.asNumber(0.0)))));
                                }
                            }
                        }
                        scene.addCurvatureTag(eid, std::move(ct));
                    } else if (kv->strVal == "quad_patch") {
                        u32 cells = 64u;
                        if (const FrameValue* pv = tv.findKey("params"); pv && pv->kind == FrameValue::Kind::Object) {
                            if (const FrameValue* cv = pv->findKey("cells")) {
                                const f64 value = cv->asNumber(-1.0);
                                if (!cad::QuadSplinePatchParams::validTarget(value)) return false;
                                cells = static_cast<u32>(value);
                            }
                        }
                        auto& qt = scene.ensureQuadPatchTag(eid);
                        qt.cells = cells;
                    }
                }
            }
            if (const FrameValue* phVal = obj.parameters->findKey("physics"); phVal && phVal->kind == FrameValue::Kind::Object) {
                auto& pt = scene.ensurePhysicsTag(eid);
                if (const FrameValue* v = phVal->findKey("version")) pt.version = static_cast<u32>(std::max<i64>(1, std::llround(v->asNumber(1.0))));
                if (const FrameValue* v = phVal->findKey("enabled"); v && v->kind == FrameValue::Kind::Bool) pt.enabled = v->boolVal;
                if (const FrameValue* v = phVal->findKey("damping")) {
                    pt.damping = std::clamp(v->asNumber(pt.damping), 0.0, 1.0);
                }
                if (const FrameValue* v = phVal->findKey("defaultMass")) pt.vertexMass = v->asNumber(pt.vertexMass);
                if (const FrameValue* v = phVal->findKey("substeps")) pt.iterations = static_cast<u32>(v->asNumber(pt.iterations));
                else if (const FrameValue* v2 = phVal->findKey("iterations")) pt.iterations = static_cast<u32>(v2->asNumber(6.0));
                if (const FrameValue* v = phVal->findKey("stiffness")) pt.stretchStiff = v->asNumber(pt.stretchStiff);
                else if (const FrameValue* v2 = phVal->findKey("stretchStiff")) pt.stretchStiff = v2->asNumber(pt.stretchStiff);
                if (const FrameValue* v = phVal->findKey("bendStiffness")) pt.bendStiff = v->asNumber(pt.bendStiff);
                else if (const FrameValue* v2 = phVal->findKey("bendStiff")) pt.bendStiff = v2->asNumber(pt.bendStiff);
                if (const FrameValue* v = phVal->findKey("followStiffness")) pt.followStiff = v->asNumber(pt.followStiff);
                else if (const FrameValue* v2 = phVal->findKey("followStiff")) pt.followStiff = v2->asNumber(pt.followStiff);
                if (const FrameValue* v = phVal->findKey("hasGroundY"); v && v->kind == FrameValue::Kind::Bool) pt.hasGroundY = v->boolVal;
                if (const FrameValue* v = phVal->findKey("groundY")) {
                    if (v->kind == FrameValue::Kind::Null || v->kind == FrameValue::Kind::Undefined) {
                        pt.hasGroundY = false;
                    } else {
                        pt.hasGroundY = true;
                        pt.groundY = v->asNumber(0.0) * mmToSceneScale;
                    }
                }
                if (const FrameValue* gv = phVal->findKey("gravity"); gv && gv->kind == FrameValue::Kind::Array && gv->arrayVal.size() >= 3) {
                    pt.gravity = {gv->arrayVal[0].asNumber(0.0) * mmToSceneScale,
                                  gv->arrayVal[1].asNumber(-9810.0) * mmToSceneScale,
                                  gv->arrayVal[2].asNumber(0.0) * mmToSceneScale};
                }
                if (const FrameValue* mm = phVal->findKey("masses"); mm && mm->kind == FrameValue::Kind::Object) {
                    pt.namedMasses.clear();
                    for (const auto& [vid, mval] : mm->objectVal) {
                        pt.namedMasses.push_back({vid, mval.asNumber(pt.vertexMass)});
                    }
                }
                if (const FrameValue* mv = phVal->findKey("vertexMasses"); mv && mv->kind == FrameValue::Kind::Array) {
                    pt.vertexMasses.clear();
                    for (const auto& m : mv->arrayVal) pt.vertexMasses.push_back(m.asNumber(1.0));
                }
                if (const FrameValue* cv = phVal->findKey("colliders"); cv && cv->kind == FrameValue::Kind::Array) {
                    pt.colliders.clear();
                    pt.colliderEntityGuids.clear();
                    for (const auto& c : cv->arrayVal) {
                        if (c.kind == FrameValue::Kind::String) {
                            if (auto g = Guid128::fromHex(c.strVal)) pt.colliderEntityGuids.push_back(*g);
                        } else if (auto col = physicsCollider(c, mmToSceneScale * 1000.0)) {
                            pt.colliders.push_back(*col);
                        }
                    }
                }
                if (const FrameValue* ce = phVal->findKey("colliderEntities"); ce && ce->kind == FrameValue::Kind::Array) {
                    for (const auto& c : ce->arrayVal) {
                        if (c.kind == FrameValue::Kind::String) {
                            if (auto g = Guid128::fromHex(c.strVal)) pt.colliderEntityGuids.push_back(*g);
                        }
                    }
                }
            }
            if (const FrameValue* nsVal = obj.parameters->findKey("namedSurfaces"); nsVal && nsVal->kind == FrameValue::Kind::Object) {
                std::vector<NamedSurfaceDef> defs;
                for (const auto& [sName, sObj] : nsVal->objectVal) {
                    if (sName.empty() || sObj.kind != FrameValue::Kind::Object) continue;
                    NamedSurfaceDef def{};
                    def.name = sName;
                    if (const FrameValue* cArr = sObj.findKey("cells"); cArr && cArr->kind == FrameValue::Kind::Array) {
                        for (const auto& c : cArr->arrayVal) def.cellIndices.push_back(static_cast<u32>(std::max<i64>(0, std::llround(c.asNumber(0.0)))));
                    }
                    if (const FrameValue* kArr = sObj.findKey("cellKeys"); kArr && kArr->kind == FrameValue::Kind::Array) {
                        for (const auto& k : kArr->arrayVal) if (k.kind == FrameValue::Kind::String) def.cellKeys.push_back(k.strVal);
                    }
                    defs.push_back(std::move(def));
                }
                if (!defs.empty()) scene.setNamedSurfaces(eid, std::move(defs));
            }
            if (const FrameValue* cmVal = obj.parameters->findKey("cellMasks"); cmVal && cmVal->kind == FrameValue::Kind::Array) {
                std::vector<MaterialFaceTag> mTags;
                if (const auto* existing = scene.materialTags(eid)) mTags = *existing;
                std::unordered_set<size_t> pairedTags;
                for (const auto& entry : cmVal->arrayVal) {
                    if (entry.kind != FrameValue::Kind::Object) continue;
                    const FrameValue* mHex = entry.findKey("material");
                    if (!mHex || mHex->kind != FrameValue::Kind::String) continue;
                    auto mg = Guid128::fromHex(mHex->strVal);
                    if (!mg) continue;
                    auto mit = matIdByGuid.find(*mg);
                    if (mit == matIdByGuid.end()) continue;
                    Guid128 explicitTagUid{};
                    if (const FrameValue* tv = entry.findKey("tagUid"); tv && tv->kind == FrameValue::Kind::String) {
                        if (auto tg = Guid128::fromHex(tv->strVal)) explicitTagUid = *tg;
                    }
                    bool cellOnly = false;
                    if (const FrameValue* co = entry.findKey("cellOnly"); co && co->kind == FrameValue::Kind::Bool) {
                        cellOnly = co->boolVal;
                    }
                    MaterialFaceTag tag{};
                    tag.tagUid = explicitTagUid;
                    tag.materialId = mit->second;
                    if (const FrameValue* cells = entry.findKey("cells"); cells && cells->kind == FrameValue::Kind::Array) {
                        for (const auto& c : cells->arrayVal) tag.cellIndices.push_back(static_cast<u32>(std::max<i64>(0, std::llround(c.asNumber(0.0)))));
                    }
                    if (const FrameValue* cks = entry.findKey("cellKeys"); cks && cks->kind == FrameValue::Kind::Array) {
                        for (const auto& k : cks->arrayVal) if (k.kind == FrameValue::Kind::String) tag.cellKeys.push_back(k.strVal);
                    }
                    if (const FrameValue* sv = entry.findKey("surface"); sv && sv->kind == FrameValue::Kind::String) {
                        tag.surfaceName = sv->strVal;
                    }
                    if (const FrameValue* svs = entry.findKey("surfaces"); svs && svs->kind == FrameValue::Kind::Array) {
                        for (const auto& s : svs->arrayVal) if (s.kind == FrameValue::Kind::String) tag.surfaceNames.push_back(s.strVal);
                    }
                    if (!tag.cellIndices.empty() || !tag.cellKeys.empty() || !tag.surfaceName.empty() || !tag.surfaceNames.empty()) {
                        size_t matchedIdx = mTags.size();
                        if (explicitTagUid.isValid()) {
                            for (size_t ti = 0; ti < mTags.size(); ++ti) {
                                if (!pairedTags.contains(ti) && mTags[ti].tagUid == explicitTagUid && mTags[ti].materialId == tag.materialId) {
                                    matchedIdx = ti;
                                    break;
                                }
                            }
                        }
                        if (matchedIdx == mTags.size()) {
                            for (size_t ti = 0; ti < mTags.size(); ++ti) {
                                if (pairedTags.contains(ti) || mTags[ti].materialId != tag.materialId || mTags[ti].faceIndices.empty()) continue;
                                matchedIdx = ti;
                                break;
                            }
                        }
                        if (matchedIdx < mTags.size()) {
                            mTags[matchedIdx].cellIndices  = std::move(tag.cellIndices);
                            mTags[matchedIdx].cellKeys     = std::move(tag.cellKeys);
                            mTags[matchedIdx].surfaceName  = std::move(tag.surfaceName);
                            mTags[matchedIdx].surfaceNames = std::move(tag.surfaceNames);
                            if (cellOnly) {
                                mTags[matchedIdx].faceIndices.clear();
                                mTags[matchedIdx].authoredFaceMaskBytes = 0u;
                            }
                            pairedTags.insert(matchedIdx);
                        } else {
                            mTags.push_back(std::move(tag));
                        }
                    }
                }
                if (!mTags.empty()) scene.setMaterialTags(eid, std::move(mTags));
            }
            if (const FrameValue* adVal = obj.parameters->findKey("authorData"); adVal && adVal->kind == FrameValue::Kind::Object) {
                if (merge) scene.authorData().restoreEnvelope(desc.guid, std::move(author.objects.at(obj.id)));
                else importAuthorDataEnvelope(*adVal, desc.guid, scene);
            }
            // Canonical web per-object parameters.animation (`[[path, framePackTrack], ...]`)
            // Preserves full Bezier tangents (tin/hin/tout/hout), per-axis modes (soft/hard/step) and auto flags!
            if (const FrameValue* animArr = obj.parameters->findKey("animation"); animArr && animArr->kind == FrameValue::Kind::Array) {
                auto parseInterpStr = [](std::string_view s) -> InterpMode {
                    if (s == "hard" || s == "linear") return InterpMode::Linear;
                    if (s == "step" || s == "discrete") return InterpMode::Step;
                    return InterpMode::CubicBezier;
                };
                auto readAxisNum = [](const FrameValue* fv, size_t axis, f64& out) -> bool {
                    if (!fv) return false;
                    if (fv->kind == FrameValue::Kind::Array) {
                        if (axis < fv->arrayVal.size() && fv->arrayVal[axis].kind != FrameValue::Kind::Null) {
                            out = fv->arrayVal[axis].asNumber(0.0);
                            return true;
                        }
                        return false;
                    }
                    if (fv->kind == FrameValue::Kind::Double || fv->kind == FrameValue::Kind::Int) {
                        out = fv->asNumber(0.0);
                        return true;
                    }
                    return false;
                };
                auto readAxisBool = [](const FrameValue* fv, size_t axis, bool defVal) -> bool {
                    if (!fv) return defVal;
                    if (fv->kind == FrameValue::Kind::Array) {
                        if (axis < fv->arrayVal.size() && fv->arrayVal[axis].kind == FrameValue::Kind::Bool) {
                            return fv->arrayVal[axis].boolVal;
                        }
                        return defVal;
                    }
                    if (fv->kind == FrameValue::Kind::Bool) return fv->boolVal;
                    return defVal;
                };
                auto readAxisInterp = [&](const FrameValue& kd, size_t axis) -> InterpMode {
                    if (const FrameValue* modes = kd.findKey("modes"); modes && modes->kind == FrameValue::Kind::Array &&
                        axis < modes->arrayVal.size() && modes->arrayVal[axis].kind == FrameValue::Kind::String) {
                        return parseInterpStr(modes->arrayVal[axis].strVal);
                    }
                    if (const FrameValue* iv = kd.findKey("interp"); iv && iv->kind == FrameValue::Kind::String) {
                        return parseInterpStr(iv->strVal);
                    }
                    return InterpMode::CubicBezier;
                };
                auto populateKeyTangents = [&](Keyframe& kf, const FrameValue& kd, size_t axis, f64 valScale) {
                    kf.interp = readAxisInterp(kd, axis);
                    const FrameValue* autoV = kd.findKey("auto");
                    const FrameValue* tinV  = kd.findKey("tin");
                    const FrameValue* hinV  = kd.findKey("hin");
                    const FrameValue* toutV = kd.findKey("tout");
                    const FrameValue* houtV = kd.findKey("hout");
                    f64 tin = 0.0, hin = 0.0, tout = 0.0, hout = 0.0;
                    const bool hasTin  = readAxisNum(tinV,  axis, tin);
                    const bool hasHin  = readAxisNum(hinV,  axis, hin);
                    const bool hasTout = readAxisNum(toutV, axis, tout);
                    const bool hasHout = readAxisNum(houtV, axis, hout);
                    const bool hasAnyExplicit = hasTin || hasHin || hasTout || hasHout;
                    kf.autoTangent = readAxisBool(autoV, axis, !hasAnyExplicit);
                    if (hasTin || hasHin) {
                        kf.hasInTangent = true;
                        kf.inTangent = {-std::max(0.0, hasTin ? tin : 0.0), (hasHin ? hin : 0.0) * valScale};
                    }
                    if (hasTout || hasHout) {
                        kf.hasOutTangent = true;
                        kf.outTangent = {std::max(0.0, hasTout ? tout : 0.0), (hasHout ? hout : 0.0) * valScale};
                    }
                };
                auto upsertTrack = [&](AnimationTrack&& tr) {
                    if (tr.keys.empty()) return;
                    std::sort(tr.keys.begin(), tr.keys.end(), [](const Keyframe& a, const Keyframe& b) { return a.frame < b.frame; });
                    tr.recomputeAutoTangents(); // Preserves all keys with autoTangent == false verbatim!
                    auto& existing = scene.animation().tracksMut();
                    for (auto& et : existing) {
                        if (et.targetGuid == tr.targetGuid && et.channel == tr.channel && et.propertyPath == tr.propertyPath) {
                            et = std::move(tr);
                            return;
                        }
                    }
                    existing.push_back(std::move(tr));
                };

                for (const auto& row : animArr->arrayVal) {
                    if (row.kind != FrameValue::Kind::Array || row.arrayVal.size() < 2) continue;
                    if (row.arrayVal[0].kind != FrameValue::Kind::String || row.arrayVal[1].kind != FrameValue::Kind::Object) continue;
                    const std::string& path = row.arrayVal[0].strVal;
                    const FrameValue& trObj = row.arrayVal[1];
                    const FrameValue* kArr  = trObj.findKey("keys");
                    if (!kArr || kArr->kind != FrameValue::Kind::Array || kArr->arrayVal.empty()) continue;
                    auto addVec3Tracks = [&](AnimChannelKind c0, AnimChannelKind c1, AnimChannelKind c2, f64 valScale) {
                        const AnimChannelKind chs[3] = {c0, c1, c2};
                        AnimationTrack trs[3]{};
                        for (int a = 0; a < 3; ++a) {
                            trs[a].targetGuid = desc.guid;
                            trs[a].channel = chs[a];
                        }
                        auto isFiniteNum = [](const FrameValue& v) -> bool {
                            return v.kind == FrameValue::Kind::Int ||
                                   (v.kind == FrameValue::Kind::Double && std::isfinite(v.dblVal));
                        };
                        for (const auto& kv : kArr->arrayVal) {
                            if (kv.kind != FrameValue::Kind::Array || kv.arrayVal.size() < 2) continue;
                            if (!isFiniteNum(kv.arrayVal[0])) continue;
                            const f64 f = kv.arrayVal[0].asNumber(0.0);
                            const FrameValue& kd = kv.arrayVal[1];
                            if (kd.kind != FrameValue::Kind::Object) continue;
                            const FrameValue* vv = kd.findKey("v");
                            if (vv && vv->kind == FrameValue::Kind::Array && vv->arrayVal.size() >= 3) {
                                bool axisEnabled[3] = {true, true, true};
                                if (const FrameValue* axVal = kd.findKey("axes"); axVal && axVal->kind == FrameValue::Kind::Array) {
                                    axisEnabled[0] = axisEnabled[1] = axisEnabled[2] = false;
                                    for (const auto& av : axVal->arrayVal) {
                                        const i64 ai = static_cast<i64>(std::llround(av.asNumber(-1.0)));
                                        if (ai >= 0 && ai < 3) axisEnabled[ai] = true;
                                    }
                                }
                                for (size_t a = 0; a < 3; ++a) {
                                    if (!axisEnabled[a] || !isFiniteNum(vv->arrayVal[a])) continue;
                                    Keyframe kf{};
                                    kf.frame = f;
                                    kf.value = vv->arrayVal[a].asNumber(0.0) * valScale;
                                    if (!std::isfinite(kf.value)) continue;
                                    populateKeyTangents(kf, kd, a, valScale);
                                    trs[a].keys.push_back(kf);
                                }
                            }
                        }
                        for (int a = 0; a < 3; ++a) upsertTrack(std::move(trs[a]));
                    };
                    if (path == "position")      addVec3Tracks(AnimChannelKind::PosX, AnimChannelKind::PosY, AnimChannelKind::PosZ, mmToSceneScale * 1000.0);
                    else if (path == "rotation") addVec3Tracks(AnimChannelKind::RotX, AnimChannelKind::RotY, AnimChannelKind::RotZ, 1.0);
                    else if (path == "scale")    addVec3Tracks(AnimChannelKind::SclX, AnimChannelKind::SclY, AnimChannelKind::SclZ, 1.0);
                    else {
                        const FrameValue* dimensions = trObj.findKey("dimensions");
                        const FrameValue* base = trObj.findKey("base");
                        if ((dimensions && dimensions->asNumber(1.0) > 1.0) ||
                            (base && base->kind == FrameValue::Kind::Array)) continue;
                        AnimationTrack tr{};
                        tr.targetGuid   = desc.guid;
                        f64 valScale    = 1.0;
                        if (path == "param:intensity" && desc.kind == EntityKind::Light) {
                            tr.channel = AnimChannelKind::LightIntensity;
                        } else if (path == "param:offset" && desc.kind == EntityKind::Extrude) {
                            tr.channel = AnimChannelKind::ExtrudeDepth;
                            valScale = mmToSceneScale;
                        } else {
                            tr.channel      = AnimChannelKind::CustomProperty;
                            tr.propertyPath = path;
                            if (!previousMorphUid.empty()) tr.rebindTag(previousMorphUid, scene.morphTag(eid)->uid);
                        }
                        auto isFiniteNum = [](const FrameValue& v) -> bool {
                            return v.kind == FrameValue::Kind::Int ||
                                   (v.kind == FrameValue::Kind::Double && std::isfinite(v.dblVal));
                        };
                        for (const auto& kv : kArr->arrayVal) {
                            if (kv.kind != FrameValue::Kind::Array || kv.arrayVal.size() < 2) continue;
                            if (!isFiniteNum(kv.arrayVal[0])) continue;
                            const f64 f = kv.arrayVal[0].asNumber(0.0);
                            const FrameValue& kd = kv.arrayVal[1];
                            if (kd.kind != FrameValue::Kind::Object) continue;
                            if (const FrameValue* vv = kd.findKey("v"); vv && isFiniteNum(*vv)) {
                                Keyframe kf{};
                                kf.frame = f;
                                kf.value = vv->asNumber(0.0) * valScale;
                                if (!std::isfinite(kf.value)) continue;
                                populateKeyTangents(kf, kd, 0u, valScale);
                                tr.keys.push_back(kf);
                            }
                        }
                        upsertTrack(std::move(tr));
                    }
                }
            }
            // Preserve unrecognized per-object parameters (e.g. plugin, pluginRecords, fileMount, fillet) & non-native tags verbatim (BUG-C017)
            {
                FrameValue opaqueObj{};
                opaqueObj.kind = FrameValue::Kind::Object;
                auto isNativeParamKey = [&](std::string_view k) -> bool {
                    return k == "version" || k == "library" || k == "patchUV" || k == "cellMasks" ||
                           k == "creaseAngle" || k == "tags" || k == "physics" || k == "authorData" ||
                           k == "animation" || k == "lightKind" || k == "emptyMesh" ||
                           (k == "fillet" && desc.kind == EntityKind::Extrude);
                };
                for (const auto& [pk, pv] : obj.parameters->objectVal) {
                    if (!isNativeParamKey(pk)) {
                        opaqueObj.objectVal.push_back({pk, pv});
                    }
                }
                if (const FrameValue* animation = obj.parameters->findKey("animation"); animation && animation->kind == FrameValue::Kind::Array) {
                    FrameValue retained{}; retained.kind = FrameValue::Kind::Array;
                    for (const auto& row : animation->arrayVal) {
                        if (row.kind != FrameValue::Kind::Array || row.arrayVal.size() < 2 || row.arrayVal[0].kind != FrameValue::Kind::String) continue;
                        const std::string& path = row.arrayVal[0].strVal;
                        if (path == "position" || path == "rotation" || path == "scale") continue;
                        const FrameValue* dims = row.arrayVal[1].findKey("dimensions");
                        const FrameValue* base = row.arrayVal[1].findKey("base");
                        if ((dims && dims->asNumber(1.0) > 1.0) || (base && base->kind == FrameValue::Kind::Array)) retained.arrayVal.push_back(row);
                    }
                    if (!retained.arrayVal.empty()) opaqueObj.objectVal.push_back({"animation", std::move(retained)});
                }
                if (const FrameValue* tagsArr = obj.parameters->findKey("tags"); tagsArr && tagsArr->kind == FrameValue::Kind::Array) {
                    FrameValue extraTags{};
                    extraTags.kind = FrameValue::Kind::Array;
                    for (const auto& tv : tagsArr->arrayVal) {
                        if (tv.kind != FrameValue::Kind::Object) continue;
                        const FrameValue* kv = tv.findKey("kind");
                        if (kv && kv->kind == FrameValue::Kind::String &&
                            (kv->strVal == "morph" || kv->strVal == "curvature" || kv->strVal == "quad_patch")) {
                            // Keep source identities/order and metadata absent
                            // from native runtime tags, without duplicating pose
                            // deltas or the complete reference cage.
                            FrameValue metadata{}; metadata.kind = FrameValue::Kind::Object;
                            for (const auto& [key, value] : tv.objectVal) {
                                if (key == "poses" || key == "reference" || key == "domain" || key == "active" || key == "params" || key == "mask") continue;
                                metadata.objectVal.emplace_back(key, value);
                            }
                            extraTags.arrayVal.push_back(std::move(metadata));
                            continue;
                        }
                        extraTags.arrayVal.push_back(tv);
                    }
                    if (!extraTags.arrayVal.empty()) {
                        opaqueObj.objectVal.push_back({"tags", std::move(extraTags)});
                    }
                }
                if (!opaqueObj.objectVal.empty()) {
                    std::vector<u8> opaqueBytes;
                    if (encodeFrameValue(opaqueObj, opaqueBytes)) {
                        scene.setOpaqueObjectParams(eid, std::move(opaqueBytes));
                    }
                }
            }
        }

        {
            FrameValue wrapper{}; wrapper.kind = FrameValue::Kind::Object;
            FrameValue opaque{}; opaque.kind = FrameValue::Kind::Object;
            if (const auto* bytes = scene.opaqueObjectParams(eid)) decodeFrameValue(*bytes, opaque);
            FrameValue layout{}; layout.kind = FrameValue::Kind::Object;
            if (obj.uvTagUid.isValid()) {
                FrameValue uid{}; uid.kind = FrameValue::Kind::String; uid.strVal = obj.uvTagUid.toHex();
                layout.objectVal.emplace_back("uvTag", std::move(uid));
            }
            if (baseMatId == kInvalidU32 && desc.kind != EntityKind::Group && desc.kind != EntityKind::Light &&
                desc.kind != EntityKind::Camera && desc.kind != EntityKind::Target) {
                // An imported unbound owner has no authored material. Retain
                // that distinction from a native color-only owner until its
                // appearance is actually edited.
                const u64 appearance = (static_cast<u64>(desc.colorRgba8) << 32) |
                                       (static_cast<u64>(desc.roughness8) << 16) |
                                       (static_cast<u64>(desc.metallic8) << 8) | desc.matType;
                FrameValue value{}; value.kind = FrameValue::Kind::String; value.strVal = std::to_string(appearance);
                layout.objectVal.emplace_back("unboundAppearance", std::move(value));
            }
            if (needPointAliases && meshIdx < outMeshes.size() && outMeshes[meshIdx].sourceRows.count)
                importedPointMeshes.emplace(desc.guid, meshIdx);
            if (!layout.objectVal.empty() || !opaque.objectVal.empty()) {
                wrapper.objectVal.emplace_back(std::string(kImportLayout), std::move(layout));
                wrapper.objectVal.emplace_back(std::string(kOpaqueAuthoring), std::move(opaque));
                std::vector<u8> bytes;
                if (encodeFrameValue(wrapper, bytes)) scene.setOpaqueObjectParams(eid, std::move(bytes));
            }
        }
        if (!desc.parent.isValid()) outResult.rootEntities.push_back(eid);
        if (merge) mergeCreatedEntities.push_back(eid);
        ++outResult.importedEntities;
        if (meshIdx == kInvalidU32) ++outResult.skippedEmptyNodes;
    }

    // 1. On HASH Merge with colliding GUIDs, remap internal cross-entity references
    // (Target, Instance, Cloner and SplinePhysics colliders) before cycle breaking.
    // AuthorData references already used the same object map at admission.
    if (merge && !mergeCreatedEntities.empty()) {
        auto remapMergedGuid = [&](Guid128& g) -> bool {
            if (!g.isValid()) return false;
            auto it = entityByGuid.find(g);
            if (it == entityByGuid.end() || !scene.isAlive(it->second)) return false;
            const Guid128 mapped = scene.guids()[scene.toDense(it->second)];
            if (mapped == g) return false;
            g = mapped;
            return true;
        };
        for (EntityId eid : mergeCreatedEntities) {
            if (!scene.isAlive(eid)) continue;
            if (const auto* tp = scene.targetParams(eid)) {
                TargetParams next = *tp;
                if (remapMergedGuid(next.targetGuid)) scene.setTargetParams(eid, next, false);
            }
            if (const auto* ip = scene.instanceParams(eid)) {
                InstanceParams next = *ip;
                if (remapMergedGuid(next.sourceGuid)) scene.setInstanceParams(eid, next, false);
            }
            if (const auto* cp = scene.clonerParams(eid)) {
                ClonerParams next = *cp;
                if (remapMergedGuid(next.targetGuid)) scene.setClonerParams(eid, next, false);
            }
            if (auto* pt = scene.physicsTag(eid)) {
                for (Guid128& cg : pt->colliderEntityGuids) remapMergedGuid(cg);
            }
        }
    }

    // 2. Deterministic incremental cycle breaker (C50-02, C-108 / C53-01):
    // Temporarily detach all imported Instance/Target links and re-attach one by one
    // in deterministic authored order so an unrelated cycle elsewhere in the file NEVER
    // wipes innocent valid Targets or Instances!
    {
        std::vector<std::pair<EntityId, Guid128>> pendingInstances;
        std::vector<std::pair<EntityId, Guid128>> pendingTargets;
        for (size_t oi : order) {
            auto it = entityByGuid.find(doc.objects[oi].id);
            if (it == entityByGuid.end() || !scene.isAlive(it->second)) continue;
            const EntityId eid = it->second;
            const u32 sl = scene.toDense(eid);
            if (scene.kinds()[sl] == EntityKind::Instance) {
                if (const auto* ip = scene.instanceParams(eid); ip && ip->sourceGuid.isValid()) {
                    pendingInstances.emplace_back(eid, ip->sourceGuid);
                    InstanceParams cleared = *ip;
                    cleared.sourceGuid = Guid128{};
                    scene.setInstanceParams(eid, cleared, false);
                }
            } else if (scene.kinds()[sl] == EntityKind::Target) {
                if (const auto* tp = scene.targetParams(eid); tp && tp->targetGuid.isValid()) {
                    pendingTargets.emplace_back(eid, tp->targetGuid);
                    TargetParams cleared = *tp;
                    cleared.targetGuid = Guid128{};
                    scene.setTargetParams(eid, cleared, false);
                }
            }
        }
        for (const auto& [eid, savedSrc] : pendingInstances) {
            const EntityId srcObj = scene.findByGuid(savedSrc);
            if (!srcObj.isValid() || scene.isInstanceLinkValid(eid, srcObj, scene.parentOf(eid))) {
                if (const auto* ip = scene.instanceParams(eid)) {
                    InstanceParams restored = *ip;
                    restored.sourceGuid = savedSrc;
                    scene.setInstanceParams(eid, restored, false);
                }
            }
        }
        for (const auto& [eid, savedTgt] : pendingTargets) {
            if (scene.validTargetGraph(eid, scene.parentOf(eid), savedTgt)) {
                if (const auto* tp = scene.targetParams(eid)) {
                    TargetParams restored = *tp;
                    restored.targetGuid = savedTgt;
                    scene.setTargetParams(eid, restored, false);
                }
            }
        }
    }

    if (merge && recordUndo && !mergeCreatedEntities.empty()) {
        for (EntityId eid : mergeCreatedEntities) {
            if (scene.isAlive(eid)) mergeHist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(eid)});
        }
    }

    scene.evaluateHierarchy(jobs);

    // Ensure spline-domain MorphTags attached to SplinePatch parents without inline `reference` capture their child Spline cage (BUG-P038)
    for (u32 slot = 0; slot < scene.count(); ++slot) {
        const EntityId eid = scene.entityIds()[slot];
        // Resolve named overrides once the complete parent/child graph is available,
        // including inspection and pin edits before the first simulation step.
        if (auto* pt = scene.physicsTag(eid); pt && !pt->initialized && !pt->namedMasses.empty()) {
            const auto source = scene.resolveSplineSource(eid);
            if (source.isValid()) {
                if (const auto* data = scene.splineData(source)) pt->syncNamedMasses(data->cage);
            }
        }
        MorphTag* mt = scene.morphTag(eid);
        if (!mt || !mt->isSplineDomain || !mt->restCage.vertices.empty()) continue;
        for (EntityId ch : scene.childrenOf(eid)) {
            if (const auto* sd = scene.splineData(ch); sd && !sd->cage.vertices.empty()) {
                mt->captureSplineRest(sd->cage);
                break;
            }
        }
    }

    // Evaluate ALL parametric CAD solids, splines, plants, Extrude/Lathe/Sweep/SplinePatch/Boolean/Unite!
    if (scene.hasCadGenerators()) {
        std::vector<u32> rebuilt;
        if (scene.evaluateCadGenerators(outMeshes, rebuilt)) {
            outResult.importedMeshes += static_cast<u32>(rebuilt.size());
        }
        // Count live evaluated SplinePatch owners & re-apply K::faces material masks if present on SplinePatch objects
        for (const HashObject& obj : doc.objects) {
            auto eit = entityByGuid.find(obj.id);
            if (eit == entityByGuid.end()) continue;
            const u32 slot = scene.toDense(eit->second);
            if (slot >= scene.count()) continue;
            const u32 mi = scene.meshIndices()[slot];
            if (mi < outMeshes.size() && !outMeshes[mi].indices.empty()) {
                if (obj.projection.size() == 12 && !outMeshes[mi].hasCustomUvProjection) {
                    Mat4d projM = unpackFrameMatrix12(obj.projection);
                    for (int c = 0; c < 4; ++c) {
                        projM.m[c * 4 + 0] *= mmToSceneScale;
                        projM.m[c * 4 + 1] *= mmToSceneScale;
                        projM.m[c * 4 + 2] *= mmToSceneScale;
                    }
                    outMeshes[mi].uvProjectionMatrix    = projM;
                    outMeshes[mi].hasCustomUvProjection = true;
                }
                if (scene.kinds()[slot] == EntityKind::SplinePatch) {
                    ++outResult.evaluatedSplines;
                    if (outMeshes[mi].triMaterialIds.empty() && !obj.materialTags.empty()) {
                        u32 bMat = scene.materialIds()[slot];
                        if (!applyMaterialMasksToMesh(outMeshes[mi], obj.materialTags, bMat)) return false;
                    }
                }
            }
        }
    }

    // On HASH Merge, append incoming documentation with remapped "Object: <32-hex>" GUIDs (index.html:17780)
    // and import incoming PLA pointTracks with remapped target GUIDs (C20-03b).
    if (merge && doc.globalParameters.has_value() && doc.globalParameters->kind == FrameValue::Kind::Object) {
        if (const FrameValue* docVal = doc.globalParameters->findKey("documentation");
            docVal && docVal->kind == FrameValue::Kind::String && !SceneDocStore::isWhitespaceOnly(docVal->strVal)) {
            mergeDocBefore.emplace(scene.documentation().text());
            if (!scene.documentation().mergeDocumentation(docVal->strVal, [&](Guid128 id) -> std::optional<Guid128> {
                const auto it = entityByGuid.find(id);
                if (it == entityByGuid.end() || !scene.isAlive(it->second)) return {};
                return scene.guids()[scene.toDense(it->second)];
            })) return false;
        }
        if (const FrameValue* ptArr = doc.globalParameters->findKey("pointTracks");
            ptArr && ptArr->kind == FrameValue::Kind::Array) {
            for (const auto& pv : ptArr->arrayVal) {
                if (pv.kind != FrameValue::Kind::Object) continue;
                const FrameValue* gVal = pv.findKey("target");
                const FrameValue* kArr = pv.findKey("keys");
                if (!gVal || gVal->kind != FrameValue::Kind::String || !kArr || kArr->kind != FrameValue::Kind::Array) continue;
                auto tg = Guid128::fromHex(gVal->strVal);
                if (!tg) continue;
                Guid128 resolvedTarget = *tg;
                if (auto eit = entityByGuid.find(*tg); eit != entityByGuid.end() && scene.isAlive(eit->second)) {
                    resolvedTarget = scene.guids()[scene.toDense(eit->second)];
                }
                PointDeformTrack pt{};
                pt.targetGuid = resolvedTarget;
                if (const FrameValue* sv = pv.findKey("isSpline"); sv && sv->kind == FrameValue::Kind::Bool) pt.isSpline = sv->boolVal;
                for (const auto& kv : kArr->arrayVal) {
                    if (kv.kind != FrameValue::Kind::Object) continue;
                    PointDeformKey pk{};
                    if (const FrameValue* v = kv.findKey("frame")) pk.frame = v->asNumber(0.0);
                    if (const FrameValue* v = kv.findKey("interp")) pk.interp = static_cast<InterpMode>(std::clamp<i64>(std::llround(v->asNumber(1.0)), 0ll, 2ll));
                    if (const FrameValue* pArr2 = kv.findKey("positions"); pArr2 && pArr2->kind == FrameValue::Kind::Array) {
                        const size_t n3 = pArr2->arrayVal.size() / 3;
                        pk.positions.resize(n3);
                        for (size_t i = 0; i < n3; ++i) {
                            pk.positions[i] = {
                                static_cast<f32>(pArr2->arrayVal[i * 3 + 0].asNumber(0.0) * mmToSceneScale),
                                static_cast<f32>(pArr2->arrayVal[i * 3 + 1].asNumber(0.0) * mmToSceneScale),
                                static_cast<f32>(pArr2->arrayVal[i * 3 + 2].asNumber(0.0) * mmToSceneScale),
                            };
                        }
                    }
                    if (!pk.positions.empty()) pt.keys.push_back(std::move(pk));
                }
                if (!pt.keys.empty()) scene.animation().pointTracksMut().push_back(std::move(pt));
            }
        }
    }

    // Restore Scene Documentation, Shading Mode (9 modes), Fields, Programs, Root AuthorData, Timeline & Animation tracks
    if (!merge && doc.globalParameters.has_value() && doc.globalParameters->kind == FrameValue::Kind::Object) {
        if (const FrameValue* smVal = doc.globalParameters->findKey("shadingMode")) {
            if (smVal->kind == FrameValue::Kind::String) {
                const std::string_view name = smVal->strVal == "wire" ? "wireframe" : std::string_view(smVal->strVal);
                for (u8 i = 0; i < 9; ++i) if (name == editor::shadingName(i)) {
                    scene.setSavedShadingMode(i);
                    break;
                }
            } else {
                scene.setSavedShadingMode(static_cast<u8>(std::clamp<i64>(std::llround(smVal->asNumber(2.0)), 0ll, 8ll)));
            }
        }
        if (const FrameValue* docVal = doc.globalParameters->findKey("documentation"); docVal && docVal->kind == FrameValue::Kind::String) {
            scene.documentation().loadFromHash(docVal->strVal);
        }
        if (const FrameValue* fArr = doc.globalParameters->findKey("fields"); fArr && fArr->kind == FrameValue::Kind::Array) {
            for (const auto& fv : fArr->arrayVal) {
                if (fv.kind != FrameValue::Kind::Object) continue;
                Guid128 owner{};
                if (const FrameValue* ov = fv.findKey("owner"); ov && ov->kind == FrameValue::Kind::String && !ov->strVal.empty()) {
                    if (auto g = Guid128::fromHex(ov->strVal)) owner = *g;
                }
                FrameFieldEntry fe{};
                if (const FrameValue* v = fv.findKey("name"); v && v->kind == FrameValue::Kind::String) fe.name = v->strVal;
                if (const FrameValue* v = fv.findKey("kind"); v && v->kind == FrameValue::Kind::String) fe.kind = v->strVal;
                if (const FrameValue* v = fv.findKey("numVal")) fe.numVal = v->asNumber(0.0);
                if (const FrameValue* v = fv.findKey("boolVal"); v && v->kind == FrameValue::Kind::Bool) fe.boolVal = v->boolVal;
                if (const FrameValue* v = fv.findKey("strVal"); v && v->kind == FrameValue::Kind::String) fe.strVal = v->strVal;
                if (!fe.name.empty()) scene.fields().write(owner, std::move(fe));
            }
        }
        if (const FrameValue* pArr = doc.globalParameters->findKey("programs"); pArr && pArr->kind == FrameValue::Kind::Array) {
            for (const auto& pv : pArr->arrayVal) {
                if (pv.kind != FrameValue::Kind::Object) continue;
                SceneControlProgram prog{};
                if (const FrameValue* v = pv.findKey("id"); v && v->kind == FrameValue::Kind::String) prog.id = v->strVal;
                if (const FrameValue* v = pv.findKey("title"); v && v->kind == FrameValue::Kind::String) prog.title = v->strVal;
                if (const FrameValue* v = pv.findKey("source"); v && v->kind == FrameValue::Kind::String) prog.source = v->strVal;
                if (const FrameValue* v = pv.findKey("enabled"); v && v->kind == FrameValue::Kind::Bool) prog.enabled = v->boolVal;
                if (const FrameValue* wArr = pv.findKey("widgets"); wArr && wArr->kind == FrameValue::Kind::Array) {
                    for (const auto& wv : wArr->arrayVal) {
                        if (wv.kind != FrameValue::Kind::Object) continue;
                        SceneControlWidget w{};
                        if (const FrameValue* v = wv.findKey("id"); v && v->kind == FrameValue::Kind::String) w.id = v->strVal;
                        if (const FrameValue* v = wv.findKey("label"); v && v->kind == FrameValue::Kind::String) w.label = v->strVal;
                        if (const FrameValue* v = wv.findKey("kind"); v && v->kind == FrameValue::Kind::String) w.kind = v->strVal;
                        if (const FrameValue* v = wv.findKey("min")) w.minVal = v->asNumber(0.0);
                        if (const FrameValue* v = wv.findKey("max")) w.maxVal = v->asNumber(100.0);
                        if (const FrameValue* v = wv.findKey("step")) w.step = v->asNumber(1.0);
                        if (const FrameValue* v = wv.findKey("value")) w.value = v->asNumber(0.0);
                        if (const FrameValue* v = wv.findKey("boolVal"); v && v->kind == FrameValue::Kind::Bool) w.boolVal = v->boolVal;
                        if (const FrameValue* v = wv.findKey("target"); v && v->kind == FrameValue::Kind::String) w.targetEntity = v->strVal;
                        if (const FrameValue* v = wv.findKey("property"); v && v->kind == FrameValue::Kind::String) w.propertyPath = v->strVal;
                        if (const FrameValue* v = wv.findKey("command"); v && v->kind == FrameValue::Kind::String) w.command = v->strVal;
                        if (const FrameValue* v = wv.findKey("formula"); v && v->kind == FrameValue::Kind::String) w.formula = v->strVal;
                        prog.widgets.push_back(std::move(w));
                    }
                }
                if (const FrameValue* fArr = pv.findKey("formulas"); fArr && fArr->kind == FrameValue::Kind::Array) {
                    for (const auto& fv : fArr->arrayVal) {
                        if (fv.kind != FrameValue::Kind::Object) continue;
                        SceneControlFormula sf{};
                        if (const FrameValue* v = fv.findKey("target"); v && v->kind == FrameValue::Kind::String) sf.targetEntity = v->strVal;
                        if (const FrameValue* v = fv.findKey("property"); v && v->kind == FrameValue::Kind::String) sf.propertyPath = v->strVal;
                        if (const FrameValue* v = fv.findKey("expression"); v && v->kind == FrameValue::Kind::String) sf.expression = v->strVal;
                        if (!sf.targetEntity.empty() || !sf.propertyPath.empty() || !sf.expression.empty()) {
                            prog.formulas.push_back(std::move(sf));
                        }
                    }
                }
                if (!prog.id.empty()) scene.programs().set(std::move(prog));
            }
        }
        // Canonical web global.materials material animation tracks (index.html:47513, 62289).
        // Supports BOTH canonical 3-tuples ["mat:<hex>", path, trackObj] AND legacy 2-tuples ["<hex>", [[path, trackObj], ...]].
        if (const FrameValue* matAnims = doc.globalParameters->findKey("materials"); matAnims && matAnims->kind == FrameValue::Kind::Array) {
            auto importMatTrack = [&](Guid128 mg, const std::string& pStr, const FrameValue& trackObj) {
                if (trackObj.kind != FrameValue::Kind::Object) return;
                std::string prop = pStr;
                if (prop.rfind("material:", 0) == 0) prop.erase(0, 9);
                else if (prop.rfind("mat.", 0) == 0) prop.erase(0, 4);
                AnimChannelKind ch = AnimChannelKind::CustomProperty;
                std::string path;
                if (prop == "h") ch = AnimChannelKind::MatHue;
                else if (prop == "rough") ch = AnimChannelKind::MatRough;
                else if (prop == "metal") ch = AnimChannelKind::MatMetal;
                else if (prop == "opac") ch = AnimChannelKind::MatOpac;
                else path = "mat." + prop;
                const FrameValue* kArr = trackObj.findKey("keys");
                if (!kArr || kArr->kind != FrameValue::Kind::Array) return;
                AnimationTrack tr{};
                tr.targetGuid = mg;
                tr.channel = ch;
                tr.propertyPath = path;
                auto isFiniteNum = [](const FrameValue& v) -> bool {
                    return v.kind == FrameValue::Kind::Int ||
                           (v.kind == FrameValue::Kind::Double && std::isfinite(v.dblVal));
                };
                for (const auto& kPair : kArr->arrayVal) {
                    if (kPair.kind != FrameValue::Kind::Array || kPair.arrayVal.size() < 2) continue;
                    if (!isFiniteNum(kPair.arrayVal[0])) continue;
                    if (kPair.arrayVal[1].kind != FrameValue::Kind::Object) continue;
                    const FrameValue& ko = kPair.arrayVal[1];
                    const FrameValue* v = ko.findKey("v");
                    if (v && !isFiniteNum(*v)) continue;
                    Keyframe kf{};
                    kf.frame = kPair.arrayVal[0].asNumber(0.0);
                    if (v) kf.value = v->asNumber(0.0);
                    if (const FrameValue* iv = ko.findKey("interp"); iv && iv->kind == FrameValue::Kind::String) {
                        if (iv->strVal == "hard" || iv->strVal == "linear") kf.interp = InterpMode::Linear;
                        else if (iv->strVal == "step") kf.interp = InterpMode::Step;
                        else kf.interp = InterpMode::CubicBezier;
                    }
                    if (const FrameValue* av = ko.findKey("auto"); av && av->kind == FrameValue::Kind::Bool) kf.autoTangent = av->boolVal;
                    if (const FrameValue* tin = ko.findKey("tin")) {
                        kf.inTangent.x = -std::max(0.0, tin->asNumber(0.0));
                        kf.hasInTangent = true;
                    }
                    if (const FrameValue* hin = ko.findKey("hin")) {
                        kf.inTangent.y = hin->asNumber(0.0);
                        kf.hasInTangent = true;
                    }
                    if (const FrameValue* tout = ko.findKey("tout")) {
                        kf.outTangent.x = std::max(0.0, tout->asNumber(0.0));
                        kf.hasOutTangent = true;
                    }
                    if (const FrameValue* hout = ko.findKey("hout")) {
                        kf.outTangent.y = hout->asNumber(0.0);
                        kf.hasOutTangent = true;
                    }
                    tr.keys.push_back(kf);
                }
                if (!tr.keys.empty()) {
                    tr.recomputeAutoTangents();
                    auto& existing = scene.animation().tracksMut();
                    for (auto& et : existing) {
                        if (et.targetGuid == tr.targetGuid && et.channel == tr.channel && et.propertyPath == tr.propertyPath) {
                            et = std::move(tr);
                            return;
                        }
                    }
                    existing.push_back(std::move(tr));
                }
            };
            for (const auto& row : matAnims->arrayVal) {
                if (row.kind != FrameValue::Kind::Array || row.arrayVal.size() < 2) continue;
                if (row.arrayVal[0].kind != FrameValue::Kind::String) continue;
                std::string matHex = row.arrayVal[0].strVal;
                if (matHex.rfind("mat:", 0) == 0) matHex.erase(0, 4);
                const auto mgOpt = Guid128::fromHex(matHex);
                if (!mgOpt.has_value()) continue;
                if (row.arrayVal.size() >= 3 && row.arrayVal[1].kind == FrameValue::Kind::String &&
                    row.arrayVal[2].kind == FrameValue::Kind::Object) {
                    importMatTrack(*mgOpt, row.arrayVal[1].strVal, row.arrayVal[2]);
                } else if (row.arrayVal[1].kind == FrameValue::Kind::Array) {
                    for (const auto& pair : row.arrayVal[1].arrayVal) {
                        if (pair.kind != FrameValue::Kind::Array || pair.arrayVal.size() < 2) continue;
                        if (pair.arrayVal[0].kind != FrameValue::Kind::String || pair.arrayVal[1].kind != FrameValue::Kind::Object) continue;
                        importMatTrack(*mgOpt, pair.arrayVal[0].strVal, pair.arrayVal[1]);
                    }
                }
            }
        }
        // Canonical web global.frame & global.total (index.html:40689)
        if (const FrameValue* fv = doc.globalParameters->findKey("frame")) {
            const f64 frame = fv->asNumber(-1.0);
            if (!std::isfinite(frame) || frame != std::trunc(frame) || frame < 0.0 || frame > TimelineState::maxExactFrame) return false;
            scene.animation().timeline().currentFrame = frame;
        }
        if (const FrameValue* tv = doc.globalParameters->findKey("total")) {
            const f64 total = tv->asNumber(-1.0);
            if (!std::isfinite(total) || total != std::trunc(total) || total < 1.0 || total > TimelineState::maxExactFrame) return false;
            scene.animation().timeline().endFrame = total;
        }
        if (tlVal) {
            auto& tl = scene.animation().timeline();
            if (rate) tl.fps = rate->asNumber();
            if (const FrameValue* v = tlVal->findKey("startFrame"))   tl.startFrame   = v->asNumber(0.0);
            if (const FrameValue* v = tlVal->findKey("endFrame"))     tl.endFrame     = std::max(tl.startFrame, v->asNumber(240.0));
            if (const FrameValue* v = tlVal->findKey("currentFrame")) tl.currentFrame = std::clamp(v->asNumber(0.0), tl.startFrame, tl.endFrame);
            if (!(std::abs(tl.startFrame) <= TimelineState::maxExactFrame && std::abs(tl.endFrame) <= TimelineState::maxExactFrame &&
                  std::abs(tl.currentFrame) <= TimelineState::maxExactFrame)) return false;
            if (const FrameValue* v = tlVal->findKey("loop"); v && v->kind == FrameValue::Kind::Bool) tl.loop = v->boolVal;
        }
        if (const FrameValue* trArr = doc.globalParameters->findKey("tracks"); trArr && trArr->kind == FrameValue::Kind::Array) {
            std::vector<AnimationTrack> parsedTracks;
            for (const auto& tv : trArr->arrayVal) {
                if (tv.kind != FrameValue::Kind::Object) continue;
                const FrameValue* gVal = tv.findKey("target");
                const FrameValue* cVal = tv.findKey("channel");
                const FrameValue* kArr = tv.findKey("keys");
                if (!gVal || gVal->kind != FrameValue::Kind::String || !cVal || !kArr || kArr->kind != FrameValue::Kind::Array) continue;
                const auto tgOpt = Guid128::fromHex(gVal->strVal);
                if (!tgOpt.has_value()) continue;
                const Guid128 tg = *tgOpt;
                const auto ch = static_cast<AnimChannelKind>(std::clamp<i64>(static_cast<i64>(std::llround(cVal->asNumber(0.0))), 0, 15));
                AnimationTrack tr{};
                tr.targetGuid = tg;
                tr.channel    = ch;
                if (const FrameValue* pp = tv.findKey("propertyPath"); pp && pp->kind == FrameValue::Kind::String) {
                    tr.propertyPath = pp->strVal;
                }
                for (const auto& kv : kArr->arrayVal) {
                    if (kv.kind != FrameValue::Kind::Array || kv.arrayVal.size() < 3) continue;
                    Keyframe kf{};
                    kf.frame  = kv.arrayVal[0].asNumber(0.0);
                    kf.value  = kv.arrayVal[1].asNumber(0.0);
                    kf.interp = static_cast<InterpMode>(std::clamp<i64>(static_cast<i64>(std::llround(kv.arrayVal[2].asNumber(0.0))), 0, 2));
                    if (kv.arrayVal.size() >= 8) {
                        kf.inTangent   = {kv.arrayVal[3].asNumber(-5.0), kv.arrayVal[4].asNumber(0.0)};
                        kf.outTangent  = {kv.arrayVal[5].asNumber( 5.0), kv.arrayVal[6].asNumber(0.0)};
                        kf.autoTangent = (kv.arrayVal[7].asNumber(1.0) > 0.5);
                        if (kv.arrayVal.size() >= 10) {
                            kf.hasInTangent  = (kv.arrayVal[8].asNumber(0.0) > 0.5);
                            kf.hasOutTangent = (kv.arrayVal[9].asNumber(0.0) > 0.5);
                        } else if (!kf.autoTangent) {
                            kf.hasInTangent  = true;
                            kf.hasOutTangent = true;
                        }
                    }
                    tr.keys.push_back(kf);
                }
                if (!tr.keys.empty()) {
                    tr.recomputeAutoTangents();
                    parsedTracks.push_back(std::move(tr));
                }
            }
            // Merge supplemental global.tracks into existing per-object & material tracks
            // without wiping tracks when global.tracks is empty or omits Web tracks (C-21 / C9-09b).
            auto& existingTracks = scene.animation().tracksMut();
            for (auto& tr : parsedTracks) {
                bool replaced = false;
                for (auto& et : existingTracks) {
                    if (et.targetGuid == tr.targetGuid &&
                        et.channel == tr.channel &&
                        et.propertyPath == tr.propertyPath) {
                        et = std::move(tr);
                        replaced = true;
                        break;
                    }
                }
                if (!replaced) existingTracks.push_back(std::move(tr));
            }
        }
        if (const FrameValue* ptArr = doc.globalParameters->findKey("pointTracks"); ptArr && ptArr->kind == FrameValue::Kind::Array) {
            for (const auto& pv : ptArr->arrayVal) {
                if (pv.kind != FrameValue::Kind::Object) continue;
                const FrameValue* gVal = pv.findKey("target");
                const FrameValue* kArr = pv.findKey("keys");
                if (!gVal || gVal->kind != FrameValue::Kind::String || !kArr || kArr->kind != FrameValue::Kind::Array) continue;
                auto tg = Guid128::fromHex(gVal->strVal);
                if (!tg) continue;
                PointDeformTrack pt{};
                pt.targetGuid = *tg;
                if (const FrameValue* sv = pv.findKey("isSpline"); sv && sv->kind == FrameValue::Kind::Bool) pt.isSpline = sv->boolVal;
                for (const auto& kv : kArr->arrayVal) {
                    if (kv.kind != FrameValue::Kind::Object) continue;
                    PointDeformKey pk{};
                    if (const FrameValue* v = kv.findKey("frame")) pk.frame = v->asNumber(0.0);
                    if (const FrameValue* v = kv.findKey("interp")) pk.interp = static_cast<InterpMode>(std::clamp<i64>(std::llround(v->asNumber(1.0)), 0ll, 2ll));
                    if (const FrameValue* pArr2 = kv.findKey("positions"); pArr2 && pArr2->kind == FrameValue::Kind::Array) {
                        const size_t n3 = pArr2->arrayVal.size() / 3;
                        pk.positions.resize(n3);
                        for (size_t i = 0; i < n3; ++i) {
                            pk.positions[i] = {
                                static_cast<f32>(pArr2->arrayVal[i * 3 + 0].asNumber(0.0) * mmToSceneScale),
                                static_cast<f32>(pArr2->arrayVal[i * 3 + 1].asNumber(0.0) * mmToSceneScale),
                                static_cast<f32>(pArr2->arrayVal[i * 3 + 2].asNumber(0.0) * mmToSceneScale),
                            };
                        }
                    }
                    if (!pk.positions.empty()) pt.keys.push_back(std::move(pk));
                }
                if (!pt.keys.empty()) scene.animation().pointTracksMut().push_back(std::move(pt));
            }
        }
    }
    if (!merge && doc.globalParameters) {
        if (const auto* data = doc.globalParameters->findKey("authorData"))
            importAuthorDataEnvelope(*data, K::zero, scene);
    }
    // Restore exact shading-alias -> logical-vertex provenance for creased PLA meshes (C20-02b)
    // without proximity welding.
    if (!importedPointMeshes.empty()) {
        for (const auto& pt : scene.animation().pointTracks()) {
            if (pt.isSpline || pt.keys.empty()) continue;
            const auto it = importedPointMeshes.find(pt.targetGuid);
            if (it == importedPointMeshes.end()) continue;
            const auto& cm = outMeshes[it->second];
            const auto& rows = cm.sourceRows;
            if (rows.count != pt.keys.front().positions.size() || rows.count + rows.extra.size() != cm.positions.size()) continue;
            std::vector<u32> aliases(cm.positions.size());
            for (u32 v = 0; v < aliases.size(); ++v) aliases[v] = rows.source(v);
            scene.animation().bindPointDeformAliases(pt.targetGuid, it->second, rows.count,
                                                     std::move(aliases), cm.indices, cm.provenanceId);
        }
    }
    if (scene.animation().hasTracks()) {
        scene.animation().evaluateIntoScene(scene, scene.animation().timeline().currentFrame);
        scene.animation().evaluatePointDeforms(scene, outMeshes, scene.animation().timeline().currentFrame);
        scene.evaluateHierarchy(jobs);
    }

    if (merge) author.publishRoot(scene, recordUndo ? &mergeHist : nullptr);

    // Commit ONE complete Undo entry covering merged textures, materials, entities, animations, PLA & docs (C-31).
    if (merge && recordUndo) {
        std::vector<HistoryOp> prefixOps;
        std::vector<TextureAssetRecord> addedTexRecords;
        addedTexRecords.reserve(mergeAddedTextureUids.size());
        for (const Guid128& tu : mergeAddedTextureUids) {
            const u32 ti = scene.findTextureAssetByGuid(tu);
            if (ti < scene.textureAssets().size()) addedTexRecords.push_back(scene.textureAssets()[ti]);
        }
        const auto mergeAnimAfter     = scene.animation().tracks();
        const auto mergePointAfter    = scene.animation().pointTracks();
        const auto mergeTimelineAfter = scene.animation().timeline();
        const auto& mergeDocAfter = scene.documentation().text();
        const bool animChanged = (mergeAnimAfter.size() != mergeAnimBefore.size()) ||
                                 (mergePointAfter.size() != mergePointBefore.size()) ||
                                 (mergeTimelineAfter.startFrame != mergeTimelineBefore.startFrame) ||
                                 (mergeTimelineAfter.endFrame != mergeTimelineBefore.endFrame) ||
                                 (mergeTimelineAfter.currentFrame != mergeTimelineBefore.currentFrame);
        const bool docChanged = mergeDocBefore && mergeDocAfter != *mergeDocBefore;
        if (!addedTexRecords.empty() || animChanged || docChanged) {
            HistoryCustomOp auxOp{};
            u64 approx = 256u + (docChanged ? mergeDocBefore->size() + mergeDocAfter.size() : 0u);
            for (const auto& tr : addedTexRecords) approx += sizeof(TextureAssetRecord) + tr.path.size() + tr.encodedBytes.size();
            approx += (mergeAnimBefore.size() + mergeAnimAfter.size()) * 256u;
            approx += (mergePointBefore.size() + mergePointAfter.size()) * 512u;
            auxOp.approxBytes = approx;
            std::vector<Guid128> texUids = mergeAddedTextureUids;
            // Preserve edits from the independent Doc window. Both callbacks share one charged pair.
            struct DocChange {
                std::string before, after;
                bool detached = false;

                void replay(SceneDocStore& doc, bool undo) {
                    if (detached) return;
                    if (doc.text() != (undo ? after : before)) {
                        detached = true;
                        return;
                    }
                    doc.setText(undo ? before : after, false);
                }
            };
            const auto docs = docChanged ? std::make_shared<DocChange>(*mergeDocBefore, mergeDocAfter) : nullptr;
            auxOp.sceneUndoFn = [texUids = std::move(texUids), animChanged, mergeAnimBefore, mergePointBefore,
                                 mergeTimelineBefore, docs](SceneStore& self) {
                for (auto it = texUids.rbegin(); it != texUids.rend(); ++it) {
                    self.removeTextureAssetByGuid(*it);
                }
                if (animChanged) {
                    const f64 liveFrame = self.animation().timeline().currentFrame;
                    self.animation().tracksMut()      = mergeAnimBefore;
                    self.animation().pointTracksMut() = mergePointBefore;
                    self.animation().timeline()       = mergeTimelineBefore;
                    self.animation().timeline().currentFrame = liveFrame;
                }
                if (docs) docs->replay(self.documentation(), true);
            };
            auxOp.sceneRedoFn = [addedTexRecords = std::move(addedTexRecords), animChanged, mergeAnimAfter,
                                 mergePointAfter, mergeTimelineAfter, docs](SceneStore& self) {
                for (const auto& rec : addedTexRecords) {
                    if (self.findTextureAssetByGuid(rec.uid) == kInvalidU32) {
                        self.addTextureAsset(rec);
                    }
                }
                if (animChanged) {
                    const f64 liveFrame = self.animation().timeline().currentFrame;
                    self.animation().tracksMut()      = mergeAnimAfter;
                    self.animation().pointTracksMut() = mergePointAfter;
                    self.animation().timeline()       = mergeTimelineAfter;
                    self.animation().timeline().currentFrame = liveFrame;
                }
                if (docs) docs->replay(self.documentation(), false);
            };
            prefixOps.push_back(std::move(auxOp));
        }
        for (const Guid128& mu : mergeAddedMaterialUids) {
            const u32 mi = scene.findMaterialByGuid(mu);
            if (mi < scene.materials().size()) {
                prefixOps.push_back(HistoryMaterialOp{mi, true, MaterialRecord{}, scene.materials()[mi]});
            }
        }
        if (!prefixOps.empty()) {
            mergeHist.ops.insert(mergeHist.ops.begin(),
                                 std::make_move_iterator(prefixOps.begin()),
                                 std::make_move_iterator(prefixOps.end()));
        }
        if (!mergeHist.ops.empty()) {
            transferRows.publish(scene, outResult.rootEntities, mergeHist);
            scene.commitHistory(std::move(mergeHist));
        }
    }
    mergeCommitted = true;

    if (!merge && doc.camera.size() >= 6) {
        if (doc.camera.size() == 27u) {
            for (u8 vi = 0u; vi < 4u; ++vi) {
                const u8 ws = static_cast<u8>(std::clamp<i64>(std::llround(doc.camera[23u + vi]), 0, 8));
                scene.setSavedViewShading(vi, editor::shadingSavedCode(ws));
            }
            scene.setSavedShadingMode(scene.savedViewShading(scene.savedActiveViewIndex()));
            if (outCamera) {
                u8 webShade0 = 255u;
                outResult.importedCamera = outCamera->fromHashCameraArray(doc.camera, mmToSceneScale, &webShade0);
            }
        } else {
            u8 webShade0 = 255u;
            if (outCamera) {
                outResult.importedCamera = outCamera->fromHashCameraArray(doc.camera, mmToSceneScale, &webShade0);
            }
            if (webShade0 <= 8u) {
                scene.setSavedShadingMode(editor::shadingSavedCode(webShade0));
            }
        }
    }

    for (u32 i = 0; i < scene.count(); ++i) {
        if (scene.meshIndices()[i] == kInvalidU32) continue;
        const auto& ls = scene.localSpheres()[i];
        const Mat4d& w = scene.worldTransforms()[i];
        const Vec3d wc = w.transformPoint({ls.x, ls.y, ls.z});
        const f32 r = static_cast<f32>(static_cast<f64>(ls.r) * w.maxAxisScale());
        outResult.worldBounds.expand(Vec3f{static_cast<f32>(wc.x) - r, static_cast<f32>(wc.y) - r, static_cast<f32>(wc.z) - r});
        outResult.worldBounds.expand(Vec3f{static_cast<f32>(wc.x) + r, static_cast<f32>(wc.y) + r, static_cast<f32>(wc.z) + r});
    }
    return true;
}

} // namespace

bool importHashToScene(const HashDocument& doc,
                       SceneStore& scene,
                       std::vector<CanonicalMesh>& outMeshes,
                       JobSystem& jobs,
                       HashImportResult& outResult,
                       f64 mmToSceneScale,
                       ViewportCamera* outCamera) {
    return importHashToSceneImpl(doc, scene, outMeshes, jobs, outResult, mmToSceneScale, false, false, outCamera);
}

bool mergeHashToScene(const HashDocument& doc,
                      SceneStore& scene,
                      std::vector<CanonicalMesh>& meshes,
                      JobSystem& jobs,
                      HashImportResult& outResult,
                      f64 mmToSceneScale,
                      bool recordUndo) {
    return importHashToSceneImpl(doc, scene, meshes, jobs, outResult, mmToSceneScale, true, recordUndo, nullptr);
}

std::optional<PhysicsCollider> physicsCollider(const FrameValue& row, f64 scaleMm) {
    const auto* type = row.findKey("type");
    const auto* radius = row.findKey("radius");
    if (!type || !radius || !(radius->asNumber() > 0.0)) return {};
    const auto point = [&](std::string_view name, Vec3d& out) {
        const auto* p = row.findKey(name);
        if (!p || p->arrayVal.size() != 3) return false;
        const auto& xyz = p->arrayVal;
        constexpr f64 invalid = std::numeric_limits<f64>::quiet_NaN();
        out = Vec3d{xyz[0].asNumber(invalid), xyz[1].asNumber(invalid), xyz[2].asNumber(invalid)} * scaleMm;
        return std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z);
    };
    PhysicsCollider result{};
    result.radiusMm = radius->asNumber() * scaleMm;
    if (!(result.radiusMm > 0.0) || !std::isfinite(result.radiusMm)) return {};
    if (type->strVal == "capsule" && point("a", result.aMm) && point("b", result.bMm))
        result.kind = PhysicsCollider::Kind::Capsule;
    else if (type->strVal == "sphere" && point("center", result.aMm))
        result.kind = PhysicsCollider::Kind::Sphere;
    else return {};
    return result;
}

FrameValue physicsConfig(const SceneStore& scene, EntityId owner, const SplinePhysicsTag& tag, f64 sceneToMmScale) {
    auto makeDbl = [](f64 v) { FrameValue fv{}; fv.kind = FrameValue::Kind::Double; fv.dblVal = v; return fv; };
    auto makeStr = [](std::string s) { FrameValue fv{}; fv.kind = FrameValue::Kind::String; fv.strVal = std::move(s); return fv; };
    auto makeBool = [](bool b) { FrameValue fv{}; fv.kind = FrameValue::Kind::Bool; fv.boolVal = b; return fv; };
    FrameValue ph{}; ph.kind = FrameValue::Kind::Object;
    FrameValue verV{}; verV.kind = FrameValue::Kind::Int; verV.intVal = static_cast<i64>(std::max<u32>(1u, tag.version));
    FrameValue subV{}; subV.kind = FrameValue::Kind::Int; subV.intVal = static_cast<i64>(tag.iterations);
    ph.objectVal.push_back({"version", std::move(verV)});
    ph.objectVal.push_back({"enabled", makeBool(tag.enabled)});
    ph.objectVal.push_back({"defaultMass", makeDbl(tag.vertexMass)});
    ph.objectVal.push_back({"damping", makeDbl(tag.damping)});
    ph.objectVal.push_back({"stiffness", makeDbl(tag.stretchStiff)});
    ph.objectVal.push_back({"bendStiffness", makeDbl(tag.bendStiff)});
    ph.objectVal.push_back({"followStiffness", makeDbl(tag.followStiff)});
    ph.objectVal.push_back({"substeps", std::move(subV)});
    if (tag.hasGroundY) {
        ph.objectVal.push_back({"groundY", makeDbl(tag.groundY * sceneToMmScale)});
    } else {
        FrameValue nullV{}; nullV.kind = FrameValue::Kind::Null;
        ph.objectVal.push_back({"groundY", std::move(nullV)});
    }
    FrameValue gv{}; gv.kind = FrameValue::Kind::Array;
    gv.arrayVal.push_back(makeDbl(tag.gravity.x * sceneToMmScale));
    gv.arrayVal.push_back(makeDbl(tag.gravity.y * sceneToMmScale));
    gv.arrayVal.push_back(makeDbl(tag.gravity.z * sceneToMmScale));
    ph.objectVal.push_back({"gravity", std::move(gv)});
    FrameValue massesObj{}; massesObj.kind = FrameValue::Kind::Object;
    if (!tag.namedMasses.empty()) {
        for (const auto& [vid, m] : tag.namedMasses) {
            massesObj.objectVal.push_back({vid, makeDbl(m)});
        }
    } else if (!tag.vertexMasses.empty()) {
        const SplineCageData* cg = nullptr;
        if (const auto* sdOwn = scene.splineData(owner); sdOwn && !sdOwn->cage.vertices.empty()) cg = &sdOwn->cage;
        else {
            for (EntityId ch : scene.childrenOf(owner)) {
                if (const auto* sdCh = scene.splineData(ch); sdCh && !sdCh->cage.vertices.empty()) { cg = &sdCh->cage; break; }
            }
        }
        for (size_t vi = 0; vi < tag.vertexMasses.size(); ++vi) {
            const std::string vid = (cg && vi < cg->vertices.size() && !cg->vertices[vi].id.empty())
                                        ? cg->vertices[vi].id
                                        : ("v" + std::to_string(vi));
            massesObj.objectVal.push_back({vid, makeDbl(tag.vertexMasses[vi])});
        }
    }
    ph.objectVal.push_back({"masses", std::move(massesObj)});
    // Canonical Web HASH physics.colliders contains analytic {type:"sphere"|"capsule"} objects in mm
    const f64 scaleMm = sceneToMmScale * .001;
    FrameValue cv{}; cv.kind = FrameValue::Kind::Array;
    for (const auto& col : tag.colliders) {
        FrameValue co{}; co.kind = FrameValue::Kind::Object;
        if (col.kind == PhysicsCollider::Kind::Sphere) {
            co.objectVal.push_back({"type", makeStr("sphere")});
            FrameValue ctr{}; ctr.kind = FrameValue::Kind::Array;
            ctr.arrayVal.push_back(makeDbl(col.aMm.x * scaleMm));
            ctr.arrayVal.push_back(makeDbl(col.aMm.y * scaleMm));
            ctr.arrayVal.push_back(makeDbl(col.aMm.z * scaleMm));
            co.objectVal.push_back({"center", std::move(ctr)});
        } else {
            co.objectVal.push_back({"type", makeStr("capsule")});
            FrameValue av{}; av.kind = FrameValue::Kind::Array;
            av.arrayVal.push_back(makeDbl(col.aMm.x * scaleMm));
            av.arrayVal.push_back(makeDbl(col.aMm.y * scaleMm));
            av.arrayVal.push_back(makeDbl(col.aMm.z * scaleMm));
            FrameValue bv{}; bv.kind = FrameValue::Kind::Array;
            bv.arrayVal.push_back(makeDbl(col.bMm.x * scaleMm));
            bv.arrayVal.push_back(makeDbl(col.bMm.y * scaleMm));
            bv.arrayVal.push_back(makeDbl(col.bMm.z * scaleMm));
            co.objectVal.push_back({"a", std::move(av)});
            co.objectVal.push_back({"b", std::move(bv)});
        }
        co.objectVal.push_back({"radius", makeDbl(col.radiusMm * scaleMm)});
        cv.arrayVal.push_back(std::move(co));
    }
    ph.objectVal.push_back({"colliders", std::move(cv)});
    if (!tag.colliderEntityGuids.empty()) {
        FrameValue ce{}; ce.kind = FrameValue::Kind::Array;
        for (const Guid128& cg : tag.colliderEntityGuids) ce.arrayVal.push_back(makeStr(cg.toHex()));
        ph.objectVal.push_back({"colliderEntities", std::move(ce)});
    }
    return ph;
}

CameraRecord cameraRecord(const SceneStore& scene, const ViewportCamera* perspective, f64 sceneToMmScale) {
    CameraRecord record;
    record.customShading =
        scene.savedViewShading(0u) != 2u || scene.savedViewShading(1u) != 4u ||
        scene.savedViewShading(2u) != 4u || scene.savedViewShading(3u) != 4u;
    const bool hasCustomViews = record.customShading || scene.savedActiveViewIndex() != 0u || !scene.savedSingleView();
    const auto& saved = scene.savedHashCamera();
    if (perspective && perspective->isOrtho()) perspective = nullptr;
    if (!perspective && saved.empty() && !hasCustomViews) return record;

    // Only pane zero supplies the live optical pose. Keep the authored
    // orthographic coordinates when a separate pane is active.
    auto& data = record.data;
    if (perspective) {
        data = perspective->toWebHashCameraArray(sceneToMmScale);
        if (saved.size() >= 23u) std::copy_n(saved.begin() + 12, 9, data.begin() + 12);
    } else {
        if (saved.size() < 23u && (hasCustomViews || saved.size() != 12u))
            data = ViewportCamera{}.toWebHashCameraArray(sceneToMmScale);
        if (saved.size() >= 12u) std::copy_n(saved.begin(), saved.size() >= 23u ? 21 : 12, data.begin());
    }
    record.count = record.customShading || saved.size() == 27u ? 27u :
                   hasCustomViews || saved.size() >= 23u ? 23u : 12u;
    data[21] = scene.savedActiveViewIndex();
    data[22] = scene.savedSingleView() ? 1.0 : 0.0;
    for (u8 i = 0; i < 4; ++i) data[23 + i] = editor::shadingHashIndex(scene.savedViewShading(i));
    return record;
}

bool exportSceneToHash(const SceneStore& scene,
                       std::span<const CanonicalMesh> meshes,
                       std::vector<u8>& outBytes,
                       f64 sceneToMmScale,
                       bool compress,
                       const ViewportCamera* perspectiveCamera) {
    // Do not accumulate a second, decoded copy of every record. Only
    // publish the completed document after authoring validation succeeds.
    std::vector<u8> output;
    std::unordered_set<Guid128, Guid128Hash> remaining;
    for (const auto& record : scene.unknownHashRecords()) remaining.insert(record.id);
    bool validOutput = true;
    const auto emit = [&](Guid128 id, RecordType type, std::span<const u8> data) {
        if (!validOutput) return;
        if (!remaining.empty()) remaining.erase(id);
        validOutput = appendHashRecord(output, id, type, data, compress);
    };

    // Release each geometry payload before allocating the next one.
    const auto emitOwned = [&](RawHashRecord record) { emit(record.id, record.type, record.payload); };

    // The store already indexes all object GUIDs. Only tags and resource
    // GUIDs need a temporary set when allocating synthetic tag addresses.
    std::unordered_set<Guid128, Guid128Hash> usedTagUids;
    for (const auto& m : scene.materials()) usedTagUids.insert(m.uid);
    for (const auto& a : scene.textureAssets()) usedTagUids.insert(a.uid);
    auto claimTag = [&](Guid128 id) {
        return !scene.findByGuid(id).isValid() && usedTagUids.insert(id).second;
    };
    auto mixHash64 = [](u64 x) -> u64 {
        x += 0x9E3779B97F4A7C15ull;
        x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
        x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
        return x ^ (x >> 31);
    };
    auto makeUniqueTagUid = [&](Guid128 oid, Guid128 refUid, u64 domain, u64 extra) -> Guid128 {
        for (u64 attempt = 0; ; ++attempt) {
            const u64 a = mixHash64(oid.hi ^ mixHash64(refUid.lo ^ domain ^ attempt));
            const u64 b = mixHash64(oid.lo ^ mixHash64(refUid.hi ^ extra ^ (attempt * 0x9E3779B97F4A7C15ull)));
            Guid128 cand{a ^ mixHash64(b ^ domain), b ^ mixHash64(a ^ extra)};
            if (!cand.isValid()) cand.lo = 1ull;
            if (claimTag(cand)) return cand;
        }
    };

    const u32 n = scene.count();

    auto addText = [&](Guid128 id, const std::string& s) {
        emit(id, RecordType::Text, {reinterpret_cast<const u8*>(s.data()), s.size()});
    };
    auto addIds = [&](Guid128 id, std::span<const Guid128> ids) {
        if (ids.size() == 1) {
            u8 wire[16];
            ids.front().toWireBytes(wire);
            emit(id, RecordType::Ids, wire);
            return;
        }
        std::vector<u8> wire(ids.size() * 16);
        for (size_t i = 0; i < ids.size(); ++i) ids[i].toWireBytes(wire.data() + i * 16);
        emit(id, RecordType::Ids, wire);
    };
    auto addF64 = [&](Guid128 id, std::span<const f64> vals) {
        emit(id, RecordType::Float64, {reinterpret_cast<const u8*>(vals.data()), vals.size_bytes()});
    };

    // K::all and every owner record follow the same authored order.
    const auto order = scene.authoredOrder();
    const auto viewport = cameraRecord(scene, perspectiveCamera, sceneToMmScale);
    const u8 units[]{scene.savedDisplayUnit(), scene.savedRescaleUnit()};
    writeDocumentHeader(writeUnits(units[0], units[1]), viewport.count != 0,
        [&](HeaderField column, Guid128 key, RecordType type) {
            switch (column) {
            case VersionField: {
                const u32 version = 1;
                emit(key, type, {reinterpret_cast<const u8*>(&version), sizeof(version)});
                break;
            }
            case OwnersField: {
                std::vector<u8> owners(static_cast<size_t>(n) * 16);
                if (!writeOwnerIds(owners, n, [&](size_t row) { return scene.guids()[order[row]]; })) {
                    validOutput = false;
                    return;
                }
                emit(key, type, owners);
                break;
            }
            case UnitsField: emit(key, type, units); break;
            case CameraField:
                emit(key, type, {reinterpret_cast<const u8*>(viewport.data.data()), viewport.values().size_bytes()});
                break;
            }
        });
    if (!validOutput) return false;

    // Export Scene Documentation, Shading Mode (9 modes), Fields, Programs, Root AuthorData, Timeline & Animation tracks
    const AuthorEnvelope* rootAd = scene.authorData().find(K::zero);
    const bool hasRootAd   = (rootAd && (rootAd->revision || !rootAd->records.empty() || !rootAd->retired.empty()));
    const std::string normalizedDoc = SceneDocStore::normalizeForPersistence(scene.documentation().text());
    const bool hasDoc      = !normalizedDoc.empty();
    const bool hasFields   = !scene.fields().all().empty();
    const bool hasPrograms = !scene.programs().all().empty();
    const bool hasShading  = viewport.customShading && scene.savedShadingMode() != 2u;
    const auto& tlGlobal   = scene.animation().timeline();
    if (!validFrameRate(tlGlobal.fps)) return false;
    const TimelineState tlDefault{};
    const bool hasTimelineMeta = (tlGlobal.fps != tlDefault.fps ||
                                  tlGlobal.startFrame != tlDefault.startFrame ||
                                  tlGlobal.endFrame != tlDefault.endFrame ||
                                  tlGlobal.currentFrame != tlDefault.currentFrame ||
                                  tlGlobal.loop != tlDefault.loop);
    if (scene.animation().hasTracks() || hasTimelineMeta || hasDoc || hasRootAd || hasFields || hasPrograms || hasShading) {
        auto makeNum  = [](f64 v) { FrameValue fv{}; fv.kind = FrameValue::Kind::Double; fv.dblVal = v; return fv; };
        auto makeStr  = [](std::string s) { FrameValue fv{}; fv.kind = FrameValue::Kind::String; fv.strVal = std::move(s); return fv; };
        auto makeBool = [](bool b) { FrameValue fv{}; fv.kind = FrameValue::Kind::Bool; fv.boolVal = b; return fv; };

        FrameValue rootParams{};
        rootParams.kind = FrameValue::Kind::Object;
        const f64 frameInt = std::max(0.0, std::round(tlGlobal.currentFrame));
        const f64 totalInt = std::max(frameInt, std::round(tlGlobal.endFrame));
        rootParams.objectVal.emplace_back("version", makeNum(1.0));
        rootParams.objectVal.emplace_back("frame", makeNum(frameInt));
        rootParams.objectVal.emplace_back("total", makeNum(totalInt));
        // Required by Web HASH validator (index.html:47513, 62289, 65696):
        // g.materials is an Array of flat 3-tuples ["mat:<32-hex>", path, trackObj].
        FrameValue globalMaterialsArr{}; globalMaterialsArr.kind = FrameValue::Kind::Array;
        {
            for (const auto& tr : scene.animation().tracks()) {
                if (tr.keys.empty()) continue;
                const bool isMatCh = (tr.channel >= AnimChannelKind::MatHue && tr.channel <= AnimChannelKind::MatOpac) ||
                                     (tr.channel == AnimChannelKind::CustomProperty && tr.propertyPath.starts_with("mat."));
                if (!isMatCh) continue;
                if (scene.findMaterialByGuid(tr.targetGuid) == kInvalidU32) continue; // Drop dead-material tracks (C20-04b)
                std::string propPath;
                if (tr.channel == AnimChannelKind::MatHue)        propPath = "material:h";
                else if (tr.channel == AnimChannelKind::MatRough) propPath = "material:rough";
                else if (tr.channel == AnimChannelKind::MatMetal) propPath = "material:metal";
                else if (tr.channel == AnimChannelKind::MatOpac)  propPath = "material:opac";
                else if (tr.propertyPath.starts_with("mat."))     propPath = "material:" + tr.propertyPath.substr(4);
                else continue;
                FrameValue trObj{}; trObj.kind = FrameValue::Kind::Object;
                trObj.objectVal.emplace_back("kind", makeStr("number"));
                trObj.objectVal.emplace_back("dimensions", makeNum(1.0));
                trObj.objectVal.emplace_back("base", makeNum(tr.keys.front().value));
                FrameValue keysA{}; keysA.kind = FrameValue::Kind::Array;
                for (size_t ki = 0; ki < tr.keys.size(); ++ki) {
                    const auto& kf = tr.keys[ki];
                    FrameValue kPair{}; kPair.kind = FrameValue::Kind::Array;
                    kPair.arrayVal.push_back(makeNum(kf.frame));
                    FrameValue kObj{}; kObj.kind = FrameValue::Kind::Object;
                    kObj.objectVal.emplace_back("v", makeNum(kf.value));
                    kObj.objectVal.emplace_back("interp", makeStr(kf.interp == InterpMode::Linear ? "hard" : (kf.interp == InterpMode::Step ? "step" : "soft")));
                    kObj.objectVal.emplace_back("auto", makeBool(kf.autoTangent));
                    if (kf.hasInTangent || (!kf.autoTangent && ki > 0)) {
                        kObj.objectVal.emplace_back("tin", makeNum(std::max(0.0, -kf.inTangent.x)));
                        kObj.objectVal.emplace_back("hin", makeNum(kf.inTangent.y));
                    }
                    if (kf.hasOutTangent || (!kf.autoTangent && ki + 1u < tr.keys.size())) {
                        kObj.objectVal.emplace_back("tout", makeNum(std::max(0.0, kf.outTangent.x)));
                        kObj.objectVal.emplace_back("hout", makeNum(kf.outTangent.y));
                    }
                    kPair.arrayVal.push_back(std::move(kObj));
                    keysA.arrayVal.push_back(std::move(kPair));
                }
                trObj.objectVal.emplace_back("keys", std::move(keysA));
                FrameValue tuple3{}; tuple3.kind = FrameValue::Kind::Array;
                tuple3.arrayVal.push_back(makeStr("mat:" + tr.targetGuid.toHex()));
                tuple3.arrayVal.push_back(makeStr(std::move(propPath)));
                tuple3.arrayVal.push_back(std::move(trObj));
                globalMaterialsArr.arrayVal.push_back(std::move(tuple3));
            }
        }
        rootParams.objectVal.emplace_back("materials", std::move(globalMaterialsArr));

        if (hasShading) {
            const auto sm = scene.savedShadingMode();
            rootParams.objectVal.emplace_back("shadingMode", makeStr(sm == 3 ? "wire" : std::string(editor::shadingName(sm))));
        }
        if (hasDoc) {
            rootParams.objectVal.emplace_back("documentation", makeStr(normalizedDoc));
        }
        if (hasFields) {
            FrameValue fArr{}; fArr.kind = FrameValue::Kind::Array;
            for (const auto& [owner, fname] : scene.fields().order()) {
                const auto* fe = scene.fields().read(owner, fname);
                if (!fe) continue;
                FrameValue fo{}; fo.kind = FrameValue::Kind::Object;
                if (owner.isValid()) fo.objectVal.emplace_back("owner", makeStr(owner.toHex()));
                fo.objectVal.emplace_back("name", makeStr(fe->name));
                fo.objectVal.emplace_back("kind", makeStr(fe->kind));
                fo.objectVal.emplace_back("numVal", makeNum(fe->numVal));
                fo.objectVal.emplace_back("boolVal", makeBool(fe->boolVal));
                fo.objectVal.emplace_back("strVal", makeStr(fe->strVal));
                fArr.arrayVal.push_back(std::move(fo));
            }
            rootParams.objectVal.emplace_back("fields", std::move(fArr));
        }
        if (hasPrograms) {
            FrameValue pArr{}; pArr.kind = FrameValue::Kind::Array;
            for (const auto& prog : scene.programs().all()) {
                FrameValue po{}; po.kind = FrameValue::Kind::Object;
                po.objectVal.emplace_back("id", makeStr(prog.id));
                po.objectVal.emplace_back("title", makeStr(prog.title));
                po.objectVal.emplace_back("source", makeStr(prog.source));
                po.objectVal.emplace_back("enabled", makeBool(prog.enabled));
                FrameValue wArr{}; wArr.kind = FrameValue::Kind::Array;
                for (const auto& w : prog.widgets) {
                    FrameValue wo{}; wo.kind = FrameValue::Kind::Object;
                    wo.objectVal.emplace_back("id", makeStr(w.id));
                    wo.objectVal.emplace_back("label", makeStr(w.label));
                    wo.objectVal.emplace_back("kind", makeStr(w.kind));
                    wo.objectVal.emplace_back("min", makeNum(w.minVal));
                    wo.objectVal.emplace_back("max", makeNum(w.maxVal));
                    wo.objectVal.emplace_back("step", makeNum(w.step));
                    wo.objectVal.emplace_back("value", makeNum(w.value));
                    wo.objectVal.emplace_back("boolVal", makeBool(w.boolVal));
                    wo.objectVal.emplace_back("target", makeStr(w.targetEntity));
                    wo.objectVal.emplace_back("property", makeStr(w.propertyPath));
                    wo.objectVal.emplace_back("command", makeStr(w.command));
                    if (!w.formula.empty()) wo.objectVal.emplace_back("formula", makeStr(w.formula));
                    wArr.arrayVal.push_back(std::move(wo));
                }
                po.objectVal.emplace_back("widgets", std::move(wArr));
                if (!prog.formulas.empty()) {
                    FrameValue fArr{}; fArr.kind = FrameValue::Kind::Array;
                    for (const auto& sf : prog.formulas) {
                        FrameValue fo{}; fo.kind = FrameValue::Kind::Object;
                        fo.objectVal.emplace_back("target", makeStr(sf.targetEntity));
                        fo.objectVal.emplace_back("property", makeStr(sf.propertyPath));
                        fo.objectVal.emplace_back("expression", makeStr(sf.expression));
                        fArr.arrayVal.push_back(std::move(fo));
                    }
                    po.objectVal.emplace_back("formulas", std::move(fArr));
                }
                pArr.arrayVal.push_back(std::move(po));
            }
            rootParams.objectVal.emplace_back("programs", std::move(pArr));
        }
        if (hasRootAd) {
            // Native declarative programs already persist in global.programs.
            // They are not canonical Web source/ref SceneControl records;
            // saving must not append a second authored representation.
            rootParams.objectVal.emplace_back("authorData", editor::author::authorEnvelopeValue(*rootAd));
        }

        if (scene.animation().hasTracks() || hasTimelineMeta) {
            const auto& tl = scene.animation().timeline();
            FrameValue tlObj{};
            tlObj.kind = FrameValue::Kind::Object;
            tlObj.objectVal.emplace_back("fps", makeNum(tl.fps));
            tlObj.objectVal.emplace_back("startFrame", makeNum(tl.startFrame));
            tlObj.objectVal.emplace_back("endFrame", makeNum(tl.endFrame));
            tlObj.objectVal.emplace_back("currentFrame", makeNum(tl.currentFrame));
            tlObj.objectVal.emplace_back("loop", makeBool(tl.loop));
            rootParams.objectVal.emplace_back("timeline", std::move(tlObj));
        }

        if (scene.animation().hasTracks()) {
            FrameValue tracksArr{};
            tracksArr.kind = FrameValue::Kind::Array;
            for (const auto& tr : scene.animation().tracks()) {
                // Drop dead-entity / dead-material tracks on export (C20-04b)
                if (!scene.findByGuid(tr.targetGuid).isValid() &&
                    scene.findMaterialByGuid(tr.targetGuid) == kInvalidU32) {
                    continue;
                }
                FrameValue tObj{};
                tObj.kind = FrameValue::Kind::Object;
                tObj.objectVal.emplace_back("target", makeStr(tr.targetGuid.toHex()));
                tObj.objectVal.emplace_back("channel", makeNum(static_cast<f64>(tr.channel)));
                if (!tr.propertyPath.empty()) {
                    tObj.objectVal.emplace_back("propertyPath", makeStr(tr.propertyPath));
                }
                FrameValue kArr{};
                kArr.kind = FrameValue::Kind::Array;
                for (const auto& kf : tr.keys) {
                    FrameValue row{};
                    row.kind = FrameValue::Kind::Array;
                    row.arrayVal.push_back(makeNum(kf.frame));
                    row.arrayVal.push_back(makeNum(kf.value));
                    row.arrayVal.push_back(makeNum(static_cast<f64>(kf.interp)));
                    row.arrayVal.push_back(makeNum(kf.inTangent.x));
                    row.arrayVal.push_back(makeNum(kf.inTangent.y));
                    row.arrayVal.push_back(makeNum(kf.outTangent.x));
                    row.arrayVal.push_back(makeNum(kf.outTangent.y));
                    row.arrayVal.push_back(makeNum(kf.autoTangent ? 1.0 : 0.0));
                    row.arrayVal.push_back(makeNum(kf.hasInTangent ? 1.0 : 0.0));
                    row.arrayVal.push_back(makeNum(kf.hasOutTangent ? 1.0 : 0.0));
                    kArr.arrayVal.push_back(std::move(row));
                }
                tObj.objectVal.emplace_back("keys", std::move(kArr));
                tracksArr.arrayVal.push_back(std::move(tObj));
            }

            if (!tracksArr.arrayVal.empty()) {
                rootParams.objectVal.emplace_back("tracks", std::move(tracksArr));
            }

            if (!scene.animation().pointTracks().empty()) {
                FrameValue ptArr{}; ptArr.kind = FrameValue::Kind::Array;
                for (const auto& pt : scene.animation().pointTracks()) {
                    // Drop dead-entity PLA pointTracks on export (C20-04b)
                    if (!scene.findByGuid(pt.targetGuid).isValid()) continue;
                    FrameValue pObj{}; pObj.kind = FrameValue::Kind::Object;
                    pObj.objectVal.emplace_back("target", makeStr(pt.targetGuid.toHex()));
                    pObj.objectVal.emplace_back("isSpline", makeBool(pt.isSpline));
                    FrameValue kArr{}; kArr.kind = FrameValue::Kind::Array;
                    for (const auto& pk : pt.keys) {
                        FrameValue ko{}; ko.kind = FrameValue::Kind::Object;
                        ko.objectVal.emplace_back("frame", makeNum(pk.frame));
                        ko.objectVal.emplace_back("interp", makeNum(static_cast<f64>(pk.interp)));
                        FrameValue posA{}; posA.kind = FrameValue::Kind::Array;
                        posA.arrayVal.reserve(pk.positions.size() * 3);
                        for (const Vec3f& v : pk.positions) {
                            posA.arrayVal.push_back(makeNum(static_cast<f64>(v.x) * sceneToMmScale));
                            posA.arrayVal.push_back(makeNum(static_cast<f64>(v.y) * sceneToMmScale));
                            posA.arrayVal.push_back(makeNum(static_cast<f64>(v.z) * sceneToMmScale));
                        }
                        ko.objectVal.emplace_back("positions", std::move(posA));
                        kArr.arrayVal.push_back(std::move(ko));
                    }
                    pObj.objectVal.emplace_back("keys", std::move(kArr));
                    ptArr.arrayVal.push_back(std::move(pObj));
                }
                if (!ptArr.arrayVal.empty()) {
                    rootParams.objectVal.emplace_back("pointTracks", std::move(ptArr));
                }
            }
        }

        std::vector<u8> valBytes;
        if (encodeFrameValue(rootParams, valBytes)) {
            emit(K::parameters, RecordType::Value, valBytes);
        }
    }

    const auto& guids    = scene.guids();
    const auto& parents  = scene.parentSlots();
    const auto& locals   = scene.localTransforms();
    const auto writeFrame = [sceneToMmScale](const SceneFrame& frame) {
        if (sceneToMmScale == 1000.) return frame.packedMm();
        auto m = frame.metres().packedAffine();
        for (int k = 9; k < 12; ++k) m[k] *= sceneToMmScale;
        return m;
    };
    const auto& meshIdxs = scene.meshIndices();
    const auto& entMats  = scene.materialIds();
    const auto& flags    = scene.flags();
    const auto& names    = scene.names();
    const auto& colors   = scene.colors();
    const auto& roughs   = scene.roughness();
    const auto& metals   = scene.metallic();
    const auto& matTypes = scene.matTypes();

    // 1. Export Texture Assets (K::assets), excluding textures referenced ONLY
    // by runtime external FileInstance materials (W4E-008).
    const auto& texAssets = scene.textureAssets();
    if (!texAssets.empty()) {
        std::unordered_set<u32> runtimeOnlyAssets;
        std::unordered_set<u32> authoredAssets;
        for (const auto& m : scene.materials()) {
            auto& bucket = m.isRuntimeExternal ? runtimeOnlyAssets : authoredAssets;
            for (u32 s = 0; s < kMapSlotCount; ++s) {
                if (m.mapAssets[s] != kInvalidU32 && m.mapAssets[s] < texAssets.size()) {
                    bucket.insert(m.mapAssets[s]);
                } else if (m.mapGuids[s].isValid() && m.mapGuids[s] != K::zero) {
                    for (u32 ai = 0; ai < static_cast<u32>(texAssets.size()); ++ai) {
                        if (texAssets[ai].uid == m.mapGuids[s]) { bucket.insert(ai); break; }
                    }
                }
            }
        }
        for (u32 i = 0; i < n; ++i) {
            if (const CameraParams* cp = scene.cameraParams(scene.entityIds()[i]); cp && !cp->envImagePath.empty()) {
                const u32 ai = scene.findEnvironmentAsset(cp->envImagePath);
                if (ai < texAssets.size()) authoredAssets.insert(ai);
            }
        }
        std::vector<Guid128> assetIds;
        assetIds.reserve(texAssets.size());
        for (u32 ai = 0; ai < static_cast<u32>(texAssets.size()); ++ai) {
            if (!authoredAssets.contains(ai)) continue;
            const auto& a = texAssets[ai];
            if (a.encodedBytes.empty() && a.path.empty()) continue;
            assetIds.push_back(a.uid);
            if (!a.encodedBytes.empty()) {
                emit(address(a.uid, K::image), RecordType::Bytes, a.encodedBytes);
            } else {
                addText(address(a.uid, K::path), a.path);
            }
        }
        if (!assetIds.empty()) addIds(K::assets, assetIds);
    }

    // 2. Export SceneStore materials + synthesize materials for any unindexed entities
    auto rgba8ToHsl = [](u32 rgba, f64& outH, f64& outS, f64& outL, f64& outOpacPct) {
        const f64 r = static_cast<f64>(rgba & 0xFFu) / 255.0;
        const f64 g = static_cast<f64>((rgba >> 8) & 0xFFu) / 255.0;
        const f64 b = static_cast<f64>((rgba >> 16) & 0xFFu) / 255.0;
        const f64 a = static_cast<f64>((rgba >> 24) & 0xFFu) / 255.0;
        const f64 mx = std::max({r, g, b});
        const f64 mn = std::min({r, g, b});
        const f64 d  = mx - mn;
        outL = (mx + mn) * 0.5;
        if (d < 1e-9) {
            outH = 0.0;
            outS = 0.0;
        } else {
            outS = (outL > 0.5) ? d / (2.0 - mx - mn) : d / (mx + mn);
            if (mx == r)      outH = (g - b) / d + (g < b ? 6.0 : 0.0);
            else if (mx == g) outH = (b - r) / d + 2.0;
            else              outH = (r - g) / d + 4.0;
            outH *= 60.0;
        }
        outS *= 100.0;
        outL *= 100.0;
        outOpacPct = std::clamp((1.0 - a) * 100.0, 0.0, 100.0);
    };

    std::vector<Guid128> matOrder;
    const auto& sceneMats = scene.materials();
    matOrder.reserve(sceneMats.size() + 8);
    const size_t firstSaved = scene.hasUnusedGeneratedDefault(meshes) ? 1u : 0u;
    for (size_t index = firstSaved; index < sceneMats.size(); ++index) {
        const auto& m = sceneMats[index];
        if (m.isRuntimeExternal) continue; // Scoped FileInstance runtime materials never pollute saved HASH!
        matOrder.push_back(m.uid);
        addText(address(m.uid, K::name), m.name.empty() ? "Material" : m.name);
        const auto mp = m.toParamsArray();
        addF64(address(m.uid, K::parameters), mp);
        bool anyMap = false;
        std::array<Guid128, kMapSlotCount> mapIds{};
        for (u32 s = 0; s < kMapSlotCount; ++s) {
            if (m.mapAssets[s] != kInvalidU32 && m.mapAssets[s] < texAssets.size()) {
                mapIds[s] = texAssets[m.mapAssets[s]].uid;
                anyMap = true;
            } else if (m.mapGuids[s].isValid() && m.mapGuids[s] != K::zero) {
                mapIds[s] = m.mapGuids[s];
                anyMap = true;
            } else {
                mapIds[s] = K::zero;
            }
        }
        if (anyMap) addIds(address(m.uid, K::maps), mapIds);
    }

    std::unordered_map<u64, Guid128> synthMatGuidByKey;
    // Resolve real materials from the store. A per-owner table is only
    // needed for generated fallback materials on explicitly custom-colored unbound meshes.
    std::vector<Guid128> fallbackMaterials;
    for (u32 i = 0; i < n && sceneMats.size() == firstSaved && !meshes.empty(); ++i) {
        const u32 mi = meshIdxs[i];
        if (mi == kInvalidU32 || mi >= meshes.size() || meshes[mi].positions.empty() || meshes[mi].indices.empty()) {
            continue;
        }
        if (!meshes[mi].triMaterialIds.empty() && !meshes[mi].materialPalette.empty()) {
            continue;
        }
        if (isUnboundAppearance(colors[i], roughs[i], metals[i], matTypes[i])) continue;
        const u64 key = (static_cast<u64>(colors[i]) << 32) |
                        (static_cast<u64>(roughs[i]) << 16) |
                        (static_cast<u64>(metals[i]) << 8) |
                        static_cast<u64>(matTypes[i]);
        if (const auto* bytes = scene.opaqueObjectParams(scene.entityIds()[i])) {
            FrameValue state;
            if (decodeFrameValue(*bytes, state)) {
                const auto* layout = state.findKey(kImportLayout);
                const auto* appearance = layout ? layout->findKey("unboundAppearance") : nullptr;
                if (appearance && appearance->kind == FrameValue::Kind::String && appearance->strVal == std::to_string(key)) continue;
            }
        }
        auto it = synthMatGuidByKey.find(key);
        if (it == synthMatGuidByKey.end()) {
            const u64 idx = static_cast<u64>(matOrder.size() + 1);
            const Guid128 mUid{0x4652414D454D4154ull ^ (idx * 0x9E3779B97F4A7C15ull), key ^ (idx * 0xBF58476D1CE4E5B9ull)};
            synthMatGuidByKey[key] = mUid;
            matOrder.push_back(mUid);
            if (fallbackMaterials.empty()) fallbackMaterials.resize(n);
            fallbackMaterials[i] = mUid;

            MaterialRecord mr{};
            mr.uid  = mUid;
            mr.name = "Material " + std::to_string(matOrder.size());
            rgba8ToHsl(colors[i], mr.h, mr.s, mr.l, mr.opac);
            if (matTypes[i] == 1u && mr.opac < 5.0) mr.opac = 92.0; // Smart Glass
            mr.rough     = static_cast<f64>(roughs[i]) / 2.55;
            mr.metal     = static_cast<f64>(metals[i]) / 2.55;
            mr.ior       = (matTypes[i] == 1u) ? 1.52 : 1.5;
            mr.sss       = (matTypes[i] == 2u) ? 65.0 : 0.0;
            mr.sssRadius = (matTypes[i] == 2u) ? 2.5 : 1.0;

            addText(address(mUid, K::name), mr.name);
            const auto mp = mr.toParamsArray();
            addF64(address(mUid, K::parameters), mp);
        } else {
            fallbackMaterials[i] = it->second;
        }
    }
    if (!matOrder.empty()) {
        addIds(K::materials, matOrder);
    }

    // 3. Export objects, transforms, lights, meshes, UVs, and per-triangle K::faces material tags
    const auto& kinds = scene.kinds();
    const auto& eids  = scene.entityIds();
    const auto ownerFlags = [&](u32 slot) {
        return static_cast<u8>(((flags[slot] & kEntityVisible) ? 1u : 0u) |
            ((flags[slot] & kEntityEnabled) ? 2u : 0u) | (scene.isFolded(eids[slot]) ? 4u : 0u));
    };

    // Short group fields have a known wire size. Count them in storage
    // order without building a second record list. Long names can compress
    // to a much smaller value, so leave those documents on the streaming path.
    const auto groupBytes = [&]() -> u64 {
        u64 bytes = 0;
        for (u32 slot = 0; slot < n; ++slot) {
            if (kinds[slot] != EntityKind::Group || (compress && names[slot].size() >= kHashCompressionMin)) return 0;
            const auto local = writeFrame(scene.localFrames()[slot]);
            const u8 mask = ownerFields(0, names[slot], parents[slot] < n, ownerFlags(slot), &local,
                                        scene.hasExplicitPivot(slot) || writeFrame(scene.pivotFrames()[slot]) != identityFrame);
            writeOwnerFields(mask, [&](OwnerField, Guid128, RecordType type) {
                bytes += kHeaderBytes;
                switch (type) {
                case RecordType::Text: bytes += names[slot].size(); break;
                case RecordType::Float64: bytes += sizeof(local); break;
                case RecordType::Ids: bytes += 16; break;
                default: bytes += typeWidth(type); break;
                }
            });
        }
        return bytes;
    };
    const auto predicted = groupBytes();
    if (predicted <= output.max_size() - output.size())
        output.reserve(output.size() + static_cast<size_t>(predicted));

    std::vector<u8> targetBytes;
    for (u32 authoredIndex = 0; authoredIndex < order.size; ++authoredIndex) {
        const u32 i = order[authoredIndex];
        const Guid128 oid = guids[i];
        const Guid128 baseMaterialUid = entMats[i] < sceneMats.size() ? sceneMats[entMats[i]].uid :
                                     fallbackMaterials.empty() ? Guid128{} : fallbackMaterials[i];
        const u32 mIdx = meshIdxs[i];
        const CanonicalMesh* sourceMesh = mIdx < meshes.size() ? &meshes[mIdx] : nullptr;
        if (const auto* qt = scene.quadPatchTag(eids[i]); qt && qt->hasSourceBackup && qt->sourceBackup) sourceMesh = qt->sourceBackup.get();
        if (const auto* tags = scene.curvatureTags(eids[i])) {
            for (const auto& tag : *tags) {
                if (tag.hasSourceBackup) { sourceMesh = &tag.sourceBackup; break; }
            }
        }
        const bool hasMesh = sourceMesh && !sourceMesh->positions.empty() && !sourceMesh->indices.empty();
        Guid128 authoredUvTag{};
        const CanonicalMesh::SourceRows* rows = nullptr;
        if (hasMesh) {
            FrameValue stored;
            const auto* bytes = scene.opaqueObjectParams(eids[i]);
            if (bytes && decodeFrameValue(*bytes, stored)) {
                const auto* layout = stored.findKey(kImportLayout);
                if (const auto* uvTag = layout ? layout->findKey("uvTag") : nullptr; uvTag && uvTag->kind == FrameValue::Kind::String)
                    authoredUvTag = Guid128::fromHex(uvTag->strVal).value_or(Guid128{});
            }
            if (sourceMesh->hasSourceRows()) rows = &sourceMesh->sourceRows;
            // A later edit can separate an alias in a pose even when the
            // current positions match. Only merge rows that still agree.
            const auto* morph = scene.morphTag(eids[i]);
            if (rows && !rows->extra.empty() && morph && !morph->isSplineDomain) {
                const auto same = [](Vec3f a, Vec3f b) { return a.x == b.x && a.y == b.y && a.z == b.z; };
                const auto matches = [&](auto point) {
                    for (size_t v = 0; v < rows->extra.size(); ++v)
                        if (!same(point(static_cast<u32>(rows->count + v)), point(rows->extra[v]))) return false;
                    return true;
                };
                if (morph->restPositions.size() != sourceMesh->positions.size() ||
                    !matches([&](u32 v) { return morph->restPositions[v]; })) rows = nullptr;
                for (const auto& pose : morph->poses) {
                    if (!rows) break;
                    if (pose.deltas.empty()) continue;
                    std::unordered_map<u32, Vec3f> deltas;
                    for (const auto& [v, delta] : pose.deltas) deltas[v] = delta;
                    if (!matches([&](u32 v) {
                        const auto it = deltas.find(v);
                        return it == deltas.end() ? Vec3f{} : it->second;
                    })) rows = nullptr;
                }
            }
        }
        const size_t sourceVertexCount = rows ? rows->count : hasMesh ? sourceMesh->positions.size() : 0u;
        const bool isLight = (kinds[i] == EntityKind::Light);
        const bool isPlant = (kinds[i] == EntityKind::Plant);
        const bool isPolygonOwner = (kinds[i] == EntityKind::Mesh);
        const bool isEmptyPolyOwner = isPolygonOwner && !hasMesh;
        const bool isExternalInstance = (kinds[i] == EntityKind::Instance &&
            scene.instanceParams(eids[i]) && !scene.instanceParams(eids[i])->externalFile.empty());
        // PWA nativeDecodePlan requires type=1 to have (positions && indices) || spline;
        // empty polygon meshes use type=0 + parameters.emptyMesh=true (index.html:20972, 65610).
        const u8 objType = isLight ? 2u : ((hasMesh && !isPlant && !isExternalInstance) ? 1u : 0u);

        const u8 hFlags = ownerFlags(i);
        const auto localMm = writeFrame(scene.localFrames()[i]);
        const auto pivotMm = writeFrame(scene.pivotFrames()[i]);
        // A saved origin overrides computed pivots, including a Patch whose
        // Instances would otherwise translate by the negative bounds center.
        bool hasPivot = scene.hasExplicitPivot(i) || pivotMm != identityFrame;
        if (!hasPivot && hasMesh) {
            Vec3d implicit{};
            if (isPolygonOwner) {
                Aabb3f b;
                for (const auto& vp : sourceMesh->positions) b.expand(vp);
                implicit = {
                    (f64(b.min.x) + b.max.x) * (0.5 * sceneToMmScale),
                    (f64(b.min.y) + b.max.y) * (0.5 * sceneToMmScale),
                    (f64(b.min.z) + b.max.z) * (0.5 * sceneToMmScale)
                };
            } else if (kinds[i] == EntityKind::Extrude && sourceMesh->bounds.min.x <= sourceMesh->bounds.max.x) {
                implicit = {
                    f64(sourceMesh->bounds.min.x) * sceneToMmScale,
                    f64(sourceMesh->bounds.min.y) * sceneToMmScale,
                    f64(sourceMesh->bounds.min.z) * sceneToMmScale
                };
            }
            hasPivot = std::abs(implicit.x) > 1e-9 || std::abs(implicit.y) > 1e-9 || std::abs(implicit.z) > 1e-9;
        }
        const auto fields = ownerFields(objType, names[i], parents[i] < n, hFlags, &localMm, hasPivot);
        // The Target record precedes the common owner fields in the PWA.
        bool exportedAuthoringSpline = false;
        if (kinds[i] == EntityKind::Target) {
            const auto* target = scene.targetParams(eids[i]);
            if (!encodeTargetBlob(target ? target->targetGuid : Guid128{}, targetBytes)) return false;
            emit(address(oid, K::spline), RecordType::Bytes, targetBytes);
            exportedAuthoringSpline = true;
        }
        writeOwnerFields(fields, [&](OwnerField column, Guid128 key, RecordType type) {
            const auto id = address(oid, key);
            switch (column) {
            case WriteType: emit(id, type, {&objType, 1}); break;
            case WriteName: emit(id, type, {reinterpret_cast<const u8*>(names[i].data()), names[i].size()}); break;
            case WriteParent: {
                u8 wire[16];
                guids[parents[i]].toWireBytes(wire);
                emit(id, type, wire);
                break;
            }
            case WriteFlags: emit(id, type, {&hFlags, 1}); break;
            case WriteMatrix:
                emit(id, type, {reinterpret_cast<const u8*>(localMm.data()), sizeof(localMm)});
                break;
            case WritePivot:
                emit(id, type, {reinterpret_cast<const u8*>(pivotMm.data()), sizeof(pivotMm)});
                break;
            }
        });

        if (isLight) {
            if (const LightParams* lp = scene.lightParams(eids[i])) {
                // Canonical web index.html K::light layout: [intensityPct(100=1.0), kelvin(6500), angularSizeDeg]
                const f32 pk = std::max({lp->color.x, lp->color.y, lp->color.z, 1e-5f});
                const Vec3f normCol{lp->color.x / pk, lp->color.y / pk, lp->color.z / pk};
                const f64 expK = (length(kelvinToLinearRgb(lp->temperatureK) - normCol) < 0.02f)
                                     ? static_cast<f64>(lp->temperatureK)
                                     : linearRgbToKelvin(lp->color);
                const std::array<f64, 3> lArr{
                    lp->percent(),
                    expK,
                    static_cast<f64>(lp->radius)
                };
                addF64(address(oid, K::light), lArr);
            }
        }

        // Export authoring SPL1 spline/CAD/parametric/generator blobs (never baking away parametric authoring!)
        auto writeSplineBlob = [&](const SplineAuthoringBlob& sb, const SplineCageData* cage = nullptr) {
            std::vector<u8> blobBytes;
            if (cage ? encodeSplineBlob(sb.type, sb.params, cage, sceneToMmScale, blobBytes)
                     : encodeSplineBlob(sb, blobBytes)) {
                emit(address(oid, K::spline), RecordType::Bytes, blobBytes);
                exportedAuthoringSpline = true;
            } else validOutput = false;
        };
        if (kinds[i] == EntityKind::Spline) {
            if (const SplineNodeData* sd = scene.splineData(eids[i])) {
                SplineAuthoringBlob sb{};
                sb.type = sd->isSurfacePatch ? SplineShapeType::SplinePatch : SplineShapeType::Spline;
                if (sd->isSurfacePatch) {
                    sb.params.push_back({"mode", std::string(sd->patchMode == SplinePatchMode::Organic ? "organic" : "cad")});
                    sb.params.push_back({"subdivision", static_cast<f64>(sd->subdiv)});
                    sb.params.push_back({"auto lod", sd->autoLod});
                }
                writeSplineBlob(sb, &sd->cage);
            }
        } else if (kinds[i] == EntityKind::SplinePatch) {
            SplineAuthoringBlob sb{};
            sb.type = SplineShapeType::SplinePatch;
            if (const auto* sp = scene.splinePatchParams(eids[i])) {
                sb.params.push_back({"mode", std::string(sp->mode == SplinePatchMode::Organic ? "organic" : "cad")});
                sb.params.push_back({"subdivision", static_cast<f64>(sp->subdiv)});
                sb.params.push_back({"auto lod", sp->autoLod});
            }
            const auto* sd = scene.splineData(eids[i]);
            writeSplineBlob(sb, sd && !sd->cage.vertices.empty() ? &sd->cage : nullptr);
        } else if (kinds[i] == EntityKind::ParamSolid) {
            if (const auto* pd = scene.paramSolidDesc(eids[i])) {
                writeSplineBlob(parametric::paramSolidToSplineBlob(*pd, sceneToMmScale));
            }
        } else if (kinds[i] == EntityKind::ParamSpline) {
            if (const auto* ps = scene.paramSplineDesc(eids[i])) {
                writeSplineBlob(parametric::paramSplineToSplineBlob(*ps, sceneToMmScale));
            }
        } else if (kinds[i] == EntityKind::Extrude) {
            if (const cad::ExtrudeParams* ep = scene.extrudeParams(eids[i])) {
                SplineAuthoringBlob sb{};
                sb.type = SplineShapeType::Extrude;
                sb.params.push_back({"offset", ep->offsetMm(sceneToMmScale)});
                sb.params.push_back({"start fillet", ep->startMm(sceneToMmScale)});
                sb.params.push_back({"end fillet", ep->endMm(sceneToMmScale)});
                sb.params.push_back({"start fillet type", std::string(ep->startBevelRound ? "round" : "flat")});
                sb.params.push_back({"end fillet type", std::string(ep->endBevelRound ? "round" : "flat")});
                sb.params.push_back({"start cap", ep->capStart});
                sb.params.push_back({"end cap", ep->capEnd});
                writeSplineBlob(sb);
            }
        } else if (kinds[i] == EntityKind::Lathe) {
            if (const cad::LatheParams* lp = scene.latheParams(eids[i])) {
                SplineAuthoringBlob sb{};
                sb.type = SplineShapeType::Lathe;
                sb.params.push_back({"angle", lp->angleDeg});
                writeSplineBlob(sb);
            }
        } else if (kinds[i] == EntityKind::Sweep) {
            if (const cad::SweepParams* sp = scene.sweepParams(eids[i])) {
                SplineAuthoringBlob sb{};
                sb.type = SplineShapeType::Sweep;
                sb.params.push_back({"movement", std::string(sp->parallelMovement ? "parallel" : "tangent")});
                writeSplineBlob(sb);
            }
        } else if (kinds[i] == EntityKind::Boolean) {
            if (const BooleanParams* bp = scene.booleanParams(eids[i])) {
                SplineAuthoringBlob sb{};
                sb.type = SplineShapeType::Boolean;
                const char* opStr = (bp->op == cad::BooleanOp::Union) ? "union"
                                  : (bp->op == cad::BooleanOp::Intersect ? "intersect" : "subtract");
                sb.params.push_back({"op", std::string(opStr)});
                writeSplineBlob(sb);
            }
        } else if (kinds[i] == EntityKind::Unite) {
            if (const cad::UniteParams* up = scene.uniteParams(eids[i])) {
                SplineAuthoringBlob sb{};
                sb.type = SplineShapeType::Unite;
                sb.params.push_back({"resolution", static_cast<f64>(up->resolution)});
                sb.params.push_back({"smoothing", up->smoothingMm * (sceneToMmScale / 1000.0)});
                sb.params.push_back({"optimize", static_cast<f64>(up->optimize)});
                sb.params.push_back({"fast", up->fast});
                writeSplineBlob(sb);
            }
        } else if (kinds[i] == EntityKind::Instance) {
            if (const InstanceParams* ip = scene.instanceParams(eids[i])) {
                SplineAuthoringBlob sb{};
                sb.type = SplineShapeType::Instance;
                sb.params.push_back({"object", ip->sourceGuid.isValid() ? ip->sourceGuid.toHex() : std::string{}});
                sb.params.push_back({"file", ip->externalFile});
                writeSplineBlob(sb);
            }
        } else if (kinds[i] == EntityKind::Symmetry) {
            if (const SymmetryParams* sp = scene.symmetryParams(eids[i])) {
                SplineAuthoringBlob sb{};
                sb.type = SplineShapeType::Symmetry;
                sb.params.push_back({"Morph symmetry", sp->morphSymmetry});
                sb.params.push_back({"X", sp->axisX});
                sb.params.push_back({"Y", sp->axisY});
                sb.params.push_back({"Z", sp->axisZ});
                sb.params.push_back({"keepOriginal", sp->keepOriginal});
                if (std::abs(sp->offset) > 1e-9) sb.params.push_back({"offset", sp->offset * sceneToMmScale});
                if (sp->weld) {
                    sb.params.push_back({"weld", true});
                    sb.params.push_back({"weldTolerance", sp->weldTolerance * sceneToMmScale});
                }
                writeSplineBlob(sb);
            }
        } else if (kinds[i] == EntityKind::Cloner) {
            if (const ClonerParams* cp = scene.clonerParams(eids[i])) {
                SplineAuthoringBlob sb{};
                sb.type = SplineShapeType::Cloner;
                const char* tStr = (cp->mode == ClonerMode::Radial) ? "radial"
                                 : (cp->mode == ClonerMode::Surface ? "object"
                                 : (cp->mode == ClonerMode::Linear  ? "linear" : "matrix"));
                sb.params.push_back({"type", std::string(tStr)});
                sb.params.push_back({"count", static_cast<f64>(cp->effectiveRadialOrObjectCount())});
                sb.params.push_back({"count x", static_cast<f64>(cp->countX)});
                sb.params.push_back({"count y", static_cast<f64>(cp->countY)});
                sb.params.push_back({"count z", static_cast<f64>(cp->countZ)});
                sb.params.push_back({"spacing x", cp->spacing.x * sceneToMmScale});
                sb.params.push_back({"spacing y", cp->spacing.y * sceneToMmScale});
                sb.params.push_back({"spacing z", cp->spacing.z * sceneToMmScale});
                sb.params.push_back({"radius", cp->radius * sceneToMmScale});
                sb.params.push_back({"angle", cp->endAngleDeg});
                if (cp->targetGuid.isValid()) sb.params.push_back({"object", cp->targetGuid.toHex()});
                sb.params.push_back({"step", cp->splineStep * sceneToMmScale});
                sb.params.push_back({"offset", cp->splineOffset * sceneToMmScale});
                sb.params.push_back({"align", std::string(cp->splineAlignTangent ? "tangent" : "parallel")});
                if (cp->surfaceDistribution != 0u) sb.params.push_back({"surfaceDistribution", static_cast<f64>(cp->surfaceDistribution)});
                if (cp->poissonRadius > 0.0) sb.params.push_back({"poissonRadius", cp->poissonRadius * sceneToMmScale});
                sb.params.push_back({"random position x", cp->randomPos.x * sceneToMmScale});
                sb.params.push_back({"random position y", cp->randomPos.y * sceneToMmScale});
                sb.params.push_back({"random position z", cp->randomPos.z * sceneToMmScale});
                sb.params.push_back({"random angle x", cp->randomAngleDeg.x});
                sb.params.push_back({"random angle y", cp->randomAngleDeg.y});
                sb.params.push_back({"random angle z", cp->randomAngleDeg.z});
                sb.params.push_back({"random scale x", cp->randomScale.x});
                sb.params.push_back({"random scale y", cp->randomScale.y});
                sb.params.push_back({"random scale z", cp->randomScale.z});
                sb.params.push_back({"uniform scale", cp->uniformScale});
                sb.params.push_back({"seed", static_cast<f64>(cp->seed)});
                writeSplineBlob(sb);
            }
        } else if (kinds[i] == EntityKind::Camera) {
            if (const CameraParams* cp = scene.cameraParams(eids[i])) {
                // Keep K::projection exclusively for mesh Cubic UV boxes (zero key collision with index.html!)
                SplineAuthoringBlob sb{};
                sb.type = SplineShapeType::Render;
                sb.params.push_back({"resolution x", static_cast<f64>(cp->resX)});
                sb.params.push_back({"resolution y", static_cast<f64>(cp->resY)});
                sb.params.push_back({"samples", static_cast<f64>(cp->samples)});
                sb.params.push_back({"renderer", std::string(cp->usePathTracer ? "Path tracer" : "Viewport")});
                sb.params.push_back({"realtime", std::string(cp->realtime ? "on" : "off")});
                sb.params.push_back({"realtime during navigation", cp->realtimeDuringNav});
                sb.params.push_back({"environment", cp->environment});
                if (!cp->envImagePath.empty()) {
                    const u32 image = scene.findEnvironmentAsset(cp->envImagePath);
                    // Embedded assets carry no path record. The Camera must point at their wire ID.
                    const bool embedded = image < texAssets.size() && !texAssets[image].encodedBytes.empty();
                    sb.params.push_back({"environment image", embedded ? texAssets[image].uid.toHex() : cp->envImagePath});
                }
                sb.params.push_back({"fov", cp->fovDeg});
                if (cp->nearClip != CameraParams{}.nearClip) sb.params.push_back({"near", cp->nearClip});
                if (cp->farClip != CameraParams{}.farClip) sb.params.push_back({"far", cp->farClip});
                if (cp->projection != "perspective") sb.params.push_back({"projection", cp->projection});
                writeSplineBlob(sb);
            }
        }

        // Export per-object binary FrameValue parameters (Plant/StockAsset library, patchUV, cellMasks, Morph, Physics, Curvature, AuthorData, CreaseAngle)
        {
            FrameValue objParams{};
            objParams.kind = FrameValue::Kind::Object;
            auto makeDbl = [](f64 v) { FrameValue fv{}; fv.kind = FrameValue::Kind::Double; fv.dblVal = v; return fv; };
            auto makeStr = [](std::string s) { FrameValue fv{}; fv.kind = FrameValue::Kind::String; fv.strVal = std::move(s); return fv; };
            auto makeBool = [](bool b) { FrameValue fv{}; fv.kind = FrameValue::Kind::Bool; fv.boolVal = b; return fv; };

            auto makeInt = [](i64 v) { FrameValue fv{}; fv.kind = FrameValue::Kind::Int; fv.intVal = v; return fv; };
            auto isHex32 = [](std::string_view s) -> bool {
                if (s.size() != 32u) return false;
                for (char c : s) {
                    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
                }
                return true;
            };
            auto buildLibrarySlotsVal = [&](const std::vector<plants::PlantLibrarySlot>& preserved) -> FrameValue {
                FrameValue slotsArr{}; slotsArr.kind = FrameValue::Kind::Array;
                if (!preserved.empty()) {
                    for (size_t si = 0; si < preserved.size(); ++si) {
                        const auto& ps = preserved[si];
                        const Guid128 fallbackUid{oid.hi ^ (0x534C4F5455494400ull + si), oid.lo ^ static_cast<u64>(si + 1u)};
                        std::string uidStr = isHex32(ps.uid) ? ps.uid : fallbackUid.toHex();
                        std::string matStr = isHex32(ps.materialUid) ? ps.materialUid : std::string{};
                        if (matStr.empty()) {
                            if (baseMaterialUid.isValid()) matStr = baseMaterialUid.toHex();
                            else if (!sceneMats.empty()) matStr = sceneMats[0].uid.toHex();
                            else continue;
                        }
                        FrameValue sl{}; sl.kind = FrameValue::Kind::Object;
                        sl.objectVal.push_back({"uid", makeStr(std::move(uidStr))});
                        sl.objectVal.push_back({"materialUID", makeStr(std::move(matStr))});
                        sl.objectVal.push_back({"index", makeInt(static_cast<i64>(ps.index))});
                        if (!ps.foliage.empty()) sl.objectVal.push_back({"foliage", makeStr(ps.foliage)});
                        slotsArr.arrayVal.push_back(std::move(sl));
                    }
                    return slotsArr;
                }
                if (hasMesh && !meshes[mIdx].materialPalette.empty()) {
                    for (size_t si = 0; si < meshes[mIdx].materialPalette.size(); ++si) {
                        const u32 mid = meshes[mIdx].materialPalette[si];
                        if (mid >= sceneMats.size()) continue;
                        FrameValue sl{}; sl.kind = FrameValue::Kind::Object;
                        const Guid128 sUid{oid.hi ^ (0x534C4F5455494400ull + si), oid.lo ^ sceneMats[mid].uid.lo};
                        sl.objectVal.push_back({"uid", makeStr(sUid.toHex())});
                        sl.objectVal.push_back({"materialUID", makeStr(sceneMats[mid].uid.toHex())});
                        sl.objectVal.push_back({"index", makeInt(static_cast<i64>(si))});
                        slotsArr.arrayVal.push_back(std::move(sl));
                    }
                } else if (baseMaterialUid.isValid()) {
                    FrameValue sl{}; sl.kind = FrameValue::Kind::Object;
                    const Guid128 sUid{oid.hi ^ 0x534C4F5455494400ull, oid.lo ^ baseMaterialUid.lo};
                    sl.objectVal.push_back({"uid", makeStr(sUid.toHex())});
                    sl.objectVal.push_back({"materialUID", makeStr(baseMaterialUid.toHex())});
                    sl.objectVal.push_back({"index", makeInt(0)});
                    slotsArr.arrayVal.push_back(std::move(sl));
                }
                return slotsArr;
            };

            if (kinds[i] == EntityKind::Plant) {
                if (const auto* pp = scene.plantParams(eids[i])) {
                    FrameValue lib{}; lib.kind = FrameValue::Kind::Object;
                    lib.objectVal.push_back({"type", makeStr("tree")});
                    FrameValue pr{}; pr.kind = FrameValue::Kind::Object;
                    pr.objectVal.push_back({"type", makeStr(plants::plantPresetId(pp->preset))});
                    pr.objectVal.push_back({"detail", makeStr(pp->detail.empty() ? "procedural" : pp->detail)});
                    pr.objectVal.push_back({"height", makeDbl(pp->heightMm)});
                    pr.objectVal.push_back({"trunks", makeInt(pp->trunks)});
                    pr.objectVal.push_back({"spread", makeDbl(std::clamp(pp->spread, 0.0, 100.0))});
                    pr.objectVal.push_back({"conifer shape", makeDbl(std::clamp(pp->coniferShape, 0.0, 100.0))});
                    pr.objectVal.push_back({"branching", makeDbl(std::clamp(pp->branching, 0.0, 100.0))});
                    pr.objectVal.push_back({"crookedness", makeDbl(std::clamp(pp->crookedness, 0.0, 100.0))});
                    pr.objectVal.push_back({"trunk thickness", makeDbl(std::clamp(pp->trunkThickness, 0.0, 100.0))});
                    pr.objectVal.push_back({"seed", makeInt(pp->seed)});
                    pr.objectVal.push_back({"growth", makeDbl(std::clamp(pp->growth, 0.0, 100.0))});
                    pr.objectVal.push_back({"day of year", makeInt(static_cast<i64>(std::clamp<i64>(std::llround(pp->dayOfYear), 1ll, 365ll)))});
                    pr.objectVal.push_back({"twig thickness", makeDbl(std::clamp(pp->twigThickness, 0.0, 100.0))});
                    pr.objectVal.push_back({"leaf density", makeDbl(std::clamp(pp->density, 0.0, 100.0))});
                    pr.objectVal.push_back({"leaf slenderness", makeDbl(std::clamp(pp->leafSlenderness, 0.0, 100.0))});
                    lib.objectVal.push_back({"params", std::move(pr)});
                    lib.objectVal.push_back({"slots", buildLibrarySlotsVal(pp->librarySlots)});
                    objParams.objectVal.push_back({"library", std::move(lib)});
                    exportedAuthoringSpline = true; // Rebuild procedural plant on open
                }
            } else if (kinds[i] == EntityKind::StockAsset) {
                if (const auto* sap = scene.stockAssetParams(eids[i])) {
                    FrameValue lib{}; lib.kind = FrameValue::Kind::Object;
                    lib.objectVal.push_back({"type", makeStr(sap->kind)});
                    FrameValue pr{}; pr.kind = FrameValue::Kind::Object;
                    if (sap->kind == "human") {
                        pr.objectVal.push_back({"type", makeStr((sap->preset == "male" || sap->preset == "man") ? "man" : "woman")});
                        const char* pStr = (sap->pose == "sitting" || sap->pose == "sit") ? "sit"
                                         : ((sap->pose == "walking" || sap->pose == "walk") ? "walk" : "stand");
                        pr.objectVal.push_back({"pose", makeStr(pStr)});
                    } else {
                        pr.objectVal.push_back({"color preset", makeStr(sap->preset)});
                    }
                    lib.objectVal.push_back({"params", std::move(pr)});
                    lib.objectVal.push_back({"slots", buildLibrarySlotsVal(sap->librarySlots)});
                    objParams.objectVal.push_back({"library", std::move(lib)});
                }
            }
            if (isLight) {
                if (const LightParams* lp = scene.lightParams(eids[i]); lp && lp->kind == LightKind::Point) {
                    objParams.objectVal.push_back({"lightKind", makeStr("point")});
                }
            }
            if (const auto* sp = scene.splinePatchParams(eids[i]); sp && sp->hasPatchUV) {
                FrameValue puv{}; puv.kind = FrameValue::Kind::Object;
                puv.objectVal.emplace_back("version", FrameValue::makeInt(1));
                if (sp->patchUV.uid.isValid()) puv.objectVal.emplace_back("uid", makeStr(sp->patchUV.uid.toHex()));
                puv.objectVal.emplace_back("revision", frameJsonNumber(static_cast<f64>(sp->patchUV.revision)));
                auto encodeLoop = [&](const std::vector<Vec2d>& loop) {
                    if (loop.empty()) return FrameValue{};
                    FrameValue arr{}; arr.kind = FrameValue::Kind::Array;
                    arr.arrayVal.reserve(loop.size());
                    for (const Vec2d& uv : loop) {
                        FrameValue pt{}; pt.kind = FrameValue::Kind::Array;
                        pt.arrayVal.push_back(makeDbl(uv.x));
                        pt.arrayVal.push_back(makeDbl(uv.y));
                        arr.arrayVal.push_back(std::move(pt));
                    }
                    return arr;
                };
                if (!sp->patchUV.byIndex.empty()) {
                    FrameValue bi{}; bi.kind = FrameValue::Kind::Array;
                    for (const auto& loop : sp->patchUV.byIndex) bi.arrayVal.push_back(encodeLoop(loop));
                    puv.objectVal.push_back({"byIndex", std::move(bi)});
                }
                if (!sp->patchUV.byKey.empty()) {
                    FrameValue bk{}; bk.kind = FrameValue::Kind::Object;
                    for (const auto& [k, loop] : sp->patchUV.byKey) bk.objectVal.push_back({k, encodeLoop(loop)});
                    puv.objectVal.push_back({"byKey", std::move(bk)});
                }
                objParams.objectVal.push_back({"patchUV", std::move(puv)});
            }
            if (const auto* nSurfs = scene.namedSurfaces(eids[i]); nSurfs && !nSurfs->empty()) {
                FrameValue nsObj{}; nsObj.kind = FrameValue::Kind::Object;
                for (const auto& def : *nSurfs) {
                    FrameValue so{}; so.kind = FrameValue::Kind::Object;
                    if (!def.cellIndices.empty()) {
                        FrameValue cArr{}; cArr.kind = FrameValue::Kind::Array;
                        for (u32 ci : def.cellIndices) cArr.arrayVal.push_back(makeDbl(static_cast<f64>(ci)));
                        so.objectVal.push_back({"cells", std::move(cArr)});
                    }
                    if (!def.cellKeys.empty()) {
                        FrameValue kArr{}; kArr.kind = FrameValue::Kind::Array;
                        for (const auto& k : def.cellKeys) kArr.arrayVal.push_back(makeStr(k));
                        so.objectVal.push_back({"cellKeys", std::move(kArr)});
                    }
                    nsObj.objectVal.push_back({def.name, std::move(so)});
                }
                objParams.objectVal.push_back({"namedSurfaces", std::move(nsObj)});
            }
            if (const auto* mTags = scene.materialTags(eids[i]); mTags && !mTags->empty()) {
                FrameValue cmArr{}; cmArr.kind = FrameValue::Kind::Array;
                for (const auto& mt : *mTags) {
                    const bool hasPersist = mt.hasCells();
                    if (!hasPersist || mt.materialId >= sceneMats.size()) continue;
                    FrameValue entry{}; entry.kind = FrameValue::Kind::Object;
                    entry.objectVal.push_back({"material", makeStr(sceneMats[mt.materialId].uid.toHex())});
                    if (mt.tagUid.isValid()) entry.objectVal.push_back({"tagUid", makeStr(mt.tagUid.toHex())});
                    if (mt.faceIndices.empty() && mt.authoredFaceMaskBytes == 0u) entry.objectVal.push_back({"cellOnly", makeBool(true)});
                    if (!mt.surfaceName.empty()) entry.objectVal.push_back({"surface", makeStr(mt.surfaceName)});
                    if (!mt.surfaceNames.empty()) {
                        FrameValue sArr{}; sArr.kind = FrameValue::Kind::Array;
                        for (const auto& sn : mt.surfaceNames) sArr.arrayVal.push_back(makeStr(sn));
                        entry.objectVal.push_back({"surfaces", std::move(sArr)});
                    }
                    if (!mt.cellIndices.empty()) {
                        FrameValue cArr{}; cArr.kind = FrameValue::Kind::Array;
                        for (u32 ci : mt.cellIndices) cArr.arrayVal.push_back(makeDbl(static_cast<f64>(ci)));
                        entry.objectVal.push_back({"cells", std::move(cArr)});
                    }
                    if (!mt.cellKeys.empty()) {
                        FrameValue kArr{}; kArr.kind = FrameValue::Kind::Array;
                        for (const auto& ck : mt.cellKeys) kArr.arrayVal.push_back(makeStr(ck));
                        entry.objectVal.push_back({"cellKeys", std::move(kArr)});
                    }
                    cmArr.arrayVal.push_back(std::move(entry));
                }
                if (!cmArr.arrayVal.empty()) objParams.objectVal.push_back({"cellMasks", std::move(cmArr)});
            }
            FrameValue tagsArr{}; tagsArr.kind = FrameValue::Kind::Array;
            FrameValue opaqueState;
            const FrameValue* retainedTags = nullptr;
            bool hasPluginAuthoring = false;
            if (const auto* bytes = scene.opaqueObjectParams(eids[i]); bytes && decodeFrameValue(*bytes, opaqueState)) {
                const FrameValue* unwrappedOp = unwrapOpaqueAuthoring(opaqueState);
                retainedTags = unwrappedOp->findKey("tags");
                hasPluginAuthoring = unwrappedOp->findKey("plugin") != nullptr;
            }
            if (isEmptyPolyOwner) {
                objParams.objectVal.push_back({"emptyMesh", makeBool(true)});
            }
            // PWA nativeDecodePlan (index.html:65608) allows creaseAngle ONLY on polygon geometry
            // (including emptyMesh) or library assets without K::spline or plugin authoring.
            if (!exportedAuthoringSpline && !hasPluginAuthoring) {
                f64 angle = 44.0;
                if (isPolygonOwner && sourceMesh) angle = sourceMesh->creaseAngleDeg;
                else if (isPlant) {
                    if (const auto* pp = scene.plantParams(eids[i])) angle = pp->creaseAngleDeg;
                } else if (kinds[i] == EntityKind::StockAsset) {
                    if (const auto* sap = scene.stockAssetParams(eids[i])) angle = sap->creaseAngleDeg;
                }
                if (angle != 44.0) objParams.objectVal.push_back({"creaseAngle", makeDbl(angle)});
            }
            auto retainedTagUid = [&](std::string_view kind, size_t ordinal, Guid128 fallback) {
                Guid128 chosen = fallback;
                if (retainedTags && retainedTags->kind == FrameValue::Kind::Array) {
                    size_t index = 0;
                    for (const auto& tag : retainedTags->arrayVal) {
                        const auto* tagKind = tag.findKey("kind");
                        if (!tagKind || tagKind->kind != FrameValue::Kind::String || tagKind->strVal != kind) continue;
                        if (index++ != ordinal) continue;
                        const auto* uid = tag.findKey("uid");
                        if (uid && uid->kind == FrameValue::Kind::String) {
                            if (const auto id = Guid128::fromHex(uid->strVal); id && id->isValid()) chosen = *id;
                        }
                        break;
                    }
                }
                // Share the unified claimTag/usedTagUids registry with MaterialFaceTag and UV tags
                // so no two exported tag records can ever collide (C-109 / C53-02).
                if (claimTag(chosen)) return chosen;
                if (chosen != fallback && claimTag(fallback)) return fallback;
                return makeUniqueTagUid(oid, chosen, 0x52455441494E4544ull, static_cast<u64>(ordinal));
            };
            if (const MorphTag* mt = scene.morphTag(eids[i])) {
                const Guid128 morphUid{oid.hi ^ 0x4D4F525048544147ull, oid.lo ^ 0x517CC1B727220A95ull};
                FrameValue tv{}; tv.kind = FrameValue::Kind::Object;
                tv.objectVal.push_back({"uid", makeStr(!mt->uid.empty() ? mt->uid : morphUid.toHex())});
                tv.objectVal.push_back({"kind", makeStr("morph")});
                tv.objectVal.push_back({"domain", makeStr(mt->isSplineDomain ? "spline" : "polygon")});
                const MorphMode saveMode = mt->editSession.active ? mt->editSession.origMode : mt->mode;
                const u32 saveActiveIdx = mt->editSession.active ? mt->editSession.origActivePoseIndex : mt->activePoseIndex;
                std::string actId = mt->editSession.active
                                        ? (saveActiveIdx < mt->poses.size() ? mt->poses[saveActiveIdx].id : std::string{})
                                        : mt->activePoseId;
                if (actId.empty() && saveActiveIdx < mt->poses.size()) actId = mt->poses[saveActiveIdx].id;
                if (!actId.empty()) tv.objectVal.push_back({"active", makeStr(actId)});
                FrameValue prObj{}; prObj.kind = FrameValue::Kind::Object;
                prObj.objectVal.push_back({"mode", makeStr(saveMode == MorphMode::Solve ? "Solve" : (saveMode == MorphMode::Edit ? "Edit" : "Modelling"))});
                const SplineCageData* refCage = nullptr;
                if (mt->isSplineDomain) {
                    if (!mt->restCage.vertices.empty()) refCage = &mt->restCage;
                    else if (const auto* sdOwn = scene.splineData(eids[i]); sdOwn && !sdOwn->cage.vertices.empty()) {
                        refCage = &sdOwn->cage;
                    } else {
                        for (EntityId ch : scene.childrenOf(eids[i])) {
                            if (const auto* sdCh = scene.splineData(ch); sdCh && !sdCh->cage.vertices.empty()) {
                                refCage = &sdCh->cage;
                                break;
                            }
                        }
                    }
                }
                FrameValue pArr{}; pArr.kind = FrameValue::Kind::Array;
                for (size_t pi = 0; pi < mt->poses.size(); ++pi) {
                    const auto& mp = mt->poses[pi];
                    const f64 saveWeight = (mt->editSession.active && pi < mt->editSession.origWeights.size())
                                               ? mt->editSession.origWeights[pi]
                                               : mp.weight;
                    if (!mp.name.empty()) prObj.objectVal.push_back({mp.name, makeDbl(saveWeight)});
                    FrameValue pv{}; pv.kind = FrameValue::Kind::Object;
                    pv.objectVal.push_back({"id", makeStr(!mp.id.empty() ? mp.id : ("pose_" + std::to_string(pi)))});
                    pv.objectVal.push_back({"name", makeStr(mp.name)});
                    pv.objectVal.push_back({"weight", makeDbl(saveWeight)});
                    pv.objectVal.push_back({"min", makeDbl(mp.minWeight)});
                    pv.objectVal.push_back({"max", makeDbl(mp.maxWeight)});
                    pv.objectVal.push_back({"nativeCurves", makeBool(mp.nativeCurves)});
                    pv.objectVal.push_back({"interpolation", makeStr(mp.interp == MorphInterp::Arc ? "Arc" : (mp.interp == MorphInterp::Spline ? "Spline" : "Linear"))});
                    auto encodeMorphFrame = [&](const MorphRegionFrame& fr) -> FrameValue {
                        FrameValue fObj{}; fObj.kind = FrameValue::Kind::Object;
                        FrameValue aObj{}; aObj.kind = FrameValue::Kind::Object;
                        FrameValue aIds{}; aIds.kind = FrameValue::Kind::Array;
                        for (const auto& id : fr.anchor.ids) aIds.arrayVal.push_back(makeStr(id));
                        FrameValue aW{}; aW.kind = FrameValue::Kind::Array;
                        for (f64 w : fr.anchor.w) aW.arrayVal.push_back(makeDbl(w));
                        aObj.objectVal.push_back({"ids", std::move(aIds)});
                        aObj.objectVal.push_back({"w", std::move(aW)});
                        if (fr.anchor.hasOffset) {
                            const f64 offScale = (fr.anchor.ids.size() <= 1u) ? sceneToMmScale : 1.0;
                            FrameValue offA{}; offA.kind = FrameValue::Kind::Array;
                            offA.arrayVal.push_back(makeDbl(fr.anchor.offset.x * offScale));
                            offA.arrayVal.push_back(makeDbl(fr.anchor.offset.y * offScale));
                            offA.arrayVal.push_back(makeDbl(fr.anchor.offset.z * offScale));
                            aObj.objectVal.push_back({"offset", std::move(offA)});
                        }
                        FrameValue axArr{}; axArr.kind = FrameValue::Kind::Array;
                        for (size_t ai = 0; ai < 3u; ++ai) axArr.arrayVal.push_back(makeStr(fr.axes[ai]));
                        fObj.objectVal.push_back({"anchor", std::move(aObj)});
                        fObj.objectVal.push_back({"axes", std::move(axArr)});
                        return fObj;
                    };

                    bool emittedRegionKeys = false;
                    if ((mp.hasKeysField || !mp.keys.empty()) && mp.deltas.empty() && mp.handleDeltas.empty()) {
                        FrameValue kArr{}; kArr.kind = FrameValue::Kind::Array;
                        kArr.arrayVal.reserve(mp.keys.size());
                        for (const auto& kf : mp.keys) {
                            FrameValue kObj{}; kObj.kind = FrameValue::Kind::Object;
                            kObj.objectVal.push_back({"q", makeDbl(kf.q)});
                            if (kf.hasSlopeIn)  kObj.objectVal.push_back({"slopeIn", makeDbl(kf.slopeIn)});
                            if (kf.hasSlopeOut) kObj.objectVal.push_back({"slopeOut", makeDbl(kf.slopeOut)});
                            FrameValue rArr{}; rArr.kind = FrameValue::Kind::Array;
                            rArr.arrayVal.reserve(kf.regions.size());
                            for (const auto& rop : kf.regions) {
                                FrameValue rObj{}; rObj.kind = FrameValue::Kind::Object;
                                FrameValue idsArr{}; idsArr.kind = FrameValue::Kind::Array;
                                std::string joined;
                                for (const auto& id : rop.ids) {
                                    if (!joined.empty()) joined.push_back('|');
                                    joined += id;
                                    idsArr.arrayVal.push_back(makeStr(id));
                                }
                                rObj.objectVal.push_back({"ids", std::move(idsArr)});
                                if (!rop.supportKey.empty() && rop.supportKey != joined) {
                                    rObj.objectVal.push_back({"_key", makeStr(rop.supportKey)});
                                }
                                rObj.objectVal.push_back({"frame", encodeMorphFrame(rop.frame)});
                                if (rop.referenceFrame) rObj.objectVal.push_back({"referenceFrame", makeBool(true)});
                                FrameValue rv{}; rv.kind = FrameValue::Kind::Array;
                                for (size_t k = 0; k < 4u; ++k) rv.arrayVal.push_back(makeDbl(rop.r[k]));
                                FrameValue tv3{}; tv3.kind = FrameValue::Kind::Array;
                                tv3.arrayVal.push_back(makeDbl(rop.t.x)); tv3.arrayVal.push_back(makeDbl(rop.t.y)); tv3.arrayVal.push_back(makeDbl(rop.t.z));
                                FrameValue sv3{}; sv3.kind = FrameValue::Kind::Array;
                                sv3.arrayVal.push_back(makeDbl(rop.s.x)); sv3.arrayVal.push_back(makeDbl(rop.s.y)); sv3.arrayVal.push_back(makeDbl(rop.s.z));
                                rObj.objectVal.push_back({"r", std::move(rv)});
                                rObj.objectVal.push_back({"t", std::move(tv3)});
                                rObj.objectVal.push_back({"s", std::move(sv3)});
                                rArr.arrayVal.push_back(std::move(rObj));
                            }
                            kObj.objectVal.push_back({"regions", std::move(rArr)});
                            kArr.arrayVal.push_back(std::move(kObj));
                        }
                        pv.objectVal.push_back({"keys", std::move(kArr)});
                        emittedRegionKeys = true;
                    }
                    if (!mp.curveMeta.empty()) {
                        auto encodeTriple = [&](u8 mask, const std::array<f64, 3>& arr, f64 scale) -> FrameValue {
                            FrameValue out{}; out.kind = FrameValue::Kind::Array;
                            for (size_t a = 0; a < 3u; ++a) {
                                if (mask & static_cast<u8>(1u << a)) {
                                    out.arrayVal.push_back(makeDbl(arr[a] * scale));
                                } else {
                                    FrameValue nl{}; nl.kind = FrameValue::Kind::Null;
                                    out.arrayVal.push_back(std::move(nl));
                                }
                            }
                            return out;
                        };
                        FrameValue cmObj{}; cmObj.kind = FrameValue::Kind::Object;
                        for (const auto& entry : mp.curveMeta) {
                            FrameValue rowsArr{}; rowsArr.kind = FrameValue::Kind::Array;
                            for (const auto& km : entry.keys) {
                                FrameValue row{}; row.kind = FrameValue::Kind::Array;
                                FrameValue fInt{}; fInt.kind = FrameValue::Kind::Int; fInt.intVal = km.frame;
                                row.arrayVal.push_back(std::move(fInt));
                                FrameValue ko{}; ko.kind = FrameValue::Kind::Object;
                                if (km.hasAxes) {
                                    FrameValue axA{}; axA.kind = FrameValue::Kind::Array;
                                    for (u8 ax : km.axes) {
                                        FrameValue av{}; av.kind = FrameValue::Kind::Int; av.intVal = ax;
                                        axA.arrayVal.push_back(std::move(av));
                                    }
                                    ko.objectVal.push_back({"axes", std::move(axA)});
                                }
                                if (km.hasModes) {
                                    FrameValue mA{}; mA.kind = FrameValue::Kind::Array;
                                    for (size_t a = 0; a < 3u; ++a) mA.arrayVal.push_back(makeStr(km.modesSoft[a] ? "soft" : "hard"));
                                    ko.objectVal.push_back({"modes", std::move(mA)});
                                }
                                if (km.hasAuto) {
                                    FrameValue aA{}; aA.kind = FrameValue::Kind::Array;
                                    for (size_t a = 0; a < 3u; ++a) aA.arrayVal.push_back(makeBool(km.autoFlags[a]));
                                    ko.objectVal.push_back({"auto", std::move(aA)});
                                }
                                if (km.hasHin)  ko.objectVal.push_back({"hin",  encodeTriple(km.hinMask,  km.hin,  sceneToMmScale)});
                                if (km.hasHout) ko.objectVal.push_back({"hout", encodeTriple(km.houtMask, km.hout, sceneToMmScale)});
                                if (km.hasTin)  ko.objectVal.push_back({"tin",  encodeTriple(km.tinMask,  km.tin,  1.0)});
                                if (km.hasTout) ko.objectVal.push_back({"tout", encodeTriple(km.toutMask, km.tout, 1.0)});
                                if (km.hasInterp) ko.objectVal.push_back({"interp", makeStr(km.interpSoft ? "soft" : "hard")});
                                row.arrayVal.push_back(std::move(ko));
                                rowsArr.arrayVal.push_back(std::move(row));
                            }
                            cmObj.objectVal.push_back({entry.path, std::move(rowsArr)});
                        }
                        pv.objectVal.push_back({"curveMeta", std::move(cmObj)});
                    }
                    if (!mp.transformGroups.empty()) {
                        FrameValue tgArr{}; tgArr.kind = FrameValue::Kind::Array;
                        for (const auto& grp : mp.transformGroups) {
                            FrameValue gObj{}; gObj.kind = FrameValue::Kind::Object;
                            FrameValue idsA{}; idsA.kind = FrameValue::Kind::Array;
                            for (const auto& id : grp.ids) idsA.arrayVal.push_back(makeStr(id));
                            gObj.objectVal.push_back({"ids", std::move(idsA)});
                            gObj.objectVal.push_back({"frame", encodeMorphFrame(grp.frame)});
                            tgArr.arrayVal.push_back(std::move(gObj));
                        }
                        pv.objectVal.push_back({"transformGroups", std::move(tgArr)});
                    }
                    if (!emittedRegionKeys) {
                        // Point Morph poses must omit `keys` (Web rejects `keys` + non-empty `deltas`, BUG-P036)
                        FrameValue dArr{}; dArr.kind = FrameValue::Kind::Array;
                        std::unordered_set<std::string> emittedKeys;
                        for (const auto& [vi, delta] : mp.deltas) {
                            std::string keyStr;
                            if (mt->isSplineDomain && refCage && vi < refCage->vertices.size() && !refCage->vertices[vi].id.empty()) {
                                const std::string& rawId = refCage->vertices[vi].id;
                                keyStr = (rawId.rfind("v:", 0) == 0) ? rawId : ("v:" + rawId);
                            } else if (mt->isSplineDomain) {
                                keyStr = "v:v" + std::to_string(vi);
                            } else {
                                const u32 srcVi = rows && vi < sourceMesh->positions.size() ? rows->source(vi) : vi;
                                keyStr = (srcVi < mt->polygonVertexIds.size() && !mt->polygonVertexIds[srcVi].empty())
                                             ? mt->polygonVertexIds[srcVi]
                                             : std::to_string(srcVi);
                            }
                            if (!emittedKeys.insert(keyStr).second) continue;
                            FrameValue row{}; row.kind = FrameValue::Kind::Array;
                            row.arrayVal.push_back(makeStr(std::move(keyStr)));
                            FrameValue dv{}; dv.kind = FrameValue::Kind::Array;
                            dv.arrayVal.push_back(makeDbl(delta.x * sceneToMmScale));
                            dv.arrayVal.push_back(makeDbl(delta.y * sceneToMmScale));
                            dv.arrayVal.push_back(makeDbl(delta.z * sceneToMmScale));
                            row.arrayVal.push_back(std::move(dv));
                            dArr.arrayVal.push_back(std::move(row));
                        }
                        for (const auto& [hk, hdelta] : mp.handleDeltas) {
                            if (!emittedKeys.insert(hk).second) continue;
                            FrameValue row{}; row.kind = FrameValue::Kind::Array;
                            row.arrayVal.push_back(makeStr(hk));
                            FrameValue dv{}; dv.kind = FrameValue::Kind::Array;
                            dv.arrayVal.push_back(makeDbl(hdelta.x * sceneToMmScale));
                            dv.arrayVal.push_back(makeDbl(hdelta.y * sceneToMmScale));
                            dv.arrayVal.push_back(makeDbl(hdelta.z * sceneToMmScale));
                            row.arrayVal.push_back(std::move(dv));
                            dArr.arrayVal.push_back(std::move(row));
                        }
                        pv.objectVal.push_back({"deltas", std::move(dArr)});
                    } else {
                        // Region Morph poses require `deltas: []` in Web authoring validation!
                        FrameValue emptyDeltas{}; emptyDeltas.kind = FrameValue::Kind::Array;
                        pv.objectVal.push_back({"deltas", std::move(emptyDeltas)});
                    }
                    pArr.arrayVal.push_back(std::move(pv));
                }
                if (!mt->isSplineDomain && !mt->polygonVertexIds.empty()) {
                    FrameValue vIdsArr{}; vIdsArr.kind = FrameValue::Kind::Array;
                    vIdsArr.arrayVal.reserve(mt->polygonVertexIds.size());
                    for (const auto& vid : mt->polygonVertexIds) vIdsArr.arrayVal.push_back(makeStr(vid));
                    tv.objectVal.push_back({"vertexIds", std::move(vIdsArr)});
                }
                tv.objectVal.push_back({"params", std::move(prObj)});
                tv.objectVal.push_back({"poses", std::move(pArr)});
                if (mt->isSplineDomain) {
                    if (refCage && !refCage->vertices.empty()) {
                        FrameValue refObj{}; refObj.kind = FrameValue::Kind::Object;
                        FrameValue verV{}; verV.kind = FrameValue::Kind::Int; verV.intVal = 2;
                        FrameValue nxtV{}; nxtV.kind = FrameValue::Kind::Int; nxtV.intVal = std::max<u32>(refCage->nextId, static_cast<u32>(refCage->vertices.size() + refCage->segments.size() + 2u));
                        refObj.objectVal.push_back({"version", std::move(verV)});
                        refObj.objectVal.push_back({"next", std::move(nxtV)});
                        FrameValue apObj{}; apObj.kind = FrameValue::Kind::Object;
                        apObj.objectVal.push_back({"angle", makeDbl(refCage->approxAngle > 0.0 ? refCage->approxAngle : 10.0)});
                        refObj.objectVal.push_back({"approximation", std::move(apObj)});
                        FrameValue fhObj{}; fhObj.kind = FrameValue::Kind::Object;
                        for (const auto& fh : refCage->freeHandles) {
                            if (fh.vertex >= refCage->vertices.size()) continue;
                            const std::string& vid = !refCage->vertices[fh.vertex].id.empty()
                                                         ? refCage->vertices[fh.vertex].id
                                                         : ("v" + std::to_string(fh.vertex));
                            FrameValue entry{}; entry.kind = FrameValue::Kind::Object;
                            if (dot(fh.in, fh.in) > 0.0) {
                                FrameValue iv{}; iv.kind = FrameValue::Kind::Array;
                                iv.arrayVal.push_back(makeDbl(fh.in.x * sceneToMmScale));
                                iv.arrayVal.push_back(makeDbl(fh.in.y * sceneToMmScale));
                                iv.arrayVal.push_back(makeDbl(fh.in.z * sceneToMmScale));
                                entry.objectVal.push_back({"in", std::move(iv)});
                            }
                            if (dot(fh.out, fh.out) > 0.0) {
                                FrameValue ov{}; ov.kind = FrameValue::Kind::Array;
                                ov.arrayVal.push_back(makeDbl(fh.out.x * sceneToMmScale));
                                ov.arrayVal.push_back(makeDbl(fh.out.y * sceneToMmScale));
                                ov.arrayVal.push_back(makeDbl(fh.out.z * sceneToMmScale));
                                entry.objectVal.push_back({"out", std::move(ov)});
                            }
                            if (!entry.objectVal.empty()) fhObj.objectVal.push_back({vid, std::move(entry)});
                        }
                        refObj.objectVal.push_back({"freeHandles", std::move(fhObj)});
                        FrameValue vertsObj{}; vertsObj.kind = FrameValue::Kind::Object;
                        std::vector<std::string> vIds(refCage->vertices.size());
                        for (size_t vi = 0; vi < refCage->vertices.size(); ++vi) {
                            vIds[vi] = !refCage->vertices[vi].id.empty() ? refCage->vertices[vi].id : ("v" + std::to_string(vi));
                            FrameValue pArrV{}; pArrV.kind = FrameValue::Kind::Array;
                            pArrV.arrayVal.push_back(makeDbl(refCage->vertices[vi].pos.x * sceneToMmScale));
                            pArrV.arrayVal.push_back(makeDbl(refCage->vertices[vi].pos.y * sceneToMmScale));
                            pArrV.arrayVal.push_back(makeDbl(refCage->vertices[vi].pos.z * sceneToMmScale));
                            vertsObj.objectVal.push_back({vIds[vi], std::move(pArrV)});
                        }
                        refObj.objectVal.push_back({"vertices", std::move(vertsObj)});
                        FrameValue segsObj{}; segsObj.kind = FrameValue::Kind::Object;
                        std::vector<std::string> sIds(refCage->segments.size());
                        for (size_t si = 0; si < refCage->segments.size(); ++si) {
                            const auto& sg = refCage->segments[si];
                            if (sg.a >= vIds.size() || sg.b >= vIds.size()) continue;
                            sIds[si] = !sg.id.empty() ? sg.id : ("e" + std::to_string(si));
                            FrameValue sgObj{}; sgObj.kind = FrameValue::Kind::Object;
                            sgObj.objectVal.push_back({"id", makeStr(sIds[si])});
                            sgObj.objectVal.push_back({"a", makeStr(vIds[sg.a])});
                            sgObj.objectVal.push_back({"b", makeStr(vIds[sg.b])});
                            FrameValue haV{}; haV.kind = FrameValue::Kind::Array;
                            haV.arrayVal.push_back(makeDbl(sg.ha.x * sceneToMmScale));
                            haV.arrayVal.push_back(makeDbl(sg.ha.y * sceneToMmScale));
                            haV.arrayVal.push_back(makeDbl(sg.ha.z * sceneToMmScale));
                            sgObj.objectVal.push_back({"ha", std::move(haV)});
                            FrameValue hbV{}; hbV.kind = FrameValue::Kind::Array;
                            hbV.arrayVal.push_back(makeDbl(sg.hb.x * sceneToMmScale));
                            hbV.arrayVal.push_back(makeDbl(sg.hb.y * sceneToMmScale));
                            hbV.arrayVal.push_back(makeDbl(sg.hb.z * sceneToMmScale));
                            sgObj.objectVal.push_back({"hb", std::move(hbV)});
                            if (sg.hasSoft) sgObj.objectVal.push_back({"soft", makeBool(sg.soft)});
                            if (sg.hasBoundary) sgObj.objectVal.push_back({"boundary", makeBool(sg.boundary)});
                            if (!sg.sequence.empty()) sgObj.objectVal.push_back({"sequence", makeStr(sg.sequence)});
                            if (sg.approxAngle.has_value()) {
                                FrameValue sapObj{}; sapObj.kind = FrameValue::Kind::Object;
                                sapObj.objectVal.push_back({"angle", makeDbl(*sg.approxAngle)});
                                sgObj.objectVal.push_back({"approximation", std::move(sapObj)});
                            }
                            segsObj.objectVal.push_back({sIds[si], std::move(sgObj)});
                        }
                        refObj.objectVal.push_back({"segments", std::move(segsObj)});
                        FrameValue seqsArr{}; seqsArr.kind = FrameValue::Kind::Array;
                        for (const auto& sq : refCage->sequences) {
                            FrameValue qObj{}; qObj.kind = FrameValue::Kind::Object;
                            qObj.objectVal.push_back({"id", makeStr(sq.id)});
                            qObj.objectVal.push_back({"closed", makeBool(sq.closed)});
                            if (sq.first < vIds.size()) qObj.objectVal.push_back({"first", makeStr(vIds[sq.first])});
                            FrameValue qsArr{}; qsArr.kind = FrameValue::Kind::Array;
                            for (u32 sei : sq.segments) {
                                if (sei < sIds.size() && !sIds[sei].empty()) qsArr.arrayVal.push_back(makeStr(sIds[sei]));
                            }
                            qObj.objectVal.push_back({"segments", std::move(qsArr)});
                            seqsArr.arrayVal.push_back(std::move(qObj));
                        }
                        refObj.objectVal.push_back({"sequences", std::move(seqsArr)});
                        tv.objectVal.push_back({"reference", std::move(refObj)});
                    }
                }
                tagsArr.arrayVal.push_back(std::move(tv));
            }
            if (const auto* cts = scene.curvatureTags(eids[i])) {
                for (size_t ci = 0; ci < cts->size(); ++ci) {
                    const CurvatureTag& ct = (*cts)[ci];
                    const Guid128 tagUid = retainedTagUid("curvature", ci,
                        Guid128{oid.hi ^ (0x4355525654414700ull + ci * 0x9E3779B9ull),
                                oid.lo ^ (static_cast<u64>(ci + 1) * 0xBF58476D1CE4E5B9ull)});
                    FrameValue tv{}; tv.kind = FrameValue::Kind::Object;
                    tv.objectVal.push_back({"kind", makeStr("curvature")});
                    tv.objectVal.push_back({"uid", makeStr(tagUid.toHex())});
                    FrameValue pr{}; pr.kind = FrameValue::Kind::Object;
                    pr.objectVal.push_back({"mode", makeStr(ct.mode == CurvatureMode::Gaussian ? "Gaussian" : "Bend")});
                    pr.objectVal.push_back({"smooth", makeDbl(ct.smooth * sceneToMmScale)});
                    pr.objectVal.push_back({"retopology", makeBool(ct.retopology)});
                    pr.objectVal.push_back({"angle", makeDbl(ct.angleDeg)});
                    pr.objectVal.push_back({"deviation", makeDbl(ct.deviation * sceneToMmScale)});
                    tv.objectVal.push_back({"params", std::move(pr)});
                    if (!ct.maskedFaces.empty()) {
                        // Canonical web binary bitmask at address(tagUid, K::faces) (index.html:40697!)
                        u32 maxFace = 0;
                        for (u32 fi : ct.maskedFaces) maxFace = std::max(maxFace, fi);
                        std::vector<u8> maskBytes((static_cast<size_t>(maxFace) + 8u) / 8u, 0u);
                        for (u32 fi : ct.maskedFaces) maskBytes[fi >> 3] |= static_cast<u8>(1u << (fi & 7u));
                        emit(address(tagUid, K::faces), RecordType::Bytes, maskBytes);
                        tv.objectVal.push_back({"mask", makeStr(tagUid.toHex())});
                    }
                    tagsArr.arrayVal.push_back(std::move(tv));
                }
            }
            if (const QuadPatchTag* qt = scene.quadPatchTag(eids[i])) {
                const Guid128 tagUid = retainedTagUid("quad_patch", 0u,
                    Guid128{oid.hi ^ 0x5155414450415443ull, oid.lo ^ 0x9E3779B97F4A7C15ull});
                FrameValue tv{}; tv.kind = FrameValue::Kind::Object;
                tv.objectVal.push_back({"kind", makeStr("quad_patch")});
                tv.objectVal.push_back({"uid", makeStr(tagUid.toHex())});
                FrameValue pr{}; pr.kind = FrameValue::Kind::Object;
                pr.objectVal.push_back({"cells", makeDbl(static_cast<f64>(qt->cells))});
                tv.objectVal.push_back({"params", std::move(pr)});
                tagsArr.arrayVal.push_back(std::move(tv));
            }
            // Re-merge opaque per-object parameters (plugin, pluginRecords, non-native tags, etc., BUG-C017)
            if (const auto* opBytes = scene.opaqueObjectParams(eids[i]); opBytes && !opBytes->empty()) {
                FrameValue opVal{};
                if (decodeFrameValue(*opBytes, opVal) && opVal.kind == FrameValue::Kind::Object) {
                    for (auto& [pk, pv] : unwrapOpaqueAuthoring(opVal)->objectVal) {
                        if (pk == "tags" && pv.kind == FrameValue::Kind::Array) {
                            std::vector<FrameValue> ordered;
                            std::vector<bool> used(tagsArr.arrayVal.size(), false);
                            for (auto& metadata : pv.arrayVal) {
                                const auto* kind = metadata.findKey("kind");
                                if (!kind || kind->kind != FrameValue::Kind::String) continue;
                                const bool nativeTag = kind->strVal == "morph" || kind->strVal == "curvature" || kind->strVal == "quad_patch";
                                if (!nativeTag) { ordered.push_back(std::move(metadata)); continue; }
                                for (size_t t = 0; t < tagsArr.arrayVal.size(); ++t) {
                                    auto& tag = tagsArr.arrayVal[t];
                                    const auto* generatedKind = tag.findKey("kind");
                                    if (used[t] || !generatedKind || generatedKind->strVal != kind->strVal) continue;
                                    for (auto& [key, value] : metadata.objectVal) {
                                        if (key == "vertexIds" && value.kind == FrameValue::Kind::Array && value.arrayVal.size() != sourceVertexCount) continue;
                                        if (!tag.findKey(key)) tag.objectVal.emplace_back(key, std::move(value));
                                    }
                                    used[t] = true;
                                    ordered.push_back(std::move(tag));
                                    break;
                                }
                            }
                            for (size_t t = 0; t < tagsArr.arrayVal.size(); ++t) if (!used[t]) ordered.push_back(std::move(tagsArr.arrayVal[t]));
                            tagsArr.arrayVal = std::move(ordered);
                        } else if (objParams.findKey(pk) == nullptr) {
                            objParams.objectVal.push_back({pk, std::move(pv)});
                        }
                    }
                }
            }
            if (!tagsArr.arrayVal.empty()) objParams.objectVal.push_back({"tags", std::move(tagsArr)});
            if (const SplinePhysicsTag* pt = scene.physicsTag(eids[i])) {
                objParams.objectVal.emplace_back("physics", physicsConfig(scene, eids[i], *pt, sceneToMmScale));
            }
            // Keep native-only authored controls in a standard typed opaque
            // AuthorData record, which survives the Web's SPL1 default filter.
            FrameValue native{}; native.kind = FrameValue::Kind::Object;
            if (const auto* camera = scene.cameraParams(eids[i]); camera && kinds[i] == EntityKind::Camera) {
                const CameraParams defaults{};
                if (camera->fovDeg != defaults.fovDeg) native.objectVal.emplace_back("fov", makeDbl(camera->fovDeg));
                if (camera->nearClip != defaults.nearClip) native.objectVal.emplace_back("near", makeDbl(camera->nearClip));
                if (camera->farClip != defaults.farClip) native.objectVal.emplace_back("far", makeDbl(camera->farClip));
                if (camera->projection != defaults.projection) native.objectVal.emplace_back("projection", makeStr(camera->projection));
                if (!native.objectVal.empty()) native.objectVal.emplace_back("kind", makeStr("camera"));
            } else if (const auto* light = scene.lightParams(eids[i]); light && isLight) {
                const Vec3f kelvin = kelvinToLinearRgb(linearRgbToKelvin(light->color));
                if (light->color.x != kelvin.x || light->color.y != kelvin.y || light->color.z != kelvin.z) {
                    FrameValue rgb{}; rgb.kind = FrameValue::Kind::Array;
                    rgb.arrayVal = {makeDbl(light->color.x), makeDbl(light->color.y), makeDbl(light->color.z)};
                    native.objectVal.emplace_back("rgb", std::move(rgb));
                }
                if (light->kind == LightKind::Point) native.objectVal.emplace_back("point", makeBool(true));
                if (!light->showHelper) native.objectVal.emplace_back("showHelper", makeBool(false));
                if (!native.objectVal.empty()) native.objectVal.emplace_back("kind", makeStr("light"));
            }
            const AuthorEnvelope* originalEnvelope = scene.authorData().find(oid);
            // Empty authoring tables allocate buckets and sentinels on MSVC.
            if (originalEnvelope || !native.objectVal.empty()) {
                AuthorEnvelope authoring;
                if (originalEnvelope) authoring = *originalEnvelope;
                std::string extensionId;
                for (auto it = authoring.records.begin(); it != authoring.records.end();) {
                    FrameValue prior;
                    if (it->second.kind == "opaque" && it->second.format == kNativeParametersFormat && it->second.payloadVersion == 1.0 &&
                        decodeFrameValue(it->second.rawDataValue, prior) && validNativeParameters(prior) &&
                        prior.findKey("kind")->strVal == nativeParameterKind(kinds[i])) {
                        if (!extensionId.empty()) return false; // Conflicting reserved records are not overwritten.
                        extensionId = it->first;
                        it = authoring.records.erase(it);
                    } else ++it;
                }
                if (!native.objectVal.empty()) {
                    if (!validNativeParameters(native)) return false;
                    if (extensionId.empty()) {
                        // Never overwrite a user-authored record or reuse a tombstone.
                        for (u64 attempt = 0;; ++attempt) {
                            Guid128 id{mixHash64(oid.hi ^ 0x4E41544956455041ull ^ attempt), mixHash64(oid.lo ^ 0x52414D4554455253ull ^ attempt)};
                            extensionId = id.toHex();
                            if (id.isValid() && !authoring.records.contains(extensionId) && !authoring.retired.contains(extensionId)) break;
                        }
                    }
                    const AuthorRecord* previous = originalEnvelope && originalEnvelope->records.contains(extensionId)
                        ? &originalEnvelope->records.at(extensionId) : nullptr;
                    AuthorRecord record = previous ? *previous : AuthorRecord{};
                    record.id = extensionId;
                    if (record.name.empty()) record.name = "Native authoring parameters";
                    record.kind = "opaque";
                    record.format = kNativeParametersFormat;
                    record.payloadVersion = 1.0;
                    FrameValue prior;
                    const bool changed = !previous || !decodeFrameValue(previous->rawDataValue, prior) || !sameNativeParameters(prior, native);
                    if (changed && !encodeFrameValue(native, record.rawDataValue)) return false;
                    record.revision = changed ? ++authoring.revision : previous->revision;
                    authoring.records.emplace(extensionId, std::move(record));
                } else if (!extensionId.empty()) {
                    authoring.retired.insert(extensionId);
                    ++authoring.revision;
                }
                if (authoring.revision || !authoring.records.empty() || !authoring.retired.empty()) {
                    FrameValue envelope = editor::author::authorEnvelopeValue(authoring);
                    std::vector<u8> encodedEnvelope;
                    if (!encodeFrameValue(envelope, encodedEnvelope) || encodedEnvelope.size() > 4u * 1024u * 1024u) return false;
                    objParams.objectVal.push_back({"authorData", std::move(envelope)});
                }
            }
            // Emit canonical web per-object parameters.animation (`[[path, framePackTrack], ...]`) for PSR & property tracks
            // Preserves full Bezier tangents (tin/hin/tout/hout), per-axis modes (soft/hard/step) and auto flags!
            {
                auto interpToWebStr = [](InterpMode m) -> const char* {
                    if (m == InterpMode::Linear) return "hard";
                    if (m == InterpMode::Step)   return "step";
                    return "soft";
                };
                auto findKeyExact = [](const AnimationTrack* t, f64 f) -> const Keyframe* {
                    if (!t) return nullptr;
                    for (const auto& k : t->keys) {
                        if (std::abs(k.frame - f) < 1e-6) return &k;
                    }
                    return nullptr;
                };

                FrameValue animArr{}; animArr.kind = FrameValue::Kind::Array;
                auto emitVec3Anim = [&](const char* pathName, AnimChannelKind c0, AnimChannelKind c1, AnimChannelKind c2, f64 valScale, const Vec3d& authoredFallback) {
                    const AnimationTrack* ts[3] = {
                        scene.animation().findTrack(oid, c0),
                        scene.animation().findTrack(oid, c1),
                        scene.animation().findTrack(oid, c2)
                    };
                    if ((!ts[0] || ts[0]->keys.empty()) && (!ts[1] || ts[1]->keys.empty()) && (!ts[2] || ts[2]->keys.empty())) return;
                    const f64 fallback[3] = {authoredFallback.x, authoredFallback.y, authoredFallback.z};
                    std::vector<f64> fs;
                    for (const AnimationTrack* t : ts) {
                        if (!t) continue;
                        for (const auto& k : t->keys) fs.push_back(k.frame);
                    }
                    std::sort(fs.begin(), fs.end());
                    fs.erase(std::unique(fs.begin(), fs.end(), [](f64 a, f64 b) { return std::abs(a - b) < 1e-6; }), fs.end());
                    FrameValue trObj{}; trObj.kind = FrameValue::Kind::Object;
                    trObj.objectVal.push_back({"kind", makeStr("number")});
                    trObj.objectVal.push_back({"dimensions", makeInt(3)});
                    {
                        FrameValue baseA{}; baseA.kind = FrameValue::Kind::Array;
                        for (int a = 0; a < 3; ++a) {
                            baseA.arrayVal.push_back(makeDbl((ts[a] ? ts[a]->evaluate(fs.front()) : fallback[a]) * valScale));
                        }
                        trObj.objectVal.push_back({"base", std::move(baseA)});
                    }
                    FrameValue keysA{}; keysA.kind = FrameValue::Kind::Array;
                    for (size_t fi = 0; fi < fs.size(); ++fi) {
                        const f64 f = fs[fi];
                        const Keyframe* ks[3] = {findKeyExact(ts[0], f), findKeyExact(ts[1], f), findKeyExact(ts[2], f)};
                        FrameValue kPair{}; kPair.kind = FrameValue::Kind::Array;
                        kPair.arrayVal.push_back(makeDbl(f));
                        FrameValue kObj{}; kObj.kind = FrameValue::Kind::Object;
                        FrameValue vArr{}; vArr.kind = FrameValue::Kind::Array;
                        FrameValue axArr{}; axArr.kind = FrameValue::Kind::Array;
                        FrameValue mdArr{}; mdArr.kind = FrameValue::Kind::Array;
                        FrameValue auArr{}; auArr.kind = FrameValue::Kind::Array;
                        bool emitIn = false, emitOut = false;
                        InterpMode primaryMode = InterpMode::CubicBezier;
                        bool primarySet = false;
                        for (int a = 0; a < 3; ++a) {
                            vArr.arrayVal.push_back(makeDbl((ks[a] ? ks[a]->value : (ts[a] ? ts[a]->evaluate(f) : fallback[a])) * valScale));
                            if (ks[a]) axArr.arrayVal.push_back(makeInt(a));
                            const InterpMode m = ks[a] ? ks[a]->interp : InterpMode::CubicBezier;
                            if (!primarySet && ks[a]) { primaryMode = m; primarySet = true; }
                            mdArr.arrayVal.push_back(makeStr(interpToWebStr(m)));
                            const bool isAuto = ks[a] ? ks[a]->autoTangent : true;
                            auArr.arrayVal.push_back(makeBool(isAuto));
                            if (ks[a] && (ks[a]->hasInTangent || (!ks[a]->autoTangent && fi > 0))) emitIn = true;
                            if (ks[a] && (ks[a]->hasOutTangent || (!ks[a]->autoTangent && fi + 1u < fs.size()))) emitOut = true;
                        }
                        kObj.objectVal.push_back({"v", std::move(vArr)});
                        kObj.objectVal.push_back({"axes", std::move(axArr)});
                        kObj.objectVal.push_back({"modes", std::move(mdArr)});
                        kObj.objectVal.push_back({"interp", makeStr(interpToWebStr(primaryMode))});
                        kObj.objectVal.push_back({"auto", std::move(auArr)});
                        if (emitIn) {
                            FrameValue tinA{}; tinA.kind = FrameValue::Kind::Array;
                            FrameValue hinA{}; hinA.kind = FrameValue::Kind::Array;
                            const f64 defSpan = (fi > 0) ? ((f - fs[fi - 1u]) / 3.0) : 0.0;
                            for (int a = 0; a < 3; ++a) {
                                const f64 tin = ks[a] ? std::max(0.0, -ks[a]->inTangent.x) : defSpan;
                                const f64 hin = ks[a] ? (ks[a]->inTangent.y * valScale) : 0.0;
                                tinA.arrayVal.push_back(makeDbl(tin));
                                hinA.arrayVal.push_back(makeDbl(hin));
                            }
                            kObj.objectVal.push_back({"tin", std::move(tinA)});
                            kObj.objectVal.push_back({"hin", std::move(hinA)});
                        }
                        if (emitOut) {
                            FrameValue toutA{}; toutA.kind = FrameValue::Kind::Array;
                            FrameValue houtA{}; houtA.kind = FrameValue::Kind::Array;
                            const f64 defSpan = (fi + 1u < fs.size()) ? ((fs[fi + 1u] - f) / 3.0) : 0.0;
                            for (int a = 0; a < 3; ++a) {
                                const f64 tout = ks[a] ? std::max(0.0, ks[a]->outTangent.x) : defSpan;
                                const f64 hout = ks[a] ? (ks[a]->outTangent.y * valScale) : 0.0;
                                toutA.arrayVal.push_back(makeDbl(tout));
                                houtA.arrayVal.push_back(makeDbl(hout));
                            }
                            kObj.objectVal.push_back({"tout", std::move(toutA)});
                            kObj.objectVal.push_back({"hout", std::move(houtA)});
                        }
                        kPair.arrayVal.push_back(std::move(kObj));
                        keysA.arrayVal.push_back(std::move(kPair));
                    }
                    trObj.objectVal.push_back({"keys", std::move(keysA)});
                    FrameValue row{}; row.kind = FrameValue::Kind::Array;
                    row.arrayVal.push_back(makeStr(pathName));
                    row.arrayVal.push_back(std::move(trObj));
                    animArr.arrayVal.push_back(std::move(row));
                };
                emitVec3Anim("position", AnimChannelKind::PosX, AnimChannelKind::PosY, AnimChannelKind::PosZ,
                             sceneToMmScale * 0.001, scene.localFrames()[i].millimetres().translationVec());
                emitVec3Anim("rotation", AnimChannelKind::RotX, AnimChannelKind::RotY, AnimChannelKind::RotZ, 1.0, Mat4d::extractEulerXYZ(locals[i]) * (180.0 / kPiD));
                emitVec3Anim("scale",    AnimChannelKind::SclX, AnimChannelKind::SclY, AnimChannelKind::SclZ, 1.0, locals[i].columnLengths());
                for (const auto& tr : scene.animation().tracks()) {
                    if (tr.targetGuid != oid || tr.keys.empty()) continue;
                    std::string webPath;
                    f64 unitScale = 1.0;
                    if (tr.channel == AnimChannelKind::LightIntensity) {
                        webPath = "param:intensity";
                    } else if (tr.channel == AnimChannelKind::ExtrudeDepth) {
                        webPath = "param:offset";
                        unitScale = sceneToMmScale;
                    } else if (tr.channel == AnimChannelKind::CustomProperty && !tr.propertyPath.empty()) {
                        webPath = tr.propertyPath;
                    } else {
                        continue;
                    }
                    FrameValue trObj{}; trObj.kind = FrameValue::Kind::Object;
                    trObj.objectVal.push_back({"kind", makeStr("number")});
                    trObj.objectVal.push_back({"dimensions", makeInt(1)});
                    trObj.objectVal.push_back({"base", makeDbl(tr.keys.front().value * unitScale)});
                    FrameValue keysA{}; keysA.kind = FrameValue::Kind::Array;
                    for (size_t ki = 0; ki < tr.keys.size(); ++ki) {
                        const auto& kf = tr.keys[ki];
                        FrameValue kPair{}; kPair.kind = FrameValue::Kind::Array;
                        kPair.arrayVal.push_back(makeDbl(kf.frame));
                        FrameValue kObj{}; kObj.kind = FrameValue::Kind::Object;
                        kObj.objectVal.push_back({"v", makeDbl(kf.value * unitScale)});
                        kObj.objectVal.push_back({"interp", makeStr(interpToWebStr(kf.interp))});
                        kObj.objectVal.push_back({"auto", makeBool(kf.autoTangent)});
                        if (kf.hasInTangent || (!kf.autoTangent && ki > 0)) {
                            kObj.objectVal.push_back({"tin", makeDbl(std::max(0.0, -kf.inTangent.x))});
                            kObj.objectVal.push_back({"hin", makeDbl(kf.inTangent.y * unitScale)});
                        }
                        if (kf.hasOutTangent || (!kf.autoTangent && ki + 1u < tr.keys.size())) {
                            kObj.objectVal.push_back({"tout", makeDbl(std::max(0.0, kf.outTangent.x))});
                            kObj.objectVal.push_back({"hout", makeDbl(kf.outTangent.y * unitScale)});
                        }
                        kPair.arrayVal.push_back(std::move(kObj));
                        keysA.arrayVal.push_back(std::move(kPair));
                    }
                    trObj.objectVal.push_back({"keys", std::move(keysA)});
                    FrameValue row{}; row.kind = FrameValue::Kind::Array;
                    row.arrayVal.push_back(makeStr(std::move(webPath)));
                    row.arrayVal.push_back(std::move(trObj));
                    animArr.arrayVal.push_back(std::move(row));
                }
                // Vector/non-native channels retained by import belong in the
                // same canonical animation array as the native scalar tracks.
                for (auto it = objParams.objectVal.begin(); it != objParams.objectVal.end(); ++it) {
                    if (it->first != "animation" || it->second.kind != FrameValue::Kind::Array) continue;
                    for (auto& row : it->second.arrayVal) animArr.arrayVal.push_back(std::move(row));
                    objParams.objectVal.erase(it);
                    break;
                }
                if (!animArr.arrayVal.empty()) {
                    objParams.objectVal.push_back({"version", makeInt(1)});
                    objParams.objectVal.push_back({"animation", std::move(animArr)});
                    if (objParams.findKey("tags") == nullptr) {
                        FrameValue emptyT{}; emptyT.kind = FrameValue::Kind::Array;
                        objParams.objectVal.push_back({"tags", std::move(emptyT)});
                    }
                }
            }
            if (!objParams.objectVal.empty()) {
                if (objParams.findKey("version") == nullptr) objParams.objectVal.push_back({"version", makeDbl(1.0)});
                if (objParams.findKey("tags") == nullptr) { FrameValue et{}; et.kind = FrameValue::Kind::Array; objParams.objectVal.push_back({"tags", std::move(et)}); }
                if (objParams.findKey("animation") == nullptr) { FrameValue ea{}; ea.kind = FrameValue::Kind::Array; objParams.objectVal.push_back({"animation", std::move(ea)}); }
                std::vector<u8> pvBytes;
                if (encodeFrameValue(objParams, pvBytes)) {
                    emit(address(oid, K::parameters), RecordType::Value, pvBytes);
                }
            }
        }

        const SplinePatchParams* spProj = (kinds[i] == EntityKind::SplinePatch) ? scene.splinePatchParams(eids[i]) : nullptr;
        const bool hasCustomProj = (hasMesh && sourceMesh->hasCustomUvProjection) ||
                                   (spProj && spProj->hasCustomUvProjection);
        if (hasCustomProj) {
            Mat4d projMm = (hasMesh && sourceMesh->hasCustomUvProjection)
                               ? sourceMesh->uvProjectionMatrix
                               : spProj->uvProjectionMatrix;
            for (int c = 0; c < 4; ++c) {
                projMm.m[c * 4 + 0] *= sceneToMmScale;
                projMm.m[c * 4 + 1] *= sceneToMmScale;
                projMm.m[c * 4 + 2] *= sceneToMmScale;
            }
            const auto packedP = projMm.packedAffine();
            addF64(address(oid, K::projection), packedP);
        }

        auto exportAuthoredMaterialTags = [&](std::vector<Guid128>& tagList) {
            const auto* tags = scene.materialTags(eids[i]);
            if (!tags) return false;
            const Guid128 base = baseMaterialUid;
            std::optional<PatchCellIndex> cellIndex;
            std::vector<patch_mask::Range> ranges;
            size_t lastUnmasked = tags->size();
            for (size_t t = 0; t < tags->size(); ++t) {
                const auto& tag = (*tags)[t];
                if (tag.materialId < sceneMats.size() && SceneStore::isUnmaskedMaterialTag(tag)) lastUnmasked = t;
            }
            if (lastUnmasked == tags->size() && base.isValid()) {
                const Guid128 uid = makeUniqueTagUid(oid, base, 0x5441474D41544552ull, 0xA5A55A5Au);
                tagList.push_back(uid);
                addIds(address(uid, K::material), std::span<const Guid128>(&base, 1));
            }
            for (size_t t = 0; t < tags->size(); ++t) {
                const auto& tag = (*tags)[t];
                if (tag.materialId >= sceneMats.size()) continue;
                const bool unmasked = SceneStore::isUnmaskedMaterialTag(tag);
                if (unmasked && !base.isValid()) continue; // An explicit material removal must remain removed.
                const Guid128 material = t == lastUnmasked && base.isValid() ? base : sceneMats[tag.materialId].uid;
                const Guid128 uid = tag.tagUid.isValid() && claimTag(tag.tagUid)
                    ? tag.tagUid : makeUniqueTagUid(oid, material, 0x5441474641434553ull, tagList.size());
                tagList.push_back(uid);
                addIds(address(uid, K::material), std::span<const Guid128>(&material, 1));
                if (tag.hasCells() && sourceMesh && !sourceMesh->triCellIds.empty() &&
                    sourceMesh->triCellIds.size() == sourceMesh->indices.size() / 3u) {
                    if (!cellIndex) {
                        cellIndex.emplace(scene.patchCellKeysForEntity(eids[i]));
                        ranges = patch_mask::ranges(sourceMesh->triCellIds, cellIndex->keys.size());
                    }
                    std::vector<u32> cells;
                    scene.resolveMaterialTagCells(eids[i], tag, cells, nullptr, nullptr, nullptr, &*cellIndex);
                    std::vector<u8> bits((sourceMesh->triCellIds.size() + 7) / 8);
                    if (patch_mask::paint(ranges, cells, bits)) emit(address(uid, K::faces), RecordType::Bytes, bits);
                    continue;
                }
                const auto& faces = tag.faceIndices;
                if (!faces.empty() || tag.authoredFaceMaskBytes != 0u) {
                    const size_t needed = faces.empty() ? 0u : (static_cast<size_t>(*std::max_element(faces.begin(), faces.end())) + 8u) / 8u;
                    std::vector<u8> mask(std::max<size_t>(needed, tag.authoredFaceMaskBytes), 0u);
                    for (u32 face : faces) mask[face >> 3u] |= static_cast<u8>(1u << (face & 7u));
                    emit(address(uid, K::faces), RecordType::Bytes, mask);
                }
            }
            return !tagList.empty();
        };
        if (exportedAuthoringSpline) {
            std::vector<Guid128> tagList;
            if (!exportAuthoredMaterialTags(tagList)) {
                const Guid128 baseUid = baseMaterialUid;
                if (baseUid.isValid()) {
                    const Guid128 tagUid = makeUniqueTagUid(oid, baseUid, 0x5441474D41544552ull, 0xA5A55A5Au);
                    addIds(address(tagUid, K::material), std::span<const Guid128>(&baseUid, 1));
                    tagList.push_back(tagUid);
                }
            }
            if (!tagList.empty()) addIds(address(oid, K::tags), tagList);
        } else if (hasMesh) {
            const CanonicalMesh& cm = *sourceMesh;
            const size_t triCount = cm.indices.size() / 3;

            std::vector<Guid128> tagList;
            const bool hasAuthoredTags = exportAuthoredMaterialTags(tagList);
            const Guid128 baseUid = baseMaterialUid;
            if (!hasAuthoredTags && baseUid.isValid()) {
                const Guid128 tagUid = makeUniqueTagUid(oid, baseUid, 0x5441474D41544552ull, 0xA5A55A5Au);
                tagList.push_back(tagUid);
                addIds(address(tagUid, K::material), std::span<const Guid128>(&baseUid, 1));
            }

            // Export per-triangle K::faces material masks if present
            if (!hasAuthoredTags && cm.triMaterialIds.size() == triCount && !cm.materialPalette.empty()) {
                const size_t maskBytes = (triCount + 7u) / 8u;
                // Index sparse materials once when the face list fits in less space than
                // a set of dense masks. Small palettes reuse one bitset with no index.
                const size_t slots = cm.materialPalette.size();
                const u64 indexBytes = u64(triCount) * sizeof(u32) + u64(slots) * (sizeof(std::vector<u32>) + sizeof(u32));
                std::vector<std::vector<u32>> groups;
                if (indexBytes < u64(maskBytes) * slots && indexBytes <= ExpansionBudget::available() / 2)
                    groups = cm.facesByMaterial();
                std::vector<u8> mask;
                for (size_t s = 0; s < slots; ++s) {
                    const u32 gMatId = cm.materialPalette[s];
                    if (gMatId >= sceneMats.size() || (!groups.empty() && groups[s].empty())) continue;
                    mask.resize(maskBytes);
                    if (!groups.empty()) {
                        std::fill(mask.begin(), mask.end(), u8{0});
                        for (u32 f : groups[s]) mask[f >> 3] |= static_cast<u8>(1u << (f & 7u));
                    } else {
                        const auto any = cm.triMaterialIds.visit([&](const auto& ids) {
                            unsigned bitsSet = 0;
                            for (size_t b = 0; b < maskBytes; ++b) {
                                unsigned bits = 0;
                                const auto count = std::min<size_t>(8, ids.size() - b * 8);
                                for (unsigned k = 0; k < count; ++k) bits |= unsigned(ids[b * 8 + k] == s + 1) << k;
                                mask[b] = static_cast<u8>(bits);
                                bitsSet |= bits;
                            }
                            return bitsSet;
                        });
                        if (!any) continue;
                    }
                    const Guid128 mUid = sceneMats[gMatId].uid;
                    const Guid128 tagUid = makeUniqueTagUid(oid, mUid, 0x5441474641434553ull, static_cast<u64>(s + 1u));
                    tagList.push_back(tagUid);
                    addIds(address(tagUid, K::material), std::span<const Guid128>(&mUid, 1));
                    emit(address(tagUid, K::faces), RecordType::Bytes, mask);
                }
            }

            // Export face-varying UVs if authored
            if (cm.hasAuthoredUv && cm.uvs.size() == cm.positions.size() && triCount > 0) {
                const Guid128 uvTagUid = authoredUvTag.isValid() && claimTag(authoredUvTag)
                    ? authoredUvTag : makeUniqueTagUid(oid, Guid128{}, 0x5441475556434F52ull, 0x5556555655565556ull);
                tagList.push_back(uvTagUid);
                RawHashRecord uvRec{address(uvTagUid, K::uv), RecordType::Float32, 0, {}};
                uvRec.payload.resize(triCount * 6 * 4);
                f32* dst = reinterpret_cast<f32*>(uvRec.payload.data());
                for (size_t f = 0; f < triCount; ++f) {
                    for (size_t c = 0; c < 3; ++c) {
                        const Vec2f uv = cm.uvs[cm.indices[f * 3 + c]];
                        dst[f * 6 + c * 2 + 0] = uv.x;
                        dst[f * 6 + c * 2 + 1] = uv.y;
                    }
                }
                emitOwned(std::move(uvRec));
            }

            if (!tagList.empty()) {
                addIds(address(oid, K::tags), tagList);
            }

            const auto* morph = scene.morphTag(eids[i]);
            const bool hasPolyMorph = (morph && !morph->isSplineDomain && morph->restPositions.size() == cm.positions.size());
            const auto* plaBind = scene.animation().findPointBinding(oid);
            const bool usePlaBinding = !hasPolyMorph && plaBind && plaBind->meshIndex == mIdx &&
                                       plaBind->keyCount > 0u &&
                                       plaBind->aliasToKey.size() == cm.positions.size() &&
                                       plaBind->publishedIndices == cm.indices;
            const std::vector<Vec3f>* authoringPositions = hasPolyMorph ? &morph->restPositions : &cm.positions;
            std::vector<Vec3f> logicalPositions;
            std::vector<u32> sourceVertexMap;
            if (usePlaBinding) {
                logicalPositions.assign(plaBind->keyCount, Vec3f{0.0f, 0.0f, 0.0f});
                for (const auto& pt : scene.animation().pointTracks()) {
                    if (!pt.isSpline && pt.targetGuid == oid && !pt.keys.empty() &&
                        pt.keys.front().positions.size() == plaBind->keyCount) {
                        logicalPositions = pt.keys.front().positions;
                        break;
                    }
                }
                for (size_t alias = 0; alias < plaBind->aliasToKey.size(); ++alias) {
                    const u32 key = plaBind->aliasToKey[alias];
                    if (key < logicalPositions.size()) logicalPositions[key] = cm.positions[alias];
                }
            } else if (!rows && !hasPolyMorph) {
                auto topo = mesh_edit::LogicalMeshTopology::build(cm);
                // A topology tolerance cannot establish shading provenance. Decline
                // the entire proposed remap if it would move an authored corner.
                if (topo.logicalVertexCount() > 0u && topo.logicalVertexCount() < cm.positions.size() &&
                    std::equal(cm.positions.begin(), cm.positions.end(), topo.vertToLogical.begin(),
                               [&](Vec3f point, u32 v) {
                                   const auto& logical = topo.logicalPositions[v];
                                   return point.x == logical.x && point.y == logical.y && point.z == logical.z;
                               })) {
                    sourceVertexMap = std::move(topo.vertToLogical);
                    logicalPositions = std::move(topo.logicalPositions);
                }
            }
            const size_t exportVertexCount = logicalPositions.empty() ? sourceVertexCount : logicalPositions.size();
            const auto& exportPositions = logicalPositions.empty() ? *authoringPositions : logicalPositions;
            RawHashRecord posRec{address(oid, K::positions), RecordType::Float32, 0, {}};
            posRec.payload.resize(exportVertexCount * 12);
            for (size_t v = 0; v < exportVertexCount; ++v) {
                const Vec3f& point = exportPositions[v];
                const f32 p[3] = {
                    static_cast<f32>(static_cast<f64>(point.x) * sceneToMmScale),
                    static_cast<f32>(static_cast<f64>(point.y) * sceneToMmScale),
                    static_cast<f32>(static_cast<f64>(point.z) * sceneToMmScale)
                };
                std::memcpy(posRec.payload.data() + v * 12, p, 12);
            }
            emitOwned(std::move(posRec));

            RawHashRecord idxRec{address(oid, K::indices), RecordType::Uint32, 0, {}};
            idxRec.payload.resize(cm.indices.size() * 4);
            for (size_t corner = 0; corner < cm.indices.size(); ++corner) {
                const u32 index = usePlaBinding
                                      ? plaBind->aliasToKey[cm.indices[corner]]
                                      : rows ? rows->source(cm.indices[corner])
                                             : (sourceVertexMap.empty() ? cm.indices[corner] : sourceVertexMap[cm.indices[corner]]);
                std::memcpy(idxRec.payload.data() + corner * sizeof(u32), &index, sizeof(u32));
            }
            emitOwned(std::move(idxRec));
        } else {
            // Groups and empty owners retain their authored tag identities too.
            std::vector<Guid128> tagList;
            if (!exportAuthoredMaterialTags(tagList) && baseMaterialUid.isValid()) {
                const Guid128 baseUid = baseMaterialUid;
                const Guid128 tagUid = makeUniqueTagUid(oid, baseUid, 0x5441474D41544552ull, 0xA5A55A5Au);
                addIds(address(tagUid, K::material), std::span<const Guid128>(&baseUid, 1));
                tagList.push_back(tagUid);
            }
            if (!tagList.empty()) addIds(address(oid, K::tags), tagList);
        }
    }

    if (!validOutput) return false;

    // Preserve the first unknown record unless a current writer claimed
    // its address. This tracks only unknown IDs, including duplicates.
    for (const auto& ur : scene.unknownHashRecords()) {
        if (!remaining.erase(ur.id)) continue;
        writeHeader(output, ur.encoding, ur.id, static_cast<u64>(ur.rawPayload.size()));
        output.insert(output.end(), ur.rawPayload.begin(), ur.rawPayload.end());
    }
    outBytes.swap(output);
    return true;
}

static std::string encodeBase64Bytes(std::span<const u8> bytes, bool url) {
    const char* kAlpha = url ? "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_"
                             : "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((bytes.size() + 2u) / 3u) * 4u);
    size_t i = 0;
    while (i + 3u <= bytes.size()) {
        const u32 v = (static_cast<u32>(bytes[i]) << 16) |
                      (static_cast<u32>(bytes[i + 1]) << 8) |
                       static_cast<u32>(bytes[i + 2]);
        out.push_back(kAlpha[(v >> 18) & 63u]);
        out.push_back(kAlpha[(v >> 12) & 63u]);
        out.push_back(kAlpha[(v >>  6) & 63u]);
        out.push_back(kAlpha[ v        & 63u]);
        i += 3u;
    }
    const size_t rem = bytes.size() - i;
    if (rem == 1u) {
        const u32 v = static_cast<u32>(bytes[i]) << 16;
        out.push_back(kAlpha[(v >> 18) & 63u]);
        out.push_back(kAlpha[(v >> 12) & 63u]);
    } else if (rem == 2u) {
        const u32 v = (static_cast<u32>(bytes[i]) << 16) | (static_cast<u32>(bytes[i + 1]) << 8);
        out.push_back(kAlpha[(v >> 18) & 63u]);
        out.push_back(kAlpha[(v >> 12) & 63u]);
        out.push_back(kAlpha[(v >>  6) & 63u]);
    }
    if (!url && rem) out.append(3 - rem, '=');
    return out;
}

std::string encodeBase64(std::span<const u8> bytes) {
    return encodeBase64Bytes(bytes, false);
}

std::string encodeBase64Url(std::span<const u8> bytes) {
    return encodeBase64Bytes(bytes, true);
}

namespace {

struct ShareInput {
    std::string_view payload;
    bool versioned = false;
};

// Interpret only the fragment, never a hostname/path containing "v1.".
// A scene= link requires the v1 envelope; legacy hash= permits raw HASH.
bool parseShareInput(std::string_view input, ShareInput& parsed) {
    if (const size_t hash = input.find('#'); hash != std::string_view::npos) input.remove_prefix(hash + 1u);
    bool scene = false;
    bool parameter = false;
    for (size_t start = 0; start < input.size();) {
        const size_t end = input.find('&', start);
        const auto part = input.substr(start, end == std::string_view::npos ? input.size() - start : end - start);
        if (part.starts_with("scene=") || part.starts_with("hash=")) {
            if (parameter) return false; // Ambiguous duplicate scene fragments.
            parameter = true;
            scene = part.starts_with("scene=");
            parsed.payload = part.substr(scene ? 6u : 5u);
        }
        if (end == std::string_view::npos) break;
        start = end + 1u;
    }
    if (!parameter) parsed.payload = input;
    parsed.versioned = parsed.payload.starts_with("v1.");
    if (scene && !parsed.versioned) return false;
    if (parsed.versioned) parsed.payload.remove_prefix(3u);
    return !parsed.payload.empty();
}

bool decodeShareBase64(std::string_view input, bool canonical, std::vector<u8>& outBytes) {
    return decodeBase64Any(input, outBytes, canonical ? Base64Kind::ShareV1 : Base64Kind::LegacyShare);
}

} // namespace

bool decodeBase64Url(std::string_view input, std::vector<u8>& outBytes) {
    ShareInput parsed{};
    if (!parseShareInput(input, parsed)) { outBytes.clear(); return false; }
    return decodeShareBase64(parsed.payload, parsed.versioned, outBytes);
}

bool encodeSceneToShareUrl(const SceneStore& scene,
                           std::span<const CanonicalMesh> meshes,
                           std::string& outUrl,
                           const ViewportCamera* perspectiveCamera,
                           std::string_view baseUrl) {
    std::vector<u8> rawHash;
    if (!exportSceneToHash(scene, meshes, rawHash, 1000.0, true, perspectiveCamera)) return false;
    return plan::encodeShareUrl(rawHash, baseUrl, outUrl) == plan::Status::Ok;
}

bool importShareUrlToScene(std::string_view urlOrHash,
                           SceneStore& scene,
                           std::vector<CanonicalMesh>& outMeshes,
                           JobSystem& jobs,
                           HashImportResult& outResult,
                           f64 mmToSceneScale,
                           ViewportCamera* outCamera) {
    std::vector<u8> hashPayload;
    if (plan::decodeShareUrl(urlOrHash, 0u, hashPayload) != plan::Status::Ok) return false;
    HashDocument doc{};
    if (!decodeHashBytes(hashPayload, doc)) return false;
    return importHashToScene(doc, scene, outMeshes, jobs, outResult, mmToSceneScale, outCamera);
}

#ifndef __EMSCRIPTEN__
std::string resolveStockAssetRelPath(const StockAssetParams& sap) {
    if (sap.kind == "human") {
        std::string pLower = sap.preset;
        for (char& c : pLower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        std::string poseLower = sap.pose;
        for (char& c : poseLower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        const std::string sex = (pLower == "woman" || pLower == "female") ? "female" : "male";
        const std::string pose = (poseLower == "sit" || poseLower == "sitting") ? "sitting"
                               : ((poseLower == "walk" || poseLower == "walking") ? "walking" : "standing");
        return "models/human-" + sex + "-1-" + pose + ".hash";
    }
    return "models/car.hash";
}

bool loadStockAssetCombinedMesh(const StockAssetParams& sap,
                                SceneStore& targetScene,
                                LoadedStockAsset& outAsset,
                                std::string* outError,
                                f64 mmToSceneScale,
                                const std::vector<std::filesystem::path>* extraSearchRoots) {
    outAsset = LoadedStockAsset{};
    const std::string relAsset = resolveStockAssetRelPath(sap);
    const std::filesystem::path relPath = pathFromUtf8(relAsset);

    std::vector<std::filesystem::path> candidates = {
        relPath,
        std::filesystem::path("..") / relPath,
        std::filesystem::path("../..") / relPath,
        std::filesystem::path("../../..") / relPath,
    };
    if (extraSearchRoots) {
        for (const auto& root : *extraSearchRoots) {
            if (!root.empty()) candidates.push_back(root / relPath);
        }
    }
    for (const auto& root : fallbackAssetRootsStorage()) {
        if (!root.empty()) candidates.push_back(root / relPath);
    }

    std::filesystem::path foundPath;
    for (const auto& cand : candidates) {
        std::error_code ec;
        if (!cand.empty() && std::filesystem::exists(cand, ec)) {
            foundPath = cand;
            break;
        }
    }
    if (foundPath.empty()) {
        if (outError) *outError = "Stock asset file not found: " + relAsset;
        return false;
    }

    HashDocument stockDoc{};
    if (!loadHashFile(foundPath, stockDoc, outError) || stockDoc.objects.empty()) {
        if (outError && outError->empty()) *outError = "Failed to load stock asset: " + relAsset;
        return false;
    }

    SceneStore tmpScene;
    std::vector<CanonicalMesh> tmpMeshes;
    JobSystem tmpJobs(2);
    HashImportResult ir{};
    if (!importHashToScene(stockDoc, tmpScene, tmpMeshes, tmpJobs, ir, mmToSceneScale, nullptr)) {
        if (outError) *outError = "Failed to import stock asset: " + relAsset;
        return false;
    }
    tmpScene.evaluateHierarchy(tmpJobs);

    // Capture unmodified authored Car Paint & Seams HSL directly from the bundled stock HASH.
    if (sap.kind == "car") {
        u32 authoredPaintIdx = kInvalidU32;
        u32 authoredSeamsIdx = kInvalidU32;
        for (u32 mi = 0; mi < tmpScene.materials().size(); ++mi) {
            std::string lower = tmpScene.materials()[mi].name;
            for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (authoredSeamsIdx == kInvalidU32 && lower == "seams") {
                authoredSeamsIdx = mi;
            } else if (authoredPaintIdx == kInvalidU32 &&
                       (lower.find("paint") != std::string::npos || lower.find("body") != std::string::npos ||
                        lower.find("lacquer") != std::string::npos || lower.find("coat") != std::string::npos)) {
                authoredPaintIdx = mi;
            }
        }
        if (authoredPaintIdx != kInvalidU32) {
            const auto& pm = tmpScene.materials()[authoredPaintIdx];
            outAsset.hasAuthoredCarPaint = true;
            outAsset.authoredPaintHsl    = {static_cast<f32>(pm.h), static_cast<f32>(pm.s), static_cast<f32>(pm.l)};
        }
        if (authoredSeamsIdx != kInvalidU32) {
            const auto& sm = tmpScene.materials()[authoredSeamsIdx];
            outAsset.hasAuthoredCarSeams = true;
            outAsset.authoredSeamsHsl    = {static_cast<f32>(sm.h), static_cast<f32>(sm.s), static_cast<f32>(sm.l)};
        }
    }

    std::vector<u32> matRemap(tmpScene.materials().size(), kInvalidU32);
    for (size_t mi = 0; mi < tmpScene.materials().size(); ++mi) {
        const auto& sm = tmpScene.materials()[mi];
        u32 dst = targetScene.findMaterialByGuid(sm.uid);
        if (dst == kInvalidU32) dst = targetScene.addMaterial(sm);
        matRemap[mi] = dst;
    }

    std::unordered_map<Guid128, u32, Guid128Hash> slotOverrideByTagUid;
    for (const auto& sl : sap.librarySlots) {
        auto tug = Guid128::fromHex(sl.uid);
        auto mug = Guid128::fromHex(sl.materialUid);
        if (tug && mug) {
            const u32 mid = targetScene.findMaterialByGuid(*mug);
            if (mid != kInvalidU32) slotOverrideByTagUid[*tug] = mid;
        }
    }

    std::vector<EvaluatedOccurrence> occs;
    tmpScene.collectEvaluatedOccurrences(occs, false);
    auto isIdentityMat = [](const Mat4d& m) -> bool {
        const Mat4d I = Mat4d::identity();
        for (int i = 0; i < 16; ++i) {
            if (std::abs(m.m[i] - I.m[i]) > 1e-9) return false;
        }
        return true;
    };
    auto synthesizeTagsFromMesh = [&](const CanonicalMesh& cm, u32 baseMat) {
        outAsset.materialTags.clear();
        if (baseMat != kInvalidU32 && baseMat < targetScene.materials().size()) {
            MaterialFaceTag baseTag{};
            baseTag.tagUid     = targetScene.allocateFreshGuid();
            baseTag.materialId = baseMat;
            outAsset.materialTags.push_back(std::move(baseTag));
        }
        const size_t triCount = cm.indices.size() / 3u;
        if (triCount > 0u && cm.triMaterialIds.size() == triCount && !cm.materialPalette.empty()) {
            const u32 maskBytes = static_cast<u32>((triCount + 7u) / 8u);
            auto groups = cm.facesByMaterial();
            for (size_t s = 0; s < cm.materialPalette.size(); ++s) {
                const u32 mid = cm.materialPalette[s];
                if (mid == kInvalidU32 || mid >= targetScene.materials().size()) continue;
                MaterialFaceTag tag{};
                tag.tagUid                = targetScene.allocateFreshGuid();
                tag.materialId            = mid;
                tag.authoredFaceMaskBytes = maskBytes;
                tag.faceIndices           = std::move(groups[s]);
                if (!tag.faceIndices.empty()) outAsset.materialTags.push_back(std::move(tag));
            }
        }
    };

    if (occs.size() == 1u && occs[0].meshIndex < tmpMeshes.size() &&
        !tmpMeshes[occs[0].meshIndex].indices.empty() && isIdentityMat(occs[0].world)) {
        outAsset.mesh = std::move(tmpMeshes[occs[0].meshIndex]);
        for (u32& p : outAsset.mesh.materialPalette) {
            if (p < matRemap.size() && matRemap[p] != kInvalidU32) p = matRemap[p];
        }
        if (occs[0].materialId < matRemap.size()) {
            outAsset.baseMaterialId = matRemap[occs[0].materialId];
        }
        if (const auto* srcTags = tmpScene.materialTags(occs[0].sourceId); srcTags && !srcTags->empty()) {
            outAsset.materialTags.reserve(srcTags->size());
            bool anyOverridden = false;
            for (const auto& st : *srcTags) {
                MaterialFaceTag tag = st;
                if (tag.materialId < matRemap.size() && matRemap[tag.materialId] != kInvalidU32) {
                    tag.materialId = matRemap[tag.materialId];
                }
                if (auto ov = slotOverrideByTagUid.find(tag.tagUid); ov != slotOverrideByTagUid.end()) {
                    if (tag.materialId != ov->second) anyOverridden = true;
                    tag.materialId = ov->second;
                }
                if (SceneStore::isUnmaskedMaterialTag(tag)) {
                    outAsset.baseMaterialId = tag.materialId;
                }
                outAsset.materialTags.push_back(std::move(tag));
            }
            if (anyOverridden) {
                const size_t triCount = outAsset.mesh.indices.size() / 3u;
                outAsset.mesh.triMaterialIds.assign(triCount, 0u);
                outAsset.mesh.materialPalette.clear();
                MaterialSlotMap matToLocalSlot;
                for (const auto& tag : outAsset.materialTags) {
                    if (tag.faceIndices.empty()) continue;
                    const auto localSlot = outAsset.mesh.materialSlot(tag.materialId, matToLocalSlot);
                    if (!localSlot) {
                        if (outError) *outError = "Invalid stock material";
                        return false;
                    }
                    outAsset.mesh.triMaterialIds.write(localSlot, [&](auto& ids, auto value) {
                        for (u32 f : tag.faceIndices) if (f < triCount) ids[f] = value;
                    });
                }
            }
        } else {
            synthesizeTagsFromMesh(outAsset.mesh, outAsset.baseMaterialId);
        }
    } else {
        for (auto& tm : tmpMeshes) {
            for (u32& p : tm.materialPalette) {
                if (p < matRemap.size() && matRemap[p] != kInvalidU32) p = matRemap[p];
            }
        }
        std::vector<mesh_edit::ConnectSource> srcs;
        srcs.reserve(occs.size());
        for (const auto& o : occs) {
            if (o.meshIndex < tmpMeshes.size() && !tmpMeshes[o.meshIndex].indices.empty()) {
                u32 dstMat = kInvalidU32;
                if (o.materialId < matRemap.size()) dstMat = matRemap[o.materialId];
                if (outAsset.baseMaterialId == kInvalidU32 && dstMat != kInvalidU32) outAsset.baseMaterialId = dstMat;
                srcs.push_back({&tmpMeshes[o.meshIndex], o.world, dstMat});
            }
        }
        if (srcs.empty() || !mesh_edit::connectMeshes(srcs, outAsset.mesh) || outAsset.mesh.indices.empty()) {
            if (outError) *outError = "Stock asset contained no geometry: " + relAsset;
            return false;
        }
        synthesizeTagsFromMesh(outAsset.mesh, outAsset.baseMaterialId);
    }

    if (!sap.librarySlots.empty()) {
        outAsset.librarySlots = sap.librarySlots;
    } else {
        outAsset.librarySlots.reserve(outAsset.materialTags.size());
        for (u32 si = 0; si < outAsset.materialTags.size(); ++si) {
            const auto& tag = outAsset.materialTags[si];
            if (tag.materialId >= targetScene.materials().size()) continue;
            plants::PlantLibrarySlot sl{};
            sl.uid         = tag.tagUid.isValid() ? tag.tagUid.toHex() : targetScene.allocateFreshGuid().toHex();
            sl.materialUid = targetScene.materials()[tag.materialId].uid.toHex();
            sl.index       = si;
            outAsset.librarySlots.push_back(std::move(sl));
        }
    }

    if (outAsset.mesh.creaseAngleDeg != sap.creaseAngleDeg) {
        outAsset.mesh.setPolygonCreaseAngle(sap.creaseAngleDeg);
    }
    outAsset.mesh.recomputeBounds();
    return !outAsset.mesh.indices.empty();
}
#endif

} // namespace frame::hash

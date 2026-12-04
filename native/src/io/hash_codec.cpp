#include "io/hash_codec.hpp"
#include "geometry/frame_parametric.hpp"
#include "geometry/procedural_plants.hpp"
#include "geometry/spline_edit.hpp"
#include "io/gzip_codec.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <unordered_set>

namespace frame::hash {

namespace {

constexpr u32 typeWidth(RecordType t) {
    switch (t) {
        case RecordType::Bytes:   return 1;
        case RecordType::Uint32:  return 4;
        case RecordType::Ids:     return 16;
        case RecordType::Float32: return 4;
        case RecordType::Float64: return 8;
        case RecordType::Text:    return 1;
        case RecordType::Value:   return 1;
    }
    return 0;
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
f64 readF64LE(const u8* p) {
    f64 v = 0.0;
    std::memcpy(&v, p, 8);
    return v;
}

void writeU16LE(std::vector<u8>& out, u16 v) {
    const size_t at = out.size();
    out.resize(at + 2);
    std::memcpy(out.data() + at, &v, 2);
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
void writeF64LE(std::vector<u8>& out, f64 v) {
    const size_t at = out.size();
    out.resize(at + 8);
    std::memcpy(out.data() + at, &v, 8);
}

void writeHeader(std::vector<u8>& out, u16 encoding, Guid128 id, u64 length) {
    writeU16LE(out, encoding);
    u8 wire[16]{};
    id.toWireBytes(wire);
    out.insert(out.end(), std::begin(wire), std::end(wire));
    writeU64LE(out, length);
}

Mat4d unpackFrameMatrix12(std::span<const f64> v) {
    Mat4d m = Mat4d::identity();
    if (v.size() < 12) return m;
    // FM.unpack order: [0,1,2, 4,5,6, 8,9,10, 12,13,14]
    m.m[0] = v[0]; m.m[1] = v[1]; m.m[2]  = v[2];
    m.m[4] = v[3]; m.m[5] = v[4]; m.m[6]  = v[5];
    m.m[8] = v[6]; m.m[9] = v[7]; m.m[10] = v[8];
    m.m[12] = v[9]; m.m[13] = v[10]; m.m[14] = v[11];
    return m;
}

std::array<f64, 12> packFrameMatrix12(const Mat4d& m) {
    return {
        m.m[0], m.m[1], m.m[2],
        m.m[4], m.m[5], m.m[6],
        m.m[8], m.m[9], m.m[10],
        m.m[12], m.m[13], m.m[14]
    };
}

bool isIdentityMat4d(const Mat4d& m) {
    const Mat4d I = Mat4d::identity();
    for (int i = 0; i < 16; ++i) {
        if (std::abs(m.m[i] - I.m[i]) > 1e-12) return false;
    }
    return true;
}

// Extract optional PatchUvTable from FrameValue `parameters.patchUV`
bool extractPatchUv(const FrameValue* paramObj, PatchUvTable& outUv) {
    outUv = PatchUvTable{};
    if (!paramObj) return false;
    const FrameValue* puv = paramObj->findKey("patchUV");
    if (!puv || puv->kind != FrameValue::Kind::Object) return false;

    auto readLoop = [](const FrameValue& v, std::vector<Vec2f>& loop) -> bool {
        if (v.kind != FrameValue::Kind::Array) return false;
        loop.clear();
        loop.reserve(v.arrayVal.size());
        for (const auto& pt : v.arrayVal) {
            if (pt.kind != FrameValue::Kind::Array || pt.arrayVal.size() < 2) return false;
            loop.push_back({static_cast<f32>(pt.arrayVal[0].asNumber()), static_cast<f32>(pt.arrayVal[1].asNumber())});
        }
        return !loop.empty();
    };

    if (const FrameValue* byIdx = puv->findKey("byIndex"); byIdx && byIdx->kind == FrameValue::Kind::Array) {
        outUv.byIndex.resize(byIdx->arrayVal.size());
        for (size_t i = 0; i < byIdx->arrayVal.size(); ++i) {
            readLoop(byIdx->arrayVal[i], outUv.byIndex[i]);
        }
    }
    if (const FrameValue* byKey = puv->findKey("byKey"); byKey && byKey->kind == FrameValue::Kind::Object) {
        for (const auto& [k, v] : byKey->objectVal) {
            std::vector<Vec2f> loop;
            if (readLoop(v, loop)) outUv.byKey.emplace(k, std::move(loop));
        }
    }
    return !outUv.byIndex.empty() || !outUv.byKey.empty();
}

// Convert UTF-16 code units (from FrameValue tag 12) to UTF-8
std::string utf16ToUtf8(const u8* bytes, size_t codeUnitCount) {
    std::string out;
    out.reserve(codeUnitCount);
    for (size_t i = 0; i < codeUnitCount; ++i) {
        const u16 u = readU16LE(bytes + i * 2);
        if (u < 0x80) {
            out.push_back(static_cast<char>(u));
        } else if (u < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (u >> 6)));
            out.push_back(static_cast<char>(0x80 | (u & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xE0 | (u >> 12)));
            out.push_back(static_cast<char>(0x80 | ((u >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (u & 0x3F)));
        }
    }
    return out;
}

} // namespace

// ============================================================================
// Structured binary FrameValue codec (RecordType::Value = 8, tags 0..14)
// ============================================================================

bool decodeFrameValue(std::span<const u8> bytes, FrameValue& out, std::string* outError) {
    size_t at = 0;
    std::vector<std::string> strings;

    auto readByte = [&](u8& b) -> bool {
        if (at >= bytes.size()) return false;
        b = bytes[at++];
        return true;
    };
    auto readUint = [&](u64& val) -> bool {
        val = 0;
        u64 factor = 1;
        for (int i = 0; i < 8; ++i) {
            u8 b = 0;
            if (!readByte(b)) return false;
            val += static_cast<u64>(b & 0x7Fu) * factor;
            if (!(b & 0x80u)) {
                if (i > 0 && b == 0) return false; // Noncanonical
                return true;
            }
            factor *= 128ull;
        }
        return false;
    };

    auto visit = [&](auto& self, FrameValue& dst, int depth) -> bool {
        if (depth > 128) return false;
        u8 tag = 0;
        if (!readByte(tag)) return false;
        dst = FrameValue{};
        switch (tag) {
            case 0: dst.kind = FrameValue::Kind::Null; return true;
            case 1: dst.kind = FrameValue::Kind::Undefined; return true;
            case 2: dst.kind = FrameValue::Kind::Bool; dst.boolVal = false; return true;
            case 3: dst.kind = FrameValue::Kind::Bool; dst.boolVal = true; return true;
            case 4: {
                u64 v = 0;
                if (!readUint(v)) return false;
                dst.kind = FrameValue::Kind::Int;
                dst.intVal = static_cast<i64>(v);
                return true;
            }
            case 5: {
                u64 v = 0;
                if (!readUint(v)) return false;
                dst.kind = FrameValue::Kind::Int;
                dst.intVal = -static_cast<i64>(v) - 1;
                return true;
            }
            case 6: {
                if (at + 8 > bytes.size()) return false;
                dst.kind = FrameValue::Kind::Double;
                dst.dblVal = readF64LE(bytes.data() + at);
                at += 8;
                return true;
            }
            case 7: {
                u64 n = 0;
                if (!readUint(n) || at + n > bytes.size()) return false;
                dst.kind = FrameValue::Kind::String;
                dst.strVal.assign(reinterpret_cast<const char*>(bytes.data() + at), static_cast<size_t>(n));
                at += static_cast<size_t>(n);
                strings.push_back(dst.strVal);
                return true;
            }
            case 8: {
                u64 idx = 0;
                if (!readUint(idx) || idx >= strings.size()) return false;
                dst.kind = FrameValue::Kind::String;
                dst.strVal = strings[static_cast<size_t>(idx)];
                return true;
            }
            case 12: {
                u64 n = 0;
                if (!readUint(n) || n > (bytes.size() - at) / 2) return false;
                dst.kind = FrameValue::Kind::String;
                dst.strVal = utf16ToUtf8(bytes.data() + at, static_cast<size_t>(n));
                at += static_cast<size_t>(n) * 2;
                strings.push_back(dst.strVal);
                return true;
            }
            case 9: {
                u64 n = 0;
                if (!readUint(n) || n > bytes.size() - at) return false;
                dst.kind = FrameValue::Kind::Array;
                dst.arrayVal.resize(static_cast<size_t>(n));
                for (u64 i = 0; i < n; ++i) {
                    if (!self(self, dst.arrayVal[static_cast<size_t>(i)], depth + 1)) return false;
                }
                return true;
            }
            case 10: {
                u64 n = 0;
                if (!readUint(n) || n > bytes.size() - at) return false;
                dst.kind = FrameValue::Kind::Object;
                dst.objectVal.reserve(static_cast<size_t>(n));
                for (u64 i = 0; i < n; ++i) {
                    FrameValue keyVal{};
                    if (!self(self, keyVal, depth + 1) || keyVal.kind != FrameValue::Kind::String) return false;
                    FrameValue itemVal{};
                    if (!self(self, itemVal, depth + 1)) return false;
                    dst.objectVal.emplace_back(std::move(keyVal.strVal), std::move(itemVal));
                }
                return true;
            }
            case 11: {
                u8 arrKind = 0;
                u64 n = 0;
                if (!readByte(arrKind) || arrKind > 8 || !readUint(n) || at + n > bytes.size()) return false;
                dst.kind = FrameValue::Kind::TypedBytes;
                dst.typedVal.arrayKind = arrKind;
                dst.typedVal.bytes.assign(bytes.begin() + static_cast<ptrdiff_t>(at),
                                          bytes.begin() + static_cast<ptrdiff_t>(at + n));
                at += static_cast<size_t>(n);
                return true;
            }
            case 13: { // Float64 vector (>=3)
                u64 n = 0;
                if (!readUint(n) || n > (bytes.size() - at) / 8) return false;
                dst.kind = FrameValue::Kind::Array;
                dst.arrayVal.resize(static_cast<size_t>(n));
                for (u64 i = 0; i < n; ++i) {
                    dst.arrayVal[static_cast<size_t>(i)].kind = FrameValue::Kind::Double;
                    dst.arrayVal[static_cast<size_t>(i)].dblVal = readF64LE(bytes.data() + at);
                    at += 8;
                }
                return true;
            }
            case 14: { // Zigzag i32 vector (>=3)
                u64 n = 0;
                if (!readUint(n) || n > bytes.size() - at) return false;
                dst.kind = FrameValue::Kind::Array;
                dst.arrayVal.resize(static_cast<size_t>(n));
                for (u64 i = 0; i < n; ++i) {
                    u64 word = 0;
                    if (!readUint(word) || word > 0xFFFFFFFFull) return false;
                    const u32 w = static_cast<u32>(word);
                    const i32 s = static_cast<i32>((w >> 1) ^ (~(w & 1u) + 1u));
                    dst.arrayVal[static_cast<size_t>(i)].kind = FrameValue::Kind::Int;
                    dst.arrayVal[static_cast<size_t>(i)].intVal = s;
                }
                return true;
            }
            default:
                return false;
        }
    };

    if (!visit(visit, out, 0) || at != bytes.size()) {
        if (outError) *outError = "Failed to decode FrameValue binary tree";
        return false;
    }
    return true;
}

bool encodeFrameValue(const FrameValue& value, std::vector<u8>& outBytes, std::string* outError) {
    outBytes.clear();
    std::unordered_map<std::string, u64> strings;

    auto writeUint = [&](u64 n) {
        do {
            u8 b = static_cast<u8>(n & 0x7Fu);
            n >>= 7;
            if (n) b |= 0x80u;
            outBytes.push_back(b);
        } while (n);
    };
    auto writeText = [&](const std::string& s) {
        auto it = strings.find(s);
        if (it != strings.end()) {
            outBytes.push_back(8);
            writeUint(it->second);
            return;
        }
        const u64 id = strings.size();
        strings.emplace(s, id);
        outBytes.push_back(7);
        writeUint(s.size());
        outBytes.insert(outBytes.end(), reinterpret_cast<const u8*>(s.data()),
                        reinterpret_cast<const u8*>(s.data()) + s.size());
    };

    auto visit = [&](auto& self, const FrameValue& v, int depth) -> bool {
        if (depth > 128) return false;
        switch (v.kind) {
            case FrameValue::Kind::Null:      outBytes.push_back(0); return true;
            case FrameValue::Kind::Undefined: outBytes.push_back(1); return true;
            case FrameValue::Kind::Bool:      outBytes.push_back(v.boolVal ? 3 : 2); return true;
            case FrameValue::Kind::Int:
                if (v.intVal >= 0) {
                    outBytes.push_back(4);
                    writeUint(static_cast<u64>(v.intVal));
                } else {
                    outBytes.push_back(5);
                    writeUint(static_cast<u64>(-(v.intVal + 1)));
                }
                return true;
            case FrameValue::Kind::Double:
                outBytes.push_back(6);
                writeF64LE(outBytes, v.dblVal);
                return true;
            case FrameValue::Kind::String:
                writeText(v.strVal);
                return true;
            case FrameValue::Kind::TypedBytes:
                outBytes.push_back(11);
                outBytes.push_back(v.typedVal.arrayKind);
                writeUint(v.typedVal.bytes.size());
                outBytes.insert(outBytes.end(), v.typedVal.bytes.begin(), v.typedVal.bytes.end());
                return true;
            case FrameValue::Kind::Array:
                outBytes.push_back(9);
                writeUint(v.arrayVal.size());
                for (const auto& item : v.arrayVal) {
                    if (!self(self, item, depth + 1)) return false;
                }
                return true;
            case FrameValue::Kind::Object:
                outBytes.push_back(10);
                writeUint(v.objectVal.size());
                for (const auto& [k, item] : v.objectVal) {
                    writeText(k);
                    if (!self(self, item, depth + 1)) return false;
                }
                return true;
        }
        return false;
    };

    if (!visit(visit, value, 0)) {
        if (outError) *outError = "Failed to encode FrameValue binary tree";
        return false;
    }
    return true;
}

// ============================================================================
// Exact HASH Prediction Transforms (bit-exact match to index.html prepare/restore)
// ============================================================================

bool preparePredict(std::span<const u8> raw, RecordType type, std::vector<u8>& out) {
    out.clear();
    if (raw.size() % 4 != 0) return false;
    const u32 n = static_cast<u32>(raw.size() / 4);

    if (type == RecordType::Float32) {
        out.resize(4u + raw.size());
        std::memcpy(out.data(), &n, 4);
        const size_t o0 = 4, o1 = 4 + n, o2 = 4 + n * 2, o3 = 4 + n * 3;
        u32 prev[3]{0, 0, 0};
        for (u32 i = 0; i < n; ++i) {
            const u32 a = i % 3u;
            const u32 w = readU32LE(raw.data() + i * 4);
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
        out.reserve(4u + n * 2u);
        writeU32LE(out, n);
        u32 lastAnchor = 0, anchor = 0, phase = 0;
        for (u32 i = 0; i < n; ++i) {
            const u32 word = readU32LE(raw.data() + i * 4);
            const u32 predictor = phase ? anchor : lastAnchor;
            const i32 diff = static_cast<i32>(word - predictor);
            u32 z = (static_cast<u32>(diff) << 1) ^ static_cast<u32>(diff >> 31);
            while (z >= 128u) {
                out.push_back(static_cast<u8>((z & 0x7Fu) | 0x80u));
                z >>= 7;
            }
            out.push_back(static_cast<u8>(z));
            if (phase == 0) {
                anchor = lastAnchor = word;
                phase = 1;
            } else if (phase == 1) {
                phase = 2;
            } else {
                phase = 0;
            }
        }
        return true;
    }

    return false;
}

bool restorePredict(std::span<const u8> encoded, RecordType type, std::vector<u8>& out, std::string* outError) {
    out.clear();
    if (encoded.size() < 4) {
        if (outError) *outError = "Truncated HASH prediction";
        return false;
    }
    const u32 n = readU32LE(encoded.data());

    if (type == RecordType::Float32) {
        if (encoded.size() != 4u + static_cast<size_t>(n) * 4u) {
            if (outError) *outError = "Invalid HASH Float32 prediction length";
            return false;
        }
        out.resize(static_cast<size_t>(n) * 4u);
        const size_t o0 = 4, o1 = 4 + n, o2 = 4 + n * 2, o3 = 4 + n * 3;
        u32 prev[3]{0, 0, 0};
        for (u32 i = 0; i < n; ++i) {
            const u32 a = i % 3u;
            const u32 d = static_cast<u32>(encoded[o0 + i]) |
                          (static_cast<u32>(encoded[o1 + i]) << 8) |
                          (static_cast<u32>(encoded[o2 + i]) << 16) |
                          (static_cast<u32>(encoded[o3 + i]) << 24);
            const u32 w = prev[a] ^ d;
            prev[a] = w;
            if ((w & 0x7F800000u) == 0x7F800000u) {
                if (outError) *outError = "Non-finite Float32 in HASH geometry";
                return false;
            }
            std::memcpy(out.data() + static_cast<size_t>(i) * 4u, &w, 4);
        }
        return true;
    }

    if (type == RecordType::Uint32) {
        if (n > encoded.size() - 4) {
            if (outError) *outError = "Truncated HASH Uint32 prediction";
            return false;
        }
        out.resize(static_cast<size_t>(n) * 4u);
        size_t at = 4;
        u32 lastAnchor = 0, anchor = 0, phase = 0;
        for (u32 i = 0; i < n; ++i) {
            if (at >= encoded.size()) {
                if (outError) *outError = "Truncated HASH Uint32 varint";
                return false;
            }
            u32 z = 0;
            u32 shift = 0;
            bool done = false;
            for (int k = 0; k < 5; ++k) {
                if (at >= encoded.size()) return false;
                const u8 b = encoded[at++];
                if (k == 4 && (b & 0xF0u)) return false;
                z |= static_cast<u32>(b & 0x7Fu) << shift;
                if (b < 128u) {
                    if (k > 0 && b == 0) return false;
                    done = true;
                    break;
                }
                shift += 7;
            }
            if (!done) return false;
            const i32 delta = static_cast<i32>((z >> 1) ^ (~(z & 1u) + 1u));
            const u32 word  = (phase ? anchor : lastAnchor) + static_cast<u32>(delta);
            std::memcpy(out.data() + static_cast<size_t>(i) * 4u, &word, 4);
            if (phase == 0) {
                anchor = lastAnchor = word;
                phase = 1;
            } else if (phase == 1) {
                phase = 2;
            } else {
                phase = 0;
            }
        }
        if (at != encoded.size()) {
            if (outError) *outError = "Trailing HASH Uint32 prediction bytes";
            return false;
        }
        return true;
    }

    if (outError) *outError = "Unsupported HASH prediction type";
    return false;
}

// ============================================================================
// Binary HASH File Reader & Writer
// ============================================================================

bool decodeHashBytes(std::span<const u8> bytes, HashDocument& outDoc, std::string* outError) {
    outDoc = HashDocument{};
    if (bytes.size() < 26) {
        if (outError) *outError = "Empty or truncated HASH file";
        return false;
    }

    struct IndexedRow {
        Guid128    id{};
        RecordType type     = RecordType::Bytes;
        u16        encoding = 0;
        size_t     offset   = 0;
        size_t     length   = 0;
        bool       unsupported = false;
    };

    std::unordered_map<Guid128, IndexedRow, Guid128Hash> index;
    size_t at = 0;
    while (at < bytes.size()) {
        if (bytes.size() - at < 26) {
            if (outError) *outError = "Truncated HASH header";
            return false;
        }
        const u16 enc = readU16LE(bytes.data() + at);
        const u16 base = enc & 0xFFu;
        const Guid128 id = Guid128::fromWireBytes(bytes.data() + at + 2);
        const u64 len64 = readU64LE(bytes.data() + at + 18);
        if (len64 > bytes.size() - at - 26) {
            if (outError) *outError = "Invalid HASH record size";
            return false;
        }
        if (index.contains(id)) {
            if (outError) *outError = "Duplicate HASH record ID";
            return false;
        }
        const bool unsupported =
            !isValidBaseType(base) ||
            (enc & ~(255u | kFlagZip | kFlagPredict | kFlagChunked)) != 0 ||
            ((enc & kFlagChunked) ? ((enc & (kFlagZip | kFlagPredict)) != 0)
                                  : ((enc & kFlagPredict) && (!(enc & kFlagZip) || (base != 3 && base != 5))));
        index.emplace(id, IndexedRow{
            id, static_cast<RecordType>(base), enc, at + 26, static_cast<size_t>(len64), unsupported
        });
        at += 26 + static_cast<size_t>(len64);
    }
    outDoc.totalRecordCount = index.size();

    auto readRowPayload = [&](const IndexedRow& row, std::vector<u8>& outRaw) -> bool {
        outRaw.clear();
        if (row.unsupported) return false;
        const std::span<const u8> slice(bytes.data() + row.offset, row.length);

        if (row.encoding & kFlagChunked) {
            if (slice.size() < 16) return false;
            const u64 rawLen = readU64LE(slice.data());
            const u32 blockRawBytes = readU32LE(slice.data() + 8);
            const u32 blockCount    = readU32LE(slice.data() + 12);
            const u32 width         = typeWidth(row.type);
            if (width == 0 || (rawLen % width) != 0 || blockRawBytes == 0 || (blockRawBytes % width) != 0) return false;
            if (16ull + static_cast<u64>(blockCount) * 8ull > slice.size()) return false;
            outRaw.resize(static_cast<size_t>(rawLen));
            size_t fileAt = 16u + static_cast<size_t>(blockCount) * 8u;
            size_t rawAt  = 0;
            for (u32 b = 0; b < blockCount; ++b) {
                const u32 storedLen = readU32LE(slice.data() + 16 + b * 8);
                const u32 bFlags    = readU32LE(slice.data() + 20 + b * 8);
                const size_t expectedRaw = static_cast<size_t>(std::min<u64>(blockRawBytes, rawLen - rawAt));
                if (fileAt + storedLen > slice.size()) return false;
                const std::span<const u8> bSlice(slice.data() + fileAt, storedLen);
                std::vector<u8> tmp, restored;
                if (bFlags & kFlagZip) {
                    if (!io::gzipDecompress(bSlice, tmp, expectedRaw * 2 + 64, outError)) return false;
                    if (bFlags & kFlagPredict) {
                        if (!restorePredict(tmp, row.type, restored, outError)) return false;
                        tmp.swap(restored);
                    }
                    if (tmp.size() != expectedRaw) return false;
                    std::memcpy(outRaw.data() + rawAt, tmp.data(), expectedRaw);
                } else {
                    if (storedLen != expectedRaw) return false;
                    std::memcpy(outRaw.data() + rawAt, bSlice.data(), expectedRaw);
                }
                fileAt += storedLen;
                rawAt  += expectedRaw;
            }
            return fileAt == slice.size();
        }

        std::vector<u8> tmp;
        if (row.encoding & kFlagZip) {
            if (!io::gzipDecompress(slice, tmp, 0, outError)) return false;
        } else {
            tmp.assign(slice.begin(), slice.end());
        }
        if (row.encoding & kFlagPredict) {
            if (!restorePredict(tmp, row.type, outRaw, outError)) return false;
        } else {
            outRaw = std::move(tmp);
        }
        const u32 width = typeWidth(row.type);
        return width > 0 && (outRaw.size() % width) == 0;
    };

    std::unordered_set<Guid128, Guid128Hash> consumedIds;
    auto readTyped = [&](Guid128 id, RecordType expectedType, std::vector<u8>& outRaw) -> bool {
        auto it = index.find(id);
        if (it == index.end()) return false;
        if (it->second.type != expectedType) return false;
        consumedIds.insert(id);
        return readRowPayload(it->second, outRaw);
    };

    auto readIds = [&](Guid128 id, std::vector<Guid128>& outIds) -> bool {
        std::vector<u8> raw;
        if (!readTyped(id, RecordType::Ids, raw)) return false;
        const size_t n = raw.size() / 16;
        outIds.resize(n);
        for (size_t i = 0; i < n; ++i) outIds[i] = Guid128::fromWireBytes(raw.data() + i * 16);
        return true;
    };

    auto readF64Vec = [&](Guid128 id, std::vector<f64>& outVec) -> bool {
        std::vector<u8> raw;
        if (!readTyped(id, RecordType::Float64, raw)) return false;
        const size_t n = raw.size() / 8;
        outVec.resize(n);
        if (n > 0) std::memcpy(outVec.data(), raw.data(), n * 8);
        return true;
    };

    auto readText = [&](Guid128 id, std::string& outStr) -> bool {
        std::vector<u8> raw;
        if (!readTyped(id, RecordType::Text, raw)) return false;
        outStr.assign(reinterpret_cast<const char*>(raw.data()), raw.size());
        return true;
    };

    // 1. Validate schema version == 1
    {
        std::vector<u8> verRaw;
        if (!readTyped(K::version, RecordType::Uint32, verRaw) || verRaw.size() != 4) {
            if (outError) *outError = "Missing or invalid HASH schema version";
            return false;
        }
        outDoc.schemaVersion = readU32LE(verRaw.data());
        if (outDoc.schemaVersion != 1) {
            if (outError) *outError = "Unsupported HASH schema version";
            return false;
        }
    }

    // 2. Global optional records
    readF64Vec(K::camera, outDoc.camera);
    {
        std::vector<u8> uRaw;
        if (readTyped(K::units, RecordType::Bytes, uRaw) && uRaw.size() >= 2) {
            outDoc.units = {uRaw[0], uRaw[1]};
            outDoc.hasUnits = true;
        }
    }
    {
        std::vector<u8> gRaw;
        if (readTyped(K::parameters, RecordType::Value, gRaw)) {
            FrameValue gv{};
            if (decodeFrameValue(gRaw, gv)) outDoc.globalParameters = std::move(gv);
        }
    }

    // 3. Materials library & texture assets (K::materials, K::assets)
    std::vector<Guid128> matIds;
    if (readIds(K::materials, matIds)) {
        outDoc.materials.reserve(matIds.size());
        for (Guid128 uid : matIds) {
            HashMaterial m{};
            m.uid = uid;
            readText(address(uid, K::name), m.name);
            readF64Vec(address(uid, K::parameters), m.params);
            readIds(address(uid, K::maps), m.maps);
            outDoc.materials.push_back(std::move(m));
        }
    }

    std::vector<Guid128> assetIds;
    if (readIds(K::assets, assetIds)) {
        outDoc.assets.reserve(assetIds.size());
        for (Guid128 aid : assetIds) {
            HashAsset a{};
            a.uid = aid;
            readText(address(aid, K::path), a.path);
            readTyped(address(aid, K::image), RecordType::Bytes, a.imageBytes);
            outDoc.assets.push_back(std::move(a));
        }
    }

    // 4. Objects list (K::all)
    std::vector<Guid128> objIds;
    if (!readIds(K::all, objIds)) {
        if (outError) *outError = "Missing HASH object list (K.all)";
        return false;
    }
    outDoc.objects.reserve(objIds.size());

    for (Guid128 oid : objIds) {
        HashObject obj{};
        obj.id = oid;

        std::vector<u8> tmp;
        if (readTyped(address(oid, K::type), RecordType::Bytes, tmp) && tmp.size() == 1) {
            obj.type = tmp[0];
        }
        if (!readText(address(oid, K::name), obj.name)) {
            obj.name = (obj.type == 0) ? "Scene" : "Mesh";
        }
        std::vector<Guid128> parents;
        if (readIds(address(oid, K::parent), parents) && parents.size() == 1) {
            obj.parent = parents[0];
        }
        if (readTyped(address(oid, K::flags), RecordType::Bytes, tmp) && tmp.size() == 1) {
            obj.flags = tmp[0];
        }

        std::vector<f64> f64buf;
        if (readF64Vec(address(oid, K::matrix), f64buf) && f64buf.size() == 12) {
            obj.matrix = unpackFrameMatrix12(f64buf);
            obj.hasMatrix = true;
        }
        if (readF64Vec(address(oid, K::pivot), f64buf) && f64buf.size() == 12) {
            obj.pivot = unpackFrameMatrix12(f64buf);
            obj.hasPivot = true;
        }
        readF64Vec(address(oid, K::projection), obj.projection);
        readF64Vec(address(oid, K::light), obj.light);

        // Geometry positions + indices
        if (readTyped(address(oid, K::positions), RecordType::Float32, tmp) && !tmp.empty()) {
            obj.positions.resize(tmp.size() / 4);
            std::memcpy(obj.positions.data(), tmp.data(), tmp.size());
        }
        if (readTyped(address(oid, K::indices), RecordType::Uint32, tmp) && !tmp.empty()) {
            obj.indices.resize(tmp.size() / 4);
            std::memcpy(obj.indices.data(), tmp.data(), tmp.size());
        }

        // Spline blob (K::spline)
        if (readTyped(address(oid, K::spline), RecordType::Bytes, tmp) && !tmp.empty()) {
            SplineAuthoringBlob sb{};
            if (decodeSplineBlob(tmp, sb)) obj.spline = std::move(sb);
        }

        // Object parameters (RecordType::Value = 8)
        if (readTyped(address(oid, K::parameters), RecordType::Value, tmp) && !tmp.empty()) {
            FrameValue pv{};
            if (decodeFrameValue(tmp, pv)) obj.parameters = std::move(pv);
        }

        // Object tags (material references with optional K::faces masks, & imported UVs)
        std::vector<Guid128> tagIds;
        if (readIds(address(oid, K::tags), tagIds)) {
            for (Guid128 tid : tagIds) {
                std::vector<Guid128> matRefs;
                if (readIds(address(tid, K::material), matRefs) && matRefs.size() == 1) {
                    HashMaterialTag tag{};
                    tag.tagUid      = tid;
                    tag.materialUid = matRefs[0];
                    readTyped(address(tid, K::faces), RecordType::Bytes, tag.faceMaskBits);
                    obj.materialTags.push_back(std::move(tag));
                } else if (obj.uv.empty() && readTyped(address(tid, K::uv), RecordType::Float32, tmp) && !tmp.empty()) {
                    obj.uv.resize(tmp.size() / 4);
                    std::memcpy(obj.uv.data(), tmp.data(), tmp.size());
                }
            }
        }

        outDoc.objects.push_back(std::move(obj));
    }

    // Preserve any unknown / future extension HASH records verbatim for lossless Save round-trip!
    for (const auto& [rid, row] : index) {
        if (consumedIds.contains(rid)) continue;
        UnknownHashRecord ur{};
        ur.id       = row.id;
        ur.type     = static_cast<u16>(row.type);
        ur.encoding = row.encoding;
        ur.rawPayload.assign(bytes.data() + row.offset, bytes.data() + row.offset + row.length);
        outDoc.unknownRecords.push_back(std::move(ur));
    }

    return true;
}

bool loadHashFile(const std::filesystem::path& path, HashDocument& outDoc, std::string* outError) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f.is_open()) {
        if (outError) *outError = "Cannot open HASH file: " + path.string();
        return false;
    }
    const auto sz = f.tellg();
    if (sz <= 0) {
        if (outError) *outError = "Empty HASH file: " + path.string();
        return false;
    }
    std::vector<u8> bytes(static_cast<size_t>(sz));
    f.seekg(0);
    f.read(reinterpret_cast<char*>(bytes.data()), sz);
    if (!f) {
        if (outError) *outError = "Failed to read HASH file: " + path.string();
        return false;
    }
    return decodeHashBytes(bytes, outDoc, outError);
}

bool encodeHashRecords(std::span<const RawHashRecord> records, std::vector<u8>& outBytes, bool compress) {
    outBytes.clear();
    for (const auto& rec : records) {
        const std::span<const u8> raw = rec.payload;
        u16 enc = static_cast<u16>(rec.type);
        const u32 width = typeWidth(rec.type);

        // Canonical kFlagChunked streaming compression for large records (> 1.5 MiB)
        if (compress && raw.size() > kChunkBytes && width > 0 &&
            !(rec.type == RecordType::Bytes && isPrecompressedImage(raw))) {
            const u32 blockRaw = std::max(width, (kChunkBytes / width) * width);
            const u32 blockCount = static_cast<u32>((raw.size() + blockRaw - 1u) / blockRaw);
            struct ChunkOut { std::vector<u8> data; u32 flags = 0; };
            std::vector<ChunkOut> chunks(blockCount);
            size_t totalChunkData = 0;
            for (u32 b = 0; b < blockCount; ++b) {
                const size_t off = static_cast<size_t>(b) * blockRaw;
                const size_t sz  = std::min<size_t>(blockRaw, raw.size() - off);
                const std::span<const u8> bSlice = raw.subspan(off, sz);
                auto& co = chunks[b];
                std::vector<u8> best;
                u32 bFlags = 0;
                bool useBest = false;
                std::vector<u8> zipped;
                if (io::gzipCompress(bSlice, zipped) && zipped.size() < sz) {
                    best = std::move(zipped); bFlags = kFlagZip; useBest = true;
                }
                if (rec.type == RecordType::Float32 || rec.type == RecordType::Uint32) {
                    std::vector<u8> pred, predZip;
                    if (preparePredict(bSlice, rec.type, pred) && io::gzipCompress(pred, predZip)) {
                        const size_t curBest = useBest ? best.size() : sz;
                        if (predZip.size() < curBest) {
                            best = std::move(predZip); bFlags = kFlagZip | kFlagPredict; useBest = true;
                        }
                    }
                }
                if (useBest) { co.data = std::move(best); co.flags = bFlags; }
                else         { co.data.assign(bSlice.begin(), bSlice.end()); co.flags = 0; }
                totalChunkData += co.data.size();
            }
            const u64 payloadLen = 16ull + static_cast<u64>(blockCount) * 8ull + totalChunkData;
            writeHeader(outBytes, static_cast<u16>(rec.type) | kFlagChunked, rec.id, payloadLen);
            writeU64LE(outBytes, static_cast<u64>(raw.size()));
            writeU32LE(outBytes, blockRaw);
            writeU32LE(outBytes, blockCount);
            for (const auto& co : chunks) {
                writeU32LE(outBytes, static_cast<u32>(co.data.size()));
                writeU32LE(outBytes, co.flags);
            }
            for (const auto& co : chunks) {
                outBytes.insert(outBytes.end(), co.data.begin(), co.data.end());
            }
            continue;
        }

        std::vector<u8> best;
        bool useBest = false;

        if (compress && raw.size() >= 128 &&
            !(rec.type == RecordType::Bytes && isPrecompressedImage(raw))) {
            std::vector<u8> zipped;
            if (io::gzipCompress(raw, zipped) && zipped.size() < raw.size()) {
                best = std::move(zipped);
                enc = static_cast<u16>(rec.type) | kFlagZip;
                useBest = true;
            }
            if (rec.type == RecordType::Float32 || rec.type == RecordType::Uint32) {
                std::vector<u8> pred, predZip;
                if (preparePredict(raw, rec.type, pred) && io::gzipCompress(pred, predZip)) {
                    const size_t curBest = useBest ? best.size() : raw.size();
                    if (predZip.size() < curBest) {
                        best = std::move(predZip);
                        enc = static_cast<u16>(rec.type) | kFlagZip | kFlagPredict;
                        useBest = true;
                    }
                }
            }
        }

        const u8* ptr = useBest ? best.data() : raw.data();
        const size_t len = useBest ? best.size() : raw.size();
        writeHeader(outBytes, enc, rec.id, static_cast<u64>(len));
        outBytes.insert(outBytes.end(), ptr, ptr + len);
    }
    return true;
}

bool saveHashFile(const std::filesystem::path& path,
                  std::span<const RawHashRecord> records,
                  bool compress,
                  std::string* outError) {
    std::vector<u8> bytes;
    if (!encodeHashRecords(records, bytes, compress)) {
        if (outError) *outError = "Failed to encode HASH records";
        return false;
    }
    std::ofstream f(path, std::ios::binary);
    if (!f.is_open()) {
        if (outError) *outError = "Cannot open output HASH file: " + path.string();
        return false;
    }
    f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(f);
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
    if (!merge) {
        scene.clear();
        outMeshes.clear();
        scene.unknownHashRecords() = doc.unknownRecords;
        if (doc.hasUnits) scene.setSavedDisplayUnit(doc.units[0]);
    }

    // 1. Import texture assets (K::assets)
    std::unordered_map<Guid128, u32, Guid128Hash> assetIdByGuid;
    for (const auto& a : doc.assets) {
        TextureAssetRecord rec{};
        rec.uid          = a.uid;
        rec.path         = a.path;
        rec.encodedBytes = a.imageBytes;
        const u32 aid = scene.addTextureAsset(std::move(rec));
        assetIdByGuid[a.uid] = aid;
        ++outResult.importedAssets;
    }

    // 2. Import all 20-parameter Frame materials & 8 texture slot links (K::materials)
    std::unordered_map<Guid128, u32, Guid128Hash> matIdByGuid;
    for (const auto& hm : doc.materials) {
        MaterialRecord mr{};
        mr.uid  = hm.uid;
        mr.name = hm.name.empty() ? "Material" : hm.name;
        mr.applyParamsArray(hm.params);
        const size_t mapCount = std::min<size_t>(hm.maps.size(), kMapSlotCount);
        for (size_t s = 0; s < mapCount; ++s) {
            if (hm.maps[s].isValid() && hm.maps[s] != K::zero) {
                mr.mapGuids[s] = hm.maps[s];
                auto ait = assetIdByGuid.find(hm.maps[s]);
                if (ait != assetIdByGuid.end()) mr.mapAssets[s] = ait->second;
            }
        }
        const u32 mid = scene.addMaterial(std::move(mr));
        matIdByGuid[hm.uid] = mid;
        ++outResult.importedMaterials;
    }

    // Identify children so spline_patch generators can consume their child spline cages
    std::unordered_map<Guid128, std::vector<const HashObject*>, Guid128Hash> childrenByParent;
    std::unordered_map<Guid128, size_t, Guid128Hash> objIdxById;
    for (size_t i = 0; i < doc.objects.size(); ++i) {
        objIdxById[doc.objects[i].id] = i;
        if (doc.objects[i].parent.isValid()) {
            childrenByParent[doc.objects[i].parent].push_back(&doc.objects[i]);
        }
    }

    // Topological order: parents before children
    std::vector<size_t> order;
    order.reserve(doc.objects.size());
    std::vector<u8> visited(doc.objects.size(), 0);
    auto dfs = [&](auto& self, size_t idx) -> void {
        if (visited[idx]) return;
        visited[idx] = 1;
        const Guid128 p = doc.objects[idx].parent;
        if (p.isValid()) {
            auto it = objIdxById.find(p);
            if (it != objIdxById.end() && visited[it->second] == 0) self(self, it->second);
        }
        visited[idx] = 2;
        order.push_back(idx);
    };
    for (size_t i = 0; i < doc.objects.size(); ++i) dfs(dfs, i);

    auto resolveEffectiveTags = [&](const HashObject& obj) -> std::vector<HashMaterialTag> {
        if (!obj.materialTags.empty()) return obj.materialTags;
        Guid128 curParent = obj.parent;
        u32 guard = 0;
        while (curParent.isValid() && guard++ < 256) {
            auto pit = objIdxById.find(curParent);
            if (pit == objIdxById.end()) break;
            const HashObject& po = doc.objects[pit->second];
            std::vector<HashMaterialTag> inherited;
            for (const auto& t : po.materialTags) {
                if (t.faceMaskBits.empty()) inherited.push_back(t);
            }
            if (!inherited.empty()) return inherited;
            curParent = po.parent;
        }
        return {};
    };

    auto applyMaterialMasksToMesh = [&](CanonicalMesh& cm,
                                        const std::vector<HashMaterialTag>& tags,
                                        u32& outBaseMatId) {
        outBaseMatId = kInvalidU32;
        if (tags.empty()) return;

        for (const auto& t : tags) {
            auto mit = matIdByGuid.find(t.materialUid);
            if (mit == matIdByGuid.end()) continue;
            if (t.faceMaskBits.empty()) outBaseMatId = mit->second;
            else if (outBaseMatId == kInvalidU32) outBaseMatId = mit->second;
        }

        const size_t triCount = cm.indices.size() / 3;
        if (triCount == 0) return;

        bool anyMasked = false;
        for (const auto& t : tags) {
            if (!t.faceMaskBits.empty()) { anyMasked = true; break; }
        }
        if (!anyMasked) return;

        cm.triMaterialIds.assign(triCount, 0u);
        cm.materialPalette.clear();
        std::unordered_map<u32, u16> matToLocalSlot;

        for (const auto& t : tags) {
            if (t.faceMaskBits.empty()) continue;
            auto mit = matIdByGuid.find(t.materialUid);
            if (mit == matIdByGuid.end()) continue;
            const u32 globalMatId = mit->second;
            u16 localSlot = 0;
            auto sit = matToLocalSlot.find(globalMatId);
            if (sit != matToLocalSlot.end()) {
                localSlot = sit->second;
            } else if (cm.materialPalette.size() < 254) {
                cm.materialPalette.push_back(globalMatId);
                localSlot = static_cast<u16>(cm.materialPalette.size());
                matToLocalSlot.emplace(globalMatId, localSlot);
            }
            if (localSlot == 0) continue;

            const size_t maxBits = std::min(triCount, t.faceMaskBits.size() * 8u);
            for (size_t f = 0; f < maxBits; ++f) {
                if ((t.faceMaskBits[f >> 3] >> (f & 7u)) & 1u) {
                    cm.triMaterialIds[f] = localSlot;
                }
            }
            ++outResult.importedFaceMasks;
        }
    };

    HistoryEntry mergeHist{};
    mergeHist.label = "Merge HASH";

    std::unordered_map<Guid128, EntityId, Guid128Hash> entityByGuid;
    for (size_t idx : order) {
        const HashObject& obj = doc.objects[idx];
        const std::vector<HashMaterialTag> effTags = resolveEffectiveTags(obj);
        u32 meshIdx = kInvalidU32;
        u32 baseMatId = kInvalidU32;
        BoundingSphere4f localSphere{0.0f, 0.0f, 0.0f, 0.0f};

        if (!obj.positions.empty() && !obj.indices.empty()) {
            CanonicalMesh cm{};
            cm.name = obj.name;
            const size_t vc = obj.positions.size() / 3;
            cm.positions.resize(vc);
            for (size_t v = 0; v < vc; ++v) {
                cm.positions[v] = {
                    static_cast<f32>(static_cast<f64>(obj.positions[v * 3 + 0]) * mmToSceneScale),
                    static_cast<f32>(static_cast<f64>(obj.positions[v * 3 + 1]) * mmToSceneScale),
                    static_cast<f32>(static_cast<f64>(obj.positions[v * 3 + 2]) * mmToSceneScale)
                };
            }
            cm.indices = obj.indices;
            if (obj.parameters) {
                if (const FrameValue* ca = obj.parameters->findKey("creaseAngle")) {
                    cm.creaseAngleDeg = static_cast<f32>(ca->asNumber(44.0));
                }
            }

            std::vector<Vec2f> cornerUvs;
            const size_t triCount = cm.indices.size() / 3;
            if (obj.uv.size() == triCount * 6 && triCount > 0) {
                cornerUvs.resize(triCount * 3);
                for (size_t c = 0; c < triCount * 3; ++c) {
                    cornerUvs[c] = {obj.uv[c * 2 + 0], obj.uv[c * 2 + 1]};
                }
            }

            applyMaterialMasksToMesh(cm, effTags, baseMatId);
            cm.computeCreaseNormals(cornerUvs);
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
                if (auto m = obj.spline->findStringParam("mode")) {
                    opts.mode = (*m == "organic") ? SplinePatchMode::Organic : SplinePatchMode::Cad;
                }
                if (auto sub = obj.spline->findNumberParam("subdivision")) {
                    opts.subdiv = static_cast<u32>(std::clamp(std::lround(*sub), 1l, static_cast<long>(kFastPatchMaxSubdiv)));
                } else if (auto fs = obj.spline->findNumberParam("fsubdivision")) {
                    const i32 s = static_cast<i32>(std::lround(*fs));
                    if (s > 0) {
                        opts.mode   = SplinePatchMode::Organic;
                        opts.subdiv = static_cast<u32>(std::clamp(s, 1, static_cast<i32>(kFastPatchMaxSubdiv)));
                    }
                }
                PatchUvTable puv{};
                const bool hasPuv = extractPatchUv(obj.parameters ? &(*obj.parameters) : nullptr, puv);
                opts.patchUV = hasPuv ? &puv : nullptr;
                CanonicalMesh cm{};
                if (evaluateSplinePatch(*obj.spline->data, opts, cm)) {
                    for (Vec3f& p : cm.positions) p = p * static_cast<f32>(mmToSceneScale);
                    cm.hasAuthoredUv = !cm.uvs.empty();
                    applyMaterialMasksToMesh(cm, effTags, baseMatId);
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
                auto mit = matIdByGuid.find(t.materialUid);
                if (mit != matIdByGuid.end()) baseMatId = mit->second;
            }
        }

        Mat4d local = obj.matrix;
        local.m[12] *= mmToSceneScale;
        local.m[13] *= mmToSceneScale;
        local.m[14] *= mmToSceneScale;
        Mat4d pivot = obj.pivot;
        pivot.m[12] *= mmToSceneScale;
        pivot.m[13] *= mmToSceneScale;
        pivot.m[14] *= mmToSceneScale;

        EntityCreateDesc desc{};
        desc.name        = obj.name;
        desc.guid        = (merge && scene.findByGuid(obj.id).isValid()) ? scene.allocateFreshGuid() : obj.id;
        desc.local       = local;
        desc.pivot       = pivot;
        desc.meshIndex   = meshIdx;
        desc.materialId  = baseMatId;
        desc.localSphere = localSphere;
        desc.flags       = static_cast<u8>(((obj.flags & 1u) ? kEntityVisible : 0u) | ((obj.flags & 2u) ? kEntityEnabled : 0u));

        // Detect stock library objects (`parameters.library`: car / human / tree)
        const FrameValue* libVal = (obj.parameters && obj.parameters->kind == FrameValue::Kind::Object)
                                       ? obj.parameters->findKey("library")
                                       : nullptr;
        if (libVal && libVal->kind == FrameValue::Kind::Object) {
            const FrameValue* lt = libVal->findKey("type");
            const std::string ltype = (lt && lt->kind == FrameValue::Kind::String) ? lt->strVal : std::string{};
            const FrameValue* lp = libVal->findKey("params");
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
                    if (const FrameValue* v = lp->findKey("height"))          pp.heightMm       = v->asNumber(pp.heightMm);
                    if (const FrameValue* v = lp->findKey("trunks"))          pp.trunks         = static_cast<u32>(std::clamp(std::lround(v->asNumber(pp.trunks)), 1l, 7l));
                    if (const FrameValue* v = lp->findKey("spread"))          pp.spread         = v->asNumber(pp.spread);
                    if (const FrameValue* v = lp->findKey("conifer shape"))   pp.coniferShape   = v->asNumber(pp.coniferShape);
                    if (const FrameValue* v = lp->findKey("branching"))       pp.branching      = v->asNumber(pp.branching);
                    if (const FrameValue* v = lp->findKey("crookedness"))     pp.crookedness    = v->asNumber(pp.crookedness);
                    if (const FrameValue* v = lp->findKey("trunk thickness")) pp.trunkThickness = v->asNumber(pp.trunkThickness);
                    if (const FrameValue* v = lp->findKey("growth"))          pp.growth         = v->asNumber(pp.growth);
                    if (const FrameValue* v = lp->findKey("day of year"))     pp.dayOfYear      = v->asNumber(pp.dayOfYear);
                    if (const FrameValue* v = lp->findKey("density"))         pp.density        = v->asNumber(pp.density);
                    if (const FrameValue* v = lp->findKey("seed"))            pp.seed           = static_cast<u32>(std::max<i64>(1, std::llround(v->asNumber(pp.seed))));
                }
                desc.plantParams = pp;
            } else if (ltype == "car" || ltype == "human") {
                desc.kind = EntityKind::StockAsset;
                desc.stockAssetParams.kind = ltype;
                std::string relAsset = "models/car.hash";
                if (ltype == "human") {
                    std::string gender = "female", pose = "standing";
                    if (lp && lp->kind == FrameValue::Kind::Object) {
                        if (const FrameValue* gv = lp->findKey("type"); gv && gv->kind == FrameValue::Kind::String) {
                            gender = (gv->strVal == "man") ? "male" : "female";
                        }
                        if (const FrameValue* pv = lp->findKey("pose"); pv && pv->kind == FrameValue::Kind::String) {
                            if (pv->strVal == "sit") pose = "sitting";
                            else if (pv->strVal == "walk") pose = "walking";
                            else pose = "standing";
                        }
                    }
                    desc.stockAssetParams.preset = gender;
                    desc.stockAssetParams.pose   = pose;
                    relAsset = "models/human-" + gender + "-1-" + pose + ".hash";
                } else if (lp && lp->kind == FrameValue::Kind::Object) {
                    if (const FrameValue* cp = lp->findKey("color preset"); cp && cp->kind == FrameValue::Kind::String) {
                        desc.stockAssetParams.preset = cp->strVal;
                    }
                }
                // Try loading stock mesh from workspace models/ if present
                const std::filesystem::path candidates[] = {
                    std::filesystem::path(relAsset),
                    std::filesystem::path("..") / relAsset,
                    std::filesystem::path("c:/Framge_gimini") / relAsset
                };
                for (const auto& cand : candidates) {
                    if (std::filesystem::exists(cand)) {
                        HashDocument stockDoc{};
                        if (loadHashFile(cand, stockDoc) && !stockDoc.objects.empty()) {
                            for (const auto& so : stockDoc.objects) {
                                if (!so.positions.empty() && !so.indices.empty()) {
                                    CanonicalMesh cm{};
                                    cm.name = obj.name.empty() ? ltype : obj.name;
                                    const size_t vc = so.positions.size() / 3;
                                    cm.positions.resize(vc);
                                    for (size_t v = 0; v < vc; ++v) {
                                        cm.positions[v] = {
                                            static_cast<f32>(so.positions[v * 3 + 0] * mmToSceneScale),
                                            static_cast<f32>(so.positions[v * 3 + 1] * mmToSceneScale),
                                            static_cast<f32>(so.positions[v * 3 + 2] * mmToSceneScale)
                                        };
                                    }
                                    cm.indices = so.indices;
                                    cm.computeCreaseNormals();
                                    cm.recomputeBounds();
                                    desc.localSphere = cm.sphere;
                                    desc.meshIndex   = static_cast<u32>(outMeshes.size());
                                    meshIdx = desc.meshIndex;
                                    outMeshes.push_back(std::move(cm));
                                    ++outResult.importedMeshes;
                                    break;
                                }
                            }
                        }
                        break;
                    }
                }
            }
        } else if (obj.type == 2u) {
            desc.kind = EntityKind::Light;
            LightParams lp{};
            if (obj.light.size() >= 6) {
                lp.kind      = (obj.light[0] > 0.5) ? LightKind::Point : LightKind::Directional;
                lp.color     = {static_cast<f32>(obj.light[1]), static_cast<f32>(obj.light[2]), static_cast<f32>(obj.light[3])};
                lp.intensity = static_cast<f32>(std::max(obj.light[4], 0.0));
                lp.radius    = static_cast<f32>(std::max(obj.light[5], 0.01));
            } else if (obj.light.size() >= 1) {
                lp.intensity = static_cast<f32>(std::max(obj.light[0], 0.0));
            }
            desc.lightParams = lp;
        } else if (obj.spline.has_value() && parametric::isParamSolidType(obj.spline->type)) {
            desc.kind           = EntityKind::ParamSolid;
            desc.paramSolidDesc = parametric::paramSolidFromSplineBlob(*obj.spline, mmToSceneScale);
        } else if (obj.spline.has_value() && parametric::isParamSplineType(obj.spline->type)) {
            desc.kind            = EntityKind::ParamSpline;
            desc.paramSplineDesc = parametric::paramSplineFromSplineBlob(*obj.spline, mmToSceneScale);
        } else if (obj.spline.has_value() && obj.spline->type == SplineShapeType::SplinePatch) {
            desc.kind = EntityKind::SplinePatch;
            if (auto m = obj.spline->findStringParam("mode")) {
                desc.splinePatchParams.mode = (*m == "organic") ? SplinePatchMode::Organic : SplinePatchMode::Cad;
            }
            if (auto sub = obj.spline->findNumberParam("subdivision")) {
                desc.splinePatchParams.subdiv = static_cast<u32>(std::clamp(std::lround(*sub), 1l, static_cast<long>(kFastPatchMaxSubdiv)));
            } else if (auto fs = obj.spline->findNumberParam("fsubdivision")) {
                const i32 s = static_cast<i32>(std::lround(*fs));
                if (s > 0) {
                    desc.splinePatchParams.mode   = SplinePatchMode::Organic;
                    desc.splinePatchParams.subdiv = static_cast<u32>(std::clamp(s, 1, static_cast<i32>(kFastPatchMaxSubdiv)));
                }
            }
            if (auto lod = obj.spline->findBoolParam("auto lod")) desc.splinePatchParams.autoLod = *lod;
            desc.splinePatchParams.hasPatchUV = extractPatchUv(obj.parameters ? &(*obj.parameters) : nullptr, desc.splinePatchParams.patchUV);
            if (obj.spline->data.has_value()) {
                SplineCageData scaled = *obj.spline->data;
                for (auto& v : scaled.vertices) v.pos = v.pos * mmToSceneScale;
                for (auto& s : scaled.segments) { s.ha = s.ha * mmToSceneScale; s.hb = s.hb * mmToSceneScale; }
                desc.splineData.cage = std::move(scaled);
                desc.splineData.isSurfacePatch = true;
                desc.splineData.patchMode      = desc.splinePatchParams.mode;
                desc.splineData.subdiv         = desc.splinePatchParams.subdiv;
            }
        } else if (obj.spline.has_value() && obj.spline->type == SplineShapeType::Extrude) {
            desc.kind = EntityKind::Extrude;
            if (auto v = obj.spline->findNumberParam("offset"))        desc.extrudeParams.depth = (*v) * mmToSceneScale;
            else if (auto v2 = obj.spline->findNumberParam("depth"))   desc.extrudeParams.depth = (*v2) * mmToSceneScale;
            if (auto v = obj.spline->findNumberParam("start fillet"))  { desc.extrudeParams.bevelSize = (*v) * mmToSceneScale; desc.extrudeParams.startBevelSize = desc.extrudeParams.bevelSize; }
            else if (auto v2 = obj.spline->findNumberParam("bevelSize")) { desc.extrudeParams.bevelSize = (*v2) * mmToSceneScale; desc.extrudeParams.startBevelSize = desc.extrudeParams.bevelSize; }
            if (auto v = obj.spline->findNumberParam("end fillet"))    desc.extrudeParams.endBevelSize = (*v) * mmToSceneScale;
            if (auto v = obj.spline->findBoolParam("startBevelRound")) desc.extrudeParams.startBevelRound = *v;
            if (auto v = obj.spline->findBoolParam("endBevelRound"))   desc.extrudeParams.endBevelRound = *v;
            if (auto v = obj.spline->findNumberParam("bevelSegments")) desc.extrudeParams.bevelSegments = static_cast<u32>(std::clamp(std::lround(*v), 0l, 8l));
            if (auto v = obj.spline->findBoolParam("start cap"))       desc.extrudeParams.capStart = *v;
            else if (auto v2 = obj.spline->findBoolParam("capStart"))  desc.extrudeParams.capStart = *v2;
            if (auto v = obj.spline->findBoolParam("end cap"))         desc.extrudeParams.capEnd = *v;
            else if (auto v2 = obj.spline->findBoolParam("capEnd"))    desc.extrudeParams.capEnd = *v2;
            if (auto v = obj.spline->findNumberParam("subdiv"))        desc.extrudeParams.subdivPerCurve = static_cast<u32>(std::clamp(std::lround(*v), 2l, 48l));
        } else if (obj.spline.has_value() && obj.spline->type == SplineShapeType::Lathe) {
            desc.kind = EntityKind::Lathe;
            if (auto v = obj.spline->findNumberParam("segments"))      desc.latheParams.segments = static_cast<u32>(std::clamp(std::lround(*v), 3l, 128l));
            if (auto v = obj.spline->findNumberParam("angle"))         desc.latheParams.angleDeg = std::clamp(*v, 1.0, 360.0);
            else if (auto v2 = obj.spline->findNumberParam("angleDeg")) desc.latheParams.angleDeg = std::clamp(*v2, 1.0, 360.0);
            if (auto v = obj.spline->findNumberParam("axis"))          desc.latheParams.axis = static_cast<u8>(std::clamp(std::lround(*v), 0l, 2l));
            if (auto v = obj.spline->findBoolParam("capEnds"))         desc.latheParams.capEnds = *v;
        } else if (obj.spline.has_value() && obj.spline->type == SplineShapeType::Sweep) {
            desc.kind = EntityKind::Sweep;
            if (auto v = obj.spline->findNumberParam("scaleStart")) desc.sweepParams.scaleStart = *v;
            if (auto v = obj.spline->findNumberParam("scaleEnd"))   desc.sweepParams.scaleEnd = *v;
            if (auto v = obj.spline->findNumberParam("twistDeg"))   desc.sweepParams.twistDeg = *v;
            if (auto v = obj.spline->findBoolParam("capEnds"))      desc.sweepParams.capEnds = *v;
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
            if (auto v = obj.spline->findNumberParam("resolution")) desc.uniteParams.resolution = static_cast<u32>(std::clamp(std::lround(*v), 8l, 2048l));
            if (auto v = obj.spline->findNumberParam("smoothing"))  desc.uniteParams.smoothing  = (*v) * mmToSceneScale;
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
            if (!desc.symmetryParams.axisX && !desc.symmetryParams.axisY && !desc.symmetryParams.axisZ) {
                desc.symmetryParams.axisX = true;
            }
        } else if (obj.spline.has_value() && obj.spline->type == SplineShapeType::Cloner) {
            desc.kind = EntityKind::Cloner;
            const std::string ctype = obj.spline->findStringParam("type").value_or("matrix");
            if (ctype == "radial")      desc.clonerParams.mode = ClonerMode::Radial;
            else if (ctype == "object") desc.clonerParams.mode = ClonerMode::Surface;
            else if (ctype == "linear") desc.clonerParams.mode = ClonerMode::Linear;
            else                        desc.clonerParams.mode = ClonerMode::Grid;
            if (auto v = obj.spline->findNumberParam("count"))      desc.clonerParams.countX = static_cast<u32>(std::clamp(std::lround(*v), 1l, 10000l));
            if (auto v = obj.spline->findNumberParam("count x"))    desc.clonerParams.countX = static_cast<u32>(std::clamp(std::lround(*v), 1l, 256l));
            if (auto v = obj.spline->findNumberParam("count y"))    desc.clonerParams.countY = static_cast<u32>(std::clamp(std::lround(*v), 1l, 64l));
            if (auto v = obj.spline->findNumberParam("count z"))    desc.clonerParams.countZ = static_cast<u32>(std::clamp(std::lround(*v), 1l, 256l));
            if (auto v = obj.spline->findNumberParam("spacing x"))  desc.clonerParams.spacing.x = (*v) * mmToSceneScale;
            if (auto v = obj.spline->findNumberParam("spacing y"))  desc.clonerParams.spacing.y = (*v) * mmToSceneScale;
            if (auto v = obj.spline->findNumberParam("spacing z"))  desc.clonerParams.spacing.z = (*v) * mmToSceneScale;
            if (auto v = obj.spline->findNumberParam("radius"))     desc.clonerParams.radius = (*v) * mmToSceneScale;
            if (auto v = obj.spline->findNumberParam("angle"))      desc.clonerParams.endAngleDeg = *v;
            if (auto s = obj.spline->findStringParam("object")) {
                if (auto g = Guid128::fromHex(*s)) desc.clonerParams.targetGuid = *g;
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
            if (auto v = obj.spline->findNumberParam("seed"))              desc.clonerParams.seed = static_cast<u32>(std::max<i64>(1, std::llround(*v)));
        } else if (obj.spline.has_value() && obj.spline->type == SplineShapeType::Target) {
            desc.kind = EntityKind::Target;
            if (auto s = obj.spline->findStringParam("object")) {
                if (auto g = Guid128::fromHex(*s)) desc.targetParams.targetGuid = *g;
            }
        } else if (obj.spline.has_value() && obj.spline->type == SplineShapeType::Render) {
            desc.kind = EntityKind::Camera;
            if (auto v = obj.spline->findNumberParam("resolution x")) desc.cameraParams.resX = static_cast<u32>(std::clamp(std::lround(*v), 64l, 8192l));
            if (auto v = obj.spline->findNumberParam("resolution y")) desc.cameraParams.resY = static_cast<u32>(std::clamp(std::lround(*v), 64l, 8192l));
            if (auto v = obj.spline->findNumberParam("samples"))      desc.cameraParams.samples = static_cast<u32>(std::clamp(std::lround(*v), 1l, 4096l));
            if (auto s = obj.spline->findStringParam("renderer"))     desc.cameraParams.usePathTracer = (*s != "Viewport");
            if (auto s = obj.spline->findStringParam("environment"))  desc.cameraParams.environment = *s;
            if (auto v = obj.spline->findNumberParam("fov"))          desc.cameraParams.fovDeg = std::clamp(*v, 10.0, 140.0);
            else if (!obj.projection.empty() && obj.projection[0] >= 10.0 && obj.projection[0] <= 140.0) {
                desc.cameraParams.fovDeg = obj.projection[0];
            }
        } else if (obj.spline.has_value() && obj.spline->data.has_value() &&
                   obj.spline->type == SplineShapeType::Spline) {
            desc.kind = EntityKind::Spline;
            SplineCageData scaled = *obj.spline->data;
            for (auto& v : scaled.vertices) v.pos = v.pos * mmToSceneScale;
            for (auto& s : scaled.segments) { s.ha = s.ha * mmToSceneScale; s.hb = s.hb * mmToSceneScale; }
            desc.splineData.cage = std::move(scaled);
            desc.splineData.isSurfacePatch = false;
            if (meshIdx == kInvalidU32) {
                desc.localSphere = spline_edit::computeCageSphere(desc.splineData.cage);
            }
        } else if (obj.type == 0u && meshIdx == kInvalidU32) {
            desc.kind = EntityKind::Group;
        } else {
            desc.kind = EntityKind::Mesh;
        }

        if (obj.parent.isValid()) {
            auto pit = entityByGuid.find(obj.parent);
            if (pit != entityByGuid.end()) desc.parent = pit->second;
        }

        if (baseMatId != kInvalidU32 && baseMatId < scene.materials().size()) {
            const MaterialRecord& mr = scene.materials()[baseMatId];
            desc.colorRgba8 = mr.previewRgba8();
            desc.roughness8 = static_cast<u8>(std::clamp(std::lround(mr.rough * 2.55), 0l, 255l));
            desc.metallic8  = static_cast<u8>(std::clamp(std::lround(mr.metal * 2.55), 0l, 255l));
            if (mr.opac > 1.0) desc.matType = 1;
            else if (mr.sss > 1.0) desc.matType = 2;
        }

        const EntityId eid = scene.createEntity(desc);
        entityByGuid[obj.id] = eid;

        // Restore per-object binary FrameValue authoring tags (Morph, Curvature, Physics, AuthorData)
        if (obj.parameters && obj.parameters->kind == FrameValue::Kind::Object) {
            if (const FrameValue* tagsArr = obj.parameters->findKey("tags"); tagsArr && tagsArr->kind == FrameValue::Kind::Array) {
                for (const auto& tv : tagsArr->arrayVal) {
                    if (tv.kind != FrameValue::Kind::Object) continue;
                    const FrameValue* kv = tv.findKey("kind");
                    if (!kv || kv->kind != FrameValue::Kind::String) continue;
                    if (kv->strVal == "morph") {
                        auto& mt = scene.ensureMorphTag(eid);
                        if (const FrameValue* dom = tv.findKey("domain"); dom && dom->kind == FrameValue::Kind::String) {
                            mt.isSplineDomain = (dom->strVal == "spline");
                        }
                        if (!mt.isSplineDomain && meshIdx < outMeshes.size()) {
                            mt.capturePolygonRest(outMeshes[meshIdx]);
                        } else if (mt.isSplineDomain) {
                            if (const auto* sd = scene.splineData(eid)) mt.captureSplineRest(sd->cage);
                        }
                        if (const FrameValue* posesArr = tv.findKey("poses"); posesArr && posesArr->kind == FrameValue::Kind::Array) {
                            for (const auto& pv : posesArr->arrayVal) {
                                if (pv.kind != FrameValue::Kind::Object) continue;
                                MorphPose mp{};
                                if (const FrameValue* v = pv.findKey("id"); v && v->kind == FrameValue::Kind::String) mp.id = v->strVal;
                                if (const FrameValue* v = pv.findKey("name"); v && v->kind == FrameValue::Kind::String) mp.name = v->strVal;
                                if (const FrameValue* v = pv.findKey("weight")) mp.weight = v->asNumber(0.0);
                                if (const FrameValue* v = pv.findKey("interpolation"); v && v->kind == FrameValue::Kind::String) {
                                    if (v->strVal == "Arc") mp.interp = MorphInterp::Arc;
                                    else if (v->strVal == "Spline") mp.interp = MorphInterp::Spline;
                                }
                                if (const FrameValue* dArr = pv.findKey("deltas"); dArr && dArr->kind == FrameValue::Kind::Array) {
                                    for (const auto& row : dArr->arrayVal) {
                                        if (row.kind != FrameValue::Kind::Array || row.arrayVal.size() < 2) continue;
                                        u32 vi = 0;
                                        if (row.arrayVal[0].kind == FrameValue::Kind::Int) vi = static_cast<u32>(std::max<i64>(0, row.arrayVal[0].intVal));
                                        else if (row.arrayVal[0].kind == FrameValue::Kind::String && !row.arrayVal[0].strVal.empty()) {
                                            const std::string& idStr = row.arrayVal[0].strVal;
                                            size_t dig = 0;
                                            while (dig < idStr.size() && !std::isdigit(static_cast<unsigned char>(idStr[dig]))) ++dig;
                                            if (dig < idStr.size()) vi = static_cast<u32>(std::strtoul(idStr.c_str() + dig, nullptr, 10));
                                        }
                                        const FrameValue& dv = row.arrayVal[1];
                                        if (dv.kind == FrameValue::Kind::Array && dv.arrayVal.size() >= 3) {
                                            mp.deltas.push_back({vi, {
                                                static_cast<f32>(dv.arrayVal[0].asNumber(0.0) * mmToSceneScale),
                                                static_cast<f32>(dv.arrayVal[1].asNumber(0.0) * mmToSceneScale),
                                                static_cast<f32>(dv.arrayVal[2].asNumber(0.0) * mmToSceneScale)
                                            }});
                                        }
                                    }
                                }
                                mt.poses.push_back(std::move(mp));
                            }
                        }
                    } else if (kv->strVal == "curvature") {
                        auto& ct = scene.ensureCurvatureTag(eid);
                        if (const FrameValue* pv = tv.findKey("params"); pv && pv->kind == FrameValue::Kind::Object) {
                            if (const FrameValue* mv = pv->findKey("mode"); mv && mv->kind == FrameValue::Kind::String) {
                                ct.mode = (mv->strVal == "Gaussian") ? CurvatureMode::Gaussian : CurvatureMode::Bend;
                            }
                            if (const FrameValue* sv = pv->findKey("smooth")) ct.smooth = sv->asNumber(0.0) * mmToSceneScale;
                            if (const FrameValue* rv = pv->findKey("retopology"); rv && rv->kind == FrameValue::Kind::Bool) ct.retopology = rv->boolVal;
                            if (const FrameValue* av = pv->findKey("angle")) ct.angleDeg = av->asNumber(10.0);
                            if (const FrameValue* dv = pv->findKey("deviation")) ct.deviation = dv->asNumber(0.0) * mmToSceneScale;
                        }
                        if (const FrameValue* mf = tv.findKey("maskedFaces"); mf && mf->kind == FrameValue::Kind::Array) {
                            ct.maskedFaces.clear();
                            for (const auto& fv : mf->arrayVal) {
                                ct.maskedFaces.push_back(static_cast<u32>(std::max<i64>(0, std::llround(fv.asNumber(0.0)))));
                            }
                        }
                    }
                }
            }
            if (const FrameValue* phVal = obj.parameters->findKey("physics"); phVal && phVal->kind == FrameValue::Kind::Object) {
                auto& pt = scene.ensurePhysicsTag(eid);
                if (const FrameValue* v = phVal->findKey("enabled"); v && v->kind == FrameValue::Kind::Bool) pt.enabled = v->boolVal;
                if (const FrameValue* v = phVal->findKey("damping")) pt.damping = v->asNumber(0.985);
                if (const FrameValue* v = phVal->findKey("iterations")) pt.iterations = static_cast<u32>(std::clamp(std::lround(v->asNumber(6.0)), 1l, 32l));
                if (const FrameValue* v = phVal->findKey("stretchStiff")) pt.stretchStiff = v->asNumber(0.95);
                if (const FrameValue* v = phVal->findKey("bendStiff"))    pt.bendStiff    = v->asNumber(0.35);
                if (const FrameValue* v = phVal->findKey("followStiff"))  pt.followStiff  = v->asNumber(0.06);
                if (const FrameValue* v = phVal->findKey("hasGroundY"); v && v->kind == FrameValue::Kind::Bool) pt.hasGroundY = v->boolVal;
                if (const FrameValue* v = phVal->findKey("groundY")) { pt.groundY = v->asNumber(0.0) * mmToSceneScale; }
                if (const FrameValue* gv = phVal->findKey("gravity"); gv && gv->kind == FrameValue::Kind::Array && gv->arrayVal.size() >= 3) {
                    pt.gravity = {gv->arrayVal[0].asNumber(0.0), gv->arrayVal[1].asNumber(-9.81), gv->arrayVal[2].asNumber(0.0)};
                }
                if (const FrameValue* mv = phVal->findKey("vertexMasses"); mv && mv->kind == FrameValue::Kind::Array) {
                    pt.vertexMasses.clear();
                    for (const auto& m : mv->arrayVal) pt.vertexMasses.push_back(m.asNumber(1.0));
                }
                if (const FrameValue* cv = phVal->findKey("colliders"); cv && cv->kind == FrameValue::Kind::Array) {
                    pt.colliderEntityGuids.clear();
                    for (const auto& c : cv->arrayVal) {
                        if (c.kind == FrameValue::Kind::String) {
                            if (auto g = Guid128::fromHex(c.strVal)) pt.colliderEntityGuids.push_back(*g);
                        }
                    }
                }
            }
            if (const FrameValue* cmVal = obj.parameters->findKey("cellMasks"); cmVal && cmVal->kind == FrameValue::Kind::Array) {
                std::vector<MaterialFaceTag> mTags;
                for (const auto& entry : cmVal->arrayVal) {
                    if (entry.kind != FrameValue::Kind::Object) continue;
                    const FrameValue* mHex = entry.findKey("material");
                    const FrameValue* cells = entry.findKey("cells");
                    if (!mHex || mHex->kind != FrameValue::Kind::String || !cells || cells->kind != FrameValue::Kind::Array) continue;
                    auto mg = Guid128::fromHex(mHex->strVal);
                    if (!mg) continue;
                    auto mit = matIdByGuid.find(*mg);
                    if (mit == matIdByGuid.end()) continue;
                    MaterialFaceTag tag{};
                    tag.materialId = mit->second;
                    for (const auto& c : cells->arrayVal) tag.cellIndices.push_back(static_cast<u32>(std::max<i64>(0, std::llround(c.asNumber(0.0)))));
                    if (!tag.cellIndices.empty()) mTags.push_back(std::move(tag));
                }
                if (!mTags.empty()) scene.setMaterialTags(eid, std::move(mTags));
            }
            if (const FrameValue* adVal = obj.parameters->findKey("authorData"); adVal && adVal->kind == FrameValue::Kind::Object) {
                if (const FrameValue* recsVal = adVal->findKey("records"); recsVal && recsVal->kind == FrameValue::Kind::Object) {
                    for (const auto& [rid, rval] : recsVal->objectVal) {
                        AuthorRecord ar{};
                        ar.id = rid;
                        if (rval.kind == FrameValue::Kind::Object) {
                            if (const FrameValue* k = rval.findKey("kind"); k && k->kind == FrameValue::Kind::String) ar.kind = k->strVal;
                            if (const FrameValue* f = rval.findKey("format"); f && f->kind == FrameValue::Kind::String) ar.format = f->strVal;
                            if (const FrameValue* p = rval.findKey("data"); p && p->kind == FrameValue::Kind::String) ar.payload = p->strVal;
                            else if (const FrameValue* s = rval.findKey("source"); s && s->kind == FrameValue::Kind::String) ar.payload = s->strVal;
                        }
                        scene.authorData().replace(desc.guid, std::move(ar));
                    }
                }
            }
        }

        if (!desc.parent.isValid()) outResult.rootEntities.push_back(eid);
        if (merge && recordUndo) mergeHist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(eid)});
        ++outResult.importedEntities;
        if (meshIdx == kInvalidU32) ++outResult.skippedEmptyNodes;
    }

    if (merge && recordUndo && !mergeHist.ops.empty()) {
        scene.commitHistory(std::move(mergeHist));
    }

    scene.evaluateHierarchy(jobs);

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
                if (scene.kinds()[slot] == EntityKind::SplinePatch) {
                    ++outResult.evaluatedSplines;
                    if (outMeshes[mi].triMaterialIds.empty() && !obj.materialTags.empty()) {
                        u32 bMat = scene.materialIds()[slot];
                        applyMaterialMasksToMesh(outMeshes[mi], obj.materialTags, bMat);
                    }
                }
            }
        }
    }

    // Restore Scene Documentation, Shading Mode (9 modes), Fields, Programs, Root AuthorData, Timeline & Animation tracks
    if (!merge && doc.globalParameters.has_value() && doc.globalParameters->kind == FrameValue::Kind::Object) {
        if (const FrameValue* smVal = doc.globalParameters->findKey("shadingMode")) {
            if (smVal->kind == FrameValue::Kind::String) {
                const std::string& s = smVal->strVal;
                if (s == "solid")                scene.setSavedShadingMode(0u);
                else if (s == "solid-wire")      scene.setSavedShadingMode(1u);
                else if (s == "solid-isoparms")  scene.setSavedShadingMode(2u);
                else if (s == "wire")            scene.setSavedShadingMode(3u);
                else if (s == "isoparms")        scene.setSavedShadingMode(4u);
                else if (s == "off")             scene.setSavedShadingMode(5u);
                else if (s == "render")          scene.setSavedShadingMode(6u);
                else if (s == "render-wire")     scene.setSavedShadingMode(7u);
                else if (s == "render-isoparms") scene.setSavedShadingMode(8u);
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
                        prog.widgets.push_back(std::move(w));
                    }
                }
                if (!prog.id.empty()) scene.programs().set(std::move(prog));
            }
        }
        if (const FrameValue* adVal = doc.globalParameters->findKey("authorData"); adVal && adVal->kind == FrameValue::Kind::Object) {
            if (const FrameValue* recsVal = adVal->findKey("records"); recsVal && recsVal->kind == FrameValue::Kind::Object) {
                for (const auto& [rid, rval] : recsVal->objectVal) {
                    AuthorRecord ar{};
                    ar.id = rid;
                    if (rval.kind == FrameValue::Kind::Object) {
                        if (const FrameValue* k = rval.findKey("kind"); k && k->kind == FrameValue::Kind::String) ar.kind = k->strVal;
                        if (const FrameValue* f = rval.findKey("format"); f && f->kind == FrameValue::Kind::String) ar.format = f->strVal;
                        if (const FrameValue* p = rval.findKey("data"); p && p->kind == FrameValue::Kind::String) ar.payload = p->strVal;
                        else if (const FrameValue* s = rval.findKey("source"); s && s->kind == FrameValue::Kind::String) ar.payload = s->strVal;
                    }
                    scene.authorData().replace(K::zero, std::move(ar));
                }
            }
        }
        if (const FrameValue* tlVal = doc.globalParameters->findKey("timeline")) {
            auto& tl = scene.animation().timeline();
            if (const FrameValue* v = tlVal->findKey("fps"))          tl.fps          = std::clamp(v->asNumber(60.0), 1.0, 240.0);
            if (const FrameValue* v = tlVal->findKey("startFrame"))   tl.startFrame   = v->asNumber(0.0);
            if (const FrameValue* v = tlVal->findKey("endFrame"))     tl.endFrame     = std::max(tl.startFrame + 1.0, v->asNumber(240.0));
            if (const FrameValue* v = tlVal->findKey("currentFrame")) tl.currentFrame = std::clamp(v->asNumber(0.0), tl.startFrame, tl.endFrame);
            if (const FrameValue* v = tlVal->findKey("loop"); v && v->kind == FrameValue::Kind::Bool) tl.loop = v->boolVal;
        }
        if (const FrameValue* trArr = doc.globalParameters->findKey("tracks"); trArr && trArr->kind == FrameValue::Kind::Array) {
            for (const auto& tv : trArr->arrayVal) {
                if (tv.kind != FrameValue::Kind::Object) continue;
                const FrameValue* gVal = tv.findKey("target");
                const FrameValue* cVal = tv.findKey("channel");
                const FrameValue* kArr = tv.findKey("keys");
                if (!gVal || gVal->kind != FrameValue::Kind::String || !cVal || !kArr || kArr->kind != FrameValue::Kind::Array) continue;
                const auto tgOpt = Guid128::fromHex(gVal->strVal);
                if (!tgOpt.has_value()) continue;
                const Guid128 tg = *tgOpt;
                const auto ch = static_cast<AnimChannelKind>(std::clamp(static_cast<i64>(std::llround(cVal->asNumber(0.0))), 0ll, 15ll));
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
                    kf.interp = static_cast<InterpMode>(std::clamp(static_cast<i64>(std::llround(kv.arrayVal[2].asNumber(0.0))), 0ll, 2ll));
                    if (kv.arrayVal.size() >= 8) {
                        kf.inTangent   = {kv.arrayVal[3].asNumber(-5.0), kv.arrayVal[4].asNumber(0.0)};
                        kf.outTangent  = {kv.arrayVal[5].asNumber( 5.0), kv.arrayVal[6].asNumber(0.0)};
                        kf.autoTangent = (kv.arrayVal[7].asNumber(1.0) > 0.5);
                    }
                    tr.keys.push_back(kf);
                }
                if (!tr.keys.empty()) {
                    tr.recomputeAutoTangents();
                    scene.animation().tracksMut().push_back(std::move(tr));
                }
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
        if (scene.animation().hasTracks()) {
            scene.animation().evaluateIntoScene(scene, scene.animation().timeline().currentFrame);
            scene.animation().evaluatePointDeforms(scene, outMeshes, scene.animation().timeline().currentFrame);
            scene.evaluateHierarchy(jobs);
        }
    }

    if (!merge && outCamera && doc.camera.size() >= 6) {
        outResult.importedCamera = outCamera->fromHashCameraArray(doc.camera, mmToSceneScale);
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

bool exportSceneToHash(const SceneStore& scene,
                       std::span<const CanonicalMesh> meshes,
                       std::vector<u8>& outBytes,
                       f64 sceneToMmScale,
                       bool compress,
                       const ViewportCamera* perspectiveCamera) {
    std::vector<RawHashRecord> recs;
    const u32 n = scene.count();
    recs.reserve(static_cast<size_t>(n) * 6u + scene.materials().size() * 4u + scene.textureAssets().size() * 2u + 10u);

    auto addU32 = [&](Guid128 id, u32 val) {
        RawHashRecord r{id, RecordType::Uint32, 0, {}};
        r.payload.resize(4);
        std::memcpy(r.payload.data(), &val, 4);
        recs.push_back(std::move(r));
    };
    auto addU8 = [&](Guid128 id, u8 val) {
        recs.push_back(RawHashRecord{id, RecordType::Bytes, 0, {val}});
    };
    auto addText = [&](Guid128 id, const std::string& s) {
        recs.push_back(RawHashRecord{id, RecordType::Text, 0,
            std::vector<u8>(reinterpret_cast<const u8*>(s.data()), reinterpret_cast<const u8*>(s.data()) + s.size())});
    };
    auto addIds = [&](Guid128 id, std::span<const Guid128> ids) {
        RawHashRecord r{id, RecordType::Ids, 0, {}};
        r.payload.resize(ids.size() * 16);
        for (size_t i = 0; i < ids.size(); ++i) ids[i].toWireBytes(r.payload.data() + i * 16);
        recs.push_back(std::move(r));
    };
    auto addF64 = [&](Guid128 id, std::span<const f64> vals) {
        RawHashRecord r{id, RecordType::Float64, 0, {}};
        r.payload.resize(vals.size() * 8);
        if (!vals.empty()) std::memcpy(r.payload.data(), vals.data(), vals.size() * 8);
        recs.push_back(std::move(r));
    };

    // Header global records: K::version = 1, K::all = guids, K::units, optional K::camera
    addU32(K::version, 1u);
    addIds(K::all, scene.guids());
    recs.push_back(RawHashRecord{K::units, RecordType::Bytes, 0, {scene.savedDisplayUnit(), scene.savedDisplayUnit()}});
    if (perspectiveCamera) {
        const auto camArr = perspectiveCamera->toHashCameraArray(sceneToMmScale);
        addF64(K::camera, camArr);
    }

    // Export Scene Documentation, Shading Mode (9 modes), Fields, Programs, Root AuthorData, Timeline & Animation tracks
    const AuthorEnvelope* rootAd = scene.authorData().find(K::zero);
    const bool hasRootAd   = (rootAd && !rootAd->records.empty());
    const bool hasDoc      = !scene.documentation().text().empty();
    const bool hasFields   = !scene.fields().all().empty();
    const bool hasPrograms = !scene.programs().all().empty();
    const bool hasShading  = (scene.savedShadingMode() != 2u);
    if (scene.animation().hasTracks() || hasDoc || hasRootAd || hasFields || hasPrograms || hasShading) {
        auto makeNum  = [](f64 v) { FrameValue fv{}; fv.kind = FrameValue::Kind::Double; fv.dblVal = v; return fv; };
        auto makeStr  = [](std::string s) { FrameValue fv{}; fv.kind = FrameValue::Kind::String; fv.strVal = std::move(s); return fv; };
        auto makeBool = [](bool b) { FrameValue fv{}; fv.kind = FrameValue::Kind::Bool; fv.boolVal = b; return fv; };

        FrameValue rootParams{};
        rootParams.kind = FrameValue::Kind::Object;

        if (hasShading) {
            static constexpr const char* kShadeNames[9] = {
                "solid","solid-wire","solid-isoparms","wire","isoparms","off","render","render-wire","render-isoparms"
            };
            const u8 sm = std::min<u8>(scene.savedShadingMode(), 8u);
            rootParams.objectVal.emplace_back("shadingMode", makeStr(kShadeNames[sm]));
        }
        if (hasDoc) {
            rootParams.objectVal.emplace_back("documentation", makeStr(scene.documentation().text()));
        }
        if (hasFields) {
            FrameValue fArr{}; fArr.kind = FrameValue::Kind::Array;
            for (const auto& [owner, fmap] : scene.fields().all()) {
                for (const auto& [fname, fe] : fmap) {
                    FrameValue fo{}; fo.kind = FrameValue::Kind::Object;
                    if (owner.isValid()) fo.objectVal.emplace_back("owner", makeStr(owner.toHex()));
                    fo.objectVal.emplace_back("name", makeStr(fe.name));
                    fo.objectVal.emplace_back("kind", makeStr(fe.kind));
                    fo.objectVal.emplace_back("numVal", makeNum(fe.numVal));
                    fo.objectVal.emplace_back("boolVal", makeBool(fe.boolVal));
                    fo.objectVal.emplace_back("strVal", makeStr(fe.strVal));
                    fArr.arrayVal.push_back(std::move(fo));
                }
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
                    wArr.arrayVal.push_back(std::move(wo));
                }
                po.objectVal.emplace_back("widgets", std::move(wArr));
                pArr.arrayVal.push_back(std::move(po));
            }
            rootParams.objectVal.emplace_back("programs", std::move(pArr));
        }
        if (hasRootAd) {
            FrameValue ad{}; ad.kind = FrameValue::Kind::Object;
            FrameValue rr{}; rr.kind = FrameValue::Kind::Object;
            for (const auto& [rid, ar] : rootAd->records) {
                FrameValue rv{}; rv.kind = FrameValue::Kind::Object;
                rv.objectVal.emplace_back("kind", makeStr(ar.kind));
                if (!ar.format.empty()) rv.objectVal.emplace_back("format", makeStr(ar.format));
                rv.objectVal.emplace_back("data", makeStr(ar.payload));
                rr.objectVal.emplace_back(rid, std::move(rv));
            }
            ad.objectVal.emplace_back("records", std::move(rr));
            rootParams.objectVal.emplace_back("authorData", std::move(ad));
        }

        if (scene.animation().hasTracks()) {
            const auto& tl = scene.animation().timeline();
            FrameValue tlObj{};
            tlObj.kind = FrameValue::Kind::Object;
            tlObj.objectVal.emplace_back("fps", makeNum(tl.fps));
            tlObj.objectVal.emplace_back("startFrame", makeNum(tl.startFrame));
            tlObj.objectVal.emplace_back("endFrame", makeNum(tl.endFrame));
            tlObj.objectVal.emplace_back("currentFrame", makeNum(tl.currentFrame));
            tlObj.objectVal.emplace_back("loop", makeBool(tl.loop));

            FrameValue tracksArr{};
            tracksArr.kind = FrameValue::Kind::Array;
            for (const auto& tr : scene.animation().tracks()) {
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
                    kArr.arrayVal.push_back(std::move(row));
                }
                tObj.objectVal.emplace_back("keys", std::move(kArr));
                tracksArr.arrayVal.push_back(std::move(tObj));
            }

            rootParams.objectVal.emplace_back("timeline", std::move(tlObj));
            rootParams.objectVal.emplace_back("tracks", std::move(tracksArr));

            if (!scene.animation().pointTracks().empty()) {
                FrameValue ptArr{}; ptArr.kind = FrameValue::Kind::Array;
                for (const auto& pt : scene.animation().pointTracks()) {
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
                rootParams.objectVal.emplace_back("pointTracks", std::move(ptArr));
            }
        }

        std::vector<u8> valBytes;
        if (encodeFrameValue(rootParams, valBytes)) {
            recs.push_back(RawHashRecord{K::parameters, RecordType::Value, 0, std::move(valBytes)});
        }
    }

    const auto& guids    = scene.guids();
    const auto& parents  = scene.parentSlots();
    const auto& locals   = scene.localTransforms();
    const auto& pivots   = scene.localPivots();
    const auto& meshIdxs = scene.meshIndices();
    const auto& entMats  = scene.materialIds();
    const auto& flags    = scene.flags();
    const auto& names    = scene.names();
    const auto& colors   = scene.colors();
    const auto& roughs   = scene.roughness();
    const auto& metals   = scene.metallic();
    const auto& matTypes = scene.matTypes();

    // 1. Export Texture Assets (K::assets)
    const auto& texAssets = scene.textureAssets();
    if (!texAssets.empty()) {
        std::vector<Guid128> assetIds;
        assetIds.reserve(texAssets.size());
        for (const auto& a : texAssets) {
            assetIds.push_back(a.uid);
            if (!a.encodedBytes.empty()) {
                recs.push_back(RawHashRecord{address(a.uid, K::image), RecordType::Bytes, 0, a.encodedBytes});
            } else if (!a.path.empty()) {
                addText(address(a.uid, K::path), a.path);
            }
        }
        addIds(K::assets, assetIds);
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
    for (const auto& m : sceneMats) {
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
    std::vector<Guid128> entityMatGuid(n);
    for (u32 i = 0; i < n; ++i) {
        if (entMats[i] != kInvalidU32 && entMats[i] < sceneMats.size()) {
            entityMatGuid[i] = sceneMats[entMats[i]].uid;
            continue;
        }
        const u64 key = (static_cast<u64>(colors[i]) << 32) |
                        (static_cast<u64>(roughs[i]) << 16) |
                        (static_cast<u64>(metals[i]) << 8) |
                        static_cast<u64>(matTypes[i]);
        auto it = synthMatGuidByKey.find(key);
        if (it == synthMatGuidByKey.end()) {
            const u64 idx = static_cast<u64>(matOrder.size() + 1);
            const Guid128 mUid{0x4652414D454D4154ull ^ (idx * 0x9E3779B97F4A7C15ull), key ^ (idx * 0xBF58476D1CE4E5B9ull)};
            synthMatGuidByKey[key] = mUid;
            matOrder.push_back(mUid);
            entityMatGuid[i] = mUid;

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
            entityMatGuid[i] = it->second;
        }
    }
    if (!matOrder.empty()) {
        addIds(K::materials, matOrder);
    }

    // 3. Export objects, transforms, lights, meshes, UVs, and per-triangle K::faces material tags
    const auto& kinds = scene.kinds();
    const auto& eids  = scene.entityIds();
    for (u32 i = 0; i < n; ++i) {
        const Guid128 oid = guids[i];
        const u32 mIdx = meshIdxs[i];
        const bool hasMesh = (mIdx != kInvalidU32 && mIdx < meshes.size() && !meshes[mIdx].positions.empty() && !meshes[mIdx].indices.empty());
        const bool isLight = (kinds[i] == EntityKind::Light);
        const u8 objType = isLight ? 2u : (hasMesh ? 1u : 0u);

        if (objType != 1u) addU8(address(oid, K::type), objType);
        const std::string& nm = names[i];
        if (!nm.empty() && nm != (objType == 0 ? "Scene" : "Mesh")) {
            addText(address(oid, K::name), nm);
        }
        if (parents[i] != kInvalidU32 && parents[i] < n) {
            const Guid128 pGuid = guids[parents[i]];
            addIds(address(oid, K::parent), std::span<const Guid128>(&pGuid, 1));
        }
        const u8 hFlags = static_cast<u8>(((flags[i] & kEntityVisible) ? 1u : 0u) | ((flags[i] & kEntityEnabled) ? 2u : 0u));
        if (hFlags != 3u) addU8(address(oid, K::flags), hFlags);

        if (isLight) {
            if (const LightParams* lp = scene.lightParams(eids[i])) {
                const std::array<f64, 6> lArr{
                    lp->kind == LightKind::Point ? 1.0 : 0.0,
                    static_cast<f64>(lp->color.x),
                    static_cast<f64>(lp->color.y),
                    static_cast<f64>(lp->color.z),
                    static_cast<f64>(lp->intensity),
                    static_cast<f64>(lp->radius)
                };
                addF64(address(oid, K::light), lArr);
            }
        }

        // Export authoring SPL1 spline/CAD/parametric/generator blobs (never baking away parametric authoring!)
        bool exportedAuthoringSpline = false;
        auto writeSplineBlob = [&](const SplineAuthoringBlob& sb) {
            std::vector<u8> blobBytes;
            if (encodeSplineBlob(sb, blobBytes)) {
                recs.push_back(RawHashRecord{address(oid, K::spline), RecordType::Bytes, 0, std::move(blobBytes)});
                exportedAuthoringSpline = true;
            }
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
                SplineCageData mmCage = sd->cage;
                for (auto& v : mmCage.vertices) v.pos = v.pos * sceneToMmScale;
                for (auto& s : mmCage.segments) { s.ha = s.ha * sceneToMmScale; s.hb = s.hb * sceneToMmScale; }
                sb.data = std::move(mmCage);
                writeSplineBlob(sb);
            }
        } else if (kinds[i] == EntityKind::SplinePatch) {
            SplineAuthoringBlob sb{};
            sb.type = SplineShapeType::SplinePatch;
            if (const auto* sp = scene.splinePatchParams(eids[i])) {
                sb.params.push_back({"mode", std::string(sp->mode == SplinePatchMode::Organic ? "organic" : "cad")});
                sb.params.push_back({"subdivision", static_cast<f64>(sp->subdiv)});
                sb.params.push_back({"auto lod", sp->autoLod});
            }
            if (const SplineNodeData* sd = scene.splineData(eids[i]); sd && !sd->cage.vertices.empty()) {
                SplineCageData mmCage = sd->cage;
                for (auto& v : mmCage.vertices) v.pos = v.pos * sceneToMmScale;
                for (auto& s : mmCage.segments) { s.ha = s.ha * sceneToMmScale; s.hb = s.hb * sceneToMmScale; }
                sb.data = std::move(mmCage);
            }
            writeSplineBlob(sb);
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
                sb.params.push_back({"offset", ep->depth * sceneToMmScale});
                const f64 sbv = (ep->startBevelSize >= 0.0) ? ep->startBevelSize : ep->bevelSize;
                const f64 ebv = (ep->endBevelSize >= 0.0) ? ep->endBevelSize : ep->bevelSize;
                sb.params.push_back({"start fillet", sbv * sceneToMmScale});
                sb.params.push_back({"end fillet", ebv * sceneToMmScale});
                sb.params.push_back({"startBevelRound", ep->startBevelRound});
                sb.params.push_back({"endBevelRound", ep->endBevelRound});
                sb.params.push_back({"bevelSegments", static_cast<f64>(ep->bevelSegments)});
                sb.params.push_back({"start cap", ep->capStart});
                sb.params.push_back({"end cap", ep->capEnd});
                sb.params.push_back({"subdiv", static_cast<f64>(ep->subdivPerCurve)});
                writeSplineBlob(sb);
            }
        } else if (kinds[i] == EntityKind::Lathe) {
            if (const cad::LatheParams* lp = scene.latheParams(eids[i])) {
                SplineAuthoringBlob sb{};
                sb.type = SplineShapeType::Lathe;
                sb.params.push_back({"segments", static_cast<f64>(lp->segments)});
                sb.params.push_back({"angle", lp->angleDeg});
                sb.params.push_back({"axis", static_cast<f64>(lp->axis)});
                sb.params.push_back({"capEnds", lp->capEnds});
                writeSplineBlob(sb);
            }
        } else if (kinds[i] == EntityKind::Sweep) {
            if (const cad::SweepParams* sp = scene.sweepParams(eids[i])) {
                SplineAuthoringBlob sb{};
                sb.type = SplineShapeType::Sweep;
                sb.params.push_back({"scaleStart", sp->scaleStart});
                sb.params.push_back({"scaleEnd", sp->scaleEnd});
                sb.params.push_back({"twistDeg", sp->twistDeg});
                sb.params.push_back({"capEnds", sp->capEnds});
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
                sb.params.push_back({"smoothing", up->smoothing * sceneToMmScale});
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
                sb.params.push_back({"X", sp->axisX});
                sb.params.push_back({"Y", sp->axisY});
                sb.params.push_back({"Z", sp->axisZ});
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
                sb.params.push_back({"count", static_cast<f64>(cp->countX)});
                sb.params.push_back({"count x", static_cast<f64>(cp->countX)});
                sb.params.push_back({"count y", static_cast<f64>(cp->countY)});
                sb.params.push_back({"count z", static_cast<f64>(cp->countZ)});
                sb.params.push_back({"spacing x", cp->spacing.x * sceneToMmScale});
                sb.params.push_back({"spacing y", cp->spacing.y * sceneToMmScale});
                sb.params.push_back({"spacing z", cp->spacing.z * sceneToMmScale});
                sb.params.push_back({"radius", cp->radius * sceneToMmScale});
                sb.params.push_back({"angle", cp->endAngleDeg});
                if (cp->targetGuid.isValid()) sb.params.push_back({"object", cp->targetGuid.toHex()});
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
        } else if (kinds[i] == EntityKind::Target) {
            if (const TargetParams* tp = scene.targetParams(eids[i])) {
                SplineAuthoringBlob sb{};
                sb.type = SplineShapeType::Target;
                sb.params.push_back({"object", tp->targetGuid.isValid() ? tp->targetGuid.toHex() : std::string{}});
                writeSplineBlob(sb);
            }
        } else if (kinds[i] == EntityKind::Camera) {
            if (const CameraParams* cp = scene.cameraParams(eids[i])) {
                SplineAuthoringBlob sb{};
                sb.type = SplineShapeType::Render;
                sb.params.push_back({"resolution x", static_cast<f64>(cp->resX)});
                sb.params.push_back({"resolution y", static_cast<f64>(cp->resY)});
                sb.params.push_back({"samples", static_cast<f64>(cp->samples)});
                sb.params.push_back({"renderer", std::string(cp->usePathTracer ? "Path tracer" : "Viewport")});
                sb.params.push_back({"environment", cp->environment});
                sb.params.push_back({"fov", cp->fovDeg});
                writeSplineBlob(sb);
                const std::array<f64, 4> projArr{cp->fovDeg, 0.01, 10000.0, 0.0};
                addF64(address(oid, K::projection), projArr);
            }
        }

        // Export per-object binary FrameValue parameters (Plant/StockAsset library, patchUV, cellMasks, Morph, Physics, Curvature, AuthorData, CreaseAngle)
        {
            FrameValue objParams{};
            objParams.kind = FrameValue::Kind::Object;
            auto makeDbl = [](f64 v) { FrameValue fv{}; fv.kind = FrameValue::Kind::Double; fv.dblVal = v; return fv; };
            auto makeStr = [](std::string s) { FrameValue fv{}; fv.kind = FrameValue::Kind::String; fv.strVal = std::move(s); return fv; };
            auto makeBool = [](bool b) { FrameValue fv{}; fv.kind = FrameValue::Kind::Bool; fv.boolVal = b; return fv; };

            if (kinds[i] == EntityKind::Plant) {
                if (const auto* pp = scene.plantParams(eids[i])) {
                    FrameValue lib{}; lib.kind = FrameValue::Kind::Object;
                    lib.objectVal.push_back({"type", makeStr("tree")});
                    FrameValue pr{}; pr.kind = FrameValue::Kind::Object;
                    pr.objectVal.push_back({"type", makeStr(plants::plantPresetId(pp->preset))});
                    pr.objectVal.push_back({"height", makeDbl(pp->heightMm)});
                    pr.objectVal.push_back({"trunks", makeDbl(static_cast<f64>(pp->trunks))});
                    pr.objectVal.push_back({"spread", makeDbl(pp->spread)});
                    pr.objectVal.push_back({"conifer shape", makeDbl(pp->coniferShape)});
                    pr.objectVal.push_back({"branching", makeDbl(pp->branching)});
                    pr.objectVal.push_back({"crookedness", makeDbl(pp->crookedness)});
                    pr.objectVal.push_back({"trunk thickness", makeDbl(pp->trunkThickness)});
                    pr.objectVal.push_back({"growth", makeDbl(pp->growth)});
                    pr.objectVal.push_back({"day of year", makeDbl(pp->dayOfYear)});
                    pr.objectVal.push_back({"density", makeDbl(pp->density)});
                    pr.objectVal.push_back({"seed", makeDbl(static_cast<f64>(pp->seed))});
                    lib.objectVal.push_back({"params", std::move(pr)});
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
                    objParams.objectVal.push_back({"library", std::move(lib)});
                }
            }
            if (const auto* sp = scene.splinePatchParams(eids[i]); sp && sp->hasPatchUV) {
                FrameValue puv{}; puv.kind = FrameValue::Kind::Object;
                auto encodeLoop = [&](const std::vector<Vec2f>& loop) {
                    FrameValue arr{}; arr.kind = FrameValue::Kind::Array;
                    for (const Vec2f& uv : loop) {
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
            if (const auto* mTags = scene.materialTags(eids[i]); mTags && !mTags->empty()) {
                FrameValue cmArr{}; cmArr.kind = FrameValue::Kind::Array;
                for (const auto& mt : *mTags) {
                    if (mt.cellIndices.empty() || mt.materialId >= sceneMats.size()) continue;
                    FrameValue entry{}; entry.kind = FrameValue::Kind::Object;
                    entry.objectVal.push_back({"material", makeStr(sceneMats[mt.materialId].uid.toHex())});
                    FrameValue cArr{}; cArr.kind = FrameValue::Kind::Array;
                    for (u32 ci : mt.cellIndices) cArr.arrayVal.push_back(makeDbl(static_cast<f64>(ci)));
                    entry.objectVal.push_back({"cells", std::move(cArr)});
                    cmArr.arrayVal.push_back(std::move(entry));
                }
                if (!cmArr.arrayVal.empty()) objParams.objectVal.push_back({"cellMasks", std::move(cmArr)});
            }
            if (hasMesh && std::abs(meshes[mIdx].creaseAngleDeg - 44.0f) > 1e-3f) {
                objParams.objectVal.push_back({"creaseAngle", makeDbl(meshes[mIdx].creaseAngleDeg)});
            }
            FrameValue tagsArr{}; tagsArr.kind = FrameValue::Kind::Array;
            if (const MorphTag* mt = scene.morphTag(eids[i])) {
                FrameValue tv{}; tv.kind = FrameValue::Kind::Object;
                tv.objectVal.push_back({"kind", makeStr("morph")});
                tv.objectVal.push_back({"domain", makeStr(mt->isSplineDomain ? "spline" : "polygon")});
                FrameValue pArr{}; pArr.kind = FrameValue::Kind::Array;
                for (const auto& mp : mt->poses) {
                    FrameValue pv{}; pv.kind = FrameValue::Kind::Object;
                    pv.objectVal.push_back({"id", makeStr(mp.id)});
                    pv.objectVal.push_back({"name", makeStr(mp.name)});
                    pv.objectVal.push_back({"weight", makeDbl(mp.weight)});
                    pv.objectVal.push_back({"interpolation", makeStr(mp.interp == MorphInterp::Arc ? "Arc" : (mp.interp == MorphInterp::Spline ? "Spline" : "Linear"))});
                    FrameValue dArr{}; dArr.kind = FrameValue::Kind::Array;
                    for (const auto& [vi, delta] : mp.deltas) {
                        FrameValue row{}; row.kind = FrameValue::Kind::Array;
                        FrameValue viVal{}; viVal.kind = FrameValue::Kind::Int; viVal.intVal = vi;
                        FrameValue dv{}; dv.kind = FrameValue::Kind::Array;
                        dv.arrayVal.push_back(makeDbl(delta.x * sceneToMmScale));
                        dv.arrayVal.push_back(makeDbl(delta.y * sceneToMmScale));
                        dv.arrayVal.push_back(makeDbl(delta.z * sceneToMmScale));
                        row.arrayVal.push_back(std::move(viVal));
                        row.arrayVal.push_back(std::move(dv));
                        dArr.arrayVal.push_back(std::move(row));
                    }
                    pv.objectVal.push_back({"deltas", std::move(dArr)});
                    pArr.arrayVal.push_back(std::move(pv));
                }
                tv.objectVal.push_back({"poses", std::move(pArr)});
                tagsArr.arrayVal.push_back(std::move(tv));
            }
            if (const CurvatureTag* ct = scene.curvatureTag(eids[i])) {
                FrameValue tv{}; tv.kind = FrameValue::Kind::Object;
                tv.objectVal.push_back({"kind", makeStr("curvature")});
                FrameValue pr{}; pr.kind = FrameValue::Kind::Object;
                pr.objectVal.push_back({"mode", makeStr(ct->mode == CurvatureMode::Gaussian ? "Gaussian" : "Bend")});
                pr.objectVal.push_back({"smooth", makeDbl(ct->smooth * sceneToMmScale)});
                pr.objectVal.push_back({"retopology", makeBool(ct->retopology)});
                pr.objectVal.push_back({"angle", makeDbl(ct->angleDeg)});
                pr.objectVal.push_back({"deviation", makeDbl(ct->deviation * sceneToMmScale)});
                tv.objectVal.push_back({"params", std::move(pr)});
                if (!ct->maskedFaces.empty()) {
                    FrameValue mf{}; mf.kind = FrameValue::Kind::Array;
                    for (u32 fi : ct->maskedFaces) mf.arrayVal.push_back(makeDbl(static_cast<f64>(fi)));
                    tv.objectVal.push_back({"maskedFaces", std::move(mf)});
                }
                tagsArr.arrayVal.push_back(std::move(tv));
            }
            if (!tagsArr.arrayVal.empty()) objParams.objectVal.push_back({"tags", std::move(tagsArr)});
            if (const SplinePhysicsTag* pt = scene.physicsTag(eids[i])) {
                FrameValue ph{}; ph.kind = FrameValue::Kind::Object;
                ph.objectVal.push_back({"enabled", makeBool(pt->enabled)});
                ph.objectVal.push_back({"damping", makeDbl(pt->damping)});
                ph.objectVal.push_back({"iterations", makeDbl(static_cast<f64>(pt->iterations))});
                ph.objectVal.push_back({"stretchStiff", makeDbl(pt->stretchStiff)});
                ph.objectVal.push_back({"bendStiff", makeDbl(pt->bendStiff)});
                ph.objectVal.push_back({"followStiff", makeDbl(pt->followStiff)});
                ph.objectVal.push_back({"hasGroundY", makeBool(pt->hasGroundY)});
                if (pt->hasGroundY) ph.objectVal.push_back({"groundY", makeDbl(pt->groundY * sceneToMmScale)});
                FrameValue gv{}; gv.kind = FrameValue::Kind::Array;
                gv.arrayVal.push_back(makeDbl(pt->gravity.x));
                gv.arrayVal.push_back(makeDbl(pt->gravity.y));
                gv.arrayVal.push_back(makeDbl(pt->gravity.z));
                ph.objectVal.push_back({"gravity", std::move(gv)});
                if (!pt->vertexMasses.empty()) {
                    FrameValue mv{}; mv.kind = FrameValue::Kind::Array;
                    for (f64 m : pt->vertexMasses) mv.arrayVal.push_back(makeDbl(m));
                    ph.objectVal.push_back({"vertexMasses", std::move(mv)});
                }
                if (!pt->colliderEntityGuids.empty()) {
                    FrameValue cv{}; cv.kind = FrameValue::Kind::Array;
                    for (const Guid128& cg : pt->colliderEntityGuids) cv.arrayVal.push_back(makeStr(cg.toHex()));
                    ph.objectVal.push_back({"colliders", std::move(cv)});
                }
                objParams.objectVal.push_back({"physics", std::move(ph)});
            }
            if (const AuthorEnvelope* env = scene.authorData().find(oid); env && !env->records.empty()) {
                FrameValue ad{}; ad.kind = FrameValue::Kind::Object;
                FrameValue rr{}; rr.kind = FrameValue::Kind::Object;
                for (const auto& [rid, ar] : env->records) {
                    FrameValue rv{}; rv.kind = FrameValue::Kind::Object;
                    rv.objectVal.push_back({"kind", makeStr(ar.kind)});
                    if (!ar.format.empty()) rv.objectVal.push_back({"format", makeStr(ar.format)});
                    rv.objectVal.push_back({"data", makeStr(ar.payload)});
                    rr.objectVal.push_back({rid, std::move(rv)});
                }
                ad.objectVal.push_back({"records", std::move(rr)});
                objParams.objectVal.push_back({"authorData", std::move(ad)});
            }
            if (!objParams.objectVal.empty()) {
                std::vector<u8> pvBytes;
                if (encodeFrameValue(objParams, pvBytes)) {
                    recs.push_back(RawHashRecord{address(oid, K::parameters), RecordType::Value, 0, std::move(pvBytes)});
                }
            }
        }

        Mat4d localMm = locals[i];
        localMm.m[12] *= sceneToMmScale;
        localMm.m[13] *= sceneToMmScale;
        localMm.m[14] *= sceneToMmScale;
        if (!isIdentityMat4d(localMm)) {
            const auto packed = packFrameMatrix12(localMm);
            addF64(address(oid, K::matrix), packed);
        }

        Mat4d pivotMm = pivots[i];
        pivotMm.m[12] *= sceneToMmScale;
        pivotMm.m[13] *= sceneToMmScale;
        pivotMm.m[14] *= sceneToMmScale;
        if (!isIdentityMat4d(pivotMm)) {
            const auto packed = packFrameMatrix12(pivotMm);
            addF64(address(oid, K::pivot), packed);
        }

        if (exportedAuthoringSpline) {
            const Guid128 baseUid = entityMatGuid[i];
            if (baseUid.isValid()) {
                const Guid128 tagUid{oid.hi ^ 0x5441474D41544552ull, oid.lo ^ baseUid.lo ^ 0xA5A55A5Au};
                addIds(address(tagUid, K::material), std::span<const Guid128>(&baseUid, 1));
                addIds(address(oid, K::tags), std::span<const Guid128>(&tagUid, 1));
            }
        } else if (hasMesh) {
            const CanonicalMesh& cm = meshes[mIdx];
            const size_t triCount = cm.indices.size() / 3;

            std::vector<Guid128> tagList;
            const Guid128 baseUid = entityMatGuid[i];
            if (baseUid.isValid()) {
                const Guid128 tagUid{oid.hi ^ 0x5441474D41544552ull, oid.lo ^ baseUid.lo ^ 0xA5A55A5Au};
                tagList.push_back(tagUid);
                addIds(address(tagUid, K::material), std::span<const Guid128>(&baseUid, 1));
            }

            // Export per-triangle K::faces material masks if present
            if (cm.triMaterialIds.size() == triCount && !cm.materialPalette.empty()) {
                const size_t maskBytes = (triCount + 7u) / 8u;
                for (size_t s = 0; s < cm.materialPalette.size(); ++s) {
                    const u32 gMatId = cm.materialPalette[s];
                    if (gMatId >= sceneMats.size()) continue;
                    std::vector<u8> mask(maskBytes, 0u);
                    bool anySet = false;
                    const u16 slot = static_cast<u16>(s + 1);
                    for (size_t f = 0; f < triCount; ++f) {
                        if (cm.triMaterialIds[f] == slot) {
                            mask[f >> 3] |= static_cast<u8>(1u << (f & 7u));
                            anySet = true;
                        }
                    }
                    if (!anySet) continue;
                    const Guid128 mUid = sceneMats[gMatId].uid;
                    const Guid128 tagUid{oid.hi ^ (0x5441474641434553ull + s * 0x9E3779B9ull),
                                         oid.lo ^ mUid.lo ^ (static_cast<u64>(s + 1) * 0xBF58476D1CE4E5B9ull)};
                    tagList.push_back(tagUid);
                    addIds(address(tagUid, K::material), std::span<const Guid128>(&mUid, 1));
                    recs.push_back(RawHashRecord{address(tagUid, K::faces), RecordType::Bytes, 0, std::move(mask)});
                }
            }

            // Export face-varying UVs if authored
            if (cm.hasAuthoredUv && cm.uvs.size() == cm.positions.size() && triCount > 0) {
                const Guid128 uvTagUid{oid.hi ^ 0x5441475556434F52ull, oid.lo ^ 0x5556555655565556ull};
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
                recs.push_back(std::move(uvRec));
            }

            if (!tagList.empty()) {
                addIds(address(oid, K::tags), tagList);
            }

            RawHashRecord posRec{address(oid, K::positions), RecordType::Float32, 0, {}};
            posRec.payload.resize(cm.positions.size() * 12);
            for (size_t v = 0; v < cm.positions.size(); ++v) {
                const f32 p[3] = {
                    static_cast<f32>(static_cast<f64>(cm.positions[v].x) * sceneToMmScale),
                    static_cast<f32>(static_cast<f64>(cm.positions[v].y) * sceneToMmScale),
                    static_cast<f32>(static_cast<f64>(cm.positions[v].z) * sceneToMmScale)
                };
                std::memcpy(posRec.payload.data() + v * 12, p, 12);
            }
            recs.push_back(std::move(posRec));

            RawHashRecord idxRec{address(oid, K::indices), RecordType::Uint32, 0, {}};
            idxRec.payload.resize(cm.indices.size() * 4);
            std::memcpy(idxRec.payload.data(), cm.indices.data(), cm.indices.size() * 4);
            recs.push_back(std::move(idxRec));
        }
    }

    if (!encodeHashRecords(recs, outBytes, compress)) return false;

    // Verbatim round-trip preservation of any unknown HASH v1 records loaded from disk!
    if (!scene.unknownHashRecords().empty()) {
        std::unordered_set<Guid128, Guid128Hash> emittedIds;
        emittedIds.reserve(recs.size());
        for (const auto& r : recs) emittedIds.insert(r.id);
        for (const auto& ur : scene.unknownHashRecords()) {
            if (emittedIds.contains(ur.id)) continue;
            writeHeader(outBytes, ur.encoding, ur.id, static_cast<u64>(ur.rawPayload.size()));
            outBytes.insert(outBytes.end(), ur.rawPayload.begin(), ur.rawPayload.end());
            emittedIds.insert(ur.id);
        }
    }
    return true;
}

} // namespace frame::hash

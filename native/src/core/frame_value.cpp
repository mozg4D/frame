#include "core/frame_value.hpp"
#include "core/text_encoding.hpp"
#include "core/pure_math.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <unordered_set>

namespace frame::hash {
namespace {

u16 fvReadU16LE(const u8* p) {
    u16 v = 0;
    std::memcpy(&v, p, 2);
    return v;
}

f64 fvReadF64LE(const u8* p) {
    f64 v = 0.0;
    std::memcpy(&v, p, 8);
    return v;
}

void fvWriteF64LE(std::vector<u8>& out, f64 v) {
    const size_t at = out.size();
    out.resize(at + 8);
    std::memcpy(out.data() + at, &v, 8);
}

// Convert UTF-16 code units (from FrameValue tag 12) to UTF-8 / WTF-8.
// Valid surrogate pairs decode to 4-byte UTF-8 (U+10000..U+10FFFF); unpaired
// lone surrogates stay WTF-8 internally and re-encode under tag 12 (UTF-16LE).
std::string fvUtf16ToUtf8(const u8* bytes, size_t codeUnitCount) {
    std::string out;
    out.reserve(codeUnitCount);
    for (size_t i = 0; i < codeUnitCount; ++i) {
        u32 cp = fvReadU16LE(bytes + i * 2);
        if (cp >= 0xd800u && cp <= 0xdbffu && i + 1 < codeUnitCount) {
            const u16 lo = fvReadU16LE(bytes + (i + 1) * 2);
            if (lo >= 0xdc00u && lo <= 0xdfffu) {
                cp = 0x10000u + ((cp - 0xd800u) << 10) + lo - 0xdc00u;
                ++i;
            }
        }
        unicode::appendCodePoint(out, cp);
    }
    return out;
}

// Validate strict RFC 3629 UTF-8; if lone surrogates (WTF-8) appear, convert to UTF-16LE for tag 12.
bool fvIsStrictUtf8(std::string_view s) {
    size_t i = 0;
    while (i < s.size()) {
        const u8 b0 = static_cast<u8>(s[i]);
        if (b0 < 0x80u) { ++i; continue; }
        if ((b0 & 0xE0u) == 0xC0u) {
            if (i + 1 >= s.size()) return false;
            const u8 b1 = static_cast<u8>(s[i + 1]);
            if ((b1 & 0xC0u) != 0x80u) return false;
            const u32 cp = ((b0 & 0x1Fu) << 6) | (b1 & 0x3Fu);
            if (cp < 0x80u) return false;
            i += 2;
        } else if ((b0 & 0xF0u) == 0xE0u) {
            if (i + 2 >= s.size()) return false;
            const u8 b1 = static_cast<u8>(s[i + 1]), b2 = static_cast<u8>(s[i + 2]);
            if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u) return false;
            const u32 cp = ((b0 & 0x0Fu) << 12) | ((b1 & 0x3Fu) << 6) | (b2 & 0x3Fu);
            if (cp < 0x800u || (cp >= 0xD800u && cp <= 0xDFFFu)) return false;
            i += 3;
        } else if ((b0 & 0xF8u) == 0xF0u) {
            if (i + 3 >= s.size()) return false;
            const u8 b1 = static_cast<u8>(s[i + 1]), b2 = static_cast<u8>(s[i + 2]), b3 = static_cast<u8>(s[i + 3]);
            if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u || (b3 & 0xC0u) != 0x80u) return false;
            const u32 cp = ((b0 & 0x07u) << 18) | ((b1 & 0x3Fu) << 12) | ((b2 & 0x3Fu) << 6) | (b3 & 0x3Fu);
            if (cp < 0x10000u || cp > 0x10FFFFu) return false;
            i += 4;
        } else {
            return false;
        }
    }
    return true;
}

} // namespace

std::string fromUtf16(std::span<const u16> units) {
    return fvUtf16ToUtf8(reinterpret_cast<const u8*>(units.data()), units.size());
}

std::vector<u16> utf16Units(std::string_view s) {
    std::vector<u16> outUnits;
    outUnits.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        const u8 b0 = static_cast<u8>(s[i]);
        if (b0 < 0x80u) {
            outUnits.push_back(b0);
            ++i;
        } else if ((b0 & 0xE0u) == 0xC0u && i + 1 < s.size() && (static_cast<u8>(s[i + 1]) & 0xC0u) == 0x80u) {
            const u32 cp = ((b0 & 0x1Fu) << 6) | (static_cast<u8>(s[i + 1]) & 0x3Fu);
            outUnits.push_back(cp >= 0x80u ? static_cast<u16>(cp) : static_cast<u16>(0xFFFDu));
            i += 2;
        } else if ((b0 & 0xF0u) == 0xE0u && i + 2 < s.size() &&
                   (static_cast<u8>(s[i + 1]) & 0xC0u) == 0x80u &&
                   (static_cast<u8>(s[i + 2]) & 0xC0u) == 0x80u) {
            const u32 cp = ((b0 & 0x0Fu) << 12) |
                           ((static_cast<u8>(s[i + 1]) & 0x3Fu) << 6) |
                           (static_cast<u8>(s[i + 2]) & 0x3Fu);
            outUnits.push_back(cp >= 0x800u ? static_cast<u16>(cp) : static_cast<u16>(0xFFFDu));
            i += 3;
        } else if ((b0 & 0xF8u) == 0xF0u && i + 3 < s.size() &&
                   (static_cast<u8>(s[i + 1]) & 0xC0u) == 0x80u &&
                   (static_cast<u8>(s[i + 2]) & 0xC0u) == 0x80u &&
                   (static_cast<u8>(s[i + 3]) & 0xC0u) == 0x80u) {
            const u32 cp = ((b0 & 0x07u) << 18) |
                           ((static_cast<u8>(s[i + 1]) & 0x3Fu) << 12) |
                           ((static_cast<u8>(s[i + 2]) & 0x3Fu) << 6) |
                           (static_cast<u8>(s[i + 3]) & 0x3Fu);
            if (cp >= 0x10000u && cp <= 0x10FFFFu) {
                const u32 v = cp - 0x10000u;
                outUnits.push_back(static_cast<u16>(0xD800u + (v >> 10)));
                outUnits.push_back(static_cast<u16>(0xDC00u + (v & 0x3FFu)));
            } else {
                outUnits.push_back(0xFFFDu);
            }
            i += 4;
        } else {
            outUnits.push_back(0xFFFDu);
            ++i;
        }
    }
    return outUnits;
}

namespace {
// Canonical typed-array element byte widths matching index.html:8045:
// [Uint8, Int8, Uint16, Int16, Uint32, Int32, Float32, Float64, Uint8Clamped]
constexpr u8 kTypedArrayElemBytes[9] = {1u, 1u, 2u, 2u, 4u, 4u, 4u, 8u, 1u};
constexpr u64 kMaxSafeInt = 9007199254740991ull;
constexpr int kMaxDepth = 128;

} // namespace

FrameValue frameJsonNumber(f64 value) {
    FrameValue out;
    if (std::abs(value) <= static_cast<f64>(kMaxSafeInt) && std::trunc(value) == value &&
        !(value == 0.0 && std::signbit(value))) {
        out.kind = FrameValue::Kind::Int;
        out.intVal = static_cast<i64>(value);
    } else {
        out.kind = FrameValue::Kind::Double;
        out.dblVal = value;
    }
    return out;
}

bool decodeFrameValue(std::span<const u8> bytes, FrameValue& out, std::string* outError) {
    size_t at = 0;
    // Arrays resize and objects reserve all their slots before decoding any
    // child. Literal strings and deferred destinations stay in those slots.
    std::vector<const std::string*> strings;
    constexpr size_t kLimit = 256u * 1024u * 1024u;
    const size_t maxDecodedBytes = std::max<size_t>(std::min(bytes.size(), kLimit / 32u) * 32u, 64u * 1024u);
    // A replace request can intern both old and new text. Each UTF-16 code
    // unit takes at most three UTF-8 bytes. Only tag 8 can use this reserve.
    const size_t copyReserve = std::min(3u * author_rules::kMaxAuthorBytes, kLimit - maxDecodedBytes);
    size_t copiedBytes = 0;
    std::vector<std::pair<std::string*, const std::string*>> deferred;
    size_t totalDecodedBytes = 0u;
    auto chargeCount = [&](u64 count, size_t elemBytes) -> bool {
        if (elemBytes == 0u) return true;
        const size_t avail = maxDecodedBytes - totalDecodedBytes;
        if (count > static_cast<u64>(avail / elemBytes)) return false;
        totalDecodedBytes += static_cast<size_t>(count) * elemBytes;
        return true;
    };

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
            const u64 contrib = static_cast<u64>(b & 0x7Fu) * factor;
            if (contrib > kMaxSafeInt || val > kMaxSafeInt - contrib) return false;
            val += contrib;
            if (!(b & 0x80u)) {
                if (i > 0 && b == 0) return false; // Noncanonical
                return true;
            }
            factor *= 128ull;
        }
        return false;
    };

    auto readText = [&](u8 tag, std::string& dst) -> const std::string* {
        u64 n = 0;
        if (!readUint(n)) return nullptr;
        if (tag == 8) {
            if (n >= strings.size()) return nullptr;
            const auto* text = strings[static_cast<size_t>(n)];
            const size_t credit = std::min(text->size(), copyReserve - copiedBytes);
            copiedBytes += credit;
            if (!chargeCount(text->size() - credit, 1u)) return nullptr;
            // Validate keys against the literal even when the owning copy
            // waits for the rest of the stream to pass validation.
            if (copiedBytes > maxDecodedBytes) deferred.emplace_back(&dst, text);
            else dst = *text;
            return text;
        }
        if (tag == 7) {
            if (n > bytes.size() - at || !chargeCount(n, 1u)) return nullptr;
            dst.assign(reinterpret_cast<const char*>(bytes.data() + at), static_cast<size_t>(n));
            if (!fvIsStrictUtf8(dst)) return nullptr;
            at += static_cast<size_t>(n);
        } else if (tag == 12) {
            if (n > (bytes.size() - at) / 2) return nullptr;
            dst = fvUtf16ToUtf8(bytes.data() + at, static_cast<size_t>(n));
            if (!chargeCount(dst.size(), 1u)) return nullptr;
            at += static_cast<size_t>(n) * 2;
        } else return nullptr;
        strings.push_back(&dst);
        return &dst;
    };
    auto visit = [&](auto& self, FrameValue& dst, int depth) -> bool {
        u8 tag = 0;
        if (!readByte(tag)) return false;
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
                if (bytes.size() - at < 8) return false;
                dst.kind = FrameValue::Kind::Double;
                dst.dblVal = fvReadF64LE(bytes.data() + at);
                at += 8;
                return true;
            }
            case 7:
            case 8:
            case 12:
                dst.kind = FrameValue::Kind::String;
                return readText(tag, dst.strVal) != nullptr;
            case 9: {
                u64 n = 0;
                if (!readUint(n) || n > bytes.size() - at || (n && depth >= kMaxDepth)) return false;
                if (!chargeCount(n, sizeof(void*))) return false;
                dst.kind = FrameValue::Kind::Array;
                dst.arrayVal.resize(static_cast<size_t>(n));
                for (u64 i = 0; i < n; ++i) {
                    if (!self(self, dst.arrayVal[static_cast<size_t>(i)], depth + 1)) return false;
                }
                return true;
            }
            case 10: {
                u64 n = 0;
                // Each entry needs at least a string tag, a length or index, and a value tag.
                if (!readUint(n) || n > (bytes.size() - at) / 3 || (n && depth >= kMaxDepth)) return false;
                if (!chargeCount(n, 2u * sizeof(void*))) return false;
                dst.kind = FrameValue::Kind::Object;
                dst.objectVal.reserve(static_cast<size_t>(n));
                std::unordered_set<std::string_view> seenKeys;
                if (n > 1) seenKeys.reserve(static_cast<size_t>(std::min<u64>(n, 64u)));
                for (u64 i = 0; i < n; ++i) {
                    u8 keyTag = 0;
                    if (!readByte(keyTag)) return false;
                    auto& [key, value] = dst.objectVal.emplace_back();
                    const auto* text = readText(keyTag, key);
                    if (!text || (n > 1 && !seenKeys.insert(*text).second)) return false;
                    if (!self(self, value, depth + 1)) return false;
                }
                return true;
            }
            case 11: {
                u8 arrKind = 0;
                u64 n = 0;
                if (!readByte(arrKind) || arrKind > 8 || !readUint(n) || n > bytes.size() - at) return false;
                if ((n % kTypedArrayElemBytes[arrKind]) != 0u) return false;
                if (!chargeCount(n, 1u)) return false;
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
                if (!chargeCount(n, 8u)) return false;
                dst.kind = FrameValue::Kind::Array;
                dst.arrayVal.resize(static_cast<size_t>(n));
                for (u64 i = 0; i < n; ++i) {
                    dst.arrayVal[static_cast<size_t>(i)].kind = FrameValue::Kind::Double;
                    dst.arrayVal[static_cast<size_t>(i)].dblVal = fvReadF64LE(bytes.data() + at);
                    at += 8;
                }
                return true;
            }
            case 14: { // Zigzag i32 vector (>=3)
                u64 n = 0;
                if (!readUint(n) || n > bytes.size() - at) return false;
                if (!chargeCount(n, 4u)) return false;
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

    FrameValue decoded;
    if (!visit(visit, decoded, 0) || at != bytes.size()) {
        out = FrameValue{};
        if (outError) *outError = "Failed to decode FrameValue binary tree";
        return false;
    }
    for (const auto& [dest, text] : deferred) *dest = *text;
    out = std::move(decoded);
    return true;
}

// Drop command-only key ordering when linking the document codec alone.
template<bool CommandKey>
static bool encodeValues(const FrameValue* value, std::span<const FrameValue* const> fields,
                         std::vector<u8>& outBytes, std::string* outError) {
    outBytes.clear();
    std::unordered_map<std::string_view, u64> strings;

    auto writeUint = [&](u64 n) {
        do {
            u8 b = static_cast<u8>(n & 0x7Fu);
            n >>= 7;
            if (n) b |= 0x80u;
            outBytes.push_back(b);
        } while (n);
    };
    auto writeText = [&](const std::string& s) {
        const auto [it, inserted] = strings.try_emplace(s, strings.size());
        if (!inserted) {
            outBytes.push_back(8);
            writeUint(it->second);
            return;
        }
        if (fvIsStrictUtf8(s)) {
            outBytes.push_back(7);
            writeUint(s.size());
            outBytes.insert(outBytes.end(), reinterpret_cast<const u8*>(s.data()),
                            reinterpret_cast<const u8*>(s.data()) + s.size());
        } else {
            // Preserve lone surrogates (WTF-8 from tag 12) using canonical UTF-16LE tag 12
            // instead of emitting invalid UTF-8 under tag 7 (which PWA fatal TextDecoder rejects).
            const auto units = utf16Units(s);
            outBytes.push_back(12);
            writeUint(units.size());
            for (u16 u : units) {
                outBytes.push_back(static_cast<u8>(u & 0xFFu));
                outBytes.push_back(static_cast<u8>((u >> 8) & 0xFFu));
            }
        }
    };

    auto visit = [&](auto& self, const FrameValue& v, int depth) -> bool {
        if (depth > kMaxDepth) return false;
        switch (v.kind) {
            case FrameValue::Kind::Null:      outBytes.push_back(0); return true;
            case FrameValue::Kind::Undefined: outBytes.push_back(1); return true;
            case FrameValue::Kind::Bool:      outBytes.push_back(v.boolVal ? 3 : 2); return true;
            case FrameValue::Kind::Int: {
                const u64 mag = (v.intVal >= 0) ? static_cast<u64>(v.intVal) : static_cast<u64>(-(v.intVal + 1));
                if (mag > kMaxSafeInt) return false;
                outBytes.push_back(v.intVal >= 0 ? 4 : 5);
                writeUint(mag);
                return true;
            }
            case FrameValue::Kind::Double:
                outBytes.push_back(6);
                fvWriteF64LE(outBytes, v.dblVal);
                return true;
            case FrameValue::Kind::String:
                writeText(v.strVal);
                return true;
            case FrameValue::Kind::TypedBytes:
                if (v.typedVal.arrayKind > 8u ||
                    (v.typedVal.bytes.size() % kTypedArrayElemBytes[v.typedVal.arrayKind]) != 0u) {
                    if (outError) *outError = "Invalid HASH typed array kind or byte alignment";
                    return false;
                }
                outBytes.push_back(11);
                outBytes.push_back(v.typedVal.arrayKind);
                writeUint(v.typedVal.bytes.size());
                outBytes.insert(outBytes.end(), v.typedVal.bytes.begin(), v.typedVal.bytes.end());
                return true;
            case FrameValue::Kind::Array: {
                // Use the Web vector tags only when packing preserves every
                // element's kind. Float64 vectors keep their exact bits, including -0.
                const auto& items = v.arrayVal;
                u8 tag = 9;
                if (items.size() >= 3) {
                    const auto isDouble = [](const auto& x) { return x.kind == FrameValue::Kind::Double; };
                    const auto isInt32 = [](const auto& x) {
                        return x.kind == FrameValue::Kind::Int && std::in_range<i32>(x.intVal);
                    };
                    if (std::all_of(items.begin(), items.end(), isDouble)) tag = 13;
                    else if (std::all_of(items.begin(), items.end(), isInt32)) tag = 14;
                }
                outBytes.push_back(tag);
                writeUint(items.size());
                for (const auto& item : items) {
                    if (tag == 13) fvWriteF64LE(outBytes, item.dblVal);
                    else if (tag == 14) {
                        const u32 bits = static_cast<u32>(item.intVal);
                        writeUint((bits << 1) ^ (0u - (bits >> 31)));
                    } else if (!self(self, item, depth + 1)) return false;
                }
                return true;
            }
            case FrameValue::Kind::Object:
                outBytes.push_back(10);
                writeUint(v.objectVal.size());
                if (CommandKey && !std::ranges::is_sorted(v.objectVal, {}, &std::pair<std::string, FrameValue>::first)) {
                    std::vector<const std::pair<std::string, FrameValue>*> ordered;
                    ordered.reserve(v.objectVal.size());
                    for (const auto& field : v.objectVal) ordered.push_back(&field);
                    std::ranges::stable_sort(ordered, {}, &std::pair<std::string, FrameValue>::first);
                    for (const auto* field : ordered) {
                        writeText(field->first);
                        if (!self(self, field->second, depth + 1)) return false;
                    }
                    return true;
                }
                for (const auto& [k, item] : v.objectVal) {
                    writeText(k);
                    if (!self(self, item, depth + 1)) return false;
                }
                return true;
        }
        return false;
    };

    if constexpr (CommandKey) {
        outBytes.push_back(9);
        writeUint(fields.size());
        for (const auto* field : fields) {
            if (!field || !visit(visit, *field, 1)) { outBytes.clear(); return false; }
        }
    } else if (!visit(visit, *value, 0)) {
        outBytes.clear();
        if (outError) *outError = "Failed to encode FrameValue binary tree";
        return false;
    }
    return true;
}

bool encodeFrameValue(const FrameValue& value, std::vector<u8>& outBytes, std::string* outError) {
    return encodeValues<false>(&value, {}, outBytes, outError);
}

bool encodeFrameValueKey(std::span<const FrameValue* const> fields, std::vector<u8>& outBytes) {
    return encodeValues<true>(nullptr, fields, outBytes, nullptr);
}

} // namespace frame::hash

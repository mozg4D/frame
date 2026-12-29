#include "core/frame_value.hpp"
#include "core/frame_value_wire.hpp"
#include "core/expansion_budget.hpp"
#include "core/text_encoding.hpp"
#include "core/pure_math.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <unordered_map>
#include <unordered_set>

namespace frame::hash {

// Documents and protocol requests own their descendants. Avoid recursing
// through vector's element constructors or destructors on a deep record.
FrameValue::FrameValue(const FrameValue& other) {
    struct Copy { const FrameValue* from; FrameValue* to; size_t next; };
    std::vector<Copy> stack;
    auto copy = [&](const FrameValue& src, FrameValue& dst) {
        dst.kind = src.kind;
        dst.boolVal = src.boolVal;
        dst.intVal = src.intVal;
        dst.dblVal = src.dblVal;
        dst.strVal = src.strVal;
        dst.typedVal = src.typedVal;
        if (!src.arrayVal.empty() || !src.objectVal.empty()) {
            dst.arrayVal.resize(src.arrayVal.size());
            dst.objectVal.resize(src.objectVal.size());
            stack.push_back({&src, &dst, 0});
        }
    };
    copy(other, *this);
    while (!stack.empty()) {
        auto& [from, to, next] = stack.back();
        const size_t i = next++;
        if (i < from->arrayVal.size()) copy(from->arrayVal[i], to->arrayVal[i]);
        else if (const size_t j = i - from->arrayVal.size(); j < from->objectVal.size()) {
            to->objectVal[j].first = from->objectVal[j].first;
            copy(from->objectVal[j].second, to->objectVal[j].second);
        } else stack.pop_back();
    }
}

void FrameValue::drain() noexcept {
    std::vector<FrameValue*> parents;
    auto* current = this;
    for (;;) {
        auto& a = current->arrayVal;
        auto& o = current->objectVal;
        if (a.empty() && o.empty()) {
            if (parents.empty()) break;
            current = parents.back();
            parents.pop_back();
            continue;
        }
        auto& child = !a.empty() ? a.back() : o.back().second;
        if (!child.arrayVal.empty() || !child.objectVal.empty()) {
            parents.push_back(current);
            current = &child;
        } else if (!a.empty()) a.pop_back();
        else o.pop_back();
    }
}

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
constexpr u64 kMaxSafeInt = 9007199254740991ull;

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
    ExpansionBudget budget{ExpansionBudget::available()};
    return decodeFrameValue(bytes, out, budget, outError);
}

namespace {
struct ValueReader {
    using Kind = FrameValue::Kind;
    using Keys = std::unordered_set<std::string_view>;
    struct Container {
        FrameValue* value;
        size_t next, count, stride;
        std::unique_ptr<Keys> keys;
    };

    std::span<const u8> bytes;
    ExpansionBudget budget;
    size_t at = 0, pending = 0;
    FrameValue* dst = nullptr;
    std::string* field = nullptr;
    const std::string* source = nullptr;
    std::vector<Container> stack;
    std::vector<const std::string*> strings;
    std::vector<std::pair<std::string*, const std::string*>> deferred;

    ValueReader(std::span<const u8> data, ExpansionBudget limit) : bytes(data), budget(limit) {}

    // Siblings and ancestor fields still require their minimum wire bytes.
    bool fits(u64 count, size_t width) const { return count <= (bytes.size() - at - pending) / width; }
    bool charge(size_t count, size_t width = 1) {
        return count <= SIZE_MAX / width && budget.take(count * width);
    }
    int byte() { return at + pending < bytes.size() ? bytes[at++] : -1; }
    static i64 overflow() { return -1; }
    static i64 invalidWord() { return 2147483648; }
    static i64 noncanonical() { return -1; }
    static bool invalidProperty() { return false; }
    static bool invalidArray() { return false; }
    static bool unknown() { return false; }
    static bool truncated() { return false; }

    bool literal(int tag) {
        dst->kind = tag == 0 ? Kind::Null : tag == 1 ? Kind::Undefined : Kind::Bool;
        dst->boolVal = tag == 3;
        return true;
    }
    bool integer(i64 value) {
        dst->kind = Kind::Int;
        dst->intVal = value;
        return true;
    }
    bool real() {
        if (!fits(1, 8)) return false;
        dst->kind = Kind::Double;
        dst->dblVal = fvReadF64LE(bytes.data() + at);
        at += 8;
        return true;
    }
    std::string& stringSlot() {
        if (field) return *field;
        dst->kind = Kind::String;
        return dst->strVal;
    }
    bool reference(u64 index) {
        if (index >= strings.size()) return false;
        source = strings[static_cast<size_t>(index)];
        auto& s = stringSlot();
        // Delay reference expansion until the entire record has been validated.
        if (source->size() <= s.capacity()) s = *source;
        else {
            if (!charge(source->size())) return false;
            deferred.emplace_back(&s, source);
        }
        return true;
    }
    bool text(u64 length, bool wide) {
        auto& s = stringSlot();
        const size_t n = static_cast<size_t>(length);
        if (wide) {
            const auto spare = s.capacity();
            if (n > spare && n > budget.remaining) return false;
            s = fvUtf16ToUtf8(bytes.data() + at, n);
            if (s.capacity() > spare && !charge(s.capacity())) return false;
            at += n * 2;
        } else {
            if (n > s.capacity() && !charge(n)) return false;
            s.assign(reinterpret_cast<const char*>(bytes.data() + at), n);
            if (!fvIsStrictUtf8(s)) return false;
            at += n;
        }
        strings.push_back(source = &s);
        return true;
    }
    bool typed(int kind, u64 length) {
        const size_t n = static_cast<size_t>(length);
        if (!charge(n)) return false;
        dst->kind = Kind::TypedBytes;
        dst->typedVal.arrayKind = static_cast<u8>(kind);
        dst->typedVal.bytes.assign(bytes.data() + at, bytes.data() + at + n);
        at += n;
        return true;
    }
    bool vector(u64 count, bool integers) {
        const size_t n = static_cast<size_t>(count);
        if (!charge(n, sizeof(FrameValue))) return false;
        dst->kind = Kind::Array;
        dst->arrayVal.resize(n);
        for (auto& item : dst->arrayVal) {
            if (integers) {
                const auto word = wire::readWord(*this);
                if (word == invalidWord()) return false;
                item.kind = Kind::Int;
                item.intVal = word;
            } else {
                item.kind = Kind::Double;
                item.dblVal = fvReadF64LE(bytes.data() + at);
                at += 8;
            }
        }
        return true;
    }
    bool container(u64 count, bool array, size_t stride) {
        const size_t n = static_cast<size_t>(count);
        if (!charge(n, array ? sizeof(FrameValue) : sizeof(std::pair<std::string, FrameValue>))) return false;
        pending += n * stride;
        dst->kind = array ? Kind::Array : Kind::Object;
        if (!n) return true;
        // Reserve all slots before decoding any child. Literal strings and
        // deferred destinations keep their address when siblings are filled.
        stack.push_back({dst, 0, n, stride, !array && n > 1 ? std::make_unique<Keys>() : nullptr});
        if (array) dst->arrayVal.resize(n);
        else dst->objectVal.reserve(n);
        return true;
    }
    bool read(FrameValue& root) {
        dst = &root;
        if (!wire::readToken(*this, false)) return false;
        while (!stack.empty()) {
            auto& [parent, next, count, stride, keys] = stack.back();
            if (next == count) { stack.pop_back(); continue; }
            pending -= stride;
            const size_t i = next++;
            if (parent->isArray()) dst = &parent->arrayVal[i];
            else {
                auto& [key, value] = parent->objectVal.emplace_back();
                field = &key;
                if (!wire::readToken(*this, true) || (keys && !keys->insert(*source).second)) return false;
                field = nullptr;
                dst = &value;
            }
            if (!wire::readToken(*this, false)) return false;
        }
        if (at != bytes.size()) return false;
        for (const auto& [dest, text] : deferred) *dest = *text;
        return true;
    }
};
} // namespace

bool decodeFrameValue(std::span<const u8> bytes, FrameValue& out, ExpansionBudget& budget, std::string* outError) {
    ValueReader reader(bytes, budget);
    FrameValue decoded;
    if (!reader.read(decoded)) {
        out = FrameValue{};
        if (outError) *outError = "Failed to decode FrameValue binary tree";
        return false;
    }
    budget = reader.budget;
    out = std::move(decoded);
    return true;
}

// Drop command-only key ordering when linking the document codec alone.
template<bool CommandKey>
static bool encodeValues(const FrameValue* value, std::span<const FrameValue* const> fields,
                         std::vector<u8>& outBytes, std::string* outError) {
    outBytes.clear();
    std::unordered_map<std::string_view, u64> strings;

    struct Writer {
        std::vector<u8>& bytes;
        void byte(u64 v) { bytes.push_back(static_cast<u8>(v)); }
    } writer{outBytes};
    auto writeText = [&](const std::string& s) {
        const auto [it, inserted] = strings.try_emplace(s, strings.size());
        if (!inserted) {
            wire::writeString(writer, static_cast<i64>(it->second), false, 0);
            return;
        }
        if (fvIsStrictUtf8(s)) {
            wire::writeString(writer, -1, false, s.size());
            outBytes.insert(outBytes.end(), reinterpret_cast<const u8*>(s.data()),
                            reinterpret_cast<const u8*>(s.data()) + s.size());
        } else {
            // Preserve lone surrogates (WTF-8 from tag 12) using canonical UTF-16LE tag 12
            // instead of emitting invalid UTF-8 under tag 7 (which PWA fatal TextDecoder rejects).
            const auto units = utf16Units(s);
            wire::writeString(writer, -1, true, units.size());
            for (u16 u : units) {
                outBytes.push_back(static_cast<u8>(u & 0xFFu));
                outBytes.push_back(static_cast<u8>((u >> 8) & 0xFFu));
            }
        }
    };

    using Field = std::pair<std::string, FrameValue>;
    struct Container {
        const FrameValue* value;
        size_t next;
        std::vector<const Field*> order;
    };
    std::vector<Container> stack;
    auto writeValue = [&](const FrameValue& v) -> bool {
        switch (v.kind) {
            case FrameValue::Kind::Null:      outBytes.push_back(0); return true;
            case FrameValue::Kind::Undefined: outBytes.push_back(1); return true;
            case FrameValue::Kind::Bool:      outBytes.push_back(v.boolVal ? 3 : 2); return true;
            case FrameValue::Kind::Int: {
                const u64 mag = (v.intVal >= 0) ? static_cast<u64>(v.intVal) : static_cast<u64>(-(v.intVal + 1));
                if (mag > kMaxSafeInt) return false;
                wire::writeInteger(writer, v.intVal);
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
                if (!wire::writeTyped(writer, v.typedVal.arrayKind, v.typedVal.bytes.size())) {
                    if (outError) *outError = "Invalid HASH typed array kind or byte alignment";
                    return false;
                }
                outBytes.insert(outBytes.end(), v.typedVal.bytes.begin(), v.typedVal.bytes.end());
                return true;
            case FrameValue::Kind::Array: {
                // Use the Web vector tags only when packing preserves every
                // element's kind. Float64 vectors keep their exact bits, including -0.
                const auto& items = v.arrayVal;
                const int tag = wire::vectorTag([&](size_t i) {
                    const auto& item = items[i];
                    if (item.kind == FrameValue::Kind::Double) return 2;
                    return item.kind == FrameValue::Kind::Int && std::in_range<i32>(item.intVal) ? 1 : 0;
                }, items.size());
                wire::writeCollection(writer, items.size(), tag);
                if (tag == 9) {
                    if (!items.empty()) stack.push_back({&v, 0, {}});
                    return true;
                }
                for (const auto& item : items) {
                    if (tag == 13) fvWriteF64LE(outBytes, item.dblVal);
                    else wire::writeWord(writer, item.intVal);
                }
                return true;
            }
            case FrameValue::Kind::Object:
                wire::writeCollection(writer, v.objectVal.size(), 10);
                if (v.objectVal.empty()) return true;
                stack.push_back({&v, 0, {}});
                if (CommandKey && !std::ranges::is_sorted(v.objectVal, {}, &Field::first)) {
                    auto& order = stack.back().order;
                    order.reserve(v.objectVal.size());
                    for (const auto& field : v.objectVal) order.push_back(&field);
                    std::ranges::stable_sort(order, {}, &Field::first);
                }
                return true;
        }
        return false;
    };
    auto visit = [&](const FrameValue& root) {
        if (!writeValue(root)) return false;
        while (!stack.empty()) {
            auto& [parent, next, order] = stack.back();
            const bool array = parent->isArray();
            if (next == (array ? parent->arrayVal.size() : parent->objectVal.size())) {
                stack.pop_back();
                continue;
            }
            const size_t i = next++;
            if (array) {
                if (!writeValue(parent->arrayVal[i])) return false;
            } else {
                const auto& field = order.empty() ? parent->objectVal[i] : *order[i];
                writeText(field.first);
                if (!writeValue(field.second)) return false;
            }
        }
        return true;
    };

    if constexpr (CommandKey) {
        wire::writeCollection(writer, fields.size(), 9);
        for (const auto* field : fields) {
            if (!field || !visit(*field)) { outBytes.clear(); return false; }
        }
    } else if (!visit(*value)) {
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

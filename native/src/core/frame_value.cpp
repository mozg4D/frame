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
#include <list>
#include <deque>
#include <optional>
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

void normalizeNumericKindsToDouble(FrameValue& root) {
    std::vector<FrameValue*> stack;
    stack.push_back(&root);
    while (!stack.empty()) {
        FrameValue* v = stack.back();
        stack.pop_back();
        if (v->kind == FrameValue::Kind::Int &&
            v->intVal >= -9007199254740992ll && v->intVal <= 9007199254740992ll) {
            v->dblVal = static_cast<f64>(v->intVal);
            v->kind = FrameValue::Kind::Double;
        } else if (v->kind == FrameValue::Kind::Array) {
            for (auto& el : v->arrayVal) stack.push_back(&el);
        } else if (v->kind == FrameValue::Kind::Object) {
            for (auto& [_, el] : v->objectVal) stack.push_back(&el);
        }
    }
}

bool decodeFrameValue(std::span<const u8> bytes, FrameValue& out, std::string* outError) {
    ExpansionBudget budget;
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

struct RowEncoder {
    const FrameValueRows& source;
    FrameValue slot;
    std::list<std::string> interned;
    bool visited = false;
};

// Drop command-only key ordering when linking the document codec alone.
template<bool CommandKey, bool Projected = false>
static bool encodeValues(const FrameValue* value, std::span<const FrameValue* const> fields,
                         std::vector<u8>& outBytes, std::string* outError, RowEncoder* source = nullptr) {
    RowEncoder* const rows = Projected ? source : nullptr;
    outBytes.clear();
    std::unordered_map<std::string_view, u64> strings;

    struct Writer {
        std::vector<u8>& bytes;
        ExpansionBudget heap;
        bool ok = true;
        bool room(u64 n) {
            if constexpr (!Projected) return true;
            if (n <= bytes.capacity() - bytes.size()) return true;
            if (heap.grow(bytes, u64(bytes.size()) + n)) return true;
            ok = false;
            return false;
        }
        void byte(u64 v) {
            if constexpr (Projected) {
                if (bytes.size() == bytes.capacity() && !room(1)) return;
            }
            bytes.push_back(static_cast<u8>(v));
        }
    } writer{outBytes, {rows ? ExpansionBudget::remainingBytes() : UINT64_MAX}};
    auto writeText = [&](const std::string& s) {
        const auto [it, inserted] = strings.try_emplace(s, strings.size());
        if (!inserted) {
            wire::writeString(writer, static_cast<i64>(it->second), false, 0);
            return;
        }
        if constexpr (Projected) {
            // Unlike a document, a projected row can overwrite any prior string.
            // Own exactly one copy per distinct string, keeping the same wire IDs.
            if (!writer.heap.take(sizeof(std::string) + 2 * sizeof(void*) + s.size())) {
                writer.ok = false;
                return;
            }
            auto node = strings.extract(it);
            node.key() = rows->interned.emplace_back(s);
            strings.insert(std::move(node));
        }
        if (fvIsStrictUtf8(s)) {
            wire::writeString(writer, -1, false, s.size());
            if (!writer.room(s.size())) return;
            outBytes.insert(outBytes.end(), reinterpret_cast<const u8*>(s.data()),
                            reinterpret_cast<const u8*>(s.data()) + s.size());
        } else {
            // Preserve lone surrogates (WTF-8 from tag 12) using canonical UTF-16LE tag 12
            // instead of emitting invalid UTF-8 under tag 7 (which PWA fatal TextDecoder rejects).
            const auto units = utf16Units(s);
            wire::writeString(writer, -1, true, units.size());
            if (!writer.room(u64(units.size()) * 2)) return;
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
        if constexpr (Projected) if (!writer.ok) return false;
        switch (v.kind) {
            case FrameValue::Kind::Null:      writer.byte(0); return true;
            case FrameValue::Kind::Undefined: writer.byte(1); return true;
            case FrameValue::Kind::Bool:      writer.byte(v.boolVal ? 3 : 2); return true;
            case FrameValue::Kind::Int: {
                const u64 mag = (v.intVal >= 0) ? static_cast<u64>(v.intVal) : static_cast<u64>(-(v.intVal + 1));
                if (mag > kMaxSafeInt) return false;
                wire::writeInteger(writer, v.intVal);
                return true;
            }
            case FrameValue::Kind::Double:
                if (!writer.room(9)) return false;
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
                if (!writer.room(v.typedVal.bytes.size())) return false;
                outBytes.insert(outBytes.end(), v.typedVal.bytes.begin(), v.typedVal.bytes.end());
                return true;
            case FrameValue::Kind::Array: {
                // Use the Web vector tags only when packing preserves every
                // element's kind. Float64 vectors keep their exact bits, including -0.
                if (rows && &v == rows->source.target) {
                    rows->visited = true;
                    wire::writeCollection(writer, rows->source.count, 9);
                    if (rows->source.count) stack.push_back({&v, 0, {}});
                    return true;
                }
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
                if (tag == 13 && !writer.room(u64(items.size()) * 8)) return false;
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
                if constexpr (CommandKey) {
                    if (!std::ranges::is_sorted(v.objectVal, {}, &Field::first)) {
                        auto& order = stack.back().order;
                        order.reserve(v.objectVal.size());
                        for (const auto& field : v.objectVal) order.push_back(&field);
                        std::ranges::stable_sort(order, {}, &Field::first);
                    }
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
            const bool projected = rows && parent == rows->source.target;
            if (next == (projected ? rows->source.count : array ? parent->arrayVal.size() : parent->objectVal.size())) {
                stack.pop_back();
                continue;
            }
            const size_t i = next++;
            if (projected) {
                rows->source.read(i, rows->slot);
                if (!rows->slot.isObject() || !writeValue(rows->slot)) return false;
            } else if (array) {
                if (!writeValue(parent->arrayVal[i])) return false;
            } else {
                const auto& field = order.empty() ? parent->objectVal[i] : *order[i];
                writeText(field.first);
                if (!writeValue(field.second)) return false;
            }
        }
        return true;
    };

    if (value != nullptr) {
        if (!visit(*value) || (Projected && (!writer.ok || !rows->visited))) {
            outBytes.clear();
            if (outError) *outError = "Failed to encode FrameValue binary tree";
            return false;
        }
    } else if constexpr (CommandKey) {
        wire::writeCollection(writer, fields.size(), 9);
        for (const auto* field : fields) {
            if (!field || !visit(*field)) { outBytes.clear(); return false; }
        }
    } else {
        outBytes.clear();
        if (outError) *outError = "Failed to encode FrameValue binary tree";
        return false;
    }
    return true;
}

bool encodeFrameValue(const FrameValue& value, std::vector<u8>& outBytes, std::string* outError) {
    return encodeValues<false>(&value, {}, outBytes, outError);
}

bool encodeFrameValueRows(const FrameValue& root, const FrameValueRows& rows,
                          std::vector<u8>& outBytes, std::string* outError) {
    if (!rows.target || !rows.target->isArray() || !rows.target->arrayVal.empty() || rows.key ||
        (rows.count && !rows.read)) return false;
    RowEncoder encoder{rows, {}, {}};
    return encodeValues<false, true>(&root, {}, outBytes, outError, &encoder);
}

bool encodeFrameValueWithFlags(const FrameValue& value, ValueEncodeFlags flags,
                               std::vector<u8>& outBytes, std::string* outError) {
    if ((static_cast<u32>(flags) & static_cast<u32>(ValueEncodeFlags::CommandKey)) != 0u) {
        return encodeValues<true>(&value, {}, outBytes, outError);
    }
    return encodeValues<false>(&value, {}, outBytes, outError);
}

bool encodeFrameValueKey(std::span<const FrameValue* const> fields, std::vector<u8>& outBytes) {
    return encodeValues<true>(nullptr, fields, outBytes, nullptr);
}

namespace {

u32 fvReadU32LE(const u8* p) {
    u32 v = 0;
    std::memcpy(&v, p, 4);
    return v;
}

void fvWriteU32LE(std::vector<u8>& out, u32 v) {
    const size_t at = out.size();
    out.resize(at + 4);
    std::memcpy(out.data() + at, &v, 4);
}

void fvAppendEncodedString(std::vector<u8>& out, std::string_view s) {
    if (fvIsStrictUtf8(s)) {
        out.push_back(0u);
        fvWriteU32LE(out, static_cast<u32>(s.size()));
        if (!s.empty()) {
            out.insert(out.end(), reinterpret_cast<const u8*>(s.data()),
                       reinterpret_cast<const u8*>(s.data()) + s.size());
        }
    } else {
        const auto units = utf16Units(s);
        out.push_back(1u);
        fvWriteU32LE(out, static_cast<u32>(units.size()));
        const size_t at = out.size();
        out.resize(at + units.size() * 2u);
        for (size_t i = 0; i < units.size(); ++i) {
            out[at + i * 2u]      = static_cast<u8>(units[i] & 0xFFu);
            out[at + i * 2u + 1u] = static_cast<u8>((units[i] >> 8) & 0xFFu);
        }
    }
}

void fvBeginTape(std::vector<u8>& out, u32 count) {
    out.insert(out.end(), {'F', 'V', 'T', '1'});
    fvWriteU32LE(out, count);
}

void fvTapeNumber(std::vector<u8>& body, f64 value) {
    body.push_back(4u);
    fvWriteF64LE(body, value);
}

void fvTapeRef(std::vector<u8>& body, u32 index) {
    body.push_back(5u);
    fvWriteU32LE(body, index);
}

void fvTapeContainer(std::vector<u8>& body, u8 tag, size_t size) {
    body.push_back(tag);
    fvWriteU32LE(body, static_cast<u32>(size));
}

} // namespace

bool buildFrameValueFromStream(std::span<const u8> stream, ValueEncodeFlags flags,
                               FrameValue& out, std::string* outError) {
    const bool command = (static_cast<u32>(flags) & static_cast<u32>(ValueEncodeFlags::CommandKey)) != 0u;
    size_t at = 0;
    auto fail = [&](const char* msg) {
        out = FrameValue{};
        if (outError) *outError = msg;
        return false;
    };
    auto readU8 = [&](u8& v) -> bool {
        if (at >= stream.size()) return false;
        v = stream[at++];
        return true;
    };
    auto readU32 = [&](u32& v) -> bool {
        if (stream.size() - at < 4u) return false;
        v = fvReadU32LE(stream.data() + at);
        at += 4u;
        return true;
    };
    auto readF64 = [&](f64& v) -> bool {
        if (stream.size() - at < 8u) return false;
        v = fvReadF64LE(stream.data() + at);
        at += 8u;
        return true;
    };
    auto readStringBody = [&](u8 op, std::string& dst) -> bool {
        u32 n = 0;
        if (!readU32(n)) return false;
        if (op == 5u) {
            if (n > stream.size() - at) return false;
            dst.assign(reinterpret_cast<const char*>(stream.data() + at), n);
            at += n;
            return fvIsStrictUtf8(dst);
        }
        if (op == 6u) {
            if (n > (stream.size() - at) / 2u) return false;
            dst = fvUtf16ToUtf8(stream.data() + at, n);
            at += static_cast<size_t>(n) * 2u;
            return true;
        }
        return false;
    };

    struct Frame {
        FrameValue* value;
        size_t next;
        size_t count;
        bool isArray;
    };
    std::vector<Frame> stack;
    FrameValue root;

    auto readValue = [&](FrameValue* dst, size_t curIndex, bool parentIsArray) -> bool {
        u8 op = 0;
        if (!readU8(op)) return fail("Truncated FrameValue stream");
        switch (op) {
        case 0u:
            dst->kind = FrameValue::Kind::Null;
            return true;
        case 1u:
            if (command && !(stack.size() == 1u && parentIsArray && curIndex == 3u)) {
                return fail("Undefined command input");
            }
            dst->kind = FrameValue::Kind::Undefined;
            return true;
        case 2u:
            dst->kind = FrameValue::Kind::Bool;
            dst->boolVal = false;
            return true;
        case 3u:
            dst->kind = FrameValue::Kind::Bool;
            dst->boolVal = true;
            return true;
        case 4u: {
            f64 d = 0.0;
            if (!readF64(d)) return fail("Truncated FrameValue number");
            if (command) {
                if (!std::isfinite(d)) return fail("Nonfinite command input");
                dst->kind = FrameValue::Kind::Double;
                dst->dblVal = d;
            } else {
                *dst = frameJsonNumber(d);
            }
            return true;
        }
        case 5u:
        case 6u:
            dst->kind = FrameValue::Kind::String;
            if (!readStringBody(op, dst->strVal)) return fail("Invalid FrameValue string");
            return true;
        case 7u: {
            if (command) return fail("Unsupported command view");
            u8 kind = 0;
            u32 byteLen = 0;
            if (!readU8(kind) || !readU32(byteLen)) return fail("Truncated FrameValue typed array");
            const int width = wire::elementWidth(kind);
            if (!width || (byteLen % static_cast<u32>(width)) != 0u) return fail("Unsupported HASH typed value");
            if (byteLen > stream.size() - at) return fail("Truncated FrameValue typed bytes");
            dst->kind = FrameValue::Kind::TypedBytes;
            dst->typedVal.arrayKind = kind;
            dst->typedVal.bytes.assign(stream.data() + at, stream.data() + at + byteLen);
            at += byteLen;
            return true;
        }
        case 8u: {
            u32 count = 0;
            if (!readU32(count) || count > stream.size() - at) return fail("Truncated FrameValue array");
            dst->kind = FrameValue::Kind::Array;
            if (count) {
                dst->arrayVal.resize(count);
                stack.push_back({dst, 0u, count, true});
            }
            return true;
        }
        case 9u: {
            u32 count = 0;
            if (!readU32(count) || count > (stream.size() - at) / 2u) return fail("Truncated FrameValue object");
            dst->kind = FrameValue::Kind::Object;
            if (count) {
                dst->objectVal.reserve(count);
                stack.push_back({dst, 0u, count, false});
            }
            return true;
        }
        case 10u: {
            u32 count = 0;
            if (!readU32(count) || count > (stream.size() - at) / 8u) return fail("Truncated FrameValue numeric array");
            dst->kind = FrameValue::Kind::Array;
            dst->arrayVal.resize(count);
            bool allI32 = !command && count >= 3u;
            for (u32 i = 0; i < count; ++i) {
                const f64 d = fvReadF64LE(stream.data() + at + static_cast<size_t>(i) * 8u);
                if (command && !std::isfinite(d)) return fail("Invalid numeric command array");
                if (allI32) {
                    const bool isNegZero = (d == 0.0 && std::signbit(d));
                    if (!std::isfinite(d) || std::trunc(d) != d || isNegZero ||
                        d < -2147483648.0 || d > 2147483647.0) {
                        allI32 = false;
                    }
                }
            }
            for (u32 i = 0; i < count; ++i) {
                const f64 d = fvReadF64LE(stream.data() + at);
                at += 8u;
                if (command || (!allI32 && count >= 3u)) {
                    dst->arrayVal[i].kind = FrameValue::Kind::Double;
                    dst->arrayVal[i].dblVal = d;
                } else {
                    dst->arrayVal[i] = frameJsonNumber(d);
                }
            }
            return true;
        }
        default:
            return fail("Unknown FrameValue stream opcode");
        }
    };

    if (!readValue(&root, 0u, false)) return false;
    while (!stack.empty()) {
        auto& top = stack.back();
        if (top.next == top.count) {
            if (top.isArray && top.count >= 3u) {
                bool allNum = true, allI32 = !command;
                for (const auto& el : top.value->arrayVal) {
                    if (el.kind == FrameValue::Kind::Int) {
                        if (!std::in_range<i32>(el.intVal)) allI32 = false;
                    } else if (el.kind == FrameValue::Kind::Double) {
                        allI32 = false;
                    } else {
                        allNum = false;
                        break;
                    }
                }
                if (allNum && !allI32) {
                    for (auto& el : top.value->arrayVal) {
                        if (el.kind == FrameValue::Kind::Int) {
                            el.dblVal = static_cast<f64>(el.intVal);
                            el.kind = FrameValue::Kind::Double;
                        }
                    }
                }
            }
            stack.pop_back();
            continue;
        }
        const size_t idx = top.next++;
        if (top.isArray) {
            if (!readValue(&top.value->arrayVal[idx], idx, true)) return false;
        } else {
            auto& [key, val] = top.value->objectVal.emplace_back();
            u8 keyOp = 0;
            if (!readU8(keyOp) || (keyOp != 5u && keyOp != 6u) || !readStringBody(keyOp, key)) {
                return fail("Invalid FrameValue object key");
            }
            if (!readValue(&val, idx, false)) return false;
        }
    }
    if (at != stream.size()) return fail("Trailing FrameValue stream bytes");
    out = std::move(root);
    return true;
}

bool flattenFrameValueToTape(const FrameValue& root, std::vector<u8>& outTape,
                             std::span<const FrameValueRows> rows) {
    outTape.clear();
    std::vector<const std::string*> stringOrder;
    std::unordered_map<std::string_view, u32> stringIndex;
    std::vector<u8> body;

    // A bound row expires on its next read. Keep just its interned strings
    // alive until the dictionary is written. Ordinary values borrow their text.
    std::optional<std::deque<std::string>> stable;
    FrameValue row;
    bool projecting = false;
    auto intern = [&](const std::string& s) -> u32 {
        if (projecting) {
            if (const auto it = stringIndex.find(s); it != stringIndex.end()) return it->second;
            if (!stable) stable.emplace();
            const auto& key = stable->emplace_back(s);
            const auto index = static_cast<u32>(stringOrder.size());
            stringOrder.push_back(&key);
            stringIndex.emplace(key, index);
            return index;
        }
        const auto [it, inserted] = stringIndex.try_emplace(s, static_cast<u32>(stringOrder.size()));
        if (inserted) stringOrder.push_back(&s);
        return it->second;
    };

    struct Frame {
        const FrameValue* value;
        size_t next;
        bool isArray;
        const FrameValueRows* rows = nullptr;
    };
    std::vector<Frame> stack;

    for (const auto& view : rows)
        if (!view.target || view.count > UINT32_MAX || !view.read ||
            view.target->kind != (view.key ? FrameValue::Kind::Object : FrameValue::Kind::Array)) return false;
    auto emit = [&](const FrameValue& v) {
        if (!rows.empty() && !projecting) {
            for (const auto& view : rows) if (view.target == &v) {
                fvTapeContainer(body, view.key ? 8u : 7u, view.count);
                if (view.count) stack.push_back({&v, 0, !view.key, &view});
                return;
            }
        }
        switch (v.kind) {
        case FrameValue::Kind::Null:
            body.push_back(0u);
            break;
        case FrameValue::Kind::Undefined:
            body.push_back(1u);
            break;
        case FrameValue::Kind::Bool:
            body.push_back(v.boolVal ? 3u : 2u);
            break;
        case FrameValue::Kind::Int:
            fvTapeNumber(body, static_cast<f64>(v.intVal));
            break;
        case FrameValue::Kind::Double:
            fvTapeNumber(body, v.dblVal);
            break;
        case FrameValue::Kind::String:
            fvTapeRef(body, intern(v.strVal));
            break;
        case FrameValue::Kind::TypedBytes:
            body.push_back(6u);
            body.push_back(v.typedVal.arrayKind);
            fvWriteU32LE(body, static_cast<u32>(v.typedVal.bytes.size()));
            if (!v.typedVal.bytes.empty()) {
                body.insert(body.end(), v.typedVal.bytes.begin(), v.typedVal.bytes.end());
            }
            break;
        case FrameValue::Kind::Array: {
            const auto& items = v.arrayVal;
            if (items.size() >= 3u) {
                bool allNum = true;
                for (const auto& el : items) {
                    if (el.kind != FrameValue::Kind::Int && el.kind != FrameValue::Kind::Double) {
                        allNum = false;
                        break;
                    }
                }
                if (allNum) {
                    fvTapeContainer(body, 9u, items.size());
                    const size_t at = body.size();
                    body.resize(at + items.size() * 8u);
                    for (size_t i = 0; i < items.size(); ++i) {
                        const f64 d = (items[i].kind == FrameValue::Kind::Int)
                            ? static_cast<f64>(items[i].intVal)
                            : items[i].dblVal;
                        std::memcpy(body.data() + at + i * 8u, &d, 8u);
                    }
                    break;
                }
            }
            fvTapeContainer(body, 7u, items.size());
            if (!items.empty()) stack.push_back({&v, 0u, true});
            break;
        }
        case FrameValue::Kind::Object:
            fvTapeContainer(body, 8u, v.objectVal.size());
            if (!v.objectVal.empty()) stack.push_back({&v, 0u, false});
            break;
        }
    };

    emit(root);
    while (!stack.empty()) {
        auto& top = stack.back();
        if (const auto* view = top.rows) {
            if (top.next == view->count) {
                projecting = false;
                stack.pop_back();
            } else {
                projecting = true;
                const size_t i = top.next++;
                if (view->key) fvWriteU32LE(body, intern(view->key(i)));
                view->read(i, row);
                emit(row);
            }
            continue;
        }
        const size_t total = top.isArray ? top.value->arrayVal.size() : top.value->objectVal.size();
        if (top.next == total) { stack.pop_back(); continue; }
        const size_t i = top.next++;
        if (top.isArray) {
            emit(top.value->arrayVal[i]);
        } else {
            const auto& [k, val] = top.value->objectVal[i];
            fvWriteU32LE(body, intern(k));
            emit(val);
        }
    }

    outTape.reserve(8u + stringOrder.size() * 12u + body.size());
    fvBeginTape(outTape, static_cast<u32>(stringOrder.size()));
    for (const std::string* s : stringOrder) fvAppendEncodedString(outTape, *s);
    outTape.insert(outTape.end(), body.begin(), body.end());
    return true;
}

FrameRecordTape::FrameRecordTape(size_t estimate) {
    strings_.reserve(estimate);
    body_.reserve(5 + estimate * 13);
    beginObject();
}

u32 FrameRecordTape::intern(std::string_view text) {
    // A command's fixed field list needs no heap node per string. Arbitrary
    // document trees retain the hash index in flattenFrameValueToTape.
    const auto it = std::find(strings_.begin(), strings_.end(), text);
    const auto id = static_cast<u32>(it - strings_.begin());
    if (it == strings_.end()) strings_.push_back(text);
    return id;
}

void FrameRecordTape::key(std::string_view name) {
    fvWriteU32LE(body_, intern(name));
    ++fields_;
}

size_t FrameRecordTape::beginObject() {
    fields_ = 0;
    fvTapeContainer(body_, 8u, 0);
    return body_.size() - sizeof(fields_);
}

void FrameRecordTape::endObject(size_t at) {
    std::memcpy(body_.data() + at, &fields_, sizeof(fields_));
}

void FrameRecordTape::field(std::string_view name, std::nullptr_t) {
    key(name);
    body_.push_back(0u);
}
void FrameRecordTape::field(std::string_view name, bool flag) {
    key(name);
    body_.push_back(flag ? 3u : 2u);
}
void FrameRecordTape::field(std::string_view name, f64 value) {
    key(name);
    if (std::isfinite(value)) fvTapeNumber(body_, value);
    else body_.push_back(0u);
}
void FrameRecordTape::field(std::string_view name, std::string_view text) {
    key(name);
    fvTapeRef(body_, intern(text));
}

void FrameRecordTape::numbers(std::string_view name, std::span<const f64> items) {
    key(name);
    if (items.size() >= 3 && std::ranges::all_of(items, [](f64 x) { return std::isfinite(x); })) {
        fvTapeContainer(body_, 9u, items.size());
        const auto bytes = reinterpret_cast<const u8*>(items.data());
        body_.insert(body_.end(), bytes, bytes + items.size_bytes());
    } else {
        fvTapeContainer(body_, 7u, items.size());
        for (auto n : items) {
            if (std::isfinite(n)) fvTapeNumber(body_, n);
            else body_.push_back(0u);
        }
    }
}

std::vector<u8> FrameRecordTape::finish() {
    endObject(1);
    std::vector<u8> tape;
    size_t size = 8 + strings_.size() * 5 + body_.size();
    for (auto s : strings_) size += s.size();
    tape.reserve(size);
    fvBeginTape(tape, static_cast<u32>(strings_.size()));
    for (auto s : strings_) fvAppendEncodedString(tape, s);
    tape.insert(tape.end(), body_.begin(), body_.end());
    return tape;
}

bool extractFrameValueStrings(std::span<const u8> wireBytes, std::vector<std::string>& outStrings,
                              std::string* outError) {
    outStrings.clear();
    ExpansionBudget budget;
    ValueReader reader(wireBytes, budget);
    FrameValue decoded;
    if (!reader.read(decoded)) {
        if (outError) *outError = "Failed to decode FrameValue binary tree";
        return false;
    }
    std::unordered_set<std::string_view> seen;
    seen.reserve(reader.strings.size());
    outStrings.reserve(reader.strings.size());
    for (const std::string* s : reader.strings) {
        if (s && seen.insert(*s).second) outStrings.push_back(*s);
    }
    return true;
}

void encodeFrameValueStringList(std::span<const std::string> strings, std::vector<u8>& outBytes) {
    outBytes.clear();
    outBytes.push_back('F'); outBytes.push_back('V'); outBytes.push_back('S'); outBytes.push_back('1');
    fvWriteU32LE(outBytes, static_cast<u32>(strings.size()));
    for (const auto& s : strings) fvAppendEncodedString(outBytes, s);
}

} // namespace frame::hash

#pragma once

#include "core/types.hpp"

#include <cmath>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace frame { struct ExpansionBudget; }

namespace frame::hash {

// Preserve the same UTF-16 code units for editor ranges and FrameValue tag 12.
std::vector<u16> utf16Units(std::string_view text);
std::string fromUtf16(std::span<const u16> units);

// Structured binary FrameValue tree (RecordType::Value = 8, tags 0..14)
struct FrameValue {
    enum class Kind : u8 {
        Null = 0,
        Undefined = 1,
        Bool = 2,
        Int = 3,
        Double = 4,
        String = 5,
        Array = 6,
        Object = 7,
        TypedBytes = 8,
    };

    struct TypedPayload {
        u8              arrayKind = 0; // 0=u8,1=i8,2=u16,3=i16,4=u32,5=i32,6=f32,7=f64,8=u8c
        std::vector<u8> bytes;
    };

    Kind kind = Kind::Null;
    bool boolVal = false;
    i64  intVal  = 0;
    f64  dblVal  = 0.0;
    std::string strVal;
    std::vector<FrameValue> arrayVal;
    std::vector<std::pair<std::string, FrameValue>> objectVal;
    TypedPayload typedVal;

    FrameValue() = default;
    FrameValue(FrameValue&&) noexcept = default;
    FrameValue& operator=(FrameValue&&) noexcept = default;
    FrameValue(const FrameValue&);
    FrameValue& operator=(const FrameValue& other) {
        if (this != &other) *this = FrameValue(other);
        return *this;
    }
    ~FrameValue() { if (!arrayVal.empty() || !objectVal.empty()) drain(); }

    static FrameValue makeNull() { return {}; }
    static FrameValue makeBool(bool v) { FrameValue j; j.kind = Kind::Bool; j.boolVal = v; return j; }
    static FrameValue makeNumber(double v) { FrameValue j; j.kind = Kind::Double; j.dblVal = v; return j; }
    static FrameValue makeInt(i64 v) { FrameValue j; j.kind = Kind::Int; j.intVal = v; return j; }
    static FrameValue makeString(std::string v) { FrameValue j; j.kind = Kind::String; j.strVal = std::move(v); return j; }
    static FrameValue makeArray() { FrameValue j; j.kind = Kind::Array; return j; }
    static FrameValue makeObject() { FrameValue j; j.kind = Kind::Object; return j; }

    bool isBool() const { return kind == Kind::Bool; }
    bool isNumber() const { return kind == Kind::Double || kind == Kind::Int; }
    bool isString() const { return kind == Kind::String; }
    bool isArray() const { return kind == Kind::Array; }
    bool isObject() const { return kind == Kind::Object; }

    const FrameValue* findKey(std::string_view key) const {
        if (kind != Kind::Object) return nullptr;
        for (const auto& [k, v] : objectVal) {
            if (k == key) return &v;
        }
        return nullptr;
    }

    FrameValue* findKeyMut(std::string_view key) {
        if (kind != Kind::Object) return nullptr;
        for (auto& [k, v] : objectVal) {
            if (k == key) return &v;
        }
        return nullptr;
    }

    void set(std::string key, FrameValue val) {
        if (!isObject()) *this = makeObject();
        if (auto* old = findKeyMut(key)) *old = std::move(val);
        else objectVal.emplace_back(std::move(key), std::move(val));
    }

    std::string getString(std::string_view key, std::string_view def = {}) const {
        const auto* v = findKey(key);
        return v && v->isString() ? v->strVal : std::string(def);
    }

    bool getBool(std::string_view key, bool def = false) const {
        const auto* v = findKey(key);
        return v && v->isBool() ? v->boolVal : def;
    }

    double getNumber(std::string_view key, double def = 0.0) const {
        const auto* v = findKey(key);
        return v ? v->asNumber(def) : def;
    }

    f64 asNumber(f64 fallback = 0.0) const {
        if (kind == Kind::Int) return static_cast<f64>(intVal);
        if (kind == Kind::Double) return std::isfinite(dblVal) ? dblVal : fallback;
        return fallback;
    }
private:
    void drain() noexcept;
};

enum class ValueEncodeFlags : u32 {
    None       = 0u,
    CommandKey = 1u, // Float64 numbers, reject non-finite/typed/undefined(except root[3]), UTF-8 scalar sorted keys
};

// Match the Web scalar representation at a JSON boundary. Binary callers
// choosing Int or Double explicitly keep that choice in encodeFrameValue.
FrameValue frameJsonNumber(f64 value);
void normalizeNumericKindsToDouble(FrameValue& value);
bool decodeFrameValue(std::span<const u8> bytes, FrameValue& out, std::string* outError = nullptr);
bool decodeFrameValue(std::span<const u8> bytes, FrameValue& out, ExpansionBudget& budget, std::string* outError = nullptr);
bool encodeFrameValue(const FrameValue& value, std::vector<u8>& outBytes, std::string* outError = nullptr);
// The row producer may reuse a single record and all of its mutable fields.
// Each projected array element is a record, so its collection uses wire tag 9.
struct FrameValueRows {
    const FrameValue* target;
    size_t count;
    std::function<void(size_t, FrameValue&)> read;
    std::function<std::string(size_t)> key = {};
};
bool encodeFrameValueRows(const FrameValue& root, const FrameValueRows& rows,
                          std::vector<u8>& outBytes, std::string* outError = nullptr);
bool encodeFrameValueWithFlags(const FrameValue& value, ValueEncodeFlags flags,
                               std::vector<u8>& outBytes, std::string* outError = nullptr);
// Existing array and value tags, sorted object members for order-insensitive
// request identity only. Neither caller-owned records nor HASH order change.
bool encodeFrameValueKey(std::span<const FrameValue* const> fields, std::vector<u8>& outBytes);
// Thin host marshaling bridge: build canonical FrameValue from an uninterned flat
// pre-order token stream, flatten decoded FrameValue to a pre-validated "FVT1" tape,
// or extract unique wire strings as "FVS1" without constructing a host tree.
bool buildFrameValueFromStream(std::span<const u8> stream, ValueEncodeFlags flags,
                               FrameValue& out, std::string* outError = nullptr);
bool flattenFrameValueToTape(const FrameValue& value, std::vector<u8>& outTape,
                             std::span<const FrameValueRows> rows = {});

// Fixed-schema command records can write the same FVT1 stream without a temporary tree.
// Names and text are borrowed until finish(). The field estimate only reserves storage.
class FrameRecordTape {
    std::vector<std::string_view> strings_;
    std::vector<u8> body_;
    u32 fields_ = 0;
    u32 intern(std::string_view text);
    void key(std::string_view name);
    size_t beginObject();
    void endObject(size_t at);
public:
    explicit FrameRecordTape(size_t estimate);
    void field(std::string_view name, std::nullptr_t);
    void field(std::string_view name, bool flag);
    void field(std::string_view name, f64 value);
    void field(std::string_view name, u64 value) { field(name, static_cast<f64>(value)); }
    void field(std::string_view name, std::string_view text);
    void field(std::string_view name, const char* text) { field(name, std::string_view(text)); }
    void field(std::string_view, std::string&&) = delete;
    void numbers(std::string_view name, std::span<const f64> items);
    template<class Fill>
    void record(std::string_view name, size_t, Fill fill) {
        key(name);
        const auto parent = fields_;
        const auto at = beginObject();
        fill(*this);
        endObject(at);
        fields_ = parent;
    }
    std::vector<u8> finish();
};

bool extractFrameValueStrings(std::span<const u8> wireBytes, std::vector<std::string>& outStrings,
                              std::string* outError = nullptr);
void encodeFrameValueStringList(std::span<const std::string> strings, std::vector<u8>& outBytes);

} // namespace frame::hash

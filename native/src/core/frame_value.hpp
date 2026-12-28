#pragma once

#include "core/types.hpp"

#include <cmath>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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

    f64 asNumber(f64 fallback = 0.0) const {
        if (kind == Kind::Int) return static_cast<f64>(intVal);
        if (kind == Kind::Double) return std::isfinite(dblVal) ? dblVal : fallback;
        return fallback;
    }
};

// Match the Web scalar representation at a JSON boundary. Binary callers
// choosing Int or Double explicitly keep that choice in encodeFrameValue.
FrameValue frameJsonNumber(f64 value);
bool decodeFrameValue(std::span<const u8> bytes, FrameValue& out, std::string* outError = nullptr);
bool encodeFrameValue(const FrameValue& value, std::vector<u8>& outBytes, std::string* outError = nullptr);
// Existing array and value tags, sorted object members for order-insensitive
// request identity only. Neither caller-owned records nor HASH order change.
bool encodeFrameValueKey(std::span<const FrameValue* const> fields, std::vector<u8>& outBytes);

} // namespace frame::hash

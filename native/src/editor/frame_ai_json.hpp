#pragma once

#include "core/text_encoding.hpp"
#include "core/protocol_json.hpp"
#include "editor/command_validation.hpp"

#include <cctype>
#include <cmath>
#include <charconv>
#include <cstdlib>
#include <string>
#include <optional>
#include <unordered_set>
#include <utility>
#include <vector>

// External Frame AI pipe only. Keep parser ownership at the host boundary.
namespace frame::editor::ai_protocol {
using argument::Kind;

using hash::FrameValue;

using protocol::JsonParser;

// Match browser schema lengths and target hint limits in UTF-16
// code units, including supplementary characters.
inline bool withinStringLimit(std::string_view text, size_t limit) {
    if (text.size() <= limit) return true;
    size_t units = 0;
    for (unsigned char c : text) {
        if ((c & 0xc0) != 0x80) units += c >= 0xf0 ? 2 : 1;
        if (units > limit) return false;
    }
    return true;
}

inline bool extractRefSpec(const FrameValue& v, std::string_view& outSpec, bool legacy) {
    if (legacy && v.kind == FrameValue::Kind::String && v.strVal.starts_with("$ref:")) {
        outSpec = std::string_view(v.strVal).substr(5);
        return true;
    }
    if (v.kind == FrameValue::Kind::Object && v.objectVal.size() == 1u &&
        v.objectVal[0].first == "$ref" && v.objectVal[0].second.kind == FrameValue::Kind::String) {
        outSpec = v.objectVal[0].second.strVal;
        if (legacy && outSpec.starts_with("$ref:")) outSpec.remove_prefix(5);
        return true;
    }
    return false;
}

struct JsonInput {
    const FrameValue& value;
    bool deferRefs, legacy;
    Kind kind() const {
        using K = FrameValue::Kind;
        switch (value.kind) {
        case K::Null:   return Kind::Null;
        case K::Bool:   return Kind::Bool;
        case K::Int:
        case K::Double: return Kind::Number;
        case K::String: return Kind::String;
        case K::Array:  return Kind::Array;
        case K::Object: return Kind::Object;
        default:        return Kind::Unsupported;
        }
    }
    bool placeholder() const {
        std::string_view ref;
        return deferRefs && extractRefSpec(value, ref, legacy);
    }
    double number() const { return value.asNumber(); }
    std::string_view text() const { return value.strVal; }
    size_t count() const { return value.arrayVal.size(); }
    bool atMost(size_t n) const { return withinStringLimit(value.strVal, n); }
    bool has(std::string_view key) const { return value.findKey(key); }
    template<class F> bool members(F f) const {
        for (const auto& [name, v] : value.objectVal)
            if (!f(name, JsonInput{v, deferRefs, legacy})) return false;
        return true;
    }
    template<class F> bool items(F f) const {
        for (size_t i = 0; i < value.arrayVal.size(); ++i)
            if (!f(i, JsonInput{value.arrayVal[i], deferRefs, legacy})) return false;
        return true;
    }
};

} // namespace frame::editor::ai_protocol

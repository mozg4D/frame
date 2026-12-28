#pragma once

#include "core/frame_value.hpp"

#include <concepts>
#include <string_view>
#include <type_traits>

namespace frame::editor::reply {

// Dynamic reply fields use the existing FrameValue tree. Requests and
// command references share the same Number semantics, including -0.
using Value = hash::FrameValue;
using Kind = Value::Kind;

inline Value object(size_t count = 0) {
    Value v;
    v.kind = Kind::Object;
    v.objectVal.reserve(count);
    return v;
}

inline Value array(size_t count = 0) {
    Value v;
    v.kind = Kind::Array;
    v.arrayVal.reserve(count);
    return v;
}

inline void assign(Value& v, Value&& source) { v = std::move(source); }
inline void assign(Value& v, const Value& source) { v = source; }
inline void assign(Value&, std::nullptr_t) {}
inline void assign(Value& v, bool flag) { v.kind = Kind::Bool; v.boolVal = flag; }
inline void assign(Value& v, std::string_view text) { v.kind = Kind::String; v.strVal = text; }
inline void assign(Value& v, const std::string& text) { v.kind = Kind::String; v.strVal = text; }
inline void assign(Value& v, std::string&& text) { v.kind = Kind::String; v.strVal = std::move(text); }
inline void assign(Value& v, const char* text) { if (text) assign(v, std::string_view(text)); }
template<typename T> requires std::is_arithmetic_v<T>
inline void assign(Value& v, T number) {
    if constexpr (std::floating_point<T>) if (!std::isfinite(number)) return;
    v.kind = Kind::Double;
    v.dblVal = static_cast<f64>(number);
}

template<typename T>
Value& field(Value& object, std::string_view key, T&& contents) {
    auto& [name, value] = object.objectVal.emplace_back();
    name = key;
    assign(value, std::forward<T>(contents));
    return value;
}

template<typename T>
Value& item(Value& array, T&& contents) {
    auto& value = array.arrayVal.emplace_back();
    assign(value, std::forward<T>(contents));
    return value;
}

} // namespace frame::editor::reply

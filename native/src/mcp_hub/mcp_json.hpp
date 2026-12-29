#pragma once

#include "core/protocol_json.hpp"

namespace frame::mcp {

using Json = hash::FrameValue;
using unicode::jsonEscape;

inline std::string dumpJson(const Json& value, int indent = -1) {
    std::string out;
    out.reserve(256);
    return protocol::appendJson(value, out, false, indent)
        ? std::move(out) : "null";
}

inline bool parseJson(std::string_view src, Json& out, u32* isolated = nullptr) {
    u32 units = 0;
    if (src.starts_with("\xef\xbb\xbf")) src.remove_prefix(3);
    return protocol::JsonParser(src).parse(out, isolated ? isolated : &units, true);
}

} // namespace frame::mcp

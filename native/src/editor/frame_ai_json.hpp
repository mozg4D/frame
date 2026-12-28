#pragma once

#include "core/text_encoding.hpp"
#include "core/frame_value.hpp"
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

// Decode straight into the request storage. The adapter keeps protocol-only
// trivia out of the values passed to editor commands and FrameHash.
class JsonParser {
public:
    explicit JsonParser(std::string_view src) : src_(src) {}

    bool parse(FrameValue& out, uint32_t* isolated = nullptr) {
        skipWs();
        if (!parseValue(out, 0)) return false;
        skipWs();
        if (isolated) *isolated = isolated_;
        return pos_ == src_.size() && (isolated || !isolated_);
    }

private:
    std::string_view src_;
    size_t           pos_ = 0;
    uint32_t         isolated_ = 0;

    void skipWs() {
        // JSON admits exactly these four whitespace bytes, not locale-dependent C whitespace.
        while (pos_ < src_.size() &&
               (src_[pos_] == ' ' || src_[pos_] == '\t' || src_[pos_] == '\r' || src_[pos_] == '\n')) ++pos_;
    }

    bool parseValue(FrameValue& out, int depth) {
        if (depth > 32) return false;
        skipWs();
        if (pos_ >= src_.size()) return false;
        const char c = src_[pos_];
        if (c == '{') return parseObject(out, depth + 1);
        if (c == '[') return parseArray(out, depth + 1);
        if (c == '"') {
            out.kind = FrameValue::Kind::String;
            uint32_t isolated = 0;
            if (!parseString(out.strVal, &isolated)) return false;
            isolated_ += isolated;
            return true;
        }
        if (c == 't' && src_.substr(pos_, 4) == "true")  { pos_ += 4; out.kind = FrameValue::Kind::Bool; out.boolVal = true;  return true; }
        if (c == 'f' && src_.substr(pos_, 5) == "false") { pos_ += 5; out.kind = FrameValue::Kind::Bool; out.boolVal = false; return true; }
        if (c == 'n' && src_.substr(pos_, 4) == "null")  { pos_ += 4; out.kind = FrameValue::Kind::Null; return true; }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) return parseNumber(out);
        return false;
    }

    bool parseString(std::string& out, uint32_t* isolated = nullptr) {
        if (pos_ >= src_.size() || src_[pos_] != '"') return false;
        ++pos_;
        out.clear();
        while (pos_ < src_.size()) {
            char c = src_[pos_++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos_ >= src_.size()) return false;
                char e = src_[pos_++];
                switch (e) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u':
                    if (!unicode::readJsonUnit(src_, pos_, out, isolated)) return false;
                    break;
                default: return false;
                }
            } else {
                const uint8_t lead = static_cast<uint8_t>(c);
                if (lead < 0x20u) return false;
                if (lead < 0x80u) out.push_back(c);
                else {
                    // Reject malformed UTF-8 rather than admitting corrupt authoring strings.
                    const size_t start = pos_ - 1;
                    unsigned extra = 0;
                    uint32_t cp = 0, minimum = 0;
                    if (lead >= 0xc2u && lead <= 0xdfu) { extra = 1; cp = lead & 0x1fu; minimum = 0x80u; }
                    else if (lead >= 0xe0u && lead <= 0xefu) { extra = 2; cp = lead & 0x0fu; minimum = 0x800u; }
                    else if (lead >= 0xf0u && lead <= 0xf4u) { extra = 3; cp = lead & 0x07u; minimum = 0x10000u; }
                    else return false;
                    if (src_.size() - pos_ < extra) return false;
                    for (unsigned i = 0; i < extra; ++i) {
                        const uint8_t next = static_cast<uint8_t>(src_[pos_++]);
                        if ((next & 0xc0u) != 0x80u) return false;
                        cp = (cp << 6) | (next & 0x3fu);
                    }
                    if (cp < minimum || cp > 0x10ffffu || (cp >= 0xd800u && cp <= 0xdfffu)) return false;
                    out.append(src_.substr(start, extra + 1));
                }
            }
        }
        return false;
    }

    bool parseNumber(FrameValue& out) {
        const size_t start = pos_;
        if (pos_ < src_.size() && src_[pos_] == '-') ++pos_;
        auto digit = [](char c) { return c >= '0' && c <= '9'; };
        if (pos_ >= src_.size()) return false;
        if (src_[pos_] == '0') {
            ++pos_;
            if (pos_ < src_.size() && digit(src_[pos_])) return false;
        } else {
            if (src_[pos_] < '1' || src_[pos_] > '9') return false;
            while (pos_ < src_.size() && digit(src_[pos_])) ++pos_;
        }
        if (pos_ < src_.size() && src_[pos_] == '.') {
            ++pos_;
            if (pos_ >= src_.size() || !digit(src_[pos_])) return false;
            while (pos_ < src_.size() && digit(src_[pos_])) ++pos_;
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) ++pos_;
            if (pos_ >= src_.size() || !digit(src_[pos_])) return false;
            while (pos_ < src_.size() && digit(src_[pos_])) ++pos_;
        }
        const auto token = src_.substr(start, pos_ - start);
        const auto end = token.data() + token.size();
        const auto parsed = std::from_chars(token.data(), end, out.dblVal);
        out.kind = FrameValue::Kind::Double;
        if (parsed.ec == std::errc{}) return parsed.ptr == end && std::isfinite(out.dblVal);
        // Underflow is a valid JSON number. Preserve the previous signed zero.
        if (parsed.ec != std::errc::result_out_of_range) return false;
        const std::string sub(token);
        char* endPtr = nullptr;
        const double v = std::strtod(sub.c_str(), &endPtr);
        if (!endPtr || endPtr != sub.c_str() + sub.size() || !std::isfinite(v)) return false;
        out.dblVal = v;
        return true;
    }

    bool parseArray(FrameValue& out, int depth) {
        ++pos_; // '['
        out.kind = FrameValue::Kind::Array;
        out.arrayVal.clear();
        skipWs();
        if (pos_ < src_.size() && src_[pos_] == ']') { ++pos_; return true; }
        while (pos_ < src_.size()) {
            if (!parseValue(out.arrayVal.emplace_back(), depth)) return false;
            skipWs();
            if (pos_ < src_.size() && src_[pos_] == ',') { ++pos_; continue; }
            if (pos_ < src_.size() && src_[pos_] == ']') { ++pos_; return true; }
            return false;
        }
        return false;
    }

    bool parseObject(FrameValue& out, int depth) {
        ++pos_; // '{'
        out.kind = FrameValue::Kind::Object;
        out.objectVal.clear();
        std::optional<std::unordered_set<std::string>> keys;
        skipWs();
        if (pos_ < src_.size() && src_[pos_] == '}') { ++pos_; return true; }
        while (pos_ < src_.size()) {
            skipWs();
            std::string key;
            if (!parseString(key)) return false;
            // Avoid allocating a hash table for small command objects.
            constexpr size_t scanLimit = 8;
            if (out.objectVal.size() < scanLimit) {
                if (out.findKey(key)) return false;
            } else {
                if (!keys) {
                    keys.emplace();
                    for (const auto& field : out.objectVal) keys->insert(field.first);
                }
                if (!keys->insert(key).second) return false;
            }
            skipWs();
            if (pos_ >= src_.size() || src_[pos_] != ':') return false;
            ++pos_;
            auto& field = out.objectVal.emplace_back(std::move(key), FrameValue{});
            if (!parseValue(field.second, depth)) return false;
            skipWs();
            if (pos_ < src_.size() && src_[pos_] == ',') { ++pos_; continue; }
            if (pos_ < src_.size() && src_[pos_] == '}') { ++pos_; return true; }
            return false;
        }
        return false;
    }
};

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

#pragma once

#include "core/frame_value.hpp"
#include "core/decimal.hpp"
#include "core/text_encoding.hpp"

#include <cctype>
#include <charconv>
#include <cmath>
#include <memory>
#include <type_traits>
#include <unordered_map>

namespace frame::protocol {

using hash::FrameValue;

// Decode straight into the request storage. The adapter keeps protocol-only
// trivia out of the values passed to editor commands and FrameHash.
class JsonParser {
public:
    explicit JsonParser(std::string_view src, bool replaceIsolated = false)
        : src_(src), replaceIsolated_(replaceIsolated) {}

    bool parse(FrameValue& out, uint32_t* isolated = nullptr, bool replaceDuplicate = false) {
        struct Level {
            FrameValue* value;
            std::unique_ptr<std::unordered_map<std::string, size_t>> keys;
        };
        std::vector<Level> stack;
        auto take = [&](char c) {
            skipWs();
            if (pos_ == src_.size() || src_[pos_] != c) return false;
            ++pos_;
            return true;
        };
        out = {};
        auto* value = &out;
        for (;;) {
            skipWs();
            if (pos_ == src_.size()) return false;
            const char open = src_[pos_];
            bool first = false;
            if (open == '{' || open == '[') {
                ++pos_;
                value->kind = open == '{' ? FrameValue::Kind::Object : FrameValue::Kind::Array;
                first = !take(open == '{' ? '}' : ']');
                if (first) stack.push_back({value, {}});
            } else if (!parseScalar(*value)) return false;

            if (!first) {
                while (!stack.empty() && take(stack.back().value->isArray() ? ']' : '}')) stack.pop_back();
                if (stack.empty()) break;
                if (!take(',')) return false;
            }
            auto& [parent, keys] = stack.back();
            if (parent->isArray()) {
                value = &parent->arrayVal.emplace_back();
                continue;
            }
            std::string key;
            skipWs();
            if (!parseString(key) || !take(':')) return false;
            // Linear lookup is cheaper on small request objects.
            auto& members = parent->objectVal;
            FrameValue* old = nullptr;
            if (members.size() < 8) old = parent->findKeyMut(key);
            else {
                if (!keys) {
                    keys = std::make_unique<std::unordered_map<std::string, size_t>>();
                    for (size_t i = 0; i < members.size(); ++i) keys->emplace(members[i].first, i);
                }
                auto [it, inserted] = keys->emplace(key, members.size());
                if (!inserted) old = &members[it->second].second;
            }
            if (old) {
                if (!replaceDuplicate) return false;
                *old = {};
                value = old;
            } else value = &members.emplace_back(std::move(key), FrameValue{}).second;
        }
        skipWs();
        if (isolated) *isolated = isolated_;
        return pos_ == src_.size() && (isolated || !isolated_);
    }

private:
    std::string_view src_;
    size_t           pos_ = 0;
    uint32_t         isolated_ = 0;
    bool             replaceIsolated_;

    void skipWs() {
        // JSON admits exactly these four whitespace bytes, not locale-dependent C whitespace.
        while (pos_ < src_.size() &&
               (src_[pos_] == ' ' || src_[pos_] == '\t' || src_[pos_] == '\r' || src_[pos_] == '\n')) ++pos_;
    }

    bool parseScalar(FrameValue& out) {
        const char c = src_[pos_];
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
                    if (!unicode::readJsonUnit(src_, pos_, out, isolated, replaceIsolated_)) return false;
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
        const auto end = src_.data() + pos_;
        out.kind = FrameValue::Kind::Double;
        return readFiniteDecimal(src_.data() + start, end, out.dblVal) == end;
    }

};

// Protocol replies can project a borrowed array one row at a time. The
// ordinary document codec has no dependency on editor or renderer types.
template<class Projection = std::nullptr_t>
bool appendJson(const FrameValue& root, std::string& out, bool preserveNegativeZero = false,
                int indent = -1, const Projection* data = nullptr) {
    using K = FrameValue::Kind;
    struct Level { const FrameValue* value; size_t next; };
    std::vector<Level> stack;
    auto newline = [&] {
        if (indent >= 0) { out.push_back('\n'); out.append(stack.size() * indent, ' '); }
    };
    auto scalar = [&](const FrameValue& v) {
        switch (v.kind) {
        case K::Null: out += "null"; return true;
        case K::Bool: out += v.boolVal ? "true" : "false"; return true;
        case K::Int: {
            constexpr i64 safe = 9007199254740991LL;
            if (v.intVal < -safe || v.intVal > safe) return false;
            char buf[32];
            const auto result = std::to_chars(buf, buf + sizeof buf, v.intVal);
            out.append(buf, result.ptr);
            return true;
        }
        case K::Double: {
            const double n = v.dblVal;
            if (!std::isfinite(n)) return false;
            if (n == 0 && (!preserveNegativeZero || !std::signbit(n))) { out += '0'; return true; }
            if (n == 1) { out += '1'; return true; }
            char buf[64];
            const auto result = std::to_chars(buf, buf + sizeof buf, n, std::chars_format::general, 17);
            if (result.ec != std::errc{}) return false;
            out.append(buf, result.ptr);
            return true;
        }
        case K::String: unicode::appendJsonEscaped(out, v.strVal); return true;
        default: return false;
        }
    };
    const FrameValue* v = &root;
    for (;;) {
        if constexpr (!std::is_same_v<Projection, std::nullptr_t>) {
            if (data) v = data->resolve(v);
        }
        if (v->isArray() || v->isObject()) {
            out.push_back(v->isArray() ? '[' : '{');
            stack.push_back({v, 0});
            if constexpr (!std::is_same_v<Projection, std::nullptr_t>) {
                if (const auto* rows = data ? data->rows(v) : nullptr) {
                    FrameValue item;
                    for (size_t i = 0; i < rows->count; ++i) {
                        if (i) out.push_back(',');
                        if (rows->key) {
                            unicode::appendJsonEscaped(out, rows->key(i));
                            out.push_back(':');
                        }
                        rows->read(i, item);
                        if (!appendJson(item, out, preserveNegativeZero)) return false;
                    }
                    out.push_back(v->isArray() ? ']' : '}');
                    stack.pop_back();
                }
            }
        } else if (!scalar(*v)) return false;
        for (;;) {
            if (stack.empty()) return true;
            auto& [parent, next] = stack.back();
            const bool array = parent->isArray();
            const size_t count = array ? parent->arrayVal.size() : parent->objectVal.size();
            if (next == count) {
                stack.pop_back();
                if (count) newline();
                out.push_back(array ? ']' : '}');
                continue;
            }
            if (next) out.push_back(',');
            newline();
            if (array) v = &parent->arrayVal[next++];
            else {
                const auto& [key, child] = parent->objectVal[next++];
                unicode::appendJsonEscaped(out, key);
                out += indent >= 0 ? ": " : ":";
                v = &child;
            }
            break;
        }
    }
}

} // namespace frame::protocol

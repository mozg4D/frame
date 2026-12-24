#pragma once

#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace frame::mcp {

struct Json {
    enum class Kind : std::uint8_t { Null, Bool, Number, String, Array, Object };

    Kind kind = Kind::Null;
    bool bVal = false;
    double nVal = 0.0;
    std::string sVal;
    std::vector<Json> arr;
    std::vector<std::pair<std::string, Json>> obj;

    static Json makeNull() { return Json{}; }
    static Json makeBool(bool v) { Json j; j.kind = Kind::Bool; j.bVal = v; return j; }
    static Json makeNumber(double v) { Json j; j.kind = Kind::Number; j.nVal = v; return j; }
    static Json makeInt(std::int64_t v) { Json j; j.kind = Kind::Number; j.nVal = static_cast<double>(v); return j; }
    static Json makeString(std::string v) { Json j; j.kind = Kind::String; j.sVal = std::move(v); return j; }
    static Json makeArray() { Json j; j.kind = Kind::Array; return j; }
    static Json makeObject() { Json j; j.kind = Kind::Object; return j; }

    bool isNull() const { return kind == Kind::Null; }
    bool isBool() const { return kind == Kind::Bool; }
    bool isNumber() const { return kind == Kind::Number; }
    bool isString() const { return kind == Kind::String; }
    bool isArray() const { return kind == Kind::Array; }
    bool isObject() const { return kind == Kind::Object; }

    const Json* get(std::string_view key) const {
        if (kind != Kind::Object) return nullptr;
        for (const auto& [k, v] : obj) {
            if (k == key) return &v;
        }
        return nullptr;
    }

    Json* getMut(std::string_view key) {
        if (kind != Kind::Object) return nullptr;
        for (auto& [k, v] : obj) {
            if (k == key) return &v;
        }
        return nullptr;
    }

    void set(std::string key, Json val) {
        if (kind != Kind::Object) {
            kind = Kind::Object;
            obj.clear();
        }
        for (auto& [k, v] : obj) {
            if (k == key) {
                v = std::move(val);
                return;
            }
        }
        obj.emplace_back(std::move(key), std::move(val));
    }

    std::string getString(std::string_view key, std::string_view def = {}) const {
        const Json* v = get(key);
        return (v && v->isString()) ? v->sVal : std::string(def);
    }

    bool getBool(std::string_view key, bool def = false) const {
        const Json* v = get(key);
        return (v && v->isBool()) ? v->bVal : def;
    }

    double getNumber(std::string_view key, double def = 0.0) const {
        const Json* v = get(key);
        return (v && v->isNumber()) ? v->nVal : def;
    }
};

inline std::string jsonEscape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20u) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

inline void dumpJsonTo(const Json& j, std::string& out, int indent = -1, int depth = 0) {
    auto nl = [&](int d) {
        if (indent < 0) return;
        out.push_back('\n');
        out.append(static_cast<std::size_t>(d * indent), ' ');
    };
    switch (j.kind) {
        case Json::Kind::Null:
            out += "null";
            break;
        case Json::Kind::Bool:
            out += j.bVal ? "true" : "false";
            break;
        case Json::Kind::Number: {
            if (!std::isfinite(j.nVal)) {
                out += "null";
            } else {
                const double r = std::round(j.nVal);
                // Routing must preserve small authored offsets on both sides of an integer.
                if (j.nVal == r && r >= -9007199254740991.0 && r <= 9007199254740991.0) {
                    char buf[32];
                    auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), static_cast<std::int64_t>(r));
                    if (ec == std::errc{}) out.append(buf, ptr);
                    else out += "0";
                } else {
                    char buf[64];
                    std::snprintf(buf, sizeof(buf), "%.17g", j.nVal);
                    out += buf;
                }
            }
            break;
        }
        case Json::Kind::String:
            out += jsonEscape(j.sVal);
            break;
        case Json::Kind::Array:
            out.push_back('[');
            for (std::size_t i = 0; i < j.arr.size(); ++i) {
                if (i > 0) out.push_back(',');
                if (indent >= 0) nl(depth + 1);
                dumpJsonTo(j.arr[i], out, indent, depth + 1);
            }
            if (indent >= 0 && !j.arr.empty()) nl(depth);
            out.push_back(']');
            break;
        case Json::Kind::Object:
            out.push_back('{');
            for (std::size_t i = 0; i < j.obj.size(); ++i) {
                if (i > 0) out.push_back(',');
                if (indent >= 0) nl(depth + 1);
                out += jsonEscape(j.obj[i].first);
                out.push_back(':');
                if (indent >= 0) out.push_back(' ');
                dumpJsonTo(j.obj[i].second, out, indent, depth + 1);
            }
            if (indent >= 0 && !j.obj.empty()) nl(depth);
            out.push_back('}');
            break;
    }
}

inline std::string dumpJson(const Json& j, int indent = -1) {
    std::string out;
    out.reserve(256);
    dumpJsonTo(j, out, indent, 0);
    return out;
}

class JsonParser {
public:
    explicit JsonParser(std::string_view s) : src_(s) {}

    bool parse(Json& out) {
        // Strip optional UTF-8 BOM
        if (src_.size() >= 3 &&
            static_cast<unsigned char>(src_[0]) == 0xEFu &&
            static_cast<unsigned char>(src_[1]) == 0xBBu &&
            static_cast<unsigned char>(src_[2]) == 0xBFu) {
            pos_ = 3;
        }
        skipWs();
        if (!parseValue(out, 0)) return false;
        skipWs();
        return pos_ == src_.size();
    }

private:
    std::string_view src_;
    std::size_t pos_ = 0;

    void skipWs() {
        while (pos_ < src_.size()) {
            const char c = src_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') ++pos_;
            else break;
        }
    }

    static void appendUtf8(std::string& dst, std::uint32_t cp) {
        if (cp <= 0x7Fu) {
            dst.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FFu) {
            dst.push_back(static_cast<char>(0xC0u | (cp >> 6)));
            dst.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp <= 0xFFFFu) {
            dst.push_back(static_cast<char>(0xE0u | (cp >> 12)));
            dst.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            dst.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp <= 0x10FFFFu) {
            dst.push_back(static_cast<char>(0xF0u | (cp >> 18)));
            dst.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
            dst.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            dst.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    }

    bool parseHex4(std::uint32_t& out) {
        if (pos_ + 4 > src_.size()) return false;
        out = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = src_[pos_++];
            out <<= 4;
            if (c >= '0' && c <= '9') out |= static_cast<std::uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') out |= static_cast<std::uint32_t>(10 + c - 'a');
            else if (c >= 'A' && c <= 'F') out |= static_cast<std::uint32_t>(10 + c - 'A');
            else return false;
        }
        return true;
    }

    bool parseString(std::string& out) {
        if (pos_ >= src_.size() || src_[pos_] != '"') return false;
        ++pos_;
        out.clear();
        while (pos_ < src_.size()) {
            const char c = src_[pos_++];
            if (c == '"') return true;
            if (static_cast<unsigned char>(c) < 0x20u) return false;
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (pos_ >= src_.size()) return false;
            const char e = src_[pos_++];
            switch (e) {
                case '"':  out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/':  out.push_back('/'); break;
                case 'b':  out.push_back('\b'); break;
                case 'f':  out.push_back('\f'); break;
                case 'n':  out.push_back('\n'); break;
                case 'r':  out.push_back('\r'); break;
                case 't':  out.push_back('\t'); break;
                case 'u': {
                    std::uint32_t cp = 0;
                    if (!parseHex4(cp)) return false;
                    if (cp >= 0xD800u && cp <= 0xDBFFu && pos_ + 2 <= src_.size() &&
                        src_[pos_] == '\\' && src_[pos_ + 1] == 'u') {
                        pos_ += 2;
                        std::uint32_t low = 0;
                        if (!parseHex4(low)) return false;
                        if (low >= 0xDC00u && low <= 0xDFFFu) {
                            cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
                        }
                    }
                    appendUtf8(out, cp);
                    break;
                }
                default: return false;
            }
        }
        return false;
    }

    bool parseNumber(double& out) {
        const std::size_t start = pos_;
        if (pos_ < src_.size() && src_[pos_] == '-') ++pos_;
        if (pos_ >= src_.size()) return false;
        if (src_[pos_] == '0') {
            ++pos_;
        } else if (src_[pos_] >= '1' && src_[pos_] <= '9') {
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        } else {
            return false;
        }
        if (pos_ < src_.size() && src_[pos_] == '.') {
            ++pos_;
            if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9') return false;
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) ++pos_;
            if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9') return false;
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        }
        const std::string_view numStr = src_.substr(start, pos_ - start);
        auto [ptr, ec] = std::from_chars(numStr.data(), numStr.data() + numStr.size(), out);
        return ec == std::errc{} && ptr == numStr.data() + numStr.size();
    }

    bool parseValue(Json& out, int depth) {
        if (depth > 128 || pos_ >= src_.size()) return false;
        const char c = src_[pos_];
        if (c == 'n') {
            if (src_.substr(pos_, 4) != "null") return false;
            pos_ += 4;
            out = Json::makeNull();
            return true;
        }
        if (c == 't') {
            if (src_.substr(pos_, 4) != "true") return false;
            pos_ += 4;
            out = Json::makeBool(true);
            return true;
        }
        if (c == 'f') {
            if (src_.substr(pos_, 5) != "false") return false;
            pos_ += 5;
            out = Json::makeBool(false);
            return true;
        }
        if (c == '"') {
            std::string s;
            if (!parseString(s)) return false;
            out = Json::makeString(std::move(s));
            return true;
        }
        if (c == '[') {
            ++pos_;
            out = Json::makeArray();
            skipWs();
            if (pos_ < src_.size() && src_[pos_] == ']') {
                ++pos_;
                return true;
            }
            while (true) {
                skipWs();
                Json elem;
                if (!parseValue(elem, depth + 1)) return false;
                out.arr.push_back(std::move(elem));
                skipWs();
                if (pos_ >= src_.size()) return false;
                if (src_[pos_] == ']') {
                    ++pos_;
                    return true;
                }
                if (src_[pos_] != ',') return false;
                ++pos_;
            }
        }
        if (c == '{') {
            ++pos_;
            out = Json::makeObject();
            skipWs();
            if (pos_ < src_.size() && src_[pos_] == '}') {
                ++pos_;
                return true;
            }
            while (true) {
                skipWs();
                std::string key;
                if (!parseString(key)) return false;
                skipWs();
                if (pos_ >= src_.size() || src_[pos_] != ':') return false;
                ++pos_;
                skipWs();
                Json val;
                if (!parseValue(val, depth + 1)) return false;
                out.set(std::move(key), std::move(val));
                skipWs();
                if (pos_ >= src_.size()) return false;
                if (src_[pos_] == '}') {
                    ++pos_;
                    return true;
                }
                if (src_[pos_] != ',') return false;
                ++pos_;
            }
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            double v = 0.0;
            if (!parseNumber(v)) return false;
            out = Json::makeNumber(v);
            return true;
        }
        return false;
    }
};

inline bool parseJson(std::string_view src, Json& out) {
    JsonParser p(src);
    return p.parse(out);
}

} // namespace frame::mcp

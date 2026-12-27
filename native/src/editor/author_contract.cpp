#include "editor/author_contract.hpp"

#include "core/pure_math.hpp"
#include "editor/fields_contract.hpp"
#include "scene/scene_data.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <utility>

namespace frame::editor::author {
namespace {

using FV = hash::FrameValue;
using K  = FV::Kind;

bool isSafeIntDouble(f64 v) {
    return std::isfinite(v) && std::trunc(v) == v &&
           v >= -9007199254740991.0 && v <= 9007199254740991.0;
}

bool asSafeNonNegInt(const FV& v, u64& out, bool strictBelowMax = false) {
    if (v.kind == K::Int) {
        if (v.intVal < 0) return false;
        if (strictBelowMax ? (v.intVal >= kMaxSafeInt) : (v.intVal > kMaxSafeInt)) return false;
        out = static_cast<u64>(v.intVal);
        return true;
    }
    if (v.kind == K::Double) {
        if (!isSafeIntDouble(v.dblVal) || v.dblVal < 0.0) return false;
        const u64 n = static_cast<u64>(v.dblVal);
        if (strictBelowMax ? (n >= static_cast<u64>(kMaxSafeInt)) : (n > static_cast<u64>(kMaxSafeInt))) return false;
        out = n;
        return true;
    }
    return false;
}

bool hasOnlyKeys(const FV& obj, std::initializer_list<std::string_view> allowed) {
    if (obj.kind != K::Object) return false;
    for (const auto& [k, _] : obj.objectVal) {
        bool ok = false;
        for (std::string_view a : allowed) {
            if (k == a) { ok = true; break; }
        }
        if (!ok) return false;
    }
    return true;
}

void setObjectKey(FV& obj, std::string_view key, FV value) {
    if (FV* existing = obj.findKeyMut(key)) {
        *existing = std::move(value);
    } else {
        obj.objectVal.emplace_back(std::string(key), std::move(value));
    }
}

FV makeIntFv(u64 v) {
    FV out{};
    out.kind = K::Int;
    out.intVal = static_cast<i64>(v);
    return out;
}

FV makeBoolFv(bool b) {
    FV out{};
    out.kind = K::Bool;
    out.boolVal = b;
    return out;
}

FV makeStrFv(std::string s) {
    FV out{};
    out.kind = K::String;
    out.strVal = std::move(s);
    return out;
}

void appendUtf8Cp(std::string& out, u32 cp) {
    if (cp < 0x80u) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800u) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp < 0x10000u) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

bool parseHex4(std::string_view src, size_t pos, u32& out) {
    if (pos + 4u > src.size()) return false;
    u32 val = 0u;
    for (size_t i = 0u; i < 4u; ++i) {
        const char c = src[pos + i];
        val <<= 4;
        if (c >= '0' && c <= '9') val |= static_cast<u32>(c - '0');
        else if (c >= 'a' && c <= 'f') val |= static_cast<u32>(10 + c - 'a');
        else if (c >= 'A' && c <= 'F') val |= static_cast<u32>(10 + c - 'A');
        else return false;
    }
    out = val;
    return true;
}

bool parseFvNode(std::string_view src, size_t& pos, int depth, FV& out) {
    if (depth > 64) return false;
    auto skipWs = [&]() {
        while (pos < src.size() && (src[pos] == ' ' || src[pos] == '\t' || src[pos] == '\r' || src[pos] == '\n')) ++pos;
    };
    auto parseStr = [&](std::string& dst) -> bool {
        skipWs();
        if (pos >= src.size() || src[pos] != '"') return false;
        ++pos;
        dst.clear();
        while (pos < src.size()) {
            const char c = src[pos++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos >= src.size()) return false;
                const char e = src[pos++];
                switch (e) {
                case '"':  dst.push_back('"'); break;
                case '\\': dst.push_back('\\'); break;
                case '/':  dst.push_back('/'); break;
                case 'b':  dst.push_back('\b'); break;
                case 'f':  dst.push_back('\f'); break;
                case 'n':  dst.push_back('\n'); break;
                case 'r':  dst.push_back('\r'); break;
                case 't':  dst.push_back('\t'); break;
                case 'u': {
                    u32 u = 0u;
                    if (!parseHex4(src, pos, u)) return false;
                    pos += 4u;
                    if (u >= 0xD800u && u <= 0xDBFFu) {
                        if (pos + 2u <= src.size() && src[pos] == '\\' && src[pos + 1u] == 'u') {
                            u32 lo = 0u;
                            if (parseHex4(src, pos + 2u, lo) && lo >= 0xDC00u && lo <= 0xDFFFu) {
                                pos += 6u;
                                const u32 cp = 0x10000u + (((u - 0xD800u) << 10) | (lo - 0xDC00u));
                                appendUtf8Cp(dst, cp);
                                break;
                            }
                        }
                        return false;
                    }
                    if (u >= 0xDC00u && u <= 0xDFFFu) return false;
                    appendUtf8Cp(dst, u);
                    break;
                }
                default: return false;
                }
            } else {
                dst.push_back(c);
            }
        }
        return false;
    };

    skipWs();
    if (pos >= src.size()) return false;
    out = FV{};
    const char c = src[pos];
    if (c == '"') {
        out.kind = K::String;
        return parseStr(out.strVal);
    }
    if (c == '[') {
        ++pos;
        out.kind = K::Array;
        skipWs();
        if (pos < src.size() && src[pos] == ']') { ++pos; return true; }
        while (pos < src.size()) {
            FV elem{};
            if (!parseFvNode(src, pos, depth + 1, elem)) return false;
            out.arrayVal.push_back(std::move(elem));
            skipWs();
            if (pos >= src.size()) return false;
            if (src[pos] == ']') { ++pos; return true; }
            if (src[pos] != ',') return false;
            ++pos;
        }
        return false;
    }
    if (c == '{') {
        ++pos;
        out.kind = K::Object;
        skipWs();
        if (pos < src.size() && src[pos] == '}') { ++pos; return true; }
        while (pos < src.size()) {
            std::string key;
            if (!parseStr(key)) return false;
            skipWs();
            if (pos >= src.size() || src[pos] != ':') return false;
            ++pos;
            FV val{};
            if (!parseFvNode(src, pos, depth + 1, val)) return false;
            out.objectVal.emplace_back(std::move(key), std::move(val));
            skipWs();
            if (pos >= src.size()) return false;
            if (src[pos] == '}') { ++pos; return true; }
            if (src[pos] != ',') return false;
            ++pos;
        }
        return false;
    }
    if (src.substr(pos).starts_with("true"))  { pos += 4u; out.kind = K::Bool; out.boolVal = true; return true; }
    if (src.substr(pos).starts_with("false")) { pos += 5u; out.kind = K::Bool; out.boolVal = false; return true; }
    if (src.substr(pos).starts_with("null"))  { pos += 4u; out.kind = K::Null; return true; }
    const std::string_view tail = src.substr(pos);
    size_t len = 0u;
    if (len < tail.size() && tail[len] == '-') ++len;
    const size_t dStart = len;
    while (len < tail.size() && tail[len] >= '0' && tail[len] <= '9') ++len;
    if (len == dStart) return false;
    if (len < tail.size() && tail[len] == '.') {
        ++len;
        const size_t fStart = len;
        while (len < tail.size() && tail[len] >= '0' && tail[len] <= '9') ++len;
        if (len == fStart) return false;
    }
    if (len < tail.size() && (tail[len] == 'e' || tail[len] == 'E')) {
        ++len;
        if (len < tail.size() && (tail[len] == '+' || tail[len] == '-')) ++len;
        const size_t eStart = len;
        while (len < tail.size() && tail[len] >= '0' && tail[len] <= '9') ++len;
        if (len == eStart) return false;
    }
    const std::string numBuf(tail.substr(0u, len));
    char* endPtr = nullptr;
    const f64 n = std::strtod(numBuf.c_str(), &endPtr);
    if (!endPtr || endPtr != numBuf.c_str() + numBuf.size() || !std::isfinite(n)) return false;
    pos += len;
    out.kind = K::Double;
    out.dblVal = (n == 0.0) ? 0.0 : n;
    return true;
}

bool validRecordPayload(const FV& rec, const FV& refsArr, std::string& outError) {
    const FV* kind = rec.findKey("kind");
    const FV* payload = rec.findKey("payload");
    if (!kind || kind->kind != K::String || !payload || payload->kind != K::Object) {
        outError = "Invalid author record";
        return false;
    }
    if (kind->strVal == "source") {
        const FV* lang = payload->findKey("language");
        const FV* text = payload->findKey("text");
        if (!hasOnlyKeys(*payload, {"language", "text"}) || !lang || lang->kind != K::String ||
            (lang->strVal != "javascript" && lang->strVal != "html" && lang->strVal != "css" && lang->strVal != "text") ||
            !text || text->kind != K::String) {
            outError = "Invalid inert source";
            return false;
        }
        return true;
    }
    if (kind->strVal == "schema") {
        const FV* fmt = payload->findKey("format");
        const FV* def = payload->findKey("definition");
        if (!hasOnlyKeys(*payload, {"format", "definition"}) || !fmt || fmt->kind != K::String ||
            fmt->strVal != "json-schema" || !def || def->kind != K::Object) {
            outError = "Invalid inert schema";
            return false;
        }
        return true;
    }
    if (kind->strVal == "binding") {
        const FV* target = payload->findKey("target");
        u64 idx = 0u;
        if (!hasOnlyKeys(*payload, {"target"}) || !target || !asSafeNonNegInt(*target, idx) ||
            idx >= refsArr.arrayVal.size()) {
            outError = "Binding requires a typed field target";
            return false;
        }
        const FV* refKind = refsArr.arrayVal[static_cast<size_t>(idx)].findKey("kind");
        if (!refKind || refKind->kind != K::String || refKind->strVal != "field") {
            outError = "Binding requires a typed field target";
            return false;
        }
        return true;
    }
    if (kind->strVal == "opaque") {
        const FV* fmt = payload->findKey("format");
        const FV* ver = payload->findKey("version");
        const FV* data = payload->findKey("data");
        u64 vNum = 0u;
        if (!hasOnlyKeys(*payload, {"format", "version", "data"}) || !fmt || fmt->kind != K::String ||
            fmt->strVal.empty() || fields::utf16LengthUtf8(fmt->strVal).value_or(kMaxAuthorFormatUtf16 + 1u) > kMaxAuthorFormatUtf16 ||
            !ver || !asSafeNonNegInt(*ver, vNum) || vNum < 1u || !data) {
            outError = "Invalid declared opaque record";
            return false;
        }
        return true;
    }
    outError = "Unsupported author record kind";
    return false;
}

bool validateReferenceCore(const FV& ref, std::string& outError) {
    if (!hasOnlyKeys(ref, {"kind", "owner", "id", "field", "unresolved"})) {
        outError = "Invalid author data shape";
        return false;
    }
    const FV* unresolved = ref.findKey("unresolved");
    if (unresolved && (unresolved->kind != K::Bool || !unresolved->boolVal)) {
        outError = "Invalid unresolved reference";
        return false;
    }
    const FV* rk = ref.findKey("kind");
    const FV* owner = ref.findKey("owner");
    const FV* rid = ref.findKey("id");
    const FV* field = ref.findKey("field");
    if (!owner || owner->kind != K::String || !author_rules::isValidOwnerRef(owner->strVal)) {
        outError = "Invalid reference owner";
        return false;
    }
    if (!rk || rk->kind != K::String) {
        outError = "Unsupported typed reference";
        return false;
    }
    if (rk->strVal == "object") {
        if (owner->strVal == "scene" || rid != nullptr || field != nullptr) {
            outError = "Invalid object reference";
            return false;
        }
        return true;
    }
    if (rk->strVal == "field") {
        if (owner->strVal == "scene" || rid != nullptr || !field || field->kind != K::String ||
            !fields::validateFieldIdUtf8(field->strVal)) {
            outError = "Invalid field reference";
            return false;
        }
        return true;
    }
    if (rk->strVal == "record") {
        if (!rid || rid->kind != K::String || !author_rules::isValidHex32(rid->strVal) || field != nullptr) {
            outError = "Invalid record reference";
            return false;
        }
        return true;
    }
    outError = "Unsupported typed reference";
    return false;
}

bool validateRecordCore(const FV& rec, std::string& outError, bool nativeHash = false) {
    if (!hasOnlyKeys(rec, {"id", "revision", "name", "kind", "refs", "payload"})) {
        outError = "Invalid author data shape";
        return false;
    }
    const FV* id = rec.findKey("id");
    const FV* rev = rec.findKey("revision");
    const FV* name = rec.findKey("name");
    const FV* refs = rec.findKey("refs");
    u64 revNum = 0u;
    if (!id || id->kind != K::String || !author_rules::isValidAuthorRecordId(id->strVal, !nativeHash) ||
        !rev || !asSafeNonNegInt(*rev, revNum, true) ||
        !name || name->kind != K::String ||
        fields::utf16LengthUtf8(name->strVal).value_or(kMaxAuthorNameUtf16 + 1u) > kMaxAuthorNameUtf16 ||
        !refs || refs->kind != K::Array || refs->arrayVal.size() > kMaxAuthorRefs) {
        outError = "Invalid author record";
        return false;
    }
    const bool legacy = nativeHash && !author_rules::isValidHex32(id->strVal);
    for (const auto& rf : refs->arrayVal) {
        // C-79/C-81 and BUG-P018: the native store preserves these raw values.
        if (legacy) {
            if (rf.kind == K::String && author_rules::isValidHex32(rf.strVal)) continue;
            const FV* target = rf.findKey("id");
            if (target && rf.objectVal.size() == 1u && target->kind == K::String &&
                author_rules::isValidAuthorRecordId(target->strVal)) continue;
        }
        if (!validateReferenceCore(rf, outError)) return false;
    }
    return validRecordPayload(rec, *refs, outError);
}

// The native map reader consumes a string in data or source. Accepting a
// canonical record here would silently discard payload, revision and refs.
bool validNativeMapEntry(const FV& value) {
    if (!hasOnlyKeys(value, {"kind", "format", "data", "source"})) return false;
    const FV* kind = value.findKey("kind");
    const FV* format = value.findKey("format");
    const FV* data = value.findKey("data");
    const FV* source = value.findKey("source");
    if ((kind && kind->kind != K::String) || (format && format->kind != K::String)) return false;
    return data ? !source && data->kind == K::String : source && source->kind == K::String;
}

bool validateEnvelopeCore(const FV& env, std::string& outError, bool nativeHash = false) {
    if (!hasOnlyKeys(env, {"version", "revision", "records", "retired"})) {
        outError = "Invalid author data shape";
        return false;
    }
    const FV* ver = env.findKey("version");
    const FV* rev = env.findKey("revision");
    const FV* recs = env.findKey("records");
    u64 verNum = 0u, revNum = 0u;
    const bool legacyMap = nativeHash && recs && recs->kind == K::Object;
    if ((!legacyMap && (!ver || !rev)) ||
        (ver && (!asSafeNonNegInt(*ver, verNum) || verNum != 1u)) ||
        (rev && !asSafeNonNegInt(*rev, revNum, true)) ||
        !recs || (!legacyMap && recs->kind != K::Array)) {
        outError = "Invalid author data envelope";
        return false;
    }
    const size_t count = legacyMap ? recs->objectVal.size() : recs->arrayVal.size();
    if (count > kMaxAuthorRecords) {
        outError = "Invalid author data envelope";
        return false;
    }
    std::vector<std::string_view> ids;
    ids.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        std::string_view rid;
        if (legacyMap) {
            const auto& [key, value] = recs->objectVal[i];
            if (!author_rules::isValidAuthorRecordId(key) || !validNativeMapEntry(value)) {
                outError = "Invalid author record";
                return false;
            }
            rid = key;
        } else {
            const FV& r = recs->arrayVal[i];
            if (!validateRecordCore(r, outError, nativeHash)) return false;
            rid = r.findKey("id")->strVal;
        }
        const auto pos = std::lower_bound(ids.begin(), ids.end(), rid);
        if (pos != ids.end() && *pos == rid) {
            outError = "Duplicate author record ID";
            return false;
        }
        ids.insert(pos, rid);
    }
    if (const FV* retired = env.findKey("retired")) {
        if (retired->kind != K::Array || retired->arrayVal.size() > kMaxAuthorRetired) {
            outError = "Invalid retired author IDs";
            return false;
        }
        std::vector<std::string_view> seenRet;
        seenRet.reserve(retired->arrayVal.size());
        for (const auto& item : retired->arrayVal) {
            if (item.kind != K::String || !author_rules::isValidAuthorRecordId(item.strVal, !nativeHash) ||
                std::binary_search(ids.begin(), ids.end(), std::string_view(item.strVal))) {
                outError = "Invalid retired author IDs";
                return false;
            }
            const std::string_view rv = item.strVal;
            const auto pos = std::lower_bound(seenRet.begin(), seenRet.end(), rv);
            if (pos != seenRet.end() && *pos == rv) {
                outError = "Invalid retired author IDs";
                return false;
            }
            seenRet.insert(pos, rv);
        }
    }
    return true;
}

bool sameRecordIgnoringRevision(const FV& a, const FV& b) {
    auto sameKey = [&](std::string_view key) -> bool {
        const FV* av = a.findKey(key);
        const FV* bv = b.findKey(key);
        if (!av || !bv) return av == bv;
        return sameFrameValue(*av, *bv);
    };
    return sameKey("id") && sameKey("name") && sameKey("kind") &&
           sameKey("refs") && sameKey("payload");
}

template <class T, class Less>
void heapSort(std::vector<T>& v, Less less) {
    const size_t n = v.size();
    auto sift = [&](size_t root, size_t len) {
        while (true) {
            size_t best = root;
            const size_t l = root * 2u + 1u;
            const size_t r = l + 1u;
            if (l < len && less(v[best], v[l])) best = l;
            if (r < len && less(v[best], v[r])) best = r;
            if (best == root) break;
            std::swap(v[root], v[best]);
            root = best;
        }
    };
    for (size_t i = n / 2u; i > 0u; --i) sift(i - 1u, n);
    for (size_t end = n; end > 1u; --end) {
        std::swap(v[0], v[end - 1u]);
        sift(0u, end - 1u);
    }
}

} // namespace

void sortStringMap(StringMap& map) {
    const size_t n = map.size();
    if (n <= 1u) return;
    std::vector<size_t> order(n);
    for (size_t i = 0u; i < n; ++i) order[i] = i;
    heapSort(order, [&](size_t a, size_t b) {
        if (map[a].first != map[b].first) return map[a].first < map[b].first;
        return a < b;
    });
    StringMap out;
    out.reserve(n);
    for (size_t i = 0u; i < n; ++i) {
        if (i + 1u < n && map[order[i]].first == map[order[i + 1u]].first) continue;
        out.push_back(std::move(map[order[i]]));
    }
    map = std::move(out);
}

const std::string* findStringMap(const StringMap& sortedMap, std::string_view key) {
    const auto it = std::lower_bound(sortedMap.begin(), sortedMap.end(), key,
                                     [](const auto& entry, std::string_view k) { return entry.first < k; });
    if (it == sortedMap.end() || it->first != key) return nullptr;
    return &it->second;
}

const char* statusErrorCode(AuthorStatus status) {
    switch (status) {
    case AuthorStatus::Ok:              return nullptr;
    case AuthorStatus::Conflict:        return "CONFLICT";
    case AuthorStatus::LimitExceeded:   return "LIMIT_EXCEEDED";
    case AuthorStatus::NotFound:        return "NOT_FOUND";
    default:                            return "INVALID_ARGUMENT";
    }
}

void appendJsonEscaped(std::string& out, std::string_view s) {
    out.push_back('"');
    for (char ch : s) {
        const u8 c = static_cast<u8>(ch);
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
                char hex[8]{};
                std::snprintf(hex, sizeof(hex), "\\u%04x", static_cast<unsigned>(c));
                out += hex;
            } else {
                out.push_back(ch);
            }
            break;
        }
    }
    out.push_back('"');
}

bool appendFrameValueJson(const FV& value, std::string& out) {
    switch (value.kind) {
    case K::Null: out += "null"; return true;
    case K::Bool: out += value.boolVal ? "true" : "false"; return true;
    case K::Int: {
        if (value.intVal < -kMaxSafeInt || value.intVal > kMaxSafeInt) return false;
        char buf[32]{};
        std::snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(value.intVal));
        out += buf;
        return true;
    }
    case K::Double: {
        if (!std::isfinite(value.dblVal)) return false;
        const f64 v = (value.dblVal == 0.0) ? 0.0 : value.dblVal;
        char buf[64]{};
        std::snprintf(buf, sizeof(buf), "%.17g", v);
        out += buf;
        return true;
    }
    case K::String:
        appendJsonEscaped(out, value.strVal);
        return true;
    case K::Array:
        out.push_back('[');
        for (size_t i = 0u; i < value.arrayVal.size(); ++i) {
            if (i > 0u) out.push_back(',');
            if (!appendFrameValueJson(value.arrayVal[i], out)) return false;
        }
        out.push_back(']');
        return true;
    case K::Object:
        out.push_back('{');
        for (size_t i = 0u; i < value.objectVal.size(); ++i) {
            if (i > 0u) out.push_back(',');
            appendJsonEscaped(out, value.objectVal[i].first);
            out.push_back(':');
            if (!appendFrameValueJson(value.objectVal[i].second, out)) return false;
        }
        out.push_back('}');
        return true;
    default:
        return false;
    }
}

bool parseJsonToFrameValue(std::string_view src, FV& out) {
    size_t pos = 0u;
    if (!parseFvNode(src, pos, 0, out)) return false;
    while (pos < src.size() && (src[pos] == ' ' || src[pos] == '\t' || src[pos] == '\r' || src[pos] == '\n')) ++pos;
    return pos == src.size();
}

bool sameFrameValue(const FV& a, const FV& b) {
    auto isNum = [](K k) { return k == K::Int || k == K::Double; };
    if (isNum(a.kind) && isNum(b.kind)) {
        if (a.kind == K::Int && b.kind == K::Int) return a.intVal == b.intVal;
        if (a.kind == K::Double && b.kind == K::Double) return a.dblVal == b.dblVal;
        const i64 i = (a.kind == K::Int) ? a.intVal : b.intVal;
        const f64 d = (a.kind == K::Double) ? a.dblVal : b.dblVal;
        return isSafeIntDouble(d) && static_cast<i64>(d) == i;
    }
    if (a.kind != b.kind) return false;
    switch (a.kind) {
    case K::Null:   return true;
    case K::Bool:   return a.boolVal == b.boolVal;
    case K::String: return a.strVal == b.strVal;
    case K::Array:
        if (a.arrayVal.size() != b.arrayVal.size()) return false;
        for (size_t i = 0u; i < a.arrayVal.size(); ++i) {
            if (!sameFrameValue(a.arrayVal[i], b.arrayVal[i])) return false;
        }
        return true;
    case K::Object:
        if (a.objectVal.size() != b.objectVal.size()) return false;
        for (const auto& [k, av] : a.objectVal) {
            const FV* bv = b.findKey(k);
            if (!bv || !sameFrameValue(av, *bv)) return false;
        }
        return true;
    case K::TypedBytes:
        return a.typedVal.arrayKind == b.typedVal.arrayKind && a.typedVal.bytes == b.typedVal.bytes;
    default:
        return true;
    }
}

bool sameEncodedFrameValue(std::span<const u8> a, std::span<const u8> b) {
    if (a.size() == b.size() && (a.empty() || std::equal(a.begin(), a.end(), b.begin()))) return true;
    if (a.empty() || b.empty()) return false;
    FV va{}, vb{};
    if (!hash::decodeFrameValue(a, va) || !hash::decodeFrameValue(b, vb)) return false;
    return sameFrameValue(va, vb);
}

bool validateAuthorJsonValue(const FV& value, std::string& outError, AuthorUsage* usage) {
    size_t items = 0u;
    size_t textBytes = 0u;
    auto visit = [&](auto& self, const FV& v, size_t depth) -> bool {
        if (++items > kMaxAuthorItems || depth > kMaxAuthorDepth) {
            outError = "Author data exceeds structural limit";
            return false;
        }
        switch (v.kind) {
        case K::Null:
        case K::Bool:
            return true;
        case K::Int:
            if (v.intVal < -kMaxSafeInt || v.intVal > kMaxSafeInt) {
                outError = "Author data requires finite safe numbers";
                return false;
            }
            return true;
        case K::Double:
            if (!std::isfinite(v.dblVal)) {
                outError = "Author data requires finite numbers";
                return false;
            }
            return true;
        case K::String: {
            const auto len = fields::utf16LengthUtf8(v.strVal);
            if (!len || *len > kMaxAuthorStringUtf16) {
                outError = "Author data requires bounded well-formed Unicode";
                return false;
            }
            textBytes += *len * 2u;
            if (textBytes > kMaxAuthorBytes) {
                outError = "Author data exceeds text limit";
                return false;
            }
            return true;
        }
        case K::Array:
            if (v.arrayVal.size() > kMaxAuthorItems) {
                outError = "Sparse or oversized author data array";
                return false;
            }
            for (const auto& elem : v.arrayVal) {
                if (!self(self, elem, depth + 1u)) return false;
            }
            return true;
        case K::Object: {
            const size_t sz = v.objectVal.size();
            if (sz <= 16u) {
                for (size_t i = 0u; i < sz; ++i) {
                    const std::string_view key = v.objectVal[i].first;
                    const auto len = fields::utf16LengthUtf8(key);
                    if (!len || *len > kMaxAuthorKeyUtf16 || author_rules::isForbiddenPropertyKey(key)) {
                        outError = "Invalid author data key";
                        return false;
                    }
                    for (size_t j = 0u; j < i; ++j) {
                        if (v.objectVal[j].first == key) {
                            outError = "Invalid author data key";
                            return false;
                        }
                    }
                    textBytes += *len * 2u;
                    if (textBytes > kMaxAuthorBytes) {
                        outError = "Author data exceeds text limit";
                        return false;
                    }
                    if (!self(self, v.objectVal[i].second, depth + 1u)) return false;
                }
                return true;
            }
            std::vector<std::string_view> keys;
            keys.reserve(sz);
            for (const auto& [key, child] : v.objectVal) {
                const auto len = fields::utf16LengthUtf8(key);
                if (!len || *len > kMaxAuthorKeyUtf16 || author_rules::isForbiddenPropertyKey(key)) {
                    outError = "Invalid author data key";
                    return false;
                }
                keys.push_back(key);
                textBytes += *len * 2u;
                if (textBytes > kMaxAuthorBytes) {
                    outError = "Author data exceeds text limit";
                    return false;
                }
                if (!self(self, child, depth + 1u)) return false;
            }
            heapSort(keys, [](std::string_view a, std::string_view b) { return a < b; });
            for (size_t i = 1u; i < keys.size(); ++i) {
                if (keys[i - 1u] == keys[i]) {
                    outError = "Invalid author data key";
                    return false;
                }
            }
            return true;
        }
        default:
            outError = "Author data requires plain JSON values";
            return false;
        }
    };
    if (!visit(visit, value, 0u)) return false;
    std::vector<u8> encoded;
    if (!hash::encodeFrameValue(value, encoded) || encoded.size() > kMaxAuthorBytes) {
        outError = "Author data exceeds encoded limit";
        return false;
    }
    if (usage) *usage = {items, textBytes, encoded.size()};
    return true;
}

bool validateAuthorReference(const FV& ref, std::string& outError) {
    if (!validateAuthorJsonValue(ref, outError)) return false;
    return validateReferenceCore(ref, outError);
}

bool validateAuthorRecord(const FV& rec, std::string& outError) {
    if (!validateAuthorJsonValue(rec, outError)) return false;
    return validateRecordCore(rec, outError);
}

bool validateAuthorEnvelope(const FV& env, std::string& outError) {
    if (!validateAuthorJsonValue(env, outError)) return false;
    return validateEnvelopeCore(env, outError);
}

bool validateHashAuthorEnvelope(const FV& env, std::string& outError) {
    return validateAuthorJsonValue(env, outError) && validateEnvelopeCore(env, outError, true);
}

FV opaquePayloadFields(std::string format, f64 version, std::optional<FV> data) {
    FV out;
    out.kind = K::Object;
    out.objectVal.reserve(3);
    if (data) out.objectVal.emplace_back("data", std::move(*data));
    out.objectVal.emplace_back("format", makeStrFv(std::move(format)));
    out.objectVal.emplace_back("version", hash::frameJsonNumber(version));
    return out;
}

FV authorRecordFields(const AuthorRecord& record, std::string id, std::string kind, FV payload, FV refs) {
    FV out;
    out.kind = K::Object;
    out.objectVal.reserve(6);
    out.objectVal.emplace_back("id", makeStrFv(std::move(id)));
    out.objectVal.emplace_back("kind", makeStrFv(std::move(kind)));
    out.objectVal.emplace_back("name", makeStrFv(record.name));
    out.objectVal.emplace_back("payload", std::move(payload));
    out.objectVal.emplace_back("refs", std::move(refs));
    out.objectVal.emplace_back("revision", makeIntFv(record.revision));
    return out;
}

static FV envelopeFields(u32 version, u64 revision, FV records, FV retired) {
    FV out;
    out.kind = K::Object;
    out.objectVal.reserve(retired.kind == K::Array ? 4 : 3);
    out.objectVal.emplace_back("records", std::move(records));
    if (retired.kind == K::Array) out.objectVal.emplace_back("retired", std::move(retired));
    out.objectVal.emplace_back("revision", makeIntFv(revision));
    out.objectVal.emplace_back("version", makeIntFv(std::max(1u, version)));
    return out;
}

template<class Envelope>
static auto orderedRecords(Envelope& envelope) {
    std::vector<decltype(&envelope.records.begin()->second)> order;
    order.reserve(envelope.records.size());
    for (auto& [_, record] : envelope.records) order.push_back(&record);
    heapSort(order, [](const auto* a, const auto* b) {
        if (a->ordinal != b->ordinal) return a->ordinal < b->ordinal;
        return a->id < b->id;
    });
    return order;
}

std::vector<const AuthorRecord*> orderedAuthorRecords(const AuthorEnvelope& envelope) {
    return orderedRecords(envelope);
}

bool reindexAuthorRecords(AuthorEnvelope& envelope, size_t first) {
    static_assert(kMaxAuthorRecords < AuthorRecord::kUnordered);
    if (first > kMaxAuthorRecords || envelope.records.size() > kMaxAuthorRecords - first) return false;
    for (auto* record : orderedRecords(envelope)) record->ordinal = static_cast<u16>(first++);
    return true;
}

FV authorEnvelopeFields(const AuthorEnvelope& envelope, FV records) {
    FV retired;
    if (!envelope.retired.empty()) {
        std::vector<std::string_view> ids(envelope.retired.begin(), envelope.retired.end());
        heapSort(ids, [](auto a, auto b) { return a < b; });
        retired.kind = K::Array;
        retired.arrayVal.reserve(ids.size());
        for (auto id : ids) retired.arrayVal.push_back(makeStrFv(std::string(id)));
    }
    return envelopeFields(envelope.version, envelope.revision, std::move(records), std::move(retired));
}

static void orderAuthorRecordFields(FV& records) {
    // Only the fixed schema crosses this boundary. Never sort opaque data
    // or change an array's order. Field names here are ASCII.
    auto order = [](FV& value) {
        auto less = [](const auto& a, const auto& b) { return a.first < b.first; };
        if (!std::is_sorted(value.objectVal.begin(), value.objectVal.end(), less))
            heapSort(value.objectVal, less);
    };
    for (auto& record : records.arrayVal) {
        if (record.objectVal.size() != 6) continue;
        order(record);
        const auto* kind = record.findKey("kind");
        auto* payload = record.findKeyMut("payload");
        if (kind && payload && ((kind->strVal == "opaque" && payload->objectVal.size() == 3) ||
                                (kind->strVal == "source" && payload->objectVal.size() == 2)))
            order(*payload);
    }
}

bool remapAuthorRefsArray(FV& refsArr,
                          const StringMap& ownerMap,
                          const StringMap& rootMap,
                          bool hasRootMap) {
    if (refsArr.kind != K::Array) return false;
    bool changed = false;
    for (auto& ref : refsArr.arrayVal) {
        if (ref.kind != K::Object) continue;
        FV* owner = ref.findKeyMut("owner");
        if (!owner || owner->kind != K::String) continue;
        if (owner->strVal == "scene") {
            const FV* kind = ref.findKey("kind");
            if (kind && kind->kind == K::String && kind->strVal == "record" && hasRootMap) {
                FV* rid = ref.findKeyMut("id");
                const FV* unres = ref.findKey("unresolved");
                const bool isUnres = (unres && unres->kind == K::Bool && unres->boolVal);
                if (rid && rid->kind == K::String && !isUnres) {
                    if (const std::string* mapped = findStringMap(rootMap, rid->strVal)) {
                        if (rid->strVal != *mapped) {
                            rid->strVal = *mapped;
                            changed = true;
                        }
                        continue;
                    }
                }
                if (!isUnres) {
                    setObjectKey(ref, "unresolved", makeBoolFv(true));
                    changed = true;
                }
            }
        } else {
            if (const std::string* mapped = findStringMap(ownerMap, owner->strVal); mapped && owner->strVal != *mapped) {
                owner->strVal = *mapped;
                changed = true;
            }
        }
    }
    return changed;
}

AuthorStatus remapAuthorEnvelope(FV& input,
                                 const StringMap& ownerMap,
                                 const StringMap& rootMap,
                                 bool hasRootMap,
                                 std::string& outError) {
    if (!validateAuthorEnvelope(input, outError)) return AuthorStatus::InvalidArgument;
    bool changed = false;
    for (auto& rec : input.findKeyMut("records")->arrayVal) {
        if (auto* refs = rec.findKeyMut("refs"))
            changed |= remapAuthorRefsArray(*refs, ownerMap, rootMap, hasRootMap);
    }
    // An unresolved flag adds a field. Even fixed-width IDs can change string interning.
    if (changed) {
        if (!validateAuthorJsonValue(input, outError)) return AuthorStatus::LimitExceeded;
        if (!validateEnvelopeCore(input, outError)) return AuthorStatus::InvalidArgument;
    }
    return AuthorStatus::Ok;
}

bool readAuthorRefs(const AuthorRecord& rec, FV& refs) {
    if (!rec.rawRefsValue.empty() && hash::decodeFrameValue(rec.rawRefsValue, refs) &&
        refs.kind == K::Array) return true;
    refs = FV{};
    refs.kind = K::Array;
    refs.arrayVal.reserve(rec.refsJson.size());
    for (const auto& text : rec.refsJson) {
        FV value{};
        if (author_rules::isValidHex32(text) || !parseJsonToFrameValue(text, value)) value = makeStrFv(text);
        refs.arrayVal.push_back(std::move(value));
    }
    return !refs.arrayVal.empty();
}

AuthorRefTarget authorRefTarget(const FV& ref) {
    if (ref.kind != K::Object) return {};
    const FV* unres = ref.findKey("unresolved");
    if (unres && unres->kind == K::Bool && unres->boolVal) return {};
    const FV* owner = ref.findKey("owner");
    if (!owner || owner->kind != K::String) return {};
    if (owner->strVal != "scene") return {owner->strVal, {}};
    const FV* kind = ref.findKey("kind");
    const FV* rid = ref.findKey("id");
    if (!kind || kind->kind != K::String || kind->strVal != "record" ||
        !rid || rid->kind != K::String) return {};
    return {owner->strVal, &rid->strVal};
}

bool remapAuthorRecordRefsInPlace(AuthorRecord& rec,
                                  const StringMap& ownerMap,
                                  const StringMap& rootMap,
                                  bool hasRootMap) {
    FV refsArr{};
    if (!readAuthorRefs(rec, refsArr)) return false;
    bool changed = remapAuthorRefsArray(refsArr, ownerMap, rootMap, hasRootMap);
    // Preserve legacy native bare-hex string entries (e.g. C-79/C-81) without
    // weakening canonical remapAuthorRefsArray / validateAuthorReference rules.
    for (auto& elem : refsArr.arrayVal) {
        if (elem.kind == K::String) {
            if (const std::string* mapped = findStringMap(ownerMap, elem.strVal); mapped && elem.strVal != *mapped) {
                elem.strVal = *mapped;
                changed = true;
            }
        }
    }
    if (!changed && !rec.rawRefsValue.empty()) return false;
    std::vector<u8> reencoded;
    if (!hash::encodeFrameValue(refsArr, reencoded)) return false;
    rec.rawRefsValue = std::move(reencoded);
    rec.refsJson.clear();
    rec.refsJson.reserve(refsArr.arrayVal.size());
    for (const auto& elem : refsArr.arrayVal) {
        std::string s;
        if (appendFrameValueJson(elem, s)) rec.refsJson.push_back(std::move(s));
    }
    return changed;
}

namespace {

// A new canonical retired ID adds one JSON value, 32 UTF-16 code units and at
// most 34 encoded bytes (a fresh ASCII string). Charge the optional key and
// array once, including the varint growth at 128 entries. A later write must
// leave room in every older Undo state, even one with fewer live records.
AuthorStatus preflightReplay(const FV* before, size_t nextLive, size_t nextRetired,
                             u32& replayLimit, std::string& error, const AuthorUsage* measured = nullptr) {
    if (nextLive > kMaxAuthorRecords || nextRetired > kMaxAuthorRetired) {
        error = "Author record or retired ID limit exceeded";
        return AuthorStatus::LimitExceeded;
    }
    size_t capacity = kMaxAuthorRetired;
    if (before) {
        AuthorUsage used{};
        if (measured) used = *measured;
        else if (!validateAuthorJsonValue(*before, error, &used)) return AuthorStatus::InvalidArgument;
        const auto* records = before->findKey("records");
        const auto* retired = before->findKey("retired");
        const size_t live = records ? records->arrayVal.size() : 0;
        const size_t count = retired ? retired->arrayVal.size() : 0;
        if (count > kMaxAuthorRetired || live > kMaxAuthorRecords) {
            error = "Invalid previous author capacity";
            return AuthorStatus::InvalidArgument;
        }
        const auto spare = [](size_t available, size_t header) {
            return available > header ? available - header : 0u;
        };
        const size_t wire = spare(kMaxAuthorBytes - used.encodedBytes, retired ? 0u : 11u);
        size_t extra = std::min({kMaxAuthorRetired - count,
            spare(kMaxAuthorItems - used.items, retired ? 0u : 1u),
            spare(kMaxAuthorBytes - used.textBytes, retired ? 0u : 14u) / 64u,
            wire / 34u});
        if (count < 128u && count + extra >= 128u && extra * 34u == wire) --extra;
        capacity = live + count + extra;
    }
    const size_t limit = std::min<size_t>(capacity, replayLimit);
    if (nextLive + nextRetired > limit) {
        error = "Author history cannot reserve retired IDs within the envelope limits";
        return AuthorStatus::LimitExceeded;
    }
    // Publish only this inverse's capacity. An older, tighter constraint
    // must expire with the entry that owns it.
    replayLimit = static_cast<u32>(capacity);
    return AuthorStatus::Ok;
}

} // namespace

AuthorEnvelope authorEnvelopeFromValue(const FV& value) {
    AuthorEnvelope env;
    if (const auto* revision = value.findKey("revision")) env.revision = static_cast<u64>(revision->asNumber(0));
    if (const auto* retired = value.findKey("retired"))
        for (const auto& id : retired->arrayVal) env.retired.insert(id.strVal);
    const auto* records = value.findKey("records");
    if (!records) return env;
    if (records->kind == K::Object) {
        // Earlier native maps had no record order. Keep the ID tie-break.
        env.records.reserve(records->objectVal.size());
        for (const auto& [id, data] : records->objectVal) {
            auto& r = env.records[id];
            r.id = id;
            if (const auto* kind = data.findKey("kind")) r.kind = kind->strVal;
            if (const auto* format = data.findKey("format")) r.format = format->strVal;
            const auto* payload = data.findKey("data");
            r.payload = (payload ? payload : data.findKey("source"))->strVal;
        }
        return env;
    }
    env.records.reserve(records->arrayVal.size());
    for (const auto& row : records->arrayVal) {
        const auto& id = row.findKey("id")->strVal;
        auto& r = env.records[id];
        r.id = id;
        r.ordinal = static_cast<u16>(env.records.size() - 1);
        r.revision = static_cast<u64>(row.findKey("revision")->asNumber(0));
        r.name = row.findKey("name")->strVal;
        r.kind = row.findKey("kind")->strVal;
        const auto& refs = *row.findKey("refs");
        hash::encodeFrameValue(refs, r.rawRefsValue);
        r.refsJson.reserve(refs.arrayVal.size());
        for (const auto& ref : refs.arrayVal) {
            std::string text;
            if (appendFrameValueJson(ref, text)) r.refsJson.push_back(std::move(text));
        }
        const auto& payload = *row.findKey("payload");
        if (r.kind == "source") {
            r.format = payload.findKey("language")->strVal;
            r.payload = payload.findKey("text")->strVal;
        } else if (r.kind == "opaque") {
            r.format = payload.findKey("format")->strVal;
            r.payloadVersion = payload.findKey("version")->asNumber(1);
            const auto& data = *payload.findKey("data");
            hash::encodeFrameValue(data, r.rawDataValue);
            if (data.kind == K::String) r.payload = data.strVal;
        } else {
            if (r.kind == "schema") r.format = "json-schema";
            hash::encodeFrameValue(payload, r.rawDataValue);
        }
    }
    return env;
}

FV authorEnvelopeValue(const AuthorEnvelope& env) {
    FV recs{}; recs.kind = K::Array;
    recs.arrayVal.reserve(env.records.size());
    for (const AuthorRecord* r : orderedAuthorRecords(env)) {
        FV refs{};
        readAuthorRefs(*r, refs);
        const auto kind = r->kind == "source" || r->kind == "schema" || r->kind == "binding" ? r->kind : "opaque";
        FV pv{}; pv.kind = K::Object;
        if (kind == "source") {
            const auto& lang = r->format;
            pv.objectVal.emplace_back("language", makeStrFv(lang == "javascript" || lang == "html" ||
                lang == "css" ? lang : "text"));
            pv.objectVal.emplace_back("text", makeStrFv(r->payload));
        } else {
            FV data{};
            if (r->rawDataValue.empty() || !hash::decodeFrameValue(r->rawDataValue, data))
                data = makeStrFv(r->payload);
            if (kind != "opaque" && data.kind == K::Object) pv = std::move(data);
            else pv = opaquePayloadFields(r->format.empty() ? "frame.data" : r->format,
                                          r->payloadVersion > 0 ? r->payloadVersion : 1., std::move(data));
        }
        recs.arrayVal.push_back(authorRecordFields(*r, r->id, kind, std::move(pv), std::move(refs)));
    }
    return authorEnvelopeFields(env, std::move(recs));
}

AuthorStatus validateAuthorCapacity(const AuthorEnvelope& envelope, std::string& error) {
    if (envelope.records.size() > kMaxAuthorRecords || envelope.retired.size() > kMaxAuthorRetired ||
        envelope.revision >= static_cast<u64>(kMaxSafeInt)) {
        error = "Author envelope capacity exceeded";
        return AuthorStatus::LimitExceeded;
    }
    return validateAuthorJsonValue(authorEnvelopeValue(envelope), error)
        ? AuthorStatus::Ok : AuthorStatus::LimitExceeded;
}

AuthorStatus preflightAuthorTransition(const AuthorEnvelope& before, const AuthorEnvelope& after,
                                       std::string& error, u32& replayLimit) {
    for (const auto& id : before.retired) {
        if (!after.retired.contains(id)) {
            error = "Author transition would discard a retired ID";
            return AuthorStatus::Conflict;
        }
    }
    for (const auto& [id, _] : before.records) {
        if (!after.records.contains(id) && !after.retired.contains(id)) {
            error = "Author transition would discard a reserved ID";
            return AuthorStatus::Conflict;
        }
    }
    for (const auto& [id, _] : after.records) {
        if (after.retired.contains(id)) {
            error = "Author transition would reuse a retired ID";
            return AuthorStatus::Conflict;
        }
    }
    if (auto status = validateAuthorCapacity(after, error); status != AuthorStatus::Ok) return status;
    const auto prior = authorEnvelopeValue(before);
    return preflightReplay(&prior, after.records.size(), after.retired.size(), replayLimit, error);
}

AuthorStatus preflightAuthorLedger(const AuthorDataStore& store, Guid128 owner, const AuthorEnvelope* replacement,
                                   std::span<const AuthorEnvelope* const> addedOwners, std::string& error) {
    size_t owners = store.reservedOwners(), ids = store.reservedIds();
    const auto add = [&](const AuthorEnvelope& env) {
        if (env.records.size() > kMaxAuthorRecords || env.retired.size() > kMaxAuthorRetired) {
            error = "Author identity reservation owner limit";
            return false;
        }
        owners += env.identityCount() != 0;
        ids += env.identityCount();
        if (!AuthorDataStore::withinLedgerLimits(owners, ids)) {
            error = "Author identity reservation document limit";
            return false;
        }
        return true;
    };
    if (replacement) {
        const size_t prior = store.reservedIds(owner);
        if (prior > replacement->identityCount()) {
            error = "Author transition would discard reserved IDs";
            return AuthorStatus::Conflict;
        }
        owners -= prior != 0;
        ids -= prior;
        if (!add(*replacement)) return AuthorStatus::LimitExceeded;
    }
    for (const auto* env : addedOwners) {
        if (env && !add(*env)) return AuthorStatus::LimitExceeded;
    }
    if (!AuthorDataStore::withinLedgerLimits(owners, ids)) {
        error = "Author identity reservation document limit";
        return AuthorStatus::LimitExceeded;
    }
    return AuthorStatus::Ok;
}

void exchangeAuthorHistory(AuthorDataStore& store, Guid128 owner, AuthorEnvelope& restored) {
    if (const auto* current = store.find(owner)) {
        for (const auto& id : current->retired)
            if (!restored.records.contains(id)) restored.retired.insert(id);
        for (const auto& [id, _] : current->records)
            if (!restored.records.contains(id)) restored.retired.insert(id);
    }
    store.exchangeEnvelope(owner, restored);
}

void restoreAuthorHistory(AuthorDataStore& store, Guid128 owner, AuthorEnvelope restored) {
    exchangeAuthorHistory(store, owner, restored);
}

AuthorStatus mergeAuthorEnvelopes(FV* current,
                                  FV* incoming,
                                  const StringMap& ownerMap,
                                  const StringMap& rootMap,
                                  bool& outHasEnvelope,
                                  FV& out,
                                  std::string& outError,
                                  u32& replayLimit, bool nativeHash) {
    outHasEnvelope = false;
    out = FV{};
    const bool hasCur = current && current->kind != K::Null && current->kind != K::Undefined;
    AuthorUsage usage{};
    const auto valid = [&](const FV& input, AuthorUsage* measure) {
        return validateAuthorJsonValue(input, outError, measure) &&
               validateEnvelopeCore(input, outError, nativeHash) && input.findKey("records")->kind == K::Array;
    };
    if (hasCur && !valid(*current, &usage)) return AuthorStatus::InvalidArgument;
    const bool hasInput = incoming && incoming->kind != K::Null && incoming->kind != K::Undefined;
    if (hasInput && !valid(*incoming, nullptr)) return AuthorStatus::InvalidArgument;
    auto* incRecs = hasInput ? incoming->findKeyMut("records") : nullptr;
    if (!incRecs || incRecs->arrayVal.empty()) {
        if (hasCur) {
            outHasEnvelope = true;
            out = std::move(*current);
        }
        return AuthorStatus::Ok;
    }
    auto* active = hasCur ? current->findKeyMut("records") : nullptr;
    auto* retired = hasCur ? current->findKeyMut("retired") : nullptr;
    const size_t nextLive = (active ? active->arrayVal.size() : 0) + incRecs->arrayVal.size();
    const auto status = preflightReplay(hasCur ? current : nullptr, nextLive,
                                        retired ? retired->arrayVal.size() : 0, replayLimit, outError, &usage);
    if (status != AuthorStatus::Ok) return status;

    u64 curRev = 0u;
    if (hasCur) asSafeNonNegInt(*current->findKey("revision"), curRev);
    FV combinedRecs{};
    combinedRecs.kind = K::Array;
    if (active) combinedRecs.arrayVal = std::move(active->arrayVal);
    combinedRecs.arrayVal.reserve(nextLive);
    for (auto& rec : incRecs->arrayVal) {
        auto* id = rec.findKeyMut("id");
        remapAuthorRefsArray(*rec.findKeyMut("refs"), ownerMap, rootMap, true);
        if (const std::string* mapped = findStringMap(rootMap, id->strVal)) id->strVal = *mapped;
        combinedRecs.arrayVal.push_back(std::move(rec));
    }
    orderAuthorRecordFields(combinedRecs);
    FV merged = envelopeFields(1u, curRev + 1u, std::move(combinedRecs), retired ? std::move(*retired) : FV{});
    if (!validateAuthorJsonValue(merged, outError)) return AuthorStatus::LimitExceeded;
    if (!validateEnvelopeCore(merged, outError, nativeHash)) return AuthorStatus::InvalidArgument;
    outHasEnvelope = true;
    out = std::move(merged);
    return AuthorStatus::Ok;
}

bool computeAuthorClosure(const FV& root,
                          std::span<const FV> objectEnvelopes,
                          bool& outHasClosure,
                          FV& outClosure,
                          std::string& outError) {
    outHasClosure = false;
    outClosure = FV{};
    if (root.kind == K::Null || root.kind == K::Undefined) return true;
    if (!validateAuthorEnvelope(root, outError)) return false;
    const FV* rootRecs = root.findKey("records");
    const FV* retired = root.findKey("retired");
    if (rootRecs->arrayVal.empty() && (!retired || retired->arrayVal.empty())) return true;

    std::vector<std::pair<std::string_view, const FV*>> byId;
    byId.reserve(rootRecs->arrayVal.size());
    for (const auto& r : rootRecs->arrayVal) {
        byId.emplace_back(r.findKey("id")->strVal, &r);
    }
    heapSort(byId, [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<std::string_view> keep;
    std::vector<const FV*> stack;
    std::vector<std::string_view> tombstones, mentioned;
    if (retired) {
        for (const auto& id : retired->arrayVal) tombstones.push_back(id.strVal);
        heapSort(tombstones, [](auto a, auto b) { return a < b; });
    }
    auto visitRecord = [&](const FV& r) {
        const FV* refs = r.findKey("refs");
        if (!refs || refs->kind != K::Array) return;
        for (const auto& ref : refs->arrayVal) {
            const auto* target = authorRefTarget(ref).rootRecord;
            if (!target) continue;
            const std::string_view id = *target;
            const auto it = std::lower_bound(byId.begin(), byId.end(), id,
                                             [](const auto& e, std::string_view k) { return e.first < k; });
            if (it == byId.end() || it->first != id) {
                if (keep.empty() && std::binary_search(tombstones.begin(), tombstones.end(), id)) {
                    const auto p = std::lower_bound(mentioned.begin(), mentioned.end(), id);
                    if (p == mentioned.end() || *p != id) mentioned.insert(p, id);
                }
                continue;
            }
            const auto kp = std::lower_bound(keep.begin(), keep.end(), it->first);
            if (kp == keep.end() || *kp != it->first) {
                keep.insert(kp, it->first);
                stack.push_back(it->second);
            }
        }
    };
    for (const auto& objEnv : objectEnvelopes) {
        const FV* recs = objEnv.findKey("records");
        if (!recs || recs->kind != K::Array) continue;
        for (const auto& r : recs->arrayVal) visitRecord(r);
    }
    while (!stack.empty()) {
        const FV* cur = stack.back();
        stack.pop_back();
        visitRecord(*cur);
    }
    if (keep.empty() && mentioned.empty()) return true;
    // A live closure carries its root namespace. A retired-only selection must
    // protect referenced addresses without exporting unrelated reservations.
    outClosure.kind = K::Object;
    for (const auto& [key, value] : root.objectVal) {
        if (key != "records" && (key != "retired" || !keep.empty())) {
            outClosure.objectVal.emplace_back(key, value);
            continue;
        }
        const auto& selected = key == "records" ? keep : mentioned;
        FV filtered{};
        filtered.kind = K::Array;
        filtered.arrayVal.reserve(selected.size());
        for (const auto& item : value.arrayVal) {
            const auto& id = key == "records" ? item.findKey("id")->strVal : item.strVal;
            if (std::binary_search(selected.begin(), selected.end(), std::string_view(id))) filtered.arrayVal.push_back(item);
        }
        outClosure.objectVal.emplace_back(key, std::move(filtered));
    }
    outHasClosure = true;
    return true;
}

std::vector<std::string> computeAuthorClosureIds(const AuthorEnvelope& root,
                                                 std::span<const AuthorEnvelope* const> objectEnvelopes) {
    if (root.records.empty()) return {};
    std::vector<std::string_view> keep;
    std::vector<std::string_view> stack;
    auto visitRecord = [&](const AuthorRecord& r) {
        FV refsVal{};
        if (!readAuthorRefs(r, refsVal)) return;
        for (const auto& ref : refsVal.arrayVal) {
            const auto* id = authorRefTarget(ref).rootRecord;
            if (!id) continue;
            const auto rit = root.records.find(*id);
            if (rit == root.records.end()) continue;
            const std::string_view key = rit->first;
            const auto kp = std::lower_bound(keep.begin(), keep.end(), key);
            if (kp == keep.end() || *kp != key) {
                keep.insert(kp, key);
                stack.push_back(key);
            }
        }
    };
    for (const AuthorEnvelope* env : objectEnvelopes) {
        if (!env) continue;
        for (const auto& [_, rec] : env->records) visitRecord(rec);
    }
    while (!stack.empty()) {
        const std::string_view curId = stack.back();
        stack.pop_back();
        if (const auto it = root.records.find(std::string(curId)); it != root.records.end()) {
            visitRecord(it->second);
        }
    }
    std::vector<std::string> ordered;
    ordered.reserve(keep.size());
    for (std::string_view k : keep) ordered.emplace_back(k);
    return ordered;
}

AuthorReplacePlan planAuthorReplace(const FV& previousEnvelope,
                                    const std::vector<std::string>& allocatedIds,
                                    std::string_view currentEpoch,
                                    std::string_view expectedEpoch,
                                    u64 expectedRevision,
                                    FV incomingRecords,
                                    u32 replayLimit) {
    AuthorReplacePlan plan{};
    if (currentEpoch != expectedEpoch) {
        plan.status = AuthorStatus::Conflict;
        plan.error = "Author data changed; read current revision";
        return plan;
    }
    u64 prevRev = 0u;
    if (const FV* rv = previousEnvelope.findKey("revision")) {
        asSafeNonNegInt(*rv, prevRev);
    }
    if (prevRev != expectedRevision) {
        plan.status = AuthorStatus::Conflict;
        plan.error = "Author data changed; read current revision";
        return plan;
    }
    if (incomingRecords.kind != K::Array || incomingRecords.arrayVal.size() > kMaxAuthorRecords) {
        plan.status = AuthorStatus::InvalidArgument;
        plan.error = "records must be an array of at most 512 records";
        return plan;
    }
    orderAuthorRecordFields(incomingRecords);
    if (!validateAuthorJsonValue(incomingRecords, plan.error)) {
        plan.status = AuthorStatus::InvalidArgument;
        return plan;
    }

    std::vector<std::pair<std::string_view, const FV*>> oldMap;
    if (const FV* oldRecs = previousEnvelope.findKey("records"); oldRecs && oldRecs->kind == K::Array) {
        oldMap.reserve(oldRecs->arrayVal.size());
        for (const auto& r : oldRecs->arrayVal) {
            if (const FV* id = r.findKey("id"); id && id->kind == K::String) {
                oldMap.emplace_back(id->strVal, &r);
            }
        }
        heapSort(oldMap, [](const auto& a, const auto& b) { return a.first < b.first; });
    }
    auto findOld = [&](std::string_view k) -> const FV* {
        const auto it = std::lower_bound(oldMap.begin(), oldMap.end(), k,
                                         [](const auto& e, std::string_view key) { return e.first < key; });
        return (it != oldMap.end() && it->first == k) ? it->second : nullptr;
    };

    std::vector<std::string_view> retiredBefore;
    if (const FV* oldRet = previousEnvelope.findKey("retired"); oldRet && oldRet->kind == K::Array) {
        retiredBefore.reserve(oldRet->arrayVal.size() + allocatedIds.size());
        for (const auto& item : oldRet->arrayVal) {
            if (item.kind == K::String) retiredBefore.push_back(item.strVal);
        }
    } else {
        retiredBefore.reserve(allocatedIds.size());
    }
    for (const auto& id : allocatedIds) {
        if (!findOld(id)) retiredBefore.push_back(id);
    }
    heapSort(retiredBefore, [](std::string_view a, std::string_view b) { return a < b; });
    retiredBefore.erase(std::unique(retiredBefore.begin(), retiredBefore.end()), retiredBefore.end());

    std::vector<std::string_view> activeIds;
    activeIds.reserve(incomingRecords.arrayVal.size());
    bool anyDiff = (incomingRecords.arrayVal.size() != oldMap.size());
    for (const auto& rec : incomingRecords.arrayVal) {
        if (!validateRecordCore(rec, plan.error)) {
            plan.status = AuthorStatus::InvalidArgument;
            return plan;
        }
        const std::string_view rid = rec.findKey("id")->strVal;
        const auto apos = std::lower_bound(activeIds.begin(), activeIds.end(), rid);
        if (apos != activeIds.end() && *apos == rid) {
            plan.status = AuthorStatus::InvalidArgument;
            plan.error = "Duplicate author record ID";
            return plan;
        }
        activeIds.insert(apos, rid);
        const FV* oldRec = findOld(rid);
        const bool isNew = (oldRec == nullptr);
        const bool isRetired = std::binary_search(retiredBefore.begin(), retiredBefore.end(), rid);
        u64 recRev = 0u;
        asSafeNonNegInt(*rec.findKey("revision"), recRev);
        u64 prevRecRev = 0u;
        if (!isNew) asSafeNonNegInt(*oldRec->findKey("revision"), prevRecRev);
        const bool same = !isNew && sameRecordIgnoringRevision(*oldRec, rec);
        const auto step = author_rules::validateCasRecordStep(isNew, isRetired, same, prevRecRev, recRev);
        if (step == author_rules::CasStatus::NewRecordRevNonZero) {
            plan.status = AuthorStatus::InvalidArgument;
            plan.error = "New record revision must be zero";
            return plan;
        }
        if (step == author_rules::CasStatus::RetiredIdConflict) {
            plan.status = AuthorStatus::Conflict;
            plan.error = "Author record identity was retired; use a fresh ID";
            return plan;
        }
        if (step != author_rules::CasStatus::Ok) {
            plan.status = AuthorStatus::Conflict;
            plan.error = "Record revision must advance exactly once";
            return plan;
        }
        if (!same) anyDiff = true;
    }

    if (!anyDiff && retiredBefore.size() <= kMaxAuthorRetired) return plan;
    auto retiredAfter = std::move(retiredBefore);
    const size_t previousCount = retiredAfter.size();
    for (const auto& [oldId, _] : oldMap) {
        if (!std::binary_search(activeIds.begin(), activeIds.end(), oldId)) {
            retiredAfter.push_back(oldId);
        }
    }
    if (retiredAfter.size() != previousCount) {
        heapSort(retiredAfter, [](std::string_view a, std::string_view b) { return a < b; });
        retiredAfter.erase(std::unique(retiredAfter.begin(), retiredAfter.end()), retiredAfter.end());
    }

    const auto envCas = author_rules::validateCasEnvelope(0u, 0u, prevRev, expectedRevision,
                                                          incomingRecords.arrayVal.size(), retiredAfter.size());
    if (envCas == author_rules::CasStatus::EnvelopeRevConflict) {
        plan.status = AuthorStatus::Conflict;
        plan.error = "Author data changed; read current revision";
        return plan;
    }
    if (envCas == author_rules::CasStatus::RecordLimitExceeded) {
        plan.status = AuthorStatus::InvalidArgument;
        plan.error = "Invalid author data envelope";
        return plan;
    }
    if (envCas == author_rules::CasStatus::RetiredLimitExceeded) {
        plan.status = AuthorStatus::LimitExceeded;
        plan.error = "Invalid retired author IDs";
        return plan;
    }

    plan.replayLimit = replayLimit;
    plan.status = preflightReplay(&previousEnvelope, activeIds.size(), retiredAfter.size(),
                                  plan.replayLimit, plan.error);
    if (plan.status != AuthorStatus::Ok) return plan;
    FV retArr{};
    if (!retiredAfter.empty()) {
        retArr.kind = K::Array;
        retArr.arrayVal.reserve(retiredAfter.size());
        for (std::string_view id : retiredAfter) retArr.arrayVal.push_back(makeStrFv(std::string(id)));
    }
    FV nextEnv = envelopeFields(1u, prevRev + 1u, std::move(incomingRecords), std::move(retArr));
    if (!validateAuthorEnvelope(nextEnv, plan.error)) {
        plan.status = AuthorStatus::InvalidArgument;
        return plan;
    }
    plan.changed = true;
    plan.nextEnvelope = std::move(nextEnv);
    return plan;
}

std::string_view classifyReferenceStatus(bool unresolved,
                                         bool ownerIsScene,
                                         bool ownerMissing,
                                         bool ownerAmbiguous,
                                         std::string_view refKind,
                                         bool recordPresent,
                                         std::string_view fieldAvailability) {
    if (unresolved) return "unresolved-reference";
    if (ownerIsScene) return recordPresent ? "available" : "missing-record";
    if (ownerAmbiguous) return "ambiguous-owner";
    if (ownerMissing) return "missing-owner";
    if (refKind == "object") return "available";
    if (refKind == "record") return recordPresent ? "available" : "missing-record";
    return fieldAvailability;
}

} // namespace frame::editor::author

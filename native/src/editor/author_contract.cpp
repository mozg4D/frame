#include "core/protocol_json.hpp"
#include "editor/author_contract.hpp"
#include "editor/command_reply.hpp"
#include <charconv>

#include "core/pure_math.hpp"
#include "editor/fields_contract.hpp"
#include "scene/scene_data.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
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
            fmt->strVal.empty() || !fields::utf16LengthUtf8(fmt->strVal) ||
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
        !fields::utf16LengthUtf8(name->strVal) ||
        !refs || refs->kind != K::Array) {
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
        if (retired->kind != K::Array) {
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
            seenRet.push_back(item.strVal);
        }
        // Keep wire order. Sort only the views when the IDs arrive unsorted.
        if (!std::is_sorted(seenRet.begin(), seenRet.end())) std::sort(seenRet.begin(), seenRet.end());
        if (std::adjacent_find(seenRet.begin(), seenRet.end()) != seenRet.end()) {
            outError = "Invalid retired author IDs";
            return false;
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

bool appendFrameValueJson(const FV& value, std::string& out, bool preserveNegativeZero, const reply::Data* data) {
    return protocol::appendJson(value, out, preserveNegativeZero, -1, data);
}

bool sameFrameValue(const FV& lhs, const FV& rhs) {
    struct Pair { const FV* a; const FV* b; size_t next; };
    std::vector<Pair> stack;
    auto compare = [&](const FV& a, const FV& b) {
        if (a.kind != b.kind) {
            if (!a.isNumber() || !b.isNumber()) return false;
            const i64 i = a.kind == K::Int ? a.intVal : b.intVal;
            const f64 d = a.kind == K::Double ? a.dblVal : b.dblVal;
            return isSafeIntDouble(d) && static_cast<i64>(d) == i;
        }
        switch (a.kind) {
        case K::Int: return a.intVal == b.intVal;
        case K::Double: return a.dblVal == b.dblVal;
        case K::Bool: return a.boolVal == b.boolVal;
        case K::String: return a.strVal == b.strVal;
        case K::TypedBytes:
            return a.typedVal.arrayKind == b.typedVal.arrayKind && a.typedVal.bytes == b.typedVal.bytes;
        case K::Array:
        case K::Object:
            if (a.arrayVal.size() != b.arrayVal.size() || a.objectVal.size() != b.objectVal.size()) return false;
            stack.push_back({&a, &b, 0});
            break;
        default: break;
        }
        return true;
    };
    if (!compare(lhs, rhs)) return false;
    while (!stack.empty()) {
        auto& [a,b,next] = stack.back();
        const size_t i = next++;
        if (i < a->arrayVal.size()) {
            if (!compare(a->arrayVal[i], b->arrayVal[i])) return false;
        } else if (i < a->objectVal.size()) {
            const auto& [key, value] = a->objectVal[i];
            const auto* other = b->objectVal[i].first == key ? &b->objectVal[i].second : b->findKey(key);
            if (!other || !compare(value, *other)) return false;
        } else stack.pop_back();
    }
    return true;
}

bool sameEncodedFrameValue(std::span<const u8> a, std::span<const u8> b) {
    if (a.size() == b.size() && (a.empty() || std::equal(a.begin(), a.end(), b.begin()))) return true;
    if (a.empty() || b.empty()) return false;
    FV va{}, vb{};
    if (!hash::decodeFrameValue(a, va) || !hash::decodeFrameValue(b, vb)) return false;
    return sameFrameValue(va, vb);
}

bool validateAuthorJsonValue(const FV& value, std::string& outError) {
    std::vector<const FV*> pending{&value};
    while (!pending.empty()) {
        const auto& v = *pending.back();
        pending.pop_back();
        switch (v.kind) {
        case K::Null:
        case K::Bool:
            break;
        case K::Int:
            if (v.intVal < -kMaxSafeInt || v.intVal > kMaxSafeInt) {
                outError = "Author data requires finite safe numbers";
                return false;
            }
            break;
        case K::Double:
            if (!std::isfinite(v.dblVal)) {
                outError = "Author data requires finite numbers";
                return false;
            }
            break;
        case K::String: {
            const auto len = fields::utf16LengthUtf8(v.strVal);
            if (!len) {
                outError = "Author data requires well-formed Unicode";
                return false;
            }
            break;
        }
        case K::Array:
            for (const auto& elem : v.arrayVal) {
                pending.push_back(&elem);
            }
            break;
        case K::Object: {
            const size_t sz = v.objectVal.size();
            if (sz <= 16u) {
                for (size_t i = 0u; i < sz; ++i) {
                    const std::string_view key = v.objectVal[i].first;
                    const auto len = fields::utf16LengthUtf8(key);
                    if (!len || author_rules::isForbiddenPropertyKey(key)) {
                        outError = "Invalid author data key";
                        return false;
                    }
                    for (size_t j = 0u; j < i; ++j) {
                        if (v.objectVal[j].first == key) {
                            outError = "Invalid author data key";
                            return false;
                        }
                    }
                    pending.push_back(&v.objectVal[i].second);
                }
                break;
            }
            std::vector<std::string_view> keys;
            keys.reserve(sz);
            for (const auto& [key, child] : v.objectVal) {
                const auto len = fields::utf16LengthUtf8(key);
                if (!len || author_rules::isForbiddenPropertyKey(key)) {
                    outError = "Invalid author data key";
                    return false;
                }
                keys.push_back(key);
                pending.push_back(&child);
            }
            heapSort(keys, [](std::string_view a, std::string_view b) { return a < b; });
            for (size_t i = 1u; i < keys.size(); ++i) {
                if (keys[i - 1u] == keys[i]) {
                    outError = "Invalid author data key";
                    return false;
                }
            }
            break;
        }
        default:
            outError = "Author data requires plain JSON values";
            return false;
        }
    }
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

std::vector<const AuthorRecord*> orderedAuthorRecords(const AuthorEnvelope& envelope) {
    std::vector<const AuthorRecord*> order;
    order.reserve(envelope.records.size());
    for (auto& [_, record] : envelope.records) order.push_back(&record);
    heapSort(order, [](const auto* a, const auto* b) {
        if (a->ordinal != b->ordinal) return a->ordinal < b->ordinal;
        return a->id < b->id;
    });
    return order;
}

FV authorEnvelopeFields(const AuthorEnvelope& envelope, FV records) {
    FV retired;
    if (!envelope.retired.empty()) {
        retired.kind = K::Array;
        retired.arrayVal.reserve(envelope.retired.size());
        std::unordered_set<std::string_view> emitted;
        emitted.reserve(envelope.retired.size());
        for (const auto& id : envelope.retiredOrder) {
            if (envelope.retired.contains(id) && emitted.insert(id).second) {
                retired.arrayVal.push_back(makeStrFv(id));
            }
        }
        if (emitted.size() < envelope.retired.size()) {
            std::vector<std::string_view> extra;
            extra.reserve(envelope.retired.size() - emitted.size());
            for (const auto& id : envelope.retired) {
                if (!emitted.contains(id)) extra.push_back(id);
            }
            heapSort(extra, [](auto a, auto b) { return a < b; });
            for (auto id : extra) retired.arrayVal.push_back(makeStrFv(std::string(id)));
        }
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
        // Legacy native records can contain plain object GUIDs.
        if (ref.kind == K::String) {
            if (const auto* mapped = findStringMap(ownerMap, ref.strVal); mapped && ref.strVal != *mapped) {
                ref.strVal = *mapped;
                changed = true;
            }
            continue;
        }
        if (ref.kind != K::Object) continue;
        FV* owner = ref.findKeyMut("owner");
        if (!owner || owner->kind != K::String) continue;
        if (owner->strVal == "scene") {
            // In a linked file the scene itself becomes an object namespace.
            // Resolve IDs in the original scope before leaving this branch.
            if (const auto* scoped = findStringMap(ownerMap, "scene")) {
                owner->strVal = *scoped;
                changed = true;
            }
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
    if (!rec.rawRefsValue.empty())
        return hash::decodeFrameValue(rec.rawRefsValue, refs) && refs.kind == K::Array;
    refs = FV{};
    refs.kind = K::Array;
    return true;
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

AuthorStatus remapStoredAuthorEnvelope(AuthorEnvelope& env, const StringMap& ownerMap,
                                        const StringMap& rootMap, bool hasRootMap, std::string& error) {
    for (auto& [_, rec] : env.records) {
        if (rec.rawRefsValue.empty()) continue;
        FV refs;
        if (!readAuthorRefs(rec, refs)) {
            error = "Invalid stored author references";
            return AuthorStatus::InvalidArgument;
        }
        const bool changed = remapAuthorRefsArray(refs, ownerMap, rootMap, hasRootMap);
        if (changed && !hash::encodeFrameValue(refs, rec.rawRefsValue)) {
            error = "Cannot encode stored author references";
            return AuthorStatus::InvalidArgument;
        }
    }
    return validateAuthorCapacity(env, error);
}

AuthorEnvelope authorEnvelopeFromValue(const FV& value) {
    AuthorEnvelope env;
    if (const auto* revision = value.findKey("revision")) env.revision = static_cast<u64>(revision->asNumber(0));
    if (const auto* retired = value.findKey("retired")) {
        env.retiredOrder.reserve(retired->arrayVal.size());
        for (const auto& id : retired->arrayVal) {
            if (env.retired.insert(id.strVal).second) env.retiredOrder.push_back(id.strVal);
        }
    }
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
        r.ordinal = env.records.size() - 1;
        r.revision = static_cast<u64>(row.findKey("revision")->asNumber(0));
        r.name = row.findKey("name")->strVal;
        r.kind = row.findKey("kind")->strVal;
        const auto& refs = *row.findKey("refs");
        if (!refs.arrayVal.empty()) hash::encodeFrameValue(refs, r.rawRefsValue);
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
    if (envelope.revision >= static_cast<u64>(kMaxSafeInt)) {
        error = "Author envelope capacity exceeded";
        return AuthorStatus::LimitExceeded;
    }
    return validateAuthorJsonValue(authorEnvelopeValue(envelope), error)
        ? AuthorStatus::Ok : AuthorStatus::LimitExceeded;
}

AuthorStatus preflightAuthorTransition(const AuthorEnvelope& before, const AuthorEnvelope& after,
                                       std::string& error) {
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
    return validateAuthorCapacity(after, error);
}

AuthorStatus preflightAuthorLedger(const AuthorDataStore& store, Guid128 owner, const AuthorEnvelope* replacement,
                                   std::span<const AuthorEnvelope* const> addedOwners, std::string& error) {
    using Ledger = author_rules::ReservationLedger;
    auto plan = store.reservations();
    const auto add = [&](size_t prior, const AuthorEnvelope& env) {
        return plan.admit(prior, env.identityCount());
    };
    auto status = replacement ? add(store.reservedIds(owner), *replacement) : Ledger::Status::Ok;
    for (const auto* env : addedOwners) {
        if (status != Ledger::Status::Ok) break;
        if (env) status = add(0, *env);
    }
    if (status == Ledger::Status::Ok) return AuthorStatus::Ok;
    error = Ledger::message(status);
    return status == Ledger::Status::Conflict ? AuthorStatus::Conflict : AuthorStatus::LimitExceeded;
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

AuthorStatus unionHistoryEnvelope(const FV* targetFv,
                                  const FV* currentFv,
                                  std::span<const std::string_view> allocatedIds,
                                  bool& outHasEnvelope,
                                  FV& outEnvelope,
                                  std::string& outError) {
    outHasEnvelope = false;
    outEnvelope = FV{};
    outError.clear();
    const bool hasTarget  = targetFv && targetFv->kind != K::Null && targetFv->kind != K::Undefined;
    const bool hasCurrent = currentFv && currentFv->kind != K::Null && currentFv->kind != K::Undefined;
    if (hasTarget && !validateAuthorEnvelope(*targetFv, outError)) return AuthorStatus::InvalidArgument;
    if (hasCurrent && !validateAuthorEnvelope(*currentFv, outError)) return AuthorStatus::InvalidArgument;

    std::vector<std::string_view> liveIds;
    if (hasTarget) {
        if (const FV* recs = targetFv->findKey("records"); recs && recs->kind == K::Array) {
            liveIds.reserve(recs->arrayVal.size());
            for (const auto& r : recs->arrayVal) {
                if (const FV* id = r.findKey("id"); id && id->kind == K::String) {
                    liveIds.push_back(id->strVal);
                }
            }
            heapSort(liveIds, [](std::string_view a, std::string_view b) { return a < b; });
        }
    }

    std::vector<std::string_view> retired;
    auto addRetired = [&](std::string_view id) {
        if (id.empty()) return;
        if (!std::binary_search(liveIds.begin(), liveIds.end(), id)) {
            retired.push_back(id);
        }
    };
    for (std::string_view id : allocatedIds) addRetired(id);
    if (hasTarget) {
        if (const FV* ret = targetFv->findKey("retired"); ret && ret->kind == K::Array) {
            for (const auto& r : ret->arrayVal) if (r.kind == K::String) addRetired(r.strVal);
        }
    }
    if (hasCurrent) {
        if (const FV* ret = currentFv->findKey("retired"); ret && ret->kind == K::Array) {
            for (const auto& r : ret->arrayVal) if (r.kind == K::String) addRetired(r.strVal);
        }
        if (const FV* recs = currentFv->findKey("records"); recs && recs->kind == K::Array) {
            for (const auto& r : recs->arrayVal) {
                if (const FV* id = r.findKey("id"); id && id->kind == K::String) addRetired(id->strVal);
            }
        }
    }
    heapSort(retired, [](std::string_view a, std::string_view b) { return a < b; });
    retired.erase(std::unique(retired.begin(), retired.end()), retired.end());

    if (!hasTarget && retired.empty()) return AuthorStatus::Ok;

    u64 rev = 0u;
    FV recs{};
    recs.kind = K::Array;
    if (hasTarget) {
        if (const FV* rv = targetFv->findKey("revision")) asSafeNonNegInt(*rv, rev);
        if (const FV* tr = targetFv->findKey("records"); tr && tr->kind == K::Array) recs = *tr;
    }
    FV retArr{};
    if (!retired.empty()) {
        retArr.kind = K::Array;
        retArr.arrayVal.reserve(retired.size());
        for (std::string_view id : retired) retArr.arrayVal.push_back(makeStrFv(std::string(id)));
    }
    FV next = envelopeFields(1u, rev, std::move(recs), std::move(retArr));
    if (!validateAuthorJsonValue(next, outError)) return AuthorStatus::LimitExceeded;
    if (!validateEnvelopeCore(next, outError)) return AuthorStatus::InvalidArgument;
    outHasEnvelope = true;
    outEnvelope = std::move(next);
    return AuthorStatus::Ok;
}

AuthorStatus mergeAuthorEnvelopes(FV* current,
                                  FV* incoming,
                                  const StringMap& ownerMap,
                                  const StringMap& rootMap,
                                  bool& outHasEnvelope,
                                  FV& out,
                                  std::string& outError,
                                  bool nativeHash) {
    outHasEnvelope = false;
    out = FV{};
    const bool hasCur = current && current->kind != K::Null && current->kind != K::Undefined;
    const auto valid = [&](const FV& input) {
        return validateAuthorJsonValue(input, outError) &&
               validateEnvelopeCore(input, outError, nativeHash) && input.findKey("records")->kind == K::Array;
    };
    if (hasCur && !valid(*current)) return AuthorStatus::InvalidArgument;
    const bool hasInput = incoming && incoming->kind != K::Null && incoming->kind != K::Undefined;
    if (hasInput && !valid(*incoming)) return AuthorStatus::InvalidArgument;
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

AuthorClosure::AuthorClosure(const AuthorEnvelope* root, OwnerSink owner)
    : root_(root), owner_(std::move(owner)) {
    if (!root) return;
    ids_.reserve(root->records.size() + root->retired.size());
    for (const auto& [id, record] : root->records) ids_.push_back({id, &record});
    for (const auto& id : root->retired) ids_.push_back({id});
    sortIds();
}

void AuthorClosure::sortIds() {
    heapSort(ids_, [](const auto& a, const auto& b) { return a.id < b.id; });
}

size_t AuthorClosure::lookup(std::string_view id) const {
    const auto it = std::lower_bound(ids_.begin(), ids_.end(), id,
                                     [](const auto& e, auto key) { return e.id < key; });
    return it == ids_.end() || it->id != id ? ids_.size() : static_cast<size_t>(it - ids_.begin());
}

void AuthorClosure::follow(const FV& refs) {
    const auto visit = [&](const FV& links) {
        for (const auto& ref : links.arrayVal) {
            const auto target = authorRefTarget(ref);
            if (!target.rootRecord) {
                if (owner_ && !target.owner.empty()) owner_(target.owner);
                continue;
            }
            const auto i = lookup(*target.rootRecord);
            if (i == ids_.size() || ids_[i].marked) continue;
            auto& entry = ids_[i];
            entry.marked = true;
            if (entry.record || entry.stored) {
                pending_.push_back(i);
                ++live_;
            } else ++retired_;
        }
    };
    visit(refs);
    while (!pending_.empty()) {
        const auto& row = ids_[pending_.back()];
        pending_.pop_back();
        if (row.record) visit(*row.record->findKey("refs"));
        else {
            FV links{};
            if (readAuthorRefs(*row.stored, links)) visit(links);
        }
    }
}

void AuthorClosure::include(const AuthorEnvelope& object) {
    for (const auto& [_, record] : object.records) {
        FV links{};
        if (readAuthorRefs(record, links)) follow(links);
    }
}

AuthorEnvelope AuthorClosure::selected() const {
    AuthorEnvelope output;
    if (!root_ || (!live_ && !retired_)) return output;
    output.version = root_->version;
    output.revision = root_->revision;
    output.records.reserve(live_);
    // A live closure carries its root namespace. A retired-only selection
    // protects referenced addresses without unrelated reservations.
    if (live_) output.retired = root_->retired;
    for (const auto& e : ids_) {
        if (!e.marked) continue;
        if (e.stored) output.records.emplace(e.id, *e.stored);
        else if (!live_) output.retired.emplace(e.id);
    }
    return output;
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
    const auto& records = root.findKey("records")->arrayVal;
    const auto* retired = root.findKey("retired");
    AuthorClosure graph(nullptr);
    graph.ids_.reserve(records.size() + (retired ? retired->arrayVal.size() : 0));
    for (const auto& r : records) graph.ids_.push_back({r.findKey("id")->strVal, nullptr, &r});
    if (retired) for (const auto& id : retired->arrayVal) graph.ids_.push_back({id.strVal});
    if (graph.ids_.empty()) return true;
    graph.sortIds();
    for (const auto& object : objectEnvelopes) {
        if (const auto* rows = object.findKey("records")) for (const auto& row : rows->arrayVal)
            if (const auto* links = row.findKey("refs")) graph.follow(*links);
    }
    if (!graph.live_ && !graph.retired_) return true;
    outClosure.kind = K::Object;
    for (const auto& [key, value] : root.objectVal) {
        if (key != "records" && (key != "retired" || graph.live_)) {
            outClosure.objectVal.emplace_back(key, value);
            continue;
        }
        FV filtered{};
        filtered.kind = K::Array;
        filtered.arrayVal.reserve(key == "records" ? graph.live_ : graph.retired_);
        for (const auto& item : value.arrayVal) {
            const auto& id = key == "records" ? item.findKey("id")->strVal : item.strVal;
            const auto i = graph.lookup(id);
            if (i < graph.ids_.size() && graph.ids_[i].marked) filtered.arrayVal.push_back(item);
        }
        outClosure.objectVal.emplace_back(key, std::move(filtered));
    }
    outHasClosure = true;
    return true;
}

AuthorReplacePlan planAuthorReplace(const FV& previousEnvelope,
                                    const std::vector<std::string>& allocatedIds,
                                    std::string_view currentEpoch,
                                    std::string_view expectedEpoch,
                                    u64 expectedRevision,
                                    FV incomingRecords) {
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
    if (incomingRecords.kind != K::Array) {
        plan.status = AuthorStatus::InvalidArgument;
        plan.error = "records must be an array";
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

    if (!anyDiff) return plan;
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

const char* classifyReferenceStatus(bool unresolved, bool ownerIsScene, size_t owners,
                                    std::string_view kind, bool recordPresent) {
    if (unresolved) return "unresolved-reference";
    if (!ownerIsScene) {
        if (owners > 1) return "ambiguous-owner";
        if (owners == 0) return "missing-owner";
    }
    if (kind == "record") return recordPresent ? "available" : "missing-record";
    if (ownerIsScene) return "invalid-reference";
    if (kind == "object") return "available";
    return kind == "field" ? "" : "invalid-reference";
}

} // namespace frame::editor::author

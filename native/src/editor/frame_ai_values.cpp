#include "editor/command_service.hpp"
#include "geometry/mesh_incidence.hpp"
#include "frame_ai_internal.hpp"
#include "editor/frame_ai_json.hpp"
#include "editor/author_contract.hpp"
#include "editor/fields_contract.hpp"
#include "editor/view_state.hpp"
#include <bit>
#include <cstring>
#include <type_traits>

namespace frame::editor::reply {

// Materialize borrowed rows only for receipts that outlive a synchronous
// command. Charge actual storage, without measuring a JSON representation.
size_t Data::freeze(size_t budget) {
    if (payload) {
        if (budget != SIZE_MAX) return SIZE_MAX;
        auto& target = *const_cast<Value*>(attachment);
        target = payload->root;
        payload->expand(payload->root, target);
        payload.reset();
        attachment = nullptr;
    }
    size_t bytes = sizeof(Data);
    if (budget == SIZE_MAX && lists.empty()) return bytes;
    std::vector<Value*> pending{&root};
    while (!pending.empty()) {
        auto& value = *pending.back();
        pending.pop_back();
        if (const auto* view = rows(&value)) {
            if (view->count > (budget - bytes) / sizeof(Value)) return SIZE_MAX;
            if (view->key) {
                value.objectVal.reserve(view->count);
                for (size_t i = 0; i < view->count; ++i) view->read(i, field(value, view->key(i), nullptr));
            } else {
                value.arrayVal.resize(view->count);
                for (size_t i = 0; i < view->count; ++i) view->read(i, value.arrayVal[i]);
            }
        }
        bytes += value.strVal.capacity() + value.typedVal.bytes.capacity() +
                 value.arrayVal.capacity() * sizeof(Value) + value.objectVal.capacity() * sizeof(std::pair<std::string, Value>);
        if (bytes > budget) return SIZE_MAX;
        for (auto& [key, child] : value.objectVal) {
            bytes += key.capacity();
            pending.push_back(&child);
        }
        if (bytes > budget) return SIZE_MAX;
        for (auto& child : value.arrayVal) pending.push_back(&child);
    }
    lists.clear();
    return bytes;
}

} // namespace frame::editor::reply

namespace frame::editor::ai_detail {

std::string jsonEscapeStr(std::string_view s) {
    return unicode::jsonEscape(s);
}

void appendJsonNumber(std::string& out, f64 value, int precision) {
    if (value == 0.0) { out += '0'; return; }
    if (value == 1.0) { out += '1'; return; }
    // The longest 17-digit exponent form of a double fits in 25 bytes.
    char buf[32];
    const auto [end, ec] = std::to_chars(buf, buf + sizeof(buf), value, std::chars_format::general, precision);
    if (ec == std::errc{} && std::isfinite(value)) out.append(buf, end);
    else out += "null";
}

void appendJsonFrame(std::string& out, const Mat4d& m, int rows) {
    out += '[';
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < rows; ++row) {
            if (column || row) out += ',';
            appendJsonNumber(out, m.m[column * 4 + row]);
        }
    }
    out += ']';
}

bool decodeArgumentText(std::string_view src, FrameValue& out) {
    return ai_protocol::JsonParser(src).parse(out);
}

ValueArgument::ValueArgument(const CommandArgs& args, const std::string& key) {
    const auto it = args.find(key);
    if (it != args.end()) *this = ValueArgument(it->second);
}

ValueArgument::ValueArgument(const CommandArg& arg) {
    if (const auto* ref = std::get_if<CommandValue>(&arg)) {
        borrowed_ = &ref->get();
    } else if ((text_ = std::get_if<std::string>(&arg)) != nullptr) {
        const auto first = text_->find_first_not_of(" \t\r\n");
        if (first != std::string::npos && ((*text_)[first] == '[' || (*text_)[first] == '{')) {
            decoded_ = std::make_unique<FrameValue>();
            if (!decodeArgumentText(*text_, *decoded_)) decoded_.reset();
        }
    }
}

const FrameValue& ValueArgument::value() const & {
    static const auto missing = [] { FrameValue v; v.kind = FrameValue::Kind::Undefined; return v; }();
    return borrowed_ ? *borrowed_ : decoded_ ? *decoded_ : missing;
}

bool exactIndex(const FrameValue& value, i64& out) {
    if (value.kind != FrameValue::Kind::Double || !std::isfinite(value.dblVal)) return false;
    const f64 rounded = std::round(value.dblVal);
    if (std::abs(value.dblVal - rounded) > 1e-9 || rounded < -9e15 || rounded > 9e15) return false;
    out = static_cast<i64>(rounded);
    return true;
}

bool integerList(const FrameValue& value, std::vector<i64>& out) {
    if (value.kind != FrameValue::Kind::Array) return false;
    out.clear();
    out.reserve(value.arrayVal.size());
    for (const auto& v : value.arrayVal) {
        if (v.kind != FrameValue::Kind::Double || !std::isfinite(v.dblVal) ||
            std::trunc(v.dblVal) != v.dblVal || v.dblVal < -0x1p63 || v.dblVal >= 0x1p63) return false;
        out.push_back(static_cast<i64>(v.dblVal));
    }
    return true;
}

void normalizeAuthorNumbers(FrameValue& value) {
    using K = FrameValue::Kind;
    const auto normalize = [](auto& self, FrameValue& v) -> void {
        if (v.kind == K::Double) {
            v = hash::frameJsonNumber(v.dblVal);
        } else if (v.kind == K::Array) {
            bool numeric = v.arrayVal.size() >= 3;
            bool integers = true;
            for (auto& child : v.arrayVal) {
                self(self, child);
                numeric = numeric && (child.kind == K::Double || child.kind == K::Int);
                integers = integers && child.kind == K::Int && std::in_range<i32>(child.intVal);
            }
            // Numeric vectors with a fraction or -0 keep every component at Float64.
            if (numeric && !integers) {
                for (auto& child : v.arrayVal) {
                    if (child.kind != K::Int) continue;
                    child.kind = K::Double;
                    child.dblVal = static_cast<f64>(child.intVal);
                }
            }
        } else if (v.kind == K::Object) {
            for (auto& member : v.objectVal) self(self, member.second);
        }
    };
    normalize(normalize, value);
}

void projectCommandData(CommandResult& result) {
    if (!result.value) return;
    result.message.clear();
    if (!author::appendFrameValueJson(result.value->root, result.message, true, result.value.get()))
        result = {false, "Invalid command result", {}, "COMMAND_FAILED"};
}

std::optional<hash::FrameValue> pluginAuthoring(const SceneStore& scene, EntityId id) {
    const auto* bytes = scene.opaqueObjectParams(id);
    hash::FrameValue object{};
    if (!bytes || !hash::decodeFrameValue(*bytes, object)) return std::nullopt;
    // Unwrap kOpaqueAuthoring wrapper written by HASH import when importLayout is present (C-63 / C29-05).
    auto* root = &object;
    if (auto* wrapped = object.findKeyMut("__frameHashOpaqueAuthoring");
        wrapped && wrapped->kind == hash::FrameValue::Kind::Object) {
        root = wrapped;
    }
    auto* plugin = root->findKeyMut("plugin");
    if (!plugin || plugin->kind != hash::FrameValue::Kind::Object) return std::nullopt;
    const auto* pid = plugin->findKey("id");
    const auto* type = plugin->findKey("type");
    if (!pid || pid->kind != hash::FrameValue::Kind::String ||
        !type || type->kind != hash::FrameValue::Kind::String) return std::nullopt;
    return std::move(*plugin);
}

std::optional<size_t> wellFormedUtf16Length(std::string_view text) {
    return fields::utf16LengthUtf8(text);
}

bool authorId(std::string_view id) {
    return id.size() == 32u && std::all_of(id.begin(), id.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}

bool commandKeys(const FrameValue& value, std::initializer_list<std::string_view> allowed) {
    if (value.kind != FrameValue::Kind::Object) return false;
    for (const auto& [key, _] : value.objectVal) {
        if (std::find(allowed.begin(), allowed.end(), key) == allowed.end()) return false;
    }
    return true;
}

std::string toLowerCopy(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

static bool readDecimal(std::string_view trimmed, size_t& i, f64& v) {
    const size_t start = i;
    if (trimmed[i] == '+' || trimmed[i] == '-') ++i;
    if (i >= trimmed.size()) return false;
    bool hasDigit = false;
    if (trimmed[i] == '0' && i + 1 < trimmed.size() && (trimmed[i + 1] == 'x' || trimmed[i + 1] == 'X')) {
        return false;
    }
    while (i < trimmed.size() && std::isdigit(static_cast<unsigned char>(trimmed[i]))) {
        hasDigit = true;
        ++i;
    }
    if (i < trimmed.size() && trimmed[i] == '.') {
        ++i;
        while (i < trimmed.size() && std::isdigit(static_cast<unsigned char>(trimmed[i]))) {
            hasDigit = true;
            ++i;
        }
    }
    if (!hasDigit) return false;
    if (i < trimmed.size() && (trimmed[i] == 'e' || trimmed[i] == 'E')) {
        ++i;
        if (i < trimmed.size() && (trimmed[i] == '+' || trimmed[i] == '-')) ++i;
        const size_t expDigits = i;
        while (i < trimmed.size() && std::isdigit(static_cast<unsigned char>(trimmed[i]))) ++i;
        if (i == expDigits) return false;
    }
    const std::string tok(trimmed.substr(start, i - start));
    char* ep = nullptr;
    v = std::strtod(tok.c_str(), &ep);
    if (!ep || ep != tok.c_str() + tok.size() || !std::isfinite(v)) return false;
    if (i >= trimmed.size()) return true;
    const size_t sepStart = i;
    while (i < trimmed.size() && std::isspace(static_cast<unsigned char>(trimmed[i]))) ++i;
    bool sawComma = false;
    if (i < trimmed.size() && trimmed[i] == ',') {
        sawComma = true;
        ++i;
        while (i < trimmed.size() && std::isspace(static_cast<unsigned char>(trimmed[i]))) ++i;
    }
    if (sawComma && i >= trimmed.size()) return false; // trailing comma
    if (!sawComma && i == sepStart) return false;       // trailing garbage attached to number
    return true;
}

static bool visitNumbers(const FrameValue& root, const std::string* text, auto&& append) {
    if (root.kind == FrameValue::Kind::Array) {
        std::vector<std::span<const FrameValue>> parents;
        std::span<const FrameValue> remaining = root.arrayVal;
        for (;;) {
            size_t i = 0;
            for (; i < remaining.size(); ++i) {
                const auto& node = remaining[i];
                if (node.kind != FrameValue::Kind::Double) break;
                if (!std::isfinite(node.dblVal)) return false;
                append(node.dblVal);
            }
            if (i == remaining.size()) {
                if (parents.empty()) break;
                remaining = parents.back();
                parents.pop_back();
                continue;
            }
            const auto& node = remaining[i];
            if (node.kind != FrameValue::Kind::Array) return false;
            if (i + 1 < remaining.size()) parents.push_back(remaining.subspan(i + 1));
            remaining = node.arrayVal;
        }
        return true;
    }
    if (!text) return false;
    std::string_view trimmed = *text;
    while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.front()))) trimmed.remove_prefix(1);
    while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.back()))) trimmed.remove_suffix(1);
    // Strict plain finite decimal list (e.g. "42" or "0.2,0.3" or "10 20 30"):
    // reject any stray characters, hex floats, NaN/Inf, or empty/trailing commas.
    size_t i = 0;
    while (i < trimmed.size()) {
        f64 v;
        if (!readDecimal(trimmed, i, v)) return false;
        append(v);
    }
    return true;
}

std::vector<f64> ValueArgument::numbers() const {
    const auto& root = value();
    std::vector<f64> out;
    out.reserve(root.arrayVal.size());
    if (!visitNumbers(root, text_, [&](f64 v) { out.push_back(v); })) return {};
    return out;
}

template<class T>
std::vector<T> ValueArgument::floats(bool& finite) const {
    constexpr bool pairs = std::is_same_v<T, Vec2f>;
    static_assert(pairs || std::is_same_v<T, f32>);
    const auto& root = value();
    std::vector<T> out;
    if constexpr (pairs) out.resize(root.arrayVal.size() / 2);
    else out.reserve(root.arrayVal.size());
    finite = true;
    size_t written = 0;
    const bool valid = visitNumbers(root, text_, [&](f64 value) {
        const f32 v = static_cast<f32>(value);
        if (!std::isfinite(v)) finite = false;
        if constexpr (pairs) {
            if (written / 2 == out.size()) out.emplace_back();
            auto& pair = out[written / 2];
            (written & 1u ? pair.y : pair.x) = v;
            ++written;
        } else {
            out.push_back(v);
        }
    });
    if (!valid || (written & 1u)) {
        finite = true;
        return {};
    }
    if constexpr (pairs) out.resize(written / 2);
    return out;
}

template std::vector<f32> ValueArgument::floats<f32>(bool&) const;
template std::vector<Vec2f> ValueArgument::floats<Vec2f>(bool&) const;

bool resolveMaterialToken(const SceneStore& scene, const std::string& token, u32& outIdx) {
    const auto& mats = scene.materials();
    std::vector<material::LookupRow> rows;
    rows.reserve(mats.size());
    for (const auto& m : mats) rows.push_back({m.uid, m.name});
    const u32 idx = material::resolveMaterialToken(rows, token);
    if (idx == kInvalidU32) return false;
    outIdx = idx;
    return true;
}

f64 pointTriangleDistSq(Vec3d p, Vec3d a, Vec3d b, Vec3d c, Vec3d& outClosest) {
    const Vec3d ab = b - a;
    const Vec3d ac = c - a;
    const Vec3d ap = p - a;
    const f64 d1 = dot(ab, ap);
    const f64 d2 = dot(ac, ap);
    if (d1 <= 0.0 && d2 <= 0.0) { outClosest = a; return dot(p - a, p - a); }

    const Vec3d bp = p - b;
    const f64 d3 = dot(ab, bp);
    const f64 d4 = dot(ac, bp);
    if (d3 >= 0.0 && d4 <= d3) { outClosest = b; return dot(p - b, p - b); }

    const f64 vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0) {
        const f64 v = d1 / (d1 - d3);
        outClosest = a + ab * v;
        return dot(p - outClosest, p - outClosest);
    }

    const Vec3d cp = p - c;
    const f64 d5 = dot(ab, cp);
    const f64 d6 = dot(ac, cp);
    if (d6 >= 0.0 && d5 <= d6) { outClosest = c; return dot(p - c, p - c); }

    const f64 vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0) {
        const f64 w = d2 / (d2 - d6);
        outClosest = a + ac * w;
        return dot(p - outClosest, p - outClosest);
    }

    const f64 va = d3 * d6 - d5 * d4;
    if (va <= 0.0 && (d4 - d3) >= 0.0 && (d5 - d6) >= 0.0) {
        const f64 w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        outClosest = b + (c - b) * w;
        return dot(p - outClosest, p - outClosest);
    }

    const f64 denom = 1.0 / (va + vb + vc);
    const f64 v = vb * denom;
    const f64 w = vc * denom;
    outClosest = a + ab * v + ac * w;
    return dot(p - outClosest, p - outClosest);
}

ScreenPickResult pickSceneAtScreenPx(SceneStore& scene,
                                     const std::vector<CanonicalMesh>* meshes,
                                     const FrameAiSessionState& state,
                                     f64 xCss,
                                     f64 yCss,
                                     SplinePick purpose) {
    ScreenPickResult out{};
    if (!std::isfinite(xCss) || !std::isfinite(yCss)) return out;

    JobSystem jobs(1);
    scene.evaluateHierarchy(jobs);

    ViewportCamera cam = state.activeViewCam;
    u32 vw = state.activeViewW, vh = state.activeViewH;
    if (state.viewport.getActive) state.viewport.getActive(cam, vw, vh);
    vw = std::max(vw, 1u);
    vh = std::max(vh, 1u);
    cam.updateMatrices(static_cast<f32>(vw) / static_cast<f32>(vh), {});

    Vec3d rayO{}, rayD{};
    cam.screenToWorldRay(static_cast<f32>(xCss), static_cast<f32>(yCss), vw, vh, rayO, rayD);
    const f64 rayDLen = length(rayD);
    if (rayDLen < 1e-12) return out;
    rayD = rayD * (1.0 / rayDLen);

    f64 bestT = std::numeric_limits<f64>::max();
    const f64 minT = cam.isOrtho() ? -1e9 : 1e-6;

    if (meshes && !meshes->empty()) {
        std::vector<EvaluatedOccurrence> occs;
        scene.collectEvaluatedOccurrences(occs, false);
        for (const auto& occ : occs) {
            if (!occ.ownerId.isValid() || !scene.isAlive(occ.ownerId)) continue;
            if (!scene.isSlotVisibleEffective(scene.toDense(occ.ownerId))) continue;
            if (occ.meshIndex >= meshes->size()) continue;
            const CanonicalMesh& cm = (*meshes)[occ.meshIndex];
            if (cm.indices.size() < 3u || cm.positions.empty()) continue;

            const Mat4d invW = Mat4d::inverseAffine(occ.world);
            const Vec3d lo = invW.transformPoint(rayO);
            const Vec3d ld = invW.transformVector(rayD);
            const f64 ld2 = dot(ld, ld);
            if (ld2 < 1e-24) continue;

            // Quick bounding-sphere reject in local space
            const Vec3d sc{cm.sphere.x, cm.sphere.y, cm.sphere.z};
            const Vec3d oc = lo - sc;
            const f64 b = dot(oc, ld);
            const f64 r = static_cast<f64>(cm.sphere.r) * 1.05 + 1e-4;
            const f64 c = dot(oc, oc) - r * r;
            if (b * b - ld2 * c < 0.0) continue;

            const u32 tc = static_cast<u32>(cm.indices.size() / 3u);
            for (u32 ti = 0; ti < tc; ++ti) {
                const Vec3f& fa = cm.positions[cm.indices[ti * 3u + 0u]];
                const Vec3f& fb = cm.positions[cm.indices[ti * 3u + 1u]];
                const Vec3f& fc = cm.positions[cm.indices[ti * 3u + 2u]];
                const Vec3d a{fa.x, fa.y, fa.z};
                const Vec3d bP{fb.x, fb.y, fb.z};
                const Vec3d cP{fc.x, fc.y, fc.z};
                const Vec3d e1 = bP - a;
                const Vec3d e2 = cP - a;
                const Vec3d h = cross(ld, e2);
                const f64 det = dot(e1, h);
                if (std::abs(det) < 1e-14) continue;
                const f64 invDet = 1.0 / det;
                const Vec3d s = lo - a;
                const f64 u = dot(s, h) * invDet;
                if (u < -1e-6 || u > 1.0 + 1e-6) continue;
                const Vec3d q = cross(s, e1);
                const f64 v = dot(ld, q) * invDet;
                if (v < -1e-6 || u + v > 1.0 + 1e-6) continue;
                const f64 t = dot(e2, q) * invDet;
                if (t > minT && t < bestT) {
                    bestT = t;
                    out = {true, occ.ownerId, ti, rayO + rayD * t};
                }
            }
        }
    }

    const f32 px = static_cast<f32>(xCss), py = static_cast<f32>(yCss);
    EntityId owner = EntityId::invalid();
    if (purpose == SplinePick::Navigation && !scene.splineSlots().empty()) {
        bool surface = false;
        const auto point = cam.resolveSceneAnchor(scene, px, py, vw, vh, 1.0f,
                                                  out.hit ? &out.worldPos : nullptr, surface, &owner);
        if (surface && owner.isValid()) out = {true, owner, kInvalidU32, point};
    } else if (purpose == SplinePick::Object && !out.hit) {
        Vec3d point{};
        if (pickVisibleSplineWorldPoint(scene, cam, vw, vh, px, py, 1.0f, purpose, point, nullptr, &owner))
            out = {true, owner, kInvalidU32, point};
    }
    return out;
}

u32 countCanonicalLogicalVertices(const CanonicalMesh& cm) {
    if (cm.hasSourceRows()) return static_cast<u32>(cm.sourceRows.count);
    const auto rows = geometry::positionRows(cm.positions);
    u32 count = 0;
    for (u32 i = 0; i < rows.size(); ++i) count += rows[i] == i;
    return count;
}

u32 extractCanonicalLogicalMesh(const CanonicalMesh& cm,
                                std::vector<f32>& outPosMm,
                                std::vector<u32>& outIndices,
                                bool& outAllFinite,
                                bool& outIndicesValid) {
    outPosMm.clear();
    outIndices.clear();
    outAllFinite    = true;
    outIndicesValid = true;
    const bool authored = cm.hasSourceRows();
    const size_t n = authored ? cm.sourceRows.count : cm.positions.size();
    if (n == 0u) return 0u;

    auto vertToLogical = authored ? std::vector<u32>{} : geometry::positionRows(cm.positions);
    outPosMm.reserve(n * 3u);
    u32 logicalCount = 0u;
    for (u32 i = 0; i < n; ++i) {
        if (!authored && vertToLogical[i] != i) {
            vertToLogical[i] = vertToLogical[vertToLogical[i]];
            continue;
        }
        if (!authored) vertToLogical[i] = logicalCount;
        ++logicalCount;
        const Vec3f& p = cm.positions[i];
        outAllFinite &= std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
        outPosMm.push_back(p.x * 1000.0f);
        outPosMm.push_back(p.y * 1000.0f);
        outPosMm.push_back(p.z * 1000.0f);
    }

    outIndices.resize(cm.indices.size(), 0u);
    for (size_t k = 0; k < cm.indices.size(); ++k) {
        const u32 vi = cm.indices[k];
        if (vi >= cm.positions.size()) {
            outIndicesValid = false;
            outIndices[k] = vi;
        } else {
            outIndices[k] = authored ? cm.sourceRows.source(vi) : vertToLogical[vi];
        }
    }
    return logicalCount;
}

} // namespace frame::editor::ai_detail

namespace frame::editor {

std::string canonicalObjectType(const SceneStore& scene, EntityId id) {
    if (!scene.isAlive(id)) return "group";
    const auto plugin = ai_detail::pluginAuthoring(scene, id);
    return ai_detail::objectType(scene, id, plugin ? &*plugin : nullptr);
}

std::string ai_detail::objectType(const SceneStore& scene, EntityId id, const hash::FrameValue* plugin) {
    if (plugin) {
        const auto& type = plugin->findKey("type")->strVal;
        if (!type.empty() && !plugin->findKey("id")->strVal.empty()) return type;
    }
    const u32 slot = scene.toDense(id);
    const auto k = scene.kinds()[slot];
    switch (k) {
    case EntityKind::Group:       return "group";
    case EntityKind::Mesh:        return "mesh";
    case EntityKind::Instance:    return "instance";
    case EntityKind::Symmetry:    return "symmetry";
    case EntityKind::Cloner:      return "cloner";
    case EntityKind::Light: {
        const auto* light = scene.lightParams(id);
        return light && light->kind == LightKind::Point ? "point" : "infinite";
    }
    case EntityKind::Camera:      return "render";
    case EntityKind::Target:      return "target";
    case EntityKind::Spline:      return "spline";
    case EntityKind::SplinePatch: return "spline_patch";
    case EntityKind::Extrude:     return "extrude";
    case EntityKind::Lathe:       return "lathe";
    case EntityKind::Sweep:       return "sweep";
    case EntityKind::Boolean:     return "boolean";
    case EntityKind::Unite:       return "unite";
    case EntityKind::ParamSolid:
        if (const auto* desc = scene.paramSolidDesc(id)) return splineShapeTypeName(desc->shape);
        return "cube";
    case EntityKind::ParamSpline:
        if (const auto* desc = scene.paramSplineDesc(id)) return splineShapeTypeName(desc->shape);
        return "circle";
    case EntityKind::Plant:       return "tree";
    case EntityKind::StockAsset:
        if (const auto* asset = scene.stockAssetParams(id); asset && !asset->kind.empty()) return asset->kind;
        return "car";
    case EntityKind::Unknown:     break;
    }
    return {};
}

} // namespace frame::editor

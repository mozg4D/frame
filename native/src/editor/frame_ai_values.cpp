#include "editor/command_service.hpp"
#include "geometry/mesh_incidence.hpp"
#include "frame_ai_internal.hpp"
#include "editor/frame_ai_json.hpp"
#include "editor/author_contract.hpp"
#include "editor/fields_contract.hpp"
#include <bit>
#include <cstring>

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

FrameValue authorValue(FrameValue value) {
    normalizeAuthorNumbers(value);
    return value;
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

bool validAuthorValue(const FrameValue& value, std::string& error) {
    return author::validateAuthorJsonValue(authorValue(value), error);
}

std::string toLowerCopy(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::string sha256Hex(const u8* data, size_t len) {
    static constexpr u32 kK[64] = {
        0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
        0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
        0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
        0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
        0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
        0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
        0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
        0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
    };
    u32 h[8] = {
        0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,
        0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u
    };
    auto rotr = [](u32 x, u32 n) { return (x >> n) | (x << (32u - n)); };
    auto processBlock = [&](const u8 blk[64]) {
        u32 w[64];
        for (u32 i = 0; i < 16u; ++i) {
            w[i] = (static_cast<u32>(blk[i * 4 + 0]) << 24) |
                   (static_cast<u32>(blk[i * 4 + 1]) << 16) |
                   (static_cast<u32>(blk[i * 4 + 2]) << 8) |
                   static_cast<u32>(blk[i * 4 + 3]);
        }
        for (u32 i = 16u; i < 64u; ++i) {
            const u32 s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const u32 s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        u32 a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (u32 i = 0; i < 64u; ++i) {
            const u32 S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const u32 ch = (e & f) ^ ((~e) & g);
            const u32 t1 = hh + S1 + ch + kK[i] + w[i];
            const u32 S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const u32 maj = (a & b) ^ (a & c) ^ (b & c);
            const u32 t2 = S0 + maj;
            hh = g; g = f; f = e; e = d + t1;
            d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
        h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    };
    size_t pos = 0;
    while (pos + 64u <= len) {
        processBlock(data + pos);
        pos += 64u;
    }
    u8 tail[128]{};
    const size_t rem = len - pos;
    if (rem > 0) std::memcpy(tail, data + pos, rem);
    tail[rem] = 0x80u;
    const size_t totalBlocks = (rem < 56u) ? 1u : 2u;
    const u64 bitLen = static_cast<u64>(len) * 8ull;
    const size_t lenOff = totalBlocks * 64u - 8u;
    for (u32 i = 0; i < 8u; ++i) tail[lenOff + i] = static_cast<u8>((bitLen >> (56u - i * 8u)) & 0xFFu);
    processBlock(tail);
    if (totalBlocks == 2u) processBlock(tail + 64u);
    char hex[65];
    static constexpr char kHex[] = "0123456789abcdef";
    for (u32 i = 0; i < 8u; ++i) {
        for (u32 j = 0; j < 8u; ++j) {
            hex[i * 8u + j] = kHex[(h[i] >> (28u - j * 4u)) & 0xFu];
        }
    }
    hex[64] = '\0';
    return std::string(hex, 64u);
}

bool decodeBase64Any(std::string_view input, std::vector<u8>& outBytes) {
    outBytes.clear();
    std::string cleaned;
    cleaned.reserve(input.size());
    for (char c : input) {
        if (c == '\r' || c == '\n' || c == ' ' || c == '\t') continue;
        cleaned.push_back(c);
    }
    if (cleaned.empty()) return true;
    auto valOf = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return 26 + (c - 'a');
        if (c >= '0' && c <= '9') return 52 + (c - '0');
        if (c == '+' || c == '-') return 62;
        if (c == '/' || c == '_') return 63;
        return -1;
    };
    size_t pad = 0;
    while (!cleaned.empty() && cleaned.back() == '=') {
        cleaned.pop_back();
        ++pad;
    }
    if (pad > 2u || (cleaned.size() % 4u) == 1u) return false;
    outBytes.reserve((cleaned.size() * 3u) / 4u);
    u32 accum = 0;
    int bits = 0;
    for (char c : cleaned) {
        const int v = valOf(c);
        if (v < 0) { outBytes.clear(); return false; }
        accum = (accum << 6) | static_cast<u32>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            outBytes.push_back(static_cast<u8>((accum >> bits) & 0xFFu));
        }
    }
    return true;
}

std::string canonicalShadingName(u8 mode) { return std::string(shadingName(mode)); }

bool parseCanonicalShadingMode(std::string_view raw, u8& outCode, std::string& outName) {
    const auto text = toLowerCopy(raw);
    const std::string_view name = text == "wire" ? "wireframe" : std::string_view(text);
    for (u8 i = 0; i < 9; ++i) {
        if (name != shadingName(i) && !(name.size() == 1 && name.front() == '0' + i)) continue;
        outCode = i;
        outName = shadingName(i);
        return true;
    }
    return false;
}

// Keep the existing desktop spellings at the command boundary. A canonical
// key always takes its kind and constraints from the portable fields catalog.
static std::string_view sceneParamType(std::string_view type) {
    if (type == "splinepatch" || type == "patch" || type == "spline patch") return "spline_patch";
    if (type == "camera") return "render";
    if (type == "plant") return "tree";
    if (type == "ngon") return "polyhedron";
    if (type == "arc" || type == "hole") return "spline";
    if (type == "fileinstance" || type == "file_instance") return "instance";
    if (type == "light" || type == "pointlight" || type == "sunlight" || type == "point light" ||
        type == "directional light" || type == "point") return "infinite";
    return type;
}

static const fields::NativeParamSpec* sceneParam(std::string_view type, std::string_view key) {
    using namespace fields;
    if (const auto* spec = findNativeParam(type, key)) return spec;

    static constexpr NativeParamSpec number{"", "", ValueKind::Number};
    static constexpr NativeParamSpec boolean{"", "", ValueKind::Boolean};
    static constexpr NativeParamSpec text{"", "", ValueKind::String};
    if (key == "object" && (type == "instance" || type == "cloner" || type == "target")) return &text;
    if (key == "creaseAngle") return findNativeParam(type, "crease angle");
    if (type == "cube") {
        if (key == "sizeX" || key == "width") return findNativeParam(type, "size x");
        if (key == "sizeY") return findNativeParam(type, "size y");
        if (key == "sizeZ" || key == "depth") return findNativeParam(type, "size z");
    } else if (type == "tube") {
        if (key == "outerDiameter" || key == "innerDiameter") return &number;
    } else if (type == "capsule" && key == "height") return &number;
    else if (type == "text" && (key == "text height" || key == "height")) return &number;
    else if (type == "spline_patch" && key == "subdiv") return findNativeParam(type, "subdivision");
    else if (type == "boolean" && key == "operation") return findNativeParam(type, "op");
    else if (type == "symmetry") {
        if (key == "offset") return &number;
        if (key == "weld" || key == "morph symmetry" || key == "x" || key == "y" || key == "z") return &boolean;
    } else if (type == "cloner") {
        if (key == "distribution" || key == "mode") return &text;
        if (key == "random rotation x" || key == "random rotation y" || key == "random rotation z") return &number;
    } else if (type == "instance" && key == "path") return &text;
    else if (type == "render") {
        if (key == "navigation realtime") return &boolean;
    } else if (type == "infinite") {
        if (key == "temperature" || key == "temperature k") return findNativeParam(type, "temperature K");
        if (key == "radius") return &number;
        if (key == "point" || key == "show helper" || key == "helper") return &boolean;
    } else if (type == "tree" && key == "density") return findNativeParam(type, "leaf density");
    else if ((type == "tree" || type == "human") && key == "preset") return findNativeParam(type, "type");
    else if (type == "car" && key == "preset") return findNativeParam(type, "color preset");
    else if (type == "plane" && (key == "sizeX" || key == "sizeZ")) return &number;
    return nullptr;
}

bool validateCanonicalParams(std::string_view typeName, const FrameValue& params, std::string& outErr) {
    using namespace fields;
    const auto type = sceneParamType(typeName);
    for (const auto& [key, value] : params.objectVal) {
        const auto* spec = sceneParam(type, key);
        if (!spec) {
            outErr = "Unknown " + std::string(typeName) + " parameter: " + key;
            return false;
        }
        if (spec->kind == ValueKind::Number && value.kind == FrameValue::Kind::Double) {
            const auto flags = spec->flags;
            if (validateNumericValue(flags & kFieldHasMin, spec->minVal, flags & kFieldHasMax,
                                     spec->maxVal, flags & kFieldIsInteger, value.dblVal) != FieldStatus::Ok) {
                outErr = "Parameter outside declared range: " + key;
                return false;
            }
        } else if (spec->kind == ValueKind::Boolean && value.kind == FrameValue::Kind::Bool) {
            continue;
        } else if ((spec->kind == ValueKind::String || spec->kind == ValueKind::Enum) &&
                   value.kind == FrameValue::Kind::String && validateParamStringUtf8(value.strVal)) {
            // Hardware size depends on the final family. Its catalog also
            // checks the type and bolt length together before publication.
            if ((!spec->staticChoices.empty() && !std::ranges::contains(spec->staticChoices, value.strVal)) ||
                ((spec->flags & kFieldDynCarPreset) != 0u &&
                 !std::ranges::contains(parametric::carPaintPresets(), value.strVal, &parametric::CarPaintPreset::name))) {
                outErr = "Invalid choice for " + key;
                return false;
            }
        } else {
            outErr = "Invalid parameter " + key;
            return false;
        }
    }
    return true;
}

std::vector<f64> ValueArgument::numbers() const {
    const auto& root = value();
    std::vector<f64> out;
    if (root.kind == FrameValue::Kind::Array) {
        out.reserve(root.arrayVal.size());
        std::vector<std::span<const FrameValue>> parents;
        std::span<const FrameValue> remaining = root.arrayVal;
        for (;;) {
            if (remaining.empty()) {
                if (parents.empty()) break;
                remaining = parents.back();
                parents.pop_back();
                continue;
            }
            const auto& node = remaining.front();
            remaining = remaining.subspan(1);
            if (node.kind == FrameValue::Kind::Double && std::isfinite(node.dblVal)) out.push_back(node.dblVal);
            else if (node.kind == FrameValue::Kind::Array) {
                if (!remaining.empty()) parents.push_back(remaining);
                remaining = node.arrayVal;
            } else return {};
        }
        return out;
    }
    if (!text_) return {};
    std::string_view trimmed = *text_;
    while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.front()))) trimmed.remove_prefix(1);
    while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.back()))) trimmed.remove_suffix(1);
    // Strict plain finite decimal list (e.g. "42" or "0.2,0.3" or "10 20 30"):
    // reject any stray characters, hex floats, NaN/Inf, or empty/trailing commas.
    size_t i = 0;
    while (i < trimmed.size()) {
        const size_t start = i;
        if (trimmed[i] == '+' || trimmed[i] == '-') ++i;
        if (i >= trimmed.size()) return {};
        bool hasDigit = false;
        if (trimmed[i] == '0' && i + 1 < trimmed.size() && (trimmed[i + 1] == 'x' || trimmed[i + 1] == 'X')) {
            return {};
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
        if (!hasDigit) return {};
        if (i < trimmed.size() && (trimmed[i] == 'e' || trimmed[i] == 'E')) {
            ++i;
            if (i < trimmed.size() && (trimmed[i] == '+' || trimmed[i] == '-')) ++i;
            const size_t expDigits = i;
            while (i < trimmed.size() && std::isdigit(static_cast<unsigned char>(trimmed[i]))) ++i;
            if (i == expDigits) return {};
        }
        const std::string tok(trimmed.substr(start, i - start));
        char* ep = nullptr;
        const f64 v = std::strtod(tok.c_str(), &ep);
        if (!ep || ep != tok.c_str() + tok.size() || !std::isfinite(v)) return {};
        out.push_back(v);
        if (i >= trimmed.size()) break;
        const size_t sepStart = i;
        while (i < trimmed.size() && std::isspace(static_cast<unsigned char>(trimmed[i]))) ++i;
        bool sawComma = false;
        if (i < trimmed.size() && trimmed[i] == ',') {
            sawComma = true;
            ++i;
            while (i < trimmed.size() && std::isspace(static_cast<unsigned char>(trimmed[i]))) ++i;
        }
        if (sawComma && i >= trimmed.size()) return {}; // trailing comma
        if (!sawComma && i == sepStart) return {};       // trailing garbage attached to number
    }
    return out;
}

bool resolveMaterialToken(const SceneStore& scene, const std::string& token, u32& outIdx) {
    if (token.empty()) return false;
    const auto& mats = scene.materials();
    if (auto g = Guid128::fromHex(token)) {
        for (u32 i = 0; i < static_cast<u32>(mats.size()); ++i) {
            if (mats[i].uid == *g) { outIdx = i; return true; }
        }
    }
    char* end = nullptr;
    const unsigned long idx = std::strtoul(token.c_str(), &end, 10);
    if (end && end != token.c_str() && *end == '\0' && idx < mats.size()) {
        outIdx = static_cast<u32>(idx);
        return true;
    }
    for (u32 i = 0; i < static_cast<u32>(mats.size()); ++i) {
        if (mats[i].name == token) { outIdx = i; return true; }
    }
    return false;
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

const CanonicalMesh* inspectionMesh(SceneStore& scene, std::vector<CanonicalMesh>& meshes, EntityId owner) {
    if (!scene.isAlive(owner)) return nullptr;
    if (occurrenceOwner(scene.kinds()[scene.toDense(owner)])) {
        std::vector<EvaluatedOccurrence> occurrences;
        if (!scene.collectGeneratorOccurrencesFor(owner, occurrences, true) || occurrences.empty()) return nullptr;
        owner = occurrences.front().sourceId;
    }
    if (!scene.isAlive(owner) || !scene.ensureFullPatchMeshes(meshes, owner)) return nullptr;
    const u32 mi = scene.meshIndices()[scene.toDense(owner)];
    return mi < meshes.size() ? &meshes[mi] : nullptr;
}

u32 countCanonicalLogicalVertices(const CanonicalMesh& cm) {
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
    const size_t n = cm.positions.size();
    if (n == 0u) return 0u;

    auto vertToLogical = geometry::positionRows(cm.positions);
    outPosMm.reserve(n * 3u);
    u32 logicalCount = 0u;
    for (u32 i = 0; i < n; ++i) {
        if (vertToLogical[i] != i) {
            vertToLogical[i] = vertToLogical[vertToLogical[i]];
            continue;
        }
        vertToLogical[i] = logicalCount++;
        const Vec3f& p = cm.positions[i];
        outAllFinite &= std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
        outPosMm.push_back(p.x * 1000.0f);
        outPosMm.push_back(p.y * 1000.0f);
        outPosMm.push_back(p.z * 1000.0f);
    }

    outIndices.resize(cm.indices.size(), 0u);
    for (size_t k = 0; k < cm.indices.size(); ++k) {
        const u32 vi = cm.indices[k];
        if (vi >= n) {
            outIndicesValid = false;
            outIndices[k] = vi;
        } else {
            outIndices[k] = vertToLogical[vi];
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
    }
    return "group";
}

} // namespace frame::editor

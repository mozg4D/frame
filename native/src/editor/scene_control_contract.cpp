#include "editor/scene_control_contract.hpp"
#include "core/rounding.hpp"
#include "core/sha256.hpp"
#include <unordered_map>

#include "editor/author_contract.hpp"
#include "editor/plugin_contract.hpp"
#include "scene/scene_store.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace frame::editor::scene_control {
namespace {

using FV = hash::FrameValue;
using K  = hash::FrameValue::Kind;

i32 jsRoundClampI32(f64 v) noexcept {
    if (!std::isfinite(v)) return 0;
    const f64 r = roundTiesUp(v);
    if (r >= static_cast<f64>(std::numeric_limits<i32>::max())) return std::numeric_limits<i32>::max();
    if (r <= static_cast<f64>(std::numeric_limits<i32>::min())) return std::numeric_limits<i32>::min();
    return static_cast<i32>(r);
}

bool asFiniteNum(const FV& v, f64& out) noexcept {
    if (v.kind == K::Double) {
        if (!std::isfinite(v.dblVal)) return false;
        out = v.dblVal;
        return true;
    }
    if (v.kind == K::Int) {
        out = static_cast<f64>(v.intVal);
        return true;
    }
    return false;
}

bool asSafeInt(const FV& v, i64& out) noexcept {
    if (v.kind == K::Int) {
        if (v.intVal < -author::kMaxSafeInt || v.intVal > author::kMaxSafeInt) return false;
        out = v.intVal;
        return true;
    }
    if (v.kind == K::Double) {
        if (!std::isfinite(v.dblVal) || std::trunc(v.dblVal) != v.dblVal ||
            v.dblVal < -static_cast<f64>(author::kMaxSafeInt) ||
            v.dblVal > static_cast<f64>(author::kMaxSafeInt)) {
            return false;
        }
        out = static_cast<i64>(v.dblVal);
        return true;
    }
    return false;
}

bool isValidImportAlias(std::string_view alias) noexcept {
    if (alias.empty() || alias == "__proto__" || alias == "prototype" || alias == "constructor") return false;
    const char c0 = alias[0];
    const bool ok0 = (c0 >= 'A' && c0 <= 'Z') || (c0 >= 'a' && c0 <= 'z') || c0 == '_' || c0 == '$';
    if (!ok0) return false;
    for (size_t i = 1u; i < alias.size(); ++i) {
        const char c = alias[i];
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == '$' || c == '.' || c == '-';
        if (!ok) return false;
    }
    return true;
}

bool isNonNegSafeInt(const FV& v) noexcept {
    i64 iv = -1;
    return asSafeInt(v, iv) && iv >= 0;
}

} // namespace

bool parseSurfaceMode(std::string_view text, SurfaceMode& out) noexcept {
    if (text == "auto")    { out = SurfaceMode::Auto; return true; }
    if (text == "overlay") { out = SurfaceMode::Overlay; return true; }
    if (text == "window")  { out = SurfaceMode::Window; return true; }
    return false;
}

bool parseSurfaceAnchor(std::string_view text, SurfaceAnchor& out) noexcept {
    if (text == "top-left")      { out = SurfaceAnchor::TopLeft; return true; }
    if (text == "top-center")    { out = SurfaceAnchor::TopCenter; return true; }
    if (text == "top-right")     { out = SurfaceAnchor::TopRight; return true; }
    if (text == "center-left")   { out = SurfaceAnchor::CenterLeft; return true; }
    if (text == "center")        { out = SurfaceAnchor::Center; return true; }
    if (text == "center-right")  { out = SurfaceAnchor::CenterRight; return true; }
    if (text == "bottom-left")   { out = SurfaceAnchor::BottomLeft; return true; }
    if (text == "bottom-center") { out = SurfaceAnchor::BottomCenter; return true; }
    if (text == "bottom-right")  { out = SurfaceAnchor::BottomRight; return true; }
    if (text == "stretch")       { out = SurfaceAnchor::Stretch; return true; }
    return false;
}

std::string_view surfaceModeName(SurfaceMode m) noexcept {
    switch (m) {
    case SurfaceMode::Auto:    return "auto";
    case SurfaceMode::Overlay: return "overlay";
    case SurfaceMode::Window:  return "window";
    }
    return "auto";
}

std::string_view surfaceAnchorName(SurfaceAnchor a) noexcept {
    switch (a) {
    case SurfaceAnchor::TopLeft:      return "top-left";
    case SurfaceAnchor::TopCenter:    return "top-center";
    case SurfaceAnchor::TopRight:     return "top-right";
    case SurfaceAnchor::CenterLeft:   return "center-left";
    case SurfaceAnchor::Center:       return "center";
    case SurfaceAnchor::CenterRight:  return "center-right";
    case SurfaceAnchor::BottomLeft:   return "bottom-left";
    case SurfaceAnchor::BottomCenter: return "bottom-center";
    case SurfaceAnchor::BottomRight:  return "bottom-right";
    case SurfaceAnchor::Stretch:      return "stretch";
    }
    return "top-left";
}

bool isValidSurfaceId(std::string_view id) noexcept {
    if (id.empty()) return false;
    for (char c : id) {
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == '.' || c == ':' || c == '-';
        if (!ok) return false;
    }
    return true;
}

bool isValidBackgroundCss(std::string_view bg) noexcept {
    return bg.find_first_of(";{}<>") == std::string_view::npos;
}

bool isValidProgramContext(std::string_view ctx) noexcept {
    if (ctx == "main") return true;
    constexpr std::string_view prefix = "worker:";
    if (ctx.size() <= prefix.size() || !ctx.starts_with(prefix)) return false;
    for (size_t i = prefix.size(); i < ctx.size(); ++i) {
        const char c = ctx[i];
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-';
        if (!ok) return false;
    }
    return true;
}

OverlayRect computeOverlayRect(const SurfaceConfig& cfg, f64 vpW, f64 vpH, f64 autoW, f64 autoH) noexcept {
    const f64 safeVpW = std::isfinite(vpW) ? vpW : 0.0;
    const f64 safeVpH = std::isfinite(vpH) ? vpH : 0.0;
    const bool hasX = (cfg.flags & kSurfHasX) != 0u;
    const bool hasY = (cfg.flags & kSurfHasY) != 0u;
    const bool hasR = (cfg.flags & kSurfHasRight) != 0u;
    const bool hasB = (cfg.flags & kSurfHasBottom) != 0u;
    const bool wAuto = (cfg.flags & kSurfWidthAuto) != 0u;
    const bool hAuto = (cfg.flags & kSurfHeightAuto) != 0u;
    const f64 xOff = (hasX && std::isfinite(cfg.x)) ? cfg.x : 0.0;
    const f64 yOff = (hasY && std::isfinite(cfg.y)) ? cfg.y : 0.0;
    const f64 rOff = (hasR && std::isfinite(cfg.right)) ? cfg.right : 0.0;
    const f64 bOff = (hasB && std::isfinite(cfg.bottom)) ? cfg.bottom : 0.0;

    f64 w = 1.0;
    if (cfg.anchor == SurfaceAnchor::Stretch || (wAuto && hasX && hasR)) {
        w = std::max(1.0, safeVpW - xOff - (hasR ? rOff : 0.0));
    } else if (wAuto) {
        const f64 aw = (std::isfinite(autoW) && autoW != 0.0) ? autoW : 240.0;
        w = std::max(1.0, aw);
    } else {
        w = std::isfinite(cfg.width) ? cfg.width : 1.0;
    }
    if ((cfg.flags & kSurfHasMinW) != 0u && std::isfinite(cfg.minW)) w = std::max(w, cfg.minW);
    if ((cfg.flags2 & kSurfHasMaxW) != 0u && std::isfinite(cfg.maxW)) w = std::min(w, cfg.maxW);
    w = std::max(1.0, std::min(w, std::max(1.0, safeVpW)));

    f64 h = 1.0;
    if (cfg.anchor == SurfaceAnchor::Stretch || (hAuto && hasY && hasB)) {
        h = std::max(1.0, safeVpH - yOff - (hasB ? bOff : 0.0));
    } else if (hAuto) {
        const f64 ah = (std::isfinite(autoH) && autoH != 0.0) ? autoH : 120.0;
        h = std::max(1.0, ah);
    } else {
        h = std::isfinite(cfg.height) ? cfg.height : 1.0;
    }
    if ((cfg.flags & kSurfHasMinH) != 0u && std::isfinite(cfg.minH)) h = std::max(h, cfg.minH);
    if ((cfg.flags2 & kSurfHasMaxH) != 0u && std::isfinite(cfg.maxH)) h = std::min(h, cfg.maxH);
    h = std::max(1.0, std::min(h, std::max(1.0, safeVpH)));

    f64 left = xOff;
    if (cfg.anchor == SurfaceAnchor::TopRight || cfg.anchor == SurfaceAnchor::CenterRight ||
        cfg.anchor == SurfaceAnchor::BottomRight) {
        left = safeVpW - w - (hasR ? rOff : xOff);
    } else if (cfg.anchor == SurfaceAnchor::Center || cfg.anchor == SurfaceAnchor::TopCenter ||
               cfg.anchor == SurfaceAnchor::BottomCenter) {
        left = std::floor((safeVpW - w) * 0.5 + 0.5) + xOff;
    }

    f64 top = yOff;
    if (cfg.anchor == SurfaceAnchor::BottomLeft || cfg.anchor == SurfaceAnchor::BottomCenter ||
        cfg.anchor == SurfaceAnchor::BottomRight) {
        top = safeVpH - h - (hasB ? bOff : yOff);
    } else if (cfg.anchor == SurfaceAnchor::Center || cfg.anchor == SurfaceAnchor::CenterLeft ||
               cfg.anchor == SurfaceAnchor::CenterRight) {
        top = std::floor((safeVpH - h) * 0.5 + 0.5) + yOff;
    }

    left = std::max(0.0, std::min(left, std::max(0.0, safeVpW - w)));
    top  = std::max(0.0, std::min(top,  std::max(0.0, safeVpH - h)));

    return OverlayRect{
        jsRoundClampI32(left),
        jsRoundClampI32(top),
        std::max(1, jsRoundClampI32(w)),
        std::max(1, jsRoundClampI32(h)),
    };
}

ControlStatus validateSurfaceOptions(const FV& optsFv,
                                     bool isPatch,
                                     SurfaceConfig& outConfig,
                                     FV& outNormalizedFv,
                                     std::string& outError) {
    outNormalizedFv = FV{};
    outNormalizedFv.kind = K::Object;
    outError.clear();
    if (optsFv.kind == K::Undefined || optsFv.kind == K::Null) {
        return ControlStatus::Ok;
    }
    if (optsFv.kind != K::Object) {
        outError = "Scene Control surface options must be an object";
        return ControlStatus::InvalidArgument;
    }

    SurfaceConfig next = outConfig;

    if (const FV* id = optsFv.findKey("id"); id && id->kind != K::Undefined) {
        if (isPatch) {
            outError = "Surface id cannot be changed";
            return ControlStatus::InvalidArgument;
        }
        if (id->kind != K::String || !isValidSurfaceId(id->strVal)) {
            outError = "Invalid Scene Control surface id";
            return ControlStatus::InvalidArgument;
        }
        outNormalizedFv.objectVal.emplace_back("id", *id);
    }
    if (const FV* dn = optsFv.findKey("defaultNavigation"); dn && dn->kind != K::Undefined) {
        if (dn->kind != K::Bool) {
            outError = "defaultNavigation must be a boolean";
            return ControlStatus::InvalidArgument;
        }
        if (dn->boolVal) next.flags2 |= kSurfDefaultNav;
        else next.flags2 &= static_cast<u8>(~kSurfDefaultNav);
        outNormalizedFv.objectVal.emplace_back("defaultNavigation", *dn);
    }
    if (const FV* mode = optsFv.findKey("mode"); mode && mode->kind != K::Undefined) {
        SurfaceMode sm{};
        if (mode->kind != K::String || !parseSurfaceMode(mode->strVal, sm)) {
            outError = "mode must be auto, overlay or window";
            return ControlStatus::InvalidArgument;
        }
        next.mode = sm;
        outNormalizedFv.objectVal.emplace_back("mode", *mode);
    }
    if (const FV* anc = optsFv.findKey("anchor"); anc && anc->kind != K::Undefined) {
        SurfaceAnchor sa{};
        if (anc->kind != K::String || !parseSurfaceAnchor(anc->strVal, sa)) {
            outError = "Invalid surface anchor: " + (anc->kind == K::String ? anc->strVal : std::string{});
            return ControlStatus::InvalidArgument;
        }
        next.anchor = sa;
        outNormalizedFv.objectVal.emplace_back("anchor", *anc);
    }

    auto readInset = [&](const char* key, u8 flagBit, f64& dst) -> bool {
        const FV* v = optsFv.findKey(key);
        if (!v || v->kind == K::Undefined) return true;
        if (v->kind == K::Null) {
            next.flags &= static_cast<u8>(~flagBit);
            dst = 0.0;
            outNormalizedFv.objectVal.emplace_back(key, FV::makeNull());
            return true;
        }
        f64 num = 0.0;
        if (!asFiniteNum(*v, num)) {
            outError = std::string(key) + " must be a finite number";
            return false;
        }
        next.flags |= flagBit;
        dst = num;
        outNormalizedFv.objectVal.emplace_back(key, FV::makeNumber(num));
        return true;
    };
    if (!readInset("x", kSurfHasX, next.x) ||
        !readInset("y", kSurfHasY, next.y) ||
        !readInset("right", kSurfHasRight, next.right) ||
        !readInset("bottom", kSurfHasBottom, next.bottom)) {
        return ControlStatus::InvalidArgument;
    }

    auto readDim = [&](const char* key, u8 autoBit, f64& dst) -> bool {
        const FV* v = optsFv.findKey(key);
        if (!v || v->kind == K::Undefined) return true;
        if (v->kind == K::Null || (v->kind == K::String && v->strVal == "auto")) {
            next.flags |= autoBit;
            outNormalizedFv.objectVal.emplace_back(key, FV::makeString("auto"));
            return true;
        }
        f64 num = 0.0;
        if (!asFiniteNum(*v, num) || num < 1.0) {
            outError = std::string(key) + " must be \"auto\" or a positive finite number";
            return false;
        }
        next.flags &= static_cast<u8>(~autoBit);
        dst = num;
        outNormalizedFv.objectVal.emplace_back(key, FV::makeNumber(num));
        return true;
    };
    if (!readDim("width", kSurfWidthAuto, next.width) ||
        !readDim("height", kSurfHeightAuto, next.height)) {
        return ControlStatus::InvalidArgument;
    }

    auto readBound = [&](const char* key, u8& flagByte, u8 flagBit, f64& dst) -> bool {
        const FV* v = optsFv.findKey(key);
        if (!v || v->kind == K::Undefined) return true;
        if (v->kind == K::Null) {
            flagByte &= static_cast<u8>(~flagBit);
            dst = 0.0;
            outNormalizedFv.objectVal.emplace_back(key, FV::makeNull());
            return true;
        }
        f64 num = 0.0;
        if (!asFiniteNum(*v, num) || num < 1.0) {
            outError = std::string(key) + " must be a positive finite number";
            return false;
        }
        flagByte |= flagBit;
        dst = num;
        outNormalizedFv.objectVal.emplace_back(key, FV::makeNumber(num));
        return true;
    };
    if (!readBound("minWidth", next.flags, kSurfHasMinW, next.minW) ||
        !readBound("minHeight", next.flags, kSurfHasMinH, next.minH) ||
        !readBound("maxWidth", next.flags2, kSurfHasMaxW, next.maxW) ||
        !readBound("maxHeight", next.flags2, kSurfHasMaxH, next.maxH)) {
        return ControlStatus::InvalidArgument;
    }

    if (const FV* zi = optsFv.findKey("zIndex"); zi && zi->kind != K::Undefined) {
        if (zi->kind == K::Null) {
            next.flags2 &= static_cast<u8>(~kSurfHasZIndex);
            next.zIndex = 0;
            outNormalizedFv.objectVal.emplace_back("zIndex", FV::makeNull());
        } else {
            i64 iv = 0;
            if (!asSafeInt(*zi, iv)) {
                outError = "zIndex must be a safe integer";
                return ControlStatus::InvalidArgument;
            }
            next.flags2 |= kSurfHasZIndex;
            next.zIndex = iv;
            outNormalizedFv.objectVal.emplace_back("zIndex", FV::makeInt(iv));
        }
    }
    if (const FV* vis = optsFv.findKey("visible"); vis && vis->kind != K::Undefined) {
        if (vis->kind != K::Bool) {
            outError = "visible must be a boolean";
            return ControlStatus::InvalidArgument;
        }
        if (vis->boolVal) next.flags2 |= kSurfVisible;
        else next.flags2 &= static_cast<u8>(~kSurfVisible);
        outNormalizedFv.objectVal.emplace_back("visible", *vis);
    }
    if (const FV* res = optsFv.findKey("resizable"); res && res->kind != K::Undefined) {
        if (res->kind != K::Bool) {
            outError = "resizable must be a boolean";
            return ControlStatus::InvalidArgument;
        }
        if (res->boolVal) next.flags2 |= kSurfResizable;
        else next.flags2 &= static_cast<u8>(~kSurfResizable);
        outNormalizedFv.objectVal.emplace_back("resizable", *res);
    }
    if (const FV* ttl = optsFv.findKey("title"); ttl && ttl->kind != K::Undefined) {
        if (ttl->kind != K::String) {
            outError = "title must be a string";
            return ControlStatus::InvalidArgument;
        }
        outNormalizedFv.objectVal.emplace_back("title", *ttl);
    }
    if (const FV* bg = optsFv.findKey("background"); bg && bg->kind != K::Undefined) {
        if (bg->kind != K::String || !isValidBackgroundCss(bg->strVal)) {
            outError = "Invalid background color";
            return ControlStatus::InvalidArgument;
        }
        outNormalizedFv.objectVal.emplace_back("background", *bg);
    }

    outConfig = next;
    return ControlStatus::Ok;
}

ControlStatus validateControlCommand(std::string_view op,
                                     std::string_view action,
                                     bool hasId,
                                     std::string& outError) {
    outError.clear();
    if (op == "panel") {
        const std::string_view act = action.empty() ? std::string_view("inspect") : action;
        if (act != "inspect" && act != "open" && act != "focus" && act != "close") {
            outError = "Invalid Scene Control panel action: " + std::string(act);
            return ControlStatus::InvalidArgument;
        }
        return ControlStatus::Ok;
    }
    if (op == "surfaces") {
        const std::string_view act = action.empty() ? std::string_view("list") : action;
        if (act == "list" || act == "fullscreen" || act == "inspect") {
            return ControlStatus::Ok;
        }
        if (act == "open" || act == "focus" || act == "close" || act == "remove" || act == "update") {
            if (!hasId) {
                outError = "Surface id is required for action: " + std::string(act);
                return ControlStatus::InvalidArgument;
            }
            return ControlStatus::Ok;
        }
        outError = "Unsupported surface action: " + std::string(act);
        return ControlStatus::InvalidArgument;
    }
    outError = "Unsupported Scene Control command: " + std::string(op);
    return ControlStatus::InvalidArgument;
}

namespace {
struct Startup {
    std::string_view context = "main";
    bool ready = false;
};

ControlStatus validateSceneControlDescriptor(const FV& dataFv, Startup& plan, std::string& outError) {
    outError.clear();
    if (dataFv.kind != K::Object) {
        outError = "Scene program descriptor data must be an object";
        return ControlStatus::InvalidDescriptor;
    }
    for (const auto& [k, _] : dataFv.objectVal) {
        if (k != "source" && k != "context" && k != "start" &&
            k != "imports" && k != "bindings" && k != "params") {
            outError = "Unsupported Scene Control descriptor key: " + k;
            return ControlStatus::InvalidDescriptor;
        }
    }
    const FV* src = dataFv.findKey("source");
    if (!src || !isNonNegSafeInt(*src)) {
        outError = "Program reference index is out of range";
        return ControlStatus::InvalidDescriptor;
    }
    if (const FV* ctx = dataFv.findKey("context"); ctx && ctx->kind != K::Undefined) {
        if (ctx->kind != K::String || !isValidProgramContext(ctx->strVal)) {
            outError = "Invalid program context or startup mode";
            return ControlStatus::InvalidDescriptor;
        }
        plan.context = ctx->strVal;
    }
    if (const FV* st = dataFv.findKey("start"); st && st->kind != K::Undefined) {
        if (st->kind != K::String || (st->strVal != "manual" && st->strVal != "ready")) {
            outError = "Invalid program context or startup mode";
            return ControlStatus::InvalidDescriptor;
        }
        plan.ready = st->strVal == "ready";
    }
    for (const char* key : {"imports", "bindings"}) {
        const auto* table = dataFv.findKey(key);
        if (!table || table->kind == K::Undefined) continue;
        if (table->kind != K::Object) {
            outError = "Program alias table is invalid";
            return ControlStatus::InvalidDescriptor;
        }
        for (const auto& [alias, target] : table->objectVal) {
            if (!isValidImportAlias(alias) || !isNonNegSafeInt(target)) {
                outError = "Invalid program alias";
                return ControlStatus::InvalidDescriptor;
            }
        }
    }
    if (const FV* params = dataFv.findKey("params"); params && params->kind != K::Undefined && params->kind != K::Object) {
        outError = "Program params must be a JSON object";
        return ControlStatus::InvalidDescriptor;
    }
    return ControlStatus::Ok;
}

// Only descriptors, binding targets and source identities participate in
// activation. Keep source text in its host until a live program needs it.
constexpr std::string_view kControlFormat = "frame.scene-control";

struct ProgramRecord {
    std::string_view id, kind, name, format;
    i64 revision = 0;
    double version = 0;
    FV data, refs;
    const std::string* source = nullptr;
    i64 sourceSlot = -1;
    i64 module = -1;

    bool control() const { return kind == "opaque" && format == kControlFormat; }
};

struct ProgramOwner {
    std::string id;
    bool enabled = true;
    bool external = false;
    bool ambiguous = false;
    std::vector<ProgramRecord> rows;
    std::unordered_map<std::string_view, size_t> byId;

    void add(ProgramRecord&& record) {
        if (!byId.emplace(record.id, rows.size()).second) ambiguous = true;
        rows.emplace_back(std::move(record));
    }
};

std::string_view stringAt(const FV& row, std::string_view key) {
    if (const auto* v = row.findKey(key); v && v->isString()) return v->strVal;
    return {};
}

struct ProgramIndex {
    const SceneStore* scene = nullptr;
    std::vector<ProgramOwner> owners;
    std::unordered_map<std::string, size_t> positions;
    FV modules = FV::makeArray();

    ProgramOwner& owner(std::string id, bool enabled, bool external) {
        const auto [it, fresh] = positions.emplace(id, owners.size());
        if (!fresh) {
            auto& group = owners[it->second];
            group.external &= external;
            group.ambiguous = true;
            return group;
        }
        auto& group = owners.emplace_back();
        group.id = std::move(id);
        group.enabled = enabled;
        group.external = external;
        group.ambiguous = !author_rules::isValidOwnerRef(group.id);
        return group;
    }

    FV collect();
};

struct ProgramResolver {
    ProgramIndex& index;
    std::string_view code;
    std::string message;

    void fail(std::string_view c, std::string_view m) {
        if (!code.empty()) return;
        code = c;
        message = m;
    }

    const FV* ref(const ProgramRecord& r, const FV* slot) {
        i64 pos = 0;
        if (slot && asSafeInt(*slot, pos) && pos >= 0 && static_cast<u64>(pos) < r.refs.arrayVal.size())
            return &r.refs.arrayVal[static_cast<size_t>(pos)];
        fail("INVALID_DESCRIPTOR", "Program reference index is out of range");
        return nullptr;
    }

    ProgramRecord* record(const FV* ref) {
        if (!ref) return nullptr;
        const auto* missing = ref->findKey("unresolved");
        if (stringAt(*ref, "kind") != "record" || (missing && missing->boolVal)) {
            fail("MISSING_SOURCE", "A resolved typed record reference is required");
            return nullptr;
        }
        const auto* name = ref->findKey("owner");
        const auto found = name ? index.positions.find(name->strVal) : index.positions.end();
        if (found == index.positions.end() || index.owners[found->second].ambiguous) {
            // A desktop namespace without records needs no index storage.
            if (index.scene && name && found == index.positions.end()) {
                const auto guid = Guid128::fromHex(name->strVal);
                if (guid && index.scene->isAlive(index.scene->findByGuid(*guid))) {
                    fail("MISSING_SOURCE", "Referenced author record is missing");
                    return nullptr;
                }
            }
            fail(found == index.positions.end() ? "MISSING_OWNER" : "AMBIGUOUS_OWNER",
                 "Program owner is not uniquely available");
            return nullptr;
        }
        auto& owner = index.owners[found->second];
        const auto row = owner.byId.find(stringAt(*ref, "id"));
        if (row != owner.byId.end()) return &owner.rows[row->second];
        fail("MISSING_SOURCE", "Referenced author record is missing");
        return nullptr;
    }

    FV source(const FV* address) {
        auto* r = record(address);
        if (!r) return {};
        if (r->kind != "source" || r->format != "javascript" || (!r->source && r->sourceSlot < 0)) {
            fail("INVALID_SOURCE", "A JavaScript source record is required");
            return {};
        }
        if (r->module < 0) {
            r->module = static_cast<i64>(index.modules.arrayVal.size());
            auto module = FV::makeObject();
            module.set("owner", *address->findKey("owner"));
            module.set("id", FV::makeString(std::string(r->id)));
            module.set("revision", FV::makeInt(r->revision));
            module.set("name", FV::makeString(std::string(r->name)));
            module.set("text", r->source ? FV::makeString(*r->source) : FV::makeInt(r->sourceSlot));
            index.modules.arrayVal.push_back(std::move(module));
        }
        return FV::makeInt(r->module);
    }

    FV binding(const FV* address) {
        if (!address) return {};
        if (stringAt(*address, "kind") == "record") {
            auto* target = record(address);
            if (!target) return {};
            if (target->kind != "binding") {
                fail("INVALID_BINDING", "Binding alias must reference an object, field or binding record");
                return {};
            }
            address = ref(*target, target->data.findKey("target"));
            if (!address) return {};
        }
        const auto kind = stringAt(*address, "kind");
        if (kind == "field" || kind == "object") return *address;
        fail("INVALID_BINDING", "Binding alias requires a typed object or field reference");
        return {};
    }

    FV aliases(const ProgramRecord& r, bool imports) {
        auto out = FV::makeObject();
        const auto* input = r.data.findKey(imports ? "imports" : "bindings");
        if (input) {
            out.objectVal.reserve(input->objectVal.size());
            for (const auto& [name, slot] : input->objectVal) {
                if (!code.empty()) break;
                const auto* address = ref(r, &slot);
                out.objectVal.emplace_back(name, imports ? source(address) : binding(address));
            }
        }
        return out;
    }

    FV resolve(const ProgramOwner& owner, ProgramRecord& r) {
        Startup launch;
        FV main, imports = FV::makeObject(), bindings = FV::makeObject(), params = FV::makeObject();
        std::string signature;
        if (owner.ambiguous) fail("AMBIGUOUS_OWNER", "Program owner is not unique");
        else if (r.version != 1) fail("UNSUPPORTED_VERSION", "Unsupported Scene Control descriptor version");
        else if (validateSceneControlDescriptor(r.data, launch, message) != ControlStatus::Ok)
            code = "INVALID_DESCRIPTOR";
        else {
            main = source(ref(r, r.data.findKey("source")));
            imports = aliases(r, true);
            bindings = aliases(r, false);
            if (code.empty()) {
                // Preserve authored order and exact numeric values. Realm-specific
                // module identities are attached by the ESM host after resolution.
                Sha256 digest;
                std::vector<u8> bytes;
                const auto rev = FV::makeInt(r.revision);
                for (const FV* item : std::array<const FV*,4>{&rev, &r.refs, &r.data, &bindings}) {
                    bytes.clear();
                    if (!hash::encodeFrameValue(*item, bytes)) {
                        fail("INVALID_DESCRIPTOR", "Cannot encode program dependency");
                        break;
                    }
                    digest.update(bytes);
                }
                signature = digest.hex();
                if (auto* p = r.data.findKeyMut("params"); p && p->isObject()) params = std::move(*p);
            }
        }
        auto plan = FV::makeObject();
        plan.objectVal.reserve(13);
        plan.set("owner", FV::makeString(owner.id));
        plan.set("id", FV::makeString(std::string(r.id)));
        plan.set("name", FV::makeString(std::string(r.name)));
        plan.set("revision", FV::makeInt(r.revision));
        plan.set("context", FV::makeString(std::string(launch.context)));
        plan.set("ready", FV::makeBool(owner.enabled && launch.ready && code.empty()));
        plan.set("signature", FV::makeString(std::move(signature)));
        plan.set("source", std::move(main));
        plan.set("imports", std::move(imports));
        plan.set("bindings", std::move(bindings));
        plan.set("params", std::move(params));
        const bool disabled = code.empty() && !owner.enabled;
        plan.set("availability", FV::makeString(disabled ? "disabled" : code.empty() ? "available" : "unavailable"));
        if (disabled) fail("OWNER_DISABLED", "The program owner is disabled");
        if (!code.empty()) {
            auto error = FV::makeObject();
            error.set("code", FV::makeString(std::string(code)));
            error.set("message", FV::makeString(std::move(message)));
            plan.set("error", std::move(error));
        }
        return plan;
    }
};

FV ProgramIndex::collect() {
    auto plans = FV::makeArray();
    for (auto& group : owners) {
        if (group.external) continue;
        for (auto& r : group.rows)
            if (r.control()) plans.arrayVal.push_back(ProgramResolver{*this, {}, {}}.resolve(group, r));
    }
    auto out = FV::makeObject();
    out.set("ready", FV::makeBool(std::ranges::any_of(plans.arrayVal,
            [](const FV& p) { return p.getBool("ready"); })));
    out.set("plans", std::move(plans));
    out.set("sources", std::move(modules));
    return out;
}


} // namespace

// Web records carry source slots in place of JavaScript strings. Move only
// the two dynamic fields used by the resolver. Names stay in the input.
FV programPlans(FV& input) {
    ProgramIndex index;
    index.owners.reserve(input.arrayVal.size());
    for (auto& owner : input.arrayVal) {
        auto& row = owner.arrayVal;
        if (row.size() != 4 || !row[0].isString() || !row[3].isArray()) return {};
        auto& group = index.owner(row[0].strVal, row[1].boolVal, row[2].boolVal);
        group.rows.reserve(group.rows.size() + row[3].arrayVal.size());
        for (auto& item : row[3].arrayVal) {
            ProgramRecord r;
            r.id = stringAt(item, "id");
            r.kind = stringAt(item, "kind");
            r.name = stringAt(item, "name");
            if (const auto* rev = item.findKey("revision")) asSafeInt(*rev, r.revision);
            if (auto* payload = item.findKeyMut("payload")) {
                if (r.kind == "source") {
                    r.format = stringAt(*payload, "language");
                    if (const auto* slot = payload->findKey("text")) asSafeInt(*slot, r.sourceSlot);
                } else if (r.kind == "binding") {
                    r.data = std::move(*payload);
                } else {
                    r.format = stringAt(*payload, "format");
                    r.version = payload->getNumber("version");
                    if (auto* data = payload->findKeyMut("data")) r.data = std::move(*data);
                }
            }
            if (auto* refs = item.findKeyMut("refs")) r.refs = std::move(*refs);
            group.add(std::move(r));
        }
    }
    return index.collect();
}

FV programPlans(const SceneStore& scene) {
    ProgramIndex index;
    index.scene = &scene;
    auto append = [&](std::string owner, const AuthorEnvelope* env, bool enabled) {
        auto& group = index.owner(std::move(owner), enabled, false);
        if (!env) return;
        group.rows.reserve(env->records.size());
        for (const auto* record : author::orderedAuthorRecords(*env)) {
            ProgramRecord r;
            r.id = record->id;
            r.kind = record->kind;
            r.name = record->name;
            r.revision = static_cast<i64>(record->revision);
            r.format = record->format;
            r.version = record->payloadVersion;
            if (r.kind == "source") r.source = &record->payload;
            if (r.control() || r.kind == "binding") {
                if (!author::readAuthorRefs(*record, r.refs)) r.refs = {};
                if (!hash::decodeFrameValue(record->rawDataValue, r.data)) r.data = {};
            }
            group.add(std::move(r));
        }
    };
    if (!scene.authorData().all().empty()) {
        append("scene", scene.authorData().find({}), true);
        std::vector<u32> slots;
        for (const auto& [guid, env] : scene.authorData().all()) {
            if (!guid.isValid() || env.records.empty()) continue;
            const auto entity = scene.findByGuid(guid);
            if (scene.isAlive(entity)) slots.push_back(scene.toDense(entity));
        }
        std::ranges::sort(slots);
        for (auto i : slots) {
            const auto& guid = scene.guids()[i];
            append(guid.toHex(), scene.authorData().find(guid), (scene.flags()[i] & kEntityEnabled) != 0);
        }
    }
    return index.collect();
}

} // namespace frame::editor::scene_control

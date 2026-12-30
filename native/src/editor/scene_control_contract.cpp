#include "editor/scene_control_contract.hpp"

#include "editor/author_contract.hpp"
#include "editor/plugin_contract.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace frame::editor::scene_control {
namespace {

using FV = hash::FrameValue;
using K  = hash::FrameValue::Kind;

i32 jsRoundClampI32(f64 v) noexcept {
    if (!std::isfinite(v)) return 0;
    const f64 f = std::floor(v);
    const f64 r = (v - f >= 0.5) ? (f + 1.0) : f;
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

ControlStatus validateSceneControlDescriptor(const FV& dataFv, std::string& outError) {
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
    }
    if (const FV* st = dataFv.findKey("start"); st && st->kind != K::Undefined) {
        if (st->kind != K::String || (st->strVal != "manual" && st->strVal != "ready")) {
            outError = "Invalid program context or startup mode";
            return ControlStatus::InvalidDescriptor;
        }
    }
    if (const FV* imp = dataFv.findKey("imports"); imp && imp->kind != K::Undefined) {
        if (imp->kind != K::Object) {
            outError = "Program alias table is invalid";
            return ControlStatus::InvalidDescriptor;
        }
        for (const auto& [alias, target] : imp->objectVal) {
            if (!isValidImportAlias(alias) || !isNonNegSafeInt(target)) {
                outError = "Invalid program alias";
                return ControlStatus::InvalidDescriptor;
            }
        }
    }
    if (const FV* bind = dataFv.findKey("bindings"); bind && bind->kind != K::Undefined) {
        if (bind->kind != K::Object) {
            outError = "Program alias table is invalid";
            return ControlStatus::InvalidDescriptor;
        }
        for (const auto& [alias, target] : bind->objectVal) {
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

u32 trimJobHistoryCount(std::span<const u64> completedJobBytes, u64 budget) noexcept {
    if (completedJobBytes.size() <= 1u) return 0u;
    u64 total = 0u;
    for (u64 b : completedJobBytes) {
        if (b > std::numeric_limits<u64>::max() - total) {
            total = std::numeric_limits<u64>::max();
        } else {
            total += b;
        }
    }
    size_t evict = 0u;
    // Always keep the newest completed job (last element) even if it alone exceeds budget.
    const size_t maxEvict = completedJobBytes.size() - 1u;
    while (evict < maxEvict && total > budget) {
        const u64 b = completedJobBytes[evict];
        total = (total == std::numeric_limits<u64>::max())
            ? 0u // recompute exact remaining below if saturated
            : (total >= b ? total - b : 0u);
        ++evict;
        if (total == 0u && evict < maxEvict) {
            // Recompute remaining exact sum after saturation
            u64 rem = 0u;
            for (size_t i = evict; i < completedJobBytes.size(); ++i) {
                if (completedJobBytes[i] > std::numeric_limits<u64>::max() - rem) {
                    rem = std::numeric_limits<u64>::max();
                    break;
                }
                rem += completedJobBytes[i];
            }
            total = rem;
        }
    }
    return static_cast<u32>(std::min<size_t>(evict, std::numeric_limits<u32>::max()));
}

} // namespace frame::editor::scene_control

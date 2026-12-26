#include "editor_ui_internal.hpp"

namespace frame::ui::ui_detail {

std::string fmtCompact(f64 v, int maxDecimals) {
    if (!std::isfinite(v)) return "0";
    if (std::abs(v) == 0.0) return "0";
    char buf[64];
    const f64 av = std::abs(v);
    if (av >= 1e8 || (av < 1e-4 && maxDecimals > 0)) {
        std::snprintf(buf, sizeof(buf), "%.6g", v);
        std::string s(buf);
        if (s == "-0") s = "0";
        return s;
    }
    const int dec = std::clamp(maxDecimals, 0, 8);
    std::snprintf(buf, sizeof(buf), "%.*f", dec, v);
    std::string s(buf);
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    if (s == "-0") s = "0";
    return s;
}

std::string fmtCount(u32 v) {
    std::string s = std::to_string(v);
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (i > 0 && ((s.size() - i) % 3 == 0)) out.push_back(' ');
        out.push_back(s[i]);
    }
    return out;
}

std::string truncStr(const std::string& s, size_t maxChars) {
    if (s.size() <= maxChars) return s;
    if (maxChars <= 1) return s.substr(0, maxChars);
    return s.substr(0, maxChars - 1) + "\xE2\x80\xA6"; // …
}

bool insideRect(f32 x, f32 y, Vec4f r) {
    return x >= r.x && x <= r.z && y >= r.y && y <= r.w;
}

std::vector<std::string> wrapWords(const std::string& text, size_t maxCols) {
    std::vector<std::string> lines;
    const size_t cap = std::max<size_t>(maxCols, 16u);
    size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && text[i] == ' ') ++i;
        if (i >= text.size()) break;
        if (text.size() - i <= cap) {
            lines.push_back(text.substr(i));
            break;
        }
        size_t cut = i + cap;
        while (cut < text.size() && (static_cast<u8>(text[cut]) & 0xC0u) == 0x80u) --cut;
        const size_t sp = text.rfind(' ', cut);
        if (sp != std::string::npos && sp > i) {
            lines.push_back(text.substr(i, sp - i));
            i = sp + 1;
        } else {
            lines.push_back(text.substr(i, cut - i));
            i = cut;
        }
    }
    if (lines.empty()) lines.emplace_back("");
    return lines;
}

bool canEntityDisable(EntityKind k) {
    switch (k) {
    case EntityKind::SplinePatch:
    case EntityKind::Extrude:
    case EntityKind::Lathe:
    case EntityKind::Sweep:
    case EntityKind::Boolean:
    case EntityKind::Unite:
    case EntityKind::Symmetry:
    case EntityKind::Cloner:
    case EntityKind::Camera:
    case EntityKind::Light:
    case EntityKind::Target:
        return true;
    default:
        return false;
    }
}

bool isSurfaceOff(render::ShadingMode m) {
    return m == render::ShadingMode::Wireframe ||
           m == render::ShadingMode::IsoparmsOnly ||
           m == render::ShadingMode::Off;
}

bool isLinesOff(render::ShadingMode m) {
    return m == render::ShadingMode::Solid ||
           m == render::ShadingMode::Render ||
           m == render::ShadingMode::Off;
}

bool isLinesWire(render::ShadingMode m) {
    return m == render::ShadingMode::SolidWire ||
           m == render::ShadingMode::Wireframe ||
           m == render::ShadingMode::RenderWire;
}

size_t utf8PrevChar(const std::string& s, size_t pos) {
    if (pos == 0 || s.empty()) return 0;
    size_t i = std::min(pos, s.size()) - 1;
    while (i > 0 && (static_cast<u8>(s[i]) & 0xC0u) == 0x80u) --i;
    return i;
}

size_t utf8NextChar(const std::string& s, size_t pos) {
    if (pos >= s.size()) return s.size();
    size_t i = pos + 1;
    while (i < s.size() && (static_cast<u8>(s[i]) & 0xC0u) == 0x80u) ++i;
    return i;
}

std::string withCaretMarker(const std::string& s, size_t caret) {
    const size_t c = std::min(caret, s.size());
    return s.substr(0, c) + "|" + s.substr(c);
}

f64 clampDisplayZero(f64 v, f64 scaleRef) {
    const f64 tol = 16.0 * std::numeric_limits<f64>::epsilon() * std::max(scaleRef, 1.0);
    return (std::abs(v) <= tol) ? 0.0 : v;
}

editor::NumericScrubSpec toNumericScrubSpec(const EditorUi::NumericFieldSpec& spec) {
    editor::NumericScrubSpec out{};
    out.minVal    = spec.minVal;
    out.maxVal    = spec.maxVal;
    out.stepFixed = spec.stepFixed;
    out.minStep   = spec.minStep;
    out.unit      = 1.0;
    out.prec      = spec.prec;
    out.flags     = (spec.isInt ? editor::kNumericScrubFlagInt : 0u) |
                    (spec.diagonal ? editor::kNumericScrubFlagDiagonal : 0u) |
                    (spec.stepFixed > 0.0 ? editor::kNumericScrubFlagHasFixedStep : 0u) |
                    ((spec.scrubQuantizePrec && spec.prec >= 0) ? editor::kNumericScrubFlagHasPrec : 0u);
    return out;
}

f64 niceLogStep(f64 v) {
    return editor::niceNumericStep(v);
}

f64 stepForNumericSpec(const EditorUi::NumericFieldSpec& spec, f64 curVal) {
    return editor::numericStepFor(toNumericScrubSpec(spec), curVal);
}

f64 clampToNumericSpec(const EditorUi::NumericFieldSpec& spec, f64 v) {
    return editor::numericClamp(toNumericScrubSpec(spec), v);
}

f64 numericWheelArrowStep(u32 fieldId, const SceneStore& scene, f64 curVal, f64 unitScale) {
    return stepForNumericSpec(EditorUi::numericFieldSpec(fieldId, scene, unitScale), curVal);
}

f64 niceGridStep(f64 span, f64 targetDivs) {
    if (!std::isfinite(span) || span <= 1e-12) return 1.0;
    const f64 raw = span / std::max(targetDivs, 1.0);
    const f64 p10 = std::pow(10.0, std::floor(std::log10(raw)));
    const f64 m   = raw / p10;
    if (m <= 1.5) return 1.0 * p10;
    if (m <= 3.5) return 2.0 * p10;
    if (m <= 7.5) return 5.0 * p10;
    return 10.0 * p10;
}

u32 curveTrackColor(const AnimationTrack& tr, size_t idx) {
    switch (tr.channel) {
    case AnimChannelKind::PosX: return packRgba8(0xE5, 0x65, 0x65, 255);
    case AnimChannelKind::PosY: return packRgba8(0x62, 0xC5, 0x67, 255);
    case AnimChannelKind::PosZ: return packRgba8(0x5C, 0x9B, 0xFF, 255);
    case AnimChannelKind::RotX: return packRgba8(0xF0, 0x9A, 0x60, 255);
    case AnimChannelKind::RotY: return packRgba8(0x7A, 0xD6, 0xA8, 255);
    case AnimChannelKind::RotZ: return packRgba8(0x8F, 0x9C, 0xFF, 255);
    case AnimChannelKind::SclX: return packRgba8(0xE5, 0x79, 0xB8, 255);
    case AnimChannelKind::SclY: return packRgba8(0xB4, 0xD6, 0x5E, 255);
    case AnimChannelKind::SclZ: return packRgba8(0x64, 0xCF, 0xE0, 255);
    default: {
        static constexpr u32 kCustomCols[6] = {
            packRgba8(0x5C, 0xE2, 0xD6, 255),
            packRgba8(0xD2, 0x9C, 0xFF, 255),
            packRgba8(0xFF, 0xC4, 0x70, 255),
            packRgba8(0x8D, 0xE3, 0x96, 255),
            packRgba8(0xFF, 0x8F, 0xA3, 255),
            packRgba8(0x90, 0xC8, 0xFF, 255),
        };
        return kCustomCols[idx % 6u];
    }
    }
}

std::string curveTrackShortLabel(const SceneStore& scene, const AnimationTrack& tr) {
    std::string prefix;
    if (EntityId e = scene.findByGuid(tr.targetGuid); e.isValid() && scene.isAlive(e)) {
        prefix = scene.names()[scene.toDense(e)];
    } else {
        for (const auto& m : scene.materials()) {
            if (m.uid == tr.targetGuid) { prefix = m.name; break; }
        }
    }
    std::string chName;
    switch (tr.channel) {
    case AnimChannelKind::PosX: chName = "pos.x"; break;
    case AnimChannelKind::PosY: chName = "pos.y"; break;
    case AnimChannelKind::PosZ: chName = "pos.z"; break;
    case AnimChannelKind::RotX: chName = "rot.x"; break;
    case AnimChannelKind::RotY: chName = "rot.y"; break;
    case AnimChannelKind::RotZ: chName = "rot.z"; break;
    case AnimChannelKind::SclX: chName = "scl.x"; break;
    case AnimChannelKind::SclY: chName = "scl.y"; break;
    case AnimChannelKind::SclZ: chName = "scl.z"; break;
    case AnimChannelKind::MatHue:   chName = "mat.h"; break;
    case AnimChannelKind::MatRough: chName = "mat.rough"; break;
    case AnimChannelKind::MatMetal: chName = "mat.metal"; break;
    case AnimChannelKind::MatOpac:  chName = "mat.opac"; break;
    case AnimChannelKind::LightIntensity: chName = "light.int"; break;
    case AnimChannelKind::ExtrudeDepth:   chName = "ext.depth"; break;
    default: {
        if (tr.propertyPath.rfind("tag:", 0) == 0) {
            const size_t c2 = tr.propertyPath.find(':', 4);
            chName = (c2 != std::string::npos && c2 + 1 < tr.propertyPath.size())
                         ? tr.propertyPath.substr(c2 + 1)
                         : tr.propertyPath;
        } else {
            chName = tr.propertyPath.empty() ? "val" : tr.propertyPath;
        }
        break;
    }
    }
    if (prefix.empty()) return chName;
    if (prefix.size() > 8u) {
        size_t cut = 7u;
        while (cut > 0u && (static_cast<u8>(prefix[cut]) & 0xC0u) == 0x80u) --cut;
        return prefix.substr(0, cut) + "." + chName;
    }
    return prefix + "." + chName;
}

std::vector<f64> collectCurvesSampleFrames(const std::vector<const AnimationTrack*>& trks, f64 fStart, f64 fEnd) {
    f64 f0 = 1e30, f1 = -1e30;
    std::vector<f64> frames;
    for (const auto* tr : trks) {
        if (!tr) continue;
        for (const auto& kf : tr->keys) {
            f0 = std::min(f0, kf.frame);
            f1 = std::max(f1, kf.frame);
            frames.push_back(kf.frame);
        }
    }
    if (f1 < f0) { f0 = fStart; f1 = fEnd; }
    if (f1 <= f0 + 1e-6) { f0 = fStart; f1 = std::max(fStart + 1.0, fEnd); }
    const u32 nUniform = static_cast<u32>(std::clamp(std::lround((f1 - f0) * 2.0), 96l, 256l));
    frames.reserve(frames.size() + nUniform + 2u);
    for (u32 i = 0; i <= nUniform; ++i) {
        frames.push_back(f0 + (f1 - f0) * (static_cast<f64>(i) / static_cast<f64>(nUniform)));
    }
    std::sort(frames.begin(), frames.end());
    std::vector<f64> uniq;
    uniq.reserve(frames.size());
    for (f64 f : frames) {
        if (uniq.empty() || std::abs(f - uniq.back()) > 1e-4) uniq.push_back(f);
    }
    return uniq;
}

std::vector<CurvesDelaunayTri> buildCurvesDelaunay2D(const std::vector<Vec2d>& rawPts,
                                                     std::vector<u32>& outUniqueToRaw) {
    outUniqueToRaw.clear();
    std::vector<Vec2d> pts;
    pts.reserve(rawPts.size());
    for (u32 i = 0; i < static_cast<u32>(rawPts.size()); ++i) {
        const Vec2d p = rawPts[i];
        if (!std::isfinite(p.x) || !std::isfinite(p.y)) continue;
        bool dup = false;
        for (const Vec2d& q : pts) {
            if (std::hypot(p.x - q.x, p.y - q.y) < 1e-3) { dup = true; break; }
        }
        if (!dup) {
            pts.push_back(p);
            outUniqueToRaw.push_back(i);
        }
    }
    if (pts.size() < 3u) return {};

    // Reject nearly-collinear point clouds (fallback to curve-only rendering)
    f64 minX = 1e30, maxX = -1e30, minY = 1e30, maxY = -1e30;
    for (const Vec2d& p : pts) {
        minX = std::min(minX, p.x); maxX = std::max(maxX, p.x);
        minY = std::min(minY, p.y); maxY = std::max(maxY, p.y);
    }
    if ((maxX - minX) < 1e-3 || (maxY - minY) < 1e-3) return {};
    f64 maxTriArea2 = 0.0;
    const Vec2d p0 = pts[0];
    const Vec2d pLast = pts.back();
    const Vec2d baseV{pLast.x - p0.x, pLast.y - p0.y};
    for (size_t i = 1; i + 1 < pts.size(); ++i) {
        const f64 a2 = std::abs(baseV.x * (pts[i].y - p0.y) - baseV.y * (pts[i].x - p0.x));
        if (a2 > maxTriArea2) maxTriArea2 = a2;
    }
    if (maxTriArea2 < 1e-3) return {};

    const u32 n = static_cast<u32>(pts.size());
    std::vector<Vec2d> work = pts;
    // Super-triangle comfortably enclosing [-1, 1]^2
    work.push_back({-20.0, -20.0});
    work.push_back({ 20.0, -20.0});
    work.push_back({  0.0,  20.0});

    struct TriCC {
        u32 a, b, c;
        f64 cx, cy, r2;
    };
    auto makeTri = [&](u32 a, u32 b, u32 c) -> TriCC {
        const Vec2d& A = work[a];
        const Vec2d& B = work[b];
        const Vec2d& C = work[c];
        const f64 d = 2.0 * (A.x * (B.y - C.y) + B.x * (C.y - A.y) + C.x * (A.y - B.y));
        if (std::abs(d) < 1e-12) return {a, b, c, 0.0, 0.0, 1e30};
        const f64 a2 = A.x * A.x + A.y * A.y;
        const f64 b2 = B.x * B.x + B.y * B.y;
        const f64 c2 = C.x * C.x + C.y * C.y;
        const f64 ux = (a2 * (B.y - C.y) + b2 * (C.y - A.y) + c2 * (A.y - B.y)) / d;
        const f64 uy = (a2 * (C.x - B.x) + b2 * (A.x - C.x) + c2 * (B.x - A.x)) / d;
        const f64 r2 = (A.x - ux) * (A.x - ux) + (A.y - uy) * (A.y - uy);
        return {a, b, c, ux, uy, r2};
    };

    std::vector<TriCC> tris;
    tris.reserve(n * 2u + 8u);
    tris.push_back(makeTri(n, n + 1u, n + 2u));

    std::vector<std::pair<u32, u32>> polyEdges;
    for (u32 pi = 0; pi < n; ++pi) {
        const Vec2d& P = work[pi];
        polyEdges.clear();
        std::vector<TriCC> kept;
        kept.reserve(tris.size());
        for (const auto& t : tris) {
            const f64 dx = P.x - t.cx;
            const f64 dy = P.y - t.cy;
            if (dx * dx + dy * dy <= t.r2 * (1.0 + 1e-9)) {
                polyEdges.emplace_back(t.a, t.b);
                polyEdges.emplace_back(t.b, t.c);
                polyEdges.emplace_back(t.c, t.a);
            } else {
                kept.push_back(t);
            }
        }
        tris = std::move(kept);
        for (size_t ei = 0; ei < polyEdges.size(); ++ei) {
            const auto [u, v] = polyEdges[ei];
            bool shared = false;
            for (size_t ej = 0; ej < polyEdges.size(); ++ej) {
                if (ei == ej) continue;
                const auto [ou, ov] = polyEdges[ej];
                if ((u == ou && v == ov) || (u == ov && v == ou)) { shared = true; break; }
            }
            if (!shared) tris.push_back(makeTri(u, v, pi));
        }
    }

    std::vector<CurvesDelaunayTri> out;
    out.reserve(tris.size());
    for (const auto& t : tris) {
        if (t.a >= n || t.b >= n || t.c >= n) continue;
        const Vec2d& A = work[t.a];
        const Vec2d& B = work[t.b];
        const Vec2d& C = work[t.c];
        const f64 area2 = std::abs((B.x - A.x) * (C.y - A.y) - (B.y - A.y) * (C.x - A.x));
        if (area2 < 1e-6) continue;
        // Filter excessively huge outer-hull bridge triangles in normalized [-1, 1]^2
        if (t.r2 > 2.25) continue;
        out.push_back({t.a, t.b, t.c});
    }
    return out;
}

Vec3f curvesHeightColor5Stop(f32 t) {
    const f32 c = std::clamp(t, 0.0f, 1.0f);
    static constexpr Vec3f kStops[5] = {
        {0.16f, 0.28f, 0.56f}, // Deep indigo-blue
        {0.17f, 0.56f, 0.68f}, // Teal
        {0.28f, 0.72f, 0.50f}, // Emerald
        {0.92f, 0.74f, 0.30f}, // Amber
        {0.92f, 0.42f, 0.32f}, // Warm coral
    };
    const f32 scaled = c * 4.0f;
    const int i0 = std::clamp(static_cast<int>(std::floor(scaled)), 0, 3);
    const f32 f  = scaled - static_cast<f32>(i0);
    return {
        kStops[i0].x + (kStops[i0 + 1].x - kStops[i0].x) * f,
        kStops[i0].y + (kStops[i0 + 1].y - kStops[i0].y) * f,
        kStops[i0].z + (kStops[i0 + 1].z - kStops[i0].z) * f,
    };
}

bool measureRootsBoundsInBasis(const SceneStore& scene,
                               std::span<const EntityId> roots,
                               const Mat4d& basis,
                               bool symActive,
                               const Mat4d& symSourceToOcc,
                               std::span<const CanonicalMesh> meshes,
                               const mesh_edit::ComponentSelection* compSel,
                               Vec3d& outMin,
                               Vec3d& outMax,
                               f64* outRestMaxAbs,
                               f64* outWorldMaxAbs) {
    const Vec3d axX{basis.m[0], basis.m[1], basis.m[2]};
    const Vec3d axY{basis.m[4], basis.m[5], basis.m[6]};
    const Vec3d axZ{basis.m[8], basis.m[9], basis.m[10]};

    Vec3d mn{+1e30, +1e30, +1e30};
    Vec3d mx{-1e30, -1e30, -1e30};
    f64 restMax  = 0.0;
    f64 worldMax = 0.0;
    bool anyPt   = false;
    auto pushWorldPt = [&](Vec3d wp) {
        const Vec3d p{dot(wp, axX), dot(wp, axY), dot(wp, axZ)};
        mn.x = std::min(mn.x, p.x); mn.y = std::min(mn.y, p.y); mn.z = std::min(mn.z, p.z);
        mx.x = std::max(mx.x, p.x); mx.y = std::max(mx.y, p.y); mx.z = std::max(mx.z, p.z);
        worldMax = std::max({worldMax, std::abs(wp.x), std::abs(wp.y), std::abs(wp.z)});
        anyPt = true;
    };
    auto pushMeshAabb = [&](const Mat4d& dispW, const Aabb3f& b) {
        if (b.min.x > b.max.x) return;
        const Vec3d c{0.5 * (b.min.x + b.max.x), 0.5 * (b.min.y + b.max.y), 0.5 * (b.min.z + b.max.z)};
        const Vec3d e{0.5 * (b.max.x - b.min.x), 0.5 * (b.max.y - b.min.y), 0.5 * (b.max.z - b.min.z)};
        restMax = std::max({restMax,
                            static_cast<f64>(std::max(std::abs(b.min.x), std::abs(b.max.x))),
                            static_cast<f64>(std::max(std::abs(b.min.y), std::abs(b.max.y))),
                            static_cast<f64>(std::max(std::abs(b.min.z), std::abs(b.max.z)))});
        const Vec3d wc = dispW.transformPoint(c);
        const Vec3d wx{dispW.m[0], dispW.m[1], dispW.m[2]};
        const Vec3d wy{dispW.m[4], dispW.m[5], dispW.m[6]};
        const Vec3d wz{dispW.m[8], dispW.m[9], dispW.m[10]};
        const f64 pcx = dot(wc, axX), pcy = dot(wc, axY), pcz = dot(wc, axZ);
        const f64 rx = std::abs(dot(wx, axX)) * e.x + std::abs(dot(wy, axX)) * e.y + std::abs(dot(wz, axX)) * e.z;
        const f64 ry = std::abs(dot(wx, axY)) * e.x + std::abs(dot(wy, axY)) * e.y + std::abs(dot(wz, axY)) * e.z;
        const f64 rz = std::abs(dot(wx, axZ)) * e.x + std::abs(dot(wy, axZ)) * e.y + std::abs(dot(wz, axZ)) * e.z;
        mn.x = std::min(mn.x, pcx - rx); mx.x = std::max(mx.x, pcx + rx);
        mn.y = std::min(mn.y, pcy - ry); mx.y = std::max(mx.y, pcy + ry);
        mn.z = std::min(mn.z, pcz - rz); mx.z = std::max(mx.z, pcz + rz);
        const f64 wex = std::abs(wx.x) * e.x + std::abs(wy.x) * e.y + std::abs(wz.x) * e.z;
        const f64 wey = std::abs(wx.y) * e.x + std::abs(wy.y) * e.y + std::abs(wz.y) * e.z;
        const f64 wez = std::abs(wx.z) * e.x + std::abs(wy.z) * e.y + std::abs(wz.z) * e.z;
        worldMax = std::max({worldMax, std::abs(wc.x) + wex, std::abs(wc.y) + wey, std::abs(wc.z) + wez});
        anyPt = true;
    };

    // Fast O(N) path for large multi-selections (e.g. Ctrl+A on 500k objects):
    // zero unordered_sets, zero subtreeOf() allocations, zero per-vertex mesh loops!
    if (roots.size() > 64u && !scene.hasActiveGenerators()) {
        const u32 n = scene.count();
        const auto& worlds  = scene.worldTransforms();
        const auto& mIdxs   = scene.meshIndices();
        const auto& spheres = scene.localSpheres();
        const auto& flags   = scene.flags();
        const auto& parents = scene.parentSlots();
        const bool allSel   = (scene.selectedCount() == n);

        auto measureSlot = [&](u32 slot) {
            const Mat4d mw = scene.placedEntityWorld(scene.entityIds()[slot], worlds[slot]);
            const u32 mIdx = mIdxs[slot];
            if (mIdx < meshes.size() && meshes[mIdx].bounds.min.x <= meshes[mIdx].bounds.max.x) {
                pushMeshAabb(mw, meshes[mIdx].bounds);
            } else if (mIdx != kInvalidU32 && spheres[slot].r > 0.0f) {
                const auto& ls = spheres[slot];
                const Vec3d wc = mw.transformPoint({ls.x, ls.y, ls.z});
                const f64 r = static_cast<f64>(ls.r) * mw.maxAxisScale();
                const f64 pcx = dot(wc, axX), pcy = dot(wc, axY), pcz = dot(wc, axZ);
                mn.x = std::min(mn.x, pcx - r); mx.x = std::max(mx.x, pcx + r);
                mn.y = std::min(mn.y, pcy - r); mx.y = std::max(mx.y, pcy + r);
                mn.z = std::min(mn.z, pcz - r); mx.z = std::max(mx.z, pcz + r);
                worldMax = std::max({worldMax, std::abs(wc.x) + r, std::abs(wc.y) + r, std::abs(wc.z) + r});
                anyPt = true;
            }
        };

        if (allSel) {
            for (u32 slot = 0; slot < n; ++slot) measureSlot(slot);
        } else {
            for (u32 slot = 0; slot < n; ++slot) {
                bool included = (flags[slot] & kEntitySelected) != 0u;
                if (!included) {
                    u32 p = parents[slot];
                    u32 guard = 0u;
                    while (p != kInvalidU32 && p < n && guard++ < 64u) {
                        if (flags[p] & kEntitySelected) { included = true; break; }
                        p = parents[p];
                    }
                }
                if (included) measureSlot(slot);
            }
        }
        if (!anyPt) return false;
        outMin = mn; outMax = mx;
        if (outRestMaxAbs)  *outRestMaxAbs  = restMax;
        if (outWorldMaxAbs) *outWorldMaxAbs = worldMax;
        return true;
    }

    if (roots.size() == 1 && compSel &&
        (!compSel->vertices.empty() || !compSel->edges.empty() || !compSel->faces.empty())) {
        const EntityId sel = roots[0];
        if (sel.isValid() && scene.isAlive(sel)) {
            const u32 slot = scene.toDense(sel);
            const u32 mIdx = scene.meshIndices()[slot];
            const Mat4d& world = scene.worldTransforms()[slot];
            if (mIdx < meshes.size() && !meshes[mIdx].positions.empty()) {
                const CanonicalMesh& cm = meshes[mIdx];
                if (!compSel->vertices.empty() || !compSel->edges.empty()) {
                    const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
                    auto pushLogical = [&](u32 lv) {
                        if (lv < topo.logicalPositions.size()) {
                            const Vec3f& p = topo.logicalPositions[lv];
                            restMax = std::max({restMax, static_cast<f64>(std::abs(p.x)), static_cast<f64>(std::abs(p.y)), static_cast<f64>(std::abs(p.z))});
                            pushWorldPt(world.transformPoint({p.x, p.y, p.z}));
                        }
                    };
                    for (u32 lv : compSel->vertices) pushLogical(lv);
                    for (const auto& ek : compSel->edges) {
                        pushLogical(ek.a);
                        pushLogical(ek.b);
                    }
                }
                for (u32 fi : compSel->faces) {
                    if (fi * 3 + 2 < cm.indices.size()) {
                        for (u32 k = 0; k < 3; ++k) {
                            const Vec3f& p = cm.positions[cm.indices[fi * 3 + k]];
                            restMax = std::max({restMax, static_cast<f64>(std::abs(p.x)), static_cast<f64>(std::abs(p.y)), static_cast<f64>(std::abs(p.z))});
                            pushWorldPt(world.transformPoint({p.x, p.y, p.z}));
                        }
                    }
                }
            }
        }
        if (anyPt) {
            outMin = mn; outMax = mx;
            if (outRestMaxAbs)  *outRestMaxAbs  = restMax;
            if (outWorldMaxAbs) *outWorldMaxAbs = worldMax;
            return true;
        }
    }

    std::unordered_set<u32> subtreeRaws;
    std::unordered_set<u32> ownersWithOcc;
    std::vector<EvaluatedOccurrence> freshOccs;
    for (EntityId root : roots) {
        for (EntityId desc : scene.subtreeOf(root)) {
            if (!scene.isAlive(desc)) continue;
            subtreeRaws.insert(desc.raw);
            const EntityKind dk = scene.kinds()[scene.toDense(desc)];
            if (dk == EntityKind::Cloner || dk == EntityKind::Instance || dk == EntityKind::Symmetry) {
                scene.collectGeneratorOccurrencesFor(desc, freshOccs);
            }
        }
    }
    for (const auto& occ : freshOccs) {
        if (!subtreeRaws.contains(occ.ownerId.raw)) continue;
        if (occ.meshIndex < meshes.size() && !meshes[occ.meshIndex].positions.empty()) {
            ownersWithOcc.insert(occ.ownerId.raw);
            const CanonicalMesh& cm = meshes[occ.meshIndex];
            for (const Vec3f& p : cm.positions) {
                restMax = std::max({restMax, static_cast<f64>(std::abs(p.x)), static_cast<f64>(std::abs(p.y)), static_cast<f64>(std::abs(p.z))});
                pushWorldPt(occ.world.transformPoint({p.x, p.y, p.z}));
            }
        }
    }
    auto consumedBySelectedGen = [&](EntityId eid) -> bool {
        EntityId cur = scene.parentOf(eid);
        while (cur.isValid() && scene.isAlive(cur)) {
            if (ownersWithOcc.contains(cur.raw)) {
                const EntityKind pk = scene.kinds()[scene.toDense(cur)];
                if (pk == EntityKind::Cloner || pk == EntityKind::Symmetry ||
                    pk == EntityKind::Boolean || pk == EntityKind::Unite) {
                    return true;
                }
            }
            cur = scene.parentOf(cur);
        }
        return false;
    };

    for (EntityId root : roots) {
        for (EntityId desc : scene.subtreeOf(root)) {
            if (!scene.isAlive(desc)) continue;
            if (ownersWithOcc.contains(desc.raw) || consumedBySelectedGen(desc)) continue;
            const u32 slot = scene.toDense(desc);
            const Mat4d dispW = symActive
                                    ? Mat4d::mulAffine(symSourceToOcc, scene.worldTransforms()[slot])
                                    : scene.worldTransforms()[slot];
            const u32 mIdx = scene.meshIndices()[slot];
            if (mIdx < meshes.size() && !meshes[mIdx].positions.empty()) {
                const Mat4d meshW = scene.placedEntityWorld(desc, scene.worldTransforms()[slot]);
                const Mat4d meshDispW = symActive ? Mat4d::mulAffine(symSourceToOcc, meshW) : meshW;
                for (const Vec3f& p : meshes[mIdx].positions) {
                    restMax = std::max({restMax, static_cast<f64>(std::abs(p.x)), static_cast<f64>(std::abs(p.y)), static_cast<f64>(std::abs(p.z))});
                    pushWorldPt(meshDispW.transformPoint({p.x, p.y, p.z}));
                }
            } else if (const SplineNodeData* sd = scene.splineData(desc); sd && !sd->cage.vertices.empty()) {
                for (const auto& v : sd->cage.vertices) {
                    restMax = std::max({restMax, std::abs(v.pos.x), std::abs(v.pos.y), std::abs(v.pos.z)});
                    pushWorldPt(dispW.transformPoint(v.pos));
                }
            }
        }
    }

    if (!anyPt) return false;
    outMin = mn;
    outMax = mx;
    if (outRestMaxAbs)  *outRestMaxAbs  = restMax;
    if (outWorldMaxAbs) *outWorldMaxAbs = worldMax;
    return true;
}

bool buildSelectionCoordContext(const SceneStore& scene,
                                editor::CoordSpace space,
                                std::span<const CanonicalMesh> meshes,
                                const mesh_edit::ComponentSelection* compSel,
                                SelectionCoordContext& out) {
    const auto& cachedRoots = scene.selectedTransformRootsCached();
    if (!cachedRoots.empty()) {
        out.rootsPtr = &cachedRoots;
    } else {
        out.rootsPtr = nullptr;
        out.fallbackRoots.clear();
        const EntityId sel = scene.selectedEntity();
        if (!sel.isValid() || !scene.isAlive(sel)) return false;
        out.fallbackRoots.push_back(sel);
    }
    const auto roots = out.rootsSpan();
    const EntityId lead = roots[0];
    if (!lead.isValid() || !scene.isAlive(lead)) return false;
    const u32 leadSlot = scene.toDense(lead);

    out.symActive = false;
    out.symSourceToOcc = Mat4d::identity();
    out.symOccToSource = Mat4d::identity();
    if (scene.selectedCount() == 1) {
        const auto& symOcc = scene.activeSymmetryOccurrence();
        if (symOcc.active && symOcc.sourceId == lead) {
            out.symActive      = true;
            out.symSourceToOcc = symOcc.sourceToOcc;
            out.symOccToSource = Mat4d::inverseAffine(symOcc.sourceToOcc);
        }
    }

    Mat4d leadFrame = Mat4d::mulAffine(scene.computeLiveWorldTransform(leadSlot), scene.localPivots()[leadSlot]);
    if (out.symActive) {
        leadFrame = Mat4d::mulAffine(out.symSourceToOcc, leadFrame);
    }

    const bool hasComp = (roots.size() == 1 && compSel &&
                          (!compSel->vertices.empty() || !compSel->edges.empty() || !compSel->faces.empty()));
    out.hasWorldBounds = false;
    if (roots.size() == 1 && !hasComp) {
        out.selFrame = leadFrame;
    } else {
        Vec3d wMn{}, wMx{};
        Vec3d center{};
        if (measureRootsBoundsInBasis(scene, roots, Mat4d::identity(), false, Mat4d::identity(), meshes, compSel, wMn, wMx)) {
            center = (wMn + wMx) * 0.5;
            out.hasWorldBounds = true;
            out.worldMin = wMn;
            out.worldMax = wMx;
        } else {
            for (EntityId rid : roots) {
                const u32 rs = scene.toDense(rid);
                center = center + Mat4d::mulAffine(scene.computeLiveWorldTransform(rs), scene.localPivots()[rs]).translationVec();
            }
            center = center * (1.0 / static_cast<f64>(roots.size()));
        }
        out.selFrame = (space == editor::CoordSpace::World) ? Mat4d::identity() : Mat4d::polarDecomposeBasis(leadFrame);
        out.selFrame.m[12] = center.x;
        out.selFrame.m[13] = center.y;
        out.selFrame.m[14] = center.z;
    }

    out.refFrame = Mat4d::identity();
    if (space == editor::CoordSpace::Object) {
        const u32 pSlot = scene.parentSlots()[leadSlot];
        if (pSlot != kInvalidU32 && scene.kinds()[pSlot] != EntityKind::Cloner) {
            const Mat4d pw = scene.computeLiveWorldTransform(pSlot);
            out.refFrame = Mat4d::polarDecomposeBasis(pw);
            out.refFrame.m[12] = pw.m[12];
            out.refFrame.m[13] = pw.m[13];
            out.refFrame.m[14] = pw.m[14];
        }
    }

    out.basis = (space == editor::CoordSpace::World) ? Mat4d::identity() : Mat4d::polarDecomposeBasis(out.selFrame);
    out.basis.m[12] = out.basis.m[13] = out.basis.m[14] = 0.0;
    return true;
}

bool measureSelectedTrueSizeMeters(const SceneStore& scene,
                                   EntityId /*sel*/,
                                   editor::CoordSpace space,
                                   std::span<const CanonicalMesh> meshes,
                                   const mesh_edit::ComponentSelection* compSel,
                                   Vec3d& outSizeMeters,
                                   f64* outRestMaxAbs,
                                   f64* outWorldMaxAbs) {
    SelectionCoordContext ctx{};
    if (!buildSelectionCoordContext(scene, space, meshes, compSel, ctx)) return false;
    Vec3d mn{}, mx{};
    if (!measureRootsBoundsInBasis(scene, ctx.rootsSpan(), ctx.basis, ctx.symActive, ctx.symSourceToOcc,
                                   meshes, compSel, mn, mx, outRestMaxAbs, outWorldMaxAbs)) {
        return false;
    }
    outSizeMeters = {std::max(0.0, mx.x - mn.x), std::max(0.0, mx.y - mn.y), std::max(0.0, mx.z - mn.z)};
    return true;
}

} // namespace frame::ui::ui_detail

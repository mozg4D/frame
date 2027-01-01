#include "geometry/spline_font.hpp"
#include "editor_ui_internal.hpp"
#include <charconv>

namespace frame::ui::ui_detail {

std::string fmtCompact(f64 v, int maxDecimals) {
    if (!std::isfinite(v)) return "0";
    if (std::abs(v) == 0.0) return "0";
    char buf[64];
    const f64 av = std::abs(v);
    if (maxDecimals == 0 && av <= TimelineState::maxExactFrame) return std::to_string(std::llround(v));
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

std::string fmtExact(f64 v) {
    if (!std::isfinite(v)) return "0";
    if (v == 0.0) return "0";
    char buf[64]{};
    const auto tc = std::to_chars(buf, buf + sizeof(buf), v, std::chars_format::general);
    if (tc.ec != std::errc{}) return fmtCompact(v, 8);
    std::string s(buf, tc.ptr);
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
    if (maxChars==0) return {};
    size_t pos=0, cut=0, columns=0;
    while (pos<s.size()) {
        const auto cp=spline_font::nextUtf8(s,pos);
        columns+=spline_font::wideCell(cp)?2u:1u;
        if (columns<maxChars) cut=pos;
        if (columns>maxChars) return s.substr(0,cut)+"\xe2\x80\xa6";
    }
    return s;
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
    return prefix + "." + chName;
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
    Vec3d wMn{+1e300, +1e300, +1e300};
    Vec3d wMx{-1e300, -1e300, -1e300};
    f64 restMax = 0.0;
    bool anyPt  = false;
    auto pushWorldPt = [&](Vec3d wp) {
        const Vec3d p{dot(wp, axX), dot(wp, axY), dot(wp, axZ)};
        mn.x = std::min(mn.x, p.x); mn.y = std::min(mn.y, p.y); mn.z = std::min(mn.z, p.z);
        mx.x = std::max(mx.x, p.x); mx.y = std::max(mx.y, p.y); mx.z = std::max(mx.z, p.z);
        wMn.x = std::min(wMn.x, wp.x); wMn.y = std::min(wMn.y, wp.y); wMn.z = std::min(wMn.z, wp.z);
        wMx.x = std::max(wMx.x, wp.x); wMx.y = std::max(wMx.y, wp.y); wMx.z = std::max(wMx.z, wp.z);
        anyPt = true;
    };
    auto worldSpanMax = [&]() -> f64 {
        return anyPt ? std::max({0.0, wMx.x - wMn.x, wMx.y - wMn.y, wMx.z - wMn.z}) : 0.0;
    };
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
            if (outWorldMaxAbs) *outWorldMaxAbs = worldSpanMax();
            return true;
        }
    }

    Mat4d toBasis;
    for (u32 i = 0; i < 3; ++i)
        for (u32 j = 0; j < 3; ++j) toBasis.m[i * 4 + j] = basis.m[j * 4 + i];
    return scene.measureObjectBounds(roots, meshes, toBasis, symActive ? &symSourceToOcc : nullptr,
                                     outMin, outMax, outRestMaxAbs, outWorldMaxAbs);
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

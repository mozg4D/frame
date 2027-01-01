#include "editor/spline_ops_edit.hpp"

#include "geometry/spline_authoring.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace frame::editor::spline_ops {

namespace {

inline bool validTopo(const CageTopologyView& topo, std::string* outError, bool metadata = false) {
    if ((metadata || !topo.segFlags.empty()) && topo.segFlags.size() != topo.segEnds.size()) {
        if (outError) *outError = "Mismatched spline segment metadata";
        return false;
    }
    if (!topo.vertFreeFlags.empty() && topo.vertFreeFlags.size() != topo.vertexCount) {
        if (outError) *outError = "Mismatched spline vertex metadata";
        return false;
    }
    for (const auto& e : topo.segEnds) {
        if (e[0] >= topo.vertexCount || e[1] >= topo.vertexCount) {
            if (outError) *outError = "Invalid spline segment endpoints";
            return false;
        }
    }
    if (!topo.cellEdgeOffsets.empty()) {
        if (topo.cellEdgeOffsets.front() != 0u ||
            topo.cellEdgeOffsets.back() != topo.cellEdges.size()) {
            if (outError) *outError = "Malformed spline cell CSR offsets";
            return false;
        }
        for (size_t i = 1; i < topo.cellEdgeOffsets.size(); ++i) {
            if (topo.cellEdgeOffsets[i] < topo.cellEdgeOffsets[i - 1u]) {
                if (outError) *outError = "Non-monotonic spline cell CSR offsets";
                return false;
            }
        }
        for (u32 s : topo.cellEdges) {
            if (s >= topo.segEnds.size()) {
                if (outError) *outError = "Spline cell edge out of range";
                return false;
            }
        }
    }
    return true;
}

inline u32 cellCountOf(const CageTopologyView& topo) noexcept {
    return topo.cellEdgeOffsets.size() > 1u ? static_cast<u32>(topo.cellEdgeOffsets.size() - 1u) : 0u;
}

void appendUnique(std::vector<u32>& dst, std::unordered_set<u32>& seen, u32 v) {
    if (seen.insert(v).second) dst.push_back(v);
}

void appendCellSegments(const CageTopologyView& topo, u32 cellIdx,
                        std::vector<u32>& dst, std::unordered_set<u32>& seen) {
    const u32 lo = topo.cellEdgeOffsets[cellIdx];
    const u32 hi = topo.cellEdgeOffsets[cellIdx + 1u];
    for (u32 k = lo; k < hi; ++k) appendUnique(dst, seen, topo.cellEdges[k]);
}

} // namespace

bool parseTangentAction(std::string_view raw, TangentAction& out) noexcept {
    if (raw == "soft") { out = TangentAction::Soft; return true; }
    if (raw == "hard") { out = TangentAction::Hard; return true; }
    if (raw == "equal") { out = TangentAction::Equal; return true; }
    return false;
}

Status planSplineDelete(const CageTopologyView& topo,
                        bool morphLocked,
                        bool ownerSelected,
                        ElemMode mode,
                        std::span<const u32> reqVerts,
                        std::span<const u32> reqSegs,
                        std::span<const u32> reqCells,
                        std::span<const HandleTarget> reqHandles,
                        DeleteOpPlan& out,
                        std::string* outError) {
    out = {};
    if (!validTopo(topo, outError)) return Status::InvalidArgument;
    if (morphLocked) {
        if (outError) *outError = "Spline topology changes require Morph Modelling mode";
        return Status::MorphLocked;
    }

    const u32 nVerts = topo.vertexCount;
    const u32 nSegs  = static_cast<u32>(topo.segEnds.size());
    const u32 nCells = cellCountOf(topo);

    std::unordered_set<u32> seenV, seenS;
    for (u32 v : reqVerts) {
        if (v >= nVerts) {
            if (outError) *outError = "Choose existing spline vertices or segments";
            return Status::InvalidArgument;
        }
        appendUnique(out.deleteVertices, seenV, v);
    }
    for (u32 s : reqSegs) {
        if (s >= nSegs) {
            if (outError) *outError = "Choose existing spline vertices or segments";
            return Status::InvalidArgument;
        }
        appendUnique(out.deleteSegments, seenS, s);
    }
    for (u32 c : reqCells) {
        if (c >= nCells) {
            if (outError) *outError = "Choose existing spline cells";
            return Status::InvalidArgument;
        }
        appendCellSegments(topo, c, out.deleteSegments, seenS);
    }
    for (const HandleTarget& h : reqHandles) {
        if (h.kind <= 1u) {
            if (h.index >= nSegs) {
                if (outError) *outError = "Invalid spline segment handle target";
                return Status::InvalidArgument;
            }
        } else if (h.kind <= 3u) {
            if (h.index >= nVerts) {
                if (outError) *outError = "Invalid spline free handle target";
                return Status::InvalidArgument;
            }
        } else {
            if (outError) *outError = "Invalid spline handle kind";
            return Status::InvalidArgument;
        }
        out.zeroHandles.push_back(h);
    }

    if (out.deleteVertices.empty() && out.deleteSegments.empty() && out.zeroHandles.empty()) {
        if (outError) *outError = "Choose existing spline vertices or segments";
        return Status::InvalidArgument;
    }

    out.clearComponentSelection = ownerSelected && mode != ElemMode::Object;
    return Status::Ok;
}

Status planSplineTangents(const CageTopologyView& topo,
                          u8 actionCode,
                          std::span<const u32> reqVerts,
                          std::span<const HandleTarget> reqHandles,
                          TangentOpPlan& out,
                          std::string* outError) {
    out = {};
    if (!validTopo(topo, outError)) return Status::InvalidArgument;
    if (actionCode > 2u) {
        if (outError) *outError = "Unknown spline.tangents action (expected soft, hard, or equal)";
        return Status::InvalidArgument;
    }
    out.action = static_cast<TangentAction>(actionCode);

    const u32 nVerts = topo.vertexCount;
    const u32 nSegs  = static_cast<u32>(topo.segEnds.size());
    std::unordered_set<u32> seen;

    for (u32 v : reqVerts) {
        if (v >= nVerts) {
            if (outError) *outError = "Unknown spline vertex";
            return Status::InvalidArgument;
        }
        appendUnique(out.vertices, seen, v);
    }
    for (const HandleTarget& h : reqHandles) {
        if (h.kind == 0u || h.kind == 1u) {
            if (h.index >= nSegs) {
                if (outError) *outError = "Unknown spline segment handle";
                return Status::InvalidArgument;
            }
            const u32 v = (h.kind == 0u) ? topo.segEnds[h.index][0] : topo.segEnds[h.index][1];
            appendUnique(out.vertices, seen, v);
        } else if (h.kind == 2u || h.kind == 3u) {
            if (h.index >= nVerts) {
                if (outError) *outError = "Unknown spline free handle";
                return Status::InvalidArgument;
            }
            appendUnique(out.vertices, seen, h.index);
        } else {
            if (outError) *outError = "Invalid spline handle kind";
            return Status::InvalidArgument;
        }
    }
    if (out.vertices.empty()) {
        if (outError) *outError = "Choose valid spline vertices";
        return Status::InvalidArgument;
    }
    return Status::Ok;
}

TangentMenuState classifyTangentMenu(const CageTopologyView& topo,
                                     std::span<const u32> targetVerts,
                                     std::span<const u32> chosenVerts) {
    TangentMenuState st{};
    if (targetVerts.empty() || !validTopo(topo, nullptr, true)) return st;

    struct Star {
        bool hasIn  = false;
        bool hasOut = false;
        bool live   = false;
        bool zero   = false;
    };
    std::unordered_map<u32, Star> stars;
    stars.reserve((targetVerts.size() + chosenVerts.size()) * 2u + 1u);
    for (u32 v : targetVerts) {
        if (v < topo.vertexCount) stars.try_emplace(v);
    }
    for (u32 v : chosenVerts) {
        if (v < topo.vertexCount) stars.try_emplace(v);
    }
    if (stars.empty()) return st;

    for (size_t s = 0; s < topo.segEnds.size(); ++s) {
        const u8 fl = topo.segFlags[s];
        if (auto itA = stars.find(topo.segEnds[s][0]); itA != stars.end()) {
            itA->second.hasOut = true;
            if (fl & 2u) itA->second.live = true; else itA->second.zero = true;
        }
        if (auto itB = stars.find(topo.segEnds[s][1]); itB != stars.end()) {
            itB->second.hasIn = true;
            if (fl & 4u) itB->second.live = true; else itB->second.zero = true;
        }
    }
    if (!topo.vertFreeFlags.empty()) {
        for (auto& [v, star] : stars) {
            const u8 fl = topo.vertFreeFlags[v];
            if (!(fl & 4u)) continue; // bit2 = hasFreeHandleRecord
            if (!star.hasIn) {
                if (fl & 1u) star.live = true; else star.zero = true;
            }
            if (!star.hasOut) {
                if (fl & 2u) star.live = true; else star.zero = true;
            }
        }
    }

    bool allSoft = true;
    for (u32 v : targetVerts) {
        auto it = stars.find(v);
        if (it == stars.end() || !it->second.live || it->second.zero) {
            allSoft = false;
            break;
        }
    }
    st.showHard = allSoft;
    st.showSoft = !allSoft;
    for (u32 v : chosenVerts) {
        auto it = stars.find(v);
        if (it != stars.end() && it->second.live) {
            st.showEqual = true;
            break;
        }
    }
    return st;
}

Status planSplineLineCut(const CageTopologyView& topo,
                         bool morphLocked,
                         bool isPatchSurface,
                         bool ownerSelected,
                         bool visibleOnly,
                         bool surfaceShaded,
                         bool useSelection,
                         ElemMode mode,
                         bool hasExplicitSegs,
                         std::span<const u32> reqSegs,
                         std::span<const u32> selSegs,
                         std::span<const u32> selCells,
                         LineCutOpPlan& out,
                         std::string* outError) {
    out = {};
    if (!validTopo(topo, outError)) return Status::InvalidArgument;
    if (morphLocked) {
        if (outError) *outError = "Spline topology changes require Morph Modelling mode";
        return Status::MorphLocked;
    }

    const u32 nSegs  = static_cast<u32>(topo.segEnds.size());
    const u32 nCells = cellCountOf(topo);

    if (hasExplicitSegs) {
        out.hasSegmentsFilter = true;
        std::unordered_set<u32> seen;
        for (u32 s : reqSegs) {
            if (s >= nSegs) {
                if (outError) *outError = "Unknown spline segment";
                return Status::InvalidArgument;
            }
            appendUnique(out.segments, seen, s);
        }
    } else if (useSelection && ownerSelected) {
        if (mode == ElemMode::Edge && !selSegs.empty()) {
            out.hasSegmentsFilter = true;
            std::unordered_set<u32> seen;
            for (u32 s : selSegs) {
                if (s < nSegs) appendUnique(out.segments, seen, s);
            }
        } else if (mode == ElemMode::Polygon && !selCells.empty()) {
            std::unordered_set<u32> seen;
            for (u32 c : selCells) {
                if (c >= nCells) {
                    if (outError) *outError = "Invalid selected spline cell";
                    return Status::InvalidArgument;
                }
                appendUnique(out.cells, seen, c);
            }
            out.hasCellsFilter = !out.cells.empty();
        }
    }

    if (!isPatchSurface || out.hasSegmentsFilter) {
        out.hasCellsFilter = false;
        out.cells.clear();
    }

    out.testDepth = visibleOnly && surfaceShaded;
    out.postSelectMode = ownerSelected ? mode : ElemMode::Object;
    return Status::Ok;
}

Status planSplineBevel(const CageTopologyView& topo,
                       bool morphLocked,
                       bool isStandaloneSpline,
                       bool parentIsSplinePatch,
                       f64 sizeMm,
                       bool round,
                       bool hasExplicitVerts,
                       std::span<const u32> reqVerts,
                       bool hasExplicitEdges,
                       std::span<const u32> reqEdges,
                       std::span<const u32> selVerts,
                       std::span<const u32> selSegs,
                       std::span<const u32> selCells,
                       BevelOpPlan& out,
                       std::string* outError) {
    out = {};
    if (!validTopo(topo, outError)) return Status::InvalidArgument;
    if (hasExplicitVerts && hasExplicitEdges) {
        if (outError) *outError = "Choose either vertices or edges";
        return Status::InvalidArgument;
    }
    if (!std::isfinite(sizeMm) || sizeMm < 0.0) {
        if (outError) *outError = "Bevel size must be nonnegative";
        return Status::InvalidArgument;
    }
    if (morphLocked) {
        if (outError) *outError = "Spline topology changes require Morph Modelling mode";
        return Status::MorphLocked;
    }

    const u32 nVerts = topo.vertexCount;
    const u32 nSegs  = static_cast<u32>(topo.segEnds.size());
    const u32 nCells = cellCountOf(topo);

    // Validate explicit inputs BEFORE size==0 short-circuit so invalid IDs always fail.
    std::vector<u32> explicitVerts, explicitEdges;
    if (hasExplicitVerts) {
        if (reqVerts.empty()) {
            if (outError) *outError = "Choose valid spline vertices";
            return Status::InvalidArgument;
        }
        std::unordered_set<u32> seen;
        for (u32 v : reqVerts) {
            if (v >= nVerts) {
                if (outError) *outError = "Choose valid spline vertices";
                return Status::InvalidArgument;
            }
            appendUnique(explicitVerts, seen, v);
        }
    }
    if (hasExplicitEdges) {
        if (reqEdges.empty()) {
            if (outError) *outError = "Choose valid spline edges";
            return Status::InvalidArgument;
        }
        std::unordered_set<u32> seen;
        for (u32 e : reqEdges) {
            if (e >= nSegs) {
                if (outError) *outError = "Choose valid spline edges";
                return Status::InvalidArgument;
            }
            appendUnique(explicitEdges, seen, e);
        }
    }

    // Selected edges = explicit selected edges U cell edges (matching componentEdges).
    std::vector<u32> selectedEdges;
    std::unordered_set<u32> seenSelE;
    for (u32 s : selSegs) {
        if (s < nSegs) appendUnique(selectedEdges, seenSelE, s);
    }
    for (u32 c : selCells) {
        if (c < nCells) appendCellSegments(topo, c, selectedEdges, seenSelE);
    }

    std::vector<u32> chosenVerts;
    if (hasExplicitVerts) {
        chosenVerts = std::move(explicitVerts);
    } else {
        std::unordered_set<u32> seenV;
        for (u32 v : selVerts) {
            if (v < nVerts) appendUnique(chosenVerts, seenV, v);
        }
    }

    // Exact PWA curve-vs-edge bevel rule (index.html `bevelBase`):
    // curve = (chosenVerts.length && !explicitEdges.length) ||
    //         (isStandaloneSpline && !parentIsSplinePatch && !explicitEdges.length && !selectedEdges.length)
    out.curve = (!chosenVerts.empty() && explicitEdges.empty()) ||
                (isStandaloneSpline && !parentIsSplinePatch && explicitEdges.empty() && selectedEdges.empty());
    out.round  = round;
    out.sizeMm = sizeMm;
    out.vertices = std::move(chosenVerts);
    if (!explicitEdges.empty()) {
        out.edges = std::move(explicitEdges);
    } else if (!selectedEdges.empty()) {
        out.edges = std::move(selectedEdges);
    } else {
        out.edges.resize(nSegs);
        std::iota(out.edges.begin(), out.edges.end(), 0u);
    }

    if (sizeMm == 0.0) return Status::NoOp;
    return Status::Ok;
}

Status planSplineOutline(const CageTopologyView& topo,
                         bool morphLocked,
                         f64 distanceMm,
                         bool inner,
                         bool hasExplicitSegs,
                         std::span<const u32> reqSegs,
                         std::span<const u32> selVerts,
                         std::span<const u32> selSegs,
                         std::span<const u32> selCells,
                         OutlineOpPlan& out,
                         std::string* outError) {
    out = {};
    if (!validTopo(topo, outError)) return Status::InvalidArgument;
    if (!std::isfinite(distanceMm)) {
        if (outError) *outError = "Outline distance must be finite";
        return Status::InvalidArgument;
    }
    if (morphLocked) {
        if (outError) *outError = "Spline topology changes require Morph Modelling mode";
        return Status::MorphLocked;
    }

    const u32 nSegs  = static_cast<u32>(topo.segEnds.size());
    const u32 nCells = cellCountOf(topo);
    std::unordered_set<u32> seen;

    if (hasExplicitSegs) {
        for (u32 s : reqSegs) {
            if (s >= nSegs) {
                if (outError) *outError = "Choose valid spline segments";
                return Status::InvalidArgument;
            }
            appendUnique(out.segments, seen, s);
        }
    } else {
        for (u32 s : selSegs) {
            if (s < nSegs) appendUnique(out.segments, seen, s);
        }
        for (u32 c : selCells) {
            if (c < nCells) appendCellSegments(topo, c, out.segments, seen);
        }
        if (!selVerts.empty()) {
            std::unordered_set<u32> vset(selVerts.begin(), selVerts.end());
            for (u32 s = 0; s < nSegs; ++s) {
                if (vset.contains(topo.segEnds[s][0]) && vset.contains(topo.segEnds[s][1])) {
                    appendUnique(out.segments, seen, s);
                }
            }
        }
    }

    if (out.segments.empty()) {
        if (outError) *outError = "Choose valid spline segments";
        return Status::InvalidArgument;
    }
    out.distanceMm = distanceMm;
    out.inner = inner;
    return Status::Ok;
}

Status planSplineBorder(const CageTopologyView& topo,
                        bool morphLocked,
                        bool hasExplicitEnable,
                        bool enabled,
                        std::span<const u32> targetSegs,
                        BorderOpPlan& out,
                        std::string* outError) {
    out = {};
    if (!validTopo(topo, outError, true)) return Status::InvalidArgument;
    if (morphLocked) {
        if (outError) *outError = "Spline topology changes require Morph Modelling mode";
        return Status::MorphLocked;
    }
    if (targetSegs.empty()) {
        if (outError) *outError = "Choose valid spline segments";
        return Status::InvalidArgument;
    }

    const u32 nSegs = static_cast<u32>(topo.segEnds.size());
    std::unordered_set<u32> seen;
    bool anyUnmarked = false;
    for (u32 s : targetSegs) {
        if (s >= nSegs) {
            if (outError) *outError = "Choose valid spline segments";
            return Status::InvalidArgument;
        }
        if (seen.insert(s).second) {
            out.segments.push_back(s);
            if (!(topo.segFlags[s] & 1u)) anyUnmarked = true;
        }
    }
    out.enabled = hasExplicitEnable ? enabled : anyUnmarked;
    std::erase_if(out.segments, [&](u32 i) { return bool(topo.segFlags[i] & 1u) == out.enabled; });
    out.clearSourceCells = !out.segments.empty();
    return Status::Ok;
}

Status editSplineBorder(SplineCageData& cage, std::span<const u32> segments, bool morphLocked,
                        std::optional<bool> enabled, std::string* error) {
    const auto topo = buildCageTopology(cage, {}, CageDetails::Border);
    BorderOpPlan plan;
    const auto status = planSplineBorder(topo.view(), morphLocked, enabled.has_value(),
                                         enabled.value_or(false), segments, plan, error);
    if (status != Status::Ok) return status;
    if (plan.segments.empty()) return Status::NoOp;
    for (const auto i : plan.segments) {
        auto& s = cage.segments[i];
        s.hasBoundary = true;
        s.boundary = plan.enabled;
    }
    cage.sourceCells.clear();
    cage.version = 2;
    return Status::Ok;
}

Status applySplineCopyOrExtrude(SplineCageData& cage,
                                const SplineCopyExtrudeArgs& args,
                                SplineExtrudeResult& out,
                                std::string* outError) {
    const u32 rc = spline_authoring::applySplineCopyOrExtrude(cage, args, out, outError);
    if (rc == 0u) return Status::Ok;
    if (rc == 1u) return Status::NoOp;
    return Status::InvalidArgument;
}

std::vector<MaterialRangeRow> planMaterialRemapRanges(std::span<const CellLayoutRow> from,
                                                      std::span<const CellLayoutRow> to,
                                                      std::span<const EdgeOriginPair> origins) {
    auto joinKey = [](const std::vector<std::string>& keys) {
        std::string k;
        size_t total = keys.size();
        for (const auto& s : keys) total += s.size();
        k.reserve(total);
        for (size_t i = 0; i < keys.size(); ++i) {
            if (i) k.push_back('\x1f');
            k.append(keys[i]);
        }
        return k;
    };

    std::unordered_map<std::string, u32> exact;
    std::unordered_map<std::string, std::vector<u32>> byEdge;
    exact.reserve(from.size() * 2u + 1u);
    for (u32 i = 0; i < static_cast<u32>(from.size()); ++i) {
        exact[joinKey(from[i].edges)] = i;
        for (const auto& ek : from[i].edges) {
            byEdge[ek].push_back(i);
        }
    }

    std::unordered_map<std::string_view, std::string_view> originMap;
    originMap.reserve(origins.size() * 2u + 1u);
    for (const auto& p : origins) {
        originMap[p.newKey] = p.origKey;
    }

    std::vector<MaterialRangeRow> out;
    out.reserve(to.size());

    for (u32 i = 0; i < static_cast<u32>(to.size()); ++i) {
        const auto& row = to[i];
        u32 match = kInvalidU32;
        bool isExact = false;
        if (auto it = exact.find(joinKey(row.edges)); it != exact.end()) {
            match = it->second;
            isExact = true;
        } else {
            std::unordered_map<u32, u32> scores;
            u32 best = 0u;
            std::unordered_set<u32> perKeySeen;
            for (const auto& key : row.edges) {
                perKeySeen.clear();
                auto scoreList = [&](const std::string& lookupKey) {
                    auto itE = byEdge.find(lookupKey);
                    if (itE == byEdge.end()) return;
                    for (u32 j : itE->second) {
                        if (!perKeySeen.insert(j).second) continue;
                        const u32 sc = ++scores[j];
                        if (sc > best || (sc == best && j < match)) {
                            match = j;
                            best = sc;
                        }
                    }
                };
                scoreList(key);
                if (auto itO = originMap.find(key); itO != originMap.end() && !itO->second.empty()) {
                    scoreList(std::string(itO->second));
                }
            }
        }

        MaterialRangeRow mr{};
        mr.dstFirst = row.first;
        mr.dstCount = row.count;
        if (match < from.size()) {
            mr.srcFirst = from[match].first;
            mr.copyLimit = (isExact && from[match].count == row.count && row.count > 0u) ? (row.count - 1u) : 0u;
        } else {
            mr.srcFirst = kInvalidU32;
            mr.copyLimit = 0u;
        }
        out.push_back(mr);
    }

    std::stable_sort(out.begin(), out.end(), [](const MaterialRangeRow& a, const MaterialRangeRow& b) {
        return a.dstFirst < b.dstFirst;
    });
    return out;
}

BuiltCageTopology buildCageTopology(const SplineCageData& cage,
                                    std::span<const SplineCell> resolvedCells, CageDetails details) {
    BuiltCageTopology out{};
    out.vertexCount = static_cast<u32>(cage.vertices.size());
    out.segEnds.resize(cage.segments.size());
    if (details != CageDetails::Connectivity) out.segFlags.reserve(cage.segments.size());
    for (size_t i = 0; i < cage.segments.size(); ++i) {
        const auto& s = cage.segments[i];
        out.segEnds[i] = {s.a, s.b};
        if (details != CageDetails::Connectivity) {
            const auto handles = details == CageDetails::Tangents ? handleFlags(s.ha, s.hb) : 0;
            out.segFlags.push_back(static_cast<u8>((s.boundary ? 1 : 0) | (handles << 1)));
        }
    }
    if (details == CageDetails::Tangents && !cage.freeHandles.empty()) {
        out.vertFreeFlags.assign(out.vertexCount, 0u);
        for (const auto& fh : cage.freeHandles) {
            if (fh.vertex < out.vertexCount)
                out.vertFreeFlags[fh.vertex] |= static_cast<u8>(4u | handleFlags(fh.in, fh.out));
        }
    }
    const std::span<const SplineCell> cells = !resolvedCells.empty()
        ? resolvedCells
        : std::span<const SplineCell>(cage.sourceCells);
    if (!cells.empty()) {
        out.cellEdgeOffsets.reserve(cells.size() + 1u);
        out.cellEdgeOffsets.push_back(0u);
        for (const auto& cell : cells) {
            for (const auto& loop : cell.loops) {
                for (const auto& er : loop) {
                    if (er.edge < cage.segments.size()) out.cellEdges.push_back(er.edge);
                }
            }
            out.cellEdgeOffsets.push_back(static_cast<u32>(out.cellEdges.size()));
        }
    }
    return out;
}

} // namespace frame::editor::spline_ops

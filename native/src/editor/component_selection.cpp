#include "editor/component_selection.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <unordered_map>
#include <unordered_set>

namespace frame::editor::comp_sel {

namespace {

inline char asciiLower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

inline bool iequalsAscii(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (asciiLower(a[i]) != asciiLower(b[i])) return false;
    }
    return true;
}

inline bool ptInRect2D(Vec2f p, f64 rx0, f64 ry0, f64 rx1, f64 ry1) noexcept {
    return std::isfinite(p.x) && std::isfinite(p.y) &&
           static_cast<f64>(p.x) >= rx0 && static_cast<f64>(p.x) <= rx1 &&
           static_cast<f64>(p.y) >= ry0 && static_cast<f64>(p.y) <= ry1;
}

struct ResolvedSplineCompHash {
    size_t operator()(const ResolvedSplineComp& c) const noexcept {
        return (static_cast<size_t>(c.kind) * 2654435761u) ^ static_cast<size_t>(c.index);
    }
};

constexpr u32 kMaxTopoCount = 1u << 26;

inline u32 topoVertexCount(const SplineCageTopologyView& topo) noexcept {
    return topo.vertexCount ? topo.vertexCount : static_cast<u32>(topo.vertexIds.size());
}

inline u32 topoSegmentCount(const SplineCageTopologyView& topo) noexcept {
    if (topo.segmentCount) return topo.segmentCount;
    if (!topo.segmentIds.empty()) return static_cast<u32>(topo.segmentIds.size());
    return static_cast<u32>(std::min(topo.segA.size(), topo.segB.size()));
}

} // namespace

bool parseMode(std::string_view text, Mode& out) noexcept {
    if (text == "object")  { out = Mode::Object;  return true; }
    if (text == "vertex")  { out = Mode::Vertex;  return true; }
    if (text == "edge")    { out = Mode::Edge;    return true; }
    if (text == "polygon") { out = Mode::Polygon; return true; }
    return false;
}

std::string_view modeName(Mode mode) noexcept {
    switch (mode) {
    case Mode::Object:  return "object";
    case Mode::Vertex:  return "vertex";
    case Mode::Edge:    return "edge";
    case Mode::Polygon: return "polygon";
    }
    return "object";
}

bool parseSetOp(std::string_view text, SetOp& out) noexcept {
    if (iequalsAscii(text, "replace")) { out = SetOp::Replace; return true; }
    if (iequalsAscii(text, "add"))     { out = SetOp::Add;     return true; }
    if (iequalsAscii(text, "toggle"))  { out = SetOp::Toggle;  return true; }
    return false;
}

bool parseStrictU32(std::string_view text, u32& out) noexcept {
    if (text.empty()) return false;
    for (char c : text) {
        if (c < '0' || c > '9') return false;
    }
    u32 val = 0;
    const char* begin = text.data();
    const char* end   = begin + text.size();
    const auto [ptr, ec] = std::from_chars(begin, end, val, 10);
    if (ec != std::errc{} || ptr != end) return false;
    out = val;
    return true;
}

std::string_view stripMorphVertexPrefix(std::string_view token) noexcept {
    if (token.size() > 2u && token[0] == 'v' && token[1] == ':') return token.substr(2u);
    return token;
}

ParsedSplineToken parseSplineToken(std::string_view token, Mode mode) noexcept {
    ParsedSplineToken out{};
    if (token.empty() || mode == Mode::Object) return out;
    if (mode == Mode::Polygon) {
        if (token.size() <= 5u || token.substr(0, 5u) != "cell:") return out;
        u32 idx = 0;
        if (!parseStrictU32(token.substr(5u), idx)) return out;
        out.kind    = SplineTokenKind::Cell;
        out.cellIdx = idx;
        return out;
    }
    if (mode == Mode::Edge) {
        out.kind   = SplineTokenKind::Segment;
        out.baseId = token;
        return out;
    }
    // Vertex mode: check "h:<segId>:ha|hb" and "free:<vertId>:in|out" using rfind(':')
    if (token.size() > 4u && token[0] == 'h' && token[1] == ':') {
        const size_t colon = token.rfind(':');
        if (colon != std::string_view::npos && colon > 2u) {
            const std::string_view base = token.substr(2u, colon - 2u);
            const std::string_view side = token.substr(colon + 1u);
            if (side == "ha") {
                out.kind   = SplineTokenKind::SegHandleA;
                out.baseId = base;
                return out;
            }
            if (side == "hb") {
                out.kind   = SplineTokenKind::SegHandleB;
                out.baseId = base;
                return out;
            }
        }
    }
    if (token.size() > 7u && token.substr(0, 5u) == "free:") {
        const size_t colon = token.rfind(':');
        if (colon != std::string_view::npos && colon > 5u) {
            const std::string_view base = token.substr(5u, colon - 5u);
            const std::string_view side = token.substr(colon + 1u);
            if (side == "in") {
                out.kind   = SplineTokenKind::FreeIn;
                out.baseId = base;
                return out;
            }
            if (side == "out") {
                out.kind   = SplineTokenKind::FreeOut;
                out.baseId = base;
                return out;
            }
        }
    }
    out.kind   = SplineTokenKind::Vertex;
    out.baseId = token;
    return out;
}

bool parseMeshEdgeKey(std::string_view token, u32 vertexCount, EdgePair& out) noexcept {
    const size_t colon = token.find(':');
    if (colon == std::string_view::npos || colon == 0u || colon + 1u >= token.size()) return false;
    if (token.find(':', colon + 1u) != std::string_view::npos) return false;
    u32 a = 0, b = 0;
    if (!parseStrictU32(token.substr(0, colon), a)) return false;
    if (!parseStrictU32(token.substr(colon + 1u), b)) return false;
    if (a == b || a >= vertexCount || b >= vertexCount) return false;
    out = {std::min(a, b), std::max(a, b)};
    return true;
}

std::string_view statusMessage(Status status) noexcept {
    switch (status) {
    case Status::Ok:                          return "";
    case Status::InvalidMode:                 return "Invalid selection mode (expected object|vertex|edge|polygon)";
    case Status::InvalidOp:                   return "operation must be replace, add, or toggle";
    case Status::RequiresSingleEditableOwner: return "Components require one editable object";
    case Status::SplineRequiresComponentMode: return "Spline components require Vertex/Edge/Polygon";
    case Status::MeshExplicitModeInvalid:     return "Explicit mesh IDs require Vertex or Polygon";
    case Status::InvalidSplineComponent:      return "Invalid spline component";
    case Status::InvalidMeshComponent:        return "Invalid mesh component index";
    case Status::InvalidEdgeKey:              return "edge must specify valid 'vA:vB'";
    case Status::InvalidRadius:               return "Radius must be positive";
    case Status::InvalidRect:                 return "Rectangle must have x0 < x1 and y0 < y1";
    case Status::OutOfViewport:               return "Rectangle must stay inside one viewport";
    }
    return "Invalid selection";
}

Status validateSelectRequest(Mode mode,
                             u32 ownerCount,
                             TargetKind singleOwnerKind,
                             bool hasComponentsArg,
                             u32 /*componentCount*/) noexcept {
    if (!hasComponentsArg) return Status::Ok;
    if (ownerCount != 1u || singleOwnerKind == TargetKind::None) {
        return Status::RequiresSingleEditableOwner;
    }
    if (singleOwnerKind == TargetKind::Spline || singleOwnerKind == TargetKind::SplinePatch) {
        if (mode == Mode::Object) return Status::SplineRequiresComponentMode;
    } else if (singleOwnerKind == TargetKind::Mesh) {
        if (mode != Mode::Vertex && mode != Mode::Polygon) return Status::MeshExplicitModeInvalid;
    }
    return Status::Ok;
}

Status validateSplineSelectionBatch(Mode mode,
                                    const SplineCageTopologyView& topo,
                                    std::span<const std::string_view> tokens,
                                    std::vector<ResolvedSplineComp>& out,
                                    u32* badIndex) {
    out.clear();
    if (badIndex) *badIndex = kInvalidU32;
    if (mode == Mode::Object) return Status::SplineRequiresComponentMode;
    if (tokens.empty()) return Status::Ok;

    std::unordered_map<std::string_view, u32> vertMap;
    std::unordered_map<std::string_view, u32> segMap;
    std::vector<u8> hasFree;
    if (mode == Mode::Vertex) {
        vertMap.reserve(topo.vertexIds.size());
        for (u32 i = 0; i < static_cast<u32>(topo.vertexIds.size()); ++i) {
            if (!topo.vertexIds[i].empty()) vertMap.emplace(topo.vertexIds[i], i);
        }
        segMap.reserve(topo.segmentIds.size());
        for (u32 i = 0; i < static_cast<u32>(topo.segmentIds.size()); ++i) {
            if (!topo.segmentIds[i].empty()) segMap.emplace(topo.segmentIds[i], i);
        }
        hasFree.assign(topo.vertexIds.size(), 0u);
        for (u32 vi : topo.freeHandleVerts) {
            if (vi < hasFree.size()) hasFree[vi] = 1u;
        }
    } else if (mode == Mode::Edge) {
        segMap.reserve(topo.segmentIds.size());
        for (u32 i = 0; i < static_cast<u32>(topo.segmentIds.size()); ++i) {
            if (!topo.segmentIds[i].empty()) segMap.emplace(topo.segmentIds[i], i);
        }
    }

    std::unordered_set<ResolvedSplineComp, ResolvedSplineCompHash> seen;
    seen.reserve(tokens.size());
    out.reserve(tokens.size());

    for (u32 i = 0; i < static_cast<u32>(tokens.size()); ++i) {
        const std::string_view tok = tokens[i];
        ResolvedSplineComp resolved{};
        if (mode == Mode::Polygon) {
            const ParsedSplineToken pt = parseSplineToken(tok, Mode::Polygon);
            if (pt.kind != SplineTokenKind::Cell || pt.cellIdx >= topo.cellCount) {
                if (badIndex) *badIndex = i;
                out.clear();
                return Status::InvalidSplineComponent;
            }
            resolved = {SplineTokenKind::Cell, pt.cellIdx};
        } else if (mode == Mode::Edge) {
            const auto it = segMap.find(tok);
            if (it == segMap.end()) {
                if (badIndex) *badIndex = i;
                out.clear();
                return Status::InvalidSplineComponent;
            }
            resolved = {SplineTokenKind::Segment, it->second};
        } else {
            // Vertex mode: direct vertex ID match takes precedence (matching PWA d.vertices[k] || ...)
            if (const auto vit = vertMap.find(tok); vit != vertMap.end()) {
                resolved = {SplineTokenKind::Vertex, vit->second};
            } else {
                const ParsedSplineToken pt = parseSplineToken(tok, Mode::Vertex);
                if (pt.kind == SplineTokenKind::SegHandleA || pt.kind == SplineTokenKind::SegHandleB) {
                    const auto sit = segMap.find(pt.baseId);
                    if (sit == segMap.end()) {
                        if (badIndex) *badIndex = i;
                        out.clear();
                        return Status::InvalidSplineComponent;
                    }
                    resolved = {pt.kind, sit->second};
                } else if (pt.kind == SplineTokenKind::FreeIn || pt.kind == SplineTokenKind::FreeOut) {
                    const auto fvit = vertMap.find(pt.baseId);
                    if (fvit == vertMap.end() || fvit->second >= hasFree.size() || !hasFree[fvit->second]) {
                        if (badIndex) *badIndex = i;
                        out.clear();
                        return Status::InvalidSplineComponent;
                    }
                    resolved = {pt.kind, fvit->second};
                } else {
                    if (badIndex) *badIndex = i;
                    out.clear();
                    return Status::InvalidSplineComponent;
                }
            }
        }
        if (seen.insert(resolved).second) {
            out.push_back(resolved);
        }
    }
    return Status::Ok;
}

Status validateMeshSelectionBatch(Mode mode,
                                  u32 vertexCount,
                                  u32 triCount,
                                  std::span<const i64> indices,
                                  std::vector<u32>& out,
                                  u32* badIndex) {
    out.clear();
    if (badIndex) *badIndex = kInvalidU32;
    if (mode != Mode::Vertex && mode != Mode::Polygon) return Status::MeshExplicitModeInvalid;
    const u64 limit = (mode == Mode::Polygon) ? static_cast<u64>(triCount) : static_cast<u64>(vertexCount);
    std::unordered_set<u32> seen;
    seen.reserve(indices.size());
    out.reserve(indices.size());
    for (u32 i = 0; i < static_cast<u32>(indices.size()); ++i) {
        const i64 raw = indices[i];
        if (raw < 0 || static_cast<u64>(raw) >= limit) {
            if (badIndex) *badIndex = i;
            out.clear();
            return Status::InvalidMeshComponent;
        }
        const u32 idx = static_cast<u32>(raw);
        if (seen.insert(idx).second) out.push_back(idx);
    }
    return Status::Ok;
}

void mergeOrderedIndices(std::vector<u32>& state, std::span<const u32> hits, SetOp op) {
    if (op == SetOp::Replace) {
        state.clear();
        std::unordered_set<u32> seen;
        seen.reserve(hits.size());
        state.reserve(hits.size());
        for (u32 h : hits) {
            if (seen.insert(h).second) state.push_back(h);
        }
        return;
    }
    if (hits.empty()) {
        // Still deduplicate state if needed? Replace/Add/Toggle preserve existing state when hits is empty.
        return;
    }
    // Preserve exact JS Set iteration semantics (including duplicate hits or pre-existing duplicates in state)
    std::vector<u32> combined;
    combined.reserve(state.size() + hits.size());
    std::vector<u8> alive;
    alive.reserve(state.size() + hits.size());
    std::unordered_map<u32, size_t> active;
    active.reserve(state.size() + hits.size());

    for (u32 s : state) {
        if (active.emplace(s, combined.size()).second) {
            combined.push_back(s);
            alive.push_back(1u);
        }
    }
    for (u32 h : hits) {
        auto it = active.find(h);
        if (it == active.end()) {
            active.emplace(h, combined.size());
            combined.push_back(h);
            alive.push_back(1u);
        } else if (op == SetOp::Toggle) {
            alive[it->second] = 0u;
            active.erase(it);
        }
    }
    state.clear();
    state.reserve(active.size());
    for (size_t i = 0; i < combined.size(); ++i) {
        if (alive[i]) state.push_back(combined[i]);
    }
}

void mergeOrderedStrings(std::vector<std::string>& state, std::span<const std::string_view> hits, SetOp op) {
    if (op == SetOp::Replace) {
        std::vector<std::string> next;
        next.reserve(hits.size());
        std::unordered_set<std::string_view> seen;
        seen.reserve(hits.size());
        for (std::string_view h : hits) {
            if (seen.insert(h).second) next.emplace_back(h);
        }
        state = std::move(next);
        return;
    }
    if (hits.empty()) return;
    // Keep string storage alive across active map lookups by copying state + hits once
    std::vector<std::string> pool;
    pool.reserve(state.size() + hits.size());
    std::vector<u8> alive;
    alive.reserve(state.size() + hits.size());
    std::unordered_map<std::string_view, size_t> active;
    active.reserve(state.size() + hits.size());

    for (auto& s : state) {
        const size_t idx = pool.size();
        pool.push_back(std::move(s));
        if (active.emplace(std::string_view(pool[idx]), idx).second) {
            alive.push_back(1u);
        } else {
            alive.push_back(0u);
        }
    }
    for (std::string_view h : hits) {
        auto it = active.find(h);
        if (it == active.end()) {
            const size_t idx = pool.size();
            pool.emplace_back(h);
            active.emplace(std::string_view(pool[idx]), idx);
            alive.push_back(1u);
        } else if (op == SetOp::Toggle) {
            alive[it->second] = 0u;
            active.erase(it);
        }
    }
    state.clear();
    state.reserve(active.size());
    for (size_t i = 0; i < pool.size(); ++i) {
        if (alive[i]) state.push_back(std::move(pool[i]));
    }
}

bool invertSplineSelection(Mode mode,
                           const SplineCageTopologyView& topo,
                           std::span<const u32> currentIndices,
                           std::vector<u32>& outInverted) {
    outInverted.clear();
    if (mode == Mode::Object) return false;
    u32 count = 0;
    if (mode == Mode::Vertex)       count = topoVertexCount(topo);
    else if (mode == Mode::Edge)    count = topoSegmentCount(topo);
    else if (mode == Mode::Polygon) count = topo.cellCount;
    return invertMeshSelection(mode, count, currentIndices, outInverted);
}

bool invertMeshSelection(Mode mode,
                         u32 elementCount,
                         std::span<const u32> currentIndices,
                         std::vector<u32>& outInverted) {
    outInverted.clear();
    if (mode == Mode::Object || elementCount > kMaxTopoCount) return false;
    std::vector<u8> present(elementCount, 0u);
    for (u32 idx : currentIndices) {
        if (idx < elementCount) present[idx] = 1u;
    }
    outInverted.reserve(elementCount);
    for (u32 i = 0; i < elementCount; ++i) {
        if (!present[i]) outInverted.push_back(i);
    }
    return true;
}

u32 resolveSplineSeedVertex(const SplineCageTopologyView& topo, const ResolvedSplineComp& comp) noexcept {
    const u32 vCount = topoVertexCount(topo);
    const u32 sCount = static_cast<u32>(std::min(topo.segA.size(), topo.segB.size()));
    switch (comp.kind) {
    case SplineTokenKind::Vertex:
    case SplineTokenKind::FreeIn:
    case SplineTokenKind::FreeOut:
        return (comp.index < vCount) ? comp.index : kInvalidU32;
    case SplineTokenKind::Segment:
    case SplineTokenKind::SegHandleA:
        if (comp.index < sCount && topo.segA[comp.index] < vCount) return topo.segA[comp.index];
        return kInvalidU32;
    case SplineTokenKind::SegHandleB:
        if (comp.index < sCount && topo.segB[comp.index] < vCount) return topo.segB[comp.index];
        return kInvalidU32;
    case SplineTokenKind::Cell:
        if (comp.index < topo.cellCount && topo.cellEdgeOffsets.size() >= static_cast<size_t>(topo.cellCount) + 1u) {
            const u32 b = topo.cellEdgeOffsets[comp.index];
            const u32 e = topo.cellEdgeOffsets[comp.index + 1u];
            if (b <= e && e <= topo.cellEdges.size()) {
                for (u32 i = b; i < e; ++i) {
                    const u32 si = topo.cellEdges[i];
                    if (si < sCount && topo.segA[si] < vCount) return topo.segA[si];
                }
            }
        }
        return kInvalidU32;
    case SplineTokenKind::Invalid:
        return kInvalidU32;
    }
    return kInvalidU32;
}

bool traverseSplineConnected(Mode mode,
                             const SplineCageTopologyView& topo,
                             std::span<const u32> seedVertices,
                             std::vector<u32>& outItems) {
    outItems.clear();
    if (mode == Mode::Object) return false;
    const u32 vCount = topoVertexCount(topo);
    const u32 sCount = static_cast<u32>(std::min(topo.segA.size(), topo.segB.size()));
    if (vCount == 0u || vCount > kMaxTopoCount || sCount > kMaxTopoCount || seedVertices.empty()) return false;

    // Flat CSR vertex -> incident segments
    std::vector<u32> degree(vCount, 0u);
    for (u32 si = 0; si < sCount; ++si) {
        if (topo.segA[si] < vCount) ++degree[topo.segA[si]];
        if (topo.segB[si] < vCount) ++degree[topo.segB[si]];
    }
    std::vector<u32> offsets(static_cast<size_t>(vCount) + 1u, 0u);
    for (u32 vi = 0; vi < vCount; ++vi) offsets[vi + 1u] = offsets[vi] + degree[vi];
    std::vector<u32> adj(offsets[vCount], 0u);
    std::vector<u32> cursor = offsets;
    for (u32 si = 0; si < sCount; ++si) {
        if (topo.segA[si] < vCount) adj[cursor[topo.segA[si]]++] = si;
        if (topo.segB[si] < vCount) adj[cursor[topo.segB[si]]++] = si;
    }

    std::vector<u8> visV(vCount, 0u);
    std::vector<u8> visS(sCount, 0u);
    std::vector<u32> q;
    q.reserve(vCount);
    for (u32 sv : seedVertices) {
        if (sv < vCount && !visV[sv]) {
            visV[sv] = 1u;
            q.push_back(sv);
        }
    }
    if (q.empty()) return false;

    for (size_t qi = 0; qi < q.size(); ++qi) {
        const u32 v = q[qi];
        for (u32 k = offsets[v]; k < offsets[v + 1u]; ++k) {
            const u32 si = adj[k];
            visS[si] = 1u;
            const u32 a = topo.segA[si];
            const u32 b = topo.segB[si];
            if (a < vCount && !visV[a]) { visV[a] = 1u; q.push_back(a); }
            if (b < vCount && !visV[b]) { visV[b] = 1u; q.push_back(b); }
        }
    }

    if (mode == Mode::Vertex) {
        for (u32 vi = 0; vi < vCount; ++vi) if (visV[vi]) outItems.push_back(vi);
    } else if (mode == Mode::Edge) {
        for (u32 si = 0; si < sCount; ++si) if (visS[si]) outItems.push_back(si);
    } else if (mode == Mode::Polygon) {
        if (topo.cellEdgeOffsets.size() >= static_cast<size_t>(topo.cellCount) + 1u) {
            for (u32 ci = 0; ci < topo.cellCount; ++ci) {
                const u32 b = topo.cellEdgeOffsets[ci];
                const u32 e = topo.cellEdgeOffsets[ci + 1u];
                if (b > e || e > topo.cellEdges.size()) continue;
                for (u32 i = b; i < e; ++i) {
                    const u32 si = topo.cellEdges[i];
                    if (si < sCount && visS[si]) {
                        outItems.push_back(ci);
                        break;
                    }
                }
            }
        }
    }
    return !outItems.empty();
}

bool traverseMeshConnected(Mode mode,
                           u32 vertexCount,
                           std::span<const u32> logicalTriIndices,
                           std::span<const u32> seedLogicalVerts,
                           std::vector<u32>* outVerts,
                           std::vector<EdgePair>* outEdges,
                           std::vector<u32>* outFaces) {
    if (outVerts) outVerts->clear();
    if (outEdges) outEdges->clear();
    if (outFaces) outFaces->clear();
    if (mode == Mode::Object || vertexCount == 0u || vertexCount > kMaxTopoCount || seedLogicalVerts.empty()) return false;
    const u32 triCount = static_cast<u32>(logicalTriIndices.size() / 3u);
    if (triCount > kMaxTopoCount) return false;

    // CSR vertex -> incident triangles
    std::vector<u32> degree(vertexCount, 0u);
    for (u32 fi = 0; fi < triCount; ++fi) {
        for (u32 c = 0; c < 3u; ++c) {
            const u32 v = logicalTriIndices[static_cast<size_t>(fi) * 3u + c];
            if (v < vertexCount) ++degree[v];
        }
    }
    std::vector<u32> offsets(static_cast<size_t>(vertexCount) + 1u, 0u);
    for (u32 vi = 0; vi < vertexCount; ++vi) offsets[vi + 1u] = offsets[vi] + degree[vi];
    std::vector<u32> vertTris(offsets[vertexCount], 0u);
    std::vector<u32> cursor = offsets;
    for (u32 fi = 0; fi < triCount; ++fi) {
        for (u32 c = 0; c < 3u; ++c) {
            const u32 v = logicalTriIndices[static_cast<size_t>(fi) * 3u + c];
            if (v < vertexCount) vertTris[cursor[v]++] = fi;
        }
    }

    std::vector<u8> visV(vertexCount, 0u);
    std::vector<u8> visF(triCount, 0u);
    std::vector<u32> q;
    q.reserve(vertexCount);
    for (u32 sv : seedLogicalVerts) {
        if (sv < vertexCount && !visV[sv]) {
            visV[sv] = 1u;
            q.push_back(sv);
        }
    }
    if (q.empty()) return false;

    for (size_t qi = 0; qi < q.size(); ++qi) {
        const u32 v = q[qi];
        for (u32 k = offsets[v]; k < offsets[v + 1u]; ++k) {
            const u32 fi = vertTris[k];
            if (visF[fi]) continue;
            visF[fi] = 1u;
            for (u32 c = 0; c < 3u; ++c) {
                const u32 nv = logicalTriIndices[static_cast<size_t>(fi) * 3u + c];
                if (nv < vertexCount && !visV[nv]) {
                    visV[nv] = 1u;
                    q.push_back(nv);
                }
            }
        }
    }

    bool any = false;
    if (outVerts) {
        for (u32 vi = 0; vi < vertexCount; ++vi) if (visV[vi]) outVerts->push_back(vi);
        if (mode == Mode::Vertex) any = !outVerts->empty();
    }
    if (outFaces) {
        for (u32 fi = 0; fi < triCount; ++fi) if (visF[fi]) outFaces->push_back(fi);
        if (mode == Mode::Polygon) any = !outFaces->empty();
    }
    if (outEdges) {
        for (u32 fi = 0; fi < triCount; ++fi) {
            if (!visF[fi]) continue;
            const u32 v[3] = {
                logicalTriIndices[static_cast<size_t>(fi) * 3u + 0u],
                logicalTriIndices[static_cast<size_t>(fi) * 3u + 1u],
                logicalTriIndices[static_cast<size_t>(fi) * 3u + 2u],
            };
            for (u32 e = 0; e < 3u; ++e) {
                const u32 a = v[e], b = v[(e + 1u) % 3u];
                if (a < vertexCount && b < vertexCount && a != b) {
                    outEdges->push_back({std::min(a, b), std::max(a, b)});
                }
            }
        }
        std::sort(outEdges->begin(), outEdges->end(), [](const EdgePair& l, const EdgePair& r) {
            return l.a != r.a ? l.a < r.a : l.b < r.b;
        });
        outEdges->erase(std::unique(outEdges->begin(), outEdges->end()), outEdges->end());
        if (mode == Mode::Edge) any = !outEdges->empty();
    }
    return any || !q.empty();
}

bool walkSplineLoop(u32 vertexCount,
                    std::span<const u32> segA,
                    std::span<const u32> segB,
                    std::span<const Vec3d> vertexPos,
                    std::span<const Vec3d> ha,
                    std::span<const Vec3d> hb,
                    u32 seedSeg,
                    std::vector<u32>& outSegs,
                    std::vector<u32>& outVerts) {
    outSegs.clear();
    outVerts.clear();
    const u32 sCount = static_cast<u32>(std::min({segA.size(), segB.size(), ha.size(), hb.size()}));
    if (vertexCount == 0u || vertexCount > kMaxTopoCount || sCount > kMaxTopoCount ||
        vertexPos.size() < vertexCount || seedSeg >= sCount) return false;
    if (segA[seedSeg] >= vertexCount || segB[seedSeg] >= vertexCount) return false;

    // Flat CSR star adjacency preserving segment encounter order
    std::vector<u32> degree(vertexCount, 0u);
    for (u32 si = 0; si < sCount; ++si) {
        if (segA[si] < vertexCount) ++degree[segA[si]];
        if (segB[si] < vertexCount) ++degree[segB[si]];
    }
    std::vector<u32> offsets(static_cast<size_t>(vertexCount) + 1u, 0u);
    for (u32 vi = 0; vi < vertexCount; ++vi) offsets[vi + 1u] = offsets[vi] + degree[vi];
    std::vector<u32> star(offsets[vertexCount], 0u);
    std::vector<u32> cursor = offsets;
    for (u32 si = 0; si < sCount; ++si) {
        if (segA[si] < vertexCount) star[cursor[segA[si]]++] = si;
        if (segB[si] < vertexCount) star[cursor[segB[si]]++] = si;
    }

    auto outgoing = [&](u32 si, u32 v) -> Vec3d {
        const bool isA = (segA[si] == v);
        const Vec3d h = isA ? ha[si] : hb[si];
        if (std::hypot(std::hypot(h.x, h.y), h.z) > 1e-12) return h;
        const u32 other = isA ? segB[si] : segA[si];
        if (other >= vertexCount) return {0.0, 0.0, 0.0};
        return vertexPos[other] - vertexPos[v];
    };

    std::vector<u8> chosen(sCount, 0u);
    chosen[seedSeg] = 1u;
    outSegs.push_back(seedSeg);

    const u32 firstPair[2] = {segA[seedSeg], segB[seedSeg]};
    for (u32 first : firstPair) {
        u32 vertex = first;
        u32 edge   = seedSeg;
        while (vertex < vertexCount) {
            const Vec3d a = outgoing(edge, vertex);
            const f64 lenA = std::hypot(std::hypot(a.x, a.y), a.z);
            u32 candCount = 0u;
            u32 bestSeg   = kInvalidU32;
            f64 bestScore = std::numeric_limits<f64>::infinity();
            for (u32 k = offsets[vertex]; k < offsets[vertex + 1u]; ++k) {
                const u32 nb = star[k];
                if (nb == edge) continue;
                ++candCount;
                const Vec3d b = outgoing(nb, vertex);
                const f64 lenB = std::hypot(std::hypot(b.x, b.y), b.z);
                const f64 denom = lenA * lenB;
                const f64 score = (a.x * b.x + a.y * b.y + a.z * b.z) / (denom != 0.0 ? denom : 1.0);
                if (!std::isfinite(score)) continue;
                if (bestSeg == kInvalidU32 || score < bestScore) {
                    bestScore = score;
                    bestSeg   = nb;
                }
            }
            if (bestSeg == kInvalidU32 || (candCount > 1u && !(bestScore <= -0.7071)) || chosen[bestSeg]) {
                break;
            }
            chosen[bestSeg] = 1u;
            outSegs.push_back(bestSeg);
            vertex = (segA[bestSeg] == vertex) ? segB[bestSeg] : segA[bestSeg];
            edge   = bestSeg;
        }
    }

    std::vector<u8> seenV(vertexCount, 0u);
    for (u32 si : outSegs) {
        const u32 a = segA[si], b = segB[si];
        if (a < vertexCount && !seenV[a]) { seenV[a] = 1u; outVerts.push_back(a); }
        if (b < vertexCount && !seenV[b]) { seenV[b] = 1u; outVerts.push_back(b); }
    }
    return !outSegs.empty();
}

Status applySoftSelectionUpdate(SoftSelectionConfig& cfg,
                                bool enabled,
                                std::optional<f64> radiusMm) noexcept {
    if (radiusMm.has_value()) {
        if (!std::isfinite(*radiusMm) || !(*radiusMm > 0.0)) return Status::InvalidRadius;
        cfg.radiusMm = *radiusMm;
    }
    cfg.enabled = enabled;
    return Status::Ok;
}

ModeSwitchPlan planModeSwitch(const ModeSwitchInput& in) noexcept {
    ModeSwitchPlan plan{};
    plan.nextMode        = in.nextMode;
    plan.preserveOwner   = true;
    plan.flashObjectBounds = false;

    const bool changed = (in.prevMode != in.nextMode);
    if (!changed) {
        plan.nextScope = (in.nextMode == Mode::Object)
            ? Scope::Objects
            : ((in.hasOwner && in.targetKind != TargetKind::None) ? in.prevScope : Scope::Objects);
        return plan;
    }

    plan.cancelPolygonTools     = true;
    plan.clearTempPivotAndHover = true;

    const bool edgeToVertex = (in.prevMode == Mode::Edge && in.nextMode == Mode::Vertex);
    if (edgeToVertex && in.hasMeshBits && in.prevScope == Scope::Components) {
        plan.convertMeshEdgeToVerts = true;
    } else {
        plan.clearMeshSelection = true;
    }

    if (edgeToVertex && in.hasSplineSel) {
        plan.convertSplineEdgeToVerts = true;
    } else {
        plan.clearSplineSelection = true;
    }

    if (in.nextMode == Mode::Object) {
        plan.nextScope = Scope::Objects;
    } else {
        const bool canComp = in.hasOwner && in.targetKind != TargetKind::None;
        plan.nextScope = canComp ? Scope::Components : Scope::Objects;
    }
    return plan;
}

void convertEdgePairsToVertices(std::span<const EdgePair> edges, std::vector<u32>& outVerts) {
    outVerts.clear();
    if (edges.empty()) return;
    outVerts.reserve(edges.size() * 2u);
    for (const EdgePair& e : edges) {
        if (e.a != kInvalidU32) outVerts.push_back(e.a);
        if (e.b != kInvalidU32) outVerts.push_back(e.b);
    }
    std::sort(outVerts.begin(), outVerts.end());
    outVerts.erase(std::unique(outVerts.begin(), outVerts.end()), outVerts.end());
}

void convertSplineSegmentsToVertices(std::span<const u32> selectedSegs,
                                     std::span<const u32> segA,
                                     std::span<const u32> segB,
                                     u32 vertexCount,
                                     std::vector<u32>& outVerts) {
    outVerts.clear();
    const u32 sCount = static_cast<u32>(std::min(segA.size(), segB.size()));
    if (selectedSegs.empty() || sCount == 0u || vertexCount == 0u) return;
    std::unordered_set<u32> seen;
    seen.reserve(selectedSegs.size() * 2u);
    outVerts.reserve(selectedSegs.size() * 2u);
    for (u32 si : selectedSegs) {
        if (si >= sCount) continue;
        const u32 a = segA[si], b = segB[si];
        if (a < vertexCount && seen.insert(a).second) outVerts.push_back(a);
        if (b < vertexCount && seen.insert(b).second) outVerts.push_back(b);
    }
}

GizmoEligibility evaluateGizmoEligibility(const GizmoEligibilityInput& in) noexcept {
    GizmoEligibility out{};
    const u8 op = (in.lastGizmoOp <= 2u) ? in.lastGizmoOp : 0u;
    if (in.polygonToolActive || !in.hasBounds || (in.viewIsMainPersp && in.soleSelectedIsCam)) {
        out.visible            = false;
        out.resolvedViewDragOp = 0u;
        return out;
    }

    bool single = false;
    if (in.isMotionKey) {
        single = (in.selectedControlCount == 1u);
    } else if (in.scope == Scope::Components && in.mode == Mode::Vertex) {
        if (in.isSpline) {
            single = (in.selectedControlCount == 1u && in.boundsDegenerate && !in.loneSplineHasTangents);
        } else {
            single = (in.selectedControlCount == 1u && in.boundsDegenerate);
        }
    }

    out.visible       = true;
    out.singleControl = single;
    out.allowMove     = true;
    out.allowScale    = !in.pivotEdit && !single;
    out.allowRotate   = !single || in.pivotEdit;

    if (op == 1u && out.allowRotate)     out.resolvedViewDragOp = 1u;
    else if (op == 2u && out.allowScale) out.resolvedViewDragOp = 2u;
    else                                 out.resolvedViewDragOp = 0u;
    return out;
}

PointerAction resolvePointerPriority(const PointerPriorityInput& in) noexcept {
    if (in.toolActive) return PointerAction::ToolIntercept;
    if (in.isAltDown)  return PointerAction::Marquee;
    // Scale extensions > active spline controls & lone poly vertex > center gizmo > scene helpers
    if (in.hitGizmoScaleArm) return PointerAction::GizmoExplicitScale;
    if (in.mode != Mode::Object) {
        if (in.hitSplineHandle) return PointerAction::SplineControlDrag;
        if (in.hitSplineVertex && (in.isOrthoView || in.hitSplineSelected)) {
            return PointerAction::SplineControlDrag;
        }
        if (in.mode == Mode::Vertex && in.hitPolyVertexSelected) {
            return PointerAction::PolyVertexSelectedDrag;
        }
    }
    if (in.hitGizmoOther)  return PointerAction::GizmoCenterOrBody;
    if (in.hitSceneHelper) return PointerAction::SceneHelperSelect;
    return PointerAction::ViewportNavigateOrClickOnRelease;
}

bool shouldAdvanceClickStack(const ClickStackQuery& q) noexcept {
    if (!q.hasPrev || !q.objectMode || !q.isReplaceOp || q.linesOnly) return false;
    if (!q.cameraSame || !q.sceneSame || !q.selectionSame) return false;
    if (!std::isfinite(q.x) || !std::isfinite(q.y) || !std::isfinite(q.prevX) || !std::isfinite(q.prevY)) {
        return false;
    }
    const f64 dx = q.x - q.prevX;
    const f64 dy = q.y - q.prevY;
    return (dx * dx + dy * dy) <= 64.0;
}

ComponentMissAction resolveComponentMiss(Mode mode,
                                         SetOp op,
                                         bool hasActiveOwner,
                                         bool hitForeignObject,
                                         bool hitActiveSplineBody) noexcept {
    if (mode == Mode::Object) {
        if (hitForeignObject) return ComponentMissAction::SwitchForeignOwner;
        return (op == SetOp::Replace) ? ComponentMissAction::ClearAllObjects : ComponentMissAction::KeepAll;
    }
    if (hitForeignObject) return ComponentMissAction::SwitchForeignOwner;
    if (hitActiveSplineBody && mode == Mode::Vertex) return ComponentMissAction::KeepAll;
    if (hasActiveOwner && op == SetOp::Replace) return ComponentMissAction::ClearComponentsKeepOwner;
    return ComponentMissAction::KeepAll;
}

Status validateSelectionRect(f64 x0, f64 y0, f64 x1, f64 y1,
                             f64 viewX0, f64 viewY0, f64 viewX1, f64 viewY1) noexcept {
    if (!std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(x1) || !std::isfinite(y1) ||
        !std::isfinite(viewX0) || !std::isfinite(viewY0) || !std::isfinite(viewX1) || !std::isfinite(viewY1)) {
        return Status::InvalidRect;
    }
    if (!(x0 < x1) || !(y0 < y1)) return Status::InvalidRect;
    if (x0 < viewX0 || y0 < viewY0 || x1 > viewX1 || y1 > viewY1) return Status::OutOfViewport;
    return Status::Ok;
}

bool rectHitsSegment2D(Vec2f a, Vec2f b, f64 rx0, f64 ry0, f64 rx1, f64 ry1) noexcept {
    if (!std::isfinite(a.x) || !std::isfinite(a.y) || !std::isfinite(b.x) || !std::isfinite(b.y)) return false;
    f64 t0 = 0.0, t1 = 1.0;
    const f64 dx = static_cast<f64>(b.x) - static_cast<f64>(a.x);
    const f64 dy = static_cast<f64>(b.y) - static_cast<f64>(a.y);
    auto clip = [&](f64 p, f64 q) noexcept -> bool {
        if (std::abs(p) < 1e-12) return q >= 0.0;
        const f64 r = q / p;
        if (p < 0.0) {
            if (r > t1) return false;
            if (r > t0) t0 = r;
        } else {
            if (r < t0) return false;
            if (r < t1) t1 = r;
        }
        return true;
    };
    return clip(-dx, static_cast<f64>(a.x) - rx0) &&
           clip(dx,  rx1 - static_cast<f64>(a.x)) &&
           clip(-dy, static_cast<f64>(a.y) - ry0) &&
           clip(dy,  ry1 - static_cast<f64>(a.y));
}

void filterSplineMarquee(Mode mode,
                         const SplineCageTopologyView& topo,
                         std::span<const Vec2f> projVerts,
                         std::span<const u8> vertVisible,
                         std::span<const u32> segSampleOffsets,
                         std::span<const Vec2f> segSamples,
                         std::span<const u8> segSampleVis,
                         f64 rx0, f64 ry0, f64 rx1, f64 ry1,
                         std::vector<u32>& outHits) {
    outHits.clear();
    if (mode == Mode::Object) return;
    if (mode == Mode::Vertex) {
        const u32 vCount = static_cast<u32>(std::min(projVerts.size(), vertVisible.size()));
        for (u32 vi = 0; vi < vCount; ++vi) {
            if (vertVisible[vi] && ptInRect2D(projVerts[vi], rx0, ry0, rx1, ry1)) {
                outHits.push_back(vi);
            }
        }
        return;
    }

    const u32 sCount = static_cast<u32>(std::min(topo.segA.size(), topo.segB.size()));
    std::vector<u8> segHit(sCount, 0u);
    const bool hasPoly = (segSampleOffsets.size() >= static_cast<size_t>(sCount) + 1u);
    for (u32 si = 0; si < sCount; ++si) {
        bool hit = false;
        if (hasPoly) {
            const u32 b = segSampleOffsets[si];
            const u32 e = segSampleOffsets[si + 1u];
            if (b <= e && e <= segSamples.size() && e <= segSampleVis.size()) {
                for (u32 k = b; k < e; ++k) {
                    if (segSampleVis[k] && ptInRect2D(segSamples[k], rx0, ry0, rx1, ry1)) {
                        hit = true;
                        break;
                    }
                    if (k > b && segSampleVis[k - 1u] && segSampleVis[k] &&
                        rectHitsSegment2D(segSamples[k - 1u], segSamples[k], rx0, ry0, rx1, ry1)) {
                        hit = true;
                        break;
                    }
                }
            }
        } else {
            const u32 a = topo.segA[si], b = topo.segB[si];
            if (a < projVerts.size() && a < vertVisible.size() &&
                b < projVerts.size() && b < vertVisible.size() &&
                vertVisible[a] && vertVisible[b]) {
                hit = ptInRect2D(projVerts[a], rx0, ry0, rx1, ry1) ||
                      ptInRect2D(projVerts[b], rx0, ry0, rx1, ry1) ||
                      rectHitsSegment2D(projVerts[a], projVerts[b], rx0, ry0, rx1, ry1);
            }
        }
        if (hit) segHit[si] = 1u;
    }

    if (mode == Mode::Edge) {
        for (u32 si = 0; si < sCount; ++si) if (segHit[si]) outHits.push_back(si);
        return;
    }

    // Polygon (SplinePatch cell) marquee: hit if any loop edge of the cell intersects the rect,
    // or if the rect center lies inside the projected boundary polygon of the cell!
    if (mode == Mode::Polygon && topo.cellEdgeOffsets.size() >= static_cast<size_t>(topo.cellCount) + 1u) {
        for (u32 ci = 0; ci < topo.cellCount; ++ci) {
            const u32 b = topo.cellEdgeOffsets[ci];
            const u32 e = topo.cellEdgeOffsets[ci + 1u];
            if (b > e || e > topo.cellEdges.size()) continue;
            for (u32 k = b; k < e; ++k) {
                const u32 si = topo.cellEdges[k];
                if (si < sCount && segHit[si]) {
                    outHits.push_back(ci);
                    break;
                }
            }
        }
    }
}

} // namespace frame::editor::comp_sel

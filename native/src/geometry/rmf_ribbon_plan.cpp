#include "geometry/rmf_ribbon_plan.hpp"
#include "geometry/fast_patch_topology.hpp"
#include "geometry/spline_sampling.hpp"

#include <algorithm>
#include <bit>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace frame {

bool buildRmfRibbonPlan(const SplineCageData& cage,
                        const SplinePatchOptions& options,
                        RmfRibbonPlan& outPlan,
                        std::string* outError) {
    outPlan = RmfRibbonPlan{};
    if (cage.vertices.empty() || cage.segments.empty()) {
        if (outError) *outError = "Spline cage has no vertices or segments";
        return false;
    }

    const f64 scale = options.coordScale > 0.0 ? options.coordScale : 1.0;

    std::vector<SplineCell> resolvedCells;
    if (!cage.sourceCells.empty()) {
        resolvedCells = cage.sourceCells;
    } else if (std::abs(scale - 1.0) > 1e-12) {
        SplineCageData scaledCage = cage;
        for (auto& v : scaledCage.vertices) v.pos = v.pos * scale;
        for (auto& s : scaledCage.segments) {
            s.ha = s.ha * scale;
            s.hb = s.hb * scale;
        }
        resolvedCells = resolveSplineCells(scaledCage);
    } else {
        resolvedCells = resolveSplineCells(cage);
    }
    if (resolvedCells.empty()) {
        if (outError) *outError = "Spline cage produced no surface cells";
        return false;
    }

    fast_patch::FastPatchCageInput input;
    input.approxAngle = cage.approxAngle;
    input.vertices.reserve(cage.vertices.size());
    for (const auto& v : cage.vertices) {
        input.vertices.push_back(v.pos * scale);
    }

    std::unordered_map<std::string, u32> seqMap;
    input.sequences.reserve(cage.sequences.size());
    for (size_t i = 0; i < cage.sequences.size(); ++i) {
        const auto& q = cage.sequences[i];
        seqMap.emplace(q.id, static_cast<u32>(i));
        input.sequences.push_back({q.closed, q.segments});
    }

    input.edges.reserve(cage.segments.size());
    for (const auto& seg : cage.segments) {
        fast_patch::FastPatchEdgeInput e;
        e.id = seg.id;
        e.a = seg.a;
        e.b = seg.b;
        e.ha = seg.ha * scale;
        e.hb = seg.hb * scale;
        if (!seg.sequence.empty()) {
            auto it = seqMap.find(seg.sequence);
            if (it != seqMap.end()) e.sequenceIndex = it->second;
        }
        if (seg.approxAngle.has_value()) {
            e.hasApproxAngle = true;
            e.approxAngle = *seg.approxAngle;
        }
        input.edges.push_back(std::move(e));
    }

    input.fills.reserve(resolvedCells.size());
    for (const auto& cell : resolvedCells) {
        fast_patch::FastPatchCellInput f;
        f.grid = cell.gridKind == 2u ? fast_patch::FastPatchGridKind::Lathe
               : cell.gridKind == 1u ? fast_patch::FastPatchGridKind::Other
                                     : fast_patch::FastPatchGridKind::None;
        if (cell.hasPlanar) f.planar = cell.planar;
        f.loops.reserve(cell.loops.size());
        for (const auto& loop : cell.loops) {
            std::vector<fast_patch::FastPatchLoopRef> outLoop;
            outLoop.reserve(loop.size());
            for (const auto& ref : loop) {
                outLoop.push_back({ref.edge, ref.reversed});
            }
            f.loops.push_back(std::move(outLoop));
        }
        input.fills.push_back(std::move(f));
    }

    fast_patch::FastPatchCompileOptions fpOpts;
    fpOpts.mode = (options.mode == SplinePatchMode::Organic)
                      ? fast_patch::FastPatchMode::Organic
                      : fast_patch::FastPatchMode::Cad;
    fpOpts.subdiv = options.subdiv;
    fpOpts.lodScale = options.lodScale;
    fpOpts.cacheParameters = false;
    fpOpts.rewriteBoundaryKnotTasks = false;
    fpOpts.writeAllFlatCapTasks = true;
    fpOpts.computeBoundaryPositions = true;
    fpOpts.computeWirePack = false;
    fpOpts.computeHardEdges = false;

    if (options.patchUV) {
        fpOpts.hasPatchUv = true;
        fpOpts.patchUvByIndex.reserve(options.patchUV->byIndex.size());
        for (const auto& entry : options.patchUV->byIndex) {
            std::vector<Vec2d> converted;
            converted.reserve(entry.size());
            for (const auto& uv : entry) converted.push_back({uv.x, uv.y});
            fpOpts.patchUvByIndex.push_back(std::move(converted));
        }
        fpOpts.patchUvByKey.reserve(options.patchUV->byKey.size());
        for (const auto& [k, entry] : options.patchUV->byKey) {
            std::vector<Vec2d> converted;
            converted.reserve(entry.size());
            for (const auto& uv : entry) converted.push_back({uv.x, uv.y});
            fpOpts.patchUvByKey.emplace_back(k, std::move(converted));
        }
    }

    fast_patch::FastPatchTopologyResult result;
    if (!fast_patch::compileFastPatchTopology(input, fpOpts, result, outError)) {
        return false;
    }

    const u32 totalEdgeCount = result.baseEdgeCount + static_cast<u32>(result.virtualEdgeEndpoints.size() / 2);
    outPlan.mode = options.mode;
    outPlan.effectiveSubdiv = result.subdiv;
    if (options.outLodProfile && options.lodScale == 1.0f)
        *options.outLodProfile = {result.subdiv, result.avgPatchSize};
    outPlan.lodScale = options.lodScale;
    outPlan.edgeCount = totalEdgeCount;
    outPlan.cellCount = result.gpuCellCount;
    outPlan.aliasCount = result.aliasCount;
    outPlan.triCount = result.triangleCount;
    outPlan.hasAuthoredUv = (options.patchUV != nullptr);

    outPlan.cageVerts.resize(input.vertices.size());
    for (size_t i = 0; i < input.vertices.size(); ++i) {
        const Vec3d& p = input.vertices[i];
        outPlan.cageVerts[i] = {static_cast<f32>(p.x), static_cast<f32>(p.y), static_cast<f32>(p.z), 0.0f};
    }

    const bool isOrganic = (options.mode == SplinePatchMode::Organic);
    // Organic mode appends 16 cumulative length+tangent-turn density floats (4 Vec4f) per edge
    // right after the 2*totalEdgeCount handle records, matching index.html packOrganicDensity 1:1.
    outPlan.cageEdges.assign(static_cast<size_t>(totalEdgeCount) * (isOrganic ? 6u : 2u), {0.0f, 0.0f, 0.0f, 0.0f});
    for (u32 i = 0; i < result.baseEdgeCount; ++i) {
        const auto& e = input.edges[i];
        outPlan.cageEdges[static_cast<size_t>(i) * 2u] = {
            static_cast<f32>(e.ha.x), static_cast<f32>(e.ha.y), static_cast<f32>(e.ha.z), std::bit_cast<f32>(e.a)};
        outPlan.cageEdges[static_cast<size_t>(i) * 2u + 1u] = {
            static_cast<f32>(e.hb.x), static_cast<f32>(e.hb.y), static_cast<f32>(e.hb.z), std::bit_cast<f32>(e.b)};
    }
    const size_t virtCount = result.virtualEdgeEndpoints.size() / 2;
    for (size_t i = 0; i < virtCount; ++i) {
        const u32 va = result.virtualEdgeEndpoints[i * 2];
        const u32 vb = result.virtualEdgeEndpoints[i * 2 + 1];
        const size_t base = (static_cast<size_t>(result.baseEdgeCount) + i) * 2u;
        outPlan.cageEdges[base] = {0.0f, 0.0f, 0.0f, std::bit_cast<f32>(va)};
        outPlan.cageEdges[base + 1u] = {0.0f, 0.0f, 0.0f, std::bit_cast<f32>(vb)};
    }
    if (isOrganic && totalEdgeCount > 0u && !outPlan.cageVerts.empty()) {
        if (!spline_sampling::packOrganicEdgeDensities(&outPlan.cageVerts[0].x,
                                                       static_cast<u32>(outPlan.cageVerts.size()),
                                                       &outPlan.cageEdges[0].x,
                                                       totalEdgeCount,
                                                       0u,
                                                       totalEdgeCount)) {
            if (outError) *outError = "Failed to pack Organic edge density tables";
            outPlan = RmfRibbonPlan{};
            return false;
        }
    }

    outPlan.cellDefs = std::move(result.cellDefs);
    outPlan.aliasTasks = std::move(result.aliasTasks);

    outPlan.aliasUvs.resize(outPlan.aliasCount, {0.0f, 0.0f});
    outPlan.aliasEdgeFlags.resize(outPlan.aliasCount, 0u);
    for (u32 i = 0; i < outPlan.aliasCount; ++i) {
        u32* task = outPlan.aliasTasks.data() + static_cast<size_t>(i) * 4u;
        const u32 cell = task[0] & 0x7fffffffu;
        if (cell >= outPlan.cellCount) {
            if (outError) *outError = "Alias task references invalid cell index";
            outPlan = RmfRibbonPlan{};
            return false;
        }
        const u32 origV = task[1];
        if (origV < result.boundaryPositions.size()) {
            const Vec3d& bp = result.boundaryPositions[origV];
            outPlan.aliasEdgeFlags[i] = 1u;
            outPlan.exactBoundaryPosOverrides.emplace_back(
                i, Vec3f{static_cast<f32>(bp.x), static_cast<f32>(bp.y), static_cast<f32>(bp.z)});
        }
        if (!outPlan.hasAuthoredUv && outPlan.cellDefs[static_cast<size_t>(cell) * 8u] != 6u) {
            outPlan.aliasUvs[i] = {std::bit_cast<f32>(task[2]), std::bit_cast<f32>(task[3])};
        }
        // Assign unique alias destination so csEvalAliases/csOrganicEval/analytic validation agree 1:1.
        task[1] = i;
    }

    if (outPlan.hasAuthoredUv && result.uv.size() == result.renderIndices.size() * 2u) {
        for (size_t k = 0; k < result.renderIndices.size(); ++k) {
            const u32 alias = result.renderIndices[k];
            if (alias < outPlan.aliasCount) {
                outPlan.aliasUvs[alias] = {result.uv[k * 2u], result.uv[k * 2u + 1u]};
            }
        }
    }

    outPlan.triCellIds.assign(outPlan.triCount, 0u);
    for (size_t fi = 0; fi < resolvedCells.size(); ++fi) {
        const u32 first = result.faceRanges[fi * 2u];
        const u32 count = result.faceRanges[fi * 2u + 1u];
        if (static_cast<u64>(first) + count > outPlan.triCount) {
            if (outError) *outError = "Face range exceeds triangle count";
            outPlan = RmfRibbonPlan{};
            return false;
        }
        std::fill_n(outPlan.triCellIds.begin() + first, count, static_cast<u32>(fi));
    }

    auto edgeKey = [](u32 a, u32 b) -> u64 {
        const u32 lo = a < b ? a : b;
        const u32 hi = a < b ? b : a;
        return (static_cast<u64>(lo) << 32u) | static_cast<u64>(hi);
    };
    std::unordered_set<u64> rim;
    rim.reserve(result.cageEdgePairs.size() / 2);
    for (size_t i = 0; i + 1 < result.cageEdgePairs.size(); i += 2) {
        rim.insert(edgeKey(result.cageEdgePairs[i], result.cageEdgePairs[i + 1]));
    }

    outPlan.triEdgeFlags.assign(outPlan.triCount, 0u);
    for (u32 t = 0; t < outPlan.triCount; ++t) {
        const u32 v0 = result.indices[static_cast<size_t>(t) * 3u];
        const u32 v1 = result.indices[static_cast<size_t>(t) * 3u + 1u];
        const u32 v2 = result.indices[static_cast<size_t>(t) * 3u + 2u];
        u8 mask = 0u;
        if (rim.contains(edgeKey(v1, v2))) mask |= 1u;
        if (rim.contains(edgeKey(v2, v0))) mask |= 2u;
        if (rim.contains(edgeKey(v0, v1))) mask |= 4u;
        outPlan.triEdgeFlags[t] = mask;
    }

    outPlan.indices = std::move(result.renderIndices);
    return true;
}

} // namespace frame

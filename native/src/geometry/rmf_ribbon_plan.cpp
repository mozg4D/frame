#include "geometry/rmf_ribbon_plan.hpp"
#include "geometry/fast_patch_topology.hpp"
#include "geometry/spline_sampling.hpp"
#include "geometry/mesh_incidence.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace frame {

static bool compileRibbonTopology(const SplineCageData& cage, const SplinePatchOptions& options,
                                  fast_patch::FastPatchCageInput& input, fast_patch::FastPatchTopologyResult& result,
                                  bool boundaries, std::string* outError) {
    if (cage.vertices.empty() || cage.segments.empty()) {
        if (outError) *outError = "Spline cage has no vertices or segments";
        return false;
    }

    const f64 scale = options.coordScale > 0.0 ? options.coordScale : 1.0;

    std::vector<SplineCell> inferred;
    if (cage.sourceCells.empty()) {
        if (std::abs(scale - 1.0) > 1e-12) {
            SplineCageData scaledCage = cage;
            rescaleSplineCage(scaledCage, scale);
            inferred = resolveSplineCells(scaledCage);
        } else {
            inferred = resolveSplineCells(cage);
        }
    }
    const auto& resolvedCells = cage.sourceCells.empty() ? inferred : cage.sourceCells;
    if (resolvedCells.empty()) {
        if (outError) *outError = "Spline cage produced no surface cells";
        return false;
    }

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
    fpOpts.computeBoundaryPositions = boundaries;
    fpOpts.computeWirePack = false;
    fpOpts.computeHardEdges = boundaries;

    if (options.patchUV) {
        fpOpts.hasPatchUv = true;
        fpOpts.patchUvByIndex = options.patchUV->byIndex;
        fpOpts.patchUvByKey.assign(options.patchUV->byKey.begin(), options.patchUV->byKey.end());
    }

    return fast_patch::compileFastPatchTopology(input, fpOpts, result, outError);
}

static bool takeIncidence(fast_patch::FastPatchTopologyResult& result, size_t cells, RmfRibbonLayout& layout) {
    if (!result.hasIncidence || result.gpuCellCount < 2 || result.gpuCellCount != cells ||
        !result.virtualEdgeEndpoints.empty()) return false;
    layout.boundaryVertCount = result.boundaryVertCount;
    layout.aliasCount = result.aliasCount;
    layout.baseEdgeCount = result.baseEdgeCount;
    layout.gpuCellCount = result.gpuCellCount;
    layout.incidenceStarts = std::move(result.incidenceStarts);
    layout.incidenceCells = std::move(result.incidenceCells);
    layout.jobOffsets = std::move(result.jobOffsets);
    layout.edgeSubdivs = std::move(result.edgeSubdivs);
    layout.edgeVertOffset = std::move(result.edgeVertOffset);
    return true;
}

bool buildRmfRibbonPlan(const SplineCageData& cage,
                        const SplinePatchOptions& options,
                        RmfRibbonPlan& outPlan,
                        std::string* outError, RmfRibbonLayout* retain) {
    outPlan = RmfRibbonPlan{};
    fast_patch::FastPatchCageInput input;
    fast_patch::FastPatchTopologyResult result;
    if (!compileRibbonTopology(cage, options, input, result, true, outError)) return false;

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

    const bool keepSource = retain && takeIncidence(result, input.fills.size(), *retain);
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
        // Full DX12 writes by dispatch index. Preserve the source ID for
        // held boundaries. Standalone analytic plans use explicit destinations.
        if (!keepSource) task[1] = i;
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
    for (size_t fi = 0; fi < input.fills.size(); ++fi) {
        const u32 first = result.faceRanges[fi * 2u];
        const u32 count = result.faceRanges[fi * 2u + 1u];
        if (static_cast<u64>(first) + count > outPlan.triCount) {
            if (outError) *outError = "Face range exceeds triangle count";
            outPlan = RmfRibbonPlan{};
            return false;
        }
        std::fill_n(outPlan.triCellIds.begin() + first, count, static_cast<u32>(fi));
    }

    using geometry::edgeKey;
    outPlan.patchHardEdges = geometry::remapHardEdges(result.patchHardEdges, result.indices, result.renderIndices);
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


// Compile once from the pre-drag cage. Reject an ambiguous source, a
// different published tier or a topology without matching incidence rows.
bool RmfRibbonDrag::begin(const SplineCageData& before, std::span<const u32> affected,
                          const Mat4d& toPatch, const SplinePatchOptions& options,
                          const CanonicalMesh& mesh, const RmfRibbonLayout* layout) {
    *this = {};
    if (affected.empty() || mesh.positions.empty() || mesh.indices.empty() ||
        mesh.vertexEdgeFlags.size() != mesh.positions.size() || options.lodScale != 1.0f) return false;
    RmfRibbonLayout rebuilt;
    if (!layout) {
        // A non-resident or CPU-generated mesh needs an exact topology check.
        SplineCageData shifted = before;
        for (auto& v : shifted.vertices) v.pos = toPatch.transformPoint(v.pos) - mesh.localOrigin;
        for (auto& e : shifted.segments) {
            e.ha = toPatch.transformVector(e.ha);
            e.hb = toPatch.transformVector(e.hb);
        }
        auto opts = options;
        opts.coordScale = 1000.0;
        opts.patchUV = nullptr;
        fast_patch::FastPatchCageInput input;
        fast_patch::FastPatchTopologyResult result;
        if (!compileRibbonTopology(shifted, opts, input, result, false, nullptr) ||
            result.renderIndices != mesh.indices || !takeIncidence(result, input.fills.size(), rebuilt)) return false;
        rebuilt.cellDefs = std::move(result.cellDefs);
        rebuilt.aliasTasks = std::move(result.aliasTasks);
        layout = &rebuilt;
    }
    const auto& full = *layout;
    if (full.baseEdgeCount != before.segments.size() || full.aliasCount != mesh.positions.size()) return false;

    auto& jobs = fast_patch::IncidentJobs::begin();
    std::unordered_set<u32> changed(affected.begin(), affected.end());
    for (u32 e = 0; e < full.baseEdgeCount; ++e) {
        const auto& seg = before.segments[e];
        if (!changed.contains(seg.a) && !changed.contains(seg.b)) continue;
        if (!jobs.addEdge(e, seg.a, seg.b)) return false;
        for (u32 j = full.incidenceStarts[e]; j < full.incidenceStarts[e+1]; ++j) {
            const u32 ci = full.incidenceCells[j];
            const u32* offsets = full.jobOffsets.data() + 2u * ci;
            if (!jobs.addCell(ci, offsets[0], offsets[1], offsets[2], offsets[3])) return false;
        }
    }
    if (!jobs.partial(full.gpuCellCount)) return false;

    relative = toPatch;
    origin = mesh.localOrigin;
    aliasLimit = full.aliasCount;
    sourceVertices = static_cast<u32>(before.vertices.size());
    sourceEdges = full.baseEdgeCount;
    plan.mode = options.mode;
    plan.cellCount = static_cast<u32>(jobs.cells.size());
    plan.aliasCount = jobs.aliasCount;
    if (plan.cellCount > plan.cellDefs.max_size() / 8u || plan.aliasCount > plan.aliasTasks.max_size() / 4u)
        return false;
    plan.cellDefs.reserve(static_cast<size_t>(plan.cellCount) * 8u);
    plan.aliasTasks.reserve(static_cast<size_t>(plan.aliasCount) * 4u);

    // Affected cells also read stationary rails. Remap all their controls,
    // keeping the original orientation and boundary sample counts.
    std::unordered_map<u32, u32> localVertex, localEdge;
    auto vertex = [&](u32 vi) {
        auto [it, added] = localVertex.emplace(vi, static_cast<u32>(vertices.size()));
        if (added) vertices.push_back(vi);
        return it->second;
    };
    for (u32 c = 0; c < plan.cellCount; ++c) {
        const auto* row = full.cellDefs.data() + 8ull * jobs.cells[c].id;
        if (row[0] < 2 || row[0] > 5) return false;
        plan.cellDefs.insert(plan.cellDefs.end(), row, row + 8);
        for (u32 j = 0; j < row[0]; ++j) {
            auto& pack = plan.cellDefs[8u * c + 2u + j];
            const u32 id = pack >> 1;
            if (id >= full.baseEdgeCount) return false;
            auto [it, added] = localEdge.emplace(id, static_cast<u32>(edges.size()));
            if (added) {
                const auto& e = before.segments[id];
                const bool moved = changed.contains(e.a) || changed.contains(e.b);
                edges.push_back({id, vertex(e.a), vertex(e.b), 0u, full.edgeSubdivs[id], moved});
                if (moved) ++changedEdges;
            }
            pack = 2u * it->second + (pack & 1u);
        }
    }

    plan.edgeCount = static_cast<u32>(edges.size());
    plan.cageVerts.resize(vertices.size());
    plan.cageEdges.resize(edges.size() * (plan.mode == SplinePatchMode::Organic ? 6u : 2u));
    points.resize(vertices.size());
    const u32 lookup = lookupRows(plan.aliasCount);
    if (vertices.size() > UINT32_MAX - lookup) return false;
    u32 size = static_cast<u32>(vertices.size());
    for (auto& e : edges) {
        e.start = size;
        if (!e.count || e.count - 1u > UINT32_MAX - lookup - size) return false;
        size += e.count - 1;
    }
    if (lookup + size > boundary.max_size()) return false;
    boundary.resize(lookup + size);
    auto bytes = std::as_writable_bytes(std::span(boundary).first(lookup));
    for (u32 c = 0; c < plan.cellCount; ++c) {
        const auto& cell = jobs.cells[c];
        const u32 ci = cell.id, first = cell.firstAlias, end = first + cell.aliases;
        if (end <= first || end > full.aliasCount) return false;
        if (!ranges.empty() && ranges.back().first + ranges.back().count == first) ranges.back().count += end - first;
        else ranges.push_back({first, end - first});
        for (u32 i = first; i < end; ++i) {
            const u32* src = full.aliasTasks.data() + 4ull * i;
            if ((src[0] & 0x7fffffffu) != ci) return false;
            u32 point = 0;
            const u32 v = src[1];
            if (v < sourceVertices) {
                const auto it = localVertex.find(v);
                if (it == localVertex.end()) return false;
                point = lookup + it->second;
            } else if (v < full.boundaryVertCount) {
                const auto it = std::upper_bound(full.edgeVertOffset.begin(), full.edgeVertOffset.end(), v);
                if (it == full.edgeVertOffset.begin()) return false;
                const u32 id = static_cast<u32>(it - full.edgeVertOffset.begin() - 1);
                const auto found = localEdge.find(id);
                if (found == localEdge.end()) return false;
                const auto& e = edges[found->second];
                const u32 offset = v - full.edgeVertOffset[id];
                if (offset >= e.count - 1u) return false;
                point = lookup + e.start + offset;
            }
            const auto alias = plan.aliasTasks.size() / 4u;
            std::memcpy(bytes.data() + sizeof(u32) * alias, &point, sizeof(point));
            plan.aliasTasks.insert(plan.aliasTasks.end(), {c, i, src[2], src[3]});
        }
    }
    if (plan.aliasTasks.size() != 4ull * plan.aliasCount) return false;
    if (plan.mode == SplinePatchMode::Cad) {
        const size_t tail = plan.aliasTasks.size();
        const u64 start = tail + 2ull * plan.edgeCount;
        const u64 end = start + size - vertices.size();
        if (end > UINT32_MAX || end > plan.aliasTasks.max_size() - 3u) return false;
        plan.aliasTasks.resize((static_cast<size_t>(end) + 3u) & ~size_t(3));
        for (u32 i = 0; i < edges.size(); ++i) {
            plan.aliasTasks[tail + 2*i] = static_cast<u32>(start + edges[i].start - vertices.size());
            plan.aliasTasks[tail + 2*i + 1] = edges[i].count;
        }
    }
    return true;
}

bool RmfRibbonDrag::update(const SplineCageData& current) {
    const u32 lookup = lookupRows(plan.aliasCount);
    if (current.vertices.size() != sourceVertices || current.segments.size() != sourceEdges ||
        plan.cellCount == 0 || plan.edgeCount == 0) return false;
    auto pack = [](Vec3d v, u32 i = 0u) -> Vec4f {
        return {static_cast<f32>(v.x), static_cast<f32>(v.y), static_cast<f32>(v.z), std::bit_cast<f32>(i)};
    };
    for (u32 i = 0; i < vertices.size(); ++i) {
        points[i] = (relative.transformPoint(current.vertices[vertices[i]].pos) - origin) * 1000.0;
        boundary[lookup + i] = plan.cageVerts[i] = pack(points[i]);
    }
    std::vector<fast_patch::EdgeArcSample> samples;
    for (u32 i = 0; i < edges.size(); ++i) {
        const Edge& e = edges[i];
        if (ready && !e.changed) continue;
        const auto& seg = current.segments[e.source];
        if (vertices[e.a] != seg.a || vertices[e.b] != seg.b) return false;
        const Vec3d ha = relative.transformVector(seg.ha) * 1000.0;
        const Vec3d hb = relative.transformVector(seg.hb) * 1000.0;
        plan.cageEdges[2u*i] = pack(ha, e.a);
        plan.cageEdges[2u*i + 1u] = pack(hb, e.b);
        if (plan.mode == SplinePatchMode::Organic) {
            if (!spline_sampling::packOrganicEdgeDensities(&plan.cageVerts[0].x, static_cast<u32>(vertices.size()),
                                                           &plan.cageEdges[0].x, plan.edgeCount, i, i + 1u)) return false;
            if (e.count < 2) continue;
            fast_patch::organicEdgeSamples(points[e.a], points[e.b], ha, hb, e.count, samples);
        } else {
            if (e.count < 2) continue;
            const f64 angle = seg.approxAngle.value_or(0.0) != 0.0 ? *seg.approxAngle : current.approxAngle;
            fast_patch::cadEdgeSamples(points[e.a], points[e.b], ha, hb, angle, e.count, samples);
            const u32 start = plan.aliasTasks[4u * plan.aliasCount + 2u * i];
            for (u32 j = 1; j < e.count; ++j)
                plan.aliasTasks[start + j - 1] = std::bit_cast<u32>(static_cast<f32>(samples[j].t));
        }
        for (u32 j = 1; j < e.count; ++j) boundary[lookup + e.start + j - 1] = pack(samples[j].position);
    }
    ready = true;
    return true;
}

} // namespace frame

#include "scene/morph_physics.hpp"

#include "geometry/retopology.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <unordered_map>
#include <unordered_set>

namespace frame {

namespace {

morph_math::InterpKind toMathInterp(MorphInterp interp) {
    if (interp == MorphInterp::Arc) return morph_math::InterpKind::Arc;
    if (interp == MorphInterp::Spline) return morph_math::InterpKind::Spline;
    return morph_math::InterpKind::Linear;
}

f64 poseNormalizedQ(const MorphPose& pose, f64 weightFraction) {
    const f64 mn = std::isfinite(pose.minWeight) ? pose.minWeight : 0.0;
    const f64 mx = std::isfinite(pose.maxWeight) ? pose.maxWeight : 1.0;
    return (mx > mn) ? std::lerp(mn, mx, weightFraction) : weightFraction;
}

bool isDirectLinearPose(const MorphPose& pose) {
    return pose.interp == MorphInterp::Linear && !pose.hasKeysField && pose.keys.empty() && !pose.nativeCurves;
}

std::string nextUniquePoseId(const std::vector<MorphPose>& poses) {
    u64 maxNum = poses.size();
    for (const auto& p : poses) {
        if (p.id.rfind("pose_", 0) == 0) {
            char* end = nullptr;
            const unsigned long long v = std::strtoull(p.id.c_str() + 5, &end, 10);
            if (end && *end == '\0' && v > maxNum) maxNum = static_cast<u64>(v);
        }
    }
    std::string id = "pose_" + std::to_string(maxNum + 1u);
    while (std::any_of(poses.begin(), poses.end(), [&](const MorphPose& p) { return p.id == id; })) {
        ++maxNum;
        id = "pose_" + std::to_string(maxNum + 1u);
    }
    return id;
}

morph_math::ReferenceData buildSplineRefFromCage(const SplineCageData& cage) {
    morph_math::ReferenceData ref{};
    const size_t nv = cage.vertices.size();
    const size_t ns = cage.segments.size();
    ref.vertices.reserve(nv);
    std::vector<std::string> vIds(nv);
    for (size_t vi = 0; vi < nv; ++vi) {
        vIds[vi] = !cage.vertices[vi].id.empty() ? cage.vertices[vi].id : ("v" + std::to_string(vi));
        ref.vertices.emplace_back(vIds[vi], cage.vertices[vi].pos);
    }
    ref.segments.reserve(ns);
    for (size_t si = 0; si < ns; ++si) {
        const auto& seg = cage.segments[si];
        if (seg.a >= nv || seg.b >= nv) continue;
        const std::string sid = !seg.id.empty() ? seg.id : ("e" + std::to_string(si));
        ref.segments.push_back({sid, vIds[seg.a], vIds[seg.b], seg.ha, seg.hb});
    }
    ref.freeHandles.reserve(cage.freeHandles.size());
    for (const auto& fh : cage.freeHandles) {
        if (fh.vertex >= nv) continue;
        const bool hasIn  = dot(fh.in, fh.in) > 0.0;
        const bool hasOut = dot(fh.out, fh.out) > 0.0;
        if (hasIn || hasOut) {
            ref.freeHandles.push_back({vIds[fh.vertex], hasIn, hasOut, fh.in, fh.out});
        }
    }
    return ref;
}

bool matchSplineSegId(const SplineSegment& seg, size_t si, const std::string& idStr) {
    std::string stripped = idStr;
    if (!stripped.empty() && (stripped[0] == 's' || stripped[0] == 'S' || stripped[0] == 'e' || stripped[0] == 'E')) {
        stripped.erase(stripped.begin());
    }
    const std::string fallbackId = "e" + std::to_string(si);
    return (!seg.id.empty() && (seg.id == idStr || seg.id == stripped || seg.id == ("s" + stripped) || seg.id == ("e" + stripped))) ||
           (seg.id.empty() && (idStr == fallbackId || idStr == ("s" + std::to_string(si)) || stripped == std::to_string(si)));
}

void applyHandleDeltasToCage(SplineCageData& cage, const MorphPose& pose, f64 weightScale) {
    if (pose.handleDeltas.empty() || weightScale == 0.) return;
    for (const auto& [hk, hd] : pose.handleDeltas) {
        if (hk.size() < 4u) continue;
        const bool isHa = (hk.rfind("ha:", 0) == 0);
        const bool isHb = (hk.rfind("hb:", 0) == 0);
        if (!isHa && !isHb) continue;
        const std::string idStr = hk.substr(3);
        for (size_t si = 0; si < cage.segments.size(); ++si) {
            auto& seg = cage.segments[si];
            if (matchSplineSegId(seg, si, idStr)) {
                const Vec3d delta{hd.x * weightScale, hd.y * weightScale, hd.z * weightScale};
                if (isHa) seg.ha = seg.ha + delta;
                else      seg.hb = seg.hb + delta;
                break;
            }
        }
    }
}

void addUniqueTriangleEdges(std::span<const u32> indices,
                            const std::vector<u32>* meshToLogical,
                            const std::vector<std::string>& vertexIds,
                            std::vector<morph_math::SegmentDef>& outSegments) {
    if (indices.size() < 3u || vertexIds.empty()) return;
    std::unordered_set<std::string> seenEdges;
    seenEdges.reserve(indices.size());
    for (size_t i = 0; i + 2u < indices.size(); i += 3u) {
        for (size_t k = 0; k < 3u; ++k) {
            u32 ia = indices[i + k];
            u32 ib = indices[i + ((k + 1u) % 3u)];
            if (meshToLogical) {
                if (ia >= meshToLogical->size() || ib >= meshToLogical->size()) continue;
                ia = (*meshToLogical)[ia];
                ib = (*meshToLogical)[ib];
            }
            if (ia >= vertexIds.size() || ib >= vertexIds.size() || ia == ib) continue;
            const std::string& sa = vertexIds[ia];
            const std::string& sb = vertexIds[ib];
            const std::string key = (sa < sb) ? (sa + ":" + sb) : (sb + ":" + sa);
            if (seenEdges.insert(key).second) {
                outSegments.push_back({key, sa, sb, {0.0, 0.0, 0.0}, {0.0, 0.0, 0.0}});
            }
        }
    }
}

} // namespace

// =============================================================================
// MorphTag (delegated to shared frame::morph_math kernel)
// =============================================================================

morph_math::ReferenceData MorphTag::buildReferenceData() const {
    if (isSplineDomain) {
        return buildSplineRefFromCage(restCage);
    }
    morph_math::ReferenceData ref{};
    if (!polygonLogicalAliases.empty()) {
        const size_t nl = polygonLogicalAliases.size();
        ref.vertices.reserve(nl);
        std::vector<std::string> logicalIds(nl);
        std::vector<u32> meshToLogical(restPositions.size(), kInvalidU32);
        for (size_t li = 0; li < nl; ++li) {
            logicalIds[li] = (li < polygonVertexIds.size() && !polygonVertexIds[li].empty())
                                 ? polygonVertexIds[li]
                                 : std::to_string(li);
            Vec3d pos{0.0, 0.0, 0.0};
            bool found = false;
            for (u32 alias : polygonLogicalAliases[li]) {
                if (alias < restPositions.size()) {
                    if (!found) {
                        const Vec3f& rp = restPositions[alias];
                        pos = {static_cast<f64>(rp.x), static_cast<f64>(rp.y), static_cast<f64>(rp.z)};
                        found = true;
                    }
                    meshToLogical[alias] = static_cast<u32>(li);
                }
            }
            ref.vertices.emplace_back(logicalIds[li], pos);
        }
        addUniqueTriangleEdges(restIndices, &meshToLogical, logicalIds, ref.segments);
    } else {
        const size_t nv = restPositions.size();
        ref.vertices.reserve(nv);
        std::vector<std::string> vIds(nv);
        for (size_t vi = 0; vi < nv; ++vi) {
            vIds[vi] = (vi < polygonVertexIds.size() && !polygonVertexIds[vi].empty())
                           ? polygonVertexIds[vi]
                           : std::to_string(vi);
            const Vec3f& rp = restPositions[vi];
            ref.vertices.emplace_back(vIds[vi], Vec3d{static_cast<f64>(rp.x), static_cast<f64>(rp.y), static_cast<f64>(rp.z)});
        }
        addUniqueTriangleEdges(restIndices, nullptr, vIds, ref.segments);
    }
    return ref;
}

morph_math::MorphModel MorphTag::buildMathModel(i32 isolatePoseIdx, f64 isolateFraction) const {
    morph_math::MorphModel model{};
    model.reference = buildReferenceData();

    std::vector<u32> meshToLogical;
    if (!isSplineDomain && !polygonLogicalAliases.empty()) {
        meshToLogical.assign(restPositions.size(), kInvalidU32);
        for (size_t li = 0; li < polygonLogicalAliases.size(); ++li) {
            for (u32 alias : polygonLogicalAliases[li]) {
                if (alias < meshToLogical.size()) meshToLogical[alias] = static_cast<u32>(li);
            }
        }
    }

    auto idForVert = [&](u32 vi) -> std::string {
        if (isSplineDomain) {
            if (vi >= restCage.vertices.size()) return {};
            return !restCage.vertices[vi].id.empty() ? restCage.vertices[vi].id : ("v" + std::to_string(vi));
        }
        if (!meshToLogical.empty()) {
            if (vi >= meshToLogical.size()) return {};
            const u32 li = meshToLogical[vi];
            if (li >= model.reference.vertices.size()) return {};
            return model.reference.vertices[li].first;
        }
        if (vi >= model.reference.vertices.size()) return {};
        return model.reference.vertices[vi].first;
    };

    const size_t startIdx = (isolatePoseIdx >= 0 && static_cast<size_t>(isolatePoseIdx) < poses.size())
                                ? static_cast<size_t>(isolatePoseIdx)
                                : 0u;
    const size_t endIdx = (isolatePoseIdx >= 0 && static_cast<size_t>(isolatePoseIdx) < poses.size())
                              ? (startIdx + 1u)
                              : poses.size();
    model.morphs.reserve(endIdx - startIdx);

    for (size_t pi = startIdx; pi < endIdx; ++pi) {
        const auto& pose = poses[pi];
        morph_math::MorphChannel ch{};
        ch.id = pose.id;
        ch.name = pose.name;
        ch.minVal = std::isfinite(pose.minWeight) ? pose.minWeight : 0.0;
        ch.maxVal = std::isfinite(pose.maxWeight) ? pose.maxWeight : 1.0;
        if (ch.maxVal <= ch.minVal) { ch.minVal = 0.0; ch.maxVal = 1.0; }
        ch.value = poseNormalizedQ(pose, (isolatePoseIdx >= 0) ? isolateFraction : (pose.weight / 100.));
        ch.interpolation = toMathInterp(pose.interp);
        ch.nativeCurves = pose.nativeCurves;
        ch.curveMeta = pose.curveMeta;
        ch.transformGroups = pose.transformGroups;

        if (isDirectLinearPose(pose) && (!pose.deltas.empty() || !pose.handleDeltas.empty())) {
            ch.directDeltas = true;
            ch.relativeHandles = isSplineDomain;
            std::unordered_set<std::string> seen;
            ch.deltas.reserve(pose.deltas.size() + pose.handleDeltas.size());
            for (const auto& [vi, d] : pose.deltas) {
                const std::string id = idForVert(vi);
                if (!id.empty() && seen.insert(id).second) {
                    ch.deltas.emplace_back(id, Vec3d{static_cast<f64>(d.x), static_cast<f64>(d.y), static_cast<f64>(d.z)});
                }
            }
            for (const auto& [hk, hd] : pose.handleDeltas) {
                const std::string mk = morph_math::mathKeyFromRaw(hk);
                if (!mk.empty() && seen.insert(mk).second) {
                    ch.deltas.emplace_back(mk, Vec3d{static_cast<f64>(hd.x), static_cast<f64>(hd.y), static_cast<f64>(hd.z)});
                }
            }
        } else if (!pose.keys.empty() || pose.hasKeysField || pose.nativeCurves) {
            ch.keys = pose.keys;
        } else if (!pose.deltas.empty() || !pose.handleDeltas.empty()) {
            // Exact PWA `poseCapturedKeys` parity: capture region key from posed delta target!
            morph_math::ReferenceData posedRef = model.reference;
            std::unordered_map<std::string, size_t> vLookup;
            vLookup.reserve(posedRef.vertices.size() * 2u);
            for (size_t i = 0; i < posedRef.vertices.size(); ++i) vLookup.emplace(posedRef.vertices[i].first, i);
            std::unordered_set<std::string> appliedV;
            for (const auto& [vi, d] : pose.deltas) {
                const std::string id = idForVert(vi);
                if (id.empty() || !appliedV.insert(id).second) continue;
                auto it = vLookup.find(id);
                if (it != vLookup.end()) {
                    posedRef.vertices[it->second].second = posedRef.vertices[it->second].second +
                        Vec3d{static_cast<f64>(d.x), static_cast<f64>(d.y), static_cast<f64>(d.z)};
                }
            }
            for (const auto& [hk, hd] : pose.handleDeltas) {
                const Vec3d hdv{static_cast<f64>(hd.x), static_cast<f64>(hd.y), static_cast<f64>(hd.z)};
                if (hk.rfind("ha:", 0) == 0 || hk.rfind("hb:", 0) == 0) {
                    const bool isHa = (hk[1] == 'a');
                    const std::string sid = hk.substr(3);
                    for (auto& seg : posedRef.segments) {
                        if (seg.id == sid) {
                            if (isHa) seg.ha = seg.ha + hdv;
                            else      seg.hb = seg.hb + hdv;
                            break;
                        }
                    }
                } else if (hk.rfind("fi:", 0) == 0 || hk.rfind("fo:", 0) == 0) {
                    const bool isIn = (hk[1] == 'i');
                    const std::string vid = hk.substr(3);
                    for (auto& fh : posedRef.freeHandles) {
                        if (fh.vertexId == vid) {
                            if (isIn && fh.hasIn)   fh.in  = fh.in  + hdv;
                            if (!isIn && fh.hasOut) fh.out = fh.out + hdv;
                            break;
                        }
                    }
                }
            }
            const morph_math::PointMap targetPts = morph_math::extractPoints(posedRef);
            morph_math::MorphKey k0{};
            k0.q = 0.0;
            morph_math::MorphKey k1{};
            if (morph_math::capturePoseKey(model.reference, targetPts, 1.0, k1)) {
                ch.keys = {std::move(k0), std::move(k1)};
            }
        }
        model.morphs.push_back(std::move(ch));
    }
    return model;
}

void MorphTag::capturePolygonRest(const CanonicalMesh& mesh) {
    isSplineDomain = false;
    restPositions  = mesh.positions;
    restIndices    = mesh.indices;
    ++evalRevision;
}

void MorphTag::captureSplineRest(const SplineCageData& cage) {
    isSplineDomain = true;
    restCage       = cage;
    ++evalRevision;
}

void MorphTag::adaptPolygonReference(const CanonicalMesh& newRest, std::span<const i32> oldToNewVertexMap) {
    isSplineDomain = false;
    if (oldToNewVertexMap.empty() && newRest.positions.size() == restPositions.size() &&
        newRest.indices == restIndices) {
        bool sameOrder = true;
        for (size_t vi = 0; vi < restPositions.size(); ++vi) {
            const Vec3f d = newRest.positions[vi] - restPositions[vi];
            if (dot(d, d) >= 1e-10f) { sameOrder = false; break; }
        }
        if (sameOrder) {
            restPositions = newRest.positions;
            restIndices   = newRest.indices;
            ++evalRevision;
            return;
        }
    }

    bool anyRegionKeys = false;
    for (const auto& pose : poses) {
        if (!pose.keys.empty() || pose.hasKeysField || pose.nativeCurves) {
            anyRegionKeys = true;
            break;
        }
    }
    if (anyRegionKeys && oldToNewVertexMap.empty()) {
        const morph_math::MorphModel beforeModel = buildMathModel(-1, 1.0);
        std::vector<std::string> beforeIds;
        beforeIds.reserve(beforeModel.reference.vertices.size());
        for (const auto& [vid, _] : beforeModel.reference.vertices) beforeIds.push_back(vid);
        std::vector<f32> flatPos(newRest.positions.size() * 3u);
        for (size_t i = 0; i < newRest.positions.size(); ++i) {
            flatPos[i * 3u + 0u] = newRest.positions[i].x;
            flatPos[i * 3u + 1u] = newRest.positions[i].y;
            flatPos[i * 3u + 2u] = newRest.positions[i].z;
        }
        const auto adapted = morph_math::adaptPolygonModel(beforeModel, beforeIds, flatPos, newRest.indices);
        for (size_t pi = 0; pi < poses.size() && pi < adapted.morphs.size(); ++pi) {
            if (!poses[pi].keys.empty() || poses[pi].hasKeysField || poses[pi].nativeCurves) {
                poses[pi].keys = adapted.morphs[pi].keys;
            }
        }
        polygonVertexIds = adapted.vertexIds;
        polygonLogicalAliases.clear();
    } else {
        polygonLogicalAliases.clear();
        polygonVertexIds.clear();
    }

    const size_t newCount = newRest.positions.size();
    if (!oldToNewVertexMap.empty()) {
        for (auto& pose : poses) {
            std::vector<std::pair<u32, Vec3f>> remapped;
            remapped.reserve(pose.deltas.size());
            for (const auto& [oldVi, d] : pose.deltas) {
                if (oldVi < oldToNewVertexMap.size()) {
                    const i32 nv = oldToNewVertexMap[oldVi];
                    if (nv >= 0 && static_cast<size_t>(nv) < newCount) {
                        remapped.push_back({static_cast<u32>(nv), d});
                    }
                }
            }
            pose.deltas = std::move(remapped);
        }
    } else {
        // Spatial-hash remap + crease-split alias propagation for direct-delta polygon poses
        const std::vector<Vec3f>& oldRest = restPositions;
        bool anyDeltas = false;
        for (const auto& pose : poses) {
            if (!pose.deltas.empty()) { anyDeltas = true; break; }
        }
        if (anyDeltas && newCount > 0u && !oldRest.empty()) {
            constexpr f64 kInvCell = 1.0 / 1.01e-3;
            auto packCell = [](i64 qx, i64 qy, i64 qz) -> u64 {
                const u64 ux = static_cast<u64>(qx) & 0x1FFFFFull;
                const u64 uy = static_cast<u64>(qy) & 0x1FFFFFull;
                const u64 uz = static_cast<u64>(qz) & 0x1FFFFFull;
                return ux | (uy << 21) | (uz << 42);
            };
            std::unordered_map<u64, u32> cellHead;
            cellHead.reserve(newCount);
            std::vector<u32> nextInCell(newCount, kInvalidU32);
            for (size_t ni = newCount; ni-- > 0u;) {
                const Vec3f& p = newRest.positions[ni];
                const u64 key = packCell(static_cast<i64>(std::floor(static_cast<f64>(p.x) * kInvCell)),
                                         static_cast<i64>(std::floor(static_cast<f64>(p.y) * kInvCell)),
                                         static_cast<i64>(std::floor(static_cast<f64>(p.z) * kInvCell)));
                auto [it, inserted] = cellHead.emplace(key, static_cast<u32>(ni));
                if (!inserted) {
                    nextInCell[ni] = it->second;
                    it->second     = static_cast<u32>(ni);
                }
            }

            std::vector<u8> claimed(newCount, 0u);
            for (auto& pose : poses) {
                if (pose.deltas.empty()) continue;
                std::fill(claimed.begin(), claimed.end(), u8{0});
                std::vector<std::pair<u32, Vec3f>> remapped;
                remapped.reserve(pose.deltas.size() + 8u);

                std::vector<u8> oldHandled(pose.deltas.size(), 0u);
                for (size_t di = 0; di < pose.deltas.size(); ++di) {
                    const auto& [oldVi, d] = pose.deltas[di];
                    if (oldVi < newCount && oldVi < oldRest.size() && claimed[oldVi] == 0u) {
                        const Vec3f diff = newRest.positions[oldVi] - oldRest[oldVi];
                        if (dot(diff, diff) < 1e-10f) {
                            claimed[oldVi] = 1u;
                            oldHandled[di] = 1u;
                            remapped.push_back({oldVi, d});
                        }
                    }
                }

                for (size_t di = 0; di < pose.deltas.size(); ++di) {
                    if (oldHandled[di] != 0u) continue;
                    const auto& [oldVi, d] = pose.deltas[di];
                    if (oldVi >= oldRest.size()) continue;
                    const Vec3f& target = oldRest[oldVi];
                    const i64 qx = static_cast<i64>(std::floor(static_cast<f64>(target.x) * kInvCell));
                    const i64 qy = static_cast<i64>(std::floor(static_cast<f64>(target.y) * kInvCell));
                    const i64 qz = static_cast<i64>(std::floor(static_cast<f64>(target.z) * kInvCell));
                    u32 best   = kInvalidU32;
                    f32 bestD2 = 1e-6f;
                    for (i64 dz = -1; dz <= 1; ++dz) {
                        for (i64 dy = -1; dy <= 1; ++dy) {
                            for (i64 dx = -1; dx <= 1; ++dx) {
                                auto it = cellHead.find(packCell(qx + dx, qy + dy, qz + dz));
                                if (it == cellHead.end()) continue;
                                for (u32 ni = it->second; ni != kInvalidU32; ni = nextInCell[ni]) {
                                    if (claimed[ni] != 0u) continue;
                                    const Vec3f diff = newRest.positions[ni] - target;
                                    const f32 d2 = dot(diff, diff);
                                    if (d2 < bestD2 || (d2 == bestD2 && best != kInvalidU32 && ni < best)) {
                                        bestD2 = d2;
                                        best   = ni;
                                    }
                                }
                            }
                        }
                    }
                    if (best != kInvalidU32) {
                        claimed[best] = 1u;
                        remapped.push_back({best, d});
                    }
                }

                const size_t baseRemapped = remapped.size();
                for (size_t ri = 0; ri < baseRemapped; ++ri) {
                    const u32 matchedNi = remapped[ri].first;
                    const Vec3f d       = remapped[ri].second;
                    const Vec3f& target = newRest.positions[matchedNi];
                    const i64 qx = static_cast<i64>(std::floor(static_cast<f64>(target.x) * kInvCell));
                    const i64 qy = static_cast<i64>(std::floor(static_cast<f64>(target.y) * kInvCell));
                    const i64 qz = static_cast<i64>(std::floor(static_cast<f64>(target.z) * kInvCell));
                    for (i64 dz = -1; dz <= 1; ++dz) {
                        for (i64 dy = -1; dy <= 1; ++dy) {
                            for (i64 dx = -1; dx <= 1; ++dx) {
                                auto it = cellHead.find(packCell(qx + dx, qy + dy, qz + dz));
                                if (it == cellHead.end()) continue;
                                for (u32 ni = it->second; ni != kInvalidU32; ni = nextInCell[ni]) {
                                    if (claimed[ni] != 0u) continue;
                                    const Vec3f diff = newRest.positions[ni] - target;
                                    if (dot(diff, diff) < 1e-10f) {
                                        claimed[ni] = 1u;
                                        remapped.push_back({ni, d});
                                    }
                                }
                            }
                        }
                    }
                }
                pose.deltas = std::move(remapped);
            }
        } else {
            for (auto& pose : poses) pose.deltas.clear();
        }
    }
    restPositions = newRest.positions;
    restIndices   = newRest.indices;
    ++evalRevision;
}

void MorphTag::adaptSplineReference(const SplineCageData& newRest) {
    isSplineDomain = true;
    if (!restCage.vertices.empty()) {
        bool anyRegionKeys = false;
        for (const auto& pose : poses) {
            if (!pose.keys.empty() || pose.hasKeysField || pose.nativeCurves) {
                anyRegionKeys = true;
                break;
            }
        }
        if (anyRegionKeys) {
            morph_math::MorphModel model = buildMathModel(-1, 1.0);
            const morph_math::ReferenceData nextRef = buildSplineRefFromCage(newRest);
            morph_math::adaptModel(model, nextRef);
            for (size_t pi = 0; pi < poses.size() && pi < model.morphs.size(); ++pi) {
                if (!poses[pi].keys.empty() || poses[pi].hasKeysField || poses[pi].nativeCurves) {
                    poses[pi].keys = std::move(model.morphs[pi].keys);
                }
            }
        }

        std::unordered_map<std::string, u32> idToNewIdx;
        idToNewIdx.reserve(newRest.vertices.size() * 2u);
        for (size_t i = 0; i < newRest.vertices.size(); ++i) {
            const std::string id = !newRest.vertices[i].id.empty() ? newRest.vertices[i].id : ("v" + std::to_string(i));
            idToNewIdx[id] = static_cast<u32>(i);
        }
        std::unordered_set<std::string> validSegIds;
        validSegIds.reserve(newRest.segments.size() * 2u);
        for (size_t i = 0; i < newRest.segments.size(); ++i) {
            const std::string sid = !newRest.segments[i].id.empty() ? newRest.segments[i].id : ("e" + std::to_string(i));
            validSegIds.insert(sid);
        }
        for (auto& pose : poses) {
            std::vector<std::pair<u32, Vec3f>> remapped;
            remapped.reserve(pose.deltas.size());
            for (const auto& [oldVi, d] : pose.deltas) {
                if (oldVi < restCage.vertices.size()) {
                    const std::string oldId = !restCage.vertices[oldVi].id.empty()
                                                  ? restCage.vertices[oldVi].id
                                                  : ("v" + std::to_string(oldVi));
                    auto it = idToNewIdx.find(oldId);
                    if (it != idToNewIdx.end()) remapped.push_back({it->second, d});
                }
            }
            pose.deltas = std::move(remapped);

            std::vector<std::pair<std::string, Vec3f>> remappedH;
            remappedH.reserve(pose.handleDeltas.size());
            for (const auto& [hk, hd] : pose.handleDeltas) {
                if (hk.size() > 3u && (hk.rfind("ha:", 0) == 0 || hk.rfind("hb:", 0) == 0)) {
                    if (validSegIds.find(hk.substr(3)) != validSegIds.end()) remappedH.emplace_back(hk, hd);
                } else if (hk.size() > 3u && (hk.rfind("fi:", 0) == 0 || hk.rfind("fo:", 0) == 0)) {
                    if (idToNewIdx.find(hk.substr(3)) != idToNewIdx.end()) remappedH.emplace_back(hk, hd);
                }
            }
            pose.handleDeltas = std::move(remappedH);
        }
    }
    restCage = newRest;
    ++evalRevision;
}

u32 MorphTag::addPoseFromPolygon(const CanonicalMesh& posedMesh, const std::string& name, MorphInterp interp) {
    if (restPositions.empty()) capturePolygonRest(posedMesh);
    MorphPose pose{};
    pose.id     = nextUniquePoseId(poses);
    pose.name   = name.empty() ? ("Pose " + std::to_string(poses.size() + 1)) : name;
    pose.interp = interp;
    const size_t n = std::min(restPositions.size(), posedMesh.positions.size());
    for (size_t i = 0; i < n; ++i) {
        const Vec3f d = posedMesh.positions[i] - restPositions[i];
        if (dot(d, d) > 1e-12f) pose.deltas.push_back({static_cast<u32>(i), d});
    }
    poses.push_back(std::move(pose));
    ++evalRevision;
    return static_cast<u32>(poses.size() - 1);
}

u32 MorphTag::addPoseFromSpline(const SplineCageData& posedCage, const std::string& name, MorphInterp interp) {
    if (restCage.vertices.empty()) captureSplineRest(posedCage);
    MorphPose pose{};
    pose.id     = nextUniquePoseId(poses);
    pose.name   = name.empty() ? ("Pose " + std::to_string(poses.size() + 1)) : name;
    pose.interp = interp;
    const size_t n = std::min(restCage.vertices.size(), posedCage.vertices.size());
    for (size_t i = 0; i < n; ++i) {
        const Vec3d d = posedCage.vertices[i].pos - restCage.vertices[i].pos;
        if (dot(d, d) > 1e-12) {
            pose.deltas.push_back({static_cast<u32>(i), {static_cast<f32>(d.x), static_cast<f32>(d.y), static_cast<f32>(d.z)}});
        }
    }
    const size_t ns = std::min(restCage.segments.size(), posedCage.segments.size());
    for (size_t s = 0; s < ns; ++s) {
        const Vec3d dha = posedCage.segments[s].ha - restCage.segments[s].ha;
        const Vec3d dhb = posedCage.segments[s].hb - restCage.segments[s].hb;
        const std::string sid = !restCage.segments[s].id.empty() ? restCage.segments[s].id : ("e" + std::to_string(s));
        if (dot(dha, dha) > 1e-12) {
            pose.handleDeltas.push_back({"ha:" + sid, {static_cast<f32>(dha.x), static_cast<f32>(dha.y), static_cast<f32>(dha.z)}});
        }
        if (dot(dhb, dhb) > 1e-12) {
            pose.handleDeltas.push_back({"hb:" + sid, {static_cast<f32>(dhb.x), static_cast<f32>(dhb.y), static_cast<f32>(dhb.z)}});
        }
    }
    poses.push_back(std::move(pose));
    ++evalRevision;
    return static_cast<u32>(poses.size() - 1);
}

bool MorphTag::removePose(u32 poseIdx) {
    if (poseIdx >= poses.size()) return false;
    poses.erase(poses.begin() + static_cast<ptrdiff_t>(poseIdx));
    if (poses.empty()) {
        activePoseIndex = 0;
        activePoseId.clear();
    } else {
        if (poseIdx < activePoseIndex) {
            --activePoseIndex;
        } else if (activePoseIndex >= poses.size()) {
            activePoseIndex = static_cast<u32>(poses.size() - 1);
        }
        activePoseId = poses[activePoseIndex].id;
    }
    ++evalRevision;
    return true;
}

bool MorphTag::renamePose(u32 poseIdx, std::string newName) {
    if (poseIdx >= poses.size() || newName.empty()) return false;
    poses[poseIdx].name = std::move(newName);
    ++evalRevision;
    return true;
}

bool MorphTag::reorderPose(u32 fromIdx, u32 toIdx) {
    if (fromIdx >= poses.size() || toIdx >= poses.size() || fromIdx == toIdx) return false;
    MorphPose item = std::move(poses[fromIdx]);
    poses.erase(poses.begin() + static_cast<ptrdiff_t>(fromIdx));
    poses.insert(poses.begin() + static_cast<ptrdiff_t>(toIdx), std::move(item));
    if (activePoseIndex == fromIdx) activePoseIndex = toIdx;
    else if (fromIdx < activePoseIndex && toIdx >= activePoseIndex) --activePoseIndex;
    else if (fromIdx > activePoseIndex && toIdx <= activePoseIndex) ++activePoseIndex;
    ++evalRevision;
    return true;
}

MorphTag::PoseIndex MorphTag::indexPoses() const {
    PoseIndex index;
    index.reserve(poses.size() * 2u);
    for (u32 i = 0; i < poses.size(); ++i) {
        index.try_emplace(poses[i].name, i);
        index.try_emplace(poses[i].id, i);
    }
    return index;
}

bool MorphTag::setPoseWeight(u32 poseIdx, f64 weightPct) {
    if (poseIdx >= poses.size() || !std::isfinite(weightPct)) return false;
    if (mode == MorphMode::Modelling) mode = MorphMode::Solve;
    poses[poseIdx].weight = weightPct;
    ++evalRevision;
    return true;
}

bool MorphTag::setPoseWeightByName(const std::string& name, f64 weightPct) {
    for (u32 i = 0; i < poses.size(); ++i) {
        if (poses[i].name == name) return setPoseWeight(i, weightPct);
    }
    return false;
}

bool MorphTag::setPoseInterp(u32 poseIdx, MorphInterp interp) {
    if (poseIdx >= poses.size()) return false;
    poses[poseIdx].interp = interp;
    ++evalRevision;
    return true;
}

bool MorphTag::commitEditedPoseFromPolygon(const CanonicalMesh& sculptedMesh) {
    if (isSplineDomain || restPositions.empty() || activePoseIndex >= poses.size()) return false;
    auto& pose = poses[activePoseIndex];
    pose.deltas.clear();
    pose.keys.clear();
    pose.hasKeysField = false;
    pose.curveMeta.clear();
    pose.transformGroups.clear();
    pose.nativeCurves = false;
    const size_t n = std::min(restPositions.size(), sculptedMesh.positions.size());
    for (size_t i = 0; i < n; ++i) {
        const Vec3f d = sculptedMesh.positions[i] - restPositions[i];
        if (dot(d, d) > 1e-12f) pose.deltas.push_back({static_cast<u32>(i), d});
    }
    ++evalRevision;
    return true;
}

bool MorphTag::commitEditedPoseFromSpline(const SplineCageData& sculptedCage) {
    if (!isSplineDomain || restCage.vertices.empty() || activePoseIndex >= poses.size()) return false;
    auto& pose = poses[activePoseIndex];
    pose.deltas.clear();
    pose.handleDeltas.clear();
    pose.keys.clear();
    pose.hasKeysField = false;
    pose.curveMeta.clear();
    pose.transformGroups.clear();
    pose.nativeCurves = false;
    const size_t n = std::min(restCage.vertices.size(), sculptedCage.vertices.size());
    for (size_t i = 0; i < n; ++i) {
        const Vec3d d = sculptedCage.vertices[i].pos - restCage.vertices[i].pos;
        if (dot(d, d) > 1e-12) {
            pose.deltas.push_back({static_cast<u32>(i), {static_cast<f32>(d.x), static_cast<f32>(d.y), static_cast<f32>(d.z)}});
        }
    }
    const size_t ns = std::min(restCage.segments.size(), sculptedCage.segments.size());
    for (size_t s = 0; s < ns; ++s) {
        const Vec3d dha = sculptedCage.segments[s].ha - restCage.segments[s].ha;
        const Vec3d dhb = sculptedCage.segments[s].hb - restCage.segments[s].hb;
        const std::string sid = !restCage.segments[s].id.empty() ? restCage.segments[s].id : ("e" + std::to_string(s));
        if (dot(dha, dha) > 1e-12) {
            pose.handleDeltas.push_back({"ha:" + sid, {static_cast<f32>(dha.x), static_cast<f32>(dha.y), static_cast<f32>(dha.z)}});
        }
        if (dot(dhb, dhb) > 1e-12) {
            pose.handleDeltas.push_back({"hb:" + sid, {static_cast<f32>(dhb.x), static_cast<f32>(dhb.y), static_cast<f32>(dhb.z)}});
        }
    }
    editSession.suspendAutoEval = false;
    ++evalRevision;
    return true;
}

bool MorphTag::solveWeightsFromTargets(std::span<const std::pair<u32, Vec3f>> targetVertPositions, f64 damping) {
    if (poses.empty() || targetVertPositions.empty()) return false;

    const morph_math::MorphModel model = buildMathModel(-1, 1.0);
    std::vector<u32> meshToLogical;
    if (!isSplineDomain && !polygonLogicalAliases.empty()) {
        meshToLogical.assign(restPositions.size(), kInvalidU32);
        for (size_t li = 0; li < polygonLogicalAliases.size(); ++li) {
            for (u32 alias : polygonLogicalAliases[li]) {
                if (alias < meshToLogical.size()) meshToLogical[alias] = static_cast<u32>(li);
            }
        }
    }

    std::vector<morph_math::InverseTarget> targets;
    targets.reserve(targetVertPositions.size());
    std::unordered_set<std::string> seenIds;
    for (const auto& [vi, tp] : targetVertPositions) {
        std::string id;
        if (isSplineDomain) {
            if (vi >= restCage.vertices.size()) continue;
            id = !restCage.vertices[vi].id.empty() ? restCage.vertices[vi].id : ("v" + std::to_string(vi));
        } else if (!meshToLogical.empty()) {
            if (vi >= meshToLogical.size()) continue;
            const u32 li = meshToLogical[vi];
            if (li >= model.reference.vertices.size()) continue;
            id = model.reference.vertices[li].first;
        } else {
            if (vi >= model.reference.vertices.size()) continue;
            id = model.reference.vertices[vi].first;
        }
        if (id.empty() || !seenIds.insert(id).second) continue;
        targets.push_back({std::move(id), {static_cast<f64>(tp.x), static_cast<f64>(tp.y), static_cast<f64>(tp.z)}, 1.0});
    }
    if (targets.empty()) return false;

    morph_math::InverseOptions opts{};
    opts.tolerance  = 1e-6;
    opts.damping    = (std::isfinite(damping) && damping >= 0.0) ? std::max(damping, 1e-8) : 1e-4;
    opts.iterations = 32u;
    opts.restart    = true;
    return commitSolvedWeights(model, morph_math::solveInverse(model, targets, opts));
}

u32 MorphTag::poseForTrack(std::string_view path) const {
    if (path.starts_with("morph.")) {
        path.remove_prefix(6);
        u32 index{};
        const auto [end, ec] = std::from_chars(path.data(), path.data() + path.size(), index);
        if (ec == std::errc{} && end == path.data() + path.size() && index < poses.size()) return index;
    } else if (path.starts_with("tag:")) {
        const size_t p = path.find(':', 4);
        if (p != std::string_view::npos && (p == 4 || uid.empty() || path.substr(4, p - 4) == uid)) {
            const auto key = path.substr(p + 1);
            for (u32 i = 0; i < poses.size(); ++i)
                if (poses[i].name == key || poses[i].id == key) return i;
        }
    }
    return kInvalidU32;
}

static bool applyDirectPolygon(const MorphTag& tag, std::vector<Vec3f>& positions, bool isolate,
                               u32 selected = kInvalidU32, f64 weight = 0., std::span<const f64> solved = {}) {
    const u32 start = isolate ? tag.activePoseIndex : 0u;
    const size_t end = isolate ? start + 1u : tag.poses.size();
    for (size_t i = start; i < end; ++i) {
        const auto& pose = tag.poses[i];
        const f64 w = solved.empty() ? poseNormalizedQ(pose, isolate ? 1. : (i == selected ? weight : pose.weight) / 100.)
                                     : solved[i];
        if (!std::isfinite(w)) return false;
        if (w == 0.) continue;
        for (const auto& [vi, d] : pose.deltas) {
            if (vi >= positions.size()) continue;
            const Vec3f base = positions[vi], rest = tag.restPositions[vi];
            const Vec3d p{base.x + d.x * w, base.y + d.y * w, base.z + d.z * w};
            if (!morph_math::displayPoint(p, .001) ||
                !morph_math::displayPoint(p - Vec3d{rest.x, rest.y, rest.z}, .001)) return false;
            positions[vi] = {static_cast<f32>(p.x), static_cast<f32>(p.y), static_cast<f32>(p.z)};
        }
    }
    return true;
}

bool MorphTag::weightsRepresentable(u32 selected, f64 weight) const {
    if (!isSplineDomain && std::all_of(poses.begin(), poses.end(), isDirectLinearPose)) {
        auto positions = restPositions;
        return applyDirectPolygon(*this, positions, false, selected, weight);
    }
    auto model = buildMathModel();
    if (selected < model.morphs.size())
        model.morphs[selected].value = poseNormalizedQ(poses[selected], weight / 100.);
    morph_math::PointMap out;
    return morph_math::evaluateForDisplay(model, out, .001);
}

bool MorphTag::commitSolvedWeights(const morph_math::MorphModel& model, const morph_math::InverseResult& result) {
    if (result.failure || result.values.size() != poses.size() || model.morphs.size() != poses.size()) return false;
    std::vector<f64> next;
    next.reserve(poses.size());
    for (size_t i = 0; i < poses.size(); ++i) {
        const auto& m = model.morphs[i];
        const f64 q = result.values[i];
        const f64 s = std::isfinite(m.maxVal - m.minVal) ? 1. : .5;
        const f64 pct = q == m.value ? poses[i].weight :
            (q * s - m.minVal * s) / (m.maxVal * s - m.minVal * s) * 100.;
        if (!std::isfinite(pct)) return false;
        next.push_back(pct);
    }
    if (!isSplineDomain && std::all_of(poses.begin(), poses.end(), isDirectLinearPose)) {
        auto positions = restPositions;
        if (!applyDirectPolygon(*this, positions, false, kInvalidU32, 0., result.values)) return false;
    } else {
        morph_math::PointMap out;
        if (!morph_math::evaluateForDisplay(model, out, .001, result.values)) return false;
    }
    for (size_t i = 0; i < poses.size(); ++i) poses[i].weight = next[i];
    if (mode == MorphMode::Modelling) mode = MorphMode::Solve;
    ++evalRevision;
    return true;
}

bool MorphTag::evaluatePolygonPositions(std::vector<Vec3f>& outPositions) const {
    if (!enabled || isSplineDomain || restPositions.empty()) return false;
    if (mode == MorphMode::Modelling) return false;
    if (mode == MorphMode::Edit && editSession.suspendAutoEval) return false;

    auto positions = restPositions;
    const bool isolateEdit = mode == MorphMode::Edit && activePoseIndex < poses.size();
    if (isolateEdit ? isDirectLinearPose(poses[activePoseIndex]) :
                      std::all_of(poses.begin(), poses.end(), isDirectLinearPose)) {
        if (!applyDirectPolygon(*this, positions, isolateEdit)) return false;
    } else {
        const morph_math::MorphModel model = buildMathModel(isolateEdit ? static_cast<i32>(activePoseIndex) : -1, 1.0);
        morph_math::PointMap out;
        if (!morph_math::evaluateForDisplay(model, out, .001)) return false;
        if (!polygonLogicalAliases.empty()) {
            const size_t nl = std::min(polygonLogicalAliases.size(), model.reference.vertices.size());
            for (size_t li = 0; li < nl; ++li) {
                if (const Vec3d* pt = out.find(model.reference.vertices[li].first)) {
                    const Vec3f pf{static_cast<f32>(pt->x), static_cast<f32>(pt->y), static_cast<f32>(pt->z)};
                    for (u32 alias : polygonLogicalAliases[li]) {
                        if (alias < positions.size()) positions[alias] = pf;
                    }
                }
            }
        } else {
            const size_t nv = std::min(positions.size(), model.reference.vertices.size());
            for (size_t vi = 0; vi < nv; ++vi) {
                if (const Vec3d* pt = out.find(model.reference.vertices[vi].first)) {
                    positions[vi] = {static_cast<f32>(pt->x), static_cast<f32>(pt->y), static_cast<f32>(pt->z)};
                }
            }
        }
    }

    outPositions = std::move(positions);
    return true;
}

bool MorphTag::evaluatePolygon(CanonicalMesh& mesh, std::vector<u32>* splitSources) const {
    const size_t n = restPositions.size();
    const size_t previous = mesh.positions.size();
    if (previous < n || (restIndices.empty() ? previous != n : restIndices.size() != mesh.indices.size())) return false;
    if (!evaluatePolygonPositions(mesh.positions)) return false;
    // A caller can evaluate a standalone output repeatedly with the same
    // immutable tag. Discard only the rows appended to that output.
    if (previous != n) {
        mesh.indices = restIndices;
        if (mesh.uvs.size() == previous) mesh.uvs.resize(n);
        if (mesh.vertexEdgeFlags.size() == previous) mesh.vertexEdgeFlags.resize(n);
        if (mesh.vertexSoftWeights.size() == previous) mesh.vertexSoftWeights.resize(n);
        auto& rows = mesh.sourceRows;
        if (rows.count && n >= rows.count && rows.count + rows.extra.size() == previous)
            rows.extra.resize(n - rows.count);
    }
    mesh.computeCreaseNormalsPreservingRows({}, splitSources);
    mesh.recomputeBounds();
    return true;
}

bool MorphTag::applyPolygon(CanonicalMesh& mesh, std::vector<u32>* appended) {
    const size_t beforeCount = mesh.positions.size();
    std::vector<u32> splitSources;
    if (beforeCount != restPositions.size() || !evaluatePolygon(mesh, &splitSources)) return false;
    if (!splitSources.empty()) {
        // Only new shading rows need a rest value and sparse pose deltas.
        // Link them in corner order, using the same lists for logical IDs.
        std::vector<u32> first(beforeCount, kInvalidU32), next(splitSources.size());
        for (size_t i = splitSources.size(); i-- > 0;) {
            const u32 source = splitSources[i];
            next[i] = first[source];
            first[source] = static_cast<u32>(i);
        }
        restPositions.reserve(mesh.positions.size());
        for (u32 source : splitSources) restPositions.push_back(restPositions[source]);
        for (auto& pose : poses) {
            const size_t authoredDeltas = pose.deltas.size();
            for (size_t d = 0; d < authoredDeltas; ++d) {
                const auto [vertex, delta] = pose.deltas[d];
                if (vertex >= beforeCount) continue;
                for (u32 a = first[vertex]; a != kInvalidU32; a = next[a])
                    pose.deltas.emplace_back(static_cast<u32>(beforeCount + a), delta);
            }
        }
        for (auto& aliases : polygonLogicalAliases) {
            const size_t existing = aliases.size();
            for (size_t j = 0; j < existing; ++j) {
                const u32 vertex = aliases[j];
                if (vertex >= beforeCount) continue;
                for (u32 a = first[vertex]; a != kInvalidU32; a = next[a])
                    aliases.push_back(static_cast<u32>(beforeCount + a));
            }
        }
        restIndices = mesh.indices;
    }
    if (appended) *appended = std::move(splitSources);
    return true;
}

bool MorphTag::evaluateSpline(SplineCageData& outCage) const {
    if (!enabled || !isSplineDomain || restCage.vertices.empty()) return false;
    if (mode == MorphMode::Modelling) return false;
    if (mode == MorphMode::Edit && editSession.suspendAutoEval) return false;
    auto cage = restCage;
    const bool isolateEdit = mode == MorphMode::Edit && activePoseIndex < poses.size();
    // Free tangent slots are handled by the common sparse model.
    const auto direct = [](const MorphPose& p) {
        return isDirectLinearPose(p) && std::none_of(p.handleDeltas.begin(), p.handleDeltas.end(),
            [](const auto& d) { return d.first.starts_with("fi:") || d.first.starts_with("fo:"); });
    };
    if (isolateEdit ? direct(poses[activePoseIndex]) : std::all_of(poses.begin(), poses.end(), direct)) {
        const size_t end = isolateEdit ? activePoseIndex + 1u : poses.size();
        for (size_t i = isolateEdit ? activePoseIndex : 0u; i < end; ++i) {
            const auto& pose = poses[i];
            const f64 w = poseNormalizedQ(pose, isolateEdit ? 1. : pose.weight / 100.);
            if (!std::isfinite(w)) return false;
            if (w == 0.) continue;
            for (const auto& [vi, d] : pose.deltas)
                if (vi < cage.vertices.size()) cage.vertices[vi].pos = cage.vertices[vi].pos + Vec3d{d.x * w, d.y * w, d.z * w};
            applyHandleDeltasToCage(cage, pose, w);
        }
        for (const auto& v : cage.vertices)
            if (!morph_math::displayPoint(v.pos, .001)) return false;
        for (const auto& e : cage.segments)
            if (!morph_math::displayPoint(e.ha, .001) || !morph_math::displayPoint(e.hb, .001)) return false;
    } else {
        const morph_math::MorphModel model = buildMathModel(isolateEdit ? static_cast<i32>(activePoseIndex) : -1, 1.0);
        morph_math::PointMap out;
        if (!morph_math::evaluateForDisplay(model, out, .001)) return false;
        morph_math::ReferenceData posed = model.reference;
        morph_math::putPoints(posed, out);
        const size_t nv = std::min(cage.vertices.size(), posed.vertices.size());
        for (size_t vi = 0; vi < nv; ++vi) {
            cage.vertices[vi].pos = posed.vertices[vi].second;
        }
        std::unordered_map<std::string, size_t> segMap;
        segMap.reserve(posed.segments.size() * 2u);
        for (size_t si = 0; si < posed.segments.size(); ++si) segMap.emplace(posed.segments[si].id, si);
        for (size_t si = 0; si < cage.segments.size(); ++si) {
            const std::string sid = !cage.segments[si].id.empty() ? cage.segments[si].id : ("e" + std::to_string(si));
            auto it = segMap.find(sid);
            if (it != segMap.end()) {
                cage.segments[si].ha = posed.segments[it->second].ha;
                cage.segments[si].hb = posed.segments[it->second].hb;
            }
        }
        std::unordered_map<std::string, size_t> fhMap;
        for (size_t fi = 0; fi < posed.freeHandles.size(); ++fi) fhMap.emplace(posed.freeHandles[fi].vertexId, fi);
        for (auto& fh : cage.freeHandles) {
            if (fh.vertex >= nv) continue;
            const std::string& vid = posed.vertices[fh.vertex].first;
            auto it = fhMap.find(vid);
            if (it != fhMap.end()) {
                if (posed.freeHandles[it->second].hasIn)  fh.in  = posed.freeHandles[it->second].in;
                if (posed.freeHandles[it->second].hasOut) fh.out = posed.freeHandles[it->second].out;
            }
        }
    }
    outCage = std::move(cage);
    return true;
}

void SplinePhysicsTag::pinVertices(std::span<const u32> verts, bool pinned, size_t totalVerts, const SplineCageData* cage) {
    if (vertexMasses.size() < totalVerts) vertexMasses.resize(totalVerts, vertexMass);
    std::unordered_map<std::string, size_t> byId;
    if (cage) {
        byId.reserve(namedMasses.size() + verts.size());
        for (size_t i = 0; i < namedMasses.size(); ++i) byId.emplace(namedMasses[i].first, i);
    }
    for (u32 vi : verts) {
        if (vi >= totalVerts) continue;
        const f64 newM = pinned ? 0.0 : 1.0;
        vertexMasses[vi] = newM;
        if (!cage || vi >= cage->vertices.size()) continue;
        const auto& rawId = cage->vertices[vi].id;
        const std::string key = rawId.empty() ? "v" + std::to_string(vi) : rawId;
        const auto [it, inserted] = byId.try_emplace(key, namedMasses.size());
        if (inserted) namedMasses.emplace_back(key, newM);
        else namedMasses[it->second].second = newM;
    }
}

void SplinePhysicsTag::syncNamedMasses(const SplineCageData& cage) {
    const size_t nv = cage.vertices.size();
    if (namedMasses.empty()) return;
    // One lookup per vertex, including sparse pin maps on long animated cages.
    std::unordered_map<std::string_view, f64> overrides;
    overrides.reserve(namedMasses.size());
    for (const auto& [key, mass] : namedMasses) overrides.try_emplace(key, std::max(mass, 0.0));
    vertexMasses.resize(nv);
    for (size_t i = 0; i < nv; ++i) {
        const auto& id = cage.vertices[i].id;
        // A named vertex such as v2 need not occupy slot 2 after HASH load.
        // Only synthesize an index key for a vertex that has no authored ID.
        const auto it = id.empty() ? overrides.find("v" + std::to_string(i)) : overrides.find(id);
        vertexMasses[i] = it == overrides.end() ? vertexMass : it->second;
    }
}

// =============================================================================
// Unified PWA + Native XPBD Substep Solver & Best-Area Star Polar SO(3) Handles
// =============================================================================

namespace {

inline void polarSO3ColMajor(f64 s00, f64 s10, f64 s20,
                             f64 s01, f64 s11, f64 s21,
                             f64 s02, f64 s12, f64 s22,
                             f64 out[9]) {
    f64 r00 = s00, r10 = s10, r20 = s20;
    f64 r01 = s01, r11 = s11, r21 = s21;
    f64 r02 = s02, r12 = s12, r22 = s22;
    const f64 det = r00 * (r11 * r22 - r12 * r21) -
                    r01 * (r10 * r22 - r12 * r20) +
                    r02 * (r10 * r21 - r11 * r20);
    if (!std::isfinite(det) || std::abs(det) < 1e-12) {
        out[0] = 1; out[1] = 0; out[2] = 0;
        out[3] = 0; out[4] = 1; out[5] = 0;
        out[6] = 0; out[7] = 0; out[8] = 1;
        return;
    }
    if (det < 0.0) {
        r00 = -r00; r10 = -r10; r20 = -r20;
        r01 = -r01; r11 = -r11; r21 = -r21;
        r02 = -r02; r12 = -r12; r22 = -r22;
    }
    for (int it = 0; it < 5; ++it) {
        const f64 c00 = r11 * r22 - r12 * r21;
        const f64 c01 = r12 * r20 - r10 * r22;
        const f64 c02 = r10 * r21 - r11 * r20;
        const f64 c10 = r02 * r21 - r01 * r22;
        const f64 c11 = r00 * r22 - r02 * r20;
        const f64 c12 = r01 * r20 - r00 * r21;
        const f64 c20 = r01 * r12 - r02 * r11;
        const f64 c21 = r02 * r10 - r00 * r12;
        const f64 c22 = r00 * r11 - r01 * r10;
        const f64 d = r00 * c00 + r01 * c01 + r02 * c02;
        if (!std::isfinite(d) || std::abs(d) < 1e-12) break;
        const f64 inv = 0.5 / d;
        r00 = 0.5 * r00 + c00 * inv; r01 = 0.5 * r01 + c01 * inv; r02 = 0.5 * r02 + c02 * inv;
        r10 = 0.5 * r10 + c10 * inv; r11 = 0.5 * r11 + c11 * inv; r12 = 0.5 * r12 + c12 * inv;
        r20 = 0.5 * r20 + c20 * inv; r21 = 0.5 * r21 + c21 * inv; r22 = 0.5 * r22 + c22 * inv;
    }
    out[0] = r00; out[1] = r10; out[2] = r20;
    out[3] = r01; out[4] = r11; out[5] = r21;
    out[6] = r02; out[7] = r12; out[8] = r22;
}

inline void vecToVecRotColMajor(f64 ax, f64 ay, f64 az,
                                f64 bx, f64 by, f64 bz,
                                f64 out[9]) {
    const f64 al = std::sqrt(ax * ax + ay * ay + az * az);
    const f64 bl = std::sqrt(bx * bx + by * by + bz * bz);
    if (al < 1e-10 || bl < 1e-10) {
        out[0] = 1; out[1] = 0; out[2] = 0;
        out[3] = 0; out[4] = 1; out[5] = 0;
        out[6] = 0; out[7] = 0; out[8] = 1;
        return;
    }
    ax /= al; ay /= al; az /= al;
    bx /= bl; by /= bl; bz /= bl;
    const f64 vx = ay * bz - az * by;
    const f64 vy = az * bx - ax * bz;
    const f64 vz = ax * by - ay * bx;
    const f64 c = ax * bx + ay * by + az * bz;
    if (c < -0.999999) {
        const f64 px = std::abs(ax) < 0.9 ? 1.0 : 0.0;
        const f64 py = std::abs(ax) < 0.9 ? 0.0 : 1.0;
        const f64 pz = 0.0;
        f64 kx = ay * pz - az * py;
        f64 ky = az * px - ax * pz;
        f64 kz = ax * py - ay * px;
        const f64 kl = std::sqrt(kx * kx + ky * ky + kz * kz);
        const f64 inv = kl > 0.0 ? 1.0 / kl : 1.0;
        kx *= inv; ky *= inv; kz *= inv;
        out[0] = 2 * kx * kx - 1; out[1] = 2 * kx * ky;     out[2] = 2 * kx * kz;
        out[3] = 2 * kx * ky;     out[4] = 2 * ky * ky - 1; out[5] = 2 * ky * kz;
        out[6] = 2 * kx * kz;     out[7] = 2 * ky * kz;     out[8] = 2 * kz * kz - 1;
        return;
    }
    const f64 k = 1.0 / (1.0 + c);
    out[0] = 1.0 - (vy * vy + vz * vz) * k; out[1] = vz + vx * vy * k;             out[2] = -vy + vx * vz * k;
    out[3] = -vz + vx * vy * k;             out[4] = 1.0 - (vx * vx + vz * vz) * k; out[5] = vx + vy * vz * k;
    out[6] = vy + vx * vz * k;              out[7] = -vx + vy * vz * k;             out[8] = 1.0 - (vx * vx + vy * vy) * k;
}

inline void solveXpbdDistConstraint(f64* pos, const f64* invMass,
                                    i32 a, i32 b, f64 restLen, f64 compliance) {
    const f64 wa = invMass[a];
    const f64 wb = invMass[b];
    const f64 wSum = wa + wb;
    if (wSum <= 0.0) return;
    const size_t oa = static_cast<size_t>(a) * 3u;
    const size_t ob = static_cast<size_t>(b) * 3u;
    const f64 dx = pos[ob] - pos[oa];
    const f64 dy = pos[ob + 1] - pos[oa + 1];
    const f64 dz = pos[ob + 2] - pos[oa + 2];
    const f64 dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (dist < 1e-12) return;
    const f64 denom = dist * (wSum + compliance);
    const f64 diff = (dist - restLen) / denom;
    auto weight = [&](f64 w) {
        if (std::isnormal(denom) && std::isfinite(diff)) return w * diff;
        const f64 scale = std::max({wa, wb, compliance});
        if (!std::isfinite(scale)) return 0.0;
        return ((dist - restLen) / dist) * ((w / scale) / (wa / scale + wb / scale + compliance / scale));
    };
    if (wa > 0.0) {
        const f64 s = weight(wa);
        pos[oa] += dx * s; pos[oa + 1] += dy * s; pos[oa + 2] += dz * s;
    }
    if (wb > 0.0) {
        const f64 s = weight(wb);
        pos[ob] -= dx * s; pos[ob + 1] -= dy * s; pos[ob + 2] -= dz * s;
    }
}

Vec3d closestPointOnTriangleXpbd(Vec3d p, Vec3d a, Vec3d b, Vec3d c) {
    const Vec3d ab = b - a, ac = c - a, ap = p - a;
    const f64 d1 = dot(ab, ap), d2 = dot(ac, ap);
    if (d1 <= 0.0 && d2 <= 0.0) return a;
    const Vec3d bp = p - b;
    const f64 d3 = dot(ab, bp), d4 = dot(ac, bp);
    if (d3 >= 0.0 && d4 <= d3) return b;
    const f64 vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0) return a + ab * (d1 / (d1 - d3));
    const Vec3d cp = p - c;
    const f64 d5 = dot(ab, cp), d6 = dot(ac, cp);
    if (d6 >= 0.0 && d5 <= d6) return c;
    const f64 vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0) return a + ac * (d2 / (d2 - d6));
    const f64 va = d3 * d6 - d5 * d4;
    if (va <= 0.0 && (d4 - d3) >= 0.0 && (d5 - d6) >= 0.0) return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
    const f64 denom = 1.0 / std::max(va + vb + vc, 1e-12);
    return a + ab * (vb * denom) + ac * (vc * denom);
}

} // namespace

XpbdStatus stepSplineXpbdAndHandles(const XpbdStepInputs& in) {
    const u32 vCount = in.vCount;
    const u32 eCount = in.eCount;
    const u32 bendCount = in.bendCount;
    if (vCount == 0u || !std::isfinite(in.dt) || in.dt <= 0.0 ||
        !std::isfinite(in.gravity[0]) || !std::isfinite(in.gravity[1]) || !std::isfinite(in.gravity[2]) ||
        !std::isfinite(in.damping) || in.damping < 0.0 ||
        !std::isfinite(in.stiffness) || !std::isfinite(in.bendStiffness) ||
        !std::isfinite(in.followStiffness) ||
        (in.hasGroundY && !std::isfinite(in.groundY))) return XpbdStatus::Invalid;

    const u32 substeps = in.substeps;
    const u32 count = in.batch ? static_cast<u32>(std::abs(static_cast<i64>(in.batch))) : substeps;
    if (!count || count > substeps) return XpbdStatus::Invalid;
    const f64 h = in.dt / static_cast<f64>(substeps);
    if (!(h > 0.0 && std::isfinite(1.0 / h))) return XpbdStatus::Invalid;
    const f64 gx = in.gravity[0], gy = in.gravity[1], gz = in.gravity[2];
    const f64 dampFactor = std::pow(std::clamp(1.0 - in.damping, 0.0, 1.0), 1.0 / static_cast<f64>(substeps));
    const f64 stiff = std::clamp(in.stiffness, 0.0, 1.0);
    const f64 stretchComp = stiff >= 0.999 ? 0.0 : (1.0 - stiff) * 1e-3 / (h * h);
    const f64 bendStiff = std::clamp(in.bendStiffness, 0.0, 1.0);
    const f64 bendComp = bendStiff >= 0.999 ? 0.0 : (1.0 - bendStiff) * 5e-3 / (h * h);
    const f64 follow = std::clamp(in.followStiffness, 0.0, 1.0);
    const f64 followStep = follow > 0.0 ? 1.0 - std::pow(1.0 - follow, 1.0 / static_cast<f64>(substeps)) : 0.0;

    f64* pos = in.pos;
    f64* prevPos = in.prevPos;
    f64* vel = in.vel;
    const f64* restP = in.restPos;
    const f64* targP = in.targetPos;
    const f64* invM = in.invMass;

    bool stationary = false;
    for (u32 s = 0; s < count; ++s) {
        if (in.progress && !in.progress->poll()) return XpbdStatus::Invalid;
        stationary = true;
        for (u32 i = 0; i < vCount; ++i) {
            const size_t o = static_cast<size_t>(i) * 3u;
            if (invM[i] <= 0.0) {
                pos[o]     = prevPos[o]     = targP[o];
                pos[o + 1] = prevPos[o + 1] = targP[o + 1];
                pos[o + 2] = prevPos[o + 2] = targP[o + 2];
                vel[o] = vel[o + 1] = vel[o + 2] = 0.0;
                continue;
            }
            stationary = stationary && vel[o] == 0 && vel[o + 1] == 0 && vel[o + 2] == 0;
            prevPos[o] = pos[o]; prevPos[o + 1] = pos[o + 1]; prevPos[o + 2] = pos[o + 2];
            vel[o]     = (vel[o]     + gx * h) * dampFactor;
            vel[o + 1] = (vel[o + 1] + gy * h) * dampFactor;
            vel[o + 2] = (vel[o + 2] + gz * h) * dampFactor;
            pos[o]     += vel[o] * h;
            pos[o + 1] += vel[o + 1] * h;
            pos[o + 2] += vel[o + 2] * h;
        }
        if (stiff > 0.0) {
            for (u32 e = 0; e < eCount; ++e) {
                solveXpbdDistConstraint(pos, invM, in.edges[e * 2u], in.edges[e * 2u + 1u], in.restEdgeLen[e], stretchComp);
            }
        }
        if (bendStiff > 0.0) {
            for (u32 b = 0; b < bendCount; ++b) {
                solveXpbdDistConstraint(pos, invM, in.bendPairs[b * 2u], in.bendPairs[b * 2u + 1u], in.bendRestLen[b], bendComp);
            }
        }
        if (followStep > 0.0) {
            for (u32 i = 0; i < vCount; ++i) {
                if (invM[i] <= 0.0) continue;
                const size_t o = static_cast<size_t>(i) * 3u;
                pos[o]     += (targP[o]     - pos[o])     * followStep;
                pos[o + 1] += (targP[o + 1] - pos[o + 1]) * followStep;
                pos[o + 2] += (targP[o + 2] - pos[o + 2]) * followStep;
            }
        }
        if (in.hasGroundY || in.colliderCount > 0u || in.meshColliderCount > 0u) {
            for (u32 i = 0; i < vCount; ++i) {
                if (invM[i] <= 0.0) continue;
                const size_t o = static_cast<size_t>(i) * 3u;
                f64 px = pos[o], py = pos[o + 1], pz = pos[o + 2];
                if (in.hasGroundY && py < in.groundY) py = in.groundY;
                for (u32 ci = 0; ci < in.colliderCount; ++ci) {
                    const f64* c = in.packedColliders + static_cast<size_t>(ci) * 8u;
                    const f64 rad = c[7];
                    if (c[0] < 0.5) {
                        const f64 dx = px - c[1], dy = py - c[2], dz = pz - c[3];
                        const f64 d = std::sqrt(dx * dx + dy * dy + dz * dz);
                        if (d < rad) {
                            const f64 sc = d > 1e-9 ? rad / d : 1.0;
                            px = c[1] + (d > 1e-9 ? dx * sc : 0.0);
                            py = c[2] + (d > 1e-9 ? dy * sc : rad);
                            pz = c[3] + (d > 1e-9 ? dz * sc : 0.0);
                        }
                    } else {
                        const f64 abx = c[4] - c[1], aby = c[5] - c[2], abz = c[6] - c[3];
                        const f64 ab2 = abx * abx + aby * aby + abz * abz;
                        const f64 t = ab2 > 1e-12
                            ? std::clamp(((px - c[1]) * abx + (py - c[2]) * aby + (pz - c[3]) * abz) / ab2, 0.0, 1.0)
                            : 0.0;
                        const f64 qx = c[1] + abx * t, qy = c[2] + aby * t, qz = c[3] + abz * t;
                        const f64 dx = px - qx, dy = py - qy, dz = pz - qz;
                        const f64 d = std::sqrt(dx * dx + dy * dy + dz * dz);
                        if (d < rad) {
                            const f64 sc = d > 1e-9 ? rad / d : 1.0;
                            px = qx + (d > 1e-9 ? dx * sc : 0.0);
                            py = qy + (d > 1e-9 ? dy * sc : rad);
                            pz = qz + (d > 1e-9 ? dz * sc : 0.0);
                        }
                    }
                }
                for (u32 mi = 0; mi < in.meshColliderCount; ++mi) {
                    const auto& mc = in.meshColliders[mi];
                    const f64 m = std::max(mc.margin, 1e-4);
                    if (px < mc.boxMin.x - m || px > mc.boxMax.x + m ||
                        py < mc.boxMin.y - m || py > mc.boxMax.y + m ||
                        pz < mc.boxMin.z - m || pz > mc.boxMax.z + m) continue;
                    const Vec3d curPt{px, py, pz};
                    f64 bestD2 = std::numeric_limits<f64>::infinity();
                    Vec3d bestCp{}, bestN{0.0, 1.0, 0.0};
                    for (const auto& tr : mc.tris) {
                        const Vec3d cp = closestPointOnTriangleXpbd(curPt, tr.a, tr.b, tr.c);
                        const Vec3d diff = curPt - cp;
                        const f64 d2 = dot(diff, diff);
                        if (d2 < bestD2) {
                            bestD2 = d2;
                            bestCp = cp;
                            bestN  = tr.n;
                        }
                    }
                    if (std::isfinite(bestD2)) {
                        const f64 signedD = dot(curPt - bestCp, bestN);
                        if (signedD < m && bestD2 < (m * 4.0) * (m * 4.0)) {
                            const Vec3d pushed = bestCp + bestN * m;
                            px = pushed.x; py = pushed.y; pz = pushed.z;
                        }
                    }
                }
                pos[o] = px; pos[o + 1] = py; pos[o + 2] = pz;
            }
        }
        const f64 invH = 1.0 / h;
        for (u32 i = 0; i < vCount; ++i) {
            if (invM[i] <= 0.0) continue;
            const size_t o = static_cast<size_t>(i) * 3u;
            vel[o]     = (pos[o]     - prevPos[o])     * invH;
            vel[o + 1] = (pos[o + 1] - prevPos[o + 1]) * invH;
            vel[o + 2] = (pos[o + 2] - prevPos[o + 2]) * invH;
            if (!std::isfinite(vel[o]) || !std::isfinite(vel[o + 1]) || !std::isfinite(vel[o + 2]))
                return XpbdStatus::Invalid;
            stationary = stationary && pos[o] == prevPos[o] && pos[o + 1] == prevPos[o + 1] && pos[o + 2] == prevPos[o + 2];
        }
        // Targets and contacts are constant across this solve. Pinned vertices
        // are reset to target each substep. Never approximate slow motion as rest.
        if (stationary) break;
    }
    if (in.batch < 0 && !stationary) return XpbdStatus::Pending;

    const f64 coordinateLimit = SplinePhysicsTag::maxCoordinateMm * (in.outPosF32 ? 1.0 : 0.001);
    f64 ke = 0.0, maxDisp = 0.0;
    for (u32 i = 0; i < vCount; ++i) {
        const size_t o = static_cast<size_t>(i) * 3u;
        if (!(std::abs(pos[o]) <= coordinateLimit && std::abs(pos[o + 1]) <= coordinateLimit &&
              std::abs(pos[o + 2]) <= coordinateLimit)) return XpbdStatus::Invalid;
        if (invM[i] > 0.0) {
            ke += (0.5 / invM[i]) * (vel[o] * vel[o] + vel[o + 1] * vel[o + 1] + vel[o + 2] * vel[o + 2]);
        }
        const f64 dx = pos[o] - restP[o], dy = pos[o + 1] - restP[o + 1], dz = pos[o + 2] - restP[o + 2];
        const f64 d = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (d > maxDisp) maxDisp = d;
    }
    if (!std::isfinite(ke) || !std::isfinite(maxDisp)) return XpbdStatus::Invalid;
    if (in.outKineticEnergy) *in.outKineticEnergy = ke;
    if (in.outMaxDisplacement) *in.outMaxDisplacement = maxDisp;

    // Local-star Kabsch/Higham polar rotations + rotated scaled handles
    const i32 vCountI = static_cast<i32>(vCount);
    std::vector<f64> rotMats(static_cast<size_t>(vCount) * 9u);
    for (u32 i = 0; i < vCount; ++i) {
        const size_t o3 = static_cast<size_t>(i) * 3u;
        if (in.outPosF32) {
            in.outPosF32[o3]     = static_cast<f32>(pos[o3]);
            in.outPosF32[o3 + 1] = static_cast<f32>(pos[o3 + 1]);
            in.outPosF32[o3 + 2] = static_cast<f32>(pos[o3 + 2]);
        }
        const u32 aBeg = in.adjOffsets[i], aEnd = in.adjOffsets[i + 1u];
        const u32 deg = aEnd - aBeg;
        f64* R = rotMats.data() + static_cast<size_t>(i) * 9u;
        if (deg == 0u) {
            R[0] = 1; R[1] = 0; R[2] = 0; R[3] = 0; R[4] = 1; R[5] = 0; R[6] = 0; R[7] = 0; R[8] = 1;
            continue;
        }
        const f64 rx = restP[o3], ry = restP[o3 + 1], rz = restP[o3 + 2];
        const f64 px = pos[o3],   py = pos[o3 + 1],   pz = pos[o3 + 2];
        if (deg == 1u) {
            const size_t jo = static_cast<size_t>(in.adjData[aBeg]) * 3u;
            vecToVecRotColMajor(restP[jo] - rx, restP[jo + 1] - ry, restP[jo + 2] - rz,
                                pos[jo] - px,   pos[jo + 1] - py,   pos[jo + 2] - pz, R);
            continue;
        }
        f64 s00 = 0, s10 = 0, s20 = 0, s01 = 0, s11 = 0, s21 = 0, s02 = 0, s12 = 0, s22 = 0, lSum = 0;
        for (u32 k = aBeg; k < aEnd; ++k) {
            const size_t jo = static_cast<size_t>(in.adjData[k]) * 3u;
            const f64 d0x = restP[jo] - rx, d0y = restP[jo + 1] - ry, d0z = restP[jo + 2] - rz;
            const f64 d1x = pos[jo]   - px, d1y = pos[jo + 1]   - py, d1z = pos[jo + 2]   - pz;
            lSum += d0x * d0x + d0y * d0y + d0z * d0z;
            s00 += d1x * d0x; s10 += d1y * d0x; s20 += d1z * d0x;
            s01 += d1x * d0y; s11 += d1y * d0y; s21 += d1z * d0y;
            s02 += d1x * d0z; s12 += d1y * d0z; s22 += d1z * d0z;
        }
        const i32 su = in.starPairs[i * 2u], sv = in.starPairs[i * 2u + 1u];
        if (su >= 0 && sv >= 0 && su < vCountI && sv < vCountI) {
            const size_t uo = static_cast<size_t>(su) * 3u, vo = static_cast<size_t>(sv) * 3u;
            const f64 a0x = restP[uo] - rx, a0y = restP[uo + 1] - ry, a0z = restP[uo + 2] - rz;
            const f64 b0x = restP[vo] - rx, b0y = restP[vo + 1] - ry, b0z = restP[vo + 2] - rz;
            const f64 n0x = a0y * b0z - a0z * b0y, n0y = a0z * b0x - a0x * b0z, n0z = a0x * b0y - a0y * b0x;
            const f64 n0l = std::sqrt(n0x * n0x + n0y * n0y + n0z * n0z);
            const f64 a1x = pos[uo] - px, a1y = pos[uo + 1] - py, a1z = pos[uo + 2] - pz;
            const f64 b1x = pos[vo] - px, b1y = pos[vo + 1] - py, b1z = pos[vo + 2] - pz;
            const f64 n1x = a1y * b1z - a1z * b1y, n1y = a1z * b1x - a1x * b1z, n1z = a1x * b1y - a1y * b1x;
            const f64 n1l = std::sqrt(n1x * n1x + n1y * n1y + n1z * n1z);
            if (n0l > 1e-10 && n1l > 1e-10) {
                const f64 scale = (lSum / static_cast<f64>(deg)) / (n0l * n1l);
                s00 += n1x * n0x * scale; s10 += n1y * n0x * scale; s20 += n1z * n0x * scale;
                s01 += n1x * n0y * scale; s11 += n1y * n0y * scale; s21 += n1z * n0y * scale;
                s02 += n1x * n0z * scale; s12 += n1y * n0z * scale; s22 += n1z * n0z * scale;
            }
        }
        polarSO3ColMajor(s00, s10, s20, s01, s11, s21, s02, s12, s22, R);
    }

    if (in.outHandlesF64 || in.outHandlesF32) {
        for (u32 e = 0; e < eCount; ++e) {
            const u32 a = static_cast<u32>(in.edges[e * 2u]);
            const u32 b = static_cast<u32>(in.edges[e * 2u + 1u]);
            const f64 l0 = in.restEdgeLen[e];
            const size_t oa = static_cast<size_t>(a) * 3u, ob = static_cast<size_t>(b) * 3u;
            const f64 dx = pos[ob] - pos[oa], dy = pos[ob + 1] - pos[oa + 1], dz = pos[ob + 2] - pos[oa + 2];
            const f64 l1 = std::sqrt(dx * dx + dy * dy + dz * dz);
            const f64 sc = l0 > 1e-8 ? l1 / l0 : 1.0;
            const size_t ho = static_cast<size_t>(e) * 6u;

            f64 rhx0 = 0.0, rhy0 = 0.0, rhz0 = 0.0;
            const f64 hax = in.restHandles[ho], hay = in.restHandles[ho + 1], haz = in.restHandles[ho + 2];
            if (hax * hax + hay * hay + haz * haz > 1e-18) {
                const f64* ra = rotMats.data() + static_cast<size_t>(a) * 9u;
                rhx0 = (ra[0] * hax + ra[3] * hay + ra[6] * haz) * sc;
                rhy0 = (ra[1] * hax + ra[4] * hay + ra[7] * haz) * sc;
                rhz0 = (ra[2] * hax + ra[5] * hay + ra[8] * haz) * sc;
            }
            f64 rhx1 = 0.0, rhy1 = 0.0, rhz1 = 0.0;
            const f64 hbx = in.restHandles[ho + 3], hby = in.restHandles[ho + 4], hbz = in.restHandles[ho + 5];
            if (hbx * hbx + hby * hby + hbz * hbz > 1e-18) {
                const f64* rb = rotMats.data() + static_cast<size_t>(b) * 9u;
                rhx1 = (rb[0] * hbx + rb[3] * hby + rb[6] * hbz) * sc;
                rhy1 = (rb[1] * hbx + rb[4] * hby + rb[7] * hbz) * sc;
                rhz1 = (rb[2] * hbx + rb[5] * hby + rb[8] * hbz) * sc;
            }
            for (f64 v : {rhx0, rhy0, rhz0, rhx1, rhy1, rhz1})
                if (!(std::abs(v) <= coordinateLimit)) return XpbdStatus::Invalid;
            if (in.outHandlesF64) {
                in.outHandlesF64[ho]     = rhx0;
                in.outHandlesF64[ho + 1] = rhy0;
                in.outHandlesF64[ho + 2] = rhz0;
                in.outHandlesF64[ho + 3] = rhx1;
                in.outHandlesF64[ho + 4] = rhy1;
                in.outHandlesF64[ho + 5] = rhz1;
            }
            if (in.outHandlesF32) {
                in.outHandlesF32[ho]     = static_cast<f32>(rhx0);
                in.outHandlesF32[ho + 1] = static_cast<f32>(rhy0);
                in.outHandlesF32[ho + 2] = static_cast<f32>(rhz0);
                in.outHandlesF32[ho + 3] = static_cast<f32>(rhx1);
                in.outHandlesF32[ho + 4] = static_cast<f32>(rhy1);
                in.outHandlesF32[ho + 5] = static_cast<f32>(rhz1);
            }
        }
    }
    return stationary ? XpbdStatus::Stationary : XpbdStatus::Done;
}

void SplinePhysicsTag::resetFromCage(const SplineCageData& cage) {
    const size_t nv = cage.vertices.size();
    restPos.resize(nv);
    prevPos.resize(nv);
    vel.assign(nv, {0.0, 0.0, 0.0});
    for (size_t i = 0; i < nv; ++i) {
        restPos[i] = cage.vertices[i].pos;
        prevPos[i] = cage.vertices[i].pos;
    }
    if (!namedMasses.empty()) syncNamedMasses(cage);
    else if (!vertexMasses.empty()) vertexMasses.resize(nv, vertexMass);
    restHandles.resize(cage.segments.size());
    for (size_t i = 0; i < cage.segments.size(); ++i) {
        restHandles[i] = {cage.segments[i].ha, cage.segments[i].hb};
    }

    stretchConstraints.clear();
    bendConstraints.clear();
    std::vector<std::vector<u32>> adj(nv);
    for (const auto& seg : cage.segments) {
        if (seg.a >= nv || seg.b >= nv) continue;
        const f64 l = length(restPos[seg.b] - restPos[seg.a]);
        if (seg.a != seg.b) {
            adj[seg.a].push_back(seg.b);
            adj[seg.b].push_back(seg.a);
        }
        if (seg.a != seg.b && l > 1e-9) {
            stretchConstraints.push_back({seg.a, seg.b, l, stretchStiff});
        }
    }
    // 2-ring bend constraints between opposite neighbors of every vertex (dot < -0.25 matches FrameSplinePhysics)
    std::unordered_set<u64> seenBend;
    for (size_t v = 0; v < nv; ++v) {
        const auto& nbs = adj[v];
        for (size_t i = 0; i < nbs.size(); ++i) {
            const Vec3d da = restPos[nbs[i]] - restPos[v];
            const f64 la = length(da);
            if (la <= 1e-8) continue;
            for (size_t j = i + 1; j < nbs.size(); ++j) {
                const Vec3d db = restPos[nbs[j]] - restPos[v];
                const f64 lb = length(db);
                if (lb <= 1e-8) continue;
                if (dot(da, db) / (la * lb) >= -0.25) continue;
                const u32 a = std::min(nbs[i], nbs[j]);
                const u32 b = std::max(nbs[i], nbs[j]);
                const u64 key = (static_cast<u64>(a) << 32) | b;
                if (seenBend.insert(key).second) {
                    const f64 l = length(restPos[b] - restPos[a]);
                    if (l > 1e-9) bendConstraints.push_back({a, b, l, bendStiff});
                }
            }
        }
    }

    // Precompute CSR adjacency & best non-collinear star pair per vertex (exact PWA parity)
    adjOffsets.resize(nv + 1u, 0u);
    u32 totalAdj = 0u;
    for (size_t v = 0; v < nv; ++v) {
        adjOffsets[v] = totalAdj;
        totalAdj += static_cast<u32>(adj[v].size());
    }
    adjOffsets[nv] = totalAdj;
    adjData.resize(totalAdj);
    for (size_t v = 0, at = 0; v < nv; ++v) {
        for (u32 nb : adj[v]) adjData[at++] = nb;
    }

    starPairs.assign(nv, {-1, -1});
    for (size_t v = 0; v < nv; ++v) {
        const auto& nb = adj[v];
        if (nb.size() < 2u) continue;
        u32 bestA = 0u, bestB = 1u;
        f64 bestArea = 0.0;
        for (size_t a = 0; a < nb.size(); ++a) {
            for (size_t b = a + 1; b < nb.size(); ++b) {
                const Vec3d cr = cross(restPos[nb[a]] - restPos[v], restPos[nb[b]] - restPos[v]);
                const f64 area = dot(cr, cr);
                if (area > bestArea) {
                    bestArea = area;
                    bestA    = nb[a];
                    bestB    = nb[b];
                }
            }
        }
        if (bestArea > 1e-12) {
            starPairs[v] = {static_cast<i32>(bestA), static_cast<i32>(bestB)};
        }
    }

    simStep = 0;
    lastKinetic = 0.0;
    lastMaxDisp = 0.0;
    initialized = true;
}

bool SplinePhysicsTag::restoreToRest(SplineCageData& cage) {
    if (!initialized || restPos.size() != cage.vertices.size()) {
        resetFromCage(cage);
        return true;
    }
    const size_t nv = cage.vertices.size();
    prevPos.resize(nv);
    vel.assign(nv, {0.0, 0.0, 0.0});
    for (size_t i = 0; i < nv; ++i) {
        cage.vertices[i].pos = restPos[i];
        prevPos[i] = restPos[i];
    }
    const size_t ns = std::min(cage.segments.size(), restHandles.size());
    for (size_t s = 0; s < ns; ++s) {
        cage.segments[s].ha = restHandles[s].first;
        cage.segments[s].hb = restHandles[s].second;
    }
    simStep = 0;
    lastKinetic = 0.0;
    lastMaxDisp = 0.0;
    return true;
}

bool SplinePhysicsTag::step(SplineCageData& cage, f64 dtSec, const std::vector<Vec3d>* kinematicTargets,
                            std::span<const BoundPhysicsSphere> spheres, PhysicsProgress* progress) {
    if (!enabled || cage.vertices.empty() || !std::isfinite(dtSec) || dtSec <= 0.0) return false;
    for (const auto& v : cage.vertices) {
        if (!std::isfinite(v.pos.x) || !std::isfinite(v.pos.y) || !std::isfinite(v.pos.z)) return false;
    }
    for (const auto& s : cage.segments) {
        if (!std::isfinite(s.ha.x) || !std::isfinite(s.ha.y) || !std::isfinite(s.ha.z) ||
            !std::isfinite(s.hb.x) || !std::isfinite(s.hb.y) || !std::isfinite(s.hb.z)) return false;
    }
    const f64 dt = dtSec;
    if (!initialized || restPos.size() != cage.vertices.size() ||
        vel.size() != cage.vertices.size() || adjOffsets.size() != cage.vertices.size() + 1u ||
        starPairs.size() != cage.vertices.size() || restHandles.size() != cage.segments.size()) {
        resetFromCage(cage);
    }

    const size_t nv = cage.vertices.size();
    const size_t ns = cage.segments.size();
    std::vector<f64> posFlat(nv * 3u), prevFlat(nv * 3u), velFlat(nv * 3u), restFlat(nv * 3u), targFlat(nv * 3u);
    std::vector<f64> invM(nv, 0.0);
    u32 dynCount = 0u, pinCount = 0u;
    for (size_t i = 0; i < nv; ++i) {
        const f64 m = i < vertexMasses.size() ? vertexMasses[i] : vertexMass;
        if (!validMass(m)) return false;
        const bool hasKin = (kinematicTargets && i < kinematicTargets->size());
        const Vec3d tgt = hasKin
                              ? (*kinematicTargets)[i]
                              : ((m == 0.0) ? cage.vertices[i].pos : restPos[i]);
        if (hasKin && (!std::isfinite(tgt.x) || !std::isfinite(tgt.y) || !std::isfinite(tgt.z))) return false;
        if (m == 0.0) {
            invM[i] = 0.0;
            ++pinCount;
        } else {
            invM[i] = 1.0 / m;
            ++dynCount;
        }
        const size_t o = i * 3u;
        posFlat[o]  = cage.vertices[i].pos.x; posFlat[o + 1]  = cage.vertices[i].pos.y; posFlat[o + 2]  = cage.vertices[i].pos.z;
        prevFlat[o] = prevPos[i].x;           prevFlat[o + 1] = prevPos[i].y;           prevFlat[o + 2] = prevPos[i].z;
        velFlat[o]  = vel[i].x;               velFlat[o + 1]  = vel[i].y;               velFlat[o + 2]  = vel[i].z;
        restFlat[o] = restPos[i].x;           restFlat[o + 1] = restPos[i].y;           restFlat[o + 2] = restPos[i].z;
        targFlat[o] = tgt.x;                  targFlat[o + 1] = tgt.y;                  targFlat[o + 2] = tgt.z;
    }

    std::vector<i32> segEdges(ns * 2u, 0);
    std::vector<f64> segRestLen(ns, 0.0);
    std::vector<f64> segRestHandles(ns * 6u, 0.0);
    std::vector<f64> outHandles(ns * 6u, 0.0);
    for (size_t s = 0; s < ns; ++s) {
        const u32 a = (cage.segments[s].a < nv) ? cage.segments[s].a : 0u;
        const u32 b = (cage.segments[s].b < nv) ? cage.segments[s].b : 0u;
        segEdges[s * 2u]      = static_cast<i32>(a);
        segEdges[s * 2u + 1u] = static_cast<i32>(b);
        segRestLen[s]         = length(restPos[b] - restPos[a]);
        const size_t ho = s * 6u;
        segRestHandles[ho]     = restHandles[s].first.x;
        segRestHandles[ho + 1] = restHandles[s].first.y;
        segRestHandles[ho + 2] = restHandles[s].first.z;
        segRestHandles[ho + 3] = restHandles[s].second.x;
        segRestHandles[ho + 4] = restHandles[s].second.y;
        segRestHandles[ho + 5] = restHandles[s].second.z;
    }

    const size_t bc = bendConstraints.size();
    std::vector<i32> bendPairs(bc * 2u);
    std::vector<f64> bendRestLen(bc);
    for (size_t b = 0; b < bc; ++b) {
        bendPairs[b * 2u]      = static_cast<i32>(bendConstraints[b].a);
        bendPairs[b * 2u + 1u] = static_cast<i32>(bendConstraints[b].b);
        bendRestLen[b]         = bendConstraints[b].restLen;
    }

    std::vector<i32> starFlat(nv * 2u);
    for (size_t i = 0; i < nv; ++i) {
        starFlat[i * 2u]      = starPairs[i][0];
        starFlat[i * 2u + 1u] = starPairs[i][1];
    }

    std::vector<f64> packedCols;
    packedCols.reserve((colliders.size() + spheres.size()) * 8u);
    for (const auto& c : colliders) {
        const Vec3d a = c.aMm * .001, b = c.bMm * .001;
        packedCols.insert(packedCols.end(), {c.kind == PhysicsCollider::Kind::Capsule ? 1. : 0.,
                          a.x, a.y, a.z, b.x, b.y, b.z, c.radiusMm * .001});
    }
    for (const auto& [p, r] : spheres) {
        packedCols.insert(packedCols.end(), {0., p.x, p.y, p.z, 0., 0., 0., r});
    }

    f64 ke = 0.0, maxDisp = 0.0;
    XpbdStepInputs xpbd{};
    xpbd.vCount             = static_cast<u32>(nv);
    xpbd.eCount             = static_cast<u32>(ns);
    xpbd.bendCount          = static_cast<u32>(bc);
    xpbd.substeps           = iterations;
    xpbd.dt                 = dt;
    xpbd.gravity[0]         = gravity.x;
    xpbd.gravity[1]         = gravity.y;
    xpbd.gravity[2]         = gravity.z;
    xpbd.damping            = damping;
    xpbd.stiffness          = stretchStiff;
    xpbd.bendStiffness      = bendStiff;
    xpbd.followStiffness    = followStiff;
    xpbd.hasGroundY         = hasGroundY;
    xpbd.groundY            = groundY;
    xpbd.pos                = posFlat.data();
    xpbd.prevPos            = prevFlat.data();
    xpbd.vel                = velFlat.data();
    xpbd.restPos            = restFlat.data();
    xpbd.targetPos          = targFlat.data();
    xpbd.invMass            = invM.data();
    xpbd.edges              = segEdges.data();
    xpbd.restEdgeLen        = segRestLen.data();
    xpbd.restHandles        = segRestHandles.data();
    xpbd.bendPairs          = bendPairs.data();
    xpbd.bendRestLen        = bendRestLen.data();
    xpbd.adjOffsets         = adjOffsets.data();
    xpbd.adjData            = adjData.data();
    xpbd.starPairs          = starFlat.data();
    xpbd.packedColliders    = packedCols.empty() ? nullptr : packedCols.data();
    xpbd.colliderCount      = static_cast<u32>(packedCols.size() / 8u);
    xpbd.meshColliders      = meshColliders.empty() ? nullptr : meshColliders.data();
    xpbd.meshColliderCount  = static_cast<u32>(meshColliders.size());
    xpbd.outHandlesF64      = outHandles.data();
    xpbd.outKineticEnergy   = &ke;
    xpbd.outMaxDisplacement = &maxDisp;
    xpbd.progress = progress;
    const auto result = stepSplineXpbdAndHandles(xpbd);
    if (result == XpbdStatus::Invalid || !std::isfinite(ke * 1e6)) return false;
    if (progress && (result != XpbdStatus::Stationary || kinematicTargets || !colliderEntityGuids.empty()))
        progress->stationary = false;

    for (size_t i = 0; i < nv; ++i) {
        const size_t o = i * 3u;
        cage.vertices[i].pos = {posFlat[o], posFlat[o + 1], posFlat[o + 2]};
        prevPos[i]           = {prevFlat[o], prevFlat[o + 1], prevFlat[o + 2]};
        vel[i]               = {velFlat[o], velFlat[o + 1], velFlat[o + 2]};
    }
    for (size_t s = 0; s < ns; ++s) {
        const size_t ho = s * 6u;
        cage.segments[s].ha = {outHandles[ho], outHandles[ho + 1], outHandles[ho + 2]};
        cage.segments[s].hb = {outHandles[ho + 3], outHandles[ho + 4], outHandles[ho + 5]};
    }
    ++simStep;
    lastKinetic      = ke;
    lastMaxDisp      = maxDisp;
    lastDynamicVerts = dynCount;
    lastPinnedVerts  = pinCount;
    return true;
}

// =============================================================================
// CurvatureTag (Live Non-Destructive Retopology)
// =============================================================================

bool CurvatureTag::applyLiveRetopology(CanonicalMesh& targetMesh) {
    if (!retopology) {
        restoreSource(targetMesh);
        return true;
    }
    if (!validAngle(angleDeg) || !validDistance(deviation) || !validDistance(smooth)) return false;
    if (!hasSourceBackup) {
        sourceBackup    = targetMesh;
        hasSourceBackup = true;
    }
    const f32 angRatio = static_cast<f32>(std::clamp(1.0 - (angleDeg - 1.0) / 70.0, 0.12, 0.95));
    cad::RetopoParams rp{};
    rp.targetRatio       = angRatio;
    rp.curvatureWeight   = 2.5f;
    rp.maxDeviation      = deviation;
    rp.smoothRadius      = smooth;
    rp.preserveHardEdges = true;
    rp.preserveBoundary  = true;
    // The live Taubin filter uses up to six passes. Keep the authored radius and
    // bound the filter work before the integer conversion.
    rp.smoothIterations  = smooth > 1e-5 ? static_cast<u32>(std::ceil(std::min(smooth, 0.5) * 12.0)) : 0u;
    CanonicalMesh out{};
    const bool ok = !maskedFaces.empty()
                        ? cad::retopologizeSelectedFaces(sourceBackup, maskedFaces, rp, out)
                        : cad::retopologizeQem(sourceBackup, rp, out);
    if (ok && !out.indices.empty()) {
        targetMesh = std::move(out);
        return true;
    }
    return false;
}

void CurvatureTag::restoreSource(CanonicalMesh& targetMesh) {
    if (hasSourceBackup) {
        targetMesh = sourceBackup;
    }
}

} // namespace frame

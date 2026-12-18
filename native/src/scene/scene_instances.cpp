#include "scene_store_internal.hpp"

namespace frame {

using namespace store_detail;

// =============================================================================
// Generator Evaluation (Instance / Symmetry / Cloner) & Active Scene Lights
// =============================================================================

void SceneStore::collectSubtreeMeshes(EntityId root,
                                      const Mat4d& transformPrefix,
                                      EntityId ownerOverride,
                                      u8 ownerFlagsOverride,
                                      std::vector<EvaluatedOccurrence>& out,
                                      u32 depth,
                                      bool fromSymmetry,
                                      bool ignoreRootVisibility,
                                      bool requireMeshEnabled) const {
    if (depth > 8 || !isAlive(root)) return;
    const u32 slot = handles_.toDense(root);
    if (!ignoreRootVisibility && (flags_[slot] & kEntityVisible) == 0 && ownerOverride != root) return;

    const EntityKind k = kinds_[slot];
    const bool meshEnabledOk = !requireMeshEnabled || ((flags_[slot] & kEntityEnabled) != 0);
    const bool isRenderableSolid =
        (((k == EntityKind::Mesh || k == EntityKind::StockAsset) && meshEnabledOk) ||
         ((k == EntityKind::ParamSolid || k == EntityKind::Plant || k == EntityKind::SplinePatch ||
           k == EntityKind::Extrude || k == EntityKind::Lathe || k == EntityKind::Sweep ||
           k == EntityKind::Boolean || k == EntityKind::Unite || k == EntityKind::Spline) &&
          (flags_[slot] & kEntityEnabled) != 0));
    if (isRenderableSolid && meshIndices_[slot] != kInvalidU32) {
        EvaluatedOccurrence occ{};
        occ.ownerId              = ownerOverride.isValid() ? ownerOverride : root;
        occ.sourceId             = root;
        occ.symmetrySourceId     = fromSymmetry ? root : EntityId::invalid();
        occ.world                = Mat4d::mulAffine(transformPrefix, worldTransforms_[slot]);
        occ.sourceToOccurrence   = fromSymmetry ? transformPrefix : Mat4d::identity();
        occ.meshIndex            = meshIndices_[slot];
        occ.materialId           = effectiveMaterialId(root);
        occ.localSphere          = localSpheres_[slot];
        occ.colorRgba8           = colorRgba8_[slot];
        occ.roughness8           = roughness8_[slot];
        occ.metallic8            = metallic8_[slot];
        occ.matType              = matTypes_[slot];
        const u8 srcSelHover     = fromSymmetry ? static_cast<u8>(flags_[slot] & (kEntitySelected | kEntityHovered)) : 0u;
        occ.flags                = static_cast<u8>((ownerFlagsOverride & (kEntityVisible | kEntitySelected | kEntityHovered | kEntityEnabled)) | srcSelHover | kEntityVisible);
        occ.isSymmetryOccurrence = fromSymmetry;
        out.push_back(occ);
        if (k == EntityKind::Boolean || k == EntityKind::Unite) return; // Consumes operand children!
    } else if ((k == EntityKind::Instance || k == EntityKind::Symmetry || k == EntityKind::Cloner) &&
               (flags_[slot] & kEntityEnabled) != 0) {
        std::vector<EvaluatedOccurrence> nested;
        collectGeneratorOccurrencesFor(root, nested, depth + 1);
        for (auto& no : nested) {
            no.world = Mat4d::mulAffine(transformPrefix, no.world);
            if (fromSymmetry) {
                if (k == EntityKind::Symmetry && no.isSymmetryOccurrence) {
                    // Nested Symmetry: compose reflection maps and preserve authored leaf source!
                    no.sourceToOccurrence = Mat4d::mulAffine(transformPrefix, no.sourceToOccurrence);
                } else {
                    // Instance or Cloner inside Symmetry: stop at Instance/Cloner owner!
                    no.isSymmetryOccurrence = true;
                    no.symmetrySourceId     = root;
                    no.sourceToOccurrence   = transformPrefix;
                }
            } else {
                no.isSymmetryOccurrence = false;
                no.symmetrySourceId     = EntityId::invalid();
                no.sourceToOccurrence   = Mat4d::identity();
            }
            if (ownerOverride.isValid()) {
                no.ownerId = ownerOverride;
                const u8 symSel = no.isSymmetryOccurrence ? static_cast<u8>(no.flags & (kEntitySelected | kEntityHovered)) : 0u;
                no.flags   = static_cast<u8>((ownerFlagsOverride & (kEntitySelected | kEntityHovered)) | symSel | kEntityVisible | kEntityEnabled);
            }
            out.push_back(no);
        }
        return; // Nested generator already consumed its own children
    }

    for (u32 child : childSlotsOf(slot)) {
        collectSubtreeMeshes(entityIds_[child], transformPrefix, ownerOverride, ownerFlagsOverride, out, depth + 1, fromSymmetry, false, requireMeshEnabled);
    }
}

void SceneStore::collectGeneratorOccurrencesFor(EntityId genId,
                                                std::vector<EvaluatedOccurrence>& outOccurrences,
                                                u32 depth) const {
    if (depth > 8 || !isAlive(genId)) return;
    const u32 gSlot = handles_.toDense(genId);
    if ((flags_[gSlot] & kEntityVisible) == 0 || (flags_[gSlot] & kEntityEnabled) == 0) return;

    const EntityKind k = kinds_[gSlot];
    const Mat4d& genWorld = worldTransforms_[gSlot];
    const u8 ownerFlags   = flags_[gSlot];

    if (k == EntityKind::Instance) {
        const auto* ip = instanceParams(genId);
        if (!ip) return;
        // External File Instance: resolved geometry lives directly on `meshIndices_[gSlot]` keeping sourceGuid clean!
        if (!ip->externalFile.empty() && !ip->sourceGuid.isValid()) {
            if (meshIndices_[gSlot] != kInvalidU32) {
                EvaluatedOccurrence occ{};
                occ.ownerId     = genId;
                occ.sourceId    = genId;
                occ.world       = genWorld;
                occ.meshIndex   = meshIndices_[gSlot];
                occ.materialId  = effectiveMaterialId(genId);
                occ.localSphere = localSpheres_[gSlot];
                occ.colorRgba8  = colorRgba8_[gSlot];
                occ.roughness8  = roughness8_[gSlot];
                occ.metallic8   = metallic8_[gSlot];
                occ.matType     = matTypes_[gSlot];
                occ.flags       = ownerFlags;
                outOccurrences.push_back(occ);
            }
            return;
        }
        if (!ip->sourceGuid.isValid()) return;
        const EntityId src = findByGuid(ip->sourceGuid);
        if (!src.isValid() || src == genId || isAncestorOf(src, genId)) return;
        const u32 sSlot = handles_.toDense(src);
        const Mat4d srcPivotW = Mat4d::mulAffine(worldTransforms_[sSlot], localPivots_[sSlot]);
        const Mat4d prefix    = Mat4d::mulAffine(genWorld, Mat4d::inverseAffine(srcPivotW));
        const size_t beforeCount = outOccurrences.size();
        // Frame contract (AGENTS.md): Referenced root visibility is independent of Instance visibility;
        // hidden descendant groups still prune their subtree.
        collectSubtreeMeshes(src, prefix, genId, ownerFlags, outOccurrences, depth + 1, false, true);
        // Frame contract: Instance's own material overrides untagged source occurrences
        const u32 ownMat = effectiveMaterialId(genId);
        if (ownMat != kInvalidU32) {
            for (size_t oi = beforeCount; oi < outOccurrences.size(); ++oi) {
                if (outOccurrences[oi].materialId == kInvalidU32) outOccurrences[oi].materialId = ownMat;
            }
        }
        return;
    }

    if (k == EntityKind::Symmetry) {
        const auto* sp = symmetryParams(genId);
        const f64 off  = sp ? sp->offset : 0.0;
        bool useX = sp ? sp->axisX : true;
        bool useY = sp ? sp->axisY : false;
        bool useZ = sp ? sp->axisZ : false;
        if (!useX && !useY && !useZ && sp) {
            if (sp->axis == 0) useX = true;
            else if (sp->axis == 1) useY = true;
            else useZ = true;
        }
        // Build all 2^k simultaneous mirror matrices (X, Y, Z combinations -> 2/4/8 occurrences!)
        std::vector<Mat4d> symLocals{Mat4d::identity()};
        auto expandAxis = [&](u8 ax) {
            const Mat4d m = makeMirrorMatrix(ax, (sp && ax == sp->axis) ? off : 0.0);
            const size_t curN = symLocals.size();
            for (size_t i = 0; i < curN; ++i) {
                symLocals.push_back(Mat4d::mulAffine(m, symLocals[i]));
            }
        };
        if (useX) expandAxis(0);
        if (useY) expandAxis(1);
        if (useZ) expandAxis(2);

        const Mat4d invGenW = Mat4d::inverseAffine(genWorld);
        const auto kids = childSlotsOf(gSlot);
        const size_t startIdx = (sp && !sp->keepOriginal && symLocals.size() > 1) ? 1u : 0u;
        for (size_t si = startIdx; si < symLocals.size(); ++si) {
            const Mat4d mw = (si == 0)
                                 ? Mat4d::identity()
                                 : Mat4d::mulAffine(genWorld, Mat4d::mulAffine(symLocals[si], invGenW));
            for (u32 child : kids) {
                collectSubtreeMeshes(entityIds_[child], mw, genId, ownerFlags, outOccurrences, depth + 1, true);
            }
        }
        return;
    }

    if (k == EntityKind::Cloner) {
        const auto* cp = clonerParams(genId);
        if (!cp) return;
        const auto kids = childSlotsOf(gSlot);
        if (kids.empty()) return;

        // Canonical PWA 32-bit LCG jump-ahead (`frameReplicaRandomJump` in index.html):
        // each placement `i` consumes exactly 9 draws of `seed = seed * 1664525u + 1013904223u`.
        auto replicaRandomJump = [](u64 steps, u32 seed) -> u32 {
            u32 a = 1664525u, b = 1013904223u, ma = 1u, mb = 0u;
            for (u64 n = steps; n != 0u; n >>= 1u) {
                if (n & 1u) {
                    mb = a * mb + b;
                    ma = a * ma;
                }
                b = a * b + b;
                a = a * a;
            }
            return ma * seed + mb;
        };

        // Canonical PWA `placementFrame(point, direction, normal)` (index.html:73850)
        auto placementFrame = [](Vec3d point, Vec3d direction, bool normalMode = false) -> Mat4d {
            const f64 dl = length(direction);
            const Vec3d x = (dl > 1e-12) ? (direction * (1.0 / dl)) : Vec3d{1.0, 0.0, 0.0};
            const Vec3d up = (std::abs(x.y) < 0.95) ? Vec3d{0.0, 1.0, 0.0} : Vec3d{0.0, 0.0, 1.0};
            const Vec3d cr = cross(x, up);
            const f64 cl = length(cr);
            const Vec3d z = (cl > 1e-12) ? (cr * (1.0 / cl)) : Vec3d{0.0, 0.0, 1.0};
            const Vec3d y = cross(z, x);
            const Vec3d c0 = normalMode ? y : x;
            const Vec3d c1 = normalMode ? x : y;
            const Vec3d c2 = normalMode ? (z * -1.0) : z;
            Mat4d m = Mat4d::identity();
            m.m[0] = c0.x; m.m[1] = c0.y; m.m[2]  = c0.z;
            m.m[4] = c1.x; m.m[5] = c1.y; m.m[6]  = c1.z;
            m.m[8] = c2.x; m.m[9] = c2.y; m.m[10] = c2.z;
            m.m[12] = point.x; m.m[13] = point.y; m.m[14] = point.z;
            return m;
        };

        const bool hasRandom =
            (std::abs(cp->randomPos.x) > 1e-9 || std::abs(cp->randomPos.y) > 1e-9 || std::abs(cp->randomPos.z) > 1e-9 ||
             std::abs(cp->randomAngleDeg.x) > 1e-9 || std::abs(cp->randomAngleDeg.y) > 1e-9 || std::abs(cp->randomAngleDeg.z) > 1e-9 ||
             std::abs(cp->randomScale.x) > 1e-9 || std::abs(cp->randomScale.y) > 1e-9 || std::abs(cp->randomScale.z) > 1e-9);

        // Regular distributions are evaluated directly into the output instead
        // of allocating a 128-byte matrix buffer for every generated copy.
        constexpr u64 kMaxEvalClones = 250000ull;
        std::vector<Mat4d> cloneLocals;
        u32 cloneCount = 0;
        u32 gridX = 1, gridY = 1, gridZ = 1;
        f64 radialStart = 0.0, radialSpan = 0.0, radialDenom = 1.0;
        bool surfaceLocals = false;
        if (cp->mode == ClonerMode::Grid) {
            gridX = std::max(cp->countX, 1u);
            gridY = std::max(cp->countY, 1u);
            gridZ = std::max(cp->countZ, 1u);
            const u64 prodXY = std::min<u64>(static_cast<u64>(gridX) * static_cast<u64>(gridY), kMaxEvalClones);
            cloneCount = static_cast<u32>(std::min<u64>(prodXY * static_cast<u64>(gridZ), kMaxEvalClones));
        } else if (cp->mode == ClonerMode::Linear) {
            cloneCount = static_cast<u32>(std::min<u64>(std::max(cp->countX, 1u), kMaxEvalClones));
        } else if (cp->mode == ClonerMode::Surface && cp->targetGuid.isValid()) {
            surfaceLocals = true;
            // Supports Spline/ParamSpline (step/offset/align) AND Mesh/Generator/Group targets!
            const EntityId targetId = findByGuid(cp->targetGuid);
            if (targetId.isValid() && targetId != genId && !isAncestorOf(genId, targetId)) {
                const Mat4d invGenW = Mat4d::inverseAffine(genWorld);
                const u32 tSlot = handles_.toDense(targetId);
                const EntityKind tKind = kinds_[tSlot];
                if (tKind == EntityKind::Spline || tKind == EntityKind::ParamSpline) {
                    const SplineNodeData* tsd = splineData(targetId);
                    if (tsd && !tsd->cage.vertices.empty()) {
                        std::vector<spline_edit::SampledPolyline> pls;
                        spline_edit::extractOrderedPolylines(tsd->cage, 24u, pls);
                        const Mat4d toGen = Mat4d::mulAffine(invGenW, worldTransforms_[tSlot]);
                        const f64 step = std::max(cp->splineStep, 1e-6);
                        const f64 offset = cp->splineOffset;
                        const size_t maxClones = static_cast<size_t>(kMaxEvalClones);
                        for (const auto& pl : pls) {
                            if (pl.points.size() < 2u || cloneLocals.size() >= maxClones) continue;
                            std::vector<Vec3d> pts;
                            pts.reserve(pl.points.size());
                            for (const auto& lp : pl.points) {
                                const Vec3d gp = toGen.transformPoint(lp);
                                if (pts.empty() || length(gp - pts.back()) > 1e-10) pts.push_back(gp);
                            }
                            if (pts.size() < 2u) continue;
                            if (pl.closed && length(pts.front() - pts.back()) > 1e-10) pts.push_back(pts.front());
                            std::vector<f64> cum(pts.size(), 0.0);
                            for (size_t i = 1; i < pts.size(); ++i) cum[i] = cum[i - 1] + length(pts[i] - pts[i - 1]);
                            const f64 totalLen = cum.back();
                            if (!(totalLen > 1e-12)) continue;
                            auto evalAtDist = [&](f64 d, Vec3d& outPos, Vec3d& outTan) {
                                size_t lo = 1, hi = pts.size() - 1;
                                while (lo < hi) {
                                    const size_t mid = lo + (hi - lo) / 2;
                                    if (cum[mid] < d) lo = mid + 1;
                                    else hi = mid;
                                }
                                const f64 segL = std::max(cum[lo] - cum[lo - 1], 1e-12);
                                const f64 frac = std::clamp((d - cum[lo - 1]) / segL, 0.0, 1.0);
                                outPos = pts[lo - 1] + (pts[lo] - pts[lo - 1]) * frac;
                                outTan = pts[lo] - pts[lo - 1];
                            };
                            auto pushSplineFrame = [&](const Vec3d& p, const Vec3d& dir) {
                                if (!cp->splineAlignTangent) {
                                    cloneLocals.push_back(Mat4d::translation(p));
                                } else {
                                    cloneLocals.push_back(placementFrame(p, dir, false));
                                }
                            };
                            // Exact PWA `frameClonerPathIndices` (index.html:74108)
                            const i64 rawCount = std::max<i64>(1, static_cast<i64>(std::floor(totalLen / step + 1e-10)) + (pl.closed ? 0 : 1));
                            if (pl.closed) {
                                const size_t cnt = std::min<size_t>(maxClones - cloneLocals.size(), static_cast<size_t>(rawCount));
                                for (size_t si = 0; si < cnt; ++si) {
                                    f64 d = std::fmod(static_cast<f64>(si) * step + offset, totalLen);
                                    if (d < 0.0) d += totalLen;
                                    Vec3d p{}, t{};
                                    evalAtDist(d, p, t);
                                    pushSplineFrame(p, t);
                                }
                            } else {
                                auto findBoundary = [&](auto&& pred) -> i64 {
                                    i64 lo = 0, hi = rawCount;
                                    while (lo < hi) {
                                        const i64 mid = lo + (hi - lo) / 2;
                                        if (pred(static_cast<f64>(mid) * step + offset)) hi = mid;
                                        else lo = mid + 1;
                                    }
                                    return lo;
                                };
                                const i64 firstIdx = findBoundary([](f64 v) { return v >= 0.0; });
                                const i64 endIdx   = findBoundary([totalLen](f64 v) { return v > totalLen + 1e-9; });
                                for (i64 si = firstIdx; si < endIdx && cloneLocals.size() < maxClones; ++si) {
                                    const f64 d = std::clamp(static_cast<f64>(si) * step + offset, 0.0, totalLen);
                                    Vec3d p{}, t{};
                                    evalAtDist(d, p, t);
                                    pushSplineFrame(p, t);
                                }
                            }
                        }
                    }
                } else if (!surfaceClonerMeshes_.empty()) {
                    struct TargetMeshRef { u32 meshIdx; Mat4d world; Mat4d toGen; };
                    std::vector<TargetMeshRef> targetRefs;
                    if (meshIndices_[tSlot] < surfaceClonerMeshes_.size() && surfaceClonerMeshes_[meshIndices_[tSlot]].indices.size() >= 3) {
                        targetRefs.push_back({meshIndices_[tSlot], worldTransforms_[tSlot], Mat4d::mulAffine(invGenW, worldTransforms_[tSlot])});
                    } else {
                        std::vector<EvaluatedOccurrence> tgtOccs;
                        collectSubtreeMeshes(targetId, Mat4d::identity(), targetId, flags_[tSlot], tgtOccs, depth + 1, false);
                        for (const auto& o : tgtOccs) {
                            if (o.meshIndex < surfaceClonerMeshes_.size() && surfaceClonerMeshes_[o.meshIndex].indices.size() >= 3) {
                                targetRefs.push_back({o.meshIndex, o.world, Mat4d::mulAffine(invGenW, o.world)});
                            }
                        }
                    }

                    // Exact PWA `surfacePlacements` rigid world-to-cloner surface frame (index.html:74093..74104)
                    auto surfaceSampleToClonerFrame = [&](const Mat4d& targetWorld, const Mat4d& invTargetWorld,
                                                          Vec3d localPos, Vec3d localUnitN) -> Mat4d {
                        const Vec3d worldPt = targetWorld.transformPoint(localPos);
                        const Vec3d rawY{
                            localUnitN.x * invTargetWorld.m[0] + localUnitN.y * invTargetWorld.m[1] + localUnitN.z * invTargetWorld.m[2],
                            localUnitN.x * invTargetWorld.m[4] + localUnitN.y * invTargetWorld.m[5] + localUnitN.z * invTargetWorld.m[6],
                            localUnitN.x * invTargetWorld.m[8] + localUnitN.y * invTargetWorld.m[9] + localUnitN.z * invTargetWorld.m[10],
                        };
                        const f64 yl = length(rawY);
                        const Vec3d y = (yl > 1e-12) ? (rawY * (1.0 / yl)) : Vec3d{0.0, 1.0, 0.0};
                        const Mat4d pf = placementFrame({0.0, 0.0, 0.0}, localUnitN, true);
                        const Vec3d localTan{pf.m[0], pf.m[1], pf.m[2]};
                        const Vec3d cr = cross(targetWorld.transformVector(localTan), y);
                        const f64 zl = length(cr);
                        Vec3d z;
                        if (zl > 1e-12) {
                            z = cr * (1.0 / zl);
                        } else {
                            const Vec3d fb = cross(std::abs(y.x) < 0.8 ? Vec3d{1.0, 0.0, 0.0} : Vec3d{0.0, 0.0, 1.0}, y);
                            z = normalize(fb);
                        }
                        const Vec3d x = cross(y, z);
                        Mat4d wf = Mat4d::identity();
                        wf.m[0] = x.x;  wf.m[1] = x.y;  wf.m[2]  = x.z;
                        wf.m[4] = y.x;  wf.m[5] = y.y;  wf.m[6]  = y.z;
                        wf.m[8] = z.x;  wf.m[9] = z.y;  wf.m[10] = z.z;
                        wf.m[12] = worldPt.x; wf.m[13] = worldPt.y; wf.m[14] = worldPt.z;
                        return Mat4d::mulAffine(invGenW, wf);
                    };

                    auto buildCofactorMeasure = [](const Mat4d& w, f64 cols9[9]) -> bool {
                        const Vec3d a0{w.m[0], w.m[1], w.m[2]};
                        const Vec3d a1{w.m[4], w.m[5], w.m[6]};
                        const Vec3d a2{w.m[8], w.m[9], w.m[10]};
                        const Vec3d c0 = cross(a1, a2);
                        const Vec3d c1 = cross(a2, a0);
                        const Vec3d c2 = cross(a0, a1);
                        const f64 largest = std::max({length(c0), length(c1), length(c2)});
                        if (!(largest > 1e-18) || !std::isfinite(largest)) return false;
                        const f64 invL = 1.0 / largest;
                        cols9[0] = c0.x * invL; cols9[1] = c0.y * invL; cols9[2] = c0.z * invL;
                        cols9[3] = c1.x * invL; cols9[4] = c1.y * invL; cols9[5] = c1.z * invL;
                        cols9[6] = c2.x * invL; cols9[7] = c2.y * invL; cols9[8] = c2.z * invL;
                        return true;
                    };

                    if (!targetRefs.empty()) {
                        const u32 maxClones = static_cast<u32>(std::min<u64>(std::max(cp->effectiveRadialOrObjectCount(), 1u), kMaxEvalClones));
                        if (cp->surfaceDistribution == 1u) {
                            // Vertex mode: unique vertices across target meshes
                            std::unordered_set<u64> seenV;
                            for (const auto& tr : targetRefs) {
                                const CanonicalMesh& tm = surfaceClonerMeshes_[tr.meshIdx];
                                const Mat4d invTargetW = Mat4d::inverseAffine(tr.world);
                                for (size_t vi = 0; vi < tm.positions.size() && cloneLocals.size() < maxClones; ++vi) {
                                    const Vec3d lp{tm.positions[vi].x, tm.positions[vi].y, tm.positions[vi].z};
                                    const Vec3d p = tr.toGen.transformPoint(lp);
                                    const u64 vk = (static_cast<u64>(static_cast<i64>(std::llround(p.x * 1e4)) & 0x1FFFFF) |
                                                   (static_cast<u64>(static_cast<i64>(std::llround(p.y * 1e4)) & 0x1FFFFF) << 21) |
                                                   (static_cast<u64>(static_cast<i64>(std::llround(p.z * 1e4)) & 0x1FFFFF) << 42));
                                    if (!seenV.insert(vk).second) continue;
                                    Vec3d ln{0.0, 1.0, 0.0};
                                    if (vi < tm.normals.size()) {
                                        ln = {tm.normals[vi].x, tm.normals[vi].y, tm.normals[vi].z};
                                        if (length(ln) > 1e-9) ln = normalize(ln);
                                        else ln = {0.0, 1.0, 0.0};
                                    }
                                    cloneLocals.push_back(surfaceSampleToClonerFrame(tr.world, invTargetW, lp, ln));
                                }
                            }
                        } else if (cp->surfaceDistribution == 2u) {
                            // Edge midpoint mode
                            std::unordered_set<u64> seenE;
                            for (const auto& tr : targetRefs) {
                                const CanonicalMesh& tm = surfaceClonerMeshes_[tr.meshIdx];
                                const Mat4d invTargetW = Mat4d::inverseAffine(tr.world);
                                const size_t tc = tm.indices.size() / 3;
                                for (size_t t = 0; t < tc && cloneLocals.size() < maxClones; ++t) {
                                    const u32 idx[3] = {tm.indices[t * 3 + 0], tm.indices[t * 3 + 1], tm.indices[t * 3 + 2]};
                                    const Vec3d lpts[3] = {
                                        {tm.positions[idx[0]].x, tm.positions[idx[0]].y, tm.positions[idx[0]].z},
                                        {tm.positions[idx[1]].x, tm.positions[idx[1]].y, tm.positions[idx[1]].z},
                                        {tm.positions[idx[2]].x, tm.positions[idx[2]].y, tm.positions[idx[2]].z},
                                    };
                                    Vec3d lfn = cross(lpts[1] - lpts[0], lpts[2] - lpts[0]);
                                    lfn = (length(lfn) > 1e-12) ? normalize(lfn) : Vec3d{0.0, 1.0, 0.0};
                                    for (int e = 0; e < 3 && cloneLocals.size() < maxClones; ++e) {
                                        const Vec3d lmid = (lpts[e] + lpts[(e + 1) % 3]) * 0.5;
                                        const Vec3d mid = tr.toGen.transformPoint(lmid);
                                        const u64 ek = (static_cast<u64>(static_cast<i64>(std::llround(mid.x * 1e4)) & 0x1FFFFF) |
                                                       (static_cast<u64>(static_cast<i64>(std::llround(mid.y * 1e4)) & 0x1FFFFF) << 21) |
                                                       (static_cast<u64>(static_cast<i64>(std::llround(mid.z * 1e4)) & 0x1FFFFF) << 42));
                                        if (!seenE.insert(ek).second) continue;
                                        cloneLocals.push_back(surfaceSampleToClonerFrame(tr.world, invTargetW, lmid, lfn));
                                    }
                                }
                            }
                        } else if (targetRefs.size() == 1u && cp->surfaceDistribution == 0u) {
                            // Canonical single-mesh Surface Cloner: 100% bit-exact with PWA `surfacePlacements` + WASM `surface_sample_*`!
                            const auto& tr = targetRefs[0];
                            const CanonicalMesh& tm = surfaceClonerMeshes_[tr.meshIdx];
                            const u32 vCount = static_cast<u32>(tm.positions.size());
                            const u32 tCount = static_cast<u32>(tm.indices.size() / 3u);
                            f64 cols9[9]{};
                            if (vCount > 0u && tCount > 0u && buildCofactorMeasure(tr.world, cols9)) {
                                std::vector<f64> cumAreas(tCount);
                                f64 totalArea = 0.0;
                                if (computeSurfaceSampleAreas(&tm.positions[0].x, vCount, tm.indices.data(), tCount, cols9, totalArea, cumAreas.data())) {
                                    std::vector<f64> samples(static_cast<size_t>(maxClones) * 6u);
                                    if (sampleSurfacePointsLcg(&tm.positions[0].x, vCount, tm.indices.data(), cumAreas.data(), tCount, totalArea, maxClones, cp->seed, samples.data())) {
                                        const Mat4d invTargetW = Mat4d::inverseAffine(tr.world);
                                        cloneLocals.reserve(maxClones);
                                        for (u32 si = 0; si < maxClones; ++si) {
                                            const size_t o = static_cast<size_t>(si) * 6u;
                                            cloneLocals.push_back(surfaceSampleToClonerFrame(
                                                tr.world, invTargetW,
                                                {samples[o + 0], samples[o + 1], samples[o + 2]},
                                                {samples[o + 3], samples[o + 4], samples[o + 5]}));
                                        }
                                    }
                                }
                            }
                        } else {
                            // Multi-mesh Area-Weighted or Poisson Blue-Noise Disk sampling using the same 3-draw LCG & rigid surface frame
                            struct MultiTriRec { u32 refIdx; u32 triIdx; f64 cdf; };
                            std::vector<MultiTriRec> tris;
                            std::vector<Mat4d> invTargetWorlds(targetRefs.size());
                            f64 totalArea = 0.0;
                            for (size_t ri = 0; ri < targetRefs.size(); ++ri) {
                                const auto& tr = targetRefs[ri];
                                invTargetWorlds[ri] = Mat4d::inverseAffine(tr.world);
                                const CanonicalMesh& tm = surfaceClonerMeshes_[tr.meshIdx];
                                const u32 tc = static_cast<u32>(tm.indices.size() / 3u);
                                tris.reserve(tris.size() + tc);
                                for (u32 t = 0; t < tc; ++t) {
                                    const Vec3d a = tr.world.transformPoint({tm.positions[tm.indices[t * 3 + 0]].x, tm.positions[tm.indices[t * 3 + 0]].y, tm.positions[tm.indices[t * 3 + 0]].z});
                                    const Vec3d b = tr.world.transformPoint({tm.positions[tm.indices[t * 3 + 1]].x, tm.positions[tm.indices[t * 3 + 1]].y, tm.positions[tm.indices[t * 3 + 1]].z});
                                    const Vec3d c = tr.world.transformPoint({tm.positions[tm.indices[t * 3 + 2]].x, tm.positions[tm.indices[t * 3 + 2]].y, tm.positions[tm.indices[t * 3 + 2]].z});
                                    const f64 area = length(cross(b - a, c - a));
                                    if (!(area > 0.0) || !std::isfinite(area)) continue;
                                    totalArea += area;
                                    tris.push_back({static_cast<u32>(ri), t, totalArea});
                                }
                            }
                            if (totalArea > 0.0 && !tris.empty()) {
                                const bool isPoisson = (cp->surfaceDistribution == 3u);
                                const f64 minDist = isPoisson
                                                        ? (cp->poissonRadius > 1e-5 ? cp->poissonRadius : std::sqrt((0.5 * totalArea) / std::max<f64>(2.0 * maxClones, 1.0)))
                                                        : 0.0;
                                const f64 minDistSq = minDist * minDist;
                                const u32 maxTrials = isPoisson ? std::min<u32>(maxClones * 12u, 200000u) : maxClones;
                                std::vector<Vec3d> acceptedPts;
                                if (isPoisson) acceptedPts.reserve(maxClones);
                                cloneLocals.reserve(maxClones);
                                u32 lcgSeed = cp->seed;
                                auto nextRand01 = [&]() -> f64 {
                                    lcgSeed = lcgSeed * 1664525u + 1013904223u;
                                    return static_cast<f64>(lcgSeed) / 4294967296.0;
                                };
                                for (u32 trial = 0; trial < maxTrials && cloneLocals.size() < maxClones; ++trial) {
                                    const f64 rArea = nextRand01() * totalArea;
                                    size_t lo = 0u, hi = tris.size() - 1u;
                                    while (lo < hi) {
                                        const size_t mid = lo + (hi - lo) / 2u;
                                        if (tris[mid].cdf <= rArea) lo = mid + 1u;
                                        else hi = mid;
                                    }
                                    const f64 u = std::sqrt(nextRand01());
                                    const f64 v = nextRand01();
                                    const f64 w0 = 1.0 - u, w1 = u * (1.0 - v), w2 = u * v;
                                    const auto& rec = tris[lo];
                                    const auto& tr = targetRefs[rec.refIdx];
                                    const CanonicalMesh& tm = surfaceClonerMeshes_[tr.meshIdx];
                                    const u32 ia = tm.indices[rec.triIdx * 3u], ib = tm.indices[rec.triIdx * 3u + 1u], ic = tm.indices[rec.triIdx * 3u + 2u];
                                    const Vec3d la{tm.positions[ia].x, tm.positions[ia].y, tm.positions[ia].z};
                                    const Vec3d lb{tm.positions[ib].x, tm.positions[ib].y, tm.positions[ib].z};
                                    const Vec3d lc{tm.positions[ic].x, tm.positions[ic].y, tm.positions[ic].z};
                                    const Vec3d lp = la * w0 + lb * w1 + lc * w2;
                                    if (isPoisson) {
                                        const Vec3d gp = tr.toGen.transformPoint(lp);
                                        bool tooClose = false;
                                        for (const Vec3d& ap : acceptedPts) {
                                            const Vec3d dd = gp - ap;
                                            if (dot(dd, dd) < minDistSq) { tooClose = true; break; }
                                        }
                                        if (tooClose) continue;
                                        acceptedPts.push_back(gp);
                                    }
                                    Vec3d ln = cross(lb - la, lc - la);
                                    ln = (length(ln) > 1e-12) ? normalize(ln) : Vec3d{0.0, 1.0, 0.0};
                                    cloneLocals.push_back(surfaceSampleToClonerFrame(tr.world, invTargetWorlds[rec.refIdx], lp, ln));
                                }
                            }
                        }
                    }
                }
            }
        } else { // Radial
            cloneCount = static_cast<u32>(std::min<u64>(std::max(cp->effectiveRadialOrObjectCount(), 1u), kMaxEvalClones));
            radialStart = cp->startAngleDeg * (kPiD / 180.0);
            radialSpan = cp->endAngleDeg * (kPiD / 180.0) - radialStart;
            radialDenom = std::max<f64>(1.0, static_cast<f64>(cloneCount));
        }
        if (surfaceLocals) cloneCount = static_cast<u32>(cloneLocals.size());

        // Precompute pivot-cancelling world-offset translation for each top-level child family
        // (index.html:74830..74835: cancels world pivot position while keeping child's authored world rotation & scale!)
        std::vector<Mat4d> familyPivotCancel(kids.size());
        for (size_t ki = 0; ki < kids.size(); ++ki) {
            const u32 sSlot = kids[ki];
            const Vec3d pivotLocal = localPivots_[sSlot].translationVec();
            const Vec3d pivotWorld = worldTransforms_[sSlot].transformPoint(pivotLocal);
            familyPivotCancel[ki] = Mat4d::translation({-pivotWorld.x, -pivotWorld.y, -pivotWorld.z});
        }

        // Apply deterministic 9-draw LCG Random PSR about copy pivots & alternate across top-level child source families
        for (u32 i = 0; i < cloneCount; ++i) {
            Mat4d localM;
            if (cp->mode == ClonerMode::Grid) {
                const u32 x = i % gridX;
                const u32 y = (i / gridX) % gridY;
                const u32 z = i / (gridX * gridY);
                localM = Mat4d::translation({
                    (static_cast<f64>(x) - 0.5 * static_cast<f64>(gridX - 1u)) * cp->spacing.x,
                    (static_cast<f64>(y) - 0.5 * static_cast<f64>(gridY - 1u)) * cp->spacing.y,
                    (static_cast<f64>(z) - 0.5 * static_cast<f64>(gridZ - 1u)) * cp->spacing.z
                });
            } else if (cp->mode == ClonerMode::Linear) {
                localM = Mat4d::translation(cp->spacing * static_cast<f64>(i));
            } else if (surfaceLocals) {
                localM = cloneLocals[i];
            } else {
                const f64 ang = radialStart + radialSpan * (static_cast<f64>(i) / radialDenom);
                const f64 s = std::sin(ang), c = std::cos(ang);
                if (cp->alignToCircle) {
                    localM = placementFrame({cp->radius * c, 0.0, cp->radius * s}, {-s, 0.0, c}, false);
                } else {
                    localM = Mat4d::translation({cp->radius * c, 0.0, cp->radius * s});
                }
            }
            if (hasRandom) {
                u32 seed = replicaRandomJump(static_cast<u64>(i) * 9ull, cp->seed);
                auto randSym = [&]() -> f64 {
                    seed = seed * 1664525u + 1013904223u;
                    return static_cast<f64>(seed) / 2147483648.0 - 1.0;
                };
                const f64 rx = randSym() * cp->randomAngleDeg.x * (kPiD / 180.0);
                const f64 ry = randSym() * cp->randomAngleDeg.y * (kPiD / 180.0);
                const f64 rz = randSym() * cp->randomAngleDeg.z * (kPiD / 180.0);
                Mat4d variation = Mat4d::mulAffine(Mat4d::mulAffine(Mat4d::rotationX(rx), Mat4d::rotationY(ry)), Mat4d::rotationZ(rz));
                const f64 sx0 = std::max(1e-6, 1.0 + randSym() * cp->randomScale.x * 0.01);
                const f64 sy0 = std::max(1e-6, 1.0 + randSym() * cp->randomScale.y * 0.01);
                const f64 sz0 = std::max(1e-6, 1.0 + randSym() * cp->randomScale.z * 0.01);
                const f64 sx = sx0;
                const f64 sy = cp->uniformScale ? sx0 : sy0;
                const f64 sz = cp->uniformScale ? sx0 : sz0;
                for (int c = 0; c < 3; ++c) {
                    variation.m[0 + c] *= sx;
                    variation.m[4 + c] *= sy;
                    variation.m[8 + c] *= sz;
                }
                localM = Mat4d::mulAffine(localM, variation);
                localM.m[12] += randSym() * cp->randomPos.x;
                localM.m[13] += randSym() * cp->randomPos.y;
                localM.m[14] += randSym() * cp->randomPos.z;
            }
            const size_t famIdx = static_cast<size_t>(i) % kids.size();
            const EntityId src = entityIds_[kids[famIdx]];
            const Mat4d cloneWorld = Mat4d::mulAffine(genWorld, localM);
            const Mat4d prefix = Mat4d::mulAffine(cloneWorld, familyPivotCancel[famIdx]);
            collectSubtreeMeshes(src, prefix, genId, ownerFlags, outOccurrences, depth + 1);
        }
    }
}

void SceneStore::collectEvaluatedOccurrences(std::vector<EvaluatedOccurrence>& outOccurrences,
                                             bool includeSuppressedSelectedSources) const {
    outOccurrences.clear();
    const u32 n = count();
    if (n == 0) return;

    // Identify entities consumed by an active visible Symmetry, Cloner, Boolean, or Unite ancestor
    std::vector<u8> consumed(n, 0);
    if (hasActiveGenerators()) {
        for (u32 i = 0; i < n; ++i) {
            const EntityKind k = kinds_[i];
            if (k != EntityKind::Symmetry && k != EntityKind::Cloner &&
                k != EntityKind::Boolean && k != EntityKind::Unite) continue;
            if ((flags_[i] & (kEntityVisible | kEntityEnabled)) != (kEntityVisible | kEntityEnabled)) continue;
            // Empty / failed / incomplete Boolean or Unite must REVEAL its operands (canonical HTML contract)!
            if ((k == EntityKind::Boolean || k == EntityKind::Unite) && meshIndices_[i] == kInvalidU32) continue;
            for (EntityId c : childrenOf(entityIds_[i])) {
                for (EntityId desc : subtreeOf(c)) {
                    consumed[handles_.toDense(desc)] = 1;
                }
            }
        }
    }

    for (u32 i = 0; i < n; ++i) {
        if (!isSlotVisibleEffective(i)) continue;
        const EntityKind k = kinds_[i];

        const bool isSolidGen =
            (k == EntityKind::ParamSolid || k == EntityKind::Plant || k == EntityKind::SplinePatch ||
             k == EntityKind::Extrude || k == EntityKind::Lathe || k == EntityKind::Sweep ||
             k == EntityKind::Boolean || k == EntityKind::Unite || k == EntityKind::Spline);
        if ((k == EntityKind::Mesh || k == EntityKind::StockAsset || (isSolidGen && (flags_[i] & kEntityEnabled) != 0)) &&
            meshIndices_[i] != kInvalidU32) {
            if (consumed[i] && !(includeSuppressedSelectedSources && (flags_[i] & kEntitySelected))) {
                continue;
            }
            EvaluatedOccurrence occ{};
            occ.ownerId     = entityIds_[i];
            occ.sourceId    = entityIds_[i];
            occ.world       = worldTransforms_[i];
            occ.meshIndex   = meshIndices_[i];
            occ.materialId  = effectiveMaterialId(entityIds_[i]);
            occ.localSphere = localSpheres_[i];
            occ.colorRgba8  = colorRgba8_[i];
            occ.roughness8  = roughness8_[i];
            occ.metallic8   = metallic8_[i];
            occ.matType     = matTypes_[i];
            occ.flags       = flags_[i];
            outOccurrences.push_back(occ);
        } else if ((k == EntityKind::Instance || k == EntityKind::Symmetry || k == EntityKind::Cloner) &&
                   (flags_[i] & kEntityEnabled) != 0 && !consumed[i]) {
            collectGeneratorOccurrencesFor(entityIds_[i], outOccurrences, 0);
        }
    }
}

void SceneStore::collectGpuLights(std::vector<GpuSceneLight>& outLights) const {
    outLights.clear();
    if (lightParams_.empty()) return;
    outLights.reserve(std::min<size_t>(lightParams_.size(), 16u));

    for (const auto& [rawId, lp] : lightParams_) {
        const EntityId id{rawId};
        if (!isAlive(id)) continue;
        const u32 slot = handles_.toDense(id);
        // Frame contract (OP-14.01): Sunlight illumination is gated ONLY on Green Enable
        // (and ancestor enable), NEVER on viewport visibility (hiding the 3D sun helper keeps light ON!).
        if (!isSlotEnabledEffective(slot)) continue;

        const Mat4d& w = worldTransforms_[slot];
        GpuSceneLight gl{};
        if (lp.kind == LightKind::Directional) {
            // Frame contract: Infinite/Directional light emits along local +X, so direction TOWARD light (L) is -localX!
            Vec3d dir = normalize(w.transformVector({-1.0, 0.0, 0.0}));
            gl.posOrDirGpuOrigin = {static_cast<f32>(dir.x), static_cast<f32>(dir.y), static_cast<f32>(dir.z), 0.0f};
        } else {
            const Vec3d p = w.translationVec() - gpuOrigin_;
            gl.posOrDirGpuOrigin = {static_cast<f32>(p.x), static_cast<f32>(p.y), static_cast<f32>(p.z), 1.0f};
        }
        gl.colorAndIntensity = {lp.color.x, lp.color.y, lp.color.z, std::max(lp.intensity, 0.0f)};
        gl.params            = {std::max(lp.radius, 0.01f), 1.0f, 0.0f, 0.0f};
        outLights.push_back(gl);
    }
}

// =============================================================================
// Floating Origin Rebasing & GPU Instance Packing (500k Zero-Overhead Fast Path!)
// =============================================================================

void SceneStore::packGpuSlot(u32 slot, GpuInstanceData& dst) const {
    const Mat4d& w = worldTransforms_[slot];
    dst.localToGpuOrigin = Float3x4::fromWorldCameraRelative(w, gpuOrigin_);

    const BoundingSphere4f ls = localSpheres_[slot];
    const Vec3d wc = w.transformPoint({ls.x, ls.y, ls.z});
    const f32 wr = static_cast<f32>(static_cast<f64>(ls.r) * w.maxAxisScale());
    dst.sphereGpuOrigin = {
        static_cast<f32>(wc.x - gpuOrigin_.x),
        static_cast<f32>(wc.y - gpuOrigin_.y),
        static_cast<f32>(wc.z - gpuOrigin_.z),
        wr
    };

    dst.meshIndex  = meshIndices_[slot];
    dst.colorRgba8 = colorRgba8_[slot];

    u8 effFlags = isSlotVisibleEffective(slot)
                      ? flags_[slot]
                      : static_cast<u8>(flags_[slot] & ~kEntityVisible);
    if (!curvatureTags_.empty()) {
        if (const CurvatureTag* ct = curvatureTag(entityIds_[slot])) {
            effFlags |= (ct->mode == CurvatureMode::Gaussian) ? kEntityCurvatureGaussian : kEntityCurvatureBend;
        }
    }
    const u32 matId = effectiveMaterialId(entityIds_[slot]);
    if (matId != kInvalidU32 && matId < materials_.size()) {
        dst.flagsAndMaterial =
            static_cast<u32>(effFlags | kEntityUseMaterialId) |
            ((matId & 0xFFFFFFu) << 8u);
    } else {
        dst.flagsAndMaterial =
            static_cast<u32>(effFlags & ~kEntityUseMaterialId) |
            (static_cast<u32>(roughness8_[slot]) << 8) |
            (static_cast<u32>(metallic8_[slot]) << 16) |
            (static_cast<u32>(matTypes_[slot]) << 24);
    }
    dst.entityRaw = entityIds_[slot].raw;
}

void SceneStore::packOccurrence(const EvaluatedOccurrence& occ, GpuInstanceData& dst) const {
    const Mat4d& w = occ.world;
    dst.localToGpuOrigin = Float3x4::fromWorldCameraRelative(w, gpuOrigin_);

    const BoundingSphere4f ls = occ.localSphere;
    const Vec3d wc = w.transformPoint({ls.x, ls.y, ls.z});
    const f32 wr = static_cast<f32>(static_cast<f64>(ls.r) * w.maxAxisScale());
    dst.sphereGpuOrigin = {
        static_cast<f32>(wc.x - gpuOrigin_.x),
        static_cast<f32>(wc.y - gpuOrigin_.y),
        static_cast<f32>(wc.z - gpuOrigin_.z),
        wr
    };

    dst.meshIndex  = occ.meshIndex;
    dst.colorRgba8 = occ.colorRgba8;

    u8 occFlags = occ.flags;
    if (!curvatureTags_.empty()) {
        const CurvatureTag* ct = curvatureTag(occ.sourceId);
        if (!ct) ct = curvatureTag(occ.ownerId);
        if (ct) {
            occFlags |= (ct->mode == CurvatureMode::Gaussian) ? kEntityCurvatureGaussian : kEntityCurvatureBend;
        }
    }
    const u32 matId = occ.materialId;
    if (matId != kInvalidU32 && matId < materials_.size()) {
        dst.flagsAndMaterial =
            static_cast<u32>(occFlags | kEntityUseMaterialId) |
            ((matId & 0xFFFFFFu) << 8u);
    } else {
        dst.flagsAndMaterial =
            static_cast<u32>(occFlags & ~kEntityUseMaterialId) |
            (static_cast<u32>(occ.roughness8) << 8) |
            (static_cast<u32>(occ.metallic8) << 16) |
            (static_cast<u32>(occ.matType) << 24);
    }
    dst.entityRaw = occ.ownerId.raw;
}

bool SceneStore::syncGpuInstances(Vec3d cameraWorldPos,
                                  JobSystem& jobs,
                                  std::vector<GpuInstanceData>& outGpuInstances,
                                  std::vector<u32>& outDirtySlots) {
    outDirtySlots.clear();
    const u32 n = count();

    const Vec3d dist = cameraWorldPos - gpuOrigin_;
    if (dot(dist, dist) > kRebaseRadius * kRebaseRadius) {
        gpuOrigin_ = cameraWorldPos;
        fullGpuUploadPending_ = true;
    }

    // Fast path for plain 500k scenes with zero active generators (0 extra allocations, 0 overhead!)
    if (!hasActiveGenerators()) {
        if (!lastEvaluatedOccurrences_.empty()) lastEvaluatedOccurrences_.clear();
        if (outGpuInstances.size() != n) {
            outGpuInstances.resize(n);
            fullGpuUploadPending_ = true;
        }

        if (fullGpuUploadPending_) {
            jobs.parallelFor(n, 4096, [&](u32 a, u32 b) {
                for (u32 i = a; i < b; ++i) {
                    packGpuSlot(i, outGpuInstances[i]);
                    dirtyGpu_[i] = 0;
                }
            });
            dirtyGpuList_.clear();
            fullGpuUploadPending_ = false;
            return true;
        }

        if (!dirtyGpuList_.empty()) {
            for (u32 slot : dirtyGpuList_) {
                if (slot < n) {
                    packGpuSlot(slot, outGpuInstances[slot]);
                    dirtyGpu_[slot] = 0;
                    outDirtySlots.push_back(slot);
                }
            }
            dirtyGpuList_.clear();
        }
        return false;
    }

    // Generator-aware path: emit primary slots + evaluated generator occurrences
    if (!fullGpuUploadPending_ && dirtyGpuList_.empty() && !outGpuInstances.empty()) {
        return false;
    }

    collectEvaluatedOccurrences(lastEvaluatedOccurrences_, true);
    outGpuInstances.resize(lastEvaluatedOccurrences_.size());
    for (size_t i = 0; i < lastEvaluatedOccurrences_.size(); ++i) {
        packOccurrence(lastEvaluatedOccurrences_[i], outGpuInstances[i]);
    }
    for (u32 i = 0; i < n; ++i) dirtyGpu_[i] = 0;
    dirtyGpuList_.clear();
    fullGpuUploadPending_ = false;
    return true;
}

EntityId SceneStore::resolvePickedOccurrence(u32 instanceIdx,
                                             EntityId fallbackEntity,
                                             ActiveSymmetryOccurrence* outSymOcc) const {
    if (outSymOcc) *outSymOcc = {};
    if (hasActiveGenerators() && instanceIdx < lastEvaluatedOccurrences_.size()) {
        const auto& occ = lastEvaluatedOccurrences_[instanceIdx];
        if (occ.isSymmetryOccurrence && occ.symmetrySourceId.isValid() && isAlive(occ.symmetrySourceId)) {
            if (outSymOcc) {
                outSymOcc->sourceId    = occ.symmetrySourceId;
                outSymOcc->ownerId     = occ.ownerId;
                outSymOcc->sourceToOcc = occ.sourceToOccurrence;
                outSymOcc->active      = true;
            }
            return occ.symmetrySourceId;
        }
        if (occ.ownerId.isValid() && isAlive(occ.ownerId)) {
            return occ.ownerId;
        }
    }
    return fallbackEntity;
}

} // namespace frame

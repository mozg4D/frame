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

        // Deterministic per-copy PRNG with strict seed/index prefix stability!
        auto hashRand = [](u32 seed, u32 copyIdx, u32 ch) -> f64 {
            u32 h = (seed * 747796405u) ^ (copyIdx * 2891336453u) ^ (ch * 277803737u);
            h = ((h >> ((h >> 28u) + 4u)) ^ h) * 277803737u;
            h = (h >> 22u) ^ h;
            return (static_cast<f64>(h & 0x00FFFFFFu) / static_cast<f64>(0x00800000u)) - 1.0; // [-1, +1]
        };

        const bool hasRandom =
            (std::abs(cp->randomPos.x) > 1e-9 || std::abs(cp->randomPos.y) > 1e-9 || std::abs(cp->randomPos.z) > 1e-9 ||
             std::abs(cp->randomAngleDeg.x) > 1e-9 || std::abs(cp->randomAngleDeg.y) > 1e-9 || std::abs(cp->randomAngleDeg.z) > 1e-9 ||
             std::abs(cp->randomScale.x) > 1e-9 || std::abs(cp->randomScale.y) > 1e-9 || std::abs(cp->randomScale.z) > 1e-9);

        // Regular distributions are evaluated directly into the output instead
        // of allocating a 128-byte matrix buffer for every generated copy.
        std::vector<Mat4d> cloneLocals;
        u32 cloneCount = 0;
        u32 gridX = 1, gridY = 1, gridZ = 1;
        f64 radialStart = 0.0, radialSpan = 0.0, radialDenom = 1.0;
        bool surfaceLocals = false;
        if (cp->mode == ClonerMode::Grid) {
            gridX = std::clamp(cp->countX, 1u, 256u);
            gridY = std::clamp(cp->countY, 1u, 64u);
            gridZ = std::clamp(cp->countZ, 1u, 256u);
            cloneCount = static_cast<u32>(std::min<u64>(static_cast<u64>(gridX) * gridY * gridZ, 100000ull));
        } else if (cp->mode == ClonerMode::Linear) {
            cloneCount = std::clamp(cp->countX, 1u, 4096u);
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
                        const u32 maxClones = 50000u;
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
                            const size_t approxCount = std::min<size_t>(maxClones - cloneLocals.size(),
                                                                        static_cast<size_t>(std::floor(totalLen / step)) + 2u);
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
                                    return;
                                }
                                const f64 dl = length(dir);
                                if (dl < 1e-10) {
                                    cloneLocals.push_back(Mat4d::translation(p));
                                    return;
                                }
                                const Vec3d axX = dir * (1.0 / dl);
                                const Vec3d refUp = (std::abs(axX.y) < 0.95) ? Vec3d{0.0, 1.0, 0.0} : Vec3d{0.0, 0.0, 1.0};
                                const Vec3d axZ = normalize(cross(axX, refUp));
                                const Vec3d axY = cross(axZ, axX);
                                Mat4d m = Mat4d::identity();
                                m.m[0] = axX.x; m.m[1] = axX.y; m.m[2]  = axX.z;
                                m.m[4] = axY.x; m.m[5] = axY.y; m.m[6]  = axY.z;
                                m.m[8] = axZ.x; m.m[9] = axZ.y; m.m[10] = axZ.z;
                                m.m[12] = p.x;  m.m[13] = p.y;  m.m[14] = p.z;
                                cloneLocals.push_back(m);
                            };
                            if (pl.closed) {
                                const size_t cnt = std::min<size_t>(maxClones - cloneLocals.size(),
                                                                    std::max<size_t>(1u, static_cast<size_t>(std::floor(totalLen / step))));
                                for (size_t si = 0; si < cnt; ++si) {
                                    f64 d = std::fmod(static_cast<f64>(si) * step + offset, totalLen);
                                    if (d < 0.0) d += totalLen;
                                    Vec3d p{}, t{};
                                    evalAtDist(d, p, t);
                                    pushSplineFrame(p, t);
                                }
                            } else {
                                const i64 firstIdx = static_cast<i64>(std::ceil((-offset - 1e-12) / step));
                                for (size_t si = 0; si < approxCount; ++si) {
                                    const f64 d = static_cast<f64>(firstIdx + static_cast<i64>(si)) * step + offset;
                                    if (d < 0.0) continue;
                                    if (d > totalLen + 1e-9) break;
                                    Vec3d p{}, t{};
                                    evalAtDist(std::clamp(d, 0.0, totalLen), p, t);
                                    pushSplineFrame(p, t);
                                }
                            }
                        }
                    }
                } else if (!surfaceClonerMeshes_.empty()) {
                struct TargetMeshRef { u32 meshIdx; Mat4d toGen; };
                std::vector<TargetMeshRef> targetRefs;
                if (meshIndices_[tSlot] < surfaceClonerMeshes_.size() && surfaceClonerMeshes_[meshIndices_[tSlot]].indices.size() >= 3) {
                    targetRefs.push_back({meshIndices_[tSlot], Mat4d::mulAffine(invGenW, worldTransforms_[tSlot])});
                } else {
                    std::vector<EvaluatedOccurrence> tgtOccs;
                    collectSubtreeMeshes(targetId, Mat4d::identity(), targetId, flags_[tSlot], tgtOccs, depth + 1, false);
                    for (const auto& o : tgtOccs) {
                        if (o.meshIndex < surfaceClonerMeshes_.size() && surfaceClonerMeshes_[o.meshIndex].indices.size() >= 3) {
                            targetRefs.push_back({o.meshIndex, Mat4d::mulAffine(invGenW, o.world)});
                        }
                    }
                }

                auto frameFromPosNormal = [](Vec3d p, Vec3d up) -> Mat4d {
                    if (length(up) < 1e-6) up = {0.0, 1.0, 0.0};
                    else up = normalize(up);
                    Vec3d axX = normalize(std::abs(up.x) < 0.8 ? cross({1.0, 0.0, 0.0}, up) : cross({0.0, 0.0, 1.0}, up));
                    Vec3d axZ = cross(axX, up);
                    Mat4d m = Mat4d::identity();
                    m.m[0] = axX.x; m.m[1] = axX.y; m.m[2]  = axX.z;
                    m.m[4] = up.x;  m.m[5] = up.y;  m.m[6]  = up.z;
                    m.m[8] = axZ.x; m.m[9] = axZ.y; m.m[10] = axZ.z;
                    m.m[12] = p.x;  m.m[13] = p.y;  m.m[14] = p.z;
                    return m;
                };

                if (!targetRefs.empty()) {
                    const u32 maxClones = std::clamp(cp->effectiveRadialOrObjectCount(), 1u, 50000u);
                    if (cp->surfaceDistribution == 1u) {
                        // Vertex mode: unique vertices across target meshes (inverse-transpose normal transform for shear/scale!)
                        std::unordered_set<u64> seenV;
                        for (const auto& tr : targetRefs) {
                            const CanonicalMesh& tm = surfaceClonerMeshes_[tr.meshIdx];
                            const Mat4d invToGen = Mat4d::inverseAffine(tr.toGen);
                            for (size_t vi = 0; vi < tm.positions.size() && cloneLocals.size() < maxClones; ++vi) {
                                const Vec3d p = tr.toGen.transformPoint({tm.positions[vi].x, tm.positions[vi].y, tm.positions[vi].z});
                                const u64 vk = (static_cast<u64>(static_cast<i64>(std::llround(p.x * 1e4)) & 0x1FFFFF) |
                                               (static_cast<u64>(static_cast<i64>(std::llround(p.y * 1e4)) & 0x1FFFFF) << 21) |
                                               (static_cast<u64>(static_cast<i64>(std::llround(p.z * 1e4)) & 0x1FFFFF) << 42));
                                if (!seenV.insert(vk).second) continue;
                                Vec3d n{0.0, 1.0, 0.0};
                                if (vi < tm.normals.size()) {
                                    const Vec3d ln{tm.normals[vi].x, tm.normals[vi].y, tm.normals[vi].z};
                                    // Cofactor / inverse-transpose M^{-T} preserves dot(M*p, M^{-T}*n) = dot(p, n) even for det(M) < 0!
                                    n = {
                                        invToGen.m[0] * ln.x + invToGen.m[1] * ln.y + invToGen.m[2]  * ln.z,
                                        invToGen.m[4] * ln.x + invToGen.m[5] * ln.y + invToGen.m[6]  * ln.z,
                                        invToGen.m[8] * ln.x + invToGen.m[9] * ln.y + invToGen.m[10] * ln.z,
                                    };
                                }
                                cloneLocals.push_back(frameFromPosNormal(p, n));
                            }
                        }
                    } else if (cp->surfaceDistribution == 2u) {
                        // Edge midpoint mode
                        std::unordered_set<u64> seenE;
                        for (const auto& tr : targetRefs) {
                            const CanonicalMesh& tm = surfaceClonerMeshes_[tr.meshIdx];
                            const f64 nSign = (tr.toGen.determinant3x3() < 0.0) ? -1.0 : 1.0;
                            const size_t tc = tm.indices.size() / 3;
                            for (size_t t = 0; t < tc && cloneLocals.size() < maxClones; ++t) {
                                const u32 idx[3] = {tm.indices[t * 3 + 0], tm.indices[t * 3 + 1], tm.indices[t * 3 + 2]};
                                const Vec3d pts[3] = {
                                    tr.toGen.transformPoint({tm.positions[idx[0]].x, tm.positions[idx[0]].y, tm.positions[idx[0]].z}),
                                    tr.toGen.transformPoint({tm.positions[idx[1]].x, tm.positions[idx[1]].y, tm.positions[idx[1]].z}),
                                    tr.toGen.transformPoint({tm.positions[idx[2]].x, tm.positions[idx[2]].y, tm.positions[idx[2]].z}),
                                };
                                const Vec3d fn = cross(pts[1] - pts[0], pts[2] - pts[0]) * nSign;
                                for (int e = 0; e < 3 && cloneLocals.size() < maxClones; ++e) {
                                    const Vec3d mid = (pts[e] + pts[(e + 1) % 3]) * 0.5;
                                    const u64 ek = (static_cast<u64>(static_cast<i64>(std::llround(mid.x * 1e4)) & 0x1FFFFF) |
                                                   (static_cast<u64>(static_cast<i64>(std::llround(mid.y * 1e4)) & 0x1FFFFF) << 21) |
                                                   (static_cast<u64>(static_cast<i64>(std::llround(mid.z * 1e4)) & 0x1FFFFF) << 42));
                                    if (!seenE.insert(ek).second) continue;
                                    cloneLocals.push_back(frameFromPosNormal(mid, fn));
                                }
                            }
                        }
                    } else {
                        // Surface (Area-Weighted) or Poisson Blue-Noise Disk sampling across all target meshes!
                        struct TriSampleRec { Vec3d a, b, c, up; f64 cdf; };
                        std::vector<TriSampleRec> tris;
                        f64 totalArea = 0.0;
                        for (const auto& tr : targetRefs) {
                            const CanonicalMesh& tm = surfaceClonerMeshes_[tr.meshIdx];
                            const f64 nSign = (tr.toGen.determinant3x3() < 0.0) ? -1.0 : 1.0;
                            const size_t tc = tm.indices.size() / 3;
                            tris.reserve(tris.size() + tc);
                            for (size_t t = 0; t < tc; ++t) {
                                const Vec3d a = tr.toGen.transformPoint({tm.positions[tm.indices[t * 3 + 0]].x, tm.positions[tm.indices[t * 3 + 0]].y, tm.positions[tm.indices[t * 3 + 0]].z});
                                const Vec3d b = tr.toGen.transformPoint({tm.positions[tm.indices[t * 3 + 1]].x, tm.positions[tm.indices[t * 3 + 1]].y, tm.positions[tm.indices[t * 3 + 1]].z});
                                const Vec3d c = tr.toGen.transformPoint({tm.positions[tm.indices[t * 3 + 2]].x, tm.positions[tm.indices[t * 3 + 2]].y, tm.positions[tm.indices[t * 3 + 2]].z});
                                const Vec3d cr = cross(b - a, c - a) * nSign;
                                const f64 area = 0.5 * length(cr);
                                if (area < 1e-12) continue;
                                totalArea += area;
                                tris.push_back({a, b, c, cr * (0.5 / area), totalArea});
                            }
                        }
                        if (totalArea > 1e-12 && !tris.empty()) {
                            const bool isPoisson = (cp->surfaceDistribution == 3u);
                            const f64 minDist = isPoisson
                                                    ? (cp->poissonRadius > 1e-5 ? cp->poissonRadius : std::sqrt(totalArea / std::max<f64>(2.0 * maxClones, 1.0)))
                                                    : 0.0;
                            const f64 minDistSq = minDist * minDist;
                            const u32 maxTrials = isPoisson ? std::min<u32>(maxClones * 12u, 200000u) : maxClones;
                            std::vector<Vec3d> acceptedPts;
                            if (isPoisson) acceptedPts.reserve(maxClones);
                            cloneLocals.reserve(maxClones);
                            for (u32 trial = 0; trial < maxTrials && cloneLocals.size() < maxClones; ++trial) {
                                const f64 r0 = (hashRand(cp->seed, trial, 10u) + 1.0) * 0.5 * totalArea;
                                auto it = std::lower_bound(tris.begin(), tris.end(), r0,
                                                           [](const TriSampleRec& rec, f64 v) { return rec.cdf < v; });
                                const size_t ti = (it == tris.end()) ? (tris.size() - 1u) : static_cast<size_t>(it - tris.begin());
                                const f64 u1 = std::sqrt(std::clamp((hashRand(cp->seed, trial, 11u) + 1.0) * 0.5, 0.0, 1.0));
                                const f64 u2 = std::clamp((hashRand(cp->seed, trial, 12u) + 1.0) * 0.5, 0.0, 1.0);
                                const f64 w0 = 1.0 - u1, w1 = u1 * (1.0 - u2), w2 = u1 * u2;
                                const Vec3d p = tris[ti].a * w0 + tris[ti].b * w1 + tris[ti].c * w2;
                                if (isPoisson) {
                                    bool tooClose = false;
                                    for (const Vec3d& ap : acceptedPts) {
                                        const Vec3d dd = p - ap;
                                        if (dot(dd, dd) < minDistSq) { tooClose = true; break; }
                                    }
                                    if (tooClose) continue;
                                    acceptedPts.push_back(p);
                                }
                                cloneLocals.push_back(frameFromPosNormal(p, tris[ti].up));
                            }
                        }
                    }
                }
                }
            }
        } else { // Radial
            cloneCount = std::clamp(cp->effectiveRadialOrObjectCount(), 1u, 4096u);
            radialStart = cp->startAngleDeg * (kPiD / 180.0);
            radialSpan = cp->endAngleDeg * (kPiD / 180.0) - radialStart;
            const bool fullCircle = std::abs(std::abs(radialSpan) - 2.0 * kPiD) < 1e-4;
            radialDenom = cloneCount > 1u ? static_cast<f64>(fullCircle ? cloneCount : cloneCount - 1u) : 1.0;
        }
        if (surfaceLocals) cloneCount = static_cast<u32>(cloneLocals.size());

        // Apply deterministic Random PSR about copy pivots & alternate across top-level child source families
        for (u32 i = 0; i < cloneCount; ++i) {
            Mat4d localM;
            if (cp->mode == ClonerMode::Grid) {
                const u32 x = i % gridX;
                const u32 z = (i / gridX) % gridZ;
                const u32 y = i / (gridX * gridZ);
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
                localM = Mat4d::translation({cp->radius * std::cos(ang), 0.0, cp->radius * std::sin(ang)});
                if (cp->alignToCircle) localM = Mat4d::mulAffine(localM, Mat4d::rotationY(-ang));
            }
            if (hasRandom) {
                const u32 idx = static_cast<u32>(i);
                const Vec3d dp{
                    hashRand(cp->seed, idx, 0u) * cp->randomPos.x,
                    hashRand(cp->seed, idx, 1u) * cp->randomPos.y,
                    hashRand(cp->seed, idx, 2u) * cp->randomPos.z
                };
                const Vec3d dr{
                    hashRand(cp->seed, idx, 3u) * cp->randomAngleDeg.x * (kPiD / 180.0),
                    hashRand(cp->seed, idx, 4u) * cp->randomAngleDeg.y * (kPiD / 180.0),
                    hashRand(cp->seed, idx, 5u) * cp->randomAngleDeg.z * (kPiD / 180.0)
                };
                const f64 rs0 = hashRand(cp->seed, idx, 6u);
                const Vec3d ds = cp->uniformScale
                                     ? Vec3d{std::max(0.05, 1.0 + rs0 * cp->randomScale.x * 0.01),
                                             std::max(0.05, 1.0 + rs0 * cp->randomScale.x * 0.01),
                                             std::max(0.05, 1.0 + rs0 * cp->randomScale.x * 0.01)}
                                     : Vec3d{std::max(0.05, 1.0 + rs0 * cp->randomScale.x * 0.01),
                                             std::max(0.05, 1.0 + hashRand(cp->seed, idx, 7u) * cp->randomScale.y * 0.01),
                                             std::max(0.05, 1.0 + hashRand(cp->seed, idx, 8u) * cp->randomScale.z * 0.01)};
                localM = Mat4d::mulAffine(localM, Mat4d::trs(dp, dr, ds));
            }
            const u32 sSlot = kids[i % kids.size()];
            const EntityId src = entityIds_[sSlot];
            const Mat4d srcPivotW = Mat4d::mulAffine(worldTransforms_[sSlot], localPivots_[sSlot]);
            const Mat4d cloneWorld = Mat4d::mulAffine(genWorld, localM);
            const Mat4d prefix = Mat4d::mulAffine(cloneWorld, Mat4d::inverseAffine(srcPivotW));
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

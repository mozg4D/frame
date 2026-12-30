#include "editor/morph_edit.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>

namespace frame::editor::morph_edit {

namespace {

inline constexpr f64 kMaxF32 = static_cast<f64>(std::numeric_limits<f32>::max());

inline bool finiteVec3(Vec3d v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

inline bool sameFrame(const morph_math::MorphFrame& a, const morph_math::MorphFrame& b) noexcept {
    if (a.axes != b.axes) return false;
    if (a.anchor.ids != b.anchor.ids || a.anchor.w != b.anchor.w ||
        a.anchor.hasOffset != b.anchor.hasOffset) return false;
    if (a.anchor.hasOffset &&
        (a.anchor.offset.x != b.anchor.offset.x ||
         a.anchor.offset.y != b.anchor.offset.y ||
         a.anchor.offset.z != b.anchor.offset.z)) return false;
    return true;
}

} // namespace

bool parseAction(std::string_view raw, Action& out) noexcept {
    if (raw == "create")  { out = Action::Create; return true; }
    if (raw == "add")     { out = Action::Add; return true; }
    if (raw == "capture") { out = Action::Capture; return true; }
    if (raw == "mode")    { out = Action::Mode; return true; }
    if (raw == "set")     { out = Action::Set; return true; }
    if (raw == "solve")   { out = Action::Solve; return true; }
    if (raw == "key")     { out = Action::Key; return true; }
    if (raw == "options") { out = Action::Options; return true; }
    if (raw == "inspect") { out = Action::Inspect; return true; }
    if (raw == "remove")  { out = Action::Remove; return true; }
    return false;
}

bool parseMode(std::string_view raw, u8& out) noexcept {
    if (raw == "Solve" || raw == "solve")         { out = 0u; return true; }
    if (raw == "Modelling" || raw == "modelling") { out = 1u; return true; }
    if (raw == "Edit" || raw == "edit")           { out = 2u; return true; }
    return false;
}

bool parseInterp(std::string_view raw, morph_math::InterpKind& out) noexcept {
    if (raw == "Linear" || raw == "linear") { out = morph_math::InterpKind::Linear; return true; }
    if (raw == "Arc" || raw == "arc")       { out = morph_math::InterpKind::Arc; return true; }
    if (raw == "Spline" || raw == "spline") { out = morph_math::InterpKind::Spline; return true; }
    return false;
}

Status validateMorphLimits(f64 minVal, f64 maxVal, std::string* outError) noexcept {
    if (!std::isfinite(minVal) || !std::isfinite(maxVal) || !(maxVal > minVal)) {
        if (outError) *outError = "Invalid Morph limits";
        return Status::InvalidArgument;
    }
    return Status::Ok;
}

Status validateMorphDeltas(const std::unordered_set<std::string_view>& validKeys,
                           std::span<const RawDelta> deltas,
                           std::string* outError) {
    std::unordered_set<std::string_view> used;
    used.reserve(deltas.size() * 2u + 1u);
    for (const auto& d : deltas) {
        if (d.key.empty() || !validKeys.contains(d.key) || !used.insert(d.key).second) {
            if (outError) *outError = "Invalid sparse delta";
            return Status::InvalidArgument;
        }
        if (!finiteVec3(d.deltaMm) ||
            std::abs(d.deltaMm.x) > kMaxF32 ||
            std::abs(d.deltaMm.y) > kMaxF32 ||
            std::abs(d.deltaMm.z) > kMaxF32) {
            if (outError) *outError = "Invalid sparse delta";
            return Status::InvalidArgument;
        }
    }
    return Status::Ok;
}

Status validateMorphRegions(const std::unordered_set<std::string_view>* validKeys,
                            std::span<const RawRegionInput> regions,
                            std::string* outError) {
    for (const auto& r : regions) {
        if (r.controls.empty() || !finiteVec3(r.centerMm) || !finiteVec3(r.axis) ||
            length(r.axis) < 1e-12 || !std::isfinite(r.angleDeg) || std::abs(r.angleDeg) > 180.0) {
            if (outError) *outError = "Invalid Morph region";
            return Status::InvalidArgument;
        }
        if (r.hasPosition && !finiteVec3(r.positionMm)) {
            if (outError) *outError = "Invalid Morph region";
            return Status::InvalidArgument;
        }
        if (r.hasScale && (!finiteVec3(r.scale) || r.scale.x <= 0.0 || r.scale.y <= 0.0 || r.scale.z <= 0.0 ||
                           r.scale.x > kMaxF32 || r.scale.y > kMaxF32 || r.scale.z > kMaxF32)) {
            if (outError) *outError = "Invalid Morph region";
            return Status::InvalidArgument;
        }
        std::unordered_set<std::string_view> seen;
        seen.reserve(r.controls.size() * 2u + 1u);
        for (const auto& c : r.controls) {
            if (c.empty() || !seen.insert(c).second) {
                if (outError) *outError = "Invalid Morph region";
                return Status::InvalidArgument;
            }
            if (validKeys && !validKeys->contains(c)) {
                if (outError) *outError = "Unknown Morph region control";
                return Status::InvalidArgument;
            }
        }
    }
    return Status::Ok;
}

Status validateMorphKeys(std::span<const morph_math::MorphKey> keys,
                         std::string* outError) {
    std::unordered_set<f64> seenQ;
    seenQ.reserve(keys.size() * 2u + 1u);
    for (const auto& k : keys) {
        if (!std::isfinite(k.q) || !seenQ.insert(k.q).second) {
            if (outError) *outError = "Invalid Morph key";
            return Status::InvalidArgument;
        }
        for (const auto& r : k.regions) {
            if (r.ids.empty() || r.frame.anchor.ids.size() != r.frame.anchor.w.size()) {
                if (outError) *outError = "Invalid Morph region key";
                return Status::InvalidArgument;
            }
            for (const auto& id : r.ids) if (id.empty()) { if (outError) *outError = "Invalid Morph region key"; return Status::InvalidArgument; }
            for (const auto& ax : r.frame.axes) if (ax.empty()) { if (outError) *outError = "Invalid Morph region key"; return Status::InvalidArgument; }
            for (f64 w : r.frame.anchor.w) if (!std::isfinite(w)) { if (outError) *outError = "Invalid Morph region key"; return Status::InvalidArgument; }
            if (r.frame.anchor.hasOffset && !finiteVec3(r.frame.anchor.offset)) {
                if (outError) *outError = "Invalid Morph region key";
                return Status::InvalidArgument;
            }
            const f64 qn = std::sqrt(r.r[0]*r.r[0] + r.r[1]*r.r[1] + r.r[2]*r.r[2] + r.r[3]*r.r[3]);
            if (!std::isfinite(qn) || std::abs(qn - 1.0) > 1e-5 ||
                !finiteVec3(r.t) || !finiteVec3(r.s) ||
                r.s.x <= 0.0 || r.s.y <= 0.0 || r.s.z <= 0.0) {
                if (outError) *outError = "Invalid Morph region key";
                return Status::InvalidArgument;
            }
        }
    }
    return Status::Ok;
}

Status validateMorphGroups(bool isSpline,
                           const morph_math::PointMap& ptsMm,
                           const std::unordered_set<std::string_view>& validKeys,
                           std::span<const RawGroupInput> groups,
                           std::string* outError) {
    for (const auto& g : groups) {
        if (g.controls.empty()) {
            if (outError) *outError = "Invalid Morph transform group";
            return Status::InvalidArgument;
        }
        for (const auto& c : g.controls) {
            if (!validKeys.contains(c)) {
                if (outError) *outError = "Invalid Morph transform group";
                return Status::InvalidArgument;
            }
        }
        if (g.hasCenter && !finiteVec3(g.centerMm)) {
            if (outError) *outError = "Invalid Morph transform group";
            return Status::InvalidArgument;
        }
        Vec3d axPts[3]{};
        for (int i = 0; i < 3; ++i) {
            const auto& k = g.axes[i];
            if (!validKeys.contains(k) || (isSpline && !k.starts_with("v:"))) {
                if (outError) *outError = "Invalid Morph transform group";
                return Status::InvalidArgument;
            }
            const std::string mk = morph_math::mathKeyFromRaw(k);
            const Vec3d* p = ptsMm.find(mk);
            if (!p) {
                if (outError) *outError = "Invalid Morph transform group";
                return Status::InvalidArgument;
            }
            axPts[i] = *p;
        }
        if (length(cross(axPts[1] - axPts[0], axPts[2] - axPts[0])) < 1e-8) {
            if (outError) *outError = "Morph transform axes must not be collinear";
            return Status::InvalidArgument;
        }
    }
    return Status::Ok;
}

Status planMorphEdit(const MorphTagSnapshot& current,
                     const MorphEditRequest& req,
                     const std::unordered_set<std::string_view>* validKeys,
                     const morph_math::PointMap* ptsMm,
                     MorphEditPlan& out,
                     std::string* outError) {
    out = {};
    if (!req.supportedOwner) {
        if (outError) *outError = "Convert to editable geometry before Morph";
        return Status::Unsupported;
    }

    const bool needsExisting = (req.action == Action::Inspect || req.action == Action::Set ||
                                req.action == Action::Key || req.action == Action::Options ||
                                req.action == Action::Capture || req.action == Action::Solve ||
                                req.action == Action::Remove);
    if (needsExisting && !current.exists) {
        if (outError) *outError = "A Morph tag is required";
        return Status::InvalidArgument;
    }
    if (req.action == Action::Mode && (!req.hasMode || req.reqMode > 2u)) {
        if (outError) *outError = "mode is required";
        return Status::InvalidArgument;
    }
    if (req.action == Action::Add) {
        const f64 mn = req.hasMin ? req.minVal : 0.0;
        const f64 mx = req.hasMax ? req.maxVal : 1.0;
        if (const Status ls = validateMorphLimits(mn, mx, outError); ls != Status::Ok) return ls;
        if (req.hasName && !req.name.empty() && current.exists) {
            for (const auto& p : current.poses) {
                if (p.name == req.name) {
                    if (outError) *outError = "Morph name already exists";
                    return Status::InvalidArgument;
                }
            }
        }
        out.resolvedMin = mn;
        out.resolvedMax = mx;
    }

    // Resolve target pose (explicit token > current active)
    u32 activeIdx = kInvalidU32;
    if (current.exists) {
        const std::string_view tok = req.hasPoseToken ? std::string_view(req.poseToken) : std::string_view(current.activeId);
        if (!tok.empty()) {
            for (u32 i = 0; i < static_cast<u32>(current.poses.size()); ++i) {
                if (current.poses[i].id == tok || (req.hasPoseToken && current.poses[i].name == tok)) {
                    activeIdx = i;
                    break;
                }
            }
        }
    }
    if (req.hasPoseToken && activeIdx == kInvalidU32) {
        if (outError) *outError = "Unknown Morph pose";
        return Status::InvalidArgument;
    }
    out.resolvedPoseIdx = activeIdx;

    if (req.action != Action::Add && (req.hasMin || req.hasMax)) {
        if (activeIdx == kInvalidU32) {
            if (outError) *outError = "Invalid Morph limits";
            return Status::InvalidArgument;
        }
        const f64 mn = req.hasMin ? req.minVal : current.poses[activeIdx].minVal;
        const f64 mx = req.hasMax ? req.maxVal : current.poses[activeIdx].maxVal;
        if (const Status ls = validateMorphLimits(mn, mx, outError); ls != Status::Ok) return ls;
        out.resolvedMin = mn;
        out.resolvedMax = mx;
    } else if (activeIdx != kInvalidU32) {
        out.resolvedMin = current.poses[activeIdx].minVal;
        out.resolvedMax = current.poses[activeIdx].maxVal;
    }

    if (!req.valueUpdates.empty()) {
        std::unordered_map<std::string_view, u32> byKey;
        if (current.exists) {
            byKey.reserve(current.poses.size() * 4u + 1u);
            for (u32 i = 0; i < static_cast<u32>(current.poses.size()); ++i) {
                byKey.try_emplace(current.poses[i].name, i);
                byKey.try_emplace(current.poses[i].id, i);
            }
        }
        out.resolvedWeights.reserve(req.valueUpdates.size());
        for (const auto& [k, v] : req.valueUpdates) {
            auto it = byKey.find(k);
            if (it == byKey.end() || !std::isfinite(v)) {
                if (outError) *outError = "Unknown Morph or invalid percentage";
                return Status::InvalidArgument;
            }
            out.resolvedWeights.emplace_back(it->second, v);
        }
    }

    const bool editsPose = req.hasRegions || req.hasDeltas || req.hasGroups ||
                           req.action == Action::Key || req.action == Action::Options;
    if (editsPose && activeIdx == kInvalidU32) {
        if (outError) *outError = "Add or select a Morph first";
        return Status::InvalidArgument;
    }
    if (req.hasRegions && req.hasDeltas) {
        if (outError) *outError = "Choose region keys or sparse deltas";
        return Status::InvalidArgument;
    }

    if (req.hasRegions) {
        if (const Status rs = validateMorphRegions(validKeys, req.regions, outError); rs != Status::Ok) return rs;
    }
    if (req.hasDeltas) {
        if (!validKeys) {
            if (outError) *outError = "Morph reference keys are required for sparse deltas";
            return Status::InvalidArgument;
        }
        if (const Status ds = validateMorphDeltas(*validKeys, req.deltas, outError); ds != Status::Ok) return ds;
    }
    if (req.hasGroups) {
        if (!validKeys || !ptsMm) {
            if (outError) *outError = "Morph reference geometry is required for transform groups";
            return Status::InvalidArgument;
        }
        if (const Status gs = validateMorphGroups(current.isSpline, *ptsMm, *validKeys, req.groups, outError); gs != Status::Ok) return gs;
    }

    // Mode session transitions
    if (req.action == Action::Mode) {
        if (req.reqMode == 2u) out.sessionOp = EditSessionOp::EnterEdit;
        else if (current.exists && current.mode == 2u) out.sessionOp = EditSessionOp::ExitEdit;
        if (current.exists && current.mode == req.reqMode) return Status::NoOp;
    } else if (req.action == Action::Remove || req.action == Action::Set ||
               req.action == Action::Key || req.action == Action::Options) {
        if (current.exists && current.mode == 2u) out.sessionOp = EditSessionOp::ExitEdit;
    }

    if (req.action == Action::Create && current.exists) {
        return Status::NoOp;
    }
    return Status::Ok;
}

bool syncMorphPoseTracks(const morph_math::ReferenceData& ref,
                         const morph_math::MorphModel& model,
                         u32 poseIdx,
                         std::span<const morph_math::PoseCurveTrack> editedTracks,
                         std::vector<morph_math::MorphKey>& outKeys,
                         std::vector<morph_math::MorphCurveMetaEntry>& outMeta,
                         std::string* outError) {
    outKeys.clear();
    outMeta.clear();
    if (poseIdx >= model.morphs.size()) {
        if (outError) *outError = "Morph pose index out of range";
        return false;
    }
    const auto& channel = model.morphs[poseIdx];

    // Copy & sort each edited track's keys ascending by frame (JS Map order is insertion order).
    std::vector<morph_math::PoseCurveTrack> sortedTracks(editedTracks.begin(), editedTracks.end());
    for (auto& tr : sortedTracks) {
        std::sort(tr.keys.begin(), tr.keys.end(),
                  [](const morph_math::PoseCurveKey& a, const morph_math::PoseCurveKey& b) {
                      return a.frame < b.frame;
                  });
    }

    // Collect sorted distinct frame numbers across all edited pose tracks.
    std::vector<f64> frames;
    for (const auto& tr : sortedTracks) {
        for (const auto& k : tr.keys) frames.push_back(static_cast<f64>(k.frame));
    }
    std::sort(frames.begin(), frames.end());
    frames.erase(std::unique(frames.begin(), frames.end()), frames.end());

    // Map fieldKey -> track index
    std::unordered_map<std::string_view, size_t> trackByField;
    trackByField.reserve(sortedTracks.size() * 2u + 1u);
    for (size_t i = 0; i < sortedTracks.size(); ++i) {
        trackByField.emplace(sortedTracks[i].path, i);
    }

    const morph_math::PointMap restPts = morph_math::extractPoints(ref);

    // Helper: evaluate isolated pose at q without stale nativeCurves curveMeta.
    morph_math::MorphModel isolatedModel{};
    isolatedModel.reference = ref;
    isolatedModel.morphs.push_back(channel);
    isolatedModel.morphs[0].nativeCurves = false;
    auto evalPoseAtQ = [&](f64 q) -> morph_math::PointMap {
        return morph_math::evaluateModel(isolatedModel, std::span<const f64>(&q, 1u));
    };

    // Helper: sample edited pose tracks over reference geometry (vertices + relative spline handles) at frame `f`.
    auto sampleEditedAtFrame = [&](f64 f) -> morph_math::PointMap {
        morph_math::ReferenceData sampled = ref;
        for (auto& [vid, p] : sampled.vertices) {
            if (auto it = trackByField.find("point:" + vid); it != trackByField.end()) {
                p = morph_math::samplePoseTrack(sortedTracks[it->second], f);
            }
        }
        for (auto& seg : sampled.segments) {
            if (auto it = trackByField.find("handle:" + seg.id + ":ha"); it != trackByField.end()) {
                seg.ha = morph_math::samplePoseTrack(sortedTracks[it->second], f);
            }
            if (auto it = trackByField.find("handle:" + seg.id + ":hb"); it != trackByField.end()) {
                seg.hb = morph_math::samplePoseTrack(sortedTracks[it->second], f);
            }
        }
        for (auto& fh : sampled.freeHandles) {
            if (fh.hasIn) {
                if (auto it = trackByField.find("handle:free:" + fh.vertexId + ":in"); it != trackByField.end()) {
                    fh.in = morph_math::samplePoseTrack(sortedTracks[it->second], f);
                }
            }
            if (fh.hasOut) {
                if (auto it = trackByField.find("handle:free:" + fh.vertexId + ":out"); it != trackByField.end()) {
                    fh.out = morph_math::samplePoseTrack(sortedTracks[it->second], f);
                }
            }
        }
        return morph_math::extractPoints(sampled);
    };

    const f64 span = channel.maxVal - channel.minVal;
    outKeys.reserve(frames.size());
    for (f64 f : frames) {
        const f64 q = channel.minVal + (f / 100.0) * span;
        const morph_math::PointMap target = sampleEditedAtFrame(f);
        const morph_math::MorphKey* old = nullptr;
        for (const auto& k : channel.keys) {
            if (std::abs(k.q - q) < 1e-8) { old = &k; break; }
        }
        if (old) {
            const morph_math::PointMap previous = evalPoseAtQ(q);
            bool same = true;
            for (size_t i = 0; i < target.size(); ++i) {
                const Vec3d* pv = previous.find(target.ids[i]);
                if (!pv || std::abs(target.pts[i].x - pv->x) >= 1e-6 ||
                    std::abs(target.pts[i].y - pv->y) >= 1e-6 ||
                    std::abs(target.pts[i].z - pv->z) >= 1e-6) {
                    same = false;
                    break;
                }
            }
            if (same) {
                outKeys.push_back(*old);
                continue;
            }
            morph_math::MorphKey nextKey = *old;
            nextKey.q = q;
            for (size_t i = 0; i < target.size(); ++i) {
                const std::string& id = target.ids[i];
                const Vec3d* pv = previous.find(id);
                const Vec3d* rv = restPts.find(id);
                if (!pv || !rv) continue;
                const Vec3d delta = target.pts[i] - *pv;
                if (length(delta) < 1e-7) continue;

                morph_math::RegionTransformInput rti{};
                rti.hasCenter = true;
                rti.center = *rv;
                rti.position = delta;
                rti.referenceFrame = true;
                morph_math::MorphRegion built{};
                std::string singleId[1] = {id};
                if (!morph_math::buildRegion(restPts, singleId, rti, {}, built, outError)) {
                    return false;
                }
                built.referenceFrame = true;

                auto itPrior = std::find_if(nextKey.regions.begin(), nextKey.regions.end(),
                    [&](const morph_math::MorphRegion& x) {
                        return x.referenceFrame && x.ids.size() == 1u && x.ids[0] == id &&
                               std::abs(x.r[0]) < 1e-10 && std::abs(x.r[1]) < 1e-10 &&
                               std::abs(x.r[2]) < 1e-10 && std::abs(x.r[3] - 1.0) < 1e-10 &&
                               x.s.x == 1.0 && x.s.y == 1.0 && x.s.z == 1.0 &&
                               sameFrame(x.frame, built.frame);
                    });
                if (itPrior != nextKey.regions.end()) {
                    itPrior->t = itPrior->t + built.t;
                    if (length(itPrior->t) < 1e-10) nextKey.regions.erase(itPrior);
                } else {
                    nextKey.regions.push_back(std::move(built));
                }
            }
            outKeys.push_back(std::move(nextKey));
        } else {
            morph_math::MorphKey captured{};
            if (!morph_math::capturePoseKey(ref, target, q, captured, outError)) return false;
            outKeys.push_back(std::move(captured));
        }
    }

    // Extract curveMeta from editedTracks
    outMeta.reserve(editedTracks.size());
    for (const auto& tr : editedTracks) {
        morph_math::MorphCurveMetaEntry entry{};
        entry.path = tr.path;
        entry.keys.reserve(tr.keys.size());
        for (const auto& k : tr.keys) {
            morph_math::MorphCurveKeyMeta km{};
            km.frame = k.frame;
            km.hasAxes = true;
            km.axes = k.axes;
            km.hasInterp = true;
            km.interpSoft = k.interpSoft;
            km.hasModes = true;
            km.modesSoft = k.modesSoft;
            km.hasAuto = true;
            km.autoFlags = k.autoFlags;
            km.hasTin = (k.tinMask != 0u);   km.tinMask = k.tinMask;   km.tin = k.tin;
            km.hasTout = (k.toutMask != 0u); km.toutMask = k.toutMask; km.tout = k.tout;
            km.hasHin = (k.hinMask != 0u);   km.hinMask = k.hinMask;   km.hin = k.hin;
            km.hasHout = (k.houtMask != 0u); km.houtMask = k.houtMask; km.hout = k.hout;
            entry.keys.push_back(std::move(km));
        }
        outMeta.push_back(std::move(entry));
    }
    return true;
}

Status planSkeletonImportTracks(u32 poseCount,
                                std::span<const f64> frames,
                                std::string_view clipPrefix,
                                std::span<const std::string_view> existingNames,
                                bool clearExisting,
                                bool keyframeMode,
                                f64 currentTimelineTotal,
                                SkeletonTrackPlan& out,
                                std::string* outError) {
    out = {};
    out.nextTimelineTotal = currentTimelineTotal;
    if (poseCount == 0u || (keyframeMode && frames.size() != poseCount) ||
        (!keyframeMode && !frames.empty() && frames.size() != poseCount)) {
        if (outError) *outError = "Skeleton bake produced mismatched pose/frame counts";
        return Status::InvalidArgument;
    }
    for (f64 f : frames) {
        if (!std::isfinite(f) || f < 0.0 || f > 9007199254740991.0) {
            if (outError) *outError = "Skeleton frame out of exact integer range";
            return Status::InvalidArgument;
        }
    }

    // Sanitize clip prefix (colon -> underscore)
    std::string prefix = clipPrefix.empty() ? std::string("Anim") : std::string(clipPrefix);
    for (char& c : prefix) if (c == ':') c = '_';

    std::unordered_set<std::string> usedNames;
    if (!clearExisting) {
        usedNames.reserve(existingNames.size() * 2u + poseCount * 2u + 1u);
        for (const auto& s : existingNames) usedNames.emplace(s);
    } else {
        usedNames.reserve(poseCount * 2u + 1u);
    }

    out.poseNames.reserve(poseCount);
    for (u32 i = 0; i < poseCount; ++i) {
        const std::string base = prefix + "_" + std::to_string(i);
        std::string cand = base;
        for (u32 suffix = 1u; usedNames.contains(cand); ++suffix) {
            cand = base + "_" + std::to_string(suffix);
        }
        usedNames.insert(cand);
        out.poseNames.push_back(std::move(cand));
    }

    if (keyframeMode) {
        morph_math::SkeletonBakeResult dummy{};
        dummy.frames.assign(frames.begin(), frames.end());
        out.tentKeys.reserve(static_cast<size_t>(poseCount) * 4u);
        for (u32 i = 0; i < poseCount; ++i) {
            dummy.poseKeys(i, [&](size_t j) {
                out.tentKeys.push_back({i, frames[j], (j == i) ? 100.0 : 0.0});
            });
        }
    }

    if (keyframeMode && !frames.empty()) {
        out.nextTimelineTotal = std::max(currentTimelineTotal, frames.back());
    }
    return Status::Ok;
}

} // namespace frame::editor::morph_edit

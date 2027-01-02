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

Status prepareKeyEdit(bool spline, const morph_math::PointMap& points, f64 unitsPerMm,
                      const MorphEditRequest& req, f64 min, f64 max, std::span<const f64> positions,
                      KeyEdit& out, std::string* error) {
    const auto invalid = [&](const char* message) {
        if (error) *error = message;
        return Status::InvalidArgument;
    };
    const auto valid = [&](const std::string& key, std::string& id) {
        if (key.empty()) return false;
        if (spline && !key.starts_with("v:") && !key.starts_with("ha:") && !key.starts_with("hb:") &&
            !key.starts_with("fi:") && !key.starts_with("fo:")) return false;
        id = morph_math::mathKeyFromRaw(key);
        return points.contains(id);
    };
    if (req.hasRegions) {
        const auto pos = morph_math::poseKeyAmount(min, max, req.frame);
        if (!pos) return invalid("Morph frame has no distinct position in the pose interval");
        const f64 q = *pos;
        out.key.q = q;
        out.key.regions.reserve(req.regions.size());
        for (const auto& r : req.regions) {
            if (r.controls.empty() || !finiteVec3(r.centerMm) || !finiteVec3(r.axis) ||
                length(r.axis) < 1e-12 || !std::isfinite(r.angleDeg) || std::abs(r.angleDeg) > 180. ||
                (r.hasPosition && !finiteVec3(r.positionMm)) ||
                (r.hasScale && (!finiteVec3(r.scale) || r.scale.x <= 0. || r.scale.y <= 0. || r.scale.z <= 0. ||
                                r.scale.x > kMaxF32 || r.scale.y > kMaxF32 || r.scale.z > kMaxF32)))
                return invalid("Invalid Morph region");
            std::vector<std::string> ids;
            std::unordered_set<std::string_view> seen;
            ids.reserve(r.controls.size());
            seen.reserve(r.controls.size());
            for (const auto& c : r.controls) {
                if (!valid(c, ids.emplace_back())) return invalid("Unknown Morph region control");
                if (!seen.insert(ids.back()).second) return invalid("Invalid Morph region");
            }
            morph_math::RegionTransformInput tr;
            tr.hasCenter = true;
            tr.center = r.centerMm * unitsPerMm;
            tr.axis = r.axis;
            tr.angleDeg = r.angleDeg;
            if (r.hasPosition) tr.position = r.positionMm * unitsPerMm;
            if (r.hasScale) tr.scale = r.scale;
            tr.referenceFrame = r.referenceFrame;
            if (!morph_math::buildRegion(points, ids, tr, {}, out.key.regions.emplace_back(), error))
                return Status::InvalidArgument;
        }
        if (positions.size() >= kInvalidU32) return invalid("Morph key index overflow");
        out.order.reserve(positions.size() + 1u);
        for (size_t i = 0; i < positions.size(); ++i) {
            if (!std::isfinite(positions[i])) return invalid("Invalid Morph key position");
            if (positions[i] != q) out.order.push_back(static_cast<u32>(i));
        }
        const auto earlier = [&](u32 a, u32 b) { return positions[a] < positions[b]; };
        if (!std::is_sorted(out.order.begin(), out.order.end(), earlier))
            std::stable_sort(out.order.begin(), out.order.end(), earlier);
        const auto here = std::lower_bound(out.order.begin(), out.order.end(), q,
            [&](u32 i, f64 value) { return positions[i] < value; });
        out.order.insert(here, kInvalidU32);
    }
    out.groups.reserve(req.groups.size());
    for (const auto& g : req.groups) {
        if (g.controls.empty() || (g.hasCenter && !finiteVec3(g.centerMm)))
            return invalid("Invalid Morph transform group");
        auto& group = out.groups.emplace_back();
        group.ids.reserve(g.controls.size());
        for (const auto& c : g.controls)
            if (!valid(c, group.ids.emplace_back())) return invalid("Invalid Morph transform group");
        Vec3d axis[3]{};
        for (size_t i = 0; i < 3u; ++i) {
            auto& id = group.frame.axes[i];
            if ((spline && !g.axes[i].starts_with("v:")) || !valid(g.axes[i], id))
                return invalid("Invalid Morph transform group");
            axis[i] = *points.find(id);
        }
        if (length(cross(axis[1] - axis[0], axis[2] - axis[0])) < 1e-8 * unitsPerMm * unitsPerMm)
            return invalid("Morph transform axes must not be collinear");
        const Vec3d center = g.hasCenter ? g.centerMm * unitsPerMm : axis[0];
        if (!morph_math::computeAnchor(points, center, {}, group.frame.anchor, error))
            return Status::InvalidArgument;
    }
    return Status::Ok;
}

// The caller owns the pending tracks. Their frame positions and horizontal
// tangents are percentages. MorphKey::q remains in the original pose units.
Status updatePoseTracks(f64 beforeMin, f64 beforeMax, f64 min, f64 max,
                        std::span<const f64> positions,
                        std::span<morph_math::MorphCurveMetaEntry> tracks,
                        const morph_math::MorphKey* inserted, std::string* error) {
    const bool changed = beforeMin != min || beforeMax != max;
    if ((!changed && !inserted) || tracks.empty()) return Status::Ok;
    const auto invalid = [&] {
        if (error) *error = "Distinct Morph keys require distinct finite frame positions";
        return Status::InvalidArgument;
    };
    // Preserve the authored q of each pose key, including keys outside the
    // interval. An explicit track can also have its own sparse sample times.
    std::unordered_map<f64, f64> newByOld;
    std::unordered_map<f64, f64> qByFrame;
    newByOld.reserve(positions.size());
    qByFrame.reserve(positions.size());
    const auto record = [&](f64 frame, f64 q) {
        if (!std::isfinite(frame) || !std::isfinite(q)) return false;
        const f64 next = changed ? morph_math::poseTrackFrame(min, max, q) : frame;
        if (!std::isfinite(next) || !qByFrame.emplace(next, q).second) return false;
        return newByOld.emplace(frame, next).second;
    };
    for (const f64 q : positions)
        if (!record(morph_math::poseTrackFrame(beforeMin, beforeMax, q), q)) return invalid();

    // Scale time offsets by the interval ratio, avoiding overflowing
    // either difference or the intermediate quotient for distant endpoints.
    const auto span = [](f64 a, f64 b, int& e) {
        const bool wide = !std::isfinite(b - a);
        const f64 frac = std::frexp(wide ? b * .5 - a * .5 : b - a, &e);
        if (wide) ++e;
        return frac;
    };
    int a, b;
    const f64 scale = span(beforeMin, beforeMax, a) / span(min, max, b);
    const auto rescale = [&](u8 mask, std::array<f64, 3>& values) {
        for (size_t i = 0; i < 3; ++i) {
            if (!(mask & (1u << i)) || values[i] == 0.) continue;
            int e;
            const f64 m = std::frexp(values[i], &e);
            values[i] = std::ldexp(m * scale, e + a - b);
            if (!std::isfinite(values[i]) || values[i] == 0.) return false;
        }
        return true;
    };

    const f64 frame = inserted ? morph_math::poseTrackFrame(min, max, inserted->q) : 0.;
    std::unordered_set<std::string> touched;
    if (inserted) {
        for (const auto& region : inserted->regions) {
            for (const auto& id : region.ids) {
                if (id.starts_with("h:")) touched.insert("handle:" + id.substr(2));
                else if (id.starts_with("f:")) touched.insert("handle:free:" + id.substr(2));
                else touched.insert("point:" + id);
            }
        }
    }
    for (auto& tr : tracks) {
        if (changed) {
            for (auto& key : tr.keys) {
                if (!newByOld.contains(key.frame) &&
                    !record(key.frame, morph_math::poseAmount(beforeMin, beforeMax, key.frame / 100.)))
                    return invalid();
                key.frame = newByOld.at(key.frame);
                if ((key.hasTin && !rescale(key.tinMask, key.tin)) ||
                    (key.hasTout && !rescale(key.toutMask, key.tout))) return invalid();
            }
        }
        // An explicit region inserts only its own controls. An empty region
        // list requests a rest key on the already animated tracks.
        if (!inserted || !(touched.contains(tr.path) || (touched.empty() && !tr.keys.empty()))) continue;
        if (std::any_of(tr.keys.begin(), tr.keys.end(),
                        [&](const auto& k) { return k.frame == frame; })) continue;
        const auto next = std::find_if(tr.keys.begin(), tr.keys.end(),
                                      [&](const auto& k) { return k.frame > frame; });
        tr.keys.emplace(next)->frame = frame;
    }
    if (inserted) {
        const auto it = qByFrame.find(frame);
        if (it != qByFrame.end() && it->second != inserted->q) return invalid();
    }
    return Status::Ok;
}

Status planMorphEdit(const MorphTagSnapshot& current,
                     const MorphEditRequest& req,
                     const std::unordered_set<std::string_view>* validKeys,
                     const morph_math::PointMap* points,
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

    if (req.hasDeltas) {
        if (!validKeys) {
            if (outError) *outError = "Morph reference keys are required for sparse deltas";
            return Status::InvalidArgument;
        }
        if (const Status ds = validateMorphDeltas(*validKeys, req.deltas, outError); ds != Status::Ok) return ds;
    }
    if (req.hasRegions || req.hasGroups) {
        if (!points) {
            if (outError) *outError = "Morph reference geometry is required";
            return Status::InvalidArgument;
        }
        const auto status = prepareKeyEdit(current.isSpline, *points, 1., req,
            out.resolvedMin, out.resolvedMax, current.poses[activeIdx].keyPositions, out.authored, outError);
        if (status != Status::Ok) return status;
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
    const auto invalidTime = [&]() {
        if (outError) *outError = "Distinct Morph keys require distinct finite frame positions";
        return false;
    };
    std::unordered_map<f64, const morph_math::MorphKey*> byFrame;
    byFrame.reserve(channel.keys.size());
    for (const auto& k : channel.keys) {
        const f64 frame = morph_math::poseTrackFrame(channel.minVal, channel.maxVal, k.q);
        if (!std::isfinite(frame) || !byFrame.emplace(frame, &k).second) return invalidTime();
    }

    // Copy & sort each edited track's keys ascending by frame (JS Map order is insertion order).
    std::vector<morph_math::PoseCurveTrack> sortedTracks(editedTracks.begin(), editedTracks.end());
    for (auto& tr : sortedTracks) {
        for (const auto& k : tr.keys) if (!std::isfinite(k.frame)) return invalidTime();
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

    outKeys.reserve(frames.size());
    for (f64 f : frames) {
        // Reuse the source coordinate instead of inverting its display percentage.
        // A newly inserted key must fit between the surrounding Float64 values.
        const auto found = byFrame.find(f);
        const auto* old = found == byFrame.end() ? nullptr : found->second;
        const auto pos = old ? std::optional<f64>{old->q}
                             : morph_math::poseKeyAmount(channel.minVal, channel.maxVal, f);
        if (!pos || (!outKeys.empty() && *pos <= outKeys.back().q)) return invalidTime();
        const f64 q = *pos;
        const morph_math::PointMap target = sampleEditedAtFrame(f);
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

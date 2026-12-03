#include "scene/animation.hpp"

#include "scene/scene_store.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace frame {

namespace {

// Evaluates 1D value of 2D cubic Bezier (t(u), v(u)) at given target time `targetT` in [t0, t1]
f64 evalCubicBezierSegment(const Keyframe& k0, const Keyframe& k1, f64 targetT) {
    const f64 t0 = k0.frame;
    const f64 t3 = k1.frame;
    const f64 dt = t3 - t0;
    if (dt <= 1e-9) return k0.value;

    // Clamp time handles inside [t0, t3] so t(u) is strictly monotonic!
    const f64 h0t = std::clamp(k0.outTangent.x, 0.0, dt * 0.999);
    const f64 h1t = std::clamp(k1.inTangent.x, -dt * 0.999, 0.0);

    const f64 x0 = t0;
    const f64 x1 = t0 + h0t;
    const f64 x2 = t3 + h1t;
    const f64 x3 = t3;

    const f64 y0 = k0.value;
    const f64 y1 = k0.value + k0.outTangent.y;
    const f64 y2 = k1.value + k1.inTangent.y;
    const f64 y3 = k1.value;

    auto evalX = [&](f64 u) -> f64 {
        const f64 m = 1.0 - u;
        return m*m*m*x0 + 3.0*m*m*u*x1 + 3.0*m*u*u*x2 + u*u*u*x3;
    };
    auto evalDX = [&](f64 u) -> f64 {
        const f64 m = 1.0 - u;
        return 3.0*m*m*(x1 - x0) + 6.0*m*u*(x2 - x1) + 3.0*u*u*(x3 - x2);
    };

    f64 lo = 0.0, hi = 1.0;
    f64 u  = std::clamp((targetT - t0) / dt, 0.0, 1.0);
    for (int iter = 0; iter < 8; ++iter) {
        const f64 err = evalX(u) - targetT;
        if (std::abs(err) < 1e-9) break;
        if (err < 0.0) lo = u;
        else           hi = u;
        const f64 dx = evalDX(u);
        if (dx > 1e-9) {
            const f64 next = u - err / dx;
            u = (next > lo && next < hi) ? next : (0.5 * (lo + hi));
        } else {
            u = 0.5 * (lo + hi);
        }
    }

    const f64 m = 1.0 - u;
    return m*m*m*y0 + 3.0*m*m*u*y1 + 3.0*m*u*u*y2 + u*u*u*y3;
}

} // namespace

void AnimationTrack::recomputeAutoTangents() {
    const size_t n = keys.size();
    if (n == 0) return;

    std::sort(keys.begin(), keys.end(), [](const Keyframe& a, const Keyframe& b) {
        return a.frame < b.frame;
    });

    for (size_t i = 0; i < n; ++i) {
        if (!keys[i].autoTangent) continue;
        const f64 dtPrev = (i > 0) ? (keys[i].frame - keys[i - 1].frame) : 0.0;
        const f64 dtNext = (i + 1 < n) ? (keys[i + 1].frame - keys[i].frame) : 0.0;

        f64 slope = 0.0;
        if (i > 0 && i + 1 < n && dtPrev > 1e-6 && dtNext > 1e-6) {
            const f64 s0 = (keys[i].value - keys[i - 1].value) / dtPrev;
            const f64 s1 = (keys[i + 1].value - keys[i].value) / dtNext;
            // Monotone Fritsch-Carlson harmonic slope prevents overshoot on CAD plateaus!
            if (s0 * s1 > 0.0) {
                slope = (2.0 * s0 * s1) / (s0 + s1);
            } else {
                slope = 0.0;
            }
        }
        keys[i].inTangent  = {-dtPrev / 3.0, -slope * (dtPrev / 3.0)};
        keys[i].outTangent = { dtNext / 3.0,  slope * (dtNext / 3.0)};
    }
}

f64 AnimationTrack::evaluate(f64 frame) const {
    if (keys.empty()) return 0.0;
    if (keys.size() == 1 || frame <= keys.front().frame) return keys.front().value;
    if (frame >= keys.back().frame) return keys.back().value;

    auto it = std::upper_bound(keys.begin(), keys.end(), frame,
                               [](f64 f, const Keyframe& k) { return f < k.frame; });
    if (it == keys.begin()) return keys.front().value;
    const Keyframe& k1 = *it;
    const Keyframe& k0 = *(it - 1);

    if (k0.interp == InterpMode::Step) {
        return k0.value;
    }
    if (k0.interp == InterpMode::Linear) {
        const f64 dt = std::max(k1.frame - k0.frame, 1e-9);
        const f64 t  = std::clamp((frame - k0.frame) / dt, 0.0, 1.0);
        return k0.value + (k1.value - k0.value) * t;
    }
    return evalCubicBezierSegment(k0, k1, frame);
}

bool AnimationTrack::hasKeyNear(f64 frame, f64 tol) const {
    for (const auto& k : keys) {
        if (std::abs(k.frame - frame) <= tol) return true;
    }
    return false;
}

// =============================================================================
// AnimationSystem
// =============================================================================

void AnimationSystem::clear() {
    tracks_.clear();
    timeline_ = TimelineState{};
    ++revision_;
}

AnimationTrack* AnimationSystem::findTrack(Guid128 target, AnimChannelKind ch) {
    for (auto& tr : tracks_) {
        if (tr.targetGuid == target && tr.channel == ch) return &tr;
    }
    return nullptr;
}

const AnimationTrack* AnimationSystem::findTrack(Guid128 target, AnimChannelKind ch) const {
    for (const auto& tr : tracks_) {
        if (tr.targetGuid == target && tr.channel == ch) return &tr;
    }
    return nullptr;
}

void AnimationSystem::setKey(Guid128 target, AnimChannelKind ch, f64 frame, f64 value, InterpMode interp) {
    if (!target.isValid() || !std::isfinite(frame) || !std::isfinite(value)) return;
    AnimationTrack* tr = findTrack(target, ch);
    if (!tr) {
        tracks_.push_back(AnimationTrack{target, ch, {}});
        tr = &tracks_.back();
    }
    for (auto& k : tr->keys) {
        if (std::abs(k.frame - frame) < 0.25) {
            k.frame  = frame;
            k.value  = value;
            k.interp = interp;
            tr->recomputeAutoTangents();
            ++revision_;
            return;
        }
    }
    Keyframe nk{};
    nk.frame       = frame;
    nk.value       = value;
    nk.interp      = interp;
    nk.autoTangent = true;
    tr->keys.push_back(nk);
    tr->recomputeAutoTangents();
    ++revision_;
}

bool AnimationSystem::removeKey(Guid128 target, AnimChannelKind ch, f64 frame, f64 tol) {
    for (size_t ti = 0; ti < tracks_.size(); ++ti) {
        if (tracks_[ti].targetGuid == target && tracks_[ti].channel == ch) {
            auto& ks = tracks_[ti].keys;
            auto it = std::find_if(ks.begin(), ks.end(), [&](const Keyframe& k) {
                return std::abs(k.frame - frame) <= tol;
            });
            if (it == ks.end()) return false;
            ks.erase(it);
            if (ks.empty()) tracks_.erase(tracks_.begin() + static_cast<ptrdiff_t>(ti));
            else            tracks_[ti].recomputeAutoTangents();
            ++revision_;
            return true;
        }
    }
    return false;
}

bool AnimationSystem::setKeyInterpolation(Guid128 target, AnimChannelKind ch, f64 frame, InterpMode interp, f64 tol) {
    AnimationTrack* tr = findTrack(target, ch);
    if (!tr) return false;
    for (auto& k : tr->keys) {
        if (std::abs(k.frame - frame) <= tol) {
            k.interp = interp;
            tr->recomputeAutoTangents();
            ++revision_;
            return true;
        }
    }
    return false;
}

void AnimationSystem::removeAllTracksFor(Guid128 target) {
    auto it = std::remove_if(tracks_.begin(), tracks_.end(), [&](const AnimationTrack& tr) {
        return tr.targetGuid == target;
    });
    if (it != tracks_.end()) {
        tracks_.erase(it, tracks_.end());
        ++revision_;
    }
}

bool AnimationSystem::setEntityPsrKeysWithUndo(SceneStore& scene, EntityId id, f64 frame, InterpMode interp) {
    if (!id.isValid() || !scene.isAlive(id)) return false;
    const u32 slot = scene.toDense(id);
    const Guid128 guid = scene.guids()[slot];
    const Mat4d& loc = scene.localTransforms()[slot];
    const Vec3d pos = loc.translationVec();
    const Vec3d rotDeg = Mat4d::extractEulerXYZ(loc) * (180.0 / kPiD);
    const Vec3d scl = loc.columnLengths();

    std::vector<AnimationTrack> beforeTracks = tracks_;

    setKey(guid, AnimChannelKind::PosX, frame, pos.x, interp);
    setKey(guid, AnimChannelKind::PosY, frame, pos.y, interp);
    setKey(guid, AnimChannelKind::PosZ, frame, pos.z, interp);
    setKey(guid, AnimChannelKind::RotX, frame, rotDeg.x, interp);
    setKey(guid, AnimChannelKind::RotY, frame, rotDeg.y, interp);
    setKey(guid, AnimChannelKind::RotZ, frame, rotDeg.z, interp);
    setKey(guid, AnimChannelKind::SclX, frame, scl.x, interp);
    setKey(guid, AnimChannelKind::SclY, frame, scl.y, interp);
    setKey(guid, AnimChannelKind::SclZ, frame, scl.z, interp);

    if (const LightParams* lp = scene.lightParams(id)) {
        setKey(guid, AnimChannelKind::LightIntensity, frame, lp->intensity, interp);
    }
    if (const cad::ExtrudeParams* ep = scene.extrudeParams(id)) {
        setKey(guid, AnimChannelKind::ExtrudeDepth, frame, ep->depth, interp);
    }

    std::vector<AnimationTrack> afterTracks = tracks_;

    HistoryEntry he{};
    he.label = "Set Keyframe";
    HistoryCustomOp op{};
    op.approxBytes = (beforeTracks.size() + afterTracks.size()) * 256u + 512u;
    op.undoFn = [&scene, b = std::move(beforeTracks)]() {
        scene.animation().tracksMut() = b;
        // Frame contract: preserve current playhead & evaluate tracks at current playhead!
        scene.animation().evaluateIntoScene(scene, scene.animation().timeline().currentFrame);
    };
    op.redoFn = [&scene, a = std::move(afterTracks)]() {
        scene.animation().tracksMut() = a;
        scene.animation().evaluateIntoScene(scene, scene.animation().timeline().currentFrame);
    };
    he.ops.push_back(std::move(op));
    scene.commitHistory(std::move(he));
    return true;
}

bool AnimationSystem::deleteEntityKeysAtFrameWithUndo(SceneStore& scene, EntityId id, f64 frame) {
    if (!id.isValid() || !scene.isAlive(id)) return false;
    const Guid128 guid = scene.guids()[scene.toDense(id)];
    std::vector<AnimationTrack> beforeTracks = tracks_;

    bool anyRemoved = false;
    for (u8 c = 0; c <= static_cast<u8>(AnimChannelKind::ExtrudeDepth); ++c) {
        if (removeKey(guid, static_cast<AnimChannelKind>(c), frame)) anyRemoved = true;
    }
    if (!anyRemoved) return false;

    std::vector<AnimationTrack> afterTracks = tracks_;
    HistoryEntry he{};
    he.label = "Delete Keyframe";
    HistoryCustomOp op{};
    op.approxBytes = (beforeTracks.size() + afterTracks.size()) * 256u + 512u;
    op.undoFn = [&scene, b = std::move(beforeTracks)]() {
        scene.animation().tracksMut() = b;
        scene.animation().evaluateIntoScene(scene, scene.animation().timeline().currentFrame);
    };
    op.redoFn = [&scene, a = std::move(afterTracks)]() {
        scene.animation().tracksMut() = a;
        scene.animation().evaluateIntoScene(scene, scene.animation().timeline().currentFrame);
    };
    he.ops.push_back(std::move(op));
    scene.commitHistory(std::move(he));
    return true;
}

bool AnimationSystem::evaluateIntoScene(SceneStore& scene, f64 frame) {
    if (tracks_.empty()) return false;

    struct PsrEval {
        bool  touched = false;
        Vec3d pos{};
        Vec3d rotDeg{};
        Vec3d scl{1.0, 1.0, 1.0};
        u16   mask = 0; // bits 0..8 for PosX..SclZ
    };
    std::unordered_map<u32, PsrEval> psrByEntityRaw;
    bool anyMutated = false;

    for (const auto& tr : tracks_) {
        if (tr.keys.empty()) continue;
        const f64 val = tr.evaluate(frame);

        if (tr.channel >= AnimChannelKind::MatHue && tr.channel <= AnimChannelKind::MatOpac) {
            const u32 mid = scene.findMaterialByGuid(tr.targetGuid);
            if (mid < scene.materials().size()) {
                MaterialRecord m = scene.materials()[mid];
                if (tr.channel == AnimChannelKind::MatHue)   m.h     = std::fmod(std::fmod(val, 360.0) + 360.0, 360.0);
                if (tr.channel == AnimChannelKind::MatRough) m.rough = std::clamp(val, 0.0, 100.0);
                if (tr.channel == AnimChannelKind::MatMetal) m.metal = std::clamp(val, 0.0, 100.0);
                if (tr.channel == AnimChannelKind::MatOpac)  m.opac  = std::clamp(val, 0.0, 100.0);
                scene.updateMaterial(mid, m);
                anyMutated = true;
            }
            continue;
        }

        const EntityId eid = scene.findByGuid(tr.targetGuid);
        if (!eid.isValid() || !scene.isAlive(eid)) continue;

        if (tr.channel == AnimChannelKind::LightIntensity) {
            if (const LightParams* lp = scene.lightParams(eid)) {
                LightParams next = *lp;
                next.intensity = static_cast<f32>(std::max(val, 0.0));
                scene.setLightParams(eid, next, false);
                anyMutated = true;
            }
            continue;
        }
        if (tr.channel == AnimChannelKind::ExtrudeDepth) {
            if (const cad::ExtrudeParams* ep = scene.extrudeParams(eid)) {
                cad::ExtrudeParams next = *ep;
                next.depth = val;
                scene.setExtrudeParams(eid, next, false);
                anyMutated = true;
            }
            continue;
        }

        const u8 bit = static_cast<u8>(tr.channel);
        if (bit <= 8u) {
            auto& pe = psrByEntityRaw[eid.raw];
            if (!pe.touched) {
                const Mat4d& loc = scene.localTransforms()[scene.toDense(eid)];
                pe.pos    = loc.translationVec();
                pe.rotDeg = Mat4d::extractEulerXYZ(loc) * (180.0 / kPiD);
                pe.scl    = loc.columnLengths();
                pe.touched = true;
            }
            pe.mask |= static_cast<u16>(1u << bit);
            switch (tr.channel) {
            case AnimChannelKind::PosX: pe.pos.x    = val; break;
            case AnimChannelKind::PosY: pe.pos.y    = val; break;
            case AnimChannelKind::PosZ: pe.pos.z    = val; break;
            case AnimChannelKind::RotX: pe.rotDeg.x = val; break;
            case AnimChannelKind::RotY: pe.rotDeg.y = val; break;
            case AnimChannelKind::RotZ: pe.rotDeg.z = val; break;
            case AnimChannelKind::SclX: pe.scl.x    = std::max(val, 1e-4); break;
            case AnimChannelKind::SclY: pe.scl.y    = std::max(val, 1e-4); break;
            case AnimChannelKind::SclZ: pe.scl.z    = std::max(val, 1e-4); break;
            default: break;
            }
        }
    }

    for (const auto& [raw, pe] : psrByEntityRaw) {
        const EntityId eid{raw};
        if (!scene.isAlive(eid)) continue;
        const Mat4d nextLocal = Mat4d::trs(pe.pos, pe.rotDeg * (kPiD / 180.0), pe.scl);
        scene.setLocalTransform(eid, nextLocal);
        anyMutated = true;
    }

    return anyMutated;
}

bool AnimationSystem::advancePlayback(SceneStore& scene, f64 dtSec) {
    if (!timeline_.playing) return false;
    const f64 span = std::max(timeline_.endFrame - timeline_.startFrame, 1.0);
    f64 next = timeline_.currentFrame + dtSec * timeline_.fps;
    if (next > timeline_.endFrame) {
        if (timeline_.loop) {
            next = timeline_.startFrame + std::fmod(next - timeline_.startFrame, span);
        } else {
            next = timeline_.endFrame;
            timeline_.playing = false;
        }
    }
    timeline_.currentFrame = next;
    return evaluateIntoScene(scene, timeline_.currentFrame);
}

bool AnimationSystem::sampleEntityMotionPath(const SceneStore& scene,
                                             EntityId id,
                                             u32 samples,
                                             std::vector<Vec3d>& outWorldPts,
                                             std::vector<Vec3d>& outKeyWorldPts) const {
    outWorldPts.clear();
    outKeyWorldPts.clear();
    if (!id.isValid() || !scene.isAlive(id) || tracks_.empty()) return false;

    const u32 slot = scene.toDense(id);
    const Guid128 guid = scene.guids()[slot];

    // Check if entity or any ancestor has position/rotation tracks
    std::vector<EntityId> chain;
    for (EntityId cur = id; cur.isValid() && scene.isAlive(cur); cur = scene.parentOf(cur)) {
        chain.push_back(cur);
        if (chain.size() > 64) break;
    }
    std::reverse(chain.begin(), chain.end());

    bool hasAnyTrack = false;
    for (EntityId anc : chain) {
        const Guid128 ag = scene.guids()[scene.toDense(anc)];
        for (const auto& tr : tracks_) {
            if (tr.targetGuid == ag && static_cast<u8>(tr.channel) <= 8u && tr.keys.size() >= 2) {
                hasAnyTrack = true;
                break;
            }
        }
        if (hasAnyTrack) break;
    }
    if (!hasAnyTrack) return false;

    auto evalWorldAt = [&](f64 f) -> Vec3d {
        Mat4d acc = Mat4d::identity();
        for (EntityId node : chain) {
            const u32 ns = scene.toDense(node);
            const Guid128 ng = scene.guids()[ns];
            const Mat4d& loc = scene.localTransforms()[ns];
            Vec3d p = loc.translationVec();
            Vec3d r = Mat4d::extractEulerXYZ(loc) * (180.0 / kPiD);
            Vec3d s = loc.columnLengths();
            bool anim = false;
            for (const auto& tr : tracks_) {
                if (tr.targetGuid != ng || tr.keys.empty()) continue;
                const f64 v = tr.evaluate(f);
                switch (tr.channel) {
                case AnimChannelKind::PosX: p.x = v; anim = true; break;
                case AnimChannelKind::PosY: p.y = v; anim = true; break;
                case AnimChannelKind::PosZ: p.z = v; anim = true; break;
                case AnimChannelKind::RotX: r.x = v; anim = true; break;
                case AnimChannelKind::RotY: r.y = v; anim = true; break;
                case AnimChannelKind::RotZ: r.z = v; anim = true; break;
                case AnimChannelKind::SclX: s.x = std::max(v, 1e-4); anim = true; break;
                case AnimChannelKind::SclY: s.y = std::max(v, 1e-4); anim = true; break;
                case AnimChannelKind::SclZ: s.z = std::max(v, 1e-4); anim = true; break;
                default: break;
                }
            }
            acc = Mat4d::mulAffine(acc, anim ? Mat4d::trs(p, r * (kPiD / 180.0), s) : loc);
        }
        return acc.translationVec();
    };

    const u32 n = std::clamp(samples, 8u, 256u);
    outWorldPts.reserve(n + 1);
    const f64 f0 = timeline_.startFrame;
    const f64 f1 = std::max(timeline_.endFrame, f0 + 1.0);
    for (u32 i = 0; i <= n; ++i) {
        const f64 f = f0 + (f1 - f0) * (static_cast<f64>(i) / static_cast<f64>(n));
        outWorldPts.push_back(evalWorldAt(f));
    }

    const auto kfList = collectKeyFrames(guid);
    outKeyWorldPts.reserve(kfList.size());
    for (f64 kf : kfList) outKeyWorldPts.push_back(evalWorldAt(kf));
    return !outWorldPts.empty();
}

std::vector<f64> AnimationSystem::collectKeyFrames(Guid128 filterTarget) const {
    std::vector<f64> frames;
    for (const auto& tr : tracks_) {
        if (filterTarget.isValid() && tr.targetGuid != filterTarget) continue;
        for (const auto& k : tr.keys) frames.push_back(k.frame);
    }
    std::sort(frames.begin(), frames.end());
    std::vector<f64> unique;
    for (f64 f : frames) {
        if (unique.empty() || std::abs(f - unique.back()) > 0.25) unique.push_back(f);
    }
    return unique;
}

f64 AnimationSystem::findNextKeyFrame(f64 fromFrame, Guid128 filterTarget) const {
    const auto kfs = collectKeyFrames(filterTarget);
    for (f64 f : kfs) {
        if (f > fromFrame + 0.25) return f;
    }
    return kfs.empty() ? timeline_.endFrame : kfs.front();
}

f64 AnimationSystem::findPrevKeyFrame(f64 fromFrame, Guid128 filterTarget) const {
    const auto kfs = collectKeyFrames(filterTarget);
    for (auto it = kfs.rbegin(); it != kfs.rend(); ++it) {
        if (*it < fromFrame - 0.25) return *it;
    }
    return kfs.empty() ? timeline_.startFrame : kfs.back();
}

} // namespace frame

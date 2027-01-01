#include "editor/animation_edit.hpp"

#include "core/pure_math.hpp"
#include "core/expansion_budget.hpp"
#include "scene/animation.hpp"
#include "editor/view_state.hpp"
#include "scene/curves_dependency.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <numeric>
#include <set>
#include <unordered_set>

namespace frame::editor::anim_edit {

namespace {

inline bool axisKeyEqual(const anim::AxisKey& a, const anim::AxisKey& b) noexcept {
    return a.frame == b.frame && a.value == b.value &&
           a.mode == b.mode && a.autoTangent == b.autoTangent &&
           a.hasTout == b.hasTout && a.hasHout == b.hasHout &&
           a.hasTin == b.hasTin && a.hasHin == b.hasHin &&
           (!a.hasTout || a.tout == b.tout) &&
           (!a.hasHout || a.hout == b.hout) &&
           (!a.hasTin || a.tin == b.tin) &&
           (!a.hasHin || a.hin == b.hin);
}

inline anim::AxisKey makeAxisKey(f64 frame, f64 value, anim::KeyMode mode, bool autoTan) noexcept {
    anim::AxisKey k{};
    k.frame = frame;
    k.value = value;
    k.mode = static_cast<u8>(mode);
    k.autoTangent = (autoTan && (mode == anim::KeyMode::Soft || mode == anim::KeyMode::Step)) ? 1u : 0u;
    return k;
}

inline void writeHandle(anim::AxisKey& k, bool isOut, f64 dt, f64 dv) noexcept {
    k.autoTangent = 0u;
    if (isOut) {
        k.tout = std::abs(dt);
        k.hout = dv;
        k.hasTout = 1u;
        k.hasHout = 1u;
    } else {
        k.tin = std::abs(dt);
        k.hin = dv;
        k.hasTin = 1u;
        k.hasHin = 1u;
    }
}

inline f64 handleDtSigned(const anim::AxisKey& k, bool isOut) noexcept {
    if (isOut) return k.hasTout ? k.tout : 0.0;
    return k.hasTin ? -k.tin : 0.0;
}

inline f64 handleDv(const anim::AxisKey& k, bool isOut) noexcept {
    if (isOut) return k.hasHout ? k.hout : 0.0;
    return k.hasHin ? k.hin : 0.0;
}

} // namespace

bool isExactFrame(f64 frame) noexcept {
    return std::isfinite(frame) && frame >= 0.0 && frame <= kMaxExactTimelineFrame && std::floor(frame) == frame;
}

Status applyPsrToLocalMm(const Mat4d& localMm,
                         u16 psrMask,
                         Vec3d posMm,
                         Vec3d rotDeg,
                         Vec3d scl,
                         Mat4d& outMm,
                         std::string* outError) noexcept {
    if (!localMm.finite()) {
        if (outError) *outError = "Non-finite local transform";
        return Status::InvalidArgument;
    }
    const bool anyPos = (psrMask & 0x0007u) != 0u;
    const bool anyRot = (psrMask & 0x0038u) != 0u;
    const bool anyScl = (psrMask & 0x01C0u) != 0u;

    if (anyPos) {
        if (((psrMask & 1u) && !std::isfinite(posMm.x)) ||
            ((psrMask & 2u) && !std::isfinite(posMm.y)) ||
            ((psrMask & 4u) && !std::isfinite(posMm.z))) {
            if (outError) *outError = "Animated position must be finite";
            return Status::InvalidArgument;
        }
    }
    if (anyRot) {
        if (((psrMask & 8u) && !std::isfinite(rotDeg.x)) ||
            ((psrMask & 16u) && !std::isfinite(rotDeg.y)) ||
            ((psrMask & 32u) && !std::isfinite(rotDeg.z))) {
            if (outError) *outError = "Animated rotation must be finite";
            return Status::InvalidArgument;
        }
    }
    if (anyScl) {
        for (int axis = 0; axis < 3; ++axis) {
            if (!(psrMask & (1u << (6 + axis)))) continue;
            const f64 v = (axis == 0) ? scl.x : (axis == 1 ? scl.y : scl.z);
            if (!std::isfinite(v) || v < 1e-9) {
                if (outError) *outError = "Animated scale must be at least 1e-9";
                return Status::InvalidArgument;
            }
        }
    }

    Mat4d result = localMm;
    if (anyRot || anyScl) {
        Mat4d linear = localMm;
        linear.m[12] = linear.m[13] = linear.m[14] = 0.0;
        const Mat4d oldRotation = Mat4d::polarDecomposeBasis(linear);
        Mat4d invRot{};
        if (!Mat4d::tryInverseAffine(oldRotation, invRot)) {
            if (outError) *outError = "Singular rotation basis during PSR composition";
            return Status::Overflow;
        }
        Mat4d stretch = Mat4d::mulAffine(invRot, linear);
        if (anyScl) {
            const Vec3d lengths = localMm.columnLengths();
            const f64 targets[3] = {scl.x, scl.y, scl.z};
            const f64 curLens[3] = {lengths.x, lengths.y, lengths.z};
            for (int axis = 0; axis < 3; ++axis) {
                if (!(psrMask & (1u << (6 + axis)))) continue;
                const f64 size = curLens[axis];
                const f64 target = targets[axis];
                if (!(size > 0.0) || !std::isfinite(size)) continue;
                const f64 factor = target / size;
                for (int i = 0; i < 3; ++i) {
                    f64& v = stretch.m[4 * axis + i];
                    v = std::isnormal(factor) ? (v * factor) : ((v / size) * target);
                }
            }
        }
        Mat4d rotation = oldRotation;
        if (anyRot) {
            Vec3d effRot = rotDeg;
            if ((psrMask & 0x0038u) != 0x0038u) {
                const Vec3d baseDeg = Mat4d::extractEulerXYZ(localMm) * (180.0 / kPiD);
                if (!(psrMask & 8u))  effRot.x = baseDeg.x;
                if (!(psrMask & 16u)) effRot.y = baseDeg.y;
                if (!(psrMask & 32u)) effRot.z = baseDeg.z;
            }
            rotation = Mat4d::fromEulerXYZ(effRot * (kPiD / 180.0));
        }
        result = Mat4d::mulAffine(rotation, stretch);
        result.m[12] = localMm.m[12];
        result.m[13] = localMm.m[13];
        result.m[14] = localMm.m[14];
    }
    if (psrMask & 1u) result.m[12] = posMm.x;
    if (psrMask & 2u) result.m[13] = posMm.y;
    if (psrMask & 4u) result.m[14] = posMm.z;

    if (!result.finite()) {
        if (outError) *outError = "Animated transform overflows finite range";
        return Status::Overflow;
    }
    outMm = result;
    return Status::Ok;
}

TimelineClock makeTimelineClock(const TimelineState& timeline, bool morphEdit, f64 accumSec) noexcept {
    TimelineClock clock;
    clock.fps = timeline.fps;
    clock.startFrame = timeline.startFrame;
    clock.endFrame = timeline.endFrame;
    clock.currentFrame = timeline.currentFrame;
    clock.accumSec = accumSec;
    clock.flags = (timeline.playing ? kClockPlaying : 0u) |
                  (timeline.loop ? kClockLoop : 0u) |
                  (morphEdit ? kClockMorphEdit : 0u);
    return clock;
}

void writeTimelineClock(TimelineState& timeline, const TimelineClock& clock) noexcept {
    timeline.startFrame = clock.startFrame;
    timeline.endFrame = clock.endFrame;
    timeline.currentFrame = clock.currentFrame;
    timeline.loop = (clock.flags & kClockLoop) != 0u;
    timeline.playing = (clock.flags & kClockPlaying) != 0u;
}

static Status commitSeek(TimelineClock& clock, f64 targetFrame, PhysicsClockAction& outPhys) noexcept {
    clock.flags &= ~(kClockPlaying | kClockWrappedLoop | kClockSteppedFrame);
    clock.accumSec = 0.0;
    clock.currentFrame = targetFrame;
    outPhys = physicsAtFrame(targetFrame, false, (clock.flags & kClockMorphEdit) != 0u);
    return Status::Ok;
}

Status planScrub(TimelineClock& clock, f64 targetFrame, bool snapToInteger, PhysicsClockAction& outPhys) noexcept {
    outPhys = PhysicsClockAction::None;
    if (!std::isfinite(targetFrame) || !(clock.endFrame >= clock.startFrame)) return Status::InvalidArgument;
    const auto frame = snapToInteger ? std::round(targetFrame) : targetFrame;
    return commitSeek(clock, std::clamp(frame, clock.startFrame, clock.endFrame), outPhys);
}

Status planSeek(TimelineClock& clock,
                f64 targetFrame,
                std::optional<f64> fromFrame,
                PhysicsClockAction& outPhys,
                std::string* outError) noexcept {
    outPhys = PhysicsClockAction::None;
    if (!isExactFrame(targetFrame)) {
        if (outError) *outError = "Frame must be an exact nonnegative integer";
        return Status::InvalidArgument;
    }
    if (fromFrame.has_value()) {
        if ((clock.flags & kClockPlaying) != 0u || clock.currentFrame != *fromFrame) {
            if (outError) *outError = "STALE_FRAME: The native playhead moved before this seek";
            return Status::StaleFrame;
        }
    }
    if ((clock.flags & kClockMorphEdit) != 0u && targetFrame > 100.0) {
        if (outError) *outError = "Morph pose frames use 0..100";
        return Status::InvalidArgument;
    }
    if (targetFrame > clock.endFrame) clock.endFrame = targetFrame;
    return commitSeek(clock, targetFrame, outPhys);
}

bool advancePlaybackStep(TimelineClock& clock,
                         f64 dtSec,
                         PhysicsClockAction& outPhys) noexcept {
    outPhys = PhysicsClockAction::None;
    clock.flags &= ~(kClockWrappedLoop | kClockSteppedFrame);
    if ((clock.flags & kClockPlaying) == 0u || !std::isfinite(dtSec) || dtSec <= 0.0) return false;
    const f64 fps = (std::isfinite(clock.fps) && clock.fps > 0.0) ? clock.fps : 60.0;
    const f64 stepSec = 1.0 / fps;
    clock.accumSec += dtSec;
    if (clock.accumSec + 1e-6 < stepSec) return false;
    clock.accumSec = (clock.accumSec >= stepSec) ? std::fmod(clock.accumSec, stepSec) : 0.0;

    const bool morphEdit = (clock.flags & kClockMorphEdit) != 0u;
    const f64 endF = std::max(clock.startFrame, clock.endFrame);
    if (endF <= clock.startFrame) {
        clock.currentFrame = clock.startFrame;
        clock.flags &= ~kClockPlaying;
        clock.accumSec = 0.0;
        return false;
    }
    if (clock.currentFrame < endF) {
        // Reach a fractional terminal frame once before wrapping or stopping.
        clock.currentFrame = std::min(clock.currentFrame + 1.0, endF);
    } else if ((clock.flags & kClockLoop) != 0u) {
        clock.currentFrame = clock.startFrame;
        clock.flags |= kClockWrappedLoop;
    } else {
        clock.currentFrame = endF;
        clock.flags &= ~kClockPlaying;
        clock.accumSec = 0.0;
        return false;
    }
    clock.flags |= kClockSteppedFrame;
    outPhys = physicsAtFrame(clock.currentFrame, true, morphEdit);
    return true;
}

void applyTimelineTransport(TimelineClock& clock,
                            TransportOp op,
                            bool loopEnabled) noexcept {
    switch (op) {
    case TransportOp::Play:
        clock.flags |= kClockPlaying;
        clock.accumSec = 0.0;
        break;
    case TransportOp::Pause:
        clock.flags &= ~kClockPlaying;
        clock.accumSec = 0.0;
        break;
    case TransportOp::SetLoop:
        if (loopEnabled) clock.flags |= kClockLoop;
        else clock.flags &= ~kClockLoop;
        break;
    }
}

Status enterMorphEditClock(TimelineClock& clock, std::string* outError) noexcept {
    (void)outError;
    if ((clock.flags & kClockMorphEdit) == 0u) {
        clock.savedFrame = clock.currentFrame;
        clock.savedStart = clock.startFrame;
        clock.savedEnd   = clock.endFrame;
        clock.savedLoop  = (clock.flags & kClockLoop) ? 1u : 0u;
    }
    clock.flags = (clock.flags | kClockMorphEdit) & ~(kClockPlaying | kClockLoop | kClockWrappedLoop | kClockSteppedFrame);
    clock.accumSec     = 0.0;
    clock.startFrame   = 0.0;
    clock.endFrame     = 100.0;
    clock.currentFrame = 50.0;
    return Status::Ok;
}

Status exitMorphEditClock(TimelineClock& clock, std::string* outError) noexcept {
    (void)outError;
    if ((clock.flags & kClockMorphEdit) == 0u) return Status::NoOp;
    clock.flags &= ~(kClockMorphEdit | kClockPlaying | kClockWrappedLoop | kClockSteppedFrame);
    if (clock.savedLoop) clock.flags |= kClockLoop;
    else clock.flags &= ~kClockLoop;
    clock.accumSec     = 0.0;
    clock.startFrame   = clock.savedStart;
    clock.endFrame     = clock.savedEnd;
    clock.currentFrame = clock.savedFrame;
    return Status::Ok;
}

void freezeAxisHandles(std::span<anim::AxisKey> keys) noexcept {
    const u32 n = static_cast<u32>(keys.size());
    if (n < 2u) {
        if (n == 1u) keys[0].autoTangent = 0u;
        return;
    }
    struct FrozenPair {
        bool hasIn = false;
        bool hasOut = false;
        f64 inDt = 0.0, inDv = 0.0;
        f64 outDt = 0.0, outDv = 0.0;
    };
    std::vector<FrozenPair> samples(n);
    f64 p[8]{};
    for (u32 i = 0; i + 1u < n; ++i) {
        if (!anim::segmentControl(keys.data(), n, i, p)) continue;
        samples[i].hasOut = true;
        samples[i].outDt = p[2] - p[0];
        samples[i].outDv = p[3] - p[1];
        samples[i + 1u].hasIn = true;
        samples[i + 1u].inDt = p[4] - p[6];
        samples[i + 1u].inDv = p[5] - p[7];
    }
    for (u32 i = 0; i < n; ++i) {
        keys[i].autoTangent = 0u;
        if (samples[i].hasIn) writeHandle(keys[i], false, samples[i].inDt, samples[i].inDv);
        if (samples[i].hasOut) writeHandle(keys[i], true, samples[i].outDt, samples[i].outDv);
    }
}

bool insertKeyDeCasteljau(std::vector<anim::AxisKey>& keys,
                          f64 frame,
                          std::optional<f64> overrideVal,
                          anim::TrackKind kind,
                          f64 minVal,
                          f64 maxVal,
                          f64 baseVal) {
    if (!std::isfinite(frame)) return false;
    auto it = std::lower_bound(keys.begin(), keys.end(), frame,
                               [](const anim::AxisKey& k, f64 f) { return k.frame < f; });
    if (it != keys.end() && it->frame == frame) {
        if (overrideVal.has_value() && std::isfinite(*overrideVal)) {
            it->value = *overrideVal;
        }
        return false;
    }

    freezeAxisHandles(keys);
    const size_t pos = static_cast<size_t>(it - keys.begin());

    if (pos == 0u || pos >= keys.size()) {
        const f64 val = overrideVal.has_value()
            ? *overrideVal
            : anim::evalTrackAxis(keys.data(), static_cast<u32>(keys.size()), kind, minVal, maxVal, baseVal, frame);
        const anim::KeyMode mode = keys.empty()
            ? anim::KeyMode::Soft
            : static_cast<anim::KeyMode>((pos == 0u) ? keys.front().mode : keys.back().mode);
        keys.insert(keys.begin() + static_cast<ptrdiff_t>(pos), makeAxisKey(frame, val, mode, false));
        return true;
    }

    const u32 segIdx = static_cast<u32>(pos - 1u);
    const anim::AxisKey& leftK = keys[segIdx];
    const anim::AxisKey& rightK = keys[segIdx + 1u];

    if (static_cast<anim::KeyMode>(leftK.mode) == anim::KeyMode::Step) {
        const f64 val = overrideVal.has_value() ? *overrideVal : leftK.value;
        keys.insert(keys.begin() + static_cast<ptrdiff_t>(pos), makeAxisKey(frame, val, anim::KeyMode::Step, false));
        return true;
    }

    f64 p[8]{};
    if (!anim::segmentControl(keys.data(), static_cast<u32>(keys.size()), segIdx, p)) {
        const f64 val = overrideVal.has_value() ? *overrideVal : leftK.value;
        keys.insert(keys.begin() + static_cast<ptrdiff_t>(pos), makeAxisKey(frame, val, anim::KeyMode::Hard, false));
        return true;
    }

    const f64 u = anim::solveBezierTime(p[0], p[2], p[4], p[6], frame);
    const f64 ax = std::lerp(p[0], p[2], u), ay = std::lerp(p[1], p[3], u);
    const f64 bx = std::lerp(p[2], p[4], u), by = std::lerp(p[3], p[5], u);
    const f64 dx = std::lerp(p[4], p[6], u), dy = std::lerp(p[5], p[7], u);
    const f64 ex = std::lerp(ax, bx, u),     ey = std::lerp(ay, by, u);
    const f64 gx = std::lerp(bx, dx, u),     gy = std::lerp(by, dy, u);
    const f64 my = std::lerp(ey, gy, u);

    const bool bothHard = static_cast<anim::KeyMode>(leftK.mode) == anim::KeyMode::Hard &&
                          static_cast<anim::KeyMode>(rightK.mode) == anim::KeyMode::Hard;

    writeHandle(keys[segIdx], true, ax - p[0], ay - p[1]);
    writeHandle(keys[segIdx + 1u], false, dx - p[6], dy - p[7]);

    const f64 midVal = overrideVal.has_value() ? *overrideVal : my;
    anim::AxisKey nk = makeAxisKey(frame, midVal, bothHard ? anim::KeyMode::Hard : anim::KeyMode::Soft, false);
    if (bothHard) {
        writeHandle(nk, false, 0.0, 0.0);
        writeHandle(nk, true, 0.0, 0.0);
    } else {
        writeHandle(nk, false, ex - frame, ey - my);
        writeHandle(nk, true, gx - frame, gy - my);
    }
    keys.insert(keys.begin() + static_cast<ptrdiff_t>(pos), nk);
    return true;
}

Status editSpatialTangent(std::vector<anim::AxisKey> axes[3],
                          f64 frame,
                          bool isOut,
                          Vec3d vecMm,
                          bool independent,
                          bool& outChanged,
                          std::string* outError,
                          const f64* baseVals) {
    outChanged = false;
    if (!std::isfinite(frame)) {
        if (outError) *outError = "Frame must be finite";
        return Status::InvalidArgument;
    }
    if (!std::isfinite(vecMm.x) || !std::isfinite(vecMm.y) || !std::isfinite(vecMm.z)) {
        if (outError) *outError = "Tangent vector must be finite";
        return Status::InvalidArgument;
    }

    // Verify at least one axis has a key at exact `frame`.
    bool hasAny = false;
    for (int a = 0; a < 3; ++a) {
        auto it = std::lower_bound(axes[a].begin(), axes[a].end(), frame,
                                   [](const anim::AxisKey& k, f64 f) { return k.frame < f; });
        if (it != axes[a].end() && it->frame == frame) hasAny = true;
    }
    if (!hasAny) {
        if (outError) *outError = "Address an existing position key";
        return Status::InvalidArgument;
    }

    std::vector<anim::AxisKey> before[3] = {axes[0], axes[1], axes[2]};
    for (int a = 0; a < 3; ++a) {
        if (axes[a].empty()) {
            if (!baseVals) continue;
            insertKeyDeCasteljau(axes[a], frame, baseVals[a]);
        } else {
            insertKeyDeCasteljau(axes[a], frame);
        }
        freezeAxisHandles(axes[a]);
    }

    const auto readVec = [&](bool sideOut) -> Vec3d {
        f64 c[3]{0.0, 0.0, 0.0};
        for (int a = 0; a < 3; ++a) {
            auto it = std::lower_bound(axes[a].begin(), axes[a].end(), frame,
                                       [](const anim::AxisKey& k, f64 f) { return k.frame < f; });
            if (it != axes[a].end() && it->frame == frame) c[a] = handleDv(*it, sideOut);
        }
        return {c[0], c[1], c[2]};
    };

    const Vec3d oldSide = readVec(isOut);
    const Vec3d oldOther = readVec(!isOut);
    const f64 oldLen = length(oldSide);
    const f64 otherLen = length(oldOther);
    const f64 ratio = (oldLen > 1e-12) ? (otherLen / oldLen) : 0.0;
    const f64 inVals[3] = {vecMm.x, vecMm.y, vecMm.z};

    for (int a = 0; a < 3; ++a) {
        auto& keys = axes[a];
        auto it = std::lower_bound(keys.begin(), keys.end(), frame,
                                   [](const anim::AxisKey& k, f64 f) { return k.frame < f; });
        if (it == keys.end() || it->frame != frame) continue;
        const size_t idx = static_cast<size_t>(it - keys.begin());
        const f64 curDt = handleDtSigned(*it, isOut);
        f64 dt = curDt;
        if (dt == 0.0) {
            if (isOut) {
                const f64 neighbor = (idx + 1u < keys.size()) ? keys[idx + 1u].frame : (frame + 3.0);
                dt = (neighbor - frame) / 3.0;
            } else {
                const f64 neighbor = (idx > 0u) ? keys[idx - 1u].frame : (frame - 3.0);
                dt = (neighbor - frame) / 3.0;
            }
        }
        it->mode = static_cast<u8>(anim::KeyMode::Soft);
        writeHandle(*it, isOut, dt, inVals[a]);
        if (!independent && oldLen > 1e-12) {
            const f64 backDt = handleDtSigned(*it, !isOut);
            writeHandle(*it, !isOut, backDt, -inVals[a] * ratio);
        }
    }

    for (int a = 0; a < 3; ++a) {
        if (axes[a].size() != before[a].size()) { outChanged = true; break; }
        for (size_t i = 0; i < axes[a].size(); ++i) {
            if (!axisKeyEqual(axes[a][i], before[a][i])) { outChanged = true; break; }
        }
        if (outChanged) break;
    }
    return outChanged ? Status::Ok : Status::NoOp;
}

Status commandSpatialTangents(std::vector<anim::AxisKey> axes[3],
                              f64 frame,
                              u32 cmd,
                              bool& outChanged,
                              std::string* outError) {
    outChanged = false;
    if (cmd > 2u) {
        if (outError) *outError = "Invalid tangent command";
        return Status::InvalidArgument;
    }
    bool hasAny = false;
    for (int a = 0; a < 3; ++a) {
        auto it = std::lower_bound(axes[a].begin(), axes[a].end(), frame,
                                   [](const anim::AxisKey& k, f64 f) { return k.frame < f; });
        if (it != axes[a].end() && it->frame == frame) hasAny = true;
    }
    if (!hasAny) return Status::NoOp;

    std::vector<anim::AxisKey> before[3] = {axes[0], axes[1], axes[2]};
    for (int a = 0; a < 3; ++a) freezeAxisHandles(axes[a]);

    if (cmd == 2u) { // equal
        Vec3d outV{}, inV{};
        for (int a = 0; a < 3; ++a) {
            auto it = std::lower_bound(axes[a].begin(), axes[a].end(), frame,
                                       [](const anim::AxisKey& k, f64 f) { return k.frame < f; });
            if (it == axes[a].end() || it->frame != frame) continue;
            if (a == 0) { outV.x = handleDv(*it, true); inV.x = handleDv(*it, false); }
            else if (a == 1) { outV.y = handleDv(*it, true); inV.y = handleDv(*it, false); }
            else { outV.z = handleDv(*it, true); inV.z = handleDv(*it, false); }
        }
        const Vec3d avg = (outV - inV) * 0.5;
        bool c1 = false, c2 = false;
        editSpatialTangent(axes, frame, true, avg, true, c1);
        editSpatialTangent(axes, frame, false, avg * -1.0, true, c2);
    } else {
        const anim::KeyMode mode = (cmd == 1u) ? anim::KeyMode::Soft : anim::KeyMode::Hard;
        for (int a = 0; a < 3; ++a) {
            auto it = std::lower_bound(axes[a].begin(), axes[a].end(), frame,
                                       [](const anim::AxisKey& k, f64 f) { return k.frame < f; });
            if (it == axes[a].end() || it->frame != frame) continue;
            it->mode = static_cast<u8>(mode);
            if (cmd == 1u) {
                it->autoTangent = 1u;
            } else {
                const f64 inDt = handleDtSigned(*it, false);
                const f64 outDt = handleDtSigned(*it, true);
                writeHandle(*it, false, inDt, 0.0);
                writeHandle(*it, true, outDt, 0.0);
            }
        }
    }

    for (int a = 0; a < 3; ++a) {
        if (axes[a].size() != before[a].size()) { outChanged = true; break; }
        for (size_t i = 0; i < axes[a].size(); ++i) {
            if (!axisKeyEqual(axes[a][i], before[a][i])) { outChanged = true; break; }
        }
        if (outChanged) break;
    }
    return outChanged ? Status::Ok : Status::NoOp;
}

Status planKeyEdit(const KeyEditRequest& req,
                   std::vector<anim::AxisKey> axes[3],
                   KeyEditResult& out,
                   std::string* outError) {
    out = {};
    out.nextEndFrame = req.endFrame;
    if (req.dims < 1u || req.dims > 3u) {
        if (outError) *outError = "Invalid animation track dimensions";
        return Status::InvalidArgument;
    }

    if (req.op == KeyOp::FreezeAxes) {
        for (u32 a = 0; a < req.dims; ++a) {
            if (req.axisMask & (1u << a)) {
                freezeAxisHandles(axes[a]);
                out.changedMask |= (1u << a);
            }
        }
        return Status::Ok;
    }

    if (req.op == KeyOp::InsertDeCasteljau) {
        if (!std::isfinite(req.frame)) {
            if (outError) *outError = "Frame must be finite";
            return Status::InvalidArgument;
        }
        for (u32 a = 0; a < req.dims; ++a) {
            if (!(req.axisMask & (1u << a))) continue;
            if (insertKeyDeCasteljau(axes[a], req.frame, std::nullopt, req.trackKind,
                                     req.minVal, req.maxVal, req.baseVals[a])) {
                out.changedMask |= (1u << a);
            }
        }
        return out.changedMask ? Status::Ok : Status::NoOp;
    }

    if (req.op == KeyOp::EditSpatialTangent) {
        bool changed = false;
        const Status st = editSpatialTangent(
            axes, req.frame, req.isOut, {req.values[0], req.values[1], req.values[2]},
            req.independent, changed, outError, req.hasBaseVals ? req.baseVals : nullptr);
        if (st == Status::Ok) out.changedMask = 7u;
        return st;
    }

    if (req.op == KeyOp::CommandTangents) {
        bool changed = false;
        const Status st = commandSpatialTangents(axes, req.frame, req.tangentCmd, changed, outError);
        if (st == Status::Ok) out.changedMask = 7u;
        return st;
    }

    if (req.op == KeyOp::DeleteKey) {
        if (!std::isfinite(req.frame)) {
            if (outError) *outError = "Frame must be finite";
            return Status::InvalidArgument;
        }
        for (u32 a = 0; a < req.dims; ++a) {
            if (!(req.axisMask & (1u << a))) continue;
            auto it = std::lower_bound(axes[a].begin(), axes[a].end(), req.frame,
                                       [](const anim::AxisKey& k, f64 f) { return k.frame < f; });
            if (it != axes[a].end() && it->frame == req.frame) {
                axes[a].erase(it);
                out.changedMask |= (1u << a);
            }
        }
        return out.changedMask ? Status::Ok : Status::NoOp;
    }

    // PutKey
    if (!isExactFrame(req.frame)) {
        if (outError) *outError = "Frame must be an exact nonnegative integer";
        return Status::InvalidArgument;
    }
    if (req.morphEditActive && req.isMorphPoseTrack && req.frame > 100.0) {
        if (outError) *outError = "Morph pose keys use frames 0..100";
        return Status::InvalidArgument;
    }
    for (u32 a = 0; a < req.dims; ++a) {
        if (!(req.axisMask & (1u << a))) continue;
        const f64 v = req.values[a];
        if (!std::isfinite(v)) {
            if (outError) *outError = "Keyframe value must be finite";
            return Status::InvalidArgument;
        }
        if (req.trackKind == anim::TrackKind::Discrete) {
            if (std::floor(v) != v || (req.hasRangeBounds && (v < req.minVal || v > req.maxVal))) {
                if (outError) *outError = "Invalid discrete attribute key";
                return Status::InvalidArgument;
            }
        } else if (req.hasRangeBounds && (v < req.minVal || v > req.maxVal)) {
            if (outError) *outError = "Keyframe value out of range";
            return Status::InvalidArgument;
        }
        if (req.isPsr && req.psrGroup == 2u && v < 1e-9) {
            if (outError) *outError = "Animated scale must be at least 1e-9";
            return Status::InvalidArgument;
        }
    }

    if (req.isPsr && req.checkPsrWorld) {
        u16 psrMask = 0u;
        Vec3d p{}, r{}, s{1.0, 1.0, 1.0};
        if (req.psrGroup == 0u) { psrMask = static_cast<u16>(req.axisMask & 7u); p = {req.values[0], req.values[1], req.values[2]}; }
        else if (req.psrGroup == 1u) { psrMask = static_cast<u16>((req.axisMask & 7u) << 3); r = {req.values[0], req.values[1], req.values[2]}; }
        else if (req.psrGroup == 2u) { psrMask = static_cast<u16>((req.axisMask & 7u) << 6); s = {req.values[0], req.values[1], req.values[2]}; }
        Mat4d composedLocal{};
        const Status ps = applyPsrToLocalMm(req.localMm, psrMask, p, r, s, composedLocal, outError);
        if (ps != Status::Ok) return ps;
        const Mat4d world = Mat4d::mulAffine(req.parentWorldMm, composedLocal);
        if (!world.finite()) {
            if (outError) *outError = "Animated transform overflows finite range";
            return Status::Overflow;
        }
    }

    const anim::KeyMode mode = req.hasExplicitInterp
        ? req.interp
        : (req.isPsr ? anim::KeyMode::Soft : anim::KeyMode::Hard);
    const bool autoTan = req.hasExplicitInterp
        ? (mode == anim::KeyMode::Soft)
        : req.isPsr;

    for (u32 a = 0; a < req.dims; ++a) {
        if (!(req.axisMask & (1u << a))) continue;
        auto& keys = axes[a];
        auto it = std::lower_bound(keys.begin(), keys.end(), req.frame,
                                   [](const anim::AxisKey& k, f64 f) { return k.frame < f; });
        if (it != keys.end() && it->frame == req.frame) {
            anim::AxisKey next = *it;
            next.value = req.values[a];
            next.mode = static_cast<u8>(mode);
            next.autoTangent = (autoTan && (mode == anim::KeyMode::Soft || mode == anim::KeyMode::Step)) ? 1u : 0u;
            if (!axisKeyEqual(*it, next)) {
                *it = next;
                out.changedMask |= (1u << a);
            }
        } else {
            keys.insert(it, makeAxisKey(req.frame, req.values[a], mode, autoTan));
            out.changedMask |= (1u << a);
        }
    }

    out.nextEndFrame = std::max(req.endFrame, req.frame);
    if (out.changedMask == 0u && out.nextEndFrame == req.endFrame) {
        return Status::NoOp;
    }
    return Status::Ok;
}

bool CurveRange::valid() const noexcept {
    return lo < hi && std::isfinite(lo) && std::isfinite(hi);
}

f64 CurveRange::value(f64 t) const noexcept {
    return std::lerp(lo, hi, t);
}

f64 CurveRange::unit(f64 x) const noexcept {
    return anim::CurveBound{lo, hi, hi - lo}.unit(x);
}

CurveRange fitCurveRange(CurveRange data, CurveAxis axis) noexcept {
    auto [lo, hi] = data;
    const bool x = axis == CurveAxis::Frame || axis == CurveAxis::Continuous;
    if (!(std::isfinite(lo) && std::isfinite(hi) && lo <= hi)) {
        lo = x ? 0. : -1.;
        hi = 1.;
    }
    // Zero-width data still needs a useful initial field of view. Positive
    // authored extents, including subnormal ones, are never rounded away.
    const f64 pad = x ? .08 : axis == CurveAxis::Plot ? .18 : axis == CurveAxis::Value ? .16 :
        axis == CurveAxis::DepX ? .10 : .14;
    const f64 margin = hi > lo ? (hi - lo) * pad :
        (axis == CurveAxis::Value ? .66 : pad) *
        (axis == CurveAxis::Frame ? 1. : std::max(1., std::abs(lo) * .1));
    constexpr auto max = std::numeric_limits<f64>::max();
    if (!std::isfinite(margin)) return data;
    return {std::max(-max, lo - margin), std::min(max, hi + margin)};
}

bool CurveOrbit::valid() const noexcept {
    return std::isfinite(yaw) && std::isfinite(pitch) && std::isfinite(panX) &&
           std::isfinite(panY) && zoom > 0 && std::isfinite(zoom);
}

bool moveCurves(const CurveMotion& m, std::span<CurveRange> ranges, CurveOrbit* orbit) noexcept {
    if (m.mode > 2 || m.gesture > CurveGesture::Orbit ||
        !(m.width > 0 && m.height > 0 && std::isfinite(m.width) && std::isfinite(m.height) &&
          std::isfinite(m.x) && std::isfinite(m.y) && std::isfinite(m.dx) && std::isfinite(m.dy)))
        return false;
    const bool pan = m.gesture == CurveGesture::Pan, wheel = m.gesture == CurveGesture::Wheel;
    if (m.mode == 2) {
        if (!orbit || !orbit->valid()) return false;
        auto next = *orbit;
        if (m.gesture == CurveGesture::Orbit) {
            next.yaw -= m.dx * .01;
            next.pitch += m.dy * .01;
        } else if (pan) {
            next.panX += m.dx;
            next.panY += m.dy;
        } else {
            next.zoom *= std::exp(-m.dy * (wheel ? .001 : .008));
        }
        if (next.valid() && CurveProjector(m.width, m.height, next).representable())
            *orbit = next;
        return true;
    }
    if (m.gesture == CurveGesture::Orbit || ranges.size() < 2 ||
        (m.mode == 1 && ranges.size() != 2) ||
        !std::all_of(ranges.begin(), ranges.end(), [](auto r) { return r.valid(); })) return false;
    const bool time = m.mode == 0;
    const f64 delta = wheel ? m.dy * (time ? .0005 : .001) : 0.;
    const f64 speed = time ? .005 : .006;
    const f64 sx = pan || (time && wheel && m.shift && !m.strip) ? 1. :
        std::exp(wheel ? delta : -m.dx * speed);
    const f64 sy = pan || (time && (m.strip || (wheel && m.ctrl))) ? 1. :
        std::exp(wheel ? delta : m.dy * speed);
    const auto apply = [](CurveRange& r, f64 scale, f64 anchor, f64 offset) {
        if (scale == 1 && !offset) return;
        if (!(scale > 0 && std::isfinite(scale))) return;
        const f64 a = r.value(anchor);
        CurveRange next;
        if (offset != 0) next = {r.value(offset), r.value(1. + offset)};
        else next = {std::lerp(a, r.lo, scale), std::lerp(a, r.hi, scale)};
        if (next.valid()) r = next;
    };
    apply(ranges.front(), sx, time ? m.x / m.width : .5, pan ? -m.dx / m.width : 0.);
    for (auto& r : ranges.subspan(1))
        apply(r, sy, time ? 1. - m.y / m.height : .5, pan ? m.dy / m.height : 0.);
    return true;
}

Vec2d CurvePlane::project(Vec2d point) const noexcept {
    return {width * x.unit(point.x), height * (1. - y.unit(point.y))};
}
Vec2d CurvePlane::unproject(Vec2d p) const noexcept {
    return {x.value(p.x / width), y.value(1. - p.y / height)};
}

CurveProjector::CurveProjector(f64 width, f64 height, const CurveOrbit& o) noexcept
    : cy(std::cos(o.yaw)), sy(std::sin(o.yaw)), cp(std::cos(o.pitch)), sp(std::sin(o.pitch)),
      scale(std::min(width, height) * .23 * o.zoom),
      center{width * .5 + o.panX, height * .52 + o.panY} {}

Vec3d CurveProjector::camera(f64 x, f64 y, f64 z) const noexcept {
    x = x * 2 - 1;
    y = y * 2 - 1;
    z = z * 2 - 1;
    const f64 d = x * sy + y * cy;
    return {x * cy - y * sy, d * sp + z * cp, z * sp - d * cp};
}

Vec2d CurveProjector::pixel(Vec3d p) const noexcept {
    constexpr f64 distance = 4.5; // The entire unit cube is in front of the eye.
    const f64 factor = scale * (distance / (distance - p.z));
    return {center.x + p.x * factor, center.y - p.y * factor};
}

Vec2d CurveProjector::project(f64 x, f64 y, f64 z) const noexcept {
    return pixel(camera(x, y, z));
}

bool CurveProjector::representable() const noexcept {
    // Perspective extrema of a convex box lie at its corners.
    bool distinct = false;
    for (u32 i = 0; i < 8; ++i) {
        const auto p = project(i & 1, (i >> 1) & 1, i >> 2);
        constexpr auto max = std::numeric_limits<f32>::max();
        if (!(std::abs(p.x) <= max && std::abs(p.y) <= max)) return false;
        distinct |= p.x != center.x || p.y != center.y;
    }
    return distinct;
}

CurveSurface CurveProjector::surface(const anim::CurvePlot& plot) const {
    CurveSurface out;
    for (u32 i = 0; i < out.corners.size(); ++i)
        out.corners[i] = project(i & 1, (i >> 1) & 1, i >> 2);
    for (u32 i = 0; i <= 4; ++i) {
        const f64 t = i * .25;
        out.grid[4 * i] = project(t, 0, 0);
        out.grid[4 * i + 1] = project(t, 1, 0);
        out.grid[4 * i + 2] = project(0, t, 0);
        out.grid[4 * i + 3] = project(1, t, 0);
    }
    const auto color = [](f64 t, f64 shade, u8 alpha) {
        constexpr Vec3d stops[] = {{46,96,184}, {42,165,168}, {114,201,107}, {238,192,72}, {226,86,68}};
        const f64 u = std::clamp(t, 0., 1.) * 4.;
        const auto i = std::min(3u, static_cast<u32>(u));
        const Vec3d rgb = stops[i] + (stops[i + 1] - stops[i]) * (u - i);
        const auto ch = [shade](f64 value) { return static_cast<u8>(std::round(std::round(value) * shade)); };
        return packRgba8(ch(rgb.x), ch(rgb.y), ch(rgb.z), alpha);
    };
    const bool hasFaces = !plot.triangles.empty();
    std::vector<Vec3d> view;
    if (hasFaces) view.reserve(plot.points.size());
    else out.drops.reserve(plot.points.size());
    out.dots.reserve(plot.points.size());
    for (const auto& p : plot.points) {
        const auto& [x, y, z] = p.unit;
        const auto v = camera(x, y, z);
        out.dots.push_back({pixel(v), color(z, 1., 255)});
        if (hasFaces) view.push_back(v);
        else out.drops.push_back(project(x, y, 0));
    }
    if (!hasFaces) return out;
    out.faces.reserve(plot.triangles.size());
    for (const auto& [a, b, c] : plot.triangles) {
        const auto n = cross(view[b] - view[a], view[c] - view[a]);
        const f64 norm = std::hypot(n.x, n.y, n.z);
        const f64 shade = .55 + .45 * std::abs(dot(n, {.35, .45, .82}) / (norm ? norm : 1.));
        const f64 h = (plot.points[a].unit[2] + plot.points[b].unit[2] + plot.points[c].unit[2]) / 3.;
        out.faces.push_back({a, b, c, color(h, shade, 219)});
    }
    const auto depth = [&](const CurveSurface::Face& f) { return view[f.a].z + view[f.b].z + view[f.c].z; };
    std::stable_sort(out.faces.begin(), out.faces.end(), [&](auto a, auto b) { return depth(a) < depth(b); });
    return out;
}

CurveGrid curveGrid(CurveRange r, CurveAxis axis, f64 pixels) noexcept {
    if (!r.valid() || !std::isfinite(pixels) || pixels <= 0) return {};
    // Decimal divisions at 14..140 CSS px. Work in log space to avoid
    // overflow on intervals straddling the entire binary64 number line.
    const f64 span = r.hi - r.lo;
    const bool wide = !std::isfinite(span);
    const f64 width = wide ? r.hi * .5 - r.lo * .5 : span;
    const f64 exponent = std::ceil(std::log10(width) + std::log10((wide ? 280. : 140.) / pixels)) - 1;
    const f64 magnitude = std::max(std::abs(r.lo), std::abs(r.hi));
    const f64 ulp = magnitude - std::nextafter(magnitude, 0.);
    const f64 step = std::max({axis == CurveAxis::Frame ? 1. : 0., ulp,
        std::min(std::numeric_limits<f64>::max(), std::pow(10., exponent))});
    const f64 labelWidth = axis == CurveAxis::Frame ? 58. : axis == CurveAxis::Continuous ? 68. :
        axis == CurveAxis::DepX ? 64. : 28.;
    const f64 pixelStep = (step / width) * pixels * (wide ? .5 : 1.);
    return {r, pixels, step, std::ceil(r.lo / step), std::max(1., std::ceil(labelWidth / pixelStep))};
}

bool CurveGrid::next(CurveTick& tick) noexcept {
    while (step > 0 && std::isfinite(index)) {
        const auto n = index, value = n * step;
        if (!(value <= range.hi)) break;
        index = n + 1. > n ? n + 1. : std::numeric_limits<f64>::infinity();
        if (value < range.lo) continue;
        tick = {value, range.unit(value) * pixels, std::fmod(n, 10.) == 0., std::fmod(n, stride) == 0.};
        return true;
    }
    return false;
}

u32 normalizeDepAxes(u32 channelCount,
                     u8 mode,
                     std::span<const u32> preferred,
                     u32 out3[3]) noexcept {
    const u32 need = (mode == 2u) ? 3u : 2u;
    if (mode == 0u || channelCount < need) return 0u;
    u32 usedMaskCount = 0u;
    auto isUsed = [&](u32 idx) noexcept {
        for (u32 k = 0; k < usedMaskCount; ++k) if (out3[k] == idx) return true;
        return false;
    };
    for (u32 i = 0; i < need; ++i) {
        u32 idx = (i < preferred.size() && preferred[i] < channelCount && !isUsed(preferred[i]))
            ? preferred[i]
            : TargetRow::none;
        if (idx == TargetRow::none) {
            for (u32 j = 0; j < channelCount; ++j) {
                if (!isUsed(j)) { idx = j; break; }
            }
        }
        out3[usedMaskCount++] = idx;
    }
    return need;
}

Status planCurvesView(CurvesViewState& state,
                      u32 openChannels,
                      const CurvesViewRequest& req,
                      std::string* outError) noexcept {
    if (req.hasMode && req.mode > 2u) {
        if (outError) *outError = "Invalid curves mode (expected time|2d|3d)";
        return Status::InvalidArgument;
    }
    const bool nextOpen = req.hasOpen ? req.open : state.open;
    if (req.hasOpen && !req.open && !req.hasMode && !req.hasAxes) {
        const bool changed = state.open || state.mode != 0u;
        state.open = false;
        state.mode = 0u;
        state.depAxisCount = 0u;
        state.fit = false;
        return changed ? Status::Ok : Status::NoOp;
    }

    u8 nextMode = req.hasMode ? req.mode : state.mode;
    if (!nextOpen && !req.hasMode) nextMode = 0u;

    if (nextOpen || req.hasMode) {
        if (nextMode == 1u && openChannels < 2u) {
            if (outError) *outError = "2D dependency view requires at least 2 open Curves channels";
            return Status::InvalidArgument;
        }
        if (nextMode == 2u && openChannels < 3u) {
            if (outError) *outError = "3D surface dependency view requires at least 3 open Curves channels";
            return Status::InvalidArgument;
        }
    }

    std::array<u32, 3> nextAxes = state.axes;
    u32 prefCount = state.depAxisCount ? state.depAxisCount : 3u;
    if (req.hasAxes) {
        if (req.axes.empty() || req.axes.size() > 3u) {
            if (outError) *outError = "Choose distinct valid channel indices for axes";
            return Status::InvalidArgument;
        }
        for (size_t i = 0; i < req.axes.size(); ++i) {
            if (req.axes[i] >= openChannels) {
                if (outError) *outError = "Choose distinct valid channel indices for axes";
                return Status::InvalidArgument;
            }
            for (size_t j = 0; j < i; ++j) {
                if (req.axes[i] == req.axes[j]) {
                    if (outError) *outError = "Choose distinct valid channel indices for axes";
                    return Status::InvalidArgument;
                }
            }
        }
        if (nextMode == 1u && req.axes.size() != 2u) {
            if (outError) *outError = "2d mode requires exactly 2 distinct axes";
            return Status::InvalidArgument;
        }
        if (nextMode == 2u && req.axes.size() != 3u) {
            if (outError) *outError = "3d mode requires exactly 3 distinct axes";
            return Status::InvalidArgument;
        }
        prefCount = static_cast<u32>(req.axes.size());
        for (u32 i = 0; i < prefCount; ++i) nextAxes[i] = req.axes[i];
    }

    u32 depCount = 0u;
    if (nextOpen && nextMode != 0u) {
        u32 normalized[3]{0u, 1u, 2u};
        depCount = normalizeDepAxes(openChannels, nextMode, std::span<const u32>(nextAxes.data(), prefCount), normalized);
        for (u32 i = 0; i < depCount; ++i) nextAxes[i] = normalized[i];
    } else if (nextMode == 0u) {
        depCount = 0u;
    }

    if (req.cycleAxis) {
        const u32 slot = *req.cycleAxis;
        if (slot >= depCount) return Status::InvalidArgument;
        const u32 next = (nextAxes[slot] + 1u) % openChannels;
        for (u32 i = 0; i < depCount; ++i) {
            if (nextAxes[i] == next) {
                nextAxes[i] = nextAxes[slot];
                break;
            }
        }
        nextAxes[slot] = next;
    }

    const bool changed = (state.open != nextOpen) || (state.mode != nextMode) ||
                         (state.depAxisCount != depCount) || req.fit ||
                         (depCount > 0u && !std::equal(state.axes.begin(), state.axes.begin() + depCount, nextAxes.begin()));
    state.open = nextOpen;
    state.mode = nextMode;
    state.axes = nextAxes;
    state.depAxisCount = depCount;
    state.fit = req.fit;
    return changed ? Status::Ok : Status::NoOp;
}

bool validAxisKeys(std::span<const anim::AxisKey> keys) noexcept {
    double prev = -std::numeric_limits<double>::infinity();
    for (const auto& k : keys) {
        if (!std::isfinite(k.frame) || k.mode > 2u) return false;
        if (!(k.frame > prev)) return false;
        prev = k.frame;
    }
    return true;
}

bool readTimedTracks(std::span<const u8> bytes, u32 count, u32 nodeCount,
                     std::vector<TimedGraphAxisTrack>& tracks, std::vector<anim::AxisKey>& keyStorage) {
    struct Header { u32 node; u8 axis, kind; u16 pad; u32 keys, reserved; };
    static_assert(sizeof(Header) == 16);
    if (count > bytes.size() / sizeof(Header)) return false;
    const auto keyBytes = bytes.size() - count * sizeof(Header);
    if (keyBytes % sizeof(anim::AxisKey)) return false;
    tracks.resize(count);
    keyStorage.resize(keyBytes / sizeof(anim::AxisKey));
    auto remaining = std::span(keyStorage);
    for (auto& track : tracks) {
        Header header{};
        std::memcpy(&header, bytes.data(), sizeof(header));
        bytes = bytes.subspan(sizeof(header));
        if (header.node >= nodeCount || header.axis >= 9 || header.kind > 2 ||
            header.keys > remaining.size()) return false;
        auto keys = remaining.first(header.keys);
        if (!keys.empty()) std::memcpy(keys.data(), bytes.data(), keys.size_bytes());
        if (!validAxisKeys(keys)) return false;
        track = {header.node, header.axis, static_cast<anim::TrackKind>(header.kind), keys};
        remaining = remaining.subspan(keys.size());
        bytes = bytes.subspan(keys.size_bytes());
    }
    return bytes.empty();
}

f64 TimedGraphRequest::frameFromSeconds() const noexcept {
    return timeSecOrFrame * ((std::isfinite(fps) && fps > 0.0) ? fps : 60.0);
}

Status evaluateTimedGraph(const TimedGraphRequest& req,
                          TimedGraphResult& out,
                          std::string* outError) {
    out = {};
    const u32 nodeCount = static_cast<u32>(req.nodes.size());

    // Build TargetRow dependency graph (targetSlot carries TargetRow::object:
    // the object slot a Target aims at, TargetRow::unbound for an empty Target,
    // or TargetRow::none for ordinary owners).
    std::vector<TargetRow> rows(nodeCount);
    for (u32 i = 0; i < nodeCount; ++i) {
        const auto& nd = req.nodes[i];
        rows[i].parent = (nd.parent < nodeCount) ? nd.parent : TargetRow::none;
        rows[i].object = (nd.targetSlot < nodeCount || nd.targetSlot == TargetRow::unbound)
                             ? nd.targetSlot : TargetRow::none;
        rows[i].first  = TargetRow::none;
    }

    // Index tracks per node & PSR channel (0..8)
    struct NodeTracks {
        const TimedGraphAxisTrack* ch[9]{};
    };
    std::vector<NodeTracks> byNode(nodeCount);
    for (const auto& tr : req.tracks) {
        if (tr.nodeSlot >= nodeCount || tr.psrAxis >= 9u || tr.keys.empty()) continue;
        byNode[tr.nodeSlot].ch[tr.psrAxis] = &tr;
    }

    if (req.mode == TimedGraphMode::CameraLock) {
        if (req.cameraSlot >= nodeCount) {
            out.cameraOwned = false;
            return Status::Ok;
        }
        const u32 head = targetOrder(rows, req.cameraSlot);
        if (head == TargetRow::none) {
            out.cameraOwned = false;
            return Status::Ok;
        }
        for (u32 i = head; i != TargetRow::none; i = rows[i].incoming) {
            if (rows[i].object == TargetRow::none) continue;
            out.cameraDriverSlots.push_back(i);
            for (u32 ax = 0; ax < 9u; ++ax) {
                if (byNode[i].ch[ax] != nullptr) {
                    out.cameraOwned = true;
                }
            }
        }
        return Status::Ok;
    }

    const u32 owner = req.requestedSlots.empty() ? TargetRow::none : req.requestedSlots.front();
    std::vector<Mat4d> worlds(nodeCount);
    Mat4d ownerLocal;
    const auto sampleAxis = [](const TimedGraphAxisTrack& tr, f64 f) {
        constexpr f64 inf = std::numeric_limits<f64>::infinity();
        return anim::evalTrackAxis(tr.keys.data(), static_cast<u32>(tr.keys.size()), tr.kind, -inf, inf, 0.0, f);
    };
    auto evalSubsetAtFrame = [&](f64 frame, u32 head) -> Status {
        // Each dependency is written before its first read. Keep one workspace
        // through the sample, vertices, curve spans and integer tick pass.
        for (u32 i = head; i != TargetRow::none; i = rows[i].incoming) {
            if (rows[i].object == TargetRow::none) continue;
            const auto& nd = req.nodes[i];
            Mat4d local = nd.localMm;
            u16 psrMask = 0u;
            Vec3d pos{}, rot{}, scl{1.0, 1.0, 1.0};
            for (u32 ax = 0; ax < 9u; ++ax) {
                const auto* tr = byNode[i].ch[ax];
                if (!tr) continue;
                const f64 v = sampleAxis(*tr, frame);
                if (!std::isfinite(v)) {
                    if (outError) *outError = "Nonfinite sampled animation value";
                    return Status::Overflow;
                }
                psrMask |= static_cast<u16>(1u << ax);
                if (ax == 0u) pos.x = v;
                else if (ax == 1u) pos.y = v;
                else if (ax == 2u) pos.z = v;
                else if (ax == 3u) rot.x = v;
                else if (ax == 4u) rot.y = v;
                else if (ax == 5u) rot.z = v;
                else if (ax == 6u) scl.x = std::max(v, 1e-9);
                else if (ax == 7u) scl.y = std::max(v, 1e-9);
                else scl.z = std::max(v, 1e-9);
            }
            if (psrMask) {
                const Status st = applyPsrToLocalMm(local, psrMask, pos, rot, scl, local, outError);
                if (st != Status::Ok) return st;
            }
            if (i == owner) ownerLocal = local;
            Mat4d world = (rows[i].parent != TargetRow::none)
                ? Mat4d::mulAffine(worlds[rows[i].parent], local)
                : local;
            const bool isCam = (nd.flags & kGraphNodeCamera) != 0u;
            const bool hasGoal = (rows[i].first != TargetRow::none);
            if (isCam || hasGoal) {
                const Vec3d goalPos = hasGoal ? worlds[rows[i].first].translationVec() : Vec3d{};
                world = orientTargetWorldFrame(world, nd.pivotMm, hasGoal, goalPos, isCam);
            }
            if (!world.finite()) {
                if (outError) *outError = "Nonfinite sampled world transform";
                return Status::Overflow;
            }
            worlds[i] = world;
        }
        return Status::Ok;
    };

    if (req.mode == TimedGraphMode::SampleTransforms) {
        if (req.morphEditActive) {
            if (outError) *outError = "Physical transforms require the normal animation timeline";
            return Status::Busy;
        }
        const f64 frame = req.frameFromSeconds();
        if (!std::isfinite(req.timeSecOrFrame) || req.timeSecOrFrame < 0.0 ||
            !std::isfinite(frame) || frame > req.endFrame + 1e-9) {
            if (outError) *outError = "Physical sample time lies outside the native timeline";
            return Status::InvalidArgument;
        }
        if (req.requestedSlots.empty() || req.requestedSlots.size() > nodeCount) {
            if (outError) *outError = "Expected distinct existing owners with finite transforms";
            return Status::InvalidArgument;
        }
        std::unordered_set<u32> seen;
        seen.reserve(req.requestedSlots.size() * 2u + 1u);
        for (u32 slot : req.requestedSlots) {
            if (slot >= nodeCount || !seen.insert(slot).second) {
                if (outError) *outError = "Expected distinct existing owners with finite transforms";
                return Status::InvalidArgument;
            }
        }
        const u32 head = targetOrder(rows, req.requestedSlots);
        if (head == TargetRow::none) {
            if (outError) *outError = "Transform dependency cycle";
            return Status::InvalidArgument;
        }
        const Status st = evalSubsetAtFrame(frame, head);
        if (st != Status::Ok) return st;
        out.evaluatedFrame = frame;
        out.worldsMm.reserve(req.requestedSlots.size());
        for (u32 slot : req.requestedSlots) out.worldsMm.push_back(worlds[slot]);
        return Status::Ok;
    }

    if (req.requestedSlots.size() != 1u || owner >= nodeCount) {
        if (outError) *outError = "A timed frame requires a single owner slot";
        return Status::InvalidArgument;
    }
    if (req.morphEditActive) return Status::Ok;
    const bool controls = req.mode == TimedGraphMode::MotionPath;
    const bool author = req.mode == TimedGraphMode::AuthorFrame;
    std::vector<f64> posFrames;
    std::span<const f64> markers;
    if (!author) {
        if (req.markerFrames) markers = *req.markerFrames;
        else {
            // Merge up to three already-sorted, sparsely authored axes.
            size_t next[3]{};
            for (;;) {
                f64 f = std::numeric_limits<f64>::infinity();
                for (u32 a = 0; a < 3; ++a) {
                    const auto* tr = byNode[owner].ch[a];
                    if (tr && next[a] < tr->keys.size()) f = std::min(f, tr->keys[next[a]].frame);
                }
                if (!std::isfinite(f)) break;
                posFrames.push_back(f);
                for (u32 a = 0; a < 3; ++a) {
                    const auto* tr = byNode[owner].ch[a];
                    if (tr && next[a] < tr->keys.size() && tr->keys[next[a]].frame == f) ++next[a];
                }
            }
            if (posFrames.empty()) return Status::Ok;
            markers = posFrames;
        }
    }
    const u32 head = targetOrder(rows, req.requestedSlots);
    if (head == TargetRow::none) {
        if (outError) *outError = "Transform dependency cycle";
        return Status::InvalidArgument;
    }
    const auto evaluate = [&](f64 f) { return evalSubsetAtFrame(f, head); };
    const auto parent = [&] {
        return rows[owner].parent == TargetRow::none ? Mat4d::identity() : worlds[rows[owner].parent];
    };
    if (author) {
        if (!std::isfinite(req.timeSecOrFrame)) return Status::InvalidArgument;
        const auto status = evaluate(req.timeSecOrFrame);
        if (status != Status::Ok) return status;
        out.pose = AuthorPose{ownerLocal, parent(), worlds[owner]};
        return Status::Ok;
    }

    f64 first, last;
    if (req.markerFrames) {
        first = std::numeric_limits<f64>::infinity();
        last = -first;
        for (const auto& tr : req.tracks) {
            if (tr.nodeSlot >= nodeCount || rows[tr.nodeSlot].object == TargetRow::none || tr.keys.empty()) continue;
            first = std::min(first, tr.keys.front().frame);
            last = std::max(last, tr.keys.back().frame);
        }
        first = std::max(first, req.startFrame);
        if (!(first <= last) || !std::isfinite(last)) return Status::Ok;
    } else {
        first = markers.front();
        last = markers.back();
    }

    // Retain the authored position knots, including narrow moves of a
    // parent or Target between two long stationary sections of the child.
    std::vector<f64> changes;
    std::vector<const TimedGraphAxisTrack*> rotations;
    const bool perSpan = req.tickView && !markers.empty();
    if (perSpan && req.sampleCount) {
        changes.assign(markers.begin(), markers.end());
        for (const auto& tr : req.tracks) {
            if (tr.nodeSlot >= nodeCount || rows[tr.nodeSlot].object == TargetRow::none || tr.keys.empty()) continue;
            if (tr.psrAxis >= 3 && tr.psrAxis < 6 && tr.nodeSlot != owner)
                rotations.push_back(&tr);
            for (size_t i = 0; i < tr.keys.size(); ++i) {
                const auto frame = tr.keys[i].frame;
                if (frame > last && (!i || tr.keys[i - 1].frame >= last)) break;
                if (frame > first && frame < last) changes.push_back(frame);
                if (!i || frame <= first) continue;
                const auto h = anim::segmentHull(tr.keys.data(), static_cast<u32>(tr.keys.size()),
                                                 static_cast<u32>(i - 1), tr.kind);
                if (h.mode != anim::KeyMode::Soft) continue;
                f64 roots[2];
                const u32 n = anim::cubicExtrema(h.values, roots);
                for (u32 j = 0; j < n; ++j) {
                    const f64 t = anim::evalCubicScalar(0, h.t1, h.t2, 1, roots[j]);
                    const f64 f = std::lerp(h.first, h.last, t);
                    if (f > first && f < last) changes.push_back(f);
                }
            }
        }
        std::sort(changes.begin(), changes.end());
        changes.erase(std::unique(changes.begin(), changes.end()), changes.end());
    }
    // Uniform reports keep their exact requested cardinality.
    const u64 spans = changes.empty() ? 1 : changes.size() - 1;
    if (req.sampleCount && spans > (out.trajectorySamples.max_size() - 1) / req.sampleCount)
        return Status::Overflow;
    const u64 count = req.sampleCount ? spans * req.sampleCount + 1 : 0;
    const u64 bytes = count * sizeof(Vec3d) + markers.size() *
        (sizeof(TrajectoryKeySample) + (controls ? sizeof(Mat4d) : 0));
    auto budget = ExpansionBudget::forRequest(bytes);
    if (!budget.reserve(out.trajectorySamples, count) ||
        !budget.reserve(out.trajectoryKeys, markers.size()) ||
        (controls && !budget.reserve(out.keyParents, markers.size()))) return Status::Overflow;
    for (u64 i = 0; i < count; ++i) {
        const auto span = static_cast<size_t>(i / req.sampleCount);
        const auto f = i + 1 == count ? last :
            std::lerp(perSpan ? changes[span] : first, perSpan ? changes[span + 1] : last,
                      static_cast<f64>(i % req.sampleCount) / req.sampleCount);
        const auto st = evaluate(f);
        if (st != Status::Ok) return st;
        out.trajectorySamples.push_back(worlds[owner].translationVec());
    }

    for (f64 kf : markers) {
        const Status st = evaluate(kf);
        if (st != Status::Ok) return st;
        TrajectoryKeySample ks{};
        ks.frame    = kf;
        ks.localPos = ownerLocal.translationVec();
        if (controls) out.keyParents.push_back(parent());
        ks.worldPos = worlds[owner].translationVec();
        for (u32 ax = 0; ax < 3u; ++ax) {
            const auto* tr = byNode[owner].ch[ax];
            if (!tr) continue;
            auto it = std::lower_bound(tr->keys.begin(), tr->keys.end(), kf,
                                       [](const anim::AxisKey& k, f64 f) { return k.frame < f; });
            if (it != tr->keys.end() && it->frame == kf) {
                const size_t ki = static_cast<size_t>(it - tr->keys.begin());
                anim::CurveHandles handles;
                anim::curveHandles(tr->keys.data(), static_cast<u32>(tr->keys.size()), static_cast<u32>(ki), {}, handles);
                const f64 inDv = handles.in.value;
                const f64 outDv = handles.out.value;
                if (ax == 0u) { ks.inVec.x = inDv; ks.outVec.x = outDv; }
                else if (ax == 1u) { ks.inVec.y = inDv; ks.outVec.y = outDv; }
                else { ks.inVec.z = inDv; ks.outVec.z = outDv; }
            }
        }
        out.trajectoryKeys.push_back(ks);
    }

    if (req.tickView && req.sampleCount) {
        // Split at driver keys, including animated parents and Targets. Large
        // constant or clipped ranges cost work proportional to visible motion,
        // without a timeline-length cutoff or loss of an isolated short move.
        const auto& view = *req.tickView;
        const f64 start = std::ceil(std::max(req.startFrame, first));
        const f64 end = std::floor(std::min(req.endFrame, last));
        const auto turns = [&](f64 left, f64 right) {
            // Rotation is monotone between the split points above. Coincident
            // pixels can still conceal whole revolutions of a parent.
            f64 degrees = 0.0;
            for (const auto* tr : rotations) {
                degrees += std::abs(sampleAxis(*tr, right) - sampleAxis(*tr, left));
                if (degrees >= 90.0) return true;
            }
            return false;
        };
        struct Tick {
            Vec3d pixelFrame{};
            Vec2d cell{};
            u8 clip = 0;
        };
        auto tickAt = [&](f64 f, Tick& tick) {
            const auto st = evaluate(f);
            if (st != Status::Ok) return st;
            Vec2d p{};
            if (!view.project(worlds[owner].translationVec(), p) || !std::isfinite(p.x) || !std::isfinite(p.y))
                tick.clip = 16;
            else {
                tick.clip = (p.x < 0 ? 1 : p.x > view.width ? 2 : 0) | (p.y < 0 ? 4 : p.y > view.height ? 8 : 0);
                tick.cell = {std::floor(p.x + .5), std::floor(p.y + .5)};
            }
            tick.pixelFrame = {p.x, p.y, f};
            return Status::Ok;
        };
        std::set<std::pair<f64, f64>> painted;
        const auto emit = [&](const Tick& t) {
            if (t.clip || !painted.emplace(t.cell.x, t.cell.y).second) return Status::Ok;
            if (!budget.grow(out.ticks, out.ticks.size() + 1u)) return Status::Overflow;
            out.ticks.push_back(t.pixelFrame);
            return Status::Ok;
        };
        const auto coincident = [](const Tick& a, const Tick& b) {
            if (a.clip || b.clip) return a.clip == b.clip;
            return a.cell.x == b.cell.x && a.cell.y == b.cell.y;
        };
        // Emit left to right, keeping the earliest integer at each pixel as
        // before. Do not treat a midpoint on the chord as proof of flatness.
        auto visit = [&](auto& self, const Tick& a, const Tick& b) -> Status {
            const f64 lo = a.pixelFrame.z, hi = b.pixelFrame.z;
            const f64 m = std::floor(std::midpoint(lo, hi));
            if (!(m > lo && m < hi)) return emit(b);
            Tick middle;
            auto st = tickAt(m, middle);
            if (st != Status::Ok) return st;
            if (coincident(a, b) && coincident(a, middle)) {
                Tick left, right;
                st = tickAt(std::floor(std::midpoint(lo, m)), left);
                if (st != Status::Ok) return st;
                st = tickAt(std::ceil(std::midpoint(m, hi)), right);
                if (st != Status::Ok) return st;
                if (coincident(a, left) && coincident(a, right) && !turns(lo, hi)) return Status::Ok;
            }
            st = self(self, a, middle);
            return st == Status::Ok ? self(self, middle, b) : st;
        };
        if (!changes.empty() && start <= end) {
            Tick previous;
            auto st = tickAt(start, previous);
            if (st != Status::Ok) return st;
            st = emit(previous);
            if (st != Status::Ok) return st;
            for (size_t i = 1; i < changes.size(); ++i) {
                const f64 from = std::max(start, changes[i - 1]), to = std::min(end, changes[i]);
                if (!(to > from)) continue;
                for (u64 j = 1; j <= req.sampleCount; ++j) {
                    const f64 f = std::floor(std::lerp(from, to, static_cast<f64>(j) / req.sampleCount));
                    if (f <= previous.pixelFrame.z) continue;
                    Tick t;
                    st = tickAt(f, t);
                    if (st != Status::Ok) return st;
                    st = visit(visit, previous, t);
                    if (st != Status::Ok) return st;
                    previous = t;
                }
            }
        }
    }
    if (req.hasSampleFrame && std::isfinite(req.timeSecOrFrame)) {
        const Status st = evaluate(req.timeSecOrFrame);
        if (st != Status::Ok) return st;
        out.hasSample = true;
        out.evaluatedFrame = req.timeSecOrFrame;
        out.sampleLocal = ownerLocal.translationVec();
        out.sampleWorld = worlds[owner].translationVec();
    }
    return Status::Ok;
}

} // namespace frame::editor::anim_edit

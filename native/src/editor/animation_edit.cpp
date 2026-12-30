#include "editor/animation_edit.hpp"

#include "core/pure_math.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_set>

namespace frame::editor::anim_edit {

namespace {

inline bool finiteMat4(const Mat4d& m) noexcept {
    for (f64 v : m.m) {
        if (!std::isfinite(v)) return false;
    }
    return true;
}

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

inline f64 evalAxisHandleDv(std::span<const anim::AxisKey> keys, size_t idx, bool isOut) noexcept {
    if (idx >= keys.size()) return 0.0;
    const auto& k = keys[idx];
    const auto mode = static_cast<anim::KeyMode>(k.mode);
    if (mode == anim::KeyMode::Hard || (mode == anim::KeyMode::Step && isOut)) return 0.0;
    const ptrdiff_t seg = isOut ? static_cast<ptrdiff_t>(idx) : (static_cast<ptrdiff_t>(idx) - 1);
    if (seg >= 0 && static_cast<size_t>(seg) + 1u < keys.size()) {
        f64 p[8]{};
        if (anim::segmentControl(keys.data(), static_cast<u32>(keys.size()), static_cast<u32>(seg), p)) {
            return isOut ? (p[3] - k.value) : (p[5] - k.value);
        }
    }
    return handleDv(k, isOut);
}

inline void appendU8(std::vector<u8>& dst, u8 v) { dst.push_back(v); }
inline void appendU32(std::vector<u8>& dst, u32 v) {
    u8 b[4];
    std::memcpy(b, &v, 4);
    dst.insert(dst.end(), b, b + 4);
}
inline void appendF64(std::vector<u8>& dst, f64 v) {
    u8 b[8];
    std::memcpy(b, &v, 8);
    dst.insert(dst.end(), b, b + 8);
}

struct BinReader {
    const u8* p = nullptr;
    size_t len = 0;
    size_t pos = 0;
    bool can(size_t n) const noexcept { return n <= len - pos; }
    bool u8v(u8& v) noexcept { if (!can(1)) return false; v = p[pos++]; return true; }
    bool u32v(u32& v) noexcept { if (!can(4)) return false; std::memcpy(&v, p + pos, 4); pos += 4; return true; }
    bool f64v(f64& v) noexcept { if (!can(8)) return false; std::memcpy(&v, p + pos, 8); pos += 8; return true; }
    bool bytes(void* dst, size_t n) noexcept {
        if (!can(n)) return false;
        if (n) std::memcpy(dst, p + pos, n);
        pos += n;
        return true;
    }
};

} // namespace

bool isExactFrame(f64 frame) noexcept {
    return std::isfinite(frame) && frame >= 0.0 && frame <= kMaxExactFrame && std::floor(frame) == frame;
}

Status applyPsrToLocalMm(const Mat4d& localMm,
                         u16 psrMask,
                         Vec3d posMm,
                         Vec3d rotDeg,
                         Vec3d scl,
                         Mat4d& outMm,
                         std::string* outError) noexcept {
    if (!finiteMat4(localMm)) {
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

    if (!finiteMat4(result)) {
        if (outError) *outError = "Animated transform overflows finite range";
        return Status::Overflow;
    }
    outMm = result;
    return Status::Ok;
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
    clock.flags &= ~(kClockPlaying | kClockWrappedLoop | kClockSteppedFrame);
    clock.accumSec = 0.0;
    if (targetFrame > clock.endFrame && (clock.flags & kClockMorphEdit) == 0u) {
        clock.endFrame = targetFrame;
    }
    clock.currentFrame = targetFrame;
    // Manual seek without integration: reset physics at frame 0 (outside Morph Edit), never step on frame > 0.
    outPhys = ((clock.flags & kClockMorphEdit) == 0u && targetFrame == 0.0)
        ? PhysicsClockAction::ResetAtZero : PhysicsClockAction::None;
    return Status::Ok;
}

bool advancePlaybackStep(TimelineClock& clock,
                         f64 dtSec,
                         PhysicsClockAction& outPhys) noexcept {
    outPhys = PhysicsClockAction::None;
    clock.flags &= ~(kClockWrappedLoop | kClockSteppedFrame);
    if ((clock.flags & kClockPlaying) == 0u || !std::isfinite(dtSec) || dtSec <= 0.0) return false;
    const f64 fps = (std::isfinite(clock.fps) && clock.fps > 0.0) ? clock.fps : 60.0;
    const f64 stepSec = 1.0 / fps;
    clock.accumSec += std::min(dtSec, 0.25);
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
    const f64 next = clock.currentFrame + 1.0;
    if (next > endF) {
        // Reach a fractional terminal frame once before wrapping or stopping.
        if (clock.currentFrame < endF) {
            clock.currentFrame = endF;
            clock.flags |= kClockSteppedFrame;
            outPhys = morphEdit ? PhysicsClockAction::None : PhysicsClockAction::StepOne;
            return true;
        }
        if ((clock.flags & kClockLoop) != 0u) {
            clock.currentFrame = clock.startFrame;
            clock.flags |= (kClockWrappedLoop | kClockSteppedFrame);
            outPhys = morphEdit ? PhysicsClockAction::None
                                : (clock.startFrame == 0.0 ? PhysicsClockAction::ResetAtZero
                                                           : PhysicsClockAction::StepOne);
            return true;
        }
        clock.currentFrame = endF;
        clock.flags &= ~kClockPlaying;
        clock.accumSec = 0.0;
        return false;
    }
    clock.currentFrame = next;
    clock.flags |= kClockSteppedFrame;
    outPhys = morphEdit ? PhysicsClockAction::None : PhysicsClockAction::StepOne;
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
        if (!finiteMat4(world)) {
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

    auto evalSubsetAtFrame = [&](f64 frame,
                                 const std::vector<TargetRow>& baseRows,
                                 u32 head,
                                 std::vector<Mat4d>& worldOut) -> Status {
        worldOut.assign(nodeCount, Mat4d::identity());
        for (u32 i = head; i != TargetRow::none; i = baseRows[i].incoming) {
            if (baseRows[i].object == TargetRow::none) continue;
            const auto& nd = req.nodes[i];
            Mat4d local = nd.localMm;
            u16 psrMask = 0u;
            Vec3d pos{}, rot{}, scl{1.0, 1.0, 1.0};
            for (u32 ax = 0; ax < 9u; ++ax) {
                const auto* tr = byNode[i].ch[ax];
                if (!tr) continue;
                const f64 v = anim::evalTrackAxis(tr->keys.data(), static_cast<u32>(tr->keys.size()),
                                                  tr->kind, -1e308, 1e308, 0.0, frame);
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
            Mat4d world = (baseRows[i].parent != TargetRow::none)
                ? Mat4d::mulAffine(worldOut[baseRows[i].parent], local)
                : local;
            const bool isCam = (nd.flags & kGraphNodeCamera) != 0u;
            const bool hasGoal = (baseRows[i].first != TargetRow::none);
            if (isCam || hasGoal) {
                const Vec3d goalPos = hasGoal ? worldOut[baseRows[i].first].translationVec() : Vec3d{};
                world = orientTargetWorldFrame(world, nd.pivotMm, hasGoal, goalPos, isCam);
            }
            if (!finiteMat4(world)) {
                if (outError) *outError = "Nonfinite sampled world transform";
                return Status::Overflow;
            }
            worldOut[i] = world;
        }
        return Status::Ok;
    };

    if (req.mode == TimedGraphMode::SampleTransforms) {
        if (req.morphEditActive) {
            if (outError) *outError = "Physical transforms require the normal animation timeline";
            return Status::Busy;
        }
        const f64 fps = (std::isfinite(req.fps) && req.fps > 0.0) ? req.fps : 60.0;
        const f64 frame = req.timeSecOrFrame * fps;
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
        std::vector<Mat4d> worlds;
        const Status st = evalSubsetAtFrame(frame, rows, head, worlds);
        if (st != Status::Ok) return st;
        out.evaluatedFrame = frame;
        out.worldsMm.reserve(req.requestedSlots.size());
        for (u32 slot : req.requestedSlots) out.worldsMm.push_back(worlds[slot]);
        return Status::Ok;
    }

    // Mode 1: Trajectory (position-only keys on requestedSlots[0])
    if (req.requestedSlots.size() != 1u || req.requestedSlots[0] >= nodeCount) {
        if (outError) *outError = "Trajectory requires a valid owner slot";
        return Status::InvalidArgument;
    }
    const u32 owner = req.requestedSlots[0];
    if (req.morphEditActive) return Status::Ok; // Empty trajectory while in Morph Edit mode

    // Collect distinct sorted position key frames on owner ONLY (matching PWA motionInfo).
    std::vector<f64> posFrames;
    for (u32 ax = 0; ax < 3u; ++ax) {
        const auto* tr = byNode[owner].ch[ax];
        if (!tr) continue;
        for (const auto& k : tr->keys) {
            if (std::isfinite(k.frame)) posFrames.push_back(k.frame);
        }
    }
    if (posFrames.empty()) return Status::Ok;
    std::sort(posFrames.begin(), posFrames.end());
    posFrames.erase(std::unique(posFrames.begin(), posFrames.end()), posFrames.end());

    const u32 head = targetOrder(rows, req.requestedSlots);
    if (head == TargetRow::none) {
        if (outError) *outError = "Transform dependency cycle";
        return Status::InvalidArgument;
    }

    auto evalLocalPos = [&](f64 f) -> Vec3d {
        Vec3d p = req.nodes[owner].localMm.translationVec();
        for (u32 ax = 0; ax < 3u; ++ax) {
            const auto* tr = byNode[owner].ch[ax];
            if (!tr) continue;
            const f64 v = anim::evalTrackAxis(tr->keys.data(), static_cast<u32>(tr->keys.size()),
                                              tr->kind, -1e308, 1e308,
                                              ax == 0u ? p.x : (ax == 1u ? p.y : p.z), f);
            if (ax == 0u) p.x = v; else if (ax == 1u) p.y = v; else p.z = v;
        }
        return p;
    };

    std::vector<Mat4d> worlds;
    const f64 f0 = posFrames.front();
    const f64 f1 = posFrames.back();
    const u32 nSamples = std::clamp(req.sampleCount, 8u, 256u);
    out.trajectorySamples.reserve(nSamples + 1u);
    for (u32 i = 0; i <= nSamples; ++i) {
        const f64 f = (f1 > f0) ? std::lerp(f0, f1, static_cast<f64>(i) / static_cast<f64>(nSamples)) : f0;
        const Status st = evalSubsetAtFrame(f, rows, head, worlds);
        if (st != Status::Ok) return st;
        out.trajectorySamples.push_back(worlds[owner].translationVec());
    }

    out.trajectoryKeys.reserve(posFrames.size());
    for (f64 kf : posFrames) {
        const Status st = evalSubsetAtFrame(kf, rows, head, worlds);
        if (st != Status::Ok) return st;
        TrajectoryKeySample ks{};
        ks.frame    = kf;
        ks.localPos = evalLocalPos(kf);
        ks.worldPos = worlds[owner].translationVec();
        for (u32 ax = 0; ax < 3u; ++ax) {
            const auto* tr = byNode[owner].ch[ax];
            if (!tr) continue;
            auto it = std::lower_bound(tr->keys.begin(), tr->keys.end(), kf,
                                       [](const anim::AxisKey& k, f64 f) { return k.frame < f; });
            if (it != tr->keys.end() && it->frame == kf) {
                const size_t ki = static_cast<size_t>(it - tr->keys.begin());
                const f64 inDv = evalAxisHandleDv(tr->keys, ki, false);
                const f64 outDv = evalAxisHandleDv(tr->keys, ki, true);
                if (ax == 0u) { ks.inVec.x = inDv; ks.outVec.x = outDv; }
                else if (ax == 1u) { ks.inVec.y = inDv; ks.outVec.y = outDv; }
                else { ks.inVec.z = inDv; ks.outVec.z = outDv; }
            }
        }
        out.trajectoryKeys.push_back(ks);
    }

    if (req.hasSampleFrame && std::isfinite(req.timeSecOrFrame)) {
        const Status st = evalSubsetAtFrame(req.timeSecOrFrame, rows, head, worlds);
        if (st != Status::Ok) return st;
        out.hasSample = true;
        out.evaluatedFrame = req.timeSecOrFrame;
        out.sampleLocal = evalLocalPos(req.timeSecOrFrame);
        out.sampleWorld = worlds[owner].translationVec();
    }
    return Status::Ok;
}

u64 AnimationBatch::heapBytes() const noexcept {
    u64 bytes = sizeof(AnimationBatch) + tracks.capacity() * sizeof(AnimationTrackDelta);
    for (const auto& t : tracks) {
        bytes += t.path.capacity() + 1u;
        for (int a = 0; a < 3; ++a) {
            bytes += (t.beforeKeys[a].capacity() + t.afterKeys[a].capacity()) * sizeof(anim::AxisKey);
        }
    }
    return bytes;
}

bool encodeAnimationBatch(const AnimationBatch& batch, std::vector<u8>& out) {
    out.clear();
    if (!std::isfinite(batch.beforeEndFrame) || !std::isfinite(batch.afterEndFrame)) return false;
    out.reserve(32u + batch.tracks.size() * 64u);
    appendU32(out, kAnimBatchMagic);
    appendU32(out, static_cast<u32>(batch.tracks.size()));
    appendF64(out, batch.beforeEndFrame);
    appendF64(out, batch.afterEndFrame);
    for (const auto& tr : batch.tracks) {
        if (tr.dims < 1u || tr.dims > 3u) return false;
        u8 guidBytes[16]{};
        tr.owner.toWireBytes(guidBytes);
        out.insert(out.end(), guidBytes, guidBytes + 16);
        appendU8(out, tr.domain);
        appendU8(out, tr.dims);
        appendU8(out, tr.trackKind);
        appendU8(out, 0u);
        appendU32(out, static_cast<u32>(tr.path.size()));
        out.insert(out.end(), reinterpret_cast<const u8*>(tr.path.data()),
                   reinterpret_cast<const u8*>(tr.path.data()) + tr.path.size());
        for (int a = 0; a < 3; ++a) appendU32(out, static_cast<u32>(tr.beforeKeys[a].size()));
        for (int a = 0; a < 3; ++a) appendU32(out, static_cast<u32>(tr.afterKeys[a].size()));
        for (int a = 0; a < 3; ++a) {
            if (!tr.beforeKeys[a].empty()) {
                const auto* raw = reinterpret_cast<const u8*>(tr.beforeKeys[a].data());
                out.insert(out.end(), raw, raw + tr.beforeKeys[a].size() * sizeof(anim::AxisKey));
            }
            if (!tr.afterKeys[a].empty()) {
                const auto* raw = reinterpret_cast<const u8*>(tr.afterKeys[a].data());
                out.insert(out.end(), raw, raw + tr.afterKeys[a].size() * sizeof(anim::AxisKey));
            }
        }
    }
    return true;
}

bool decodeAnimationBatch(std::span<const u8> bytes, AnimationBatch& out, std::string* outError) {
    out = {};
    BinReader r{bytes.data(), bytes.size(), 0u};
    u32 magic = 0u, trackCount = 0u;
    if (!r.u32v(magic) || magic != kAnimBatchMagic ||
        !r.u32v(trackCount) || !r.f64v(out.beforeEndFrame) || !r.f64v(out.afterEndFrame) ||
        !std::isfinite(out.beforeEndFrame) || !std::isfinite(out.afterEndFrame)) {
        if (outError) *outError = "Malformed FAB1 animation batch header";
        return false;
    }
    if (static_cast<u64>(trackCount) * 48ull > r.len - r.pos) {
        if (outError) *outError = "Truncated FAB1 animation batch";
        return false;
    }
    out.tracks.reserve(trackCount);
    for (u32 ti = 0; ti < trackCount; ++ti) {
        AnimationTrackDelta tr{};
        u8 guidBytes[16]{};
        u8 pad = 0u;
        u32 pathLen = 0u;
        if (!r.bytes(guidBytes, 16) || !r.u8v(tr.domain) || !r.u8v(tr.dims) ||
            !r.u8v(tr.trackKind) || !r.u8v(pad) || !r.u32v(pathLen) ||
            tr.dims < 1u || tr.dims > 3u || !r.can(pathLen)) {
            if (outError) *outError = "Malformed FAB1 track entry";
            return false;
        }
        tr.owner = Guid128::fromWireBytes(guidBytes);
        tr.path.resize(pathLen);
        if (pathLen) r.bytes(tr.path.data(), pathLen);
        u32 bCnt[3]{}, aCnt[3]{};
        for (int a = 0; a < 3; ++a) if (!r.u32v(bCnt[a])) { if (outError) *outError = "Truncated FAB1 counts"; return false; }
        for (int a = 0; a < 3; ++a) if (!r.u32v(aCnt[a])) { if (outError) *outError = "Truncated FAB1 counts"; return false; }
        u64 totalKeys = 0ull;
        for (int a = 0; a < 3; ++a) totalKeys += static_cast<u64>(bCnt[a]) + static_cast<u64>(aCnt[a]);
        if (totalKeys > (r.len - r.pos) / sizeof(anim::AxisKey)) {
            if (outError) *outError = "Truncated FAB1 key payload";
            return false;
        }
        for (int a = 0; a < 3; ++a) {
            tr.beforeKeys[a].resize(bCnt[a]);
            if (bCnt[a]) r.bytes(tr.beforeKeys[a].data(), bCnt[a] * sizeof(anim::AxisKey));
            tr.afterKeys[a].resize(aCnt[a]);
            if (aCnt[a]) r.bytes(tr.afterKeys[a].data(), aCnt[a] * sizeof(anim::AxisKey));
        }
        out.tracks.push_back(std::move(tr));
    }
    if (r.pos != r.len) {
        if (outError) *outError = "Trailing bytes in FAB1 animation batch";
        return false;
    }
    return true;
}

} // namespace frame::editor::anim_edit

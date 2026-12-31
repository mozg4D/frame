#include "editor/transform_edit.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <numeric>
#include <unordered_map>
#include <unordered_set>

namespace frame::editor::transform {

namespace {

inline constexpr f64 kPi       = 3.14159265358979323846264338327950288;
inline constexpr f64 kDegToRad = kPi / 180.0;
inline constexpr f64 kRadToDeg = 180.0 / kPi;
inline constexpr f64 kScaleFloorFactor = 1.0 / 1048576.0; // 2^-20
inline constexpr PackedFrame kIdentityPacked{1,0,0, 0,1,0, 0,0,1, 0,0,0};

bool vecFinite(Vec3d v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool packedFinite(const PackedFrame& p) noexcept {
    for (f64 v : p) {
        if (!std::isfinite(v)) return false;
    }
    return true;
}

bool matFinite(const Mat4d& m) noexcept {
    for (int i = 0; i < 16; ++i) {
        if (!std::isfinite(m.m[i])) return false;
    }
    return true;
}

Mat4d unpackChecked(const PackedFrame& p) noexcept {
    return Mat4d::unpackAffine(p.data());
}

Mat4d linearOnly(const Mat4d& m) noexcept {
    Mat4d out = m;
    out.m[12] = 0.0;
    out.m[13] = 0.0;
    out.m[14] = 0.0;
    return out;
}

Mat4d transpose3x3(const Mat4d& m) noexcept {
    Mat4d out{};
    out.m[0] = m.m[0]; out.m[1] = m.m[4]; out.m[2]  = m.m[8];
    out.m[4] = m.m[1]; out.m[5] = m.m[5]; out.m[6]  = m.m[9];
    out.m[8] = m.m[2]; out.m[9] = m.m[6]; out.m[10] = m.m[10];
    return out;
}

Vec3d colVec(const Mat4d& m, u32 axis) noexcept {
    return {m.m[axis * 4], m.m[axis * 4 + 1], m.m[axis * 4 + 2]};
}

bool isExactIdentity(const PackedFrame& p) noexcept {
    return p == kIdentityPacked;
}

bool isExactIdentityMat(const Mat4d& m) noexcept {
    return m.packedAffine() == kIdentityPacked;
}

Mat4d makeAxisStretchMatrix(Vec3d axisDir, f64 factor, Vec3d pivot) noexcept {
    return Mat4d::applyStretchAbout(Mat4d::identity(), axisDir, factor, pivot);
}

void appendU32(std::vector<u8>& out, u32 v) {
    const size_t at = out.size();
    out.resize(at + sizeof(u32));
    std::memcpy(out.data() + at, &v, sizeof(u32));
}

bool readU32(std::span<const u8> bytes, size_t& cursor, u32& v) noexcept {
    if (cursor > bytes.size() || bytes.size() - cursor < sizeof(u32)) return false;
    std::memcpy(&v, bytes.data() + cursor, sizeof(u32));
    cursor += sizeof(u32);
    return true;
}

void appendPacked(std::vector<u8>& out, const PackedFrame& p) {
    const size_t at = out.size();
    out.resize(at + sizeof(PackedFrame));
    std::memcpy(out.data() + at, p.data(), sizeof(PackedFrame));
}

bool readPacked(std::span<const u8> bytes, size_t& cursor, PackedFrame& p) noexcept {
    if (cursor > bytes.size() || bytes.size() - cursor < sizeof(PackedFrame)) return false;
    std::memcpy(p.data(), bytes.data() + cursor, sizeof(PackedFrame));
    cursor += sizeof(PackedFrame);
    return true;
}

bool isExactIdentitySceneFrame(const SceneFrame& f) noexcept {
    return f.metreAxes() == 0u && f.rawValues() == kIdentityPacked;
}

} // namespace

// =============================================================================
// Scale Floor, Display-Zero & Core Affine Wrappers
// =============================================================================

f64 minimumScaleSize(f64 restMaxAbs, f64 worldSpanMax) noexcept {
    const f64 r = (std::isfinite(restMaxAbs) && restMaxAbs > 0.0) ? restMaxAbs : 0.0;
    const f64 w = (std::isfinite(worldSpanMax) && worldSpanMax > 0.0) ? worldSpanMax : 0.0;
    return std::max(std::numeric_limits<f64>::denorm_min(), std::max(r, w) * kScaleFloorFactor);
}

f64 clampNumericScaleTarget(f64 currentSize, f64 requestedSize, f64 minFloor) noexcept {
    if (!std::isfinite(currentSize) || !std::isfinite(requestedSize) || !std::isfinite(minFloor)) return 0.0;
    if (!(currentSize > 0.0)) return 0.0;
    const f64 floor = std::min(currentSize, std::max(minFloor, std::numeric_limits<f64>::denorm_min()));
    return std::max(floor, requestedSize);
}

Status validateApplyScaleAxis(f64 currentSize, f64 requestedSize, f64 minFloor, f64& outFactor) noexcept {
    outFactor = 1.0;
    if (!std::isfinite(currentSize) || currentSize < 0.0 ||
        !std::isfinite(requestedSize) || requestedSize < 0.0 ||
        !std::isfinite(minFloor) || minFloor < 0.0) {
        return Status::InvalidInput;
    }
    if (currentSize > 0.0) {
        const f64 floor = std::min(currentSize, std::max(minFloor, std::numeric_limits<f64>::denorm_min()));
        if (requestedSize < floor) return Status::BelowMinimumScale;
        const f64 f = requestedSize / currentSize;
        if (!std::isfinite(f)) return Status::Overflow;
        if (!(f > 0.0)) return Status::BelowMinimumScale;
        outFactor = f;
        return Status::Ok;
    }
    if (requestedSize != 0.0) return Status::ZeroThickness;
    outFactor = 1.0;
    return Status::Ok;
}

f64 coordDisplayZeroTolerance(Channel channel, Vec3d positionMm, Vec3d sizeMm) noexcept {
    if (channel == Channel::Rotation) {
        const f64 vals[1] = {360.0};
        return frame::numericRoundoffTolerance(vals);
    }
    if (channel == Channel::Size) {
        const f64 vals[3] = {sizeMm.x, sizeMm.y, sizeMm.z};
        return frame::numericRoundoffTolerance(vals);
    }
    const f64 vals[6] = {positionMm.x, positionMm.y, positionMm.z, sizeMm.x, sizeMm.y, sizeMm.z};
    return frame::numericRoundoffTolerance(vals);
}

f64 clampDisplayZeroValue(f64 value, f64 tolerance) noexcept {
    if (!std::isfinite(value)) return value;
    const f64 tol = (std::isfinite(tolerance) && tolerance > 0.0) ? tolerance : 0.0;
    if (std::abs(value) <= tol) return 0.0;
    return value == 0.0 ? 0.0 : value;
}

Mat4d rigidFrame(const Mat4d& a) noexcept { return Mat4d::rigidFrame(a); }
Vec3d extractEulerXYZ(const Mat4d& a) noexcept { return Mat4d::extractEulerXYZ(a); }
Mat4d fromEulerXYZ(Vec3d eulerXYZ) noexcept { return Mat4d::fromEulerXYZ(eulerXYZ); }
Mat4d applyStretchAbout(const Mat4d& m, Vec3d axisDir, f64 factor, Vec3d pivot) noexcept {
    return Mat4d::applyStretchAbout(m, axisDir, factor, pivot);
}
Mat4d applyUniformScaleAbout(const Mat4d& m, f64 factor, Vec3d pivot) noexcept {
    return Mat4d::applyUniformScaleAbout(m, factor, pivot);
}
bool tryInverseAffine(const Mat4d& a, Mat4d& result) noexcept {
    return Mat4d::tryInverseAffine(a, result);
}

// =============================================================================
// Coordinate Pose, Numeric Delta & Transform Apply
// =============================================================================

Status computeCoordPose(const CoordPoseRequest& req, CoordPose& out) noexcept {
    if ((req.flags & ~kPoseAllowedFlags) != 0u || req.pad != 0u) return Status::InvalidInput;
    const bool singleRoot = (req.flags & kPoseSingleRoot) != 0u;
    const bool worldSpace = (req.flags & kPoseWorldSpace) != 0u;
    const bool hasExplicit = (req.flags & kPoseHasExplicitFrame) != 0u;
    const bool hasOcc = (req.flags & kPoseHasOccurrence) != 0u;
    const bool hasRef = (req.flags & kPoseHasRefWorld) != 0u;
    const bool hasLeadOrient = (req.flags & kPoseHasLeadOrientation) != 0u;

    Mat4d sel = Mat4d::identity();
    if (hasExplicit) {
        if (!packedFinite(req.explicitFrame)) return Status::InvalidInput;
        sel = unpackChecked(req.explicitFrame);
    } else if (singleRoot) {
        if (!packedFinite(req.leadWorld) || !packedFinite(req.leadPivot)) return Status::InvalidInput;
        sel = Mat4d::mulAffine(unpackChecked(req.leadWorld), unpackChecked(req.leadPivot));
        if (hasOcc) {
            if (!packedFinite(req.occurrence)) return Status::InvalidInput;
            sel = Mat4d::mulAffine(unpackChecked(req.occurrence), sel);
        }
    } else {
        if (!vecFinite(req.boundsCenterMm)) return Status::InvalidInput;
        if (!worldSpace && hasLeadOrient) {
            if (!packedFinite(req.leadWorld)) return Status::InvalidInput;
            sel = Mat4d::polarDecomposeBasis(unpackChecked(req.leadWorld));
            sel.m[12] = req.boundsCenterMm.x;
            sel.m[13] = req.boundsCenterMm.y;
            sel.m[14] = req.boundsCenterMm.z;
        } else {
            sel = Mat4d::translation(req.boundsCenterMm);
        }
    }
    if (!matFinite(sel)) return Status::Overflow;

    Mat4d ref = Mat4d::identity();
    if (!worldSpace && hasRef) {
        if (!packedFinite(req.refWorld)) return Status::InvalidInput;
        ref = Mat4d::rigidFrame(unpackChecked(req.refWorld));
    }
    if (!matFinite(ref)) return Status::Overflow;

    // ref is orthonormal rigid; compute inv(ref) * sel directly to avoid 2^54 mm cancellation
    // and spurious SingularFrame at extreme translations.
    const Mat4d refRT = transpose3x3(linearOnly(ref));
    Mat4d rel = Mat4d::mulAffine(refRT, linearOnly(sel));
    const Vec3d diffT = sel.translationVec() - ref.translationVec();
    if (!vecFinite(diffT)) return Status::Overflow;
    const Vec3d relT = refRT.transformVector(diffT);
    rel.m[12] = relT.x; rel.m[13] = relT.y; rel.m[14] = relT.z;
    if (!matFinite(rel)) return Status::Overflow;

    const Mat4d basis = worldSpace ? Mat4d::identity() : Mat4d::rigidFrame(sel);
    const Vec3d eulerRad = Mat4d::extractEulerXYZ(rel);

    out.selectionFrame = sel.packedAffine();
    out.referenceFrame = ref.packedAffine();
    out.basis          = basis.packedAffine();
    out.positionMm     = relT;
    out.rotationDeg    = {eulerRad.x * kRadToDeg, eulerRad.y * kRadToDeg, eulerRad.z * kRadToDeg};
    if (!vecFinite(out.positionMm) || !vecFinite(out.rotationDeg)) return Status::Overflow;
    return Status::Ok;
}

Status buildTransformDelta(const TransformDeltaRequest& req, bool apply, WorldDelta& out) noexcept {
    if (apply) return buildTransformApplyDelta(req.pose, req.currentSizeMm, req.spec, out);
    if (req.channel > static_cast<u32>(Channel::Size)) return Status::InvalidInput;
    return buildNumericDelta(req.pose, req.currentSizeMm, req.spec.minScaleFloorMm,
                             static_cast<Channel>(req.channel), req.axis, req.value,
                             (req.spec.flags & kApplyEditPivot) != 0u,
                             (req.spec.flags & kApplyStrictSize) != 0u, out);
}

Status buildNumericDelta(const CoordPose& pose, Vec3d currentSizeMm, f64 minScaleFloorMm,
                         Channel channel, u32 axis, f64 value,
                         bool editPivot, bool strictSize, WorldDelta& out) noexcept {
    out = WorldDelta{};
    out.delta = kIdentityPacked;
    out.postDelta = kIdentityPacked;
    if (axis > 2u || !std::isfinite(value) || !packedFinite(pose.selectionFrame) ||
        !packedFinite(pose.referenceFrame) || !packedFinite(pose.basis) ||
        !vecFinite(pose.positionMm) || !vecFinite(pose.rotationDeg) ||
        !vecFinite(currentSizeMm) || currentSizeMm.x < 0.0 || currentSizeMm.y < 0.0 || currentSizeMm.z < 0.0 ||
        !std::isfinite(minScaleFloorMm) || minScaleFloorMm < 0.0) {
        return Status::InvalidInput;
    }

    const Mat4d sel = unpackChecked(pose.selectionFrame);
    const Mat4d ref = unpackChecked(pose.referenceFrame);
    const Mat4d bas = unpackChecked(pose.basis);
    const Vec3d origin = sel.translationVec();

    if (channel == Channel::Position) {
        const f64 cur = (axis == 0u) ? pose.positionMm.x : (axis == 1u ? pose.positionMm.y : pose.positionMm.z);
        const f64 d = value - cur;
        if (!std::isfinite(d)) return Status::Overflow;
        if (d == 0.0) return Status::Unchanged;
        const Vec3d shift = colVec(ref, axis) * d;
        if (!vecFinite(shift)) return Status::Overflow;
        out.delta = Mat4d::translation(shift).packedAffine();
        return Status::Ok;
    }

    if (channel == Channel::Rotation) {
        const f64 curAxis = (axis == 0u) ? pose.rotationDeg.x : (axis == 1u ? pose.rotationDeg.y : pose.rotationDeg.z);
        if (value == curAxis || std::remainder(value - curAxis, 360.0) == 0.0) return Status::Unchanged;
        const f64 wrapped = std::remainder(value, 360.0);
        Vec3d targetDeg = pose.rotationDeg;
        if (axis == 0u) targetDeg.x = wrapped;
        else if (axis == 1u) targetDeg.y = wrapped;
        else targetDeg.z = wrapped;

        const Mat4d curR = Mat4d::fromEulerXYZ(pose.rotationDeg * kDegToRad);
        const Mat4d reqR = Mat4d::fromEulerXYZ(targetDeg * kDegToRad);
        const Mat4d localRot = Mat4d::mulAffine(reqR, transpose3x3(curR));
        const Mat4d refLin = Mat4d::polarDecomposeBasis(ref);
        const Mat4d worldRot = Mat4d::mulAffine(Mat4d::mulAffine(refLin, localRot), transpose3x3(refLin));
        const Mat4d delta = Mat4d::mulAffine(
            Mat4d::mulAffine(Mat4d::translation(origin), worldRot),
            Mat4d::translation({-origin.x, -origin.y, -origin.z}));
        if (!matFinite(delta)) return Status::Overflow;
        if (isExactIdentityMat(delta)) return Status::Unchanged;
        out.delta = delta.packedAffine();
        return Status::Ok;
    }

    // Channel::Size
    if (editPivot) return Status::PivotEditScale;
    const f64 curSize = (axis == 0u) ? currentSizeMm.x : (axis == 1u ? currentSizeMm.y : currentSizeMm.z);
    f64 factor = 1.0;
    if (strictSize) {
        const Status st = validateApplyScaleAxis(curSize, value, minScaleFloorMm, factor);
        if (st != Status::Ok) return st;
    } else {
        if (!(curSize > 0.0)) return Status::Unchanged;
        const f64 target = clampNumericScaleTarget(curSize, value, minScaleFloorMm);
        factor = target / curSize;
        if (!std::isfinite(factor)) return Status::Overflow;
        if (!(factor > 0.0)) return Status::BelowMinimumScale;
    }
    if (factor == 1.0) return Status::Unchanged;

    const Vec3d stretchAxis = colVec(bas, axis);
    const Mat4d delta = makeAxisStretchMatrix(stretchAxis, factor, origin);
    if (!matFinite(delta)) return Status::Overflow;
    if (!delta.invertible()) return Status::SingularFrame;
    out.delta       = delta.packedAffine();
    out.pivot       = origin;
    out.axes[0]     = stretchAxis;
    out.factors     = {factor, 1.0, 1.0};
    out.stretchKind = kStretchAxis;
    return Status::Ok;
}

Status buildTransformApplyDelta(const CoordPose& pose, Vec3d currentSizeMm,
                                const ApplySpec& spec, WorldDelta& out) noexcept {
    out = WorldDelta{};
    out.delta = kIdentityPacked;
    out.postDelta = kIdentityPacked;

    if ((spec.flags & ~kApplyAllowedFlags) != 0u || spec.pad != 0u ||
        !packedFinite(pose.selectionFrame) || !packedFinite(pose.referenceFrame) ||
        !packedFinite(pose.basis) || !vecFinite(pose.positionMm) ||
        !vecFinite(pose.rotationDeg) || !vecFinite(currentSizeMm) ||
        currentSizeMm.x < 0.0 || currentSizeMm.y < 0.0 || currentSizeMm.z < 0.0 ||
        !std::isfinite(spec.minScaleFloorMm) || spec.minScaleFloorMm < 0.0) {
        return Status::InvalidInput;
    }
    const bool hasPos = (spec.flags & kApplyHasPosition) != 0u;
    const bool hasRot = (spec.flags & kApplyHasRotation) != 0u;
    const bool hasSize = (spec.flags & kApplyHasSize) != 0u;
    const bool editPivot = (spec.flags & kApplyEditPivot) != 0u;
    const bool strictSize = (spec.flags & kApplyStrictSize) != 0u;
    if (hasPos && !vecFinite(spec.positionMm)) return Status::InvalidInput;
    if (hasRot && !vecFinite(spec.rotationDeg)) return Status::InvalidInput;
    if (hasSize && (!vecFinite(spec.sizeMm) || spec.sizeMm.x < 0.0 || spec.sizeMm.y < 0.0 || spec.sizeMm.z < 0.0)) {
        return Status::InvalidInput;
    }
    if (editPivot && hasSize) return Status::PivotEditScale;

    const Mat4d sel = unpackChecked(pose.selectionFrame);
    const Mat4d ref = unpackChecked(pose.referenceFrame);
    const Mat4d bas = unpackChecked(pose.basis);
    const Vec3d origin = sel.translationVec();

    Mat4d combined = Mat4d::identity();
    if (hasSize) {
        const f64 cur[3] = {currentSizeMm.x, currentSizeMm.y, currentSizeMm.z};
        const f64 req[3] = {spec.sizeMm.x, spec.sizeMm.y, spec.sizeMm.z};
        f64 f[3] = {1.0, 1.0, 1.0};
        u32 changedCount = 0u;
        u32 singleAxis = 0u;
        for (u32 a = 0u; a < 3u; ++a) {
            if (strictSize) {
                const Status st = validateApplyScaleAxis(cur[a], req[a], spec.minScaleFloorMm, f[a]);
                if (st != Status::Ok) return st;
            } else if (cur[a] > 0.0) {
                const f64 t = clampNumericScaleTarget(cur[a], req[a], spec.minScaleFloorMm);
                f[a] = t / cur[a];
                if (!std::isfinite(f[a])) return Status::Overflow;
                if (!(f[a] > 0.0)) return Status::BelowMinimumScale;
            }
            if (f[a] != 1.0) {
                ++changedCount;
                singleAxis = a;
            }
        }
        if (changedCount == 1u) {
            out.stretchKind = kStretchAxis;
            out.pivot       = origin;
            out.axes[0]     = colVec(bas, singleAxis);
            out.factors     = {f[singleAxis], 1.0, 1.0};
            combined        = makeAxisStretchMatrix(out.axes[0], f[singleAxis], origin);
        } else if (changedCount == 3u && f[0] == f[1] && f[1] == f[2]) {
            out.stretchKind = kStretchUniform;
            out.pivot       = origin;
            out.factors     = {f[0], f[0], f[0]};
            combined        = Mat4d::applyUniformScaleAbout(Mat4d::identity(), f[0], origin);
        } else if (changedCount > 0u) {
            out.stretchKind = kStretchAxes3;
            out.pivot       = origin;
            out.axes[0]     = colVec(bas, 0u);
            out.axes[1]     = colVec(bas, 1u);
            out.axes[2]     = colVec(bas, 2u);
            out.factors     = {f[0], f[1], f[2]};
            for (u32 a = 0u; a < 3u; ++a) {
                if (f[a] != 1.0) combined = Mat4d::applyStretchAbout(combined, out.axes[a], f[a], origin);
            }
        }
    }

    Mat4d post = Mat4d::identity();
    const Mat4d refLin = Mat4d::polarDecomposeBasis(ref);
    if (hasRot) {
        if (std::remainder(spec.rotationDeg.x - pose.rotationDeg.x, 360.0) != 0.0 ||
            std::remainder(spec.rotationDeg.y - pose.rotationDeg.y, 360.0) != 0.0 ||
            std::remainder(spec.rotationDeg.z - pose.rotationDeg.z, 360.0) != 0.0) {
            const Vec3d wrapped{
                std::remainder(spec.rotationDeg.x, 360.0),
                std::remainder(spec.rotationDeg.y, 360.0),
                std::remainder(spec.rotationDeg.z, 360.0)
            };
            const Mat4d curR = Mat4d::fromEulerXYZ(pose.rotationDeg * kDegToRad);
            const Mat4d reqR = Mat4d::fromEulerXYZ(wrapped * kDegToRad);
            const Mat4d localRot = Mat4d::mulAffine(reqR, transpose3x3(curR));
            const Mat4d worldRot = Mat4d::mulAffine(Mat4d::mulAffine(refLin, localRot), transpose3x3(refLin));
            post = Mat4d::mulAffine(
                Mat4d::mulAffine(Mat4d::translation(origin), worldRot),
                Mat4d::translation({-origin.x, -origin.y, -origin.z}));
        }
    }
    if (hasPos) {
        const Vec3d dp = spec.positionMm - pose.positionMm;
        if (!vecFinite(dp)) return Status::Overflow;
        if (dp.x != 0.0 || dp.y != 0.0 || dp.z != 0.0) {
            const Vec3d shift = linearOnly(ref).transformVector(dp);
            if (!vecFinite(shift)) return Status::Overflow;
            post = Mat4d::mulAffine(Mat4d::translation(shift), post);
        }
    }

    if (!matFinite(combined) || !matFinite(post)) return Status::Overflow;
    const bool postNonIdentity = !isExactIdentityMat(post);
    const Mat4d total = postNonIdentity ? Mat4d::mulAffine(post, combined) : combined;
    if (!matFinite(total)) return Status::Overflow;
    if (!total.invertible()) return Status::SingularFrame;
    if (out.stretchKind == kStretchNone && !postNonIdentity) return Status::Unchanged;

    out.delta = total.packedAffine();
    if (out.stretchKind != kStretchNone && postNonIdentity) {
        out.postDelta = post.packedAffine();
        out.flags |= kDeltaHasPost;
    }
    return Status::Ok;
}

// =============================================================================
// Symmetry Conjugation, Batched Object Delta, Live Batch & AutoPivot
// =============================================================================

namespace {
bool axisNonZeroFinite(Vec3d v) noexcept {
    return vecFinite(v) && std::max({std::abs(v.x), std::abs(v.y), std::abs(v.z)}) > 0.0;
}

Status validateWorldDeltaStretch(const WorldDelta& d) noexcept {
    if ((d.flags & ~kDeltaHasPost) != 0u) return Status::InvalidInput;
    if (d.stretchKind == kStretchNone) return Status::Ok;
    if (!vecFinite(d.pivot)) return Status::InvalidInput;
    if (d.stretchKind == kStretchUniform) {
        return std::isfinite(d.factors.x) ? Status::Ok : Status::InvalidInput;
    }
    if (d.stretchKind == kStretchAxis) {
        return (std::isfinite(d.factors.x) && axisNonZeroFinite(d.axes[0]))
               ? Status::Ok : Status::InvalidInput;
    }
    if (d.stretchKind == kStretchAxes3) {
        if (!vecFinite(d.factors)) return Status::InvalidInput;
        const f64 f[3] = {d.factors.x, d.factors.y, d.factors.z};
        for (u32 a = 0u; a < 3u; ++a) {
            if (f[a] != 1.0 && !axisNonZeroFinite(d.axes[a])) return Status::InvalidInput;
        }
        return Status::Ok;
    }
    return Status::InvalidInput;
}
} // namespace

Status conjugateWorldDelta(const WorldDelta& in, const Mat4d& occurrence, WorldDelta& out) noexcept {
    if (!matFinite(occurrence) || !packedFinite(in.delta)) return Status::InvalidInput;
    const Status stretchSt = validateWorldDeltaStretch(in);
    if (stretchSt != Status::Ok) return stretchSt;
    Mat4d invOcc{};
    if (!Mat4d::tryInverseAffine(occurrence, invOcc)) return Status::SingularFrame;

    out = in;
    const Mat4d conjDelta = Mat4d::mulAffine(Mat4d::mulAffine(invOcc, unpackChecked(in.delta)), occurrence);
    if (!matFinite(conjDelta)) return Status::Overflow;
    out.delta = conjDelta.packedAffine();

    if (in.flags & kDeltaHasPost) {
        if (!packedFinite(in.postDelta)) return Status::InvalidInput;
        const Mat4d conjPost = Mat4d::mulAffine(Mat4d::mulAffine(invOcc, unpackChecked(in.postDelta)), occurrence);
        if (!matFinite(conjPost)) return Status::Overflow;
        out.postDelta = conjPost.packedAffine();
    }

    if (in.stretchKind != kStretchNone) {
        out.pivot = invOcc.transformPoint(in.pivot);
        if (!vecFinite(out.pivot)) return Status::Overflow;
        if (in.stretchKind == kStretchAxis) {
            out.axes[0] = invOcc.transformVector(in.axes[0]);
            if (!axisNonZeroFinite(out.axes[0])) return Status::Overflow;
        } else if (in.stretchKind == kStretchAxes3) {
            const f64 f[3] = {in.factors.x, in.factors.y, in.factors.z};
            for (u32 a = 0u; a < 3u; ++a) {
                if (f[a] == 1.0) continue;
                out.axes[a] = invOcc.transformVector(in.axes[a]);
                if (!axisNonZeroFinite(out.axes[a])) return Status::Overflow;
            }
        }
    }
    return Status::Ok;
}

Status applyWorldDeltaToWorld(const Mat4d& beforeWorld, const WorldDelta& effectiveDelta, Mat4d& outWorld) noexcept {
    if (!matFinite(beforeWorld) || !packedFinite(effectiveDelta.delta)) return Status::InvalidInput;
    const Status stretchSt = validateWorldDeltaStretch(effectiveDelta);
    if (stretchSt != Status::Ok) return stretchSt;
    Mat4d m{};
    if (effectiveDelta.stretchKind == kStretchNone) {
        m = Mat4d::mulAffine(unpackChecked(effectiveDelta.delta), beforeWorld);
    } else if (effectiveDelta.stretchKind == kStretchAxis) {
        m = Mat4d::applyStretchAbout(beforeWorld, effectiveDelta.axes[0], effectiveDelta.factors.x, effectiveDelta.pivot);
    } else if (effectiveDelta.stretchKind == kStretchUniform) {
        m = Mat4d::applyUniformScaleAbout(beforeWorld, effectiveDelta.factors.x, effectiveDelta.pivot);
    } else {
        m = beforeWorld;
        for (u32 a = 0u; a < 3u; ++a) {
            const f64 f = (a == 0u) ? effectiveDelta.factors.x
                        : (a == 1u ? effectiveDelta.factors.y : effectiveDelta.factors.z);
            if (f != 1.0) m = Mat4d::applyStretchAbout(m, effectiveDelta.axes[a], f, effectiveDelta.pivot);
        }
    }
    if (effectiveDelta.stretchKind != kStretchNone && (effectiveDelta.flags & kDeltaHasPost)) {
        if (!packedFinite(effectiveDelta.postDelta)) return Status::InvalidInput;
        m = Mat4d::mulAffine(unpackChecked(effectiveDelta.postDelta), m);
    }
    if (!matFinite(m)) return Status::Overflow;
    outWorld = m;
    return Status::Ok;
}

Status planObjectDelta(std::span<ObjectDeltaRow> rows, const ObjectDeltaHeader& header) noexcept {
    if ((header.flags & ~kObjDeltaAllowedFlags) != 0u || header.pad != 0u) return Status::InvalidInput;
    if (rows.empty()) return Status::Unchanged;
    const u32 n = static_cast<u32>(rows.size());
    for (u32 i = 0u; i < n; ++i) {
        if ((rows[i].flags & ~(kRootTarget | kRootChanged)) != 0u) return Status::InvalidInput;
        if (rows[i].txParent != kInvalidU32 && rows[i].txParent >= n) return Status::InvalidInput;
        if (!packedFinite(rows[i].local) || !packedFinite(rows[i].pivot) || !packedFinite(rows[i].world)) {
            return Status::InvalidInput;
        }
    }

    const Status stretchSt = validateWorldDeltaStretch(header.delta);
    if (stretchSt != Status::Ok) return stretchSt;
    if (!packedFinite(header.delta.delta)) return Status::InvalidInput;
    if (header.delta.stretchKind == kStretchNone && isExactIdentityMat(unpackChecked(header.delta.delta))) {
        for (auto& r : rows) r.flags &= ~kRootChanged;
        return Status::Unchanged;
    }

    // Reject overlapping ancestor/descendant kRootTarget rows (roots must be disjoint).
    for (u32 i = 0u; i < n; ++i) {
        if (!(rows[i].flags & kRootTarget)) continue;
        u32 cur = rows[i].txParent;
        for (u32 hops = 0u; cur != kInvalidU32; ++hops) {
            if (hops >= n) return Status::Cycle;
            if (rows[cur].flags & kRootTarget) return Status::InvalidInput;
            cur = rows[cur].txParent;
        }
    }

    WorldDelta eff = header.delta;
    if (header.flags & kObjDeltaHasOccurrence) {
        if (!packedFinite(header.occurrence)) return Status::InvalidInput;
        const Status st = conjugateWorldDelta(header.delta, unpackChecked(header.occurrence), eff);
        if (st != Status::Ok) return st;
    }

    const bool editPivot = (header.flags & kObjDeltaEditPivot) != 0u;
    const bool checkInvert = (header.flags & kObjDeltaCheckInvert) != 0u;

    std::vector<PackedFrame> staged(n);
    std::vector<u8> stagedChanged(n, 0u);
    std::vector<Mat4d> stagedWorld(n);
    std::vector<u8> worldUpdated(n, 0u);
    bool anyChanged = false;

    for (u32 i = 0u; i < n; ++i) {
        staged[i] = editPivot ? rows[i].pivot : rows[i].local;
        stagedWorld[i] = unpackChecked(rows[i].world);
        if (!(rows[i].flags & kRootTarget)) continue;

        const Mat4d curW = stagedWorld[i];
        if (editPivot) {
            if (eff.stretchKind != kStretchNone) return Status::PivotEditScale;
            Mat4d invW{};
            if (!Mat4d::tryInverseAffine(curW, invW)) return Status::SingularFrame;
            const Mat4d localDelta = Mat4d::mulAffine(Mat4d::mulAffine(invW, unpackChecked(eff.delta)), curW);
            const Mat4d nextP = Mat4d::mulAffine(localDelta, unpackChecked(rows[i].pivot));
            if (!matFinite(nextP)) return Status::Overflow;
            if (checkInvert && !nextP.invertible()) return Status::SingularFrame;
            const PackedFrame packedP = nextP.packedAffine();
            if (packedP != rows[i].pivot) {
                staged[i] = packedP;
                stagedChanged[i] = 1u;
                anyChanged = true;
            }
        } else {
            Mat4d nextW{};
            const Status st = applyWorldDeltaToWorld(curW, eff, nextW);
            if (st != Status::Ok) return st;
            Mat4d nextL = nextW;
            if (rows[i].txParent != kInvalidU32) {
                const Mat4d parentW = unpackChecked(rows[rows[i].txParent].world);
                Mat4d invParent{};
                if (!Mat4d::tryInverseAffine(parentW, invParent)) return Status::SingularFrame;
                nextL = Mat4d::mulAffine(invParent, nextW);
            }
            if (!matFinite(nextL)) return Status::Overflow;
            if (checkInvert && (!nextL.invertible() || !nextW.invertible())) return Status::SingularFrame;
            const PackedFrame packedL = nextL.packedAffine();
            if (packedL != rows[i].local) {
                staged[i] = packedL;
                stagedChanged[i] = 1u;
                stagedWorld[i] = nextW;
                worldUpdated[i] = 1u;
                anyChanged = true;
            }
        }
    }

    if (!anyChanged) {
        for (auto& r : rows) r.flags &= ~kRootChanged;
        return Status::Unchanged;
    }

    // Topological descendant world finiteness & invertibility preflight (C-135) before mutating any row.
    if (!editPivot) {
        std::vector<u8> state(n, 0u); // 0=unvisited, 1=visiting, 2=done
        std::vector<u32> order;
        order.reserve(n);
        std::vector<std::pair<u32, u8>> stack;
        for (u32 i = 0u; i < n; ++i) {
            if (state[i] != 0u) continue;
            stack.emplace_back(i, u8{0u});
            while (!stack.empty()) {
                auto [u, phase] = stack.back();
                stack.pop_back();
                if (phase == 1u) {
                    state[u] = 2u;
                    order.push_back(u);
                    continue;
                }
                if (state[u] == 2u) continue;
                if (state[u] == 1u) return Status::Cycle;
                state[u] = 1u;
                stack.emplace_back(u, u8{1u});
                const u32 p = rows[u].txParent;
                if (p != kInvalidU32) {
                    if (state[p] == 1u) return Status::Cycle;
                    if (state[p] == 0u) stack.emplace_back(p, u8{0u});
                }
            }
        }
        for (u32 u : order) {
            if (stagedChanged[u]) continue;
            const u32 p = rows[u].txParent;
            if (p != kInvalidU32 && worldUpdated[p]) {
                const Mat4d cw = Mat4d::mulAffine(stagedWorld[p], unpackChecked(rows[u].local));
                if (!matFinite(cw)) return Status::Overflow;
                if (checkInvert && !cw.invertible()) return Status::SingularFrame;
                stagedWorld[u] = cw;
                worldUpdated[u] = 1u;
            }
        }
    }

    for (u32 i = 0u; i < n; ++i) {
        rows[i].flags &= ~kRootChanged;
        if (!stagedChanged[i]) continue;
        rows[i].flags |= kRootChanged;
        if (editPivot) rows[i].pivot = staged[i];
        else rows[i].local = staged[i];
    }
    return Status::Ok;
}

Status planLiveBatch(std::span<LiveBatchNode> nodes,
                     std::span<const LiveBatchItem> items,
                     bool worldSpace) noexcept {
    if (items.empty()) return Status::Unchanged;
    const u32 n = static_cast<u32>(nodes.size());
    for (u32 i = 0u; i < n; ++i) {
        if (nodes[i].txParent != kInvalidU32 && nodes[i].txParent >= n) return Status::InvalidInput;
        if (!packedFinite(nodes[i].local) || !packedFinite(nodes[i].world)) return Status::InvalidInput;
    }

    // Compute exact iterative depths and topological order (rejects cycles).
    std::vector<u32> depth(n, 0u);
    std::vector<u8> state(n, 0u);
    std::vector<u32> topo;
    topo.reserve(n);
    std::vector<std::pair<u32, u8>> stack;
    for (u32 i = 0u; i < n; ++i) {
        if (state[i] != 0u) continue;
        stack.emplace_back(i, u8{0u});
        while (!stack.empty()) {
            auto [u, phase] = stack.back();
            stack.pop_back();
            if (phase == 1u) {
                state[u] = 2u;
                const u32 p = nodes[u].txParent;
                depth[u] = (p == kInvalidU32) ? 0u : (depth[p] + 1u);
                topo.push_back(u);
                continue;
            }
            if (state[u] == 2u) continue;
            if (state[u] == 1u) return Status::Cycle;
            state[u] = 1u;
            stack.emplace_back(u, u8{1u});
            const u32 p = nodes[u].txParent;
            if (p != kInvalidU32) {
                if (state[p] == 1u) return Status::Cycle;
                if (state[p] == 0u) stack.emplace_back(p, u8{0u});
            }
        }
    }

    // Validate all item inputs before sorting/staging.
    for (const auto& item : items) {
        if (item.nodeIndex >= n) return Status::InvalidInput;
        if ((item.flags & ~kLiveAllowedItemFlags) != 0u) return Status::InvalidInput;
        const u32 mask = item.flags & kLiveAllowedItemFlags;
        if (!mask) return Status::InvalidInput;
        if (mask & kLiveHasMatrix) {
            for (int k = 0; k < 16; ++k) {
                if (!std::isfinite(item.matrix[k])) return Status::InvalidInput;
            }
            if (std::abs(item.matrix[3]) > 1e-9 || std::abs(item.matrix[7]) > 1e-9 ||
                std::abs(item.matrix[11]) > 1e-9 || std::abs(item.matrix[15] - 1.0) > 1e-9) {
                return Status::InvalidInput;
            }
        } else {
            if ((mask & kLiveHasPosition) && !vecFinite(item.positionMm)) return Status::InvalidInput;
            if ((mask & kLiveHasRotation) && !vecFinite(item.rotationDeg)) return Status::InvalidInput;
            if (mask & kLiveHasScale) {
                if (!vecFinite(item.scale) || item.scale.x <= 0.0 || item.scale.y <= 0.0 || item.scale.z <= 0.0) {
                    return Status::InvalidInput;
                }
            }
        }
    }

    // Sort item indices by (depth, original index) BEFORE resolving `cur` (parent-first, PWA parity).
    std::vector<size_t> order(items.size());
    std::iota(order.begin(), order.end(), 0u);
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        return depth[items[a].nodeIndex] < depth[items[b].nodeIndex];
    });

    std::vector<Mat4d> stagedLocal(n);
    std::vector<Mat4d> stagedWorld(n);
    std::vector<u8> hasStagedLocal(n, 0u);
    std::vector<u8> hasStagedWorld(n, 0u);
    for (u32 i = 0u; i < n; ++i) {
        stagedLocal[i] = unpackChecked(nodes[i].local);
        stagedWorld[i] = unpackChecked(nodes[i].world);
    }

    auto resolveWorld = [&](u32 u, Mat4d& outW) -> Status {
        if (hasStagedWorld[u]) {
            outW = stagedWorld[u];
            return Status::Ok;
        }
        // Walk up until hitting a staged ancestor or root; reuse unmodified evaluated world if no ancestor staged.
        std::vector<u32> chain;
        u32 cur = u;
        bool ancestorDirty = false;
        while (cur != kInvalidU32) {
            if (hasStagedWorld[cur]) {
                ancestorDirty = true;
                break;
            }
            chain.push_back(cur);
            cur = nodes[cur].txParent;
        }
        if (!ancestorDirty) {
            outW = stagedWorld[u];
            return Status::Ok;
        }
        Mat4d acc = stagedWorld[cur];
        for (size_t k = chain.size(); k-- > 0;) {
            const u32 idx = chain[k];
            acc = Mat4d::mulAffine(acc, hasStagedLocal[idx] ? stagedLocal[idx] : unpackChecked(nodes[idx].local));
            if (!matFinite(acc)) return Status::Overflow;
        }
        outW = acc;
        return Status::Ok;
    };

    for (size_t idx : order) {
        const auto& item = items[idx];
        const u32 u = item.nodeIndex;
        const u32 p = nodes[u].txParent;

        Mat4d cur{};
        if (worldSpace) {
            const Status st = resolveWorld(u, cur);
            if (st != Status::Ok) return st;
        } else {
            cur = hasStagedLocal[u] ? stagedLocal[u] : unpackChecked(nodes[u].local);
        }

        Mat4d target{};
        if (item.flags & kLiveHasMatrix) {
            for (int k = 0; k < 16; ++k) target.m[k] = item.matrix[k];
            target.m[3] = 0.0; target.m[7] = 0.0; target.m[11] = 0.0; target.m[15] = 1.0;
        } else if ((item.flags & (kLiveHasRotation | kLiveHasScale)) == 0u) {
            // Position-only preserves exact 3x3 shear/reflection (C-52).
            target = cur;
            target.m[12] = item.positionMm.x;
            target.m[13] = item.positionMm.y;
            target.m[14] = item.positionMm.z;
        } else {
            const Vec3d t = (item.flags & kLiveHasPosition) ? item.positionMm : cur.translationVec();
            const Mat4d rotBasis = (item.flags & kLiveHasRotation)
                                   ? Mat4d::fromEulerXYZ(item.rotationDeg * kDegToRad)
                                   : Mat4d::polarDecomposeBasis(cur);
            Vec3d s = item.scale;
            if (!(item.flags & kLiveHasScale)) {
                const auto colNorm = [](f64 x, f64 y, f64 z) {
                    const f64 len = std::hypot(x, y, z);
                    return len > 0.0 ? len : 1.0;
                };
                s = {
                    colNorm(cur.m[0], cur.m[1], cur.m[2]),
                    colNorm(cur.m[4], cur.m[5], cur.m[6]),
                    colNorm(cur.m[8], cur.m[9], cur.m[10])
                };
            }
            target = Mat4d::identity();
            const f64 sv[3] = {s.x, s.y, s.z};
            for (int col = 0; col < 3; ++col) {
                target.m[col * 4 + 0] = rotBasis.m[col * 4 + 0] * sv[col];
                target.m[col * 4 + 1] = rotBasis.m[col * 4 + 1] * sv[col];
                target.m[col * 4 + 2] = rotBasis.m[col * 4 + 2] * sv[col];
            }
            target.m[12] = t.x;
            target.m[13] = t.y;
            target.m[14] = t.z;
        }

        if (!matFinite(target)) return Status::Overflow;
        if (!target.invertible()) return Status::SingularFrame;

        Mat4d nextLocal = target;
        Mat4d nextWorld = target;
        if (worldSpace) {
            if (p != kInvalidU32) {
                Mat4d parentW{};
                const Status st = resolveWorld(p, parentW);
                if (st != Status::Ok) return st;
                Mat4d invParent{};
                if (!Mat4d::tryInverseAffine(parentW, invParent)) return Status::SingularFrame;
                nextLocal = Mat4d::mulAffine(invParent, target);
                if (!matFinite(nextLocal)) return Status::Overflow;
                if (!nextLocal.invertible()) return Status::SingularFrame;
            }
        } else {
            if (p != kInvalidU32) {
                Mat4d parentW{};
                const Status st = resolveWorld(p, parentW);
                if (st != Status::Ok) return st;
                nextWorld = Mat4d::mulAffine(parentW, target);
                if (!matFinite(nextWorld)) return Status::Overflow;
                if (!nextWorld.invertible()) return Status::SingularFrame;
            }
        }

        stagedLocal[u] = nextLocal;
        stagedWorld[u] = nextWorld;
        hasStagedLocal[u] = 1u;
        hasStagedWorld[u] = 1u;
    }

    // Validate every touched descendant's evaluated world matrix (finite & invertible).
    std::vector<u8> worldDirty = hasStagedWorld;
    for (u32 u : topo) {
        if (hasStagedLocal[u]) continue;
        const u32 p = nodes[u].txParent;
        if (p != kInvalidU32 && worldDirty[p]) {
            const Mat4d cw = Mat4d::mulAffine(stagedWorld[p], unpackChecked(nodes[u].local));
            if (!matFinite(cw)) return Status::Overflow;
            if (!cw.invertible()) return Status::SingularFrame;
            stagedWorld[u] = cw;
            worldDirty[u] = 1u;
        }
    }

    for (u32 i = 0u; i < n; ++i) {
        nodes[i].flags &= ~kLiveUpdated;
        if (!hasStagedLocal[i]) continue;
        nodes[i].flags |= kLiveUpdated;
        nodes[i].local = stagedLocal[i].packedAffine();
        nodes[i].world = stagedWorld[i].packedAffine();
    }
    return Status::Ok;
}

Status planAutoPivot(AutoPivotHeader& header, std::span<AutoPivotRow> roots) noexcept {
    if (header.hasOccurrence > 1u || header.pad != 0u ||
        !vecFinite(header.refOriginMm) || !vecFinite(header.boxMinRelMm) ||
        !vecFinite(header.boxMaxRelMm) || !vecFinite(header.eyeWorldMm) ||
        header.boxMinRelMm.x > header.boxMaxRelMm.x ||
        header.boxMinRelMm.y > header.boxMaxRelMm.y ||
        header.boxMinRelMm.z > header.boxMaxRelMm.z) {
        return Status::InvalidInput;
    }
    if (header.hasOccurrence && !packedFinite(header.occurrence)) return Status::InvalidInput;

    const Vec3d eyeRel = header.eyeWorldMm - header.refOriginMm;
    if (!vecFinite(eyeRel)) return Status::Overflow;

    // Choose farthest AABB corner from eyeWorldMm (strict >, mask 0..7, overflow-safe via hypot).
    Vec3d bestRel{};
    f64 bestDist = -1.0;
    for (u32 mask = 0u; mask < 8u; ++mask) {
        const Vec3d cornerRel{
            (mask & 1u) ? header.boxMaxRelMm.x : header.boxMinRelMm.x,
            (mask & 2u) ? header.boxMaxRelMm.y : header.boxMinRelMm.y,
            (mask & 4u) ? header.boxMaxRelMm.z : header.boxMinRelMm.z
        };
        const Vec3d d = cornerRel - eyeRel;
        const f64 dist = std::hypot(d.x, d.y, d.z);
        if (!std::isfinite(dist)) return Status::Overflow;
        if (dist > bestDist) {
            bestDist = dist;
            bestRel = cornerRel;
        }
    }

    // Undo Symmetry occurrence if active (preserving precision via reference-origin shift).
    Vec3d targetOriginMm = header.refOriginMm;
    Vec3d targetRelMm = bestRel;
    if (header.hasOccurrence) {
        Mat4d invOcc{};
        if (!Mat4d::tryInverseAffine(unpackChecked(header.occurrence), invOcc)) return Status::SingularFrame;
        targetOriginMm = invOcc.transformPoint(header.refOriginMm);
        targetRelMm    = invOcc.transformVector(bestRel);
        if (!vecFinite(targetOriginMm) || !vecFinite(targetRelMm)) return Status::Overflow;
    }

    header.outBestWorldMm = targetOriginMm + targetRelMm;
    if (!vecFinite(header.outBestWorldMm)) return Status::Overflow;

    if (roots.empty()) return Status::Ok;

    std::vector<PackedFrame> staged(roots.size());
    std::vector<u8> changed(roots.size(), 0u);
    bool anyChanged = false;

    for (size_t i = 0; i < roots.size(); ++i) {
        if (!packedFinite(roots[i].world) || !packedFinite(roots[i].pivot)) return Status::InvalidInput;
        const Mat4d rootW = unpackChecked(roots[i].world);
        const Mat4d linW = linearOnly(rootW);
        Mat4d invLin{};
        if (!Mat4d::tryInverseAffine(linW, invLin)) return Status::SingularFrame;
        // Cancellation-free relative solve: inv(linear(W)) * ((refOrigin - W.t) + bestRel) (B-19 safe at 2^54 mm).
        const Vec3d deltaOrigin = targetOriginMm - rootW.translationVec();
        const Vec3d worldDiff = deltaOrigin + targetRelMm;
        const Vec3d localPos = invLin.transformVector(worldDiff);
        if (!vecFinite(localPos)) return Status::Overflow;

        PackedFrame nextP = roots[i].pivot;
        nextP[9]  = localPos.x;
        nextP[10] = localPos.y;
        nextP[11] = localPos.z;
        staged[i] = nextP;
        if (nextP != roots[i].pivot) {
            changed[i] = 1u;
            anyChanged = true;
        }
    }

    if (!anyChanged) {
        for (auto& r : roots) r.flags &= ~kRootChanged;
        return Status::Unchanged;
    }
    for (size_t i = 0; i < roots.size(); ++i) {
        roots[i].flags &= ~kRootChanged;
        if (changed[i]) {
            roots[i].flags |= kRootChanged;
            roots[i].pivot = staged[i];
        }
    }
    return Status::Ok;
}

// =============================================================================
// Part 2: TransformBatch ("FTB\x01") Planning, Validation, Replay & Wire Codec
// =============================================================================

u32 TransformBatch::summaryMask() const noexcept {
    u32 mask = 0u;
    for (const auto& edit : edits) mask |= edit.mask;
    return mask;
}

u64 TransformBatch::heapBytes() const noexcept {
    return static_cast<u64>(edits.capacity()) * sizeof(TransformEdit) +
           static_cast<u64>(frozenPivots.capacity()) * sizeof(FrozenPivot);
}

bool validFrozenPivot(const FrozenPivot& fp) noexcept {
    if (!fp.owner.isValid()) return false;
    if (!fp.hasFrame) return isExactIdentitySceneFrame(fp.frame);
    return fp.frame.finite() && !isExactIdentitySceneFrame(fp.frame);
}

bool validTransformEdit(const TransformEdit& edit) noexcept {
    if (!edit.owner.isValid()) return false;
    if (!edit.mask || (edit.mask & ~kBatchChannelMask) != 0u) return false;

    if (edit.mask & Local) {
        if (!edit.beforeLocal.finite() || !edit.afterLocal.finite()) return false;
        if (edit.beforeLocal == edit.afterLocal) return false;
    } else if (!isExactIdentitySceneFrame(edit.beforeLocal) || !isExactIdentitySceneFrame(edit.afterLocal)) {
        return false;
    }

    if (edit.mask & Pivot) {
        if (!edit.beforePivotPresent && !edit.afterPivotPresent) return false;
        if (edit.beforePivotPresent) {
            if (!edit.beforePivot.finite()) return false;
        } else if (!isExactIdentitySceneFrame(edit.beforePivot)) {
            return false;
        }
        if (edit.afterPivotPresent) {
            if (!edit.afterPivot.finite()) return false;
        } else if (!isExactIdentitySceneFrame(edit.afterPivot)) {
            return false;
        }
        if (edit.beforePivotPresent == edit.afterPivotPresent && edit.beforePivot == edit.afterPivot) return false;
    } else if (edit.beforePivotPresent || edit.afterPivotPresent ||
               !isExactIdentitySceneFrame(edit.beforePivot) || !isExactIdentitySceneFrame(edit.afterPivot)) {
        return false;
    }

    if (edit.mask & Projection) {
        if (!edit.beforeProjPresent && !edit.afterProjPresent) return false;
        if (edit.beforeProjPresent) {
            if (!packedFinite(edit.beforeProj)) return false;
        } else if (!isExactIdentity(edit.beforeProj)) {
            return false;
        }
        if (edit.afterProjPresent) {
            if (!packedFinite(edit.afterProj)) return false;
        } else if (!isExactIdentity(edit.afterProj)) {
            return false;
        }
        if (edit.beforeProjPresent == edit.afterProjPresent && edit.beforeProj == edit.afterProj) return false;
    } else if (edit.beforeProjPresent || edit.afterProjPresent ||
               !isExactIdentity(edit.beforeProj) || !isExactIdentity(edit.afterProj)) {
        return false;
    }

    return true;
}

BatchPlanStatus planTransformBatch(std::span<const TransformRequest> requests,
                                   std::span<const FrozenPivot> frozenPivots,
                                   TransformBatch& out) {
    out.edits.clear();
    out.frozenPivots.clear();
    if (requests.empty()) return BatchPlanStatus::Ok;

    std::vector<TransformRequest> merged;
    merged.reserve(requests.size());
    std::unordered_map<Guid128, size_t, Guid128Hash> byOwner;
    if (requests.size() > 8u) byOwner.reserve(requests.size());

    for (const auto& req : requests) {
        if (!req.owner.isValid()) return BatchPlanStatus::InvalidInput;
        if ((req.mask & ~kBatchChannelMask) != 0u) return BatchPlanStatus::InvalidInput;
        if (req.mask & Local) {
            if (!req.beforeLocal.finite() || !req.afterLocal.finite()) return BatchPlanStatus::NonFinite;
        }
        if (req.mask & Pivot) {
            if ((req.beforePivotPresent && !req.beforePivot.finite()) ||
                (req.afterPivotPresent && !req.afterPivot.finite())) return BatchPlanStatus::NonFinite;
        }
        if (req.mask & Projection) {
            if ((req.beforeProjPresent && !packedFinite(req.beforeProj)) ||
                (req.afterProjPresent && !packedFinite(req.afterProj))) return BatchPlanStatus::NonFinite;
        }

        size_t idx = merged.size();
        if (requests.size() > 8u) {
            auto [it, inserted] = byOwner.try_emplace(req.owner, idx);
            idx = it->second;
        } else {
            for (size_t i = 0; i < merged.size(); ++i) {
                if (merged[i].owner == req.owner) { idx = i; break; }
            }
        }

        if (idx == merged.size()) {
            TransformRequest row{};
            row.owner = req.owner;
            row.mask  = req.mask;
            if (req.mask & Local) {
                row.beforeLocal = req.beforeLocal;
                row.afterLocal  = req.afterLocal;
            }
            if (req.mask & Pivot) {
                row.beforePivotPresent = req.beforePivotPresent;
                row.afterPivotPresent  = req.afterPivotPresent;
                if (req.beforePivotPresent) row.beforePivot = req.beforePivot;
                if (req.afterPivotPresent)  row.afterPivot  = req.afterPivot;
            }
            if (req.mask & Projection) {
                row.beforeProjPresent = req.beforeProjPresent;
                row.afterProjPresent  = req.afterProjPresent;
                if (req.beforeProjPresent) row.beforeProj = req.beforeProj;
                if (req.afterProjPresent)  row.afterProj  = req.afterProj;
            }
            merged.push_back(row);
        } else {
            auto& row = merged[idx];
            if (req.mask & Local) {
                if (!(row.mask & Local)) row.beforeLocal = req.beforeLocal;
                row.afterLocal = req.afterLocal;
            }
            if (req.mask & Pivot) {
                if (!(row.mask & Pivot)) {
                    row.beforePivotPresent = req.beforePivotPresent;
                    row.beforePivot = req.beforePivotPresent ? req.beforePivot : SceneFrame{};
                }
                row.afterPivotPresent = req.afterPivotPresent;
                row.afterPivot = req.afterPivotPresent ? req.afterPivot : SceneFrame{};
            }
            if (req.mask & Projection) {
                if (!(row.mask & Projection)) {
                    row.beforeProjPresent = req.beforeProjPresent;
                    row.beforeProj = req.beforeProjPresent ? req.beforeProj : kIdentityPacked;
                }
                row.afterProjPresent = req.afterProjPresent;
                row.afterProj = req.afterProjPresent ? req.afterProj : kIdentityPacked;
            }
            row.mask |= req.mask;
        }
    }

    out.edits.reserve(merged.size());
    std::unordered_set<Guid128, Guid128Hash> pivotEditedOwners;
    for (const auto& row : merged) {
        u32 diffMask = 0u;
        TransformEdit edit{};
        edit.owner = row.owner;
        if ((row.mask & Local) && !(row.beforeLocal == row.afterLocal)) {
            diffMask |= Local;
            edit.beforeLocal = row.beforeLocal;
            edit.afterLocal  = row.afterLocal;
        }
        if ((row.mask & Pivot) &&
            (row.beforePivotPresent != row.afterPivotPresent ||
             (row.beforePivotPresent && !(row.beforePivot == row.afterPivot)))) {
            diffMask |= Pivot;
            edit.beforePivotPresent = row.beforePivotPresent;
            edit.afterPivotPresent  = row.afterPivotPresent;
            if (row.beforePivotPresent) edit.beforePivot = row.beforePivot;
            if (row.afterPivotPresent)  edit.afterPivot  = row.afterPivot;
            pivotEditedOwners.insert(row.owner);
        }
        if ((row.mask & Projection) &&
            (row.beforeProjPresent != row.afterProjPresent ||
             (row.beforeProjPresent && row.beforeProj != row.afterProj))) {
            diffMask |= Projection;
            edit.beforeProjPresent = row.beforeProjPresent;
            edit.afterProjPresent  = row.afterProjPresent;
            if (row.beforeProjPresent) edit.beforeProj = row.beforeProj;
            if (row.afterProjPresent)  edit.afterProj  = row.afterProj;
        }
        if (!diffMask) continue;
        edit.mask = diffMask;
        out.edits.push_back(edit);
    }

    // No-op edits must never freeze default pivots or push Undo.
    if (out.edits.empty()) return BatchPlanStatus::Ok;

    if (!frozenPivots.empty()) {
        out.frozenPivots.reserve(frozenPivots.size());
        std::unordered_set<Guid128, Guid128Hash> seenFrozen;
        if (frozenPivots.size() > 8u) seenFrozen.reserve(frozenPivots.size());
        for (const auto& raw : frozenPivots) {
            if (!raw.owner.isValid()) {
                out.edits.clear();
                out.frozenPivots.clear();
                return BatchPlanStatus::InvalidInput;
            }
            if (raw.hasFrame && !raw.frame.finite()) {
                out.edits.clear();
                out.frozenPivots.clear();
                return BatchPlanStatus::NonFinite;
            }
            if (pivotEditedOwners.contains(raw.owner)) continue;
            bool dup = false;
            if (frozenPivots.size() > 8u) {
                dup = !seenFrozen.insert(raw.owner).second;
            } else {
                for (const auto& prev : out.frozenPivots) {
                    if (prev.owner == raw.owner) { dup = true; break; }
                }
            }
            if (dup) continue;
            FrozenPivot fp{};
            fp.owner = raw.owner;
            if (raw.hasFrame && !isExactIdentitySceneFrame(raw.frame)) {
                fp.hasFrame = true;
                fp.frame    = raw.frame;
            }
            out.frozenPivots.push_back(fp);
        }
    }
    return BatchPlanStatus::Ok;
}

bool resolveTransformEdit(const TransformEdit& edit, const TransformState& current,
                          bool inverse, TransformTarget& target) noexcept {
    if (!validTransformEdit(edit)) return false;
    if ((current.liveFlags & ~AllowLocalDrift) != 0u) return false;

    target = TransformTarget{};
    target.owner = edit.owner;
    target.mask  = edit.mask;

    if (edit.mask & Local) {
        if (!current.local.finite()) return false;
        const SceneFrame& expected = inverse ? edit.afterLocal : edit.beforeLocal;
        const SceneFrame& next     = inverse ? edit.beforeLocal : edit.afterLocal;
        if (!(current.liveFlags & AllowLocalDrift) && !(current.local == expected)) return false;
        target.local = next;
    }
    if (edit.mask & Pivot) {
        if (current.pivotPresent && !current.pivot.finite()) return false;
        const bool expectedPresent = inverse ? edit.afterPivotPresent : edit.beforePivotPresent;
        const SceneFrame& expected = inverse ? edit.afterPivot : edit.beforePivot;
        if (current.pivotPresent != expectedPresent) return false;
        if (expectedPresent && !(current.pivot == expected)) return false;
        target.pivotPresent = inverse ? edit.beforePivotPresent : edit.afterPivotPresent;
        target.pivot        = target.pivotPresent ? (inverse ? edit.beforePivot : edit.afterPivot) : SceneFrame{};
    }
    if (edit.mask & Projection) {
        if (current.projPresent && !packedFinite(current.proj)) return false;
        const bool expectedPresent  = inverse ? edit.afterProjPresent : edit.beforeProjPresent;
        const PackedFrame& expected = inverse ? edit.afterProj : edit.beforeProj;
        if (current.projPresent != expectedPresent) return false;
        if (expectedPresent && current.proj != expected) return false;
        target.projPresent = inverse ? edit.beforeProjPresent : edit.afterProjPresent;
        target.proj        = target.projPresent ? (inverse ? edit.beforeProj : edit.afterProj) : kIdentityPacked;
    }
    return true;
}

bool encodeTransformBatch(const TransformBatch& batch, std::vector<u8>& out) {
    out.clear();
    if (batch.edits.empty()) return false;
    const u64 editCount = static_cast<u64>(batch.edits.size());
    const u64 frozenCount = static_cast<u64>(batch.frozenPivots.size());
    if (editCount > 0x0FFFFFFFull || frozenCount > 0x0FFFFFFFull) return false;

    u32 summary = 0u;
    u64 frameCount = 0u;
    std::unordered_set<Guid128, Guid128Hash> seenEdits;
    std::unordered_set<Guid128, Guid128Hash> pivotOwners;
    if (editCount > 8u) seenEdits.reserve(batch.edits.size());

    for (size_t i = 0; i < batch.edits.size(); ++i) {
        const auto& e = batch.edits[i];
        if (!validTransformEdit(e)) return false;
        if (editCount > 8u) {
            if (!seenEdits.insert(e.owner).second) return false;
        } else {
            for (size_t j = 0; j < i; ++j) {
                if (batch.edits[j].owner == e.owner) return false;
            }
        }
        summary |= e.mask;
        if (e.mask & Local) {
            if (!isExactIdentitySceneFrame(e.beforeLocal)) ++frameCount;
            if (!isExactIdentitySceneFrame(e.afterLocal))  ++frameCount;
        }
        if (e.mask & Pivot) {
            pivotOwners.insert(e.owner);
            if (e.beforePivotPresent) ++frameCount;
            if (e.afterPivotPresent)  ++frameCount;
        }
        if (e.mask & Projection) {
            if (e.beforeProjPresent) ++frameCount;
            if (e.afterProjPresent)  ++frameCount;
        }
    }

    std::unordered_set<Guid128, Guid128Hash> seenFrozen;
    if (frozenCount > 8u) seenFrozen.reserve(batch.frozenPivots.size());
    for (size_t i = 0; i < batch.frozenPivots.size(); ++i) {
        const auto& fp = batch.frozenPivots[i];
        if (!validFrozenPivot(fp) || pivotOwners.contains(fp.owner)) return false;
        if (frozenCount > 8u) {
            if (!seenFrozen.insert(fp.owner).second) return false;
        } else {
            for (size_t j = 0; j < i; ++j) {
                if (batch.frozenPivots[j].owner == fp.owner) return false;
            }
        }
        if (fp.hasFrame) ++frameCount;
    }

    const u64 padBytes = (((editCount + frozenCount) & 1ull) != 0ull) ? 4ull : 0ull;
    const u64 headerBytes = 16ull + (editCount + frozenCount) * 20ull + padBytes;
    if (headerBytes > std::numeric_limits<u32>::max()) return false;
    if (frameCount > (std::numeric_limits<u32>::max() - headerBytes) / 96ull) return false;

    out.reserve(static_cast<size_t>(headerBytes + frameCount * 96ull));
    appendU32(out, kBatchMagic);
    appendU32(out, summary);
    appendU32(out, static_cast<u32>(editCount));
    appendU32(out, static_cast<u32>(frozenCount));

    for (const auto& e : batch.edits) {
        const size_t at = out.size();
        out.resize(at + 16u);
        e.owner.toWireBytes(out.data() + at);
    }
    for (const auto& e : batch.edits) {
        u32 packed = e.mask & kBatchChannelMask;
        if (e.mask & Local) {
            if (isExactIdentitySceneFrame(e.beforeLocal)) packed |= BeforeLocalIdentity;
            if (isExactIdentitySceneFrame(e.afterLocal))  packed |= AfterLocalIdentity;
            packed |= static_cast<u32>(e.beforeLocal.metreAxes()) << 16u;
            packed |= static_cast<u32>(e.afterLocal.metreAxes()) << 19u;
        }
        if (e.mask & Pivot) {
            if (e.beforePivotPresent) {
                packed |= BeforePivotPresent;
                packed |= static_cast<u32>(e.beforePivot.metreAxes()) << 22u;
            }
            if (e.afterPivotPresent) {
                packed |= AfterPivotPresent;
                packed |= static_cast<u32>(e.afterPivot.metreAxes()) << 25u;
            }
        }
        if (e.mask & Projection) {
            if (e.beforeProjPresent) packed |= BeforeProjPresent;
            if (e.afterProjPresent)  packed |= AfterProjPresent;
        }
        appendU32(out, packed);
    }
    for (const auto& fp : batch.frozenPivots) {
        const size_t at = out.size();
        out.resize(at + 16u);
        fp.owner.toWireBytes(out.data() + at);
    }
    for (const auto& fp : batch.frozenPivots) {
        u32 fflags = 0u;
        if (fp.hasFrame) {
            fflags = FrozenHasFrame | (static_cast<u32>(fp.frame.metreAxes()) << 1u);
        }
        appendU32(out, fflags);
    }
    if (padBytes) appendU32(out, 0u);

    for (const auto& e : batch.edits) {
        if (e.mask & Local) {
            if (!isExactIdentitySceneFrame(e.beforeLocal)) appendPacked(out, e.beforeLocal.rawValues());
            if (!isExactIdentitySceneFrame(e.afterLocal))  appendPacked(out, e.afterLocal.rawValues());
        }
        if (e.mask & Pivot) {
            if (e.beforePivotPresent) appendPacked(out, e.beforePivot.rawValues());
            if (e.afterPivotPresent)  appendPacked(out, e.afterPivot.rawValues());
        }
        if (e.mask & Projection) {
            if (e.beforeProjPresent) appendPacked(out, e.beforeProj);
            if (e.afterProjPresent)  appendPacked(out, e.afterProj);
        }
    }
    for (const auto& fp : batch.frozenPivots) {
        if (fp.hasFrame) appendPacked(out, fp.frame.rawValues());
    }
    return true;
}

bool decodeTransformBatch(std::span<const u8> bytes, TransformBatch& out) {
    out.edits.clear();
    out.frozenPivots.clear();
    size_t cursor = 0;
    u32 magic = 0u, summary = 0u, editCount = 0u, frozenCount = 0u;
    if (!readU32(bytes, cursor, magic) || magic != kBatchMagic) return false;
    if (!readU32(bytes, cursor, summary) || summary == 0u || (summary & ~kBatchChannelMask) != 0u) return false;
    if (!readU32(bytes, cursor, editCount) || editCount == 0u) return false;
    if (!readU32(bytes, cursor, frozenCount)) return false;

    const u64 totalRows = static_cast<u64>(editCount) + static_cast<u64>(frozenCount);
    const u64 padBytes = ((totalRows & 1ull) != 0ull) ? 4ull : 0ull;
    const u64 avail = bytes.size() - cursor;
    if (avail < padBytes || totalRows > (avail - padBytes) / 20ull) return false;

    const size_t editGuidsOff  = cursor;
    const size_t editFlagsOff  = editGuidsOff + static_cast<size_t>(editCount) * 16u;
    const size_t frozGuidsOff  = editFlagsOff + static_cast<size_t>(editCount) * 4u;
    const size_t frozFlagsOff  = frozGuidsOff + static_cast<size_t>(frozenCount) * 16u;
    const size_t padOff        = frozFlagsOff + static_cast<size_t>(frozenCount) * 4u;
    size_t frameCursor         = padOff + static_cast<size_t>(padBytes);

    if (padBytes) {
        u32 padWord = 0u;
        size_t pCur = padOff;
        if (!readU32(bytes, pCur, padWord) || padWord != 0u) return false;
    }

    out.edits.reserve(editCount);
    std::unordered_set<Guid128, Guid128Hash> seenEdits;
    std::unordered_set<Guid128, Guid128Hash> pivotOwners;
    if (editCount > 8u) seenEdits.reserve(editCount);

    constexpr u32 kAllowedEditBits = kBatchChannelMask | BeforePivotPresent | AfterPivotPresent |
                                     BeforeProjPresent | AfterProjPresent |
                                     BeforeLocalIdentity | AfterLocalIdentity |
                                     (0xFFFu << 16u);
    u32 computedSummary = 0u;
    size_t flagCur = editFlagsOff;
    for (u32 i = 0u; i < editCount; ++i) {
        u32 packed = 0u;
        if (!readU32(bytes, flagCur, packed) || (packed & ~kAllowedEditBits) != 0u) {
            out.edits.clear();
            return false;
        }
        TransformEdit edit{};
        edit.owner = Guid128::fromWireBytes(bytes.data() + editGuidsOff + static_cast<size_t>(i) * 16u);
        edit.mask  = packed & kBatchChannelMask;

        const bool befLocId = (packed & BeforeLocalIdentity) != 0u;
        const bool aftLocId = (packed & AfterLocalIdentity) != 0u;
        const u8 befLocM = static_cast<u8>((packed >> 16u) & 7u);
        const u8 aftLocM = static_cast<u8>((packed >> 19u) & 7u);
        const u8 befPivM = static_cast<u8>((packed >> 22u) & 7u);
        const u8 aftPivM = static_cast<u8>((packed >> 25u) & 7u);

        if (edit.mask & Local) {
            if (befLocId) {
                if (befLocM != 0u) { out.edits.clear(); return false; }
            } else {
                PackedFrame raw{};
                if (!readPacked(bytes, frameCursor, raw)) { out.edits.clear(); return false; }
                edit.beforeLocal = SceneFrame::fromRaw(raw, befLocM);
                if (isExactIdentitySceneFrame(edit.beforeLocal)) { out.edits.clear(); return false; }
            }
            if (aftLocId) {
                if (aftLocM != 0u) { out.edits.clear(); return false; }
            } else {
                PackedFrame raw{};
                if (!readPacked(bytes, frameCursor, raw)) { out.edits.clear(); return false; }
                edit.afterLocal = SceneFrame::fromRaw(raw, aftLocM);
                if (isExactIdentitySceneFrame(edit.afterLocal)) { out.edits.clear(); return false; }
            }
        } else if (befLocId || aftLocId || befLocM != 0u || aftLocM != 0u) {
            out.edits.clear();
            return false;
        }

        edit.beforePivotPresent = (packed & BeforePivotPresent) != 0u;
        edit.afterPivotPresent  = (packed & AfterPivotPresent) != 0u;
        if (edit.mask & Pivot) {
            if (edit.beforePivotPresent) {
                PackedFrame raw{};
                if (!readPacked(bytes, frameCursor, raw)) { out.edits.clear(); return false; }
                edit.beforePivot = SceneFrame::fromRaw(raw, befPivM);
            } else if (befPivM != 0u) {
                out.edits.clear();
                return false;
            }
            if (edit.afterPivotPresent) {
                PackedFrame raw{};
                if (!readPacked(bytes, frameCursor, raw)) { out.edits.clear(); return false; }
                edit.afterPivot = SceneFrame::fromRaw(raw, aftPivM);
            } else if (aftPivM != 0u) {
                out.edits.clear();
                return false;
            }
            pivotOwners.insert(edit.owner);
        } else if (edit.beforePivotPresent || edit.afterPivotPresent || befPivM != 0u || aftPivM != 0u) {
            out.edits.clear();
            return false;
        }

        edit.beforeProjPresent = (packed & BeforeProjPresent) != 0u;
        edit.afterProjPresent  = (packed & AfterProjPresent) != 0u;
        if (edit.mask & Projection) {
            if (edit.beforeProjPresent && !readPacked(bytes, frameCursor, edit.beforeProj)) {
                out.edits.clear();
                return false;
            }
            if (edit.afterProjPresent && !readPacked(bytes, frameCursor, edit.afterProj)) {
                out.edits.clear();
                return false;
            }
        } else if (edit.beforeProjPresent || edit.afterProjPresent) {
            out.edits.clear();
            return false;
        }

        if (!validTransformEdit(edit)) { out.edits.clear(); return false; }
        if (editCount > 8u) {
            if (!seenEdits.insert(edit.owner).second) { out.edits.clear(); return false; }
        } else {
            for (u32 j = 0u; j < i; ++j) {
                if (out.edits[j].owner == edit.owner) { out.edits.clear(); return false; }
            }
        }
        computedSummary |= edit.mask;
        out.edits.push_back(edit);
    }

    out.frozenPivots.reserve(frozenCount);
    std::unordered_set<Guid128, Guid128Hash> seenFrozen;
    if (frozenCount > 8u) seenFrozen.reserve(frozenCount);
    size_t fCur = frozFlagsOff;
    for (u32 i = 0u; i < frozenCount; ++i) {
        u32 fflags = 0u;
        if (!readU32(bytes, fCur, fflags) || (fflags & ~0xFu) != 0u) {
            out.edits.clear();
            out.frozenPivots.clear();
            return false;
        }
        FrozenPivot fp{};
        fp.owner    = Guid128::fromWireBytes(bytes.data() + frozGuidsOff + static_cast<size_t>(i) * 16u);
        fp.hasFrame = (fflags & FrozenHasFrame) != 0u;
        const u8 mAxes = static_cast<u8>((fflags >> 1u) & 7u);
        if (fp.hasFrame) {
            PackedFrame raw{};
            if (!readPacked(bytes, frameCursor, raw)) {
                out.edits.clear();
                out.frozenPivots.clear();
                return false;
            }
            fp.frame = SceneFrame::fromRaw(raw, mAxes);
        } else if (mAxes != 0u) {
            out.edits.clear();
            out.frozenPivots.clear();
            return false;
        }
        if (!validFrozenPivot(fp) || pivotOwners.contains(fp.owner)) {
            out.edits.clear();
            out.frozenPivots.clear();
            return false;
        }
        if (frozenCount > 8u) {
            if (!seenFrozen.insert(fp.owner).second) {
                out.edits.clear();
                out.frozenPivots.clear();
                return false;
            }
        } else {
            for (u32 j = 0u; j < i; ++j) {
                if (out.frozenPivots[j].owner == fp.owner) {
                    out.edits.clear();
                    out.frozenPivots.clear();
                    return false;
                }
            }
        }
        out.frozenPivots.push_back(fp);
    }

    if (frameCursor != bytes.size() || computedSummary != summary) {
        out.edits.clear();
        out.frozenPivots.clear();
        return false;
    }
    return true;
}

} // namespace frame::editor::transform

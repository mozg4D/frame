#include "scene/cloner.hpp"

namespace frame {

namespace {

Vec3d safeUnitVec(const Vec3d& v, const Vec3d& fallback) {
    const f64 mx = std::max({std::abs(v.x), std::abs(v.y), std::abs(v.z)});
    if (!(mx > 0.0) || !std::isfinite(mx)) return fallback;
    const Vec3d s = v * (1.0 / mx);
    const f64 sl = length(s);
    if (!(sl > 0.0) || !std::isfinite(sl)) return fallback;
    return s * (1.0 / sl);
}

} // namespace

std::optional<std::pair<u64,u64>> clonerPathIndices(f64 length, f64 step, f64 offset, bool closed) {
    if (!std::isfinite(length) || !std::isfinite(step) || !std::isfinite(offset) ||
        length <= 0 || step <= 0) return {};
    const f64 nominal = std::max(1.0, std::floor(length / step + 1e-10) + (closed ? 0 : 1));
    if (!std::isfinite(nominal) || nominal > 9007199254740991.0) return {};
    const auto count = static_cast<u64>(nominal);
    if (closed) return std::pair<u64,u64>{0, count};
    auto boundary = [&](bool end) {
        u64 lo = 0, hi = count;
        while (lo < hi) {
            const u64 mid = lo + (hi - lo) / 2;
            const f64 d = static_cast<f64>(mid) * step + offset;
            if (end ? d > length + 1e-9 : d >= 0.0) hi = mid;
            else lo = mid + 1;
        }
        return lo;
    };
    return std::pair{boundary(false), boundary(true)};
}

Mat4d clonerPathFrame(Vec3d a, Vec3d b, f64 start, f64 end, f64 distance, bool tangent) {
    // Keep the web endpoint tolerance, including its tiny extrapolation past
    // the last point on open paths. The sampled polyline is in millimetres.
    const Vec3d direction = b - a;
    const Vec3d point = a + direction * ((distance - start) / (end > start ? end - start : 1.0));
    return tangent ? placementFrame(point, direction) : Mat4d::translation(point);
}

Mat4d placementFrame(Vec3d point, Vec3d direction, bool normalMode) {
    const Vec3d x = safeUnitVec(direction, Vec3d{1.0, 0.0, 0.0});
    const Vec3d up = (std::abs(x.y) < 0.95) ? Vec3d{0.0, 1.0, 0.0} : Vec3d{0.0, 0.0, 1.0};
    const Vec3d z = safeUnitVec(cross(x, up), Vec3d{0.0, 0.0, 1.0});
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
}

bool buildSurfaceCofactorMeasure(const Mat4d& world, f64 outCols9[9]) {
    if (!outCols9) return false;
    f64 maxAbs = 0.0;
    for (int col = 0; col < 3; ++col) {
        for (int row = 0; row < 3; ++row) {
            const f64 v = std::abs(world.m[col * 4 + row]);
            if (!std::isfinite(v)) return false;
            if (v > maxAbs) maxAbs = v;
        }
    }
    if (!(maxAbs > 0.0)) return false;
    const f64 invS = 1.0 / maxAbs;
    const Vec3d a0{world.m[0] * invS, world.m[1] * invS, world.m[2] * invS};
    const Vec3d a1{world.m[4] * invS, world.m[5] * invS, world.m[6] * invS};
    const Vec3d a2{world.m[8] * invS, world.m[9] * invS, world.m[10] * invS};
    const Vec3d c0 = cross(a1, a2);
    const Vec3d c1 = cross(a2, a0);
    const Vec3d c2 = cross(a0, a1);
    const f64 largest = std::max({length(c0), length(c1), length(c2)});
    if (!(largest > 1e-18) || !std::isfinite(largest)) return false;
    const f64 invL = 1.0 / largest;
    outCols9[0] = c0.x * invL; outCols9[1] = c0.y * invL; outCols9[2] = c0.z * invL;
    outCols9[3] = c1.x * invL; outCols9[4] = c1.y * invL; outCols9[5] = c1.z * invL;
    outCols9[6] = c2.x * invL; outCols9[7] = c2.y * invL; outCols9[8] = c2.z * invL;
    return true;
}

Mat4d surfaceSampleWorldFrame(const Mat4d& targetWorld,
                              const Mat4d& invTargetWorld,
                              Vec3d localPos,
                              Vec3d localUnitN) {
    const Vec3d worldPt = targetWorld.transformPoint(localPos);
    const Vec3d rawY{
        localUnitN.x * invTargetWorld.m[0] + localUnitN.y * invTargetWorld.m[1] + localUnitN.z * invTargetWorld.m[2],
        localUnitN.x * invTargetWorld.m[4] + localUnitN.y * invTargetWorld.m[5] + localUnitN.z * invTargetWorld.m[6],
        localUnitN.x * invTargetWorld.m[8] + localUnitN.y * invTargetWorld.m[9] + localUnitN.z * invTargetWorld.m[10],
    };
    const Vec3d y = safeUnitVec(rawY, Vec3d{0.0, 1.0, 0.0});
    const Mat4d pf = placementFrame({0.0, 0.0, 0.0}, localUnitN, true);
    const Vec3d localTan{pf.m[0], pf.m[1], pf.m[2]};
    // Scale-normalize transformed tangent before crossing with y to prevent overflow/underflow at 1e±160.
    const Vec3d tanW = safeUnitVec(targetWorld.transformVector(localTan), Vec3d{0.0, 0.0, 0.0});
    const Vec3d cr = cross(tanW, y);
    const f64 zl = length(cr);
    Vec3d z;
    if (zl > 1e-12 && std::isfinite(zl)) {
        z = cr * (1.0 / zl);
    } else {
        const Vec3d fb = cross(std::abs(y.x) < 0.8 ? Vec3d{1.0, 0.0, 0.0} : Vec3d{0.0, 0.0, 1.0}, y);
        z = safeUnitVec(fb, Vec3d{0.0, 0.0, 1.0});
    }
    const Vec3d x = cross(y, z);
    Mat4d wf = Mat4d::identity();
    wf.m[0] = x.x;  wf.m[1] = x.y;  wf.m[2]  = x.z;
    wf.m[4] = y.x;  wf.m[5] = y.y;  wf.m[6]  = y.z;
    wf.m[8] = z.x;  wf.m[9] = z.y;  wf.m[10] = z.z;
    wf.m[12] = worldPt.x; wf.m[13] = worldPt.y; wf.m[14] = worldPt.z;
    return wf;
}

Mat4d surfaceSampleToClonerFrame(const Mat4d& targetWorld,
                                 const Mat4d& invTargetWorld,
                                 const Mat4d& invClonerWorld,
                                 Vec3d localPos,
                                 Vec3d localUnitN) {
    return Mat4d::mulAffine(invClonerWorld, surfaceSampleWorldFrame(targetWorld, invTargetWorld, localPos, localUnitN));
}

Mat4d clonerFamilyPivotCancel(const Mat4d& familyRootWorld, const Mat4d& familyRootPivot) {
    return Mat4d::translation(familyRootWorld.transformPoint(familyRootPivot.translationVec()) * -1.0);
}

Mat4d clonerFamilyPivotCanceledFrame(const Mat4d& familyRootWorld, const Mat4d& familyRootPivot) {
    Mat4d out = familyRootWorld;
    const Vec3d p = familyRootPivot.translationVec();
    out.m[12] = -(familyRootWorld.m[0] * p.x + familyRootWorld.m[4] * p.y + familyRootWorld.m[8]  * p.z);
    out.m[13] = -(familyRootWorld.m[1] * p.x + familyRootWorld.m[5] * p.y + familyRootWorld.m[9]  * p.z);
    out.m[14] = -(familyRootWorld.m[2] * p.x + familyRootWorld.m[6] * p.y + familyRootWorld.m[10] * p.z);
    return out;
}

bool ClonerPathPlan::reset(f64 step, f64 offset, bool tangent, f64 outCoordScale, const char** outError) {
    rows_.clear();
    totalPlacements_ = 0;
    if (!(step > 0.0) || !std::isfinite(step) || !std::isfinite(offset) ||
        !(outCoordScale > 0.0) || !std::isfinite(outCoordScale)) {
        if (outError) *outError = "Cloner spline Step must be finite and positive and Offset finite";
        return false;
    }
    step_ = step;
    offset_ = offset;
    tangent_ = tangent;
    outCoordScale_ = outCoordScale;
    return true;
}

bool ClonerPathPlan::addPolyline(const f64* xyzPoints, u32 pointCount, const Mat4d& targetToCloner, bool closed, const char** outError) {
    if (pointCount < 2u) return true;
    if (!xyzPoints) {
        if (outError) *outError = "Invalid Cloner spline polyline pointer";
        return false;
    }
    std::vector<Vec3d> pts;
    pts.reserve(pointCount);
    for (u32 i = 0; i < pointCount; ++i) {
        const Vec3d lp{xyzPoints[i * 3u + 0u], xyzPoints[i * 3u + 1u], xyzPoints[i * 3u + 2u]};
        if (!std::isfinite(lp.x) || !std::isfinite(lp.y) || !std::isfinite(lp.z)) {
            if (outError) *outError = "Cloner spline placement path contains non-finite coordinates";
            return false;
        }
        const Vec3d gp = targetToCloner.transformPoint(lp);
        if (!std::isfinite(gp.x) || !std::isfinite(gp.y) || !std::isfinite(gp.z)) {
            if (outError) *outError = "Cloner spline placement path contains non-finite coordinates";
            return false;
        }
        if (pts.empty() || gp.x != pts.back().x || gp.y != pts.back().y || gp.z != pts.back().z) {
            pts.push_back(gp);
        }
    }
    if (pts.size() < 2u) return true;

    std::vector<f64> lengths(pts.size(), 0.0);
    for (size_t i = 1; i < pts.size(); ++i) {
        const Vec3d delta = pts[i] - pts[i - 1];
        const f64 d2 = dot(delta, delta);
        lengths[i] = lengths[i - 1] + (std::isnormal(d2) ? std::sqrt(d2) : std::hypot(delta.x, delta.y, delta.z));
    }
    const f64 distance = lengths.back();
    if (!(distance > 0.0) || !std::isfinite(distance)) {
        if (outError) *outError = "Cloner spline placement path length is not finite and positive";
        return false;
    }
    const auto range = clonerPathIndices(distance, step_, offset_, closed);
    if (!range) {
        if (outError) *outError = "Cloner spline placement indices exceed safe integer precision";
        return false;
    }
    const u64 count = range->second - range->first;
    if (count == 0u) return true;
    constexpr u64 kMaxSafe = 9007199254740991ull;
    if (count > kMaxSafe - totalPlacements_) {
        if (outError) *outError = "Cloner spline placement count exceeds safe integer precision";
        return false;
    }
    ClonerPathSequence seq{};
    seq.points = std::move(pts);
    seq.lengths = std::move(lengths);
    seq.distance = distance;
    seq.closed = closed;
    seq.first = range->first;
    seq.start = totalPlacements_;
    totalPlacements_ += count;
    rows_.push_back(std::move(seq));
    return true;
}

Mat4d ClonerPathPlan::sampleFrame(u64 placementIndex) const {
    if (rows_.empty() || placementIndex >= totalPlacements_) return Mat4d::identity();
    size_t a = 0, b = rows_.size() - 1;
    while (a < b) {
        const size_t j = a + (b - a + 1) / 2;
        if (rows_[j].start <= placementIndex) a = j;
        else b = j - 1;
    }
    const auto& row = rows_[a];
    f64 d = static_cast<f64>(row.first + (placementIndex - row.start)) * step_;
    if (row.closed) {
        // A large offset can erase the spacing entirely if added before wrapping.
        const f64 shift = std::fmod(offset_, row.distance);
        if (shift > 0 && d >= row.distance - shift) d -= row.distance - shift;
        else d += shift;
        if (d < 0) d += row.distance;
        if (d >= row.distance) d -= row.distance;
    } else d += offset_;
    size_t lo = 1, hi = row.points.size() - 1;
    while (lo < hi) {
        const size_t j = lo + (hi - lo) / 2;
        if (row.lengths[j] < d) lo = j + 1;
        else hi = j;
    }
    Mat4d frame = clonerPathFrame(row.points[lo - 1], row.points[lo], row.lengths[lo - 1], row.lengths[lo], d, tangent_);
    if (outCoordScale_ != 1.0) {
        frame.m[12] *= outCoordScale_;
        frame.m[13] *= outCoordScale_;
        frame.m[14] *= outCoordScale_;
    }
    return frame;
}

ClonerPlacements::ClonerPlacements(const ClonerParams& p, u32 total, u32 first, u32 stride)
    : params_(p), total_(std::max(1u, total)), index_(first), stride_(stride), seed_(p.seed) {
    const auto active = [](Vec3d v) { return v.x != 0 || v.y != 0 || v.z != 0; };
    random_ = active(p.randomPos) || active(p.randomAngleDeg) || active(p.randomScale);
    if (random_) {
        auto [mul, add] = lcg32Jump(9ull * static_cast<u64>(first));
        seed_ = mul * seed_ + add;
        auto skip = lcg32Jump(9ull * static_cast<u64>(stride - 1u));
        skipMul_ = skip.first;
        skipAdd_ = skip.second;
    }
}

bool ClonerPlacements::next(const Mat4d& source, Mat4d& out, const Mat4d* sample) {
    const auto& p = params_;
    const u32 i = index_;
    index_ += stride_;
    Mat4d localM;
    if (sample) {
        localM = *sample;
    } else if (p.mode == ClonerMode::Grid) {
        const u32 nx = std::max(1u, p.countX), ny = std::max(1u, p.countY), nz = std::max(1u, p.countZ);
        localM = Mat4d::translation({
            ((i % nx) - 0.5 * (nx - 1u)) * p.spacing.x,
            ((i / nx) % ny - 0.5 * (ny - 1u)) * p.spacing.y,
            ((i / nx) / ny - 0.5 * (nz - 1u)) * p.spacing.z
        });
    } else if (p.mode == ClonerMode::Linear) {
        localM = Mat4d::translation(p.spacing * static_cast<f64>(i));
    } else {
        const f64 angle = std::lerp(p.startAngleDeg, p.endAngleDeg, static_cast<f64>(i) / total_) * (kPiD / 180.0);
        const f64 s = std::sin(angle), c = std::cos(angle);
        const Vec3d center{p.radius * c, 0, p.radius * s};
        localM = p.alignToCircle ? placementFrame(center, {-s, 0, c}) : Mat4d::translation(center);
    }
    if (random_) {
        auto randSym = [&]() -> f64 {
            seed_ = seed_ * 1664525u + 1013904223u;
            return static_cast<f64>(seed_) / 2147483648.0 - 1.0;
        };
        const f64 rx = randSym() * p.randomAngleDeg.x * (kPiD / 180.0);
        const f64 ry = randSym() * p.randomAngleDeg.y * (kPiD / 180.0);
        const f64 rz = randSym() * p.randomAngleDeg.z * (kPiD / 180.0);
        Mat4d variation = Mat4d::mulAffine(Mat4d::mulAffine(Mat4d::rotationX(rx), Mat4d::rotationY(ry)), Mat4d::rotationZ(rz));
        const f64 sx0 = std::max(1e-6, 1.0 + randSym() * p.randomScale.x / 100.0);
        const f64 sy0 = std::max(1e-6, 1.0 + randSym() * p.randomScale.y / 100.0);
        const f64 sz0 = std::max(1e-6, 1.0 + randSym() * p.randomScale.z / 100.0);
        const f64 sx = sx0;
        const f64 sy = p.uniformScale ? sx0 : sy0;
        const f64 sz = p.uniformScale ? sx0 : sz0;
        for (int c = 0; c < 3; ++c) {
            variation.m[0 + c] *= sx;
            variation.m[4 + c] *= sy;
            variation.m[8 + c] *= sz;
        }
        localM = Mat4d::mulAffine(localM, variation);
        localM.m[12] += randSym() * p.randomPos.x;
        localM.m[13] += randSym() * p.randomPos.y;
        localM.m[14] += randSym() * p.randomPos.z;
        seed_ = skipMul_ * seed_ + skipAdd_;
    }
    out = Mat4d::mulAffine(localM, source);
    return out.finite();
}

} // namespace frame

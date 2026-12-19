#include "scene/cloner.hpp"

namespace frame {

std::optional<std::pair<u64,u64>> clonerPathIndices(f64 length, f64 step, f64 offset, bool closed) {
    if (!std::isfinite(length) || !std::isfinite(step) || !std::isfinite(offset) ||
        length <= 0 || step <= 0) return {};
    const f64 nominal = std::max(1.0, std::floor(length / step + 1e-10) + (closed ? 0 : 1));
    if (nominal > 9007199254740991.0) return {};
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
}

bool buildSurfaceCofactorMeasure(const Mat4d& world, f64 outCols9[9]) {
    if (!outCols9) return false;
    const Vec3d a0{world.m[0], world.m[1], world.m[2]};
    const Vec3d a1{world.m[4], world.m[5], world.m[6]};
    const Vec3d a2{world.m[8], world.m[9], world.m[10]};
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
    return wf;
}

Mat4d surfaceSampleToClonerFrame(const Mat4d& targetWorld,
                                 const Mat4d& invTargetWorld,
                                 const Mat4d& invClonerWorld,
                                 Vec3d localPos,
                                 Vec3d localUnitN) {
    return Mat4d::mulAffine(invClonerWorld, surfaceSampleWorldFrame(targetWorld, invTargetWorld, localPos, localUnitN));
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

Mat4d ClonerPlacements::next(const Mat4d* sample) {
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
        const f64 angle = p.startAngleDeg * kPiD / 180.0 + i * (p.endAngleDeg - p.startAngleDeg) * kPiD / 180.0 / total_;
        const f64 s = std::sin(angle), c = std::cos(angle);
        const Vec3d center{p.radius * c, 0, p.radius * s};
        localM = p.alignToCircle ? placementFrame(center, {-s, 0, c}) : Mat4d::translation(center);
    }
    if (!random_) return localM;
    auto randSym = [&]() -> f64 {
        seed_ = seed_ * 1664525u + 1013904223u;
        return static_cast<f64>(seed_) / 2147483648.0 - 1.0;
    };
    const f64 rx = randSym() * p.randomAngleDeg.x * kPiD / 180.0;
    const f64 ry = randSym() * p.randomAngleDeg.y * kPiD / 180.0;
    const f64 rz = randSym() * p.randomAngleDeg.z * kPiD / 180.0;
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
    return localM;
}

} // namespace frame

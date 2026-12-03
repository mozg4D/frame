#include "geometry/primitives.hpp"

#include <cmath>

namespace frame::primitives {

namespace {

void pushQuad(CanonicalMesh& m, Vec3f a, Vec3f b, Vec3f c, Vec3f d, Vec3f n) {
    const u32 base = static_cast<u32>(m.positions.size());
    m.positions.push_back(a); m.normals.push_back(n); m.uvs.push_back({0.0f, 0.0f});
    m.positions.push_back(b); m.normals.push_back(n); m.uvs.push_back({1.0f, 0.0f});
    m.positions.push_back(c); m.normals.push_back(n); m.uvs.push_back({1.0f, 1.0f});
    m.positions.push_back(d); m.normals.push_back(n); m.uvs.push_back({0.0f, 1.0f});
    m.indices.push_back(base + 0); m.indices.push_back(base + 1); m.indices.push_back(base + 2);
    m.indices.push_back(base + 0); m.indices.push_back(base + 2); m.indices.push_back(base + 3);
}

void pushTri(CanonicalMesh& m, Vec3f a, Vec3f b, Vec3f c) {
    const Vec3f n = normalize(cross(b - a, c - a));
    const u32 base = static_cast<u32>(m.positions.size());
    m.positions.push_back(a); m.normals.push_back(n); m.uvs.push_back({0.0f, 0.0f});
    m.positions.push_back(b); m.normals.push_back(n); m.uvs.push_back({1.0f, 0.0f});
    m.positions.push_back(c); m.normals.push_back(n); m.uvs.push_back({0.5f, 1.0f});
    m.indices.push_back(base + 0); m.indices.push_back(base + 1); m.indices.push_back(base + 2);
}

} // namespace

CanonicalMesh makeBeveledBox(f32 sx, f32 sy, f32 sz, f32 bevel) {
    CanonicalMesh m;
    m.name = "BeveledBox";
    const f32 hx = sx * 0.5f, hy = sy * 0.5f, hz = sz * 0.5f;
    const f32 b = std::min({bevel, hx * 0.35f, hy * 0.35f, hz * 0.35f});
    const f32 ix = hx - b, iy = hy - b, iz = hz - b;

    // 6 main faces (CCW outward)
    pushQuad(m, {-ix, -iy,  hz}, { ix, -iy,  hz}, { ix,  iy,  hz}, {-ix,  iy,  hz}, { 0,  0,  1}); // +Z
    pushQuad(m, { ix, -iy, -hz}, {-ix, -iy, -hz}, {-ix,  iy, -hz}, { ix,  iy, -hz}, { 0,  0, -1}); // -Z
    pushQuad(m, { hx, -iy,  iz}, { hx, -iy, -iz}, { hx,  iy, -iz}, { hx,  iy,  iz}, { 1,  0,  0}); // +X
    pushQuad(m, {-hx, -iy, -iz}, {-hx, -iy,  iz}, {-hx,  iy,  iz}, {-hx,  iy, -iz}, {-1,  0,  0}); // -X
    pushQuad(m, {-ix,  hy,  iz}, { ix,  hy,  iz}, { ix,  hy, -iz}, {-ix,  hy, -iz}, { 0,  1,  0}); // +Y
    pushQuad(m, {-ix, -hy, -iz}, { ix, -hy, -iz}, { ix, -hy,  iz}, {-ix, -hy,  iz}, { 0, -1,  0}); // -Y

    // 12 chamfer strips
    auto quadAuto = [&](Vec3f a, Vec3f b0, Vec3f c, Vec3f d) {
        Vec3f n = normalize(cross(b0 - a, c - a));
        pushQuad(m, a, b0, c, d, n);
    };
    // Top 4 bevels
    quadAuto({-ix,  iy,  hz}, { ix,  iy,  hz}, { ix,  hy,  iz}, {-ix,  hy,  iz});
    quadAuto({ ix,  iy, -hz}, {-ix,  iy, -hz}, {-ix,  hy, -iz}, { ix,  hy, -iz});
    quadAuto({ hx,  iy,  iz}, { hx,  iy, -iz}, { ix,  hy, -iz}, { ix,  hy,  iz});
    quadAuto({-hx,  iy, -iz}, {-hx,  iy,  iz}, {-ix,  hy,  iz}, {-ix,  hy, -iz});
    // Bottom 4 bevels
    quadAuto({ ix, -iy,  hz}, {-ix, -iy,  hz}, {-ix, -hy,  iz}, { ix, -hy,  iz});
    quadAuto({-ix, -iy, -hz}, { ix, -iy, -hz}, { ix, -hy, -iz}, {-ix, -hy, -iz});
    quadAuto({ hx, -iy, -iz}, { hx, -iy,  iz}, { ix, -hy,  iz}, { ix, -hy, -iz});
    quadAuto({-hx, -iy,  iz}, {-hx, -iy, -iz}, {-ix, -hy, -iz}, {-ix, -hy,  iz});
    // Vertical 4 bevels
    quadAuto({ ix, -iy,  hz}, { hx, -iy,  iz}, { hx,  iy,  iz}, { ix,  iy,  hz});
    quadAuto({-hx, -iy,  iz}, {-ix, -iy,  hz}, {-ix,  iy,  hz}, {-hx,  iy,  iz});
    quadAuto({ hx, -iy, -iz}, { ix, -iy, -hz}, { ix,  iy, -hz}, { hx,  iy, -iz});
    quadAuto({-ix, -iy, -hz}, {-hx, -iy, -iz}, {-hx,  iy, -iz}, {-ix,  iy, -hz});

    // 8 corner triangles
    pushTri(m, { ix,  iy,  hz}, { hx,  iy,  iz}, { ix,  hy,  iz});
    pushTri(m, {-hx,  iy,  iz}, {-ix,  iy,  hz}, {-ix,  hy,  iz});
    pushTri(m, { hx,  iy, -iz}, { ix,  iy, -hz}, { ix,  hy, -iz});
    pushTri(m, {-ix,  iy, -hz}, {-hx,  iy, -iz}, {-ix,  hy, -iz});

    pushTri(m, { hx, -iy,  iz}, { ix, -iy,  hz}, { ix, -hy,  iz});
    pushTri(m, {-ix, -iy,  hz}, {-hx, -iy,  iz}, {-ix, -hy,  iz});
    pushTri(m, { ix, -iy, -hz}, { hx, -iy, -iz}, { ix, -hy, -iz});
    pushTri(m, {-hx, -iy, -iz}, {-ix, -iy, -hz}, {-ix, -hy, -iz});

    m.recomputeBounds();
    return m;
}

CanonicalMesh makeSphere(f32 radius, u32 segU, u32 segV) {
    CanonicalMesh m;
    m.name = "Sphere";
    for (u32 v = 0; v <= segV; ++v) {
        const f32 tv = static_cast<f32>(v) / static_cast<f32>(segV);
        const f32 phi = tv * kPiF;
        const f32 sp = std::sin(phi), cp = std::cos(phi);
        for (u32 u = 0; u <= segU; ++u) {
            const f32 tu = static_cast<f32>(u) / static_cast<f32>(segU);
            const f32 theta = (u == segU) ? 0.0f : (tu * 2.0f * kPiF);
            const Vec3f n{sp * std::cos(theta), cp, sp * std::sin(theta)};
            m.positions.push_back(n * radius);
            m.normals.push_back(n);
            m.uvs.push_back({tu, tv});
        }
    }
    const u32 ring = segU + 1;
    for (u32 v = 0; v < segV; ++v) {
        for (u32 u = 0; u < segU; ++u) {
            const u32 a = v * ring + u;
            const u32 b = a + 1;
            const u32 c = (v + 1) * ring + u;
            const u32 d = c + 1;
            if (v > 0) {
                m.indices.push_back(a); m.indices.push_back(b); m.indices.push_back(c);
            }
            if (v < segV - 1) {
                m.indices.push_back(b); m.indices.push_back(d); m.indices.push_back(c);
            }
        }
    }
    m.recomputeBounds();
    return m;
}

CanonicalMesh makeTorus(f32 majorR, f32 minorR, u32 segU, u32 segV) {
    CanonicalMesh m;
    m.name = "Torus";
    for (u32 u = 0; u <= segU; ++u) {
        const f32 tu = static_cast<f32>(u) / static_cast<f32>(segU);
        const f32 theta = (u == segU) ? 0.0f : (tu * 2.0f * kPiF);
        const f32 ct = std::cos(theta), st = std::sin(theta);
        for (u32 v = 0; v <= segV; ++v) {
            const f32 tv = static_cast<f32>(v) / static_cast<f32>(segV);
            const f32 phi = (v == segV) ? 0.0f : (tv * 2.0f * kPiF);
            const f32 cp = std::cos(phi), sp = std::sin(phi);
            const f32 r = majorR + minorR * cp;
            m.positions.push_back({r * ct, minorR * sp, r * st});
            m.normals.push_back(normalize(Vec3f{cp * ct, sp, cp * st}));
            m.uvs.push_back({tu, tv});
        }
    }
    const u32 stride = segV + 1;
    for (u32 u = 0; u < segU; ++u) {
        for (u32 v = 0; v < segV; ++v) {
            const u32 a = u * stride + v;
            const u32 b = (u + 1) * stride + v;
            const u32 c = b + 1;
            const u32 d = a + 1;
            m.indices.push_back(a); m.indices.push_back(d); m.indices.push_back(b);
            m.indices.push_back(b); m.indices.push_back(d); m.indices.push_back(c);
        }
    }
    m.recomputeBounds();
    return m;
}

CanonicalMesh makeCylinder(f32 radius, f32 height, u32 segs) {
    CanonicalMesh m;
    m.name = "Cylinder";
    const f32 hy = height * 0.5f;
    // Side wall
    const u32 sideBase = static_cast<u32>(m.positions.size());
    for (u32 i = 0; i <= segs; ++i) {
        const f32 t = static_cast<f32>(i) / static_cast<f32>(segs);
        const f32 a = (i == segs) ? 0.0f : (t * 2.0f * kPiF);
        const f32 ca = std::cos(a), sa = std::sin(a);
        const Vec3f n{ca, 0.0f, sa};
        m.positions.push_back({radius * ca, -hy, radius * sa}); m.normals.push_back(n); m.uvs.push_back({t, 0.0f});
        m.positions.push_back({radius * ca,  hy, radius * sa}); m.normals.push_back(n); m.uvs.push_back({t, 1.0f});
    }
    for (u32 i = 0; i < segs; ++i) {
        const u32 b0 = sideBase + i * 2;
        const u32 t0 = b0 + 1;
        const u32 b1 = b0 + 2;
        const u32 t1 = b0 + 3;
        m.indices.push_back(b0); m.indices.push_back(t0); m.indices.push_back(b1);
        m.indices.push_back(b1); m.indices.push_back(t0); m.indices.push_back(t1);
    }
    // Top & bottom caps
    auto addCap = [&](f32 y, Vec3f n, bool flip) {
        const u32 center = static_cast<u32>(m.positions.size());
        m.positions.push_back({0.0f, y, 0.0f}); m.normals.push_back(n); m.uvs.push_back({0.5f, 0.5f});
        for (u32 i = 0; i <= segs; ++i) {
            const f32 a = (i == segs) ? 0.0f : ((static_cast<f32>(i) / static_cast<f32>(segs)) * 2.0f * kPiF);
            const f32 ca = std::cos(a), sa = std::sin(a);
            m.positions.push_back({radius * ca, y, radius * sa});
            m.normals.push_back(n);
            m.uvs.push_back({0.5f + 0.5f * ca, 0.5f + 0.5f * sa});
        }
        for (u32 i = 0; i < segs; ++i) {
            const u32 p0 = center + 1 + i;
            const u32 p1 = center + 2 + i;
            if (flip) {
                m.indices.push_back(center); m.indices.push_back(p0); m.indices.push_back(p1);
            } else {
                m.indices.push_back(center); m.indices.push_back(p1); m.indices.push_back(p0);
            }
        }
    };
    addCap( hy, {0,  1, 0}, false);
    addCap(-hy, {0, -1, 0}, true);
    m.recomputeBounds();
    return m;
}

CanonicalMesh makeHeroTorusKnot(f32 radius, u32 tubularSegs, u32 radialSegs) {
    CanonicalMesh m;
    m.name = "HeroTorusKnot";
    const f32 p = 3.0f, q = 5.0f;
    const f32 tubeR = radius * 0.22f;

    auto knotPos = [&](f32 t) -> Vec3f {
        const f32 pt = p * t;
        const f32 qt = q * t;
        const f32 r = radius * (0.65f + 0.35f * std::cos(qt));
        return {r * std::cos(pt), radius * 0.42f * std::sin(qt), r * std::sin(pt)};
    };

    for (u32 i = 0; i <= tubularSegs; ++i) {
        const f32 u = static_cast<f32>(i) / static_cast<f32>(tubularSegs);
        const f32 t = (i == tubularSegs) ? 0.0f : (u * 2.0f * kPiF);
        const Vec3f c = knotPos(t);
        const Vec3f cNext = knotPos(t + 1e-3f);
        const Vec3f T = normalize(cNext - c);
        Vec3f N = normalize(cross(T, Vec3f{0.0f, 1.0f, 0.0f}));
        if (length(N) < 0.01f) N = {1.0f, 0.0f, 0.0f};
        const Vec3f B = normalize(cross(T, N));

        for (u32 j = 0; j <= radialSegs; ++j) {
            const f32 v = static_cast<f32>(j) / static_cast<f32>(radialSegs);
            const f32 a = (j == radialSegs) ? 0.0f : (v * 2.0f * kPiF);
            const Vec3f n = normalize(N * std::cos(a) + B * std::sin(a));
            m.positions.push_back(c + n * tubeR);
            m.normals.push_back(n);
            m.uvs.push_back({u * 8.0f, v});
        }
    }

    const u32 stride = radialSegs + 1;
    for (u32 i = 0; i < tubularSegs; ++i) {
        for (u32 j = 0; j < radialSegs; ++j) {
            const u32 a = i * stride + j;
            const u32 b = (i + 1) * stride + j;
            const u32 c = b + 1;
            const u32 d = a + 1;
            m.indices.push_back(a); m.indices.push_back(d); m.indices.push_back(b);
            m.indices.push_back(b); m.indices.push_back(d); m.indices.push_back(c);
        }
    }

    m.recomputeBounds();
    return m;
}

} // namespace frame::primitives

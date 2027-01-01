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
    m.triEdgeFlags.push_back(5u); // ab|bc (perimeter, omit c-a diagonal)
    m.triEdgeFlags.push_back(3u); // bc|ca (perimeter, omit a-c diagonal)
}

void pushTri(CanonicalMesh& m, Vec3f a, Vec3f b, Vec3f c) {
    const Vec3f n = normalize(cross(b - a, c - a));
    const u32 base = static_cast<u32>(m.positions.size());
    m.positions.push_back(a); m.normals.push_back(n); m.uvs.push_back({0.0f, 0.0f});
    m.positions.push_back(b); m.normals.push_back(n); m.uvs.push_back({1.0f, 0.0f});
    m.positions.push_back(c); m.normals.push_back(n); m.uvs.push_back({0.5f, 1.0f});
    m.indices.push_back(base + 0); m.indices.push_back(base + 1); m.indices.push_back(base + 2);
    m.triEdgeFlags.push_back(7u);
}

} // namespace

CanonicalMesh makeCube(f32 sx, f32 sy, f32 sz) {
    CanonicalMesh m;
    m.name = "Cube";
    m.hasAuthoredUv = false;
    const f32 hx = sx * 0.5f, hy = sy * 0.5f, hz = sz * 0.5f;
    pushQuad(m, {-hx, -hy,  hz}, { hx, -hy,  hz}, { hx,  hy,  hz}, {-hx,  hy,  hz}, { 0,  0,  1}); // +Z
    pushQuad(m, { hx, -hy, -hz}, {-hx, -hy, -hz}, {-hx,  hy, -hz}, { hx,  hy, -hz}, { 0,  0, -1}); // -Z
    pushQuad(m, { hx, -hy,  hz}, { hx, -hy, -hz}, { hx,  hy, -hz}, { hx,  hy,  hz}, { 1,  0,  0}); // +X
    pushQuad(m, {-hx, -hy, -hz}, {-hx, -hy,  hz}, {-hx,  hy,  hz}, {-hx,  hy, -hz}, {-1,  0,  0}); // -X
    pushQuad(m, {-hx,  hy,  hz}, { hx,  hy,  hz}, { hx,  hy, -hz}, {-hx,  hy, -hz}, { 0,  1,  0}); // +Y
    pushQuad(m, {-hx, -hy, -hz}, { hx, -hy, -hz}, { hx, -hy,  hz}, {-hx, -hy,  hz}, { 0, -1,  0}); // -Y
    m.recomputeBounds();
    return m;
}

CanonicalMesh makePlane(f32 sx, f32 sz, u32 segX, u32 segZ) {
    CanonicalMesh m;
    m.name = "Plane";
    m.hasAuthoredUv = false;
    segX = std::max(segX, 1u);
    segZ = std::max(segZ, 1u);
    const f32 hx = sx * 0.5f, hz = sz * 0.5f;
    for (u32 z = 0; z <= segZ; ++z) {
        const f32 vz = static_cast<f32>(z) / static_cast<f32>(segZ);
        for (u32 x = 0; x <= segX; ++x) {
            const f32 ux = static_cast<f32>(x) / static_cast<f32>(segX);
            m.positions.push_back({-hx + ux * sx, 0.0f, -hz + vz * sz});
            m.normals.push_back({0.0f, 1.0f, 0.0f});
            m.uvs.push_back({ux, vz});
        }
    }
    const u32 stride = segX + 1u;
    for (u32 z = 0; z < segZ; ++z) {
        for (u32 x = 0; x < segX; ++x) {
            const u32 a = z * stride + x;
            const u32 b = a + 1u;
            const u32 c = (z + 1u) * stride + x;
            const u32 d = c + 1u;
            m.indices.push_back(a); m.indices.push_back(c); m.indices.push_back(b);
            m.indices.push_back(b); m.indices.push_back(c); m.indices.push_back(d);
            m.triEdgeFlags.push_back(6u); // a-c (ab) and b-a (ca)
            m.triEdgeFlags.push_back(3u); // c-d (bc) and d-b (ca)
        }
    }
    m.recomputeBounds();
    return m;
}

CanonicalMesh makeTube(f32 outerR, f32 innerR, f32 height, u32 segs) {
    CanonicalMesh m;
    m.name = "Tube";
    m.hasAuthoredUv = false;
    segs = std::max(segs, 6u);
    const f32 rOut = std::max(outerR, 1e-9f);
    const f32 rIn  = std::clamp(innerR, 0.5e-9f, rOut * 0.99f);
    const f32 hy   = height * 0.5f;

    // Outer wall
    const u32 outBase = static_cast<u32>(m.positions.size());
    for (u32 i = 0; i <= segs; ++i) {
        const f32 t = static_cast<f32>(i) / static_cast<f32>(segs);
        const f32 a = (i == segs) ? 0.0f : (t * 2.0f * kPiF);
        const f32 ca = std::cos(a), sa = std::sin(a);
        const Vec3f n{ca, 0.0f, sa};
        m.positions.push_back({rOut * ca, -hy, rOut * sa}); m.normals.push_back(n); m.uvs.push_back({t, 0.0f});
        m.positions.push_back({rOut * ca,  hy, rOut * sa}); m.normals.push_back(n); m.uvs.push_back({t, 1.0f});
    }
    const u32 qStride = std::max(1u, segs / 4u);
    for (u32 i = 0; i < segs; ++i) {
        const u32 b0 = outBase + i * 2, t0 = b0 + 1, b1 = b0 + 2, t1 = b0 + 3;
        const bool s0 = (i % qStride) == 0u;
        const bool s1 = ((i + 1u) % qStride) == 0u;
        m.indices.push_back(b0); m.indices.push_back(t0); m.indices.push_back(b1);
        m.indices.push_back(b1); m.indices.push_back(t0); m.indices.push_back(t1);
        m.triEdgeFlags.push_back(static_cast<u8>(2u | (s0 ? 4u : 0u)));
        m.triEdgeFlags.push_back(static_cast<u8>(1u | (s1 ? 2u : 0u)));
    }

    // Inner wall (inward normals)
    const u32 inBase = static_cast<u32>(m.positions.size());
    for (u32 i = 0; i <= segs; ++i) {
        const f32 t = static_cast<f32>(i) / static_cast<f32>(segs);
        const f32 a = (i == segs) ? 0.0f : (t * 2.0f * kPiF);
        const f32 ca = std::cos(a), sa = std::sin(a);
        const Vec3f n{-ca, 0.0f, -sa};
        m.positions.push_back({rIn * ca, -hy, rIn * sa}); m.normals.push_back(n); m.uvs.push_back({t, 0.0f});
        m.positions.push_back({rIn * ca,  hy, rIn * sa}); m.normals.push_back(n); m.uvs.push_back({t, 1.0f});
    }
    for (u32 i = 0; i < segs; ++i) {
        const u32 b0 = inBase + i * 2, t0 = b0 + 1, b1 = b0 + 2, t1 = b0 + 3;
        const bool s0 = (i % qStride) == 0u;
        const bool s1 = ((i + 1u) % qStride) == 0u;
        m.indices.push_back(b0); m.indices.push_back(b1); m.indices.push_back(t0);
        m.indices.push_back(b1); m.indices.push_back(t1); m.indices.push_back(t0);
        m.triEdgeFlags.push_back(static_cast<u8>(4u | (s0 ? 2u : 0u)));
        m.triEdgeFlags.push_back(static_cast<u8>(1u | (s1 ? 4u : 0u)));
    }

    // Top and bottom annular rings
    auto addRing = [&](f32 y, Vec3f n, bool flip) {
        const u32 base = static_cast<u32>(m.positions.size());
        for (u32 i = 0; i <= segs; ++i) {
            const f32 t = static_cast<f32>(i) / static_cast<f32>(segs);
            const f32 a = (i == segs) ? 0.0f : (t * 2.0f * kPiF);
            const f32 ca = std::cos(a), sa = std::sin(a);
            m.positions.push_back({rIn  * ca, y, rIn  * sa}); m.normals.push_back(n); m.uvs.push_back({t, 0.0f});
            m.positions.push_back({rOut * ca, y, rOut * sa}); m.normals.push_back(n); m.uvs.push_back({t, 1.0f});
        }
        for (u32 i = 0; i < segs; ++i) {
            const u32 i0 = base + i * 2, o0 = i0 + 1, i1 = i0 + 2, o1 = i0 + 3;
            const bool s0 = (i % qStride) == 0u;
            const bool s1 = ((i + 1u) % qStride) == 0u;
            if (flip) {
                m.indices.push_back(i0); m.indices.push_back(o0); m.indices.push_back(i1);
                m.indices.push_back(i1); m.indices.push_back(o0); m.indices.push_back(o1);
                m.triEdgeFlags.push_back(static_cast<u8>(2u | (s0 ? 4u : 0u)));
                m.triEdgeFlags.push_back(static_cast<u8>(1u | (s1 ? 2u : 0u)));
            } else {
                m.indices.push_back(i0); m.indices.push_back(i1); m.indices.push_back(o0);
                m.indices.push_back(i1); m.indices.push_back(o1); m.indices.push_back(o0);
                m.triEdgeFlags.push_back(static_cast<u8>(4u | (s0 ? 2u : 0u)));
                m.triEdgeFlags.push_back(static_cast<u8>(1u | (s1 ? 4u : 0u)));
            }
        }
    };
    addRing( hy, {0,  1, 0}, false);
    addRing(-hy, {0, -1, 0}, true);
    m.recomputeBounds();
    return m;
}

CanonicalMesh makeCone(f32 radius, f32 height, u32 segs) {
    CanonicalMesh m;
    m.name = "Cone";
    m.hasAuthoredUv = false;
    segs = std::max(segs, 6u);
    const f32 hy = height * 0.5f;
    const f32 slopeY = radius / std::max(std::sqrt(radius * radius + height * height), 1e-5f);
    const f32 slopeR = height / std::max(std::sqrt(radius * radius + height * height), 1e-5f);

    const u32 sideBase = static_cast<u32>(m.positions.size());
    for (u32 i = 0; i <= segs; ++i) {
        const f32 t = static_cast<f32>(i) / static_cast<f32>(segs);
        const f32 a = (i == segs) ? 0.0f : (t * 2.0f * kPiF);
        const f32 ca = std::cos(a), sa = std::sin(a);
        const Vec3f n = normalize(Vec3f{ca * slopeR, slopeY, sa * slopeR});
        m.positions.push_back({radius * ca, -hy, radius * sa}); m.normals.push_back(n); m.uvs.push_back({t, 0.0f});
        m.positions.push_back({0.0f,         hy, 0.0f});        m.normals.push_back(n); m.uvs.push_back({t, 1.0f});
    }
    const u32 cStride = std::max(1u, segs / 4u);
    for (u32 i = 0; i < segs; ++i) {
        const u32 b0 = sideBase + i * 2, tip = b0 + 1, b1 = b0 + 2;
        const bool s0 = (i % cStride) == 0u;
        const bool s1 = ((i + 1u) % cStride) == 0u;
        m.indices.push_back(b0); m.indices.push_back(tip); m.indices.push_back(b1);
        m.triEdgeFlags.push_back(static_cast<u8>(2u | (s0 ? 4u : 0u) | (s1 ? 1u : 0u)));
    }

    // Bottom cap
    const u32 center = static_cast<u32>(m.positions.size());
    const Vec3f bn{0.0f, -1.0f, 0.0f};
    m.positions.push_back({0.0f, -hy, 0.0f}); m.normals.push_back(bn); m.uvs.push_back({0.5f, 0.5f});
    for (u32 i = 0; i <= segs; ++i) {
        const f32 a = (i == segs) ? 0.0f : ((static_cast<f32>(i) / static_cast<f32>(segs)) * 2.0f * kPiF);
        const f32 ca = std::cos(a), sa = std::sin(a);
        m.positions.push_back({radius * ca, -hy, radius * sa});
        m.normals.push_back(bn);
        m.uvs.push_back({0.5f + 0.5f * ca, 0.5f + 0.5f * sa});
    }
    for (u32 i = 0; i < segs; ++i) {
        m.indices.push_back(center);
        m.indices.push_back(center + 1 + i);
        m.indices.push_back(center + 2 + i);
        m.triEdgeFlags.push_back(1u); // bc = rim edge
    }
    m.recomputeBounds();
    return m;
}

CanonicalMesh makeCapsule(f32 radius, f32 bodyHeight, u32 segU, u32 segHemi) {
    CanonicalMesh m;
    m.name = "Capsule";
    m.hasAuthoredUv = false;
    segU    = std::max(segU, 8u);
    segHemi = std::max(segHemi, 3u);
    const f32 halfBody = std::max(bodyHeight * 0.5f, 0.0f);
    const u32 totalRings = segHemi * 2u + 1u;

    for (u32 r = 0; r <= totalRings; ++r) {
        f32 phi = 0.0f;
        f32 yOff = 0.0f;
        if (r <= segHemi) {
            phi  = (static_cast<f32>(r) / static_cast<f32>(segHemi)) * (kPiF * 0.5f);
            yOff = +halfBody;
        } else {
            phi  = (kPiF * 0.5f) + (static_cast<f32>(r - segHemi - 1u) / static_cast<f32>(segHemi)) * (kPiF * 0.5f);
            yOff = -halfBody;
        }
        const f32 sp = std::sin(phi), cp = std::cos(phi);
        const f32 tv = static_cast<f32>(r) / static_cast<f32>(totalRings);
        for (u32 u = 0; u <= segU; ++u) {
            const f32 tu = static_cast<f32>(u) / static_cast<f32>(segU);
            const f32 theta = (u == segU) ? 0.0f : (tu * 2.0f * kPiF);
            const Vec3f n{sp * std::cos(theta), cp, sp * std::sin(theta)};
            m.positions.push_back({n.x * radius, n.y * radius + yOff, n.z * radius});
            m.normals.push_back(n);
            m.uvs.push_back({tu, tv});
        }
    }
    const u32 ringStride = segU + 1u;
    const u32 strideU = std::max(1u, segU / 4u);
    for (u32 r = 0; r < totalRings; ++r) {
        const bool topRingSeam = (r == segHemi || r == segHemi + 1u);
        const bool botRingSeam = (r + 1u == segHemi || r + 1u == segHemi + 1u);
        for (u32 u = 0; u < segU; ++u) {
            const u32 a = r * ringStride + u;
            const u32 b = a + 1u;
            const u32 c = (r + 1u) * ringStride + u;
            const u32 d = c + 1u;
            const bool mU0 = (u % strideU) == 0u;
            const bool mU1 = ((u + 1u) % strideU) == 0u;
            if (r > 0) {
                m.indices.push_back(a); m.indices.push_back(b); m.indices.push_back(c);
                m.triEdgeFlags.push_back(static_cast<u8>(
                    (topRingSeam ? 4u : 0u) |
                    (mU0 ? 2u : 0u) |
                    ((r == totalRings - 1u && mU1) ? 1u : 0u)));
            }
            if (r < totalRings - 1u) {
                m.indices.push_back(b); m.indices.push_back(d); m.indices.push_back(c);
                m.triEdgeFlags.push_back(static_cast<u8>(
                    (mU1 ? 4u : 0u) |
                    (botRingSeam ? 1u : 0u) |
                    ((r == 0u && mU0) ? 2u : 0u)));
            }
        }
    }
    m.recomputeBounds();
    return m;
}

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
        const f32 sp = v == segV ? 0.f : std::sin(phi), cp = std::cos(phi);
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
    const u32 strideU = std::max(1u, segU / 4u);
    const u32 eqV = segV / 2u;
    for (u32 v = 0; v < segV; ++v) {
        for (u32 u = 0; u < segU; ++u) {
            const u32 a = v * ring + u;
            const u32 b = a + 1;
            const u32 c = (v + 1) * ring + u;
            const u32 d = c + 1;
            const bool mU0 = (u % strideU) == 0u;
            const bool mU1 = ((u + 1u) % strideU) == 0u;
            if (v > 0) {
                m.indices.push_back(a); m.indices.push_back(b); m.indices.push_back(c);
                m.triEdgeFlags.push_back(static_cast<u8>(
                    ((v == eqV) ? 4u : 0u) |
                    (mU0 ? 2u : 0u) |
                    ((v == segV - 1u && mU1) ? 1u : 0u)));
            }
            if (v < segV - 1) {
                m.indices.push_back(b); m.indices.push_back(d); m.indices.push_back(c);
                m.triEdgeFlags.push_back(static_cast<u8>(
                    (mU1 ? 4u : 0u) |
                    (((v + 1u) == eqV) ? 1u : 0u) |
                    ((v == 0u && mU0) ? 2u : 0u)));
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
    const u32 strideU = std::max(1u, segU / 4u);
    const u32 strideV = std::max(1u, segV / 4u);
    for (u32 u = 0; u < segU; ++u) {
        const bool u0 = (u % strideU) == 0u;
        const bool u1 = ((u + 1u) % strideU) == 0u;
        for (u32 v = 0; v < segV; ++v) {
            const bool v0 = (v % strideV) == 0u;
            const bool v1 = ((v + 1u) % strideV) == 0u;
            const u32 a = u * stride + v;
            const u32 b = (u + 1) * stride + v;
            const u32 c = b + 1;
            const u32 d = a + 1;
            m.indices.push_back(a); m.indices.push_back(d); m.indices.push_back(b);
            m.indices.push_back(b); m.indices.push_back(d); m.indices.push_back(c);
            m.triEdgeFlags.push_back(static_cast<u8>((u0 ? 4u : 0u) | (v0 ? 2u : 0u)));
            m.triEdgeFlags.push_back(static_cast<u8>((v1 ? 1u : 0u) | (u1 ? 2u : 0u)));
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
    const u32 cStride = std::max(1u, segs / 4u);
    for (u32 i = 0; i < segs; ++i) {
        const u32 b0 = sideBase + i * 2;
        const u32 t0 = b0 + 1;
        const u32 b1 = b0 + 2;
        const u32 t1 = b0 + 3;
        const bool s0 = (i % cStride) == 0u;
        const bool s1 = ((i + 1u) % cStride) == 0u;
        m.indices.push_back(b0); m.indices.push_back(t0); m.indices.push_back(b1);
        m.indices.push_back(b1); m.indices.push_back(t0); m.indices.push_back(t1);
        m.triEdgeFlags.push_back(static_cast<u8>(2u | (s0 ? 4u : 0u)));
        m.triEdgeFlags.push_back(static_cast<u8>(1u | (s1 ? 2u : 0u)));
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
            m.triEdgeFlags.push_back(1u); // bc = rim edge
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
    const u32 strideU = std::max(1u, tubularSegs / 8u);
    const u32 strideV = std::max(1u, radialSegs / 4u);
    for (u32 i = 0; i < tubularSegs; ++i) {
        const bool u0 = (i % strideU) == 0u;
        const bool u1 = ((i + 1u) % strideU) == 0u;
        for (u32 j = 0; j < radialSegs; ++j) {
            const bool v0 = (j % strideV) == 0u;
            const bool v1 = ((j + 1u) % strideV) == 0u;
            const u32 a = i * stride + j;
            const u32 b = (i + 1) * stride + j;
            const u32 c = b + 1;
            const u32 d = a + 1;
            m.indices.push_back(a); m.indices.push_back(d); m.indices.push_back(b);
            m.indices.push_back(b); m.indices.push_back(d); m.indices.push_back(c);
            m.triEdgeFlags.push_back(static_cast<u8>((u0 ? 4u : 0u) | (v0 ? 2u : 0u)));
            m.triEdgeFlags.push_back(static_cast<u8>((v1 ? 1u : 0u) | (u1 ? 2u : 0u)));
        }
    }

    m.recomputeBounds();
    return m;
}

} // namespace frame::primitives

#include "scene/morph_physics.hpp"

#include "geometry/retopology.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace frame {

namespace {

// 3x3 Polar Decomposition rotation extraction for local-star Bezier handle rotation (exact Frame Morph/Physics contract!)
void extractPolarRotation3x3(const f64 A[9], f64 R[9]) {
    // Higham Newton-Schulz iteration: R_{k+1} = 0.5 * (R_k + (R_k^{-1})^T)
    for (int i = 0; i < 9; ++i) R[i] = A[i];
    // Ensure non-degenerate start
    auto det3 = [](const f64 M[9]) {
        return M[0] * (M[4] * M[8] - M[5] * M[7]) -
               M[1] * (M[3] * M[8] - M[5] * M[6]) +
               M[2] * (M[3] * M[7] - M[4] * M[6]);
    };
    if (std::abs(det3(R)) < 1e-10) {
        R[0] = 1; R[1] = 0; R[2] = 0;
        R[3] = 0; R[4] = 1; R[5] = 0;
        R[6] = 0; R[7] = 0; R[8] = 1;
        return;
    }
    for (int it = 0; it < 6; ++it) {
        const f64 d = det3(R);
        if (std::abs(d) < 1e-12) break;
        const f64 invD = 1.0 / d;
        // Inverse transpose (cofactor matrix / det)
        f64 invT[9] = {
            (R[4] * R[8] - R[5] * R[7]) * invD, -(R[3] * R[8] - R[5] * R[6]) * invD,  (R[3] * R[7] - R[4] * R[6]) * invD,
           -(R[1] * R[8] - R[2] * R[7]) * invD,  (R[0] * R[8] - R[2] * R[6]) * invD, -(R[0] * R[7] - R[1] * R[6]) * invD,
            (R[1] * R[5] - R[2] * R[4]) * invD, -(R[0] * R[5] - R[2] * R[3]) * invD,  (R[0] * R[4] - R[1] * R[3]) * invD,
        };
        for (int i = 0; i < 9; ++i) R[i] = 0.5 * (R[i] + invT[i]);
    }
}

Vec3d mul3x3(const f64 R[9], Vec3d v) {
    return {
        R[0] * v.x + R[1] * v.y + R[2] * v.z,
        R[3] * v.x + R[4] * v.y + R[5] * v.z,
        R[6] * v.x + R[7] * v.y + R[8] * v.z
    };
}

// Rotates a spline cage's Bezier handles using each vertex's 3x3 polar local-star frame + edge-length ratio
void updateSplineHandlesPolar(const SplineCageData& restCage,
                              const std::vector<Vec3d>& restPositions,
                              const std::vector<std::pair<Vec3d, Vec3d>>& restHandles,
                              SplineCageData& cage) {
    const size_t nv = std::min(cage.vertices.size(), restPositions.size());
    const size_t ns = std::min(cage.segments.size(), restHandles.size());
    if (nv == 0 || ns == 0) return;

    std::vector<std::vector<u32>> adj(nv);
    for (size_t s = 0; s < ns; ++s) {
        const u32 a = cage.segments[s].a, b = cage.segments[s].b;
        if (a < nv && b < nv) {
            adj[a].push_back(b);
            adj[b].push_back(a);
        }
    }

    std::vector<std::array<f64, 9>> vRot(nv);
    for (size_t i = 0; i < nv; ++i) {
        f64 A[9] = {1e-4, 0, 0, 0, 1e-4, 0, 0, 0, 1e-4};
        for (u32 nb : adj[i]) {
            const Vec3d r = restPositions[nb] - restPositions[i];
            const Vec3d c = cage.vertices[nb].pos - cage.vertices[i].pos;
            A[0] += c.x * r.x; A[1] += c.x * r.y; A[2] += c.x * r.z;
            A[3] += c.y * r.x; A[4] += c.y * r.y; A[5] += c.y * r.z;
            A[6] += c.z * r.x; A[7] += c.z * r.y; A[8] += c.z * r.z;
        }
        extractPolarRotation3x3(A, vRot[i].data());
    }

    for (size_t s = 0; s < ns; ++s) {
        auto& seg = cage.segments[s];
        if (seg.a >= nv || seg.b >= nv) continue;
        const f64 restLen = std::max(length(restPositions[seg.b] - restPositions[seg.a]), 1e-9);
        const f64 curLen  = length(cage.vertices[seg.b].pos - cage.vertices[seg.a].pos);
        const f64 scale   = std::clamp(curLen / restLen, 0.05, 10.0);
        seg.ha = mul3x3(vRot[seg.a].data(), restHandles[s].first) * scale;
        seg.hb = mul3x3(vRot[seg.b].data(), restHandles[s].second) * scale;
    }
    (void)restCage;
}

} // namespace

// =============================================================================
// MorphTag
// =============================================================================

void MorphTag::capturePolygonRest(const CanonicalMesh& mesh) {
    isSplineDomain = false;
    restPositions  = mesh.positions;
    ++evalRevision;
}

void MorphTag::captureSplineRest(const SplineCageData& cage) {
    isSplineDomain = true;
    restCage       = cage;
    ++evalRevision;
}

u32 MorphTag::addPoseFromPolygon(const CanonicalMesh& posedMesh, const std::string& name, MorphInterp interp) {
    if (restPositions.empty()) capturePolygonRest(posedMesh);
    MorphPose pose{};
    pose.id     = "pose_" + std::to_string(poses.size() + 1);
    pose.name   = name.empty() ? ("Pose " + std::to_string(poses.size() + 1)) : name;
    pose.interp = interp;
    const size_t n = std::min(restPositions.size(), posedMesh.positions.size());
    for (size_t i = 0; i < n; ++i) {
        const Vec3f d = posedMesh.positions[i] - restPositions[i];
        if (dot(d, d) > 1e-12f) pose.deltas.push_back({static_cast<u32>(i), d});
    }
    poses.push_back(std::move(pose));
    ++evalRevision;
    return static_cast<u32>(poses.size() - 1);
}

u32 MorphTag::addPoseFromSpline(const SplineCageData& posedCage, const std::string& name, MorphInterp interp) {
    if (restCage.vertices.empty()) captureSplineRest(posedCage);
    MorphPose pose{};
    pose.id     = "pose_" + std::to_string(poses.size() + 1);
    pose.name   = name.empty() ? ("Pose " + std::to_string(poses.size() + 1)) : name;
    pose.interp = interp;
    const size_t n = std::min(restCage.vertices.size(), posedCage.vertices.size());
    for (size_t i = 0; i < n; ++i) {
        const Vec3d d = posedCage.vertices[i].pos - restCage.vertices[i].pos;
        if (dot(d, d) > 1e-12) {
            pose.deltas.push_back({static_cast<u32>(i), {static_cast<f32>(d.x), static_cast<f32>(d.y), static_cast<f32>(d.z)}});
        }
    }
    poses.push_back(std::move(pose));
    ++evalRevision;
    return static_cast<u32>(poses.size() - 1);
}

bool MorphTag::removePose(u32 poseIdx) {
    if (poseIdx >= poses.size()) return false;
    poses.erase(poses.begin() + static_cast<ptrdiff_t>(poseIdx));
    if (activePoseIndex >= poses.size() && !poses.empty()) activePoseIndex = static_cast<u32>(poses.size() - 1);
    ++evalRevision;
    return true;
}

bool MorphTag::renamePose(u32 poseIdx, std::string newName) {
    if (poseIdx >= poses.size() || newName.empty()) return false;
    poses[poseIdx].name = std::move(newName);
    ++evalRevision;
    return true;
}

bool MorphTag::reorderPose(u32 fromIdx, u32 toIdx) {
    if (fromIdx >= poses.size() || toIdx >= poses.size() || fromIdx == toIdx) return false;
    MorphPose item = std::move(poses[fromIdx]);
    poses.erase(poses.begin() + static_cast<ptrdiff_t>(fromIdx));
    poses.insert(poses.begin() + static_cast<ptrdiff_t>(toIdx), std::move(item));
    if (activePoseIndex == fromIdx) activePoseIndex = toIdx;
    else if (fromIdx < activePoseIndex && toIdx >= activePoseIndex) --activePoseIndex;
    else if (fromIdx > activePoseIndex && toIdx <= activePoseIndex) ++activePoseIndex;
    ++evalRevision;
    return true;
}

bool MorphTag::setPoseWeight(u32 poseIdx, f64 weightPct) {
    if (poseIdx >= poses.size() || !std::isfinite(weightPct)) return false;
    poses[poseIdx].weight = std::clamp(weightPct, -200.0, 200.0);
    ++evalRevision;
    return true;
}

bool MorphTag::setPoseWeightByName(const std::string& name, f64 weightPct) {
    for (u32 i = 0; i < poses.size(); ++i) {
        if (poses[i].name == name) return setPoseWeight(i, weightPct);
    }
    return false;
}

bool MorphTag::setPoseInterp(u32 poseIdx, MorphInterp interp) {
    if (poseIdx >= poses.size()) return false;
    poses[poseIdx].interp = interp;
    ++evalRevision;
    return true;
}

bool MorphTag::commitEditedPoseFromPolygon(const CanonicalMesh& sculptedMesh) {
    if (isSplineDomain || restPositions.empty() || activePoseIndex >= poses.size()) return false;
    auto& pose = poses[activePoseIndex];
    pose.deltas.clear();
    const size_t n = std::min(restPositions.size(), sculptedMesh.positions.size());
    for (size_t i = 0; i < n; ++i) {
        const Vec3f d = sculptedMesh.positions[i] - restPositions[i];
        if (dot(d, d) > 1e-12f) pose.deltas.push_back({static_cast<u32>(i), d});
    }
    ++evalRevision;
    return true;
}

bool MorphTag::commitEditedPoseFromSpline(const SplineCageData& sculptedCage) {
    if (!isSplineDomain || restCage.vertices.empty() || activePoseIndex >= poses.size()) return false;
    auto& pose = poses[activePoseIndex];
    pose.deltas.clear();
    const size_t n = std::min(restCage.vertices.size(), sculptedCage.vertices.size());
    for (size_t i = 0; i < n; ++i) {
        const Vec3d d = sculptedCage.vertices[i].pos - restCage.vertices[i].pos;
        if (dot(d, d) > 1e-12) {
            pose.deltas.push_back({static_cast<u32>(i), {static_cast<f32>(d.x), static_cast<f32>(d.y), static_cast<f32>(d.z)}});
        }
    }
    ++evalRevision;
    return true;
}

bool MorphTag::solveWeightsFromTargets(std::span<const std::pair<u32, Vec3f>> targetVertPositions, f64 damping) {
    const size_t P = poses.size();
    if (P == 0 || targetVertPositions.empty()) return false;

    // Build damped least-squares normal system: (J^T J + lambda * I) w = J^T (p_target - p_rest)
    std::vector<f64> A(P * P, 0.0);
    std::vector<f64> b(P, 0.0);
    const f64 lam = std::max(damping, 1e-8);
    for (size_t p = 0; p < P; ++p) A[p * P + p] = lam;

    for (const auto& [vi, targetP] : targetVertPositions) {
        Vec3f restP{};
        if (isSplineDomain) {
            if (vi >= restCage.vertices.size()) continue;
            restP = {static_cast<f32>(restCage.vertices[vi].pos.x),
                     static_cast<f32>(restCage.vertices[vi].pos.y),
                     static_cast<f32>(restCage.vertices[vi].pos.z)};
        } else {
            if (vi >= restPositions.size()) continue;
            restP = restPositions[vi];
        }
        const Vec3d dy{targetP.x - restP.x, targetP.y - restP.y, targetP.z - restP.z};

        // Gather each pose's delta vector at vertex `vi`
        std::vector<Vec3d> col(P, {0.0, 0.0, 0.0});
        for (size_t p = 0; p < P; ++p) {
            for (const auto& [dvIdx, dv] : poses[p].deltas) {
                if (dvIdx == vi) { col[p] = {dv.x, dv.y, dv.z}; break; }
            }
        }
        for (size_t r = 0; r < P; ++r) {
            if (dot(col[r], col[r]) <= 1e-20) continue;
            b[r] += dot(col[r], dy);
            for (size_t c = r; c < P; ++c) {
                const f64 v = dot(col[r], col[c]);
                A[r * P + c] += v;
                if (r != c) A[c * P + r] += v;
            }
        }
    }

    // Solve P x P linear system via Gaussian elimination with partial pivoting
    std::vector<f64> w(P, 0.0);
    for (size_t col = 0; col < P; ++col) {
        size_t piv = col;
        f64 best = std::abs(A[col * P + col]);
        for (size_t r = col + 1; r < P; ++r) {
            if (std::abs(A[r * P + col]) > best) { best = std::abs(A[r * P + col]); piv = r; }
        }
        if (best < 1e-14) continue;
        if (piv != col) {
            for (size_t c = col; c < P; ++c) std::swap(A[col * P + c], A[piv * P + c]);
            std::swap(b[col], b[piv]);
        }
        const f64 diag = A[col * P + col];
        for (size_t r = col + 1; r < P; ++r) {
            const f64 f = A[r * P + col] / diag;
            b[r] -= f * b[col];
            for (size_t c = col; c < P; ++c) A[r * P + c] -= f * A[col * P + c];
        }
    }
    for (size_t r = P; r-- > 0;) {
        f64 sum = b[r];
        for (size_t c = r + 1; c < P; ++c) sum -= A[r * P + c] * w[c];
        const f64 diag = A[r * P + r];
        w[r] = (std::abs(diag) > 1e-14) ? (sum / diag) : 0.0;
    }

    for (size_t p = 0; p < P; ++p) {
        if (std::isfinite(w[p])) {
            poses[p].weight = std::clamp(w[p] * 100.0, -200.0, 200.0);
        }
    }
    ++evalRevision;
    return true;
}

bool MorphTag::evaluatePolygon(CanonicalMesh& mesh) const {
    if (!enabled || isSplineDomain || restPositions.empty()) return false;
    if (mesh.positions.size() != restPositions.size()) return false;

    mesh.positions = restPositions;

    // MorphMode::Edit isolates activePoseIndex at 100% weight for direct pose sculpting!
    if (mode == MorphMode::Edit && activePoseIndex < poses.size()) {
        for (const auto& [vi, d] : poses[activePoseIndex].deltas) {
            if (vi < mesh.positions.size()) mesh.positions[vi] = restPositions[vi] + d;
        }
    } else {
        // Collect consecutive MorphInterp::Spline poses for smooth Catmull-Rom cubic trajectory
        std::vector<size_t> splinePoseIdx;
        for (size_t pi = 0; pi < poses.size(); ++pi) {
            if (poses[pi].interp == MorphInterp::Spline) splinePoseIdx.push_back(pi);
        }
        for (size_t pi = 0; pi < poses.size(); ++pi) {
            const auto& pose = poses[pi];
            const f32 w = static_cast<f32>(pose.weight * 0.01);
            if (std::abs(w) < 1e-6f || pose.deltas.empty()) continue;

            if (pose.interp == MorphInterp::Spline) {
                // Smooth cubic Hermite / Catmull-Rom trajectory (smooth S-curve entry/exit + arc bend across adjacent spline poses)
                const f32 t = std::clamp(w, 0.0f, 1.0f);
                const f32 h00 = 2.0f * t * t * t - 3.0f * t * t + 1.0f;
                const f32 h10 = t * t * t - 2.0f * t * t + t;
                const f32 h01 = -2.0f * t * t * t + 3.0f * t * t;
                const f32 h11 = t * t * t - t * t;
                // Find neighbor spline pose for smooth tangent blending if present
                const MorphPose* nextP = nullptr;
                for (size_t k = 0; k + 1 < splinePoseIdx.size(); ++k) {
                    if (splinePoseIdx[k] == pi) { nextP = &poses[splinePoseIdx[k + 1]]; break; }
                }
                const f32 sWeight = (w >= 0.0f && w <= 1.0f) ? (h01 + 0.5f * (h10 + h11)) : w;
                (void)h00;
                for (const auto& [vi, d] : pose.deltas) {
                    if (vi >= mesh.positions.size()) continue;
                    Vec3f tangentBoost{0, 0, 0};
                    if (nextP && w > 0.0f && w < 1.0f) {
                        for (const auto& [nvi, nd] : nextP->deltas) {
                            if (nvi == vi) { tangentBoost = (nd - d) * (0.25f * h11); break; }
                        }
                    }
                    mesh.positions[vi] = mesh.positions[vi] + d * sWeight + tangentBoost;
                }
            } else if (pose.interp == MorphInterp::Arc) {
                // Rotational Arc trajectory around pose's stationary anchor centroid
                Vec3f restCen{0, 0, 0};
                for (const auto& [vi, _] : pose.deltas) {
                    if (vi < restPositions.size()) restCen = restCen + restPositions[vi];
                }
                restCen = restCen * (1.0f / static_cast<f32>(pose.deltas.size()));
                for (const auto& [vi, d] : pose.deltas) {
                    if (vi >= mesh.positions.size()) continue;
                    const Vec3f r0 = restPositions[vi] - restCen;
                    const Vec3f r1 = (restPositions[vi] + d) - restCen;
                    const f32 l0 = length(r0), l1 = length(r1);
                    if (l0 > 1e-5f && l1 > 1e-5f) {
                        const Vec3f u0 = r0 * (1.0f / l0), u1 = r1 * (1.0f / l1);
                        const f32 cosA = std::clamp(dot(u0, u1), -1.0f, 1.0f);
                        const f32 ang  = std::acos(cosA);
                        if (ang > 1e-3f && ang < kPiF - 1e-3f) {
                            const f32 sinA = std::sin(ang);
                            const Vec3f slerpDir = (u0 * std::sin((1.0f - w) * ang) + u1 * std::sin(w * ang)) * (1.0f / sinA);
                            const f32 interpL = l0 + (l1 - l0) * w;
                            mesh.positions[vi] = mesh.positions[vi] + ((restCen + slerpDir * interpL) - restPositions[vi]);
                            continue;
                        }
                    }
                    mesh.positions[vi] = mesh.positions[vi] + d * w;
                }
            } else {
                for (const auto& [vi, d] : pose.deltas) {
                    if (vi < mesh.positions.size()) {
                        mesh.positions[vi] = mesh.positions[vi] + d * w;
                    }
                }
            }
        }
    }

    // Recompute smooth/crease normals in-place preserving authored UVs & topology!
    std::vector<Vec2f> cornerUvs;
    if (mesh.hasAuthoredUv && mesh.uvs.size() == mesh.positions.size()) {
        cornerUvs.resize(mesh.indices.size());
        for (size_t i = 0; i < mesh.indices.size(); ++i) {
            cornerUvs[i] = mesh.uvs[mesh.indices[i]];
        }
    }
    mesh.computeCreaseNormals(cornerUvs);
    mesh.recomputeBounds();
    return true;
}

bool MorphTag::evaluateSpline(SplineCageData& cage) const {
    if (!enabled || !isSplineDomain || restCage.vertices.empty()) return false;
    cage = restCage;
    std::vector<Vec3d> restPos(restCage.vertices.size());
    std::vector<std::pair<Vec3d, Vec3d>> restH(restCage.segments.size());
    for (size_t i = 0; i < restCage.vertices.size(); ++i) restPos[i] = restCage.vertices[i].pos;
    for (size_t i = 0; i < restCage.segments.size(); ++i) restH[i] = {restCage.segments[i].ha, restCage.segments[i].hb};

    if (mode == MorphMode::Edit && activePoseIndex < poses.size()) {
        for (const auto& [vi, d] : poses[activePoseIndex].deltas) {
            if (vi < cage.vertices.size()) {
                cage.vertices[vi].pos = restPos[vi] + Vec3d{d.x, d.y, d.z};
            }
        }
    } else {
        for (const auto& pose : poses) {
            const f64 w = pose.weight * 0.01;
            if (std::abs(w) < 1e-6 || pose.deltas.empty()) continue;
            if (pose.interp == MorphInterp::Arc) {
                Vec3d restCen{0, 0, 0};
                for (const auto& [vi, _] : pose.deltas) {
                    if (vi < restPos.size()) restCen = restCen + restPos[vi];
                }
                restCen = restCen * (1.0 / static_cast<f64>(pose.deltas.size()));
                for (const auto& [vi, d] : pose.deltas) {
                    if (vi >= cage.vertices.size()) continue;
                    const Vec3d r0 = restPos[vi] - restCen;
                    const Vec3d r1 = (restPos[vi] + Vec3d{d.x, d.y, d.z}) - restCen;
                    const f64 l0 = length(r0), l1 = length(r1);
                    if (l0 > 1e-6 && l1 > 1e-6) {
                        const Vec3d u0 = r0 * (1.0 / l0), u1 = r1 * (1.0 / l1);
                        const f64 ang = std::acos(std::clamp(dot(u0, u1), -1.0, 1.0));
                        if (ang > 1e-3 && ang < kPiD - 1e-3) {
                            const Vec3d sl = (u0 * std::sin((1.0 - w) * ang) + u1 * std::sin(w * ang)) * (1.0 / std::sin(ang));
                            const f64 iL = l0 + (l1 - l0) * w;
                            cage.vertices[vi].pos = cage.vertices[vi].pos + ((restCen + sl * iL) - restPos[vi]);
                            continue;
                        }
                    }
                    cage.vertices[vi].pos = cage.vertices[vi].pos + Vec3d{d.x * w, d.y * w, d.z * w};
                }
            } else if (pose.interp == MorphInterp::Spline) {
                const f64 t = std::clamp(w, 0.0, 1.0);
                const f64 sW = (w >= 0.0 && w <= 1.0) ? (3.0 * t * t - 2.0 * t * t * t) : w;
                for (const auto& [vi, d] : pose.deltas) {
                    if (vi < cage.vertices.size()) {
                        cage.vertices[vi].pos = cage.vertices[vi].pos + Vec3d{d.x * sW, d.y * sW, d.z * sW};
                    }
                }
            } else {
                for (const auto& [vi, d] : pose.deltas) {
                    if (vi < cage.vertices.size()) {
                        cage.vertices[vi].pos = cage.vertices[vi].pos + Vec3d{d.x * w, d.y * w, d.z * w};
                    }
                }
            }
        }
    }
    updateSplineHandlesPolar(restCage, restPos, restH, cage);
    return true;
}

void SplinePhysicsTag::pinVertices(std::span<const u32> verts, bool pinned, size_t totalVerts) {
    if (vertexMasses.size() < totalVerts) vertexMasses.resize(totalVerts, 1.0);
    for (u32 vi : verts) {
        if (vi < vertexMasses.size()) vertexMasses[vi] = pinned ? 0.0 : 1.0;
    }
}

// =============================================================================
// SplinePhysicsTag (XPBD / Verlet Stretch + 2-Ring Bend + Colliders + 3x3 Polar Handles)
// =============================================================================

void SplinePhysicsTag::resetFromCage(const SplineCageData& cage) {
    const size_t nv = cage.vertices.size();
    restPos.resize(nv);
    prevPos.resize(nv);
    for (size_t i = 0; i < nv; ++i) {
        restPos[i] = cage.vertices[i].pos;
        prevPos[i] = cage.vertices[i].pos;
    }
    if (vertexMasses.size() != nv) {
        vertexMasses.assign(nv, 1.0);
        if (nv > 0) vertexMasses[0] = 0.0; // Default pin first control so spline hangs cleanly
    }
    restHandles.resize(cage.segments.size());
    for (size_t i = 0; i < cage.segments.size(); ++i) {
        restHandles[i] = {cage.segments[i].ha, cage.segments[i].hb};
    }

    stretchConstraints.clear();
    bendConstraints.clear();
    std::vector<std::vector<u32>> adj(nv);
    for (const auto& seg : cage.segments) {
        if (seg.a >= nv || seg.b >= nv || seg.a == seg.b) continue;
        const f64 l = length(restPos[seg.b] - restPos[seg.a]);
        if (l > 1e-9) {
            stretchConstraints.push_back({seg.a, seg.b, l, stretchStiff});
            adj[seg.a].push_back(seg.b);
            adj[seg.b].push_back(seg.a);
        }
    }
    // 2-ring bend constraints between neighbors of every vertex
    std::unordered_set<u64> seenBend;
    for (size_t v = 0; v < nv; ++v) {
        const auto& nbs = adj[v];
        for (size_t i = 0; i < nbs.size(); ++i) {
            for (size_t j = i + 1; j < nbs.size(); ++j) {
                const u32 a = std::min(nbs[i], nbs[j]);
                const u32 b = std::max(nbs[i], nbs[j]);
                const u64 key = (static_cast<u64>(a) << 32) | b;
                if (seenBend.insert(key).second) {
                    const f64 l = length(restPos[b] - restPos[a]);
                    if (l > 1e-9) bendConstraints.push_back({a, b, l, bendStiff});
                }
            }
        }
    }
    initialized = true;
}

bool SplinePhysicsTag::step(SplineCageData& cage, f64 dtSec) {
    if (!enabled || cage.vertices.empty()) return false;
    const f64 dt = std::clamp(dtSec, 1.0 / 240.0, 1.0 / 20.0);
    if (!initialized || restPos.size() != cage.vertices.size()) {
        resetFromCage(cage);
    }

    const size_t nv = cage.vertices.size();
    std::vector<Vec3d> cur(nv);
    std::vector<f64> invM(nv, 0.0);

    for (size_t i = 0; i < nv; ++i) {
        const f64 baseM = (i < vertexMasses.size()) ? vertexMasses[i] : 1.0;
        const f64 m = (baseM <= 1e-9) ? 0.0 : (baseM * std::max(vertexMass, 1e-4));
        if (m <= 1e-9) {
            cur[i]     = cage.vertices[i].pos;
            prevPos[i] = cur[i];
            invM[i]    = 0.0;
        } else {
            invM[i] = 1.0 / m;
            const Vec3d vel = (cage.vertices[i].pos - prevPos[i]) * std::clamp(damping, 0.8, 1.0);
            prevPos[i] = cage.vertices[i].pos;
            cur[i] = cage.vertices[i].pos + vel + gravity * (dt * dt);
            // Soft follow-tether toward rest pose
            if (followStiff > 1e-6) {
                cur[i] = cur[i] + (restPos[i] - cur[i]) * std::clamp(followStiff * dt * 10.0, 0.0, 0.5);
            }
        }
    }

    auto solveDist = [&](const std::vector<DistConstraint>& list) {
        for (const auto& c : list) {
            const f64 wa = invM[c.a], wb = invM[c.b];
            const f64 wSum = wa + wb;
            if (wSum <= 1e-12) continue;
            const Vec3d d = cur[c.b] - cur[c.a];
            const f64 len = length(d);
            if (len <= 1e-12) continue;
            const f64 err = (len - c.restLen) * std::clamp(c.stiff, 0.0, 1.0);
            const Vec3d corr = d * (err / (len * wSum));
            if (wa > 0.0) cur[c.a] = cur[c.a] + corr * wa;
            if (wb > 0.0) cur[c.b] = cur[c.b] - corr * wb;
        }
    };

    const u32 iters = std::clamp(iterations, 1u, 24u);
    for (u32 it = 0; it < iters; ++it) {
        solveDist(stretchConstraints);
        solveDist(bendConstraints);

        // GroundY, Sphere/Capsule, and exact Triangle-Mesh colliders
        auto closestPtOnTri = [](Vec3d p, Vec3d a, Vec3d b, Vec3d c) -> Vec3d {
            const Vec3d ab = b - a, ac = c - a, ap = p - a;
            const f64 d1 = dot(ab, ap), d2 = dot(ac, ap);
            if (d1 <= 0.0 && d2 <= 0.0) return a;
            const Vec3d bp = p - b;
            const f64 d3 = dot(ab, bp), d4 = dot(ac, bp);
            if (d3 >= 0.0 && d4 <= d3) return b;
            const f64 vc = d1 * d4 - d3 * d2;
            if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0) return a + ab * (d1 / (d1 - d3));
            const Vec3d cp = p - c;
            const f64 d5 = dot(ab, cp), d6 = dot(ac, cp);
            if (d6 >= 0.0 && d5 <= d6) return c;
            const f64 vb = d5 * d2 - d1 * d6;
            if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0) return a + ac * (d2 / (d2 - d6));
            const f64 va = d3 * d6 - d5 * d4;
            if (va <= 0.0 && (d4 - d3) >= 0.0 && (d5 - d6) >= 0.0) return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
            const f64 denom = 1.0 / std::max(va + vb + vc, 1e-12);
            return a + ab * (vb * denom) + ac * (vc * denom);
        };

        for (size_t i = 0; i < nv; ++i) {
            if (invM[i] <= 0.0) continue;
            if (hasGroundY && cur[i].y < groundY) {
                cur[i].y = groundY;
            }
            for (const auto& col : colliders) {
                if (col.kind == PhysicsCollider::Kind::Sphere) {
                    const Vec3d d = cur[i] - col.a;
                    const f64 l = length(d);
                    if (l < col.radius) {
                        const Vec3d n = (l > 1e-9) ? (d * (1.0 / l)) : Vec3d{0.0, 1.0, 0.0};
                        cur[i] = col.a + n * col.radius;
                    }
                } else {
                    // Capsule collider segment a..b
                    const Vec3d ab = col.b - col.a;
                    const f64 ab2 = dot(ab, ab);
                    const f64 t = ab2 > 1e-12 ? std::clamp(dot(cur[i] - col.a, ab) / ab2, 0.0, 1.0) : 0.0;
                    const Vec3d closest = col.a + ab * t;
                    const Vec3d d = cur[i] - closest;
                    const f64 l = length(d);
                    if (l < col.radius) {
                        const Vec3d n = (l > 1e-9) ? (d * (1.0 / l)) : Vec3d{0.0, 1.0, 0.0};
                        cur[i] = closest + n * col.radius;
                    }
                }
            }
            for (const auto& mc : meshColliders) {
                const f64 m = std::max(mc.margin, 1e-4);
                if (cur[i].x < mc.boxMin.x - m || cur[i].x > mc.boxMax.x + m ||
                    cur[i].y < mc.boxMin.y - m || cur[i].y > mc.boxMax.y + m ||
                    cur[i].z < mc.boxMin.z - m || cur[i].z > mc.boxMax.z + m) continue;
                f64 bestD2 = 1e30;
                Vec3d bestCp{}, bestN{0.0, 1.0, 0.0};
                for (const auto& tr : mc.tris) {
                    const Vec3d cp = closestPtOnTri(cur[i], tr.a, tr.b, tr.c);
                    const Vec3d diff = cur[i] - cp;
                    const f64 d2 = dot(diff, diff);
                    if (d2 < bestD2) {
                        bestD2 = d2;
                        bestCp = cp;
                        bestN  = tr.n;
                    }
                }
                if (bestD2 < 1e29) {
                    const f64 signedD = dot(cur[i] - bestCp, bestN);
                    if (signedD < m && bestD2 < (m * 4.0) * (m * 4.0)) {
                        cur[i] = bestCp + bestN * m;
                    }
                }
            }
        }
    }

    for (size_t i = 0; i < nv; ++i) cage.vertices[i].pos = cur[i];
    updateSplineHandlesPolar(cage, restPos, restHandles, cage);
    return true;
}

// =============================================================================
// CurvatureTag (Live Non-Destructive Retopology)
// =============================================================================

bool CurvatureTag::applyLiveRetopology(CanonicalMesh& targetMesh) {
    if (!retopology) {
        restoreSource(targetMesh);
        return true;
    }
    if (!hasSourceBackup) {
        sourceBackup    = targetMesh;
        hasSourceBackup = true;
    }
    const f32 angRatio = static_cast<f32>(std::clamp(1.0 - (angleDeg - 1.0) / 70.0, 0.12, 0.95));
    cad::RetopoParams rp{};
    rp.targetRatio       = angRatio;
    rp.curvatureWeight   = 2.5f;
    rp.maxDeviation      = std::max(deviation, 0.0);
    rp.smoothRadius      = std::max(smooth, 0.0);
    rp.preserveHardEdges = true;
    rp.preserveBoundary  = true;
    rp.smoothIterations  = smooth > 1e-5 ? std::clamp<u32>(static_cast<u32>(std::ceil(smooth * 12.0)), 1u, 6u) : 0u;
    CanonicalMesh out{};
    const bool ok = !maskedFaces.empty()
                        ? cad::retopologizeSelectedFaces(sourceBackup, maskedFaces, rp, out)
                        : cad::retopologizeQem(sourceBackup, rp, out);
    if (ok && !out.indices.empty()) {
        targetMesh = std::move(out);
        return true;
    }
    return false;
}

void CurvatureTag::restoreSource(CanonicalMesh& targetMesh) {
    if (hasSourceBackup) {
        targetMesh = sourceBackup;
    }
}

} // namespace frame

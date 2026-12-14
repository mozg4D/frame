#include "scene/morph_physics.hpp"

#include "geometry/retopology.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>

namespace frame {

namespace {

void setIdentity3x3(f64 R[9]) {
    R[0] = 1; R[1] = 0; R[2] = 0;
    R[3] = 0; R[4] = 1; R[5] = 0;
    R[6] = 0; R[7] = 0; R[8] = 1;
}

void rotationBetweenUnitVecs(Vec3d a, Vec3d b, f64 R[9]) {
    const f64 c = std::clamp(dot(a, b), -1.0, 1.0);
    if (c > 1.0 - 1e-12) {
        setIdentity3x3(R);
        return;
    }
    const Vec3d v = cross(a, b);
    const f64 s2 = dot(v, v);
    if (s2 < 1e-20) {
        // 180-degree rotation around any axis orthogonal to a
        Vec3d axis = std::abs(a.x) < 0.9 ? cross(a, {1, 0, 0}) : cross(a, {0, 1, 0});
        const f64 al = length(axis);
        if (al < 1e-12) { setIdentity3x3(R); return; }
        axis = axis * (1.0 / al);
        R[0] = 2.0 * axis.x * axis.x - 1.0; R[1] = 2.0 * axis.x * axis.y;       R[2] = 2.0 * axis.x * axis.z;
        R[3] = 2.0 * axis.y * axis.x;       R[4] = 2.0 * axis.y * axis.y - 1.0; R[5] = 2.0 * axis.y * axis.z;
        R[6] = 2.0 * axis.z * axis.x;       R[7] = 2.0 * axis.z * axis.y;       R[8] = 2.0 * axis.z * axis.z - 1.0;
        return;
    }
    const f64 k = (1.0 - c) / s2;
    const f64 vx = v.x, vy = v.y, vz = v.z;
    R[0] = 1.0 + k * (-vy * vy - vz * vz); R[1] = -vz + k * (vx * vy);            R[2] =  vy + k * (vx * vz);
    R[3] =  vz + k * (vy * vx);            R[4] = 1.0 + k * (-vx * vx - vz * vz); R[5] = -vx + k * (vy * vz);
    R[6] = -vy + k * (vz * vx);            R[7] =  vx + k * (vz * vy);            R[8] = 1.0 + k * (-vx * vx - vy * vy);
}

// 3x3 Polar Decomposition rotation extraction for local-star Bezier handle rotation (exact Frame Morph/Physics contract!)
void extractPolarRotation3x3(const f64 A[9], f64 R[9]) {
    for (int i = 0; i < 9; ++i) R[i] = A[i];
    auto det3 = [](const f64 M[9]) {
        return M[0] * (M[4] * M[8] - M[5] * M[7]) -
               M[1] * (M[3] * M[8] - M[5] * M[6]) +
               M[2] * (M[3] * M[7] - M[4] * M[6]);
    };
    if (std::abs(det3(R)) < 1e-18) {
        setIdentity3x3(R);
        return;
    }
    for (int it = 0; it < 24; ++it) {
        const f64 d = det3(R);
        if (std::abs(d) < 1e-24) { setIdentity3x3(R); return; }
        const f64 invD = 1.0 / d;
        f64 invT[9] = {
            (R[4] * R[8] - R[5] * R[7]) * invD, -(R[3] * R[8] - R[5] * R[6]) * invD,  (R[3] * R[7] - R[4] * R[6]) * invD,
           -(R[1] * R[8] - R[2] * R[7]) * invD,  (R[0] * R[8] - R[2] * R[6]) * invD, -(R[0] * R[7] - R[1] * R[6]) * invD,
            (R[1] * R[5] - R[2] * R[4]) * invD, -(R[0] * R[5] - R[2] * R[3]) * invD,  (R[0] * R[4] - R[1] * R[3]) * invD,
        };
        f64 normR = 0.0, normI = 0.0;
        for (int i = 0; i < 9; ++i) { normR += R[i] * R[i]; normI += invT[i] * invT[i]; }
        const f64 gamma = (normR > 1e-24 && normI > 1e-24) ? std::pow(normI / normR, 0.25) : 1.0;
        f64 diff = 0.0;
        for (int i = 0; i < 9; ++i) {
            const f64 next = 0.5 * (gamma * R[i] + invT[i] / gamma);
            diff += (next - R[i]) * (next - R[i]);
            R[i] = next;
        }
        if (diff < 1e-22) break;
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
        std::vector<std::pair<Vec3d, Vec3d>> dirs;
        dirs.reserve(adj[i].size());
        for (u32 nb : adj[i]) {
            const Vec3d r = restPositions[nb] - restPositions[i];
            const Vec3d c = cage.vertices[nb].pos - cage.vertices[i].pos;
            const f64 rl = length(r), cl = length(c);
            if (rl > 1e-12 && cl > 1e-12) dirs.emplace_back(r * (1.0 / rl), c * (1.0 / cl));
        }
        if (dirs.empty()) {
            setIdentity3x3(vRot[i].data());
            continue;
        }
        if (dirs.size() == 1) {
            rotationBetweenUnitVecs(dirs[0].first, dirs[0].second, vRot[i].data());
            continue;
        }
        f64 A[9] = {0, 0, 0, 0, 0, 0, 0, 0, 0};
        for (const auto& [r, c] : dirs) {
            A[0] += c.x * r.x; A[1] += c.x * r.y; A[2] += c.x * r.z;
            A[3] += c.y * r.x; A[4] += c.y * r.y; A[5] += c.y * r.z;
            A[6] += c.z * r.x; A[7] += c.z * r.y; A[8] += c.z * r.z;
        }
        // Complete rank-2 planar stars with their oriented normal pair before polar decomposition
        for (size_t a = 0; a < dirs.size(); ++a) {
            for (size_t b = a + 1; b < dirs.size(); ++b) {
                const Vec3d nr = cross(dirs[a].first, dirs[b].first);
                const Vec3d nc = cross(dirs[a].second, dirs[b].second);
                const f64 nrl = length(nr), ncl = length(nc);
                if (nrl > 1e-6 && ncl > 1e-6) {
                    const Vec3d r = nr * (1.0 / nrl);
                    const Vec3d c = nc * (1.0 / ncl);
                    A[0] += c.x * r.x; A[1] += c.x * r.y; A[2] += c.x * r.z;
                    A[3] += c.y * r.x; A[4] += c.y * r.y; A[5] += c.y * r.z;
                    A[6] += c.z * r.x; A[7] += c.z * r.y; A[8] += c.z * r.z;
                }
            }
        }
        const f64 detA = A[0] * (A[4] * A[8] - A[5] * A[7]) -
                         A[1] * (A[3] * A[8] - A[5] * A[6]) +
                         A[2] * (A[3] * A[7] - A[4] * A[6]);
        if (std::abs(detA) < 1e-12) {
            rotationBetweenUnitVecs(dirs[0].first, dirs[0].second, vRot[i].data());
        } else {
            extractPolarRotation3x3(A, vRot[i].data());
        }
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

f64 evalMorphSplineWeight(f64 w) {
    if (w < 0.0 || w > 1.0) return w;
    // Canonical half-slope cubic Hermite: h01(w) + 0.5*(h10(w) + h11(w)) = 0.5*w + 1.5*w^2 - w^3
    const f64 t2 = w * w;
    const f64 t3 = t2 * w;
    return 0.5 * w + 1.5 * t2 - t3;
}

std::string nextUniquePoseId(const std::vector<MorphPose>& poses) {
    u64 maxNum = poses.size();
    for (const auto& p : poses) {
        if (p.id.rfind("pose_", 0) == 0) {
            char* end = nullptr;
            const unsigned long long v = std::strtoull(p.id.c_str() + 5, &end, 10);
            if (end && *end == '\0' && v > maxNum) maxNum = static_cast<u64>(v);
        }
    }
    std::string id = "pose_" + std::to_string(maxNum + 1u);
    while (std::any_of(poses.begin(), poses.end(), [&](const MorphPose& p) { return p.id == id; })) {
        ++maxNum;
        id = "pose_" + std::to_string(maxNum + 1u);
    }
    return id;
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

void MorphTag::adaptPolygonReference(const CanonicalMesh& newRest, std::span<const i32> oldToNewVertexMap) {
    isSplineDomain = false;
    if (oldToNewVertexMap.empty() && newRest.positions.size() == restPositions.size()) {
        // Same topology: pose deltas remain relative to the updated reference positions.
        restPositions = newRest.positions;
        ++evalRevision;
        return;
    }
    const size_t newCount = newRest.positions.size();
    if (!oldToNewVertexMap.empty()) {
        for (auto& pose : poses) {
            std::vector<std::pair<u32, Vec3f>> remapped;
            remapped.reserve(pose.deltas.size());
            for (const auto& [oldVi, d] : pose.deltas) {
                if (oldVi < oldToNewVertexMap.size()) {
                    const i32 nv = oldToNewVertexMap[oldVi];
                    if (nv >= 0 && static_cast<size_t>(nv) < newCount) {
                        remapped.push_back({static_cast<u32>(nv), d});
                    }
                }
            }
            pose.deltas = std::move(remapped);
        }
    } else {
        // Fallback when caller does not supply an explicit vertex remap: match surviving vertices by nearest old position
        // via an O(N) 3D spatial hash grid (cell width 1.01e-3 > search radius 1e-3 => 27-neighbor probe is exact!).
        const std::vector<Vec3f>& oldRest = restPositions;
        bool anyDeltas = false;
        for (const auto& pose : poses) {
            if (!pose.deltas.empty()) { anyDeltas = true; break; }
        }
        if (anyDeltas && newCount > 0u && !oldRest.empty()) {
            constexpr f64 kInvCell = 1.0 / 1.01e-3;
            auto packCell = [](i64 qx, i64 qy, i64 qz) -> u64 {
                const u64 ux = static_cast<u64>(qx) & 0x1FFFFFull;
                const u64 uy = static_cast<u64>(qy) & 0x1FFFFFull;
                const u64 uz = static_cast<u64>(qz) & 0x1FFFFFull;
                return ux | (uy << 21) | (uz << 42);
            };
            std::unordered_map<u64, u32> cellHead;
            cellHead.reserve(newCount);
            std::vector<u32> nextInCell(newCount, kInvalidU32);
            // Insert in reverse order so linked-list traversal visits indices in ascending order (deterministic tie-break!).
            for (size_t ni = newCount; ni-- > 0u;) {
                const Vec3f& p = newRest.positions[ni];
                const u64 key = packCell(static_cast<i64>(std::floor(static_cast<f64>(p.x) * kInvCell)),
                                         static_cast<i64>(std::floor(static_cast<f64>(p.y) * kInvCell)),
                                         static_cast<i64>(std::floor(static_cast<f64>(p.z) * kInvCell)));
                auto [it, inserted] = cellHead.emplace(key, static_cast<u32>(ni));
                if (!inserted) {
                    nextInCell[ni] = it->second;
                    it->second     = static_cast<u32>(ni);
                }
            }

            std::vector<u8> claimed(newCount, 0u);
            for (auto& pose : poses) {
                std::fill(claimed.begin(), claimed.end(), u8{0});
                std::vector<std::pair<u32, Vec3f>> remapped;
                remapped.reserve(pose.deltas.size() + 8u);

                // Pass 1: claim stationary same-index vertices in O(1)
                std::vector<u8> oldHandled(pose.deltas.size(), 0u);
                for (size_t di = 0; di < pose.deltas.size(); ++di) {
                    const auto& [oldVi, d] = pose.deltas[di];
                    if (oldVi < newCount && oldVi < oldRest.size() && claimed[oldVi] == 0u) {
                        const Vec3f diff = newRest.positions[oldVi] - oldRest[oldVi];
                        if (dot(diff, diff) < 1e-10f) {
                            claimed[oldVi] = 1u;
                            oldHandled[di] = 1u;
                            remapped.push_back({oldVi, d});
                        }
                    }
                }

                // Pass 2: match shifted aliases 1-to-1 against unclaimed vertices via 27-neighbor spatial grid
                for (size_t di = 0; di < pose.deltas.size(); ++di) {
                    if (oldHandled[di] != 0u) continue;
                    const auto& [oldVi, d] = pose.deltas[di];
                    if (oldVi >= oldRest.size()) continue;
                    const Vec3f& target = oldRest[oldVi];
                    const i64 qx = static_cast<i64>(std::floor(static_cast<f64>(target.x) * kInvCell));
                    const i64 qy = static_cast<i64>(std::floor(static_cast<f64>(target.y) * kInvCell));
                    const i64 qz = static_cast<i64>(std::floor(static_cast<f64>(target.z) * kInvCell));
                    u32 best   = kInvalidU32;
                    f32 bestD2 = 1e-6f;
                    for (i64 dz = -1; dz <= 1; ++dz) {
                        for (i64 dy = -1; dy <= 1; ++dy) {
                            for (i64 dx = -1; dx <= 1; ++dx) {
                                auto it = cellHead.find(packCell(qx + dx, qy + dy, qz + dz));
                                if (it == cellHead.end()) continue;
                                for (u32 ni = it->second; ni != kInvalidU32; ni = nextInCell[ni]) {
                                    if (claimed[ni] != 0u) continue;
                                    const Vec3f diff = newRest.positions[ni] - target;
                                    const f32 d2 = dot(diff, diff);
                                    if (d2 < bestD2 || (d2 == bestD2 && best != kInvalidU32 && ni < best)) {
                                        bestD2 = d2;
                                        best   = ni;
                                    }
                                }
                            }
                        }
                    }
                    if (best != kInvalidU32) {
                        claimed[best] = 1u;
                        remapped.push_back({best, d});
                    }
                }

                // Pass 3: propagate corner delta to any newly split shading aliases sharing an identical logical vertex position
                const size_t baseRemapped = remapped.size();
                for (size_t ri = 0; ri < baseRemapped; ++ri) {
                    const u32 matchedNi = remapped[ri].first;
                    const Vec3f d       = remapped[ri].second;
                    const Vec3f& target = newRest.positions[matchedNi];
                    const i64 qx = static_cast<i64>(std::floor(static_cast<f64>(target.x) * kInvCell));
                    const i64 qy = static_cast<i64>(std::floor(static_cast<f64>(target.y) * kInvCell));
                    const i64 qz = static_cast<i64>(std::floor(static_cast<f64>(target.z) * kInvCell));
                    for (i64 dz = -1; dz <= 1; ++dz) {
                        for (i64 dy = -1; dy <= 1; ++dy) {
                            for (i64 dx = -1; dx <= 1; ++dx) {
                                auto it = cellHead.find(packCell(qx + dx, qy + dy, qz + dz));
                                if (it == cellHead.end()) continue;
                                for (u32 ni = it->second; ni != kInvalidU32; ni = nextInCell[ni]) {
                                    if (claimed[ni] != 0u) continue;
                                    const Vec3f diff = newRest.positions[ni] - target;
                                    if (dot(diff, diff) < 1e-10f) {
                                        claimed[ni] = 1u;
                                        remapped.push_back({ni, d});
                                    }
                                }
                            }
                        }
                    }
                }

                pose.deltas = std::move(remapped);
            }
        } else {
            for (auto& pose : poses) pose.deltas.clear();
        }
    }
    restPositions = newRest.positions;
    ++evalRevision;
}

void MorphTag::adaptSplineReference(const SplineCageData& newRest) {
    isSplineDomain = true;
    // Remap pose deltas by stable SplineVertex::id so topology edits (splits/deletes) preserve unaffected pose deltas
    if (!restCage.vertices.empty()) {
        std::unordered_map<std::string, u32> idToNewIdx;
        idToNewIdx.reserve(newRest.vertices.size());
        for (size_t i = 0; i < newRest.vertices.size(); ++i) {
            idToNewIdx[newRest.vertices[i].id] = static_cast<u32>(i);
        }
        for (auto& pose : poses) {
            std::vector<std::pair<u32, Vec3f>> remapped;
            remapped.reserve(pose.deltas.size());
            for (const auto& [oldVi, d] : pose.deltas) {
                if (oldVi < restCage.vertices.size()) {
                    auto it = idToNewIdx.find(restCage.vertices[oldVi].id);
                    if (it != idToNewIdx.end()) remapped.push_back({it->second, d});
                }
            }
            pose.deltas = std::move(remapped);
        }
    }
    restCage = newRest;
    ++evalRevision;
}

u32 MorphTag::addPoseFromPolygon(const CanonicalMesh& posedMesh, const std::string& name, MorphInterp interp) {
    if (restPositions.empty()) capturePolygonRest(posedMesh);
    MorphPose pose{};
    pose.id     = nextUniquePoseId(poses);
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
    pose.id     = nextUniquePoseId(poses);
    pose.name   = name.empty() ? ("Pose " + std::to_string(poses.size() + 1)) : name;
    pose.interp = interp;
    const size_t n = std::min(restCage.vertices.size(), posedCage.vertices.size());
    for (size_t i = 0; i < n; ++i) {
        const Vec3d d = posedCage.vertices[i].pos - restCage.vertices[i].pos;
        if (dot(d, d) > 1e-12) {
            pose.deltas.push_back({static_cast<u32>(i), {static_cast<f32>(d.x), static_cast<f32>(d.y), static_cast<f32>(d.z)}});
        }
    }
    const size_t ns = std::min(restCage.segments.size(), posedCage.segments.size());
    for (size_t s = 0; s < ns; ++s) {
        const Vec3d dha = posedCage.segments[s].ha - restCage.segments[s].ha;
        const Vec3d dhb = posedCage.segments[s].hb - restCage.segments[s].hb;
        const std::string sid = !restCage.segments[s].id.empty() ? restCage.segments[s].id : ("e" + std::to_string(s));
        if (dot(dha, dha) > 1e-12) {
            pose.handleDeltas.push_back({"ha:" + sid, {static_cast<f32>(dha.x), static_cast<f32>(dha.y), static_cast<f32>(dha.z)}});
        }
        if (dot(dhb, dhb) > 1e-12) {
            pose.handleDeltas.push_back({"hb:" + sid, {static_cast<f32>(dhb.x), static_cast<f32>(dhb.y), static_cast<f32>(dhb.z)}});
        }
    }
    poses.push_back(std::move(pose));
    ++evalRevision;
    return static_cast<u32>(poses.size() - 1);
}

bool MorphTag::removePose(u32 poseIdx) {
    if (poseIdx >= poses.size()) return false;
    poses.erase(poses.begin() + static_cast<ptrdiff_t>(poseIdx));
    if (poses.empty()) {
        activePoseIndex = 0;
        activePoseId.clear();
    } else {
        if (poseIdx < activePoseIndex) {
            --activePoseIndex;
        } else if (activePoseIndex >= poses.size()) {
            activePoseIndex = static_cast<u32>(poses.size() - 1);
        }
        activePoseId = poses[activePoseIndex].id;
    }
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
    if (mode == MorphMode::Modelling) mode = MorphMode::Solve;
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
    pose.handleDeltas.clear();
    const size_t n = std::min(restCage.vertices.size(), sculptedCage.vertices.size());
    for (size_t i = 0; i < n; ++i) {
        const Vec3d d = sculptedCage.vertices[i].pos - restCage.vertices[i].pos;
        if (dot(d, d) > 1e-12) {
            pose.deltas.push_back({static_cast<u32>(i), {static_cast<f32>(d.x), static_cast<f32>(d.y), static_cast<f32>(d.z)}});
        }
    }
    const size_t ns = std::min(restCage.segments.size(), sculptedCage.segments.size());
    for (size_t s = 0; s < ns; ++s) {
        const Vec3d dha = sculptedCage.segments[s].ha - restCage.segments[s].ha;
        const Vec3d dhb = sculptedCage.segments[s].hb - restCage.segments[s].hb;
        const std::string sid = !restCage.segments[s].id.empty() ? restCage.segments[s].id : ("e" + std::to_string(s));
        if (dot(dha, dha) > 1e-12) {
            pose.handleDeltas.push_back({"ha:" + sid, {static_cast<f32>(dha.x), static_cast<f32>(dha.y), static_cast<f32>(dha.z)}});
        }
        if (dot(dhb, dhb) > 1e-12) {
            pose.handleDeltas.push_back({"hb:" + sid, {static_cast<f32>(dhb.x), static_cast<f32>(dhb.y), static_cast<f32>(dhb.z)}});
        }
    }
    editSession.suspendAutoEval = false;
    ++evalRevision;
    return true;
}

bool MorphTag::solveWeightsFromTargets(std::span<const std::pair<u32, Vec3f>> targetVertPositions, f64 damping) {
    const size_t P = poses.size();
    if (P == 0 || targetVertPositions.empty()) return false;

    const f64 lam = std::max(damping, 1e-8);
    const size_t restCount = isSplineDomain ? restCage.vertices.size() : restPositions.size();
    auto getRestPos = [&](u32 vi) -> Vec3d {
        if (isSplineDomain) return restCage.vertices[vi].pos;
        const Vec3f& rp = restPositions[vi];
        return {static_cast<f64>(rp.x), static_cast<f64>(rp.y), static_cast<f64>(rp.z)};
    };

    // Collect valid targets
    struct TargetItem { u32 vi; Vec3d rest; Vec3d target; };
    std::vector<TargetItem> items;
    items.reserve(targetVertPositions.size());
    for (const auto& [vi, tp] : targetVertPositions) {
        if (vi >= restCount) continue;
        items.push_back({vi, getRestPos(vi), {static_cast<f64>(tp.x), static_cast<f64>(tp.y), static_cast<f64>(tp.z)}});
    }
    if (items.empty()) return false;

    // Precompute per-pose Arc centroids, spline-neighbor links, and deltas for target vertices
    bool anyNonlinear = false;
    std::vector<Vec3d> arcCentroids(P, {0, 0, 0});
    std::vector<size_t> splinePoseIdx;
    for (size_t p = 0; p < P; ++p) {
        if (poses[p].interp != MorphInterp::Linear) anyNonlinear = true;
        if (poses[p].interp == MorphInterp::Spline) splinePoseIdx.push_back(p);
        if (poses[p].interp == MorphInterp::Arc && !poses[p].deltas.empty()) {
            Vec3d c{0, 0, 0};
            for (const auto& [dvIdx, _] : poses[p].deltas) {
                if (dvIdx < restCount) c = c + getRestPos(dvIdx);
            }
            arcCentroids[p] = c * (1.0 / static_cast<f64>(poses[p].deltas.size()));
        }
    }
    std::vector<int> nextSplinePose(P, -1);
    for (size_t k = 0; k + 1 < splinePoseIdx.size(); ++k) {
        nextSplinePose[splinePoseIdx[k]] = static_cast<int>(splinePoseIdx[k + 1]);
    }
    // poseDeltas[p][ti] = delta of pose p at target item ti
    std::vector<std::vector<Vec3d>> poseDeltas(P, std::vector<Vec3d>(items.size(), {0, 0, 0}));
    std::vector<std::vector<bool>>  poseHasDelta(P, std::vector<bool>(items.size(), false));
    for (size_t p = 0; p < P; ++p) {
        for (size_t ti = 0; ti < items.size(); ++ti) {
            for (const auto& [dvIdx, dv] : poses[p].deltas) {
                if (dvIdx == items[ti].vi) {
                    poseDeltas[p][ti] = {static_cast<f64>(dv.x), static_cast<f64>(dv.y), static_cast<f64>(dv.z)};
                    poseHasDelta[p][ti] = true;
                    break;
                }
            }
        }
    }

    auto evalPoseContribution = [&](size_t p, size_t ti, f64 w) -> Vec3d {
        if (!poseHasDelta[p][ti]) return {0, 0, 0};
        const Vec3d& d = poseDeltas[p][ti];
        const auto interp = poses[p].interp;
        if (interp == MorphInterp::Linear) return d * w;
        if (interp == MorphInterp::Spline) {
            const f64 sw = evalMorphSplineWeight(w);
            Vec3d boost{0, 0, 0};
            const int np = nextSplinePose[p];
            if (np >= 0 && w > 0.0 && w < 1.0 && poseHasDelta[static_cast<size_t>(np)][ti]) {
                const f64 h11 = w * w * w - w * w;
                boost = (poseDeltas[static_cast<size_t>(np)][ti] - d) * (0.25 * h11);
            }
            return d * sw + boost;
        }
        // MorphInterp::Arc
        const Vec3d& restP = items[ti].rest;
        const Vec3d& cen = arcCentroids[p];
        const Vec3d r0 = restP - cen;
        const Vec3d r1 = (restP + d) - cen;
        const f64 l0 = length(r0), l1 = length(r1);
        if (l0 > 1e-6 && l1 > 1e-6) {
            const Vec3d u0 = r0 * (1.0 / l0), u1 = r1 * (1.0 / l1);
            const f64 ang = std::acos(std::clamp(dot(u0, u1), -1.0, 1.0));
            if (ang > 1e-3 && ang < kPiD - 1e-3) {
                const Vec3d sl = (u0 * std::sin((1.0 - w) * ang) + u1 * std::sin(w * ang)) * (1.0 / std::sin(ang));
                const f64 iL = l0 + (l1 - l0) * w;
                return (cen + sl * iL) - restP;
            }
        }
        return d * w;
    };

    auto solveLinearSystem = [&](std::vector<f64> A, std::vector<f64> b) -> std::vector<f64> {
        std::vector<f64> x(P, 0.0);
        for (size_t col = 0; col < P; ++col) {
            size_t piv = col;
            f64 best = std::abs(A[col * P + col]);
            for (size_t r = col + 1; r < P; ++r) {
                if (std::abs(A[r * P + col]) > best) { best = std::abs(A[r * P + col]); piv = r; }
            }
            if (best < 1e-18) continue;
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
            for (size_t c = r + 1; c < P; ++c) sum -= A[r * P + c] * x[c];
            const f64 diag = A[r * P + r];
            x[r] = (std::abs(diag) > 1e-18) ? (sum / diag) : 0.0;
        }
        return x;
    };

    // Warm-start + multi-start bounded solve: respects pose [minWeight, maxWeight] and stabilizes drags near current weights
    if (mode == MorphMode::Modelling) mode = MorphMode::Solve;
    std::vector<f64> lo(P, 0.0), hi(P, 1.0), wInit(P, 0.0);
    for (size_t p = 0; p < P; ++p) {
        const f64 mn = std::isfinite(poses[p].minWeight) ? poses[p].minWeight : 0.0;
        const f64 mx = std::isfinite(poses[p].maxWeight) ? poses[p].maxWeight : 1.0;
        lo[p] = (mx > mn) ? mn : -2.0;
        hi[p] = (mx > mn) ? mx : 2.0;
        wInit[p] = std::clamp(poses[p].weight * 0.01, lo[p], hi[p]);
    }

    auto evalCost = [&](const std::vector<f64>& wv, std::vector<Vec3d>& resOut, const std::vector<f64>& regCenter) -> f64 {
        resOut.resize(items.size());
        f64 cost = 0.0;
        for (size_t ti = 0; ti < items.size(); ++ti) {
            Vec3d pred = items[ti].rest;
            for (size_t p = 0; p < P; ++p) pred = pred + evalPoseContribution(p, ti, wv[p]);
            const Vec3d r = items[ti].target - pred;
            resOut[ti] = r;
            cost += dot(r, r);
        }
        for (size_t p = 0; p < P; ++p) {
            const f64 dw = wv[p] - regCenter[p];
            cost += lam * dw * dw;
        }
        return cost;
    };

    auto runLm = [&](std::vector<f64> wStart, const std::vector<f64>& regCenter) -> std::pair<f64, std::vector<f64>> {
        std::vector<f64> w = std::move(wStart);
        std::vector<Vec3d> res;
        f64 curCost = evalCost(w, res, regCenter);
        f64 mu = 1e-6;
        constexpr f64 kEps = 1e-7;
        for (int iter = 0; iter < 32; ++iter) {
            std::vector<f64> A(P * P, 0.0);
            std::vector<f64> b(P, 0.0);
            for (size_t p = 0; p < P; ++p) {
                A[p * P + p] = lam + mu;
                b[p] = -lam * (w[p] - regCenter[p]);
            }
            for (size_t ti = 0; ti < items.size(); ++ti) {
                std::vector<Vec3d> jac(P, {0, 0, 0});
                for (size_t p = 0; p < P; ++p) {
                    if (!poseHasDelta[p][ti]) continue;
                    const Vec3d fp = evalPoseContribution(p, ti, w[p] + kEps);
                    const Vec3d fm = evalPoseContribution(p, ti, w[p] - kEps);
                    jac[p] = (fp - fm) * (0.5 / kEps);
                }
                for (size_t r = 0; r < P; ++r) {
                    if (dot(jac[r], jac[r]) <= 1e-24) continue;
                    b[r] += dot(jac[r], res[ti]);
                    for (size_t c = r; c < P; ++c) {
                        const f64 v = dot(jac[r], jac[c]);
                        A[r * P + c] += v;
                        if (r != c) A[c * P + r] += v;
                    }
                }
            }
            const std::vector<f64> dw = solveLinearSystem(std::move(A), std::move(b));
            f64 stepSq = 0.0;
            std::vector<f64> cand(P);
            for (size_t p = 0; p < P; ++p) {
                cand[p] = std::clamp(w[p] + dw[p], lo[p], hi[p]);
                stepSq += (cand[p] - w[p]) * (cand[p] - w[p]);
            }
            std::vector<Vec3d> candRes;
            const f64 candCost = evalCost(cand, candRes, regCenter);
            if (candCost < curCost) {
                w = std::move(cand);
                res = std::move(candRes);
                curCost = candCost;
                mu = std::max(mu * 0.25, 1e-12);
                if (stepSq < 1e-24) break;
            } else {
                mu *= 8.0;
                if (mu > 1e8) break;
            }
        }
        return {curCost, std::move(w)};
    };

    std::vector<f64> w(P, 0.0);
    if (!anyNonlinear) {
        std::vector<f64> A(P * P, 0.0);
        std::vector<f64> b(P, 0.0);
        for (size_t p = 0; p < P; ++p) {
            A[p * P + p] = lam;
            b[p] = lam * wInit[p];
        }
        for (size_t ti = 0; ti < items.size(); ++ti) {
            const Vec3d dy = items[ti].target - items[ti].rest;
            for (size_t r = 0; r < P; ++r) {
                if (!poseHasDelta[r][ti]) continue;
                b[r] += dot(poseDeltas[r][ti], dy);
                for (size_t c = r; c < P; ++c) {
                    if (!poseHasDelta[c][ti]) continue;
                    const f64 v = dot(poseDeltas[r][ti], poseDeltas[c][ti]);
                    A[r * P + c] += v;
                    if (r != c) A[c * P + r] += v;
                }
            }
        }
        w = solveLinearSystem(std::move(A), std::move(b));
        bool clamped = false;
        for (size_t p = 0; p < P; ++p) {
            const f64 c = std::clamp(w[p], lo[p], hi[p]);
            if (c != w[p]) { w[p] = c; clamped = true; }
        }
        if (clamped) {
            // Projected LM refinement when active bounds are hit
            w = runLm(w, wInit).second;
        }
    } else {
        auto [costWarm, wWarm] = runLm(wInit, wInit);
        std::vector<f64> zeros(P, 0.0);
        for (size_t p = 0; p < P; ++p) zeros[p] = std::clamp(0.0, lo[p], hi[p]);
        auto [costZero, wZero] = runLm(zeros, wInit);
        w = (costZero + 1e-12 < costWarm) ? std::move(wZero) : std::move(wWarm);
    }

    for (size_t p = 0; p < P; ++p) {
        if (std::isfinite(w[p])) {
            poses[p].weight = std::clamp(w[p], lo[p], hi[p]) * 100.0;
        }
    }
    ++evalRevision;
    return true;
}

bool MorphTag::evaluatePolygon(CanonicalMesh& mesh) const {
    if (!enabled || isSplineDomain || restPositions.empty()) return false;
    if (mode == MorphMode::Modelling) return false;
    if (mode == MorphMode::Edit && editSession.suspendAutoEval) return false;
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
                const f32 sWeight = static_cast<f32>(evalMorphSplineWeight(static_cast<f64>(w)));
                const f32 t = std::clamp(w, 0.0f, 1.0f);
                const f32 h11 = t * t * t - t * t;
                // Find neighbor spline pose for smooth tangent blending if present
                const MorphPose* nextP = nullptr;
                for (size_t k = 0; k + 1 < splinePoseIdx.size(); ++k) {
                    if (splinePoseIdx[k] == pi) { nextP = &poses[splinePoseIdx[k + 1]]; break; }
                }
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
    if (mode == MorphMode::Modelling) return false;
    if (mode == MorphMode::Edit && editSession.suspendAutoEval) return false;
    cage = restCage;
    std::vector<Vec3d> restPos(restCage.vertices.size());
    std::vector<std::pair<Vec3d, Vec3d>> restH(restCage.segments.size());
    for (size_t i = 0; i < restCage.vertices.size(); ++i) restPos[i] = restCage.vertices[i].pos;
    for (size_t i = 0; i < restCage.segments.size(); ++i) restH[i] = {restCage.segments[i].ha, restCage.segments[i].hb};

    bool anyMoved = false;
    bool anyExplicitHandleDelta = false;
    auto applyHandleDeltas = [&](const MorphPose& pose, f64 weightScale) {
        if (pose.handleDeltas.empty() || std::abs(weightScale) < 1e-6) return;
        anyExplicitHandleDelta = true;
        for (const auto& [hk, hd] : pose.handleDeltas) {
            if (hk.size() < 4u) continue;
            const bool isHa = (hk.rfind("ha:", 0) == 0);
            const bool isHb = (hk.rfind("hb:", 0) == 0);
            if (!isHa && !isHb) continue;
            std::string idStr = hk.substr(3);
            std::string stripped = idStr;
            if (!stripped.empty() && (stripped[0] == 's' || stripped[0] == 'S' || stripped[0] == 'e' || stripped[0] == 'E')) stripped.erase(stripped.begin());
            bool matchedSeg = false;
            for (size_t si = 0; si < cage.segments.size(); ++si) {
                auto& seg = cage.segments[si];
                const std::string fallbackId = "e" + std::to_string(si);
                if ((!seg.id.empty() && (seg.id == idStr || seg.id == stripped || seg.id == ("s" + stripped) || seg.id == ("e" + stripped))) ||
                    (seg.id.empty() && (idStr == fallbackId || idStr == ("s" + std::to_string(si)) || stripped == std::to_string(si)))) {
                    const Vec3d delta{hd.x * weightScale, hd.y * weightScale, hd.z * weightScale};
                    if (isHa) seg.ha = seg.ha + delta;
                    else      seg.hb = seg.hb + delta;
                    matchedSeg = true;
                    break;
                }
            }
            (void)matchedSeg;
        }
    };

    if (mode == MorphMode::Edit && activePoseIndex < poses.size()) {
        for (const auto& [vi, d] : poses[activePoseIndex].deltas) {
            if (vi < cage.vertices.size()) {
                cage.vertices[vi].pos = restPos[vi] + Vec3d{d.x, d.y, d.z};
                anyMoved = true;
            }
        }
        applyHandleDeltas(poses[activePoseIndex], 1.0);
    } else {
        std::vector<size_t> splinePoseIdx;
        for (size_t pi = 0; pi < poses.size(); ++pi) {
            if (poses[pi].interp == MorphInterp::Spline) splinePoseIdx.push_back(pi);
        }
        for (size_t pi = 0; pi < poses.size(); ++pi) {
            const auto& pose = poses[pi];
            const f64 w = pose.weight * 0.01;
            if (std::abs(w) < 1e-6 || (pose.deltas.empty() && pose.handleDeltas.empty())) continue;
            anyMoved = true;
            if (pose.interp == MorphInterp::Arc) {
                Vec3d restCen{0, 0, 0};
                if (!pose.deltas.empty()) {
                    for (const auto& [vi, _] : pose.deltas) {
                        if (vi < restPos.size()) restCen = restCen + restPos[vi];
                    }
                    restCen = restCen * (1.0 / static_cast<f64>(pose.deltas.size()));
                }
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
                const f64 sW = evalMorphSplineWeight(w);
                const f64 t = std::clamp(w, 0.0, 1.0);
                const f64 h11 = t * t * t - t * t;
                const MorphPose* nextP = nullptr;
                for (size_t k = 0; k + 1 < splinePoseIdx.size(); ++k) {
                    if (splinePoseIdx[k] == pi) { nextP = &poses[splinePoseIdx[k + 1]]; break; }
                }
                for (const auto& [vi, d] : pose.deltas) {
                    if (vi >= cage.vertices.size()) continue;
                    Vec3d boost{0, 0, 0};
                    if (nextP && w > 0.0 && w < 1.0) {
                        for (const auto& [nvi, nd] : nextP->deltas) {
                            if (nvi == vi) {
                                boost = Vec3d{nd.x - d.x, nd.y - d.y, nd.z - d.z} * (0.25 * h11);
                                break;
                            }
                        }
                    }
                    cage.vertices[vi].pos = cage.vertices[vi].pos + Vec3d{d.x * sW, d.y * sW, d.z * sW} + boost;
                }
            } else {
                for (const auto& [vi, d] : pose.deltas) {
                    if (vi < cage.vertices.size()) {
                        cage.vertices[vi].pos = cage.vertices[vi].pos + Vec3d{d.x * w, d.y * w, d.z * w};
                    }
                }
            }
            applyHandleDeltas(pose, pose.interp == MorphInterp::Spline ? evalMorphSplineWeight(w) : w);
        }
    }
    if (anyMoved && !anyExplicitHandleDelta) {
        updateSplineHandlesPolar(restCage, restPos, restH, cage);
    }
    return true;
}

void SplinePhysicsTag::pinVertices(std::span<const u32> verts, bool pinned, size_t totalVerts, const SplineCageData* cage) {
    if (vertexMasses.size() < totalVerts) vertexMasses.resize(totalVerts, 1.0);
    for (u32 vi : verts) {
        if (vi < vertexMasses.size()) {
            const f64 newM = pinned ? 0.0 : 1.0;
            vertexMasses[vi] = newM;
            if (!namedMasses.empty() && cage && vi < cage->vertices.size()) {
                const std::string& rawId = cage->vertices[vi].id;
                const std::string idxKey = std::to_string(vi);
                const std::string synKey = "v" + idxKey;
                const std::string idKey  = !rawId.empty() ? ((!rawId.empty() && rawId[0] == 'v') ? rawId : ("v" + rawId)) : synKey;
                bool updated = false;
                for (auto& [k, v] : namedMasses) {
                    if ((!rawId.empty() && (k == idKey || k == rawId)) || k == synKey || k == idxKey) { v = newM; updated = true; }
                }
                if (!updated) namedMasses.push_back({idKey, newM});
            }
        }
    }
}

void SplinePhysicsTag::syncNamedMasses(const SplineCageData& cage) {
    const size_t nv = cage.vertices.size();
    if (namedMasses.empty()) return;
    vertexMasses.resize(nv, std::max(vertexMass, 0.0));
    for (size_t i = 0; i < nv; ++i) {
        const std::string& rawId = cage.vertices[i].id;
        const std::string idxKey = std::to_string(i);
        const std::string synKey = "v" + idxKey;
        const std::string idKey  = !rawId.empty() ? ((rawId[0] == 'v') ? rawId : ("v" + rawId)) : synKey;
        f64 resolved = std::max(vertexMass, 0.0);
        for (const auto& [k, v] : namedMasses) {
            if ((!rawId.empty() && (k == idKey || k == rawId)) || k == synKey || k == idxKey) {
                resolved = std::max(v, 0.0);
                break;
            }
        }
        vertexMasses[i] = resolved;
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
    if (!namedMasses.empty()) {
        syncNamedMasses(cage);
    } else if (vertexMasses.size() != nv) {
        if (vertexMass <= 1e-9) {
            vertexMasses.assign(nv, 0.0);
        } else {
            vertexMasses.assign(nv, 1.0);
            if (nv > 0) vertexMasses[0] = 0.0; // Default pin first control so spline hangs cleanly
        }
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
    // 2-ring bend constraints between opposite neighbors of every vertex (dot < -0.25 matches FrameSplinePhysics)
    std::unordered_set<u64> seenBend;
    for (size_t v = 0; v < nv; ++v) {
        const auto& nbs = adj[v];
        for (size_t i = 0; i < nbs.size(); ++i) {
            const Vec3d da = restPos[nbs[i]] - restPos[v];
            const f64 la = length(da);
            if (la <= 1e-9) continue;
            for (size_t j = i + 1; j < nbs.size(); ++j) {
                const Vec3d db = restPos[nbs[j]] - restPos[v];
                const f64 lb = length(db);
                if (lb <= 1e-9) continue;
                if (dot(da, db) / (la * lb) > -0.25) continue;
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
    simStep = 0;
    lastKinetic = 0.0;
    lastMaxDisp = 0.0;
    initialized = true;
}

bool SplinePhysicsTag::restoreToRest(SplineCageData& cage) {
    if (!initialized || restPos.size() != cage.vertices.size()) {
        resetFromCage(cage);
        return true;
    }
    const size_t nv = cage.vertices.size();
    prevPos.resize(nv);
    for (size_t i = 0; i < nv; ++i) {
        cage.vertices[i].pos = restPos[i];
        prevPos[i] = restPos[i];
    }
    const size_t ns = std::min(cage.segments.size(), restHandles.size());
    for (size_t s = 0; s < ns; ++s) {
        cage.segments[s].ha = restHandles[s].first;
        cage.segments[s].hb = restHandles[s].second;
    }
    simStep = 0;
    lastKinetic = 0.0;
    lastMaxDisp = 0.0;
    return true;
}

bool SplinePhysicsTag::step(SplineCageData& cage, f64 dtSec, const std::vector<Vec3d>* kinematicTargets) {
    if (!enabled || cage.vertices.empty()) return false;
    const f64 dt = std::clamp(dtSec, 1.0 / 240.0, 1.0 / 20.0);
    if (!initialized || restPos.size() != cage.vertices.size()) {
        resetFromCage(cage);
    } else if (!namedMasses.empty()) {
        syncNamedMasses(cage);
    }

    const size_t nv = cage.vertices.size();
    std::vector<Vec3d> cur(nv);
    std::vector<f64> invM(nv, 0.0);
    u32 dynCount = 0u, pinCount = 0u;
    const bool useDirectMass = !namedMasses.empty();

    for (size_t i = 0; i < nv; ++i) {
        const f64 baseM = (i < vertexMasses.size()) ? vertexMasses[i] : (useDirectMass ? vertexMass : 1.0);
        const f64 m = useDirectMass
                          ? ((baseM <= 1e-9) ? 0.0 : baseM)
                          : ((baseM <= 1e-9 || vertexMass <= 1e-9) ? 0.0 : (baseM * std::max(vertexMass, 1e-4)));
        const Vec3d tgtRest = (kinematicTargets && i < kinematicTargets->size()) ? (*kinematicTargets)[i] : restPos[i];
        if (m <= 1e-9) {
            cur[i]     = (kinematicTargets && i < kinematicTargets->size()) ? tgtRest : cage.vertices[i].pos;
            prevPos[i] = cur[i];
            invM[i]    = 0.0;
            ++pinCount;
        } else {
            ++dynCount;
            invM[i] = 1.0 / m;
            const Vec3d vel = (cage.vertices[i].pos - prevPos[i]) * std::clamp(damping, 0.8, 1.0);
            prevPos[i] = cage.vertices[i].pos;
            cur[i] = cage.vertices[i].pos + vel + gravity * (dt * dt);
            // Soft follow-tether toward rest/Morph target pose
            if (followStiff > 1e-6) {
                cur[i] = cur[i] + (tgtRest - cur[i]) * std::clamp(followStiff * dt * 10.0, 0.0, 0.5);
            }
        }
    }

    auto solveDist = [&](const std::vector<DistConstraint>& list, f64 liveStiff) {
        const f64 s = std::clamp(liveStiff, 0.0, 1.0);
        if (s <= 1e-9) return;
        for (const auto& c : list) {
            const f64 wa = invM[c.a], wb = invM[c.b];
            const f64 wSum = wa + wb;
            if (wSum <= 1e-12) continue;
            const Vec3d d = cur[c.b] - cur[c.a];
            const f64 len = length(d);
            if (len <= 1e-12) continue;
            const f64 err = (len - c.restLen) * s;
            const Vec3d corr = d * (err / (len * wSum));
            if (wa > 0.0) cur[c.a] = cur[c.a] + corr * wa;
            if (wb > 0.0) cur[c.b] = cur[c.b] - corr * wb;
        }
    };

    const u32 iters = std::clamp(iterations, 1u, 32u);
    for (u32 it = 0; it < iters; ++it) {
        solveDist(stretchConstraints, stretchStiff);
        solveDist(bendConstraints, bendStiff);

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

    f64 ke = 0.0, maxDisp = 0.0;
    for (size_t i = 0; i < nv; ++i) {
        cage.vertices[i].pos = cur[i];
        if (invM[i] > 0.0) {
            const Vec3d v = (cur[i] - prevPos[i]) * (1.0 / dt);
            ke += 0.5 * (1.0 / invM[i]) * dot(v, v);
        }
        if (i < restPos.size()) maxDisp = std::max(maxDisp, length(cur[i] - restPos[i]));
    }
    ++simStep;
    lastKinetic = ke;
    lastMaxDisp = maxDisp;
    lastDynamicVerts = dynCount;
    lastPinnedVerts  = pinCount;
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

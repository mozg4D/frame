#include "editor/physics_edit.hpp"
#include "geometry/incident_rows.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>
#include <unordered_set>

namespace frame::editor::physics_edit {

namespace {

inline constexpr f64 kMaxExactStep = 9007199254740991.0;

inline bool finiteVec3(Vec3d v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

inline bool colliderEqual(const PhysicsCollider& a, const PhysicsCollider& b) noexcept {
    return a.kind == b.kind &&
           a.radiusMm == b.radiusMm &&
           a.aMm.x == b.aMm.x && a.aMm.y == b.aMm.y && a.aMm.z == b.aMm.z &&
           a.bMm.x == b.bMm.x && a.bMm.y == b.bMm.y && a.bMm.z == b.bMm.z;
}

inline bool validCollider(const PhysicsCollider& c) noexcept {
    if (c.kind != PhysicsCollider::Kind::Sphere && c.kind != PhysicsCollider::Kind::Capsule) return false;
    if (!std::isfinite(c.radiusMm) || !(c.radiusMm > 0.0)) return false;
    if (!finiteVec3(c.aMm)) return false;
    if (c.kind == PhysicsCollider::Kind::Capsule && !finiteVec3(c.bMm)) return false;
    return true;
}

inline bool massesEqual(const std::vector<std::pair<std::string, f64>>& a,
                        const std::vector<std::pair<std::string, f64>>& b) {
    if (a.size() != b.size()) return false;
    std::unordered_map<std::string_view, f64> mapA;
    mapA.reserve(a.size() * 2u + 1u);
    for (const auto& [k, v] : a) mapA[k] = v;
    if (mapA.size() != a.size()) return false;
    for (const auto& [k, v] : b) {
        auto it = mapA.find(k);
        if (it == mapA.end() || it->second != v) return false;
    }
    return true;
}

} // namespace

bool validMass(f64 mass) noexcept {
    return mass == 0.0 || (mass > 0.0 && std::isfinite(mass) && std::isfinite(1.0 / mass));
}

bool validSubsteps(f64 steps) noexcept {
    return std::isfinite(steps) && steps >= 1.0 &&
           steps <= static_cast<f64>(std::numeric_limits<u32>::max()) &&
           std::floor(steps) == steps;
}

bool configsEqual(const PhysicsConfigMm& a, const PhysicsConfigMm& b) noexcept {
    if (a.version != b.version || a.enabled != b.enabled ||
        a.defaultMass != b.defaultMass ||
        a.gravityMm.x != b.gravityMm.x || a.gravityMm.y != b.gravityMm.y || a.gravityMm.z != b.gravityMm.z ||
        a.damping != b.damping || a.stiffness != b.stiffness ||
        a.bendStiffness != b.bendStiffness || a.followStiffness != b.followStiffness ||
        a.substeps != b.substeps || a.hasGroundY != b.hasGroundY ||
        (a.hasGroundY && a.groundYMm != b.groundYMm) ||
        a.colliders.size() != b.colliders.size() ||
        !massesEqual(a.masses, b.masses)) {
        return false;
    }
    for (size_t i = 0; i < a.colliders.size(); ++i) {
        if (!colliderEqual(a.colliders[i], b.colliders[i])) return false;
    }
    return true;
}

Status validatePhysicsConfig(const PhysicsConfigMm& cfg, std::string* outError) noexcept {
    if (cfg.version != 1u) {
        if (outError) *outError = "Invalid physics metadata";
        return Status::InvalidArgument;
    }
    if (!validMass(cfg.defaultMass)) {
        if (outError) *outError = "Expected zero or a positive mass with finite reciprocal";
        return Status::InvalidArgument;
    }
    if (!finiteVec3(cfg.gravityMm)) {
        if (outError) *outError = "Invalid physics gravity";
        return Status::InvalidArgument;
    }
    if (!std::isfinite(cfg.damping) || cfg.damping < 0.0 || cfg.damping > 1.0) {
        if (outError) *outError = "damping must be in [0, 1]";
        return Status::InvalidArgument;
    }
    if (!std::isfinite(cfg.stiffness) || cfg.stiffness < 0.0 || cfg.stiffness > 1.0) {
        if (outError) *outError = "stiffness must be in [0, 1]";
        return Status::InvalidArgument;
    }
    if (!std::isfinite(cfg.bendStiffness) || cfg.bendStiffness < 0.0 || cfg.bendStiffness > 1.0) {
        if (outError) *outError = "bendStiffness must be in [0, 1]";
        return Status::InvalidArgument;
    }
    if (!std::isfinite(cfg.followStiffness) || cfg.followStiffness < 0.0 || cfg.followStiffness > 1.0) {
        if (outError) *outError = "followStiffness must be in [0, 1]";
        return Status::InvalidArgument;
    }
    if (cfg.substeps < 1u) {
        if (outError) *outError = "substeps must be a positive uint32";
        return Status::InvalidArgument;
    }
    if (cfg.hasGroundY && (!std::isfinite(cfg.groundYMm) || std::abs(cfg.groundYMm) > SplinePhysicsTag::maxCoordinateMm)) {
        if (outError) *outError = "Physics ground exceeds Float32 coordinates";
        return Status::InvalidArgument;
    }
    for (const auto& [k, m] : cfg.masses) {
        if (k.empty() || !validMass(m)) {
            if (outError) *outError = "Invalid vertex mass";
            return Status::InvalidArgument;
        }
    }
    for (const auto& c : cfg.colliders) {
        if (!validCollider(c)) {
            if (outError) *outError = "Invalid physics collider";
            return Status::InvalidArgument;
        }
    }
    return Status::Ok;
}

Status planPhysicsConfigure(const std::optional<PhysicsConfigMm>& before,
                            bool hasSplineCage,
                            const PhysicsConfigurePatch& patch,
                            PhysicsConfigPlan& out,
                            std::string* outError) {
    out = {};
    if (patch.remove) {
        if (!before.has_value()) return Status::NoOp;
        out.removed = true;
        return Status::Ok;
    }
    if (!hasSplineCage) {
        if (outError) *outError = "Physics requires a spline cage";
        return Status::Unsupported;
    }

    PhysicsConfigMm next = before.value_or(PhysicsConfigMm{});
    if (patch.hasEnabled)      next.enabled = patch.enabled;
    if (patch.hasDefaultMass)  next.defaultMass = patch.defaultMass;
    if (patch.hasGravity)      next.gravityMm = patch.gravityMm;
    if (patch.hasDamping)      next.damping = patch.damping;
    if (patch.hasStiffness)    next.stiffness = patch.stiffness;
    if (patch.hasBendStiff)    next.bendStiffness = patch.bendStiffness;
    if (patch.hasFollowStiff)  next.followStiffness = patch.followStiffness;
    if (patch.hasSubsteps) {
        if (!validSubsteps(patch.substepsRaw)) {
            if (outError) *outError = "substeps must be a positive uint32";
            return Status::InvalidArgument;
        }
        next.substeps = static_cast<u32>(patch.substepsRaw);
    }
    if (patch.hasGroundY) {
        if (patch.groundYIsNull) {
            next.hasGroundY = false;
            next.groundYMm = 0.0;
        } else {
            next.hasGroundY = true;
            next.groundYMm = patch.groundYMm;
        }
    }
    if (patch.hasColliders) {
        next.colliders = patch.colliders;
    }

    if (const Status vs = validatePhysicsConfig(next, outError); vs != Status::Ok) return vs;

    out.next = std::move(next);
    if (before.has_value() && configsEqual(*before, out.next)) {
        return Status::NoOp;
    }
    return Status::Ok;
}

Status planPhysicsSetMasses(const std::optional<PhysicsConfigMm>& before,
                            std::span<const std::string_view> cageVertIds,
                            const PhysicsMassPatch& patch,
                            PhysicsConfigPlan& out,
                            std::string* outError) {
    out = {};
    if (cageVertIds.empty()) {
        if (outError) *outError = "Physics requires a spline cage";
        return Status::Unsupported;
    }
    if (patch.hasDefaultMass && !validMass(patch.defaultMass)) {
        if (outError) *outError = "Expected zero or a positive mass with finite reciprocal";
        return Status::InvalidArgument;
    }
    std::unordered_set<std::string_view> validVerts;
    validVerts.reserve(cageVertIds.size() * 2u + 1u);
    for (std::string_view v : cageVertIds) validVerts.insert(v);

    for (const auto& [k, m] : patch.masses) {
        if (!validVerts.contains(k)) {
            if (outError) *outError = "Unknown spline vertex: " + k;
            return Status::InvalidArgument;
        }
        if (!validMass(m)) {
            if (outError) *outError = "Invalid mass for vertex " + k;
            return Status::InvalidArgument;
        }
    }

    PhysicsConfigMm next = before.value_or(PhysicsConfigMm{});
    if (patch.hasDefaultMass) next.defaultMass = patch.defaultMass;
    if (patch.replace) next.masses.clear();
    if (!patch.masses.empty()) {
        std::unordered_map<std::string, size_t> byId;
        byId.reserve(next.masses.size() * 2u + patch.masses.size() * 2u + 1u);
        for (size_t i = 0; i < next.masses.size(); ++i) byId.emplace(next.masses[i].first, i);
        for (const auto& [k, m] : patch.masses) {
            auto [it, inserted] = byId.try_emplace(k, next.masses.size());
            if (inserted) next.masses.emplace_back(k, m);
            else next.masses[it->second].second = m;
        }
    }

    if (const Status vs = validatePhysicsConfig(next, outError); vs != Status::Ok) return vs;

    const auto counts = summarizePhysicsCounts(next, cageVertIds);
    out.dynamicCount = counts.dynamicVertices;
    out.pinnedCount  = counts.pinnedVertices;
    out.next         = std::move(next);

    if (before.has_value() && configsEqual(*before, out.next)) {
        return Status::NoOp;
    }
    return Status::Ok;
}

bool buildPhysicsTopology(std::span<const Vec3d> restPos,
                          std::span<const std::array<u32, 2>> edges,
                          PhysicsTopology& out) {
    out = {};
    const size_t nv = restPos.size();
    const size_t ne = edges.size();
    for (const auto& p : restPos) {
        if (!finiteVec3(p)) return false;
    }
    // Signed endpoint IDs share the -1 sentinel with the solver's star pairs.
    ExpansionBudget budget{ExpansionBudget::remainingBytes()};
    if (nv > u64(INT32_MAX) + 1 || ne > UINT32_MAX / 2 ||
        !budget.reserve(out.restEdgeLen, ne) || !budget.reserve(out.starPairs, nv)) return false;
    for (const auto& edge : edges) {
        const auto [a, b] = edge;
        if (a >= nv || b >= nv) return false;
        out.restEdgeLen.push_back(length(restPos[b] - restPos[a]));
    }
    auto endpoint = [&](u32 i, u32 c) { return edges[i][0] == edges[i][1] ? UINT32_MAX : edges[i][c]; };
    auto neighbor = [&](u32 i, u32 c) { return edges[i][1 - c]; };
    if (!buildIncidentRows<2>(out.adjOffsets, out.adjData, static_cast<u32>(nv), ne,
                              endpoint, neighbor, budget)) return false;

    // Visit each pair once for bend lengths and planar polar completion.
    out.starPairs.assign(nv, {-1, -1});
    std::unordered_set<u64> seenBend;
    for (size_t v = 0; v < nv; ++v) {
        const u32 start = out.adjOffsets[v], end = out.adjOffsets[v + 1];
        if (end - start < 2) continue;
        f64 bestArea = 1e-12;
        for (u32 i = start; i < end; ++i) {
            const u32 a = out.adjData[i];
            const Vec3d da = restPos[a] - restPos[v];
            const f64 la = length(da);
            for (u32 j = i + 1; j < end; ++j) {
                const u32 b = out.adjData[j];
                const Vec3d db = restPos[b] - restPos[v];
                const auto cr = cross(da, db);
                const f64 area = dot(cr, cr);
                if (area > bestArea) {
                    bestArea = area;
                    out.starPairs[v] = {static_cast<i32>(a), static_cast<i32>(b)};
                }
                const f64 lb = length(db);
                if (!(la > 1e-8 && lb > 1e-8 && dot(da, db) / (la * lb) < -0.25)) continue;
                const u32 lo = std::min(a, b), hi = std::max(a, b);
                const u64 key = (u64(lo) << 32) | hi;
                // Charge the actual unique bends, not all possible neighbor pairs.
                if (out.bendPairs.size() == out.bendPairs.capacity()) {
                    if (seenBend.contains(key)) continue;
                    const u64 size = out.bendPairs.size();
                    constexpr u64 rowBytes = sizeof(out.bendPairs.front()) + sizeof(f64);
                    constexpr u64 nodeBytes = sizeof(u64) + sizeof(size_t) + 2 * sizeof(void*);
                    constexpr u64 bufferBytes = rowBytes + 2 * sizeof(void*);
                    // Old contiguous storage stays live during reallocation. Hash nodes are reused.
                    const u64 free = budget.remaining - size * bufferBytes;
                    const u64 target = std::min<u64>({size * 2 + 1, UINT32_MAX, out.bendPairs.max_size(),
                        out.bendRestLen.max_size(), seenBend.max_size(), free / (bufferBytes + nodeBytes)});
                    if (target <= size) return false;
                    out.bendPairs.reserve(static_cast<size_t>(target));
                    out.bendRestLen.reserve(static_cast<size_t>(target));
                    seenBend.reserve(static_cast<size_t>(target));
                }
                if (!seenBend.insert(key).second) continue;
                out.bendPairs.push_back({static_cast<i32>(lo), static_cast<i32>(hi)});
                out.bendRestLen.push_back(length(restPos[hi] - restPos[lo]));
            }
        }
    }
    return true;
}

Status planPhysicsStep(u64 currentSimStep,
                       bool enabled,
                       f64 reqSteps,
                       f64 dt,
                       PhysicsStepPlan& out,
                       std::string* outError) noexcept {
    out = {};
    if (!enabled) {
        if (outError) *outError = "Physics is not enabled";
        return Status::InvalidArgument;
    }
    if (!std::isfinite(reqSteps) || reqSteps < 1.0 || reqSteps > kMaxExactStep ||
        std::floor(reqSteps) != reqSteps || !std::isfinite(dt) || !(dt > 0.0)) {
        if (outError) *outError = "Expected exact positive steps and finite dt";
        return Status::InvalidArgument;
    }
    const u64 steps = static_cast<u64>(reqSteps);
    if (currentSimStep > static_cast<u64>(kMaxExactStep) - steps) {
        if (outError) *outError = "Physics step counter would lose integer precision";
        return Status::Overflow;
    }
    out.steps = steps;
    out.dt    = dt;
    return Status::Ok;
}

PhysicsMassSummary summarizePhysicsCounts(const PhysicsConfigMm& cfg,
                                          std::span<const std::string_view> cageVertIds,
                                          std::vector<f64>* inverse) {
    PhysicsMassSummary out{};
    std::unordered_map<std::string_view, f64> overrides;
    overrides.reserve(cfg.masses.size());
    for (const auto& [k, v] : cfg.masses) overrides[k] = v;
    if (inverse) inverse->resize(cageVertIds.size());
    for (std::string_view vid : cageVertIds) {
        const auto it = overrides.find(vid);
        const f64 inv = out.addMass(it != overrides.end() ? it->second : cfg.defaultMass);
        if (inverse) (*inverse)[out.vertexCount - 1] = inv;
    }
    return out;
}

} // namespace frame::editor::physics_edit

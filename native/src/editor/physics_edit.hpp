#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "scene/morph_physics.hpp"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace frame::editor::physics_edit {

// =============================================================================
// Portable C++23 Spline Physics Config, Masses, Topology & Step Planner (U6a)
// Shared identically across Desktop (Frame.exe) and WASM/PWA (frame-core.wasm).
// Canonical authoring unit is millimetres. Zero JSON, zero exceptions.
// =============================================================================

enum class Status : u32 {
    Ok              = 0,
    NoOp            = 1,
    InvalidArgument = 2,
    Unsupported     = 3,
    Overflow        = 4,
};

inline const char* statusErrorCode(Status st) noexcept {
    switch (st) {
    case Status::Ok:
    case Status::NoOp:            return "";
    case Status::InvalidArgument: return "INVALID_ARGUMENT";
    case Status::Unsupported:     return "UNSUPPORTED";
    case Status::Overflow:        return "INVALID_ARGUMENT";
    }
    return "INVALID_ARGUMENT";
}

struct PhysicsConfigMm {
    u32                                      version         = 1u;
    bool                                     enabled         = true;
    f64                                      defaultMass     = 0.0;
    Vec3d                                    gravityMm{0.0, -9810.0, 0.0};
    f64                                      damping         = 0.04;
    f64                                      stiffness       = 0.90;
    f64                                      bendStiffness   = 0.25;
    f64                                      followStiffness = 0.0;
    u32                                      substeps        = 4u;
    bool                                     hasGroundY      = false;
    f64                                      groundYMm       = 0.0;
    std::vector<PhysicsCollider>             colliders;
    std::vector<std::pair<std::string, f64>> masses;
};

struct PhysicsConfigurePatch {
    bool                         remove          = false;
    bool                         hasEnabled      = false;
    bool                         enabled         = true;
    bool                         hasDefaultMass  = false;
    f64                          defaultMass     = 0.0;
    bool                         hasGravity      = false;
    Vec3d                        gravityMm{};
    bool                         hasDamping      = false;
    f64                          damping         = 0.04;
    bool                         hasStiffness    = false;
    f64                          stiffness       = 0.90;
    bool                         hasBendStiff    = false;
    f64                          bendStiffness   = 0.25;
    bool                         hasFollowStiff  = false;
    f64                          followStiffness = 0.0;
    bool                         hasSubsteps     = false;
    f64                          substepsRaw     = 4.0;
    bool                         hasGroundY      = false;
    bool                         groundYIsNull   = false;
    f64                          groundYMm       = 0.0;
    bool                         hasColliders    = false;
    std::vector<PhysicsCollider> colliders;
};

struct PhysicsMassPatch {
    bool                                     replace        = false;
    bool                                     hasDefaultMass = false;
    f64                                      defaultMass    = 0.0;
    std::vector<std::pair<std::string, f64>> masses;
};

struct PhysicsConfigPlan {
    bool            removed      = false;
    PhysicsConfigMm next{};
    u32             dynamicCount = 0u;
    u32             pinnedCount  = 0u;
};

struct PhysicsTopology {
    std::vector<f64>                restEdgeLen;
    std::vector<std::array<i32, 2>> bendPairs;
    std::vector<f64>                bendRestLen;
    std::vector<u32>                adjOffsets;
    std::vector<u32>                adjData;
    std::vector<std::array<i32, 2>> starPairs;
};

struct PhysicsStepPlan {
    u64 steps = 0u;
    f64 dt    = 1.0 / 60.0;
};

bool validMass(f64 mass) noexcept;
bool validSubsteps(f64 steps) noexcept;
bool configsEqual(const PhysicsConfigMm& a, const PhysicsConfigMm& b) noexcept;

Status validatePhysicsConfig(const PhysicsConfigMm& cfg, std::string* outError = nullptr) noexcept;

Status planPhysicsConfigure(const std::optional<PhysicsConfigMm>& before,
                            bool hasSplineCage,
                            const PhysicsConfigurePatch& patch,
                            PhysicsConfigPlan& out,
                            std::string* outError = nullptr);

Status planPhysicsSetMasses(const std::optional<PhysicsConfigMm>& before,
                            std::span<const std::string_view> cageVertIds,
                            const PhysicsMassPatch& patch,
                            PhysicsConfigPlan& out,
                            std::string* outError = nullptr);

// Builds stretch rest lengths, 2-ring bend constraints (dot < -0.25), CSR adjacency,
// and best non-collinear starPairs (area > 1e-12) identically on Desktop and PWA.
bool buildPhysicsTopology(std::span<const Vec3d> restPos,
                          std::span<const std::array<u32, 2>> edges,
                          PhysicsTopology& out);

Status planPhysicsStep(u64 currentSimStep,
                       bool enabled,
                       f64 reqSteps,
                       f64 dt,
                       PhysicsStepPlan& out,
                       std::string* outError = nullptr) noexcept;

struct PhysicsMassSummary {
    u32 vertexCount     = 0u;
    u32 dynamicVertices = 0u;
    u32 pinnedVertices  = 0u;

    f64 addMass(f64 mass) noexcept {
        ++vertexCount;
        if (mass > 0.0) {
            ++dynamicVertices;
            return 1.0 / mass;
        }
        ++pinnedVertices;
        return 0.0;
    }
};

PhysicsMassSummary summarizePhysicsCounts(const PhysicsConfigMm& cfg,
                                          std::span<const std::string_view> cageVertIds,
                                          std::vector<f64>* inverse = nullptr);

} // namespace frame::editor::physics_edit

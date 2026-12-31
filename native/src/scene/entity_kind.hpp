#pragma once

#include "core/types.hpp"

namespace frame {

// Stable kind IDs shared by entity storage, creation, conversion and host sessions.
enum class EntityKind : u8 {
    Group       = 0u,
    Mesh        = 1u,
    Instance    = 2u,
    Symmetry    = 3u,
    Cloner      = 4u,
    Light       = 5u,
    Camera      = 6u,
    Spline      = 7u,
    Extrude     = 8u,
    Lathe       = 9u,
    Sweep       = 10u,
    Boolean     = 11u,
    SplinePatch = 12u,
    Target      = 13u,
    Unite       = 14u,
    ParamSolid  = 15u,
    ParamSpline = 16u,
    Plant       = 17u,
    StockAsset  = 18u,
    Unknown     = 255u, // An unsupported conversion input, never an authored kind.
};

constexpr bool isAuthoredKind(EntityKind kind) noexcept {
    return kind <= EntityKind::StockAsset;
}

} // namespace frame

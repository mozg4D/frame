#pragma once

#include "core/types.hpp"
#include "geometry/spline_patch.hpp"

#include <string>
#include <vector>

namespace frame::spline_primitives {

enum class ProfileKind : u8 {
    Square     = 1,
    Circle     = 2,
    Polyhedron = 3,
    Helix      = 4,
    Gear       = 5,
    Pulley     = 6,
    Text       = 7,
};

inline constexpr f64 kMaxTurns = (kCageSpanCapacity - 1) / 4.0; // open, four spans per turn
inline constexpr u32 kMaxGearTeeth = (kCageSpanCapacity - 4) / 6; // paired flanks, root, tip, optional bore
inline constexpr u32 kMaxPulleyTeeth = (kCageSpanCapacity - 4) / 5; // paired flanks, land, optional bore

struct ProfileParams {
    f64 w             = 0.0; // Square side 1 (mm)
    f64 h             = 0.0; // Square side 2 (mm)
    f64 diameter      = 0.0; // Circle / Polyhedron diameter (mm)
    f64 faces         = 3.0; // Polyhedron faces
    f64 startDiameter = 0.0; // Helix start diameter (mm)
    f64 endDiameter   = 0.0; // Helix end diameter (mm)
    f64 turns         = 0.0; // Helix turns
    f64 pitch         = 0.0; // Helix pitch (mm)
    f64 teeth         = 20.0; // Gear / Pulley teeth
    f64 moduleMm      = 2.0;  // Gear module (mm)
    f64 boreDiameter  = 0.0;  // Gear / Pulley bore diameter (mm)
    std::string pulleyProfile = "GT2"; // GT2, GT3, GT5, H3M, H5M
    std::string text          = "Text"; // UTF-8 Text string (multiline \n supported)
    f64 textHeight            = 100.0;  // Text cap height in mm (native embedded font cap height = 100 mm)
    f64 approximation = 10.0; // Angle approximation in degrees (clamped to integer [1, 180])
    bool applyAuthoredOriginOffset = false; // Shift Square by [+0.5*max(0,w), +0.5*max(0,h), 0] before scaling
    f64 outputScale   = 1.0;  // 1.0 for mm (PWA), desc.unitScale (0.001) for scene metres
};

struct BuiltPrimitive {
    SplineCageData cage;
    std::vector<u32> vertexIdNums;
    std::vector<u32> segmentIdNums;
    std::vector<u32> sequenceIdNums;
};

struct EmbeddedFontInfo {
    u32 characterCount = 0;
    u32 contourCount   = 0;
    u32 numberCount    = 0;
    f64 lineHeight     = 0.0;
    f64 baseline       = 0.0;
};

EmbeddedFontInfo embeddedFontInfo();
std::vector<u8>  serializeEmbeddedFontControlBytes();

bool buildProfilePrimitive(ProfileKind kind,
                           const ProfileParams& params,
                           BuiltPrimitive& out,
                           std::string* outError = nullptr);

bool buildProfilePrimitive(ProfileKind kind,
                           const ProfileParams& params,
                           SplineCageData& outCage,
                           std::string* outError = nullptr);

} // namespace frame::spline_primitives

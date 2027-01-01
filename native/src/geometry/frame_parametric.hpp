#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"
#include "geometry/spline_patch.hpp"

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace frame::spline_generators {
struct GeneratedCellPlan;
}

namespace frame::parametric {

// =============================================================================
// Complete Frame Parametric Shapes & DIN Hardware Catalogue (100% WASM-clean)
// Matches index.html `definitions` & `tests/hardware-reference.json` units/origins!
// All dimensions are in scene units (meters when mmToSceneScale=0.001, or mm at 1.0).
// =============================================================================

struct ExactMmEntry {
    bool operator==(const ExactMmEntry&) const = default;
    f64  mm    = 0.0;
    f64  scene = 0.0;
    bool set   = false;
    void record(f64 mmVal, f64 sceneVal) { mm = mmVal; scene = sceneVal; set = true; }
    bool assign(f64& dst, f64 mmVal, f64 mmToSceneScale = 0.001) {
        if (resolve(dst, 1.0 / mmToSceneScale) == mmVal) return false;
        dst = mmVal * mmToSceneScale;
        record(mmVal, dst);
        return true;
    }
    f64  resolve(f64 sceneVal, f64 sceneToMmScale) const {
        return (set && sceneVal == scene) ? mm : (sceneVal * sceneToMmScale);
    }
};

struct ParamSolidDesc {
    bool operator==(const ParamSolidDesc&) const = default;
    SplineShapeType shape = SplineShapeType::Cube; // Cube, Cylinder, Tube, Sphere, Capsule, Nut, Washer, Bolt

    // Cube / Cylinder / Tube / Sphere / Capsule (matching web Frame SPL1 params)
    f64 sizeX          = 0.1;  // Cube size x (default 100 mm)
    f64 sizeY          = 0.1;  // Cube size y
    f64 sizeZ          = 0.1;  // Cube size z
    f64 diameter       = 0.1;  // Cylinder / Sphere / Capsule diameter
    f64 outerDiameter  = 0.1;  // Tube outer diameter
    f64 innerDiameter  = 0.05; // Tube inner diameter
    f64 height         = 0.1;  // Cylinder / Tube / Capsule cylinder height
    f64 totalHeight    = 0.2;  // Capsule total height
    f64 approxAngleDeg = 10.0; // Angle approximation (degrees)

    // DIN Hardware (Nut / Washer / Bolt)
    std::string hardwareType = "regular"; // e.g. "regular","flange","self-locking","high","DIN 125","DIN 912","DIN 933"
    std::string hardwareSize = "M6";      // "M3".."M20"
    f64         boltLength   = 0.02;      // Bolt length (default 20 mm)
    f64         unitScale    = 0.001;     // mm -> scene units scale (0.001 = meters, 1.0 = mm)

    // Bit-exact authored millimetre cache (prevents *0.001 / *1000.0 ULP drift on HASH roundtrip)
    ExactMmEntry exactSizeX{};
    ExactMmEntry exactSizeY{};
    ExactMmEntry exactSizeZ{};
    ExactMmEntry exactDiameter{};
    ExactMmEntry exactOuterDiameter{};
    ExactMmEntry exactInnerDiameter{};
    ExactMmEntry exactHeight{};
    ExactMmEntry exactTotalHeight{};
    ExactMmEntry exactBoltLength{};

    f64 boltLengthMm() const {
        return exactBoltLength.resolve(boltLength, unitScale > 1e-12 ? 1.0 / unitScale : 1000.0);
    }
};

struct ParamSplineDesc {
    bool operator==(const ParamSplineDesc&) const = default;
    SplineShapeType shape = SplineShapeType::Circle; // Square, Circle, Polyhedron, Text, Helix, Gear, Pulley

    f64         side1          = 0.1;   // Square side 1
    f64         side2          = 0.1;   // Square side 2
    f64         diameter       = 0.1;   // Circle / Polyhedron diameter
    u32         faces          = 6;     // Polyhedron sides
    std::string text           = "Text";// 3D vector Text string
    f64         textHeight     = 0.1;   // Text cap height
    f64         startDiameter  = 0.02;  // Helix start diameter
    f64         endDiameter    = 0.02;  // Helix end diameter
    f64         pitch          = 0.01;  // Helix pitch
    f64         turns          = 5.0;   // Helix turns
    u32         teeth          = 20;    // Gear / Pulley teeth
    f64         moduleMm       = 2.0;   // Gear module (mm, scaled by unitScale)
    f64         boreDiameter   = 0.005; // Gear / Pulley bore diameter
    std::string pulleyProfile  = "GT2"; // "GT2", "GT3", "GT5", "H3M", "H5M"
    f64         approxAngleDeg = 10.0;
    f64         unitScale      = 0.001;

    // Bit-exact authored millimetre cache (prevents *0.001 / *1000.0 ULP drift on HASH roundtrip)
    ExactMmEntry exactSide1{};
    ExactMmEntry exactSide2{};
    ExactMmEntry exactDiameter{};
    ExactMmEntry exactTextHeight{};
    ExactMmEntry exactStartDiameter{};
    ExactMmEntry exactEndDiameter{};
    ExactMmEntry exactPitch{};
    ExactMmEntry exactBoreDiameter{};
};

// Parses standard metric thread size string ("M3".."M20" or numeric) -> nominal diameter in mm
f64 parseMetricDiameterMm(std::string_view sizeStr, f64 fallbackMm = 6.0);

// Generates a CanonicalMesh for any parametric solid (Cube, Cylinder, Tube, Sphere, Capsule, Nut, Washer, Bolt)
// with Frame's authored origins:
// - Cube: minimum corner at (0, 0, 0)
// - Cylinder / Tube: bottom centre at (0, 0, 0)
// - Sphere / Capsule: centre at (0, 0, 0)
// - Nut / Washer / Bolt: hardware mounting plane at Y=0!
bool generateParamSolid(const ParamSolidDesc& desc, CanonicalMesh& outMesh);

// Generates an exact editable cubic Bezier SplineCageData for any parametric solid
// (single unified C++23 source of truth for both Web WASM and Native DX12 FastPatch).
bool generateParamSolidCage(const ParamSolidDesc& desc, SplineCageData& outCage);

// Low-level unified parametric solid cage builder (returns mm cage when desc.unitScale=1.0
// and optional pre-resolved cell plan for Capsule Lathe, matching index.html Ze()).
bool buildParamSolidCageUnified(const ParamSolidDesc& desc,
                                SplineCageData& outCage,
                                spline_generators::GeneratedCellPlan* outResolved = nullptr,
                                bool applyAuthoredOriginOffset = true,
                                bool populateSourceCells = true);

// Generates an exact cubic Bezier SplineCageData v4 for any parametric spline
// (Square, Circle, Polyhedron, Text, Helix, Gear, Pulley)
bool generateParamSpline(const ParamSplineDesc& desc, SplineCageData& outCage);

// Decodes web Frame SPL1 parameters into ParamSolidDesc or ParamSplineDesc
ParamSolidDesc  paramSolidFromSplineBlob(const SplineAuthoringBlob& blob, f64 mmToSceneScale = 0.001);
ParamSplineDesc paramSplineFromSplineBlob(const SplineAuthoringBlob& blob, f64 mmToSceneScale = 0.001);

// Encodes back to canonical web Frame SPL1 blob (exact parameter key parity!)
SplineAuthoringBlob paramSolidToSplineBlob(const ParamSolidDesc& desc, f64 sceneToMmScale = 1000.0);
SplineAuthoringBlob paramSplineToSplineBlob(const ParamSplineDesc& desc, f64 sceneToMmScale = 1000.0);

bool isParamSolidType(SplineShapeType t);
bool isParamSplineType(SplineShapeType t);

// Direct views of static dimension records and trade lengths. The named DIN
// structures stay in the geometry kernel. No result owns or copies a series.
struct HardwareSize {
    const char* key;
    const void* dimensions;
    const f64* lengths;
    u32 lengthCount;

    std::span<const f64> lengthsMm() const { return {lengths, lengthCount}; }
};
struct HardwareFamily {
    const char* code;
    const char* label;
    const HardwareSize* rows;
    u32 count;
    u32 order;
    const char* head = nullptr;
    const char* drive = nullptr;
    u32 point = 0;
    f64 angle = 0;

    std::span<const HardwareSize> sizes() const { return {rows, count}; }
};
std::span<const HardwareFamily> hardwareFamilies(SplineShapeType shape);
struct HardwareChoice {
    u32 family, size;
    f64 length;
    // Geometry can still render an imported label outside the catalogue.
    // The original text remains in the authored descriptor.
    bool unrecognizedType = false;
};
HardwareChoice chooseHardware(SplineShapeType shape, std::string_view type, std::string_view size,
                              f64 lengthMm, bool allowCodes = false);

std::vector<std::string> hardwareTypesForShape(SplineShapeType shape);
std::vector<std::string> hardwareSizesForType(SplineShapeType shape, std::string_view type);
std::span<const f64>     boltLengthsMmForTypeSize(std::string_view type, std::string_view size);
struct HardwareSelection {
    std::string type, size;
    f64 lengthMm = 0;
    std::vector<std::string> types, sizes;
    std::span<const f64> lengths;
};
// Resolve omitted or incompatible dependent values in family, size, length order.
// Command admission separately requires that every explicit choice is exact.
HardwareSelection selectHardware(SplineShapeType shape, std::string_view type, std::string_view size,
                                 f64 preferredLengthMm, bool retainAuthoredType = false);
void                     clampHardwareToCatalogue(ParamSolidDesc& desc);
std::string              hardwareAutoName(const ParamSolidDesc& desc);
std::string              editHardware(const ParamSolidDesc& before, ParamSolidDesc& next, std::string_view name);

// Authoritative Car Paint Presets (single C++23 source of truth for both Native and Web WASM)
struct CarPaintPreset {
    const char* name;
    f32 h, s, l;
};
std::span<const CarPaintPreset> carPaintPresets();

} // namespace frame::parametric

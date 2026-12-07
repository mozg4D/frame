#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"

#include <string>
#include <string_view>

namespace frame::plants {

// All 16 canonical FramePlants presets (exact order matches index.html FramePlants.fields.type!)
enum class PlantPreset : u8 {
    Bush      = 0,
    Spruce    = 1,
    Oak       = 2,
    Poplar    = 3,
    Pine      = 4,
    Birch     = 5,
    Palm      = 6,
    Willow    = 7,
    Fern      = 8,
    Shrub     = 9,
    Grass     = 10,
    TallGrass = 11,
    Daisy     = 12,
    Poppy     = 13,
    Lavender  = 14,
    Iris      = 15,
    Count     = 16,
};

struct PlantLibrarySlot {
    std::string uid;         // 32-char lowercase hex slot tag UID
    std::string materialUid; // 32-char lowercase hex material UID
    u32         index = 0;   // 0 = bark, 1 = foliage
    std::string foliage;     // Optional Web foliage recipe key (e.g. "pinnate/fern/172")
};

struct PlantParams {
    PlantPreset preset          = PlantPreset::Oak;
    std::string detail          = "procedural";
    f64         heightMm        = 10000.0;
    u32         trunks          = 1;
    f64         spread          = 86.0;
    f64         coniferShape    = 0.0;
    f64         branching       = 76.0;
    f64         crookedness     = 61.0;
    f64         trunkThickness  = 74.0;
    f64         growth          = 100.0; // 0..100 (0 = empty geometry per Frame contract!)
    f64         dayOfYear       = 172.0; // 1..365 seasonal foliage color/density
    f64         twigThickness   = 43.0;  // 0..100
    f64         density         = 88.0;  // 0..100 ("leaf density"; 0 on ground plants = empty geometry!)
    f64         leafSlenderness = 40.0;  // 0..100 ("leaf slenderness")
    u32         seed            = 29;
    f64         unitScale       = 0.001; // mm -> scene units
    f32         creaseAngleDeg  = 44.0f; // Live Crease Angle preserved across procedural rebuilds
    std::vector<PlantLibrarySlot> librarySlots; // Preserved Web library.slots (uid, materialUID, index, foliage)
};

struct PlantSeasonColors {
    Vec3f barkRgb{0.34f, 0.25f, 0.17f};
    Vec3f foliageRgb{0.24f, 0.42f, 0.16f};
    f32   foliageDensity = 1.0f; // 0.0 in deep winter on deciduous trees -> bare branches!
    bool  isEvergreen    = false;
};

const char* plantPresetId(PlantPreset p);
const char* plantPresetDisplayName(PlantPreset p);
bool        tryParsePlantPreset(std::string_view id, PlantPreset& out);
PlantPreset parsePlantPreset(std::string_view id);
PlantParams defaultPlantParams(PlantPreset preset, f64 unitScale = 0.001);
PlantSeasonColors computePlantSeason(PlantPreset preset, f64 dayOfYear);

std::string     computePlantFoliageKey(const PlantParams& params);

// Generates self-contained procedural RGBA PNG bytes (100% WASM-clean) matching index.html FramePlants:
// 192x192 tileable bark albedo + tangent-space normal map, and 384x384 (or 768x768 staged) cutout foliage atlas.
std::vector<u8> generateProceduralBarkPng(PlantPreset preset);
std::vector<u8> generateProceduralBarkNormalPng(PlantPreset preset);
std::vector<u8> generateProceduralFoliagePng(const PlantParams& params);
std::vector<u8> generateProceduralFoliagePng(PlantPreset preset, f64 dayOfYear);

// Generates procedural woody sleeve trunk/branches (material slot 0 = bark) + curved foliage cards
// (material slot 1 = foliage) grounded at local Y=0, with exact UVs, K.faces material slot indices,
// and 44 deg crease normals. Zero Growth (or zero Density on ground plants) produces empty mesh.
bool generateProceduralPlant(const PlantParams& params,
                             CanonicalMesh& outMesh,
                             u32 barkMaterialId = kInvalidU32,
                             u32 foliageMaterialId = kInvalidU32);

} // namespace frame::plants

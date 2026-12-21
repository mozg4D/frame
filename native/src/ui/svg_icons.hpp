#pragma once

#include "core/types.hpp"

#include <array>
#include <string_view>

namespace frame::ui {

// Exact Frame palette from index.html frameObjectPalette (lines 16840)
namespace palette {
// BEGIN GENERATED UI PALETTE (tools/sync-ui-icons.mjs)
inline constexpr u32 kGroup        = packRgba8(0xAE, 0xB0, 0xB4, 255); // #aeb0b4
inline constexpr u32 kAsset        = packRgba8(0xA4, 0xB3, 0xA0, 255); // #a4b3a0
inline constexpr u32 kCamera       = packRgba8(0xA8, 0xB3, 0xC1, 255); // #a8b3c1
inline constexpr u32 kTarget       = packRgba8(0xC1, 0xB9, 0x91, 255); // #c1b991
inline constexpr u32 kLight        = packRgba8(0xD1, 0xBD, 0x83, 255); // #d1bd83
inline constexpr u32 kPlugin       = packRgba8(0x8B, 0xB7, 0xA9, 255); // #8bb7a9
inline constexpr u32 kCurve        = packRgba8(0x7B, 0xBC, 0xD2, 255); // #7bbcd2
inline constexpr u32 kOperation    = packRgba8(0x8E, 0xA9, 0xDD, 255); // #8ea9dd
inline constexpr u32 kPatch        = packRgba8(0x83, 0xC4, 0xAD, 255); // #83c4ad
inline constexpr u32 kPrimitive    = packRgba8(0xB3, 0xA3, 0xCE, 255); // #b3a3ce
inline constexpr u32 kMesh         = packRgba8(0xC7, 0xC7, 0xC7, 255); // #c7c7c7
inline constexpr u32 kDistribution = packRgba8(0xA3, 0xAF, 0xB9, 255); // #a3afb9
// END GENERATED UI PALETTE
inline constexpr u32 kErrorRed     = packRgba8(0xFF, 0x55, 0x55, 255); // #ff5555

// Exact Frame dark theme colors from index.html CSS
inline constexpr u32 kBgDark       = packRgba8(0x10, 0x10, 0x10, 255); // #101010
inline constexpr u32 kBgCheckerB   = packRgba8(0x0C, 0x0C, 0x0C, 255); // #0c0c0c
inline constexpr u32 kBgBlack      = packRgba8(0x00, 0x00, 0x00, 255); // #000000
inline constexpr u32 kBgHover      = packRgba8(0x4D, 0x4D, 0x4D, 255); // #4d4d4d
inline constexpr u32 kBgRowHover   = packRgba8(0x2C, 0x2C, 0x2C, 255); // #2c2c2c
inline constexpr u32 kBgRowSel     = packRgba8(0x33, 0x40, 0x5A, 255); // #33405a
inline constexpr u32 kBgDropChild  = packRgba8(0x2A, 0x3A, 0x4A, 255); // #2a3a4a
inline constexpr u32 kBgActiveBtn  = packRgba8(0x29, 0x37, 0x47, 255); // #293747
inline constexpr u32 kBorderActive = packRgba8(0x66, 0x81, 0xAD, 255); // #6681ad
inline constexpr u32 kTabTopLine   = packRgba8(0x8F, 0xB8, 0xFF, 255); // #8fb8ff
inline constexpr u32 kMatCardSel   = packRgba8(0x5A, 0x8A, 0xFF, 255); // #5a8aff
inline constexpr u32 kMenuBg       = packRgba8(0x26, 0x26, 0x26, 255); // #262626
inline constexpr u32 kMenuHover    = packRgba8(0x3A, 0x3A, 0x3A, 255); // #3a3a3a
inline constexpr u32 kTextDim      = packRgba8(0xA4, 0xA4, 0xA4, 255); // #a4a4a4
inline constexpr u32 kTextEdit     = packRgba8(0xD6, 0xD6, 0xD6, 255); // #d6d6d6
inline constexpr u32 kTextMuted    = packRgba8(0x70, 0x70, 0x70, 255); // #707070
inline constexpr u32 kAxisX        = packRgba8(0xFF, 0x5A, 0x5A, 255); // #ff5a5a
inline constexpr u32 kAxisY        = packRgba8(0x5A, 0xD1, 0x7A, 255); // #5ad17a
inline constexpr u32 kAxisZ        = packRgba8(0x7D, 0xA5, 0xFF, 255); // #7da5ff
inline constexpr u32 kAnimTrack    = packRgba8(0xD2, 0x9C, 0xFF, 255); // #d29cff
inline constexpr u32 kAnimKeyed    = packRgba8(0xFF, 0xD0, 0x81, 255); // #ffd081
} // namespace palette

// Exact 21-color PAL from index.html lines 17039-17061 (7 columns x 3 rows)
struct PaletteHsl {
    f32 h, s, l;
};
inline constexpr std::array<PaletteHsl, 21> kMaterialPaletteHsl = {{
    {  0.f,  0.f,   0.f}, {  0.f,  0.f,  17.f}, {  0.f,  0.f,  33.f}, {  0.f,  0.f,  50.f}, {  0.f,  0.f,  67.f}, {  0.f,  0.f,  83.f}, {  0.f,  0.f, 100.f},
    {  7.f, 50.f,  68.f}, { 28.f, 50.f,  68.f}, { 55.f, 46.f,  68.f}, {135.f, 46.f,  68.f}, {196.f, 46.f,  68.f}, {262.f, 46.f,  68.f}, {320.f, 46.f,  68.f},
    {  5.f, 70.f,  50.f}, { 28.f, 80.f,  50.f}, { 55.f, 78.f,  44.f}, {135.f, 62.f,  42.f}, {196.f, 70.f,  40.f}, {262.f, 70.f,  58.f}, {328.f, 66.f,  56.f},
}};

// Exact 32 built-in textures from index.html line 17062
inline constexpr std::array<const char*, 32> kBuiltinTextureFiles = {{
    "tex-01.db96ceaab7756a18bc2f.webp", "tex-02.9c7bcc311c22324159d2.webp",
    "tex-03.faa7261adc97cf5faf8f.webp", "tex-04.ba899674c8e3d48b5508.webp",
    "tex-05.26a908b8b8b861e9a97b.webp", "tex-06.9206b6ca1a630b283acb.webp",
    "tex-07.bcd9783e64198f3fba91.webp", "tex-08.94b4a22b444d22caab3f.webp",
    "tex-09.7e5bb04678976c692abe.webp", "tex-10.37e80a3431c69ae4dbd4.webp",
    "tex-11.332bfe61e61b6f69601d.webp", "tex-12.a2cac4d3dcf255271592.webp",
    "tex-13.c521802fbd840fac86bd.webp", "tex-14.f08862991a2a4b9720e0.webp",
    "tex-15.7ef0e4e77bf9c3aceafc.webp", "tex-16.d7c84f3c850111a0d3a9.webp",
    "tex-17.312a4cf6ca53502cdddd.webp", "tex-18.9c7e38da835d48c6a504.webp",
    "tex-19.289d8da838a03bf134a4.webp", "tex-20.7bf9b24a414aa62eb930.webp",
    "tex-21.75798f7c7f4a5df36a62.webp", "tex-22.64bb42086d2253f281e0.webp",
    "tex-23.71b4bf86136f02460d8c.webp", "tex-24.cfdab93e098ff0cafd9b.webp",
    "tex-25.a46dff443e84c23b887f.webp", "tex-26.5a5ce2187bd60a91ada3.webp",
    "tex-27.aa45e3a7a1fd9fda58fe.webp", "tex-28.71c383f1f1741091d35c.webp",
    "tex-29.740e3e7a2a391ef5bbcb.webp", "tex-30.a1f409a80a06f21de742.webp",
    "tex-31.b84a8751fadab866847d.webp", "tex-32.725f23f3c52726b32d01.webp",
}};

// BEGIN GENERATED UI ICONS (tools/sync-ui-icons.mjs)
enum class IconId : u16 {
    // Filebar
    NewFile = 0,
    Open,
    Save,
    Download,
    Share,
    Control,
    BrowserFolded,
    BrowserUnfolded,

    // Tabstrip
    TabAttributes,
    TabObjects,
    TabMaterialMgr,
    TabMaterials,
    TabTextures,
    TabPlugins,
    TabShaders,
    TabAddMaterial,
    TabDeleteUnused,

    // Modelbar
    Instance,
    Boolean,
    Unite,
    Symmetry,
    Cloner,
    Camera,
    Target,
    Light,
    Solo,

    // Modelbar2
    ModeVertex,
    ModeEdge,
    ModeFace,
    Spline,
    Extrude,
    Lathe,
    Sweep,
    SplinePatch,

    // Toolbar
    ShadingSolid,
    ShadingRender,
    ShadingWire,
    ShadingCage,
    Grid,
    Magnet,
    Globe,
    Arrow,
    Cube,
    Square,

    // Timeline (28x28)
    TlPlay,
    TlPause,
    TlLoop,
    TlPrev,
    TlNext,

    // Objects Browser Tree (16x16)
    TreePlus,
    TreeMinus,
    TreeShow,
    TreeHide,
    TreeEnable,
    TreeDisable,

    // Material Editor Texture Slots
    TexLoad,
    TexLoadSmall,

    // Objects Library (32x32)
    ObjSquare,
    ObjCircle,
    ObjPoly,
    ObjText,
    ObjHelix,
    ObjGear,
    ObjPulley,
    ObjCube,
    ObjCyl,
    ObjTube,
    ObjSphere,
    ObjCapsule,
    ObjNut,
    ObjWasher,
    ObjBolt,
    Human,
    Car,
    Tree,
    PolygonObject,

    // Shaders & Viewport Chrome
    CurvatureShader,
    QuadPatchShader,
    ViewOpen,

    // 16 FramePlants Presets (24x24, #a4b3a0 asset accent)
    PlantSpruce,
    PlantPine,
    PlantOak,
    PlantBirch,
    PlantPoplar,
    PlantPalm,
    PlantBush,
    PlantWillow,
    PlantFern,
    PlantShrub,
    PlantGrass,
    PlantTallGrass,
    PlantDaisy,
    PlantPoppy,
    PlantLavender,
    PlantIris,

    // 11 Canonical HTML Plugins (32x32)
    Plugin3dPrinter,
    PluginAtomic,
    PluginMill,
    PluginThermal,
    PluginStructural,
    PluginCircuit,
    PluginCfd,
    PluginMagneto,
    PluginCut,
    PluginRf,
    PluginOptics,

    // UI Slot & Curves Utility SVGs
    TexClearLarge,
    TexClearSmall,
    CurvesClose,

    Count
};

struct SvgIconSpec {
    IconId      id;
    u16         widthDip;
    u16         heightDip;
    const char* svgXml;
};

// Generated from tools/ui-icons.json (single source shared with index.html).
inline const SvgIconSpec& getSvgIconSpec(IconId id) {
    static const std::array<SvgIconSpec, static_cast<size_t>(IconId::Count)> kSpecs = {{
        // Filebar
        {IconId::NewFile, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#d6d6d6" stroke-width="1" stroke-linecap="square" stroke-linejoin="miter"><path d="M9.5 6.5h8l5 5v14h-13zM17.5 6.5v5h5M13.5 18.5h6M16.5 15.5v6"/></svg>)SVG"},
        {IconId::Open, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#9d8f80" stroke-width="1.4" stroke-linecap="round" stroke-linejoin="round"><path d="M6.5 25L9 13.5L27 13.5L25 25Z"/><polyline points="6.5,25 5.5,7.5 12,7.5 13.5,10 23,10 23.5,13.5"/></svg>)SVG"},
        {IconId::Save, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#9a9a9a" stroke-width="1.4" stroke-linecap="square" stroke-linejoin="round"><line x1="11" y1="15" x2="20" y2="15"/><line x1="11" y1="19" x2="20" y2="19"/><line x1="11" y1="23" x2="20" y2="23"/><polyline points="8,5 5,8 5,24.5 8,27 24,27 27,24 27,10 22,5 8,5" stroke="#5a8aff" stroke-width="1" stroke-linecap="round"/><polyline points="18,5 11,5 11,11 21,11 21,5 18,5 18,11" stroke-linecap="round"/></svg>)SVG"},
        {IconId::Download, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#9a9a9a" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M16 7.5L16 19.5"/><path d="M11.5 15L16 19.5L20.5 15"/><path d="M7 21L7 25L25 25L25 21"/></svg>)SVG"},
        {IconId::Share, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#d6d6d6" stroke-width="1.5"><circle cx="22" cy="9" r="2.5"/><circle cx="10" cy="16" r="2.5"/><circle cx="22" cy="23" r="2.5"/><path d="M12.2 14.7 19.8 10.3M12.2 17.3 19.8 21.7"/></svg>)SVG"},
        {IconId::Control, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="#aaa"><path d="M8.5 6.5v19M16.5 6.5v19M24.5 6.5v19" fill="none" stroke="#aaa" stroke-width="1" shape-rendering="crispEdges"/><circle cx="8.5" cy="12.5" r="2.5"/><circle cx="16.5" cy="21.5" r="2.5"/><circle cx="24.5" cy="9.5" r="2.5"/></svg>)SVG"},
        {IconId::BrowserFolded, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#9a9a9a" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><polyline points="9,21 16,25 23,21"/><polyline points="9,11 16,7 23,11"/></svg>)SVG"},
        {IconId::BrowserUnfolded, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#aeb0b4" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><polyline points="9,25 16,20.5 23,25"/><polyline points="9,7.5 16,11.5 23,7.5"/></svg>)SVG"},

        // Tabstrip
        {IconId::TabAttributes, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#9a9a9a" stroke-width="1" stroke-linecap="butt" stroke-linejoin="round"><line x1="6.5" y1="9" x2="25.5" y2="9" stroke-width="1.6"/><rect x="9.5" y="7.5" width="4" height="3" fill="#9a9a9a" stroke-linecap="round"/><line x1="6.5" y1="16" x2="25.5" y2="16" stroke-width="1.6"/><line x1="6.5" y1="23" x2="25.5" y2="23" stroke-width="1.6"/><rect x="18.5" y="14.5" width="4" height="3" fill="#9a9a9a" stroke-linecap="round"/><rect x="10.5" y="21.5" width="4" height="3" fill="#9a9a9a" stroke-linecap="round"/></svg>)SVG"},
        {IconId::TabObjects, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#9a9a9a" stroke-width="1" stroke-linecap="round" stroke-linejoin="round"><rect x="5.5" y="5.5" width="9" height="9"/><circle cx="22" cy="10" r="4.5" stroke-width="1.2"/><path d="M10 17.5L5.5 26.5L14.5 26.5Z"/><path d="M22 17.5L26.5 22L22 26.5L17.5 22Z" stroke-width="1.2"/></svg>)SVG"},
        {IconId::TabMaterialMgr, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#ababab" stroke-width="1" stroke-linecap="round" stroke-linejoin="round"><defs><radialGradient id="mm" cx="35%" cy="35%" r="65%"><stop offset="0%" stop-color="#b5b5b5"/><stop offset="100%" stop-color="#575757"/></radialGradient></defs><circle cx="13" cy="13" r="9" fill="url(#mm)" stroke="none"/><line x1="14.5" y1="25.5" x2="28.5" y2="25.5"/><ellipse cx="22" cy="25.5" rx="2" ry="2" fill="#ababab"/></svg>)SVG"},
        {IconId::TabMaterials, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none"><defs><radialGradient id="m1" cx="35%" cy="35%" r="65%"><stop offset="0%" stop-color="#ababab"/><stop offset="100%" stop-color="#504735"/></radialGradient><radialGradient id="m2" cx="35%" cy="35%" r="65%"><stop offset="0%" stop-color="#ababab"/><stop offset="100%" stop-color="#24335c"/></radialGradient><radialGradient id="m3" cx="35%" cy="35%" r="65%"><stop offset="0%" stop-color="#ababab"/><stop offset="100%" stop-color="#3d3455"/></radialGradient><radialGradient id="m4" cx="35%" cy="35%" r="65%"><stop offset="0%" stop-color="#ababab"/><stop offset="100%" stop-color="#44273b"/></radialGradient></defs><circle cx="9.5" cy="9.5" r="5.5" fill="url(#m1)"/><circle cx="22.5" cy="9.5" r="5.5" fill="url(#m2)"/><circle cx="9.5" cy="22.5" r="5.5" fill="url(#m3)"/><circle cx="22.5" cy="22.5" r="5.5" fill="url(#m4)"/></svg>)SVG"},
        {IconId::TabTextures, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#5a544e" stroke-width="1.4" stroke-linecap="round" stroke-linejoin="round"><path d="M17 5.5C25 13.5 16 17.5 18 26.5"/><path d="M10 5.5C4 17 16 15 13 26.5"/><path d="M26.5 18C22.5 18 21.5 22 22.5 26.5"/><path d="M23.5 5.5C23.5 8.5 24.5 10.5 26.5 11.5"/><path d="M5.5 18C8.5 19.5 9.5 23.5 8.5 26.5"/><rect x="4.5" y="4.5" width="23" height="23"/><ellipse cx="14.5" cy="12" rx="1.5" ry="3"/></svg>)SVG"},
        {IconId::TabPlugins, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" shape-rendering="crispEdges" fill="#626872"><rect x="5" y="5" width="9" height="9"/><rect x="18" y="5" width="9" height="9"/><rect x="5" y="18" width="9" height="9"/><path fill="#a0a7b2" d="M22 18h1v4h4v1h-4v4h-1v-4h-4v-1h4z"/></svg>)SVG"},
        {IconId::TabShaders, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32"><path d="M9.5 11.5 4.5 16l5 4.5m2-1 4-7m2-2 5 4.5-5 4.5" fill="none" stroke="#a0aeb5" stroke-width="1.35" stroke-linecap="round" stroke-linejoin="round"/><g fill="#b5d6d7"><rect x="24" y="7" width="2.5" height="2.5" rx=".4"/><rect x="26" y="11" width="2" height="2" rx=".4"/><rect x="23" y="19" width="2.5" height="2.5" rx=".4"/><rect x="26" y="23" width="2.5" height="2.5" rx=".4"/><rect x="20" y="23" width="1.8" height="1.8" rx=".4" opacity=".6"/></g></svg>)SVG"},
        {IconId::TabAddMaterial, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#777" stroke-width="1.4" stroke-linecap="round"><line x1="16" y1="8" x2="16" y2="24"/><line x1="8" y1="16" x2="24" y2="16"/></svg>)SVG"},
        {IconId::TabDeleteUnused, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#9a9a9a" stroke-width="1.4" stroke-linecap="round" stroke-linejoin="round"><path d="M9.5 9L9.5 24.5C10 25.5 10.5 26 11.5 26L20.5 26C21.5 26 22 25.5 22.5 24.5L22.5 9"/><line x1="7.5" y1="8.5" x2="24.5" y2="8.5"/><path d="M13.5 8L13.5 6.5C13.5 5.5 14.5 4.5 16 4.5C18 4.5 18.5 5.5 18.5 6.5L18.5 8"/><line x1="13" y1="11.5" x2="13" y2="22.5"/><line x1="16" y1="11.5" x2="16" y2="22.5"/><line x1="19" y1="11.5" x2="19" y2="22.5"/></svg>)SVG"},

        // Modelbar
        {IconId::Instance, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#a3afb9" stroke-width="1" stroke-linecap="round" stroke-linejoin="round"><rect x="12.5" y="12.5" width="13" height="13"/><rect x="6.5" y="6.5" width="13" height="13" fill="#9a9a9a" stroke="#9a9a9a"/></svg>)SVG"},
        {IconId::Boolean, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#9a9a9a" stroke-width="1" stroke-linecap="round" stroke-linejoin="round"><rect x="6.5" y="6.5" width="13" height="13"/><rect x="12.5" y="12.5" width="13" height="13"/><rect x="13.5" y="13.5" width="5" height="5" fill="#8ea9dd" stroke="#8ea9dd" stroke-linecap="square" stroke-linejoin="miter"/></svg>)SVG"},
        {IconId::Unite, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke-linejoin="round"><path d="M6.5 6.5h13v6h6v13h-13v-6h-6z" stroke="#8ea9dd" fill="#8ea9dd" fill-opacity=".23"/></svg>)SVG"},
        {IconId::Symmetry, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#a3afb9" stroke-width="1" stroke-linecap="round" stroke-linejoin="round"><line x1="16" y1="5.5" x2="16" y2="26.5" stroke="#9a9a9a" stroke-width="1.4" stroke-dasharray="2.6 2.4"/><path d="M12 9L5.5 13L7 21L12 23Z" fill="#9a9a9a" stroke="#9a9a9a"/><path d="M21 9.5L27 13L25.5 21L21 22.5Z" stroke-width="2"/></svg>)SVG"},
        {IconId::Cloner, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#606060" stroke-width="1" stroke-linecap="round" stroke-linejoin="round"><circle cx="16" cy="16" r="9.5" stroke-width="1.2" stroke-dasharray="2.4 2.2"/><rect x="14" y="4.5" width="4" height="4" fill="#9a9a9a"/><rect x="23.5" y="10.5" width="4" height="4" fill="#a3afb9"/><rect x="19.5" y="21.5" width="4" height="4" fill="#a3afb9"/><rect x="8.5" y="21.5" width="4" height="4" fill="#a3afb9"/><rect x="4.5" y="10.5" width="4" height="4" fill="#a3afb9"/></svg>)SVG"},
        {IconId::Camera, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#a8b3c1" stroke-width="1.4" stroke-linecap="round" stroke-linejoin="round"><path d="M11.5 9.5l1.5-2h6l1.5 2H24a2 2 0 012 2v11a2 2 0 01-2 2H8a2 2 0 01-2-2v-11a2 2 0 012-2z"/><circle cx="16" cy="16.5" r="5"/><circle cx="23" cy="12" r=".65" fill="#a8b3c1" stroke="none"/></svg>)SVG"},
        {IconId::Target, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#c1b991" stroke-width="1" stroke-linecap="square"><circle cx="16" cy="16" r="8" fill="#141414"/><circle cx="16" cy="16" r="4.5"/><path d="M16 5v8m0 6v8M5 16h8m6 0h8"/><circle cx="16" cy="16" r="1.5" fill="#c1b991" stroke="none"/></svg>)SVG"},
        {IconId::Light, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#d1bd83" stroke-width="1" stroke-linecap="square"><circle cx="21" cy="11" r="3.5"/><path d="M21 5v1.5m0 9v1.5M15 11h1.5m9 0H27M16.7 6.7l1.1 1.1m6.4 6.4l1.1 1.1M25.3 6.7l-1.1 1.1m-6.4 6.4l-1.1 1.1M16 17L7 26m0-6v6h6"/></svg>)SVG"},
        {IconId::Solo, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#9a9a9a" stroke-width="1" stroke-linecap="round" stroke-linejoin="round"><path d="M6.5 13.5A9 9 0 0 1 25.5 13.5"/><line x1="6.5" y1="13.5" x2="6.5" y2="25"/><line x1="25.5" y1="13.5" x2="25.5" y2="25"/><ellipse cx="16" cy="25.5" rx="9.5" ry="2"/><circle cx="16" cy="11" r="2.5" fill="#9a9a9a"/><path d="M12 20.5C11.5 15 13.5 13.5 16 13.5C18.5 13.5 20.5 15 20 20.5Z" fill="#9a9a9a"/></svg>)SVG"},

        // Modelbar2
        {IconId::ModeVertex, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#5a8aff" stroke-width="1.4" stroke-linecap="round" stroke-linejoin="round"><path d="M7 11L16 6.5L25 11L24 21.5L16 26L8 21.5Z" stroke="#9a9a9a" stroke-width="1.2"/><path d="M7 11L16 16L25 11M16 16L16 26" stroke="#9a9a9a" stroke-width="1.6"/><circle cx="7" cy="11" r="1" fill="#5a8aff"/><circle cx="16" cy="16" r="1.5" fill="#5a8aff"/><circle cx="25" cy="11" r="1" fill="#5a8aff"/><circle cx="16" cy="26" r="1.5" fill="#5a8aff"/><circle cx="16" cy="6.5" r="1" fill="#5a8aff"/><circle cx="8" cy="21.5" r="1.5" fill="#5a8aff"/><circle cx="24" cy="21.5" r="1" fill="#5a8aff"/></svg>)SVG"},
        {IconId::ModeEdge, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#43d17a" stroke-width="1.6" stroke-linecap="round" stroke-linejoin="round"><path d="M7 11L16 6.5L25 11L24 21.5L16 26L8 21.5Z" stroke="#9a9a9a" stroke-width="1.2"/><path d="M7 11L16 16L25 11"/><line x1="16" y1="16" x2="16" y2="26"/></svg>)SVG"},
        {IconId::ModeFace, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#9a9a9a" stroke-width="0" stroke-linecap="round" stroke-linejoin="round"><path d="M7.5 11L16 7L25 11L16 16Z" fill="#ffd000" fill-opacity="0.5"/><path d="M7 11L16 6.5L25 11L24 21.5L16 26L8 21.5Z" stroke-width="1.2"/><path d="M7.5 11L16 16L24.5 11M16 16L16 25" stroke-width="1.6"/></svg>)SVG"},
        {IconId::Spline, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#7bbcd2" stroke-width="0" stroke-linecap="round" stroke-linejoin="round"><path d="M7 24C12.5 23.5 9.5 8.5 16 8C22.5 7.5 18.5 21 25.5 18.5" stroke-width="1.6"/><circle cx="7" cy="24" r="2" fill="#7bbcd2"/><circle cx="15.5" cy="8" r="2" fill="#7bbcd2"/><circle cx="25.5" cy="18.5" r="2" fill="#7bbcd2"/></svg>)SVG"},
        {IconId::Extrude, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#8ea9dd" stroke-width="1" stroke-linecap="round" stroke-linejoin="round"><line x1="8.5" y1="21.5" x2="8.5" y2="13.5" stroke-dasharray="2 3"/><line x1="27.5" y1="21" x2="8.5" y2="21" stroke="#8ea9dd" stroke-width="1.8" stroke-dasharray="2 3"/><path d="M8.5 13.5L27.5 13.5L22.5 18.5L4.5 18.5Z"/><path d="M16 15L16 6.5M13.5 10L16 5L18.5 10" stroke="#8ea9dd" stroke-width="1.4"/><polyline points="8.5,21.5 4.5,27 22.5,27 27.5,21.5" stroke="#8ea9dd" stroke-width="1.8"/><line x1="4.5" y1="26.5" x2="4.5" y2="18.5"/><line x1="22.5" y1="26.5" x2="22.5" y2="18.5"/><line x1="27.5" y1="21.5" x2="27.5" y2="13.5"/></svg>)SVG"},
        {IconId::Lathe, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#8ea9dd" stroke-width="1" stroke-linecap="butt" stroke-linejoin="round"><path d="M16 7C22.5 6 25 11 21.5 14.5C18 19 26.5 24 16 25" stroke="#8ea9dd" stroke-width="1.8" stroke-linecap="round"/><line x1="16" y1="4.5" x2="16" y2="9"/><line x1="16" y1="11" x2="16" y2="15"/><line x1="16" y1="17" x2="16" y2="21.5"/><line x1="16" y1="23" x2="16" y2="27.5"/><path d="M16 7C9.5 6 7 11 10 14.5C14.5 19 5.5 24 16 25" stroke="#8ea9dd" stroke-linecap="round"/></svg>)SVG"},
        {IconId::Sweep, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#8ea9dd" stroke-width="1.4" stroke-linecap="round" stroke-linejoin="round"><path d="M19 6A4.5 2.5 0 0 1 26.5 9"/><path d="M26.5 9A4.5 2.5 0 1 1 19 6" stroke-dasharray="2 2"/><path d="M15 24.5C17.5 18 21.5 13.5 26.5 9"/><path d="M5 23.5C8.5 15.5 14.5 10 19 6"/><ellipse cx="10" cy="24" rx="5" ry="2.5" stroke="#8ea9dd"/><path d="M10 24C13 17 18 11.5 22 7.5" stroke="#8ea9dd" stroke-width="1.3"/></svg>)SVG"},
        {IconId::SplinePatch, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#83c4ad" stroke-width="0" stroke-linecap="round" stroke-linejoin="round"><path d="M6.5 17C12.5 14.5 20 13.5 25 17" stroke-width="1.2" stroke-dasharray="2 2"/><path d="M16 6C17 12.5 17 18 16 23.5" stroke-width="1.2" stroke-dasharray="2 2"/><path d="M6.5 8C12.5 4.5 21.5 5.5 25.5 9C25 14 24.5 19 25.5 25.5C21.5 22 11.5 23.5 6.5 25.5Z" fill="#83c4ad" fill-opacity="0.25" stroke="#83c4ad" stroke-width="1.4"/><circle cx="6.5" cy="8" r="1.5" fill="#83c4ad"/><circle cx="6.5" cy="25.5" r="1.5" fill="#83c4ad"/><circle cx="25.5" cy="25.5" r="1.5" fill="#83c4ad"/><circle cx="25.5" cy="9" r="1.5" fill="#83c4ad"/></svg>)SVG"},

        // Toolbar
        {IconId::ShadingSolid, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none"><defs><radialGradient id="icoShadeGrad" cx="38%" cy="33%" r="70%"><stop offset="0%" stop-color="#808080"/><stop offset="100%" stop-color="#2c2c2c"/></radialGradient></defs><circle cx="16" cy="16" r="10.5" fill="url(#icoShadeGrad)"/></svg>)SVG"},
        {IconId::ShadingRender, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none"><defs><radialGradient id="icoRenderGrad" cx="35%" cy="30%" r="72%"><stop offset="0%" stop-color="#ffffff"/><stop offset="22%" stop-color="#d2dce8"/><stop offset="58%" stop-color="#5d728a"/><stop offset="86%" stop-color="#222a36"/><stop offset="100%" stop-color="#48586b"/></radialGradient></defs><circle cx="16" cy="16" r="10.5" fill="url(#icoRenderGrad)"/></svg>)SVG"},
        {IconId::ShadingWire, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#9a9a9a" stroke-width="1" stroke-linecap="round" stroke-linejoin="round"><circle cx="16" cy="16" r="9.5"/><ellipse cx="16" cy="16" rx="9.5" ry="3.5"/><ellipse cx="16" cy="16" rx="3.5" ry="9.5"/></svg>)SVG"},
        {IconId::ShadingCage, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#5ab1cf" stroke-width="1" stroke-linecap="round" stroke-linejoin="round"><circle cx="16" cy="16" r="9.5"/><ellipse cx="16" cy="16" rx="9.5" ry="3.5"/><ellipse cx="16" cy="16" rx="3.5" ry="9.5"/></svg>)SVG"},
        {IconId::Grid, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#9a9a9a" stroke-width="1" stroke-linecap="round" stroke-linejoin="round"><line x1="5.5" y1="4.5" x2="5.5" y2="27.5"/><line x1="12.5" y1="4.5" x2="12.5" y2="27.5"/><line x1="19.5" y1="4.5" x2="19.5" y2="27.5"/><line x1="26.5" y1="4.5" x2="26.5" y2="27.5"/><line x1="4.5" y1="5.5" x2="27.5" y2="5.5"/><line x1="4.5" y1="12.5" x2="27.5" y2="12.5"/><line x1="4.5" y1="19.5" x2="27.5" y2="19.5"/><line x1="4.5" y1="26.5" x2="27.5" y2="26.5"/><circle cx="19.5" cy="12.5" r="2.5" fill="#f08a1d" stroke="none"/></svg>)SVG"},
        {IconId::Magnet, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#c2c2c2" stroke-width="4.5" stroke-linecap="butt" stroke-linejoin="round"><line x1="18" y1="6.5" x2="14.5" y2="9.5"/><path d="M15 9L10 13.5Q6 18.5 10 23" stroke="#37539a"/><line x1="26" y1="14.5" x2="23" y2="17.5"/><path d="M9.5 22.5Q13 26.5 18.5 22L23.5 17" stroke="#983a3a"/></svg>)SVG"},
        {IconId::Globe, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#9a9a9a" stroke-width="1" stroke-linecap="round" stroke-linejoin="round"><circle cx="16" cy="16" r="11" stroke-width="1.6"/><ellipse cx="16" cy="16" rx="6" ry="11"/><line x1="5" y1="16" x2="27" y2="16"/><line x1="16" y1="5" x2="16" y2="27"/><line x1="7" y1="10.5" x2="25.5" y2="10.5"/><line x1="7" y1="21.5" x2="25" y2="21.5"/></svg>)SVG"},
        {IconId::Arrow, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#9a9a9a" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M8 24L8 9.5"/><path d="M8.5 24L23 24"/><path d="M8 4.5L4.5 10L11.5 10Z" fill="#9a9a9a"/><path d="M27.5 24L22 20.5L22 27.5Z" fill="#9a9a9a"/></svg>)SVG"},
        {IconId::Cube, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#ff5a5a" stroke-width="1.4" stroke-linecap="round" stroke-linejoin="round"><line x1="14" y1="17" x2="6.5" y2="23"/><line x1="14" y1="17" x2="26" y2="20" stroke="#5ad17a"/><line x1="14" y1="17" x2="13.5" y2="5" stroke="#5a8aff" stroke-width="1.6"/><path d="M26 20L20 27.5M13.5 4.5L5 9M27 6.5L20.5 12M6.5 23L20 27.5M13.5 4.5L27 6.5M5 9L20.5 12M6.5 23L5 9M20 27.5L20.5 12M26 20L27 6.5" stroke="#9a9a9a" stroke-width="1.2"/></svg>)SVG"},
        {IconId::Square, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none"><rect x="5" y="5" width="11" height="11" fill="#9a9a9a"/><rect x="16" y="5" width="11" height="11" fill="#606060"/><rect x="5" y="16" width="11" height="11" fill="#606060"/><rect x="16" y="16" width="11" height="11" fill="#9a9a9a"/></svg>)SVG"},

        // Timeline (28x28)
        {IconId::TlPlay, 28, 28,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="28" height="28" viewBox="0 0 28 28"><path d="M9.5 6.5l12 7.5-12 7.5z" fill="#99a5b6"/></svg>)SVG"},
        {IconId::TlPause, 28, 28,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="28" height="28" viewBox="0 0 28 28"><path d="M10 6.5v15M18 6.5v15" fill="none" stroke="#99a5b6" stroke-width="3"/></svg>)SVG"},
        {IconId::TlLoop, 28, 28,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="28" height="28" viewBox="0 0 28 28" fill="none" stroke="#d6d6d6" stroke-width="1"><path d="M21.5 11.5a8 8 0 0 0-15 0M6.5 16.5a8 8 0 0 0 15 0M17.5 11.5h4v-4M10.5 16.5h-4v4"/></svg>)SVG"},
        {IconId::TlPrev, 28, 28,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="28" height="28" viewBox="0 0 28 28"><path d="M9 7v14M20 7l-9 7 9 7z" fill="none" stroke="#cbd2dc"/></svg>)SVG"},
        {IconId::TlNext, 28, 28,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="28" height="28" viewBox="0 0 28 28"><path d="M19 7v14M8 7l9 7-9 7z" fill="none" stroke="#cbd2dc"/></svg>)SVG"},

        // Objects Browser Tree (16x16)
        {IconId::TreePlus, 16, 16,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 16 16" fill="none" stroke="#8a8a8a" stroke-width="1"><rect x="2.5" y="2.5" width="11" height="11" rx="1"/><line x1="8" y1="5" x2="8" y2="11" stroke-linecap="round"/><line x1="5" y1="8" x2="11" y2="8" stroke-linecap="round"/></svg>)SVG"},
        {IconId::TreeMinus, 16, 16,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 16 16" fill="none" stroke="#8a8a8a" stroke-width="1"><rect x="2.5" y="2.5" width="11" height="11" rx="1"/><line x1="5" y1="8" x2="11" y2="8" stroke-linecap="round"/></svg>)SVG"},
        {IconId::TreeShow, 16, 16,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 16 16" fill="none" stroke="#7a7a7a" stroke-width="1" stroke-linecap="round" stroke-linejoin="round"><rect x="3.5" y="3.5" width="9" height="9" rx="1"/></svg>)SVG"},
        {IconId::TreeHide, 16, 16,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 16 16" fill="none"><rect x="3.5" y="3.5" width="9" height="9" rx="1" fill="#b04a4a"/></svg>)SVG"},
        {IconId::TreeEnable, 16, 16,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 16 16" fill="none"><rect x="3.5" y="3.5" width="9" height="9" rx="1" fill="#396d39"/></svg>)SVG"},
        {IconId::TreeDisable, 16, 16,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 16 16" fill="none"><rect x="3.5" y="3.5" width="9" height="9" rx="1" fill="#555555"/></svg>)SVG"},

        // Material Editor Texture Slots
        {IconId::TexLoad, 27, 22,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="27" height="22" viewBox="0 0 27 22" fill="none" stroke="#9a9a9a" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round"><rect x=".75" y=".75" width="25.5" height="20.5" rx="2"/><circle cx="8.5" cy="8.5" r="2.5" fill="#c99359"/><path d="M1.5 18L8.5 11L13 15.5L16.5 12L25 19.5"/></svg>)SVG"},
        {IconId::TexLoadSmall, 18, 16,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="18" height="16" viewBox="0 0 18 16" fill="none" stroke="#9a9a9a" stroke-width="1.2" stroke-linecap="round" stroke-linejoin="round"><rect x=".6" y=".6" width="16.8" height="14.8" rx="1.5"/><circle cx="5.5" cy="5.5" r="1.7" fill="#c99359"/><path d="M1 12.5L5.5 8L9 11L11.5 8.5L17 13.5"/></svg>)SVG"},

        // Objects Library (32x32)
        {IconId::ObjSquare, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#7bbcd2" stroke-width="1.4" stroke-linecap="round" stroke-linejoin="round"><path d="M7.5 7.5L24.5 7.5L24.5 24.5L7.5 24.5Z" stroke-width="1"/><circle cx="7.5" cy="7.5" r="1" fill="#7bbcd2"/><circle cx="24.5" cy="7.5" r="1" fill="#7bbcd2"/><circle cx="24.5" cy="24.5" r="1" fill="#7bbcd2"/><circle cx="7.5" cy="24.5" r="1" fill="#7bbcd2"/></svg>)SVG"},
        {IconId::ObjCircle, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#7bbcd2" stroke-width="1.4" stroke-linecap="round" stroke-linejoin="round"><ellipse cx="16" cy="16" rx="10" ry="10" stroke-width="1"/><circle cx="16" cy="6" r="1" fill="#7bbcd2"/><circle cx="26" cy="16" r="1" fill="#7bbcd2"/><circle cx="16" cy="26" r="1" fill="#7bbcd2"/><circle cx="6" cy="16" r="1" fill="#7bbcd2"/></svg>)SVG"},
        {IconId::ObjPoly, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#7bbcd2" stroke-width="1.4" stroke-linecap="round" stroke-linejoin="round"><path d="M16 5.5L25.5 10.5L25.5 22L16 26.5L6.5 22L6.5 10.5Z" stroke-width="1"/><circle cx="16" cy="5.5" r="1" fill="#7bbcd2"/><circle cx="25.5" cy="10.5" r="1" fill="#7bbcd2"/><circle cx="25.5" cy="22" r="1" fill="#7bbcd2"/><circle cx="16" cy="26.5" r="1" fill="#7bbcd2"/><circle cx="6.5" cy="22" r="1" fill="#7bbcd2"/><circle cx="6.5" cy="10.5" r="1" fill="#7bbcd2"/></svg>)SVG"},
        {IconId::ObjText, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#7bbcd2" stroke-width="1.6" stroke-linecap="round" stroke-linejoin="round"><circle cx="11" cy="18.5" r="1" fill="#7bbcd2"/><circle cx="23.5" cy="25" r="1" fill="#7bbcd2"/><circle cx="16" cy="7.5" r="1" fill="#7bbcd2"/><circle cx="8.5" cy="25" r="1" fill="#7bbcd2"/><line x1="8.5" y1="25" x2="16" y2="7.5" stroke-width="1"/><line x1="23.5" y1="24.5" x2="16" y2="7.5" stroke-width="1"/><line x1="11" y1="18.5" x2="21" y2="18.5" stroke-width="1"/><circle cx="21" cy="18.5" r="1" fill="#7bbcd2"/></svg>)SVG"},
        {IconId::ObjHelix, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#7bbcd2" stroke-width="1.4" stroke-linecap="round" stroke-linejoin="round"><path d="M7 8C7 5.5 25 5.5 25 8S7 12.5 7 15s18 2.5 18 5-18 2.5-18 5"/><circle cx="7" cy="8" r="1.2" fill="#7bbcd2"/><circle cx="25" cy="25" r="1.2" fill="#7bbcd2"/></svg>)SVG"},
        {IconId::ObjGear, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#7bbcd2" stroke-width="1.2" stroke-linecap="round" stroke-linejoin="round"><path d="M16 4.5l2 3.2 3.7-1 1 3.7 3.2 2-2 3.1 2 3.2-3.2 2-1 3.7-3.7-1-2 3.2-2-3.2-3.7 1-1-3.7-3.2-2 2-3.2-2-3.1 3.2-2 1-3.7 3.7 1z"/><circle cx="16" cy="16" r="4.4"/></svg>)SVG"},
        {IconId::ObjPulley, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#7bbcd2" stroke-width="1.2" stroke-linecap="round" stroke-linejoin="round"><path d="M16 5.2c2.1 0 2.2 2 3.6 2.5 1.5.6 3-1 4.5.5 1.5 1.5-.1 3 .5 4.5.5 1.4 2.5 1.5 2.5 3.6s-2 2.2-2.5 3.6c-.6 1.5 1 3-.5 4.5-1.5 1.5-3-.1-4.5.5-1.4.5-1.5 2.5-3.6 2.5s-2.2-2-3.6-2.5c-1.5-.6-3 1-4.5-.5-1.5-1.5.1-3-.5-4.5-.5-1.4-2.5-1.5-2.5-3.6s2-2.2 2.5-3.6c.6-1.5-1-3 .5-4.5 1.5-1.5 3 .1 4.5-.5 1.4-.5 1.5-2.5 3.6-2.5z"/><circle cx="16" cy="16" r="7.2" stroke-dasharray="2 2"/></svg>)SVG"},
        {IconId::ObjCube, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#b3a3ce" stroke-width="1" stroke-linecap="round" stroke-linejoin="round"><path d="M14 17L6.5 23M14 17L26 20M14 17L13.5 4.5" stroke-dasharray="2 2"/><path d="M26 20L20 27.5M13.5 4.5L5 9M27 6.5L20.5 12M6.5 23L20 27.5M13.5 4.5L27 6.5M5 9L20.5 12M6.5 23L5 9M20 27.5L20.5 12M26 20L27 6.5"/></svg>)SVG"},
        {IconId::ObjCyl, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#b3a3ce" stroke-width="1" stroke-linecap="round" stroke-linejoin="round"><ellipse cx="16" cy="9" rx="8.5" ry="3.5"/><path d="M7.5 9L7.5 23C7.5 25 11 26.5 16 26.5C21 26.5 25 25 24.5 23L24.5 9"/><path d="M 7.5 23 A 8.5 3.5 0 0 1 24.5 23" stroke-dasharray="2 2"/></svg>)SVG"},
        {IconId::ObjTube, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#b3a3ce" stroke-width="1" stroke-linecap="round" stroke-linejoin="round"><ellipse cx="16" cy="10" rx="9.5" ry="5"/><ellipse cx="16" cy="10" rx="4.5" ry="2"/><path d="M6.5 10L6.5 23C7.5 25 11 27 16 27C21 27 25 25 25.5 23L25.5 10"/><path d="M11.5 14.5L11.5 22.5C11.5 23.5 13.5 24 16 24C18 24 20.5 23.5 20.5 22.5L20.5 13.5" stroke-dasharray="2 2"/><path d="M7 23A9 4.5 0 0 1 25 23" stroke-dasharray="2 2" fill="none" stroke="#b3a3ce" stroke-width="1.4" stroke-linecap="round" stroke-linejoin="round"/></svg>)SVG"},
        {IconId::ObjSphere, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#b3a3ce" stroke-width="1" stroke-linecap="round" stroke-linejoin="round"><circle cx="16" cy="16" r="10.5"/><path d="M5.5 16A10.5 4 0 0 1 26.5 16M16 5.5A4 10.5 0 0 0 16 26.5" stroke-dasharray="2 2"/><path d="M5.5 16A10.5 4 0 0 0 26.5 16M16 5.5A4 10.5 0 0 1 16 26.5"/></svg>)SVG"},
        {IconId::ObjCapsule, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#b3a3ce" stroke-width="1.2" stroke-linecap="round" stroke-linejoin="round"><path d="M8 12a8 8 0 0 1 16 0v8a8 8 0 0 1-16 0Z"/><path d="M8 12c0 2.3 3.6 4.2 8 4.2s8-1.9 8-4.2M8 20c0 2.3 3.6 4.2 8 4.2s8-1.9 8-4.2"/><path d="M8 12c0-2.3 3.6-4.2 8-4.2s8 1.9 8 4.2M8 20c0-2.3 3.6-4.2 8-4.2s8 1.9 8 4.2" stroke-dasharray="1.8 2"/></svg>)SVG"},
        {IconId::ObjNut, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#b3a3ce" stroke-width="1.2" stroke-linejoin="round"><path d="M16 4.8L25.7 10.4V21.6L16 27.2L6.3 21.6V10.4Z"/><circle cx="16" cy="16" r="5.1"/><path d="M6.3 10.4L10 12.5M25.7 10.4L22 12.5M6.3 21.6L10 19.5M25.7 21.6L22 19.5" stroke-dasharray="2 2"/></svg>)SVG"},
        {IconId::ObjWasher, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#b3a3ce" stroke-width="1.2" stroke-linecap="round" stroke-linejoin="round"><ellipse cx="16" cy="13" rx="11" ry="6.5"/><ellipse cx="16" cy="13" rx="4.8" ry="2.8"/><path d="M5 13v5c0 3.6 4.9 6.5 11 6.5s11-2.9 11-6.5v-5M11.2 13c1.2-1.4 8.4-1.4 9.6 0M11.2 13v1.1M20.8 13v1.1"/></svg>)SVG"},
        {IconId::ObjBolt, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#b3a3ce" stroke-width="1.4" stroke-linecap="round" stroke-linejoin="round"><g transform="translate(1 1) rotate(-40 16 16)"><path d="M12.5 12v12.5l1.5 1.5h4l1.5-1.5V12"/><path d="m12.5 17.5 7-2m-7 5.5 7-2m-7 5.5 7-2" stroke-width="1.2"/><path d="M8.5 5.5 12 3.5h8l3.5 2L20 8h-8Z"/><path d="M8.5 5.5v4l3.5 2.5h8l3.5-2.5v-4M12 8v4m8-4v4"/></g></svg>)SVG"},
        {IconId::Human, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32"><circle cx="16" cy="6.5" r="3" fill="#a4b3a0"/><path d="M12 12Q16 10 20 12L23 21M12 12L9 21M13 13L13.5 21 11 29M19 13L18.5 21 21 29M13 21H19" fill="none" stroke="#a4b3a0" stroke-width="2.5" stroke-linecap="round" stroke-linejoin="round"/></svg>)SVG"},
        {IconId::Car, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32"><path d="M4 16L7 10Q8 8 11 8H22L26 16 29 18V25H3V18Z" fill="#a4b3a0" stroke="#222" stroke-width="1.2"/><path d="M9 11H22L24 16H7Z" fill="#3a3a3a"/><path d="M6 26V28M26 26V28" stroke="#a4b3a0" stroke-width="3" stroke-linecap="round"/><path d="M5 20H10M22 20H27" stroke="#eee" stroke-width="2"/><path d="M12 23H20" stroke="#333" stroke-width="2"/></svg>)SVG"},
        {IconId::Tree, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32"><path d="M15 18H18V29H15Z" fill="#888"/><path d="M9 22C2 22 2 15 7 13 4 8 10 4 13 6 15 1 22 3 23 8 29 8 30 15 26 18 27 24 21 26 17 22 14 25 10 25 9 22Z" fill="#a4b3a0" stroke="#222" stroke-width="1.2"/><path d="M16 28V15M16 22L11 17M16 20L22 13" fill="none" stroke="#555" stroke-width="1.5" stroke-linecap="round"/></svg>)SVG"},
        {IconId::PolygonObject, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#9a9a9a" stroke-width="0" stroke-linecap="round" stroke-linejoin="round"><path d="M7.5 11L16 7L25 11L16 16Z" fill="#c7c7c7" fill-opacity="0.5"/><path d="M7 11L16 6.5L25 11L24 21.5L16 26L8 21.5Z" stroke-width="1.2"/><path d="M7.5 11L16 16L24.5 11M16 16L16 25" stroke-width="1.6"/></svg>)SVG"},

        // Shaders & Viewport Chrome
        {IconId::CurvatureShader, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32"><defs><clipPath id="fcSurf"><path d="M2.5 18.02C2.96 17.36 4.33 15.26 5.24 14.05C6.15 12.84 7.07 11.71 7.98 10.77C8.89 9.83 9.81 9.08 10.72 8.41C11.63 7.74 13 7.03 13.46 6.75C14.13 6.86 16.13 7.07 17.47 7.4C18.81 7.74 20.14 8.15 21.48 8.75C22.82 9.35 24.15 10.15 25.49 11.02C26.83 11.89 28.83 13.49 29.5 13.98C29.04 14.26 27.67 14.97 26.76 15.64C25.85 16.31 24.93 17.06 24.02 18C23.11 18.94 22.19 20.07 21.28 21.28C20.37 22.49 19 24.59 18.54 25.25C17.87 24.76 15.87 23.16 14.53 22.29C13.19 21.42 11.86 20.62 10.52 20.02C9.18 19.42 7.85 19.01 6.51 18.67C5.17 18.34 3.17 18.13 2.5 18.02Z"/></clipPath></defs><path fill="#24445f" d="M2.5 18.02C2.96 17.36 4.33 15.26 5.24 14.05C6.15 12.84 7.07 11.71 7.98 10.77C8.89 9.83 9.81 9.08 10.72 8.41C11.63 7.74 13 7.03 13.46 6.75C14.13 6.86 16.13 7.07 17.47 7.4C18.81 7.74 20.14 8.15 21.48 8.75C22.82 9.35 24.15 10.15 25.49 11.02C26.83 11.89 28.83 13.49 29.5 13.98C29.04 14.26 27.67 14.97 26.76 15.64C25.85 16.31 24.93 17.06 24.02 18C23.11 18.94 22.19 20.07 21.28 21.28C20.37 22.49 19 24.59 18.54 25.25C17.87 24.76 15.87 23.16 14.53 22.29C13.19 21.42 11.86 20.62 10.52 20.02C9.18 19.42 7.85 19.01 6.51 18.67C5.17 18.34 3.17 18.13 2.5 18.02Z"/><g clip-path="url(#fcSurf)"><path fill="#2c6886" d="M22.71 8.36C25.02 9.4 27.16 11.62 27.68 13.51C28.2 15.4 27.39 18.06 25.81 19.68C24.23 21.31 20.95 22.85 18.2 23.26C15.44 23.67 11.61 23.2 9.29 22.15C6.98 21.11 4.84 18.89 4.32 17.01C3.8 15.12 4.61 12.46 6.19 10.83C7.77 9.21 11.05 7.67 13.8 7.25C16.56 6.84 20.39 7.32 22.71 8.36Z"/><path fill="#378f98" d="M21.51 8.74C23.41 9.6 25.17 11.42 25.6 12.97C26.02 14.52 25.36 16.71 24.06 18.04C22.77 19.38 20.07 20.65 17.81 20.98C15.54 21.32 12.39 20.93 10.49 20.07C8.59 19.22 6.83 17.39 6.4 15.84C5.98 14.29 6.64 12.11 7.94 10.77C9.23 9.44 11.93 8.17 14.19 7.83C16.46 7.49 19.61 7.88 21.51 8.74Z"/><path fill="#5dab90" d="M20.42 9.1C21.94 9.79 23.35 11.25 23.69 12.49C24.04 13.73 23.51 15.49 22.46 16.56C21.42 17.63 19.26 18.64 17.45 18.92C15.63 19.19 13.11 18.87 11.58 18.19C10.06 17.5 8.65 16.04 8.31 14.79C7.96 13.55 8.49 11.8 9.54 10.73C10.58 9.66 12.74 8.64 14.55 8.37C16.37 8.1 18.89 8.41 20.42 9.1Z"/><path fill="#d9b465" d="M19.31 9.52C20.45 10.04 21.51 11.13 21.77 12.06C22.02 12.99 21.63 14.31 20.85 15.11C20.07 15.91 18.45 16.68 17.09 16.88C15.73 17.08 13.83 16.85 12.69 16.33C11.55 15.82 10.49 14.72 10.23 13.79C9.98 12.86 10.37 11.54 11.15 10.74C11.93 9.94 13.55 9.18 14.91 8.97C16.27 8.77 18.17 9.01 19.31 9.52Z"/><path fill="#ea8e54" d="M18 10.19C18.69 10.5 19.33 11.16 19.48 11.72C19.64 12.28 19.4 13.08 18.93 13.56C18.45 14.05 17.48 14.51 16.66 14.63C15.83 14.75 14.69 14.61 14 14.3C13.31 13.99 12.67 13.33 12.52 12.76C12.36 12.2 12.6 11.41 13.07 10.92C13.55 10.44 14.52 9.98 15.34 9.86C16.17 9.73 17.31 9.88 18 10.19Z"/></g><g fill="none" stroke-linecap="round"><path d="M9.34 10.73C9.71 10.74 10.82 10.71 11.56 10.76C12.3 10.82 13.04 10.89 13.78 11.06C14.52 11.23 15.26 11.47 16 11.8C16.74 12.13 17.48 12.57 18.22 13.06C18.96 13.55 19.7 14.15 20.44 14.76C21.18 15.37 22.29 16.4 22.66 16.73" stroke="#24354b" stroke-opacity=".85" stroke-width="1.94"/><path d="M9.34 10.73C9.71 10.74 10.82 10.71 11.56 10.76C12.3 10.82 13.04 10.89 13.78 11.06C14.52 11.23 15.26 11.47 16 11.8C16.74 12.13 17.48 12.57 18.22 13.06C18.96 13.55 19.7 14.15 20.44 14.76C21.18 15.37 22.29 16.4 22.66 16.73" stroke="#f8fff9" stroke-width="1.17"/></g></svg>)SVG"},
        {IconId::QuadPatchShader, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32"><path fill="#204a59" d="M4.5 16.8C5.8 11.4 10.4 7 15.8 5.6C21.2 6.8 25.9 10.4 27.6 15.6C26.2 20.9 21.6 25.3 16.2 26.7C10.8 25.5 6.1 21.9 4.5 16.8Z"/><path fill="#2c677b" d="M6.4 16.6C7.6 12.1 11.4 8.5 15.9 7.3C20.4 8.3 24.3 11.3 25.8 15.6C24.6 20 20.8 23.6 16.3 24.8C11.8 23.8 7.9 20.8 6.4 16.6Z"/><path fill="#387f96" d="M9.2 16.3C10.1 13.1 12.8 10.6 16 9.8C19.2 10.5 21.9 12.6 23 15.7C22.1 18.9 19.4 21.4 16.2 22.2C13 21.5 10.3 19.4 9.2 16.3Z"/><g fill="none" stroke-linecap="round" stroke-linejoin="round"><path d="M9.6 11.2C13.8 12.2 18.2 15.2 22.4 20.8" stroke="#9be6f5" stroke-width="1.25"/><path d="M10.4 21.4C13.4 16.4 17.6 12.4 22.8 10.2" stroke="#9be6f5" stroke-width="1.25"/><path d="M4.5 16.8C5.8 11.4 10.4 7 15.8 5.6C21.2 6.8 25.9 10.4 27.6 15.6C26.2 20.9 21.6 25.3 16.2 26.7C10.8 25.5 6.1 21.9 4.5 16.8Z" stroke="#d8f6ff" stroke-width="1.3"/></g><g fill="#f4fcff" stroke="#183a47" stroke-width=".9"><circle cx="16.1" cy="15.7" r="1.45"/><circle cx="15.8" cy="5.6" r="1.2"/><circle cx="27.6" cy="15.6" r="1.2"/><circle cx="16.2" cy="26.7" r="1.2"/><circle cx="4.5" cy="16.8" r="1.2"/></g></svg>)SVG"},
        {IconId::ViewOpen, 16, 16,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 16 16"><path d="M9.5 1.5h5v5m0-5-7 7M6.5 3.5h-5v11h11v-5" fill="none" stroke="#ffffff" stroke-width="1"/></svg>)SVG"},

        // 16 FramePlants Presets (24x24, #a4b3a0 asset accent)
        {IconId::PlantSpruce, 24, 24,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24"><path d="M12 2 8 8h2l-5 6h3l-4 5h16l-4-5h3l-5-6h2zM12 19v3" fill="none" stroke="#a4b3a0" stroke-width="1.4" stroke-linejoin="round" stroke-linecap="round"/></svg>)SVG"},
        {IconId::PlantPine, 24, 24,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24"><path d="M12 22V9M12 15 7 12m5 4 6-4M5 11q-3-2 0-5l4-1q2-4 6-2l2 3q4-1 4 4l-4 2H6z" fill="none" stroke="#a4b3a0" stroke-width="1.4" stroke-linejoin="round" stroke-linecap="round"/></svg>)SVG"},
        {IconId::PlantOak, 24, 24,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24"><path d="M12 22v-7m0 3-4-3m4 3 5-3M6 16q-7-2-3-7l3-1q-1-5 5-5 4-2 7 2l1 3q6 2 2 7z" fill="none" stroke="#a4b3a0" stroke-width="1.4" stroke-linejoin="round" stroke-linecap="round"/></svg>)SVG"},
        {IconId::PlantBirch, 24, 24,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24"><path d="M12 22 14 7m-2 12 2 1m-1-4 2 1m-2-5 2 1M8 16q-5-1-3-7l5-6q2-2 5 0l4 5q1 6-3 8z" fill="none" stroke="#a4b3a0" stroke-width="1.4" stroke-linejoin="round" stroke-linecap="round"/></svg>)SVG"},
        {IconId::PlantPoplar, 24, 24,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24"><path d="M12 22V7m0 12-4-5m4 3 4-4M12 2q4 2 5 10 2 8-5 8-7 0-5-8 1-8 5-10z" fill="none" stroke="#a4b3a0" stroke-width="1.4" stroke-linejoin="round" stroke-linecap="round"/></svg>)SVG"},
        {IconId::PlantPalm, 24, 24,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24"><path d="M9 22q3-7 3-15M12 8Q4 2 2 10q4-4 10-2 5-8 9-3l1 3q-4-3-10 0zm0 0q-8 1-7 9 4-7 7-9 9-1 8 7-3-6-8-7z" fill="none" stroke="#a4b3a0" stroke-width="1.4" stroke-linejoin="round" stroke-linecap="round"/></svg>)SVG"},
        {IconId::PlantBush, 24, 24,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24"><path d="M7 21l5-6 5 6m-5-6v7M3 18q-3-4 1-8l3 1q0-5 5-5 4 0 5 4l3-1q4 4 1 9z" fill="none" stroke="#a4b3a0" stroke-width="1.4" stroke-linejoin="round" stroke-linecap="round"/></svg>)SVG"},
        {IconId::PlantWillow, 24, 24,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24"><path d="M12 22V9M3 17Q2 8 8 6m-2 13q-1-9 3-13m11 11q2-7-4-11m2 13q-1-10-4-13M2 9q1-5 6-4 3-5 8-1 5 0 6 5" fill="none" stroke="#a4b3a0" stroke-width="1.4" stroke-linejoin="round" stroke-linecap="round"/></svg>)SVG"},
        {IconId::PlantFern, 24, 24,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24"><path d="M5 22Q8 9 20 3m-7 6 1-6m3 4 4 1m-10 4 1-7m0 6h7m-9 4 7-1m-8 1-1-7m-1 10 6-1" fill="none" stroke="#a4b3a0" stroke-width="1.4" stroke-linejoin="round" stroke-linecap="round"/></svg>)SVG"},
        {IconId::PlantShrub, 24, 24,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24"><path d="M4 21h16M6 20q-6-2-4-7 2-2 5 1-2-6 3-6 3 1 2 5 2-8 6-5 2 2 0 5 5-1 4 4-1 3-4 3" fill="none" stroke="#a4b3a0" stroke-width="1.4" stroke-linejoin="round" stroke-linecap="round"/></svg>)SVG"},
        {IconId::PlantGrass, 24, 24,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24"><path d="M5 21q2-6-3-10 7 1 8 10m0 0q0-7 3-13 3 7 1 13m0 0q4-8 8-10-2 5-2 10" fill="none" stroke="#a4b3a0" stroke-width="1.4" stroke-linejoin="round" stroke-linecap="round"/></svg>)SVG"},
        {IconId::PlantTallGrass, 24, 24,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24"><path d="M8 22Q7 12 3 5m7 17q4-13 1-19m4 19q1-8 6-15m-9 5q-5 0-7-3m11 8q2-4 6-4M9 7l1-4 2 3-1 3z" fill="none" stroke="#a4b3a0" stroke-width="1.4" stroke-linejoin="round" stroke-linecap="round"/></svg>)SVG"},
        {IconId::PlantDaisy, 24, 24,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24"><path d="M12 22V11m0 8q-4 0-6-4 5 0 6 4m0-2q1-3 5-4-1 4-5 4M12 5q-4-6-5 0-7 2 0 5 0 5 5 1 4 4 5-1 7-2 0-5-1-6-5 0z" fill="none" stroke="#a4b3a0" stroke-width="1.4" stroke-linejoin="round" stroke-linecap="round"/></svg>)SVG"},
        {IconId::PlantPoppy, 24, 24,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24"><path d="M12 22V11m0 7-5-3m5 4 6-4M5 9q-4-6 2-7l5 2 5-2q6 1 2 7l-4 3H9zm4-1h6" fill="none" stroke="#a4b3a0" stroke-width="1.4" stroke-linejoin="round" stroke-linecap="round"/></svg>)SVG"},
        {IconId::PlantLavender, 24, 24,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24"><path d="M10 22 15 4m-4 14-5-5m6 2 6-3m-5-4-3-3m4 1 3-3m-4 8-3-3m4 2 4-3" fill="none" stroke="#a4b3a0" stroke-width="1.4" stroke-linejoin="round" stroke-linecap="round"/></svg>)SVG"},
        {IconId::PlantIris, 24, 24,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24"><path d="M12 22v-9m0 6-6-4m6 2 6-4m-6-2Q7 7 3 10l2 4 7-2 7 2 2-4q-4-3-9 1zm0 0Q6 8 9 4q1-2 3 1 2-3 3-1 3 4-3 7z" fill="none" stroke="#a4b3a0" stroke-width="1.4" stroke-linejoin="round" stroke-linecap="round"/></svg>)SVG"},

        // 11 Canonical HTML Plugins (32x32)
        {IconId::Plugin3dPrinter, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="#92aaa4"><path fill-rule="evenodd" d="M5.5 19.5q2-.1 4-.4V18H13v-6.9l-.5.1v-1l1.5-.2V7.8q0-.8 1-.8t1 .8v2l5-.6v1l-.5.1-.5 5.1q2.7-.9 6-.9.6 0 .5.7c-.3 3.8-2.7 7.1-6.5 8.8H7.2l-1.9-3.8q-.3-.7.2-.7zM15 18.4v-4.8c0-2.2 3.2-2.2 3.2-.1L18 17.6q-1.5.6-3 .8zM25.5 16.2a.5.8 0 1 0-1 0a.5.8 0 1 0 1 0z"/></svg>)SVG"},
        {IconId::PluginAtomic, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32"><g fill="none" stroke="#7bbcd2" stroke-width="1"><ellipse cx="16" cy="16" rx="12" ry="4"/><ellipse cx="16" cy="16" rx="6" ry="12" transform="rotate(35 16 16)"/><ellipse cx="16" cy="16" rx="6" ry="12" transform="rotate(-35 16 16)"/></g><g fill="#7bbcd2"><circle cx="16" cy="16" r="2.5"/><circle cx="5" cy="14" r="1.5"/><circle cx="21" cy="7" r="1.5"/><circle cx="21" cy="25" r="1.5"/></g></svg>)SVG"},
        {IconId::PluginMill, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#92aaa4" stroke-width="1" stroke-linecap="square" stroke-linejoin="miter"><path d="M5.5 25.5h21M7.5 25.5v-19h17v19M9.5 10.5h13M14.5 10.5v7h4v-7M16.5 17.5v4M13.5 22.5h6M10.5 25.5v-3h12v3"/></svg>)SVG"},
        {IconId::PluginThermal, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#dc9c76" stroke-width="1"><path stroke-linecap="square" stroke-linejoin="miter" d="M7.5 11.5 16.5 6.5 25.5 11.5v10l-9 5-9-5zM7.5 11.5l9 5 9-5M16.5 16.5v10"/><path stroke-width="1.5" stroke-linecap="round" d="M12.5 16.5c-2 2 2 3 0 5M16.5 16.5c-2 2 2 3 0 5M20.5 16.5c-2 2 2 3 0 5"/></svg>)SVG"},
        {IconId::PluginStructural, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#dfaa68" stroke-width="1" stroke-linejoin="miter"><path d="M7.5 9.5h17v15h-17zM7.5 9.5l17 15M24.5 9.5l-17 15M7.5 17.5h17M16.5 9.5v15"/><path stroke-linecap="square" d="M5.5 26.5h6m9 0h6M8.5 24.5v2m15-2v2M16.5 4.5v4m-2-2 2 2 2-2"/></svg>)SVG"},
        {IconId::PluginCircuit, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#b8d1bd" stroke-width="1" stroke-linecap="square" stroke-linejoin="miter"><path d="M4.5 16.5h5l2-4 3 8 3-8 3 8 2-4h5M5.5 15.5v-8h21v8M5.5 17.5v8h21v-8"/><circle cx="5.5" cy="16.5" r="1.5" fill="#1c1c1c"/><circle cx="26.5" cy="16.5" r="1.5" fill="#1c1c1c"/></svg>)SVG"},
        {IconId::PluginCfd, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#73adc7" stroke-width="1" stroke-linejoin="miter"><path d="M10.5 10.5 19.5 5.5l8 5v11l-9 5-8-5zM10.5 10.5l8 5 9-5M18.5 15.5v11"/><path stroke-width="1.5" stroke-linecap="round" d="M5.5 13.5h6m-6 5h10m-10 5h6M14.5 16.5l2 2-2 2"/></svg>)SVG"},
        {IconId::PluginMagneto, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32"><path d="M8 9h5v10a3 3 0 0 0 6 0V9h5v10a8 8 0 0 1-16 0Z" fill="#a57dbe"/><path d="M8 6h5v4H8zm11 0h5v4h-5z" fill="#cfc0d7"/></svg>)SVG"},
        {IconId::PluginCut, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32"><g fill="none" stroke="#c6a377" stroke-width="1.5" stroke-linejoin="round"><path d="M6 23.5h20v3H6zM13.5 5.5h5v6l-2.5 4-2.5-4z"/><path d="M16 16v6" stroke="#e1ba88"/><path d="m12 19-2-2m10 2 2-2M9 25h4m6 0h4"/></g></svg>)SVG"},
        {IconId::PluginRf, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="#7ab7cf" stroke-width="1" stroke-linecap="round" stroke-linejoin="round"><path d="M13.5 13.5h5v5h-5zM9.5 10.5a8 8 0 0 0 0 11M22.5 10.5a8 8 0 0 1 0 11M6.5 7.5a12 12 0 0 0 0 17M25.5 7.5a12 12 0 0 1 0 17"/></svg>)SVG"},
        {IconId::PluginOptics, 32, 32,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32"><g fill="none" stroke="#8fcbd6" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round"><path d="M14 5C10 10.5 10 21.5 14 27C18 21.5 18 10.5 14 5Z"/><path d="M3 8H9M3 16H9M3 24H9M19.5 8L29 16L19.5 24M19.5 16H29"/></g></svg>)SVG"},

        // UI Slot & Curves Utility SVGs
        {IconId::TexClearLarge, 20, 20,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="20" height="20" viewBox="0 0 20 20"><path d="M2 2L18 18M18 2L2 18" fill="none" stroke="#ffffff" stroke-width="1.2"/></svg>)SVG"},
        {IconId::TexClearSmall, 14, 12,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="14" height="12" viewBox="0 0 14 12"><path d="M1 1L13 11M13 1L1 11" fill="none" stroke="#ffffff" stroke-width="1.2"/></svg>)SVG"},
        {IconId::CurvesClose, 16, 16,
         R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 16 16"><path d="M3 3l10 10M13 3L3 13" fill="none" stroke="#bdbdbd" stroke-width="1"/></svg>)SVG"},
    }};
    const size_t idx = static_cast<size_t>(id);
    return kSpecs[idx < kSpecs.size() ? idx : 0];
}
// END GENERATED UI ICONS

} // namespace frame::ui

#pragma once

#include "core/math.hpp"

namespace frame::ui {

namespace palette {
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

struct ButtonAppearance {
    u32 background, border;
    f32 width;
};

inline ButtonAppearance buttonAppearance(bool selected,bool hover) {
    if (selected) return {palette::kBgActiveBtn,palette::kBorderActive,1.f};
    return {hover?palette::kBgHover:0,0,0};
}

inline ButtonAppearance choiceAppearance(bool selected,bool hover) {
    if (selected) return buttonAppearance(true,hover);
    return {hover ? 0xff333333u : 0xff1a1a1au,0,0};
}

inline u32 animatedInk(u32 color,bool tracked,bool keyed) {
    return keyed?palette::kAnimKeyed:tracked?palette::kAnimTrack:color;
}

// Inclusive travel of a released click, in the input surface's own pixels.
constexpr f32 clickTravelPx(bool touch) noexcept { return touch ? 6.0f : 4.0f; }

inline constexpr f32 kPanelWidth=256.f, kToolSize=32.f, kObjectRowHeight=17.f;

} // namespace frame::ui

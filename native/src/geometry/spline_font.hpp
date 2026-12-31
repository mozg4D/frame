#pragma once

#include "core/math.hpp"
#include <span>
#include <vector>

namespace frame::spline_font {

struct FontContourVertex {
    Vec3d point{};
    Vec3d ha{};
    Vec3d hb{};
    bool soft = false;
};
struct FontGlyph {
    u32 codepoint = 0;
    f64 advance = 0.0;
    std::vector<std::vector<FontContourVertex>> contours;
};

// A successful install borrows the compressed data for the module lifetime.
// No contour is decoded during installation. Both geometry and UI rasterization
// borrow their result only until the next lookup on the calling thread.
inline constexpr size_t kSupplementSize = 6364171;
inline constexpr u32 kSupplementCrc = 0xc2adfa78;
bool validSupplement(std::span<const u8> data);
bool installSupplement(std::span<const u8> data);
using SupplementProvider = std::span<const u8>(*)();
// Set before starting editor threads. The desktop callback maps an EXE resource.
void setSupplementProvider(SupplementProvider provider);
std::span<const u8> supplementData();
bool hasSupplement();
// The coverage index is embedded with the base outlines. A query never
// maps the external data or decodes a font page.
bool inSupplement(u32 cp);
bool usesSupplement(std::string_view text);
u32 nextUtf8(std::string_view text, size_t& at);
const FontGlyph* lookup(u32 codepoint);

inline bool wideCell(u32 cp) {
    return (cp>=0x1100 && cp<=0x11ff) || (cp>=0x2e80 && cp<=0x9fff) ||
           (cp>=0xa960 && cp<=0xa97f) || (cp>=0xac00 && cp<=0xd7ff) ||
           (cp>=0xf900 && cp<=0xfaff) || (cp>=0xfe10 && cp<=0xfe6f) ||
           (cp>=0xff01 && cp<=0xffef) || (cp>=0x1f200 && cp<=0x1f2ff) ||
           (cp>=0x20000 && cp<=0x323af);
}

} // namespace frame::spline_font

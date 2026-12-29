#pragma once

#include "core/math.hpp"

namespace frame::editor {

// Display coordinates use half-open CSS rectangles. Camera UVs include 1,
// which denotes the final texel. Both routes sample the containing pixel.
struct PixelPlan {
    u32 width, height;
    u32 left = width, top = height, right = 0, bottom = 0;

    bool place(f64 x, f64 y, bool normalized, u32& px, u32& py) {
        if (!width || !height || !(x >= 0 && y >= 0)) return false;
        if (normalized) {
            if (x > 1 || y > 1) return false;
            x *= width;
            y *= height;
        } else if (!(x < width && y < height)) return false;
        px = std::min(static_cast<u32>(x), width - 1);
        py = std::min(static_cast<u32>(y), height - 1);
        left = std::min(left, px);
        top = std::min(top, py);
        right = std::max(right, px + 1);
        bottom = std::max(bottom, py + 1);
        return true;
    }
};

} // namespace frame::editor

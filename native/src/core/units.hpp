#pragma once

#include "core/types.hpp"

#include <iterator>

namespace frame {

struct DisplayUnit {
    const char* suffix;
    f64 millimeters;
    constexpr f64 perMeter() const { return 1000.0 / millimeters; }
};

// HASH byte order. deploy_wasm projects the same table into the browser.
inline constexpr DisplayUnit kDisplayUnits[]{
    {"nm", 1e-6}, {"µm", 1e-3}, {"mm", 1}, {"cm", 10},
    {"dm", 100}, {"m", 1000}, {"km", 1e6}
};
inline constexpr u8 kMillimeters = 2;
constexpr bool validUnit(u32 code) { return code < std::size(kDisplayUnits); }
static_assert(kDisplayUnits[kMillimeters].millimeters == 1);

} // namespace frame

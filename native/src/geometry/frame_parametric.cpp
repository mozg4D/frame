#include "geometry/spline_primitives.hpp"
#include "geometry/frame_parametric.hpp"

#include "geometry/cad_generators.hpp"
#include "geometry/cage_resolver.hpp"
#include "geometry/spline_edit.hpp"
#include "geometry/spline_generators.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <unordered_map>
#include <vector>

namespace frame::parametric {

namespace {

constexpr f64 kTwoPi = 2.0 * kPiD;
constexpr f64 kKappa = 0.5522847498307936; // 4/3 * tan(pi/8)

inline f64 cleanZero(f64 v) {
    return (std::isfinite(v) && v != 0.0) ? v : 0.0;
}

inline f64 jsRound(f64 v) {
    return std::floor(v + 0.5);
}

inline std::string base36Id(char prefix, u32 n) {
    static constexpr char kDigits[] = "0123456789abcdefghijklmnopqrstuvwxyz";
    char buf[16];
    size_t pos = sizeof(buf);
    if (n == 0u) {
        buf[--pos] = '0';
    } else {
        while (n > 0u) {
            buf[--pos] = kDigits[n % 36u];
            n /= 36u;
        }
    }
    buf[--pos] = prefix;
    return std::string(buf + pos, sizeof(buf) - pos);
}

// =============================================================================
// Exact DIN / ISO / MISUMI / BRALO Hardware Tables (single source of truth!)
// Matches index.html & tests/hardware-reference.json bit-for-bit. Units: mm.
// =============================================================================

struct DinNutRegDim    { const char* key; f64 d, s, h; };
struct DinNutLockDim   { const char* key; f64 d, s, h, m; };
struct DinNutFlange    { const char* key; f64 d, s, h, flange, c; };
struct DinRivetNut     { const char* key; f64 d, body, L, head, K, hole; };
struct DinInsertNut    { const char* key; f64 d, body, flange, h; };
struct DinTSlotNut     { const char* key; f64 slot, d, w, l, h, h1, crown, bevel; };
struct DinTSwivelNut   { const char* key; f64 slot, d, w, l, h, h1; };

constexpr DinNutRegDim kDinNutRegular[] = {
    {"M2",   2.0,  4.0,  1.6}, {"M2.5", 2.5,  5.0,  2.0}, {"M3",   3.0,  5.5,  2.4},
    {"M4",   4.0,  7.0,  3.2}, {"M5",   5.0,  8.0,  4.0}, {"M6",   6.0, 10.0,  5.0},
    {"M8",   8.0, 13.0,  6.5}, {"M10", 10.0, 17.0,  8.0}, {"M12", 12.0, 19.0, 10.0},
    {"M16", 16.0, 24.0, 13.0}, {"M20", 20.0, 30.0, 16.0}, {"M24", 24.0, 36.0, 19.0},
};

constexpr DinNutLockDim kDinNutSelfLock[] = {
    {"M2.5", 2.5,  5.0,  3.8,  2.0}, {"M3",   3.0,  5.5,  4.0,  2.4},
    {"M4",   4.0,  7.0,  5.0,  2.9}, {"M5",   5.0,  8.0,  5.0,  3.2},
    {"M6",   6.0, 10.0,  6.0,  4.0}, {"M8",   8.0, 13.0,  8.0,  5.5},
    {"M10", 10.0, 17.0, 10.0,  6.5}, {"M12", 12.0, 19.0, 12.0,  8.0},
    {"M16", 16.0, 24.0, 16.0, 10.5}, {"M20", 20.0, 30.0, 20.0, 14.0},
    {"M24", 24.0, 36.0, 24.0, 15.0},
};

constexpr DinNutRegDim kDinNutHigh[] = {
    {"M4",   4.0,  7.0, 12.0}, {"M5",   5.0,  8.0, 15.0}, {"M6",   6.0, 10.0, 18.0},
    {"M8",   8.0, 13.0, 24.0}, {"M10", 10.0, 17.0, 30.0}, {"M12", 12.0, 19.0, 36.0},
    {"M16", 16.0, 24.0, 48.0}, {"M20", 20.0, 30.0, 60.0}, {"M24", 24.0, 36.0, 72.0},
};

constexpr DinNutFlange kDinNutFlange[] = {
    {"M3",   3.0,  5.5,  4.0,   8.0, 0.8}, {"M4",   4.0,  7.0,  4.65, 10.0, 0.9},
    {"M5",   5.0,  8.0,  5.0,  11.8, 1.0}, {"M6",   6.0, 10.0,  6.0,  14.2, 1.1},
    {"M8",   8.0, 13.0,  8.0,  17.9, 1.2}, {"M10", 10.0, 15.0, 10.0,  21.8, 1.5},
    {"M12", 12.0, 18.0, 12.0,  26.0, 1.8}, {"M16", 16.0, 24.0, 16.0,  34.5, 2.4},
    {"M20", 20.0, 30.0, 20.0,  42.8, 3.0},
};

constexpr DinRivetNut kDinRivetNut[] = {
    {"M3",   3.0,  4.90,  9.2,  8.0, 0.8,  5.1}, {"M4",   4.0,  5.90,  9.7,  9.0, 0.8,  6.1},
    {"M5",   5.0,  6.90, 12.0, 10.0, 1.0,  7.1}, {"M6",   6.0,  8.95, 14.5, 13.0, 1.5,  9.1},
    {"M8",   8.0, 10.95, 17.0, 16.0, 1.5, 11.1}, {"M10", 10.0, 12.95, 19.5, 19.0, 2.0, 13.1},
    {"M12", 12.0, 15.90, 25.0, 23.0, 2.0, 16.1},
};

constexpr DinRivetNut kDinRivetNutCsk[] = {
    {"M3",   3.0,  4.90,  9.5,  7.0, 1.1,  5.0}, {"M4",   4.0,  5.95, 11.0,  8.2, 1.4,  6.1},
    {"M5",   5.0,  6.95, 13.0,  9.6, 1.6,  7.1}, {"M6",   6.0,  8.95, 16.0, 11.7, 1.6,  9.1},
    {"M8",   8.0, 10.95, 18.5, 13.5, 1.6, 11.1}, {"M10", 10.0, 12.95, 22.0, 15.8, 1.6, 13.1},
    {"M12", 12.0, 15.90, 26.5, 19.0, 2.0, 16.0},
};

constexpr DinInsertNut kDinInsertNut[] = {
    {"M4",   4.0,  8.0,  8.0, 10.0}, {"M5",   5.0, 10.0, 10.0, 12.0},
    {"M6",   6.0, 12.0, 12.0, 12.0}, {"M8",   8.0, 14.0, 14.0, 15.0},
    {"M10", 10.0, 18.5, 18.5, 20.0},
};

constexpr DinTSlotNut kDinTSlot[] = {
    {"5/M3",   5.0, 3.0,  9.8, 10.0, 3.8, 0.8, 4.8, 1.2},
    {"5/M4",   5.0, 4.0,  9.8, 10.0, 3.8, 0.8, 4.8, 1.2},
    {"6/M3",   6.0, 3.0, 10.0, 10.0, 4.1, 0.8, 5.8, 1.5},
    {"6/M4",   6.0, 4.0, 10.0, 10.0, 4.1, 0.8, 5.8, 1.5},
    {"6/M5",   6.0, 5.0, 10.0, 10.0, 4.1, 0.8, 5.8, 1.5},
    {"8/M3",   8.0, 3.0, 15.0, 14.0, 6.3, 0.8, 7.8, 2.0},
    {"8/M4",   8.0, 4.0, 15.0, 14.0, 6.3, 0.8, 7.8, 2.0},
    {"8/M5",   8.0, 5.0, 15.0, 14.0, 6.3, 0.8, 7.8, 2.0},
    {"8/M6",   8.0, 6.0, 15.0, 14.0, 6.3, 0.8, 7.8, 2.0},
    {"10/M4", 10.0, 4.0, 19.0, 18.0, 8.5, 1.2, 9.8, 2.5},
    {"10/M5", 10.0, 5.0, 19.0, 18.0, 8.5, 1.2, 9.8, 2.5},
    {"10/M6", 10.0, 6.0, 19.0, 18.0, 8.5, 1.2, 9.8, 2.5},
    {"10/M8", 10.0, 8.0, 19.0, 18.0, 8.5, 1.2, 9.8, 2.5},
};

constexpr DinTSwivelNut kDinTSwivel[] = {
    {"6/M3", 6.0, 3.0,  8.5, 12.0, 3.0, 0.9},
    {"6/M4", 6.0, 4.0,  8.5, 12.0, 3.0, 0.9},
    {"6/M5", 6.0, 5.0,  8.5, 12.0, 3.0, 0.9},
    {"8/M5", 8.0, 5.0, 10.5, 16.0, 4.8, 1.0},
    {"8/M6", 8.0, 6.0, 10.5, 16.0, 4.8, 1.0},
    {"8/M8", 8.0, 8.0, 10.5, 16.0, 4.8, 1.0},
};

struct DinWasherDim     { const char* key; f64 id, od, t; };
struct DinWasherTooth   { const char* key; f64 id, od, t, e; u32 teeth; };
struct DinWasherSpring  { const char* key; f64 id, od, b, t, h; };

constexpr DinWasherDim kDinWasher125[] = {
    {"M2",    2.2,  5.0, 0.3}, {"M2.5",  2.7,  6.0, 0.5}, {"M3",    3.2,  7.0, 0.5},
    {"M4",    4.3,  9.0, 0.8}, {"M5",    5.3, 10.0, 1.0}, {"M6",    6.4, 12.0, 1.6},
    {"M7",    7.4, 14.0, 1.6},
    {"M8",    8.4, 16.0, 1.6}, {"M10",  10.5, 20.0, 2.0}, {"M12",  13.0, 24.0, 2.5},
    {"M16",  17.0, 30.0, 3.0}, {"M20",  21.0, 37.0, 3.0}, {"M24",  25.0, 44.0, 4.0},
};

constexpr DinWasherDim kDinWasher9021[] = {
    {"M2.5",  2.7,  8.0, 0.8}, {"M3",    3.2,  9.0, 0.8}, {"M4",    4.3, 12.0, 1.0},
    {"M5",    5.3, 15.0, 1.2}, {"M6",    6.4, 18.0, 1.6}, {"M8",    8.4, 24.0, 2.0},
    {"M10",  10.5, 30.0, 2.5}, {"M12",  13.0, 37.0, 3.0}, {"M16",  17.0, 50.0, 3.0},
    {"M20",  22.0, 60.0, 4.0},
};

constexpr DinWasherTooth kDinWasher6797J[] = {
    {"M2.5",  2.7,  5.5, 0.4, 0.8,  6}, {"M3",    3.2,  6.0, 0.4, 0.8,  6},
    {"M4",    4.3,  8.0, 0.5, 1.2,  8}, {"M5",    5.3, 10.0, 0.6, 1.2,  8},
    {"M6",    6.4, 11.0, 0.7, 1.4,  8}, {"M8",    8.4, 15.0, 0.8, 1.6,  8},
    {"M10",  10.5, 18.0, 0.9, 1.8,  9}, {"M12",  13.0, 20.5, 1.0, 2.0, 10},
    {"M16",  17.0, 26.0, 1.2, 2.4, 12}, {"M20",  21.0, 33.0, 1.4, 2.8, 12},
};

constexpr DinWasherSpring kDinWasher127A[] = {
    {"M2",    2.1,  4.4, 0.9, 0.5, 1.20}, {"M2.5",  2.6,  5.1, 1.0, 0.6, 1.45},
    {"M3",    3.1,  6.2, 1.3, 0.8, 2.00}, {"M4",    4.1,  7.6, 1.5, 0.9, 2.30},
    {"M5",    5.1,  9.2, 1.8, 1.2, 2.95}, {"M6",    6.1, 11.8, 2.5, 1.6, 3.90},
    {"M8",    8.1, 14.8, 3.0, 2.0, 5.00}, {"M10",  10.2, 18.1, 3.5, 2.2, 5.45},
    {"M12",  12.2, 21.1, 4.0, 2.5, 6.30}, {"M16",  16.2, 27.4, 5.0, 3.5, 8.50},
    {"M20",  20.2, 33.6, 6.0, 4.0, 9.60},
};

struct DinBoltRow { const char* key; f64 d, head, h, drive, depth, pitch; };

constexpr DinBoltRow kDinBolt912[] = {
    {"M2",    2.0,  3.8,  2.0,  1.5,  1.0, 0.40}, {"M2.5",  2.5,  4.5,  2.5,  2.0,  1.1, 0.45},
    {"M3",    3.0,  5.5,  3.0,  2.5,  1.3, 0.50}, {"M4",    4.0,  7.0,  4.0,  3.0,  2.0, 0.70},
    {"M5",    5.0,  8.5,  5.0,  4.0,  2.5, 0.80}, {"M6",    6.0, 10.0,  6.0,  5.0,  3.0, 1.00},
    {"M8",    8.0, 13.0,  8.0,  6.0,  4.0, 1.25}, {"M10",  10.0, 16.0, 10.0,  8.0,  5.0, 1.50},
    {"M12",  12.0, 18.0, 12.0, 10.0,  6.0, 1.75}, {"M16",  16.0, 24.0, 16.0, 14.0,  8.0, 2.00},
    {"M20",  20.0, 30.0, 20.0, 17.0, 10.0, 2.50},
};

constexpr DinBoltRow kDinBolt933[] = {
    {"M2",    2.0, 0.0,  1.4,  4.0, 0.0, 0.40}, {"M2.5",  2.5, 0.0,  1.7,  5.0, 0.0, 0.45},
    {"M3",    3.0, 0.0,  2.0,  5.5, 0.0, 0.50}, {"M4",    4.0, 0.0,  2.8,  7.0, 0.0, 0.70},
    {"M5",    5.0, 0.0,  3.5,  8.0, 0.0, 0.80}, {"M6",    6.0, 0.0,  4.0, 10.0, 0.0, 1.00},
    {"M8",    8.0, 0.0,  5.3, 13.0, 0.0, 1.25}, {"M10",  10.0, 0.0,  6.4, 17.0, 0.0, 1.50},
    {"M12",  12.0, 0.0,  7.5, 19.0, 0.0, 1.75}, {"M16",  16.0, 0.0, 10.0, 24.0, 0.0, 2.00},
    {"M20",  20.0, 0.0, 12.5, 30.0, 0.0, 2.50},
};

constexpr DinBoltRow kDinBolt6921[] = {
    {"M4",    4.0,  9.4,  4.4,  7.0, 0.8, 0.70}, {"M5",    5.0, 11.8,  5.4,  8.0, 1.0, 0.80},
    {"M6",    6.0, 14.2,  6.6, 10.0, 1.1, 1.00}, {"M8",    8.0, 18.0,  8.1, 13.0, 1.2, 1.25},
    {"M10",  10.0, 22.3,  9.2, 15.0, 1.5, 1.50}, {"M12",  12.0, 26.6, 11.5, 16.0, 1.8, 1.75},
    {"M16",  16.0, 35.0, 14.4, 21.0, 2.4, 2.00},
};

constexpr DinBoltRow kDinBolt7991[] = {
    {"M2",    2.0,  4.0, 1.2,  1.3, 0.6, 0.40}, {"M2.5",  2.5,  5.0, 1.5,  1.5, 1.0, 0.45},
    {"M3",    3.0,  6.0, 1.7,  2.0, 1.2, 0.50}, {"M4",    4.0,  8.0, 2.3,  2.5, 1.8, 0.70},
    {"M5",    5.0, 10.0, 2.8,  3.0, 2.3, 0.80}, {"M6",    6.0, 12.0, 3.3,  4.0, 2.5, 1.00},
    {"M8",    8.0, 16.0, 4.4,  5.0, 3.5, 1.25}, {"M10",  10.0, 20.0, 5.5,  6.0, 4.4, 1.50},
    {"M12",  12.0, 24.0, 6.5,  8.0, 4.6, 1.75}, {"M16",  16.0, 30.0, 7.5, 10.0, 5.3, 2.00},
};

constexpr DinBoltRow kIsoBolt7380[] = {
    {"M2",    2.0,  3.5, 1.30, 1.3, 0.60, 0.40}, {"M2.5",  2.5,  4.5, 1.50, 1.5, 0.80, 0.45},
    {"M3",    3.0,  5.7, 1.65, 2.0, 1.04, 0.50}, {"M4",    4.0,  7.6, 2.20, 2.5, 1.30, 0.70},
    {"M5",    5.0,  9.5, 2.75, 3.0, 1.56, 0.80}, {"M6",    6.0, 10.5, 3.30, 4.0, 2.08, 1.00},
    {"M8",    8.0, 14.0, 4.40, 5.0, 2.60, 1.25}, {"M10",  10.0, 17.5, 5.50, 6.0, 3.12, 1.50},
    {"M12",  12.0, 21.0, 6.60, 8.0, 4.16, 1.75},
};

constexpr DinBoltRow kDinBolt7985[] = {
    {"M2",    2.0,  4.0, 1.6,  2.3, 1.20, 0.40}, {"M2.5",  2.5,  5.0, 2.0,  2.7, 1.50, 0.45},
    {"M3",    3.0,  6.0, 2.4,  3.1, 1.85, 0.50}, {"M4",    4.0,  8.0, 3.1,  4.6, 2.29, 0.70},
    {"M5",    5.0, 10.0, 3.8,  5.3, 3.02, 0.80}, {"M6",    6.0, 12.0, 4.6,  6.8, 3.28, 1.00},
    {"M8",    8.0, 16.0, 6.0,  9.0, 4.43, 1.25}, {"M10",  10.0, 20.0, 7.5, 10.2, 5.63, 1.50},
};

constexpr DinBoltRow kDinBolt965[] = {
    {"M2",    2.0,  3.8, 1.20, 2.2, 1.00, 0.40}, {"M2.5",  2.5,  4.7, 1.50, 2.5, 1.30, 0.45},
    {"M3",    3.0,  5.6, 1.65, 2.9, 1.60, 0.50}, {"M4",    4.0,  7.5, 2.20, 4.4, 2.15, 0.70},
    {"M5",    5.0,  9.2, 2.50, 4.6, 2.35, 0.80}, {"M6",    6.0, 11.0, 3.00, 6.6, 3.05, 1.00},
    {"M8",    8.0, 14.5, 4.00, 8.7, 4.15, 1.25}, {"M10",  10.0, 18.0, 5.00, 9.6, 5.05, 1.50},
};

// Washer-head wood screws. Nominal shank envelope only, no pitch specification.
// Head dimensions from Art. 9250, drive choices and length series in tests/hardware-*-reference.json.
constexpr DinBoltRow kWoodTX[] = {
    {"D3", 3, 9, 2.2, 2.8, 1.2, 0},  // TX10
    {"D4", 4, 12, 3, 3.95, 1.6, 0},  // TX20
    {"D4.5", 4.5, 13, 3.2, 4.5, 1.9, 0},  // TX25
    {"D5", 5, 14, 3.5, 4.5, 2, 0},  // TX25
    {"D6", 6, 15, 3.8, 5.6, 2.4, 0},  // TX30
    {"D8", 8, 20, 4.6, 6.75, 2.8, 0},  // TX40
    {"D10", 10, 25, 5, 6.75, 3.2, 0},  // TX40
};

// Hex socket furniture connectors. L includes the head. Nominal 90 degree
// bearing cone with a 0.1 mm rim. Dimensions and trade lengths are recorded
// separately in the two hardware-reference fixtures.
constexpr DinBoltRow kConfirmat[] = {
    {"D4.8", 4.8,  7.3, 1.35, 3.0, 2.2, 2.4},
    {"D5",   5.0,  7.3, 1.25, 3.0, 2.2, 2.4},
    {"D6",   6.0, 10.0, 2.10, 4.0, 3.0, 2.4},
    {"D6.2", 6.2, 10.0, 2.00, 4.0, 3.0, 2.4},
    {"D6.3", 6.3, 10.0, 1.95, 4.0, 3.0, 2.4},
    {"D6.4", 6.4, 10.0, 1.90, 4.0, 3.0, 2.4},
    {"D7",   7.0, 10.0, 1.60, 4.0, 3.0, 3.0},
};

constexpr DinBoltRow kDinBolt7982[] = {
    {"ST2.2", 2.2,  4.3, 1.3, 2.4, 1.10, 0.8}, {"ST2.9", 2.9,  5.5, 1.7, 3.0, 1.40, 1.1},
    {"ST3.5", 3.5,  6.8, 2.1, 4.2, 1.80, 1.3}, {"ST4.2", 4.2,  8.1, 2.5, 4.7, 2.35, 1.4},
    {"ST4.8", 4.8,  9.5, 3.0, 5.1, 2.60, 1.6}, {"ST5.5", 5.5, 10.8, 3.4, 6.8, 3.24, 1.8},
    {"ST6.3", 6.3, 12.4, 3.8, 7.1, 3.62, 1.8},
};

template <typename Table>
const auto& lookupDinRow(const Table& table, std::string_view key, std::string_view fallbackKey = {}) {
    for (const auto& row : table) {
        if (key == row.key) return row;
    }
    if (!fallbackKey.empty()) {
        for (const auto& row : table) {
            if (fallbackKey == row.key) return row;
        }
    }
    return table[0];
}

std::string_view canonicalNutKind(std::string_view raw) {
    if (raw == "rivet" || raw == "rivet nut")             return "rivet";
    if (raw == "rivet_csk" || raw == "rivet nut CSK")     return "rivet_csk";
    if (raw == "tslide" || raw == "T-slot slide")         return "tslide";
    if (raw == "tswivel" || raw == "T-slot swivel")       return "tswivel";
    if (raw == "insert")                                  return "insert";
    if (raw == "flange")                                  return "flange";
    if (raw == "nyloc" || raw == "self-locking")          return "nyloc";
    if (raw == "high")                                    return "high";
    return "hex";
}

std::string_view canonicalWasherStd(std::string_view raw) {
    if (raw == "DIN9021"  || raw == "DIN 9021")  return "DIN9021";
    if (raw == "DIN6797J" || raw == "DIN 6797J") return "DIN6797J";
    if (raw == "DIN127A"  || raw == "DIN 127A")  return "DIN127A";
    return "DIN125";
}

std::string_view canonicalBoltLabel(std::string_view raw) {
    if (raw == "ISO7380" || raw == "DIN7380" || raw == "ISO 7380-1")    return "ISO 7380-1";
    if (raw == "DIN7985" || raw == "DIN 7985 H")                        return "DIN 7985 H";
    if (raw == "DIN6921" || raw == "DIN 6921")                          return "DIN 6921";
    if (raw == "DIN933"  || raw == "DIN 933")                           return "DIN 933";
    if (raw == "DIN965"  || raw == "DIN 965 H")                         return "DIN 965 H";
    if (raw == "DIN7991" || raw == "DIN 7991")                          return "DIN 7991";
    if (raw == "Confirmat") return "Confirmat";
    if (raw == "WoodTX" || raw == "Wood TX flange") return "Wood TX flange";
    if (raw == "DIN7982" || raw == "DIN 7982 C-H")                      return "DIN 7982 C-H";
    return "DIN 912";
}

// =============================================================================
// Unified Cubic Bezier Parametric Solid Cage Builder (1:1 port of index.html Ze)
// =============================================================================

struct Profile2D {
    std::vector<Vec2d> points;
    std::vector<std::array<Vec2d, 2>> handles;
    bool soft = false;
};

struct RingSpec2D {
    f64 y = 0.0;
    Profile2D desc;
};

struct SolidCageBuilder {
    SplineCageData cage;

    explicit SolidCageBuilder(f64 approxAngle) {
        cage.version = 2;
        cage.nextId = 1u;
        cage.approxAngle = approxAngle;
    }

    u32 addV(Vec3d p) {
        const u32 num = cage.nextId++;
        const u32 idx = static_cast<u32>(cage.vertices.size());
        cage.vertices.push_back({base36Id('v', num), {cleanZero(p.x), cleanZero(p.y), cleanZero(p.z)}});
        return idx;
    }

    u32 addSeq(bool closed) {
        const u32 num = cage.nextId++;
        const u32 idx = static_cast<u32>(cage.sequences.size());
        SplineSequence seq{};
        seq.id = base36Id('q', num);
        seq.closed = closed;
        seq.first = kInvalidU32;
        cage.sequences.push_back(std::move(seq));
        return idx;
    }

    u32 addSeg(u32 seqIdx, u32 a, u32 b, Vec3d ha = {}, Vec3d hb = {}, bool soft = false) {
        const u32 num = cage.nextId++;
        const u32 idx = static_cast<u32>(cage.segments.size());
        auto& seq = cage.sequences[seqIdx];
        SplineSegment seg{};
        seg.id = base36Id('s', num);
        seg.a = a;
        seg.b = b;
        seg.ha = {cleanZero(ha.x), cleanZero(ha.y), cleanZero(ha.z)};
        seg.hb = {cleanZero(hb.x), cleanZero(hb.y), cleanZero(hb.z)};
        seg.sequence = seq.id;
        if (soft) {
            seg.hasSoft = true;
            seg.soft = true;
        }
        seq.segments.push_back(idx);
        if (seq.first == kInvalidU32) seq.first = a;
        cage.segments.push_back(std::move(seg));
        return idx;
    }

    // Matches index.html Ve(e, t, n)
    void addBar(u32 a, u32 b) {
        addSeg(addSeq(false), a, b, {}, {}, false);
    }

    // Matches index.html Ce(e, t, n)
    void connectRings(const std::vector<u32>& r0, const std::vector<u32>& r1) {
        const size_t n = std::min(r0.size(), r1.size());
        for (size_t i = 0; i < n; ++i) addBar(r0[i], r1[i]);
    }

    // Matches index.html Te(e, t, n)
    std::vector<u32> addRing(const Profile2D& prof, f64 y) {
        const u32 seq = addSeq(true);
        const size_t n = prof.points.size();
        std::vector<u32> verts(n);
        for (size_t i = 0; i < n; ++i) verts[i] = addV({prof.points[i].x, y, prof.points[i].y});
        for (size_t i = 0; i < n; ++i) {
            Vec3d ha{}, hb{};
            if (i < prof.handles.size()) {
                ha = {prof.handles[i][0].x, 0.0, prof.handles[i][0].y};
                hb = {prof.handles[i][1].x, 0.0, prof.handles[i][1].y};
            }
            addSeg(seq, verts[i], verts[(i + 1u) % n], ha, hb, prof.soft);
        }
        return verts;
    }

    // Matches index.html Ne(e, t=4, n=false)
    static Profile2D makeCircleProfile(f64 r, int count = 4, bool rev = false) {
        r = std::max(0.0, std::isfinite(r) ? r : 0.0);
        count = std::max(3, count);
        const f64 dir = rev ? -1.0 : 1.0;
        const f64 step = dir * kTwoPi / static_cast<f64>(count);
        const f64 h = (4.0 / 3.0) * std::tan(std::abs(step) * 0.25) * r;
        Profile2D out;
        out.points.reserve(static_cast<size_t>(count));
        out.handles.reserve(static_cast<size_t>(count));
        out.soft = true;
        for (int i = 0; i < count; ++i) {
            const f64 a0 = static_cast<f64>(i) * step;
            const f64 a1 = static_cast<f64>(i + 1) * step;
            out.points.push_back({std::cos(a0) * r, std::sin(a0) * r});
            out.handles.push_back({
                Vec2d{-std::sin(a0) * h * dir,  std::cos(a0) * h * dir},
                Vec2d{ std::sin(a1) * h * dir, -std::cos(a1) * h * dir},
            });
        }
        return out;
    }

    // Matches index.html Oe(e, t=false)
    static Profile2D makePolyProfile(std::vector<Vec2d> pts, bool rev = false) {
        if (rev) std::reverse(pts.begin(), pts.end());
        Profile2D out;
        out.points = std::move(pts);
        out.soft = false;
        return out;
    }

    // Matches index.html Pe(e, t=6)
    static Profile2D makeHexProfile(f64 acrossFlats, int sides = 6) {
        const f64 rad = std::max(0.0, std::isfinite(acrossFlats) ? acrossFlats : 0.0) / std::sqrt(3.0);
        std::vector<Vec2d> pts;
        pts.reserve(static_cast<size_t>(sides));
        for (int i = 0; i < sides; ++i) {
            const f64 a = kTwoPi * static_cast<f64>(i) / static_cast<f64>(sides);
            pts.push_back({std::cos(a) * rad, std::sin(a) * rad});
        }
        return makePolyProfile(std::move(pts), false);
    }

    // Six alternating pairs of tangent circular arcs. Split at the radial extrema.
    static Profile2D makeTxProfile(f64 diameter) {
        Profile2D out;
        out.soft = true;
        const f64 step = kTwoPi / 12.0;
        const f64 R = diameter * 0.5, r = 0.1 * R, a = R - r, b = 0.72 * R;
        const f64 fillet = (a*a + b*b - 2*a*b*std::cos(step) - r*r)
                         / (2 * (r + a*std::cos(step) - b));
        auto polar = [step](f64 radius, int n) {
            return Vec2d{radius * std::cos(step*n), radius * std::sin(step*n)};
        };
        auto arc = [&](Vec2d start, Vec2d end, Vec2d center) {
            const f64 x = start.x - center.x, y = start.y - center.y;
            const f64 u = end.x - center.x, v = end.y - center.y;
            const f64 k = (4.0 / 3.0) * std::tan(0.25 * std::atan2(x*v-y*u, x*u+y*v));
            out.points.push_back(start);
            out.handles.push_back({Vec2d{-k*y, k*x}, Vec2d{k*v, -k*u}});
        };
        for (int n = 0; n < 12; ++n) {
            const int peak = n + n % 2, valley = n + 1 - n % 2;
            const Vec2d c = polar(a, peak), d = polar(b + fillet, valley);
            const f64 t = r / (r + fillet);
            const Vec2d join{c.x + t*(d.x-c.x), c.y + t*(d.y-c.y)};
            const Vec2d top = polar(R, peak), bottom = polar(b, valley);
            if (n % 2) {
                arc(bottom, join, d);
                arc(join, top, c);
            } else {
                arc(top, join, c);
                arc(join, bottom, d);
            }
        }
        return out;
    }

    // Matches index.html xe(e, t=1)
    static Profile2D makePhillipsProfile(f64 drv, f64 scale = 1.0) {
        const f64 n = 0.5 * drv * scale;
        const f64 r = 0.115 * drv * scale;
        return makePolyProfile({
            { n,  r}, { r,  r}, { r,  n}, {-r,  n}, {-r,  r}, {-n,  r},
            {-n, -r}, {-r, -r}, {-r, -n}, { r, -n}, { r, -r}, { n, -r}
        }, true);
    }

    // Matches index.html Re(e, t, n=false)
    static Profile2D makeRectProfile(f64 l, f64 w, bool chamfered = false) {
        const f64 r = 0.5 * std::max(0.0, std::isfinite(l) ? l : 0.0);
        const f64 s = 0.5 * std::max(0.0, std::isfinite(w) ? w : 0.0);
        if (chamfered) {
            const f64 c = std::min(0.28 * r, 0.48 * s);
            return makePolyProfile({
                {r, 0.0}, {r - c, s}, {0.0, s}, {-r + c, s},
                {-r, 0.0}, {-r + c, -s}, {0.0, -s}, {r - c, -s}
            }, false);
        }
        return makePolyProfile({{r, s}, {-r, s}, {-r, -s}, {r, -s}}, false);
    }

    // Matches index.html De(rings, boreBottom, boreTop, approx)
    static SplineCageData buildLoftedStack(const std::vector<RingSpec2D>& rings,
                                           const Profile2D* boreBottom,
                                           const Profile2D* boreTop,
                                           f64 approx) {
        SolidCageBuilder b(approx);
        if (rings.empty()) return std::move(b.cage);
        std::vector<std::vector<u32>> ringVerts;
        ringVerts.reserve(rings.size());
        for (const auto& rg : rings) ringVerts.push_back(b.addRing(rg.desc, rg.y));
        for (size_t i = 0; i + 1u < ringVerts.size(); ++i) {
            if (std::abs(rings[i + 1u].y - rings[i].y) > 1e-10) {
                b.connectRings(ringVerts[i], ringVerts[i + 1u]);
            }
        }
        Profile2D defaultBore;
        const Profile2D* b0 = boreBottom;
        if (!b0) {
            defaultBore = makeCircleProfile(0.0, 4, true);
            b0 = &defaultBore;
        }
        const Profile2D* b1 = boreTop ? boreTop : b0;
        if (!b0->points.empty()) {
            const auto vb = b.addRing(*b0, rings.front().y);
            const auto vt = b.addRing(*b1, rings.back().y);
            b.connectRings(vb, vt);
        }
        return std::move(b.cage);
    }

    // Matches index.html Be(outerProf, boreD, height, approx)
    static SplineCageData buildPrismWithBore(const Profile2D& outerProf, f64 boreD, f64 height, f64 approx) {
        const f64 h = std::max(0.0, std::isfinite(height) ? height : 0.0);
        const Profile2D bore = makeCircleProfile(0.5 * std::max(0.0, std::isfinite(boreD) ? boreD : 0.0), 4, true);
        return buildLoftedStack({{0.0, outerProf}, {h, outerProf}}, &bore, &bore, approx);
    }

    // Matches index.html me(rOut, rIn, height, approx)
    static SplineCageData buildAnnularCylinder(f64 rOut, f64 rIn, f64 height, f64 approx) {
        rOut = std::max(0.0, std::isfinite(rOut) ? rOut : 0.0);
        rIn  = std::min(rOut, std::max(0.0, std::isfinite(rIn) ? rIn : 0.0));
        const f64 halfH = 0.5 * std::max(0.0, std::isfinite(height) ? height : 0.0);
        const bool hasInner = rIn > std::max(1e-7, 1e-9 * rOut);

        SolidCageBuilder b(approx);
        auto makeBottomRing = [&](f64 rad, bool rev) -> std::vector<u32> {
            const u32 seq = b.addSeq(true);
            const f64 dir = rev ? -1.0 : 1.0;
            const f64 k = kKappa * rad;
            std::vector<u32> ids(4);
            for (int i = 0; i < 4; ++i) {
                const f64 ang = dir * static_cast<f64>(i) * (kPiD * 0.5);
                ids[i] = b.addV({std::cos(ang) * rad, -halfH, std::sin(ang) * rad});
            }
            for (int i = 0; i < 4; ++i) {
                const f64 a0 = dir * static_cast<f64>(i) * (kPiD * 0.5);
                const f64 a1 = dir * static_cast<f64>(i + 1) * (kPiD * 0.5);
                const Vec3d ha{-std::sin(a0) * k * dir, 0.0,  std::cos(a0) * k * dir};
                const Vec3d hb{ std::sin(a1) * k * dir, 0.0, -std::cos(a1) * k * dir};
                b.addSeg(seq, ids[i], ids[(i + 1) & 3], ha, hb, true);
            }
            return ids;
        };

        const std::vector<u32> u = makeBottomRing(rOut, false);
        const std::vector<u32> d = hasInner ? makeBottomRing(rIn, true) : std::vector<u32>{};
        const size_t botVertCount = b.cage.vertices.size();
        const size_t botSeqCount  = b.cage.sequences.size();
        std::vector<u32> topOf(botVertCount);
        for (size_t i = 0; i < botVertCount; ++i) {
            const Vec3d p = b.cage.vertices[i].pos;
            topOf[i] = b.addV({p.x, halfH, p.z});
        }
        for (size_t qi = 0; qi < botSeqCount; ++qi) {
            const bool closed = b.cage.sequences[qi].closed;
            const std::vector<u32> segList = b.cage.sequences[qi].segments;
            const u32 topSeq = b.addSeq(closed);
            for (u32 si : segList) {
                const SplineSegment src = b.cage.segments[si];
                b.addSeg(topSeq, topOf[src.a], topOf[src.b], src.ha, src.hb, src.hasSoft && src.soft);
            }
        }
        for (size_t i = 0; i < botVertCount; ++i) {
            b.addBar(static_cast<u32>(i), topOf[i]);
        }
        if (hasInner && rOut - rIn > std::max(1e-7, 1e-9 * rOut)) {
            for (int k = 0; k < 4; ++k) {
                const u32 m = d[(4 - k) & 3];
                b.addBar(u[k], m);
                b.addBar(topOf[u[k]], topOf[m]);
            }
        }
        return std::move(b.cage);
    }

    // Matches index.html Sphere weld helper (lines 5004-5043)
    void weldCoincidentVertices() {
        f64 maxCoord = 1.0;
        for (const auto& v : cage.vertices) {
            maxCoord = std::max({maxCoord, std::abs(v.pos.x), std::abs(v.pos.y), std::abs(v.pos.z)});
        }
        const f64 tol = std::max(1e-8, 1e-9 * maxCoord);
        const size_t nV = cage.vertices.size();
        std::vector<u32> remap(nV);
        std::vector<SplineVertex> kept;
        kept.reserve(nV);
        for (size_t i = 0; i < nV; ++i) {
            u32 found = kInvalidU32;
            for (size_t j = 0; j < kept.size(); ++j) {
                if (length(kept[j].pos - cage.vertices[i].pos) <= tol) {
                    found = static_cast<u32>(j);
                    break;
                }
            }
            if (found != kInvalidU32) {
                remap[i] = found;
            } else {
                remap[i] = static_cast<u32>(kept.size());
                kept.push_back(cage.vertices[i]);
            }
        }
        if (kept.size() == nV) return;
        cage.vertices = std::move(kept);
        for (auto& seg : cage.segments) {
            seg.a = remap[seg.a];
            seg.b = remap[seg.b];
        }
        for (auto& seq : cage.sequences) {
            if (seq.first != kInvalidU32 && seq.first < nV) seq.first = remap[seq.first];
        }
    }
};

// Matches index.html ye(e) screw parameter normalization
void normalizeBoltParamsMm(std::string_view& boltLabel, std::string& sizeStr, f64& lenMm) {
    boltLabel = canonicalBoltLabel(boltLabel);
    const auto sizes = hardwareSizesForType(SplineShapeType::Bolt, boltLabel);
    if (!sizes.empty() && std::find(sizes.begin(), sizes.end(), sizeStr) == sizes.end()) {
        if (std::find(sizes.begin(), sizes.end(), "M6") != sizes.end()) sizeStr = "M6";
        else sizeStr = sizes.front();
    }
    const auto lens = boltLengthsMmForTypeSize(boltLabel, sizeStr);
    if (!lens.empty()) {
        const f64 raw = (std::isfinite(lenMm) && lenMm != 0.0) ? lenMm : 20.0;
        bool exact = false;
        for (f64 l : lens) {
            if (l == lenMm) { exact = true; break; }
        }
        if (!exact) {
            f64 best = lens.front();
            f64 bestDiff = std::abs(best - raw);
            for (f64 l : lens) {
                const f64 diff = std::abs(l - raw);
                if (diff < bestDiff) { bestDiff = diff; best = l; }
            }
            lenMm = best;
        }
    }
}

} // namespace

f64 parseMetricDiameterMm(std::string_view sizeStr, f64 fallbackMm) {
    if (sizeStr.empty()) return fallbackMm;
    size_t start = 0;
    if (const size_t slash = sizeStr.find('/'); slash != std::string_view::npos) {
        start = slash + 1u;
    }
    for (size_t k = start; k < sizeStr.size(); ++k) {
        if (sizeStr[k] == 'M' || sizeStr[k] == 'm') { start = k + 1u; break; }
    }
    size_t i = start;
    while (i < sizeStr.size() && !std::isdigit(static_cast<unsigned char>(sizeStr[i])) && sizeStr[i] != '.') ++i;
    if (i >= sizeStr.size()) return fallbackMm;
    const f64 v = std::atof(std::string(sizeStr.substr(i)).c_str());
    return (std::isfinite(v) && v > 0.5 && v <= 120.0) ? v : fallbackMm;
}

bool isParamSolidType(SplineShapeType t) {
    switch (t) {
    case SplineShapeType::Cube:
    case SplineShapeType::Cylinder:
    case SplineShapeType::Tube:
    case SplineShapeType::Sphere:
    case SplineShapeType::Capsule:
    case SplineShapeType::Nut:
    case SplineShapeType::Washer:
    case SplineShapeType::Bolt:
        return true;
    default:
        return false;
    }
}

bool isParamSplineType(SplineShapeType t) {
    switch (t) {
    case SplineShapeType::Square:
    case SplineShapeType::Circle:
    case SplineShapeType::Polyhedron:
    case SplineShapeType::Text:
    case SplineShapeType::Helix:
    case SplineShapeType::Gear:
    case SplineShapeType::Pulley:
        return true;
    default:
        return false;
    }
}

bool buildParamSolidCageUnified(const ParamSolidDesc& desc,
                                SplineCageData& outCage,
                                spline_generators::GeneratedCellPlan* outResolved,
                                bool applyAuthoredOriginOffset,
                                bool populateSourceCells) {
    outCage = SplineCageData{};
    if (outResolved) *outResolved = spline_generators::GeneratedCellPlan{};

    const f64 scToMm = (std::isfinite(desc.unitScale) && desc.unitScale > 1e-12) ? (1.0 / desc.unitScale) : 1000.0;
    const f64 rawApprox = (std::isfinite(desc.approxAngleDeg) && desc.approxAngleDeg > 0.0)
                              ? desc.approxAngleDeg : 10.0;
    const f64 approx = (desc.shape == SplineShapeType::Cube)
                           ? 10.0
                           : std::clamp(jsRound(rawApprox), 1.0, 180.0);

    if (!std::isfinite(desc.unitScale)) return false;
    const f64 sxMm   = std::max(0.0, desc.exactSizeX.resolve(desc.sizeX, scToMm));
    const f64 syMm   = std::max(0.0, desc.exactSizeY.resolve(desc.sizeY, scToMm));
    const f64 szMm   = std::max(0.0, desc.exactSizeZ.resolve(desc.sizeZ, scToMm));
    const f64 diamMm = std::max(0.0, desc.exactDiameter.resolve(desc.diameter, scToMm));
    const f64 odMm   = std::max(0.0, desc.exactOuterDiameter.resolve(desc.outerDiameter, scToMm));
    const f64 idMm   = std::max(0.0, desc.exactInnerDiameter.resolve(desc.innerDiameter, scToMm));
    const f64 hMm    = std::max(0.0, desc.exactHeight.resolve(desc.height, scToMm));
    const f64 totHMm = std::max(0.0, desc.exactTotalHeight.resolve(desc.totalHeight, scToMm));
    f64 boltLenMm    = desc.exactBoltLength.resolve(desc.boltLength, scToMm);
    if (!std::isfinite(sxMm) || !std::isfinite(syMm) || !std::isfinite(szMm) ||
        !std::isfinite(diamMm) || !std::isfinite(odMm) || !std::isfinite(idMm) ||
        !std::isfinite(hMm) || !std::isfinite(totHMm) || !std::isfinite(boltLenMm)) {
        return false;
    }

    spline_generators::GeneratedCellPlan localResolved{};
    bool ok = true;

    switch (desc.shape) {
    case SplineShapeType::Cube: {
        SolidCageBuilder b(5.0);
        std::map<std::string, u32> verts;
        for (int nx : {-1, 1}) {
            for (int ny : {-1, 1}) {
                for (int nz : {-1, 1}) {
                    const std::string key = std::to_string(nx) + "," + std::to_string(ny) + "," + std::to_string(nz);
                    verts[key] = b.addV({500.0 * nx, 500.0 * ny, 500.0 * nz});
                }
            }
        }
        std::map<std::string, u32> edgeMap;
        auto ensureEdge = [&](const std::string& a, const std::string& c) {
            const std::string key = (a < c) ? (a + "|" + c) : (c + "|" + a);
            if (edgeMap.find(key) != edgeMap.end()) return;
            const u32 seq = b.addSeq(false);
            const u32 sid = b.addSeg(seq, verts[a], verts[c], {}, {}, false);
            edgeMap[key] = sid;
        };
        static const char* const kFaces[6][4] = {
            {"-1,-1,-1", "1,-1,-1", "1,1,-1", "-1,1,-1"},
            {"-1,-1,1", "-1,1,1", "1,1,1", "1,-1,1"},
            {"-1,-1,-1", "-1,-1,1", "1,-1,1", "1,-1,-1"},
            {"-1,1,-1", "1,1,-1", "1,1,1", "-1,1,1"},
            {"-1,-1,-1", "-1,1,-1", "-1,1,1", "-1,-1,1"},
            {"1,-1,-1", "1,-1,1", "1,1,1", "1,1,-1"},
        };
        for (int f = 0; f < 6; ++f) {
            for (int i = 0; i < 4; ++i) ensureEdge(kFaces[f][i], kFaces[f][(i + 1) & 3]);
        }
        const f64 scX = sxMm / 1000.0;
        const f64 scY = syMm / 1000.0;
        const f64 scZ = szMm / 1000.0;
        for (auto& v : b.cage.vertices) {
            v.pos.x *= scX;
            v.pos.y *= scY;
            v.pos.z *= scZ;
        }
        for (auto& s : b.cage.segments) {
            s.ha.x *= scX; s.ha.y *= scY; s.ha.z *= scZ;
            s.hb.x *= scX; s.hb.y *= scY; s.hb.z *= scZ;
        }
        outCage = std::move(b.cage);
        break;
    }

    case SplineShapeType::Sphere: {
        const f64 r = 0.5 * diamMm;
        SolidCageBuilder b(approx);
        auto addGreatCircle = [&](Vec3d axA, Vec3d axB) {
            const u32 seq = b.addSeq(true);
            const f64 k = kKappa * r;
            u32 ids[4]{};
            Vec3d tang[4]{};
            for (int i = 0; i < 4; ++i) {
                const f64 ang = static_cast<f64>(i) * (kPiD * 0.5);
                const f64 ca = std::cos(ang), sa = std::sin(ang);
                ids[i] = b.addV(axA * (r * ca) + axB * (r * sa));
                tang[i] = axA * (-k * sa) + axB * (k * ca);
            }
            for (int i = 0; i < 4; ++i) {
                const int j = (i + 1) & 3;
                b.addSeg(seq, ids[i], ids[j], tang[i], tang[j] * -1.0, true);
            }
        };
        addGreatCircle({1.0, 0.0, 0.0}, {0.0, 1.0, 0.0});
        addGreatCircle({1.0, 0.0, 0.0}, {0.0, 0.0, 1.0});
        addGreatCircle({0.0, 1.0, 0.0}, {0.0, 0.0, 1.0});
        b.weldCoincidentVertices();
        outCage = std::move(b.cage);
        break;
    }

    case SplineShapeType::Cylinder: {
        outCage = SolidCageBuilder::buildAnnularCylinder(0.5 * diamMm, 0.0, hMm, approx);
        break;
    }

    case SplineShapeType::Tube: {
        const f64 rOut = 0.5 * odMm;
        const f64 rIn = std::min(rOut, 0.5 * idMm);
        outCage = SolidCageBuilder::buildAnnularCylinder(rOut, rIn, hMm, approx);
        break;
    }

    case SplineShapeType::Capsule: {
        const f64 r = 0.5 * diamMm;
        const f64 cylH = std::max(0.0, hMm);
        const f64 totalH = std::max(cylH, totHMm);
        const f64 capH = std::max(0.0, 0.5 * (totalH - cylH));
        if (capH <= std::max(1e-9, 1e-9 * r)) {
            outCage = SolidCageBuilder::buildAnnularCylinder(r, 0.0, cylH, approx);
        } else {
            SolidCageBuilder prof(approx);
            const u32 seq = prof.addSeq(false);
            const u32 vBot = prof.addV({0.0, -0.5 * totalH, 0.0});
            const u32 vTop = prof.addV({0.0,  0.5 * totalH, 0.0});
            if (cylH <= std::max(1e-9, 1e-9 * r)) {
                const u32 vEq = prof.addV({r, 0.0, 0.0});
                prof.addSeg(seq, vBot, vEq, {r * kKappa, 0.0, 0.0}, {0.0, -capH * kKappa, 0.0}, true);
                prof.addSeg(seq, vEq, vTop, {0.0, capH * kKappa, 0.0}, {r * kKappa, 0.0, 0.0}, true);
            } else {
                const u32 vLow  = prof.addV({r, -0.5 * cylH, 0.0});
                const u32 vHigh = prof.addV({r,  0.5 * cylH, 0.0});
                prof.addSeg(seq, vBot,  vLow,  {r * kKappa, 0.0, 0.0}, {0.0, -capH * kKappa, 0.0}, true);
                prof.addSeg(seq, vLow,  vHigh, {0.0, cylH / 3.0, 0.0}, {0.0, -cylH / 3.0, 0.0}, true);
                prof.addSeg(seq, vHigh, vTop,  {0.0, capH * kKappa, 0.0}, {r * kKappa, 0.0, 0.0}, true);
            }
            spline_generators::GeneratorParams gp{};
            gp.kind = spline_generators::GeneratorKind::Lathe;
            gp.lathe.angleDeg = 360.0;
            spline_generators::GeneratorOutput genOut{};
            const SplineCageData profCage = std::move(prof.cage);
            if (!spline_generators::generateSplineCage(gp, std::span<const SplineCageData>(&profCage, 1u), genOut, nullptr)) {
                return false;
            }
            outCage = std::move(genOut.cage);
            localResolved = std::move(genOut.resolved);
        }
        break;
    }

    case SplineShapeType::Nut: {
        const std::string_view kind = canonicalNutKind(desc.hardwareType);
        const std::string_view sz = desc.hardwareSize.empty() ? std::string_view("M6") : std::string_view(desc.hardwareSize);
        if (kind == "rivet" || kind == "rivet_csk") {
            const bool isCsk = (kind == "rivet_csk");
            const auto& dim = isCsk ? lookupDinRow(kDinRivetNutCsk, sz, "M6") : lookupDinRow(kDinRivetNut, sz, "M6");
            const Profile2D oBody = SolidCageBuilder::makeCircleProfile(dim.body * 0.5, 4, false);
            const Profile2D oHead = SolidCageBuilder::makeCircleProfile(dim.head * 0.5, 4, false);
            const Profile2D bore  = SolidCageBuilder::makeCircleProfile(dim.d * 0.5, 4, true);
            const f64 c = isCsk ? dim.L : (dim.L + dim.K);
            const f64 u = c - dim.K;
            outCage = SolidCageBuilder::buildLoftedStack({
                {0.0, oBody},
                {u, oBody},
                {isCsk ? (u + (dim.head - dim.body) * 0.5) : u, oHead},
                {c, oHead},
            }, &bore, &bore, approx);
        } else if (kind == "tslide") {
            const auto& dim = lookupDinRow(kDinTSlot, sz, "5/M3");
            SolidCageBuilder b(approx);
            const f64 s = dim.w * 0.5;
            const f64 o = (dim.crown > 0.0 ? dim.crown : (dim.slot - 0.2)) * 0.5;
            const f64 a = (dim.bevel > 0.0 ? dim.bevel : 1.5);
            const f64 i = dim.h - dim.h1;
            const std::array<Vec2d, 10> profZY = {{
                {-s + a, 0.0}, {s - a, 0.0}, {s, a}, {s, i}, {o, i},
                {o, dim.h}, {-o, dim.h}, {-o, i}, {-s, i}, {-s, a}
            }};
            std::vector<u32> sideRings[2];
            const f64 xs[2] = {-dim.l * 0.5, dim.l * 0.5};
            for (int k = 0; k < 2; ++k) {
                const u32 seq = b.addSeq(true);
                sideRings[k].resize(profZY.size());
                for (size_t j = 0; j < profZY.size(); ++j) {
                    sideRings[k][j] = b.addV({xs[k], profZY[j].y, profZY[j].x});
                }
                for (size_t j = 0; j < profZY.size(); ++j) {
                    b.addSeg(seq, sideRings[k][j], sideRings[k][(j + 1u) % profZY.size()], {}, {}, false);
                }
            }
            b.connectRings(sideRings[0], sideRings[1]);
            const Profile2D bore = SolidCageBuilder::makeCircleProfile(dim.d * 0.5, 4, true);
            const auto vBot = b.addRing(bore, 0.0);
            const auto vTop = b.addRing(bore, dim.h);
            b.connectRings(vBot, vTop);
            outCage = std::move(b.cage);
        } else if (kind == "tswivel") {
            const auto& dim = lookupDinRow(kDinTSwivel, sz, "6/M3");
            const Profile2D baseP = SolidCageBuilder::makeRectProfile(dim.l, dim.w, true);
            const Profile2D topP  = SolidCageBuilder::makeRectProfile(0.72 * dim.l, std::max(dim.d + 1.0, 0.88 * dim.slot), true);
            const Profile2D bore  = SolidCageBuilder::makeCircleProfile(dim.d * 0.5, 4, true);
            outCage = SolidCageBuilder::buildLoftedStack({
                {0.0, baseP}, {dim.h1, baseP}, {dim.h1, topP}, {dim.h, topP}
            }, &bore, &bore, approx);
        } else if (kind == "insert") {
            const auto& dim = lookupDinRow(kDinInsertNut, sz, "M6");
            if (dim.body == dim.flange) {
                outCage = SolidCageBuilder::buildPrismWithBore(
                    SolidCageBuilder::makeCircleProfile(dim.body * 0.5, 4, false), dim.d, dim.h, approx);
            } else {
                const Profile2D pBody   = SolidCageBuilder::makeCircleProfile(0.5 * dim.body, 4, false);
                const Profile2D pFlange = SolidCageBuilder::makeCircleProfile(0.5 * dim.flange, 4, false);
                const Profile2D bore    = SolidCageBuilder::makeCircleProfile(0.5 * dim.d, 4, true);
                const f64 a = std::min(std::max(0.6, 0.08 * dim.h), 1.6);
                const f64 i = std::max(0.0, dim.h - a);
                outCage = SolidCageBuilder::buildLoftedStack({
                    {0.0, pBody}, {i, pBody}, {i, pFlange}, {dim.h, pFlange}
                }, &bore, &bore, approx);
            }
        } else if (kind == "flange") {
            const auto& dim = lookupDinRow(kDinNutFlange, sz, "M6");
            const Profile2D pHex = SolidCageBuilder::makeHexProfile(dim.s);
            const Profile2D pFlg = SolidCageBuilder::makeCircleProfile(0.5 * dim.flange, 4, false);
            const Profile2D bore = SolidCageBuilder::makeCircleProfile(0.5 * dim.d, 4, true);
            const f64 a = std::min(0.45 * dim.h, dim.c);
            outCage = SolidCageBuilder::buildLoftedStack({
                {0.0, pFlg}, {a, pFlg}, {a, pHex}, {dim.h, pHex}
            }, &bore, &bore, approx);
        } else if (kind == "nyloc") {
            const auto& dim = lookupDinRow(kDinNutSelfLock, sz, "M6");
            const Profile2D pHex = SolidCageBuilder::makeHexProfile(dim.s);
            const Profile2D pDom = SolidCageBuilder::makeCircleProfile(0.47 * dim.s, 4, false);
            const Profile2D bore = SolidCageBuilder::makeCircleProfile(0.5 * dim.d, 4, true);
            const f64 a = std::min(dim.h, std::max(0.0, dim.m));
            outCage = SolidCageBuilder::buildLoftedStack({
                {0.0, pHex}, {a, pHex}, {a, pDom}, {dim.h, pDom}
            }, &bore, &bore, approx);
        } else if (kind == "high") {
            const auto& dim = lookupDinRow(kDinNutHigh, sz);
            outCage = SolidCageBuilder::buildPrismWithBore(
                SolidCageBuilder::makeHexProfile(dim.s), dim.d, dim.h, approx);
        } else {
            const auto& dim = lookupDinRow(kDinNutRegular, sz);
            outCage = SolidCageBuilder::buildPrismWithBore(
                SolidCageBuilder::makeHexProfile(dim.s), dim.d, dim.h, approx);
        }
        break;
    }

    case SplineShapeType::Washer: {
        const std::string_view stdKey = canonicalWasherStd(desc.hardwareType);
        const std::string_view sz = desc.hardwareSize.empty() ? std::string_view("M6") : std::string_view(desc.hardwareSize);
        if (stdKey == "DIN6797J") {
            const auto& dim = lookupDinRow(kDinWasher6797J, sz, "M6");
            SolidCageBuilder b(approx);
            const u32 r = dim.teeth;
            const f64 s = dim.od * 0.5;
            const f64 o = dim.id * 0.5;
            const f64 a = o + 0.58 * (s - o);
            const f64 step = kTwoPi / static_cast<f64>(r);
            const f64 halfW = 0.28 * step;
            const f64 c = dim.e * 0.5;
            const Profile2D outer = SolidCageBuilder::makeCircleProfile(s, 4, false);
            b.connectRings(b.addRing(outer, c - dim.t * 0.5), b.addRing(outer, c + dim.t * 0.5));
            std::vector<u32> innerRings[2];
            for (int ti = 0; ti < 2; ++ti) {
                const u32 seq = b.addSeq(true);
                auto& ring = innerRings[ti];
                ring.reserve(static_cast<size_t>(r) * 2u);
                for (u32 k = 0; k < r; ++k) {
                    for (int side : {-1, 1}) {
                        const f64 ang = static_cast<f64>(k) * step + static_cast<f64>(side) * halfW;
                        ring.push_back(b.addV({a * std::cos(ang), c + (static_cast<f64>(ti) - 0.5) * dim.t, a * std::sin(ang)}));
                    }
                }
                for (u32 k = 0; k < r; ++k) {
                    b.addSeg(seq, ring[2u * k], ring[2u * k + 1u], {}, {}, false);
                    const f64 a0 = static_cast<f64>(k) * step + halfW;
                    const f64 a1 = static_cast<f64>(k + 1u) * step - halfW;
                    const f64 h = (4.0 / 3.0) * std::tan((a1 - a0) * 0.25) * a;
                    b.addSeg(seq, ring[2u * k + 1u], ring[(2u * k + 2u) % (2u * r)],
                             {-std::sin(a0) * h, 0.0,  std::cos(a0) * h},
                             { std::sin(a1) * h, 0.0, -std::cos(a1) * h}, true);
                }
            }
            b.connectRings(innerRings[0], innerRings[1]);
            for (u32 k = 0; k < r; ++k) {
                const f64 ang = static_cast<f64>(k) * step;
                const Vec2d radDir{std::cos(ang), std::sin(ang)};
                const Vec2d tanDir{-std::sin(ang), std::cos(ang)};
                const f64 u = std::max(1.3 * dim.e, 2.0 * o * std::sin(halfW));
                const f64 twist = std::asin(std::min(0.95, dim.e / std::hypot(u, dim.t))) - std::atan2(dim.t, u);
                std::vector<u32> tip[2];
                for (int ri = 0; ri < 2; ++ri) {
                    tip[ri].reserve(2u);
                    for (int side : {-1, 1}) {
                        const f64 l = static_cast<f64>(side) * u * 0.5;
                        const f64 h = (static_cast<f64>(ri) - 0.5) * dim.t;
                        const f64 d = l * std::cos(twist) - h * std::sin(twist);
                        const f64 p = c + l * std::sin(twist) + h * std::cos(twist);
                        tip[ri].push_back(b.addV({o * radDir.x + d * tanDir.x, p, o * radDir.y + d * tanDir.y}));
                    }
                    b.addBar(tip[ri][0], tip[ri][1]);
                    for (u32 e = 0; e < 2u; ++e) b.addBar(innerRings[ri][2u * k + e], tip[ri][e]);
                }
                b.connectRings(tip[0], tip[1]);
            }
            outCage = std::move(b.cage);
        } else if (stdKey == "DIN127A") {
            const auto& dim = lookupDinRow(kDinWasher127A, sz, "M6");
            SolidCageBuilder b(approx);
            const f64 gap = 16.0 * kPiD / 180.0;
            const f64 s = 0.5 * gap;
            const f64 sweep = kTwoPi - 0.5 * gap - s;
            const f64 rIn = 0.5 * dim.id;
            const f64 rOut = rIn + dim.b;
            const f64 rise = std::max(0.0, dim.h - dim.t);
            const f64 slope = rise / sweep;
            std::vector<u32> curves[4];
            int ci = 0;
            for (f64 rad : {rOut, rIn}) {
                for (int top : {0, 1}) {
                    const u32 seq = b.addSeq(false);
                    auto& pts = curves[ci++];
                    pts.reserve(5u);
                    for (int k = 0; k <= 4; ++k) {
                        const f64 ang = s + sweep * static_cast<f64>(k) / 4.0;
                        const f64 y = rise * static_cast<f64>(k) / 4.0 + static_cast<f64>(top) * dim.t;
                        pts.push_back(b.addV({std::cos(ang) * rad, y, std::sin(ang) * rad}));
                    }
                    for (int k = 0; k < 4; ++k) {
                        const f64 a0 = s + sweep * static_cast<f64>(k) / 4.0;
                        const f64 a1 = s + sweep * static_cast<f64>(k + 1) / 4.0;
                        const f64 da = a1 - a0;
                        const f64 h = (4.0 / 3.0) * std::tan(da * 0.25) * rad;
                        b.addSeg(seq, pts[k], pts[k + 1],
                                 {-std::sin(a0) * h,  slope * da / 3.0,  std::cos(a0) * h},
                                 { std::sin(a1) * h, -slope * da / 3.0, -std::cos(a1) * h}, true);
                    }
                }
            }
            for (int k = 0; k <= 4; ++k) {
                b.addBar(curves[0][k], curves[1][k]);
                b.addBar(curves[2][k], curves[3][k]);
                b.addBar(curves[0][k], curves[2][k]);
                b.addBar(curves[1][k], curves[3][k]);
            }
            outCage = std::move(b.cage);
        } else {
            const auto& dim = (stdKey == "DIN9021")
                                  ? lookupDinRow(kDinWasher9021, sz, "M6")
                                  : lookupDinRow(kDinWasher125, sz, "M6");
            const Profile2D outer = SolidCageBuilder::makeCircleProfile(0.5 * dim.od, 4, false);
            const Profile2D inner = SolidCageBuilder::makeCircleProfile(0.5 * dim.id, 4, true);
            outCage = SolidCageBuilder::buildLoftedStack({{0.0, outer}, {dim.t, outer}}, &inner, &inner, approx);
        }
        break;
    }

    case SplineShapeType::Bolt: {
        std::string_view boltLabel = desc.hardwareType;
        std::string sizeStr = desc.hardwareSize;
        normalizeBoltParamsMm(boltLabel, sizeStr, boltLenMm);

        const bool isHex933  = (boltLabel == "DIN 933");
        const bool isFlange  = (boltLabel == "DIN 6921");
        const bool isCsk7991 = (boltLabel == "DIN 7991");
        const bool isCsk965  = (boltLabel == "DIN 965 H");
        const bool isConfirmat = (boltLabel == "Confirmat");
        const bool isWood = (boltLabel == "Wood TX flange");
        const bool isCsk7982 = (boltLabel == "DIN 7982 C-H");
        const bool isBtn7380 = (boltLabel == "ISO 7380-1");
        const bool isPan7985 = (boltLabel == "DIN 7985 H");

        const DinBoltRow& dim =
            isHex933  ? lookupDinRow(kDinBolt933,  sizeStr, "M6") :
            isFlange  ? lookupDinRow(kDinBolt6921, sizeStr, "M6") :
            isCsk7991 ? lookupDinRow(kDinBolt7991, sizeStr, "M6") :
            isCsk965  ? lookupDinRow(kDinBolt965,  sizeStr, "M6") :
            isConfirmat ? lookupDinRow(kConfirmat, sizeStr, "D7") :
            isWood ? lookupDinRow(kWoodTX, sizeStr, "D6") :
            isCsk7982 ? lookupDinRow(kDinBolt7982, sizeStr, "ST4.2") :
            isBtn7380 ? lookupDinRow(kIsoBolt7380, sizeStr, "M6") :
            isPan7985 ? lookupDinRow(kDinBolt7985, sizeStr, "M6") :
                        lookupDinRow(kDinBolt912,  sizeStr, "M6");

        const f64 r = dim.d;
        const f64 s = dim.head;
        const f64 o = dim.h;
        const f64 a = dim.drive;
        const f64 i = dim.depth;
        const f64 l = dim.pitch;
        const f64 c = boltLenMm;

        SolidCageBuilder b(approx);
        auto addCirc = [&](f64 rad, f64 y) {
            return b.addRing(SolidCageBuilder::makeCircleProfile(rad, 4, false), y);
        };
        const bool isCsk = isCsk7991 || isCsk965 || isCsk7982 || isConfirmat;
        const f64 d = isCsk ? -o : 0.0;
        const f64 p = isCsk ? 0.0 : o;

        std::vector<u32> mRing;
        if (isConfirmat) {
            // Blunt guide land followed by the run-in of the major diameter.
            // Use the short end of the guide length range (one pitch).
            const f64 pilot = r == 7.0 ? 4.5 : r <= 5.0 ? 3.2 : 4.25;
            const auto end = addCirc(pilot * 0.5, -c);
            const auto guide = addCirc(pilot * 0.5, -c + l);
            b.connectRings(end, guide);
            mRing = addCirc(r * 0.5, -c + l + (r - pilot) * 0.5);
            b.connectRings(guide, mRing);
        } else if (isCsk7982 || isWood) {
            const u32 tipV = b.addV({0.0, -c, 0.0});
            mRing = addCirc(r * 0.5, -c + std::min(0.85 * r, 0.4 * (c - o)));
            for (u32 v : mRing) b.addBar(tipV, v);
        } else {
            const f64 e = std::min(0.45 * l, 0.1 * r);
            const auto tRing = addCirc(r * 0.5 - e, -c);
            mRing = addCirc(r * 0.5, -c + e);
            b.connectRings(tRing, mRing);
        }
        const auto gRing = addCirc(r * 0.5, d);
        b.connectRings(mRing, gRing);

        if (isWood) {
            const auto rim = addCirc(s * 0.5, 0.30 * o);
            b.connectRings(addCirc(s * 0.5, 0.0), rim);
            const auto shoulder = addCirc(s * 0.37, 0.30 * o);
            const auto top = addCirc(s * 0.28, o);
            b.connectRings(shoulder, top);
        } else if (isHex933) {
            const Profile2D hexP = SolidCageBuilder::makeHexProfile(a);
            b.connectRings(b.addRing(hexP, 0.0), b.addRing(hexP, o));
        } else if (isFlange) {
            b.connectRings(addCirc(s * 0.5, 0.0), addCirc(s * 0.5, i));
            const Profile2D hexP = SolidCageBuilder::makeHexProfile(a);
            b.connectRings(b.addRing(hexP, i), b.addRing(hexP, o));
        } else if (isCsk) {
            const f64 angDeg = isCsk7982 ? 80.0 : 90.0;
            const f64 rimE = std::max(0.0, o - (s - r) / (2.0 * std::tan(angDeg * kPiD / 360.0)));
            const auto rimRing = addCirc(s * 0.5, -rimE);
            b.connectRings(gRing, rimRing);
            if (rimE > 1e-10) {
                b.connectRings(rimRing, addCirc(s * 0.5, 0.0));
            }
        } else if (!isBtn7380 && !isPan7985) {
            // DIN 912 socket head cap screw
            b.connectRings(addCirc(s * 0.5, 0.0), addCirc(s * 0.5, o));
        } else {
            // ISO 7380-1 button head / DIN 7985 H pan head (smooth 1-span Bezier dome!)
            const bool hexDrive = isBtn7380;
            const f64 rHead = s * 0.5;
            const f64 rTop = hexDrive
                ? std::min(0.84 * rHead, a / std::sqrt(3.0) + 0.04 * r)
                : std::min(0.86 * rHead, 0.52 * a + 0.03 * r);
            const f64 ySh = isPan7985 ? (0.48 * o) : (0.1 * o);
            const auto lRing = addCirc(rHead, 0.0);
            const auto cRing = addCirc(rHead, ySh);
            const auto fRing = addCirc(rTop, o);
            b.connectRings(lRing, cRing);
            for (int k = 0; k < 4; ++k) {
                const f64 ang = kTwoPi * static_cast<f64>(k) / 4.0;
                const u32 seq = b.addSeq(false);
                b.addSeg(seq, cRing[k], fRing[k],
                         {0.0, kKappa * (o - ySh), 0.0},
                         {kKappa * (rHead - rTop) * std::cos(ang), 0.0, kKappa * (rHead - rTop) * std::sin(ang)},
                         true);
            }
        }

        const bool hasHexDrive = isCsk7991 || isBtn7380 || (!isWood && !isHex933 && !isFlange && !isCsk965 && !isCsk7982 && !isPan7985);
        const bool hasPhDrive  = isCsk965 || isCsk7982 || isPan7985;
        if (isWood) {
            const Profile2D tx = SolidCageBuilder::makeTxProfile(a);
            b.connectRings(b.addRing(tx, p), b.addRing(tx, p - i));
        } else if (hasHexDrive) {
            const Profile2D hexP = SolidCageBuilder::makeHexProfile(a);
            b.connectRings(b.addRing(hexP, p), b.addRing(hexP, p - i));
            // The cap bore is present only on the drilled-head series (Fastenright FF43).
            if (isConfirmat && ((r == 5.0 && (c == 40 || c == 50)) ||
                                (r == 6.3 && (c == 40 || c == 50 || c == 60 || c == 70)) ||
                                (r == 7.0 && (c == 30 || c == 35 || c == 40 || c == 50 || c == 60 || c == 70)))) {
                const f64 capRadius = r == 5.0 ? 1.25 : 1.5;
                b.connectRings(addCirc(capRadius, p - i), addCirc(capRadius, p - (r == 5.0 ? 5.0 : 7.0)));
            }
        } else if (hasPhDrive) {
            b.connectRings(
                b.addRing(SolidCageBuilder::makePhillipsProfile(a, 1.0), p),
                b.addRing(SolidCageBuilder::makePhillipsProfile(a, 0.48), p - i));
        }
        outCage = std::move(b.cage);
        break;
    }

    default:
        ok = false;
        break;
    }

    if (!ok) return false;

    // Exact index.html lines 5244-5249: apply approx angle to cage + every segment, then stripStraightHandles
    outCage.approxAngle = approx;
    for (auto& seg : outCage.segments) {
        seg.approxAngle = approx;
    }
    spline_generators::stripStraightHandles(outCage);

    // Resolve cells in millimetre scale before applying authored origin offset / unitScale!
    if (populateSourceCells) {
        outCage.sourceCells.clear();
        if (localResolved.present && !localResolved.fills.empty()) {
            outCage.sourceCells.reserve(localResolved.fills.size());
            for (const auto& f : localResolved.fills) {
                SplineCell cell{};
                cell.loops = f.loops;
                cell.gridKind = f.gridKind;
                cell.hasPlanar = true;
                cell.planar = f.planar;
                outCage.sourceCells.push_back(std::move(cell));
            }
        } else {
            cage_resolver::ResolveResult rr{};
            if (cage_resolver::resolveCage(outCage, {}, rr, nullptr) && !rr.fills.empty()) {
                outCage.sourceCells.reserve(rr.fills.size());
                for (auto& f : rr.fills) {
                    SplineCell cell{};
                    cell.loops = std::move(f.loops);
                    cell.hasPlanar = true;
                    cell.planar = f.planar;
                    outCage.sourceCells.push_back(std::move(cell));
                }
            }
        }
    }

    if (applyAuthoredOriginOffset) {
        Vec3d offsetMm{0.0, 0.0, 0.0};
        if (desc.shape == SplineShapeType::Cube) {
            offsetMm = {0.5 * sxMm, 0.5 * syMm, 0.5 * szMm};
        } else if (desc.shape == SplineShapeType::Cylinder || desc.shape == SplineShapeType::Tube) {
            offsetMm = {0.0, 0.5 * hMm, 0.0};
        }
        if (offsetMm.x != 0.0 || offsetMm.y != 0.0 || offsetMm.z != 0.0) {
            for (auto& v : outCage.vertices) v.pos = v.pos + offsetMm;
        }
    }

    if (std::abs(desc.unitScale - 1.0) > 1e-12) {
        rescaleSplineCage(outCage, desc.unitScale);
    }

    for (const auto& v : outCage.vertices) {
        if (!std::isfinite(v.pos.x) || !std::isfinite(v.pos.y) || !std::isfinite(v.pos.z)) {
            outCage = SplineCageData{};
            return false;
        }
    }
    for (const auto& s : outCage.segments) {
        if (!std::isfinite(s.ha.x) || !std::isfinite(s.ha.y) || !std::isfinite(s.ha.z) ||
            !std::isfinite(s.hb.x) || !std::isfinite(s.hb.y) || !std::isfinite(s.hb.z)) {
            outCage = SplineCageData{};
            return false;
        }
    }

    if (outResolved) *outResolved = std::move(localResolved);
    return true;
}

bool generateParamSolidCage(const ParamSolidDesc& desc, SplineCageData& outCage) {
    return buildParamSolidCageUnified(desc, outCage, nullptr, /*applyAuthoredOriginOffset=*/true, /*populateSourceCells=*/true);
}

bool generateParamSolid(const ParamSolidDesc& desc, CanonicalMesh& outMesh) {
    ParamSolidDesc mmDesc = desc;
    const f64 sc = (desc.unitScale > 1e-12) ? desc.unitScale : 1.0;
    const bool scaleOutput = std::abs(sc - 1.0) > 1e-12;
    if (scaleOutput) {
        const f64 invSc = 1.0 / sc;
        mmDesc.sizeX *= invSc;
        mmDesc.sizeY *= invSc;
        mmDesc.sizeZ *= invSc;
        mmDesc.diameter *= invSc;
        mmDesc.outerDiameter *= invSc;
        mmDesc.innerDiameter *= invSc;
        mmDesc.height *= invSc;
        mmDesc.totalHeight *= invSc;
        mmDesc.boltLength *= invSc;
        mmDesc.unitScale = 1.0;
    }
    SplineCageData cage{};
    if (!generateParamSolidCage(mmDesc, cage)) return false;
    SplinePatchOptions opts{};
    opts.mode    = SplinePatchMode::Cad;
    opts.subdiv  = 0u;
    opts.autoLod = false;
    if (!evaluateSplinePatch(cage, opts, outMesh)) return false;
    if (scaleOutput) {
        const f32 fsc = static_cast<f32>(sc);
        for (auto& p : outMesh.positions) p = p * fsc;
        outMesh.recomputeBounds();
    }
    switch (desc.shape) {
    case SplineShapeType::Cube:     outMesh.name = "Cube"; break;
    case SplineShapeType::Cylinder: outMesh.name = "Cylinder"; break;
    case SplineShapeType::Tube:     outMesh.name = "Tube"; break;
    case SplineShapeType::Sphere:   outMesh.name = "Sphere"; break;
    case SplineShapeType::Capsule:  outMesh.name = "Capsule"; break;
    case SplineShapeType::Nut:      outMesh.name = "Nut " + desc.hardwareSize; break;
    case SplineShapeType::Washer:   outMesh.name = "Washer " + desc.hardwareSize; break;
    case SplineShapeType::Bolt:     outMesh.name = "Bolt " + desc.hardwareSize; break;
    default: break;
    }
    return true;
}

bool generateParamSpline(const ParamSplineDesc& desc, SplineCageData& outCage) {
    outCage = SplineCageData{};
    outCage.version = 4;
    const f64 effApprox = (std::isfinite(desc.approxAngleDeg) && desc.approxAngleDeg > 0.0)
                              ? std::clamp(desc.approxAngleDeg, 2.0, 60.0) : 10.0;
    outCage.approxAngle = effApprox;

    const f64 scToMm = (desc.unitScale > 1e-12) ? (1.0 / desc.unitScale) : 1000.0;
    spline_primitives::ProfileKind kind{};
    bool matched = true;
    switch (desc.shape) {
    case SplineShapeType::Square:     kind = spline_primitives::ProfileKind::Square;     break;
    case SplineShapeType::Circle:     kind = spline_primitives::ProfileKind::Circle;     break;
    case SplineShapeType::Polyhedron: kind = spline_primitives::ProfileKind::Polyhedron; break;
    case SplineShapeType::Helix:      kind = spline_primitives::ProfileKind::Helix;      break;
    case SplineShapeType::Gear:       kind = spline_primitives::ProfileKind::Gear;       break;
    case SplineShapeType::Pulley:     kind = spline_primitives::ProfileKind::Pulley;     break;
    case SplineShapeType::Text:       kind = spline_primitives::ProfileKind::Text;       break;
    default: matched = false; break;
    }
    if (!matched) return false;

    spline_primitives::ProfileParams pp{};
    pp.w = desc.exactSide1.resolve(desc.side1, scToMm);
    pp.h = desc.exactSide2.resolve(desc.side2, scToMm);
    pp.diameter = desc.exactDiameter.resolve(desc.diameter, scToMm);
    pp.faces = static_cast<f64>(desc.faces);
    pp.startDiameter = desc.exactStartDiameter.resolve(desc.startDiameter, scToMm);
    pp.endDiameter = desc.exactEndDiameter.resolve(desc.endDiameter, scToMm);
    pp.turns = desc.turns;
    pp.pitch = desc.exactPitch.resolve(desc.pitch, scToMm);
    pp.teeth = static_cast<f64>(desc.teeth);
    pp.moduleMm = desc.moduleMm;
    pp.boreDiameter = desc.exactBoreDiameter.resolve(desc.boreDiameter, scToMm);
    pp.pulleyProfile = desc.pulleyProfile;
    pp.text = desc.text.empty() ? std::string("Text") : desc.text;
    pp.textHeight = std::max(desc.exactTextHeight.resolve(desc.textHeight, scToMm), 1e-4);
    pp.approximation = effApprox;
    pp.applyAuthoredOriginOffset = true;
    pp.outputScale = desc.unitScale;
    return spline_primitives::buildProfilePrimitive(kind, pp, outCage);
}

ParamSolidDesc paramSolidFromSplineBlob(const SplineAuthoringBlob& blob, f64 mmToSceneScale) {
    ParamSolidDesc d{};
    d.shape     = blob.type;
    d.unitScale = mmToSceneScale;
    const bool isHardware = (d.shape == SplineShapeType::Nut || d.shape == SplineShapeType::Washer || d.shape == SplineShapeType::Bolt);
    d.approxAngleDeg = isHardware ? 20.0 : 10.0;
    if (d.shape == SplineShapeType::Washer) d.hardwareType = "DIN 125";
    if (d.shape == SplineShapeType::Bolt)   d.hardwareType = "DIN 912";
    auto setMm = [&](f64& field, ExactMmEntry& exact, f64 mm) {
        field = mm * mmToSceneScale;
        exact.record(mm, field);
    };
    setMm(d.sizeX,         d.exactSizeX,         100.0);
    setMm(d.sizeY,         d.exactSizeY,         100.0);
    setMm(d.sizeZ,         d.exactSizeZ,         100.0);
    setMm(d.diameter,      d.exactDiameter,      100.0);
    setMm(d.outerDiameter, d.exactOuterDiameter, 100.0);
    setMm(d.innerDiameter, d.exactInnerDiameter,  50.0);
    setMm(d.height,        d.exactHeight,        100.0);
    setMm(d.totalHeight,   d.exactTotalHeight,   200.0);
    setMm(d.boltLength,    d.exactBoltLength,     20.0);

    if (auto v = blob.findNumberParam("size x"))              setMm(d.sizeX, d.exactSizeX, *v);
    if (auto v = blob.findNumberParam("size y"))              setMm(d.sizeY, d.exactSizeY, *v);
    if (auto v = blob.findNumberParam("size z"))              setMm(d.sizeZ, d.exactSizeZ, *v);
    if (auto v = blob.findNumberParam("diameter"))            setMm(d.diameter, d.exactDiameter, *v);
    if (auto v = blob.findNumberParam("outer diameter"))      setMm(d.outerDiameter, d.exactOuterDiameter, *v);
    if (auto v = blob.findNumberParam("inner diameter"))      setMm(d.innerDiameter, d.exactInnerDiameter, *v);
    const bool hasCylH = blob.findNumberParam("height").has_value() || blob.findNumberParam("cylinder height").has_value();
    const bool hasTotH = blob.findNumberParam("total height").has_value();
    if (auto v = blob.findNumberParam("height"))              setMm(d.height, d.exactHeight, *v);
    if (auto v = blob.findNumberParam("cylinder height"))     setMm(d.height, d.exactHeight, *v);
    if (auto v = blob.findNumberParam("total height"))        setMm(d.totalHeight, d.exactTotalHeight, *v);
    if (d.shape == SplineShapeType::Capsule) {
        if (hasTotH && !hasCylH) {
            const f64 hMm = std::max(0.0, d.exactTotalHeight.resolve(d.totalHeight, 1.0 / std::max(mmToSceneScale, 1e-12)) - d.exactDiameter.resolve(d.diameter, 1.0 / std::max(mmToSceneScale, 1e-12)));
            setMm(d.height, d.exactHeight, hMm);
        } else if (hasCylH && !hasTotH) {
            const f64 tMm = d.exactHeight.resolve(d.height, 1.0 / std::max(mmToSceneScale, 1e-12)) + d.exactDiameter.resolve(d.diameter, 1.0 / std::max(mmToSceneScale, 1e-12));
            setMm(d.totalHeight, d.exactTotalHeight, tMm);
        }
    }
    if (auto v = blob.findNumberParam("length"))              setMm(d.boltLength, d.exactBoltLength, *v);
    if (auto v = blob.findNumberParam("angle approximation")) d.approxAngleDeg = std::clamp(*v, 1.0, 180.0);
    if (auto s = blob.findStringParam("type"))                d.hardwareType = *s;
    if (auto s = blob.findStringParam("size"))                d.hardwareSize = *s;
    return d;
}

ParamSplineDesc paramSplineFromSplineBlob(const SplineAuthoringBlob& blob, f64 mmToSceneScale) {
    ParamSplineDesc d{};
    d.shape          = blob.type;
    d.unitScale      = mmToSceneScale;
    d.approxAngleDeg = 10.0;
    auto setMm = [&](f64& field, ExactMmEntry& exact, f64 mm) {
        if (!std::isfinite(mm)) return;
        field = mm * mmToSceneScale;
        exact.record(mm, field);
    };
    setMm(d.side1,         d.exactSide1,         100.0);
    setMm(d.side2,         d.exactSide2,         100.0);
    setMm(d.diameter,      d.exactDiameter,      100.0);
    setMm(d.textHeight,    d.exactTextHeight,    100.0);
    setMm(d.startDiameter, d.exactStartDiameter,  20.0);
    setMm(d.endDiameter,   d.exactEndDiameter,    20.0);
    setMm(d.pitch,         d.exactPitch,          10.0);
    setMm(d.boreDiameter,  d.exactBoreDiameter,    5.0);

    if (auto v = blob.findNumberParam("side 1"))              setMm(d.side1, d.exactSide1, *v);
    if (auto v = blob.findNumberParam("side 2"))              setMm(d.side2, d.exactSide2, *v);
    if (auto v = blob.findNumberParam("diameter"))            setMm(d.diameter, d.exactDiameter, *v);
    if (auto v = blob.findNumberParam("faces"); v && std::isfinite(*v)) d.faces = static_cast<u32>(std::clamp(std::round(*v), 3.0, 256.0));
    if (auto s = blob.findStringParam("text"))                d.text = *s;
    if (auto v = blob.findNumberParam("text height"))         setMm(d.textHeight, d.exactTextHeight, *v);
    else if (auto v2 = blob.findNumberParam("height"))        setMm(d.textHeight, d.exactTextHeight, *v2);
    if (auto v = blob.findNumberParam("start diameter"))      setMm(d.startDiameter, d.exactStartDiameter, *v);
    if (auto v = blob.findNumberParam("end diameter"))        setMm(d.endDiameter, d.exactEndDiameter, *v);
    if (auto v = blob.findNumberParam("pitch"))               setMm(d.pitch, d.exactPitch, *v);
    if (auto v = blob.findNumberParam("turns"); v && std::isfinite(*v)) d.turns = std::clamp(*v, 0.01, 200.0);
    if (auto v = blob.findNumberParam("teeth"); v && std::isfinite(*v)) d.teeth = static_cast<u32>(std::clamp(std::round(*v), 4.0, 512.0));
    if (auto v = blob.findNumberParam("module"); v && std::isfinite(*v)) d.moduleMm = *v;
    if (auto v = blob.findNumberParam("bore diameter"))       setMm(d.boreDiameter, d.exactBoreDiameter, *v);
    if (auto s = blob.findStringParam("profile"))             d.pulleyProfile = *s;
    if (auto v = blob.findNumberParam("angle approximation"); v && std::isfinite(*v)) d.approxAngleDeg = std::clamp(*v, 1.0, 180.0);
    return d;
}

SplineAuthoringBlob paramSolidToSplineBlob(const ParamSolidDesc& desc, f64 sceneToMmScale) {
    SplineAuthoringBlob b{};
    b.type = desc.shape;
    switch (desc.shape) {
    case SplineShapeType::Cube:
        b.params.push_back({"size x", desc.exactSizeX.resolve(desc.sizeX, sceneToMmScale)});
        b.params.push_back({"size y", desc.exactSizeY.resolve(desc.sizeY, sceneToMmScale)});
        b.params.push_back({"size z", desc.exactSizeZ.resolve(desc.sizeZ, sceneToMmScale)});
        break;
    case SplineShapeType::Cylinder:
        b.params.push_back({"diameter", desc.exactDiameter.resolve(desc.diameter, sceneToMmScale)});
        b.params.push_back({"height", desc.exactHeight.resolve(desc.height, sceneToMmScale)});
        b.params.push_back({"angle approximation", desc.approxAngleDeg});
        break;
    case SplineShapeType::Tube:
        b.params.push_back({"outer diameter", desc.exactOuterDiameter.resolve(desc.outerDiameter, sceneToMmScale)});
        b.params.push_back({"inner diameter", desc.exactInnerDiameter.resolve(desc.innerDiameter, sceneToMmScale)});
        b.params.push_back({"height", desc.exactHeight.resolve(desc.height, sceneToMmScale)});
        b.params.push_back({"angle approximation", desc.approxAngleDeg});
        break;
    case SplineShapeType::Sphere:
        b.params.push_back({"diameter", desc.exactDiameter.resolve(desc.diameter, sceneToMmScale)});
        b.params.push_back({"angle approximation", desc.approxAngleDeg});
        break;
    case SplineShapeType::Capsule:
        b.params.push_back({"diameter", desc.exactDiameter.resolve(desc.diameter, sceneToMmScale)});
        b.params.push_back({"cylinder height", desc.exactHeight.resolve(desc.height, sceneToMmScale)});
        b.params.push_back({"total height", desc.exactTotalHeight.resolve(desc.totalHeight, sceneToMmScale)});
        b.params.push_back({"angle approximation", desc.approxAngleDeg});
        break;
    case SplineShapeType::Nut:
    case SplineShapeType::Washer:
        b.params.push_back({"type", desc.hardwareType});
        b.params.push_back({"size", desc.hardwareSize});
        b.params.push_back({"angle approximation", desc.approxAngleDeg});
        break;
    case SplineShapeType::Bolt:
        b.params.push_back({"type", desc.hardwareType});
        b.params.push_back({"size", desc.hardwareSize});
        b.params.push_back({"length", desc.exactBoltLength.resolve(desc.boltLength, sceneToMmScale)});
        b.params.push_back({"angle approximation", desc.approxAngleDeg});
        break;
    default: break;
    }
    return b;
}

SplineAuthoringBlob paramSplineToSplineBlob(const ParamSplineDesc& desc, f64 sceneToMmScale) {
    SplineAuthoringBlob b{};
    b.type = desc.shape;
    switch (desc.shape) {
    case SplineShapeType::Square:
        b.params.push_back({"side 1", desc.exactSide1.resolve(desc.side1, sceneToMmScale)});
        b.params.push_back({"side 2", desc.exactSide2.resolve(desc.side2, sceneToMmScale)});
        break;
    case SplineShapeType::Circle:
        b.params.push_back({"diameter", desc.exactDiameter.resolve(desc.diameter, sceneToMmScale)});
        b.params.push_back({"angle approximation", desc.approxAngleDeg});
        break;
    case SplineShapeType::Polyhedron:
        b.params.push_back({"faces", static_cast<f64>(desc.faces)});
        b.params.push_back({"diameter", desc.exactDiameter.resolve(desc.diameter, sceneToMmScale)});
        break;
    case SplineShapeType::Text:
        b.params.push_back({"text", desc.text});
        b.params.push_back({"text height", desc.exactTextHeight.resolve(desc.textHeight, sceneToMmScale)});
        b.params.push_back({"angle approximation", desc.approxAngleDeg});
        break;
    case SplineShapeType::Helix:
        b.params.push_back({"start diameter", desc.exactStartDiameter.resolve(desc.startDiameter, sceneToMmScale)});
        b.params.push_back({"end diameter", desc.exactEndDiameter.resolve(desc.endDiameter, sceneToMmScale)});
        b.params.push_back({"pitch", desc.exactPitch.resolve(desc.pitch, sceneToMmScale)});
        b.params.push_back({"turns", desc.turns});
        b.params.push_back({"angle approximation", desc.approxAngleDeg});
        break;
    case SplineShapeType::Gear:
        b.params.push_back({"teeth", static_cast<f64>(desc.teeth)});
        b.params.push_back({"module", desc.moduleMm});
        b.params.push_back({"bore diameter", desc.exactBoreDiameter.resolve(desc.boreDiameter, sceneToMmScale)});
        b.params.push_back({"angle approximation", desc.approxAngleDeg});
        break;
    case SplineShapeType::Pulley:
        b.params.push_back({"profile", desc.pulleyProfile});
        b.params.push_back({"teeth", static_cast<f64>(desc.teeth)});
        b.params.push_back({"bore diameter", desc.exactBoreDiameter.resolve(desc.boreDiameter, sceneToMmScale)});
        b.params.push_back({"angle approximation", desc.approxAngleDeg});
        break;
    default: break;
    }
    return b;
}

std::vector<std::string> hardwareTypesForShape(SplineShapeType shape) {
    if (shape == SplineShapeType::Nut) {
        return {"regular", "flange", "self-locking", "high", "T-slot slide", "rivet nut", "rivet nut CSK"};
    }
    if (shape == SplineShapeType::Washer) {
        return {"DIN 125", "DIN 9021", "DIN 6797J", "DIN 127A"};
    }
    if (shape == SplineShapeType::Bolt) {
        return {"ISO 7380-1", "DIN 7985 H", "DIN 6921", "DIN 933", "DIN 965 H", "DIN 7991", "DIN 912", "DIN 7982 C-H", "Wood TX flange", "Confirmat"};
    }
    return {};
}

std::vector<std::string> hardwareSizesForType(SplineShapeType shape, std::string_view type) {
    if (shape == SplineShapeType::Nut) {
        if (type == "flange")        return {"M3", "M4", "M5", "M6", "M8", "M10", "M12", "M16", "M20"};
        if (type == "self-locking")  return {"M2.5", "M3", "M4", "M5", "M6", "M8", "M10", "M12", "M16", "M20", "M24"};
        if (type == "high")          return {"M4", "M5", "M6", "M8", "M10", "M12", "M16", "M20", "M24"};
        if (type == "T-slot slide")  return {"5/M3", "5/M4", "6/M3", "6/M4", "6/M5", "8/M3", "8/M4", "8/M5", "8/M6", "10/M4", "10/M5", "10/M6", "10/M8"};
        if (type == "rivet nut")     return {"M3", "M4", "M5", "M6", "M8", "M10", "M12"};
        if (type == "rivet nut CSK") return {"M3", "M4", "M5", "M6", "M8", "M10", "M12"};
        return {"M2", "M2.5", "M3", "M4", "M5", "M6", "M8", "M10", "M12", "M16", "M20", "M24"};
    }
    if (shape == SplineShapeType::Washer) {
        if (type == "DIN 9021")  return {"M2.5", "M3", "M4", "M5", "M6", "M8", "M10", "M12", "M16", "M20"};
        if (type == "DIN 6797J") return {"M2.5", "M3", "M4", "M5", "M6", "M8", "M10", "M12", "M16", "M20"};
        if (type == "DIN 127A")  return {"M2", "M2.5", "M3", "M4", "M5", "M6", "M8", "M10", "M12", "M16", "M20"};
        return {"M2", "M2.5", "M3", "M4", "M5", "M6", "M7", "M8", "M10", "M12", "M16", "M20", "M24"}; // DIN 125
    }
    if (shape == SplineShapeType::Bolt) {
        if (type == "ISO 7380-1")   return {"M2", "M2.5", "M3", "M4", "M5", "M6", "M8", "M10", "M12"};
        if (type == "DIN 7985 H")   return {"M2", "M2.5", "M3", "M4", "M5", "M6", "M8", "M10"};
        if (type == "DIN 6921")     return {"M4", "M5", "M6", "M8", "M10", "M12", "M16"};
        if (type == "DIN 933")      return {"M2", "M2.5", "M3", "M4", "M5", "M6", "M8", "M10", "M12", "M16", "M20"};
        if (type == "DIN 965 H")    return {"M2", "M2.5", "M3", "M4", "M5", "M6", "M8", "M10"};
        if (type == "DIN 7991")     return {"M2", "M2.5", "M3", "M4", "M5", "M6", "M8", "M10", "M12", "M16"};
        if (type == "Confirmat") return {"D4.8", "D5", "D6", "D6.2", "D6.3", "D6.4", "D7"};
        if (type == "Wood TX flange") return {"D3", "D4", "D4.5", "D5", "D6", "D8", "D10"};
        if (type == "DIN 7982 C-H") return {"ST2.2", "ST2.9", "ST3.5", "ST4.2", "ST4.8", "ST5.5", "ST6.3"};
        return {"M2", "M2.5", "M3", "M4", "M5", "M6", "M8", "M10", "M12", "M16", "M20"}; // DIN 912
    }
    return {};
}

std::vector<f64> boltLengthsMmForTypeSize(std::string_view type, std::string_view size) {
    if (type == "Confirmat") {
        if (size == "D4.8") return {18,20,25,28,30,35,38,40,45,50,60,70,80};
        if (size == "D5" || size == "D6.3") return {18,20,25,28,30,35,38,40,45,50,60,70,85};
        if (size == "D6" || size == "D6.2") return {50};
        if (size == "D6.4") return {40,50,60};
        if (size == "D7") return {18,20,25,28,30,35,38,40,45,50,60,70,80,85,100};
        return {};
    }
    if (type == "Wood TX flange") {
        if (size == "D3") return {20,25,30,35,40,45,50};
        if (size == "D4") return {20,25,30,35,40,45,50,55,60,65,70,80};
        if (size == "D4.5") return {20,25,30,35,40,45,50,55,60,65,70,80,90,100};
        if (size == "D5") return {25,30,35,40,45,50,55,60,65,70,80,90,100,120};
        if (size == "D6") return {30,35,40,45,50,55,60,65,70,80,90,100,110,120,130,140,150,160,170,180,190,200,220,240,260,280,300};
        if (size == "D8") return {30,40,50,60,70,80,90,100,110,120,130,140,150,160,170,180,190,200,220,225,240,250,260,280,300,320,325,340,350,360,380,400,420,440,450};
        if (size == "D10") return {60,70,80,90,100,110,120,130,140,150,160,170,180,190,200,220,240,250,260,280,300,320,340,350,360,380,400};
        return {};
    }
    if (type == "ISO 7380-1") {
        if (size == "M2")   return {3,4,5,6,8,10,12,14,16,20};
        if (size == "M2.5") return {4,5,6,8,10,12,14,16,20};
        if (size == "M3")   return {4,5,6,8,10,12,14,16,18,20,22,25,30,35,40};
        if (size == "M4")   return {5,6,8,10,12,14,16,18,20,22,25,30,35,40,45,50,60};
        if (size == "M5")   return {6,8,10,12,14,16,18,20,22,25,30,35,40,45,50,55,60,65,70,75,80};
        if (size == "M6")   return {6,8,10,12,14,16,18,20,22,25,30,35,40,45,50,55,60,65,70,80,90,100};
        if (size == "M8")   return {10,12,14,16,18,20,22,25,30,35,40,45,50,55,60,65,70,75,80,90,100};
        if (size == "M10")  return {12,14,16,18,20,22,25,30,35,40,45,50,55,60,65,70,75,80,85,90,100};
        if (size == "M12")  return {16,20,25,30,35,40,45,50,55,60,65,70,80,90,100};
        return {6,8,10,12,14,16,18,20,22,25,30,35,40,45,50,55,60,65,70,80,90,100};
    }
    if (type == "DIN 7985 H") {
        if (size == "M2")   return {3,4,5,6,8,10,12,14,16,20};
        if (size == "M2.5") return {4,5,6,8,10,12,14,16,20,25};
        if (size == "M3")   return {4,5,6,8,10,12,14,16,18,20,22,25,28,30,35,40,45,50,55,60};
        if (size == "M4")   return {4,5,6,8,10,12,14,16,18,20,22,25,28,30,32,35,38,40,45,50,55,60,65,70,75,80,90,100};
        if (size == "M5")   return {6,8,10,12,14,16,18,20,22,25,28,30,35,40,45,50,55,60,65,70,75,80,90,100};
        if (size == "M6")   return {6,8,10,12,14,16,18,20,22,25,28,30,32,35,40,45,50,55,60,65,70,75,80,85,90,95,100};
        if (size == "M8")   return {10,12,14,16,18,20,22,25,30,35,40,45,50,55,60,65,70,75,80};
        if (size == "M10")  return {16,20,25,30,35,40,45,50,60,70,80};
        return {6,8,10,12,14,16,18,20,22,25,28,30,32,35,40,45,50,55,60,65,70,75,80,85,90,95,100};
    }
    if (type == "DIN 6921") {
        if (size == "M4")  return {8,10,12,14,16,20,25,30};
        if (size == "M5")  return {8,10,12,14,16,20,25,30,35,40};
        if (size == "M6")  return {10,12,14,16,18,20,25,30,35,40,45,50,55,60};
        if (size == "M8")  return {10,12,14,16,18,20,25,30,35,40,45,50,55,60,65,70,75,80,90,100};
        if (size == "M10") return {16,20,25,30,35,40,45,50,55,60,65,70,75,80,90,100,110};
        if (size == "M12") return {20,25,30,35,40,45,50,55,60,70,80,90,100,120,200};
        if (size == "M16") return {30,35,40,50,55,60,70,80,90,100,110,130,200};
        return {10,12,14,16,18,20,25,30,35,40,45,50,55,60};
    }
    if (type == "DIN 933") {
        if (size == "M2")   return {3,4,5,6,8,10,12,16,20};
        if (size == "M2.5") return {4,5,6,8,10,12,16,20,25};
        if (size == "M3")   return {4,5,6,8,10,12,14,16,18,20,22,25,30,35,40,45,50};
        if (size == "M4")   return {6,8,10,12,14,16,18,20,22,25,30,35,40,45,50,55,60,65,70};
        if (size == "M5")   return {6,8,10,12,14,16,18,20,22,25,30,35,40,45,50,55,60,65,70,80,90,100};
        if (size == "M6")   return {8,10,12,14,16,18,20,22,25,27,30,35,40,45,50,55,60,65,70,75,80,90,100,110,120,130,140,150};
        if (size == "M8")   return {10,12,14,16,18,20,22,25,30,35,40,45,50,55,60,65,70,75,80,90,100,110,120,130,140,150,160,180,200};
        if (size == "M10")  return {12,14,16,18,20,22,25,28,30,35,40,45,50,55,60,65,70,75,80,85,90,100,110,120,130,140,150,160,170,180,200};
        if (size == "M12")  return {16,18,20,22,25,28,30,35,40,45,50,55,60,65,70,75,80,85,90,100,110,120,130,140,150,160,180,200,220,240,260,280,300};
        if (size == "M16")  return {20,25,30,35,40,45,50,55,60,65,70,75,80,85,90,100,110,120,130,140,150,160,180,190,200,220,240,260,280,300};
        if (size == "M20")  return {30,35,40,45,50,55,60,65,70,75,80,90,100,110,120,130,140,150,160,180,200};
        return {8,10,12,14,16,18,20,22,25,27,30,35,40,45,50,55,60,65,70,75,80,90,100,110,120,130,140,150};
    }
    if (type == "DIN 965 H") {
        if (size == "M2")   return {3,4,5,6,8,10,12,14,16,20};
        if (size == "M2.5") return {4,5,6,8,10,12,14,16,20};
        if (size == "M3")   return {4,5,6,8,10,12,14,16,18,20,22,25,28,30,35,40,45,50,60};
        if (size == "M4")   return {5,6,8,10,12,14,16,18,20,22,25,28,30,35,40,45,50,55,60,70,80,90,100,105};
        if (size == "M5")   return {6,8,10,12,14,16,18,20,22,25,28,30,35,40,45,50,55,60,65,70,75,80,90,100};
        if (size == "M6")   return {8,10,12,14,16,18,20,22,25,30,35,40,45,50,55,60,65,70,75,80,90,100};
        if (size == "M8")   return {10,12,14,16,18,20,25,30,35,40,45,50,55,60,65,70,80,90,100};
        if (size == "M10")  return {16,20,25,30,35,40,45,50,60,70,80};
        return {8,10,12,14,16,18,20,22,25,30,35,40,45,50,55,60,65,70,75,80,90,100};
    }
    if (type == "DIN 7991") {
        if (size == "M2")   return {3,4,5,6,8,10,12,16,20};
        if (size == "M2.5") return {4,5,6,8,10,12,16,20};
        if (size == "M3")   return {4,5,6,8,10,12,14,16,18,20,22,25,30,35,40,45,50,60,80};
        if (size == "M4")   return {5,6,8,10,12,14,16,18,20,22,25,30,35,40,45,50,55,60,70};
        if (size == "M5")   return {6,7,8,10,11,12,14,16,18,20,22,25,28,30,35,40,45,50,55,60,70,75,80,90,100,105};
        if (size == "M6")   return {6,8,10,11,12,13,14,16,18,20,22,25,30,35,40,45,50,55,60,65,70,75,80,85,90,95,100,110,120,125,130,140,150};
        if (size == "M8")   return {8,10,11,12,14,16,18,20,22,25,30,35,40,45,50,55,60,65,70,75,80,85,90,95,100,110,120,130,140,150};
        if (size == "M10")  return {12,16,18,20,25,30,35,40,45,50,55,60,65,70,75,80,85,90,95,100,110,120,130,135,140,150,160,180,190,200,250};
        if (size == "M12")  return {13,16,20,25,30,35,40,45,50,55,60,65,70,75,80,85,90,100,110,115,120,130,135,140,150,160,170,180,190,200,210};
        if (size == "M16")  return {25,30,35,40,45,50,55,60,70,80,90,100,120};
        return {6,8,10,11,12,13,14,16,18,20,22,25,30,35,40,45,50,55,60,65,70,75,80,85,90,95,100,110,120,125,130,140,150};
    }
    if (type == "DIN 7982 C-H") {
        if (size == "ST2.2") return {4.5,6.5,9.5,13,16,19};
        if (size == "ST2.9") return {6.5,9.5,13,16,19,22,25,32,38};
        if (size == "ST3.5") return {6.5,9.5,13,16,19,22,25,32,38,45,50,60,70};
        if (size == "ST4.2") return {9.5,13,16,19,22,25,32,38,45,50,55,60,70,90};
        if (size == "ST4.8") return {9.5,13,16,19,22,25,32,38,45,50,55,60,70,80,90,100,110,120};
        if (size == "ST5.5") return {13,16,19,22,25,32,38,45,50,55,60,70,80,90,100,110,120};
        if (size == "ST6.3") return {13,16,19,22,25,32,38,45,50,60,70,80,90,100,110,120};
        return {9.5,13,16,19,22,25,32,38,45,50,55,60,70,90};
    }
    // DIN 912 (default)
    if (size == "M2")   return {3,4,5,6,7,8,10,12,14,16,18,20,25};
    if (size == "M2.5") return {4,5,6,8,10,12,14,16,18,20,25};
    if (size == "M3")   return {4,5,6,8,10,12,14,16,18,20,22,25,28,30,35,40,45,50,55,60,70};
    if (size == "M4")   return {5,6,8,10,12,14,16,18,20,22,25,28,30,35,40,45,50,55,60,65,70,75,80,90,100};
    if (size == "M5")   return {6,8,10,12,14,16,18,20,22,25,30,35,40,45,50,55,60,65,70,75,80,85,90,95,100,110,120,130,140,150,160,170,180,200};
    if (size == "M6")   return {6,8,10,12,14,16,18,20,22,25,30,35,40,45,50,55,60,65,70,75,80,85,90,95,100,110,120,125,130,140,145,150,160,165,170,175,180,200};
    if (size == "M8")   return {8,10,12,14,16,18,20,22,25,30,35,40,45,50,55,60,65,70,75,80,85,90,95,100,105,110,115,120,125,130,140,145,150,155,160,165,170,180,185,190,200,220};
    if (size == "M10")  return {10,12,14,16,18,20,22,25,30,35,40,45,50,55,60,65,70,75,80,85,90,95,100,105,110,120,125,130,140,150,160,170,180,190,195,200,210,220,230,240,260,265,280,300};
    if (size == "M12")  return {16,20,22,25,30,35,40,45,50,55,60,65,70,75,80,85,90,95,100,105,110,115,120,130,135,140,150,160,170,180,190,200,210,220,230,240,260,280,300};
    if (size == "M16")  return {20,22,25,30,35,40,45,50,55,60,65,70,75,80,85,90,95,100,105,110,120,130,140,150,160,170,180,190,195,200,210,220,230,240,250,260,280,300,340};
    if (size == "M20")  return {30,35,40,45,50,55,60,65,70,75,80,90,100,110,120,130,140,150,160,180,200};
    return {6,8,10,12,14,16,18,20,22,25,30,35,40,45,50,55,60,65,70,75,80,85,90,95,100,110,120,125,130,140,145,150,160,165,170,175,180,200};
}

HardwareSelection selectHardware(SplineShapeType shape, std::string_view type, std::string_view size,
                                 f64 preferredLengthMm) {
    HardwareSelection result;
    result.types = hardwareTypesForShape(shape);
    if (result.types.empty()) return result;
    if (!std::ranges::contains(result.types, type))
        type = shape == SplineShapeType::Bolt ? std::string_view{"DIN 912"} : result.types.front();
    result.type = type;
    result.sizes = hardwareSizesForType(shape, type);
    if (result.sizes.empty()) return result;
    if (!std::ranges::contains(result.sizes, size))
        size = std::ranges::contains(result.sizes, "M6") ? std::string_view{"M6"} : result.sizes.front();
    result.size = size;
    if (shape == SplineShapeType::Bolt) {
        result.lengths = boltLengthsMmForTypeSize(type, size);
        const f64 requested = preferredLengthMm > 0.0 ? preferredLengthMm : 20.0;
        if (!result.lengths.empty())
            result.lengthMm = std::ranges::min(result.lengths, {}, [requested](f64 mm) {
                return std::abs(mm - requested);
            });
    }
    return result;
}

void clampHardwareToCatalogue(ParamSolidDesc& desc) {
    const f64 scToMm = desc.unitScale > 1e-12 ? 1.0 / desc.unitScale : 1000.0;
    const auto choice = selectHardware(desc.shape, desc.hardwareType, desc.hardwareSize,
                                       desc.exactBoltLength.resolve(desc.boltLength, scToMm));
    if (choice.types.empty()) return;
    desc.hardwareType = choice.type;
    desc.hardwareSize = choice.size;
    if (!choice.lengths.empty()) {
        desc.boltLength = choice.lengthMm * desc.unitScale;
        desc.exactBoltLength.record(choice.lengthMm, desc.boltLength);
    }
}

std::string hardwareAutoName(const ParamSolidDesc& desc) {
    if (desc.shape == SplineShapeType::Nut || desc.shape == SplineShapeType::Washer) {
        return desc.hardwareType + " " + desc.hardwareSize;
    }
    if (desc.shape == SplineShapeType::Bolt) {
        const f64 scToMm = (desc.unitScale > 1e-12) ? (1.0 / desc.unitScale) : 1000.0;
        const f64 lenMm = desc.exactBoltLength.resolve(desc.boltLength, scToMm);
        char buf[32];
        if (std::abs(lenMm - std::round(lenMm)) < 1e-6) {
            std::snprintf(buf, sizeof(buf), "%.0f", std::round(lenMm));
        } else {
            std::snprintf(buf, sizeof(buf), "%.1f", lenMm);
        }
        return desc.hardwareType + " " + desc.hardwareSize + "*" + buf;
    }
    return {};
}

std::span<const CarPaintPreset> carPaintPresets() {
    static constexpr CarPaintPreset kPresets[] = {
        {"red",      10.0f,  33.0f, 44.0f},
        {"gold",     52.0f, 100.0f, 37.0f},
        {"blue",    217.0f,  40.0f, 42.0f},
        {"silver",    0.0f,   0.0f, 50.0f},
        {"graphite",  0.0f,   0.0f, 25.0f},
        {"green",    82.0f, 100.0f, 22.0f},
        {"white",     0.0f,   0.0f, 91.0f},
        {"violet",  250.0f,  50.0f, 40.0f},
        {"beige",    40.0f,  30.0f, 60.0f},
        {"black",     0.0f,   0.0f,  8.0f},
    };
    return kPresets;
}

std::string hardwareCatalogueJson() {
    std::string out;
    out.reserve(16384u);
    auto num = [&](f64 v) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.12g", v);
        out += buf;
    };
    auto str = [&](std::string_view s) {
        out += '"';
        out += s;
        out += '"';
    };

    out += "{\"boltLabels\":{";
    struct BoltFamilyMeta {
        const char* code;
        const char* label;
        const char* head;
        const char* drive;
        f64 angle;
        bool point;
        std::span<const DinBoltRow> rows;
    };
    const BoltFamilyMeta kBoltFamilies[] = {
        {"ISO7380", "ISO 7380-1",   "button",      "hex",      0.0,  false, kIsoBolt7380},
        {"DIN7985", "DIN 7985 H",   "pan",         "ph",       0.0,  false, kDinBolt7985},
        {"DIN6921", "DIN 6921",     "flange",      "external", 0.0,  false, kDinBolt6921},
        {"DIN933",  "DIN 933",      "hex",         "external", 0.0,  false, kDinBolt933},
        {"DIN965",  "DIN 965 H",    "countersunk", "ph",       0.0,  false, kDinBolt965},
        {"DIN7991", "DIN 7991",     "countersunk", "hex",      0.0,  false, kDinBolt7991},
        {"DIN912",  "DIN 912",      "cap",         "hex",      0.0,  false, kDinBolt912},
        {"DIN7982", "DIN 7982 C-H", "countersunk", "ph",       80.0, true,  kDinBolt7982},
        {"WoodTX", "Wood TX flange", "flange", "tx",            0.0, true,  kWoodTX},
        {"Confirmat", "Confirmat", "countersunk", "hex",         90.0, false, kConfirmat},
    };
    for (size_t i = 0; i < std::size(kBoltFamilies); ++i) {
        if (i) out += ',';
        str(kBoltFamilies[i].code); out += ':'; str(kBoltFamilies[i].label);
    }

    out += "},\"bolts\":{";
    for (size_t i = 0; i < std::size(kBoltFamilies); ++i) {
        const auto& bf = kBoltFamilies[i];
        if (i) out += ',';
        str(bf.code); out += ":{\"label\":"; str(bf.label);
        out += ",\"head\":"; str(bf.head);
        out += ",\"drive\":"; str(bf.drive);
        if (bf.angle > 0.0) { out += ",\"angle\":"; num(bf.angle); }
        if (bf.point) { out += ",\"point\":true"; }
        out += ",\"rows\":{";
        for (size_t r = 0; r < bf.rows.size(); ++r) {
            if (r) out += ',';
            const auto& row = bf.rows[r];
            str(row.key); out += ":[";
            num(row.d); out += ','; num(row.head); out += ','; num(row.h); out += ',';
            num(row.drive); out += ','; num(row.depth); out += ','; num(row.pitch);
            out += ']';
        }
        out += "},\"lengths\":{";
        for (size_t r = 0; r < bf.rows.size(); ++r) {
            if (r) out += ',';
            const auto& row = bf.rows[r];
            str(row.key); out += ":[";
            const auto lens = boltLengthsMmForTypeSize(bf.label, row.key);
            for (size_t li = 0; li < lens.size(); ++li) {
                if (li) out += ',';
                num(lens[li]);
            }
            out += ']';
        }
        out += "}}";
    }

    out += "},\"nuts\":{";
    out += "\"hex\":{";
    for (size_t i = 0; i < std::size(kDinNutRegular); ++i) {
        if (i) out += ',';
        const auto& r = kDinNutRegular[i];
        str(r.key); out += ":{\"d\":"; num(r.d); out += ",\"s\":"; num(r.s); out += ",\"h\":"; num(r.h); out += '}';
    }
    out += "},\"nyloc\":{";
    for (size_t i = 0; i < std::size(kDinNutSelfLock); ++i) {
        if (i) out += ',';
        const auto& r = kDinNutSelfLock[i];
        str(r.key); out += ":{\"d\":"; num(r.d); out += ",\"s\":"; num(r.s); out += ",\"h\":"; num(r.h); out += ",\"m\":"; num(r.m); out += '}';
    }
    out += "},\"high\":{";
    for (size_t i = 0; i < std::size(kDinNutHigh); ++i) {
        if (i) out += ',';
        const auto& r = kDinNutHigh[i];
        str(r.key); out += ":{\"d\":"; num(r.d); out += ",\"s\":"; num(r.s); out += ",\"h\":"; num(r.h); out += '}';
    }
    out += "},\"flange\":{";
    for (size_t i = 0; i < std::size(kDinNutFlange); ++i) {
        if (i) out += ',';
        const auto& r = kDinNutFlange[i];
        str(r.key); out += ":{\"d\":"; num(r.d); out += ",\"s\":"; num(r.s); out += ",\"h\":"; num(r.h);
        out += ",\"flange\":"; num(r.flange); out += ",\"c\":"; num(r.c); out += '}';
    }
    out += "},\"rivet\":{";
    for (size_t i = 0; i < std::size(kDinRivetNut); ++i) {
        if (i) out += ',';
        const auto& r = kDinRivetNut[i];
        str(r.key); out += ":{\"d\":"; num(r.d); out += ",\"body\":"; num(r.body); out += ",\"L\":"; num(r.L);
        out += ",\"head\":"; num(r.head); out += ",\"K\":"; num(r.K); out += ",\"hole\":"; num(r.hole); out += '}';
    }
    out += "},\"rivet_csk\":{";
    for (size_t i = 0; i < std::size(kDinRivetNutCsk); ++i) {
        if (i) out += ',';
        const auto& r = kDinRivetNutCsk[i];
        str(r.key); out += ":{\"d\":"; num(r.d); out += ",\"body\":"; num(r.body); out += ",\"L\":"; num(r.L);
        out += ",\"head\":"; num(r.head); out += ",\"K\":"; num(r.K); out += ",\"hole\":"; num(r.hole); out += '}';
    }
    out += "},\"insert\":{";
    for (size_t i = 0; i < std::size(kDinInsertNut); ++i) {
        if (i) out += ',';
        const auto& r = kDinInsertNut[i];
        str(r.key); out += ":{\"d\":"; num(r.d); out += ",\"body\":"; num(r.body);
        out += ",\"flange\":"; num(r.flange); out += ",\"h\":"; num(r.h); out += '}';
    }
    out += "},\"tslide\":{";
    for (size_t i = 0; i < std::size(kDinTSlot); ++i) {
        if (i) out += ',';
        const auto& r = kDinTSlot[i];
        str(r.key); out += ":{\"slot\":"; num(r.slot); out += ",\"d\":"; num(r.d); out += ",\"w\":"; num(r.w);
        out += ",\"l\":"; num(r.l); out += ",\"h\":"; num(r.h); out += ",\"h1\":"; num(r.h1);
        out += ",\"crown\":"; num(r.crown); out += ",\"bevel\":"; num(r.bevel); out += '}';
    }
    out += "},\"tswivel\":{";
    for (size_t i = 0; i < std::size(kDinTSwivel); ++i) {
        if (i) out += ',';
        const auto& r = kDinTSwivel[i];
        str(r.key); out += ":{\"slot\":"; num(r.slot); out += ",\"d\":"; num(r.d); out += ",\"w\":"; num(r.w);
        out += ",\"l\":"; num(r.l); out += ",\"h\":"; num(r.h); out += ",\"h1\":"; num(r.h1); out += '}';
    }

    out += "}},\"washers\":{";
    out += "\"DIN125\":{";
    for (size_t i = 0; i < std::size(kDinWasher125); ++i) {
        if (i) out += ',';
        const auto& r = kDinWasher125[i];
        str(r.key); out += ":{\"id\":"; num(r.id); out += ",\"od\":"; num(r.od); out += ",\"t\":"; num(r.t); out += '}';
    }
    out += "},\"DIN9021\":{";
    for (size_t i = 0; i < std::size(kDinWasher9021); ++i) {
        if (i) out += ',';
        const auto& r = kDinWasher9021[i];
        str(r.key); out += ":{\"id\":"; num(r.id); out += ",\"od\":"; num(r.od); out += ",\"t\":"; num(r.t); out += '}';
    }
    out += "},\"DIN6797J\":{";
    for (size_t i = 0; i < std::size(kDinWasher6797J); ++i) {
        if (i) out += ',';
        const auto& r = kDinWasher6797J[i];
        str(r.key); out += ":{\"id\":"; num(r.id); out += ",\"od\":"; num(r.od); out += ",\"t\":"; num(r.t);
        out += ",\"e\":"; num(r.e); out += ",\"teeth\":"; num(static_cast<f64>(r.teeth)); out += '}';
    }
    out += "},\"DIN127A\":{";
    for (size_t i = 0; i < std::size(kDinWasher127A); ++i) {
        if (i) out += ',';
        const auto& r = kDinWasher127A[i];
        str(r.key); out += ":{\"id\":"; num(r.id); out += ",\"od\":"; num(r.od); out += ",\"b\":"; num(r.b);
        out += ",\"t\":"; num(r.t); out += ",\"h\":"; num(r.h); out += '}';
    }

    out += "}},\"nutTypes\":[";
    const auto nTypes = hardwareTypesForShape(SplineShapeType::Nut);
    for (size_t i = 0; i < nTypes.size(); ++i) { if (i) out += ','; str(nTypes[i]); }
    out += "],\"washerTypes\":[";
    const auto wTypes = hardwareTypesForShape(SplineShapeType::Washer);
    for (size_t i = 0; i < wTypes.size(); ++i) { if (i) out += ','; str(wTypes[i]); }

    out += "],\"carPaintPresets\":{";
    const auto carPresets = carPaintPresets();
    for (size_t i = 0; i < carPresets.size(); ++i) {
        if (i) out += ',';
        str(carPresets[i].name); out += ":[";
        num(carPresets[i].h); out += ','; num(carPresets[i].s); out += ','; num(carPresets[i].l);
        out += ']';
    }
    out += "}}";
    return out;
}

} // namespace frame::parametric

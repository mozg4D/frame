#pragma once

#include <array>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace frame {

using u8  = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using i8  = std::int8_t;
using i16 = std::int16_t;
using i32 = std::int32_t;
using i64 = std::int64_t;
using f32 = float;
using f64 = double;

constexpr u32 kInvalidU32 = 0xFFFFFFFFu;
constexpr u64 kInvalidU64 = 0xFFFFFFFFFFFFFFFFull;
// The next integer frame must remain distinct in binary64 and in JavaScript.
inline constexpr f64 kMaxExactTimelineFrame = 9007199254740991.0;

namespace detail {
// SplitMix64 finalizer shared by the stable seed generator and in-memory index.
constexpr u64 mixGuidBits(u64 x) noexcept {
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}
} // namespace detail

// 128-bit stable HASH GUID (compatible with Frame's 16-byte XOR-addressed HASH identity)
struct Guid128 {
    u64 lo = 0;
    u64 hi = 0;

    constexpr bool operator==(const Guid128&) const = default;
    constexpr bool isValid() const { return (lo | hi) != 0; }
    constexpr Guid128 operator^(const Guid128& rhs) const { return {lo ^ rhs.lo, hi ^ rhs.hi}; }

    static Guid128 fromWireBytes(const u8 bytes[16]) {
        u64 a = 0, b = 0;
        for (int i = 0; i < 8; ++i) {
            a |= static_cast<u64>(bytes[i]) << (i * 8);
            b |= static_cast<u64>(bytes[8 + i]) << (i * 8);
        }
        return {a, b};
    }

    void toWireBytes(u8 out[16]) const {
        for (int i = 0; i < 8; ++i) {
            out[i]     = static_cast<u8>((lo >> (i * 8)) & 0xFFu);
            out[8 + i] = static_cast<u8>((hi >> (i * 8)) & 0xFFu);
        }
    }

    static std::optional<Guid128> fromHex(std::string_view hex32) {
        if (hex32.size() != 32) return std::nullopt;
        auto nib = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        };
        u8 bytes[16]{};
        for (int i = 0; i < 16; ++i) {
            const int hiN = nib(hex32[static_cast<size_t>(i * 2)]);
            const int loN = nib(hex32[static_cast<size_t>(i * 2 + 1)]);
            if (hiN < 0 || loN < 0) return std::nullopt;
            bytes[i] = static_cast<u8>((hiN << 4) | loN);
        }
        return fromWireBytes(bytes);
    }

    static constexpr Guid128 fromHexLiteral(std::string_view hex32) {
        auto nib = [](char c) -> u8 {
            if (c >= '0' && c <= '9') return static_cast<u8>(c - '0');
            if (c >= 'a' && c <= 'f') return static_cast<u8>(c - 'a' + 10);
            if (c >= 'A' && c <= 'F') return static_cast<u8>(c - 'A' + 10);
            return 0;
        };
        u64 a = 0, b = 0;
        for (int i = 0; i < 8; ++i) {
            const u8 byteA = static_cast<u8>((nib(hex32[static_cast<size_t>(i * 2)]) << 4) |
                                              nib(hex32[static_cast<size_t>(i * 2 + 1)]));
            const u8 byteB = static_cast<u8>((nib(hex32[static_cast<size_t>((8 + i) * 2)]) << 4) |
                                              nib(hex32[static_cast<size_t>((8 + i) * 2 + 1)]));
            a |= static_cast<u64>(byteA) << (i * 8);
            b |= static_cast<u64>(byteB) << (i * 8);
        }
        return {a, b};
    }

    std::string toHex() const {
        static constexpr char kHex[] = "0123456789abcdef";
        u8 bytes[16]{};
        toWireBytes(bytes);
        std::string out(32, '0');
        for (int i = 0; i < 16; ++i) {
            out[static_cast<size_t>(i * 2)]     = kHex[bytes[i] >> 4];
            out[static_cast<size_t>(i * 2 + 1)] = kHex[bytes[i] & 0x0Fu];
        }
        return out;
    }

    static Guid128 fromSeed(u64 seed) {
        auto splitmix64 = [](u64 x) { return detail::mixGuidBits(x + 0x9e3779b97f4a7c15ull); };
        u64 a = splitmix64(seed);
        u64 b = splitmix64(a ^ 0x517cc1b727220a95ull);
        if ((a | b) == 0) a = 1;
        return {a, b};
    }
};

struct Guid128Hash {
    size_t operator()(const Guid128& g) const noexcept {
        // A padded hexadecimal counter changes the highest wire bytes first.
        // Mix before size_t narrowing and power-of-two bucket selection.
        const u64 bits = g.lo ^ std::rotl(g.hi * 0x9e3779b97f4a7c15ull, 29);
        return static_cast<size_t>(detail::mixGuidBits(bits));
    }
};

constexpr u64 alignUp(u64 value, u64 alignment) {
    return (value + alignment - 1ull) & ~(alignment - 1ull);
}

constexpr u32 alignUpU32(u32 value, u32 alignment) {
    return (value + alignment - 1u) & ~(alignment - 1u);
}

class Clock {
public:
    using Steady = std::chrono::steady_clock;
    static f64 nowSeconds() {
        static const auto t0 = Steady::now();
        return std::chrono::duration<f64>(Steady::now() - t0).count();
    }
    static f64 nowMs() { return nowSeconds() * 1000.0; }
};

namespace detail {
// A pointer into __FILE__ can retain the full build path in the executable.
// Store only the source name and keep the original diagnostic line number.
template<std::size_t N>
struct DiagnosticFile {
    char name[N]{};
    consteval DiagnosticFile(const char (&path)[N]) {
        const auto first = std::string_view(path).find_last_of("/\\") + 1;
        for (auto i = first; i < N; ++i) name[i - first] = path[i];
    }
};
template<DiagnosticFile File>
inline constexpr const char* diagnosticFile = File.name;
} // namespace detail

inline void assertFail(const char* expr, const char* file, int line, const char* msg) {
    std::fprintf(stderr, "[FRAME ASSERT] %s:%d: (%s) %s\n", file, line, expr, msg ? msg : "");
    std::fflush(stderr);
    std::abort();
}

#define FRAME_ASSERT(expr)                                          \
    do {                                                            \
        if (!(expr)) {                                              \
            ::frame::assertFail(#expr, ::frame::detail::diagnosticFile<__FILE__>, __LINE__, nullptr); \
        }                                                           \
    } while (0)

#define FRAME_ASSERT_MSG(expr, msg)                               \
    do {                                                          \
        if (!(expr)) {                                            \
            ::frame::assertFail(#expr, ::frame::detail::diagnosticFile<__FILE__>, __LINE__, msg); \
        }                                                         \
    } while (0)

} // namespace frame

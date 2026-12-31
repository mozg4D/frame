#pragma once

#include "core/types.hpp"

namespace frame {

// One state per stream. Partial writes and contiguous data use the same blocks.
class Sha256 {
public:
    void update(std::span<const u8> data) noexcept;
    std::string hex() const;

private:
    void processBlock(const u8* blk) noexcept;
    std::array<u8, 64> pending{};
    u64 size = 0;
    u32 h[8] = {
        0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,
        0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u
    };
};

inline std::string sha256Hex(const u8* data, size_t len) {
    Sha256 digest;
    digest.update({data, len});
    return digest.hex();
}

} // namespace frame

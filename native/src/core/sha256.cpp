#include "core/sha256.hpp"

#include <algorithm>
#include <cstring>

namespace frame {

void Sha256::processBlock(const u8* blk) noexcept {
    static constexpr u32 kK[64] = {
        0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
        0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
        0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
        0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
        0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
        0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
        0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
        0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
    };
    auto rotr = [](u32 x, u32 n) noexcept { return (x >> n) | (x << (32u - n)); };
    u32 w[64];
    for (u32 i = 0; i < 16u; ++i) {
        w[i] = (static_cast<u32>(blk[i * 4u + 0u]) << 24u) |
               (static_cast<u32>(blk[i * 4u + 1u]) << 16u) |
               (static_cast<u32>(blk[i * 4u + 2u]) << 8u) |
               static_cast<u32>(blk[i * 4u + 3u]);
    }
    for (u32 i = 16u; i < 64u; ++i) {
        const u32 s0 = rotr(w[i - 15u], 7u) ^ rotr(w[i - 15u], 18u) ^ (w[i - 15u] >> 3u);
        const u32 s1 = rotr(w[i - 2u], 17u) ^ rotr(w[i - 2u], 19u) ^ (w[i - 2u] >> 10u);
        w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
    }
    u32 a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (u32 i = 0; i < 64u; ++i) {
        const u32 S1 = rotr(e, 6u) ^ rotr(e, 11u) ^ rotr(e, 25u);
        const u32 ch = (e & f) ^ ((~e) & g);
        const u32 t1 = hh + S1 + ch + kK[i] + w[i];
        const u32 S0 = rotr(a, 2u) ^ rotr(a, 13u) ^ rotr(a, 22u);
        const u32 maj = (a & b) ^ (a & c) ^ (b & c);
        const u32 t2 = S0 + maj;
        hh = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

void Sha256::update(std::span<const u8> data) noexcept {
    if (data.empty()) return;
    const auto used = static_cast<size_t>(size % pending.size());
    size += data.size();
    if (used) {
        const auto n = std::min(data.size(), pending.size() - used);
        std::memcpy(pending.data() + used, data.data(), n);
        if (used + n != pending.size()) return;
        processBlock(pending.data());
        data = data.subspan(n);
    }
    while (data.size() >= pending.size()) {
        processBlock(data.data());
        data = data.subspan(pending.size());
    }
    if (!data.empty()) std::memcpy(pending.data(), data.data(), data.size());
}

std::string Sha256::hex() const {
    Sha256 result = *this;
    u8 tail[128]{};
    const size_t rem = static_cast<size_t>(size % pending.size());
    if (rem) std::memcpy(tail, pending.data(), rem);
    tail[rem] = 0x80u;
    const size_t totalBlocks = (rem < 56u) ? 1u : 2u;
    const u64 bitLen = size * 8ull;
    const size_t lenOff = totalBlocks * 64u - 8u;
    for (u32 i = 0; i < 8u; ++i) tail[lenOff + i] = static_cast<u8>((bitLen >> (56u - i * 8u)) & 0xffu);
    result.processBlock(tail);
    if (totalBlocks == 2u) result.processBlock(tail + 64u);
    char hex[64];
    static constexpr char kHex[] = "0123456789abcdef";
    for (u32 i = 0; i < 8u; ++i) {
        for (u32 j = 0; j < 8u; ++j) {
            hex[i * 8u + j] = kHex[(result.h[i] >> (28u - j * 4u)) & 0xfu];
        }
    }
    return std::string(hex, 64u);
}

} // namespace frame

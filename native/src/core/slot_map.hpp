#pragma once

#include "core/types.hpp"

#include <vector>

namespace frame {

// Generational 32-bit Handle (24-bit index = up to 16,777,215 live items, 8-bit generation)
template <typename Tag>
struct Handle {
    u32 raw = 0;

    static constexpr u32 kIndexBits = 24;
    static constexpr u32 kIndexMask = (1u << kIndexBits) - 1u;

    constexpr bool isValid() const { return raw != 0; }
    constexpr u32 index() const { return (raw & kIndexMask) - 1u; }
    constexpr u8 generation() const { return static_cast<u8>(raw >> kIndexBits); }

    constexpr bool operator==(const Handle&) const = default;

    static constexpr Handle make(u32 idx, u8 gen) {
        return Handle{((idx + 1u) & kIndexMask) | (static_cast<u32>(gen) << kIndexBits)};
    }
    static constexpr Handle invalid() { return Handle{0}; }
};

struct EntityTag {};
struct MeshTag {};
struct MaterialTag {};

using EntityId   = Handle<EntityTag>;
using MeshId     = Handle<MeshTag>;
using MaterialId = Handle<MaterialTag>;

// Sparse-to-dense generational slot allocator (used by SoA SceneStore and asset pools)
template <typename Tag>
class HandlePool {
public:
    struct Slot {
        u32 denseIndex = kInvalidU32;
        u8  generation = 1;
        u8  alive      = 0;
    };

    Handle<Tag> allocate(u32 denseIdx) {
        u32 sparseIdx = 0;
        if (!freeList_.empty()) {
            sparseIdx = freeList_.back();
            freeList_.pop_back();
            Slot& s = slots_[sparseIdx];
            s.denseIndex = denseIdx;
            s.alive = 1;
            return Handle<Tag>::make(sparseIdx, s.generation);
        }
        sparseIdx = static_cast<u32>(slots_.size());
        slots_.push_back(Slot{denseIdx, 1, 1});
        return Handle<Tag>::make(sparseIdx, 1);
    }

    bool isAlive(Handle<Tag> h) const {
        if (!h.isValid()) return false;
        const u32 idx = h.index();
        if (idx >= slots_.size()) return false;
        const Slot& s = slots_[idx];
        return s.alive != 0 && s.generation == h.generation();
    }

    u32 toDense(Handle<Tag> h) const {
        return isAlive(h) ? slots_[h.index()].denseIndex : kInvalidU32;
    }

    void updateDense(Handle<Tag> h, u32 newDenseIdx) {
        FRAME_ASSERT(isAlive(h));
        slots_[h.index()].denseIndex = newDenseIdx;
    }

    void free(Handle<Tag> h) {
        if (!isAlive(h)) return;
        const u32 idx = h.index();
        Slot& s = slots_[idx];
        s.alive = 0;
        s.denseIndex = kInvalidU32;
        s.generation = static_cast<u8>(s.generation + 1u);
        if (s.generation == 0) s.generation = 1;
        freeList_.push_back(idx);
    }

    void reserve(u32 cap) { slots_.reserve(cap); }
    void clear() {
        slots_.clear();
        freeList_.clear();
    }

private:
    std::vector<Slot> slots_;
    std::vector<u32>  freeList_;
};

} // namespace frame

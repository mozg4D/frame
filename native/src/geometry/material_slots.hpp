#pragma once

#include "core/types.hpp"

#include <algorithm>
#include <unordered_map>
#include <variant>
#include <vector>

namespace frame {

// Nonzero slots address the per-mesh palette. Keep the compact representation
// for ordinary meshes and switch the entire channel on its first wide write.
class FaceMaterialSlots {
    using Small = std::vector<u16>;
    using Large = std::vector<u32>;
    std::variant<Small, Large> ids_;

public:
    template<class F> void write(u32 slot, F f) {
        if (auto* v = std::get_if<Small>(&ids_)) {
            if (slot <= UINT16_MAX) return f(*v, static_cast<u16>(slot));
            Large wide;
            wide.reserve(v->capacity());
            wide.assign(v->begin(), v->end());
            ids_ = std::move(wide);
        }
        f(std::get<Large>(ids_), slot);
    }
    template<class F> decltype(auto) visit(F f) { return std::visit(f, ids_); }
    template<class F> decltype(auto) visit(F f) const { return std::visit(f, ids_); }
    bool wide() const { return ids_.index() != 0; }
    size_t size() const { return visit([](auto& v) { return v.size(); }); }
    bool empty() const { return size() == 0; }
    const void* data() const { return visit([](auto& v) -> const void* { return v.data(); }); }
    size_t byteSize() const { return size() * (wide() ? sizeof(u32) : sizeof(u16)); }
    size_t heapBytes() const { return visit([](auto& v) { return v.capacity() * sizeof(v[0]); }); }
    void clear() { if (wide()) ids_.emplace<Small>(); else std::get<Small>(ids_).clear(); }
    void reserve(size_t n) { visit([&](auto& v) { v.reserve(n); }); }
    void resize(size_t n, u32 slot = 0) { write(slot, [&](auto& v, auto s) { v.resize(n, s); }); }
    void assign(size_t n, u32 slot) { clear(); resize(n, slot); }
    FaceMaterialSlots& operator=(std::initializer_list<u32> ids) {
        clear(); reserve(ids.size());
        for (auto id : ids) push_back(id);
        return *this;
    }
    bool operator==(const FaceMaterialSlots& rhs) const {
        if (wide() == rhs.wide()) return ids_ == rhs.ids_;
        if (size() != rhs.size()) return false;
        for (size_t i = 0; i < size(); ++i) if ((*this)[i] != rhs[i]) return false;
        return true;
    }
    u32 operator[](size_t i) const { return visit([&](auto& v) -> u32 { return v[i]; }); }
    void set(size_t i, u32 slot) { write(slot, [&](auto& v, auto s) { v[i] = s; }); }
    void fill(size_t i, size_t count, u32 slot) {
        write(slot, [&](auto& v, auto s) { std::fill_n(v.begin() + i, count, s); });
    }
    void eraseSlot(u32 slot) {
        visit([&](auto& v) { for (auto& id : v) if (id == slot) id = 0; });
    }
    void push_back(u32 slot) { write(slot, [](auto& v, auto s) { v.push_back(s); }); }
};

using MaterialSlotMap = std::unordered_map<u32, u32>;
inline u32 registerMaterialSlot(std::vector<u32>& palette, MaterialSlotMap& slots, u32 id) {
    if (id == kInvalidU32) return 0;
    const auto [entry, add] = slots.try_emplace(id, static_cast<u32>(palette.size() + 1));
    if (add) palette.push_back(id);
    return entry->second;
}

} // namespace frame

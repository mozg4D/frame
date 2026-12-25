#pragma once

#include "scene/scene_store.hpp"

#include "geometry/mesh_edit.hpp"
#include "geometry/spline_edit.hpp"
#include "geometry/uv_tools.hpp"
#include "io/hash_codec.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#ifndef __EMSCRIPTEN__
#include <random>
#endif
#include <unordered_set>

namespace frame::store_detail {

u64 splitMix64(u64 x);

u64 initialEntropySeed(const void* selfPtr);

bool mat4dAlmostEqual(const Mat4d& a, const Mat4d& b, f64 eps = 1e-11);

Mat4d makeMirrorMatrix(u8 axis, f64 offset);

bool evaluatePolygonMorphPreservingVertices(SceneStore& scene, EntityId id, MorphTag& morph, CanonicalMesh& mesh);

// Count allocated payload, including spare capacity, rather than the active
// elements alone. SSO bytes are already inside the owning object/variant.
u64 stringHeapBytes(const std::string& value);

template <typename T>
u64 vectorHeapBytes(const std::vector<T>& values) {
    return static_cast<u64>(values.capacity()) * sizeof(T);
}

u64 splineCageHeapBytes(const SplineCageData& cage);

u64 patchUvHeapBytes(const PatchUvTable& table);

u64 cameraHeapBytes(const CameraParams& camera);

u64 librarySlotHeapBytes(const std::vector<plants::PlantLibrarySlot>& slots);

u64 stockAssetHeapBytes(const StockAssetParams& stock);

u64 plantHeapBytes(const plants::PlantParams& plant);

u64 solidHeapBytes(const parametric::ParamSolidDesc& solid);

u64 paramSplineHeapBytes(const parametric::ParamSplineDesc& spline);

u64 fieldHeapBytes(const FrameFieldEntry& field);

u64 morphHeapBytes(const MorphTag& morph);

u64 authorRecordHeapBytes(const AuthorRecord& rec);

u64 authorEnvelopeHeapBytes(const AuthorEnvelope& env);

u64 physicsHeapBytes(const SplinePhysicsTag& physics);

u64 sceneProgramHeapBytes(const SceneControlProgram& program);

bool guidLess(Guid128 lhs, Guid128 rhs);

struct ScopedHistoryReplay {
    bool& flag;
    bool previous;
    explicit ScopedHistoryReplay(bool& value) : flag(value), previous(value) { flag = true; }
    ~ScopedHistoryReplay() { flag = previous; }
};


bool materialsEqualExact(const MaterialRecord& a, const MaterialRecord& b);

bool materialsMatchAppearance(const MaterialRecord& a, const MaterialRecord& b);

std::string remapGuidHexInText(std::string text,
                               const std::unordered_map<std::string, std::string>& hexMap);

bool materialRecordsEquivalent(const MaterialRecord& a, const MaterialRecord& b);

template <typename MapFn>
inline bool remapOrCompactMeshPalette(CanonicalMesh& cm, MapFn&& mapMat) {
    const size_t oldSz = cm.materialPalette.size();
    if (oldSz == 0u) return false;
    std::vector<u16> slotRemap(oldSz + 1u, 0u);
    std::vector<u32> nextPal;
    nextPal.reserve(oldSz);
    bool changed = false;
    for (size_t pi = 0; pi < oldSz; ++pi) {
        const u32 oldMat = cm.materialPalette[pi];
        const u32 newMat = mapMat(oldMat);
        if (newMat == kInvalidU32) {
            slotRemap[pi + 1u] = 0u;
            changed = true;
        } else {
            if (newMat != oldMat) changed = true;
            nextPal.push_back(newMat);
            const u16 newSlot = static_cast<u16>(nextPal.size());
            slotRemap[pi + 1u] = newSlot;
            if (newSlot != static_cast<u16>(pi + 1u)) changed = true;
        }
    }
    if (!changed) return false;
    cm.materialPalette = std::move(nextPal);
    for (u16& tm : cm.triMaterialIds) {
        tm = (tm < slotRemap.size()) ? slotRemap[tm] : 0u;
    }
    return true;
}

} // namespace frame::store_detail

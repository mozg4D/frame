#include "scene_store_internal.hpp"
#include "material_aliases.hpp"

namespace frame::store_detail {

u64 splitMix64(u64 x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

u64 initialEntropySeed(const void* selfPtr) {
    static std::atomic<u64> sStoreCounter{1};
    const u64 seq = sStoreCounter.fetch_add(1, std::memory_order_relaxed);
    const u64 clk = static_cast<u64>(std::chrono::high_resolution_clock::now().time_since_epoch().count());
    const u64 sys = static_cast<u64>(std::chrono::system_clock::now().time_since_epoch().count());
    u64 ent = splitMix64(clk ^ (sys * 0x9E3779B97F4A7C15ull) ^
                         static_cast<u64>(reinterpret_cast<std::uintptr_t>(selfPtr)) ^ (seq << 32));
#ifndef __EMSCRIPTEN__
    try {
        std::random_device rd;
        const u64 r0 = static_cast<u64>(rd());
        const u64 r1 = static_cast<u64>(rd());
        ent = splitMix64(ent ^ (r0 | (r1 << 32)));
    } catch (...) {
    }
#endif
    return ent ? ent : 1ull;
}

bool mat4dAlmostEqual(const Mat4d& a, const Mat4d& b, f64 eps) {
    for (int i = 0; i < 16; ++i) {
        if (std::abs(a.m[i] - b.m[i]) > eps) return false;
    }
    return true;
}

Mat4d makeMirrorMatrix(u8 axis, f64 offset) {
    Vec3d t{0.0, 0.0, 0.0};
    Vec3d s{1.0, 1.0, 1.0};
    if (axis == 0) { s.x = -1.0; t.x = offset; }
    else if (axis == 1) { s.y = -1.0; t.y = offset; }
    else { s.z = -1.0; t.z = offset; }
    return Mat4d::mulAffine(Mat4d::translation(t), Mat4d::mulAffine(Mat4d::scale(s), Mat4d::translation(-t)));
}

u64 stringHeapBytes(const std::string& value) {
    const auto data = reinterpret_cast<std::uintptr_t>(value.data());
    const auto object = reinterpret_cast<std::uintptr_t>(&value);
    return data >= object && data < object + sizeof(value) ? 0u : value.capacity() + 1u;
}

u64 splineCageHeapBytes(const SplineCageData& cage) {
    u64 bytes = vectorHeapBytes(cage.vertices) + vectorHeapBytes(cage.segments) +
                vectorHeapBytes(cage.sequences) + vectorHeapBytes(cage.freeHandles) +
                vectorHeapBytes(cage.sourceCells);
    for (const auto& vertex : cage.vertices) bytes += stringHeapBytes(vertex.id);
    for (const auto& segment : cage.segments) {
        bytes += stringHeapBytes(segment.id) + stringHeapBytes(segment.sequence);
    }
    for (const auto& sequence : cage.sequences) {
        bytes += stringHeapBytes(sequence.id) + vectorHeapBytes(sequence.segments);
    }
    for (const auto& cell : cage.sourceCells) {
        bytes += vectorHeapBytes(cell.loops);
        for (const auto& loop : cell.loops) bytes += vectorHeapBytes(loop);
    }
    return bytes;
}

u64 patchUvHeapBytes(const PatchUvTable& table) {
    u64 bytes = vectorHeapBytes(table.byIndex);
    for (const auto& loop : table.byIndex) bytes += vectorHeapBytes(loop);
    // Reserve both node links/hash words as well as bucket storage. Unlike
    // vectors, unordered_map does not expose its implementation's node size.
    if (table.byKey.bucket_count() > 1u) bytes += table.byKey.bucket_count() * sizeof(void*);
    bytes += table.byKey.size() * (sizeof(decltype(table.byKey)::value_type) + 2u * sizeof(void*));
    for (const auto& [key, loop] : table.byKey) bytes += stringHeapBytes(key) + vectorHeapBytes(loop);
    return bytes;
}

u64 cameraHeapBytes(const CameraParams& camera) {
    return stringHeapBytes(camera.projection) + stringHeapBytes(camera.environment) + stringHeapBytes(camera.envImagePath);
}

u64 librarySlotHeapBytes(const std::vector<plants::PlantLibrarySlot>& slots) {
    u64 bytes = vectorHeapBytes(slots);
    for (const auto& slot : slots) {
        bytes += stringHeapBytes(slot.uid) + stringHeapBytes(slot.materialUid) + stringHeapBytes(slot.foliage);
    }
    return bytes;
}

u64 stockAssetHeapBytes(const StockAssetParams& stock) {
    return stringHeapBytes(stock.kind) + stringHeapBytes(stock.preset) + stringHeapBytes(stock.pose) +
           librarySlotHeapBytes(stock.librarySlots);
}

u64 plantHeapBytes(const plants::PlantParams& plant) {
    return stringHeapBytes(plant.detail) + librarySlotHeapBytes(plant.librarySlots);
}

u64 solidHeapBytes(const parametric::ParamSolidDesc& solid) {
    return stringHeapBytes(solid.hardwareType) + stringHeapBytes(solid.hardwareSize);
}

u64 paramSplineHeapBytes(const parametric::ParamSplineDesc& spline) {
    return stringHeapBytes(spline.text) + stringHeapBytes(spline.pulleyProfile);
}

u64 fieldHeapBytes(const FrameFieldEntry& field) {
    return stringHeapBytes(field.name) + stringHeapBytes(field.kind) + stringHeapBytes(field.strVal);
}

u64 morphHeapBytes(const MorphTag& morph) {
    u64 bytes = stringHeapBytes(morph.uid) + stringHeapBytes(morph.activePoseId) +
                vectorHeapBytes(morph.restPositions) + vectorHeapBytes(morph.restIndices) +
                vectorHeapBytes(morph.polygonVertexIds) + vectorHeapBytes(morph.polygonLogicalAliases) +
                splineCageHeapBytes(morph.restCage) +
                vectorHeapBytes(morph.poses) + vectorHeapBytes(morph.editSession.origWeights);
    for (const auto& vid : morph.polygonVertexIds) bytes += stringHeapBytes(vid);
    for (const auto& al : morph.polygonLogicalAliases) bytes += vectorHeapBytes(al);
    for (const auto& pose : morph.poses) {
        bytes += stringHeapBytes(pose.id) + stringHeapBytes(pose.name) +
                 vectorHeapBytes(pose.deltas) + vectorHeapBytes(pose.handleDeltas) +
                 vectorHeapBytes(pose.keys) + vectorHeapBytes(pose.curveMeta) +
                 vectorHeapBytes(pose.transformGroups);
        for (const auto& [hKey, _] : pose.handleDeltas) bytes += stringHeapBytes(hKey);
        for (const auto& kf : pose.keys) {
            bytes += vectorHeapBytes(kf.regions);
            for (const auto& r : kf.regions) {
                bytes += vectorHeapBytes(r.ids) + stringHeapBytes(r.supportKey) +
                         vectorHeapBytes(r.frame.anchor.ids) + vectorHeapBytes(r.frame.anchor.w);
                for (const auto& id : r.ids) bytes += stringHeapBytes(id);
            }
        }
        for (const auto& cm : pose.curveMeta) {
            bytes += stringHeapBytes(cm.path) + vectorHeapBytes(cm.keys);
        }
        for (const auto& tg : pose.transformGroups) {
            bytes += vectorHeapBytes(tg.ids) + vectorHeapBytes(tg.frame.anchor.ids) + vectorHeapBytes(tg.frame.anchor.w);
        }
    }
    return bytes;
}

u64 authorRecordHeapBytes(const AuthorRecord& rec) {
    return stringHeapBytes(rec.id) + stringHeapBytes(rec.kind) + stringHeapBytes(rec.format) +
           stringHeapBytes(rec.payload) + stringHeapBytes(rec.name) +
           vectorHeapBytes(rec.rawDataValue) + vectorHeapBytes(rec.rawRefsValue);
}

u64 authorEnvelopeHeapBytes(const AuthorEnvelope& env) {
    u64 bytes = 0;
    if (env.records.bucket_count() > 1u) bytes += env.records.bucket_count() * sizeof(void*);
    bytes += env.records.size() * (sizeof(decltype(env.records)::value_type) + 2u * sizeof(void*));
    for (const auto& [key, rec] : env.records) {
        bytes += stringHeapBytes(key) + authorRecordHeapBytes(rec);
    }
    if (env.retired.bucket_count() > 1u) bytes += env.retired.bucket_count() * sizeof(void*);
    bytes += env.retired.size() * (sizeof(std::string) + 2u * sizeof(void*));
    for (const auto& id : env.retired) bytes += stringHeapBytes(id);
    return bytes;
}

u64 physicsHeapBytes(const SplinePhysicsTag& physics) {
    u64 bytes = vectorHeapBytes(physics.vertexMasses) + vectorHeapBytes(physics.namedMasses) +
                vectorHeapBytes(physics.colliders) + vectorHeapBytes(physics.meshColliders) +
                vectorHeapBytes(physics.colliderEntityGuids) + vectorHeapBytes(physics.restPos) +
                vectorHeapBytes(physics.prevPos) + vectorHeapBytes(physics.vel) +
                vectorHeapBytes(physics.adjOffsets) + vectorHeapBytes(physics.adjData) +
                vectorHeapBytes(physics.starPairs) + vectorHeapBytes(physics.restHandles) +
                vectorHeapBytes(physics.stretchConstraints) + vectorHeapBytes(physics.bendConstraints);
    for (const auto& [name, mass] : physics.namedMasses) bytes += stringHeapBytes(name);
    for (const auto& collider : physics.meshColliders) bytes += vectorHeapBytes(collider.tris);
    return bytes;
}

u64 sceneProgramHeapBytes(const SceneControlProgram& program) {
    u64 bytes = stringHeapBytes(program.id) + stringHeapBytes(program.title) + stringHeapBytes(program.source) +
                vectorHeapBytes(program.widgets) + vectorHeapBytes(program.formulas);
    for (const auto& widget : program.widgets) {
        bytes += stringHeapBytes(widget.id) + stringHeapBytes(widget.label) + stringHeapBytes(widget.kind) +
                 stringHeapBytes(widget.targetEntity) + stringHeapBytes(widget.propertyPath) +
                 stringHeapBytes(widget.command) + stringHeapBytes(widget.formula);
    }
    for (const auto& formula : program.formulas) {
        bytes += stringHeapBytes(formula.targetEntity) + stringHeapBytes(formula.propertyPath) + stringHeapBytes(formula.expression);
    }
    return bytes;
}

bool guidLess(Guid128 lhs, Guid128 rhs) {
    return lhs.hi != rhs.hi ? lhs.hi < rhs.hi : lhs.lo < rhs.lo;
}

bool materialsEqualExact(const MaterialRecord& a, const MaterialRecord& b) {
    return a.name == b.name && a.mapGuids == b.mapGuids && a.mapAssets == b.mapAssets &&
           material_aliases::same(a.toParamsArray(), b.toParamsArray());
}

bool materialsMatchAppearance(const SceneStore& scene, const MaterialRecord& a, const MaterialRecord& b) {
    return material_aliases::same(a.toParamsArray(), b.toParamsArray()) && materialBindingsEqual(scene, a, b);
}

std::string remapGuidHexInText(std::string text,
                               const std::unordered_map<std::string, std::string>& hexMap) {
    if (hexMap.empty() || text.size() < 32u) return text;
    for (const auto& [oldHex, newHex] : hexMap) {
        if (oldHex.size() != 32u || newHex.size() != 32u) continue;
        size_t pos = 0;
        while ((pos = text.find(oldHex, pos)) != std::string::npos) {
            text.replace(pos, 32u, newHex);
            pos += 32u;
        }
    }
    return text;
}

bool materialBindingsEqual(const SceneStore& scene, const MaterialRecord& a, const MaterialRecord& b) {
    if (a.isRuntimeExternal || b.isRuntimeExternal) return false;
    const auto& textures = scene.textureAssets();
    for (u32 slot = 0; slot < kMapSlotCount; ++slot) {
        const auto l = a.mapAssets[slot], r = b.mapAssets[slot];
        if (l >= textures.size() || r >= textures.size()) {
            if (l != r || a.mapGuids[slot] != b.mapGuids[slot]) return false;
        } else if (l != r && (textures[l].path != textures[r].path ||
                              textures[l].encodedBytes != textures[r].encodedBytes)) return false;
    }
    // Material keys are identified by property, independent of track order.
    const auto& animation = scene.animation();
    const auto sameKey = [](const Keyframe& l, const Keyframe& r) {
        return l.frame == r.frame && l.value == r.value && l.interp == r.interp &&
               l.autoTangent == r.autoTangent && l.hasInTangent == r.hasInTangent &&
               l.hasOutTangent == r.hasOutTangent && l.inTangent.x == r.inTangent.x &&
               l.inTangent.y == r.inTangent.y && l.outTangent.x == r.outTangent.x &&
               l.outTangent.y == r.outTangent.y;
    };
    size_t left = 0, right = 0;
    for (const auto& track : animation.tracks()) {
        if (track.targetGuid == b.uid) ++right;
        if (track.targetGuid != a.uid) continue;
        ++left;
        const auto* other = animation.findTrack(b.uid, track.channel, track.propertyPath);
        if (!other || !std::ranges::equal(track.keys, other->keys, sameKey)) return false;
    }
    return left == right;
}

} // namespace frame::store_detail

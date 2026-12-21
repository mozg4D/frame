#include "scene_store_internal.hpp"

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

bool evaluatePolygonMorphPreservingVertices(SceneStore& scene, EntityId id, MorphTag& morph, CanonicalMesh& mesh) {
    const size_t beforeCount = mesh.positions.size();
    if (!morph.enabled || morph.isSplineDomain || morph.restPositions.empty() ||
        beforeCount != morph.restPositions.size()) return false;

    // Evaluate the authored pose without letting its normal pass reorder the
    // vertex domain. Rebuild normals below with explicit corner provenance.
    std::vector<u32> beforeIndices = std::move(mesh.indices);
    if (!morph.evaluatePolygon(mesh)) {
        mesh.indices = std::move(beforeIndices);
        return false;
    }
    mesh.indices = beforeIndices;
    std::vector<Vec3f> orderedPositions = mesh.positions; // Includes unused authored vertices.
    std::vector<Vec3f> orderedNormals(beforeCount, Vec3f{0.0f, 1.0f, 0.0f});
    std::vector<Vec2f> orderedUvs = mesh.uvs;
    std::vector<u32> orderedFlags = mesh.vertexEdgeFlags;
    std::vector<f32> orderedWeights = mesh.vertexSoftWeights;
    const bool hasUvs = orderedUvs.size() == beforeCount;
    const bool hasFlags = orderedFlags.size() == beforeCount;
    const bool hasWeights = orderedWeights.size() == beforeCount;
    std::vector<Vec2f> cornerUvs;
    if (mesh.hasAuthoredUv && hasUvs) {
        cornerUvs.reserve(beforeIndices.size());
        for (u32 vertex : beforeIndices) cornerUvs.push_back(mesh.uvs[vertex]);
    }
    mesh.computeCreaseNormals(cornerUvs);

    std::vector<u32> source(mesh.positions.size(), kInvalidU32);
    for (size_t corner = 0; corner < beforeIndices.size(); ++corner) {
        source[mesh.indices[corner]] = beforeIndices[corner];
    }
    std::vector<u8> primaryUsed(beforeCount, 0u);
    std::vector<u32> remap(mesh.positions.size(), kInvalidU32);
    std::vector<u32> afterVertexToBefore(beforeCount);
    for (u32 vertex = 0; vertex < beforeCount; ++vertex) afterVertexToBefore[vertex] = vertex;
    for (u32 alias = 0; alias < mesh.positions.size(); ++alias) {
        const u32 original = source[alias];
        if (original >= beforeCount) continue;
        if (!primaryUsed[original]) {
            primaryUsed[original] = 1u;
            remap[alias] = original;
            orderedPositions[original] = mesh.positions[alias];
            orderedNormals[original] = mesh.normals[alias];
            if (hasUvs) orderedUvs[original] = mesh.uvs[alias];
            if (hasFlags) orderedFlags[original] = mesh.vertexEdgeFlags[alias];
        } else {
            remap[alias] = static_cast<u32>(orderedPositions.size());
            afterVertexToBefore.push_back(original);
            orderedPositions.push_back(mesh.positions[alias]);
            orderedNormals.push_back(mesh.normals[alias]);
            if (hasUvs) orderedUvs.push_back(mesh.uvs[alias]);
            if (hasFlags) orderedFlags.push_back(mesh.vertexEdgeFlags[alias]);
            if (hasWeights) orderedWeights.push_back(orderedWeights[original]);
        }
    }
    for (u32& index : mesh.indices) index = remap[index];
    mesh.positions = std::move(orderedPositions);
    mesh.normals = std::move(orderedNormals);
    if (hasUvs) mesh.uvs = std::move(orderedUvs);
    if (hasFlags) mesh.vertexEdgeFlags = std::move(orderedFlags);
    if (hasWeights) mesh.vertexSoftWeights = std::move(orderedWeights);

    if (afterVertexToBefore.size() > beforeCount) {
        // A pose can create a genuinely hard edge. Keep its extra shading
        // vertices, and let every new alias follow the same rest/pose domain.
        std::vector<u32> offsets(beforeCount + 1u, 0u);
        for (size_t alias = beforeCount; alias < afterVertexToBefore.size(); ++alias) {
            const u32 original = afterVertexToBefore[alias];
            morph.restPositions.push_back(morph.restPositions[original]);
            ++offsets[original + 1u];
        }
        for (size_t v = 0; v < beforeCount; ++v) offsets[v + 1u] += offsets[v];
        std::vector<u32> cursor = offsets;
        std::vector<u32> aliases(afterVertexToBefore.size() - beforeCount);
        for (u32 alias = static_cast<u32>(beforeCount); alias < afterVertexToBefore.size(); ++alias) {
            aliases[cursor[afterVertexToBefore[alias]]++] = alias;
        }
        for (auto& pose : morph.poses) {
            const size_t authoredDeltas = pose.deltas.size();
            for (size_t d = 0; d < authoredDeltas; ++d) {
                const auto [vertex, delta] = pose.deltas[d];
                if (vertex >= beforeCount) continue;
                for (u32 a = offsets[vertex]; a < offsets[vertex + 1u]; ++a) pose.deltas.emplace_back(aliases[a], delta);
            }
        }
        if (!morph.polygonLogicalAliases.empty()) {
            std::vector<u32> meshToLogical(beforeCount, kInvalidU32);
            for (u32 li = 0; li < morph.polygonLogicalAliases.size(); ++li) {
                for (u32 a : morph.polygonLogicalAliases[li]) {
                    if (a < beforeCount) meshToLogical[a] = li;
                }
            }
            for (size_t alias = beforeCount; alias < afterVertexToBefore.size(); ++alias) {
                const u32 orig = afterVertexToBefore[alias];
                if (orig < beforeCount && meshToLogical[orig] < morph.polygonLogicalAliases.size()) {
                    morph.polygonLogicalAliases[meshToLogical[orig]].push_back(static_cast<u32>(alias));
                }
            }
        }
        morph.restIndices = mesh.indices;
        hash::extendImportedMeshAliases(scene, id, beforeCount, beforeIndices, mesh, afterVertexToBefore);
    }
    mesh.recomputeBounds();
    return true;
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
    u64 bytes = stringHeapBytes(rec.id) + stringHeapBytes(rec.kind) + stringHeapBytes(rec.format) +
                stringHeapBytes(rec.payload) + stringHeapBytes(rec.name) +
                vectorHeapBytes(rec.refsJson) + vectorHeapBytes(rec.rawDataValue) + vectorHeapBytes(rec.rawRefsValue);
    for (const auto& r : rec.refsJson) bytes += stringHeapBytes(r);
    return bytes;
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
    if (a.name != b.name || a.h != b.h || a.s != b.s || a.l != b.l ||
        a.emm != b.emm || a.rough != b.rough || a.metal != b.metal ||
        a.opac != b.opac || a.bump != b.bump || a.ior != b.ior ||
        a.sss != b.sss || a.sssRadius != b.sssRadius ||
        a.heightBump != b.heightBump || a.normalY != b.normalY ||
        a.opacityChannel != b.opacityChannel || a.roughChannel != b.roughChannel ||
        a.metalChannel != b.metalChannel || a.aoChannel != b.aoChannel ||
        a.alphaMode != b.alphaMode || a.alphaCutoff != b.alphaCutoff ||
        a.mapAssets != b.mapAssets || a.mapGuids != b.mapGuids) return false;
    return true;
}

bool materialsMatchAppearance(const MaterialRecord& a, const MaterialRecord& b) {
    if (std::abs(a.h - b.h) > 1e-6 || std::abs(a.s - b.s) > 1e-6 || std::abs(a.l - b.l) > 1e-6 ||
        std::abs(a.emm - b.emm) > 1e-6 || std::abs(a.rough - b.rough) > 1e-6 ||
        std::abs(a.metal - b.metal) > 1e-6 || std::abs(a.opac - b.opac) > 1e-6 ||
        std::abs(a.bump - b.bump) > 1e-6 || std::abs(a.ior - b.ior) > 1e-6 ||
        std::abs(a.sss - b.sss) > 1e-6 || std::abs(a.sssRadius - b.sssRadius) > 1e-6 ||
        std::abs(a.heightBump - b.heightBump) > 1e-6 || a.normalY != b.normalY ||
        a.opacityChannel != b.opacityChannel || a.roughChannel != b.roughChannel ||
        a.metalChannel != b.metalChannel || a.aoChannel != b.aoChannel ||
        a.alphaMode != b.alphaMode || std::abs(a.alphaCutoff - b.alphaCutoff) > 1e-6) return false;
    for (u32 s = 0; s < kMapSlotCount; ++s) {
        if (a.mapAssets[s] != b.mapAssets[s]) return false;
    }
    return true;
}

bool mat4EqualBitwise(const Mat4d& a, const Mat4d& b) {
    for (int i = 0; i < 16; ++i) {
        if (a.m[i] != b.m[i]) return false;
    }
    return true;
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

bool materialRecordsEquivalent(const MaterialRecord& a, const MaterialRecord& b) {
    const auto pa = a.toParamsArray();
    const auto pb = b.toParamsArray();
    for (size_t i = 0; i < pa.size(); ++i) {
        if (std::abs(pa[i] - pb[i]) > 1e-4) return false;
    }
    return a.mapAssets == b.mapAssets;
}

} // namespace frame::store_detail

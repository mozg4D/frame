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

namespace frame {

namespace {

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

bool mat4dAlmostEqual(const Mat4d& a, const Mat4d& b, f64 eps = 1e-11) {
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
        hash::extendImportedMeshAliases(scene, id, beforeCount, beforeIndices, mesh, afterVertexToBefore);
    }
    mesh.recomputeBounds();
    return true;
}

// Count allocated payload, including spare capacity, rather than the active
// elements alone. SSO bytes are already inside the owning object/variant.
u64 stringHeapBytes(const std::string& value) {
    const auto data = reinterpret_cast<std::uintptr_t>(value.data());
    const auto object = reinterpret_cast<std::uintptr_t>(&value);
    return data >= object && data < object + sizeof(value) ? 0u : value.capacity() + 1u;
}

template <typename T>
u64 vectorHeapBytes(const std::vector<T>& values) {
    return static_cast<u64>(values.capacity()) * sizeof(T);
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
                vectorHeapBytes(morph.restPositions) + splineCageHeapBytes(morph.restCage) +
                vectorHeapBytes(morph.poses) + vectorHeapBytes(morph.editSession.origWeights);
    for (const auto& pose : morph.poses) {
        bytes += stringHeapBytes(pose.id) + stringHeapBytes(pose.name) +
                 vectorHeapBytes(pose.deltas) + vectorHeapBytes(pose.handleDeltas) +
                 vectorHeapBytes(pose.rawKeysValue) + vectorHeapBytes(pose.rawCurveMetaValue) +
                 vectorHeapBytes(pose.rawTransformGroupsValue);
        for (const auto& [hKey, _] : pose.handleDeltas) bytes += stringHeapBytes(hKey);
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
                vectorHeapBytes(physics.prevPos) + vectorHeapBytes(physics.restHandles) +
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

struct ScopedHistoryReplay {
    bool& flag;
    bool previous;
    explicit ScopedHistoryReplay(bool& value) : flag(value), previous(value) { flag = true; }
    ~ScopedHistoryReplay() { flag = previous; }
};

} // namespace

u64 canonicalMeshHeapBytes(const CanonicalMesh& mesh) {
    return stringHeapBytes(mesh.name) +
           vectorHeapBytes(mesh.positions) +
           vectorHeapBytes(mesh.normals) +
           vectorHeapBytes(mesh.uvs) +
           vectorHeapBytes(mesh.indices) +
           vectorHeapBytes(mesh.vertexEdgeFlags) +
           vectorHeapBytes(mesh.vertexSoftWeights) +
           vectorHeapBytes(mesh.triEdgeFlags) +
           vectorHeapBytes(mesh.triCurvatureMask) +
           vectorHeapBytes(mesh.triCellIds) +
           vectorHeapBytes(mesh.triMaterialIds) +
           vectorHeapBytes(mesh.materialPalette);
}

u64 morphTagHeapBytes(const MorphTag& morph) {
    return morphHeapBytes(morph);
}

u64 snapshotHeapBytes(const EntitySnapshot& snap) {
    u64 bytes = stringHeapBytes(snap.name) + splineCageHeapBytes(snap.splineData.cage) +
                patchUvHeapBytes(snap.splinePatchParams.patchUV) + stringHeapBytes(snap.instanceParams.externalFile) +
                cameraHeapBytes(snap.cameraParams) + solidHeapBytes(snap.paramSolidDesc) +
                paramSplineHeapBytes(snap.paramSplineDesc) + plantHeapBytes(snap.plantParams) +
                stockAssetHeapBytes(snap.stockAssetParams) + vectorHeapBytes(snap.opaqueObjectParams) +
                morphHeapBytes(snap.morphTag) + physicsHeapBytes(snap.physicsTag) +
                vectorHeapBytes(snap.materialTags) + vectorHeapBytes(snap.curvatureTags) +
                authorEnvelopeHeapBytes(snap.authorEnvelope);
    for (const auto& tag : snap.materialTags) {
        bytes += vectorHeapBytes(tag.faceIndices) + vectorHeapBytes(tag.cellIndices);
    }
    for (const auto& ct : snap.curvatureTags) {
        bytes += vectorHeapBytes(ct.maskedFaces) + canonicalMeshHeapBytes(ct.sourceBackup);
    }
    if (snap.quadPatchTag.sourceBackup) {
        bytes += sizeof(CanonicalMesh) + canonicalMeshHeapBytes(*snap.quadPatchTag.sourceBackup);
    }
    if (snap.quadPatchTag.cachedBvh) {
        bytes += sizeof(cad::QuadPatchGpuBvh) +
                 vectorHeapBytes(snap.quadPatchTag.cachedBvh->nodes) +
                 vectorHeapBytes(snap.quadPatchTag.cachedBvh->tris);
    }
    if (snap.quadPatchTag.liveCage) {
        bytes += sizeof(SplineCageData) + splineCageHeapBytes(*snap.quadPatchTag.liveCage);
    }
    return bytes;
}

u64 HistoryEntry::approxBytes() const {
    // Every vector element occupies sizeof(HistoryOp), even if its active
    // alternative is only a transform. The variant's inline objects must not
    // then be added again: only their separately allocated payload is counted.
    u64 total = sizeof(HistoryEntry) + stringHeapBytes(label) + vectorHeapBytes(ops) + vectorHeapBytes(textureLeases);
    for (const auto& op : ops) {
        std::visit([&](const auto& item) {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, TransformDeltaEntry>) {
                total += vectorHeapBytes(item.items);
            } else if constexpr (std::is_same_v<T, HistoryEntityCreateOp>) {
                total += snapshotHeapBytes(item.snap);
            } else if constexpr (std::is_same_v<T, HistoryEntityDeleteOp>) {
                total += snapshotHeapBytes(item.snap) + vectorHeapBytes(item.detachedChildren) + vectorHeapBytes(item.detachedChildLocals);
            } else if constexpr (std::is_same_v<T, HistoryBatchDeleteOp>) {
                total += vectorHeapBytes(item.records);
            } else if constexpr (std::is_same_v<T, HistoryEntityMetaOp>) {
                std::visit([&](const auto& pay) {
                    using P = std::decay_t<decltype(pay)>;
                    if constexpr (std::is_same_v<P, MetaBeforeAfter<std::string>>) {
                        total += stringHeapBytes(pay.before) + stringHeapBytes(pay.after);
                    } else if constexpr (std::is_same_v<P, MetaBeforeAfter<InstanceParams>>) {
                        total += stringHeapBytes(pay.before.externalFile) + stringHeapBytes(pay.after.externalFile);
                    } else if constexpr (std::is_same_v<P, MetaBeforeAfter<CameraParams>>) {
                        total += cameraHeapBytes(pay.before) + cameraHeapBytes(pay.after);
                    } else if constexpr (std::is_same_v<P, MetaBeforeAfter<SplineNodeData>>) {
                        total += splineCageHeapBytes(pay.before.cage) + splineCageHeapBytes(pay.after.cage);
                    } else if constexpr (std::is_same_v<P, MetaBeforeAfter<SplinePatchParams>>) {
                        total += patchUvHeapBytes(pay.before.patchUV) + patchUvHeapBytes(pay.after.patchUV);
                    } else if constexpr (std::is_same_v<P, MetaBeforeAfter<parametric::ParamSolidDesc>>) {
                        total += solidHeapBytes(pay.before) + solidHeapBytes(pay.after);
                    } else if constexpr (std::is_same_v<P, MetaBeforeAfter<parametric::ParamSplineDesc>>) {
                        total += paramSplineHeapBytes(pay.before) + paramSplineHeapBytes(pay.after);
                    } else if constexpr (std::is_same_v<P, MetaBeforeAfter<plants::PlantParams>>) {
                        total += plantHeapBytes(pay.before) + plantHeapBytes(pay.after);
                    }
                }, item.payload);
            } else if constexpr (std::is_same_v<T, HistoryMaterialOp>) {
                total += stringHeapBytes(item.beforeMat.name) + stringHeapBytes(item.afterMat.name);
            } else if constexpr (std::is_same_v<T, HistoryCustomOp>) {
                total += item.approxBytes + vectorHeapBytes(item.textureLeases) + vectorHeapBytes(item.meshLeases);
            }
        }, op);
    }
    return total;
}

bool HistoryEntry::isTransformOnly() const {
    return !ops.empty() && std::all_of(ops.begin(), ops.end(), [](const HistoryOp& op) {
        return std::holds_alternative<TransformDeltaEntry>(op);
    });
}

SceneStore::SceneStore() : nextGuidSeed_(initialEntropySeed(this)) {}

Guid128 SceneStore::allocateFreshGuid() {
    for (u32 guard = 0; guard < 1024u; ++guard) {
        const u64 s = splitMix64(nextGuidSeed_++);
        const Guid128 g = Guid128::fromSeed(s);
        if (g.isValid() && !guidMap_.contains(g) && !materialGuidMap_.contains(g) && !assetGuidMap_.contains(g)) {
            return g;
        }
    }
    return Guid128::fromSeed(splitMix64(nextGuidSeed_++));
}

namespace {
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
} // namespace

// =============================================================================
// SceneClipboard
// =============================================================================

bool SceneClipboard::copySelected(const SceneStore& scene) {
    entries_.clear();
    frozenMeshes_.clear();
    frozenMaterials_.clear();
    frozenTextures_.clear();
    frozenRootAuthorRecords_.clear();
    const auto roots = scene.selectedRoots();
    if (roots.empty()) return false;

    std::unordered_set<u32> captured;
    std::unordered_set<Guid128, Guid128Hash> capturedTextures;
    auto freezeMaterialById = [&](u32 matId) {
        if (matId == kInvalidU32 || matId >= scene.materials().size()) return;
        if (frozenMaterials_.contains(matId)) return;
        MaterialRecord material = scene.materials()[matId];
        for (u32 slot = 0; slot < kMapSlotCount; ++slot) {
            u32 assetIndex = material.mapAssets[slot];
            if (assetIndex >= scene.textureAssets().size() && material.mapGuids[slot].isValid()) {
                assetIndex = scene.findTextureAssetByGuid(material.mapGuids[slot]);
            }
            if (assetIndex >= scene.textureAssets().size()) continue;
            const auto& asset = scene.textureAssets()[assetIndex];
            material.mapGuids[slot] = asset.uid;
            if (capturedTextures.insert(asset.uid).second) frozenTextures_.push_back(asset);
        }
        frozenMaterials_.emplace(matId, std::move(material));
    };

    const std::vector<CanonicalMesh>* srcMeshes = scene.canonicalMeshes();
    auto captureTree = [&](auto& self, EntityId id, bool isRoot) -> void {
        if (!scene.isAlive(id) || !captured.insert(id.raw).second) return;
        EntitySnapshot snap = scene.snapshotEntity(id);
        if (isRoot) {
            // Preserve world frame for top-level clipboard items so Paste works even if original parent is deleted!
            const u32 s = scene.toDense(id);
            snap.local      = scene.worldTransforms()[s];
            snap.parentGuid = Guid128{};
        }
        // Freeze canonical mesh geometry directly inside SceneClipboard (independent of scene & survives New/Open!)
        if (snap.meshIndex != kInvalidU32) {
            if (srcMeshes && snap.meshIndex < srcMeshes->size()) {
                const u32 frozenKey = static_cast<u32>(frozenMeshes_.size());
                CanonicalMesh frozenCopy = (*srcMeshes)[snap.meshIndex];
                for (u32 pm : frozenCopy.materialPalette) freezeMaterialById(pm);
                frozenMeshes_.emplace(frozenKey, std::move(frozenCopy));
                snap.meshIndex = frozenKey;
            } else {
                const u32 frozenIdx = scene.cloneMeshIndex(snap.meshIndex);
                if (frozenIdx != kInvalidU32) snap.meshIndex = frozenIdx;
            }
        }
        // Camera environments may reference an embedded asset by path without
        // a material map. Preserve that payload across source prune/New/Open.
        if (snap.hasCamera && !snap.cameraParams.envImagePath.empty()) {
            for (const auto& asset : scene.textureAssets()) {
                if (asset.path != snap.cameraParams.envImagePath) continue;
                if (capturedTextures.insert(asset.uid).second) frozenTextures_.push_back(asset);
                break;
            }
        }
        // Freeze assigned (or root-inherited) material appearance AND masked material tags at Copy time!
        const u32 matToFreeze = (snap.materialId != kInvalidU32)
                                    ? snap.materialId
                                    : (isRoot ? scene.effectiveMaterialId(id) : kInvalidU32);
        if (matToFreeze != kInvalidU32 && matToFreeze < scene.materials().size()) {
            snap.materialId = matToFreeze;
            freezeMaterialById(matToFreeze);
        }
        for (const auto& tg : snap.materialTags) {
            freezeMaterialById(tg.materialId);
        }
        entries_.push_back(std::move(snap));
        for (EntityId child : scene.childrenOf(id)) {
            self(self, child, false);
        }
    };

    for (EntityId root : roots) {
        captureTree(captureTree, root, true);
    }
    // Capture transitive root authorData records referencing any copied entity GUID
    if (const AuthorEnvelope* rootEnv = scene.authorData().find(Guid128{})) {
        std::unordered_set<std::string> copiedHex;
        for (const auto& e : entries_) copiedHex.insert(e.guid.toHex());
        for (const auto& [recId, rec] : rootEnv->records) {
            (void)recId;
            bool referenced = false;
            for (const auto& rj : rec.refsJson) {
                for (const auto& h : copiedHex) {
                    if (rj.find(h) != std::string::npos) { referenced = true; break; }
                }
                if (referenced) break;
            }
            if (referenced) frozenRootAuthorRecords_.push_back(rec);
        }
    }
    std::sort(frozenTextures_.begin(), frozenTextures_.end(), [&](const auto& a, const auto& b) {
        return scene.findTextureAssetByGuid(a.uid) < scene.findTextureAssetByGuid(b.uid);
    });
    return !entries_.empty();
}

std::vector<EntityId> SceneClipboard::paste(SceneStore& scene, bool recordUndo) const {
    std::vector<EntityId> newRoots;
    if (entries_.empty()) return newRoots;

    // Remap every captured GUID to a fresh GUID so multiple pastes produce independent hierarchies
    std::unordered_map<Guid128, Guid128, Guid128Hash> guidRemap;
    std::unordered_map<std::string, std::string> hexGuidRemap;
    guidRemap.reserve(entries_.size());
    for (const auto& e : entries_) {
        const Guid128 fresh = scene.allocateFreshGuid();
        guidRemap.emplace(e.guid, fresh);
        hexGuidRemap.emplace(e.guid.toHex(), fresh.toHex());
    }

    // Reject pasting an Instance whose external source object is absent from the destination scene (AGENTS.md:227)
    for (const auto& e : entries_) {
        if (e.hasInstance && e.instanceParams.sourceGuid.isValid()) {
            if (!guidRemap.contains(e.instanceParams.sourceGuid) &&
                !scene.findByGuid(e.instanceParams.sourceGuid).isValid()) {
                return newRoots;
            }
        }
    }

    // Unite paste parenting rule (index.html:35446-35461):
    // If a single Unite is selected, or all selected roots share a parent inside a Unite ancestor,
    // parent pasted roots under that target while preserving clipboard world poses!
    EntityId unitePasteTarget = EntityId::invalid();
    {
        const auto curSelRoots = scene.selectedRoots();
        if (curSelRoots.size() == 1u && scene.isAlive(curSelRoots[0]) &&
            scene.kinds()[scene.toDense(curSelRoots[0])] == EntityKind::Unite) {
            unitePasteTarget = curSelRoots[0];
        } else if (!curSelRoots.empty()) {
            EntityId commonParent = scene.parentOf(curSelRoots[0]);
            bool sameParent = commonParent.isValid();
            for (size_t i = 1; i < curSelRoots.size() && sameParent; ++i) {
                if (scene.parentOf(curSelRoots[i]) != commonParent) sameParent = false;
            }
            if (sameParent) {
                for (EntityId anc = commonParent; anc.isValid() && scene.isAlive(anc); anc = scene.parentOf(anc)) {
                    if (scene.kinds()[scene.toDense(anc)] == EntityKind::Unite) {
                        unitePasteTarget = commonParent;
                        break;
                    }
                }
            }
        }
    }
    const Guid128 unitePasteParentGuid = unitePasteTarget.isValid()
                                             ? scene.guids()[scene.toDense(unitePasteTarget)]
                                             : Guid128{};
    const bool uniteParentIsCloner = unitePasteTarget.isValid() &&
                                     scene.kinds()[scene.toDense(unitePasteTarget)] == EntityKind::Cloner;
    const Mat4d invUniteParentWorld = (unitePasteTarget.isValid() && !uniteParentIsCloner)
                                          ? Mat4d::inverseAffine(scene.computeLiveWorldTransform(scene.toDense(unitePasteTarget)))
                                          : Mat4d::identity();

    std::vector<Guid128> beforeSelGuids;
    for (EntityId sid : scene.selectedEntities()) {
        if (scene.isAlive(sid)) beforeSelGuids.push_back(scene.guids()[scene.toDense(sid)]);
    }

    HistoryEntry hist{};
    hist.label = "Paste";

    // The clipboard owns Copy-time image payloads independently of the source
    // scene's compactable asset table. Reuse an identical live asset, otherwise
    // publish a fresh identity without replacing another owner's texture.
    std::unordered_map<std::string, Guid128> environmentSources;
    for (const auto& entry : entries_) {
        if (!entry.hasCamera || entry.cameraParams.envImagePath.empty()) continue;
        for (const auto& asset : frozenTextures_) {
            if (asset.path == entry.cameraParams.envImagePath) {
                environmentSources.emplace(asset.path, asset.uid);
                break;
            }
        }
    }
    std::unordered_map<std::string, std::string> environmentPathRemap;
    std::unordered_map<Guid128, u32, Guid128Hash> textureRemap;
    for (const auto& asset : frozenTextures_) {
        const auto environment = environmentSources.find(asset.path);
        const bool cameraImage = environment != environmentSources.end() && environment->second == asset.uid;
        const bool pathConflict = cameraImage && !asset.encodedBytes.empty() &&
            std::any_of(scene.textureAssets().begin(), scene.textureAssets().end(), [&](const auto& live) {
                return live.path == asset.path && (live.encodedBytes != asset.encodedBytes ||
                       live.width != asset.width || live.height != asset.height);
            });
        u32 index = scene.findTextureAssetByGuid(asset.uid);
        if (index < scene.textureAssets().size()) {
            const auto& live = scene.textureAssets()[index];
            if (!pathConflict && live.path == asset.path && live.encodedBytes == asset.encodedBytes &&
                live.width == asset.width && live.height == asset.height) {
                textureRemap.emplace(asset.uid, index);
                if (cameraImage) environmentPathRemap.emplace(asset.path, live.path);
                continue;
            }
        }
        TextureAssetRecord restored = asset;
        if (index < scene.textureAssets().size()) restored.uid = {};
        if (pathConflict) {
            do {
                restored.uid = scene.allocateFreshGuid();
                const size_t dot = asset.path.find_last_of('.');
                const size_t slash = asset.path.find_last_of("/\\");
                const std::string extension = dot != std::string::npos &&
                    (slash == std::string::npos || dot > slash) ? asset.path.substr(dot) : std::string{};
                restored.path = "frame-clipboard/" + restored.uid.toHex() + extension;
            } while (std::any_of(scene.textureAssets().begin(), scene.textureAssets().end(), [&](const auto& live) {
                return live.path == restored.path;
            }));
        }
        index = scene.addTextureAsset(std::move(restored));
        textureRemap.emplace(asset.uid, index);
        if (cameraImage) environmentPathRemap.emplace(asset.path, scene.textureAssets()[index].path);
    }

    // Share existing live materials (AGENTS.md:155: Copies share material assets, NEVER duplicate immutable Default!);
    // recreate from frozen snapshot ONLY when the material is absent from the destination scene (deleted / New / Open).
    std::unordered_map<u32, u32> matIdRemap;
    if (!frozenMaterials_.empty()) {
        std::vector<u32> matKeys;
        matKeys.reserve(frozenMaterials_.size());
        for (const auto& [k, _] : frozenMaterials_) matKeys.push_back(k);
        std::sort(matKeys.begin(), matKeys.end());
        for (u32 origMatId : matKeys) {
            MaterialRecord mCopy = frozenMaterials_.at(origMatId);
            for (u32 slot = 0; slot < kMapSlotCount; ++slot) {
                const auto it = textureRemap.find(mCopy.mapGuids[slot]);
                mCopy.mapAssets[slot] = it != textureRemap.end() ? it->second : kInvalidU32;
                if (it != textureRemap.end()) mCopy.mapGuids[slot] = scene.textureAssets()[it->second].uid;
            }
            if (origMatId == 0u && mCopy.name == "Default") {
                const u32 defId = scene.ensureDefaultMaterial();
                matIdRemap.emplace(origMatId, defId);
                continue;
            }
            u32 matchedId = kInvalidU32;
            if (mCopy.uid.isValid()) {
                const u32 byUid = scene.findMaterialByGuid(mCopy.uid);
                if (byUid < scene.materials().size() && !scene.isDefaultMaterial(byUid)) {
                    matchedId = byUid;
                }
            }
            if (matchedId == kInvalidU32) {
                for (u32 mi = 0; mi < scene.materials().size(); ++mi) {
                    if (scene.isDefaultMaterial(mi)) continue;
                    if (materialsMatchAppearance(scene.materials()[mi], mCopy)) {
                        matchedId = mi;
                        break;
                    }
                }
            }
            if (matchedId != kInvalidU32) {
                matIdRemap.emplace(origMatId, matchedId);
                continue;
            }
            mCopy.uid = scene.allocateFreshGuid();
            const u32 newMatId = scene.addMaterial(mCopy);
            matIdRemap.emplace(origMatId, newMatId);
            if (recordUndo) {
                hist.ops.push_back(HistoryMaterialOp{newMatId, true, {}, mCopy});
            }
        }
    }

    std::vector<EntityId> created;
    created.reserve(entries_.size());

    for (const auto& orig : entries_) {
        EntitySnapshot copy = orig;
        copy.guid = guidRemap[orig.guid];
        copy.siblingOrder = kInvalidSiblingOrder;
        if (orig.parentGuid.isValid()) {
            if (auto it = guidRemap.find(orig.parentGuid); it != guidRemap.end()) {
                copy.parentGuid = it->second;
            } else {
                copy.parentGuid = Guid128{};
            }
        } else if (unitePasteParentGuid.isValid()) {
            copy.parentGuid = unitePasteParentGuid;
            if (!uniteParentIsCloner) {
                copy.local = Mat4d::mulAffine(invUniteParentWorld, orig.local);
            }
        }
        // Remap internal object references (Instance, Target, Surface Cloner, AuthorData) via object-only guidRemap
        if (copy.hasInstance && copy.instanceParams.sourceGuid.isValid()) {
            if (auto it = guidRemap.find(copy.instanceParams.sourceGuid); it != guidRemap.end()) {
                copy.instanceParams.sourceGuid = it->second;
            }
        }
        if (copy.hasTarget && copy.targetParams.targetGuid.isValid()) {
            if (auto it = guidRemap.find(copy.targetParams.targetGuid); it != guidRemap.end()) {
                copy.targetParams.targetGuid = it->second;
            }
        }
        if (copy.hasCloner && copy.clonerParams.targetGuid.isValid()) {
            if (auto it = guidRemap.find(copy.clonerParams.targetGuid); it != guidRemap.end()) {
                copy.clonerParams.targetGuid = it->second;
            }
        }
        if (copy.hasAuthorData) {
            for (auto& [rid, rec] : copy.authorEnvelope.records) {
                (void)rid;
                for (auto& rj : rec.refsJson) rj = remapGuidHexInText(std::move(rj), hexGuidRemap);
            }
        }
        // Remap frozen material IDs and regenerate fresh unique MaterialFaceTag::tagUid values!
        if (copy.materialId != kInvalidU32) {
            if (auto mit = matIdRemap.find(copy.materialId); mit != matIdRemap.end()) {
                copy.materialId = mit->second;
                if (copy.materialId < scene.materials().size()) {
                    copy.colorRgba8 = scene.materials()[copy.materialId].previewRgba8();
                }
            }
        }
        for (auto& tg : copy.materialTags) {
            tg.tagUid = scene.allocateFreshGuid();
            if (auto mit = matIdRemap.find(tg.materialId); mit != matIdRemap.end()) {
                tg.materialId = mit->second;
            }
        }
        if (copy.hasCamera) {
            if (const auto it = environmentPathRemap.find(copy.cameraParams.envImagePath); it != environmentPathRemap.end()) {
                copy.cameraParams.envImagePath = it->second;
            }
        }
        // Materialize an independent copy of the frozen mesh into destination scene (survives New/Open!)
        if (copy.meshIndex != kInvalidU32) {
            if (auto fit = frozenMeshes_.find(copy.meshIndex); fit != frozenMeshes_.end()) {
                CanonicalMesh meshCopy = fit->second;
                for (u32& pm : meshCopy.materialPalette) {
                    if (auto mit = matIdRemap.find(pm); mit != matIdRemap.end()) pm = mit->second;
                }
                const u32 appended = scene.appendCanonicalMesh(std::move(meshCopy));
                if (appended != kInvalidU32) copy.meshIndex = appended;
                else {
                    const u32 clonedIdx = scene.cloneMeshIndex(copy.meshIndex);
                    if (clonedIdx != kInvalidU32) copy.meshIndex = clonedIdx;
                }
            } else {
                const u32 clonedIdx = scene.cloneMeshIndex(copy.meshIndex);
                if (clonedIdx != kInvalidU32) copy.meshIndex = clonedIdx;
            }
        }
        copy.flags &= static_cast<u8>(~(kEntitySelected | kEntityHovered));
        const EntityId nid = scene.restoreEntitySnapshot(copy);
        if (nid.isValid()) {
            created.push_back(nid);
            if (!orig.parentGuid.isValid()) newRoots.push_back(nid);
            if (recordUndo) {
                hist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(nid)});
            }
        }
    }

    // Clone transitive root authorData closure with fresh root IDs and remapped object references
    if (!frozenRootAuthorRecords_.empty()) {
        std::vector<std::string> addedRootIds;
        for (const auto& rec : frozenRootAuthorRecords_) {
            AuthorRecord cloned = rec;
            cloned.id = rec.id + "_" + scene.allocateFreshGuid().toHex().substr(0, 8);
            for (auto& rj : cloned.refsJson) rj = remapGuidHexInText(std::move(rj), hexGuidRemap);
            std::string err;
            if (scene.authorData().replace(Guid128{}, std::move(cloned), 0, &err)) {
                addedRootIds.push_back(rec.id);
            }
        }
    }

    if (!newRoots.empty()) {
        scene.setSelection(newRoots);
    }
    if (recordUndo && !hist.ops.empty()) {
        std::vector<Guid128> afterSelGuids;
        for (EntityId sid : newRoots) {
            if (scene.isAlive(sid)) afterSelGuids.push_back(scene.guids()[scene.toDense(sid)]);
        }
        HistoryCustomOp selOp{};
        selOp.approxBytes = (beforeSelGuids.size() + afterSelGuids.size()) * sizeof(Guid128) + 64u;
        selOp.undoFn = [&scene, beforeSelGuids]() {
            std::vector<EntityId> ids;
            for (const Guid128& g : beforeSelGuids) {
                const EntityId eid = scene.findByGuid(g);
                if (eid.isValid() && scene.isAlive(eid)) ids.push_back(eid);
            }
            scene.setSelection(ids);
        };
        selOp.redoFn = [&scene, afterSelGuids]() {
            std::vector<EntityId> ids;
            for (const Guid128& g : afterSelGuids) {
                const EntityId eid = scene.findByGuid(g);
                if (eid.isValid() && scene.isAlive(eid)) ids.push_back(eid);
            }
            scene.setSelection(ids);
        };
        hist.ops.push_back(std::move(selOp));
        scene.commitHistory(std::move(hist));
    }
    return newRoots;
}

// =============================================================================
// SceneStore Core
// =============================================================================

void SceneStore::reserve(u32 cap) {
    handles_.reserve(cap);
    entityIds_.reserve(cap);
    guids_.reserve(cap);
    kinds_.reserve(cap);
    parentSlots_.reserve(cap);
    depths_.reserve(cap);
    localTransforms_.reserve(cap);
    localPivots_.reserve(cap);
    worldTransforms_.reserve(cap);
    localSpheres_.reserve(cap);
    meshIndices_.reserve(cap);
    materialIds_.reserve(cap);
    colorRgba8_.reserve(cap);
    roughness8_.reserve(cap);
    metallic8_.reserve(cap);
    matTypes_.reserve(cap);
    flags_.reserve(cap);
    dirtyTransform_.reserve(cap);
    dirtyGpu_.reserve(cap);
    names_.reserve(cap);
    siblingOrders_.reserve(cap);
    guidMap_.reserve(cap);
}

void SceneStore::clear() {
    handles_.clear();
    entityIds_.clear();
    guids_.clear();
    kinds_.clear();
    parentSlots_.clear();
    depths_.clear();
    localTransforms_.clear();
    localPivots_.clear();
    worldTransforms_.clear();
    localSpheres_.clear();
    meshIndices_.clear();
    materialIds_.clear();
    colorRgba8_.clear();
    roughness8_.clear();
    metallic8_.clear();
    matTypes_.clear();
    flags_.clear();
    dirtyTransform_.clear();
    dirtyGpu_.clear();
    names_.clear();
    instanceParams_.clear();
    symmetryParams_.clear();
    clonerParams_.clear();
    lightParams_.clear();
    activeSymOcc_ = {};
    lastEvaluatedOccurrences_.clear();
    siblingOrders_.clear();
    nextSiblingOrder_      = 16;
    hasCustomSiblingOrder_ = false;
    cameraParams_.clear();
    cameraNavRevisions_.clear();
    splineData_.clear();
    splinePatchParams_.clear();
    targetParams_.clear();
    extrudeParams_.clear();
    latheParams_.clear();
    sweepParams_.clear();
    booleanParams_.clear();
    uniteParams_.clear();
    paramSolidDescs_.clear();
    paramSplineDescs_.clear();
    plantParams_.clear();
    stockAssetParams_.clear();
    plantMatBindings_.clear();
    extrudeDefaultPivotSet_.clear();
    morphTags_.clear();
    physicsTags_.clear();
    curvatureTags_.clear();
    quadPatchTags_.clear();
    pendingQuadPatchRestores_.clear();
    materialTags_.clear();
    entityErrors_.clear();
    opaqueObjectParams_.clear();
    doc_.reset();
    authorData_.clear();
    fields_.clear();
    programs_.clear();
    unknownHashRecords_.clear();
    savedShadingMode_ = 2u; // Solid+Isoparms default
    savedDisplayUnit_ = 2u; // Millimeters default
    savedActiveViewIndex_ = 0u;
    savedSingleView_ = true;
    savedRescaleUnit_ = 2u;
    savedHashCamera_.clear();
    animation_.clear();
    cadGeneratorRevision_    = 1;
    lastCadEvalGenRev_       = 0;
    lastCadEvalStructRev_    = 0;
    lastCadEvalTransformRev_ = 0;
    pendingAutoLodEntities_.clear();
    depthOrder_.clear();
    levelOffsets_.clear();
    childOffsets_.clear();
    childSlots_.clear();
    childIndexRevision_ = 0;
    hierarchyWork_.clear();
    dirtyTransformList_.clear();
    dirtyGpuList_.clear();
    guidMap_.clear();
    clearMaterials();
    clearHistory();
    primarySelected_ = EntityId::invalid();
    hovered_ = EntityId::invalid();
    selectedCount_ = 0;
    selectedList_.clear();
    ++selectionRevision_;
    isolated_ = false;
    isolatedEntityRaw_.clear();
    depthOrderDirty_ = true;
    allTransformsDirty_ = true;
    fullGpuUploadPending_ = true;
    ++structureRevision_;
    ++transformRevision_;
    ++visibilityRevision_;
    ++lightRevision_;
    ++documentGeneration_;
}

void SceneStore::clearMaterials() {
    materials_.clear();
    textureAssets_.clear();
    materialGuidMap_.clear();
    assetGuidMap_.clear();
    hiddenTextureCards_.clear();
    historyTextureBytes_ = 0;
    ++materialRevision_;
}

Mat4d SceneStore::initialCubicProjectionForWorld(const Mat4d& world) {
    Mat4d linear = world;
    linear.m[12] = 0.0;
    linear.m[13] = 0.0;
    linear.m[14] = 0.0;
    const Mat4d axes = Mat4d::polarDecomposeBasis(linear);
    const Mat4d invLin = Mat4d::inverseAffine(linear);
    return Mat4d::mulAffine(invLin, axes);
}

u32 SceneStore::addTextureAsset(TextureAssetRecord asset) {
    if (!asset.uid.isValid()) {
        asset.uid = allocateFreshGuid();
    }
    hiddenTextureCards_.erase(asset.uid);
    if (auto it = assetGuidMap_.find(asset.uid); it != assetGuidMap_.end()) {
        textureAssets_[it->second] = std::move(asset);
        refreshHistoryTextureBytes();
        if (!historyReplay_) enforceHistoryBudget();
        ++materialRevision_;
        return it->second;
    }
    const u32 idx = static_cast<u32>(textureAssets_.size());
    assetGuidMap_.emplace(asset.uid, idx);
    textureAssets_.push_back(std::move(asset));
    refreshHistoryTextureBytes();
    if (!historyReplay_) enforceHistoryBudget();
    ++materialRevision_;
    return idx;
}

u32 SceneStore::deduplicateOrAddTextureAsset(TextureAssetRecord asset) {
    for (u32 i = 0; i < static_cast<u32>(textureAssets_.size()); ++i) {
        const auto& existing = textureAssets_[i];
        if (!asset.path.empty() && !existing.path.empty() && existing.path == asset.path &&
            (asset.encodedBytes.empty() || existing.encodedBytes.empty() || existing.encodedBytes == asset.encodedBytes)) {
            hiddenTextureCards_.erase(existing.uid);
            return i;
        }
        if (!asset.encodedBytes.empty() && existing.encodedBytes == asset.encodedBytes &&
            (asset.path.empty() || existing.path == asset.path)) {
            hiddenTextureCards_.erase(existing.uid);
            return i;
        }
    }
    return addTextureAsset(std::move(asset));
}

bool SceneStore::isTextureReferencedLive(u32 assetIdx) const {
    if (assetIdx >= textureAssets_.size()) return false;
    const Guid128 guid = textureAssets_[assetIdx].uid;
    for (const auto& mat : materials_) {
        for (u32 s = 0; s < kMapSlotCount; ++s) {
            if (mat.mapAssets[s] == assetIdx || (guid.isValid() && mat.mapGuids[s] == guid)) return true;
        }
    }
    const std::string& path = textureAssets_[assetIdx].path;
    if (!path.empty()) {
        for (const auto& [rawId, cam] : cameraParams_) {
            (void)rawId;
            if (cam.environment == "image" && cam.envImagePath == path) return true;
        }
    }
    return false;
}

void SceneStore::setTextureCardHidden(Guid128 guid, bool hidden) {
    if (!guid.isValid()) return;
    if (hidden) hiddenTextureCards_.insert(guid);
    else hiddenTextureCards_.erase(guid);
    ++materialRevision_;
}

u32 SceneStore::findTextureAssetByGuid(Guid128 guid) const {
    auto it = assetGuidMap_.find(guid);
    return it != assetGuidMap_.end() ? it->second : kInvalidU32;
}

u32 SceneStore::ensureDefaultMaterial() {
    if (isDefaultMaterial(0u)) return 0u;
    MaterialRecord def{};
    def.uid  = allocateFreshGuid();
    def.name = "Default";
    def.h = 0.0; def.s = 0.0; def.l = 50.0;
    def.emm = 0.0; def.rough = 50.0; def.metal = 0.0;
    def.opac = 0.0; def.bump = 0.0;
    def.ior = 1.5; def.sss = 0.0; def.sssRadius = 1.0;

    if (materials_.empty()) {
        return addMaterial(std::move(def));
    }

    materials_.insert(materials_.begin(), std::move(def));
    materialGuidMap_.clear();
    for (u32 i = 0; i < static_cast<u32>(materials_.size()); ++i) {
        materialGuidMap_[materials_[i].uid] = i;
    }
    for (u32 i = 0; i < count(); ++i) {
        if (materialIds_[i] != kInvalidU32) {
            ++materialIds_[i];
            markDirtySlot(i);
        }
    }
    for (auto& [rawId, tags] : materialTags_) {
        (void)rawId;
        for (auto& tg : tags) {
            if (tg.materialId != kInvalidU32) ++tg.materialId;
        }
    }
    for (auto& [rawId, bind] : plantMatBindings_) {
        (void)rawId;
        if (bind.barkMatId != kInvalidU32) ++bind.barkMatId;
        if (bind.foliageMatId != kInvalidU32) ++bind.foliageMatId;
    }
    if (canonicalMeshesMut_) {
        for (auto& m : *canonicalMeshesMut_) {
            for (u32& gMid : m.materialPalette) {
                if (gMid != kInvalidU32) ++gMid;
            }
        }
    }
    fullGpuUploadPending_ = true;
    ++materialRevision_;
    ++meshPaletteRevision_;
    return 0u;
}

u32 SceneStore::addMaterial(MaterialRecord mat) {
    captureMaterialTextureGuids(mat);
    if (!mat.uid.isValid()) {
        mat.uid = allocateFreshGuid();
    }
    if (auto it = materialGuidMap_.find(mat.uid); it != materialGuidMap_.end()) {
        materials_[it->second] = std::move(mat);
        refreshHistoryTextureBytes();
        if (!historyReplay_) enforceHistoryBudget();
        ++materialRevision_;
        return it->second;
    }
    const u32 idx = static_cast<u32>(materials_.size());
    materialGuidMap_.emplace(mat.uid, idx);
    materials_.push_back(std::move(mat));
    refreshHistoryTextureBytes();
    if (!historyReplay_) enforceHistoryBudget();
    ++materialRevision_;
    return idx;
}

u32 SceneStore::addMaterialWithUndo(MaterialRecord mat) {
    const u32 idx = addMaterial(std::move(mat));
    HistoryEntry h{};
    h.label = "Add Material";
    h.ops.push_back(HistoryMaterialOp{idx, true, MaterialRecord{}, materials_[idx]});
    commitHistory(std::move(h));
    return idx;
}

void SceneStore::updateMaterial(u32 materialId, const MaterialRecord& mat) {
    if (materialId >= materials_.size()) return;
    if (isDefaultMaterial(materialId)) return; // Frame contract: Default material is strictly immutable!
    const Guid128 oldUid = materials_[materialId].uid;
    materials_[materialId] = mat;
    if (!materials_[materialId].uid.isValid()) materials_[materialId].uid = oldUid;
    captureMaterialTextureGuids(materials_[materialId]);
    materialGuidMap_.erase(oldUid);
    materialGuidMap_[materials_[materialId].uid] = materialId;
    refreshHistoryTextureBytes();
    if (!historyReplay_) enforceHistoryBudget();
    ++materialRevision_;
}

void SceneStore::updateMaterialWithUndo(u32 materialId, const MaterialRecord& beforeMat, const MaterialRecord& afterMat) {
    if (materialId >= materials_.size() || isDefaultMaterial(materialId)) return;
    if (materialsEqualExact(beforeMat, afterMat)) return;
    // Keep the before-image's resources until the new history entry owns its
    // leases; a budget check in updateMaterial must not retire them midway.
    ScopedHistoryReplay pendingHistory(historyReplay_);
    updateMaterial(materialId, afterMat);
    HistoryEntry h{};
    h.label = "Edit Material";
    h.ops.push_back(HistoryMaterialOp{materialId, false, beforeMat, materials_[materialId]});
    commitHistory(std::move(h));
}

u32 SceneStore::duplicateMaterialWithUndo(u32 materialId) {
    if (materialId >= materials_.size()) return kInvalidU32;
    MaterialRecord copy = materials_[materialId];
    copy.uid  = Guid128{};
    copy.name = copy.name + " Copy";
    return addMaterialWithUndo(std::move(copy));
}

bool SceneStore::renameMaterialWithUndo(u32 materialId, std::string newName) {
    if (materialId >= materials_.size() || newName.empty()) return false;
    if (isDefaultMaterial(materialId)) return false;
    if (materials_[materialId].name == newName) return false;
    const MaterialRecord before = materials_[materialId];
    MaterialRecord after = before;
    after.name = std::move(newName);
    updateMaterialWithUndo(materialId, before, after);
    return true;
}

bool SceneStore::setMaterialMapAssetWithUndo(u32 materialId, u32 mapSlot, u32 assetIdx) {
    if (materialId >= materials_.size() || isDefaultMaterial(materialId) || mapSlot >= kMapSlotCount || assetIdx >= textureAssets_.size()) return false;
    const MaterialRecord before = materials_[materialId];
    MaterialRecord after = before;
    const bool unpackingMr = (mapSlot == kMapRough || mapSlot == kMapMetal) && before.mapAssets[kMapMetalRough] != kInvalidU32;
    if (!unpackingMr &&
        before.mapAssets[mapSlot] == assetIdx &&
        before.mapGuids[mapSlot] == textureAssets_[assetIdx].uid) {
        return true;
    }
    if (unpackingMr) {
        const u32 mrIdx = before.mapAssets[kMapMetalRough];
        const Guid128 mrGuid = (mrIdx < textureAssets_.size()) ? textureAssets_[mrIdx].uid : before.mapGuids[kMapMetalRough];
        if (after.mapAssets[kMapRough] == kInvalidU32) {
            after.mapAssets[kMapRough] = mrIdx;
            after.mapGuids[kMapRough]  = mrGuid;
            after.roughChannel         = 1u;
        }
        if (after.mapAssets[kMapMetal] == kInvalidU32) {
            after.mapAssets[kMapMetal] = mrIdx;
            after.mapGuids[kMapMetal]  = mrGuid;
            after.metalChannel         = 2u;
        }
        after.mapAssets[kMapMetalRough] = kInvalidU32;
        after.mapGuids[kMapMetalRough]  = Guid128{};
    }
    if (mapSlot == kMapNormal && before.mapAssets[kMapNormal] == kInvalidU32 && before.bump <= 0.0) {
        after.bump = 100.0;
    }
    after.mapAssets[mapSlot] = assetIdx;
    after.mapGuids[mapSlot]  = textureAssets_[assetIdx].uid;
    const Guid128 assignedGuid = textureAssets_[assetIdx].uid;
    const bool wasHidden = assignedGuid.isValid() && hiddenTextureCards_.contains(assignedGuid);
    if (wasHidden) hiddenTextureCards_.erase(assignedGuid);

    ScopedHistoryReplay pendingHistory(historyReplay_);
    updateMaterial(materialId, after);
    HistoryEntry h{};
    h.label = "Assign Texture Map";
    h.ops.push_back(HistoryMaterialOp{materialId, false, before, materials_[materialId]});
    if (wasHidden) {
        HistoryCustomOp visOp{};
        visOp.approxBytes = 64u;
        visOp.undoFn = [this, assignedGuid]() { hiddenTextureCards_.insert(assignedGuid); ++materialRevision_; };
        visOp.redoFn = [this, assignedGuid]() { hiddenTextureCards_.erase(assignedGuid); ++materialRevision_; };
        h.ops.push_back(std::move(visOp));
    }
    commitHistory(std::move(h));
    return true;
}

bool SceneStore::clearMaterialMapWithUndo(u32 materialId, u32 mapSlot) {
    if (materialId >= materials_.size() || isDefaultMaterial(materialId) || mapSlot >= kMapSlotCount) return false;
    const MaterialRecord before = materials_[materialId];
    const bool backedByMr = (mapSlot == kMapRough || mapSlot == kMapMetal) &&
                            before.mapAssets[mapSlot] == kInvalidU32 &&
                            before.mapAssets[kMapMetalRough] != kInvalidU32;
    if (before.mapAssets[mapSlot] == kInvalidU32 && !backedByMr) return false;

    MaterialRecord after = before;
    std::vector<u32> clearedAssets;
    auto noteCleared = [&](u32 ai) {
        if (ai < textureAssets_.size() &&
            std::find(clearedAssets.begin(), clearedAssets.end(), ai) == clearedAssets.end()) {
            clearedAssets.push_back(ai);
        }
    };

    if ((mapSlot == kMapRough || mapSlot == kMapMetal) && before.mapAssets[kMapMetalRough] != kInvalidU32) {
        const u32 mrIdx = before.mapAssets[kMapMetalRough];
        const Guid128 mrGuid = (mrIdx < textureAssets_.size()) ? textureAssets_[mrIdx].uid : before.mapGuids[kMapMetalRough];
        noteCleared(mrIdx);
        if (after.mapAssets[kMapRough] == kInvalidU32) {
            after.mapAssets[kMapRough] = mrIdx;
            after.mapGuids[kMapRough]  = mrGuid;
            after.roughChannel         = 1u;
        }
        if (after.mapAssets[kMapMetal] == kInvalidU32) {
            after.mapAssets[kMapMetal] = mrIdx;
            after.mapGuids[kMapMetal]  = mrGuid;
            after.metalChannel         = 2u;
        }
        after.mapAssets[kMapMetalRough] = kInvalidU32;
        after.mapGuids[kMapMetalRough]  = Guid128{};
    }

    const bool sharedColorAlpha =
        before.mapAssets[kMapColor] != kInvalidU32 &&
        before.mapAssets[kMapOpacity] == before.mapAssets[kMapColor] &&
        before.opacityChannel == 3u;
    noteCleared(after.mapAssets[mapSlot]);
    after.mapAssets[mapSlot] = kInvalidU32;
    after.mapGuids[mapSlot]  = Guid128{};

    if (mapSlot == kMapOpacity && sharedColorAlpha) {
        after.alphaMode = 1u; // Explicit clear of shared color alpha keeps color RGB opaque.
    } else if (mapSlot == kMapColor && sharedColorAlpha) {
        noteCleared(after.mapAssets[kMapOpacity]);
        after.mapAssets[kMapOpacity] = kInvalidU32;
        after.mapGuids[kMapOpacity]  = Guid128{};
    }

    ScopedHistoryReplay pendingHistory(historyReplay_);
    updateMaterial(materialId, after);

    // Hide any texture card whose LAST live reference was explicitly cleared (restorable via Undo!).
    std::vector<Guid128> newlyHidden;
    for (u32 ai : clearedAssets) {
        if (ai < textureAssets_.size() && !isTextureReferencedLive(ai)) {
            const Guid128 g = textureAssets_[ai].uid;
            if (g.isValid() && !hiddenTextureCards_.contains(g)) {
                hiddenTextureCards_.insert(g);
                newlyHidden.push_back(g);
            }
        }
    }

    HistoryEntry h{};
    h.label = "Clear Texture Map";
    h.ops.push_back(HistoryMaterialOp{materialId, false, before, materials_[materialId]});
    if (!newlyHidden.empty()) {
        HistoryCustomOp visOp{};
        visOp.approxBytes = 64u + vectorHeapBytes(newlyHidden);
        visOp.textureLeases = newlyHidden;
        visOp.undoFn = [this, newlyHidden]() {
            for (const Guid128& g : newlyHidden) hiddenTextureCards_.erase(g);
            ++materialRevision_;
        };
        visOp.redoFn = [this, newlyHidden]() {
            for (const Guid128& g : newlyHidden) hiddenTextureCards_.insert(g);
            ++materialRevision_;
        };
        h.ops.push_back(std::move(visOp));
    }
    commitHistory(std::move(h));
    return true;
}

bool SceneStore::setMaterialMapChannelWithUndo(u32 materialId, u32 mapSlot, u8 channel) {
    if (materialId >= materials_.size() || isDefaultMaterial(materialId)) return false;
    if (channel > 4u) return false;
    const MaterialRecord before = materials_[materialId];
    MaterialRecord after = before;
    bool changed = false;
    if (mapSlot == kMapOpacity && after.opacityChannel != channel) { after.opacityChannel = channel; changed = true; }
    else if (mapSlot == kMapRough && after.roughChannel != channel) { after.roughChannel = channel; changed = true; }
    else if (mapSlot == kMapMetal && after.metalChannel != channel) { after.metalChannel = channel; changed = true; }
    else if (mapSlot == kMapAo && after.aoChannel != channel) { after.aoChannel = channel; changed = true; }
    if (!changed) return false;
    updateMaterialWithUndo(materialId, before, after);
    return true;
}

namespace {
bool materialRecordsEquivalent(const MaterialRecord& a, const MaterialRecord& b) {
    const auto pa = a.toParamsArray();
    const auto pb = b.toParamsArray();
    for (size_t i = 0; i < pa.size(); ++i) {
        if (std::abs(pa[i] - pb[i]) > 1e-4) return false;
    }
    return a.mapAssets == b.mapAssets;
}
} // namespace

u32 SceneStore::findIdenticalMaterial(u32 matId, bool includeDefault) const {
    if (matId >= materials_.size()) return kInvalidU32;
    const u32 start = includeDefault ? 0u : 1u;
    for (u32 i = start; i < materials_.size(); ++i) {
        if (i == matId) continue;
        if (materialRecordsEquivalent(materials_[i], materials_[matId])) return i;
    }
    return kInvalidU32;
}

u32 SceneStore::countMaterialUsers(u32 matId) const {
    if (matId >= materials_.size()) return 0u;
    u32 users = 0u;
    for (u32 i = 0; i < count(); ++i) {
        if (materialIds_[i] == matId) ++users;
    }
    for (const auto& [rawId, tags] : materialTags_) {
        for (const auto& tg : tags) {
            if (tg.materialId == matId) ++users;
        }
    }
    return users;
}

u32 SceneStore::beginAutoSplitMaterialEdit(u32 matId,
                                           std::span<const EntityId> targetEntities,
                                           std::vector<std::pair<EntityId, u32>>& outBeforeAssigns) {
    outBeforeAssigns.clear();
    if (matId >= materials_.size()) return kInvalidU32;

    std::vector<EntityId> validTargets;
    validTargets.reserve(targetEntities.size());
    for (EntityId eid : targetEntities) {
        if (!isAlive(eid)) continue;
        const u32 sl = handles_.toDense(eid);
        const u32 curM = materialIds_[sl];
        if (curM == matId || (isDefaultMaterial(matId) && curM == kInvalidU32)) {
            validTargets.push_back(eid);
        }
    }

    const bool mustSplitDefault = isDefaultMaterial(matId);
    const u32  totalUsers       = countMaterialUsers(matId);
    const bool sharedWithOthers = !validTargets.empty() && (totalUsers > static_cast<u32>(validTargets.size()));
    if (!mustSplitDefault && !sharedWithOthers) return kInvalidU32;

    MaterialRecord cloned = materials_[matId];
    cloned.uid  = Guid128{};
    cloned.name = "mat" + std::to_string(materials_.size());
    const u32 tempId = addMaterial(std::move(cloned));

    for (EntityId eid : validTargets) {
        const u32 sl = handles_.toDense(eid);
        outBeforeAssigns.emplace_back(eid, materialIds_[sl]);
        materialIds_[sl] = tempId;
        markDirtySlot(sl);
    }
    if (!outBeforeAssigns.empty()) fullGpuUploadPending_ = true;
    ++materialRevision_;
    return tempId;
}

void SceneStore::rollbackAutoSplitMaterialEdit(u32 tempMatId,
                                               std::span<const std::pair<EntityId, u32>> beforeAssigns) {
    for (const auto& [eid, prevMat] : beforeAssigns) {
        if (!isAlive(eid)) continue;
        const u32 sl = handles_.toDense(eid);
        materialIds_[sl] = prevMat;
        markDirtySlot(sl);
    }
    if (tempMatId < materials_.size() && !isDefaultMaterial(tempMatId)) {
        materials_.erase(materials_.begin() + tempMatId);
        materialGuidMap_.clear();
        for (u32 i = 0; i < materials_.size(); ++i) materialGuidMap_[materials_[i].uid] = i;
        for (u32 i = 0; i < count(); ++i) {
            if (materialIds_[i] == tempMatId) {
                materialIds_[i] = kInvalidU32;
                markDirtySlot(i);
            } else if (materialIds_[i] != kInvalidU32 && materialIds_[i] > tempMatId) {
                --materialIds_[i];
                markDirtySlot(i);
            }
        }
        for (auto it = materialTags_.begin(); it != materialTags_.end();) {
            auto& tags = it->second;
            for (auto tit = tags.begin(); tit != tags.end();) {
                if (tit->materialId == tempMatId) tit = tags.erase(tit);
                else {
                    if (tit->materialId != kInvalidU32 && tit->materialId > tempMatId) --tit->materialId;
                    ++tit;
                }
            }
            if (tags.empty()) it = materialTags_.erase(it);
            else ++it;
        }
        for (auto& [rawId, bind] : plantMatBindings_) {
            (void)rawId;
            if (bind.barkMatId == tempMatId) bind.barkMatId = kInvalidU32;
            else if (bind.barkMatId != kInvalidU32 && bind.barkMatId > tempMatId) --bind.barkMatId;
            if (bind.foliageMatId == tempMatId) bind.foliageMatId = kInvalidU32;
            else if (bind.foliageMatId != kInvalidU32 && bind.foliageMatId > tempMatId) --bind.foliageMatId;
        }
        if (canonicalMeshesMut_) {
            bool palMod = false;
            for (auto& m : *canonicalMeshesMut_) {
                for (u32& gMid : m.materialPalette) {
                    if (gMid == tempMatId) { gMid = 0u; palMod = true; }
                    else if (gMid != kInvalidU32 && gMid > tempMatId) { --gMid; palMod = true; }
                }
            }
            if (palMod) ++meshPaletteRevision_;
        }
    }
    fullGpuUploadPending_ = true;
    ++materialRevision_;
}

u32 SceneStore::commitAutoSplitMaterialEdit(u32 tempMatId,
                                            u32 origMatId,
                                            std::span<const std::pair<EntityId, u32>> beforeAssigns) {
    if (tempMatId >= materials_.size()) return origMatId;

    // Auto-rejoin if edited material matches an existing material (including Default or origMatId!)
    const u32 matchId = findIdenticalMaterial(tempMatId, true);
    if (matchId != kInvalidU32) {
        const u32 finalId = (matchId > tempMatId) ? (matchId - 1u) : matchId;
        rollbackAutoSplitMaterialEdit(tempMatId, beforeAssigns);
        if (finalId != origMatId && !beforeAssigns.empty()) {
            std::vector<EntityId> targets;
            targets.reserve(beforeAssigns.size());
            for (const auto& [eid, pm] : beforeAssigns) targets.push_back(eid);
            setEntityMaterialWithUndo(targets, finalId);
        }
        return finalId;
    }

    // Material genuinely diverged -> commit ONE unified Undo entry covering split creation + assignment!
    MaterialRecord finalMat = materials_[tempMatId];
    captureMaterialTextureGuids(finalMat);
    std::vector<std::pair<Guid128, u32>> beforeGuidAssigns;
    beforeGuidAssigns.reserve(beforeAssigns.size());
    for (const auto& [eid, prevMat] : beforeAssigns) {
        if (isAlive(eid)) beforeGuidAssigns.emplace_back(guids_[handles_.toDense(eid)], prevMat);
    }

    HistoryCustomOp cop{};
    cop.approxBytes = sizeof(MaterialRecord) * 2u + stringHeapBytes(finalMat.name) +
                      beforeGuidAssigns.size() * sizeof(decltype(beforeGuidAssigns)::value_type) * 2u + 128u;
    cop.textureLeases = materialTextureLeases(std::span<const MaterialRecord>(&finalMat, 1u));
    cop.undoFn = [this, tempMatId, beforeGuidAssigns]() {
        std::vector<std::pair<EntityId, u32>> live;
        live.reserve(beforeGuidAssigns.size());
        for (const auto& [g, pm] : beforeGuidAssigns) {
            EntityId eid = findByGuid(g);
            if (eid.isValid()) live.emplace_back(eid, pm);
        }
        rollbackAutoSplitMaterialEdit(tempMatId, live);
    };
    cop.redoFn = [this, tempMatId, finalMat, beforeGuidAssigns]() {
        const u32 insertIdx = std::min<u32>(tempMatId, static_cast<u32>(materials_.size()));
        MaterialRecord restored = finalMat;
        resolveMaterialTextureGuids(restored);
        materials_.insert(materials_.begin() + insertIdx, std::move(restored));
        materialGuidMap_.clear();
        for (u32 i = 0; i < materials_.size(); ++i) materialGuidMap_[materials_[i].uid] = i;
        for (u32 i = 0; i < count(); ++i) {
            if (materialIds_[i] != kInvalidU32 && materialIds_[i] >= insertIdx) {
                ++materialIds_[i];
                markDirtySlot(i);
            }
        }
        for (auto& [rawId, tags] : materialTags_) {
            (void)rawId;
            for (auto& tg : tags) {
                if (tg.materialId != kInvalidU32 && tg.materialId >= insertIdx) ++tg.materialId;
            }
        }
        for (auto& [rawId, bind] : plantMatBindings_) {
            (void)rawId;
            if (bind.barkMatId != kInvalidU32 && bind.barkMatId >= insertIdx) ++bind.barkMatId;
            if (bind.foliageMatId != kInvalidU32 && bind.foliageMatId >= insertIdx) ++bind.foliageMatId;
        }
        if (canonicalMeshesMut_) {
            bool palMod = false;
            for (auto& m : *canonicalMeshesMut_) {
                for (u32& gMid : m.materialPalette) {
                    if (gMid != kInvalidU32 && gMid >= insertIdx) { ++gMid; palMod = true; }
                }
            }
            if (palMod) ++meshPaletteRevision_;
        }
        for (const auto& [g, pm] : beforeGuidAssigns) {
            (void)pm;
            EntityId eid = findByGuid(g);
            if (eid.isValid()) {
                const u32 sl = handles_.toDense(eid);
                materialIds_[sl] = insertIdx;
                markDirtySlot(sl);
            }
        }
        fullGpuUploadPending_ = true;
        ++materialRevision_;
    };
    commitHistory(HistoryEntry{"Split & Edit Material", {std::move(cop)}});
    return tempMatId;
}

u32 SceneStore::deduplicateMaterialIfIdenticalWithUndo(u32 matId) {
    if (matId >= materials_.size() || isDefaultMaterial(matId)) return matId;
    const u32 matchId = findIdenticalMaterial(matId, true);
    if (matchId == kInvalidU32) return matId;

    const u32 finalId = (matchId > matId) ? (matchId - 1u) : matchId;
    auto beforeMats = materials_;
    for (auto& material : beforeMats) captureMaterialTextureGuids(material);
    std::vector<std::pair<Guid128, u32>> beforeAssigns;
    beforeAssigns.reserve(count());
    for (u32 i = 0; i < count(); ++i) {
        if (materialIds_[i] != kInvalidU32) beforeAssigns.emplace_back(guids_[i], materialIds_[i]);
    }
    auto beforeFaceTags = materialTags_;
    auto beforePlantBinds = plantMatBindings_;
    std::vector<std::pair<u32, std::vector<u32>>> beforeMeshPalettes;
    if (canonicalMeshesMut_) {
        for (u32 mi = 0; mi < static_cast<u32>(canonicalMeshesMut_->size()); ++mi) {
            if (!(*canonicalMeshesMut_)[mi].materialPalette.empty()) {
                beforeMeshPalettes.emplace_back(mi, (*canonicalMeshesMut_)[mi].materialPalette);
            }
        }
    }

    auto applyMerge = [this](u32 removeIdx, u32 targetAfterRemove) {
        if (removeIdx >= materials_.size()) return;
        materials_.erase(materials_.begin() + removeIdx);
        materialGuidMap_.clear();
        for (u32 i = 0; i < materials_.size(); ++i) materialGuidMap_[materials_[i].uid] = i;
        auto remapIdx = [&](u32 mid) -> u32 {
            if (mid == kInvalidU32) return kInvalidU32;
            if (mid == removeIdx) return targetAfterRemove;
            return (mid > removeIdx) ? (mid - 1u) : mid;
        };
        for (u32 i = 0; i < count(); ++i) {
            const u32 nm = remapIdx(materialIds_[i]);
            if (nm != materialIds_[i]) {
                materialIds_[i] = nm;
                markDirtySlot(i);
            }
        }
        for (auto& [rawId, tags] : materialTags_) {
            (void)rawId;
            for (auto& tg : tags) tg.materialId = remapIdx(tg.materialId);
        }
        for (auto& [rawId, bind] : plantMatBindings_) {
            (void)rawId;
            bind.barkMatId    = remapIdx(bind.barkMatId);
            bind.foliageMatId = remapIdx(bind.foliageMatId);
        }
        if (canonicalMeshesMut_) {
            bool palMod = false;
            for (auto& m : *canonicalMeshesMut_) {
                for (u32& gMid : m.materialPalette) {
                    const u32 nm = remapIdx(gMid);
                    if (nm != gMid) { gMid = nm; palMod = true; }
                }
            }
            if (palMod) ++meshPaletteRevision_;
        }
        fullGpuUploadPending_ = true;
        ++materialRevision_;
    };

    applyMerge(matId, finalId);
    HistoryCustomOp cop{};
    cop.approxBytes = vectorHeapBytes(beforeMats) + vectorHeapBytes(beforeAssigns) + 256u;
    for (const auto& m : beforeMats) cop.approxBytes += stringHeapBytes(m.name);
    cop.textureLeases = materialTextureLeases(beforeMats);
    cop.undoFn = [this, beforeMats = std::move(beforeMats), beforeAssigns = std::move(beforeAssigns),
                  beforeFaceTags = std::move(beforeFaceTags), beforePlantBinds = std::move(beforePlantBinds),
                  beforeMeshPalettes = std::move(beforeMeshPalettes)]() {
        materials_ = beforeMats;
        for (auto& m : materials_) resolveMaterialTextureGuids(m);
        materialGuidMap_.clear();
        for (u32 i = 0; i < materials_.size(); ++i) materialGuidMap_[materials_[i].uid] = i;
        for (u32 i = 0; i < count(); ++i) { materialIds_[i] = kInvalidU32; markDirtySlot(i); }
        for (const auto& [g, mid] : beforeAssigns) {
            EntityId eid = findByGuid(g);
            if (eid.isValid()) {
                const u32 s = handles_.toDense(eid);
                materialIds_[s] = mid;
                markDirtySlot(s);
            }
        }
        materialTags_     = beforeFaceTags;
        plantMatBindings_ = beforePlantBinds;
        if (canonicalMeshesMut_ && !beforeMeshPalettes.empty()) {
            for (const auto& [mi, pal] : beforeMeshPalettes) {
                if (mi < canonicalMeshesMut_->size()) (*canonicalMeshesMut_)[mi].materialPalette = pal;
            }
            ++meshPaletteRevision_;
        }
        fullGpuUploadPending_ = true;
        ++materialRevision_;
    };
    cop.redoFn = [this, matId, finalId]() {
        if (matId >= materials_.size()) return;
        materials_.erase(materials_.begin() + matId);
        materialGuidMap_.clear();
        for (u32 i = 0; i < materials_.size(); ++i) materialGuidMap_[materials_[i].uid] = i;
        auto remapIdx = [&](u32 mid) -> u32 {
            if (mid == kInvalidU32) return kInvalidU32;
            if (mid == matId) return finalId;
            return (mid > matId) ? (mid - 1u) : mid;
        };
        for (u32 i = 0; i < count(); ++i) {
            const u32 nm = remapIdx(materialIds_[i]);
            if (nm != materialIds_[i]) { materialIds_[i] = nm; markDirtySlot(i); }
        }
        for (auto& [rawId, tags] : materialTags_) {
            (void)rawId;
            for (auto& tg : tags) tg.materialId = remapIdx(tg.materialId);
        }
        for (auto& [rawId, bind] : plantMatBindings_) {
            (void)rawId;
            bind.barkMatId    = remapIdx(bind.barkMatId);
            bind.foliageMatId = remapIdx(bind.foliageMatId);
        }
        if (canonicalMeshesMut_) {
            bool palMod = false;
            for (auto& m : *canonicalMeshesMut_) {
                for (u32& gMid : m.materialPalette) {
                    const u32 nm = remapIdx(gMid);
                    if (nm != gMid) { gMid = nm; palMod = true; }
                }
            }
            if (palMod) ++meshPaletteRevision_;
        }
        fullGpuUploadPending_ = true;
        ++materialRevision_;
    };
    commitHistory(HistoryEntry{"Auto-Rejoin Material", {std::move(cop)}});
    return finalId;
}

bool SceneStore::deleteMaterialsBatchWithUndo(std::span<const u32> materialIds) {
    std::vector<u32> sorted;
    sorted.reserve(materialIds.size());
    for (u32 mid : materialIds) {
        if (mid < materials_.size() && !isDefaultMaterial(mid)) sorted.push_back(mid);
    }
    std::sort(sorted.begin(), sorted.end());
    sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());
    if (sorted.empty() || sorted.size() >= materials_.size()) return false;

    const u32 origCount = static_cast<u32>(materials_.size());
    std::vector<bool> removing(origCount, false);
    for (u32 mid : sorted) removing[mid] = true;

    std::vector<u32> remap(origCount, kInvalidU32);
    std::vector<MaterialRecord> afterMats;
    afterMats.reserve(origCount - sorted.size());
    for (u32 i = 0; i < origCount; ++i) {
        if (!removing[i]) {
            remap[i] = static_cast<u32>(afterMats.size());
            afterMats.push_back(materials_[i]);
        }
    }
    for (auto& m : afterMats) captureMaterialTextureGuids(m);

    auto beforeMats = materials_;
    for (auto& m : beforeMats) captureMaterialTextureGuids(m);
    std::vector<std::pair<Guid128, u32>> beforeAssigns;
    beforeAssigns.reserve(count());
    for (u32 i = 0; i < count(); ++i) {
        if (materialIds_[i] != kInvalidU32) beforeAssigns.emplace_back(guids_[i], materialIds_[i]);
    }
    auto beforeFaceTags   = materialTags_;
    auto beforePlantBinds = plantMatBindings_;
    std::vector<std::pair<u32, std::vector<u32>>> beforeMeshPalettes;
    std::vector<std::pair<u32, std::vector<u16>>> beforeMeshTris;
    if (canonicalMeshesMut_) {
        for (u32 mi = 0; mi < static_cast<u32>(canonicalMeshesMut_->size()); ++mi) {
            if (!(*canonicalMeshesMut_)[mi].materialPalette.empty()) {
                beforeMeshPalettes.emplace_back(mi, (*canonicalMeshesMut_)[mi].materialPalette);
                beforeMeshTris.emplace_back(mi, (*canonicalMeshesMut_)[mi].triMaterialIds);
            }
        }
    }

    auto applyBatch = [this](const std::vector<MaterialRecord>& nextMats, const std::vector<u32>& idxRemap) {
        materials_ = nextMats;
        for (auto& m : materials_) resolveMaterialTextureGuids(m);
        materialGuidMap_.clear();
        for (u32 i = 0; i < materials_.size(); ++i) materialGuidMap_[materials_[i].uid] = i;
        for (u32 i = 0; i < count(); ++i) {
            if (materialIds_[i] < idxRemap.size()) {
                materialIds_[i] = idxRemap[materialIds_[i]];
                markDirtySlot(i);
            }
        }
        for (auto it = materialTags_.begin(); it != materialTags_.end();) {
            auto& tags = it->second;
            for (auto tit = tags.begin(); tit != tags.end();) {
                if (tit->materialId < idxRemap.size() && idxRemap[tit->materialId] == kInvalidU32) {
                    tit = tags.erase(tit);
                } else {
                    if (tit->materialId < idxRemap.size()) tit->materialId = idxRemap[tit->materialId];
                    ++tit;
                }
            }
            if (tags.empty()) it = materialTags_.erase(it);
            else ++it;
        }
        for (auto& [rawId, bind] : plantMatBindings_) {
            (void)rawId;
            if (bind.barkMatId < idxRemap.size()) bind.barkMatId = idxRemap[bind.barkMatId];
            if (bind.foliageMatId < idxRemap.size()) bind.foliageMatId = idxRemap[bind.foliageMatId];
        }
        if (canonicalMeshesMut_) {
            bool palMod = false;
            for (auto& m : *canonicalMeshesMut_) {
                for (size_t pi = 0; pi < m.materialPalette.size(); ++pi) {
                    const u32 oldM = m.materialPalette[pi];
                    if (oldM < idxRemap.size()) {
                        const u32 nm = idxRemap[oldM];
                        if (nm == kInvalidU32) {
                            const u16 slotNum = static_cast<u16>(pi + 1u);
                            for (u16& tm : m.triMaterialIds) {
                                if (tm == slotNum) tm = 0u;
                            }
                            m.materialPalette[pi] = 0u;
                            palMod = true;
                        } else if (nm != oldM) {
                            m.materialPalette[pi] = nm;
                            palMod = true;
                        }
                    }
                }
            }
            if (palMod) ++meshPaletteRevision_;
        }
        fullGpuUploadPending_ = true;
        ++materialRevision_;
    };

    applyBatch(afterMats, remap);

    HistoryCustomOp cop{};
    cop.approxBytes = vectorHeapBytes(beforeMats) + vectorHeapBytes(afterMats) + vectorHeapBytes(beforeAssigns) + 256u;
    for (const auto& m : beforeMats) cop.approxBytes += stringHeapBytes(m.name);
    cop.textureLeases = materialTextureLeases(beforeMats);
    cop.undoFn = [this, beforeMats = std::move(beforeMats), beforeAssigns = std::move(beforeAssigns),
                  beforeFaceTags = std::move(beforeFaceTags), beforePlantBinds = std::move(beforePlantBinds),
                  beforeMeshPalettes = std::move(beforeMeshPalettes), beforeMeshTris = std::move(beforeMeshTris)]() {
        materials_ = beforeMats;
        for (auto& m : materials_) resolveMaterialTextureGuids(m);
        materialGuidMap_.clear();
        for (u32 i = 0; i < materials_.size(); ++i) materialGuidMap_[materials_[i].uid] = i;
        for (u32 i = 0; i < count(); ++i) { materialIds_[i] = kInvalidU32; markDirtySlot(i); }
        for (const auto& [g, mid] : beforeAssigns) {
            EntityId eid = findByGuid(g);
            if (eid.isValid()) {
                const u32 s = handles_.toDense(eid);
                materialIds_[s] = mid;
                markDirtySlot(s);
            }
        }
        materialTags_     = beforeFaceTags;
        plantMatBindings_ = beforePlantBinds;
        if (canonicalMeshesMut_ && !beforeMeshPalettes.empty()) {
            for (size_t k = 0; k < beforeMeshPalettes.size(); ++k) {
                const u32 mi = beforeMeshPalettes[k].first;
                if (mi < canonicalMeshesMut_->size()) {
                    (*canonicalMeshesMut_)[mi].materialPalette = beforeMeshPalettes[k].second;
                    (*canonicalMeshesMut_)[mi].triMaterialIds  = beforeMeshTris[k].second;
                }
            }
            ++meshPaletteRevision_;
        }
        fullGpuUploadPending_ = true;
        ++materialRevision_;
    };
    cop.redoFn = [this, afterMats = std::move(afterMats), remap = std::move(remap)]() {
        materials_ = afterMats;
        for (auto& m : materials_) resolveMaterialTextureGuids(m);
        materialGuidMap_.clear();
        for (u32 i = 0; i < materials_.size(); ++i) materialGuidMap_[materials_[i].uid] = i;
        for (u32 i = 0; i < count(); ++i) {
            if (materialIds_[i] < remap.size()) {
                materialIds_[i] = remap[materialIds_[i]];
                markDirtySlot(i);
            }
        }
        for (auto it = materialTags_.begin(); it != materialTags_.end();) {
            auto& tags = it->second;
            for (auto tit = tags.begin(); tit != tags.end();) {
                if (tit->materialId < remap.size() && remap[tit->materialId] == kInvalidU32) tit = tags.erase(tit);
                else {
                    if (tit->materialId < remap.size()) tit->materialId = remap[tit->materialId];
                    ++tit;
                }
            }
            if (tags.empty()) it = materialTags_.erase(it);
            else ++it;
        }
        for (auto& [rawId, bind] : plantMatBindings_) {
            (void)rawId;
            if (bind.barkMatId < remap.size()) bind.barkMatId = remap[bind.barkMatId];
            if (bind.foliageMatId < remap.size()) bind.foliageMatId = remap[bind.foliageMatId];
        }
        if (canonicalMeshesMut_) {
            bool palMod = false;
            for (auto& m : *canonicalMeshesMut_) {
                for (size_t pi = 0; pi < m.materialPalette.size(); ++pi) {
                    const u32 oldM = m.materialPalette[pi];
                    if (oldM < remap.size()) {
                        const u32 nm = remap[oldM];
                        if (nm == kInvalidU32) {
                            const u16 slotNum = static_cast<u16>(pi + 1u);
                            for (u16& tm : m.triMaterialIds) {
                                if (tm == slotNum) tm = 0u;
                            }
                            m.materialPalette[pi] = 0u;
                            palMod = true;
                        } else if (nm != oldM) {
                            m.materialPalette[pi] = nm;
                            palMod = true;
                        }
                    }
                }
            }
            if (palMod) ++meshPaletteRevision_;
        }
        fullGpuUploadPending_ = true;
        ++materialRevision_;
    };
    commitHistory(HistoryEntry{sorted.size() > 1 ? "Delete Materials" : "Delete Material", {std::move(cop)}});
    return true;
}

bool SceneStore::deleteMaterialWithUndo(u32 materialId) {
    if (materialId >= materials_.size() || materials_.size() <= 1u) return false;
    if (materialId == 0 && materials_[0].name == "Default") return false;
    return deleteMaterialsBatchWithUndo(std::span<const u32>(&materialId, 1u));
}

u32 SceneStore::cleanupAndDeduplicateMaterialsWithUndo(std::span<CanonicalMesh> meshes) {
    const bool hasDefault = isDefaultMaterial(0u);
    if (materials_.size() <= (hasDefault ? 1u : 0u)) return 0u;

    auto matsEqual = [](const MaterialRecord& a, const MaterialRecord& b) -> bool {
        const auto pa = a.toParamsArray();
        const auto pb = b.toParamsArray();
        for (size_t i = 0; i < pa.size(); ++i) {
            if (std::abs(pa[i] - pb[i]) > 1e-4) return false;
        }
        return a.mapAssets == b.mapAssets;
    };

    const u32 origCount = static_cast<u32>(materials_.size());
    const u32 firstMutable = hasDefault ? 1u : 0u;
    std::vector<u32> dedupRemap(origCount);
    for (u32 i = 0; i < origCount; ++i) dedupRemap[i] = i;

    for (u32 i = firstMutable; i < origCount; ++i) {
        for (u32 j = firstMutable; j < i; ++j) {
            if (dedupRemap[j] == j && matsEqual(materials_[i], materials_[j])) {
                dedupRemap[i] = j;
                break;
            }
        }
    }

    // Collect all materials referenced by entities, face tags, OR CanonicalMesh::materialPalette!
    std::vector<bool> used(origCount, false);
    if (hasDefault) used[0] = true;
    for (u32 i = 0; i < count(); ++i) {
        const u32 mid = materialIds_[i];
        if (mid < origCount) used[dedupRemap[mid]] = true;
    }
    for (const auto& [rawId, tags] : materialTags_) {
        for (const auto& tg : tags) {
            if (tg.materialId < origCount) used[dedupRemap[tg.materialId]] = true;
        }
    }
    for (const auto& m : meshes) {
        for (u32 gMid : m.materialPalette) {
            if (gMid < origCount) used[dedupRemap[gMid]] = true;
        }
    }

    std::vector<MaterialRecord> newMats;
    std::vector<u32> finalRemap(origCount, kInvalidU32);
    for (u32 i = 0; i < origCount; ++i) {
        if (dedupRemap[i] == i && used[i]) {
            finalRemap[i] = static_cast<u32>(newMats.size());
            newMats.push_back(materials_[i]);
        }
    }
    for (u32 i = 0; i < origCount; ++i) {
        if (finalRemap[i] == kInvalidU32) finalRemap[i] = finalRemap[dedupRemap[i]];
    }

    const u32 removedCount = origCount - static_cast<u32>(newMats.size());
    if (removedCount == 0u) return 0u;

    auto beforeMats     = materials_;
    for (auto& material : beforeMats) captureMaterialTextureGuids(material);
    auto beforeEntMats  = materialIds_;
    auto beforeFaceTags = materialTags_;
    std::vector<std::pair<u32, std::vector<u32>>> beforeMeshPalettes;
    std::vector<std::pair<u32, std::vector<u32>>> afterMeshPalettes;

    auto applyRemap = [&](const std::vector<MaterialRecord>& targetMats, const std::vector<u32>& remap) {
        materials_ = targetMats;
        materialGuidMap_.clear();
        for (u32 i = 0; i < materials_.size(); ++i) materialGuidMap_[materials_[i].uid] = i;
        for (u32 i = 0; i < count(); ++i) {
            if (materialIds_[i] < remap.size()) {
                materialIds_[i] = remap[materialIds_[i]];
                markDirtySlot(i);
            }
        }
        for (auto& [rawId, tags] : materialTags_) {
            for (auto& tg : tags) {
                if (tg.materialId < remap.size()) tg.materialId = remap[tg.materialId];
            }
        }
        for (u32 mi = 0; mi < meshes.size(); ++mi) {
            auto& pal = meshes[mi].materialPalette;
            bool palChanged = false;
            std::vector<u32> oldPal;
            for (u32& gMid : pal) {
                if (gMid < remap.size() && remap[gMid] != gMid) {
                    if (!palChanged) { oldPal = pal; palChanged = true; }
                    gMid = remap[gMid];
                }
            }
            if (palChanged) {
                beforeMeshPalettes.emplace_back(mi, std::move(oldPal));
                afterMeshPalettes.emplace_back(mi, pal);
            }
        }
        fullGpuUploadPending_ = true;
        ++materialRevision_;
        if (!afterMeshPalettes.empty()) ++meshPaletteRevision_;
    };

    for (auto& material : newMats) captureMaterialTextureGuids(material);
    applyRemap(newMats, finalRemap);

    HistoryCustomOp cop{};
    cop.approxBytes = vectorHeapBytes(beforeMats) + vectorHeapBytes(newMats) + vectorHeapBytes(beforeEntMats) +
                      vectorHeapBytes(finalRemap) + vectorHeapBytes(beforeMeshPalettes) + vectorHeapBytes(afterMeshPalettes) + 256u;
    for (const auto& material : beforeMats) cop.approxBytes += stringHeapBytes(material.name);
    for (const auto& material : newMats) cop.approxBytes += stringHeapBytes(material.name);
    for (const auto& [index, palette] : beforeMeshPalettes) cop.approxBytes += vectorHeapBytes(palette);
    for (const auto& [index, palette] : afterMeshPalettes) cop.approxBytes += vectorHeapBytes(palette);
    if (beforeFaceTags.bucket_count() > 1u) cop.approxBytes += beforeFaceTags.bucket_count() * sizeof(void*);
    cop.approxBytes += beforeFaceTags.size() * (sizeof(decltype(beforeFaceTags)::value_type) + 2u * sizeof(void*));
    for (const auto& [id, tags] : beforeFaceTags) {
        cop.approxBytes += vectorHeapBytes(tags);
        for (const auto& tag : tags) cop.approxBytes += vectorHeapBytes(tag.faceIndices) + vectorHeapBytes(tag.cellIndices);
    }
    cop.textureLeases = materialTextureLeases(beforeMats);
    cop.undoFn = [this, beforeMats = std::move(beforeMats), beforeEntMats = std::move(beforeEntMats),
                  beforeFaceTags = std::move(beforeFaceTags), beforeMeshPalettes = std::move(beforeMeshPalettes)]() {
        materials_ = beforeMats;
        materialGuidMap_.clear();
        for (u32 i = 0; i < materials_.size(); ++i) materialGuidMap_[materials_[i].uid] = i;
        if (beforeEntMats.size() == materialIds_.size()) materialIds_ = beforeEntMats;
        materialTags_ = beforeFaceTags;
        if (canonicalMeshesMut_ && !beforeMeshPalettes.empty()) {
            for (const auto& [mi, pal] : beforeMeshPalettes) {
                if (mi < canonicalMeshesMut_->size()) (*canonicalMeshesMut_)[mi].materialPalette = pal;
            }
            ++meshPaletteRevision_;
        }
        fullGpuUploadPending_ = true;
        ++materialRevision_;
    };
    cop.redoFn = [this, newMats = std::move(newMats), finalRemap = std::move(finalRemap),
                  afterMeshPalettes = std::move(afterMeshPalettes)]() {
        materials_ = newMats;
        materialGuidMap_.clear();
        for (u32 i = 0; i < materials_.size(); ++i) materialGuidMap_[materials_[i].uid] = i;
        for (u32 i = 0; i < count(); ++i) {
            if (materialIds_[i] < finalRemap.size()) materialIds_[i] = finalRemap[materialIds_[i]];
        }
        for (auto& [rawId, tags] : materialTags_) {
            for (auto& tg : tags) {
                if (tg.materialId < finalRemap.size()) tg.materialId = finalRemap[tg.materialId];
            }
        }
        if (canonicalMeshesMut_ && !afterMeshPalettes.empty()) {
            for (const auto& [mi, pal] : afterMeshPalettes) {
                if (mi < canonicalMeshesMut_->size()) (*canonicalMeshesMut_)[mi].materialPalette = pal;
            }
            ++meshPaletteRevision_;
        }
        fullGpuUploadPending_ = true;
        ++materialRevision_;
    };
    commitHistory(HistoryEntry{"Cleanup Materials", {std::move(cop)}});
    return removedCount;
}

void SceneStore::captureMaterialTextureGuids(MaterialRecord& material) const {
    for (u32 slot = 0; slot < kMapSlotCount; ++slot) {
        const u32 index = material.mapAssets[slot];
        if (index < textureAssets_.size()) material.mapGuids[slot] = textureAssets_[index].uid;
    }
}

void SceneStore::resolveMaterialTextureGuids(MaterialRecord& material) const {
    for (u32 slot = 0; slot < kMapSlotCount; ++slot) {
        const Guid128 guid = material.mapGuids[slot];
        if (guid.isValid()) material.mapAssets[slot] = findTextureAssetByGuid(guid);
        else if (material.mapAssets[slot] < textureAssets_.size()) {
            material.mapGuids[slot] = textureAssets_[material.mapAssets[slot]].uid;
        }
    }
}

std::vector<Guid128> SceneStore::materialTextureLeases(std::span<const MaterialRecord> materials) const {
    std::vector<Guid128> leases;
    for (const auto& material : materials) {
        for (u32 slot = 0; slot < kMapSlotCount; ++slot) {
            const u32 index = material.mapAssets[slot];
            const Guid128 guid = index < textureAssets_.size() ? textureAssets_[index].uid : material.mapGuids[slot];
            if (guid.isValid()) leases.push_back(guid);
        }
    }
    std::sort(leases.begin(), leases.end(), guidLess);
    leases.erase(std::unique(leases.begin(), leases.end()), leases.end());
    return leases;
}

void SceneStore::prepareHistoryTextureLeases(HistoryEntry& entry) const {
    entry.textureLeases.clear();
    const auto appendMaterial = [&](MaterialRecord& material) {
        captureMaterialTextureGuids(material);
        for (const auto guid : material.mapGuids) if (guid.isValid()) entry.textureLeases.push_back(guid);
    };
    const auto appendCamera = [&](const CameraParams& camera) {
        if (camera.environment != "image" || camera.envImagePath.empty()) return;
        for (const auto& asset : textureAssets_) {
            if (asset.path == camera.envImagePath) entry.textureLeases.push_back(asset.uid);
        }
    };
    for (auto& op : entry.ops) {
        if (auto* material = std::get_if<HistoryMaterialOp>(&op)) {
            appendMaterial(material->beforeMat);
            appendMaterial(material->afterMat);
        } else if (auto* custom = std::get_if<HistoryCustomOp>(&op)) {
            entry.textureLeases.insert(entry.textureLeases.end(), custom->textureLeases.begin(), custom->textureLeases.end());
        } else if (auto* created = std::get_if<HistoryEntityCreateOp>(&op)) {
            if (created->snap.hasCamera) appendCamera(created->snap.cameraParams);
        } else if (auto* deleted = std::get_if<HistoryEntityDeleteOp>(&op)) {
            if (deleted->snap.hasCamera) appendCamera(deleted->snap.cameraParams);
        } else if (auto* meta = std::get_if<HistoryEntityMetaOp>(&op); meta && meta->field == EntityMetaField::CameraParams) {
            if (const auto* camPair = std::get_if<MetaBeforeAfter<CameraParams>>(&meta->payload)) {
                appendCamera(camPair->before);
                appendCamera(camPair->after);
            }
        }
    }
    std::sort(entry.textureLeases.begin(), entry.textureLeases.end(), guidLess);
    entry.textureLeases.erase(std::unique(entry.textureLeases.begin(), entry.textureLeases.end()), entry.textureLeases.end());
}

void SceneStore::adjustHistoryTextureLeases(const HistoryEntry& entry, bool retain) {
    for (const Guid128 guid : entry.textureLeases) {
        auto it = std::lower_bound(historyTextureRefs_.begin(), historyTextureRefs_.end(), guid,
            [](const HistoryTextureRef& ref, Guid128 value) { return guidLess(ref.guid, value); });
        if (retain) {
            if (it != historyTextureRefs_.end() && it->guid == guid) ++it->references;
            else historyTextureRefs_.insert(it, {guid, 1u});
        } else if (it != historyTextureRefs_.end() && it->guid == guid) {
            if (--it->references == 0u) {
                historyTextureRefs_.erase(it);
                const u32 index = findTextureAssetByGuid(guid);
                if (index >= textureAssets_.size()) continue;
                bool live = false;
                for (const auto& material : materials_) {
                    for (u32 slot = 0; slot < kMapSlotCount; ++slot) {
                        if (material.mapAssets[slot] == index || material.mapGuids[slot] == guid) {
                            live = true;
                            break;
                        }
                    }
                    if (live) break;
                }
                if (!live) {
                    for (const auto& [id, camera] : cameraParams_) {
                        if (camera.environment == "image" && !camera.envImagePath.empty() &&
                            camera.envImagePath == textureAssets_[index].path) {
                            live = true;
                            break;
                        }
                    }
                }
                if (!live) {
                    // Release real allocations when history evicts its last
                    // owner. Keep the unreferenced row until explicit prune
                    // compacts indices; retaining its payload would silently
                    // turn the history cap into an unbounded orphan cache.
                    std::vector<u8>{}.swap(textureAssets_[index].encodedBytes);
                    std::string{}.swap(textureAssets_[index].path);
                    ++materialRevision_;
                }
            }
        }
    }
    if (historyTextureRefs_.empty()) std::vector<HistoryTextureRef>{}.swap(historyTextureRefs_);
}

void SceneStore::refreshHistoryTextureBytes() {
    historyTextureBytes_ = 0;
    if (historyTextureRefs_.empty()) return;
    std::vector<u8> live(textureAssets_.size(), 0u);
    for (const auto& material : materials_) {
        for (u32 slot = 0; slot < kMapSlotCount; ++slot) {
            const u32 index = material.mapGuids[slot].isValid()
                                  ? findTextureAssetByGuid(material.mapGuids[slot]) : material.mapAssets[slot];
            if (index < live.size()) live[index] = 1u;
        }
    }
    for (const auto& [id, camera] : cameraParams_) {
        if (camera.environment != "image" || camera.envImagePath.empty()) continue;
        for (size_t index = 0; index < textureAssets_.size(); ++index) {
            if (textureAssets_[index].path == camera.envImagePath) live[index] = 1u;
        }
    }
    for (const auto& ref : historyTextureRefs_) {
        const u32 index = findTextureAssetByGuid(ref.guid);
        if (index < textureAssets_.size() && !live[index]) {
            const auto& asset = textureAssets_[index];
            // Scene-visible assets belong to the scene. Assets kept solely by
            // Undo/Redo are charged once, independent of the number of leases.
            historyTextureBytes_ += sizeof(TextureAssetRecord) + stringHeapBytes(asset.path) + vectorHeapBytes(asset.encodedBytes);
        }
    }
}

u32 SceneStore::pruneUnusedTextureAssets() {
    if (textureAssets_.empty()) return 0u;
    const u32 orig = static_cast<u32>(textureAssets_.size());
    std::vector<bool> used(orig, false);
    for (auto& mat : materials_) {
        captureMaterialTextureGuids(mat);
        for (u32 ai : mat.mapAssets) {
            if (ai < orig) used[ai] = true;
        }
    }
    for (const auto& [id, camera] : cameraParams_) {
        if (camera.environment != "image" || camera.envImagePath.empty()) continue;
        for (u32 i = 0; i < orig; ++i) if (textureAssets_[i].path == camera.envImagePath) used[i] = true;
    }
    for (const auto& ref : historyTextureRefs_) {
        const u32 index = findTextureAssetByGuid(ref.guid);
        if (index < orig) used[index] = true;
    }
    const u32 removed = static_cast<u32>(std::count(used.begin(), used.end(), false));
    // Nothing may be moved until we know we will publish the compacted table.
    if (removed == 0u) {
        refreshHistoryTextureBytes();
        if (!historyReplay_) enforceHistoryBudget();
        return 0u;
    }
    std::vector<TextureAssetRecord> kept;
    kept.reserve(orig - removed);
    std::vector<u32> remap(orig, kInvalidU32);
    for (u32 i = 0; i < orig; ++i) {
        if (used[i]) {
            remap[i] = static_cast<u32>(kept.size());
            kept.push_back(std::move(textureAssets_[i]));
        }
    }
    textureAssets_ = std::move(kept);
    assetGuidMap_.clear();
    for (u32 i = 0; i < textureAssets_.size(); ++i) assetGuidMap_[textureAssets_[i].uid] = i;
    for (auto& mat : materials_) {
        for (u32& ai : mat.mapAssets) {
            if (ai < orig) ai = remap[ai];
        }
    }
    const auto remapHistoryAssets = [&](std::vector<HistoryEntry>& stack) {
        for (auto& entry : stack) {
            for (auto& op : entry.ops) {
                if (auto* material = std::get_if<HistoryMaterialOp>(&op)) {
                    resolveMaterialTextureGuids(material->beforeMat);
                    resolveMaterialTextureGuids(material->afterMat);
                }
            }
        }
    };
    remapHistoryAssets(undoStack_);
    remapHistoryAssets(redoStack_);
    refreshHistoryTextureBytes();
    if (!historyReplay_) enforceHistoryBudget();
    ++materialRevision_;
    return removed;
}

bool SceneStore::isSlotVisibleEffective(u32 denseSlot) const {
    if (denseSlot >= flags_.size()) return false;
    bool inIsolated = !isolated_;
    u32 cur = denseSlot;
    u32 guard = 0;
    while (cur != kInvalidU32 && cur < entityIds_.size() && guard++ < count()) {
        if ((flags_[cur] & kEntityVisible) == 0) return false;
        if (isolated_ && isolatedEntityRaw_.contains(entityIds_[cur].raw)) inIsolated = true;
        cur = parentSlots_[cur];
    }
    return inIsolated;
}

bool SceneStore::isSlotEnabledEffective(u32 denseSlot) const {
    if (denseSlot >= flags_.size()) return false;
    u32 cur = denseSlot;
    u32 guard = 0;
    while (cur != kInvalidU32 && cur < entityIds_.size() && guard++ < count()) {
        if ((flags_[cur] & kEntityEnabled) == 0u) return false;
        cur = parentSlots_[cur];
    }
    return true;
}

bool SceneStore::isCameraNavigationOwnedByAnimation(EntityId camId) const {
    if (!camId.isValid() || !isAlive(camId) || !animation_.hasTracks()) return false;
    const u32 camSlot = handles_.toDense(camId);
    if (camSlot >= kinds_.size() || kinds_[camSlot] != EntityKind::Camera) return false;

    auto entityHasPsrTrack = [&](Guid128 g) -> bool {
        if (!g.isValid()) return false;
        for (const auto& tr : animation_.tracks()) {
            if (tr.targetGuid != g || tr.keys.empty()) continue;
            const u8 ch = static_cast<u8>(tr.channel);
            if (ch <= static_cast<u8>(AnimChannelKind::SclZ)) return true;
        }
        return false;
    };
    auto chainHasPsrTrack = [&](u32 startSlot) -> bool {
        u32 cur = startSlot;
        u32 guard = 0;
        while (cur != kInvalidU32 && cur < entityIds_.size() && guard++ < count()) {
            if (entityHasPsrTrack(guids_[cur])) return true;
            const u32 p = parentSlots_[cur];
            if (p != kInvalidU32 && p < kinds_.size() && kinds_[p] == EntityKind::Cloner) break;
            cur = p;
        }
        return false;
    };

    if (chainHasPsrTrack(camSlot)) return true;

    const Guid128 camGuid = guids_[camSlot];
    for (const auto& [rawTid, tp] : targetParams_) {
        const EntityId tid{rawTid};
        if (!isAlive(tid) || !tp.targetGuid.isValid()) continue;
        if (tp.targetGuid != camGuid) continue;
        const u32 tSlot = handles_.toDense(tid);
        if (tSlot >= flags_.size() || (flags_[tSlot] & kEntityEnabled) == 0u) continue;
        if (chainHasPsrTrack(tSlot)) return true;
    }
    return false;
}

bool SceneStore::setIsolated(std::span<const EntityId> ids) {
    isolatedEntityRaw_.clear();
    for (EntityId id : ids) {
        if (id.isValid() && isAlive(id)) isolatedEntityRaw_.insert(id.raw);
    }
    isolated_ = !isolatedEntityRaw_.empty();
    fullGpuUploadPending_ = true;
    ++visibilityRevision_;
    return isolated_;
}

void SceneStore::clearIsolate() {
    if (!isolated_ && isolatedEntityRaw_.empty()) return;
    isolated_ = false;
    isolatedEntityRaw_.clear();
    fullGpuUploadPending_ = true;
    ++visibilityRevision_;
}

bool SceneStore::toggleIsolateSelected() {
    if (isolated_) {
        clearIsolate();
        return false;
    }
    const auto sel = selectedRoots();
    if (sel.empty()) return false;
    return setIsolated(sel);
}

u32 SceneStore::findMaterialByGuid(Guid128 guid) const {
    auto it = materialGuidMap_.find(guid);
    return it != materialGuidMap_.end() ? it->second : kInvalidU32;
}

EntityId SceneStore::createEntity(const EntityCreateDesc& desc) {
    const u32 slot = static_cast<u32>(entityIds_.size());
    const EntityId id = handles_.allocate(slot);
    const Guid128 guid = (desc.guid.isValid() && !guidMap_.contains(desc.guid)) ? desc.guid : allocateFreshGuid();

    u32 parentSlot = kInvalidU32;
    u32 depth = 0;
    Mat4d initWorld = desc.local;
    if (desc.parent.isValid() && handles_.isAlive(desc.parent)) {
        parentSlot = handles_.toDense(desc.parent);
        depth      = depths_[parentSlot] + 1u;
        // Frame contract: direct children of a Cloner are input links whose authored world frames do not inherit Cloner transform!
        initWorld  = (kinds_[parentSlot] == EntityKind::Cloner)
                         ? desc.local
                         : Mat4d::mulAffine(worldTransforms_[parentSlot], desc.local);
    }

    EntityKind resolvedKind = desc.kind;
    if (resolvedKind == EntityKind::Mesh && desc.meshIndex == kInvalidU32 &&
        desc.kind == EntityKind::Mesh) {
        // Keep explicit Mesh if requested, or callers pass Group/Light/Instance/Symmetry/Cloner
    }

    entityIds_.push_back(id);
    guids_.push_back(guid);
    kinds_.push_back(resolvedKind);
    parentSlots_.push_back(parentSlot);
    depths_.push_back(depth);
    localTransforms_.push_back(desc.local);
    localPivots_.push_back(desc.pivot);
    worldTransforms_.push_back(initWorld);
    localSpheres_.push_back(desc.localSphere);
    meshIndices_.push_back(desc.meshIndex);
    materialIds_.push_back(desc.materialId);
    colorRgba8_.push_back(desc.colorRgba8);
    roughness8_.push_back(desc.roughness8);
    metallic8_.push_back(desc.metallic8);
    matTypes_.push_back(desc.matType);
    flags_.push_back(desc.flags);
    dirtyTransform_.push_back(1);
    dirtyGpu_.push_back(1);
    names_.push_back(desc.name);
    i32 assignedOrder = desc.siblingOrder;
    if (assignedOrder == kInvalidSiblingOrder) {
        assignedOrder = nextSiblingOrder_;
        nextSiblingOrder_ += 16;
    } else if (assignedOrder >= nextSiblingOrder_) {
        nextSiblingOrder_ = assignedOrder + 16;
    }
    siblingOrders_.push_back(assignedOrder);

    if (resolvedKind == EntityKind::Instance) {
        instanceParams_[id.raw] = desc.instanceParams;
    } else if (resolvedKind == EntityKind::Symmetry) {
        SymmetryParams sp = desc.symmetryParams;
        if (!sp.axisX && !sp.axisY && !sp.axisZ) {
            if (sp.axis == 0) sp.axisX = true;
            else if (sp.axis == 1) sp.axisY = true;
            else sp.axisZ = true;
        }
        symmetryParams_[id.raw] = sp;
    } else if (resolvedKind == EntityKind::Cloner) {
        clonerParams_[id.raw] = desc.clonerParams;
    } else if (resolvedKind == EntityKind::Light) {
        lightParams_[id.raw] = desc.lightParams;
        ++lightRevision_;
    } else if (resolvedKind == EntityKind::Camera) {
        cameraParams_[id.raw] = desc.cameraParams;
    } else if (resolvedKind == EntityKind::Spline) {
        splineData_[id.raw] = desc.splineData;
        ++cadGeneratorRevision_;
    } else if (resolvedKind == EntityKind::SplinePatch) {
        splinePatchParams_[id.raw] = desc.splinePatchParams;
        if (!desc.splineData.cage.vertices.empty()) splineData_[id.raw] = desc.splineData;
        ++cadGeneratorRevision_;
    } else if (resolvedKind == EntityKind::Target) {
        targetParams_[id.raw] = desc.targetParams;
    } else if (resolvedKind == EntityKind::Extrude) {
        extrudeParams_[id.raw] = desc.extrudeParams;
        ++cadGeneratorRevision_;
    } else if (resolvedKind == EntityKind::Lathe) {
        latheParams_[id.raw] = desc.latheParams;
        ++cadGeneratorRevision_;
    } else if (resolvedKind == EntityKind::Sweep) {
        sweepParams_[id.raw] = desc.sweepParams;
        ++cadGeneratorRevision_;
    } else if (resolvedKind == EntityKind::Boolean) {
        booleanParams_[id.raw] = desc.booleanParams;
        ++cadGeneratorRevision_;
    } else if (resolvedKind == EntityKind::Unite) {
        uniteParams_[id.raw] = desc.uniteParams;
        ++cadGeneratorRevision_;
    } else if (resolvedKind == EntityKind::ParamSolid) {
        paramSolidDescs_[id.raw] = desc.paramSolidDesc;
        ++cadGeneratorRevision_;
    } else if (resolvedKind == EntityKind::ParamSpline) {
        paramSplineDescs_[id.raw] = desc.paramSplineDesc;
        ++cadGeneratorRevision_;
    } else if (resolvedKind == EntityKind::Plant) {
        plantParams_[id.raw] = desc.plantParams;
        ++cadGeneratorRevision_;
    } else if (resolvedKind == EntityKind::StockAsset) {
        stockAssetParams_[id.raw] = desc.stockAssetParams;
    }

    if (desc.flags & kEntitySelected) {
        ++selectedCount_;
        selectedList_.push_back(id);
        primarySelected_ = id;
        ++selectionRevision_;
    }

    guidMap_.emplace(guid, id);
    depthOrderDirty_      = true;
    allTransformsDirty_   = true;
    fullGpuUploadPending_ = true;
    ++structureRevision_;
    ++transformRevision_;
    if (resolvedKind == EntityKind::Camera) {
        refreshHistoryTextureBytes();
        if (!historyReplay_) enforceHistoryBudget();
    }
    return id;
}

EntityId SceneStore::createEntityWithUndo(const EntityCreateDesc& desc, const std::string& label) {
    std::vector<Guid128> beforeSelGuids;
    for (EntityId sid : selectedEntities()) {
        if (isAlive(sid)) beforeSelGuids.push_back(guids_[handles_.toDense(sid)]);
    }
    const EntityId id = createEntity(desc);
    const Guid128 createdGuid = isAlive(id) ? guids_[handles_.toDense(id)] : Guid128{};
    const bool createdSelected = (desc.flags & kEntitySelected) != 0u;
    HistoryEntry h{};
    h.label = label;
    h.ops.push_back(HistoryEntityCreateOp{snapshotEntity(id)});
    if (createdGuid.isValid()) {
        HistoryCustomOp selOp{};
        selOp.approxBytes = (beforeSelGuids.size() + 1u) * sizeof(Guid128) + 64u;
        selOp.undoFn = [this, beforeSelGuids]() {
            std::vector<EntityId> ids;
            for (const Guid128& g : beforeSelGuids) {
                const EntityId eid = findByGuid(g);
                if (eid.isValid() && isAlive(eid)) ids.push_back(eid);
            }
            setSelection(ids);
        };
        if (createdSelected) {
            selOp.redoFn = [this, createdGuid]() {
                const EntityId eid = findByGuid(createdGuid);
                if (eid.isValid() && isAlive(eid)) selectSingle(eid);
            };
        }
        h.ops.push_back(std::move(selOp));
    }
    commitHistory(std::move(h));
    return id;
}

void SceneStore::refreshLastCreateUndoSnapshot(EntityId id) {
    if (!isAlive(id) || undoStack_.empty()) return;
    const Guid128 g = guids_[handles_.toDense(id)];
    auto& top = undoStack_.back();
    for (auto& op : top.ops) {
        if (auto* cop = std::get_if<HistoryEntityCreateOp>(&op); cop && cop->snap.guid == g) {
            const u64 beforeBytes = top.approxBytes();
            HistoryEntry previousLeases;
            previousLeases.textureLeases = top.textureLeases;
            cop->snap = snapshotEntity(id);
            prepareHistoryTextureLeases(top);
            adjustHistoryTextureLeases(top, true);
            adjustHistoryTextureLeases(previousLeases, false);
            historyBytes_ -= std::min(historyBytes_, beforeBytes);
            historyBytes_ += top.approxBytes();
            refreshHistoryTextureBytes();
            enforceHistoryBudget();
            break;
        }
    }
}

void SceneStore::destroyEntity(EntityId id) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;

    // Frame contract (AGENTS.md / W4C-04): deleting an active Target freezes the
    // constrained owner's evaluated affine pose into its authored local frame
    // (direct destruction outside history replay; deleteEntitiesWithUndo freezes
    // and records the paired TransformDeltaEntry before calling destroyEntity).
    if (!historyReplay_ && (flags_[slot] & kEntityEnabled) != 0) {
        if (auto tit = targetParams_.find(id.raw); tit != targetParams_.end() && tit->second.targetGuid.isValid()) {
            const EntityId ownerId = findByGuid(tit->second.targetGuid);
            if (ownerId.isValid() && ownerId != id && !isAncestorOf(ownerId, id)) {
                const u32 ownerSlot = handles_.toDense(ownerId);
                if (ownerSlot != kInvalidU32) {
                    const u32 pSlot = parentSlots_[ownerSlot];
                    const bool parentInherits = (pSlot != kInvalidU32 && kinds_[pSlot] != EntityKind::Cloner);
                    const Mat4d frozenLocal = parentInherits
                        ? Mat4d::mulAffine(Mat4d::inverseAffine(worldTransforms_[pSlot]), worldTransforms_[ownerSlot])
                        : worldTransforms_[ownerSlot];
                    localTransforms_[ownerSlot] = frozenLocal;
                    if (!dirtyTransform_[ownerSlot]) {
                        dirtyTransform_[ownerSlot] = 1;
                        dirtyTransformList_.push_back(ownerSlot);
                    }
                    markDirtySlot(ownerSlot);
                }
            }
        }
    }

    guidMap_.erase(guids_[slot]);
    if (!instanceParams_.empty())        instanceParams_.erase(id.raw);
    if (!symmetryParams_.empty())        symmetryParams_.erase(id.raw);
    if (!clonerParams_.empty())          clonerParams_.erase(id.raw);
    const bool removedCamera = !cameraParams_.empty() && (cameraParams_.erase(id.raw) != 0u);
    if (!targetParams_.empty())          targetParams_.erase(id.raw);
    if (!stockAssetParams_.empty())      stockAssetParams_.erase(id.raw);
    if (!plantMatBindings_.empty())      plantMatBindings_.erase(id.raw);
    if (!extrudeDefaultPivotSet_.empty()) extrudeDefaultPivotSet_.erase(id.raw);
    if (!morphTags_.empty())             morphTags_.erase(id.raw);
    if (!physicsTags_.empty())           physicsTags_.erase(id.raw);
    if (!curvatureTags_.empty())         curvatureTags_.erase(id.raw);
    if (!quadPatchTags_.empty())         quadPatchTags_.erase(id.raw);
    if (!materialTags_.empty())          materialTags_.erase(id.raw);
    if (!entityErrors_.empty())          entityErrors_.erase(id.raw);
    if (!opaqueObjectParams_.empty())    opaqueObjectParams_.erase(id.raw);
    if (!lightParams_.empty() && lightParams_.erase(id.raw) > 0) ++lightRevision_;
    if ((!splineData_.empty() && splineData_.erase(id.raw) > 0) ||
        (!splinePatchParams_.empty() && splinePatchParams_.erase(id.raw) > 0) ||
        (!extrudeParams_.empty() && extrudeParams_.erase(id.raw) > 0) ||
        (!latheParams_.empty() && latheParams_.erase(id.raw) > 0) ||
        (!sweepParams_.empty() && sweepParams_.erase(id.raw) > 0) ||
        (!booleanParams_.empty() && booleanParams_.erase(id.raw) > 0) ||
        (!uniteParams_.empty() && uniteParams_.erase(id.raw) > 0) ||
        (!paramSolidDescs_.empty() && paramSolidDescs_.erase(id.raw) > 0) ||
        (!paramSplineDescs_.empty() && paramSplineDescs_.erase(id.raw) > 0) ||
        (!plantParams_.empty() && plantParams_.erase(id.raw) > 0)) {
        ++cadGeneratorRevision_;
    }

    if (flags_[slot] & kEntitySelected) {
        if (selectedCount_ > 0) --selectedCount_;
        std::erase(selectedList_, id);
        ++selectionRevision_;
    }
    if (primarySelected_ == id) primarySelected_ = EntityId::invalid();
    if (hovered_ == id) hovered_ = EntityId::invalid();
    if (isolated_ && isolatedEntityRaw_.erase(id.raw) > 0 && isolatedEntityRaw_.empty()) {
        isolated_ = false;
    }

    const u32 last = static_cast<u32>(entityIds_.size()) - 1u;
    // Detach any children referencing slot (reparent to root preserving their world transform!)
    for (u32 i = 0; i <= last; ++i) {
        if (parentSlots_[i] == slot) {
            parentSlots_[i]     = kInvalidU32;
            localTransforms_[i] = worldTransforms_[i];
        }
    }

    if (slot != last) {
        // Fix up children pointing to `last` before swap-pop
        for (u32 i = 0; i <= last; ++i) {
            if (parentSlots_[i] == last) parentSlots_[i] = slot;
        }
        const EntityId movedId = entityIds_[last];
        entityIds_[slot]       = movedId;
        guids_[slot]           = guids_[last];
        kinds_[slot]           = kinds_[last];
        parentSlots_[slot]     = parentSlots_[last];
        depths_[slot]          = depths_[last];
        localTransforms_[slot] = localTransforms_[last];
        localPivots_[slot]     = localPivots_[last];
        worldTransforms_[slot] = worldTransforms_[last];
        localSpheres_[slot]    = localSpheres_[last];
        meshIndices_[slot]     = meshIndices_[last];
        materialIds_[slot]     = materialIds_[last];
        colorRgba8_[slot]      = colorRgba8_[last];
        roughness8_[slot]      = roughness8_[last];
        metallic8_[slot]       = metallic8_[last];
        matTypes_[slot]        = matTypes_[last];
        flags_[slot]           = flags_[last];
        dirtyTransform_[slot]  = 1;
        dirtyGpu_[slot]        = 1;
        names_[slot]           = std::move(names_[last]);
        siblingOrders_[slot]   = siblingOrders_[last];
        handles_.updateDense(movedId, slot);
    }

    entityIds_.pop_back();
    guids_.pop_back();
    kinds_.pop_back();
    parentSlots_.pop_back();
    depths_.pop_back();
    localTransforms_.pop_back();
    localPivots_.pop_back();
    worldTransforms_.pop_back();
    localSpheres_.pop_back();
    meshIndices_.pop_back();
    materialIds_.pop_back();
    colorRgba8_.pop_back();
    roughness8_.pop_back();
    metallic8_.pop_back();
    matTypes_.pop_back();
    flags_.pop_back();
    dirtyTransform_.pop_back();
    dirtyGpu_.pop_back();
    names_.pop_back();
    siblingOrders_.pop_back();

    handles_.free(id);
    if (!primarySelected_.isValid() && selectedCount_ > 0) {
        if (!selectedList_.empty()) {
            primarySelected_ = selectedList_.front();
        } else {
            for (u32 i = 0; i < count(); ++i) {
                if (flags_[i] & kEntitySelected) { primarySelected_ = entityIds_[i]; break; }
            }
        }
    }
    depthOrderDirty_      = true;
    allTransformsDirty_   = true;
    fullGpuUploadPending_ = true;
    ++structureRevision_;
    ++transformRevision_;
    ++visibilityRevision_;
    if (removedCamera) {
        refreshHistoryTextureBytes();
        if (!historyReplay_) enforceHistoryBudget();
    }
}

void SceneStore::destroyEntitiesBatch(std::span<const EntityId> ids) {
    const u32 n = count();
    if (ids.empty() || n == 0u) return;
    if (ids.size() == 1u) {
        destroyEntity(ids[0]);
        return;
    }

    std::vector<u8> doomed(n, 0u);
    u32 doomedCount = 0u;
    for (EntityId id : ids) {
        const u32 slot = handles_.toDense(id);
        if (slot < n && !doomed[slot]) {
            doomed[slot] = 1u;
            ++doomedCount;
        }
    }
    if (doomedCount == 0u) return;

    // Preserve Target-freeze contract for any surviving owner constrained by a deleted enabled Target
    if (!historyReplay_ && !targetParams_.empty()) {
        for (u32 slot = 0u; slot < n; ++slot) {
            if (!doomed[slot] || (flags_[slot] & kEntityEnabled) == 0u) continue;
            const EntityId id = entityIds_[slot];
            auto tit = targetParams_.find(id.raw);
            if (tit == targetParams_.end() || !tit->second.targetGuid.isValid()) continue;
            const EntityId ownerId = findByGuid(tit->second.targetGuid);
            if (!ownerId.isValid() || ownerId == id || isAncestorOf(ownerId, id)) continue;
            const u32 ownerSlot = handles_.toDense(ownerId);
            if (ownerSlot < n && !doomed[ownerSlot]) {
                const u32 pSlot = parentSlots_[ownerSlot];
                const bool parentInherits = (pSlot < n && !doomed[pSlot] && kinds_[pSlot] != EntityKind::Cloner);
                const Mat4d frozenLocal = parentInherits
                    ? Mat4d::mulAffine(Mat4d::inverseAffine(worldTransforms_[pSlot]), worldTransforms_[ownerSlot])
                    : worldTransforms_[ownerSlot];
                localTransforms_[ownerSlot] = frozenLocal;
                if (!dirtyTransform_[ownerSlot]) {
                    dirtyTransform_[ownerSlot] = 1u;
                    dirtyTransformList_.push_back(ownerSlot);
                }
                markDirtySlot(ownerSlot);
            }
        }
    }

    // O(N) full-wipe fast path (e.g. Ctrl+A -> Delete on 500,000 objects: <5 ms instead of minutes!)
    if (doomedCount == n) {
        for (u32 i = 0u; i < n; ++i) {
            handles_.free(entityIds_[i]);
        }
        const bool removedCamera = !cameraParams_.empty();
        const bool removedLight  = !lightParams_.empty();
        const bool removedCad    = !splineData_.empty() || !splinePatchParams_.empty() ||
                                   !extrudeParams_.empty() || !latheParams_.empty() ||
                                   !sweepParams_.empty() || !booleanParams_.empty() ||
                                   !uniteParams_.empty() || !paramSolidDescs_.empty() ||
                                   !paramSplineDescs_.empty() || !plantParams_.empty();

        entityIds_.clear();
        guids_.clear();
        kinds_.clear();
        parentSlots_.clear();
        depths_.clear();
        localTransforms_.clear();
        localPivots_.clear();
        worldTransforms_.clear();
        localSpheres_.clear();
        meshIndices_.clear();
        materialIds_.clear();
        colorRgba8_.clear();
        roughness8_.clear();
        metallic8_.clear();
        matTypes_.clear();
        flags_.clear();
        dirtyTransform_.clear();
        dirtyGpu_.clear();
        names_.clear();
        siblingOrders_.clear();
        guidMap_.clear();

        instanceParams_.clear();
        symmetryParams_.clear();
        clonerParams_.clear();
        cameraParams_.clear();
        cameraNavRevisions_.clear();
        targetParams_.clear();
        stockAssetParams_.clear();
        plantMatBindings_.clear();
        extrudeDefaultPivotSet_.clear();
        morphTags_.clear();
        physicsTags_.clear();
        curvatureTags_.clear();
        quadPatchTags_.clear();
        materialTags_.clear();
        entityErrors_.clear();
        opaqueObjectParams_.clear();
        lightParams_.clear();
        splineData_.clear();
        splinePatchParams_.clear();
        extrudeParams_.clear();
        latheParams_.clear();
        sweepParams_.clear();
        booleanParams_.clear();
        uniteParams_.clear();
        paramSolidDescs_.clear();
        paramSplineDescs_.clear();
        plantParams_.clear();

        selectedList_.clear();
        selectedCount_   = 0u;
        primarySelected_ = EntityId::invalid();
        hovered_         = EntityId::invalid();
        activeSymOcc_    = {};
        lastEvaluatedOccurrences_.clear();
        isolated_        = false;
        isolatedEntityRaw_.clear();
        dirtyTransformList_.clear();
        dirtyGpuList_.clear();
        depthOrder_.clear();
        levelOffsets_.clear();
        childOffsets_.clear();
        childSlots_.clear();
        childIndexRevision_ = 0u;

        depthOrderDirty_      = true;
        allTransformsDirty_   = true;
        fullGpuUploadPending_ = true;
        ++selectionRevision_;
        ++structureRevision_;
        ++transformRevision_;
        ++visibilityRevision_;
        if (removedLight) ++lightRevision_;
        if (removedCad)   ++cadGeneratorRevision_;
        if (removedCamera) {
            refreshHistoryTextureBytes();
            if (!historyReplay_) enforceHistoryBudget();
        }
        return;
    }

    // General O(N) subset compaction (zero O(N^2) child scans or per-entity std::erase!)
    for (u32 i = 0u; i < n; ++i) {
        if (!doomed[i] && parentSlots_[i] < n && doomed[parentSlots_[i]]) {
            parentSlots_[i]     = kInvalidU32;
            localTransforms_[i] = worldTransforms_[i];
        }
    }

    bool removedCamera = false;
    bool removedLight  = false;
    bool removedCad    = false;
    bool removedSel    = false;
    const bool hasInst   = !instanceParams_.empty();
    const bool hasSym    = !symmetryParams_.empty();
    const bool hasCloner = !clonerParams_.empty();
    const bool hasCam    = !cameraParams_.empty();
    const bool hasTgt    = !targetParams_.empty();
    const bool hasStock  = !stockAssetParams_.empty();
    const bool hasPMB    = !plantMatBindings_.empty();
    const bool hasExtPiv = !extrudeDefaultPivotSet_.empty();
    const bool hasMorph  = !morphTags_.empty();
    const bool hasPhys   = !physicsTags_.empty();
    const bool hasCurv   = !curvatureTags_.empty();
    const bool hasQP     = !quadPatchTags_.empty();
    const bool hasMatTag = !materialTags_.empty();
    const bool hasErr    = !entityErrors_.empty();
    const bool hasOpaque = !opaqueObjectParams_.empty();
    const bool hasLight  = !lightParams_.empty();
    const bool hasSpline = !splineData_.empty();
    const bool hasSP     = !splinePatchParams_.empty();
    const bool hasExt    = !extrudeParams_.empty();
    const bool hasLathe  = !latheParams_.empty();
    const bool hasSweep  = !sweepParams_.empty();
    const bool hasBool   = !booleanParams_.empty();
    const bool hasUnite  = !uniteParams_.empty();
    const bool hasPSol   = !paramSolidDescs_.empty();
    const bool hasPSpl   = !paramSplineDescs_.empty();
    const bool hasPlant  = !plantParams_.empty();

    for (u32 i = 0u; i < n; ++i) {
        if (!doomed[i]) continue;
        const EntityId id = entityIds_[i];
        guidMap_.erase(guids_[i]);
        if (hasInst)   instanceParams_.erase(id.raw);
        if (hasSym)    symmetryParams_.erase(id.raw);
        if (hasCloner) clonerParams_.erase(id.raw);
        if (hasCam    && cameraParams_.erase(id.raw) > 0u) removedCamera = true;
        if (hasTgt)    targetParams_.erase(id.raw);
        if (hasStock)  stockAssetParams_.erase(id.raw);
        if (hasPMB)    plantMatBindings_.erase(id.raw);
        if (hasExtPiv) extrudeDefaultPivotSet_.erase(id.raw);
        if (hasMorph)  morphTags_.erase(id.raw);
        if (hasPhys)   physicsTags_.erase(id.raw);
        if (hasCurv)   curvatureTags_.erase(id.raw);
        if (hasQP)     quadPatchTags_.erase(id.raw);
        if (hasMatTag) materialTags_.erase(id.raw);
        if (hasErr)    entityErrors_.erase(id.raw);
        if (hasOpaque) opaqueObjectParams_.erase(id.raw);
        if (hasLight  && lightParams_.erase(id.raw) > 0u) removedLight = true;
        if ((hasSpline && splineData_.erase(id.raw) > 0u) ||
            (hasSP     && splinePatchParams_.erase(id.raw) > 0u) ||
            (hasExt    && extrudeParams_.erase(id.raw) > 0u) ||
            (hasLathe  && latheParams_.erase(id.raw) > 0u) ||
            (hasSweep  && sweepParams_.erase(id.raw) > 0u) ||
            (hasBool   && booleanParams_.erase(id.raw) > 0u) ||
            (hasUnite  && uniteParams_.erase(id.raw) > 0u) ||
            (hasPSol   && paramSolidDescs_.erase(id.raw) > 0u) ||
            (hasPSpl   && paramSplineDescs_.erase(id.raw) > 0u) ||
            (hasPlant  && plantParams_.erase(id.raw) > 0u)) {
            removedCad = true;
        }
        if (flags_[i] & kEntitySelected) removedSel = true;
        if (primarySelected_ == id) primarySelected_ = EntityId::invalid();
        if (hovered_ == id) hovered_ = EntityId::invalid();
        if (activeSymOcc_.active && (activeSymOcc_.sourceId == id || activeSymOcc_.ownerId == id)) {
            activeSymOcc_ = {};
        }
        if (isolated_) isolatedEntityRaw_.erase(id.raw);
        handles_.free(id);
    }
    if (isolated_ && isolatedEntityRaw_.empty()) isolated_ = false;

    std::vector<u32> oldToNew(n, kInvalidU32);
    u32 write = 0u;
    for (u32 read = 0u; read < n; ++read) {
        if (doomed[read]) continue;
        oldToNew[read] = write;
        if (write != read) {
            entityIds_[write]       = entityIds_[read];
            guids_[write]           = guids_[read];
            kinds_[write]           = kinds_[read];
            parentSlots_[write]     = parentSlots_[read];
            depths_[write]          = depths_[read];
            localTransforms_[write] = localTransforms_[read];
            localPivots_[write]     = localPivots_[read];
            worldTransforms_[write] = worldTransforms_[read];
            localSpheres_[write]    = localSpheres_[read];
            meshIndices_[write]     = meshIndices_[read];
            materialIds_[write]     = materialIds_[read];
            colorRgba8_[write]      = colorRgba8_[read];
            roughness8_[write]      = roughness8_[read];
            metallic8_[write]       = metallic8_[read];
            matTypes_[write]        = matTypes_[read];
            flags_[write]           = flags_[read];
            names_[write]           = std::move(names_[read]);
            siblingOrders_[write]   = siblingOrders_[read];
        }
        ++write;
    }

    entityIds_.resize(write);
    guids_.resize(write);
    kinds_.resize(write);
    parentSlots_.resize(write);
    depths_.resize(write);
    localTransforms_.resize(write);
    localPivots_.resize(write);
    worldTransforms_.resize(write);
    localSpheres_.resize(write);
    meshIndices_.resize(write);
    materialIds_.resize(write);
    colorRgba8_.resize(write);
    roughness8_.resize(write);
    metallic8_.resize(write);
    matTypes_.resize(write);
    flags_.resize(write);
    dirtyTransform_.assign(write, 1u);
    dirtyGpu_.assign(write, 1u);
    names_.resize(write);
    siblingOrders_.resize(write);

    for (u32 i = 0u; i < write; ++i) {
        handles_.updateDense(entityIds_[i], i);
        if (parentSlots_[i] < n) parentSlots_[i] = oldToNew[parentSlots_[i]];
    }

    if (removedSel) {
        std::vector<EntityId> keptSel;
        keptSel.reserve(selectedList_.size());
        for (EntityId sid : selectedList_) {
            const u32 s = handles_.toDense(sid);
            if (s < write && (flags_[s] & kEntitySelected)) keptSel.push_back(sid);
        }
        selectedList_  = std::move(keptSel);
        selectedCount_ = static_cast<u32>(selectedList_.size());
        if (!primarySelected_.isValid() && !selectedList_.empty()) {
            primarySelected_ = selectedList_.front();
        }
        ++selectionRevision_;
    }

    dirtyTransformList_.clear();
    dirtyGpuList_.clear();
    depthOrderDirty_      = true;
    allTransformsDirty_   = true;
    fullGpuUploadPending_ = true;
    ++structureRevision_;
    ++transformRevision_;
    ++visibilityRevision_;
    if (removedLight) ++lightRevision_;
    if (removedCad)   ++cadGeneratorRevision_;
    if (removedCamera) {
        refreshHistoryTextureBytes();
        if (!historyReplay_) enforceHistoryBudget();
    }
}

void SceneStore::markDirtySlot(u32 denseSlot) {
    if (!dirtyGpu_[denseSlot]) {
        dirtyGpu_[denseSlot] = 1;
        dirtyGpuList_.push_back(denseSlot);
    }
}

void SceneStore::setLocalTransform(EntityId id, const Mat4d& local) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    localTransforms_[slot] = local;
    if (!dirtyTransform_[slot]) {
        dirtyTransform_[slot] = 1;
        dirtyTransformList_.push_back(slot);
    }
    markDirtySlot(slot);
    if (kinds_[slot] == EntityKind::Light) ++lightRevision_;
    if (hasActiveGenerators()) fullGpuUploadPending_ = true;
    // Moving a Target (or an ancestor of a Target) must dirty the constrained owner so evaluateHierarchy
    // recomputes its authored world matrix before reapplying the Target constraint!
    if (!targetParams_.empty()) {
        for (const auto& [rawId, tp] : targetParams_) {
            const EntityId tid{rawId};
            if (!isAlive(tid) || !tp.targetGuid.isValid()) continue;
            if (tid == id || isAncestorOf(id, tid)) {
                const EntityId ownerId = findByGuid(tp.targetGuid);
                if (ownerId.isValid()) {
                    const u32 oSlot = handles_.toDense(ownerId);
                    if (oSlot != kInvalidU32 && !dirtyTransform_[oSlot]) {
                        dirtyTransform_[oSlot] = 1;
                        dirtyTransformList_.push_back(oSlot);
                    }
                }
            }
        }
    }
    // Moving a descendant of a CAD generator (SplinePatch/Extrude/Lathe/Sweep/Boolean/Unite) or an
    // Instance source used by one immediately dirties CAD evaluation (BUG-C025) without hurting 500k scenes.
    if (hasCadGenerators()) {
        bool affectsCad = false;
        u32 cur = parentSlots_[slot];
        u32 guard = 0;
        while (cur != kInvalidU32 && cur < kinds_.size() && guard++ < count()) {
            const EntityKind pk = kinds_[cur];
            if (pk == EntityKind::SplinePatch || pk == EntityKind::Extrude || pk == EntityKind::Lathe ||
                pk == EntityKind::Sweep || pk == EntityKind::Boolean || pk == EntityKind::Unite) {
                affectsCad = true;
                break;
            }
            cur = parentSlots_[cur];
        }
        if (!affectsCad && !instanceParams_.empty()) {
            const Guid128 g = guids_[slot];
            for (const auto& [instRaw, ip] : instanceParams_) {
                if (ip.sourceGuid == g) { affectsCad = true; break; }
            }
        }
        if (affectsCad) ++cadGeneratorRevision_;
    }
    ++transformRevision_;
}

void SceneStore::setLocalPivot(EntityId id, const Mat4d& pivot) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    localPivots_[slot] = pivot;
    if (!dirtyTransform_[slot]) {
        dirtyTransform_[slot] = 1;
        dirtyTransformList_.push_back(slot);
    }
    if (!targetParams_.empty()) allTransformsDirty_ = true;
    if (hasActiveGenerators()) fullGpuUploadPending_ = true;
    if (hasCadGenerators()) ++cadGeneratorRevision_;
    ++transformRevision_;
}

void SceneStore::setName(EntityId id, std::string name) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    names_[slot] = std::move(name);
    ++structureRevision_;
}

void SceneStore::setColor(EntityId id, u32 rgba8) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    colorRgba8_[slot] = rgba8;
    markDirtySlot(slot);
    if (hasActiveGenerators()) fullGpuUploadPending_ = true;
    ++materialRevision_;
}

void SceneStore::setEntityMaterial(EntityId id, u32 materialId) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    materialIds_[slot] = materialId;
    if (materialId < materials_.size()) {
        colorRgba8_[slot] = materials_[materialId].previewRgba8();
    }
    markDirtySlot(slot);
    if (hasActiveGenerators()) fullGpuUploadPending_ = true;
    ++materialRevision_;
}

void SceneStore::setMeshIndex(EntityId id, u32 meshIndex, BoundingSphere4f localSphere) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    meshIndices_[slot]  = meshIndex;
    localSpheres_[slot] = localSphere;
    markDirtySlot(slot);
    if (hasActiveGenerators()) fullGpuUploadPending_ = true;
    ++structureRevision_;
}

void SceneStore::setVisible(EntityId id, bool visible) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const bool was = (flags_[slot] & kEntityVisible) != 0;
    if (was == visible) return;
    if (visible) flags_[slot] |= kEntityVisible;
    else flags_[slot] &= static_cast<u8>(~kEntityVisible);
    markDirtySlot(slot);
    if (kinds_[slot] == EntityKind::Light) ++lightRevision_;
    if (hasActiveGenerators()) fullGpuUploadPending_ = true;
    ++visibilityRevision_;
}

void SceneStore::setEnabled(EntityId id, bool enabled) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const bool was = (flags_[slot] & kEntityEnabled) != 0;
    if (was == enabled) return;
    if (enabled) flags_[slot] |= kEntityEnabled;
    else flags_[slot] &= static_cast<u8>(~kEntityEnabled);
    markDirtySlot(slot);
    if (kinds_[slot] == EntityKind::Light) ++lightRevision_;
    if (kinds_[slot] == EntityKind::Target) {
        if (auto it = targetParams_.find(id.raw); it != targetParams_.end() && it->second.targetGuid.isValid()) {
            const EntityId ownerId = findByGuid(it->second.targetGuid);
            if (ownerId.isValid()) {
                const u32 oSlot = handles_.toDense(ownerId);
                if (oSlot != kInvalidU32) {
                    if (!dirtyTransform_[oSlot]) {
                        dirtyTransform_[oSlot] = 1;
                        dirtyTransformList_.push_back(oSlot);
                    }
                    markDirtySlot(oSlot);
                }
            }
        }
        ++transformRevision_;
    }
    if (hasActiveGenerators()) fullGpuUploadPending_ = true;
    if (hasCadGenerators()) ++cadGeneratorRevision_;
    ++visibilityRevision_;
    ++structureRevision_;
}

void SceneStore::setSelected(EntityId id, bool selected) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const bool was = (flags_[slot] & kEntitySelected) != 0;
    if (selected) {
        if (!was) {
            ++selectedCount_;
            selectedList_.push_back(id);
            ++selectionRevision_;
        }
        flags_[slot] |= kEntitySelected;
        primarySelected_ = id;
    } else {
        if (was) {
            if (selectedCount_ > 0) --selectedCount_;
            std::erase(selectedList_, id);
            ++selectionRevision_;
        }
        flags_[slot] &= static_cast<u8>(~kEntitySelected);
        if (primarySelected_ == id) {
            primarySelected_ = selectedList_.empty() ? EntityId::invalid() : selectedList_.front();
        }
    }
    if (hasActiveGenerators()) fullGpuUploadPending_ = true;
}

void SceneStore::toggleSelected(EntityId id) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    setSelected(id, (flags_[slot] & kEntitySelected) == 0);
}

void SceneStore::setSelection(std::span<const EntityId> ids) {
    clearSelection();
    if (ids.empty()) return;
    selectedList_.reserve(ids.size());
    bool anyAdded = false;
    for (EntityId id : ids) {
        const u32 slot = handles_.toDense(id);
        if (slot == kInvalidU32) continue;
        if ((flags_[slot] & kEntitySelected) == 0u) {
            flags_[slot] |= kEntitySelected;
            ++selectedCount_;
            selectedList_.push_back(id);
            anyAdded = true;
        }
        primarySelected_ = id;
    }
    if (anyAdded) {
        ++selectionRevision_;
        if (hasActiveGenerators()) fullGpuUploadPending_ = true;
    }
}

void SceneStore::setSelectionWithPrimary(std::span<const EntityId> ids, EntityId primary) {
    setSelection(ids);
    if (primary.isValid()) {
        const u32 slot = handles_.toDense(primary);
        if (slot != kInvalidU32 && (flags_[slot] & kEntitySelected) != 0u) {
            primarySelected_ = primary;
        }
    }
}

void SceneStore::setHovered(EntityId id) {
    if (hovered_ == id) return;
    if (hovered_.isValid()) {
        const u32 prev = handles_.toDense(hovered_);
        if (prev != kInvalidU32) {
            flags_[prev] &= static_cast<u8>(~kEntityHovered);
        }
    }
    hovered_ = id;
    if (hovered_.isValid()) {
        const u32 cur = handles_.toDense(hovered_);
        if (cur != kInvalidU32) {
            flags_[cur] |= kEntityHovered;
        }
    }
}

void SceneStore::clearSelection() {
    activeSymOcc_ = {};
    if (selectedCount_ == 0 && !primarySelected_.isValid() && selectedList_.empty()) return;
    const u32 n = count();
    if (!selectedList_.empty() && selectedList_.size() <= (n / 8u) + 16u) {
        for (EntityId sid : selectedList_) {
            const u32 s = handles_.toDense(sid);
            if (s != kInvalidU32 && (flags_[s] & kEntitySelected)) {
                flags_[s] &= static_cast<u8>(~kEntitySelected);
            }
        }
    } else {
        for (u32 i = 0; i < n; ++i) {
            if (flags_[i] & kEntitySelected) {
                flags_[i] &= static_cast<u8>(~kEntitySelected);
            }
        }
    }
    selectedList_.clear();
    primarySelected_ = EntityId::invalid();
    selectedCount_ = 0;
    ++selectionRevision_;
    if (hasActiveGenerators()) fullGpuUploadPending_ = true;
}

void SceneStore::selectSingle(EntityId id) {
    activeSymOcc_ = {};
    if (selectedCount_ == 1 && primarySelected_ == id && id.isValid()) {
        const u32 s = handles_.toDense(id);
        if (s != kInvalidU32 && (flags_[s] & kEntitySelected)) {
            ++selectionRevision_;
            return;
        }
    }
    clearSelection();
    if (id.isValid()) setSelected(id, true);
}

// =============================================================================
// Undo-Aware Property Mutators & Generator Parameters
// =============================================================================

bool SceneStore::setNameWithUndo(EntityId id, std::string name) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return false;
    if (names_[slot] == name) return false;
    auto op = HistoryEntityMetaOp::make<std::string>(guids_[slot], EntityMetaField::Name, names_[slot], name);
    setName(id, std::move(name));
    HistoryEntry h{};
    h.label = "Rename";
    h.ops.push_back(std::move(op));
    commitHistory(std::move(h));
    return true;
}

bool SceneStore::setVisibleWithUndo(EntityId id, bool visible) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return false;
    const bool cur = (flags_[slot] & kEntityVisible) != 0;
    if (cur == visible) return false;
    auto op = HistoryEntityMetaOp::make<bool>(guids_[slot], EntityMetaField::Visible, cur, visible);
    setVisible(id, visible);
    HistoryEntry h{};
    h.label = visible ? "Show" : "Hide";
    h.ops.push_back(std::move(op));
    commitHistory(std::move(h));
    return true;
}

bool SceneStore::setEnabledWithUndo(EntityId id, bool enabled) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return false;
    const bool cur = (flags_[slot] & kEntityEnabled) != 0;
    if (cur == enabled) return false;
    HistoryEntry h{};
    h.label = enabled ? "Enable" : "Disable";
    // Canonical HTML parity: enabling a Camera disables all other enabled Cameras in the same Undo!
    if (enabled && kinds_[slot] == EntityKind::Camera) {
        for (u32 i = 0; i < count(); ++i) {
            if (i != slot && kinds_[i] == EntityKind::Camera && (flags_[i] & kEntityEnabled) != 0) {
                auto disOp = HistoryEntityMetaOp::make<bool>(guids_[i], EntityMetaField::Enabled, true, false);
                setEnabled(entityIds_[i], false);
                h.ops.push_back(std::move(disOp));
            }
        }
    }
    auto op = HistoryEntityMetaOp::make<bool>(guids_[slot], EntityMetaField::Enabled, cur, enabled);
    setEnabled(id, enabled);
    h.ops.push_back(std::move(op));
    commitHistory(std::move(h));
    return true;
}

bool SceneStore::setVisibleBatchWithUndo(std::span<const std::pair<EntityId, bool>> changes) {
    HistoryEntry h{};
    h.label = "Toggle Visibility";
    for (const auto& [id, target] : changes) {
        const u32 slot = handles_.toDense(id);
        if (slot == kInvalidU32) continue;
        const bool cur = (flags_[slot] & kEntityVisible) != 0;
        if (cur == target) continue;
        auto op = HistoryEntityMetaOp::make<bool>(guids_[slot], EntityMetaField::Visible, cur, target);
        setVisible(id, target);
        h.ops.push_back(std::move(op));
    }
    if (h.ops.empty()) return false;
    commitHistory(std::move(h));
    return true;
}

bool SceneStore::setEnabledBatchWithUndo(std::span<const std::pair<EntityId, bool>> changes) {
    HistoryEntry h{};
    h.label = "Toggle Enable";
    EntityId lastEnabledCam = EntityId::invalid();
    for (const auto& [id, target] : changes) {
        const u32 slot = handles_.toDense(id);
        if (slot == kInvalidU32) continue;
        if (target && kinds_[slot] == EntityKind::Camera) lastEnabledCam = id;
    }
    if (lastEnabledCam.isValid()) {
        for (u32 i = 0; i < count(); ++i) {
            if (entityIds_[i] != lastEnabledCam && kinds_[i] == EntityKind::Camera && (flags_[i] & kEntityEnabled) != 0) {
                auto disOp = HistoryEntityMetaOp::make<bool>(guids_[i], EntityMetaField::Enabled, true, false);
                setEnabled(entityIds_[i], false);
                h.ops.push_back(std::move(disOp));
            }
        }
    }
    for (const auto& [id, target] : changes) {
        const u32 slot = handles_.toDense(id);
        if (slot == kInvalidU32) continue;
        const bool effTarget = (kinds_[slot] == EntityKind::Camera && lastEnabledCam.isValid())
                                   ? (id == lastEnabledCam)
                                   : target;
        const bool cur = (flags_[slot] & kEntityEnabled) != 0;
        if (cur == effTarget) continue;
        auto op = HistoryEntityMetaOp::make<bool>(guids_[slot], EntityMetaField::Enabled, cur, effTarget);
        setEnabled(id, effTarget);
        h.ops.push_back(std::move(op));
    }
    if (h.ops.empty()) return false;
    commitHistory(std::move(h));
    return true;
}

bool SceneStore::removeEntityMaterialTagWithUndo(EntityId id, u32 chipIndex) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return false;
    const u32 baseMat = materialIds_[slot];
    const bool hasBase = (baseMat != kInvalidU32 && baseMat < materials_.size());
    if (hasBase && chipIndex == 0u) {
        auto op = HistoryEntityMetaOp::make<u32>(guids_[slot], EntityMetaField::MaterialId, baseMat, kInvalidU32);
        setEntityMaterial(id, kInvalidU32);
        commitHistory(HistoryEntry{"Remove Material Tag", {std::move(op)}});
        return true;
    }
    const u32 subIdx = hasBase ? (chipIndex - 1u) : chipIndex;
    if (auto it = materialTags_.find(id.raw); it != materialTags_.end() && subIdx < it->second.size()) {
        const Guid128 g = guids_[slot];
        auto beforeTags = it->second;
        auto afterTags  = beforeTags;
        afterTags.erase(afterTags.begin() + subIdx);
        const u32 mIdx = meshIndices_[slot];
        std::vector<u32> beforePal, afterPal;
        std::vector<u16> beforeTriMats, afterTriMats;
        const bool hasMesh = (canonicalMeshesMut_ && mIdx < canonicalMeshesMut_->size());
        if (hasMesh) {
            beforePal     = (*canonicalMeshesMut_)[mIdx].materialPalette;
            beforeTriMats = (*canonicalMeshesMut_)[mIdx].triMaterialIds;
        }
        setMaterialTags(id, afterTags);
        if (hasMesh) {
            auto& cm = (*canonicalMeshesMut_)[mIdx];
            cm.materialPalette.clear();
            cm.triMaterialIds.assign(cm.indices.size() / 3, 0u);
            applyMaterialTagsToMesh(id, cm);
            afterPal     = cm.materialPalette;
            afterTriMats = cm.triMaterialIds;
            ++meshPaletteRevision_;
        }
        HistoryCustomOp cop{};
        cop.undoFn = [this, g, beforeTags, hasMesh, mIdx, beforePal, beforeTriMats]() {
            if (EntityId eid = findByGuid(g); eid.isValid()) setMaterialTags(eid, beforeTags);
            if (hasMesh && canonicalMeshesMut_ && mIdx < canonicalMeshesMut_->size()) {
                (*canonicalMeshesMut_)[mIdx].materialPalette = beforePal;
                (*canonicalMeshesMut_)[mIdx].triMaterialIds  = beforeTriMats;
                ++meshPaletteRevision_;
            }
            fullGpuUploadPending_ = true;
            ++materialRevision_;
        };
        cop.redoFn = [this, g, afterTags, hasMesh, mIdx, afterPal, afterTriMats]() {
            if (EntityId eid = findByGuid(g); eid.isValid()) setMaterialTags(eid, afterTags);
            if (hasMesh && canonicalMeshesMut_ && mIdx < canonicalMeshesMut_->size()) {
                (*canonicalMeshesMut_)[mIdx].materialPalette = afterPal;
                (*canonicalMeshesMut_)[mIdx].triMaterialIds  = afterTriMats;
                ++meshPaletteRevision_;
            }
            fullGpuUploadPending_ = true;
            ++materialRevision_;
        };
        cop.approxBytes = 256u + vectorHeapBytes(beforeTriMats) + vectorHeapBytes(afterTriMats);
        commitHistory(HistoryEntry{"Remove Material Tag", {std::move(cop)}});
        return true;
    }
    const u32 mIdx = meshIndices_[slot];
    if (canonicalMeshesMut_ && mIdx < canonicalMeshesMut_->size()) {
        auto& cm = (*canonicalMeshesMut_)[mIdx];
        std::vector<u32> palMats;
        for (u32 pm : cm.materialPalette) {
            if (pm < materials_.size() && pm != baseMat &&
                std::find(palMats.begin(), palMats.end(), pm) == palMats.end()) {
                palMats.push_back(pm);
            }
        }
        if (subIdx < palMats.size()) {
            const u32 targetMat = palMats[subIdx];
            auto beforePal     = cm.materialPalette;
            auto beforeTriMats = cm.triMaterialIds;
            for (size_t pi = 0; pi < cm.materialPalette.size(); ++pi) {
                if (cm.materialPalette[pi] == targetMat) {
                    const u16 slotNum = static_cast<u16>(pi + 1u);
                    for (u16& tm : cm.triMaterialIds) {
                        if (tm == slotNum) tm = 0u;
                    }
                    cm.materialPalette[pi] = 0u;
                }
            }
            auto afterPal     = cm.materialPalette;
            auto afterTriMats = cm.triMaterialIds;
            ++meshPaletteRevision_;
            ++materialRevision_;
            fullGpuUploadPending_ = true;
            HistoryCustomOp cop{};
            cop.undoFn = [this, mIdx, beforePal, beforeTriMats]() {
                if (canonicalMeshesMut_ && mIdx < canonicalMeshesMut_->size()) {
                    (*canonicalMeshesMut_)[mIdx].materialPalette = beforePal;
                    (*canonicalMeshesMut_)[mIdx].triMaterialIds  = beforeTriMats;
                    ++meshPaletteRevision_;
                }
                ++materialRevision_;
                fullGpuUploadPending_ = true;
            };
            cop.redoFn = [this, mIdx, afterPal, afterTriMats]() {
                if (canonicalMeshesMut_ && mIdx < canonicalMeshesMut_->size()) {
                    (*canonicalMeshesMut_)[mIdx].materialPalette = afterPal;
                    (*canonicalMeshesMut_)[mIdx].triMaterialIds  = afterTriMats;
                    ++meshPaletteRevision_;
                }
                ++materialRevision_;
                fullGpuUploadPending_ = true;
            };
            cop.approxBytes = 128u + vectorHeapBytes(beforeTriMats) + vectorHeapBytes(afterTriMats);
            commitHistory(HistoryEntry{"Remove Material Tag", {std::move(cop)}});
            return true;
        }
    }
    return false;
}

bool SceneStore::replaceEntityMaterialTagWithUndo(EntityId id, u32 chipIndex, u32 newMaterialId) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32 || newMaterialId >= materials_.size()) return false;
    const u32 baseMat = materialIds_[slot];
    const bool hasBase = (baseMat != kInvalidU32 && baseMat < materials_.size());
    if (hasBase && chipIndex == 0u) {
        if (baseMat == newMaterialId) return true;
        return setEntityMaterialWithUndo(std::span<const EntityId>(&id, 1u), newMaterialId);
    }
    const u32 subIdx = hasBase ? (chipIndex - 1u) : chipIndex;
    auto it = materialTags_.find(id.raw);
    if (it != materialTags_.end() && subIdx < it->second.size()) {
        if (it->second[subIdx].materialId == newMaterialId) return true;
        const Guid128 g = guids_[slot];
        auto beforeTags = it->second;
        auto afterTags  = beforeTags;
        afterTags[subIdx].materialId = newMaterialId;
        const u32 mIdx = meshIndices_[slot];
        std::vector<u32> beforePal, afterPal;
        std::vector<u16> beforeTriMats, afterTriMats;
        const bool hasMesh = (canonicalMeshesMut_ && mIdx < canonicalMeshesMut_->size());
        if (hasMesh) {
            beforePal     = (*canonicalMeshesMut_)[mIdx].materialPalette;
            beforeTriMats = (*canonicalMeshesMut_)[mIdx].triMaterialIds;
        }
        setMaterialTags(id, afterTags);
        if (hasMesh) {
            auto& cm = (*canonicalMeshesMut_)[mIdx];
            cm.materialPalette.clear();
            cm.triMaterialIds.assign(cm.indices.size() / 3, 0u);
            applyMaterialTagsToMesh(id, cm);
            afterPal     = cm.materialPalette;
            afterTriMats = cm.triMaterialIds;
            ++meshPaletteRevision_;
        }
        HistoryCustomOp cop{};
        cop.undoFn = [this, g, beforeTags, hasMesh, mIdx, beforePal, beforeTriMats]() {
            if (EntityId eid = findByGuid(g); eid.isValid()) setMaterialTags(eid, beforeTags);
            if (hasMesh && canonicalMeshesMut_ && mIdx < canonicalMeshesMut_->size()) {
                (*canonicalMeshesMut_)[mIdx].materialPalette = beforePal;
                (*canonicalMeshesMut_)[mIdx].triMaterialIds  = beforeTriMats;
                ++meshPaletteRevision_;
            }
            fullGpuUploadPending_ = true;
            ++materialRevision_;
        };
        cop.redoFn = [this, g, afterTags, hasMesh, mIdx, afterPal, afterTriMats]() {
            if (EntityId eid = findByGuid(g); eid.isValid()) setMaterialTags(eid, afterTags);
            if (hasMesh && canonicalMeshesMut_ && mIdx < canonicalMeshesMut_->size()) {
                (*canonicalMeshesMut_)[mIdx].materialPalette = afterPal;
                (*canonicalMeshesMut_)[mIdx].triMaterialIds  = afterTriMats;
                ++meshPaletteRevision_;
            }
            fullGpuUploadPending_ = true;
            ++materialRevision_;
        };
        cop.approxBytes = 256u + vectorHeapBytes(beforeTriMats) + vectorHeapBytes(afterTriMats);
        commitHistory(HistoryEntry{"Replace Material Tag", {std::move(cop)}});
        return true;
    }
    return false;
}

bool SceneStore::assignMaskedMaterialWithUndo(EntityId id,
                                              u32 materialId,
                                              std::span<const u32> faceIndices,
                                              std::span<const u32> cellIndices) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32 || materialId >= materials_.size()) return false;
    if (faceIndices.empty() && cellIndices.empty()) {
        return setEntityMaterialWithUndo(std::span<const EntityId>(&id, 1u), materialId);
    }

    const Guid128 g = guids_[slot];
    std::vector<MaterialFaceTag> beforeTags;
    if (auto it = materialTags_.find(id.raw); it != materialTags_.end()) beforeTags = it->second;
    std::vector<MaterialFaceTag> afterTags = beforeTags;

    MaterialFaceTag newTag{};
    newTag.tagUid     = allocateFreshGuid();
    newTag.materialId = materialId;
    if (!faceIndices.empty()) {
        newTag.faceIndices.assign(faceIndices.begin(), faceIndices.end());
        std::sort(newTag.faceIndices.begin(), newTag.faceIndices.end());
        newTag.faceIndices.erase(std::unique(newTag.faceIndices.begin(), newTag.faceIndices.end()), newTag.faceIndices.end());
    }
    if (!cellIndices.empty()) {
        newTag.cellIndices.assign(cellIndices.begin(), cellIndices.end());
        std::sort(newTag.cellIndices.begin(), newTag.cellIndices.end());
        newTag.cellIndices.erase(std::unique(newTag.cellIndices.begin(), newTag.cellIndices.end()), newTag.cellIndices.end());
    }
    afterTags.push_back(std::move(newTag));

    const u32 mIdx = meshIndices_[slot];
    const bool hasMesh = (canonicalMeshesMut_ && mIdx < canonicalMeshesMut_->size());
    std::vector<u32> beforePal, afterPal;
    std::vector<u16> beforeTriMats, afterTriMats;
    if (hasMesh) {
        beforePal     = (*canonicalMeshesMut_)[mIdx].materialPalette;
        beforeTriMats = (*canonicalMeshesMut_)[mIdx].triMaterialIds;
    }
    setMaterialTags(id, afterTags);
    if (hasMesh) {
        auto& cm = (*canonicalMeshesMut_)[mIdx];
        cm.materialPalette.clear();
        cm.triMaterialIds.assign(cm.indices.size() / 3, 0u);
        applyMaterialTagsToMesh(id, cm);
        afterPal     = cm.materialPalette;
        afterTriMats = cm.triMaterialIds;
        ++meshPaletteRevision_;
    }

    HistoryCustomOp cop{};
    cop.approxBytes = 256u + vectorHeapBytes(beforeTriMats) + vectorHeapBytes(afterTriMats);
    cop.undoFn = [this, g, beforeTags, hasMesh, mIdx, beforePal, beforeTriMats]() {
        if (EntityId eid = findByGuid(g); eid.isValid()) setMaterialTags(eid, beforeTags);
        if (hasMesh && canonicalMeshesMut_ && mIdx < canonicalMeshesMut_->size()) {
            (*canonicalMeshesMut_)[mIdx].materialPalette = beforePal;
            (*canonicalMeshesMut_)[mIdx].triMaterialIds  = beforeTriMats;
            ++meshPaletteRevision_;
        }
        fullGpuUploadPending_ = true;
        ++materialRevision_;
    };
    cop.redoFn = [this, g, afterTags, hasMesh, mIdx, afterPal, afterTriMats]() {
        if (EntityId eid = findByGuid(g); eid.isValid()) setMaterialTags(eid, afterTags);
        if (hasMesh && canonicalMeshesMut_ && mIdx < canonicalMeshesMut_->size()) {
            (*canonicalMeshesMut_)[mIdx].materialPalette = afterPal;
            (*canonicalMeshesMut_)[mIdx].triMaterialIds  = afterTriMats;
            ++meshPaletteRevision_;
        }
        fullGpuUploadPending_ = true;
        ++materialRevision_;
    };
    commitHistory(HistoryEntry{"Assign Material Mask", {std::move(cop)}});
    return true;
}

bool SceneStore::transferMaterialTagWithUndo(EntityId srcId, u32 srcChipIndex, EntityId dstId, bool copyMode) {
    if (!isAlive(srcId) || !isAlive(dstId) || srcId == dstId) return false;
    const u32 srcSlot = handles_.toDense(srcId);
    const u32 dstSlot = handles_.toDense(dstId);
    const u32 baseMat = materialIds_[srcSlot];
    const bool hasBase = (baseMat != kInvalidU32 && baseMat < materials_.size());

    u32 matId = kInvalidU32;
    bool isMaskedTag = false;
    u32 maskedIdx = 0u;
    if (hasBase && srcChipIndex == 0u) {
        matId = baseMat;
    } else {
        const u32 subIdx = hasBase ? (srcChipIndex - 1u) : srcChipIndex;
        if (auto it = materialTags_.find(srcId.raw); it != materialTags_.end() && subIdx < it->second.size()) {
            matId = it->second[subIdx].materialId;
            isMaskedTag = true;
            maskedIdx = subIdx;
        } else if (canonicalMeshesMut_ && meshIndices_[srcSlot] < canonicalMeshesMut_->size()) {
            const auto& cm = (*canonicalMeshesMut_)[meshIndices_[srcSlot]];
            std::vector<u32> palMats;
            for (u32 pm : cm.materialPalette) {
                if (pm < materials_.size() && pm != baseMat &&
                    std::find(palMats.begin(), palMats.end(), pm) == palMats.end()) {
                    palMats.push_back(pm);
                }
            }
            if (subIdx < palMats.size()) matId = palMats[subIdx];
        }
    }
    if (matId == kInvalidU32 || matId >= materials_.size()) return false;

    // Canonical HTML semantics: dropping a Material tag onto a different owner assigns it unmasked (copy keeps source; move removes source!)
    HistoryEntry h{};
    h.label = copyMode ? "Copy Material Tag" : "Move Material Tag";
    const u32 dstBeforeMat = materialIds_[dstSlot];
    if (dstBeforeMat != matId) {
        auto dstOp = HistoryEntityMetaOp::make<u32>(guids_[dstSlot], EntityMetaField::MaterialId, dstBeforeMat, matId);
        setEntityMaterial(dstId, matId);
        h.ops.push_back(std::move(dstOp));
    }
    if (!copyMode) {
        if (!isMaskedTag && hasBase && srcChipIndex == 0u) {
            auto srcOp = HistoryEntityMetaOp::make<u32>(guids_[srcSlot], EntityMetaField::MaterialId, baseMat, kInvalidU32);
            setEntityMaterial(srcId, kInvalidU32);
            h.ops.push_back(std::move(srcOp));
        } else if (isMaskedTag) {
            auto it = materialTags_.find(srcId.raw);
            if (it != materialTags_.end() && maskedIdx < it->second.size()) {
                const Guid128 g = guids_[srcSlot];
                auto beforeTags = it->second;
                auto afterTags  = beforeTags;
                afterTags.erase(afterTags.begin() + maskedIdx);
                const u32 mIdx = meshIndices_[srcSlot];
                const bool hasMesh = (canonicalMeshesMut_ && mIdx < canonicalMeshesMut_->size());
                std::vector<u32> beforePal, afterPal;
                std::vector<u16> beforeTriMats, afterTriMats;
                if (hasMesh) {
                    beforePal     = (*canonicalMeshesMut_)[mIdx].materialPalette;
                    beforeTriMats = (*canonicalMeshesMut_)[mIdx].triMaterialIds;
                }
                setMaterialTags(srcId, afterTags);
                if (hasMesh) {
                    auto& cm = (*canonicalMeshesMut_)[mIdx];
                    cm.materialPalette.clear();
                    cm.triMaterialIds.assign(cm.indices.size() / 3, 0u);
                    applyMaterialTagsToMesh(srcId, cm);
                    afterPal     = cm.materialPalette;
                    afterTriMats = cm.triMaterialIds;
                    ++meshPaletteRevision_;
                }
                HistoryCustomOp cop{};
                cop.undoFn = [this, g, beforeTags, hasMesh, mIdx, beforePal, beforeTriMats]() {
                    if (EntityId eid = findByGuid(g); eid.isValid()) setMaterialTags(eid, beforeTags);
                    if (hasMesh && canonicalMeshesMut_ && mIdx < canonicalMeshesMut_->size()) {
                        (*canonicalMeshesMut_)[mIdx].materialPalette = beforePal;
                        (*canonicalMeshesMut_)[mIdx].triMaterialIds  = beforeTriMats;
                        ++meshPaletteRevision_;
                    }
                    ++materialRevision_;
                    fullGpuUploadPending_ = true;
                };
                cop.redoFn = [this, g, afterTags, hasMesh, mIdx, afterPal, afterTriMats]() {
                    if (EntityId eid = findByGuid(g); eid.isValid()) setMaterialTags(eid, afterTags);
                    if (hasMesh && canonicalMeshesMut_ && mIdx < canonicalMeshesMut_->size()) {
                        (*canonicalMeshesMut_)[mIdx].materialPalette = afterPal;
                        (*canonicalMeshesMut_)[mIdx].triMaterialIds  = afterTriMats;
                        ++meshPaletteRevision_;
                    }
                    ++materialRevision_;
                    fullGpuUploadPending_ = true;
                };
                cop.approxBytes = 256u + vectorHeapBytes(beforeTriMats) + vectorHeapBytes(afterTriMats);
                h.ops.push_back(std::move(cop));
            }
        }
    }
    if (h.ops.empty()) return false;
    commitHistory(std::move(h));
    return true;
}

bool SceneStore::setPlantParamsAndNameWithUndo(EntityId id, const plants::PlantParams& p, std::string newName) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return false;
    const plants::PlantParams beforeP = plantParams_.contains(id.raw) ? plantParams_[id.raw] : plants::PlantParams{};
    const std::string beforeName = names_[slot];
    setPlantParams(id, p, false);
    const plants::PlantParams afterP = plantParams_[id.raw];
    if (!newName.empty() && newName != beforeName) setName(id, newName);
    HistoryEntry h{};
    h.label = "Edit Plant";
    h.ops.push_back(HistoryEntityMetaOp::make<plants::PlantParams>(guids_[slot], EntityMetaField::PlantParams, beforeP, afterP));
    if (!newName.empty() && newName != beforeName) {
        h.ops.push_back(HistoryEntityMetaOp::make<std::string>(guids_[slot], EntityMetaField::Name, beforeName, newName));
    }
    commitHistory(std::move(h));
    return true;
}

bool SceneStore::setEntityMaterialWithUndo(std::span<const EntityId> ids, u32 materialId) {
    HistoryEntry h{};
    h.label = "Assign Material";
    for (EntityId id : ids) {
        const u32 slot = handles_.toDense(id);
        if (slot == kInvalidU32) continue;
        if (materialIds_[slot] == materialId) continue;
        auto op = HistoryEntityMetaOp::make<u32>(guids_[slot], EntityMetaField::MaterialId, materialIds_[slot], materialId);
        setEntityMaterial(id, materialId);
        h.ops.push_back(std::move(op));
    }
    if (h.ops.empty()) return false;
    commitHistory(std::move(h));
    return true;
}

const InstanceParams* SceneStore::instanceParams(EntityId id) const {
    auto it = instanceParams_.find(id.raw);
    return it != instanceParams_.end() ? &it->second : nullptr;
}
const SymmetryParams* SceneStore::symmetryParams(EntityId id) const {
    auto it = symmetryParams_.find(id.raw);
    return it != symmetryParams_.end() ? &it->second : nullptr;
}
const ClonerParams* SceneStore::clonerParams(EntityId id) const {
    auto it = clonerParams_.find(id.raw);
    return it != clonerParams_.end() ? &it->second : nullptr;
}
const LightParams* SceneStore::lightParams(EntityId id) const {
    auto it = lightParams_.find(id.raw);
    return it != lightParams_.end() ? &it->second : nullptr;
}
const SplineNodeData* SceneStore::splineData(EntityId id) const {
    auto it = splineData_.find(id.raw);
    return it != splineData_.end() ? &it->second : nullptr;
}
SplineNodeData* SceneStore::splineDataMut(EntityId id) {
    auto it = splineData_.find(id.raw);
    if (it == splineData_.end()) return nullptr;
    ++cadGeneratorRevision_;
    return &it->second;
}
const cad::ExtrudeParams* SceneStore::extrudeParams(EntityId id) const {
    auto it = extrudeParams_.find(id.raw);
    return it != extrudeParams_.end() ? &it->second : nullptr;
}
const cad::LatheParams* SceneStore::latheParams(EntityId id) const {
    auto it = latheParams_.find(id.raw);
    return it != latheParams_.end() ? &it->second : nullptr;
}
const cad::SweepParams* SceneStore::sweepParams(EntityId id) const {
    auto it = sweepParams_.find(id.raw);
    return it != sweepParams_.end() ? &it->second : nullptr;
}
const BooleanParams* SceneStore::booleanParams(EntityId id) const {
    auto it = booleanParams_.find(id.raw);
    return it != booleanParams_.end() ? &it->second : nullptr;
}
const CameraParams* SceneStore::cameraParams(EntityId id) const {
    auto it = cameraParams_.find(id.raw);
    return it != cameraParams_.end() ? &it->second : nullptr;
}
const SplinePatchParams* SceneStore::splinePatchParams(EntityId id) const {
    auto it = splinePatchParams_.find(id.raw);
    return it != splinePatchParams_.end() ? &it->second : nullptr;
}
const TargetParams* SceneStore::targetParams(EntityId id) const {
    auto it = targetParams_.find(id.raw);
    return it != targetParams_.end() ? &it->second : nullptr;
}
const cad::UniteParams* SceneStore::uniteParams(EntityId id) const {
    auto it = uniteParams_.find(id.raw);
    return it != uniteParams_.end() ? &it->second : nullptr;
}
const parametric::ParamSolidDesc* SceneStore::paramSolidDesc(EntityId id) const {
    auto it = paramSolidDescs_.find(id.raw);
    return it != paramSolidDescs_.end() ? &it->second : nullptr;
}
const parametric::ParamSplineDesc* SceneStore::paramSplineDesc(EntityId id) const {
    auto it = paramSplineDescs_.find(id.raw);
    return it != paramSplineDescs_.end() ? &it->second : nullptr;
}
const plants::PlantParams* SceneStore::plantParams(EntityId id) const {
    auto it = plantParams_.find(id.raw);
    return it != plantParams_.end() ? &it->second : nullptr;
}
const StockAssetParams* SceneStore::stockAssetParams(EntityId id) const {
    auto it = stockAssetParams_.find(id.raw);
    return it != stockAssetParams_.end() ? &it->second : nullptr;
}

MorphTag* SceneStore::morphTag(EntityId id) {
    auto it = morphTags_.find(id.raw);
    return it != morphTags_.end() ? &it->second : nullptr;
}
const MorphTag* SceneStore::morphTag(EntityId id) const {
    auto it = morphTags_.find(id.raw);
    return it != morphTags_.end() ? &it->second : nullptr;
}
MorphTag& SceneStore::ensureMorphTag(EntityId id) {
    ++cadGeneratorRevision_;
    return morphTags_[id.raw];
}
void SceneStore::removeMorphTag(EntityId id) {
    if (morphTags_.erase(id.raw) > 0) ++cadGeneratorRevision_;
}

SplinePhysicsTag* SceneStore::physicsTag(EntityId id) {
    auto it = physicsTags_.find(id.raw);
    return it != physicsTags_.end() ? &it->second : nullptr;
}
const SplinePhysicsTag* SceneStore::physicsTag(EntityId id) const {
    auto it = physicsTags_.find(id.raw);
    return it != physicsTags_.end() ? &it->second : nullptr;
}
SplinePhysicsTag& SceneStore::ensurePhysicsTag(EntityId id) {
    return physicsTags_[id.raw];
}
void SceneStore::removePhysicsTag(EntityId id) {
    physicsTags_.erase(id.raw);
}

CurvatureTag* SceneStore::curvatureTag(EntityId id) {
    auto it = curvatureTags_.find(id.raw);
    return (it != curvatureTags_.end() && !it->second.empty()) ? &it->second[0] : nullptr;
}
const CurvatureTag* SceneStore::curvatureTag(EntityId id) const {
    auto it = curvatureTags_.find(id.raw);
    return (it != curvatureTags_.end() && !it->second.empty()) ? &it->second[0] : nullptr;
}
std::vector<CurvatureTag>* SceneStore::curvatureTags(EntityId id) {
    auto it = curvatureTags_.find(id.raw);
    return it != curvatureTags_.end() ? &it->second : nullptr;
}
const std::vector<CurvatureTag>* SceneStore::curvatureTags(EntityId id) const {
    auto it = curvatureTags_.find(id.raw);
    return it != curvatureTags_.end() ? &it->second : nullptr;
}
CurvatureTag& SceneStore::ensureCurvatureTag(EntityId id) {
    ++cadGeneratorRevision_;
    auto& vec = curvatureTags_[id.raw];
    if (vec.empty()) vec.emplace_back();
    return vec[0];
}
CurvatureTag& SceneStore::addCurvatureTag(EntityId id, CurvatureTag tag) {
    ++cadGeneratorRevision_;
    auto& vec = curvatureTags_[id.raw];
    vec.push_back(std::move(tag));
    return vec.back();
}
bool SceneStore::removeCurvatureTagAt(EntityId id, u32 tagIdx) {
    auto it = curvatureTags_.find(id.raw);
    if (it == curvatureTags_.end() || tagIdx >= it->second.size()) return false;
    it->second.erase(it->second.begin() + static_cast<ptrdiff_t>(tagIdx));
    if (it->second.empty()) curvatureTags_.erase(it);
    ++cadGeneratorRevision_;
    return true;
}
void SceneStore::removeCurvatureTag(EntityId id) {
    if (curvatureTags_.erase(id.raw) > 0) ++cadGeneratorRevision_;
}

QuadPatchTag* SceneStore::quadPatchTag(EntityId id) {
    auto it = quadPatchTags_.find(id.raw);
    return it != quadPatchTags_.end() ? &it->second : nullptr;
}
const QuadPatchTag* SceneStore::quadPatchTag(EntityId id) const {
    auto it = quadPatchTags_.find(id.raw);
    return it != quadPatchTags_.end() ? &it->second : nullptr;
}
QuadPatchTag& SceneStore::ensureQuadPatchTag(EntityId id) {
    ++cadGeneratorRevision_;
    return quadPatchTags_[id.raw];
}
void SceneStore::removeQuadPatchTag(EntityId id) {
    auto it = quadPatchTags_.find(id.raw);
    if (it == quadPatchTags_.end()) return;
    if (it->second.hasSourceBackup && it->second.sourceBackup) {
        pendingQuadPatchRestores_.emplace_back(id, it->second.sourceBackup);
    }
    quadPatchTags_.erase(it);
    ++cadGeneratorRevision_;
}

const std::vector<MaterialFaceTag>* SceneStore::materialTags(EntityId id) const {
    auto it = materialTags_.find(id.raw);
    return it != materialTags_.end() ? &it->second : nullptr;
}
void SceneStore::setMaterialTags(EntityId id, std::vector<MaterialFaceTag> tags) {
    if (tags.empty()) materialTags_.erase(id.raw);
    else materialTags_[id.raw] = std::move(tags);
    fullGpuUploadPending_ = true;
    ++materialRevision_;
}

bool SceneStore::remapEntityMaterialFaceTags(EntityId id, std::span<const u32> oldToNewTriMap, u32 newTriCount) {
    auto it = materialTags_.find(id.raw);
    if (it == materialTags_.end() || it->second.empty()) return false;
    bool changed = false;
    const u32 maskByteCount = std::max<u32>(1u, (newTriCount + 7u) / 8u);
    for (auto& tag : it->second) {
        if (tag.faceIndices.empty()) {
            if (tag.authoredFaceMaskBytes > 0u && tag.authoredFaceMaskBytes != maskByteCount) {
                tag.authoredFaceMaskBytes = maskByteCount;
                changed = true;
            }
            continue;
        }
        std::vector<u32> remapped;
        remapped.reserve(tag.faceIndices.size());
        for (u32 oldFi : tag.faceIndices) {
            if (oldFi < oldToNewTriMap.size()) {
                const u32 newFi = oldToNewTriMap[oldFi];
                if (newFi != kInvalidU32 && newFi < newTriCount) {
                    remapped.push_back(newFi);
                }
            }
        }
        std::sort(remapped.begin(), remapped.end());
        remapped.erase(std::unique(remapped.begin(), remapped.end()), remapped.end());
        if (remapped != tag.faceIndices) {
            tag.faceIndices = std::move(remapped);
            // If all masked faces were collapsed/dropped, preserve an explicit empty bitmask
            // rather than silently promoting a masked tag into an unmasked whole-object override!
            if (tag.faceIndices.empty() && tag.cellIndices.empty()) {
                tag.authoredFaceMaskBytes = maskByteCount;
            } else if (tag.authoredFaceMaskBytes > 0u) {
                tag.authoredFaceMaskBytes = maskByteCount;
            }
            changed = true;
        }
    }
    if (changed) {
        fullGpuUploadPending_ = true;
        ++materialRevision_;
    }
    return changed;
}

void SceneStore::applyMaterialTagsToMesh(EntityId id, CanonicalMesh& mesh) const {
    auto it = materialTags_.find(id.raw);
    if (it == materialTags_.end() || it->second.empty()) return;
    const size_t triCount = mesh.indices.size() / 3u;
    if (triCount == 0) return;

    bool anyMasked = false;
    for (const auto& t : it->second) {
        if (t.materialId != kInvalidU32 && t.materialId < materials_.size() &&
            (!t.faceIndices.empty() || !t.cellIndices.empty())) {
            anyMasked = true;
            break;
        }
    }
    if (!anyMasked) return;

    if (mesh.triMaterialIds.size() != triCount) mesh.triMaterialIds.assign(triCount, 0u);
    auto findOrAddSlot = [&](u32 matId) -> u16 {
        for (size_t i = 0; i < mesh.materialPalette.size(); ++i) {
            if (mesh.materialPalette[i] == matId) return static_cast<u16>(i + 1u);
        }
        mesh.materialPalette.push_back(matId);
        return static_cast<u16>(mesh.materialPalette.size());
    };

    const bool hasCells = (mesh.triCellIds.size() == triCount);
    for (const auto& tag : it->second) {
        if (tag.materialId == kInvalidU32 || tag.materialId >= materials_.size()) continue;
        if (tag.faceIndices.empty() && tag.cellIndices.empty()) continue;
        const u16 slot1 = findOrAddSlot(tag.materialId);
        if (hasCells && !tag.cellIndices.empty()) {
            std::unordered_set<u32> cellSet(tag.cellIndices.begin(), tag.cellIndices.end());
            for (size_t ti = 0; ti < triCount; ++ti) {
                if (cellSet.contains(mesh.triCellIds[ti])) mesh.triMaterialIds[ti] = slot1;
            }
        } else {
            for (u32 fi : tag.faceIndices) {
                if (fi < triCount) mesh.triMaterialIds[fi] = slot1;
            }
        }
    }
}
u32 SceneStore::effectiveMaterialId(EntityId id) const {
    if (!isAlive(id)) return kInvalidU32;
    u32 slot = handles_.toDense(id);
    u32 guard = 0;
    while (slot != kInvalidU32 && slot < materialIds_.size() && guard++ < count()) {
        if (materialIds_[slot] != kInvalidU32 && materialIds_[slot] < materials_.size()) {
            return materialIds_[slot];
        }
        slot = parentSlots_[slot];
    }
    return kInvalidU32;
}

void SceneStore::setInstanceParams(EntityId id, const InstanceParams& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const InstanceParams before = instanceParams_.contains(id.raw) ? instanceParams_[id.raw] : InstanceParams{};
    kinds_[slot] = EntityKind::Instance;
    instanceParams_[id.raw] = p;
    fullGpuUploadPending_ = true;
    ++structureRevision_;
    if (recordUndo) {
        auto op = HistoryEntityMetaOp::make<InstanceParams>(guids_[slot], EntityMetaField::InstanceParams, before, p);
        HistoryEntry h{"Edit Instance", {std::move(op)}};
        commitHistory(std::move(h));
    }
}

void SceneStore::setSymmetryParams(EntityId id, const SymmetryParams& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const SymmetryParams before = symmetryParams_.contains(id.raw) ? symmetryParams_[id.raw] : SymmetryParams{};
    kinds_[slot] = EntityKind::Symmetry;
    symmetryParams_[id.raw] = p;
    fullGpuUploadPending_ = true;
    ++structureRevision_;
    if (recordUndo) {
        auto op = HistoryEntityMetaOp::make<SymmetryParams>(guids_[slot], EntityMetaField::SymmetryParams, before, p);
        HistoryEntry h{"Edit Symmetry", {std::move(op)}};
        commitHistory(std::move(h));
    }
}

void SceneStore::setClonerParams(EntityId id, const ClonerParams& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const ClonerParams before = clonerParams_.contains(id.raw) ? clonerParams_[id.raw] : ClonerParams{};
    kinds_[slot] = EntityKind::Cloner;
    clonerParams_[id.raw] = p;
    fullGpuUploadPending_ = true;
    ++structureRevision_;
    if (recordUndo) {
        auto op = HistoryEntityMetaOp::make<ClonerParams>(guids_[slot], EntityMetaField::ClonerParams, before, p);
        HistoryEntry h{"Edit Cloner", {std::move(op)}};
        commitHistory(std::move(h));
    }
}

void SceneStore::setLightParams(EntityId id, const LightParams& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const LightParams before = lightParams_.contains(id.raw) ? lightParams_[id.raw] : LightParams{};
    kinds_[slot] = EntityKind::Light;
    lightParams_[id.raw] = p;
    ++lightRevision_;
    ++structureRevision_;
    if (recordUndo) {
        auto op = HistoryEntityMetaOp::make<LightParams>(guids_[slot], EntityMetaField::LightParams, before, p);
        HistoryEntry h{"Edit Light", {std::move(op)}};
        commitHistory(std::move(h));
    }
}

void SceneStore::setSplineData(EntityId id, const SplineNodeData& d, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const SplineNodeData before = splineData_.contains(id.raw) ? splineData_[id.raw] : SplineNodeData{};
    if (kinds_[slot] != EntityKind::SplinePatch) kinds_[slot] = EntityKind::Spline;
    splineData_[id.raw] = d;
    localSpheres_[slot] = spline_edit::computeCageSphere(d.cage);
    // Keep MorphTag synchronized with spline edits: adapt reference in Modelling mode, suspend auto-eval in Edit mode!
    bool adaptedMorph = false;
    Guid128 morphOwnerGuid{};
    MorphTag beforeMorph{}, afterMorph{};
    if (!historyReplay_) {
        const EntityId mOwner = resolveMorphOwner(id);
        if (mOwner.isValid()) {
            if (MorphTag* mt = morphTag(mOwner); mt && mt->isSplineDomain) {
                if (mt->mode == MorphMode::Modelling) {
                    beforeMorph = *mt;
                    mt->adaptSplineReference(d.cage);
                    afterMorph = *mt;
                    morphOwnerGuid = guids_[handles_.toDense(mOwner)];
                    adaptedMorph = true;
                } else if (mt->mode == MorphMode::Edit) {
                    mt->editSession.suspendAutoEval = true;
                }
            }
        }
    }
    fullGpuUploadPending_ = true;
    ++cadGeneratorRevision_;
    ++structureRevision_;
    if (recordUndo) {
        auto op = HistoryEntityMetaOp::make<SplineNodeData>(guids_[slot], EntityMetaField::SplineData, before, d);
        HistoryEntry h{"Edit Spline", {std::move(op)}};
        if (adaptedMorph && morphOwnerGuid.isValid()) {
            HistoryCustomOp mop{};
            mop.approxBytes = sizeof(MorphTag) * 2u + morphHeapBytes(beforeMorph) + morphHeapBytes(afterMorph) + 128u;
            mop.undoFn = [this, morphOwnerGuid, bm = std::move(beforeMorph)]() {
                const EntityId eid = findByGuid(morphOwnerGuid);
                if (eid.isValid() && isAlive(eid)) {
                    ensureMorphTag(eid) = bm;
                    markCadDirty();
                }
            };
            mop.redoFn = [this, morphOwnerGuid, am = std::move(afterMorph)]() {
                const EntityId eid = findByGuid(morphOwnerGuid);
                if (eid.isValid() && isAlive(eid)) {
                    ensureMorphTag(eid) = am;
                    markCadDirty();
                }
            };
            h.ops.push_back(std::move(mop));
        }
        commitHistory(std::move(h));
    }
}

void SceneStore::setExtrudeParams(EntityId id, const cad::ExtrudeParams& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const cad::ExtrudeParams before = extrudeParams_.contains(id.raw) ? extrudeParams_[id.raw] : cad::ExtrudeParams{};
    kinds_[slot] = EntityKind::Extrude;
    extrudeParams_[id.raw] = p;
    fullGpuUploadPending_ = true;
    ++cadGeneratorRevision_;
    ++structureRevision_;
    if (recordUndo) {
        auto op = HistoryEntityMetaOp::make<cad::ExtrudeParams>(guids_[slot], EntityMetaField::ExtrudeParams, before, p);
        HistoryEntry h{"Edit Extrude", {std::move(op)}};
        commitHistory(std::move(h));
    }
}

void SceneStore::setLatheParams(EntityId id, const cad::LatheParams& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const cad::LatheParams before = latheParams_.contains(id.raw) ? latheParams_[id.raw] : cad::LatheParams{};
    kinds_[slot] = EntityKind::Lathe;
    latheParams_[id.raw] = p;
    fullGpuUploadPending_ = true;
    ++cadGeneratorRevision_;
    ++structureRevision_;
    if (recordUndo) {
        auto op = HistoryEntityMetaOp::make<cad::LatheParams>(guids_[slot], EntityMetaField::LatheParams, before, p);
        HistoryEntry h{"Edit Lathe", {std::move(op)}};
        commitHistory(std::move(h));
    }
}

void SceneStore::setSweepParams(EntityId id, const cad::SweepParams& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const cad::SweepParams before = sweepParams_.contains(id.raw) ? sweepParams_[id.raw] : cad::SweepParams{};
    kinds_[slot] = EntityKind::Sweep;
    sweepParams_[id.raw] = p;
    fullGpuUploadPending_ = true;
    ++cadGeneratorRevision_;
    ++structureRevision_;
    if (recordUndo) {
        auto op = HistoryEntityMetaOp::make<cad::SweepParams>(guids_[slot], EntityMetaField::SweepParams, before, p);
        HistoryEntry h{"Edit Sweep", {std::move(op)}};
        commitHistory(std::move(h));
    }
}

void SceneStore::setBooleanParams(EntityId id, const BooleanParams& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const BooleanParams before = booleanParams_.contains(id.raw) ? booleanParams_[id.raw] : BooleanParams{};
    kinds_[slot] = EntityKind::Boolean;
    booleanParams_[id.raw] = p;
    fullGpuUploadPending_ = true;
    ++cadGeneratorRevision_;
    ++structureRevision_;
    if (recordUndo) {
        auto op = HistoryEntityMetaOp::make<BooleanParams>(guids_[slot], EntityMetaField::BooleanParams, before, p);
        HistoryEntry h{"Edit Boolean", {std::move(op)}};
        commitHistory(std::move(h));
    }
}

void SceneStore::setCameraParams(EntityId id, const CameraParams& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const CameraParams before = cameraParams_.contains(id.raw) ? cameraParams_[id.raw] : CameraParams{};
    kinds_[slot] = EntityKind::Camera;
    cameraParams_[id.raw] = p;
    ++structureRevision_;
    if (recordUndo) {
        auto op = HistoryEntityMetaOp::make<CameraParams>(guids_[slot], EntityMetaField::CameraParams, before, p);
        commitHistory(HistoryEntry{"Edit Camera", {std::move(op)}});
    } else {
        refreshHistoryTextureBytes();
        if (!historyReplay_) enforceHistoryBudget();
    }
}

void SceneStore::setSplinePatchParams(EntityId id, const SplinePatchParams& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const SplinePatchParams before = splinePatchParams_.contains(id.raw) ? splinePatchParams_[id.raw] : SplinePatchParams{};
    kinds_[slot] = EntityKind::SplinePatch;
    splinePatchParams_[id.raw] = p;
    fullGpuUploadPending_ = true;
    ++cadGeneratorRevision_;
    ++structureRevision_;
    if (recordUndo) {
        auto op = HistoryEntityMetaOp::make<SplinePatchParams>(guids_[slot], EntityMetaField::SplinePatchParams, before, p);
        commitHistory(HistoryEntry{"Edit SplinePatch", {std::move(op)}});
    }
}

void SceneStore::setTargetParams(EntityId id, const TargetParams& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    TargetParams sanitized = p;
    if (sanitized.targetGuid.isValid()) {
        const EntityId refId = findByGuid(sanitized.targetGuid);
        if (!refId.isValid() || !isTargetLinkValid(id, refId)) return;
    }
    const TargetParams before = targetParams_.contains(id.raw) ? targetParams_[id.raw] : TargetParams{};
    kinds_[slot] = EntityKind::Target;
    targetParams_[id.raw] = sanitized;
    allTransformsDirty_ = true;
    fullGpuUploadPending_ = true;
    ++transformRevision_;
    ++structureRevision_;
    if (recordUndo) {
        auto op = HistoryEntityMetaOp::make<TargetParams>(guids_[slot], EntityMetaField::TargetParams, before, sanitized);
        commitHistory(HistoryEntry{"Edit Target", {std::move(op)}});
    }
}

void SceneStore::setUniteParams(EntityId id, const cad::UniteParams& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const cad::UniteParams before = uniteParams_.contains(id.raw) ? uniteParams_[id.raw] : cad::UniteParams{};
    kinds_[slot] = EntityKind::Unite;
    uniteParams_[id.raw] = p;
    fullGpuUploadPending_ = true;
    ++cadGeneratorRevision_;
    ++structureRevision_;
    if (recordUndo) {
        auto op = HistoryEntityMetaOp::make<cad::UniteParams>(guids_[slot], EntityMetaField::UniteParams, before, p);
        commitHistory(HistoryEntry{"Edit Unite", {std::move(op)}});
    }
}

void SceneStore::setParamSolidDesc(EntityId id, const parametric::ParamSolidDesc& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const parametric::ParamSolidDesc before = paramSolidDescs_.contains(id.raw) ? paramSolidDescs_[id.raw] : parametric::ParamSolidDesc{};
    kinds_[slot] = EntityKind::ParamSolid;
    paramSolidDescs_[id.raw] = p;
    fullGpuUploadPending_ = true;
    ++cadGeneratorRevision_;
    ++structureRevision_;
    if (recordUndo) {
        auto op = HistoryEntityMetaOp::make<parametric::ParamSolidDesc>(guids_[slot], EntityMetaField::ParamSolidDesc, before, p);
        commitHistory(HistoryEntry{"Edit Parametric Solid", {std::move(op)}});
    }
}

void SceneStore::setParamSplineDesc(EntityId id, const parametric::ParamSplineDesc& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const parametric::ParamSplineDesc before = paramSplineDescs_.contains(id.raw) ? paramSplineDescs_[id.raw] : parametric::ParamSplineDesc{};
    kinds_[slot] = EntityKind::ParamSpline;
    paramSplineDescs_[id.raw] = p;
    fullGpuUploadPending_ = true;
    ++cadGeneratorRevision_;
    ++structureRevision_;
    if (recordUndo) {
        auto op = HistoryEntityMetaOp::make<parametric::ParamSplineDesc>(guids_[slot], EntityMetaField::ParamSplineDesc, before, p);
        commitHistory(HistoryEntry{"Edit Parametric Spline", {std::move(op)}});
    }
}

void SceneStore::setPlantParams(EntityId id, const plants::PlantParams& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const plants::PlantParams before = plantParams_.contains(id.raw) ? plantParams_[id.raw] : plants::PlantParams{};
    kinds_[slot] = EntityKind::Plant;
    plants::PlantParams next = p;
    if (before.preset != next.preset) {
        // Switching plant species drops stale species-bound library slots & face tags so
        // duplicated trees never overwrite or inherit the original tree's materials.
        next.librarySlots.clear();
        if (auto bIt = plantMatBindings_.find(id.raw); bIt != plantMatBindings_.end()) {
            if (auto tIt = materialTags_.find(id.raw); tIt != materialTags_.end()) {
                std::erase_if(tIt->second, [&](const MaterialFaceTag& tg) {
                    return tg.materialId == bIt->second.barkMatId || tg.materialId == bIt->second.foliageMatId;
                });
                if (tIt->second.empty()) materialTags_.erase(tIt);
            }
        }
    }
    plantParams_[id.raw] = next;
    fullGpuUploadPending_ = true;
    ++cadGeneratorRevision_;
    ++structureRevision_;
    if (recordUndo) {
        auto op = HistoryEntityMetaOp::make<plants::PlantParams>(guids_[slot], EntityMetaField::PlantParams, before, next);
        commitHistory(HistoryEntry{"Edit Plant", {std::move(op)}});
    }
}

void SceneStore::setStockAssetParams(EntityId id, const StockAssetParams& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const StockAssetParams before = stockAssetParams_.contains(id.raw) ? stockAssetParams_[id.raw] : StockAssetParams{};
    kinds_[slot] = EntityKind::StockAsset;
    stockAssetParams_[id.raw] = p;
    ++structureRevision_;
    if (recordUndo) {
        const Guid128 g = guids_[slot];
        HistoryCustomOp cop{};
        cop.undoFn = [this, g, before]() {
            EntityId eid = findByGuid(g);
            if (eid.isValid()) setStockAssetParams(eid, before, false);
        };
        cop.redoFn = [this, g, p]() {
            EntityId eid = findByGuid(g);
            if (eid.isValid()) setStockAssetParams(eid, p, false);
        };
        cop.approxBytes = sizeof(StockAssetParams) * 2u + stockAssetHeapBytes(before) + stockAssetHeapBytes(p) + 64u;
        commitHistory(HistoryEntry{"Edit Stock Asset", {std::move(cop)}});
    }
}

bool SceneStore::applyStockCarColorPreset(EntityId id, const std::string& presetName, bool recordUndo) {
    if (!isAlive(id)) return false;
    struct CarPresetHsl { const char* name; f32 h, s, l; };
    // Exact index.html carPaintPresets table!
    static constexpr CarPresetHsl kPresets[] = {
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
    const CarPresetHsl* found = nullptr;
    for (const auto& pr : kPresets) {
        if (presetName == pr.name) { found = &pr; break; }
    }
    if (!found) return false;

    // Find paint material used by subtree (name containing "paint"/"body"/"car", else first opaque non-default material)
    u32 paintMatId = kInvalidU32;
    u32 fallbackMatId = kInvalidU32;
    const auto sub = subtreeOf(id);
    for (EntityId eid : sub) {
        const u32 mid = effectiveMaterialId(eid);
        if (mid == kInvalidU32 || mid >= materials_.size()) continue;
        std::string lower = materials_[mid].name;
        for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (lower.find("paint") != std::string::npos || lower.find("body") != std::string::npos ||
            lower.find("lacquer") != std::string::npos || lower.find("coat") != std::string::npos) {
            paintMatId = mid;
            break;
        }
        if (fallbackMatId == kInvalidU32 && materials_[mid].opac < 10.0 && mid > 0) {
            fallbackMatId = mid;
        }
    }
    if (paintMatId == kInvalidU32) paintMatId = fallbackMatId;

    StockAssetParams sp = stockAssetParams_.contains(id.raw) ? stockAssetParams_[id.raw] : StockAssetParams{};
    const StockAssetParams beforeSp = sp;
    sp.kind   = "car";
    sp.preset = presetName;
    stockAssetParams_[id.raw] = sp;

    if (paintMatId != kInvalidU32 && paintMatId < materials_.size()) {
        const MaterialRecord beforeMat = materials_[paintMatId];
        const Guid128 paintUid = beforeMat.uid;
        MaterialRecord afterMat = beforeMat;
        afterMat.h = found->h;
        afterMat.s = found->s;
        afterMat.l = found->l;
        if (recordUndo) {
            const Guid128 g = guids_[handles_.toDense(id)];
            materials_[paintMatId] = afterMat;
            ++materialRevision_;
            fullGpuUploadPending_ = true;
            HistoryCustomOp cop{};
            cop.textureLeases = materialTextureLeases(std::span<const MaterialRecord>(&beforeMat, 1u));
            cop.undoFn = [this, g, beforeSp, paintUid, paintMatId, beforeMat]() {
                if (EntityId eid = findByGuid(g); eid.isValid()) stockAssetParams_[eid.raw] = beforeSp;
                u32 idx = kInvalidU32;
                if (auto it = materialGuidMap_.find(paintUid); it != materialGuidMap_.end()) idx = it->second;
                else if (paintMatId < materials_.size()) idx = paintMatId;
                if (idx < materials_.size()) { materials_[idx] = beforeMat; ++materialRevision_; fullGpuUploadPending_ = true; }
            };
            cop.redoFn = [this, g, sp, paintUid, paintMatId, afterMat]() {
                if (EntityId eid = findByGuid(g); eid.isValid()) stockAssetParams_[eid.raw] = sp;
                u32 idx = kInvalidU32;
                if (auto it = materialGuidMap_.find(paintUid); it != materialGuidMap_.end()) idx = it->second;
                else if (paintMatId < materials_.size()) idx = paintMatId;
                if (idx < materials_.size()) { materials_[idx] = afterMat; ++materialRevision_; fullGpuUploadPending_ = true; }
            };
            cop.approxBytes = sizeof(MaterialRecord) * 2u + sizeof(StockAssetParams) * 2u +
                              stockAssetHeapBytes(beforeSp) + stockAssetHeapBytes(sp) +
                              stringHeapBytes(beforeMat.name) + stringHeapBytes(afterMat.name) + 64u;
            commitHistory(HistoryEntry{"Car Paint Preset", {std::move(cop)}});
        } else {
            updateMaterial(paintMatId, afterMat);
        }
        return true;
    }
    if (recordUndo && beforeSp.preset != sp.preset) {
        const Guid128 g = guids_[handles_.toDense(id)];
        HistoryCustomOp cop{};
        cop.undoFn = [this, g, beforeSp]() {
            if (EntityId eid = findByGuid(g); eid.isValid()) stockAssetParams_[eid.raw] = beforeSp;
            ++structureRevision_;
        };
        cop.redoFn = [this, g, sp]() {
            if (EntityId eid = findByGuid(g); eid.isValid()) stockAssetParams_[eid.raw] = sp;
            ++structureRevision_;
        };
        cop.approxBytes = sizeof(StockAssetParams) * 2u + stockAssetHeapBytes(beforeSp) + stockAssetHeapBytes(sp) + 64u;
        commitHistory(HistoryEntry{"Car Paint Preset", {std::move(cop)}});
    }
    return true;
}

// =============================================================================
// Hierarchy, Snapshots, Group, Ungroup, Duplicate, Delete, Rescale, AutoPivot
// =============================================================================

EntityId SceneStore::parentOf(EntityId id) const {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return EntityId::invalid();
    const u32 p = parentSlots_[slot];
    return (p != kInvalidU32 && p < entityIds_.size()) ? entityIds_[p] : EntityId::invalid();
}

std::vector<EntityId> SceneStore::childrenOf(EntityId id) const {
    std::vector<EntityId> out;
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return out;
    const auto children = childSlotsOf(slot);
    out.reserve(children.size());
    for (u32 child : children) out.push_back(entityIds_[child]);
    return out;
}

i32 SceneStore::siblingOrderOf(EntityId id) const {
    const u32 s = handles_.toDense(id);
    return (s != kInvalidU32 && s < siblingOrders_.size()) ? siblingOrders_[s] : 0;
}

std::vector<Guid128> SceneStore::orderedGuids() const {
    const u32 n = count();
    std::vector<EntityId> roots;
    roots.reserve(n);
    for (u32 i = 0; i < n; ++i) {
        if (parentSlots_[i] == kInvalidU32) roots.push_back(entityIds_[i]);
    }
    if (roots.size() > 1) {
        std::stable_sort(roots.begin(), roots.end(), [&](EntityId a, EntityId b) {
            return siblingOrderOf(a) < siblingOrderOf(b);
        });
    }
    std::vector<Guid128> out;
    out.reserve(n);
    std::unordered_set<u32> seen;
    seen.reserve(n);
    auto visit = [&](auto& self, EntityId id) -> void {
        if (!isAlive(id) || !seen.insert(id.raw).second) return;
        out.push_back(guids_[handles_.toDense(id)]);
        for (EntityId c : childrenOf(id)) self(self, c);
    };
    for (EntityId r : roots) visit(visit, r);
    for (u32 i = 0; i < n; ++i) {
        if (seen.insert(entityIds_[i].raw).second) out.push_back(guids_[i]);
    }
    return out;
}

bool SceneStore::reorderEntityRelativeTo(EntityId id, EntityId targetSibling, bool placeAfter, bool recordUndo) {
    if (!isAlive(id) || !isAlive(targetSibling) || id == targetSibling) return false;
    if (isAncestorOf(id, targetSibling)) return false;

    const EntityId targetParent = parentOf(targetSibling);
    const EntityId oldParent    = parentOf(id);

    const u32 slot = handles_.toDense(id);
    const Guid128 eGuid = guids_[slot];
    const Guid128 oldPGuid = oldParent.isValid() ? guids_[handles_.toDense(oldParent)] : Guid128{};
    const Guid128 newPGuid = targetParent.isValid() ? guids_[handles_.toDense(targetParent)] : Guid128{};
    const Mat4d beforeLocal = localTransforms_[slot];
    const i32 movedBeforeOrder = siblingOrders_[slot];
    const bool wasCustom = hasCustomSiblingOrder_;

    bool reparented = false;
    if (oldParent != targetParent) {
        if (!reparentEntity(id, targetParent, true, false)) return false;
        reparented = true;
    }

    // Gather all siblings under targetParent in current display order
    std::vector<EntityId> sibs;
    const u32 pSlot = targetParent.isValid() ? handles_.toDense(targetParent) : kInvalidU32;
    for (u32 i = 0; i < count(); ++i) {
        if (parentSlots_[i] == pSlot) sibs.push_back(entityIds_[i]);
    }
    std::stable_sort(sibs.begin(), sibs.end(), [&](EntityId a, EntityId b) {
        return siblingOrderOf(a) < siblingOrderOf(b);
    });

    // Capture exact GUID-keyed sibling orders before mutation (survives destroy+restore cycles!)
    std::vector<std::pair<Guid128, i32>> beforeOrders;
    beforeOrders.reserve(sibs.size() + 1u);
    for (EntityId sId : sibs) {
        const u32 ss = handles_.toDense(sId);
        beforeOrders.emplace_back(guids_[ss], (sId == id) ? movedBeforeOrder : siblingOrders_[ss]);
    }

    sibs.erase(std::remove(sibs.begin(), sibs.end(), id), sibs.end());
    auto posIt = std::find(sibs.begin(), sibs.end(), targetSibling);
    if (posIt == sibs.end()) return false;
    if (placeAfter) ++posIt;
    sibs.insert(posIt, id);

    std::vector<std::pair<Guid128, i32>> afterOrders;
    afterOrders.reserve(sibs.size());
    for (size_t i = 0; i < sibs.size(); ++i) {
        const u32 ss = handles_.toDense(sibs[i]);
        const i32 ord = static_cast<i32>(i * 16u);
        siblingOrders_[ss] = ord;
        afterOrders.emplace_back(guids_[ss], ord);
    }
    if (static_cast<i32>(sibs.size() * 16u + 16u) > nextSiblingOrder_) {
        nextSiblingOrder_ = static_cast<i32>(sibs.size() * 16u + 16u);
    }
    hasCustomSiblingOrder_ = true;
    ++structureRevision_;
    if (hasCadGenerators()) ++cadGeneratorRevision_;
    fullGpuUploadPending_ = true;

    if (recordUndo) {
        HistoryEntry h{};
        h.label = reparented ? "Reparent & Reorder" : "Reorder";
        if (reparented) {
            h.ops.push_back(HistoryReparentOp{eGuid, oldPGuid, newPGuid, beforeLocal, localTransforms_[handles_.toDense(id)]});
        }
        HistoryCustomOp cop{};
        cop.approxBytes = vectorHeapBytes(beforeOrders) + vectorHeapBytes(afterOrders);
        auto undoFn = [this, b = std::move(beforeOrders), wasCustom]() {
            for (const auto& [g, ord] : b) {
                const EntityId eid = findByGuid(g);
                if (eid.isValid()) siblingOrders_[handles_.toDense(eid)] = ord;
            }
            hasCustomSiblingOrder_ = wasCustom;
            ++structureRevision_;
            if (hasCadGenerators()) ++cadGeneratorRevision_;
            fullGpuUploadPending_ = true;
        };
        auto redoFn = [this, a = std::move(afterOrders)]() {
            for (const auto& [g, ord] : a) {
                const EntityId eid = findByGuid(g);
                if (eid.isValid()) siblingOrders_[handles_.toDense(eid)] = ord;
            }
            hasCustomSiblingOrder_ = true;
            ++structureRevision_;
            if (hasCadGenerators()) ++cadGeneratorRevision_;
            fullGpuUploadPending_ = true;
        };
        cop.approxBytes += sizeof(undoFn) + sizeof(redoFn) + 64u; // Callable bodies and conservative type-erasure control storage.
        cop.undoFn = std::move(undoFn);
        cop.redoFn = std::move(redoFn);
        h.ops.push_back(std::move(cop));
        commitHistory(std::move(h));
    }
    return true;
}

std::vector<EntityId> SceneStore::subtreeOf(EntityId root) const {
    std::vector<EntityId> out;
    if (!isAlive(root)) return out;
    std::unordered_set<u32> seen;
    auto visit = [&](auto& self, EntityId id) -> void {
        if (!isAlive(id) || !seen.insert(id.raw).second) return;
        out.push_back(id);
        for (EntityId c : childrenOf(id)) self(self, c);
    };
    visit(visit, root);
    return out;
}

bool SceneStore::isTargetLinkValid(EntityId targetEntity, EntityId refEntity) const {
    if (!targetEntity.isValid() || !isAlive(targetEntity)) return false;
    if (!refEntity.isValid()) return true; // Clearing link is always valid
    if (!isAlive(refEntity) || refEntity == targetEntity) return false;
    const u32 refSlot = handles_.toDense(refEntity);
    if (kinds_[refSlot] == EntityKind::Target) return false;
    if (isAncestorOf(refEntity, targetEntity)) return false;
    // Detect indirect cycles combining parent hierarchy and all Target constraint links (matches index.html:18852)
    std::unordered_map<u32, std::vector<u32>> links;
    for (const auto& [rawId, tp] : targetParams_) {
        const EntityId tid{rawId};
        if (!isAlive(tid) || tid == targetEntity || !tp.targetGuid.isValid()) continue;
        const EntityId src = findByGuid(tp.targetGuid);
        if (src.isValid()) links[src.raw].push_back(tid.raw);
    }
    links[refEntity.raw].push_back(targetEntity.raw);
    std::unordered_set<u32> visiting, done;
    auto check = [&](auto& self, u32 curRaw) -> bool {
        if (visiting.contains(curRaw)) return false;
        if (done.contains(curRaw)) return true;
        visiting.insert(curRaw);
        const EntityId curId{curRaw};
        if (isAlive(curId)) {
            const EntityId p = parentOf(curId);
            if (p.isValid() && !self(self, p.raw)) return false;
        }
        if (auto it = links.find(curRaw); it != links.end()) {
            for (u32 nxt : it->second) {
                if (!self(self, nxt)) return false;
            }
        }
        visiting.erase(curRaw);
        done.insert(curRaw);
        return true;
    };
    for (const auto& [k, _] : links) {
        if (!check(check, k)) return false;
    }
    return true;
}

bool SceneStore::wouldReparentCreateTargetCycle(EntityId id, EntityId newParent) const {
    if (targetParams_.empty() || !id.isValid() || !isAlive(id)) return false;
    std::unordered_map<u32, std::vector<u32>> links;
    for (const auto& [rawId, tp] : targetParams_) {
        const EntityId tid{rawId};
        if (!isAlive(tid) || !tp.targetGuid.isValid()) continue;
        const EntityId src = findByGuid(tp.targetGuid);
        if (src.isValid()) links[src.raw].push_back(tid.raw);
    }
    if (links.empty()) return false;
    std::unordered_set<u32> visiting, done;
    auto check = [&](auto& self, u32 curRaw) -> bool {
        if (visiting.contains(curRaw)) return false;
        if (done.contains(curRaw)) return true;
        visiting.insert(curRaw);
        const EntityId curId{curRaw};
        if (isAlive(curId)) {
            const EntityId p = (curId == id) ? newParent : parentOf(curId);
            if (p.isValid() && !self(self, p.raw)) return false;
        }
        if (auto it = links.find(curRaw); it != links.end()) {
            for (u32 nxt : it->second) {
                if (!self(self, nxt)) return false;
            }
        }
        visiting.erase(curRaw);
        done.insert(curRaw);
        return true;
    };
    for (const auto& [k, _] : links) {
        if (!check(check, k)) return true;
    }
    return false;
}

bool SceneStore::reparentOrReorderRootsWithUndo(std::span<const EntityId> rootIds,
                                                EntityId target,
                                                int dropZone,
                                                bool copyMode) {
    if (rootIds.empty()) return false;
    // Filter to top-level roots in authored browser preorder
    std::unordered_set<u32> wanted;
    for (EntityId id : rootIds) if (isAlive(id)) wanted.insert(id.raw);
    if (wanted.empty()) return false;
    std::vector<EntityId> topRoots;
    for (EntityId id : rootIds) {
        if (!isAlive(id)) continue;
        bool hasSelAnc = false;
        EntityId p = parentOf(id);
        while (p.isValid()) {
            if (wanted.contains(p.raw)) { hasSelAnc = true; break; }
            p = parentOf(p);
        }
        if (!hasSelAnc && std::find(topRoots.begin(), topRoots.end(), id) == topRoots.end()) {
            topRoots.push_back(id);
        }
    }
    if (topRoots.empty()) return false;

    if (dropZone != 2 && (!target.isValid() || !isAlive(target))) return false;
    const EntityId newParent = (dropZone == 2) ? EntityId::invalid()
                             : ((dropZone == 0) ? target : parentOf(target));

    if (!copyMode) {
        for (EntityId r : topRoots) {
            if (dropZone != 2 && (r == target || isAncestorOf(r, target))) return false;
            if (newParent.isValid() && (r == newParent || isAncestorOf(r, newParent))) return false;
            if (wouldReparentCreateTargetCycle(r, newParent)) return false;
        }
    }

    // Order topRoots in current display preorder
    if (topRoots.size() > 1) {
        std::unordered_map<u32, u32> rank;
        const auto ordered = orderedGuids();
        for (u32 i = 0; i < static_cast<u32>(ordered.size()); ++i) {
            if (EntityId e = findByGuid(ordered[i]); e.isValid()) rank[e.raw] = i;
        }
        std::stable_sort(topRoots.begin(), topRoots.end(), [&](EntityId a, EntityId b) {
            return rank[a.raw] < rank[b.raw];
        });
    }

    const bool wasCustom = hasCustomSiblingOrder_;
    HistoryEntry hist{};
    hist.label = copyMode ? "Copy & Place" : ((dropZone == 0 || dropZone == 2) ? "Reparent" : "Reorder");

    std::vector<EntityId> moving = topRoots;
    if (copyMode) {
        // Duplicate selected subtrees without committing separate history, then place copies in 1 Undo!
        const auto copies = duplicateEntities(topRoots, false);
        if (copies.empty()) return false;
        for (EntityId cRoot : copies) {
            for (EntityId sub : subtreeOf(cRoot)) {
                hist.ops.push_back(HistoryEntityCreateOp{snapshotEntity(sub)});
            }
        }
        moving = copies;
    }

    // Reparent each moving root preserving live world affine frame
    for (EntityId m : moving) {
        const u32 ms = handles_.toDense(m);
        const EntityId oldP = parentOf(m);
        if (oldP != newParent) {
            const Guid128 eGuid    = guids_[ms];
            const Guid128 oldPGuid = oldP.isValid() ? guids_[handles_.toDense(oldP)] : Guid128{};
            const Guid128 newPGuid = newParent.isValid() ? guids_[handles_.toDense(newParent)] : Guid128{};
            const Mat4d beforeLocal = localTransforms_[ms];
            if (reparentEntity(m, newParent, true, false)) {
                hist.ops.push_back(HistoryReparentOp{eGuid, oldPGuid, newPGuid, beforeLocal, localTransforms_[handles_.toDense(m)]});
            }
        }
    }

    // Gather all siblings under newParent in current display order
    const u32 pSlot = newParent.isValid() ? handles_.toDense(newParent) : kInvalidU32;
    std::vector<EntityId> sibs;
    for (u32 i = 0; i < count(); ++i) {
        if (parentSlots_[i] == pSlot) sibs.push_back(entityIds_[i]);
    }
    std::stable_sort(sibs.begin(), sibs.end(), [&](EntityId a, EntityId b) {
        return siblingOrderOf(a) < siblingOrderOf(b);
    });

    std::vector<std::pair<Guid128, i32>> beforeOrders;
    beforeOrders.reserve(sibs.size());
    for (EntityId sId : sibs) {
        const u32 ss = handles_.toDense(sId);
        beforeOrders.emplace_back(guids_[ss], siblingOrders_[ss]);
    }

    std::unordered_set<u32> movingSet;
    for (EntityId m : moving) movingSet.insert(m.raw);
    sibs.erase(std::remove_if(sibs.begin(), sibs.end(), [&](EntityId e) { return movingSet.contains(e.raw); }), sibs.end());

    auto insertIt = sibs.end();
    if (dropZone == 0) {
        insertIt = sibs.begin(); // First child of target (matches canonical HTML index.html:19068)
    } else if (dropZone == 2) {
        insertIt = sibs.end();   // Last root
    } else {
        insertIt = std::find(sibs.begin(), sibs.end(), target);
        if (insertIt != sibs.end() && dropZone > 0) ++insertIt;
    }
    sibs.insert(insertIt, moving.begin(), moving.end());

    std::vector<std::pair<Guid128, i32>> afterOrders;
    afterOrders.reserve(sibs.size());
    for (size_t i = 0; i < sibs.size(); ++i) {
        const u32 ss = handles_.toDense(sibs[i]);
        const i32 ord = static_cast<i32>(i * 16u);
        siblingOrders_[ss] = ord;
        afterOrders.emplace_back(guids_[ss], ord);
    }
    if (static_cast<i32>(sibs.size() * 16u + 16u) > nextSiblingOrder_) {
        nextSiblingOrder_ = static_cast<i32>(sibs.size() * 16u + 16u);
    }
    hasCustomSiblingOrder_ = true;
    ++structureRevision_;
    if (hasCadGenerators()) ++cadGeneratorRevision_;
    fullGpuUploadPending_ = true;

    HistoryCustomOp ordOp{};
    ordOp.approxBytes = vectorHeapBytes(beforeOrders) + vectorHeapBytes(afterOrders) + 128u;
    ordOp.undoFn = [this, b = std::move(beforeOrders), wasCustom]() {
        for (const auto& [g, ord] : b) {
            if (EntityId eid = findByGuid(g); eid.isValid()) siblingOrders_[handles_.toDense(eid)] = ord;
        }
        hasCustomSiblingOrder_ = wasCustom;
        ++structureRevision_;
        if (hasCadGenerators()) ++cadGeneratorRevision_;
        fullGpuUploadPending_ = true;
    };
    ordOp.redoFn = [this, a = std::move(afterOrders)]() {
        for (const auto& [g, ord] : a) {
            if (EntityId eid = findByGuid(g); eid.isValid()) siblingOrders_[handles_.toDense(eid)] = ord;
        }
        hasCustomSiblingOrder_ = true;
        ++structureRevision_;
        if (hasCadGenerators()) ++cadGeneratorRevision_;
        fullGpuUploadPending_ = true;
    };
    hist.ops.push_back(std::move(ordOp));
    if (copyMode) setSelection(moving);
    commitHistory(std::move(hist));
    return true;
}

bool SceneStore::isAncestorOf(EntityId candidateAncestor, EntityId node) const {
    if (!candidateAncestor.isValid() || !node.isValid()) return false;
    if (!isAlive(candidateAncestor) || !isAlive(node)) return false;
    if (candidateAncestor == node) return true;
    const u32 ancSlot = handles_.toDense(candidateAncestor);
    u32 cur = parentSlots_[handles_.toDense(node)];
    u32 guard = 0;
    while (cur != kInvalidU32 && cur < entityIds_.size() && guard++ < count()) {
        if (cur == ancSlot) return true;
        cur = parentSlots_[cur];
    }
    return false;
}

EntitySnapshot SceneStore::snapshotEntity(EntityId id) const {
    EntitySnapshot snap{};
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return snap;
    snap.guid        = guids_[slot];
    snap.parentGuid  = (parentSlots_[slot] != kInvalidU32 && parentSlots_[slot] < guids_.size())
                           ? guids_[parentSlots_[slot]]
                           : Guid128{};
    snap.name        = names_[slot];
    snap.kind        = kinds_[slot];
    snap.local       = localTransforms_[slot];
    snap.pivot       = localPivots_[slot];
    snap.meshIndex   = meshIndices_[slot];
    snap.materialId  = materialIds_[slot];
    snap.localSphere = localSpheres_[slot];
    snap.colorRgba8  = colorRgba8_[slot];
    snap.roughness8  = roughness8_[slot];
    snap.metallic8   = metallic8_[slot];
    snap.matType      = matTypes_[slot];
    snap.flags        = flags_[slot];
    snap.siblingOrder = siblingOrders_[slot];
    if (auto it = instanceParams_.find(id.raw); it != instanceParams_.end()) {
        snap.hasInstance = true; snap.instanceParams = it->second;
    }
    if (auto it = symmetryParams_.find(id.raw); it != symmetryParams_.end()) {
        snap.hasSymmetry = true; snap.symmetryParams = it->second;
    }
    if (auto it = clonerParams_.find(id.raw); it != clonerParams_.end()) {
        snap.hasCloner = true; snap.clonerParams = it->second;
    }
    if (auto it = lightParams_.find(id.raw); it != lightParams_.end()) {
        snap.hasLight = true; snap.lightParams = it->second;
    }
    if (auto it = splineData_.find(id.raw); it != splineData_.end()) {
        snap.hasSpline = true; snap.splineData = it->second;
    }
    if (auto it = extrudeParams_.find(id.raw); it != extrudeParams_.end()) {
        snap.hasExtrude = true; snap.extrudeParams = it->second;
    }
    if (auto it = latheParams_.find(id.raw); it != latheParams_.end()) {
        snap.hasLathe = true; snap.latheParams = it->second;
    }
    if (auto it = sweepParams_.find(id.raw); it != sweepParams_.end()) {
        snap.hasSweep = true; snap.sweepParams = it->second;
    }
    if (auto it = booleanParams_.find(id.raw); it != booleanParams_.end()) {
        snap.hasBoolean = true; snap.booleanParams = it->second;
    }
    if (auto it = cameraParams_.find(id.raw); it != cameraParams_.end()) {
        snap.hasCamera = true; snap.cameraParams = it->second;
    }
    if (auto it = splinePatchParams_.find(id.raw); it != splinePatchParams_.end()) {
        snap.hasSplinePatch = true; snap.splinePatchParams = it->second;
    }
    if (auto it = targetParams_.find(id.raw); it != targetParams_.end()) {
        snap.hasTarget = true; snap.targetParams = it->second;
    }
    if (auto it = uniteParams_.find(id.raw); it != uniteParams_.end()) {
        snap.hasUnite = true; snap.uniteParams = it->second;
    }
    if (auto it = paramSolidDescs_.find(id.raw); it != paramSolidDescs_.end()) {
        snap.hasParamSolid = true; snap.paramSolidDesc = it->second;
    }
    if (auto it = paramSplineDescs_.find(id.raw); it != paramSplineDescs_.end()) {
        snap.hasParamSpline = true; snap.paramSplineDesc = it->second;
    }
    if (auto it = plantParams_.find(id.raw); it != plantParams_.end()) {
        snap.hasPlant = true; snap.plantParams = it->second;
    }
    if (auto it = stockAssetParams_.find(id.raw); it != stockAssetParams_.end()) {
        snap.hasStockAsset = true; snap.stockAssetParams = it->second;
    }
    if (auto it = materialTags_.find(id.raw); it != materialTags_.end()) {
        snap.materialTags = it->second;
    }
    if (auto it = morphTags_.find(id.raw); it != morphTags_.end()) {
        snap.hasMorphTag = true; snap.morphTag = it->second;
    }
    if (auto it = physicsTags_.find(id.raw); it != physicsTags_.end()) {
        snap.hasPhysicsTag = true; snap.physicsTag = it->second;
    }
    if (auto it = curvatureTags_.find(id.raw); it != curvatureTags_.end()) {
        snap.curvatureTags = it->second;
    }
    if (auto it = quadPatchTags_.find(id.raw); it != quadPatchTags_.end()) {
        snap.hasQuadPatchTag = true; snap.quadPatchTag = it->second;
    }
    if (const auto* env = authorData_.find(snap.guid)) {
        snap.hasAuthorData = true; snap.authorEnvelope = *env;
    }
    if (auto it = opaqueObjectParams_.find(id.raw); it != opaqueObjectParams_.end()) {
        snap.opaqueObjectParams = it->second;
    }
    return snap;
}

EntityId SceneStore::restoreEntitySnapshot(const EntitySnapshot& snap) {
    EntityCreateDesc d{};
    d.guid        = snap.guid;
    d.name        = snap.name;
    d.kind        = snap.kind;
    d.parent      = snap.parentGuid.isValid() ? findByGuid(snap.parentGuid) : EntityId::invalid();
    d.local       = snap.local;
    d.pivot       = snap.pivot;
    d.meshIndex   = snap.meshIndex;
    d.materialId  = snap.materialId;
    d.localSphere = snap.localSphere;
    d.colorRgba8  = snap.colorRgba8;
    d.roughness8  = snap.roughness8;
    d.metallic8   = snap.metallic8;
    d.matType      = snap.matType;
    d.flags        = static_cast<u8>(snap.flags & ~kEntityHovered);
    d.siblingOrder = snap.siblingOrder;
    if (snap.hasInstance)    d.instanceParams    = snap.instanceParams;
    if (snap.hasSymmetry)    d.symmetryParams    = snap.symmetryParams;
    if (snap.hasCloner)      d.clonerParams      = snap.clonerParams;
    if (snap.hasLight)       d.lightParams       = snap.lightParams;
    if (snap.hasCamera)      d.cameraParams      = snap.cameraParams;
    if (snap.hasSpline)      d.splineData        = snap.splineData;
    if (snap.hasSplinePatch) d.splinePatchParams = snap.splinePatchParams;
    if (snap.hasTarget)      d.targetParams      = snap.targetParams;
    if (snap.hasExtrude)     d.extrudeParams     = snap.extrudeParams;
    if (snap.hasLathe)       d.latheParams       = snap.latheParams;
    if (snap.hasSweep)       d.sweepParams       = snap.sweepParams;
    if (snap.hasBoolean)     d.booleanParams     = snap.booleanParams;
    if (snap.hasUnite)       d.uniteParams       = snap.uniteParams;
    if (snap.hasParamSolid)  d.paramSolidDesc    = snap.paramSolidDesc;
    if (snap.hasParamSpline) d.paramSplineDesc   = snap.paramSplineDesc;
    if (snap.hasPlant)       d.plantParams       = snap.plantParams;
    if (snap.hasStockAsset)  d.stockAssetParams  = snap.stockAssetParams;
    const EntityId restored = createEntity(d);
    if (restored.isValid()) {
        if (!snap.materialTags.empty()) materialTags_[restored.raw] = snap.materialTags;
        if (snap.hasMorphTag)           morphTags_[restored.raw] = snap.morphTag;
        if (snap.hasPhysicsTag)         physicsTags_[restored.raw] = snap.physicsTag;
        if (!snap.curvatureTags.empty()) curvatureTags_[restored.raw] = snap.curvatureTags;
        if (snap.hasQuadPatchTag)       quadPatchTags_[restored.raw] = snap.quadPatchTag;
        if (snap.hasAuthorData)         authorData_.restoreEnvelope(snap.guid, snap.authorEnvelope);
        if (!snap.opaqueObjectParams.empty()) {
            opaqueObjectParams_[restored.raw] = snap.opaqueObjectParams;
        }
    }
    return restored;
}

void SceneStore::restoreCompactMeshBatch(std::span<const CompactMeshDeleteRecord> records) {
    if (records.empty()) return;
    const size_t addCount = records.size();
    const size_t newCap   = entityIds_.size() + addCount;
    entityIds_.reserve(newCap);
    guids_.reserve(newCap);
    kinds_.reserve(newCap);
    parentSlots_.reserve(newCap);
    depths_.reserve(newCap);
    localTransforms_.reserve(newCap);
    localPivots_.reserve(newCap);
    worldTransforms_.reserve(newCap);
    localSpheres_.reserve(newCap);
    meshIndices_.reserve(newCap);
    materialIds_.reserve(newCap);
    colorRgba8_.reserve(newCap);
    roughness8_.reserve(newCap);
    metallic8_.reserve(newCap);
    matTypes_.reserve(newCap);
    flags_.reserve(newCap);
    dirtyTransform_.reserve(newCap);
    dirtyGpu_.reserve(newCap);
    names_.reserve(newCap);
    siblingOrders_.reserve(newCap);
    guidMap_.reserve(guidMap_.size() + addCount);

    const Mat4d idMat = Mat4d::identity();
    bool restoredAny = false;
    for (const auto& rec : records) {
        if (rec.guid.isValid() && guidMap_.contains(rec.guid)) continue;
        const u32 slot = static_cast<u32>(entityIds_.size());
        const EntityId id = handles_.allocate(slot);
        const Guid128 guid = rec.guid.isValid() ? rec.guid : allocateFreshGuid();

        Mat4d local = idMat;
        local.m[0]  = rec.local12[0];  local.m[1]  = rec.local12[1];  local.m[2]  = rec.local12[2];  local.m[3]  = 0.0;
        local.m[4]  = rec.local12[3];  local.m[5]  = rec.local12[4];  local.m[6]  = rec.local12[5];  local.m[7]  = 0.0;
        local.m[8]  = rec.local12[6];  local.m[9]  = rec.local12[7];  local.m[10] = rec.local12[8];  local.m[11] = 0.0;
        local.m[12] = rec.local12[9];  local.m[13] = rec.local12[10]; local.m[14] = rec.local12[11]; local.m[15] = 1.0;

        entityIds_.push_back(id);
        guids_.push_back(guid);
        kinds_.push_back(EntityKind::Mesh);
        parentSlots_.push_back(kInvalidU32);
        depths_.push_back(0u);
        localTransforms_.push_back(local);
        localPivots_.push_back(idMat);
        worldTransforms_.push_back(local);
        localSpheres_.push_back(rec.localSphere);
        meshIndices_.push_back(rec.meshIndex);
        materialIds_.push_back(rec.materialId);
        colorRgba8_.push_back(rec.colorRgba8);
        roughness8_.push_back(rec.roughness8);
        metallic8_.push_back(rec.metallic8);
        matTypes_.push_back(rec.matType);
        flags_.push_back(static_cast<u8>(rec.flags & ~(kEntitySelected | kEntityHovered)));
        dirtyTransform_.push_back(1u);
        dirtyGpu_.push_back(1u);
        names_.emplace_back();
        i32 assignedOrder = rec.siblingOrder;
        if (assignedOrder == kInvalidSiblingOrder) {
            assignedOrder = nextSiblingOrder_;
            nextSiblingOrder_ += 16;
        } else if (assignedOrder >= nextSiblingOrder_) {
            nextSiblingOrder_ = assignedOrder + 16;
        }
        siblingOrders_.push_back(assignedOrder);
        guidMap_.emplace(guid, id);
        restoredAny = true;
    }

    if (restoredAny) {
        depthOrderDirty_      = true;
        allTransformsDirty_   = true;
        fullGpuUploadPending_ = true;
        ++structureRevision_;
        ++transformRevision_;
    }
}

bool SceneStore::reparentEntity(EntityId id, EntityId newParent, bool preserveWorldFrame, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return false;
    if (newParent.isValid()) {
        if (!isAlive(newParent)) return false;
        if (id == newParent || isAncestorOf(id, newParent)) return false; // Strict cycle rejection!
    }
    if (wouldReparentCreateTargetCycle(id, newParent)) return false; // Reject parent+Target cycles!

    const u32 oldParentSlot = parentSlots_[slot];
    const u32 newParentSlot = newParent.isValid() ? handles_.toDense(newParent) : kInvalidU32;
    if (oldParentSlot == newParentSlot) return false;

    const Guid128 entityGuid    = guids_[slot];
    const Guid128 oldParentGuid = (oldParentSlot != kInvalidU32) ? guids_[oldParentSlot] : Guid128{};
    const Guid128 newParentGuid = (newParentSlot != kInvalidU32) ? guids_[newParentSlot] : Guid128{};
    const Mat4d   beforeLocal   = localTransforms_[slot];

    // Compute exact live world transform from authored localTransforms_ chain so reparenting
    // immediately after setLocalTransform (before evaluateHierarchy) never reads stale worldTransforms_ (BUG-F003).
    // Frame contract: direct children of a Cloner do NOT inherit the Cloner's transform!
    auto computeLiveWorld = [&](u32 s) -> Mat4d {
        Mat4d w = localTransforms_[s];
        u32 p = parentSlots_[s];
        u32 guard = 0;
        while (p != kInvalidU32 && p < localTransforms_.size() && guard++ < count()) {
            if (kinds_[p] == EntityKind::Cloner) break;
            w = Mat4d::mulAffine(localTransforms_[p], w);
            p = parentSlots_[p];
        }
        return w;
    };
    const bool newParentIsCloner = (newParentSlot != kInvalidU32 && kinds_[newParentSlot] == EntityKind::Cloner);
    const Mat4d oldWorld       = computeLiveWorld(slot);
    const Mat4d newParentWorld = (newParentSlot != kInvalidU32 && !newParentIsCloner)
                                     ? computeLiveWorld(newParentSlot)
                                     : Mat4d::identity();

    Mat4d afterLocal = beforeLocal;
    if (preserveWorldFrame) {
        if (newParentSlot != kInvalidU32 && !newParentIsCloner) {
            afterLocal = Mat4d::mulAffine(Mat4d::inverseAffine(newParentWorld), oldWorld);
        } else {
            afterLocal = oldWorld;
        }
    }

    parentSlots_[slot]     = newParentSlot;
    localTransforms_[slot] = afterLocal;
    worldTransforms_[slot] = (newParentSlot != kInvalidU32 && !newParentIsCloner)
                                 ? Mat4d::mulAffine(newParentWorld, afterLocal)
                                 : afterLocal;
    depthOrderDirty_      = true;
    allTransformsDirty_   = true;
    fullGpuUploadPending_ = true;
    ++structureRevision_;
    ++transformRevision_;

    if (recordUndo) {
        HistoryEntry h{};
        h.label = "Reparent";
        h.ops.push_back(HistoryReparentOp{entityGuid, oldParentGuid, newParentGuid, beforeLocal, afterLocal});
        commitHistory(std::move(h));
    }
    return true;
}

EntityId SceneStore::groupSelected(const std::string& name, bool recordUndo) {
    auto roots = selectedRoots();
    if (roots.empty()) return EntityId::invalid();

    // Order selected roots in authored hierarchy preorder so Group occupies the first selected row
    // and retains authored selected-root order inside the new Group!
    if (roots.size() > 1) {
        std::unordered_map<u32, u32> preorderRank;
        const auto ordered = orderedGuids();
        preorderRank.reserve(ordered.size());
        for (u32 i = 0; i < static_cast<u32>(ordered.size()); ++i) {
            const EntityId eid = findByGuid(ordered[i]);
            if (eid.isValid()) preorderRank[eid.raw] = i;
        }
        std::stable_sort(roots.begin(), roots.end(), [&](EntityId a, EntityId b) {
            return preorderRank[a.raw] < preorderRank[b.raw];
        });
    }

    // Group inherits first selected root's parent, sibling row, and full local frame (matches HTML groupObjects!)
    const u32 firstSlot = handles_.toDense(roots[0]);
    const i32 firstOrder = siblingOrders_[firstSlot];
    const EntityId groupParent = parentOf(roots[0]);
    const bool wasCustom = hasCustomSiblingOrder_;
    std::vector<Guid128> beforeSelGuids;
    beforeSelGuids.reserve(selectedList_.size());
    for (EntityId sid : selectedList_) {
        if (isAlive(sid)) beforeSelGuids.push_back(guids_[handles_.toDense(sid)]);
    }

    auto computeLiveWorld = [&](u32 s) -> Mat4d {
        Mat4d w = localTransforms_[s];
        u32 p = parentSlots_[s];
        u32 guard = 0;
        while (p != kInvalidU32 && p < localTransforms_.size() && guard++ < count()) {
            if (kinds_[p] == EntityKind::Cloner) break;
            w = Mat4d::mulAffine(localTransforms_[p], w);
            p = parentSlots_[p];
        }
        return w;
    };
    const Mat4d groupLocal = localTransforms_[firstSlot];
    const Mat4d groupWorld = computeLiveWorld(firstSlot);

    EntityCreateDesc gd{};
    gd.name         = name;
    gd.kind         = EntityKind::Group;
    gd.parent       = groupParent;
    gd.local        = groupLocal;
    gd.flags        = kEntityVisible | kEntityEnabled;
    gd.siblingOrder = firstOrder;
    const EntityId groupId = createEntity(gd);
    const u32 gSlot = handles_.toDense(groupId);
    worldTransforms_[gSlot] = groupWorld;
    hasCustomSiblingOrder_ = true;

    HistoryEntry hist{};
    hist.label = "Group";
    if (recordUndo) {
        hist.ops.push_back(HistoryEntityCreateOp{snapshotEntity(groupId)});
    }

    const Guid128 groupGuid = guids_[gSlot];
    const Mat4d invGroupWorld = Mat4d::inverseAffine(groupWorld);
    std::vector<std::pair<Guid128, i32>> beforeChildOrders;
    std::vector<std::pair<Guid128, i32>> afterChildOrders;
    beforeChildOrders.reserve(roots.size());
    afterChildOrders.reserve(roots.size());

    for (size_t idx = 0; idx < roots.size(); ++idx) {
        const EntityId r = roots[idx];
        const u32 rs = handles_.toDense(r);
        const Guid128 rGuid = guids_[rs];
        const Guid128 oldPGuid = (parentSlots_[rs] != kInvalidU32) ? guids_[parentSlots_[rs]] : Guid128{};
        const Mat4d beforeLocal = localTransforms_[rs];
        const Mat4d childWorld  = computeLiveWorld(rs);
        const Mat4d afterLocal  = Mat4d::mulAffine(invGroupWorld, childWorld);
        beforeChildOrders.emplace_back(rGuid, siblingOrders_[rs]);
        const i32 newChildOrder = static_cast<i32>(idx * 16u);
        siblingOrders_[rs]   = newChildOrder;
        afterChildOrders.emplace_back(rGuid, newChildOrder);
        parentSlots_[rs]     = gSlot;
        localTransforms_[rs] = afterLocal;
        if (recordUndo) {
            hist.ops.push_back(HistoryReparentOp{rGuid, oldPGuid, groupGuid, beforeLocal, afterLocal});
        }
    }
    if (recordUndo && !beforeChildOrders.empty()) {
        HistoryCustomOp ordOp{};
        ordOp.approxBytes = vectorHeapBytes(beforeChildOrders) + vectorHeapBytes(afterChildOrders) + vectorHeapBytes(beforeSelGuids);
        auto undoFn = [this, b = std::move(beforeChildOrders), wasCustom, beforeSelGuids]() {
            for (const auto& [g, ord] : b) {
                const EntityId eid = findByGuid(g);
                if (eid.isValid()) siblingOrders_[handles_.toDense(eid)] = ord;
            }
            hasCustomSiblingOrder_ = wasCustom;
            std::vector<EntityId> selIds;
            for (const Guid128& g : beforeSelGuids) {
                if (EntityId eid = findByGuid(g); eid.isValid()) selIds.push_back(eid);
            }
            if (!selIds.empty()) setSelection(selIds);
            ++structureRevision_;
        };
        auto redoFn = [this, a = std::move(afterChildOrders), groupGuid]() {
            for (const auto& [g, ord] : a) {
                const EntityId eid = findByGuid(g);
                if (eid.isValid()) siblingOrders_[handles_.toDense(eid)] = ord;
            }
            hasCustomSiblingOrder_ = true;
            if (EntityId gid = findByGuid(groupGuid); gid.isValid()) selectSingle(gid);
            ++structureRevision_;
        };
        ordOp.approxBytes += sizeof(undoFn) + sizeof(redoFn) + 64u;
        ordOp.undoFn = std::move(undoFn);
        ordOp.redoFn = std::move(redoFn);
        hist.ops.push_back(std::move(ordOp));
    }

    depthOrderDirty_      = true;
    allTransformsDirty_   = true;
    fullGpuUploadPending_ = true;
    ++structureRevision_;
    ++transformRevision_;

    if (recordUndo) commitHistory(std::move(hist));
    selectSingle(groupId);
    return groupId;
}

u32 SceneStore::ungroupSelected(bool recordUndo) {
    const auto roots = selectedRoots();
    if (roots.empty()) return 0;

    std::vector<Guid128> beforeSelGuids;
    for (EntityId sid : selectedEntities()) {
        if (isAlive(sid)) beforeSelGuids.push_back(guids_[handles_.toDense(sid)]);
    }

    HistoryEntry hist{};
    hist.label = "Ungroup";
    if (recordUndo && !beforeSelGuids.empty()) {
        HistoryCustomOp selBefore{};
        selBefore.approxBytes = beforeSelGuids.size() * sizeof(Guid128) + 64u;
        selBefore.undoFn = [this, beforeSelGuids]() {
            std::vector<EntityId> ids;
            for (const Guid128& g : beforeSelGuids) {
                const EntityId eid = findByGuid(g);
                if (eid.isValid() && isAlive(eid)) ids.push_back(eid);
            }
            setSelection(ids);
        };
        hist.ops.push_back(std::move(selBefore));
    }
    std::vector<EntityId> lifted;
    u32 ungroupedCount = 0;

    for (EntityId gid : roots) {
        if (!isAlive(gid)) continue;
        const u32 gSlot = handles_.toDense(gid);
        if (kinds_[gSlot] != EntityKind::Group) continue;

        const EntityId grandParent = parentOf(gid);
        const u32 gpSlot = grandParent.isValid() ? handles_.toDense(grandParent) : kInvalidU32;
        const bool gpIsCloner = (gpSlot != kInvalidU32 && kinds_[gpSlot] == EntityKind::Cloner);
        const Guid128  gGuid       = guids_[gSlot];
        const Guid128  gpGuid      = (gpSlot != kInvalidU32) ? guids_[gpSlot] : Guid128{};
        const Mat4d    invGpWorld  = (gpSlot != kInvalidU32 && !gpIsCloner)
                                         ? Mat4d::inverseAffine(worldTransforms_[gpSlot])
                                         : Mat4d::identity();

        // Gather current grandparent siblings in display order so kids replace Group in place!
        std::vector<EntityId> gpSibs;
        for (u32 i = 0; i < count(); ++i) {
            if (parentSlots_[i] == gpSlot) gpSibs.push_back(entityIds_[i]);
        }
        std::stable_sort(gpSibs.begin(), gpSibs.end(), [&](EntityId a, EntityId b) {
            return siblingOrderOf(a) < siblingOrderOf(b);
        });
        const auto kids = childrenOf(gid);

        // Capture GUID-keyed sibling orders before ungrouping (for exact Undo!)
        std::vector<std::pair<Guid128, i32>> beforeOrders;
        beforeOrders.reserve(gpSibs.size() + kids.size());
        for (EntityId sId : gpSibs) {
            const u32 ss = handles_.toDense(sId);
            beforeOrders.emplace_back(guids_[ss], siblingOrders_[ss]);
        }
        for (EntityId cId : kids) {
            const u32 cs = handles_.toDense(cId);
            beforeOrders.emplace_back(guids_[cs], siblingOrders_[cs]);
        }

        // Build flattened sibling list replacing `gid` with `kids` in exact authored order
        std::vector<EntityId> flattened;
        flattened.reserve(gpSibs.size() + kids.size());
        for (EntityId sId : gpSibs) {
            if (sId == gid) {
                flattened.insert(flattened.end(), kids.begin(), kids.end());
            } else {
                flattened.push_back(sId);
            }
        }
        std::vector<std::pair<Guid128, i32>> afterOrders;
        afterOrders.reserve(flattened.size());
        for (size_t idx = 0; idx < flattened.size(); ++idx) {
            const u32 fs = handles_.toDense(flattened[idx]);
            const i32 ord = static_cast<i32>(idx * 16u);
            siblingOrders_[fs] = ord;
            afterOrders.emplace_back(guids_[fs], ord);
        }
        if (static_cast<i32>(flattened.size() * 16u + 16u) > nextSiblingOrder_) {
            nextSiblingOrder_ = static_cast<i32>(flattened.size() * 16u + 16u);
        }
        const bool wasCustom = hasCustomSiblingOrder_;
        hasCustomSiblingOrder_ = true;

        // Push order restoration op BEFORE reparent/delete so Undo restores Group first, then exact siblingOrders!
        if (recordUndo && !beforeOrders.empty()) {
            HistoryCustomOp ordOp{};
            ordOp.approxBytes = vectorHeapBytes(beforeOrders) + vectorHeapBytes(afterOrders);
            auto undoFn = [this, b = std::move(beforeOrders), wasCustom]() {
                for (const auto& [g, ord] : b) {
                    const EntityId eid = findByGuid(g);
                    if (eid.isValid()) siblingOrders_[handles_.toDense(eid)] = ord;
                }
                hasCustomSiblingOrder_ = wasCustom;
                ++structureRevision_;
            };
            auto redoFn = [this, a = std::move(afterOrders)]() {
                for (const auto& [g, ord] : a) {
                    const EntityId eid = findByGuid(g);
                    if (eid.isValid()) siblingOrders_[handles_.toDense(eid)] = ord;
                }
                hasCustomSiblingOrder_ = true;
                ++structureRevision_;
            };
            ordOp.approxBytes += sizeof(undoFn) + sizeof(redoFn) + 64u;
            ordOp.undoFn = std::move(undoFn);
            ordOp.redoFn = std::move(redoFn);
            hist.ops.push_back(std::move(ordOp));
        }

        for (EntityId child : kids) {
            const u32 cs = handles_.toDense(child);
            const Guid128 cGuid = guids_[cs];
            const Mat4d beforeLocal = localTransforms_[cs];
            const Mat4d afterLocal  = (gpSlot != kInvalidU32 && !gpIsCloner)
                                          ? Mat4d::mulAffine(invGpWorld, worldTransforms_[cs])
                                          : worldTransforms_[cs];
            parentSlots_[cs]     = gpSlot;
            localTransforms_[cs] = afterLocal;
            lifted.push_back(child);
            if (recordUndo) {
                hist.ops.push_back(HistoryReparentOp{cGuid, gGuid, gpGuid, beforeLocal, afterLocal});
            }
        }

        if (recordUndo) {
            EntitySnapshot gSnap = snapshotEntity(gid);
            gSnap.flags &= static_cast<u8>(~kEntitySelected);
            hist.ops.push_back(HistoryEntityDeleteOp{std::move(gSnap), {}});
        }
        destroyEntity(gid);
        ++ungroupedCount;
    }

    if (ungroupedCount > 0) {
        depthOrderDirty_      = true;
        allTransformsDirty_   = true;
        fullGpuUploadPending_ = true;
        if (!lifted.empty()) setSelection(lifted);
        if (recordUndo && !hist.ops.empty()) {
            std::vector<Guid128> afterSelGuids;
            for (EntityId sid : lifted) {
                if (isAlive(sid)) afterSelGuids.push_back(guids_[handles_.toDense(sid)]);
            }
            HistoryCustomOp selAfter{};
            selAfter.approxBytes = afterSelGuids.size() * sizeof(Guid128) + 64u;
            selAfter.redoFn = [this, afterSelGuids]() {
                std::vector<EntityId> ids;
                for (const Guid128& g : afterSelGuids) {
                    const EntityId eid = findByGuid(g);
                    if (eid.isValid() && isAlive(eid)) ids.push_back(eid);
                }
                setSelection(ids);
            };
            hist.ops.push_back(std::move(selAfter));
            commitHistory(std::move(hist));
        }
    }
    return ungroupedCount;
}

std::vector<EntityId> SceneStore::duplicateEntities(std::span<const EntityId> rootIds, bool recordUndo) {
    std::vector<EntityId> newRoots;
    if (rootIds.empty()) return newRoots;

    // Normalize rootIds to true subtree roots so a child never precedes its parent
    std::unordered_set<u32> requestedSet;
    for (EntityId id : rootIds) {
        if (isAlive(id)) requestedSet.insert(id.raw);
    }
    std::vector<EntityId> normalizedRoots;
    normalizedRoots.reserve(rootIds.size());
    std::unordered_set<u32> seenNorm;
    for (EntityId id : rootIds) {
        if (!isAlive(id) || !seenNorm.insert(id.raw).second) continue;
        bool hasSelectedAnc = false;
        for (EntityId p = parentOf(id); p.isValid() && isAlive(p); p = parentOf(p)) {
            if (requestedSet.contains(p.raw)) { hasSelectedAnc = true; break; }
        }
        if (!hasSelectedAnc) normalizedRoots.push_back(id);
    }
    if (normalizedRoots.empty()) return newRoots;

    std::vector<Guid128> beforeSelGuids;
    for (EntityId sid : selectedEntities()) {
        if (isAlive(sid)) beforeSelGuids.push_back(guids_[handles_.toDense(sid)]);
    }

    // Collect full subtrees in parent-before-child order
    std::vector<EntitySnapshot> snaps;
    std::unordered_set<u32> visited;
    auto collect = [&](auto& self, EntityId id) -> void {
        if (!isAlive(id) || !visited.insert(id.raw).second) return;
        snaps.push_back(snapshotEntity(id));
        for (EntityId c : childrenOf(id)) self(self, c);
    };
    for (EntityId id : normalizedRoots) collect(collect, id);
    if (snaps.empty()) return newRoots;

    std::unordered_map<Guid128, Guid128, Guid128Hash> remap;
    std::unordered_map<std::string, std::string> hexRemap;
    remap.reserve(snaps.size());
    for (const auto& s : snaps) {
        const Guid128 fresh = allocateFreshGuid();
        remap.emplace(s.guid, fresh);
        hexRemap.emplace(s.guid.toHex(), fresh.toHex());
    }

    std::unordered_set<Guid128, Guid128Hash> rootGuidSet;
    for (EntityId id : normalizedRoots) {
        if (isAlive(id)) rootGuidSet.insert(guids_[handles_.toDense(id)]);
    }

    HistoryEntry hist{};
    hist.label = "Duplicate";

    for (const auto& orig : snaps) {
        EntitySnapshot copy = orig;
        copy.guid = remap[orig.guid];
        copy.siblingOrder = kInvalidSiblingOrder;
        if (auto it = remap.find(orig.parentGuid); it != remap.end()) {
            copy.parentGuid = it->second;
        }
        if (copy.hasInstance && copy.instanceParams.sourceGuid.isValid()) {
            if (auto it = remap.find(copy.instanceParams.sourceGuid); it != remap.end()) {
                copy.instanceParams.sourceGuid = it->second;
            }
        }
        if (copy.hasTarget && copy.targetParams.targetGuid.isValid()) {
            if (auto it = remap.find(copy.targetParams.targetGuid); it != remap.end()) {
                copy.targetParams.targetGuid = it->second;
            }
        }
        if (copy.hasCloner && copy.clonerParams.targetGuid.isValid()) {
            if (auto it = remap.find(copy.clonerParams.targetGuid); it != remap.end()) {
                copy.clonerParams.targetGuid = it->second;
            }
        }
        if (copy.hasAuthorData) {
            for (auto& [rid, rec] : copy.authorEnvelope.records) {
                (void)rid;
                for (auto& rj : rec.refsJson) rj = remapGuidHexInText(std::move(rj), hexRemap);
            }
        }
        for (auto& tg : copy.materialTags) {
            tg.tagUid = allocateFreshGuid();
        }
        // Clone canonical mesh geometry on Duplicate (Ctrl+D / Ctrl+Drag / scene.duplicate) so copies are independent!
        if (copy.kind == EntityKind::Mesh && copy.meshIndex != kInvalidU32) {
            const u32 clonedIdx = cloneMeshIndex(copy.meshIndex);
            if (clonedIdx != kInvalidU32) copy.meshIndex = clonedIdx;
        }
        copy.flags &= static_cast<u8>(~(kEntitySelected | kEntityHovered));
        const EntityId nid = restoreEntitySnapshot(copy);
        if (nid.isValid()) {
            if (rootGuidSet.contains(orig.guid)) newRoots.push_back(nid);
            if (recordUndo) hist.ops.push_back(HistoryEntityCreateOp{snapshotEntity(nid)});
        }
    }

    if (!newRoots.empty()) setSelection(newRoots);
    if (recordUndo && !hist.ops.empty()) {
        std::vector<Guid128> afterSelGuids;
        for (EntityId sid : newRoots) {
            if (isAlive(sid)) afterSelGuids.push_back(guids_[handles_.toDense(sid)]);
        }
        HistoryCustomOp selOp{};
        selOp.approxBytes = (beforeSelGuids.size() + afterSelGuids.size()) * sizeof(Guid128) + 64u;
        selOp.undoFn = [this, beforeSelGuids]() {
            std::vector<EntityId> ids;
            for (const Guid128& g : beforeSelGuids) {
                const EntityId eid = findByGuid(g);
                if (eid.isValid() && isAlive(eid)) ids.push_back(eid);
            }
            setSelection(ids);
        };
        selOp.redoFn = [this, afterSelGuids]() {
            std::vector<EntityId> ids;
            for (const Guid128& g : afterSelGuids) {
                const EntityId eid = findByGuid(g);
                if (eid.isValid() && isAlive(eid)) ids.push_back(eid);
            }
            setSelection(ids);
        };
        hist.ops.push_back(std::move(selOp));
        commitHistory(std::move(hist));
    }
    return newRoots;
}

bool SceneStore::deleteEntitiesWithUndo(std::span<const EntityId> ids, bool deleteSubtrees) {
    const u32 n = count();
    if (ids.empty() || n == 0u) return false;
    ScopedHistoryReplay pendingHistory(historyReplay_);

    std::vector<EntityId> toDelete;
    toDelete.reserve(ids.size());
    std::vector<u8> seenSlot(n, 0u);
    bool anyHierarchy = false;

    if (deleteSubtrees) {
        ensureChildIndex();
        // Post-order (children before parents) so Undo restores parents before children!
        auto collectPost = [&](auto& self, u32 slot) -> void {
            if (slot >= n || seenSlot[slot]) return;
            seenSlot[slot] = 1u;
            for (u32 cSlot : childSlotsOf(slot)) self(self, cSlot);
            toDelete.push_back(entityIds_[slot]);
        };
        for (EntityId id : ids) {
            const u32 slot = handles_.toDense(id);
            if (slot < n) collectPost(collectPost, slot);
        }
    } else {
        for (EntityId id : ids) {
            const u32 slot = handles_.toDense(id);
            if (slot < n && !seenSlot[slot]) {
                seenSlot[slot] = 1u;
                toDelete.push_back(id);
                if (parentSlots_[slot] < n) anyHierarchy = true;
            }
        }
        // Sort deeper nodes first so parent-child restore order is clean (even if depths_ not yet evaluated)
        if (anyHierarchy && toDelete.size() > 1u) {
            auto nodeDepth = [&](EntityId eid) -> u32 {
                u32 d = 0u;
                u32 cur = parentSlots_[handles_.toDense(eid)];
                while (cur < n && d < n) { ++d; cur = parentSlots_[cur]; }
                return d;
            };
            std::sort(toDelete.begin(), toDelete.end(), [&](EntityId a, EntityId b) {
                return nodeDepth(a) > nodeDepth(b);
            });
        }
    }

    if (toDelete.empty()) return false;

    // Build child CSR index ONCE before mutating structure so every entity's children are O(deg)
    ensureChildIndex();

    const bool auxMapsEmpty = morphTags_.empty() && physicsTags_.empty() && curvatureTags_.empty() &&
                              quadPatchTags_.empty() && materialTags_.empty() && opaqueObjectParams_.empty() &&
                              extrudeDefaultPivotSet_.empty();
    static constexpr f64 kExactIdentity[16] = {
        1.0, 0.0, 0.0, 0.0,
        0.0, 1.0, 0.0, 0.0,
        0.0, 0.0, 1.0, 0.0,
        0.0, 0.0, 0.0, 1.0
    };
    auto isCompactPlainMesh = [&](u32 slot, EntityId id) -> bool {
        if (kinds_[slot] != EntityKind::Mesh || parentSlots_[slot] < n || !names_[slot].empty()) return false;
        if (!childSlotsOf(slot).empty()) return false;
        if (std::memcmp(localPivots_[slot].m, kExactIdentity, sizeof(kExactIdentity)) != 0) return false;
        if (auxMapsEmpty) return true;
        return !morphTags_.contains(id.raw) && !physicsTags_.contains(id.raw) &&
               !curvatureTags_.contains(id.raw) && !quadPatchTags_.contains(id.raw) &&
               !materialTags_.contains(id.raw) && !opaqueObjectParams_.contains(id.raw) &&
               !extrudeDefaultPivotSet_.contains(id.raw);
    };

    u64 compactCount = 0u;
    u64 fullCount    = 0u;
    for (EntityId id : toDelete) {
        const u32 slot = handles_.toDense(id);
        if (slot >= n) continue;
        if (isCompactPlainMesh(slot, id)) ++compactCount;
        else                              ++fullCount;
    }

    // Fast path ONLY when even compact history payload would exceed the 256 MiB history RAM cap:
    // plain 500k meshes pack into ~72 MiB (well within 256 MiB) so Ctrl+Z restores them cleanly!
    const u64 minEntryBytes = compactCount * sizeof(CompactMeshDeleteRecord) +
                              fullCount * sizeof(HistoryOp) +
                              (compactCount > 0u ? sizeof(HistoryOp) : 0ull);
    if (minEntryBytes > kMaxHistoryBytes) {
        if (!targetParams_.empty()) {
            std::vector<u8> frozenSlot(n, 0u);
            for (EntityId id : toDelete) {
                const u32 tSlot = handles_.toDense(id);
                if (tSlot >= n || (flags_[tSlot] & kEntityEnabled) == 0u) continue;
                auto tit = targetParams_.find(id.raw);
                if (tit == targetParams_.end() || !tit->second.targetGuid.isValid()) continue;
                const EntityId ownerId = findByGuid(tit->second.targetGuid);
                if (!ownerId.isValid() || ownerId == id || isAncestorOf(ownerId, id)) continue;
                const u32 ownerSlot = handles_.toDense(ownerId);
                if (ownerSlot >= n || seenSlot[ownerSlot] || frozenSlot[ownerSlot]) continue;
                frozenSlot[ownerSlot] = 1u;
                const u32 pSlot = parentSlots_[ownerSlot];
                const bool parentInherits = (pSlot < n && !seenSlot[pSlot] && kinds_[pSlot] != EntityKind::Cloner);
                const Mat4d frozenLocal = parentInherits
                    ? Mat4d::mulAffine(Mat4d::inverseAffine(worldTransforms_[pSlot]), worldTransforms_[ownerSlot])
                    : worldTransforms_[ownerSlot];
                setLocalTransform(ownerId, frozenLocal);
            }
        }
        destroyEntitiesBatch(toDelete);
        clearHistory();
        return true;
    }

    HistoryEntry hist{};
    hist.label = "Delete";
    hist.ops.reserve(static_cast<size_t>(fullCount) + 4u);

    // Record pre-delete selection BEFORE delete ops so Undo restores deleted objects SELECTED
    // (guaranteeing an immediate repeated Delete works per AGENTS.md:24!).
    std::vector<Guid128> beforeSelGuids;
    if (selectedCount_ > 0 && selectedCount_ <= 4096u) {
        for (EntityId sid : selectedEntities()) {
            if (isAlive(sid)) beforeSelGuids.push_back(guids_[handles_.toDense(sid)]);
        }
        if (!beforeSelGuids.empty()) {
            std::vector<Guid128> afterSelGuids;
            for (const Guid128& g : beforeSelGuids) {
                const EntityId eid = findByGuid(g);
                if (eid.isValid() && !seenSlot[handles_.toDense(eid)]) afterSelGuids.push_back(g);
            }
            HistoryCustomOp selOp{};
            selOp.approxBytes = (beforeSelGuids.size() + afterSelGuids.size()) * sizeof(Guid128) + 64u;
            selOp.undoFn = [this, beforeSelGuids]() {
                std::vector<EntityId> ids;
                for (const Guid128& g : beforeSelGuids) {
                    const EntityId eid = findByGuid(g);
                    if (eid.isValid() && isAlive(eid)) ids.push_back(eid);
                }
                setSelection(ids);
            };
            selOp.redoFn = [this, afterSelGuids]() {
                std::vector<EntityId> ids;
                for (const Guid128& g : afterSelGuids) {
                    const EntityId eid = findByGuid(g);
                    if (eid.isValid() && isAlive(eid)) ids.push_back(eid);
                }
                setSelection(ids);
            };
            hist.ops.push_back(std::move(selOp));
        }
    }

    // Freeze any surviving entity constrained by an enabled Target being deleted,
    // recording the transform delta BEFORE the delete op in the same history entry
    // so Undo restores the Target then authored local, and Redo freezes then deletes.
    if (!targetParams_.empty()) {
        TransformDeltaEntry freezeDelta{};
        std::vector<u8> frozenSlot(n, 0u);
        for (EntityId id : toDelete) {
            const u32 tSlot = handles_.toDense(id);
            if (tSlot >= n || (flags_[tSlot] & kEntityEnabled) == 0u) continue;
            auto tit = targetParams_.find(id.raw);
            if (tit == targetParams_.end() || !tit->second.targetGuid.isValid()) continue;
            const EntityId ownerId = findByGuid(tit->second.targetGuid);
            if (!ownerId.isValid() || ownerId == id || isAncestorOf(ownerId, id)) continue;
            const u32 ownerSlot = handles_.toDense(ownerId);
            if (ownerSlot >= n || seenSlot[ownerSlot] || frozenSlot[ownerSlot]) continue;
            frozenSlot[ownerSlot] = 1u;
            const Mat4d beforeLocal = localTransforms_[ownerSlot];
            const u32 pSlot = parentSlots_[ownerSlot];
            const bool parentInherits = (pSlot < n && kinds_[pSlot] != EntityKind::Cloner);
            const Mat4d frozenLocal = parentInherits
                ? Mat4d::mulAffine(Mat4d::inverseAffine(worldTransforms_[pSlot]), worldTransforms_[ownerSlot])
                : worldTransforms_[ownerSlot];
            TransformDeltaEntry::Item item{};
            item.id          = ownerId;
            item.guid        = guids_[ownerSlot];
            item.beforeLocal = beforeLocal;
            item.afterLocal  = frozenLocal;
            freezeDelta.items.push_back(item);
            setLocalTransform(ownerId, frozenLocal);
        }
        if (!freezeDelta.items.empty()) {
            hist.ops.push_back(std::move(freezeDelta));
        }
    }

    HistoryBatchDeleteOp compactBatch{};
    if (compactCount > 0u) compactBatch.records.reserve(static_cast<size_t>(compactCount));
    for (EntityId id : toDelete) {
        const u32 slot = handles_.toDense(id);
        if (slot >= n) continue;
        if (isCompactPlainMesh(slot, id)) {
            CompactMeshDeleteRecord rec{};
            rec.guid = guids_[slot];
            const Mat4d& lm = localTransforms_[slot];
            rec.local12[0]  = lm.m[0];  rec.local12[1]  = lm.m[1];  rec.local12[2]  = lm.m[2];
            rec.local12[3]  = lm.m[4];  rec.local12[4]  = lm.m[5];  rec.local12[5]  = lm.m[6];
            rec.local12[6]  = lm.m[8];  rec.local12[7]  = lm.m[9];  rec.local12[8]  = lm.m[10];
            rec.local12[9]  = lm.m[12]; rec.local12[10] = lm.m[13]; rec.local12[11] = lm.m[14];
            rec.localSphere  = localSpheres_[slot];
            rec.meshIndex    = meshIndices_[slot];
            rec.materialId   = materialIds_[slot];
            rec.colorRgba8   = colorRgba8_[slot];
            rec.siblingOrder = siblingOrders_[slot];
            rec.roughness8   = roughness8_[slot];
            rec.metallic8    = metallic8_[slot];
            rec.matType      = matTypes_[slot];
            rec.flags        = static_cast<u8>(flags_[slot] & ~(kEntitySelected | kEntityHovered));
            compactBatch.records.push_back(rec);
            continue;
        }
        EntitySnapshot snap = snapshotEntity(id);
        snap.flags &= static_cast<u8>(~(kEntitySelected | kEntityHovered));
        std::vector<Guid128> detached;
        std::vector<Mat4d> detachedLocals;
        for (u32 childSlot : childSlotsOf(slot)) {
            if (!seenSlot[childSlot]) {
                detached.push_back(guids_[childSlot]);
                detachedLocals.push_back(localTransforms_[childSlot]);
            }
        }
        hist.ops.push_back(HistoryEntityDeleteOp{std::move(snap), std::move(detached), std::move(detachedLocals)});
    }
    if (!compactBatch.records.empty()) {
        hist.ops.push_back(std::move(compactBatch));
    }
    // Collect non-default materials referenced by entities being deleted so we can prune
    // newly-unreferenced materials while preserving Default and unrelated shelf materials (AGENTS.md:154)!
    const u32 origMatCount = static_cast<u32>(materials_.size());
    std::vector<u8> candidatePruneMats(origMatCount, 0u);
    const bool hasDefaultMat = (!materials_.empty() && materials_[0].name == "Default");
    if (origMatCount > (hasDefaultMat ? 1u : 0u)) {
        for (EntityId id : toDelete) {
            const u32 slot = handles_.toDense(id);
            if (slot >= n) continue;
            const u32 mid = materialIds_[slot];
            if (mid < origMatCount && !(hasDefaultMat && mid == 0u)) candidatePruneMats[mid] = 1u;
            if (auto it = materialTags_.find(id.raw); it != materialTags_.end()) {
                for (const auto& tg : it->second) {
                    if (tg.materialId < origMatCount && !(hasDefaultMat && tg.materialId == 0u)) {
                        candidatePruneMats[tg.materialId] = 1u;
                    }
                }
            }
            if (canonicalMeshesMut_ && meshIndices_[slot] < canonicalMeshesMut_->size()) {
                for (u32 pm : (*canonicalMeshesMut_)[meshIndices_[slot]].materialPalette) {
                    if (pm < origMatCount && !(hasDefaultMat && pm == 0u)) candidatePruneMats[pm] = 1u;
                }
            }
        }
    }

    destroyEntitiesBatch(toDelete);

    // Prune any material in candidatePruneMats that is no longer referenced by any surviving entity
    bool anyCandidatePrune = false;
    for (u8 c : candidatePruneMats) if (c) { anyCandidatePrune = true; break; }
    if (anyCandidatePrune) {
        std::vector<u8> stillUsed(origMatCount, 0u);
        if (hasDefaultMat) stillUsed[0] = 1u;
        for (u32 i = 0; i < count(); ++i) {
            const u32 mid = materialIds_[i];
            if (mid < origMatCount) stillUsed[mid] = 1u;
            if (canonicalMeshesMut_ && meshIndices_[i] < canonicalMeshesMut_->size()) {
                for (u32 pm : (*canonicalMeshesMut_)[meshIndices_[i]].materialPalette) {
                    if (pm < origMatCount) stillUsed[pm] = 1u;
                }
            }
        }
        for (const auto& [rawId, tags] : materialTags_) {
            (void)rawId;
            for (const auto& tg : tags) {
                if (tg.materialId < origMatCount) stillUsed[tg.materialId] = 1u;
            }
        }
        std::vector<u32> matRemap(origMatCount, kInvalidU32);
        std::vector<MaterialRecord> newMats;
        newMats.reserve(origMatCount);
        u32 prunedCount = 0u;
        for (u32 i = 0; i < origMatCount; ++i) {
            if (candidatePruneMats[i] && !stillUsed[i]) {
                ++prunedCount;
                continue;
            }
            matRemap[i] = static_cast<u32>(newMats.size());
            newMats.push_back(materials_[i]);
        }
        if (prunedCount > 0u) {
            auto beforeMats = materials_;
            for (auto& m : beforeMats) captureMaterialTextureGuids(m);
            for (auto& m : newMats) captureMaterialTextureGuids(m);
            std::vector<std::pair<Guid128, u32>> beforeEntMats, afterEntMats;
            for (u32 i = 0; i < count(); ++i) {
                const u32 oldM = materialIds_[i];
                if (oldM < matRemap.size() && matRemap[oldM] != oldM) {
                    beforeEntMats.emplace_back(guids_[i], oldM);
                    materialIds_[i] = matRemap[oldM];
                    afterEntMats.emplace_back(guids_[i], materialIds_[i]);
                    markDirtySlot(i);
                }
            }
            std::vector<std::pair<Guid128, std::vector<MaterialFaceTag>>> beforeTags, afterTags;
            for (auto& [rawId, tags] : materialTags_) {
                const EntityId eid{rawId};
                if (!isAlive(eid)) continue;
                bool changed = false;
                auto copyBefore = tags;
                for (auto& tg : tags) {
                    if (tg.materialId < matRemap.size() && matRemap[tg.materialId] != tg.materialId) {
                        tg.materialId = matRemap[tg.materialId];
                        changed = true;
                    }
                }
                if (changed) {
                    const Guid128 eg = guids_[handles_.toDense(eid)];
                    beforeTags.emplace_back(eg, std::move(copyBefore));
                    afterTags.emplace_back(eg, tags);
                }
            }
            std::vector<std::pair<u32, std::vector<u32>>> beforePals, afterPals;
            if (canonicalMeshesMut_) {
                for (u32 mi = 0; mi < canonicalMeshesMut_->size(); ++mi) {
                    auto& pal = (*canonicalMeshesMut_)[mi].materialPalette;
                    bool changed = false;
                    std::vector<u32> oldPal;
                    for (u32& pm : pal) {
                        if (pm < matRemap.size() && matRemap[pm] != pm && matRemap[pm] != kInvalidU32) {
                            if (!changed) { oldPal = pal; changed = true; }
                            pm = matRemap[pm];
                        }
                    }
                    if (changed) {
                        beforePals.emplace_back(mi, std::move(oldPal));
                        afterPals.emplace_back(mi, pal);
                    }
                }
                if (!afterPals.empty()) ++meshPaletteRevision_;
            }
            materials_ = newMats;
            materialGuidMap_.clear();
            for (u32 i = 0; i < materials_.size(); ++i) materialGuidMap_[materials_[i].uid] = i;
            ++materialRevision_;
            fullGpuUploadPending_ = true;

            // Hide any texture shelf card whose last live reference belonged to the pruned materials (AGENTS.md:158)
            std::vector<Guid128> newlyHiddenTex;
            {
                std::unordered_set<u32> prunedTexIdx;
                for (u32 mi = 0; mi < origMatCount; ++mi) {
                    if (!candidatePruneMats[mi] || stillUsed[mi]) continue;
                    for (u32 s = 0; s < kMapSlotCount; ++s) {
                        u32 ai = beforeMats[mi].mapAssets[s];
                        if (ai >= textureAssets_.size() && beforeMats[mi].mapGuids[s].isValid())
                            ai = findTextureAssetByGuid(beforeMats[mi].mapGuids[s]);
                        if (ai < textureAssets_.size()) prunedTexIdx.insert(ai);
                    }
                }
                for (u32 ai : prunedTexIdx) {
                    if (ai < textureAssets_.size() && !isTextureReferencedLive(ai)) {
                        const Guid128 tg = textureAssets_[ai].uid;
                        if (tg.isValid() && !hiddenTextureCards_.contains(tg)) {
                            hiddenTextureCards_.insert(tg);
                            newlyHiddenTex.push_back(tg);
                        }
                    }
                }
            }

            // Append AFTER HistoryEntityDeleteOp so Undo restores materials FIRST, then restores deleted entities!
            HistoryCustomOp pruneOp{};
            pruneOp.textureLeases = materialTextureLeases(beforeMats);
            for (const Guid128& tg : newlyHiddenTex) pruneOp.textureLeases.push_back(tg);
            pruneOp.approxBytes = vectorHeapBytes(beforeMats) + vectorHeapBytes(newMats) +
                                  vectorHeapBytes(beforeEntMats) + vectorHeapBytes(afterEntMats) +
                                  vectorHeapBytes(newlyHiddenTex) + 256u;
            pruneOp.undoFn = [this, beforeMats = std::move(beforeMats), beforeEntMats = std::move(beforeEntMats),
                              beforeTags = std::move(beforeTags), beforePals = std::move(beforePals),
                              newlyHiddenTex]() {
                materials_ = beforeMats;
                materialGuidMap_.clear();
                for (u32 i = 0; i < materials_.size(); ++i) materialGuidMap_[materials_[i].uid] = i;
                for (const Guid128& tg : newlyHiddenTex) hiddenTextureCards_.erase(tg);
                for (const auto& [g, mid] : beforeEntMats) {
                    if (EntityId eid = findByGuid(g); eid.isValid()) materialIds_[handles_.toDense(eid)] = mid;
                }
                for (const auto& [g, tgs] : beforeTags) {
                    if (EntityId eid = findByGuid(g); eid.isValid()) materialTags_[eid.raw] = tgs;
                }
                if (canonicalMeshesMut_ && !beforePals.empty()) {
                    for (const auto& [mi, pal] : beforePals) {
                        if (mi < canonicalMeshesMut_->size()) (*canonicalMeshesMut_)[mi].materialPalette = pal;
                    }
                    ++meshPaletteRevision_;
                }
                ++materialRevision_;
                fullGpuUploadPending_ = true;
            };
            pruneOp.redoFn = [this, newMats = std::move(newMats), afterEntMats = std::move(afterEntMats),
                              afterTags = std::move(afterTags), afterPals = std::move(afterPals),
                              newlyHiddenTex]() {
                materials_ = newMats;
                materialGuidMap_.clear();
                for (u32 i = 0; i < materials_.size(); ++i) materialGuidMap_[materials_[i].uid] = i;
                for (const Guid128& tg : newlyHiddenTex) hiddenTextureCards_.insert(tg);
                for (const auto& [g, mid] : afterEntMats) {
                    if (EntityId eid = findByGuid(g); eid.isValid()) materialIds_[handles_.toDense(eid)] = mid;
                }
                for (const auto& [g, tgs] : afterTags) {
                    if (EntityId eid = findByGuid(g); eid.isValid()) materialTags_[eid.raw] = tgs;
                }
                if (canonicalMeshesMut_ && !afterPals.empty()) {
                    for (const auto& [mi, pal] : afterPals) {
                        if (mi < canonicalMeshesMut_->size()) (*canonicalMeshesMut_)[mi].materialPalette = pal;
                    }
                    ++meshPaletteRevision_;
                }
                ++materialRevision_;
                fullGpuUploadPending_ = true;
            };
            hist.ops.push_back(std::move(pruneOp));
        }
    }

    if (!hist.ops.empty()) commitHistory(std::move(hist));
    return true;
}

bool SceneStore::rescaleSelectedOrScene(f64 factor, bool recordUndo) {
    if (!std::isfinite(factor) || factor <= 1e-9) return false;

    std::vector<EntityId> targets;
    const bool hasSelection = (selectedCount_ > 0);
    if (hasSelection) {
        targets = selectedRoots();
    } else {
        // Frame contract: with no selection, scale all roots about world origin and retain empty selection
        for (u32 i = 0; i < count(); ++i) {
            if (parentSlots_[i] == kInvalidU32) targets.push_back(entityIds_[i]);
        }
    }
    if (targets.empty()) return false;

    TransformDeltaEntry delta{};
    delta.items.reserve(targets.size());
    const Mat4d sMat = Mat4d::scale({factor, factor, factor});

    for (EntityId id : targets) {
        const u32 slot = handles_.toDense(id);
        const Mat4d beforeLocal = localTransforms_[slot];
        const Mat4d beforeWorld = worldTransforms_[slot];
        Mat4d afterWorld = beforeWorld;

        if (hasSelection) {
            // Scale about each selected root's world pivot
            const Vec3d pivotW = Mat4d::mulAffine(beforeWorld, localPivots_[slot]).translationVec();
            const Mat4d deltaW = Mat4d::mulAffine(Mat4d::translation(pivotW),
                                                  Mat4d::mulAffine(sMat, Mat4d::translation(-pivotW)));
            afterWorld = Mat4d::mulAffine(deltaW, beforeWorld);
        } else {
            // Scale all roots about world origin (0, 0, 0)
            afterWorld = Mat4d::mulAffine(sMat, beforeWorld);
        }

        const u32 pSlot = parentSlots_[slot];
        const Mat4d afterLocal = (pSlot != kInvalidU32 && kinds_[pSlot] != EntityKind::Cloner)
                                     ? Mat4d::mulAffine(Mat4d::inverseAffine(worldTransforms_[pSlot]), afterWorld)
                                     : afterWorld;

        setLocalTransform(id, afterLocal);
        delta.items.push_back({id, beforeLocal, afterLocal, localPivots_[slot], localPivots_[slot], false, guids_[slot]});
    }

    if (recordUndo && !delta.items.empty()) {
        HistoryEntry h{};
        h.label = (factor > 1.0) ? "Rescale x10" : "Rescale /10";
        h.ops.push_back(std::move(delta));
        commitHistory(std::move(h));
    }
    return true;
}

bool SceneStore::autoPivotSelected(bool recordUndo,
                                   const Vec3d* cameraEyeWorld,
                                   std::span<const CanonicalMesh> meshes) {
    const auto roots = selectedRoots();
    if (roots.empty()) return false;
    if (meshes.empty() && canonicalMeshesMut_) meshes = *canonicalMeshesMut_;

    const EntityId primary = selectedEntity();
    const bool applySym = (selectedCount() == 1 && activeSymOcc_.active && activeSymOcc_.sourceId == primary);

    Vec3d boxMin{+1e30, +1e30, +1e30};
    Vec3d boxMax{-1e30, -1e30, -1e30};
    bool anyPt = false;
    auto pushPt = [&](Vec3d p) {
        boxMin.x = std::min(boxMin.x, p.x); boxMin.y = std::min(boxMin.y, p.y); boxMin.z = std::min(boxMin.z, p.z);
        boxMax.x = std::max(boxMax.x, p.x); boxMax.y = std::max(boxMax.y, p.y); boxMax.z = std::max(boxMax.z, p.z);
        anyPt = true;
    };

    std::unordered_set<u32> subtreeRaws;
    std::unordered_set<u32> ownersWithOcc;
    std::vector<EvaluatedOccurrence> freshOccs;
    for (EntityId root : roots) {
        for (EntityId nid : subtreeOf(root)) {
            if (!isAlive(nid)) continue;
            subtreeRaws.insert(nid.raw);
            const EntityKind nk = kinds_[handles_.toDense(nid)];
            if (nk == EntityKind::Cloner || nk == EntityKind::Instance || nk == EntityKind::Symmetry) {
                collectGeneratorOccurrencesFor(nid, freshOccs);
            }
        }
    }
    for (const auto& occ : freshOccs) {
        if (!subtreeRaws.contains(occ.ownerId.raw)) continue;
        if (occ.meshIndex < meshes.size() && !meshes[occ.meshIndex].positions.empty()) {
            ownersWithOcc.insert(occ.ownerId.raw);
            const Aabb3f& b = meshes[occ.meshIndex].bounds;
            for (int c = 0; c < 8; ++c) {
                pushPt(occ.world.transformPoint({
                    (c & 1) ? b.max.x : b.min.x,
                    (c & 2) ? b.max.y : b.min.y,
                    (c & 4) ? b.max.z : b.min.z
                }));
            }
        }
    }

    auto consumedBySelectedGen = [&](EntityId nid) -> bool {
        EntityId cur = parentOf(nid);
        while (cur.isValid() && isAlive(cur)) {
            if (ownersWithOcc.contains(cur.raw)) {
                const EntityKind pk = kinds_[handles_.toDense(cur)];
                if (pk == EntityKind::Cloner || pk == EntityKind::Symmetry ||
                    pk == EntityKind::Boolean || pk == EntityKind::Unite) {
                    return true;
                }
            }
            cur = parentOf(cur);
        }
        return false;
    };

    for (EntityId root : roots) {
        for (EntityId nid : subtreeOf(root)) {
            if (!isAlive(nid) || ownersWithOcc.contains(nid.raw) || consumedBySelectedGen(nid)) continue;
            const u32 ns = handles_.toDense(nid);
            const Mat4d dispW = applySym
                                    ? Mat4d::mulAffine(activeSymOcc_.sourceToOcc, worldTransforms_[ns])
                                    : worldTransforms_[ns];
            const u32 mi = meshIndices_[ns];
            if (mi < meshes.size() && !meshes[mi].positions.empty()) {
                const Aabb3f& b = meshes[mi].bounds;
                for (int c = 0; c < 8; ++c) {
                    pushPt(dispW.transformPoint({
                        (c & 1) ? b.max.x : b.min.x,
                        (c & 2) ? b.max.y : b.min.y,
                        (c & 4) ? b.max.z : b.min.z
                    }));
                }
            } else if (const auto* sd = splineData(nid); sd && !sd->cage.vertices.empty()) {
                for (const auto& v : sd->cage.vertices) pushPt(dispW.transformPoint(v.pos));
            } else {
                const auto& ls = localSpheres_[ns];
                const Vec3d wc = dispW.transformPoint({ls.x, ls.y, ls.z});
                const f64 wr = static_cast<f64>(ls.r) * dispW.maxAxisScale();
                if (wr > 1e-6) {
                    for (int c = 0; c < 8; ++c) {
                        pushPt({
                            wc.x + ((c & 1) ? wr : -wr),
                            wc.y + ((c & 2) ? wr : -wr),
                            wc.z + ((c & 4) ? wr : -wr)
                        });
                    }
                } else {
                    pushPt(dispW.translationVec());
                }
            }
        }
    }
    if (!anyPt) return false;

    const Vec3d eye = cameraEyeWorld ? *cameraEyeWorld : Vec3d{-7.0710678, 5.0, -7.0710678};
    Vec3d best = boxMin;
    f64 bestDistSq = -1.0;
    for (int mask = 0; mask < 8; ++mask) {
        const Vec3d corner{
            (mask & 1) ? boxMax.x : boxMin.x,
            (mask & 2) ? boxMax.y : boxMin.y,
            (mask & 4) ? boxMax.z : boxMin.z
        };
        const Vec3d diff = corner - eye;
        const f64 d2 = dot(diff, diff);
        if (d2 > bestDistSq) {
            bestDistSq = d2;
            best = corner;
        }
    }
    if (applySym) {
        best = Mat4d::inverseAffine(activeSymOcc_.sourceToOcc).transformPoint(best);
    }

    TransformDeltaEntry delta{};
    delta.items.reserve(roots.size());

    for (EntityId id : roots) {
        const u32 slot = handles_.toDense(id);
        const Mat4d beforePivot = localPivots_[slot];
        Mat4d afterPivot = beforePivot;
        const Vec3d chosenLocal = Mat4d::inverseAffine(worldTransforms_[slot]).transformPoint(best);
        afterPivot.m[12] = chosenLocal.x;
        afterPivot.m[13] = chosenLocal.y;
        afterPivot.m[14] = chosenLocal.z;
        if (mat4dAlmostEqual(beforePivot, afterPivot)) continue;

        setLocalPivot(id, afterPivot);
        delta.items.push_back({id, localTransforms_[slot], localTransforms_[slot], beforePivot, afterPivot, true, guids_[slot]});
    }

    if (!delta.items.empty() && recordUndo) {
        HistoryEntry h{};
        h.label = "Auto Pivot";
        h.ops.push_back(std::move(delta));
        commitHistory(std::move(h));
    }
    return true;
}

std::vector<EntityId> SceneStore::bakeGeneratorToEntities(EntityId genId, bool recordUndo) {
    std::vector<EntityId> baked;
    if (!isAlive(genId)) return baked;
    const u32 gSlot = handles_.toDense(genId);
    const EntityKind k = kinds_[gSlot];

    // Helper: overwrite an existing entity's kind & parametric/spline state in-place without
    // changing its GUID, dense slot, parent link, or non-consumed children.
    auto applyConvertedSnapInPlace = [this](EntityId target, const EntitySnapshot& snap) {
        if (!isAlive(target)) return;
        const u32 sl = handles_.toDense(target);
        if (sl == kInvalidU32) return;
        kinds_[sl]        = snap.kind;
        meshIndices_[sl]  = snap.meshIndex;
        localSpheres_[sl] = snap.localSphere;
        flags_[sl]        = static_cast<u8>((snap.flags & ~kEntityHovered) | (flags_[sl] & kEntitySelected));
        splineData_.erase(target.raw);
        splinePatchParams_.erase(target.raw);
        paramSolidDescs_.erase(target.raw);
        paramSplineDescs_.erase(target.raw);
        if (snap.hasSpline)      splineData_[target.raw]        = snap.splineData;
        if (snap.hasSplinePatch) splinePatchParams_[target.raw] = snap.splinePatchParams;
        if (snap.hasParamSolid)  paramSolidDescs_[target.raw]   = snap.paramSolidDesc;
        if (snap.hasParamSpline) paramSplineDescs_[target.raw]  = snap.paramSplineDesc;
        markDirtySlot(sl);
        markCadDirty();
        ++structureRevision_;
        fullGpuUploadPending_ = true;
    };

    // 1. Parametric Spline -> IN-PLACE editable Spline (matches HTML FrameSpline.toEditable, 1 Undo!)
    if (k == EntityKind::ParamSpline) {
        const SplineNodeData* sd = splineData(genId);
        SplineCageData bakedCage{};
        if (sd && !sd->cage.vertices.empty()) {
            bakedCage = sd->cage;
        } else if (const auto* ps = paramSplineDesc(genId)) {
            parametric::generateParamSpline(*ps, bakedCage);
        }
        if (!bakedCage.vertices.empty()) {
            const EntitySnapshot beforeSnap = snapshotEntity(genId);
            const Guid128 targetGuid = guids_[gSlot];

            kinds_[gSlot] = EntityKind::Spline;
            paramSplineDescs_.erase(genId.raw);
            SplineNodeData nextSd{};
            nextSd.cage           = std::move(bakedCage);
            nextSd.isSurfacePatch = false;
            localSpheres_[gSlot]  = spline_edit::computeCageSphere(nextSd.cage);
            splineData_[genId.raw] = std::move(nextSd);
            meshIndices_[gSlot]   = kInvalidU32;
            markDirtySlot(gSlot);
            markCadDirty();
            ++structureRevision_;
            fullGpuUploadPending_ = true;

            const EntitySnapshot afterSnap = snapshotEntity(genId);
            if (recordUndo) {
                HistoryEntry hist{};
                hist.label = "Make Editable";
                HistoryCustomOp op{};
                op.approxBytes = sizeof(EntitySnapshot) * 2u + snapshotHeapBytes(beforeSnap) + snapshotHeapBytes(afterSnap) + 128u;
                if (beforeSnap.meshIndex != kInvalidU32) op.meshLeases.push_back(beforeSnap.meshIndex);
                if (afterSnap.meshIndex != kInvalidU32)  op.meshLeases.push_back(afterSnap.meshIndex);
                op.undoFn = [this, targetGuid, beforeSnap, applyConvertedSnapInPlace]() {
                    const EntityId e = findByGuid(targetGuid);
                    if (e.isValid()) {
                        applyConvertedSnapInPlace(e, beforeSnap);
                        selectSingle(e);
                    }
                };
                op.redoFn = [this, targetGuid, afterSnap, applyConvertedSnapInPlace]() {
                    const EntityId e = findByGuid(targetGuid);
                    if (e.isValid()) {
                        applyConvertedSnapInPlace(e, afterSnap);
                        selectSingle(e);
                    }
                };
                hist.ops.push_back(std::move(op));
                commitHistory(std::move(hist));
            }
            baked.push_back(genId);
            setSelection(baked);
            return baked;
        }
    }

    // 2. Parametric Solid (Cube/Sphere/Cylinder/Tube/Capsule/Nut/Washer/Bolt) ->
    //    Stage 1 IN-PLACE conversion into SplinePatch + editable Spline child (1 Undo!)
    if (k == EntityKind::ParamSolid) {
        if (const auto* pd = paramSolidDesc(genId)) {
            SplineCageData solidCage{};
            if (parametric::generateParamSolidCage(*pd, solidCage) && !solidCage.vertices.empty()) {
                const EntitySnapshot beforeSnap = snapshotEntity(genId);
                const Guid128 targetGuid = guids_[gSlot];

                // Convert solid in-place to SplinePatch (keeping GUID, name, parent, siblingOrder, local, pivot, material!)
                kinds_[gSlot] = EntityKind::SplinePatch;
                paramSolidDescs_.erase(genId.raw);
                splineData_.erase(genId.raw);
                SplinePatchParams sp{};
                sp.mode    = SplinePatchMode::Cad;
                sp.subdiv  = 6u;
                sp.autoLod = true;
                splinePatchParams_[genId.raw] = sp;
                markDirtySlot(gSlot);
                markCadDirty();

                // Create editable child Spline holding the parametric solid's cubic Bezier cage
                EntityCreateDesc childDesc{};
                childDesc.guid                   = allocateFreshGuid();
                childDesc.name                   = "Spline";
                childDesc.kind                   = EntityKind::Spline;
                childDesc.parent                 = genId;
                childDesc.local                  = Mat4d::identity();
                childDesc.pivot                  = Mat4d::identity();
                childDesc.splineData.cage        = std::move(solidCage);
                childDesc.splineData.isSurfacePatch = false;
                childDesc.localSphere            = spline_edit::computeCageSphere(childDesc.splineData.cage);
                childDesc.flags                  = kEntityVisible | kEntityEnabled;
                const EntityId childId = createEntity(childDesc);
                const EntitySnapshot childSnap = snapshotEntity(childId);
                const Guid128 childGuid = childSnap.guid;

                ++structureRevision_;
                fullGpuUploadPending_ = true;

                const EntitySnapshot afterSnap = snapshotEntity(genId);
                if (recordUndo) {
                    HistoryEntry hist{};
                    hist.label = "Make Editable";
                    HistoryCustomOp op{};
                    op.approxBytes = sizeof(EntitySnapshot) * 3u + snapshotHeapBytes(beforeSnap) +
                                     snapshotHeapBytes(afterSnap) + snapshotHeapBytes(childSnap) + 128u;
                    if (beforeSnap.meshIndex != kInvalidU32) op.meshLeases.push_back(beforeSnap.meshIndex);
                    if (afterSnap.meshIndex != kInvalidU32)  op.meshLeases.push_back(afterSnap.meshIndex);
                    if (childSnap.meshIndex != kInvalidU32)  op.meshLeases.push_back(childSnap.meshIndex);
                    op.undoFn = [this, targetGuid, childGuid, beforeSnap, applyConvertedSnapInPlace]() {
                        if (const EntityId ch = findByGuid(childGuid); ch.isValid()) destroyEntity(ch);
                        if (const EntityId e = findByGuid(targetGuid); e.isValid()) {
                            applyConvertedSnapInPlace(e, beforeSnap);
                            selectSingle(e);
                        }
                    };
                    op.redoFn = [this, targetGuid, afterSnap, childSnap, applyConvertedSnapInPlace]() {
                        if (const EntityId e = findByGuid(targetGuid); e.isValid()) {
                            applyConvertedSnapInPlace(e, afterSnap);
                            if (!findByGuid(childSnap.guid).isValid()) restoreEntitySnapshot(childSnap);
                            markCadDirty();
                            selectSingle(e);
                        }
                    };
                    hist.ops.push_back(std::move(op));
                    commitHistory(std::move(hist));
                }
                baked.push_back(genId);
                setSelection(baked);
                return baked;
            }
        }
    }

    // 3. SplinePatch -> Stage 2 IN-PLACE conversion into editable Polygon Mesh (removes consumed spline source children, 1 Undo!)
    if (k == EntityKind::SplinePatch && meshIndices_[gSlot] != kInvalidU32) {
        const EntitySnapshot beforeSnap = snapshotEntity(genId);
        const Guid128 targetGuid = guids_[gSlot];

        // Collect consumed spline source children (Spline / ParamSpline directly under this SplinePatch)
        std::vector<EntityId> consumedIds;
        std::vector<EntitySnapshot> consumedSnaps;
        for (EntityId ch : childrenOf(genId)) {
            if (!isAlive(ch)) continue;
            const EntityKind ck = kinds_[handles_.toDense(ch)];
            if (ck == EntityKind::Spline || ck == EntityKind::ParamSpline) {
                consumedIds.push_back(ch);
                consumedSnaps.push_back(snapshotEntity(ch));
            }
        }
        // Preserve any non-spline children of consumed splines by lifting them under genId
        for (EntityId cid : consumedIds) {
            for (EntityId grandChild : childrenOf(cid)) {
                if (isAlive(grandChild)) reparentEntity(grandChild, genId, true, false);
            }
            destroyEntity(cid);
        }

        const u32 curSlot = handles_.toDense(genId);
        if (curSlot != kInvalidU32) {
            kinds_[curSlot] = EntityKind::Mesh;
            splinePatchParams_.erase(genId.raw);
            splineData_.erase(genId.raw);
            markDirtySlot(curSlot);
            markCadDirty();
            ++structureRevision_;
            fullGpuUploadPending_ = true;
        }

        const EntitySnapshot afterSnap = snapshotEntity(genId);
        if (recordUndo) {
            HistoryEntry hist{};
            hist.label = "Make Editable";
            HistoryCustomOp op{};
            op.approxBytes = sizeof(EntitySnapshot) * 2u + snapshotHeapBytes(beforeSnap) + snapshotHeapBytes(afterSnap) +
                             vectorHeapBytes(consumedSnaps) * 2u + 128u;
            if (beforeSnap.meshIndex != kInvalidU32) op.meshLeases.push_back(beforeSnap.meshIndex);
            if (afterSnap.meshIndex != kInvalidU32)  op.meshLeases.push_back(afterSnap.meshIndex);
            for (const auto& cs : consumedSnaps) {
                op.approxBytes += snapshotHeapBytes(cs) * 2u;
                if (cs.meshIndex != kInvalidU32) op.meshLeases.push_back(cs.meshIndex);
            }
            op.undoFn = [this, targetGuid, beforeSnap, consumedSnaps, applyConvertedSnapInPlace]() {
                if (const EntityId e = findByGuid(targetGuid); e.isValid()) {
                    applyConvertedSnapInPlace(e, beforeSnap);
                    for (const auto& cs : consumedSnaps) {
                        if (!findByGuid(cs.guid).isValid()) restoreEntitySnapshot(cs);
                    }
                    markCadDirty();
                    selectSingle(e);
                }
            };
            op.redoFn = [this, targetGuid, afterSnap, consumedSnaps, applyConvertedSnapInPlace]() {
                for (const auto& cs : consumedSnaps) {
                    if (const EntityId ch = findByGuid(cs.guid); ch.isValid()) destroyEntity(ch);
                }
                if (const EntityId e = findByGuid(targetGuid); e.isValid()) {
                    applyConvertedSnapInPlace(e, afterSnap);
                    selectSingle(e);
                }
            };
            hist.ops.push_back(std::move(op));
            commitHistory(std::move(hist));
        }
        baked.push_back(genId);
        setSelection(baked);
        return baked;
    }

    // Helper to disable + hide baked generator in one Undo so consumed child sources never double-render!
    auto disableAndHideGenerator = [&](HistoryEntry& hist) {
        const bool wasEnabled = (flags_[gSlot] & kEntityEnabled) != 0;
        const bool wasVisible = (flags_[gSlot] & kEntityVisible) != 0;
        if (wasEnabled) {
            setEnabled(genId, false);
            if (recordUndo) {
                hist.ops.push_back(HistoryEntityMetaOp::make<bool>(guids_[gSlot], EntityMetaField::Enabled, true, false));
            }
        }
        if (wasVisible) {
            setVisible(genId, false);
            if (recordUndo) {
                hist.ops.push_back(HistoryEntityMetaOp::make<bool>(guids_[gSlot], EntityMetaField::Visible, true, false));
            }
        }
    };

    // StockAsset whose meshes live on child entities (e.g. UI-created Stock Car / Human)
    if (k == EntityKind::StockAsset && meshIndices_[gSlot] == kInvalidU32) {
        std::vector<EvaluatedOccurrence> occs;
        for (EntityId ch : childrenOf(genId)) {
            collectSubtreeMeshes(ch, Mat4d::identity(), EntityId::invalid(), kEntityVisible | kEntityEnabled, occs, 0);
        }
        if (!occs.empty()) {
            const EntityId genParent = parentOf(genId);
            const u32 gpSlot = genParent.isValid() ? handles_.toDense(genParent) : kInvalidU32;
            const Mat4d invParentW = (gpSlot != kInvalidU32) ? Mat4d::inverseAffine(worldTransforms_[gpSlot]) : Mat4d::identity();
            const std::string baseName = names_[gSlot].empty() ? "Stock" : names_[gSlot];
            HistoryEntry hist{};
            hist.label = "Make Editable";
            EntityId containerParent = genParent;
            Mat4d invContainerW = invParentW;
            if (occs.size() > 1) {
                EntityCreateDesc gd{};
                gd.name   = baseName + "_Editable";
                gd.kind   = EntityKind::Group;
                gd.parent = genParent;
                gd.local  = localTransforms_[gSlot];
                gd.pivot  = localPivots_[gSlot];
                gd.flags  = kEntityVisible | kEntityEnabled;
                containerParent = createEntity(gd);
                worldTransforms_[handles_.toDense(containerParent)] = worldTransforms_[gSlot];
                invContainerW = Mat4d::inverseAffine(worldTransforms_[gSlot]);
                baked.push_back(containerParent);
                if (recordUndo) hist.ops.push_back(HistoryEntityCreateOp{snapshotEntity(containerParent)});
            }
            for (size_t i = 0; i < occs.size(); ++i) {
                const auto& occ = occs[i];
                EntityCreateDesc md{};
                md.name        = (occs.size() == 1) ? (baseName + "_Editable") : (baseName + "_" + std::to_string(i + 1));
                md.kind        = EntityKind::Mesh;
                md.parent      = containerParent;
                md.local       = Mat4d::mulAffine(invContainerW, occ.world);
                md.meshIndex   = cloneMeshIndex(occ.meshIndex);
                md.materialId  = occ.materialId;
                md.localSphere = occ.localSphere;
                md.colorRgba8  = occ.colorRgba8;
                md.roughness8  = occ.roughness8;
                md.metallic8   = occ.metallic8;
                md.matType     = occ.matType;
                md.flags       = kEntityVisible | kEntityEnabled;
                const EntityId eid = createEntity(md);
                if (auto it = materialTags_.find(occ.sourceId.raw); it != materialTags_.end() && !it->second.empty()) {
                    materialTags_[eid.raw] = it->second;
                }
                if (occs.size() == 1) baked.push_back(eid);
                if (recordUndo) hist.ops.push_back(HistoryEntityCreateOp{snapshotEntity(eid)});
            }
            disableAndHideGenerator(hist);
            if (recordUndo && !hist.ops.empty()) commitHistory(std::move(hist));
            if (!baked.empty()) setSelection(baked);
            return baked;
        }
    }

    // Direct CAD / Parametric surface generator bake -> standalone Mesh in 1 Undo!
    if ((k == EntityKind::Extrude || k == EntityKind::Lathe || k == EntityKind::Sweep ||
         k == EntityKind::Boolean || k == EntityKind::Spline ||
         k == EntityKind::Unite || k == EntityKind::ParamSolid || k == EntityKind::Plant ||
         k == EntityKind::StockAsset) &&
        (meshIndices_[gSlot] != kInvalidU32 || k == EntityKind::Plant)) {
        const EntityId genParent = parentOf(genId);
        const std::string baseName = names_[gSlot].empty() ? "Baked" : names_[gSlot];
        EntityCreateDesc md{};
        md.name        = baseName + "_Editable";
        md.kind        = EntityKind::Mesh;
        md.parent      = genParent;
        md.local       = localTransforms_[gSlot];
        md.pivot       = localPivots_[gSlot];
        md.meshIndex   = (meshIndices_[gSlot] != kInvalidU32) ? cloneMeshIndex(meshIndices_[gSlot]) : kInvalidU32;
        md.materialId  = materialIds_[gSlot];
        md.localSphere = localSpheres_[gSlot];
        md.colorRgba8  = colorRgba8_[gSlot];
        md.roughness8  = roughness8_[gSlot];
        md.metallic8   = metallic8_[gSlot];
        md.matType     = matTypes_[gSlot];
        md.flags       = kEntityVisible | kEntityEnabled;
        const EntityId eid = createEntity(md);
        if (auto it = materialTags_.find(genId.raw); it != materialTags_.end() && !it->second.empty()) {
            materialTags_[eid.raw] = it->second;
        }
        baked.push_back(eid);

        HistoryEntry hist{};
        hist.label = "Make Editable";
        if (recordUndo) hist.ops.push_back(HistoryEntityCreateOp{snapshotEntity(eid)});

        disableAndHideGenerator(hist);
        if (recordUndo && !hist.ops.empty()) commitHistory(std::move(hist));
        setSelection(baked);
        return baked;
    }

    if (k != EntityKind::Instance && k != EntityKind::Symmetry && k != EntityKind::Cloner) return baked;

    const EntityId genParent = parentOf(genId);
    const u32 gpSlot = genParent.isValid() ? handles_.toDense(genParent) : kInvalidU32;
    const bool gpIsCloner = (gpSlot != kInvalidU32 && kinds_[gpSlot] == EntityKind::Cloner);
    const Mat4d invParentW = (gpSlot != kInvalidU32 && !gpIsCloner)
                                 ? Mat4d::inverseAffine(worldTransforms_[gpSlot])
                                 : Mat4d::identity();
    const std::string baseName = names_[gSlot].empty() ? "Baked" : names_[gSlot];

    // Frame contract: Unpacking an internal Instance clones the complete independent source hierarchy
    // (preserving Groups, Meshes, ParamSplines, parameters, pivots) at the Instance's evaluated placement!
    if (k == EntityKind::Instance) {
        if (const auto* ip = instanceParams(genId); ip && ip->sourceGuid.isValid()) {
            const EntityId src = findByGuid(ip->sourceGuid);
            if (src.isValid() && src != genId && !isAncestorOf(src, genId)) {
                const auto srcTree = subtreeOf(src);
                if (!srcTree.empty()) {
                    std::unordered_map<Guid128, Guid128, Guid128Hash> remap;
                    remap.reserve(srcTree.size());
                    std::vector<EntitySnapshot> snaps;
                    snaps.reserve(srcTree.size());
                    for (EntityId sid : srcTree) {
                        EntitySnapshot sn = snapshotEntity(sid);
                        remap.emplace(sn.guid, allocateFreshGuid());
                        snaps.push_back(std::move(sn));
                    }

                    const u32 srcSlot = handles_.toDense(src);
                    const Mat4d genWorld = worldTransforms_[gSlot];
                    const Mat4d srcPivotInv = Mat4d::inverseAffine(localPivots_[srcSlot]);
                    const Mat4d clonedRootWorld = Mat4d::mulAffine(genWorld, srcPivotInv);
                    const Mat4d clonedRootLocal = Mat4d::mulAffine(invParentW, clonedRootWorld);
                    const u32 ownMat = effectiveMaterialId(genId);

                    HistoryEntry hist{};
                    hist.label = "Make Editable";
                    EntityId clonedRoot = EntityId::invalid();

                    for (size_t si = 0; si < snaps.size(); ++si) {
                        EntitySnapshot copy = snaps[si];
                        copy.guid = remap[snaps[si].guid];
                        copy.siblingOrder = kInvalidSiblingOrder;
                        if (si == 0) {
                            copy.parentGuid = (gpSlot != kInvalidU32) ? guids_[gpSlot] : Guid128{};
                            copy.local      = clonedRootLocal;
                        } else if (auto it = remap.find(snaps[si].parentGuid); it != remap.end()) {
                            copy.parentGuid = it->second;
                        }
                        if (copy.hasInstance && copy.instanceParams.sourceGuid.isValid()) {
                            if (auto it = remap.find(copy.instanceParams.sourceGuid); it != remap.end()) {
                                copy.instanceParams.sourceGuid = it->second;
                            }
                        }
                        if (copy.hasCloner && copy.clonerParams.targetGuid.isValid()) {
                            if (auto it = remap.find(copy.clonerParams.targetGuid); it != remap.end()) {
                                copy.clonerParams.targetGuid = it->second;
                            }
                        }
                        if (copy.hasTarget && copy.targetParams.targetGuid.isValid()) {
                            if (auto it = remap.find(copy.targetParams.targetGuid); it != remap.end()) {
                                copy.targetParams.targetGuid = it->second;
                            }
                        }
                        if (copy.kind == EntityKind::Mesh && copy.meshIndex != kInvalidU32 && cloneMeshFn_) {
                            const u32 clonedIdx = cloneMeshFn_(copy.meshIndex);
                            if (clonedIdx != kInvalidU32) copy.meshIndex = clonedIdx;
                        }
                        if (ownMat != kInvalidU32 && copy.materialId == kInvalidU32 && si == 0) {
                            copy.materialId = ownMat;
                            if (ownMat < materials_.size()) copy.colorRgba8 = materials_[ownMat].previewRgba8();
                        }
                        copy.flags &= static_cast<u8>(~(kEntitySelected | kEntityHovered));
                        const EntityId nid = restoreEntitySnapshot(copy);
                        if (nid.isValid()) {
                            if (si == 0) clonedRoot = nid;
                            if (recordUndo) hist.ops.push_back(HistoryEntityCreateOp{snapshotEntity(nid)});
                        }
                    }

                    if (clonedRoot.isValid()) {
                        baked.push_back(clonedRoot);
                        disableAndHideGenerator(hist);
                        if (recordUndo && !hist.ops.empty()) commitHistory(std::move(hist));
                        setSelection(baked);
                        return baked;
                    }
                }
            }
        }
    }

    std::vector<EvaluatedOccurrence> occs;
    collectGeneratorOccurrencesFor(genId, occs, 0);
    if (occs.empty()) return baked;

    HistoryEntry hist{};
    hist.label = "Make Editable";

    // Create a Group container for multiple occurrences, or direct mesh for single occurrence
    EntityId containerParent = genParent;
    Mat4d invContainerW = invParentW;
    if (occs.size() > 1) {
        EntityCreateDesc gd{};
        gd.name   = baseName + "_Baked";
        gd.kind   = EntityKind::Group;
        gd.parent = genParent;
        gd.local  = localTransforms_[gSlot];
        gd.flags  = kEntityVisible | kEntityEnabled;
        containerParent = createEntity(gd);
        worldTransforms_[handles_.toDense(containerParent)] = worldTransforms_[gSlot];
        invContainerW = Mat4d::inverseAffine(worldTransforms_[gSlot]);
        baked.push_back(containerParent);
        if (recordUndo) hist.ops.push_back(HistoryEntityCreateOp{snapshotEntity(containerParent)});
    }

    for (size_t i = 0; i < occs.size(); ++i) {
        const auto& occ = occs[i];
        EntityCreateDesc md{};
        md.name        = baseName + "_" + std::to_string(i + 1);
        md.kind        = EntityKind::Mesh;
        md.parent      = containerParent;
        md.local       = Mat4d::mulAffine(invContainerW, occ.world);
        md.meshIndex   = cloneMeshIndex(occ.meshIndex);
        md.materialId  = occ.materialId;
        md.localSphere = occ.localSphere;
        md.colorRgba8  = occ.colorRgba8;
        md.roughness8  = occ.roughness8;
        md.metallic8   = occ.metallic8;
        md.matType     = occ.matType;
        md.flags       = kEntityVisible | kEntityEnabled;
        const EntityId eid = createEntity(md);
        if (auto it = materialTags_.find(occ.sourceId.raw); it != materialTags_.end() && !it->second.empty()) {
            materialTags_[eid.raw] = it->second;
        }
        if (occs.size() == 1) baked.push_back(eid);
        if (recordUndo) hist.ops.push_back(HistoryEntityCreateOp{snapshotEntity(eid)});
    }

    // Disable & hide original generator so consumed sources don't double-render (Undo restores both!)
    disableAndHideGenerator(hist);

    if (recordUndo && !hist.ops.empty()) commitHistory(std::move(hist));
    if (!baked.empty()) setSelection(baked);
    return baked;
}

// =============================================================================
// Unified Chronological Undo / Redo Engine
// =============================================================================

void SceneStore::clearHistory() {
    const bool hadEntries = !undoStack_.empty() || !redoStack_.empty();
    for (const auto& entry : undoStack_) adjustHistoryTextureLeases(entry, false);
    for (const auto& entry : redoStack_) adjustHistoryTextureLeases(entry, false);
    std::vector<HistoryEntry>{}.swap(undoStack_);
    std::vector<HistoryEntry>{}.swap(redoStack_);
    std::vector<HistoryTextureRef>{}.swap(historyTextureRefs_);
    historyBytes_ = 0;
    historyTextureBytes_ = 0;
    historyTransformActions_ = 0;
    if (hadEntries) ++historyEvictionRevision_;
}

void SceneStore::commitTransformDelta(TransformDeltaEntry&& entry) {
    if (entry.items.empty()) return;
    // No-op guard (AGENTS.md:23): unchanged gestures must never create Undo or clear Redo!
    entry.items.erase(std::remove_if(entry.items.begin(), entry.items.end(), [](const TransformDeltaEntry::Item& it) {
        return it.affectsPivot ? mat4EqualBitwise(it.beforePivot, it.afterPivot)
                               : mat4EqualBitwise(it.beforeLocal, it.afterLocal);
    }), entry.items.end());
    if (entry.items.empty()) return;
    // Stamp stable GUIDs so Undo/Redo stays valid even across create/delete cycles!
    for (auto& item : entry.items) {
        if (!item.guid.isValid() && isAlive(item.id)) {
            item.guid = guids_[handles_.toDense(item.id)];
        }
    }
    HistoryEntry h{};
    h.label = entry.items[0].affectsPivot ? "Pivot" : "Transform";
    h.ops.push_back(std::move(entry));
    commitHistory(std::move(h));
}

void SceneStore::commitHistory(HistoryEntry&& entry) {
    if (entry.ops.empty()) return;
    prepareHistoryTextureLeases(entry);
    if (entry.approxBytes() > kMaxHistoryBytes) {
        // The edit itself has already succeeded. An unrecordable edit is a
        // history barrier, never permission to exceed the hard memory cap or
        // replay older entries across a state we cannot restore.
        clearHistory();
        entry = {};
        return;
    }
    // A branch may still need an image referenced by the discarded Redo
    // records. Publish the new lease before releasing the old one.
    adjustHistoryTextureLeases(entry, true);
    const bool hadRedo = !redoStack_.empty();
    for (const auto& e : redoStack_) {
        historyBytes_ -= std::min(historyBytes_, e.approxBytes());
        historyTransformActions_ -= e.isTransformOnly() ? 1u : 0u;
        adjustHistoryTextureLeases(e, false);
    }
    std::vector<HistoryEntry>{}.swap(redoStack_);
    if (hadRedo) ++historyEvictionRevision_;
    historyBytes_ += entry.approxBytes();
    historyTransformActions_ += entry.isTransformOnly() ? 1u : 0u;
    undoStack_.push_back(std::move(entry));
    refreshHistoryTextureBytes();
    enforceHistoryBudget();
}

void SceneStore::coalesceUndoEntriesSince(u32 startDepth, std::string label) {
    if (undoStack_.size() <= static_cast<size_t>(startDepth) + 1u) return;
    HistoryEntry combined{};
    combined.label = std::move(label);
    for (size_t i = startDepth; i < undoStack_.size(); ++i) {
        auto& e = undoStack_[i];
        historyBytes_ -= std::min(historyBytes_, e.approxBytes());
        historyTransformActions_ -= e.isTransformOnly() ? 1u : 0u;
        adjustHistoryTextureLeases(e, false);
        for (auto& op : e.ops) combined.ops.push_back(std::move(op));
    }
    undoStack_.resize(startDepth);
    refreshHistoryTextureBytes();
    if (!combined.ops.empty()) commitHistory(std::move(combined));
}

void SceneStore::enforceHistoryBudget() {
    // Include unused stack capacity and both branches. Prefer releasing empty
    // slots before discarding another chronological action.
    if (historyBytes() > kMaxHistoryBytes) {
        undoStack_.shrink_to_fit();
        redoStack_.shrink_to_fit();
        historyTextureRefs_.shrink_to_fit();
    }
    while (historyBytes() > kMaxHistoryBytes || historyTransformActions_ > kMaxHistoryTransformActions) {
        const bool bytesExceeded = historyBytes() > kMaxHistoryBytes;
        auto* stack = !undoStack_.empty() ? &undoStack_ : &redoStack_;
        if (stack->empty()) {
            clearHistory();
            break;
        }
        size_t evictIdx = 0;
        if (!bytesExceeded && historyTransformActions_ > kMaxHistoryTransformActions) {
            // Only transform-action cap exceeded: evict the oldest transform-only entry,
            // preserving earlier non-transform (create/delete/topology) history!
            bool found = false;
            for (size_t i = 0; i < undoStack_.size(); ++i) {
                if (undoStack_[i].isTransformOnly()) { stack = &undoStack_; evictIdx = i; found = true; break; }
            }
            if (!found) {
                for (size_t i = 0; i < redoStack_.size(); ++i) {
                    if (redoStack_[i].isTransformOnly()) { stack = &redoStack_; evictIdx = i; found = true; break; }
                }
            }
            if (!found) { historyTransformActions_ = 0u; break; }
        }
        const auto& victim = (*stack)[evictIdx];
        historyBytes_ -= std::min(historyBytes_, victim.approxBytes());
        historyTransformActions_ -= victim.isTransformOnly() ? 1u : 0u;
        adjustHistoryTextureLeases(victim, false);
        stack->erase(stack->begin() + static_cast<ptrdiff_t>(evictIdx));
        if (stack->empty()) std::vector<HistoryEntry>{}.swap(*stack);
        refreshHistoryTextureBytes();
        ++historyEvictionRevision_;
    }
}

void SceneStore::collectLiveMeshSlots(u32 slotCount, std::vector<u8>& outLiveMask) const {
    outLiveMask.assign(slotCount, 0u);
    if (slotCount == 0u) return;
    const u32 n = count();
    for (u32 i = 0; i < n; ++i) {
        const u32 mi = meshIndices_[i];
        if (mi < slotCount) outLiveMask[mi] = 1u;
    }
}

void SceneStore::collectReferencedMeshSlots(u32 slotCount, std::vector<u8>& outReferencedMask) const {
    collectLiveMeshSlots(slotCount, outReferencedMask);
    if (slotCount == 0u) return;
    auto markStack = [&](const std::vector<HistoryEntry>& stack) {
        for (const auto& entry : stack) {
            for (const auto& op : entry.ops) {
                std::visit([&](const auto& item) {
                    using T = std::decay_t<decltype(item)>;
                    if constexpr (std::is_same_v<T, HistoryEntityCreateOp> || std::is_same_v<T, HistoryEntityDeleteOp>) {
                        if (item.snap.meshIndex < slotCount) outReferencedMask[item.snap.meshIndex] = 1u;
                    } else if constexpr (std::is_same_v<T, HistoryBatchDeleteOp>) {
                        for (const auto& rec : item.records) {
                            if (rec.meshIndex < slotCount) outReferencedMask[rec.meshIndex] = 1u;
                        }
                    } else if constexpr (std::is_same_v<T, HistoryEntityMetaOp>) {
                        if (const auto* mb = std::get_if<MetaBeforeAfter<MetaMeshBinding>>(&item.payload)) {
                            if (mb->before.meshIndex < slotCount) outReferencedMask[mb->before.meshIndex] = 1u;
                            if (mb->after.meshIndex < slotCount)  outReferencedMask[mb->after.meshIndex]  = 1u;
                        }
                    } else if constexpr (std::is_same_v<T, HistoryCustomOp>) {
                        for (u32 mi : item.meshLeases) {
                            if (mi < slotCount) outReferencedMask[mi] = 1u;
                        }
                    }
                }, op);
            }
        }
    };
    markStack(undoStack_);
    markStack(redoStack_);
}

bool SceneStore::isMeshSlotReferencedInHistory(u32 meshIdx, Guid128 ignoreSameEntityGuid) const {
    if (meshIdx == kInvalidU32) return false;
    auto scanStack = [&](const std::vector<HistoryEntry>& stack) -> bool {
        for (const auto& entry : stack) {
            for (const auto& op : entry.ops) {
                bool hit = false;
                std::visit([&](const auto& item) {
                    using T = std::decay_t<decltype(item)>;
                    if constexpr (std::is_same_v<T, HistoryEntityCreateOp> || std::is_same_v<T, HistoryEntityDeleteOp>) {
                        if (item.snap.meshIndex == meshIdx &&
                            (!ignoreSameEntityGuid.isValid() || item.snap.guid != ignoreSameEntityGuid)) {
                            hit = true;
                        }
                    } else if constexpr (std::is_same_v<T, HistoryBatchDeleteOp>) {
                        for (const auto& rec : item.records) {
                            if (rec.meshIndex == meshIdx &&
                                (!ignoreSameEntityGuid.isValid() || rec.guid != ignoreSameEntityGuid)) {
                                hit = true;
                                break;
                            }
                        }
                    } else if constexpr (std::is_same_v<T, HistoryEntityMetaOp>) {
                        if (const auto* mb = std::get_if<MetaBeforeAfter<MetaMeshBinding>>(&item.payload)) {
                            if (mb->before.meshIndex == meshIdx || mb->after.meshIndex == meshIdx) hit = true;
                        }
                    } else if constexpr (std::is_same_v<T, HistoryCustomOp>) {
                        for (u32 mi : item.meshLeases) {
                            if (mi == meshIdx) { hit = true; break; }
                        }
                    }
                }, op);
                if (hit) return true;
            }
        }
        return false;
    };
    return scanStack(undoStack_) || scanStack(redoStack_);
}

u32 SceneStore::reclaimUnreferencedMeshes(std::vector<CanonicalMesh>& meshes, std::vector<u32>* outFreeSlots) const {
    std::vector<u8> refMask;
    const u32 n = static_cast<u32>(meshes.size());
    collectReferencedMeshSlots(n, refMask);
    u32 reclaimed = 0u;
    for (u32 i = 0; i < n; ++i) {
        if (refMask[i] == 0u) {
            if (!meshes[i].positions.empty() || !meshes[i].indices.empty() || !meshes[i].name.empty()) {
                meshes[i] = CanonicalMesh{};
                ++reclaimed;
            }
        }
    }
    u32 newSize = n;
    while (newSize > 0u && refMask[newSize - 1u] == 0u) {
        --newSize;
    }
    if (newSize < n) {
        meshes.resize(newSize);
        refMask.resize(newSize);
    }
    if (outFreeSlots) {
        outFreeSlots->clear();
        for (u32 idx = newSize; idx > 0u; --idx) {
            if (refMask[idx - 1u] == 0u) outFreeSlots->push_back(idx - 1u);
        }
    }
    return reclaimed;
}

void SceneStore::applyHistoryOp(const HistoryOp& op, bool isUndo) {
    std::visit([&](const auto& item) {
        using T = std::decay_t<decltype(item)>;
        if constexpr (std::is_same_v<T, TransformDeltaEntry>) {
            for (const auto& ti : item.items) {
                EntityId target = isAlive(ti.id) ? ti.id : (ti.guid.isValid() ? findByGuid(ti.guid) : EntityId::invalid());
                if (!target.isValid()) continue;
                if (ti.affectsPivot) setLocalPivot(target, isUndo ? ti.beforePivot : ti.afterPivot);
                else                 setLocalTransform(target, isUndo ? ti.beforeLocal : ti.afterLocal);
            }
        } else if constexpr (std::is_same_v<T, HistoryEntityCreateOp>) {
            if (isUndo) {
                EntityId id = findByGuid(item.snap.guid);
                if (id.isValid()) destroyEntity(id);
            } else {
                if (!findByGuid(item.snap.guid).isValid()) {
                    restoreEntitySnapshot(item.snap);
                }
            }
        } else if constexpr (std::is_same_v<T, HistoryEntityDeleteOp>) {
            if (isUndo) {
                EntityId restored = findByGuid(item.snap.guid);
                if (!restored.isValid()) restored = restoreEntitySnapshot(item.snap);
                if (restored.isValid()) {
                    const u32 rSlot = handles_.toDense(restored);
                    for (size_t childIndex = 0; childIndex < item.detachedChildren.size(); ++childIndex) {
                        const Guid128 cGuid = item.detachedChildren[childIndex];
                        EntityId cid = findByGuid(cGuid);
                        if (cid.isValid() && !isAncestorOf(cid, restored)) {
                            const u32 cs = handles_.toDense(cid);
                            parentSlots_[cs] = rSlot;
                            // Exact authored locals are authoritative. Older
                            // external history producers can still omit them.
                            localTransforms_[cs] = childIndex < item.detachedChildLocals.size()
                                                       ? item.detachedChildLocals[childIndex]
                                                       : (kinds_[rSlot] == EntityKind::Cloner)
                                                       ? worldTransforms_[cs]
                                                       : Mat4d::mulAffine(Mat4d::inverseAffine(worldTransforms_[rSlot]), worldTransforms_[cs]);
                        }
                    }
                    depthOrderDirty_      = true;
                    allTransformsDirty_   = true;
                    fullGpuUploadPending_ = true;
                    ++structureRevision_;
                    ++transformRevision_;
                }
            } else {
                EntityId id = findByGuid(item.snap.guid);
                if (id.isValid()) destroyEntity(id);
            }
        } else if constexpr (std::is_same_v<T, HistoryBatchDeleteOp>) {
            if (isUndo) {
                restoreCompactMeshBatch(item.records);
            } else {
                std::vector<EntityId> toKill;
                toKill.reserve(item.records.size());
                for (const auto& rec : item.records) {
                    const EntityId id = findByGuid(rec.guid);
                    if (id.isValid()) toKill.push_back(id);
                }
                if (!toKill.empty()) destroyEntitiesBatch(toKill);
            }
        } else if constexpr (std::is_same_v<T, HistoryReparentOp>) {
            EntityId id = findByGuid(item.entityGuid);
            if (!id.isValid()) return;
            const Guid128 targetPGuid = isUndo ? item.beforeParentGuid : item.afterParentGuid;
            EntityId pId = targetPGuid.isValid() ? findByGuid(targetPGuid) : EntityId::invalid();
            const u32 slot = handles_.toDense(id);
            parentSlots_[slot]     = pId.isValid() ? handles_.toDense(pId) : kInvalidU32;
            localTransforms_[slot] = isUndo ? item.beforeLocal : item.afterLocal;
            depthOrderDirty_      = true;
            allTransformsDirty_   = true;
            fullGpuUploadPending_ = true;
            ++structureRevision_;
            ++transformRevision_;
        } else if constexpr (std::is_same_v<T, HistoryEntityMetaOp>) {
            EntityId id = findByGuid(item.entityGuid);
            if (!id.isValid()) return;
            switch (item.field) {
            case EntityMetaField::Name:
                if (const auto* p = std::get_if<MetaBeforeAfter<std::string>>(&item.payload)) setName(id, isUndo ? p->before : p->after);
                break;
            case EntityMetaField::Visible:
                if (const auto* p = std::get_if<MetaBeforeAfter<bool>>(&item.payload)) setVisible(id, isUndo ? p->before : p->after);
                break;
            case EntityMetaField::Enabled:
                if (const auto* p = std::get_if<MetaBeforeAfter<bool>>(&item.payload)) setEnabled(id, isUndo ? p->before : p->after);
                break;
            case EntityMetaField::MaterialId:
                if (const auto* p = std::get_if<MetaBeforeAfter<u32>>(&item.payload)) setEntityMaterial(id, isUndo ? p->before : p->after);
                break;
            case EntityMetaField::Color:
                if (const auto* p = std::get_if<MetaBeforeAfter<u32>>(&item.payload)) setColor(id, isUndo ? p->before : p->after);
                break;
            case EntityMetaField::MeshIndex:
                if (const auto* p = std::get_if<MetaBeforeAfter<MetaMeshBinding>>(&item.payload)) {
                    const MetaMeshBinding& mb = isUndo ? p->before : p->after;
                    setMeshIndex(id, mb.meshIndex, mb.sphere);
                }
                break;
            case EntityMetaField::InstanceParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<InstanceParams>>(&item.payload)) setInstanceParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::SymmetryParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<SymmetryParams>>(&item.payload)) setSymmetryParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::ClonerParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<ClonerParams>>(&item.payload)) setClonerParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::LightParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<LightParams>>(&item.payload)) setLightParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::SplineData:
                if (const auto* p = std::get_if<MetaBeforeAfter<SplineNodeData>>(&item.payload)) setSplineData(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::ExtrudeParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<cad::ExtrudeParams>>(&item.payload)) setExtrudeParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::LatheParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<cad::LatheParams>>(&item.payload)) setLatheParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::SweepParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<cad::SweepParams>>(&item.payload)) setSweepParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::BooleanParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<BooleanParams>>(&item.payload)) setBooleanParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::SplinePatchParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<SplinePatchParams>>(&item.payload)) setSplinePatchParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::TargetParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<TargetParams>>(&item.payload)) setTargetParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::CameraParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<CameraParams>>(&item.payload)) setCameraParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::UniteParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<cad::UniteParams>>(&item.payload)) setUniteParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::ParamSolidDesc:
                if (const auto* p = std::get_if<MetaBeforeAfter<parametric::ParamSolidDesc>>(&item.payload)) setParamSolidDesc(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::ParamSplineDesc:
                if (const auto* p = std::get_if<MetaBeforeAfter<parametric::ParamSplineDesc>>(&item.payload)) setParamSplineDesc(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::PlantParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<plants::PlantParams>>(&item.payload)) setPlantParams(id, isUndo ? p->before : p->after, false);
                break;
            }
        } else if constexpr (std::is_same_v<T, HistoryMaterialOp>) {
            if (item.isAdd) {
                if (isUndo) {
                    if (!materials_.empty() && item.materialIndex == materials_.size() - 1) {
                        materialGuidMap_.erase(materials_.back().uid);
                        materials_.pop_back();
                        ++materialRevision_;
                    }
                } else {
                    if (findMaterialByGuid(item.afterMat.uid) == kInvalidU32) {
                        addMaterial(item.afterMat);
                    }
                }
            } else {
                updateMaterial(item.materialIndex, isUndo ? item.beforeMat : item.afterMat);
            }
        } else if constexpr (std::is_same_v<T, HistoryCustomOp>) {
            if (isUndo) { if (item.undoFn) item.undoFn(); }
            else        { if (item.redoFn) item.redoFn(); }
            if (!item.textureLeases.empty()) {
                for (auto& material : materials_) resolveMaterialTextureGuids(material);
            }
        }
    }, op);
}

bool SceneStore::undo() {
    if (undoStack_.empty()) return false;
    HistoryEntry entry = std::move(undoStack_.back());
    undoStack_.pop_back();
    if (undoStack_.empty()) std::vector<HistoryEntry>{}.swap(undoStack_);
    // Preserve navigated Camera world frames across non-authored-camera hierarchy/reparent/object-copy Undo
    // (AGENTS.md:57,58: navigated cameras keep their frames; newly restored copied cameras keep authored placement)
    std::vector<std::pair<Guid128, Mat4d>> preservedNavCamWorlds;
    if (!cameraNavRevisions_.empty()) {
        for (const auto& [cg, rev] : cameraNavRevisions_) {
            if (rev == 0u) continue;
            const EntityId cid = findByGuid(cg);
            if (!cid.isValid() || !isAlive(cid)) continue;
            // Only preserve if this history entry is NOT an explicit authored transform on this camera
            bool explicitCameraTransform = false;
            for (const auto& op : entry.ops) {
                if (const auto* td = std::get_if<TransformDeltaEntry>(&op)) {
                    for (const auto& it : td->items) {
                        if (it.guid == cg || it.id == cid) { explicitCameraTransform = true; break; }
                    }
                }
                if (explicitCameraTransform) break;
            }
            if (!explicitCameraTransform) {
                preservedNavCamWorlds.emplace_back(cg, computeLiveWorldTransform(handles_.toDense(cid)));
            }
        }
    }
    {
        ScopedHistoryReplay replay(historyReplay_);
        std::vector<EntityId> pendingDestroy;
        for (auto it = entry.ops.rbegin(); it != entry.ops.rend(); ++it) {
            if (const auto* createOp = std::get_if<HistoryEntityCreateOp>(&(*it))) {
                const EntityId id = findByGuid(createOp->snap.guid);
                if (id.isValid()) pendingDestroy.push_back(id);
            } else {
                if (!pendingDestroy.empty()) {
                    destroyEntitiesBatch(pendingDestroy);
                    pendingDestroy.clear();
                }
                applyHistoryOp(*it, true);
            }
        }
        if (!pendingDestroy.empty()) destroyEntitiesBatch(pendingDestroy);
    }
    for (const auto& [cg, worldM] : preservedNavCamWorlds) {
        const EntityId cid = findByGuid(cg);
        if (!cid.isValid() || !isAlive(cid)) continue;
        const EntityId pId = parentOf(cid);
        Mat4d desiredLocal = worldM;
        if (pId.isValid() && isAlive(pId) && kinds_[handles_.toDense(pId)] != EntityKind::Cloner) {
            desiredLocal = Mat4d::mulAffine(Mat4d::inverseAffine(computeLiveWorldTransform(handles_.toDense(pId))), worldM);
        }
        setLocalTransform(cid, desiredLocal);
    }
    if (animation_.hasTracks()) {
        animation_.evaluateIntoScene(*this, animation_.timeline().currentFrame);
    }
    redoStack_.push_back(std::move(entry));
    refreshHistoryTextureBytes();
    enforceHistoryBudget();
    return true;
}

bool SceneStore::redo() {
    if (redoStack_.empty()) return false;
    HistoryEntry entry = std::move(redoStack_.back());
    redoStack_.pop_back();
    if (redoStack_.empty()) std::vector<HistoryEntry>{}.swap(redoStack_);
    std::vector<std::pair<Guid128, Mat4d>> preservedNavCamWorlds;
    if (!cameraNavRevisions_.empty()) {
        for (const auto& [cg, rev] : cameraNavRevisions_) {
            if (rev == 0u) continue;
            const EntityId cid = findByGuid(cg);
            if (!cid.isValid() || !isAlive(cid)) continue;
            bool explicitCameraTransform = false;
            for (const auto& op : entry.ops) {
                if (const auto* td = std::get_if<TransformDeltaEntry>(&op)) {
                    for (const auto& it : td->items) {
                        if (it.guid == cg || it.id == cid) { explicitCameraTransform = true; break; }
                    }
                }
                if (explicitCameraTransform) break;
            }
            if (!explicitCameraTransform) {
                preservedNavCamWorlds.emplace_back(cg, computeLiveWorldTransform(handles_.toDense(cid)));
            }
        }
    }
    {
        ScopedHistoryReplay replay(historyReplay_);
        std::vector<EntityId> pendingDestroy;
        for (const auto& op : entry.ops) {
            if (const auto* delOp = std::get_if<HistoryEntityDeleteOp>(&op)) {
                const EntityId id = findByGuid(delOp->snap.guid);
                if (id.isValid()) pendingDestroy.push_back(id);
            } else {
                if (!pendingDestroy.empty()) {
                    destroyEntitiesBatch(pendingDestroy);
                    pendingDestroy.clear();
                }
                applyHistoryOp(op, false);
            }
        }
        if (!pendingDestroy.empty()) destroyEntitiesBatch(pendingDestroy);
    }
    for (const auto& [cg, worldM] : preservedNavCamWorlds) {
        const EntityId cid = findByGuid(cg);
        if (!cid.isValid() || !isAlive(cid)) continue;
        const EntityId pId = parentOf(cid);
        Mat4d desiredLocal = worldM;
        if (pId.isValid() && isAlive(pId) && kinds_[handles_.toDense(pId)] != EntityKind::Cloner) {
            desiredLocal = Mat4d::mulAffine(Mat4d::inverseAffine(computeLiveWorldTransform(handles_.toDense(pId))), worldM);
        }
        setLocalTransform(cid, desiredLocal);
    }
    if (animation_.hasTracks()) {
        animation_.evaluateIntoScene(*this, animation_.timeline().currentFrame);
    }
    undoStack_.push_back(std::move(entry));
    refreshHistoryTextureBytes();
    enforceHistoryBudget();
    return true;
}

// =============================================================================
// Selection Queries
// =============================================================================

std::vector<EntityId> SceneStore::selectedEntities() const {
    std::vector<EntityId> out;
    if (selectedCount_ == 0) return out;
    const u32 n = count();
    if (!selectedList_.empty() && selectedList_.size() <= (n / 16u) + 16u) {
        out.reserve(selectedList_.size());
        for (EntityId sid : selectedList_) {
            const u32 s = handles_.toDense(sid);
            if (s != kInvalidU32 && (flags_[s] & kEntitySelected)) out.push_back(sid);
        }
        if (out.size() > 1u) {
            std::sort(out.begin(), out.end(), [&](EntityId a, EntityId b) {
                return handles_.toDense(a) < handles_.toDense(b);
            });
        }
        return out;
    }
    out.reserve(selectedCount_);
    for (u32 i = 0; i < n; ++i) {
        if (flags_[i] & kEntitySelected) out.push_back(entityIds_[i]);
    }
    return out;
}

std::vector<EntityId> SceneStore::selectedRoots() const {
    std::vector<EntityId> out;
    if (selectedCount_ == 0) return out;
    const u32 n = count();
    if (selectedList_.size() == 1u) {
        const u32 s = handles_.toDense(selectedList_[0]);
        if (s != kInvalidU32 && (flags_[s] & kEntitySelected)) {
            out.push_back(selectedList_[0]);
            return out;
        }
    }
    if (!selectedList_.empty() && selectedList_.size() <= (n / 16u) + 16u) {
        std::vector<u32> slots;
        slots.reserve(selectedList_.size());
        for (EntityId sid : selectedList_) {
            const u32 s = handles_.toDense(sid);
            if (s != kInvalidU32 && (flags_[s] & kEntitySelected)) slots.push_back(s);
        }
        if (slots.size() > 1u) std::sort(slots.begin(), slots.end());
        out.reserve(slots.size());
        for (u32 i : slots) {
            bool ancestorSelected = false;
            u32 p = parentSlots_[i];
            u32 guard = 0;
            while (p != kInvalidU32 && p < n && guard++ < n) {
                if (flags_[p] & kEntitySelected) {
                    ancestorSelected = true;
                    break;
                }
                p = parentSlots_[p];
            }
            if (!ancestorSelected) out.push_back(entityIds_[i]);
        }
        return out;
    }
    out.reserve(selectedCount_);
    for (u32 i = 0; i < n; ++i) {
        if (!(flags_[i] & kEntitySelected)) continue;
        bool ancestorSelected = false;
        u32 p = parentSlots_[i];
        u32 guard = 0;
        while (p != kInvalidU32 && p < n && guard++ < n) {
            if (flags_[p] & kEntitySelected) {
                ancestorSelected = true;
                break;
            }
            p = parentSlots_[p];
        }
        if (!ancestorSelected) out.push_back(entityIds_[i]);
    }
    return out;
}

const std::vector<EntityId>& SceneStore::selectedRootsCached() const {
    if (selectedRootsCacheSelRev_ != selectionRevision_ ||
        selectedRootsCacheStructRev_ != structureRevision_) {
        selectedRootsCache_          = selectedRoots();
        selectedRootsCacheSelRev_    = selectionRevision_;
        selectedRootsCacheStructRev_ = structureRevision_;
    }
    return selectedRootsCache_;
}

EntityId SceneStore::firstEnabledCamera() const {
    if (cameraParams_.empty()) return EntityId::invalid();
    u32 bestSlot = kInvalidU32;
    EntityId bestId = EntityId::invalid();
    for (const auto& [rawId, _] : cameraParams_) {
        const EntityId cid{rawId};
        const u32 slot = handles_.toDense(cid);
        if (slot != kInvalidU32 && kinds_[slot] == EntityKind::Camera &&
            isSlotEnabledEffective(slot) && slot < bestSlot) {
            bestSlot = slot;
            bestId   = cid;
        }
    }
    return bestId;
}

void SceneStore::collectHelperSlots(std::vector<u32>& outSlots) const {
    outSlots.clear();
    const size_t approx = lightParams_.size() + cameraParams_.size() + targetParams_.size();
    if (approx == 0u) return;
    outSlots.reserve(approx);
    auto pushFrom = [&](const auto& map, EntityKind expectedKind) {
        for (const auto& [rawId, _] : map) {
            const u32 slot = handles_.toDense(EntityId{rawId});
            if (slot != kInvalidU32 && kinds_[slot] == expectedKind) {
                outSlots.push_back(slot);
            }
        }
    };
    pushFrom(lightParams_,  EntityKind::Light);
    pushFrom(cameraParams_, EntityKind::Camera);
    pushFrom(targetParams_, EntityKind::Target);
    if (outSlots.size() > 1u) {
        std::sort(outSlots.begin(), outSlots.end());
        outSlots.erase(std::unique(outSlots.begin(), outSlots.end()), outSlots.end());
    }
}

EntityId SceneStore::findByGuid(Guid128 guid) const {
    auto it = guidMap_.find(guid);
    return it != guidMap_.end() ? it->second : EntityId::invalid();
}

// =============================================================================
// Parallel Hierarchy Evaluation
// =============================================================================

void SceneStore::ensureChildIndex() const {
    if (childIndexRevision_ == structureRevision_) return;
    const u32 n = count();
    childOffsets_.assign(static_cast<size_t>(n) + 1u, 0u);
    for (u32 parent : parentSlots_) {
        if (parent < n) ++childOffsets_[parent + 1u];
    }
    for (u32 i = 0; i < n; ++i) childOffsets_[i + 1u] += childOffsets_[i];
    childSlots_.resize(childOffsets_.back());
    std::vector<u32> cursor = childOffsets_;
    for (u32 i = 0; i < n; ++i) {
        const u32 parent = parentSlots_[i];
        if (parent < n) childSlots_[cursor[parent]++] = i;
    }
    const auto before = [&](u32 a, u32 b) {
        return siblingOrders_[a] != siblingOrders_[b]
                   ? siblingOrders_[a] < siblingOrders_[b] : a < b;
    };
    for (u32 i = 0; i < n; ++i) {
        auto first = childSlots_.begin() + childOffsets_[i];
        auto last = childSlots_.begin() + childOffsets_[i + 1u];
        if (!std::is_sorted(first, last, before)) std::sort(first, last, before);
    }
    childIndexRevision_ = structureRevision_;
}

std::span<const u32> SceneStore::childSlotsOf(u32 parentSlot) const {
    ensureChildIndex();
    if (parentSlot >= count()) return {};
    return std::span<const u32>(childSlots_).subspan(
        childOffsets_[parentSlot], childOffsets_[parentSlot + 1u] - childOffsets_[parentSlot]);
}

void SceneStore::rebuildDepthOrder() {
    const u32 n = count();
    ensureChildIndex();
    depthOrder_.clear();
    depthOrder_.reserve(n);
    hierarchyWork_.reserve(n);
    levelOffsets_.clear();
    levelOffsets_.push_back(0u);
    for (u32 i = 0; i < n; ++i) {
        if (parentSlots_[i] >= n) {
            depths_[i] = 0;
            depthOrder_.push_back(i);
        }
    }
    for (size_t begin = 0; begin < depthOrder_.size();) {
        const size_t end = depthOrder_.size();
        levelOffsets_.push_back(static_cast<u32>(end));
        for (size_t i = begin; i < end; ++i) {
            const u32 parent = depthOrder_[i];
            for (u32 child : childSlotsOf(parent)) {
                depths_[child] = depths_[parent] + 1u;
                depthOrder_.push_back(child);
            }
        }
        begin = end;
    }
    // Keep dense order within each level. The adjacency traversal above finds
    // depths in linear time, but parent-grouped sibling order can stride across
    // every SoA array during a full evaluation of round-robin hierarchies.
    hierarchyWork_.resize(n);
    std::vector<u32> cursor = levelOffsets_;
    for (u32 slot = 0; slot < n; ++slot) hierarchyWork_[cursor[depths_[slot]]++] = slot;
    depthOrder_.swap(hierarchyWork_);
    hierarchyWork_.clear();
    depthOrderDirty_ = false;
}

u32 SceneStore::evaluateHierarchy(JobSystem& jobs) {
    const u32 n = count();
    if (n == 0) return 0;

    if (depthOrderDirty_) rebuildDepthOrder();

    if (!allTransformsDirty_ && dirtyTransformList_.empty()) {
        return 0;
    }

    const bool doFull = allTransformsDirty_ || dirtyTransformList_.size() > (n / 8u);
    u32 updatedCount = 0;

    const size_t numLevels = levelOffsets_.size() > 1 ? levelOffsets_.size() - 1 : 0;
    if (doFull) {
        for (size_t lv = 0; lv < numLevels; ++lv) {
            const u32 begin = levelOffsets_[lv];
            const u32 end   = levelOffsets_[lv + 1];
            const u32 len   = end - begin;
            if (len == 0) continue;

            if (lv == 0) {
                jobs.parallelFor(len, 4096, [&](u32 a, u32 b) {
                    for (u32 k = a; k < b; ++k) {
                        const u32 slot = depthOrder_[begin + k];
                        worldTransforms_[slot] = localTransforms_[slot];
                        dirtyTransform_[slot] = 0;
                    }
                });
            } else {
                jobs.parallelFor(len, 4096, [&](u32 a, u32 b) {
                    for (u32 k = a; k < b; ++k) {
                        const u32 slot = depthOrder_[begin + k];
                        const u32 parent = parentSlots_[slot];
                        worldTransforms_[slot] = (kinds_[parent] == EntityKind::Cloner)
                                                     ? localTransforms_[slot]
                                                     : Mat4d::mulAffine(worldTransforms_[parent], localTransforms_[slot]);
                        dirtyTransform_[slot] = 0;
                    }
                });
            }
        }
        updatedCount = n;
        allTransformsDirty_ = false;
        dirtyTransformList_.clear();
        fullGpuUploadPending_ = true;
    } else {
        // Mark the affected descendant closure once. Direct Cloner inputs do not
        // inherit its transform, but independently dirty inputs remain roots.
        ensureChildIndex();
        for (u32 slot : dirtyTransformList_) dirtyTransform_[slot] = 2;
        for (size_t i = 0; i < dirtyTransformList_.size(); ++i) {
            const u32 slot = dirtyTransformList_[i];
            if (kinds_[slot] == EntityKind::Cloner) continue;
            for (u32 child : childSlotsOf(slot)) {
                if (dirtyTransform_[child] != 2) {
                    dirtyTransform_[child] = 2;
                    dirtyTransformList_.push_back(child);
                }
            }
        }
        // Seed only roots of that closure, then traverse parent before child.
        // This is O(affected), including ordering; no full-scene scan or sort.
        hierarchyWork_.clear();
        for (u32 slot : dirtyTransformList_) {
            const u32 parent = parentSlots_[slot];
            if (parent >= n || kinds_[parent] == EntityKind::Cloner || dirtyTransform_[parent] != 2) {
                hierarchyWork_.push_back(slot);
            }
        }
        for (size_t i = 0; i < hierarchyWork_.size(); ++i) {
            const u32 slot = hierarchyWork_[i];
            const u32 parent = parentSlots_[slot];
            worldTransforms_[slot] = (parent >= n || kinds_[parent] == EntityKind::Cloner)
                                        ? localTransforms_[slot]
                                        : Mat4d::mulAffine(worldTransforms_[parent], localTransforms_[slot]);
            dirtyTransform_[slot] = 0;
            markDirtySlot(slot);
            if (kinds_[slot] != EntityKind::Cloner) {
                for (u32 child : childSlotsOf(slot)) hierarchyWork_.push_back(child);
            }
        }
        updatedCount = static_cast<u32>(hierarchyWork_.size());
        dirtyTransformList_.clear();
        if (updatedCount > 0 && hasActiveGenerators()) fullGpuUploadPending_ = true;
    }

    // Apply active EntityKind::Target shortest-rotation constraints (0 cost when targetParams_.empty()!).
    // Frame contract (index.html orientWorldFrame / poseConstraints): Target's `object` (`tp.targetGuid`)
    // is the CONSTRAINED entity whose pivot +X axis aims toward the Target locator's world position,
    // leaving the Target's parent and unrelated siblings completely untouched!
    if (!targetParams_.empty()) {
        std::vector<std::pair<u32, u32>> orderedTargets;
        orderedTargets.reserve(targetParams_.size());
        for (const auto& [rawId, tp] : targetParams_) {
            const EntityId tid{rawId};
            if (!isAlive(tid) || !tp.targetGuid.isValid()) continue;
            const u32 tSlot = handles_.toDense(tid);
            if (tSlot < n && (flags_[tSlot] & kEntityEnabled) != 0) {
                orderedTargets.emplace_back(tSlot, rawId);
            }
        }
        std::sort(orderedTargets.begin(), orderedTargets.end(),
                  [](const auto& a, const auto& b) { return a.first < b.first; });
        for (const auto& [tSlot, rawId] : orderedTargets) {
            const EntityId tid{rawId};
            const TargetParams& tp = targetParams_.at(rawId);

            const EntityId ownerId = findByGuid(tp.targetGuid);
            if (!ownerId.isValid() || ownerId == tid || isAncestorOf(ownerId, tid)) continue; // cycle-safe!
            const u32 ownerSlot = handles_.toDense(ownerId);
            if (ownerSlot >= n) continue;

            const Mat4d ownerW = worldTransforms_[ownerSlot];
            const Mat4d ownerPivotW = Mat4d::mulAffine(ownerW, localPivots_[ownerSlot]);
            const Vec3d pivotPos = ownerPivotW.translationVec();
            const Vec3d aimPos   = worldTransforms_[tSlot].translationVec();
            const Vec3d toAim    = aimPos - pivotPos;
            const f64 dist = length(toAim);
            if (dist < 1e-10) continue;

            const Vec3d curX = normalize(ownerPivotW.transformVector({1.0, 0.0, 0.0}));
            const Vec3d dstX = toAim * (1.0 / dist);
            const Vec3d cr   = cross(curX, dstX);
            const f64 sine   = length(cr);
            const f64 cosA   = std::clamp(dot(curX, dstX), -1.0, 1.0);
            Mat4d rotDelta   = Mat4d::identity();
            if (cosA < 0.999999999 || sine > 1e-10) {
                Vec3d axis = (sine > 1e-10)
                                 ? (cr * (1.0 / sine))
                                 : normalize(cross(curX, std::abs(curX.y) < 0.9 ? Vec3d{0.0, 1.0, 0.0} : Vec3d{0.0, 0.0, 1.0}));
                const f64 al = length(axis);
                if (al > 1e-12) {
                    const Vec3d k = axis * (1.0 / al);
                    const f64 ang = std::atan2(sine, cosA);
                    const f64 c = std::cos(ang), s = std::sin(ang), oc = 1.0 - c;
                    rotDelta.m[0] = c + k.x * k.x * oc;         rotDelta.m[4] = k.x * k.y * oc - k.z * s; rotDelta.m[8]  = k.x * k.z * oc + k.y * s;
                    rotDelta.m[1] = k.y * k.x * oc + k.z * s;   rotDelta.m[5] = c + k.y * k.y * oc;       rotDelta.m[9]  = k.y * k.z * oc - k.x * s;
                    rotDelta.m[2] = k.z * k.x * oc - k.y * s;   rotDelta.m[6] = k.z * k.y * oc + k.x * s; rotDelta.m[10] = c + k.z * k.z * oc;
                }
            }
            const Mat4d pivotDelta = Mat4d::mulAffine(Mat4d::translation(pivotPos),
                                                      Mat4d::mulAffine(rotDelta, Mat4d::translation(-pivotPos)));
            Mat4d constrainedW = Mat4d::mulAffine(pivotDelta, ownerW);

            // Camera horizon leveling matching index.html orientWorldFrame (lines 31454-31459),
            // applied about the constrained custom pivot so leveling preserves both the
            // pivot world position and the aimed pivot +X direction.
            if (kinds_[ownerSlot] == EntityKind::Camera) {
                const Mat4d aimedPivotW = Mat4d::mulAffine(constrainedW, localPivots_[ownerSlot]);
                Mat4d rig = Mat4d::polarDecomposeBasis(aimedPivotW);
                rig.m[12] = 0.0; rig.m[13] = 0.0; rig.m[14] = 0.0;
                const Vec3d rx{rig.m[0], rig.m[1], rig.m[2]};
                const Vec3d oldZ{rig.m[8], rig.m[9], rig.m[10]};
                const Vec3d cx = cross(rx, Vec3d{0.0, 1.0, 0.0});
                const f64 cxLen = length(cx);
                const Vec3d rz = (cxLen > 1e-10)
                                     ? ((cx * (1.0 / cxLen)) * (dot(cx, oldZ) < 0.0 ? -1.0 : 1.0))
                                     : oldZ;
                const Vec3d ry = normalize(cross(rz, rx));
                Mat4d level = Mat4d::identity();
                level.m[0] = rx.x; level.m[1] = rx.y; level.m[2] = rx.z;
                level.m[4] = ry.x; level.m[5] = ry.y; level.m[6] = ry.z;
                level.m[8] = rz.x; level.m[9] = rz.y; level.m[10] = rz.z;
                const Mat4d levelRot = Mat4d::mulAffine(level, Mat4d::inverseAffine(rig));
                const Mat4d levelPivotDelta = Mat4d::mulAffine(
                    Mat4d::translation(pivotPos),
                    Mat4d::mulAffine(levelRot, Mat4d::translation(-pivotPos)));
                constrainedW = Mat4d::mulAffine(levelPivotDelta, constrainedW);
            }

            worldTransforms_[ownerSlot] = constrainedW;
            markDirtySlot(ownerSlot);
            // Propagate only through inheriting descendants, using the same
            // adjacency as sparse hierarchy evaluation. Cloner inputs are an
            // independent authored hierarchy and terminate this traversal.
            hierarchyWork_.clear();
            hierarchyWork_.push_back(ownerSlot);
            for (size_t i = 0; i < hierarchyWork_.size(); ++i) {
                const u32 ps = hierarchyWork_[i];
                if (kinds_[ps] == EntityKind::Cloner) continue;
                for (u32 ds : childSlotsOf(ps)) {
                    worldTransforms_[ds] = Mat4d::mulAffine(worldTransforms_[ps], localTransforms_[ds]);
                    markDirtySlot(ds);
                    hierarchyWork_.push_back(ds);
                }
            }
            ++updatedCount;
        }
    }

    return updatedCount;
}

// =============================================================================
// Procedural CAD Generator Evaluation (SplinePatch, Extrude, Lathe, Sweep, Boolean)
// =============================================================================

bool SceneStore::updateSplinePatchAutoLod(Vec3d cameraWorldPos,
                                          f64 fovYRad,
                                          f64 viewportHeightPx,
                                          bool isOrtho,
                                          f64 orthoHeight) {
    const AutoLodView view{cameraWorldPos, fovYRad, viewportHeightPx, isOrtho, orthoHeight};
    return updateSplinePatchAutoLodViews(std::span<const AutoLodView>(&view, 1));
}

bool SceneStore::updateSplinePatchAutoLodViews(std::span<const AutoLodView> views) {
    if ((splineData_.empty() && splinePatchParams_.empty()) || views.empty()) return false;
    bool changed = false;

    // Entities with face-masked materials (triangle indices depend on fixed tessellation!) or
    // enabled Boolean/Unite ancestors must remain at full scale = 1.0 so Auto-LOD never
    // invalidates face masks or triggers expensive CSG Boolean rebuilds during navigation.
    auto isLodLocked = [&](u32 slot, EntityId id) -> bool {
        if (auto it = materialTags_.find(id.raw); it != materialTags_.end()) {
            for (const auto& mt : it->second) {
                if (!mt.faceIndices.empty()) return true;
            }
        }
        for (u32 p = parentSlots_[slot]; p != kInvalidU32; p = parentSlots_[p]) {
            if ((flags_[p] & kEntityEnabled) != 0u &&
                (kinds_[p] == EntityKind::Boolean || kinds_[p] == EntityKind::Unite)) {
                return true;
            }
        }
        return false;
    };

    auto computeScaleFor = [&](u32 slot, EntityId id, u32 fullSubdiv, f32& curScale) {
        if (isLodLocked(slot, id)) {
            if (std::abs(curScale - 1.0f) > 0.05f) {
                curScale = 1.0f;
                pendingAutoLodEntities_.insert(id.raw);
                changed = true;
            }
            return;
        }
        const BoundingSphere4f ls = localSpheres_[slot];
        const Mat4d& w = worldTransforms_[slot];
        const Vec3d wc = w.transformPoint({ls.x, ls.y, ls.z});
        const f64 wr = std::max(static_cast<f64>(ls.r) * w.maxAxisScale(), 0.01);
        f32 maxPxDiam = 0.0f;
        for (const auto& v : views) {
            const f64 projFactor = v.isOrtho
                                       ? (v.viewportHeightPx / std::max(v.orthoHeight, 1e-4))
                                       : (v.viewportHeightPx / std::max(2.0 * std::tan(std::max(v.fovYRad, 0.05) * 0.5), 1e-4));
            const f64 dist = v.isOrtho ? 1.0 : std::max(length(wc - v.cameraWorldPos), 0.05);
            const f32 pxDiam = static_cast<f32>((2.0 * wr * projFactor) / dist);
            if (pxDiam > maxPxDiam) maxPxDiam = pxDiam;
        }
        const u32 fullN = std::clamp(fullSubdiv, 1u, kFastPatchMaxSubdiv);
        const u32 lodN  = computeAutoLodSubdiv(fullN, maxPxDiam);
        const f32 nextScale = std::clamp(static_cast<f32>(lodN) / static_cast<f32>(fullN), 0.125f, 1.0f);
        if (std::abs(nextScale - curScale) > 0.05f) {
            curScale = nextScale;
            pendingAutoLodEntities_.insert(id.raw);
            changed  = true;
        }
    };

    for (auto& [raw, sd] : splineData_) {
        if (!sd.isSurfacePatch || !sd.autoLod) continue;
        const EntityId id{raw};
        if (!isAlive(id)) continue;
        const u32 slot = handles_.toDense(id);
        if (slot < count()) computeScaleFor(slot, id, sd.subdiv, sd.runtimeLodScale);
    }
    for (auto& [raw, sp] : splinePatchParams_) {
        if (!sp.autoLod) continue;
        const EntityId id{raw};
        if (!isAlive(id)) continue;
        const u32 slot = handles_.toDense(id);
        if (slot < count()) computeScaleFor(slot, id, sp.subdiv, sp.runtimeLodScale);
    }
    return changed;
}

bool SceneStore::evaluateCadGenerators(std::vector<CanonicalMesh>& meshes,
                                       std::vector<u32>& outRebuiltMeshIndices,
                                       const GpuSplinePatchFn& gpuPatchFn,
                                       const cad::QuadPatchGpuSolveFn& quadPatchGpuFn,
                                       JobSystem* jobs) {
    outRebuiltMeshIndices.clear();
    if (!hasCadGenerators()) return false;

    const bool fullCadDirty =
        (lastCadEvalGenRev_ != cadGeneratorRevision_) ||
        (lastCadEvalStructRev_ != structureRevision_) ||
        ((!booleanParams_.empty() || !uniteParams_.empty()) && lastCadEvalTransformRev_ != transformRevision_);
    const bool hasLodDirty = !pendingAutoLodEntities_.empty();
    if (!fullCadDirty && !hasLodDirty) return false;

    std::unordered_set<u32> lodOnlyIds = std::move(pendingAutoLodEntities_);
    pendingAutoLodEntities_.clear();

    if (fullCadDirty) {
        lastCadEvalGenRev_       = cadGeneratorRevision_;
        lastCadEvalStructRev_    = structureRevision_;
        lastCadEvalTransformRev_ = transformRevision_;
    }

    auto assignGeneratedMesh = [&](EntityId id, CanonicalMesh&& generated) {
        const u32 slot = handles_.toDense(id);
        if (slot == kInvalidU32) return;
        applyMaterialTagsToMesh(id, generated);
        u32 mIdx = meshIndices_[slot];
        if (mIdx != kInvalidU32 && mIdx < meshes.size() &&
            meshes[mIdx].hasCustomUvProjection && !generated.hasCustomUvProjection) {
            generated.uvProjectionMatrix    = meshes[mIdx].uvProjectionMatrix;
            generated.hasCustomUvProjection = true;
        }
        bool sharedWithOther = false;
        if (mIdx != kInvalidU32 && mIdx < meshes.size()) {
            const u32 nEnt = count();
            for (u32 oi = 0; oi < nEnt; ++oi) {
                if (oi != slot && meshIndices_[oi] == mIdx) {
                    sharedWithOther = true;
                    break;
                }
            }
            if (!sharedWithOther && isMeshSlotReferencedInHistory(mIdx, guids_[slot])) {
                sharedWithOther = true;
            }
        }
        if (mIdx == kInvalidU32 || mIdx >= meshes.size() || sharedWithOther) {
            if (appendMeshFn_ && canonicalMeshesMut_ == &meshes) {
                mIdx = appendMeshFn_(std::move(generated));
            } else {
                // Reuse any dead/unreferenced slot in `meshes` before growing `meshes`
                u32 freeSlot = kInvalidU32;
                if (!meshes.empty()) {
                    std::vector<u8> refMask;
                    collectReferencedMeshSlots(static_cast<u32>(meshes.size()), refMask);
                    for (u32 fi = 0; fi < static_cast<u32>(refMask.size()); ++fi) {
                        if (refMask[fi] == 0u) { freeSlot = fi; break; }
                    }
                }
                if (freeSlot != kInvalidU32) {
                    mIdx = freeSlot;
                    meshes[mIdx] = std::move(generated);
                } else {
                    mIdx = static_cast<u32>(meshes.size());
                    meshes.push_back(std::move(generated));
                }
            }
        } else {
            meshes[mIdx] = std::move(generated);
        }
        meshIndices_[slot]  = mIdx;
        localSpheres_[slot] = meshes[mIdx].sphere;
        markDirtySlot(slot);
        fullGpuUploadPending_ = true;
        outRebuiltMeshIndices.push_back(mIdx);
    };

    auto clearGeneratedMesh = [&](EntityId id) {
        const u32 slot = handles_.toDense(id);
        if (slot == kInvalidU32 || meshIndices_[slot] == kInvalidU32) return;
        meshIndices_[slot]  = kInvalidU32;
        localSpheres_[slot] = {0.0f, 0.0f, 0.0f, 0.0f};
        markDirtySlot(slot);
        fullGpuUploadPending_ = true;
    };

    auto evalPatch = [&](const SplineCageData& cage, const SplinePatchOptions& opts, CanonicalMesh& outCm) -> bool {
        if (gpuPatchFn && gpuPatchFn(cage, opts, outCm) && !outCm.indices.empty()) {
            return true;
        }
        return evaluateSplinePatch(cage, opts, outCm);
    };

    // Recursively extracts spline cage(s) from a child (supports Spline, ParamSpline, Instance, Group!)
    auto collectSplineCagesInGenSpace = [&](EntityId genId, EntityId childId, std::vector<SplineCageData>& outCages) {
        const u32 gSlot = handles_.toDense(genId);
        const Mat4d invGenW = Mat4d::inverseAffine(worldTransforms_[gSlot]);
        auto appendTransformedCage = [&](const SplineCageData& src, const Mat4d& srcWorld) {
            if (src.vertices.empty()) return;
            SplineCageData c = src;
            const Mat4d rel = Mat4d::mulAffine(invGenW, srcWorld);
            for (auto& v : c.vertices) v.pos = rel.transformPoint(v.pos);
            for (auto& s : c.segments) {
                s.ha = rel.transformVector(s.ha);
                s.hb = rel.transformVector(s.hb);
            }
            outCages.push_back(std::move(c));
        };
        auto visit = [&](auto& self, EntityId cur, const Mat4d& prefix, u32 depth) -> void {
            if (depth > 6 || !isAlive(cur)) return;
            const u32 cs = handles_.toDense(cur);
            const EntityKind ck = kinds_[cs];
            if (ck == EntityKind::Spline || ck == EntityKind::ParamSpline) {
                if (const SplineNodeData* sd = splineData(cur)) {
                    appendTransformedCage(sd->cage, Mat4d::mulAffine(prefix, worldTransforms_[cs]));
                }
            } else if (ck == EntityKind::Instance && (flags_[cs] & kEntityEnabled)) {
                if (const auto* ip = instanceParams(cur); ip && ip->sourceGuid.isValid()) {
                    const EntityId src = findByGuid(ip->sourceGuid);
                    if (src.isValid() && src != cur && !isAncestorOf(src, cur)) {
                        const u32 ss = handles_.toDense(src);
                        const Mat4d srcPivotW = Mat4d::mulAffine(worldTransforms_[ss], localPivots_[ss]);
                        const Mat4d instPrefix = Mat4d::mulAffine(Mat4d::mulAffine(prefix, worldTransforms_[cs]),
                                                                  Mat4d::inverseAffine(srcPivotW));
                        self(self, src, instPrefix, depth + 1);
                    }
                }
            } else if (ck == EntityKind::Group) {
                for (EntityId gc : childrenOf(cur)) self(self, gc, prefix, depth + 1);
            }
        };
        visit(visit, childId, Mat4d::identity(), 0);
    };

    const u32 n = count();

    auto evaluateSplinePatchEntity = [&](u32 i, EntityId id) {
        const EntityKind k = kinds_[i];
        if (k == EntityKind::Spline) {
            const SplineNodeData* sd = splineData(id);
            if (sd && sd->isSurfacePatch && !sd->cage.vertices.empty()) {
                CanonicalMesh cm{};
                SplinePatchOptions opts{};
                opts.mode     = sd->patchMode;
                opts.subdiv   = std::clamp(sd->subdiv, 1u, kFastPatchMaxSubdiv);
                opts.autoLod  = sd->autoLod;
                opts.lodScale = sd->autoLod ? sd->runtimeLodScale : 1.0f;
                if (evalPatch(sd->cage, opts, cm)) {
                    cm.name = names_[i];
                    cm.hasAuthoredUv = false;
                    assignGeneratedMesh(id, std::move(cm));
                } else {
                    clearGeneratedMesh(id);
                }
            } else if (sd && sd->isSurfacePatch) {
                clearGeneratedMesh(id);
            }
        } else if (k == EntityKind::SplinePatch) {
            const SplinePatchParams* sp = splinePatchParams(id);
            SplinePatchOptions opts{};
            if (sp) {
                opts.mode     = sp->mode;
                opts.subdiv   = std::clamp(sp->subdiv, 1u, kFastPatchMaxSubdiv);
                opts.autoLod  = sp->autoLod;
                opts.lodScale = sp->autoLod ? sp->runtimeLodScale : 1.0f;
                if (sp->hasPatchUV) opts.patchUV = &sp->patchUV;
            }
            std::vector<SplineCageData> cages;
            if (const SplineNodeData* ownSd = splineData(id); ownSd && !ownSd->cage.vertices.empty()) {
                cages.push_back(ownSd->cage);
            }
            for (EntityId child : childrenOf(id)) {
                collectSplineCagesInGenSpace(id, child, cages);
            }
            std::vector<CanonicalMesh> parts;
            for (const auto& cg : cages) {
                CanonicalMesh part{};
                if (evalPatch(cg, opts, part) && !part.indices.empty()) parts.push_back(std::move(part));
            }
            if (parts.size() == 1) {
                parts[0].name = names_[i];
                parts[0].hasAuthoredUv = (opts.patchUV != nullptr);
                if (sp && sp->hasCustomUvProjection) {
                    parts[0].uvProjectionMatrix    = sp->uvProjectionMatrix;
                    parts[0].hasCustomUvProjection = true;
                }
                assignGeneratedMesh(id, std::move(parts[0]));
            } else if (parts.size() > 1) {
                std::vector<mesh_edit::ConnectSource> srcs;
                srcs.reserve(parts.size());
                for (const auto& p : parts) srcs.push_back({&p, Mat4d::identity(), kInvalidU32});
                CanonicalMesh merged{};
                if (mesh_edit::connectMeshes(srcs, merged)) {
                    merged.name = names_[i];
                    merged.hasAuthoredUv = (opts.patchUV != nullptr);
                    if (sp && sp->hasCustomUvProjection) {
                        merged.uvProjectionMatrix    = sp->uvProjectionMatrix;
                        merged.hasCustomUvProjection = true;
                    }
                    assignGeneratedMesh(id, std::move(merged));
                } else {
                    clearGeneratedMesh(id);
                }
            } else {
                clearGeneratedMesh(id);
            }
        }
    };

    // Fast path: Auto-LOD only changed a subset of independent SplinePatch entities (no CAD/Boolean/Plant rebuild!)
    if (!fullCadDirty) {
        for (u32 rawId : lodOnlyIds) {
            const EntityId id{rawId};
            if (!isAlive(id)) continue;
            const u32 slot = handles_.toDense(id);
            if (slot < n && (flags_[slot] & kEntityEnabled) != 0u) {
                evaluateSplinePatchEntity(slot, id);
            }
        }
        return !outRebuiltMeshIndices.empty();
    }

    // Pass 0: Parametric Solids (Cube/Cylinder/Tube/Sphere/Capsule/Nut/Washer/Bolt), Parametric Splines, Plants & Morphs!
    for (u32 i = 0; i < n; ++i) {
        const EntityId id = entityIds_[i];
        const EntityKind k = kinds_[i];

        if (k == EntityKind::ParamSolid && (flags_[i] & kEntityEnabled)) {
            if (const auto* pd = paramSolidDesc(id)) {
                CanonicalMesh cm{};
                if (parametric::generateParamSolid(*pd, cm)) {
                    cm.name = names_[i];
                    assignGeneratedMesh(id, std::move(cm));
                }
            }
        } else if (k == EntityKind::ParamSpline) {
            if (const auto* ps = paramSplineDesc(id)) {
                SplineNodeData& sd = splineData_[id.raw];
                if (parametric::generateParamSpline(*ps, sd.cage)) {
                    localSpheres_[i] = spline_edit::computeCageSphere(sd.cage);
                }
            }
        } else if (k == EntityKind::Plant && (flags_[i] & kEntityEnabled)) {
            if (const auto* pp = plantParams(id)) {
                auto& bind = plantMatBindings_[id.raw];
                const bool isGroundPreset = (static_cast<u8>(pp->preset) >= static_cast<u8>(plants::PlantPreset::Fern));
                const std::string foliageKey = plants::computePlantFoliageKey(*pp);
                const i32 seasonBucket = static_cast<i32>(std::floor(std::clamp(pp->dayOfYear, 1.0, 365.0) / 10.0));
                const bool needBark = !isGroundPreset &&
                    (bind.barkMatId == kInvalidU32 || bind.barkMatId >= materials_.size());
                const bool needMatUpdate =
                    (needBark ||
                     bind.foliageMatId == kInvalidU32 || bind.foliageMatId >= materials_.size() ||
                     bind.lastPreset != pp->preset || bind.lastSeasonBucket != seasonBucket ||
                     bind.lastFoliageKey != foliageKey);
                if (needMatUpdate) {
                    const plants::PlantSeasonColors sc = plants::computePlantSeason(pp->preset, pp->dayOfYear);
                    const std::string pName = plants::plantPresetDisplayName(pp->preset);
                    const std::string barkPath  = "procedural://" + pName + "_bark.png";
                    const std::string barkNPath = "procedural://" + pName + "_bark_normal.png";
                    const std::string folPath   = "procedural://" + foliageKey + ".png";
                    const std::string barkName  = pName + " Bark";
                    const std::string folName   = pName + " Foliage";

                    auto findOrAddProceduralTex = [&](const std::string& path, std::vector<u8> bytes) -> u32 {
                        for (u32 ti = 0; ti < static_cast<u32>(textureAssets_.size()); ++ti) {
                            const auto& existing = textureAssets_[ti];
                            if (existing.path == path && existing.encodedBytes == bytes) return ti;
                        }
                        TextureAssetRecord rec{};
                        rec.uid          = Guid128{};
                        rec.path         = path;
                        rec.encodedBytes = std::move(bytes);
                        return addTextureAsset(std::move(rec));
                    };

                    auto resolveLibrarySlotMat = [&](bool foliageSlot) -> u32 {
                        for (const auto& sl : pp->librarySlots) {
                            const bool isFol = !sl.foliage.empty() || sl.index == 1u;
                            if (isFol != foliageSlot) continue;
                            if (foliageSlot && !sl.foliage.empty() && sl.foliage != foliageKey) continue;
                            if (auto mg = Guid128::fromHex(sl.materialUid)) {
                                const u32 mid = findMaterialByGuid(*mg);
                                if (mid < materials_.size() && !materials_[mid].isRuntimeExternal) return mid;
                            }
                        }
                        return kInvalidU32;
                    };

                    auto findExistingPlantMat = [&](const std::string& expectedName, u32 texIdx, Guid128 texGuid) -> u32 {
                        for (u32 mi = 0; mi < static_cast<u32>(materials_.size()); ++mi) {
                            const auto& m = materials_[mi];
                            if (m.isRuntimeExternal) continue;
                            if (m.name == expectedName && (m.mapAssets[kMapColor] == texIdx || m.mapGuids[kMapColor] == texGuid)) {
                                return mi;
                            }
                        }
                        return kInvalidU32;
                    };

                    // A plant material that is shared with ANY other alive entity (e.g. original Oak after Duplicate)
                    // must NEVER be mutated in place when this copy changes preset or season!
                    auto isMaterialUsedByOther = [&](u32 mid) -> bool {
                        if (mid == kInvalidU32 || mid >= materials_.size() || isDefaultMaterial(mid)) return true;
                        for (u32 oi = 0; oi < count(); ++oi) {
                            if (oi == i) continue;
                            if (materialIds_[oi] == mid) return true;
                            const u32 oMesh = meshIndices_[oi];
                            if (oMesh < meshes.size()) {
                                const auto& pal = meshes[oMesh].materialPalette;
                                if (std::find(pal.begin(), pal.end(), mid) != pal.end()) return true;
                            }
                        }
                        for (const auto& [rawId, tags] : materialTags_) {
                            if (rawId == id.raw) continue;
                            if (!isAlive(EntityId{rawId})) continue;
                            for (const auto& tg : tags) {
                                if (tg.materialId == mid) return true;
                            }
                        }
                        for (const auto& [rawId, otherBind] : plantMatBindings_) {
                            if (rawId == id.raw) continue;
                            if (!isAlive(EntityId{rawId})) continue;
                            if (otherBind.barkMatId == mid || otherBind.foliageMatId == mid) return true;
                        }
                        return false;
                    };

                    const bool presetChanged = (bind.barkMatId != kInvalidU32 && bind.lastPreset != pp->preset);
                    const bool foliageChanged = (bind.foliageMatId != kInvalidU32 &&
                                                 (bind.lastPreset != pp->preset || bind.lastSeasonBucket != seasonBucket || bind.lastFoliageKey != foliageKey));

                    // Procedural Bark PNG + Material (skipped for ground presets with zero wood!)
                    if (isGroundPreset) {
                        bind.barkMatId = kInvalidU32;
                    } else {
                        if (bind.barkMatId == kInvalidU32 || bind.barkMatId >= materials_.size()) {
                            bind.barkMatId = resolveLibrarySlotMat(false);
                        }
                        if (bind.barkMatId == kInvalidU32 || bind.barkMatId >= materials_.size() || presetChanged) {
                            const u32 barkTexIdx = findOrAddProceduralTex(barkPath, plants::generateProceduralBarkPng(pp->preset));
                            const Guid128 barkTexGuid = textureAssets_[barkTexIdx].uid;
                            const u32 barkNormIdx = findOrAddProceduralTex(barkNPath, plants::generateProceduralBarkNormalPng(pp->preset));
                            const Guid128 barkNormGuid = textureAssets_[barkNormIdx].uid;
                            const u32 existingBark = findExistingPlantMat(barkName, barkTexIdx, barkTexGuid);
                            if (existingBark != kInvalidU32) {
                                bind.barkMatId = existingBark;
                            } else if (bind.barkMatId != kInvalidU32 && bind.barkMatId < materials_.size() && !isMaterialUsedByOther(bind.barkMatId)) {
                                MaterialRecord bm = materials_[bind.barkMatId];
                                bm.name      = barkName;
                                bm.h = 0.0; bm.s = 0.0; bm.l = 100.0;
                                bm.rough     = 91.0;
                                bm.metal     = 0.0;
                                bm.bump      = 38.0;
                                bm.normalY   = 1.0;
                                bm.alphaMode = 1u;
                                bm.mapAssets[kMapColor]  = barkTexIdx;
                                bm.mapGuids[kMapColor]   = barkTexGuid;
                                bm.mapAssets[kMapNormal] = barkNormIdx;
                                bm.mapGuids[kMapNormal]  = barkNormGuid;
                                updateMaterial(bind.barkMatId, bm);
                            } else {
                                MaterialRecord bm{};
                                bm.uid       = Guid128{};
                                bm.name      = barkName;
                                bm.h = 0.0; bm.s = 0.0; bm.l = 100.0; // White tint so color texture drives exact bark tone
                                bm.rough     = 91.0; // Exact index.html plantMaterial() bark rough=91, bump=38
                                bm.metal     = 0.0;
                                bm.bump      = 38.0;
                                bm.normalY   = 1.0;
                                bm.alphaMode = 1u; // Opaque
                                bm.mapAssets[kMapColor]  = barkTexIdx;
                                bm.mapGuids[kMapColor]   = barkTexGuid;
                                bm.mapAssets[kMapNormal] = barkNormIdx;
                                bm.mapGuids[kMapNormal]  = barkNormGuid;
                                bind.barkMatId = addMaterial(std::move(bm));
                            }
                        }
                    }

                    // Procedural Alpha-Cutout Foliage PNG + SSS=100% Material (deduplicated & strictly isolated)
                    if (bind.foliageMatId == kInvalidU32 || bind.foliageMatId >= materials_.size()) {
                        bind.foliageMatId = resolveLibrarySlotMat(true);
                    }
                    if (bind.foliageMatId == kInvalidU32 || bind.foliageMatId >= materials_.size() || foliageChanged) {
                        const u32 folTexIdx = findOrAddProceduralTex(folPath, plants::generateProceduralFoliagePng(*pp));
                        const Guid128 folTexGuid = textureAssets_[folTexIdx].uid;
                        const u32 existingFol = findExistingPlantMat(folName, folTexIdx, folTexGuid);
                        if (existingFol != kInvalidU32) {
                            bind.foliageMatId = existingFol;
                        } else if (bind.foliageMatId != kInvalidU32 && bind.foliageMatId < materials_.size() && !isMaterialUsedByOther(bind.foliageMatId)) {
                            MaterialRecord fm = materials_[bind.foliageMatId];
                            fm.name        = folName;
                            fm.h = 0.0; fm.s = 0.0; fm.l = 100.0;
                            fm.rough       = 77.0;
                            fm.metal       = 0.0;
                            fm.bump        = 0.0;
                            fm.sss         = 100.0;
                            fm.alphaMode   = 2u;
                            fm.alphaCutoff = 24.0; // Exact index.html plantMaterial() foliage alphaCutoff=24
                            fm.mapAssets[kMapColor] = folTexIdx;
                            fm.mapGuids[kMapColor]  = folTexGuid;
                            updateMaterial(bind.foliageMatId, fm);
                        } else {
                            MaterialRecord fm{};
                            fm.uid         = Guid128{};
                            fm.name        = folName;
                            fm.h = 0.0; fm.s = 0.0; fm.l = 100.0; // White tint so seasonal foliage PNG drives exact RGB+A
                            fm.rough       = 77.0; // Exact index.html plantMaterial() foliage rough=77, bump=0, sss=100, cutoff=24
                            fm.metal       = 0.0;
                            fm.bump        = 0.0;
                            fm.sss         = 100.0; // Frame Plants contract: SSS = 100%!
                            fm.alphaMode   = 2u;    // Binary alpha cutout (Early-Z cutout PSO + DXR cutout!)
                            fm.alphaCutoff = 24.0;
                            fm.mapAssets[kMapColor] = folTexIdx;
                            fm.mapGuids[kMapColor]  = folTexGuid;
                            bind.foliageMatId = addMaterial(std::move(fm));
                        }
                    }
                    bind.lastPreset       = pp->preset;
                    bind.lastSeasonBucket = seasonBucket;
                    bind.lastFoliageKey   = foliageKey;
                    (void)sc;
                }
                CanonicalMesh cm{};
                if (plants::generateProceduralPlant(*pp, cm, bind.barkMatId, bind.foliageMatId)) {
                    if (cm.indices.empty()) {
                        clearGeneratedMesh(id);
                    } else {
                        cm.name = names_[i];
                        assignGeneratedMesh(id, std::move(cm));
                    }
                } else {
                    clearGeneratedMesh(id);
                }
            }
        }

        // Apply active MorphTag on polygon meshes or splines (including SplinePatch with editable child Spline!)
        if (auto* mt = morphTag(id); mt && mt->enabled && !mt->poses.empty()) {
            if (mt->isSplineDomain) {
                if (auto* sd = splineDataMut(id); sd && !sd->cage.vertices.empty()) {
                    mt->evaluateSpline(sd->cage);
                } else if (kinds_[i] == EntityKind::SplinePatch) {
                    for (EntityId child : childrenOf(id)) {
                        if (auto* csd = splineDataMut(child); csd && !csd->cage.vertices.empty()) {
                            mt->evaluateSpline(csd->cage);
                            break;
                        }
                    }
                }
            } else if (meshIndices_[i] != kInvalidU32 && meshIndices_[i] < meshes.size()) {
                CanonicalMesh& mesh = meshes[meshIndices_[i]];
                // Morph precedes the non-destructive geometry tags. A previous
                // evaluation may have left their generated mesh in this slot;
                // recover the earliest source, not that derived vertex domain.
                const CanonicalMesh* source = &mesh;
                auto* curvature = curvatureTags(id);
                auto* quad = quadPatchTag(id);
                if (quad && quad->hasSourceBackup && quad->sourceBackup) source = quad->sourceBackup.get();
                if (curvature) {
                    for (const auto& tag : *curvature) {
                        if (tag.hasSourceBackup) { source = &tag.sourceBackup; break; }
                    }
                }
                if (source->positions.size() != mt->restPositions.size()) continue;
                if (source != &mesh) mesh = *source;
                if (evaluatePolygonMorphPreservingVertices(*this, id, *mt, mesh)) {
                    // The following passes must capture this pose's source and
                    // rebuild their cached output rather than reuse an old pose.
                    if (curvature) {
                        for (auto& tag : *curvature) {
                            tag.hasSourceBackup = false;
                            tag.sourceBackup = {};
                        }
                    }
                    if (quad) {
                        quad->hasSourceBackup = false;
                        quad->sourceBackup.reset();
                        quad->cachedBvh.reset();
                        quad->liveCage.reset();
                        quad->appliedCells = 0u;
                    }
                    localSpheres_[i] = mesh.sphere;
                    outRebuiltMeshIndices.push_back(meshIndices_[i]);
                    markDirtySlot(i);
                    fullGpuUploadPending_ = true;
                }
            }
        }
    }

    // Pass 1: SplinePatch surfaces (standalone & parent generator!) + Extrude / Lathe / Sweep
    for (u32 i = 0; i < n; ++i) {
        const EntityId id = entityIds_[i];
        if ((flags_[i] & kEntityEnabled) == 0) continue;
        const EntityKind k = kinds_[i];

        if (k == EntityKind::Spline || k == EntityKind::SplinePatch) {
            evaluateSplinePatchEntity(i, id);
        } else if (k == EntityKind::Extrude) {
            const cad::ExtrudeParams* ep = extrudeParams(id);
            if (!ep) continue;
            std::vector<SplineCageData> cages;
            for (EntityId child : childrenOf(id)) collectSplineCagesInGenSpace(id, child, cages);
            std::vector<CanonicalMesh> parts;
            for (const auto& cg : cages) {
                CanonicalMesh part{};
                if (cad::generateExtrude(cg, *ep, part) && !part.indices.empty()) parts.push_back(std::move(part));
            }
            auto applyExtrudeDefaultPivot = [&](const CanonicalMesh& m) {
                if (extrudeDefaultPivotSet_.contains(id.raw)) return;
                // Only set default minimum-corner pivot if pivot is still un-edited identity!
                const Mat4d& piv = localPivots_[i];
                const bool isId = std::abs(piv.m[12]) < 1e-12 && std::abs(piv.m[13]) < 1e-12 && std::abs(piv.m[14]) < 1e-12 &&
                                  std::abs(piv.m[0] - 1.0) < 1e-12 && std::abs(piv.m[5] - 1.0) < 1e-12 && std::abs(piv.m[10] - 1.0) < 1e-12;
                if (isId && m.bounds.min.x <= m.bounds.max.x) {
                    localPivots_[i] = Mat4d::translation({m.bounds.min.x, m.bounds.min.y, m.bounds.min.z});
                }
                extrudeDefaultPivotSet_.insert(id.raw);
            };
            if (parts.size() == 1) {
                parts[0].name = names_[i];
                applyExtrudeDefaultPivot(parts[0]);
                assignGeneratedMesh(id, std::move(parts[0]));
            } else if (parts.size() > 1) {
                std::vector<mesh_edit::ConnectSource> srcs;
                for (const auto& p : parts) srcs.push_back({&p, Mat4d::identity(), kInvalidU32});
                CanonicalMesh merged{};
                if (mesh_edit::connectMeshes(srcs, merged)) {
                    merged.name = names_[i];
                    applyExtrudeDefaultPivot(merged);
                    assignGeneratedMesh(id, std::move(merged));
                } else {
                    clearGeneratedMesh(id);
                }
            } else {
                clearGeneratedMesh(id);
            }
        } else if (k == EntityKind::Lathe) {
            const cad::LatheParams* lp = latheParams(id);
            if (!lp) continue;
            std::vector<SplineCageData> cages;
            for (EntityId child : childrenOf(id)) collectSplineCagesInGenSpace(id, child, cages);
            std::vector<CanonicalMesh> parts;
            for (const auto& cg : cages) {
                CanonicalMesh part{};
                if (cad::generateLathe(cg, *lp, part) && !part.indices.empty()) parts.push_back(std::move(part));
            }
            if (parts.size() == 1) {
                parts[0].name = names_[i];
                assignGeneratedMesh(id, std::move(parts[0]));
            } else if (parts.size() > 1) {
                std::vector<mesh_edit::ConnectSource> srcs;
                srcs.reserve(parts.size());
                for (const auto& p : parts) srcs.push_back({&p, Mat4d::identity(), kInvalidU32});
                CanonicalMesh merged{};
                if (mesh_edit::connectMeshes(srcs, merged)) {
                    merged.name = names_[i];
                    assignGeneratedMesh(id, std::move(merged));
                } else {
                    clearGeneratedMesh(id);
                }
            } else {
                clearGeneratedMesh(id);
            }
        } else if (k == EntityKind::Sweep) {
            const cad::SweepParams* sp = sweepParams(id);
            if (!sp) continue;
            std::vector<SplineCageData> cages;
            for (EntityId child : childrenOf(id)) {
                collectSplineCagesInGenSpace(id, child, cages);
                if (cages.size() >= 2) break;
            }
            if (cages.size() >= 2) {
                CanonicalMesh cm{};
                if (cad::generateSweep(cages[0], cages[1], *sp, cm)) {
                    cm.name = names_[i];
                    assignGeneratedMesh(id, std::move(cm));
                } else {
                    clearGeneratedMesh(id);
                }
            } else {
                clearGeneratedMesh(id);
            }
        }
    }

    // Keep Surface Cloner mesh span fresh after Pass 0/1 potential reallocations of `meshes`!
    surfaceClonerMeshes_ = meshes;

    // Helper: collects a child branch (including nested Extrude/Instance/Symmetry/Group/ParamSolid!) as one CanonicalMesh in owner space
    auto collectChildBranchMesh = [&](EntityId genId, EntityId childId, CanonicalMesh& outBranch, u32& outBaseMat) -> bool {
        const u32 gSlot = handles_.toDense(genId);
        const Mat4d invGenW = Mat4d::inverseAffine(worldTransforms_[gSlot]);
        std::vector<EvaluatedOccurrence> occs;
        collectSubtreeMeshes(childId, Mat4d::identity(), EntityId::invalid(), kEntityVisible | kEntityEnabled, occs, 0, false, false, true);
        if (occs.empty()) return false;
        std::vector<mesh_edit::ConnectSource> srcs;
        srcs.reserve(occs.size());
        outBaseMat = occs[0].materialId;
        for (const auto& o : occs) {
            if (o.meshIndex < meshes.size() && !meshes[o.meshIndex].indices.empty()) {
                srcs.push_back({&meshes[o.meshIndex], Mat4d::mulAffine(invGenW, o.world), o.materialId});
            }
        }
        if (srcs.empty()) return false;
        return mesh_edit::connectMeshes(srcs, outBranch);
    };

    // Pass 2: CSG Boolean (supports nested occurrences!) & Volumetric Unite (SDF Dual Contouring!)
    for (u32 i = 0; i < n; ++i) {
        if ((flags_[i] & kEntityEnabled) == 0) continue;
        const EntityId id = entityIds_[i];

        if (kinds_[i] == EntityKind::Boolean) {
            const BooleanParams* bp = booleanParams(id);
            if (!bp) continue;
            std::vector<CanonicalMesh> branchMeshes;
            std::vector<u32> branchMats;
            for (EntityId child : childrenOf(id)) {
                CanonicalMesh bm{};
                u32 bmat = kInvalidU32;
                if (collectChildBranchMesh(id, child, bm, bmat)) {
                    branchMeshes.push_back(std::move(bm));
                    branchMats.push_back(bmat);
                }
            }
            if (branchMeshes.size() >= 2) {
                CanonicalMesh acc = std::move(branchMeshes[0]);
                u32 accMat = branchMats[0];
                bool ok = true;
                for (size_t biIdx = 1; biIdx < branchMeshes.size(); ++biIdx) {
                    cad::BooleanInput bi{};
                    bi.meshA    = &acc;
                    bi.xformA   = Mat4d::identity();
                    bi.baseMatA = accMat;
                    bi.meshB    = &branchMeshes[biIdx];
                    bi.xformB   = Mat4d::identity();
                    bi.baseMatB = branchMats[biIdx];
                    bi.op       = bp->op;
                    CanonicalMesh next{};
                    if (cad::computeMeshBoolean(bi, next, jobs)) {
                        acc = std::move(next);
                        if (acc.indices.empty()) {
                            if (bp->op != cad::BooleanOp::Union) break;
                            if (biIdx + 1 < branchMeshes.size()) {
                                acc = std::move(branchMeshes[++biIdx]);
                                accMat = branchMats[biIdx];
                            }
                        }
                    } else {
                        ok = false;
                        break;
                    }
                }
                if (ok && !acc.indices.empty()) {
                    clearEntityError(id);
                    acc.name = names_[i];
                    assignGeneratedMesh(id, std::move(acc));
                } else {
                    if (!ok) setEntityError(id, "Boolean failed");
                    else clearEntityError(id);
                    clearGeneratedMesh(id);
                }
            } else {
                clearEntityError(id);
                clearGeneratedMesh(id);
            }
        } else if (kinds_[i] == EntityKind::Unite) {
            const cad::UniteParams* up = uniteParams(id);
            if (!up) continue;
            const Mat4d invGenW = Mat4d::inverseAffine(worldTransforms_[i]);
            std::vector<EvaluatedOccurrence> occs;
            for (EntityId child : childrenOf(id)) {
                collectSubtreeMeshes(child, Mat4d::identity(), EntityId::invalid(), kEntityVisible | kEntityEnabled, occs, 0, false, false, true);
            }
            std::vector<cad::UniteOperand> uOps;
            uOps.reserve(occs.size());
            for (const auto& o : occs) {
                if (o.meshIndex < meshes.size() && !meshes[o.meshIndex].indices.empty()) {
                    uOps.push_back({&meshes[o.meshIndex], Mat4d::mulAffine(invGenW, o.world), o.materialId});
                }
            }
            if (!uOps.empty()) {
                cad::UniteParams evalUp = *up;
                if (interactiveTransformActive_ && !evalUp.fast) evalUp.fast = true; // Live Fast preview during held drag!
                CanonicalMesh cm{};
                if (cad::computeMeshUnite(uOps, evalUp, cm, jobs)) {
                    clearEntityError(id);
                    cm.name = names_[i];
                    assignGeneratedMesh(id, std::move(cm));
                } else {
                    clearGeneratedMesh(id);
                }
            } else {
                clearGeneratedMesh(id);
            }
        }
    }

    // Pass 3: Live non-destructive CurvatureTag Retopology (supports MULTIPLE CurvatureTags per entity!) + per-face CurvatureMask sync
    if (!curvatureTags_.empty()) {
        for (auto& [rawId, tagList] : curvatureTags_) {
            if (tagList.empty()) continue;
            const EntityId id{rawId};
            if (!isAlive(id)) continue;
            const u32 slot = handles_.toDense(id);
            if (meshIndices_[slot] == kInvalidU32 || meshIndices_[slot] >= meshes.size()) continue;
            CanonicalMesh& m = meshes[meshIndices_[slot]];
            bool meshChanged = false;
            bool anyMasked   = false;
            bool anyUnmasked = false;
            for (auto& ct : tagList) {
                if (ct.retopology || ct.hasSourceBackup) {
                    if (ct.applyLiveRetopology(m)) {
                        localSpheres_[slot] = m.sphere;
                        meshChanged = true;
                    }
                }
                if (!ct.maskedFaces.empty()) anyMasked = true;
                else anyUnmasked = true;
            }
            const size_t triCount = m.indices.size() / 3;
            if (anyMasked && !anyUnmasked) {
                std::vector<u8> wantMask(triCount, 0u);
                for (const auto& ct : tagList) {
                    for (u32 fi : ct.maskedFaces) {
                        if (fi < triCount) wantMask[fi] = 1u;
                    }
                }
                if (m.triCurvatureMask != wantMask) {
                    m.triCurvatureMask = std::move(wantMask);
                    meshChanged = true;
                }
            } else if (!m.triCurvatureMask.empty()) {
                m.triCurvatureMask.clear();
                meshChanged = true;
            }
            if (meshChanged) {
                outRebuiltMeshIndices.push_back(meshIndices_[slot]);
                markDirtySlot(slot);
                fullGpuUploadPending_ = true;
            }
        }
    }

    // Pass 4: Drain removed QuadPatchTag source-mesh restores, then evaluate active live GPU QuadPatchTags!
    if (!pendingQuadPatchRestores_.empty()) {
        auto restores = std::move(pendingQuadPatchRestores_);
        pendingQuadPatchRestores_.clear();
        for (auto& [eid, backup] : restores) {
            if (!backup || !isAlive(eid)) continue;
            if (quadPatchTags_.find(eid.raw) != quadPatchTags_.end()) continue;
            const u32 slot = handles_.toDense(eid);
            const u32 mIdx = meshIndices_[slot];
            if (mIdx == kInvalidU32 || mIdx >= meshes.size()) continue;
            meshes[mIdx] = *backup;
            meshes[mIdx].recomputeBounds();
            localSpheres_[slot] = meshes[mIdx].sphere;
            outRebuiltMeshIndices.push_back(mIdx);
            markDirtySlot(slot);
            fullGpuUploadPending_ = true;
        }
    }

    if (!quadPatchTags_.empty()) {
        for (auto& [rawId, qt] : quadPatchTags_) {
            const EntityId id{rawId};
            if (!isAlive(id)) continue;
            const u32 slot = handles_.toDense(id);
            const u32 mIdx = meshIndices_[slot];
            if (mIdx == kInvalidU32 || mIdx >= meshes.size()) continue;
            CanonicalMesh& m = meshes[mIdx];
            if (m.positions.empty() || m.indices.size() < 3u) continue;
            qt.cells = std::clamp<u32>(qt.cells, 6u, 6000u);

            if (!qt.hasSourceBackup || !qt.sourceBackup) {
                qt.sourceBackup    = std::make_shared<CanonicalMesh>(m);
                qt.hasSourceBackup = true;
                qt.appliedCells    = 0u;
                qt.cachedBvh       = std::make_shared<cad::QuadPatchGpuBvh>();
                cad::buildQuadPatchGpuBvh(*qt.sourceBackup, *qt.cachedBvh);
            }

            if (qt.appliedCells != qt.cells || !qt.liveCage) {
                const u32 subdiv = (qt.cells <= 200u) ? 6u : (qt.cells <= 800u ? 5u : (qt.cells <= 2500u ? 4u : 3u));
                cad::QuadSplinePatchParams qp{};
                qp.targetCells    = qt.cells;
                qp.creaseAngleDeg = std::clamp(qt.sourceBackup->creaseAngleDeg, 5.0f, 175.0f);
                qp.organicMode    = true;
                qp.subdiv         = subdiv;

                auto cage = std::make_shared<SplineCageData>();
                if (cad::convertMeshToQuadSplinePatch(*qt.sourceBackup, qp, *cage, jobs, nullptr, nullptr,
                                                      quadPatchGpuFn, qt.cachedBvh.get())) {
                    SplinePatchOptions spOpts{};
                    spOpts.mode    = SplinePatchMode::Organic;
                    spOpts.subdiv  = subdiv;
                    spOpts.autoLod = false;
                    CanonicalMesh evalMesh{};
                    if (evaluateSplinePatch(*cage, spOpts, evalMesh)) {
                        applyMaterialTagsToMesh(id, evalMesh);
                        evalMesh.recomputeBounds();
                        m = std::move(evalMesh);
                        localSpheres_[slot] = m.sphere;
                        qt.liveCage     = std::move(cage);
                        qt.appliedCells = qt.cells;
                        outRebuiltMeshIndices.push_back(mIdx);
                        markDirtySlot(slot);
                        fullGpuUploadPending_ = true;
                    }
                }
            }
        }
    }

    return !outRebuiltMeshIndices.empty();
}

EntityId SceneStore::resolveSplineSource(EntityId id) const {
    if (!id.isValid() || !isAlive(id)) return EntityId::invalid();
    if (splineData(id) != nullptr) return id;
    const u32 slot = handles_.toDense(id);
    if (kinds_[slot] == EntityKind::SplinePatch) {
        for (EntityId child : childrenOf(id)) {
            if (splineData(child) != nullptr) return child;
        }
    }
    return EntityId::invalid();
}

EntityId SceneStore::resolveMorphOwner(EntityId id) const {
    if (!id.isValid() || !isAlive(id)) return EntityId::invalid();
    if (morphTag(id) != nullptr) return id;
    const EntityId p = parentOf(id);
    if (p.isValid() && isAlive(p) && kinds_[handles_.toDense(p)] == EntityKind::SplinePatch && morphTag(p) != nullptr) {
        return p;
    }
    return EntityId::invalid();
}

bool SceneStore::enterMorphEditSession(EntityId id) {
    MorphTag* mt = morphTag(id);
    if (!mt) return false;
    if (!mt->editSession.active) {
        mt->editSession.active = true;
        mt->editSession.suspendAutoEval = false;
        mt->editSession.origMode = mt->mode;
        mt->editSession.origActivePoseIndex = mt->activePoseIndex;
        mt->editSession.origWeights.clear();
        mt->editSession.origWeights.reserve(mt->poses.size());
        for (const auto& p : mt->poses) mt->editSession.origWeights.push_back(p.weight);
        const auto& tl = animation_.timeline();
        mt->editSession.origCurrentFrame = tl.currentFrame;
        mt->editSession.origStartFrame   = tl.startFrame;
        mt->editSession.origEndFrame     = tl.endFrame;
        mt->editSession.origLoop         = tl.loop;
        animation_.stopPlayback();
        animation_.timeline().startFrame   = 0.0;
        animation_.timeline().endFrame     = 100.0;
        animation_.timeline().currentFrame = 50.0;
        animation_.timeline().loop         = false;
    }
    if (!mt->poses.empty() && mt->activePoseIndex >= mt->poses.size()) mt->activePoseIndex = 0u;
    for (size_t i = 0; i < mt->poses.size(); ++i) {
        mt->poses[i].weight = (i == mt->activePoseIndex) ? 100.0 : 0.0;
    }
    mt->mode = MorphMode::Edit;
    mt->editSession.suspendAutoEval = false;
    if (mt->isSplineDomain) {
        const EntityId spSrc = resolveSplineSource(id);
        if (spSrc.isValid()) {
            if (auto* sd = splineDataMut(spSrc)) mt->evaluateSpline(sd->cage);
        }
    } else if (canonicalMeshesMut_) {
        const u32 sl = handles_.toDense(id);
        if (sl != kInvalidU32 && meshIndices_[sl] < canonicalMeshesMut_->size()) {
            mt->evaluatePolygon((*canonicalMeshesMut_)[meshIndices_[sl]]);
        }
    }
    mt->editSession.suspendAutoEval = true;
    markCadDirty();
    return true;
}

bool SceneStore::exitMorphEditSession(EntityId id) {
    MorphTag* mt = morphTag(id);
    if (!mt || !mt->editSession.active) return false;
    mt->editSession.active = false;
    mt->editSession.suspendAutoEval = false;
    mt->mode = (mt->editSession.origMode == MorphMode::Edit) ? MorphMode::Solve : mt->editSession.origMode;
    for (size_t i = 0; i < mt->poses.size() && i < mt->editSession.origWeights.size(); ++i) {
        mt->poses[i].weight = mt->editSession.origWeights[i];
    }
    auto& tl = animation_.timeline();
    tl.startFrame   = mt->editSession.origStartFrame;
    tl.endFrame     = mt->editSession.origEndFrame;
    tl.currentFrame = mt->editSession.origCurrentFrame;
    tl.loop         = mt->editSession.origLoop;
    if (animation_.hasTracks()) animation_.evaluateIntoScene(*this, tl.currentFrame);
    markCadDirty();
    return true;
}

bool SceneStore::restoreAllSplinePhysicsToRest() {
    if (physicsTags_.empty()) return false;
    bool any = false;
    for (auto& [rawId, pt] : physicsTags_) {
        const EntityId id{rawId};
        if (!isAlive(id)) continue;
        const EntityId src = resolveSplineSource(id);
        if (!src.isValid()) continue;
        if (auto* sd = splineDataMut(src)) {
            if (pt.restoreToRest(sd->cage)) any = true;
        }
    }
    if (any) ++cadGeneratorRevision_;
    return any;
}

bool SceneStore::stepSplinePhysics(f64 dtSec,
                                   std::vector<CanonicalMesh>& meshes,
                                   std::vector<u32>& outRebuiltMeshIndices,
                                   const GpuSplinePatchFn& gpuPatchFn,
                                   EntityId onlyEntity) {
    outRebuiltMeshIndices.clear();
    if (physicsTags_.empty()) return false;
    bool anyMoved = false;
    for (auto& [rawId, pt] : physicsTags_) {
        if (!pt.enabled) continue;
        const EntityId id{rawId};
        if (onlyEntity.isValid() && id != onlyEntity) continue;
        if (!isAlive(id)) continue;
        const EntityId splineOwner = resolveSplineSource(id);
        if (!splineOwner.isValid()) continue;
        if (auto* sd = splineDataMut(splineOwner)) {
            // Project bound scene-object colliders into spline-local exact Triangle-Mesh colliders (or Sphere fallback)!
            const u32 slot = handles_.toDense(splineOwner);
            const Mat4d invOwnerW = Mat4d::inverseAffine(worldTransforms_[slot]);
            const size_t staticCount = pt.colliders.size();
            pt.meshColliders.clear();
            for (const Guid128& cg : pt.colliderEntityGuids) {
                const EntityId cid = findByGuid(cg);
                if (!cid.isValid() || !isAlive(cid) || cid == id || cid == splineOwner) continue;
                const u32 cSlot = handles_.toDense(cid);
                const u32 cMeshIdx = meshIndices_[cSlot];
                if (cMeshIdx < meshes.size() && meshes[cMeshIdx].indices.size() >= 3 && meshes[cMeshIdx].indices.size() <= 48000u) {
                    const CanonicalMesh& cm = meshes[cMeshIdx];
                    const Mat4d toLocal = Mat4d::mulAffine(invOwnerW, worldTransforms_[cSlot]);
                    const bool flipW = (toLocal.determinant3x3() < 0.0);
                    PhysicsMeshCollider mc{};
                    const size_t tc = cm.indices.size() / 3;
                    mc.tris.reserve(tc);
                    for (size_t t = 0; t < tc; ++t) {
                        const Vec3f& fa = cm.positions[cm.indices[t * 3 + 0]];
                        const Vec3f& fb = cm.positions[cm.indices[t * 3 + (flipW ? 2 : 1)]];
                        const Vec3f& fc = cm.positions[cm.indices[t * 3 + (flipW ? 1 : 2)]];
                        const Vec3d a = toLocal.transformPoint({fa.x, fa.y, fa.z});
                        const Vec3d b = toLocal.transformPoint({fb.x, fb.y, fb.z});
                        const Vec3d c = toLocal.transformPoint({fc.x, fc.y, fc.z});
                        const Vec3d cr = cross(b - a, c - a);
                        const f64 l = length(cr);
                        if (l < 1e-10) continue;
                        mc.boxMin = {std::min({mc.boxMin.x, a.x, b.x, c.x}), std::min({mc.boxMin.y, a.y, b.y, c.y}), std::min({mc.boxMin.z, a.z, b.z, c.z})};
                        mc.boxMax = {std::max({mc.boxMax.x, a.x, b.x, c.x}), std::max({mc.boxMax.y, a.y, b.y, c.y}), std::max({mc.boxMax.z, a.z, b.z, c.z})};
                        mc.tris.push_back({a, b, c, cr * (1.0 / l)});
                    }
                    if (!mc.tris.empty()) {
                        pt.meshColliders.push_back(std::move(mc));
                        continue;
                    }
                }
                const auto& ls = localSpheres_[cSlot];
                const Vec3d cw = worldTransforms_[cSlot].transformPoint({ls.x, ls.y, ls.z});
                const Vec3d scl = worldTransforms_[cSlot].columnLengths();
                const f64 maxS = std::max({scl.x, scl.y, scl.z, 1e-4});
                const Vec3d ownerScl = worldTransforms_[slot].columnLengths();
                const f64 minOwnS = std::max(std::min({ownerScl.x, ownerScl.y, ownerScl.z}), 1e-4);
                PhysicsCollider col{};
                col.kind   = PhysicsCollider::Kind::Sphere;
                col.a      = invOwnerW.transformPoint(cw);
                col.radius = std::max(static_cast<f64>(ls.r) * maxS / minOwnS, 0.05);
                pt.colliders.push_back(col);
            }
            // Morph+Physics coupling (index.html:22731-22739): Solve-mode Morph provides kinematic/follow target positions
            std::vector<Vec3d> morphTargets;
            const std::vector<Vec3d>* targetsPtr = nullptr;
            const EntityId mOwner = resolveMorphOwner(id).isValid() ? resolveMorphOwner(id) : resolveMorphOwner(splineOwner);
            if (mOwner.isValid()) {
                if (const MorphTag* mt = morphTag(mOwner); mt && mt->enabled && mt->isSplineDomain && mt->mode == MorphMode::Solve && !mt->poses.empty()) {
                    SplineCageData morphedCage = sd->cage;
                    if (mt->evaluateSpline(morphedCage) && morphedCage.vertices.size() == sd->cage.vertices.size()) {
                        morphTargets.resize(morphedCage.vertices.size());
                        for (size_t vi = 0; vi < morphedCage.vertices.size(); ++vi) morphTargets[vi] = morphedCage.vertices[vi].pos;
                        targetsPtr = &morphTargets;
                    }
                }
            }
            if (pt.step(sd->cage, dtSec, targetsPtr)) anyMoved = true;
            pt.colliders.resize(staticCount);
            pt.meshColliders.clear();
        }
    }
    if (!anyMoved) return false;
    ++cadGeneratorRevision_;
    evaluateCadGenerators(meshes, outRebuiltMeshIndices, gpuPatchFn);
    return true;
}

// =============================================================================
// Generator Evaluation (Instance / Symmetry / Cloner) & Active Scene Lights
// =============================================================================

void SceneStore::collectSubtreeMeshes(EntityId root,
                                      const Mat4d& transformPrefix,
                                      EntityId ownerOverride,
                                      u8 ownerFlagsOverride,
                                      std::vector<EvaluatedOccurrence>& out,
                                      u32 depth,
                                      bool fromSymmetry,
                                      bool ignoreRootVisibility,
                                      bool requireMeshEnabled) const {
    if (depth > 8 || !isAlive(root)) return;
    const u32 slot = handles_.toDense(root);
    if (!ignoreRootVisibility && (flags_[slot] & kEntityVisible) == 0 && ownerOverride != root) return;

    const EntityKind k = kinds_[slot];
    const bool meshEnabledOk = !requireMeshEnabled || ((flags_[slot] & kEntityEnabled) != 0);
    const bool isRenderableSolid =
        (((k == EntityKind::Mesh || k == EntityKind::StockAsset) && meshEnabledOk) ||
         ((k == EntityKind::ParamSolid || k == EntityKind::Plant || k == EntityKind::SplinePatch ||
           k == EntityKind::Extrude || k == EntityKind::Lathe || k == EntityKind::Sweep ||
           k == EntityKind::Boolean || k == EntityKind::Unite || k == EntityKind::Spline) &&
          (flags_[slot] & kEntityEnabled) != 0));
    if (isRenderableSolid && meshIndices_[slot] != kInvalidU32) {
        EvaluatedOccurrence occ{};
        occ.ownerId              = ownerOverride.isValid() ? ownerOverride : root;
        occ.sourceId             = root;
        occ.symmetrySourceId     = fromSymmetry ? root : EntityId::invalid();
        occ.world                = Mat4d::mulAffine(transformPrefix, worldTransforms_[slot]);
        occ.sourceToOccurrence   = fromSymmetry ? transformPrefix : Mat4d::identity();
        occ.meshIndex            = meshIndices_[slot];
        occ.materialId           = effectiveMaterialId(root);
        occ.localSphere          = localSpheres_[slot];
        occ.colorRgba8           = colorRgba8_[slot];
        occ.roughness8           = roughness8_[slot];
        occ.metallic8            = metallic8_[slot];
        occ.matType              = matTypes_[slot];
        const u8 srcSelHover     = fromSymmetry ? static_cast<u8>(flags_[slot] & (kEntitySelected | kEntityHovered)) : 0u;
        occ.flags                = static_cast<u8>((ownerFlagsOverride & (kEntityVisible | kEntitySelected | kEntityHovered | kEntityEnabled)) | srcSelHover | kEntityVisible);
        occ.isSymmetryOccurrence = fromSymmetry;
        out.push_back(occ);
        if (k == EntityKind::Boolean || k == EntityKind::Unite) return; // Consumes operand children!
    } else if ((k == EntityKind::Instance || k == EntityKind::Symmetry || k == EntityKind::Cloner) &&
               (flags_[slot] & kEntityEnabled) != 0) {
        std::vector<EvaluatedOccurrence> nested;
        collectGeneratorOccurrencesFor(root, nested, depth + 1);
        for (auto& no : nested) {
            no.world = Mat4d::mulAffine(transformPrefix, no.world);
            if (fromSymmetry) {
                if (k == EntityKind::Symmetry && no.isSymmetryOccurrence) {
                    // Nested Symmetry: compose reflection maps and preserve authored leaf source!
                    no.sourceToOccurrence = Mat4d::mulAffine(transformPrefix, no.sourceToOccurrence);
                } else {
                    // Instance or Cloner inside Symmetry: stop at Instance/Cloner owner!
                    no.isSymmetryOccurrence = true;
                    no.symmetrySourceId     = root;
                    no.sourceToOccurrence   = transformPrefix;
                }
            } else {
                no.isSymmetryOccurrence = false;
                no.symmetrySourceId     = EntityId::invalid();
                no.sourceToOccurrence   = Mat4d::identity();
            }
            if (ownerOverride.isValid()) {
                no.ownerId = ownerOverride;
                const u8 symSel = no.isSymmetryOccurrence ? static_cast<u8>(no.flags & (kEntitySelected | kEntityHovered)) : 0u;
                no.flags   = static_cast<u8>((ownerFlagsOverride & (kEntitySelected | kEntityHovered)) | symSel | kEntityVisible | kEntityEnabled);
            }
            out.push_back(no);
        }
        return; // Nested generator already consumed its own children
    }

    for (u32 child : childSlotsOf(slot)) {
        collectSubtreeMeshes(entityIds_[child], transformPrefix, ownerOverride, ownerFlagsOverride, out, depth + 1, fromSymmetry, false, requireMeshEnabled);
    }
}

void SceneStore::collectGeneratorOccurrencesFor(EntityId genId,
                                                std::vector<EvaluatedOccurrence>& outOccurrences,
                                                u32 depth) const {
    if (depth > 8 || !isAlive(genId)) return;
    const u32 gSlot = handles_.toDense(genId);
    if ((flags_[gSlot] & kEntityVisible) == 0 || (flags_[gSlot] & kEntityEnabled) == 0) return;

    const EntityKind k = kinds_[gSlot];
    const Mat4d& genWorld = worldTransforms_[gSlot];
    const u8 ownerFlags   = flags_[gSlot];

    if (k == EntityKind::Instance) {
        const auto* ip = instanceParams(genId);
        if (!ip) return;
        // External File Instance: resolved geometry lives directly on `meshIndices_[gSlot]` keeping sourceGuid clean!
        if (!ip->externalFile.empty() && !ip->sourceGuid.isValid()) {
            if (meshIndices_[gSlot] != kInvalidU32) {
                EvaluatedOccurrence occ{};
                occ.ownerId     = genId;
                occ.sourceId    = genId;
                occ.world       = genWorld;
                occ.meshIndex   = meshIndices_[gSlot];
                occ.materialId  = effectiveMaterialId(genId);
                occ.localSphere = localSpheres_[gSlot];
                occ.colorRgba8  = colorRgba8_[gSlot];
                occ.roughness8  = roughness8_[gSlot];
                occ.metallic8   = metallic8_[gSlot];
                occ.matType     = matTypes_[gSlot];
                occ.flags       = ownerFlags;
                outOccurrences.push_back(occ);
            }
            return;
        }
        if (!ip->sourceGuid.isValid()) return;
        const EntityId src = findByGuid(ip->sourceGuid);
        if (!src.isValid() || src == genId || isAncestorOf(src, genId)) return;
        const u32 sSlot = handles_.toDense(src);
        const Mat4d srcPivotW = Mat4d::mulAffine(worldTransforms_[sSlot], localPivots_[sSlot]);
        const Mat4d prefix    = Mat4d::mulAffine(genWorld, Mat4d::inverseAffine(srcPivotW));
        const size_t beforeCount = outOccurrences.size();
        // Frame contract (AGENTS.md): Referenced root visibility is independent of Instance visibility;
        // hidden descendant groups still prune their subtree.
        collectSubtreeMeshes(src, prefix, genId, ownerFlags, outOccurrences, depth + 1, false, true);
        // Frame contract: Instance's own material overrides untagged source occurrences
        const u32 ownMat = effectiveMaterialId(genId);
        if (ownMat != kInvalidU32) {
            for (size_t oi = beforeCount; oi < outOccurrences.size(); ++oi) {
                if (outOccurrences[oi].materialId == kInvalidU32) outOccurrences[oi].materialId = ownMat;
            }
        }
        return;
    }

    if (k == EntityKind::Symmetry) {
        const auto* sp = symmetryParams(genId);
        const f64 off  = sp ? sp->offset : 0.0;
        bool useX = sp ? sp->axisX : true;
        bool useY = sp ? sp->axisY : false;
        bool useZ = sp ? sp->axisZ : false;
        if (!useX && !useY && !useZ && sp) {
            if (sp->axis == 0) useX = true;
            else if (sp->axis == 1) useY = true;
            else useZ = true;
        }
        // Build all 2^k simultaneous mirror matrices (X, Y, Z combinations -> 2/4/8 occurrences!)
        std::vector<Mat4d> symLocals{Mat4d::identity()};
        auto expandAxis = [&](u8 ax) {
            const Mat4d m = makeMirrorMatrix(ax, (sp && ax == sp->axis) ? off : 0.0);
            const size_t curN = symLocals.size();
            for (size_t i = 0; i < curN; ++i) {
                symLocals.push_back(Mat4d::mulAffine(m, symLocals[i]));
            }
        };
        if (useX) expandAxis(0);
        if (useY) expandAxis(1);
        if (useZ) expandAxis(2);

        const Mat4d invGenW = Mat4d::inverseAffine(genWorld);
        const auto kids = childSlotsOf(gSlot);
        const size_t startIdx = (sp && !sp->keepOriginal && symLocals.size() > 1) ? 1u : 0u;
        for (size_t si = startIdx; si < symLocals.size(); ++si) {
            const Mat4d mw = (si == 0)
                                 ? Mat4d::identity()
                                 : Mat4d::mulAffine(genWorld, Mat4d::mulAffine(symLocals[si], invGenW));
            for (u32 child : kids) {
                collectSubtreeMeshes(entityIds_[child], mw, genId, ownerFlags, outOccurrences, depth + 1, true);
            }
        }
        return;
    }

    if (k == EntityKind::Cloner) {
        const auto* cp = clonerParams(genId);
        if (!cp) return;
        const auto kids = childSlotsOf(gSlot);
        if (kids.empty()) return;

        // Deterministic per-copy PRNG with strict seed/index prefix stability!
        auto hashRand = [](u32 seed, u32 copyIdx, u32 ch) -> f64 {
            u32 h = (seed * 747796405u) ^ (copyIdx * 2891336453u) ^ (ch * 277803737u);
            h = ((h >> ((h >> 28u) + 4u)) ^ h) * 277803737u;
            h = (h >> 22u) ^ h;
            return (static_cast<f64>(h & 0x00FFFFFFu) / static_cast<f64>(0x00800000u)) - 1.0; // [-1, +1]
        };

        const bool hasRandom =
            (std::abs(cp->randomPos.x) > 1e-9 || std::abs(cp->randomPos.y) > 1e-9 || std::abs(cp->randomPos.z) > 1e-9 ||
             std::abs(cp->randomAngleDeg.x) > 1e-9 || std::abs(cp->randomAngleDeg.y) > 1e-9 || std::abs(cp->randomAngleDeg.z) > 1e-9 ||
             std::abs(cp->randomScale.x) > 1e-9 || std::abs(cp->randomScale.y) > 1e-9 || std::abs(cp->randomScale.z) > 1e-9);

        // Regular distributions are evaluated directly into the output instead
        // of allocating a 128-byte matrix buffer for every generated copy.
        std::vector<Mat4d> cloneLocals;
        u32 cloneCount = 0;
        u32 gridX = 1, gridY = 1, gridZ = 1;
        f64 radialStart = 0.0, radialSpan = 0.0, radialDenom = 1.0;
        bool surfaceLocals = false;
        if (cp->mode == ClonerMode::Grid) {
            gridX = std::clamp(cp->countX, 1u, 256u);
            gridY = std::clamp(cp->countY, 1u, 64u);
            gridZ = std::clamp(cp->countZ, 1u, 256u);
            cloneCount = static_cast<u32>(std::min<u64>(static_cast<u64>(gridX) * gridY * gridZ, 100000ull));
        } else if (cp->mode == ClonerMode::Linear) {
            cloneCount = std::clamp(cp->countX, 1u, 4096u);
        } else if (cp->mode == ClonerMode::Surface && cp->targetGuid.isValid()) {
            surfaceLocals = true;
            // Supports Spline/ParamSpline (step/offset/align) AND Mesh/Generator/Group targets!
            const EntityId targetId = findByGuid(cp->targetGuid);
            if (targetId.isValid() && targetId != genId && !isAncestorOf(genId, targetId)) {
                const Mat4d invGenW = Mat4d::inverseAffine(genWorld);
                const u32 tSlot = handles_.toDense(targetId);
                const EntityKind tKind = kinds_[tSlot];
                if (tKind == EntityKind::Spline || tKind == EntityKind::ParamSpline) {
                    const SplineNodeData* tsd = splineData(targetId);
                    if (tsd && !tsd->cage.vertices.empty()) {
                        std::vector<spline_edit::SampledPolyline> pls;
                        spline_edit::extractOrderedPolylines(tsd->cage, 24u, pls);
                        const Mat4d toGen = Mat4d::mulAffine(invGenW, worldTransforms_[tSlot]);
                        const f64 step = std::max(cp->splineStep, 1e-6);
                        const f64 offset = cp->splineOffset;
                        const u32 maxClones = 50000u;
                        for (const auto& pl : pls) {
                            if (pl.points.size() < 2u || cloneLocals.size() >= maxClones) continue;
                            std::vector<Vec3d> pts;
                            pts.reserve(pl.points.size());
                            for (const auto& lp : pl.points) {
                                const Vec3d gp = toGen.transformPoint(lp);
                                if (pts.empty() || length(gp - pts.back()) > 1e-10) pts.push_back(gp);
                            }
                            if (pts.size() < 2u) continue;
                            if (pl.closed && length(pts.front() - pts.back()) > 1e-10) pts.push_back(pts.front());
                            std::vector<f64> cum(pts.size(), 0.0);
                            for (size_t i = 1; i < pts.size(); ++i) cum[i] = cum[i - 1] + length(pts[i] - pts[i - 1]);
                            const f64 totalLen = cum.back();
                            if (!(totalLen > 1e-12)) continue;
                            const size_t approxCount = std::min<size_t>(maxClones - cloneLocals.size(),
                                                                        static_cast<size_t>(std::floor(totalLen / step)) + 2u);
                            auto evalAtDist = [&](f64 d, Vec3d& outPos, Vec3d& outTan) {
                                size_t lo = 1, hi = pts.size() - 1;
                                while (lo < hi) {
                                    const size_t mid = lo + (hi - lo) / 2;
                                    if (cum[mid] < d) lo = mid + 1;
                                    else hi = mid;
                                }
                                const f64 segL = std::max(cum[lo] - cum[lo - 1], 1e-12);
                                const f64 frac = std::clamp((d - cum[lo - 1]) / segL, 0.0, 1.0);
                                outPos = pts[lo - 1] + (pts[lo] - pts[lo - 1]) * frac;
                                outTan = pts[lo] - pts[lo - 1];
                            };
                            auto pushSplineFrame = [&](const Vec3d& p, const Vec3d& dir) {
                                if (!cp->splineAlignTangent) {
                                    cloneLocals.push_back(Mat4d::translation(p));
                                    return;
                                }
                                const f64 dl = length(dir);
                                if (dl < 1e-10) {
                                    cloneLocals.push_back(Mat4d::translation(p));
                                    return;
                                }
                                const Vec3d axX = dir * (1.0 / dl);
                                const Vec3d refUp = (std::abs(axX.y) < 0.95) ? Vec3d{0.0, 1.0, 0.0} : Vec3d{0.0, 0.0, 1.0};
                                const Vec3d axZ = normalize(cross(axX, refUp));
                                const Vec3d axY = cross(axZ, axX);
                                Mat4d m = Mat4d::identity();
                                m.m[0] = axX.x; m.m[1] = axX.y; m.m[2]  = axX.z;
                                m.m[4] = axY.x; m.m[5] = axY.y; m.m[6]  = axY.z;
                                m.m[8] = axZ.x; m.m[9] = axZ.y; m.m[10] = axZ.z;
                                m.m[12] = p.x;  m.m[13] = p.y;  m.m[14] = p.z;
                                cloneLocals.push_back(m);
                            };
                            if (pl.closed) {
                                const size_t cnt = std::min<size_t>(maxClones - cloneLocals.size(),
                                                                    std::max<size_t>(1u, static_cast<size_t>(std::floor(totalLen / step))));
                                for (size_t si = 0; si < cnt; ++si) {
                                    f64 d = std::fmod(static_cast<f64>(si) * step + offset, totalLen);
                                    if (d < 0.0) d += totalLen;
                                    Vec3d p{}, t{};
                                    evalAtDist(d, p, t);
                                    pushSplineFrame(p, t);
                                }
                            } else {
                                const i64 firstIdx = static_cast<i64>(std::ceil((-offset - 1e-12) / step));
                                for (size_t si = 0; si < approxCount; ++si) {
                                    const f64 d = static_cast<f64>(firstIdx + static_cast<i64>(si)) * step + offset;
                                    if (d < 0.0) continue;
                                    if (d > totalLen + 1e-9) break;
                                    Vec3d p{}, t{};
                                    evalAtDist(std::clamp(d, 0.0, totalLen), p, t);
                                    pushSplineFrame(p, t);
                                }
                            }
                        }
                    }
                } else if (!surfaceClonerMeshes_.empty()) {
                struct TargetMeshRef { u32 meshIdx; Mat4d toGen; };
                std::vector<TargetMeshRef> targetRefs;
                if (meshIndices_[tSlot] < surfaceClonerMeshes_.size() && surfaceClonerMeshes_[meshIndices_[tSlot]].indices.size() >= 3) {
                    targetRefs.push_back({meshIndices_[tSlot], Mat4d::mulAffine(invGenW, worldTransforms_[tSlot])});
                } else {
                    std::vector<EvaluatedOccurrence> tgtOccs;
                    collectSubtreeMeshes(targetId, Mat4d::identity(), targetId, flags_[tSlot], tgtOccs, depth + 1, false);
                    for (const auto& o : tgtOccs) {
                        if (o.meshIndex < surfaceClonerMeshes_.size() && surfaceClonerMeshes_[o.meshIndex].indices.size() >= 3) {
                            targetRefs.push_back({o.meshIndex, Mat4d::mulAffine(invGenW, o.world)});
                        }
                    }
                }

                auto frameFromPosNormal = [](Vec3d p, Vec3d up) -> Mat4d {
                    if (length(up) < 1e-6) up = {0.0, 1.0, 0.0};
                    else up = normalize(up);
                    Vec3d axX = normalize(std::abs(up.x) < 0.8 ? cross({1.0, 0.0, 0.0}, up) : cross({0.0, 0.0, 1.0}, up));
                    Vec3d axZ = cross(axX, up);
                    Mat4d m = Mat4d::identity();
                    m.m[0] = axX.x; m.m[1] = axX.y; m.m[2]  = axX.z;
                    m.m[4] = up.x;  m.m[5] = up.y;  m.m[6]  = up.z;
                    m.m[8] = axZ.x; m.m[9] = axZ.y; m.m[10] = axZ.z;
                    m.m[12] = p.x;  m.m[13] = p.y;  m.m[14] = p.z;
                    return m;
                };

                if (!targetRefs.empty()) {
                    const u32 maxClones = std::clamp(cp->effectiveRadialOrObjectCount(), 1u, 50000u);
                    if (cp->surfaceDistribution == 1u) {
                        // Vertex mode: unique vertices across target meshes (inverse-transpose normal transform for shear/scale!)
                        std::unordered_set<u64> seenV;
                        for (const auto& tr : targetRefs) {
                            const CanonicalMesh& tm = surfaceClonerMeshes_[tr.meshIdx];
                            const Mat4d invToGen = Mat4d::inverseAffine(tr.toGen);
                            for (size_t vi = 0; vi < tm.positions.size() && cloneLocals.size() < maxClones; ++vi) {
                                const Vec3d p = tr.toGen.transformPoint({tm.positions[vi].x, tm.positions[vi].y, tm.positions[vi].z});
                                const u64 vk = (static_cast<u64>(static_cast<i64>(std::llround(p.x * 1e4)) & 0x1FFFFF) |
                                               (static_cast<u64>(static_cast<i64>(std::llround(p.y * 1e4)) & 0x1FFFFF) << 21) |
                                               (static_cast<u64>(static_cast<i64>(std::llround(p.z * 1e4)) & 0x1FFFFF) << 42));
                                if (!seenV.insert(vk).second) continue;
                                Vec3d n{0.0, 1.0, 0.0};
                                if (vi < tm.normals.size()) {
                                    const Vec3d ln{tm.normals[vi].x, tm.normals[vi].y, tm.normals[vi].z};
                                    // Cofactor / inverse-transpose M^{-T} preserves dot(M*p, M^{-T}*n) = dot(p, n) even for det(M) < 0!
                                    n = {
                                        invToGen.m[0] * ln.x + invToGen.m[1] * ln.y + invToGen.m[2]  * ln.z,
                                        invToGen.m[4] * ln.x + invToGen.m[5] * ln.y + invToGen.m[6]  * ln.z,
                                        invToGen.m[8] * ln.x + invToGen.m[9] * ln.y + invToGen.m[10] * ln.z,
                                    };
                                }
                                cloneLocals.push_back(frameFromPosNormal(p, n));
                            }
                        }
                    } else if (cp->surfaceDistribution == 2u) {
                        // Edge midpoint mode
                        std::unordered_set<u64> seenE;
                        for (const auto& tr : targetRefs) {
                            const CanonicalMesh& tm = surfaceClonerMeshes_[tr.meshIdx];
                            const f64 nSign = (tr.toGen.determinant3x3() < 0.0) ? -1.0 : 1.0;
                            const size_t tc = tm.indices.size() / 3;
                            for (size_t t = 0; t < tc && cloneLocals.size() < maxClones; ++t) {
                                const u32 idx[3] = {tm.indices[t * 3 + 0], tm.indices[t * 3 + 1], tm.indices[t * 3 + 2]};
                                const Vec3d pts[3] = {
                                    tr.toGen.transformPoint({tm.positions[idx[0]].x, tm.positions[idx[0]].y, tm.positions[idx[0]].z}),
                                    tr.toGen.transformPoint({tm.positions[idx[1]].x, tm.positions[idx[1]].y, tm.positions[idx[1]].z}),
                                    tr.toGen.transformPoint({tm.positions[idx[2]].x, tm.positions[idx[2]].y, tm.positions[idx[2]].z}),
                                };
                                const Vec3d fn = cross(pts[1] - pts[0], pts[2] - pts[0]) * nSign;
                                for (int e = 0; e < 3 && cloneLocals.size() < maxClones; ++e) {
                                    const Vec3d mid = (pts[e] + pts[(e + 1) % 3]) * 0.5;
                                    const u64 ek = (static_cast<u64>(static_cast<i64>(std::llround(mid.x * 1e4)) & 0x1FFFFF) |
                                                   (static_cast<u64>(static_cast<i64>(std::llround(mid.y * 1e4)) & 0x1FFFFF) << 21) |
                                                   (static_cast<u64>(static_cast<i64>(std::llround(mid.z * 1e4)) & 0x1FFFFF) << 42));
                                    if (!seenE.insert(ek).second) continue;
                                    cloneLocals.push_back(frameFromPosNormal(mid, fn));
                                }
                            }
                        }
                    } else {
                        // Surface (Area-Weighted) or Poisson Blue-Noise Disk sampling across all target meshes!
                        struct TriSampleRec { Vec3d a, b, c, up; f64 cdf; };
                        std::vector<TriSampleRec> tris;
                        f64 totalArea = 0.0;
                        for (const auto& tr : targetRefs) {
                            const CanonicalMesh& tm = surfaceClonerMeshes_[tr.meshIdx];
                            const f64 nSign = (tr.toGen.determinant3x3() < 0.0) ? -1.0 : 1.0;
                            const size_t tc = tm.indices.size() / 3;
                            tris.reserve(tris.size() + tc);
                            for (size_t t = 0; t < tc; ++t) {
                                const Vec3d a = tr.toGen.transformPoint({tm.positions[tm.indices[t * 3 + 0]].x, tm.positions[tm.indices[t * 3 + 0]].y, tm.positions[tm.indices[t * 3 + 0]].z});
                                const Vec3d b = tr.toGen.transformPoint({tm.positions[tm.indices[t * 3 + 1]].x, tm.positions[tm.indices[t * 3 + 1]].y, tm.positions[tm.indices[t * 3 + 1]].z});
                                const Vec3d c = tr.toGen.transformPoint({tm.positions[tm.indices[t * 3 + 2]].x, tm.positions[tm.indices[t * 3 + 2]].y, tm.positions[tm.indices[t * 3 + 2]].z});
                                const Vec3d cr = cross(b - a, c - a) * nSign;
                                const f64 area = 0.5 * length(cr);
                                if (area < 1e-12) continue;
                                totalArea += area;
                                tris.push_back({a, b, c, cr * (0.5 / area), totalArea});
                            }
                        }
                        if (totalArea > 1e-12 && !tris.empty()) {
                            const bool isPoisson = (cp->surfaceDistribution == 3u);
                            const f64 minDist = isPoisson
                                                    ? (cp->poissonRadius > 1e-5 ? cp->poissonRadius : std::sqrt(totalArea / std::max<f64>(2.0 * maxClones, 1.0)))
                                                    : 0.0;
                            const f64 minDistSq = minDist * minDist;
                            const u32 maxTrials = isPoisson ? std::min<u32>(maxClones * 12u, 200000u) : maxClones;
                            std::vector<Vec3d> acceptedPts;
                            if (isPoisson) acceptedPts.reserve(maxClones);
                            cloneLocals.reserve(maxClones);
                            for (u32 trial = 0; trial < maxTrials && cloneLocals.size() < maxClones; ++trial) {
                                const f64 r0 = (hashRand(cp->seed, trial, 10u) + 1.0) * 0.5 * totalArea;
                                auto it = std::lower_bound(tris.begin(), tris.end(), r0,
                                                           [](const TriSampleRec& rec, f64 v) { return rec.cdf < v; });
                                const size_t ti = (it == tris.end()) ? (tris.size() - 1u) : static_cast<size_t>(it - tris.begin());
                                const f64 u1 = std::sqrt(std::clamp((hashRand(cp->seed, trial, 11u) + 1.0) * 0.5, 0.0, 1.0));
                                const f64 u2 = std::clamp((hashRand(cp->seed, trial, 12u) + 1.0) * 0.5, 0.0, 1.0);
                                const f64 w0 = 1.0 - u1, w1 = u1 * (1.0 - u2), w2 = u1 * u2;
                                const Vec3d p = tris[ti].a * w0 + tris[ti].b * w1 + tris[ti].c * w2;
                                if (isPoisson) {
                                    bool tooClose = false;
                                    for (const Vec3d& ap : acceptedPts) {
                                        const Vec3d dd = p - ap;
                                        if (dot(dd, dd) < minDistSq) { tooClose = true; break; }
                                    }
                                    if (tooClose) continue;
                                    acceptedPts.push_back(p);
                                }
                                cloneLocals.push_back(frameFromPosNormal(p, tris[ti].up));
                            }
                        }
                    }
                }
                }
            }
        } else { // Radial
            cloneCount = std::clamp(cp->effectiveRadialOrObjectCount(), 1u, 4096u);
            radialStart = cp->startAngleDeg * (kPiD / 180.0);
            radialSpan = cp->endAngleDeg * (kPiD / 180.0) - radialStart;
            const bool fullCircle = std::abs(std::abs(radialSpan) - 2.0 * kPiD) < 1e-4;
            radialDenom = cloneCount > 1u ? static_cast<f64>(fullCircle ? cloneCount : cloneCount - 1u) : 1.0;
        }
        if (surfaceLocals) cloneCount = static_cast<u32>(cloneLocals.size());

        // Apply deterministic Random PSR about copy pivots & alternate across top-level child source families
        for (u32 i = 0; i < cloneCount; ++i) {
            Mat4d localM;
            if (cp->mode == ClonerMode::Grid) {
                const u32 x = i % gridX;
                const u32 z = (i / gridX) % gridZ;
                const u32 y = i / (gridX * gridZ);
                localM = Mat4d::translation({
                    (static_cast<f64>(x) - 0.5 * static_cast<f64>(gridX - 1u)) * cp->spacing.x,
                    (static_cast<f64>(y) - 0.5 * static_cast<f64>(gridY - 1u)) * cp->spacing.y,
                    (static_cast<f64>(z) - 0.5 * static_cast<f64>(gridZ - 1u)) * cp->spacing.z
                });
            } else if (cp->mode == ClonerMode::Linear) {
                localM = Mat4d::translation(cp->spacing * static_cast<f64>(i));
            } else if (surfaceLocals) {
                localM = cloneLocals[i];
            } else {
                const f64 ang = radialStart + radialSpan * (static_cast<f64>(i) / radialDenom);
                localM = Mat4d::translation({cp->radius * std::cos(ang), 0.0, cp->radius * std::sin(ang)});
                if (cp->alignToCircle) localM = Mat4d::mulAffine(localM, Mat4d::rotationY(-ang));
            }
            if (hasRandom) {
                const u32 idx = static_cast<u32>(i);
                const Vec3d dp{
                    hashRand(cp->seed, idx, 0u) * cp->randomPos.x,
                    hashRand(cp->seed, idx, 1u) * cp->randomPos.y,
                    hashRand(cp->seed, idx, 2u) * cp->randomPos.z
                };
                const Vec3d dr{
                    hashRand(cp->seed, idx, 3u) * cp->randomAngleDeg.x * (kPiD / 180.0),
                    hashRand(cp->seed, idx, 4u) * cp->randomAngleDeg.y * (kPiD / 180.0),
                    hashRand(cp->seed, idx, 5u) * cp->randomAngleDeg.z * (kPiD / 180.0)
                };
                const f64 rs0 = hashRand(cp->seed, idx, 6u);
                const Vec3d ds = cp->uniformScale
                                     ? Vec3d{std::max(0.05, 1.0 + rs0 * cp->randomScale.x * 0.01),
                                             std::max(0.05, 1.0 + rs0 * cp->randomScale.x * 0.01),
                                             std::max(0.05, 1.0 + rs0 * cp->randomScale.x * 0.01)}
                                     : Vec3d{std::max(0.05, 1.0 + rs0 * cp->randomScale.x * 0.01),
                                             std::max(0.05, 1.0 + hashRand(cp->seed, idx, 7u) * cp->randomScale.y * 0.01),
                                             std::max(0.05, 1.0 + hashRand(cp->seed, idx, 8u) * cp->randomScale.z * 0.01)};
                localM = Mat4d::mulAffine(localM, Mat4d::trs(dp, dr, ds));
            }
            const u32 sSlot = kids[i % kids.size()];
            const EntityId src = entityIds_[sSlot];
            const Mat4d srcPivotW = Mat4d::mulAffine(worldTransforms_[sSlot], localPivots_[sSlot]);
            const Mat4d cloneWorld = Mat4d::mulAffine(genWorld, localM);
            const Mat4d prefix = Mat4d::mulAffine(cloneWorld, Mat4d::inverseAffine(srcPivotW));
            collectSubtreeMeshes(src, prefix, genId, ownerFlags, outOccurrences, depth + 1);
        }
    }
}

void SceneStore::collectEvaluatedOccurrences(std::vector<EvaluatedOccurrence>& outOccurrences,
                                             bool includeSuppressedSelectedSources) const {
    outOccurrences.clear();
    const u32 n = count();
    if (n == 0) return;

    // Identify entities consumed by an active visible Symmetry, Cloner, Boolean, or Unite ancestor
    std::vector<u8> consumed(n, 0);
    if (hasActiveGenerators()) {
        for (u32 i = 0; i < n; ++i) {
            const EntityKind k = kinds_[i];
            if (k != EntityKind::Symmetry && k != EntityKind::Cloner &&
                k != EntityKind::Boolean && k != EntityKind::Unite) continue;
            if ((flags_[i] & (kEntityVisible | kEntityEnabled)) != (kEntityVisible | kEntityEnabled)) continue;
            // Empty / failed / incomplete Boolean or Unite must REVEAL its operands (canonical HTML contract)!
            if ((k == EntityKind::Boolean || k == EntityKind::Unite) && meshIndices_[i] == kInvalidU32) continue;
            for (EntityId c : childrenOf(entityIds_[i])) {
                for (EntityId desc : subtreeOf(c)) {
                    consumed[handles_.toDense(desc)] = 1;
                }
            }
        }
    }

    for (u32 i = 0; i < n; ++i) {
        if (!isSlotVisibleEffective(i)) continue;
        const EntityKind k = kinds_[i];

        const bool isSolidGen =
            (k == EntityKind::ParamSolid || k == EntityKind::Plant || k == EntityKind::SplinePatch ||
             k == EntityKind::Extrude || k == EntityKind::Lathe || k == EntityKind::Sweep ||
             k == EntityKind::Boolean || k == EntityKind::Unite || k == EntityKind::Spline);
        if ((k == EntityKind::Mesh || k == EntityKind::StockAsset || (isSolidGen && (flags_[i] & kEntityEnabled) != 0)) &&
            meshIndices_[i] != kInvalidU32) {
            if (consumed[i] && !(includeSuppressedSelectedSources && (flags_[i] & kEntitySelected))) {
                continue;
            }
            EvaluatedOccurrence occ{};
            occ.ownerId     = entityIds_[i];
            occ.sourceId    = entityIds_[i];
            occ.world       = worldTransforms_[i];
            occ.meshIndex   = meshIndices_[i];
            occ.materialId  = effectiveMaterialId(entityIds_[i]);
            occ.localSphere = localSpheres_[i];
            occ.colorRgba8  = colorRgba8_[i];
            occ.roughness8  = roughness8_[i];
            occ.metallic8   = metallic8_[i];
            occ.matType     = matTypes_[i];
            occ.flags       = flags_[i];
            outOccurrences.push_back(occ);
        } else if ((k == EntityKind::Instance || k == EntityKind::Symmetry || k == EntityKind::Cloner) &&
                   (flags_[i] & kEntityEnabled) != 0 && !consumed[i]) {
            collectGeneratorOccurrencesFor(entityIds_[i], outOccurrences, 0);
        }
    }
}

void SceneStore::collectGpuLights(std::vector<GpuSceneLight>& outLights) const {
    outLights.clear();
    if (lightParams_.empty()) return;
    outLights.reserve(std::min<size_t>(lightParams_.size(), 16u));

    for (const auto& [rawId, lp] : lightParams_) {
        const EntityId id{rawId};
        if (!isAlive(id)) continue;
        const u32 slot = handles_.toDense(id);
        // Frame contract (OP-14.01): Sunlight illumination is gated ONLY on Green Enable
        // (and ancestor enable), NEVER on viewport visibility (hiding the 3D sun helper keeps light ON!).
        if (!isSlotEnabledEffective(slot)) continue;

        const Mat4d& w = worldTransforms_[slot];
        GpuSceneLight gl{};
        if (lp.kind == LightKind::Directional) {
            // Frame contract: Infinite/Directional light emits along local +X, so direction TOWARD light (L) is -localX!
            Vec3d dir = normalize(w.transformVector({-1.0, 0.0, 0.0}));
            gl.posOrDirGpuOrigin = {static_cast<f32>(dir.x), static_cast<f32>(dir.y), static_cast<f32>(dir.z), 0.0f};
        } else {
            const Vec3d p = w.translationVec() - gpuOrigin_;
            gl.posOrDirGpuOrigin = {static_cast<f32>(p.x), static_cast<f32>(p.y), static_cast<f32>(p.z), 1.0f};
        }
        gl.colorAndIntensity = {lp.color.x, lp.color.y, lp.color.z, std::max(lp.intensity, 0.0f)};
        gl.params            = {std::max(lp.radius, 0.01f), 1.0f, 0.0f, 0.0f};
        outLights.push_back(gl);
    }
}

// =============================================================================
// Floating Origin Rebasing & GPU Instance Packing (500k Zero-Overhead Fast Path!)
// =============================================================================

void SceneStore::packGpuSlot(u32 slot, GpuInstanceData& dst) const {
    const Mat4d& w = worldTransforms_[slot];
    dst.localToGpuOrigin = Float3x4::fromWorldCameraRelative(w, gpuOrigin_);

    const BoundingSphere4f ls = localSpheres_[slot];
    const Vec3d wc = w.transformPoint({ls.x, ls.y, ls.z});
    const f32 wr = static_cast<f32>(static_cast<f64>(ls.r) * w.maxAxisScale());
    dst.sphereGpuOrigin = {
        static_cast<f32>(wc.x - gpuOrigin_.x),
        static_cast<f32>(wc.y - gpuOrigin_.y),
        static_cast<f32>(wc.z - gpuOrigin_.z),
        wr
    };

    dst.meshIndex  = meshIndices_[slot];
    dst.colorRgba8 = colorRgba8_[slot];

    u8 effFlags = isSlotVisibleEffective(slot)
                      ? flags_[slot]
                      : static_cast<u8>(flags_[slot] & ~kEntityVisible);
    if (!curvatureTags_.empty()) {
        if (const CurvatureTag* ct = curvatureTag(entityIds_[slot])) {
            effFlags |= (ct->mode == CurvatureMode::Gaussian) ? kEntityCurvatureGaussian : kEntityCurvatureBend;
        }
    }
    const u32 matId = effectiveMaterialId(entityIds_[slot]);
    if (matId != kInvalidU32 && matId < materials_.size()) {
        dst.flagsAndMaterial =
            static_cast<u32>(effFlags | kEntityUseMaterialId) |
            ((matId & 0xFFFFFFu) << 8u);
    } else {
        dst.flagsAndMaterial =
            static_cast<u32>(effFlags & ~kEntityUseMaterialId) |
            (static_cast<u32>(roughness8_[slot]) << 8) |
            (static_cast<u32>(metallic8_[slot]) << 16) |
            (static_cast<u32>(matTypes_[slot]) << 24);
    }
    dst.entityRaw = entityIds_[slot].raw;
}

void SceneStore::packOccurrence(const EvaluatedOccurrence& occ, GpuInstanceData& dst) const {
    const Mat4d& w = occ.world;
    dst.localToGpuOrigin = Float3x4::fromWorldCameraRelative(w, gpuOrigin_);

    const BoundingSphere4f ls = occ.localSphere;
    const Vec3d wc = w.transformPoint({ls.x, ls.y, ls.z});
    const f32 wr = static_cast<f32>(static_cast<f64>(ls.r) * w.maxAxisScale());
    dst.sphereGpuOrigin = {
        static_cast<f32>(wc.x - gpuOrigin_.x),
        static_cast<f32>(wc.y - gpuOrigin_.y),
        static_cast<f32>(wc.z - gpuOrigin_.z),
        wr
    };

    dst.meshIndex  = occ.meshIndex;
    dst.colorRgba8 = occ.colorRgba8;

    u8 occFlags = occ.flags;
    if (!curvatureTags_.empty()) {
        const CurvatureTag* ct = curvatureTag(occ.sourceId);
        if (!ct) ct = curvatureTag(occ.ownerId);
        if (ct) {
            occFlags |= (ct->mode == CurvatureMode::Gaussian) ? kEntityCurvatureGaussian : kEntityCurvatureBend;
        }
    }
    const u32 matId = occ.materialId;
    if (matId != kInvalidU32 && matId < materials_.size()) {
        dst.flagsAndMaterial =
            static_cast<u32>(occFlags | kEntityUseMaterialId) |
            ((matId & 0xFFFFFFu) << 8u);
    } else {
        dst.flagsAndMaterial =
            static_cast<u32>(occFlags & ~kEntityUseMaterialId) |
            (static_cast<u32>(occ.roughness8) << 8) |
            (static_cast<u32>(occ.metallic8) << 16) |
            (static_cast<u32>(occ.matType) << 24);
    }
    dst.entityRaw = occ.ownerId.raw;
}

bool SceneStore::syncGpuInstances(Vec3d cameraWorldPos,
                                  JobSystem& jobs,
                                  std::vector<GpuInstanceData>& outGpuInstances,
                                  std::vector<u32>& outDirtySlots) {
    outDirtySlots.clear();
    const u32 n = count();

    const Vec3d dist = cameraWorldPos - gpuOrigin_;
    if (dot(dist, dist) > kRebaseRadius * kRebaseRadius) {
        gpuOrigin_ = cameraWorldPos;
        fullGpuUploadPending_ = true;
    }

    // Fast path for plain 500k scenes with zero active generators (0 extra allocations, 0 overhead!)
    if (!hasActiveGenerators()) {
        if (!lastEvaluatedOccurrences_.empty()) lastEvaluatedOccurrences_.clear();
        if (outGpuInstances.size() != n) {
            outGpuInstances.resize(n);
            fullGpuUploadPending_ = true;
        }

        if (fullGpuUploadPending_) {
            jobs.parallelFor(n, 4096, [&](u32 a, u32 b) {
                for (u32 i = a; i < b; ++i) {
                    packGpuSlot(i, outGpuInstances[i]);
                    dirtyGpu_[i] = 0;
                }
            });
            dirtyGpuList_.clear();
            fullGpuUploadPending_ = false;
            return true;
        }

        if (!dirtyGpuList_.empty()) {
            for (u32 slot : dirtyGpuList_) {
                if (slot < n) {
                    packGpuSlot(slot, outGpuInstances[slot]);
                    dirtyGpu_[slot] = 0;
                    outDirtySlots.push_back(slot);
                }
            }
            dirtyGpuList_.clear();
        }
        return false;
    }

    // Generator-aware path: emit primary slots + evaluated generator occurrences
    if (!fullGpuUploadPending_ && dirtyGpuList_.empty() && !outGpuInstances.empty()) {
        return false;
    }

    collectEvaluatedOccurrences(lastEvaluatedOccurrences_, true);
    outGpuInstances.resize(lastEvaluatedOccurrences_.size());
    for (size_t i = 0; i < lastEvaluatedOccurrences_.size(); ++i) {
        packOccurrence(lastEvaluatedOccurrences_[i], outGpuInstances[i]);
    }
    for (u32 i = 0; i < n; ++i) dirtyGpu_[i] = 0;
    dirtyGpuList_.clear();
    fullGpuUploadPending_ = false;
    return true;
}

EntityId SceneStore::resolvePickedOccurrence(u32 instanceIdx,
                                             EntityId fallbackEntity,
                                             ActiveSymmetryOccurrence* outSymOcc) const {
    if (outSymOcc) *outSymOcc = {};
    if (hasActiveGenerators() && instanceIdx < lastEvaluatedOccurrences_.size()) {
        const auto& occ = lastEvaluatedOccurrences_[instanceIdx];
        if (occ.isSymmetryOccurrence && occ.symmetrySourceId.isValid() && isAlive(occ.symmetrySourceId)) {
            if (outSymOcc) {
                outSymOcc->sourceId    = occ.symmetrySourceId;
                outSymOcc->ownerId     = occ.ownerId;
                outSymOcc->sourceToOcc = occ.sourceToOccurrence;
                outSymOcc->active      = true;
            }
            return occ.symmetrySourceId;
        }
        if (occ.ownerId.isValid() && isAlive(occ.ownerId)) {
            return occ.ownerId;
        }
    }
    return fallbackEntity;
}

namespace {

struct FormulaParser {
    std::string_view src;
    size_t           pos = 0;
    const std::unordered_map<std::string, f64>& vars;
    bool             ok  = true;

    void skipWs() {
        while (pos < src.size() && std::isspace(static_cast<unsigned char>(src[pos]))) ++pos;
    }
    bool match(char c) {
        skipWs();
        if (pos < src.size() && src[pos] == c) { ++pos; return true; }
        return false;
    }
    f64 parseExpr(int depth = 0) {
        if (depth > 32) { ok = false; return 0.0; }
        f64 v = parseTerm(depth + 1);
        while (ok) {
            if (match('+'))      v += parseTerm(depth + 1);
            else if (match('-')) v -= parseTerm(depth + 1);
            else break;
        }
        return v;
    }
    f64 parseTerm(int depth) {
        f64 v = parsePow(depth + 1);
        while (ok) {
            if (match('*')) v *= parsePow(depth + 1);
            else if (match('/')) {
                const f64 d = parsePow(depth + 1);
                if (std::abs(d) < 1e-15) { ok = false; return 0.0; }
                v /= d;
            } else break;
        }
        return v;
    }
    f64 parsePow(int depth) {
        f64 v = parseUnary(depth + 1);
        if (ok && match('^')) {
            const f64 e = parsePow(depth + 1);
            v = std::pow(v, e);
        }
        return v;
    }
    f64 parseUnary(int depth) {
        if (match('+')) return parseUnary(depth + 1);
        if (match('-')) return -parseUnary(depth + 1);
        return parsePrimary(depth + 1);
    }
    f64 parsePrimary(int depth) {
        skipWs();
        if (pos >= src.size()) { ok = false; return 0.0; }
        if (match('(')) {
            const f64 v = parseExpr(depth + 1);
            if (!match(')')) ok = false;
            return v;
        }
        if (std::isdigit(static_cast<unsigned char>(src[pos])) || src[pos] == '.') {
            const size_t st = pos;
            while (pos < src.size() && (std::isdigit(static_cast<unsigned char>(src[pos])) || src[pos] == '.')) ++pos;
            if (pos < src.size() && (src[pos] == 'e' || src[pos] == 'E')) {
                ++pos;
                if (pos < src.size() && (src[pos] == '+' || src[pos] == '-')) ++pos;
                while (pos < src.size() && std::isdigit(static_cast<unsigned char>(src[pos]))) ++pos;
            }
            const std::string tok(src.substr(st, pos - st));
            char* ep = nullptr;
            const f64 v = std::strtod(tok.c_str(), &ep);
            if (!ep || ep == tok.c_str() || !std::isfinite(v)) { ok = false; return 0.0; }
            return v;
        }
        if (std::isalpha(static_cast<unsigned char>(src[pos])) || src[pos] == '_') {
            const size_t st = pos;
            while (pos < src.size() && (std::isalnum(static_cast<unsigned char>(src[pos])) || src[pos] == '_' || src[pos] == '.')) ++pos;
            const std::string ident(src.substr(st, pos - st));
            if (match('(')) {
                std::vector<f64> args;
                if (!match(')')) {
                    for (;;) {
                        args.push_back(parseExpr(depth + 1));
                        if (!ok) return 0.0;
                        if (match(',')) continue;
                        if (match(')')) break;
                        ok = false;
                        return 0.0;
                    }
                }
                if (ident == "sin"   && args.size() == 1) return std::sin(args[0]);
                if (ident == "cos"   && args.size() == 1) return std::cos(args[0]);
                if (ident == "tan"   && args.size() == 1) return std::tan(args[0]);
                if (ident == "abs"   && args.size() == 1) return std::abs(args[0]);
                if (ident == "sqrt"  && args.size() == 1 && args[0] >= 0.0) return std::sqrt(args[0]);
                if (ident == "floor" && args.size() == 1) return std::floor(args[0]);
                if (ident == "ceil"  && args.size() == 1) return std::ceil(args[0]);
                if (ident == "min"   && args.size() == 2) return std::min(args[0], args[1]);
                if (ident == "max"   && args.size() == 2) return std::max(args[0], args[1]);
                if (ident == "clamp" && args.size() == 3) return std::clamp(args[0], std::min(args[1], args[2]), std::max(args[1], args[2]));
                if (ident == "lerp"  && args.size() == 3) return args[0] + (args[1] - args[0]) * args[2];
                ok = false;
                return 0.0;
            }
            if (auto it = vars.find(ident); it != vars.end()) return it->second;
            ok = false;
            return 0.0;
        }
        ok = false;
        return 0.0;
    }
};

bool evalSceneControlFormula(std::string_view expr, const std::unordered_map<std::string, f64>& vars, f64& outVal) {
    FormulaParser p{expr, 0, vars, true};
    const f64 v = p.parseExpr(0);
    p.skipWs();
    if (!p.ok || p.pos != expr.size() || !std::isfinite(v)) return false;
    outVal = v;
    return true;
}

struct ProgramChangeLog {
    std::unordered_map<Guid128, std::pair<Mat4d, Mat4d>, Guid128Hash> transforms;
    std::unordered_map<u32, std::pair<MaterialRecord, MaterialRecord>> materials;
    struct FieldDelta {
        Guid128         owner{};
        std::string     name;
        bool            existedBefore = false;
        FrameFieldEntry before{};
        FrameFieldEntry after{};
    };
    std::vector<FieldDelta>          fields;
    std::vector<HistoryEntityMetaOp> metaOps;
    struct TagDelta {
        Guid128          guid{};
        bool             isMorph = false;
        MorphTag         beforeMorph{}, afterMorph{};
        SplinePhysicsTag beforePhys{}, afterPhys{};
    };
    std::vector<TagDelta> tagOps;

    void noteTransform(Guid128 g, const Mat4d& before, const Mat4d& after) {
        auto it = transforms.find(g);
        if (it == transforms.end()) transforms.emplace(g, std::make_pair(before, after));
        else it->second.second = after;
    }
    void noteMaterial(u32 idx, const MaterialRecord& before, const MaterialRecord& after) {
        auto it = materials.find(idx);
        if (it == materials.end()) materials.emplace(idx, std::make_pair(before, after));
        else it->second.second = after;
    }
    void noteField(Guid128 owner, const std::string& name, bool existed,
                   const FrameFieldEntry& before, const FrameFieldEntry& after) {
        for (auto& f : fields) {
            if (f.owner == owner && f.name == name) { f.after = after; return; }
        }
        fields.push_back({owner, name, existed, before, after});
    }
};

} // namespace

static bool applySceneControlPropertyImpl(SceneStore& self,
                                          const std::string& targetNameOrGuid,
                                          const std::string& p,
                                          f64 v,
                                          bool boolVal,
                                          ProgramChangeLog* log) {
    if (!std::isfinite(v)) return false;

    // FrameFields write: property "field.<name>" (target empty = root, or entity GUID/name)
    if (p.starts_with("field.")) {
        Guid128 owner{};
        if (!targetNameOrGuid.empty()) {
            EntityId te = EntityId::invalid();
            if (auto g = Guid128::fromHex(targetNameOrGuid)) te = self.findByGuid(*g);
            else {
                for (u32 i = 0; i < self.count(); ++i) {
                    if (self.names()[i] == targetNameOrGuid) { te = self.entityIds()[i]; break; }
                }
            }
            if (te.isValid() && self.isAlive(te)) owner = self.guids()[self.toDense(te)];
        }
        const std::string fname = p.substr(6);
        const FrameFieldEntry* prev = self.fields().read(owner, fname);
        const bool existed = (prev != nullptr);
        const FrameFieldEntry before = existed ? *prev : FrameFieldEntry{};
        FrameFieldEntry fe{};
        fe.name   = fname;
        fe.kind   = "number";
        fe.numVal = v;
        if (!self.fields().write(owner, fe)) return false;
        if (log) {
            const FrameFieldEntry* cur = self.fields().read(owner, fname);
            log->noteField(owner, fname, existed, before, cur ? *cur : fe);
        }
        return true;
    }

    // Material write: target "material:<nameOrIdx>" or property "mat.<h|s|l|rough|metal|opac>"
    if (targetNameOrGuid.starts_with("material:") || p.starts_with("mat.")) {
        u32 matIdx = kInvalidU32;
        std::string mKey = targetNameOrGuid.starts_with("material:") ? targetNameOrGuid.substr(9) : targetNameOrGuid;
        if (!mKey.empty()) {
            for (u32 i = 0; i < static_cast<u32>(self.materials().size()); ++i) {
                if (self.materials()[i].name == mKey) { matIdx = i; break; }
            }
            if (matIdx == kInvalidU32 && std::isdigit(static_cast<unsigned char>(mKey[0]))) {
                const u32 idx = static_cast<u32>(std::strtoul(mKey.c_str(), nullptr, 10));
                if (idx < self.materials().size()) matIdx = idx;
            }
        }
        if (matIdx == kInvalidU32 && self.selectedEntity().isValid() && self.isAlive(self.selectedEntity())) {
            matIdx = self.materialIds()[self.toDense(self.selectedEntity())];
        }
        if (matIdx < self.materials().size() && !self.isDefaultMaterial(matIdx)) {
            const MaterialRecord before = self.materials()[matIdx];
            MaterialRecord mr = before;
            const std::string sub = p.starts_with("mat.") ? p.substr(4) : p;
            if (sub == "h")          mr.h     = std::fmod(std::fmod(v, 360.0) + 360.0, 360.0);
            else if (sub == "s")     mr.s     = std::clamp(v, 0.0, 100.0);
            else if (sub == "l")     mr.l     = std::clamp(v, 0.0, 100.0);
            else if (sub == "rough") mr.rough = std::clamp(v, 0.0, 100.0);
            else if (sub == "metal") mr.metal = std::clamp(v, 0.0, 100.0);
            else if (sub == "opac")  mr.opac  = std::clamp(v, 0.0, 100.0);
            else return false;
            self.updateMaterial(matIdx, mr);
            if (log) log->noteMaterial(matIdx, before, mr);
            return true;
        }
        if (targetNameOrGuid.starts_with("material:")) return false;
    }

    EntityId target = self.selectedEntity();
    if (!targetNameOrGuid.empty()) {
        if (auto g = Guid128::fromHex(targetNameOrGuid)) {
            target = self.findByGuid(*g);
        } else {
            for (u32 i = 0; i < self.count(); ++i) {
                if (self.names()[i] == targetNameOrGuid) { target = self.entityIds()[i]; break; }
            }
        }
    }
    if (!target.isValid() || !self.isAlive(target)) return false;
    const u32 sl = self.toDense(target);
    const Guid128 tGuid = self.guids()[sl];

    if (p == "visible") {
        const bool before = (self.flags()[sl] & kEntityVisible) != 0;
        if (log) {
            self.setVisible(target, boolVal);
            if (before != boolVal) {
                log->metaOps.push_back(HistoryEntityMetaOp::make<bool>(tGuid, EntityMetaField::Visible, before, boolVal));
            }
        } else {
            self.setVisibleWithUndo(target, boolVal);
        }
        return true;
    }
    if (p == "enabled") {
        const bool before = (self.flags()[sl] & kEntityEnabled) != 0;
        if (log) {
            self.setEnabled(target, boolVal);
            if (before != boolVal) {
                log->metaOps.push_back(HistoryEntityMetaOp::make<bool>(tGuid, EntityMetaField::Enabled, before, boolVal));
            }
        } else {
            self.setEnabledWithUndo(target, boolVal);
        }
        return true;
    }
    if (p == "physics.enabled") {
        if (auto* pt = self.physicsTag(target)) {
            const SplinePhysicsTag before = *pt;
            pt->enabled = boolVal;
            if (log) log->tagOps.push_back({tGuid, false, {}, {}, before, *pt});
            return true;
        }
        return false;
    }
    if (p == "physics.gravityY") {
        if (auto* pt = self.physicsTag(target)) {
            const SplinePhysicsTag before = *pt;
            pt->gravity.y = std::clamp(v, -100.0, 100.0);
            if (log) log->tagOps.push_back({tGuid, false, {}, {}, before, *pt});
            return true;
        }
        return false;
    }
    if (p == "pos.x" || p == "pos.y" || p == "pos.z") {
        const Mat4d before = self.localTransforms()[sl];
        Mat4d m = before;
        if (p == "pos.x") m.m[12] = v;
        else if (p == "pos.y") m.m[13] = v;
        else m.m[14] = v;
        self.setLocalTransform(target, m);
        if (log) log->noteTransform(tGuid, before, m);
        return true;
    }
    if (p == "rot.x" || p == "rot.y" || p == "rot.z" || p == "scl.x" || p == "scl.y" || p == "scl.z") {
        const Mat4d before = self.localTransforms()[sl];
        const Vec3d t = before.translationVec();
        Vec3d r = Mat4d::extractEulerXYZ(before);
        Vec3d s = before.columnLengths();
        if (p == "rot.x") r.x = v * (kPiD / 180.0);
        else if (p == "rot.y") r.y = v * (kPiD / 180.0);
        else if (p == "rot.z") r.z = v * (kPiD / 180.0);
        else if (p == "scl.x") s.x = std::max(v, 1e-4);
        else if (p == "scl.y") s.y = std::max(v, 1e-4);
        else s.z = std::max(v, 1e-4);
        const Mat4d after = Mat4d::trs(t, r, s);
        self.setLocalTransform(target, after);
        if (log) log->noteTransform(tGuid, before, after);
        return true;
    }
    if (p.starts_with("morph.")) {
        if (auto* mt = self.morphTag(target)) {
            const MorphTag before = *mt;
            const u32 pi = static_cast<u32>(std::strtoul(p.c_str() + 6, nullptr, 10));
            if (mt->setPoseWeight(pi, v)) {
                self.markCadDirty();
                if (log) log->tagOps.push_back({tGuid, true, before, *mt, {}, {}});
                return true;
            }
        }
        return false;
    }
    if (p == "extrude.depth" || p == "extrude.bevel") {
        if (const auto* ep = self.extrudeParams(target)) {
            const cad::ExtrudeParams before = *ep;
            cad::ExtrudeParams n = before;
            if (p == "extrude.depth") n.depth = v;
            else n.bevelSize = std::max(0.0, v);
            self.setExtrudeParams(target, n, false);
            if (log) {
                log->metaOps.push_back(HistoryEntityMetaOp::make<cad::ExtrudeParams>(tGuid, EntityMetaField::ExtrudeParams, before, n));
            }
            return true;
        }
    } else if (p == "plant.growth" || p == "plant.day" || p == "plant.density") {
        if (const auto* pp = self.plantParams(target)) {
            const plants::PlantParams before = *pp;
            plants::PlantParams n = before;
            if (p == "plant.growth") n.growth = std::clamp(v, 0.0, 100.0);
            else if (p == "plant.day") n.dayOfYear = std::clamp(v, 1.0, 365.0);
            else n.density = std::clamp(v, 0.0, 100.0);
            self.setPlantParams(target, n, false);
            if (log) {
                log->metaOps.push_back(HistoryEntityMetaOp::make<plants::PlantParams>(tGuid, EntityMetaField::PlantParams, before, n));
            }
            return true;
        }
    } else if (p == "camera.fov") {
        if (const auto* cp = self.cameraParams(target)) {
            const CameraParams before = *cp;
            CameraParams n = before; n.fovDeg = std::clamp(v, 10.0, 140.0);
            self.setCameraParams(target, n, false);
            if (log) {
                log->metaOps.push_back(HistoryEntityMetaOp::make<CameraParams>(tGuid, EntityMetaField::CameraParams, before, n));
            }
            return true;
        }
    } else if (p == "light.intensity" || p == "light.radius") {
        if (const auto* lp = self.lightParams(target)) {
            const LightParams before = *lp;
            LightParams n = before;
            if (p == "light.intensity") n.intensity = static_cast<f32>(std::max(0.0, v));
            else n.radius = static_cast<f32>(std::max(0.01, v));
            self.setLightParams(target, n, false);
            if (log) {
                log->metaOps.push_back(HistoryEntityMetaOp::make<LightParams>(tGuid, EntityMetaField::LightParams, before, n));
            }
            return true;
        }
    } else if (p == "lathe.angle") {
        if (const auto* lp = self.latheParams(target)) {
            const cad::LatheParams before = *lp;
            cad::LatheParams n = before; n.angleDeg = std::clamp(v, 1.0, 360.0);
            self.setLatheParams(target, n, false);
            if (log) {
                log->metaOps.push_back(HistoryEntityMetaOp::make<cad::LatheParams>(tGuid, EntityMetaField::LatheParams, before, n));
            }
            return true;
        }
    } else if (p == "sweep.twist") {
        if (const auto* sp = self.sweepParams(target)) {
            const cad::SweepParams before = *sp;
            cad::SweepParams n = before; n.twistDeg = v;
            self.setSweepParams(target, n, false);
            if (log) {
                log->metaOps.push_back(HistoryEntityMetaOp::make<cad::SweepParams>(tGuid, EntityMetaField::SweepParams, before, n));
            }
            return true;
        }
    } else if (p == "cloner.radius" || p == "cloner.countX" || p == "cloner.countZ") {
        if (const auto* cp = self.clonerParams(target)) {
            const ClonerParams before = *cp;
            ClonerParams n = before;
            if (p == "cloner.radius") n.radius = std::max(0.0, v);
            else if (p == "cloner.countX") n.countX = static_cast<u32>(std::clamp(std::llround(v), 1ll, 64ll));
            else n.countZ = static_cast<u32>(std::clamp(std::llround(v), 1ll, 64ll));
            self.setClonerParams(target, n, false);
            if (log) {
                log->metaOps.push_back(HistoryEntityMetaOp::make<ClonerParams>(tGuid, EntityMetaField::ClonerParams, before, n));
            }
            return true;
        }
    }
    return false;
}

bool SceneStore::applySceneControlProperty(const std::string& targetNameOrGuid, const std::string& p, f64 v, bool boolVal) {
    return applySceneControlPropertyImpl(*this, targetNameOrGuid, p, v, boolVal, nullptr);
}

bool SceneStore::applySceneControlWidget(const SceneControlWidget& w) {
    const f64 v = (w.kind == "toggle") ? (w.boolVal ? 1.0 : 0.0) : w.value;
    return applySceneControlProperty(w.targetEntity, w.propertyPath, v, w.boolVal);
}

static u32 evaluateSceneControlProgramImpl(SceneStore& self, const SceneControlProgram& prog, ProgramChangeLog* log) {
    if (!prog.enabled) return 0u;
    std::unordered_map<std::string, f64> vars;
    vars["pi"]    = kPiD;
    vars["frame"] = self.animation().timeline().currentFrame;
    for (const auto& f : self.fields().list(Guid128{})) {
        if (f.kind == "number") vars[f.name] = f.numVal;
        else if (f.kind == "bool") vars[f.name] = f.boolVal ? 1.0 : 0.0;
    }
    u32 applied = 0;
    for (const auto& w : prog.widgets) {
        const f64 wv = (w.kind == "toggle") ? (w.boolVal ? 1.0 : 0.0) : w.value;
        if (!w.id.empty()) vars[w.id] = wv;
        if (w.kind != "button" && !w.propertyPath.empty()) {
            f64 evalV = wv;
            if (!w.formula.empty()) {
                f64 tmp = 0.0;
                if (evalSceneControlFormula(w.formula, vars, tmp)) evalV = tmp;
            }
            if (applySceneControlPropertyImpl(self, w.targetEntity, w.propertyPath, evalV, evalV > 0.5, log)) ++applied;
        }
    }
    for (const auto& fm : prog.formulas) {
        f64 res = 0.0;
        if (evalSceneControlFormula(fm.expression, vars, res)) {
            if (applySceneControlPropertyImpl(self, fm.targetEntity, fm.propertyPath, res, res > 0.5, log)) ++applied;
        }
    }
    return applied;
}

u32 SceneStore::evaluateSceneControlProgram(const SceneControlProgram& prog) {
    return evaluateSceneControlProgramImpl(*this, prog, nullptr);
}

u32 SceneStore::evaluateSceneControlProgramWithUndo(const SceneControlProgram& prog,
                                                    const std::string& label,
                                                    const SceneControlProgram* beforeProgSnapshot) {
    if (!prog.enabled) return 0u;
    ProgramChangeLog log{};
    const u32 applied = evaluateSceneControlProgramImpl(*this, prog, &log);

    HistoryEntry hist{};
    hist.label = label;

    if (!log.transforms.empty()) {
        TransformDeltaEntry tde{};
        for (const auto& [g, pair] : log.transforms) {
            if (mat4dAlmostEqual(pair.first, pair.second)) continue;
            const EntityId eid = findByGuid(g);
            TransformDeltaEntry::Item item{};
            item.id           = eid;
            item.guid         = g;
            item.beforeLocal  = pair.first;
            item.afterLocal   = pair.second;
            item.affectsPivot = false;
            tde.items.push_back(item);
        }
        if (!tde.items.empty()) hist.ops.push_back(std::move(tde));
    }

    for (const auto& [matIdx, pair] : log.materials) {
        if (pair.first.toParamsArray() != pair.second.toParamsArray()) {
            hist.ops.push_back(HistoryMaterialOp{matIdx, false, pair.first, pair.second});
        }
    }

    for (auto& mop : log.metaOps) {
        hist.ops.push_back(std::move(mop));
    }

    if (!log.fields.empty()) {
        HistoryCustomOp fop{};
        auto undoDeltas = std::move(log.fields);
        auto redoDeltas = undoDeltas;
        const auto payloadBytes = [](const auto& deltas) {
            u64 bytes = vectorHeapBytes(deltas);
            for (const auto& delta : deltas) {
                bytes += stringHeapBytes(delta.name) + fieldHeapBytes(delta.before) + fieldHeapBytes(delta.after);
            }
            return bytes;
        };
        fop.approxBytes = payloadBytes(undoDeltas) + payloadBytes(redoDeltas);
        auto undoFn = [this, deltas = std::move(undoDeltas)]() {
            for (auto it = deltas.rbegin(); it != deltas.rend(); ++it) {
                if (it->existedBefore) fields_.write(it->owner, it->before);
                else                   fields_.remove(it->owner, it->name);
            }
        };
        auto redoFn = [this, deltas = std::move(redoDeltas)]() {
            for (const auto& d : deltas) {
                fields_.write(d.owner, d.after);
            }
        };
        fop.approxBytes += sizeof(undoFn) + sizeof(redoFn) + 64u; // Callable bodies and conservative type-erasure control storage.
        fop.undoFn = std::move(undoFn);
        fop.redoFn = std::move(redoFn);
        hist.ops.push_back(std::move(fop));
    }

    if (!log.tagOps.empty()) {
        HistoryCustomOp top{};
        auto undoDeltas = std::move(log.tagOps);
        auto redoDeltas = undoDeltas;
        const auto payloadBytes = [](const auto& deltas) {
            u64 bytes = vectorHeapBytes(deltas);
            for (const auto& delta : deltas) {
                bytes += morphHeapBytes(delta.beforeMorph) + morphHeapBytes(delta.afterMorph) +
                         physicsHeapBytes(delta.beforePhys) + physicsHeapBytes(delta.afterPhys);
            }
            return bytes;
        };
        top.approxBytes = payloadBytes(undoDeltas) + payloadBytes(redoDeltas);
        auto undoFn = [this, tdeltas = std::move(undoDeltas)]() {
            for (auto it = tdeltas.rbegin(); it != tdeltas.rend(); ++it) {
                const EntityId eid = findByGuid(it->guid);
                if (!eid.isValid()) continue;
                if (it->isMorph) {
                    if (auto* mt = morphTag(eid)) { *mt = it->beforeMorph; markCadDirty(); }
                } else {
                    if (auto* pt = physicsTag(eid)) { *pt = it->beforePhys; }
                }
            }
        };
        auto redoFn = [this, tdeltas = std::move(redoDeltas)]() {
            for (const auto& d : tdeltas) {
                const EntityId eid = findByGuid(d.guid);
                if (!eid.isValid()) continue;
                if (d.isMorph) {
                    if (auto* mt = morphTag(eid)) { *mt = d.afterMorph; markCadDirty(); }
                } else {
                    if (auto* pt = physicsTag(eid)) { *pt = d.afterPhys; }
                }
            }
        };
        top.approxBytes += sizeof(undoFn) + sizeof(redoFn) + 64u;
        top.undoFn = std::move(undoFn);
        top.redoFn = std::move(redoFn);
        hist.ops.push_back(std::move(top));
    }

    if (beforeProgSnapshot && !prog.id.empty()) {
        bool widgetChanged = (beforeProgSnapshot->widgets.size() != prog.widgets.size());
        for (size_t i = 0; !widgetChanged && i < prog.widgets.size(); ++i) {
            if (beforeProgSnapshot->widgets[i].value != prog.widgets[i].value ||
                beforeProgSnapshot->widgets[i].boolVal != prog.widgets[i].boolVal) {
                widgetChanged = true;
            }
        }
        if (widgetChanged) {
            HistoryCustomOp pop{};
            SceneControlProgram beforeP = *beforeProgSnapshot;
            SceneControlProgram afterP  = prog;
            pop.approxBytes = sceneProgramHeapBytes(beforeP) + sceneProgramHeapBytes(afterP);
            auto undoFn = [this, beforeP = std::move(beforeP)]() { programs_.set(beforeP); };
            auto redoFn = [this, afterP = std::move(afterP)]() { programs_.set(afterP); };
            pop.approxBytes += sizeof(undoFn) + sizeof(redoFn) + 64u;
            pop.undoFn = std::move(undoFn);
            pop.redoFn = std::move(redoFn);
            hist.ops.push_back(std::move(pop));
        }
    }

    if (!hist.ops.empty()) commitHistory(std::move(hist));
    return applied;
}

} // namespace frame

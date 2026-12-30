#include "io/hash_plan.hpp"
#include "scene/scene_data.hpp"

#include "core/base64.hpp"
#include "editor/material_edit.hpp"
#include "io/gzip_codec.hpp"
#include "io/hash_codec.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>
#include <unordered_set>

namespace frame::hash::plan {

namespace {

inline constexpr std::array<Guid128, kOwnerDiffFieldCount> kOwnerFieldGuids = {
    K::type, K::name, K::parent, K::flags, K::matrix, K::pivot, K::parameters,
    K::spline, K::tags, K::positions, K::indices, K::projection, K::light,
};

inline constexpr std::array<std::string_view, kOwnerDiffFieldCount> kOwnerFieldNames = {
    "type", "name", "parent", "flags", "matrix", "pivot", "parameters",
    "spline", "tags", "positions", "indices", "projection", "light",
};

struct GlobalKeyEntry {
    Guid128          id;
    std::string_view name;
};

inline constexpr std::array<GlobalKeyEntry, 26> kAllCanonicalKeys = {{
    {K::spline,     "spline"},
    {K::version,    "version"},
    {K::all,        "all"},
    {K::type,       "type"},
    {K::name,       "name"},
    {K::parent,     "parent"},
    {K::flags,      "flags"},
    {K::positions,  "positions"},
    {K::indices,    "indices"},
    {K::camera,     "camera"},
    {K::matrix,     "matrix"},
    {K::pivot,      "pivot"},
    {K::units,      "units"},
    {K::zero,       "zero"},
    {K::materials,  "materials"},
    {K::assets,     "assets"},
    {K::tags,       "tags"},
    {K::parameters, "parameters"},
    {K::maps,       "maps"},
    {K::path,       "path"},
    {K::image,      "image"},
    {K::material,   "material"},
    {K::faces,      "faces"},
    {K::projection, "projection"},
    {K::uv,         "uv"},
    {K::light,      "light"},
}};

inline constexpr std::array<Guid128, 7> kNativeGlobalKeys = {
    K::version, K::all, K::parameters, K::camera, K::units, K::materials, K::assets,
};

inline constexpr std::array<Guid128, 3> kMaterialFieldGuids = {
    K::name, K::parameters, K::maps,
};

inline constexpr std::array<Guid128, 2> kAssetFieldGuids = {
    K::image, K::path,
};

inline constexpr std::array<Guid128, 3> kTagFieldGuids = {
    K::material, K::faces, K::uv,
};

inline bool validInvertibleAffine(const Mat4d& m) noexcept {
    for (int i = 0; i < 16; ++i) {
        if (!std::isfinite(m.m[i])) return false;
    }
    Mat4d inv{};
    return Mat4d::tryInverseAffine(m, inv);
}

inline bool isSafeInteger(f64 v) noexcept {
    return std::isfinite(v) && std::floor(v) == v && std::abs(v) <= 9007199254740991.0;
}

inline bool validPluginRecordType(u8 t) noexcept {
    return t == 0u || t == 3u || t == 4u || t == 5u || t == 6u || t == 7u;
}

struct ShareParsed {
    std::string_view payload;
    bool             versioned = false;
};

bool parseShareFragment(std::string_view input, u8 mode, ShareParsed& parsed) noexcept {
    if (input.empty()) return false;
    if (mode == 1u) {
        parsed.payload = input;
        parsed.versioned = false;
        return true;
    }
    if (mode == 2u) {
        if (!input.starts_with("v1.")) return false;
        parsed.payload = input.substr(3u);
        parsed.versioned = true;
        return !parsed.payload.empty();
    }
    if (const size_t hash = input.find('#'); hash != std::string_view::npos) {
        input.remove_prefix(hash + 1u);
    }
    bool scene = false;
    bool parameter = false;
    for (size_t start = 0; start < input.size();) {
        const size_t end = input.find('&', start);
        const auto part = input.substr(start, end == std::string_view::npos ? input.size() - start : end - start);
        if (part.starts_with("scene=") || part.starts_with("hash=")) {
            if (parameter) return false; // Ambiguous duplicate scene/hash fragments.
            parameter = true;
            scene = part.starts_with("scene=");
            parsed.payload = part.substr(scene ? 6u : 5u);
        }
        if (end == std::string_view::npos) break;
        start = end + 1u;
    }
    if (!parameter) parsed.payload = input;
    parsed.versioned = parsed.payload.starts_with("v1.");
    if (scene && !parsed.versioned) return false;
    if (parsed.versioned) parsed.payload.remove_prefix(3u);
    return !parsed.payload.empty();
}

} // namespace

const char* statusErrorCode(Status st) noexcept {
    switch (st) {
    case Status::Ok:                   return "OK";
    case Status::InvalidArgument:      return "INVALID_ARGUMENT";
    case Status::UnsupportedSchema:    return "INVALID_ARGUMENT";
    case Status::InvalidObjects:       return "INVALID_ARGUMENT";
    case Status::InvalidMetadata:      return "INVALID_ARGUMENT";
    case Status::InvalidTransform:     return "INVALID_ARGUMENT";
    case Status::HierarchyCycle:       return "INVALID_ARGUMENT";
    case Status::PluginAddressOverlap: return "INVALID_ARGUMENT";
    case Status::InvalidShareLink:     return "INVALID_ARGUMENT";
    case Status::PayloadLimitExceeded: return "LIMIT";
    case Status::NotFound:             return "NOT_FOUND";
    }
    return "INVALID_ARGUMENT";
}

std::string_view ownerDiffFieldName(u32 bitIndex) noexcept {
    return bitIndex < kOwnerDiffFieldCount ? kOwnerFieldNames[bitIndex] : std::string_view{};
}

std::string_view globalKeyFieldName(u8 globalIdx) noexcept {
    return globalIdx < kAllCanonicalKeys.size() ? kAllCanonicalKeys[globalIdx].name : std::string_view{"asset or property"};
}

Status validateHashDocumentPlan(const GlobalMeta& global,
                                std::span<const ObjectMetaRow> objects,
                                std::span<const PluginRecordDecl> pluginRecords,
                                std::span<const Guid128> materialIds,
                                std::span<const Guid128> assetIds,
                                std::span<const Guid128> tagIds,
                                ValidationResult& out,
                                std::string* outError) {
    out = {};
    if (!global.hasSchemaVersion || global.schemaVersion != 1u) {
        if (outError) *outError = "Unsupported HASH schema";
        return Status::UnsupportedSchema;
    }

    const size_t n = objects.size();
    std::unordered_map<Guid128, u32, Guid128Hash> ownerToSlot;
    ownerToSlot.reserve(n * 2u + 1u);
    for (size_t i = 0; i < n; ++i) {
        if (!objects[i].id.isValid() || !ownerToSlot.try_emplace(objects[i].id, static_cast<u32>(i)).second) {
            out.failedObjectIndex = static_cast<u32>(i);
            if (outError) *outError = "Invalid HASH objects";
            return Status::InvalidObjects;
        }
    }

    out.resolvedTypes.resize(n, 1u);
    std::unordered_set<Guid128, Guid128Hash> pluginAddresses;
    if (!pluginRecords.empty()) pluginAddresses.reserve(pluginRecords.size() * 2u + 1u);

    for (size_t i = 0; i < n; ++i) {
        const auto& o = objects[i];
        const auto failObj = [&](Status st, const char* msg) {
            out.failedObjectIndex = static_cast<u32>(i);
            if (outError) *outError = msg;
            return st;
        };

        if ((o.badLengths & (kObjTypeLenInvalid | kObjParentLenBad | kObjFlagsLenBad)) != 0u ||
            ((o.bits & kObjHasFlags) != 0u && o.flags > 7u) ||
            ((o.bits & kObjHasNameNul) != 0u)) {
            return failObj(Status::InvalidMetadata, "Invalid HASH object metadata");
        }
        if ((o.bits & kObjHasParent) != 0u) {
            if (!o.parent.isValid() || !ownerToSlot.contains(o.parent)) {
                return failObj(Status::InvalidMetadata, "Invalid HASH object metadata");
            }
        }
        if ((o.badLengths & (kObjMatrixLenBad | kObjPivotLenBad)) != 0u) {
            return failObj(Status::InvalidTransform, "Invalid HASH affine frame");
        }
        if ((o.bits & kObjHasMatrix) != 0u && !validInvertibleAffine(o.matrixMm)) {
            return failObj(Status::InvalidTransform, "Invalid HASH affine frame");
        }
        if ((o.bits & kObjHasPivot) != 0u && !validInvertibleAffine(o.pivotMm)) {
            return failObj(Status::InvalidTransform, "Invalid HASH affine frame");
        }
        if ((o.badLengths & kObjProjLenBad) != 0u ||
            ((o.bits & kObjHasProjection) != 0u && !validInvertibleAffine(o.projectionMm))) {
            return failObj(Status::InvalidMetadata, "Invalid HASH projection or light");
        }
        if ((o.bits & kObjHasLight) != 0u) {
            if (o.lightCount != 3u ||
                !std::isfinite(o.light[0]) || !std::isfinite(o.light[1]) || !std::isfinite(o.light[2]) ||
                o.light[0] < 0.0 || o.light[0] > global.maxLightIntensity ||
                o.light[1] < 1000.0 || o.light[1] > 40000.0 ||
                o.light[2] < 0.0 || o.light[2] > 180.0) {
                return failObj(Status::InvalidMetadata, "Invalid HASH projection or light");
            }
        }

        const bool hasPos = (o.bits & kObjHasPositions) != 0u;
        const bool hasIdx = (o.bits & kObjHasIndices) != 0u;
        const bool hasSpline = (o.bits & kObjHasSpline) != 0u;
        const bool droppedSpline = (o.bits & kObjDroppedSpline) != 0u;

        u8 kind = (o.bits & kObjHasType) != 0u ? o.rawType : 1u;
        if (kind > 2u) {
            out.ignoredFeatures.push_back({o.id, IgnoredFeatureKind::ObjectType, 3u, static_cast<u32>(kind)});
            kind = (hasPos && hasIdx) ? 1u : 0u;
        }
        if (droppedSpline && kind == 1u && !hasPos && !hasIdx) {
            kind = 0u;
        }
        out.resolvedTypes[i] = kind;

        if ((o.bits & kObjHasCreaseAngle) != 0u) {
            const bool isLib = (o.bits & kObjHasLibrary) != 0u;
            const bool isEmptyMesh = (o.bits & kObjHasEmptyMesh) != 0u;
            if (hasSpline || (o.bits & kObjHasPlugin) != 0u || (!isLib && kind != 1u && !isEmptyMesh)) {
                return failObj(Status::InvalidMetadata, "Crease Angle belongs to polygon geometry");
            }
        }
        if (((o.bits & kObjHasProjection) != 0u && kind != 1u && (o.bits & kObjHasLibrary) == 0u) ||
            ((o.bits & kObjHasLight) != 0u && kind != 2u)) {
            return failObj(Status::InvalidMetadata, "Invalid HASH property owner");
        }
        if (kind == 1u) {
            if (((!hasPos || !hasIdx) && !hasSpline) ||
                (hasPos != hasIdx) ||
                (o.badLengths & (kObjPosTypeInvalid | kObjIdxTypeInvalid)) != 0u) {
                return failObj(Status::InvalidMetadata, "Invalid HASH mesh properties");
            }
        } else if (hasPos || hasIdx) {
            return failObj(Status::InvalidMetadata, "Invalid HASH mesh properties");
        }

        // Per-object declared plugin records & XOR address uniqueness
        if (o.pluginRecCount > 0u) {
            if (o.pluginRecStart > pluginRecords.size() || o.pluginRecCount > pluginRecords.size() - o.pluginRecStart) {
                return failObj(Status::InvalidMetadata, "Invalid plugin records");
            }
            std::unordered_set<Guid128, Guid128Hash> seenKeys;
            seenKeys.reserve(o.pluginRecCount * 2u + 1u);
            for (u32 pi = 0u; pi < o.pluginRecCount; ++pi) {
                const auto& pr = pluginRecords[o.pluginRecStart + pi];
                if (!pr.key.isValid() || !validPluginRecordType(pr.type) || !seenKeys.insert(pr.key).second) {
                    return failObj(Status::InvalidMetadata, "Invalid plugin record");
                }
                if (!pr.valuesFinite) {
                    return failObj(Status::InvalidMetadata, "Invalid plugin record value");
                }
                const Guid128 addr = address(o.id, pr.key);
                if (!pluginAddresses.insert(addr).second) {
                    return failObj(Status::PluginAddressOverlap, "Plugin records have conflicting owners");
                }
            }
        }
    }

    // Iterative tri-color hierarchy cycle check (linear O(N), stack-safe at 100k+ depth).
    std::vector<u8> visited(n, 0u);
    std::vector<u32> path;
    for (size_t i = 0; i < n; ++i) {
        if (visited[i] != 0u) continue;
        path.clear();
        u32 cur = static_cast<u32>(i);
        while (cur != kInvalidU32 && visited[cur] != 2u) {
            if (visited[cur] == 1u) {
                out.failedObjectIndex = cur;
                if (outError) *outError = "Invalid HASH hierarchy";
                return Status::HierarchyCycle;
            }
            visited[cur] = 1u;
            path.push_back(cur);
            if ((objects[cur].bits & kObjHasParent) == 0u) {
                cur = kInvalidU32;
            } else {
                auto pit = ownerToSlot.find(objects[cur].parent);
                if (pit == ownerToSlot.end()) {
                    out.failedObjectIndex = cur;
                    if (outError) *outError = "Invalid HASH hierarchy";
                    return Status::HierarchyCycle;
                }
                cur = pit->second;
            }
        }
        for (u32 slot : path) visited[slot] = 2u;
    }

    // Global parameters & units validation
    if (global.hasGlobalParams) {
        if (global.globalParamsUnsupported) {
            out.ignoredFeatures.push_back({{}, IgnoredFeatureKind::Parameters, 0u, 0u});
        } else if (global.globalParamsVersion != 1) {
            out.ignoredFeatures.push_back({{}, IgnoredFeatureKind::Parameters, 1u, 0u});
        } else {
            if (!isSafeInteger(global.frame) || global.frame < 0.0 ||
                !isSafeInteger(global.total) || global.total < 1.0 ||
                global.total < global.frame ||
                !global.materialsListValid || !global.docStringOrAbsent) {
                if (outError) *outError = "Invalid scene author metadata";
                return Status::InvalidMetadata;
            }
        }
    }
    if (global.hasUnits) {
        if (global.unitsUnsupported) {
            out.ignoredFeatures.push_back({{}, IgnoredFeatureKind::Units, 0u, 0u});
        } else if (global.unitLen < 2u || global.unit0 >= 7u || global.unit1 >= 7u) {
            out.ignoredFeatures.push_back({{}, IgnoredFeatureKind::Units, 2u, 0u});
        }
    }

    // XOR address overlap check across all 7 native globals and 4 native owner/field spaces.
    if (!pluginAddresses.empty()) {
        std::unordered_set<Guid128, Guid128Hash> matSet(materialIds.begin(), materialIds.end());
        std::unordered_set<Guid128, Guid128Hash> assetSet(assetIds.begin(), assetIds.end());
        std::unordered_set<Guid128, Guid128Hash> tagSet(tagIds.begin(), tagIds.end());

        for (const Guid128& addr : pluginAddresses) {
            for (const Guid128& gk : kNativeGlobalKeys) {
                if (addr == gk) {
                    if (outError) *outError = "Plugin record overlaps a native property";
                    return Status::PluginAddressOverlap;
                }
            }
            for (const Guid128& fk : kOwnerFieldGuids) {
                if (ownerToSlot.contains(addr ^ fk)) {
                    if (outError) *outError = "Plugin record overlaps a native property";
                    return Status::PluginAddressOverlap;
                }
            }
            for (const Guid128& fk : kMaterialFieldGuids) {
                if (matSet.contains(addr ^ fk)) {
                    if (outError) *outError = "Plugin record overlaps a native property";
                    return Status::PluginAddressOverlap;
                }
            }
            for (const Guid128& fk : kAssetFieldGuids) {
                if (assetSet.contains(addr ^ fk)) {
                    if (outError) *outError = "Plugin record overlaps a native property";
                    return Status::PluginAddressOverlap;
                }
            }
            for (const Guid128& fk : kTagFieldGuids) {
                if (tagSet.contains(addr ^ fk)) {
                    if (outError) *outError = "Plugin record overlaps a native property";
                    return Status::PluginAddressOverlap;
                }
            }
        }
    }

    return Status::Ok;
}

std::string computeIndexVersion(std::span<const RecordSignatureRow> records) {
    struct Entry {
        std::string      idHex;
        std::string_view sig;
    };
    std::vector<Entry> sorted;
    sorted.reserve(records.size());
    for (const auto& r : records) {
        sorted.push_back({r.id.toHex(), r.signature});
    }
    std::sort(sorted.begin(), sorted.end(), [](const Entry& a, const Entry& b) {
        return a.idHex < b.idHex;
    });

    std::string groups;
    groups.reserve(((sorted.size() + 2047u) / 2048u) * 64u);
    std::string chunk;
    for (size_t i = 0; i < sorted.size(); i += 2048u) {
        chunk.clear();
        const size_t end = std::min(i + 2048u, sorted.size());
        for (size_t j = i; j < end; ++j) {
            if (j > i) chunk.push_back('\n');
            chunk.append(sorted[j].idHex);
            chunk.push_back('=');
            chunk.append(sorted[j].sig);
        }
        groups.append(editor::material::sha256Hex(reinterpret_cast<const u8*>(chunk.data()), chunk.size()));
    }
    return editor::material::sha256Hex(reinterpret_cast<const u8*>(groups.data()), groups.size());
}

void diffFileIndexes(std::span<const RecordSignatureRow> beforeRecs,
                     std::span<const Guid128> beforeOwners,
                     std::span<const RecordSignatureRow> afterRecs,
                     std::span<const Guid128> afterOwners,
                     std::vector<IndexDiffRow>& outDiff) {
    outDiff.clear();
    std::unordered_map<Guid128, std::string_view, Guid128Hash> beforeMap;
    beforeMap.reserve(beforeRecs.size() * 2u + 1u);
    for (const auto& r : beforeRecs) beforeMap[r.id] = r.signature;

    std::unordered_set<Guid128, Guid128Hash> afterIds;
    afterIds.reserve(afterRecs.size() * 2u + 1u);
    std::vector<Guid128> changedOrder;
    std::unordered_set<Guid128, Guid128Hash> changedSet;
    changedSet.reserve(beforeRecs.size() + afterRecs.size() + 1u);

    for (const auto& r : afterRecs) {
        afterIds.insert(r.id);
        auto it = beforeMap.find(r.id);
        if (it == beforeMap.end() || it->second != r.signature) {
            if (changedSet.insert(r.id).second) changedOrder.push_back(r.id);
        }
    }
    for (const auto& r : beforeRecs) {
        if (!afterIds.contains(r.id)) {
            if (changedSet.insert(r.id).second) changedOrder.push_back(r.id);
        }
    }

    std::unordered_set<Guid128, Guid128Hash> oldOwnerSet(beforeOwners.begin(), beforeOwners.end());
    std::unordered_set<Guid128, Guid128Hash> newOwnerSet(afterOwners.begin(), afterOwners.end());
    std::unordered_set<Guid128, Guid128Hash> seenOwners;
    seenOwners.reserve(beforeOwners.size() + afterOwners.size() + 1u);

    auto processOwner = [&](const Guid128& owner) {
        if (!seenOwners.insert(owner).second) return;
        u32 mask = 0u;
        for (u32 fi = 0u; fi < kOwnerDiffFieldCount; ++fi) {
            const Guid128 addr = address(owner, kOwnerFieldGuids[fi]);
            if (changedSet.erase(addr) > 0u) mask |= (1u << fi);
        }
        const bool inNew = newOwnerSet.contains(owner);
        const bool inOld = oldOwnerSet.contains(owner);
        const DiffAction act = !inNew ? DiffAction::Removed
                             : (!inOld ? DiffAction::Added : DiffAction::Modified);
        if (mask == 0u && act == DiffAction::Modified) return;
        outDiff.push_back({owner, act, 255u, mask});
    };

    for (const Guid128& owner : beforeOwners) processOwner(owner);
    for (const Guid128& owner : afterOwners)  processOwner(owner);

    for (const Guid128& rid : changedOrder) {
        if (!changedSet.contains(rid)) continue;
        u8 gIdx = 255u;
        for (size_t k = 0; k < kAllCanonicalKeys.size(); ++k) {
            if (kAllCanonicalKeys[k].id == rid) {
                gIdx = static_cast<u8>(k);
                break;
            }
        }
        outDiff.push_back({rid, DiffAction::Record, gIdx, 0u});
    }
}

Status planExportSubset(std::span<const ExportNodeRow> nodes,
                        std::span<const u32> extraRefs,
                        std::span<const u32> requestedSlots,
                        const frame::AuthorEnvelope* rootAuthor,
                        std::span<const frame::AuthorEnvelope* const> objectAuthors,
                        ExportSubsetResult& out,
                        std::string* outError) {
    out = {};
    const size_t n = nodes.size();
    if (requestedSlots.empty()) {
        if (outError) *outError = "At least one object id is required for subset export";
        return Status::InvalidArgument;
    }

    // Build child adjacency once (linear O(N)) and Guid128 -> slot map for AuthorClosure.
    std::vector<std::vector<u32>> children(n);
    std::unordered_map<Guid128, u32, Guid128Hash> byGuid;
    byGuid.reserve(n * 2u + 1u);
    for (size_t i = 0; i < n; ++i) {
        if (nodes[i].id.isValid()) byGuid.try_emplace(nodes[i].id, static_cast<u32>(i));
        if (nodes[i].parent < n && nodes[i].parent != static_cast<u32>(i)) {
            children[nodes[i].parent].push_back(static_cast<u32>(i));
        }
    }

    std::vector<u8> wanted(n, 0u);
    std::vector<u32> queue;
    queue.reserve(n);

    // Iterative BFS subtree enqueue matching JS objectDescendants & Desktop queue.
    const auto enqueue = [&](u32 slot) {
        if (slot >= n || wanted[slot]) return;
        size_t bi = queue.size();
        wanted[slot] = 1u;
        queue.push_back(slot);
        while (bi < queue.size()) {
            const u32 cur = queue[bi++];
            for (u32 ch : children[cur]) {
                if (ch < n && !wanted[ch]) {
                    wanted[ch] = 1u;
                    queue.push_back(ch);
                }
            }
        }
    };

    for (u32 slot : requestedSlots) {
        if (slot >= n) {
            if (outError) *outError = "Entity not alive in ids filter";
            return Status::NotFound;
        }
        enqueue(slot);
    }

    editor::author::AuthorClosure closure(rootAuthor, [&](std::string_view ownerHex) {
        if (const auto g = Guid128::fromHex(ownerHex)) {
            if (auto it = byGuid.find(*g); it != byGuid.end()) enqueue(it->second);
        }
    });

    size_t qi = 0u;
    while (qi < queue.size()) {
        const u32 cur = queue[qi++];
        const auto& nd = nodes[cur];
        if ((nd.flags & kExportNodeSplineError) != 0u) {
            if (outError) *outError = "Cannot export object with spline error";
            return Status::InvalidObjects;
        }
        if (nd.instanceSource < n) enqueue(nd.instanceSource);
        if (nd.targetRef < n)      enqueue(nd.targetRef);
        if (nd.clonerTarget < n)   enqueue(nd.clonerTarget);
        if (nd.extraRefCount > 0u && nd.extraRefOffset <= extraRefs.size() &&
            nd.extraRefCount <= extraRefs.size() - nd.extraRefOffset) {
            for (u32 k = 0u; k < nd.extraRefCount; ++k) {
                const u32 targetSlot = extraRefs[nd.extraRefOffset + k];
                if (targetSlot < n) enqueue(targetSlot);
            }
        }
        if (cur < objectAuthors.size() && objectAuthors[cur]) {
            closure.include(*objectAuthors[cur]);
        }
    }

    out.visitOrder = queue;
    out.keptSlots.reserve(queue.size());
    for (u32 i = 0u; i < static_cast<u32>(n); ++i) {
        if (!wanted[i]) continue;
        out.keptSlots.push_back(i);
        const u32 par = nodes[i].parent;
        if (par < n && !wanted[par]) {
            out.promotedRoots.push_back(i);
            if ((nodes[i].flags & kExportNodeOwnMaterial) == 0u) {
                out.inheritMatFor.push_back(i);
            }
        }
    }

    const auto selectedRoot = closure.selected();
    const auto ordered = editor::author::orderedAuthorRecords(selectedRoot);
    out.keptRootAuthorRecordIds.reserve(ordered.size());
    for (const auto* rec : ordered) {
        out.keptRootAuthorRecordIds.push_back(rec->id);
    }
    out.keptRootRetiredIds.assign(selectedRoot.retired.begin(), selectedRoot.retired.end());
    std::sort(out.keptRootRetiredIds.begin(), out.keptRootRetiredIds.end());
    return Status::Ok;
}

Status encodeShareUrl(std::span<const u8> rawHashBytes,
                      std::string_view baseUrl,
                      std::string& outUrl,
                      std::string* outError) {
    outUrl.clear();
    if (rawHashBytes.empty()) {
        if (outError) *outError = "HASH payload is empty";
        return Status::InvalidArgument;
    }
    std::vector<u8> packed;
    if (!io::gzipCompress(rawHashBytes, packed)) {
        if (outError) *outError = "Failed to compress scene for share link";
        return Status::InvalidArgument;
    }
    if (packed.size() > kSharePackedLimitBytes) {
        if (outError) *outError = "Scene exceeds the 16 MiB share-link payload limit; save the HASH file instead.";
        return Status::PayloadLimitExceeded;
    }
    outUrl.reserve(baseUrl.size() + 12u + ((packed.size() + 2u) / 3u) * 4u);
    outUrl.append(baseUrl);
    outUrl.append("#scene=v1.");
    outUrl.append(encodeBase64Url(packed));
    return Status::Ok;
}

Status decodeShareUrl(std::string_view input,
                      u8 mode,
                      std::vector<u8>& outRawHashBytes,
                      std::string* outError) {
    outRawHashBytes.clear();
    ShareParsed parsed{};
    if (!parseShareFragment(input, mode, parsed)) {
        if (outError) *outError = "Invalid or unsupported scene link";
        return Status::InvalidShareLink;
    }
    // Check base64 text size before allocating decoded buffer.
    constexpr size_t maxEncodedChars = ((kSharePackedLimitBytes + 2u) / 3u) * 4u;
    if (parsed.payload.size() > maxEncodedChars) {
        if (outError) *outError = "Scene link exceeds the 16 MiB packed payload limit";
        return Status::PayloadLimitExceeded;
    }
    if (mode == 1u) {
        // Strict web legacy #hash= token: canonical base64url alphabet only (no whitespace/padding).
        for (const unsigned char c : parsed.payload) {
            const bool okChar = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                                (c >= '0' && c <= '9') || c == '-' || c == '_';
            if (!okChar) {
                if (outError) *outError = "Invalid or unsupported scene link";
                return Status::InvalidShareLink;
            }
        }
    }
    std::vector<u8> bytes;
    const Base64Kind kind = (parsed.versioned || mode == 1u) ? Base64Kind::ShareV1 : Base64Kind::LegacyShare;
    if (!decodeBase64Any(parsed.payload, bytes, kind)) {
        if (outError) *outError = "Invalid or unsupported scene link";
        return Status::InvalidShareLink;
    }
    if (bytes.size() > kSharePackedLimitBytes) {
        if (outError) *outError = "Scene link exceeds the 16 MiB packed payload limit";
        return Status::PayloadLimitExceeded;
    }
    const bool isGzip = bytes.size() >= 2u && bytes[0] == 0x1Fu && bytes[1] == 0x8Bu;
    if (parsed.versioned && !isGzip) {
        if (outError) *outError = "Invalid or unsupported scene link";
        return Status::InvalidShareLink;
    }
    if (isGzip) {
        if (bytes.size() < 18u || (bytes[3] & 0xE0u) != 0u) {
            if (outError) *outError = "Invalid or unsupported scene link";
            return Status::InvalidShareLink;
        }
        std::string gzErr;
        if (!io::gzipDecompress(bytes, outRawHashBytes, kShareUnpackedLimitBytes, &gzErr)) {
            const bool isLimit = gzErr.find("limit") != std::string::npos ||
                                 gzErr.find("exceed") != std::string::npos ||
                                 gzErr.find("too large") != std::string::npos;
            if (outError) *outError = gzErr.empty() ? (isLimit ? "Unpacked scene link exceeds 512 MiB" : "Invalid or corrupt compressed scene link") : gzErr;
            return isLimit ? Status::PayloadLimitExceeded : Status::InvalidShareLink;
        }
    } else {
        outRawHashBytes = std::move(bytes);
    }
    return Status::Ok;
}

} // namespace frame::hash::plan

#include "io/hash_plan.hpp"
#include "scene/scene_data.hpp"

#include "core/base64.hpp"
#include "core/expansion_budget.hpp"
#include "core/sha256.hpp"
#include "io/gzip_codec.hpp"
#include "io/hash_codec.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <unordered_map>
#include <unordered_set>

namespace frame::hash::plan {

namespace {

static_assert(K::ownerSlots.size() <= 32); // IndexDiffRow::fieldMask

inline constexpr std::array<Guid128, 7> kNativeGlobalKeys = {
    K::version, K::all, K::parameters, K::camera, K::units, K::materials, K::assets,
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
    if (input.empty() || mode > 2u) return false;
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

Status decodeShareToken(std::string_view input, u8 mode, std::vector<u8>& bytes, bool& requireGzip) {
    bytes.clear();
    ShareParsed parsed{};
    if (!parseShareFragment(input, mode, parsed)) return Status::InvalidShareLink;
    requireGzip = parsed.versioned;
    const auto kind = (requireGzip || mode == 1u) ? Base64Kind::ShareV1 : Base64Kind::LegacyShare;
    const size_t reserve = parsed.payload.size() / 4 * 3 + 2;
    if (reserve > bytes.max_size() || reserve > ExpansionBudget::remainingBytes()) return Status::StorageUnavailable;
    return decodeBase64Any(parsed.payload, bytes, kind) ? Status::Ok : Status::InvalidShareLink;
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
    case Status::StorageUnavailable:   return "LIMIT";
    case Status::NotFound:             return "NOT_FOUND";
    }
    return "INVALID_ARGUMENT";
}

std::string_view ownerDiffFieldName(u32 bitIndex) noexcept {
    return bitIndex < K::ownerSlots.size() ? K::canonicalKeys[K::ownerSlots[bitIndex]].name : std::string_view{};
}

std::string_view globalKeyFieldName(u8 globalIdx) noexcept {
    return globalIdx < K::canonicalKeys.size() ? K::canonicalKeys[globalIdx].name : std::string_view{"asset or property"};
}

bool validLightRecord(std::span<const f64> light, bool pointRadius) {
    return light.size() == 3 && light[0] >= 0 && light[0] <= maxLightPercent &&
           light[1] >= 1000 && light[1] <= 40000 &&
           light[2] >= 0 && light[2] <= LightParams::maxRadius(pointRadius ? LightKind::Point : LightKind::Directional);
}

const char* meshLayoutError(u64 positionBytes, u64 indexBytes, i64 uvBytes,
                            i64 maxIndex, u64 requiredTriangles) noexcept {
    if (!positionBytes || positionBytes % 12 || !indexBytes || indexBytes % 12 || maxIndex < -1 ||
        (maxIndex >= 0 && static_cast<u64>(maxIndex) >= positionBytes / 12))
        return "Invalid HASH geometry";
    if (uvBytes != -1 && (uvBytes < 0 || uvBytes % 24 || static_cast<u64>(uvBytes) / 24 != indexBytes / 12))
        return "Invalid imported UV coordinates";
    if (requiredTriangles > indexBytes / 12) return "HASH polygon selection exceeds its mesh";
    return nullptr;
}

static bool validTextureSource(const AssetMeta& asset) noexcept {
    if (asset.imageBytes) return !asset.path && *asset.imageBytes != 0;
    if (!asset.path || asset.path->empty() || asset.path->contains('\0')) return false;
    const auto path = *asset.path;
    const auto starts = [&](std::string_view lower) {
        if (path.size() < lower.size()) return false;
        for (size_t i = 0; i < lower.size(); ++i) {
            char c = path[i];
            if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
            if (c != lower[i]) return false;
        }
        return true;
    };
    return !starts("blob:") && !starts("javascript:") && !starts("data:");
}

Status validateHashDocumentPlan(const GlobalMeta& global,
                                std::span<const ObjectMetaRow> objects,
                                std::span<const PluginRecordDecl> pluginRecords,
                                std::span<const MaterialMeta> materials,
                                std::span<const AssetMeta> assets,
                                std::span<const TagMeta> tags,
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
        if ((o.bits & kObjHasLight) && (o.lightCount != 3 || !validLightRecord(o.light, o.pointRadius)))
            return failObj(Status::InvalidMetadata, "Invalid HASH projection or light");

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

    const auto badAppearance = [&](const char* reason) {
        if (outError) *outError = reason;
        return Status::InvalidMetadata;
    };
    std::unordered_set<Guid128, Guid128Hash> matSet, assetSet;
    std::unordered_map<Guid128, u32, Guid128Hash> tagSet;
    if (!assets.empty()) assetSet.reserve(assets.size());
    for (const auto& asset : assets) {
        if (!asset.id.isValid() || ownerToSlot.contains(asset.id) || !assetSet.insert(asset.id).second)
            return badAppearance("Invalid HASH material library");
        if (!validTextureSource(asset)) return badAppearance("Invalid HASH texture source");
    }
    if (!materials.empty()) matSet.reserve(materials.size());
    for (const auto& m : materials) {
        if (!m.id.isValid() || ownerToSlot.contains(m.id) || !matSet.insert(m.id).second)
            return badAppearance("Invalid HASH material library");
        if (assetSet.contains(m.id)) return badAppearance("Conflicting HASH appearance identifiers");
        if (m.name.contains('\0') || (m.hasMaps && m.maps.size() < 2))
            return badAppearance("Invalid HASH material parameters");
        for (Guid128 ref : m.maps.first(std::min<size_t>(m.maps.size(), kMapSlotCount)))
            if (ref.isValid() && !global.allowExternalMapRefs && !assetSet.contains(ref))
                return badAppearance("Invalid HASH material parameters");
    }
    if (!tags.empty()) tagSet.reserve(tags.size());
    out.tagRoles.reserve(tags.size());
    u32 lastUv = kInvalidU32, lastOwner = 0;
    for (const auto& t : tags) {
        if (t.owner >= objects.size() || t.owner < lastOwner)
            return badAppearance("Invalid HASH tag list");
        lastOwner = t.owner;
        if (!t.id.isValid() || ownerToSlot.contains(t.id) || matSet.contains(t.id) || assetSet.contains(t.id))
            return badAppearance("Conflicting HASH tag identifier");
        const auto [it, inserted] = tagSet.try_emplace(t.id, t.owner);
        if (!inserted) return badAppearance(it->second == t.owner ? "Invalid HASH tag list" : "Conflicting HASH tag identifier");
        const bool mesh = objects[t.owner].rawType == 1;
        if (t.references) {
            if (*t.references != 1 || !matSet.contains(t.material) || t.uvType ||
                (t.maskBytes && (!mesh || !*t.maskBytes || *t.maskBytes > UINT64_MAX / 8)))
                return badAppearance("Invalid HASH material tag");
            if (t.maskBytes) {
                // An all-zero final byte still occupies the first triangle of its byte.
                const u64 needed = (*t.maskBytes - 1) * 8 + std::max<unsigned>(1, std::bit_width(t.maskTail));
                if (out.requiredTriangles.empty()) out.requiredTriangles.resize(objects.size());
                auto& required = out.requiredTriangles[t.owner];
                required = std::max(required, needed);
            }
            out.tagRoles.push_back(t.maskBytes ? TagRole::Masked : TagRole::Material);
        } else if (t.uvType || t.maskBytes) {
            if (!t.uvType || *t.uvType != static_cast<u8>(RecordType::Float32) ||
                !mesh || t.maskBytes || t.owner == lastUv)
                return badAppearance("Invalid HASH UV tag");
            lastUv = t.owner;
            out.tagRoles.push_back(TagRole::UV);
        } else {
            out.tagRoles.push_back(TagRole::Missing);
        }
    }

    if (!pluginAddresses.empty()) {
        for (const Guid128& addr : pluginAddresses) {
            const auto overlaps = [&](const auto& owners, const auto& fields) {
                for (const auto& field : fields) if (owners.contains(address(addr, field))) return true;
                return false;
            };
            if (std::ranges::find(kNativeGlobalKeys, addr) != kNativeGlobalKeys.end() ||
                overlaps(ownerToSlot, K::ownerFields) || overlaps(matSet, K::materialFields) ||
                overlaps(assetSet, K::assetFields) || overlaps(tagSet, K::tagFields)) {
                if (outError) *outError = "Plugin record overlaps a native property";
                return Status::PluginAddressOverlap;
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
        groups.append(sha256Hex(reinterpret_cast<const u8*>(chunk.data()), chunk.size()));
    }
    return sha256Hex(reinterpret_cast<const u8*>(groups.data()), groups.size());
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
        for (u32 fi = 0u; fi < K::ownerFields.size(); ++fi) {
            const Guid128 addr = address(owner, K::ownerFields[fi]);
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
        outDiff.push_back({rid, DiffAction::Record, K::keySlot(rid), 0u});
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
    constexpr std::string_view fragment = "#scene=v1.";
    if (baseUrl.size() <= outUrl.max_size() - fragment.size()) {
        outUrl.append(baseUrl);
        outUrl.append(fragment);
        outUrl = encodeBase64Url(packed, outUrl);
        if (!outUrl.empty()) return Status::Ok;
    }
    if (outError) *outError = "Insufficient storage for scene link";
    return Status::StorageUnavailable;
}

Status decodeShareUrl(std::string_view input,
                      u8 mode,
                      std::vector<u8>& outRawHashBytes,
                      std::string* outError) {
    outRawHashBytes.clear();
    std::vector<u8> bytes;
    bool requireGzip = false;
    const auto status = decodeShareToken(input, mode, bytes, requireGzip);
    if (status != Status::Ok) {
        if (outError) *outError = status == Status::StorageUnavailable
            ? "Insufficient storage for scene link" : "Invalid or unsupported scene link";
        return status;
    }
    if (requireGzip || (bytes.size() >= 2 && bytes[0] == 0x1F && bytes[1] == 0x8B)) {
        const auto available = std::min<u64>(outRawHashBytes.max_size(), ExpansionBudget::remainingBytes());
        if (!available) {
            if (outError) *outError = "Insufficient storage for unpacked scene";
            return Status::StorageUnavailable;
        }
        if (!io::gzipDecompress(bytes, outRawHashBytes, available, outError)) return Status::InvalidShareLink;
    } else {
        outRawHashBytes = std::move(bytes);
    }
    return Status::Ok;
}

} // namespace frame::hash::plan

bool frame::hash::decodeBase64Url(std::string_view input, std::vector<u8>& outBytes) {
    bool versioned = false;
    return plan::decodeShareToken(input, 0u, outBytes, versioned) == plan::Status::Ok;
}

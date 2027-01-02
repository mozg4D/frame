#include "frame_ai_internal.hpp"
#include "core/sha256.hpp"
#include "editor/author_contract.hpp"
#include "editor/collab_contract.hpp"
#include "editor/creation_edit.hpp"
#include "editor/convert_edit.hpp"
#include "editor/fields_contract.hpp"
#include "editor/scene_creation.hpp"
#include "editor/ungroup.hpp"
#include "editor/inspection.hpp"
#include "geometry/cage_resolver.hpp"
#include "io/file_policy.hpp"
#include "io/hash_plan.hpp"
#include "scene/lighting.hpp"
#include <charconv>
#include <chrono>

namespace frame::editor {

using namespace ai_detail;

bool buildSubsetSceneForIds(const SceneStore& scene,
                            const std::vector<EntityId>& filterIds,
                            SceneStore& subset,
                            std::string& outErr) {
    const u32 n = scene.count();
    std::vector<hash::plan::ExportNodeRow> rows(n);
    std::vector<u32> extraRefs;
    std::vector<const AuthorEnvelope*> objAuthors(n, nullptr);
    std::unordered_map<Guid128, u32, Guid128Hash> byGuid;
    byGuid.reserve(n * 2u + 1u);
    for (u32 i = 0u; i < n; ++i) {
        byGuid.try_emplace(scene.guids()[i], i);
    }
    const auto resolveSlot = [&](const Guid128& g) -> u32 {
        if (!g.isValid()) return kInvalidU32;
        auto it = byGuid.find(g);
        return (it != byGuid.end()) ? it->second : kInvalidU32;
    };

    for (u32 i = 0u; i < n; ++i) {
        const EntityId id = scene.entityIds()[i];
        auto& row = rows[i];
        row.id = scene.guids()[i];
        const EntityId par = scene.parentOf(id);
        row.parent = (par.isValid() && scene.isAlive(par)) ? scene.toDense(par) : kInvalidU32;
        if (const auto* ip = scene.instanceParams(id); ip && ip->sourceGuid.isValid()) {
            row.instanceSource = resolveSlot(ip->sourceGuid);
        }
        if (const auto* tp = scene.targetParams(id); tp && tp->targetGuid.isValid()) {
            row.targetRef = resolveSlot(tp->targetGuid);
        }
        if (const auto* cp = scene.clonerParams(id); cp && cp->targetGuid.isValid()) {
            row.clonerTarget = resolveSlot(cp->targetGuid);
        }
        if (scene.materialIds()[i] != kInvalidU32) {
            row.flags |= hash::plan::kExportNodeOwnMaterial;
        }
        row.extraRefOffset = static_cast<u32>(extraRefs.size());
        if (const auto* pt = scene.physicsTag(id)) {
            for (const Guid128& cg : pt->colliderEntityGuids) {
                if (const u32 s = resolveSlot(cg); s != kInvalidU32) extraRefs.push_back(s);
            }
        }
        row.extraRefCount = static_cast<u32>(extraRefs.size()) - row.extraRefOffset;
        objAuthors[i] = scene.authorData().find(scene.guids()[i]);
    }

    std::vector<u32> requestedSlots;
    requestedSlots.reserve(filterIds.size());
    for (EntityId id : filterIds) {
        if (!id.isValid() || !scene.isAlive(id)) {
            outErr = "Entity not alive in ids filter";
            return false;
        }
        requestedSlots.push_back(scene.toDense(id));
    }

    hash::plan::ExportSubsetResult plan{};
    if (hash::plan::planExportSubset(rows, extraRefs, requestedSlots,
                                     scene.authorData().find({}), objAuthors, plan, &outErr) != hash::plan::Status::Ok) {
        return false;
    }

    for (const auto& ta : scene.textureAssets()) subset.addTextureAsset(ta);
    for (const auto& m : scene.materials()) subset.addMaterial(m);
    subset.setSavedDisplayUnit(scene.savedDisplayUnit());
    subset.setSavedRescaleUnit(scene.savedRescaleUnit());
    subset.setSavedShadingMode(scene.savedShadingMode());
    subset.setSavedActiveViewIndex(scene.savedActiveViewIndex());
    subset.setSavedSingleView(scene.savedSingleView());
    for (u8 vi = 0; vi < 4u; ++vi) subset.setSavedViewShading(vi, scene.savedViewShading(vi));

    std::unordered_set<u32> keptSlotSet(plan.keptSlots.begin(), plan.keptSlots.end());
    std::unordered_set<u32> promotedSet(plan.promotedRoots.begin(), plan.promotedRoots.end());
    std::unordered_set<u32> inheritMatSet(plan.inheritMatFor.begin(), plan.inheritMatFor.end());

    std::unordered_set<Guid128, Guid128Hash> keepGuids;
    std::vector<EntityId> orderedKept;
    orderedKept.reserve(plan.keptSlots.size());
    for (const Guid128& g : scene.orderedGuids()) {
        const EntityId eid = scene.findByGuid(g);
        if (eid.isValid() && keptSlotSet.contains(scene.toDense(eid))) {
            keepGuids.insert(g);
            orderedKept.push_back(eid);
        }
    }
    for (EntityId eid : orderedKept) {
        const u32 slot = scene.toDense(eid);
        EntitySnapshot snap = scene.snapshotEntity(eid);
        if (promotedSet.contains(slot)) {
            snap.parentGuid = Guid128{};
            snap.local = scene.liveWorldFrame(slot);
            if (inheritMatSet.contains(slot) && snap.materialId == kInvalidU32) {
                const u32 effMat = scene.effectiveMaterialId(eid);
                if (effMat != kInvalidU32 && effMat < scene.materials().size()) {
                    snap.materialId = effMat;
                }
            }
        }
        subset.restoreEntitySnapshot(snap);
    }
    if (const auto* rootEnv = scene.authorData().find({}); rootEnv && (!plan.keptRootAuthorRecordIds.empty() || !plan.keptRootRetiredIds.empty())) {
        AuthorEnvelope subsetRoot{};
        subsetRoot.version = rootEnv->version;
        subsetRoot.revision = rootEnv->revision;
        for (const std::string& rid : plan.keptRootAuthorRecordIds) {
            if (auto it = rootEnv->records.find(rid); it != rootEnv->records.end()) {
                subsetRoot.records.emplace(rid, it->second);
            }
        }
        for (const std::string& rid : plan.keptRootRetiredIds) {
            subsetRoot.retired.insert(rid);
        }
        if (!subsetRoot.records.empty() || !subsetRoot.retired.empty()) subset.authorData().restoreEnvelope({}, std::move(subsetRoot));
    }
    subset.animation().timeline() = scene.animation().timeline();
    for (const auto& tr : scene.animation().tracks()) {
        if (keepGuids.contains(tr.targetGuid) || subset.findMaterialByGuid(tr.targetGuid) != kInvalidU32) {
            subset.animation().tracksMut().push_back(tr);
        }
    }
    for (const auto& pt : scene.animation().pointTracks()) {
        if (keepGuids.contains(pt.targetGuid)) subset.animation().pointTracksMut().push_back(pt);
    }
    for (const auto& [bg, binding] : scene.animation().pointBindings()) {
        if (keepGuids.contains(bg)) subset.animation().pointBindingsMut()[bg] = binding;
    }
    JobSystem jobs(1);
    subset.evaluateHierarchy(jobs);
    return true;
}

static FrameValue selectedHashes(const SceneStore& scene) {
    auto list = reply::array(scene.selectedCount());
    for (const auto id : scene.selectionOrder()) reply::item(list, scene.guids()[scene.toDense(id)].toHex());
    return list;
}

static FrameValue primaryHash(const SceneStore& scene) {
    FrameValue value;
    const auto primary = scene.selectedEntity();
    if (scene.isAlive(primary)) reply::assign(value, scene.guids()[scene.toDense(primary)].toHex());
    return value;
}

FrameValue objectSelectionValue(const SceneStore& scene) {
    auto out = reply::object(7);
    reply::field(out, "mode", "object");
    reply::field(out, "scope", "objects");
    reply::field(out, "count", scene.selectedCount());
    reply::field(out, "primary", primaryHash(scene));
    auto ids = selectedHashes(scene);
    reply::field(out, "objects", ids);
    reply::field(out, "ids", std::move(ids));
    reply::field(out, "components", reply::array());
    return out;
}

FrameValue liveSelectionValue(const SceneStore& scene, std::string_view mode,
                              std::string_view scope, std::span<const std::string> components,
                              std::optional<bool> changed) {
    auto out = reply::object(7);
    reply::field(out, "scope", mode == "object" ? "objects" : scope);
    reply::field(out, "mode", mode);
    reply::field(out, "count", scene.selectedCount());
    reply::field(out, "primary", primaryHash(scene));
    reply::field(out, "objects", selectedHashes(scene));
    if (changed) reply::field(out, "changed", *changed);
    reply::field(out, "components", reply::list(components));
    return out;
}

bool ai_detail::setPlantProperty(plants::PlantParams& p, std::string_view key, const FrameValue& value) {
    if ((key == "type" || key == "preset") && value.kind == FrameValue::Kind::String) {
        plants::PlantPreset preset;
        if (!plants::tryParsePlantPreset(value.strVal, preset) || preset == p.preset) return false;
        auto next = plants::defaultPlantParams(preset, p.unitScale);
        next.seed = p.seed;
        next.growth = p.growth;
        next.dayOfYear = p.dayOfYear;
        next.density = p.density;
        next.twigThickness = p.twigThickness;
        next.creaseAngleDeg = p.creaseAngleDeg;
        p = std::move(next);
        return true;
    }
    auto assign = [](auto& dest, const auto& v) {
        if (dest == v) return false;
        dest = v;
        return true;
    };
    if (key == "detail" && value.kind == FrameValue::Kind::String) return assign(p.detail, value.strVal);
    if (!value.isNumber()) return false;
    const f64 v = value.asNumber();
    if (!std::isfinite(v)) return false;
    if (key == "seed" || key == "trunks") {
        if (v < (key == "seed" ? 0 : 1) || v > UINT32_MAX || std::floor(v) != v) return false;
        return assign(key == "seed" ? p.seed : p.trunks, static_cast<u32>(v));
    }
    if (key == "height") return assign(p.heightMm, v);
    if (key == "spread") return assign(p.spread, v);
    if (key == "conifer shape") return assign(p.coniferShape, v);
    if (key == "branching") return assign(p.branching, v);
    if (key == "crookedness") return assign(p.crookedness, v);
    if (key == "trunk thickness") return assign(p.trunkThickness, v);
    if (key == "growth") return assign(p.growth, v);
    if (key == "day of year") return assign(p.dayOfYear, v);
    if (key == "twig thickness") return assign(p.twigThickness, v);
    if (key == "leaf density" || key == "density") return assign(p.density, v);
    if (key == "leaf slenderness") return assign(p.leafSlenderness, v);
    return false;
}

namespace {

constexpr i64 kMaxSafeJsInt = 9007199254740991ll;

bool hasNonWhitespace(std::string_view s) noexcept {
    for (unsigned char c : s) {
        if (c > 0x20u) return true;
    }
    return false;
}

bool hasAsciiControl(std::string_view s) noexcept {
    for (unsigned char c : s) {
        if (c < 0x20u) return true;
    }
    return false;
}

std::string_view pathLeafName(std::string_view p) noexcept {
    const size_t slash = p.find_last_of("/\\");
    return (slash == std::string_view::npos) ? p : p.substr(slash + 1u);
}

bool endsWithIgnoreCaseAscii(std::string_view s, std::string_view suffix) noexcept {
    return s.size() >= suffix.size() &&
           frame::iequalsAscii(s.substr(s.size() - suffix.size()), suffix);
}

bool parseLoopbackFileHostUrl(std::string_view raw, std::string& outCanonical) {
    outCanonical.clear();
    while (!raw.empty() && static_cast<unsigned char>(raw.front()) <= 0x20u) raw.remove_prefix(1u);
    while (!raw.empty() && static_cast<unsigned char>(raw.back()) <= 0x20u) raw.remove_suffix(1u);
    if (raw.size() < 7u || !frame::iequalsAscii(raw.substr(0u, 7u), "http://")) return false;
    std::string_view rest = raw.substr(7u);
    constexpr std::string_view kHostPrefix = "127.0.0.1:";
    if (!rest.starts_with(kHostPrefix)) return false;
    rest.remove_prefix(kHostPrefix.size());
    const size_t slash = rest.find('/');
    if (slash == std::string_view::npos || slash == 0u) return false;
    const std::string_view portSv = rest.substr(0u, slash);
    u32 port = 0u;
    for (char ch : portSv) {
        if (ch < '0' || ch > '9') return false;
        port = port * 10u + static_cast<u32>(ch - '0');
        if (port > 65535u) return false;
    }
    if (port == 0u || port == 80u) return false;
    if (rest.substr(slash) != "/frame-file/v1/") return false;
    outCanonical = "http://127.0.0.1:" + std::to_string(port) + "/frame-file/v1/";
    return true;
}

bool isLowerHex64(std::string_view s) noexcept {
    if (s.size() != 64u) return false;
    for (char ch : s) {
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))) return false;
    }
    return true;
}

bool patchPlant(plants::PlantParams& p, const FrameValue& params) {
    const FrameValue* type = params.findKey("type");
    if (!type) type = params.findKey("preset");
    bool changed = type && setPlantProperty(p, "type", *type);
    for (const auto& [key, value] : params.objectVal)
        if (key != "type" && key != "preset") changed |= setPlantProperty(p, key, value);
    return changed;
}

InspectionKind inspectionKind(EntityKind kind) {
    switch (kind) {
        case EntityKind::Group: return InspectionKind::Group;
        case EntityKind::Target: return InspectionKind::Target;
        case EntityKind::Instance: return InspectionKind::Instance;
        case EntityKind::Spline: case EntityKind::ParamSpline: case EntityKind::ParamSolid:
        case EntityKind::SplinePatch: case EntityKind::Extrude: case EntityKind::Sweep:
        case EntityKind::Lathe: case EntityKind::Boolean: case EntityKind::Unite:
            return InspectionKind::Shape;
        default: return InspectionKind::Other;
    }
}

// A published file definition is represented by its mesh. Local instances
// use the same source graph for interactive requests and direct commands.
bool acceptsShapeInput(const SceneStore& scene, EntityId id) {
    // A valid chain can visit at most one entry per scene object.
    for (u32 left = scene.count(); left > 0 && scene.isAlive(id); --left) {
        const u32 slot = scene.toDense(id);
        const auto kind = inspectionKind(scene.kinds()[slot]);
        if (kind != InspectionKind::Instance)
            return kind == InspectionKind::Shape || kind == InspectionKind::Group;
        const auto* ip = scene.instanceParams(id);
        if (!ip) return false;
        if (!ip->externalFile.empty()) return scene.meshIndices()[slot] != kInvalidU32;
        if (!ip->sourceGuid.isValid()) return false;
        id = scene.findByGuid(ip->sourceGuid);
    }
    return false;
}

// Borrow each published local box. Never traverse a mesh again per ancestor.
void addLocalBox(InspectionRow& row, const auto& box, const Mat4d& world) {
    PointBounds bounds;
    bounds.addBox(world, box);
    if (bounds.empty()) return;
    bounds.min = bounds.min * 1000;
    bounds.max = bounds.max * 1000;
    if (row.geometry) {
        bounds.add({row.min[0], row.min[1], row.min[2]});
        bounds.add({row.max[0], row.max[1], row.max[2]});
    }
    row.min = {bounds.min.x, bounds.min.y, bounds.min.z};
    row.max = {bounds.max.x, bounds.max.y, bounds.max.z};
    row.geometry = 1;
}

void addSplineBox(InspectionRow& row, const SplineCageData& cage, const Mat4d& world) {
    SplineCageData::Bounds display;
    cage.controlBounds(&display);
    addLocalBox(row, display, world);
}

void addOwnerBox(InspectionRow& row, const SceneStore& scene, const std::vector<CanonicalMesh>* meshes,
                 u32 slot, bool branch = false) {
    const auto owner = scene.entityIds()[slot];
    const auto mi = scene.meshIndices()[slot];
    const auto& world = scene.worldTransforms()[slot];
    HostMeshMeta meta{};
    const bool hasDesktopMesh = meshes && mi < meshes->size() && !(*meshes)[mi].positions.empty();
    const bool hasHostMesh    = !meshes && scene.resolveMeshMeta(mi, meta) && meta.vertexCount > 0u;
    const bool mesh = hasDesktopMesh || hasHostMesh;
    if (const auto* rs = scene.resolvedSplineSummary(owner); mesh && rs && rs->controls.valid())
        addLocalBox(row, rs->controls, world);
    else if (!mesh) {
        if (const auto* sd = scene.splineData(owner)) addSplineBox(row, sd->cage, world);
    }
    if (hasDesktopMesh && (branch || !row.geometry)) {
        const auto& cm = (*meshes)[mi];
        addLocalBox(row, cm.bounds, cm.placedFrame(world));
    } else if (hasHostMesh && (branch || !row.geometry)) {
        addLocalBox(row, meta.localBounds, scene.meshPlacedFrame(mi, world));
    }
}

bool describesBranch(EntityKind kind) { return inspectionBranch(inspectionKind(kind)); }

// An editable owner can survive deletion of its last face. Only published
// leaves participate in the instance descriptor, bounds and mesh queries.
bool visitInspectionMeshes(const SceneStore& scene, const std::vector<CanonicalMesh>* meshes,
                           EntityId owner, std::vector<EvaluatedOccurrence>& scratch, auto&& visit) {
    scratch.clear();
    if (!scene.collectGeneratorOccurrencesFor(owner, scratch, true)) return false;
    for (const auto& occ : scratch) {
        if (meshes) {
            if (occ.meshIndex >= meshes->size() || (*meshes)[occ.meshIndex].positions.empty()) continue;
            if (!visit(occ, (*meshes)[occ.meshIndex].bounds)) break;
        } else {
            HostMeshMeta meta{};
            if (!scene.resolveMeshMeta(occ.meshIndex, meta) || !meta.vertexCount) continue;
            if (!visit(occ, meta.localBounds)) break;
        }
    }
    return true;
}

struct OccurrenceInspection {
    InspectionRow box;
    u32 first = kInvalidU32;
    void read(const SceneStore& scene, const std::vector<CanonicalMesh>* meshes, EntityId owner,
              std::vector<EvaluatedOccurrence>& scratch) {
        if (!visitInspectionMeshes(scene, meshes, owner, scratch, [&](const auto& occ, const auto& bounds) {
            if (first == kInvalidU32) first = occ.meshIndex;
            addLocalBox(box, bounds, occ.world);
            return true;
        })) return;
        if (scene.kinds()[scene.toDense(owner)] == EntityKind::Instance) {
            const auto previous = box;
            if (!scene.visitProfileCages(EntityId::invalid(), owner, [&](const SplineCageData& cage, const Mat4d& world) {
                addSplineBox(box, cage, world);
            })) box = previous;
        }
    }
};

struct SceneInspection {
    std::unordered_map<u32, OccurrenceInspection> occurrences;
    std::vector<u32> order, index;
    std::unordered_map<u32, u32> branch;
    std::vector<InspectionRow> rows;

    u32 rank(u32 slot) const {
        if (slot < index.size()) return index[slot];
        const auto pos = branch.find(slot);
        return pos == branch.end() ? kInvalidU32 : pos->second;
    }

    bool read(const SceneStore& scene, const std::vector<CanonicalMesh>* meshes,
              const ViewportCamera& camera, u32 height, std::span<const EntityId> replies = {},
              bool freshOwner = false) {
        const auto& kinds = scene.kinds();
        if (replies.empty()) {
            order = scene.authoredSlots();
            if (std::none_of(kinds.begin(), kinds.end(), describesBranch)) return true;
            index.resize(order.size());
            for (u32 i = 0; i < order.size(); ++i) index[order[i]] = i;
        } else {
            // Hierarchy commands return disjoint roots. Read their branches
            // once, preserving authored sibling order and omitting ancestors.
            const auto append = [&](u32 slot) {
                if (branch.emplace(slot, static_cast<u32>(order.size())).second) order.push_back(slot);
            };
            for (auto id : replies) {
                const u32 slot = scene.toDense(id);
                if (describesBranch(kinds[slot])) append(slot);
            }
            if (order.empty()) return true;
            if (!freshOwner) {
                for (size_t i = 0; i < order.size(); ++i)
                    for (auto child : scene.childrenOf(scene.entityIds()[order[i]])) append(scene.toDense(child));
            }
        }
        rows.resize(order.size());
        std::vector<EvaluatedOccurrence> scratch;
        for (u32 i = 0; i < order.size(); ++i) {
            const u32 slot = order[i], parent = scene.parentSlots()[slot];
            auto& row = rows[i];
            if (occurrenceOwner(kinds[slot])) {
                auto& data = occurrences[slot];
                data.read(scene, meshes, scene.entityIds()[slot], scratch);
                row = data.box;
            }
            if (parent != kInvalidU32) row.parent = rank(parent);
            row.kind = inspectionKind(kinds[slot]);
            const auto& world = scene.worldTransforms()[slot];
            if (inspectionBranch(row.kind)) {
                const auto p = world.translationVec();
                const auto mm = scene.worldFrames()[slot].millimetres().translationVec();
                row.min = {mm.x, mm.y, mm.z};
                row.max[0] = camera.worldPerPixelAt(p, height) * 1000.0;
            } else if (row.parent != kInvalidU32 && !row.geometry) addOwnerBox(row, scene, meshes, slot, true);
        }
        return inspectGroups(rows);
    }
};

// Append directly to the command or scene buffer. Inspection rejects binary
// plugin data. Single-object replies omit that optional section as before.
// Single ordered projection for inspection and field reads. A one-key
// query borrows the descriptor and allocates only its requested string.
template<class Emit>
void visitParameters(const SceneStore& scene, const std::vector<CanonicalMesh>* meshes,
                     EntityId eid, std::string_view type, const Emit& param) {
    const auto slot = scene.toDense(eid);
    const auto k = scene.kinds()[slot];
    if (k == EntityKind::ParamSolid) {
        if (const auto* ps = scene.paramSolidDesc(eid)) {
            switch (ps->shape) {
            case SplineShapeType::Cube:
                param("size x", ps->exactSizeX.resolve(ps->sizeX, 1000.0));
                param("size y", ps->exactSizeY.resolve(ps->sizeY, 1000.0));
                param("size z", ps->exactSizeZ.resolve(ps->sizeZ, 1000.0));
                break;
            case SplineShapeType::Cylinder:
                param("diameter", ps->exactDiameter.resolve(ps->diameter, 1000.0));
                param("height", ps->exactHeight.resolve(ps->height, 1000.0));
                break;
            case SplineShapeType::Tube:
                param("outer diameter", ps->exactOuterDiameter.resolve(ps->outerDiameter, 1000.0));
                param("inner diameter", ps->exactInnerDiameter.resolve(ps->innerDiameter, 1000.0));
                param("height", ps->exactHeight.resolve(ps->height, 1000.0));
                break;
            case SplineShapeType::Sphere:
                param("diameter", ps->exactDiameter.resolve(ps->diameter, 1000.0));
                break;
            case SplineShapeType::Capsule:
                param("diameter", ps->exactDiameter.resolve(ps->diameter, 1000.0));
                param("cylinder height", ps->exactHeight.resolve(ps->height, 1000.0));
                param("total height", ps->exactTotalHeight.resolve(ps->totalHeight, 1000.0));
                break;
            case SplineShapeType::Nut:
            case SplineShapeType::Washer:
                param("type", ps->hardwareType);
                param("size", ps->hardwareSize);
                break;
            case SplineShapeType::Bolt:
                param("type", ps->hardwareType);
                param("size", ps->hardwareSize);
                param("length", ps->exactBoltLength.resolve(ps->boltLength, 1000.0));
                break;
            default: break;
            }
            if (fields::findNativeParam(type, "angle approximation"))
                param("angle approximation", ps->approxAngleDeg);
        }
    } else if (k == EntityKind::ParamSpline) {
        if (const auto* ps = scene.paramSplineDesc(eid)) {
            switch (ps->shape) {
            case SplineShapeType::Square:
                param("side 1", ps->exactSide1.resolve(ps->side1, 1000.0));
                param("side 2", ps->exactSide2.resolve(ps->side2, 1000.0));
                break;
            case SplineShapeType::Circle:
                param("diameter", ps->exactDiameter.resolve(ps->diameter, 1000.0));
                break;
            case SplineShapeType::Polyhedron:
                param("diameter", ps->exactDiameter.resolve(ps->diameter, 1000.0));
                param("faces", static_cast<f64>(ps->faces));
                break;
            case SplineShapeType::Text:
                param("text", ps->text);
                param("text height", ps->exactTextHeight.resolve(ps->textHeight, 1000.0));
                break;
            case SplineShapeType::Helix:
                param("start diameter", ps->exactStartDiameter.resolve(ps->startDiameter, 1000.0));
                param("end diameter", ps->exactEndDiameter.resolve(ps->endDiameter, 1000.0));
                param("pitch", ps->exactPitch.resolve(ps->pitch, 1000.0));
                param("turns", ps->turns);
                break;
            case SplineShapeType::Gear:
                param("teeth", static_cast<f64>(ps->teeth));
                param("module", ps->moduleMm);
                param("bore diameter", ps->exactBoreDiameter.resolve(ps->boreDiameter, 1000.0));
                break;
            case SplineShapeType::Pulley:
                param("profile", ps->pulleyProfile);
                param("teeth", static_cast<f64>(ps->teeth));
                param("bore diameter", ps->exactBoreDiameter.resolve(ps->boreDiameter, 1000.0));
                break;
            default: break;
            }
            if (fields::findNativeParam(type, "angle approximation"))
                param("angle approximation", ps->approxAngleDeg);
        }
    } else if (k == EntityKind::Spline) {
        if (const auto* sd = scene.splineData(eid)) {
            param("angle approximation", sd->approxAngleDeg);
        }
    } else if (k == EntityKind::SplinePatch) {
        if (const auto* sp = scene.splinePatchParams(eid)) {
            param("mode", sp->mode == SplinePatchMode::Organic ? "organic" : "cad");
            param("subdivision", static_cast<f64>(sp->subdiv));
            param("auto lod", sp->autoLod);
        }
    } else if (k == EntityKind::Extrude) {
        if (const auto* ep = scene.extrudeParams(eid)) {
            param("offset", ep->offsetMm());
            param("start cap", ep->capStart);
            param("end cap", ep->capEnd);
            param("start fillet", ep->startMm());
            param("end fillet", ep->endMm());
            param("start fillet type", ep->startBevelRound ? "round" : "flat");
            param("end fillet type", ep->endBevelRound ? "round" : "flat");
        }
    } else if (k == EntityKind::Lathe) {
        if (const auto* lp = scene.latheParams(eid)) param("angle", lp->angleDeg);
    } else if (k == EntityKind::Sweep) {
        if (const auto* sw = scene.sweepParams(eid)) param("movement", sw->parallelMovement ? "parallel" : "tangent");
    } else if (k == EntityKind::Boolean) {
        if (const auto* bp = scene.booleanParams(eid)) {
            const char* opName = (bp->op == cad::BooleanOp::Union) ? "union"
                               : (bp->op == cad::BooleanOp::Intersect) ? "intersect" : "subtract";
            param("op", opName);
        }
    } else if (k == EntityKind::Unite) {
        if (const auto* up = scene.uniteParams(eid)) {
            param("resolution", static_cast<f64>(up->resolution));
            param("smoothing", up->smoothingMm);
            param("optimize", static_cast<f64>(up->optimize));
            param("fast", up->fast);
        }
    } else if (k == EntityKind::Symmetry) {
        if (const auto* sy = scene.symmetryParams(eid)) {
            param("X", sy->axisX); param("Y", sy->axisY); param("Z", sy->axisZ);
            param("offset", sy->offset * 1000.0);
            param("weld", sy->weld);
            param("Morph symmetry", sy->morphSymmetry);
        }
    } else if (k == EntityKind::Cloner) {
        if (const auto* cp = scene.clonerParams(eid)) {
            const char* cmName = (cp->mode == ClonerMode::Linear) ? "linear"
                               : (cp->mode == ClonerMode::Radial) ? "radial"
                               : (cp->mode == ClonerMode::Surface) ? "object" : "matrix";
            param("type", cmName);
            param("count x", static_cast<f64>(cp->countX));
            param("count y", static_cast<f64>(cp->countY));
            param("count z", static_cast<f64>(cp->countZ));
            param("count", static_cast<f64>(cp->mode == ClonerMode::Linear ? cp->countX : cp->effectiveRadialOrObjectCount()));
            param("spacing x", cp->spacing.x * 1000.0);
            param("spacing y", cp->spacing.y * 1000.0);
            param("spacing z", cp->spacing.z * 1000.0);
            param("radius", cp->radius * 1000.0);
            param("angle", cp->endAngleDeg);
            param("object", cp->targetGuid.isValid() ? cp->targetGuid.toHex() : "Drop object");
            param("step", cp->splineStep * 1000.0);
            param("offset", cp->splineOffset * 1000.0);
            param("align", cp->splineAlignTangent ? "tangent" : "parallel");
            param("random position x", cp->randomPos.x * 1000.0);
            param("random position y", cp->randomPos.y * 1000.0);
            param("random position z", cp->randomPos.z * 1000.0);
            param("random angle x", cp->randomAngleDeg.x);
            param("random angle y", cp->randomAngleDeg.y);
            param("random angle z", cp->randomAngleDeg.z);
            param("random scale x", cp->randomScale.x);
            param("random scale y", cp->randomScale.y);
            param("random scale z", cp->randomScale.z);
            param("seed", static_cast<f64>(cp->seed));
            param("uniform scale", cp->uniformScale);
        }
    } else if (k == EntityKind::Instance) {
        if (const auto* ip = scene.instanceParams(eid)) {
            param("object", ip->sourceGuid.isValid() ? ip->sourceGuid.toHex() : "");
            param("file", ip->externalFile);
        }
    } else if (k == EntityKind::Target) {
        if (const auto* tp = scene.targetParams(eid)) {
            param("object", tp->targetGuid.isValid() ? tp->targetGuid.toHex() : "");
        }
    } else if (k == EntityKind::Camera) {
        if (const auto* cp = scene.cameraParams(eid)) {
            param("resolution x", static_cast<f64>(cp->resX));
            param("resolution y", static_cast<f64>(cp->resY));
            param("samples", static_cast<f64>(cp->samples));
            param("renderer", cp->usePathTracer ? "Path tracer" : "Viewport");
            param("realtime", cp->realtime ? "on" : "off");
            param("realtime during navigation", cp->realtimeDuringNav);
            param("environment", cp->environment);
            param("environment image", cp->envImagePath);
            param("fov", cp->fovDeg);
        }
    } else if (k == EntityKind::Light) {
        if (const auto* lp = scene.lightParams(eid)) {
            param("intensity", lp->percent());
            param("angular size", static_cast<f64>(lp->radius));
            param("temperature K", static_cast<f64>(lp->temperatureK));
            param("point", lp->kind == LightKind::Point);
            param("show helper", lp->showHelper);
        }
    } else if (k == EntityKind::Plant) {
        if (const auto* pp = scene.plantParams(eid)) {
            param("type", plants::plantPresetId(pp->preset));
            param("crease angle", pp->creaseAngleDeg);
            param("height", pp->heightMm);
            param("trunks", static_cast<f64>(pp->trunks));
            param("spread", pp->spread);
            param("conifer shape", pp->coniferShape);
            param("branching", pp->branching);
            param("crookedness", pp->crookedness);
            param("trunk thickness", pp->trunkThickness);
            param("growth", pp->growth);
            param("day of year", pp->dayOfYear);
            param("twig thickness", pp->twigThickness);
            param("leaf density", pp->density);
            param("leaf slenderness", pp->leafSlenderness);
            param("seed", static_cast<f64>(pp->seed));
            param("detail", pp->detail.empty() ? "procedural" : std::string_view(pp->detail));
        }
    } else if (k == EntityKind::StockAsset) {
        if (const auto* sap = scene.stockAssetParams(eid)) {
            param("crease angle", sap->creaseAngleDeg);
            if (sap->kind == "human") { param("type", sap->preset.empty() ? "man" : std::string_view(sap->preset)); param("pose", sap->pose.empty() ? "stand" : std::string_view(sap->pose)); }
            else { param("color preset", sap->preset.empty() ? "blue" : std::string_view(sap->preset)); }
        }
    } else if (k == EntityKind::Mesh) {
        const auto mi = scene.meshIndices()[slot];
        if (meshes && mi < meshes->size()) param("crease angle", (*meshes)[mi].creaseAngleDeg);
        else if (HostMeshMeta meta{}; scene.resolveMeshMeta(mi, meta)) param("crease angle", meta.creaseAngleDeg);
    }
}

void describeEntity(FrameValue& out, const SceneStore& scene, const std::vector<CanonicalMesh>* meshes,
                    EntityId eid, std::string_view hashHex, bool includeChildren, const std::string* storageHint,
                    const SceneInspection* inspection) {
    using reply::field;
    auto plugin = pluginAuthoring(scene, eid);
    const u32 sl = scene.toDense(eid);
    const EntityKind k = scene.kinds()[sl];
    const std::string type = ai_detail::objectType(scene, eid, plugin ? &*plugin : nullptr);
    const auto* branch = inspection && describesBranch(k) ? &inspection->rows[inspection->rank(sl)] : nullptr;
    const u32 pSlot = scene.parentSlots()[sl];
    OccurrenceInspection local;
    const OccurrenceInspection* occurrence = nullptr;
    if (occurrenceOwner(k)) {
        if (inspection && inspection->occurrences.contains(sl)) occurrence = &inspection->occurrences.at(sl);
        else {
            std::vector<EvaluatedOccurrence> scratch;
            local.read(scene, meshes, eid, scratch);
            occurrence = &local;
        }
    }
    const u32 mi = scene.meshIndices()[sl];
    const auto localM = scene.localFrames()[sl].millimetres();
    const auto pivotM = scene.pivotFrames()[sl].millimetres();
    const auto worldMm = scene.worldFrames()[sl].millimetres();
    const Vec3d wp = worldMm.translationVec();
    const bool editable = (k == EntityKind::Mesh || k == EntityKind::Spline);

    out.kind = FrameValue::Kind::Object;
    out.objectVal.clear();
    out.objectVal.reserve(28);
    field(out, "id", std::to_string(eid.raw));
    field(out, "hash", hashHex);
    field(out, "guid", hashHex);
    field(out, "name", scene.names()[sl]);
    field(out, "kind", entityKindBadge(k));
    field(out, "type", type);
    if (pSlot == kInvalidU32) field(out, "parent", nullptr);
    else field(out, "parent", scene.guids()[pSlot].toHex());
    const bool visible = (scene.flags()[sl] & kEntityVisible) != 0;
    field(out, "visible", visible);
    field(out, "enabled", (scene.flags()[sl] & kEntityEnabled) != 0);
    field(out, "selected", (scene.flags()[sl] & kEntitySelected) != 0);
    field(out, "editable", editable);
    field(out, "pos", reply::numbers(wp.x, wp.y, wp.z));
    auto& sources = field(out, "sources", reply::array());
    {
        if (branch) {
            for (u32 j = branch->firstSource; j != kInvalidU32; j = inspection->rows[j].nextSource) {
                reply::item(sources, scene.guids()[inspection->order[j]].toHex());
            }
        } else if (k == EntityKind::SplinePatch || k == EntityKind::Extrude || k == EntityKind::Lathe || k == EntityKind::Sweep) {
            for (EntityId ch : scene.childrenOf(eid)) {
                if (!scene.isAlive(ch)) continue;
                const u32 csl = scene.toDense(ch);
                const EntityKind ck = scene.kinds()[csl];
                bool isSplineSrc = (ck == EntityKind::Spline || ck == EntityKind::ParamSpline);
                if (!isSplineSrc && ck == EntityKind::Boolean) {
                    const auto* csd = scene.splineData(ch);
                    isSplineSrc = (csd && !csd->cage.segments.empty());
                }
                if (!isSplineSrc && ck == EntityKind::Instance) {
                    if (const auto* ip = scene.instanceParams(ch); ip && ip->sourceGuid.isValid()) {
                        const EntityId srcE = scene.findByGuid(ip->sourceGuid);
                        if (srcE.isValid() && scene.isAlive(srcE)) {
                            const EntityKind sk = scene.kinds()[scene.toDense(srcE)];
                            isSplineSrc = (sk == EntityKind::Spline || sk == EntityKind::ParamSpline);
                        }
                    }
                }
                if (!isSplineSrc) continue;
                reply::item(sources, scene.guids()[csl].toHex());
            }
        } else if (k == EntityKind::Boolean || k == EntityKind::Unite) {
            for (EntityId ch : scene.childrenOf(eid)) {
                if (!scene.isAlive(ch)) continue;
                reply::item(sources, scene.guids()[scene.toDense(ch)].toHex());
            }
        }
    }
    {
        auto& params = field(out, "params", reply::object(6));
        const auto param = [&](std::string_view name, const auto& value) { field(params, name, value); };
        visitParameters(scene, meshes, eid, type, param);
    }
    if (k == EntityKind::ParamSolid) {
        if (const auto* ps = scene.paramSolidDesc(eid)) {
            const auto choice = parametric::chooseHardware(ps->shape, ps->hardwareType, ps->hardwareSize,
                                                           ps->boltLengthMm(), true);
            if (choice.unrecognizedType) {
                const auto& family = parametric::hardwareFamilies(ps->shape)[choice.family];
                auto& warning = field(out, "hardwareWarning", reply::object(4));
                field(warning, "unrecognizedType", ps->hardwareType);
                field(warning, "effectiveType", family.label);
                field(warning, "effectiveSize", family.rows[choice.size].key);
                if (choice.length) field(warning, "effectiveLength", choice.length);
            }
        }
    }
    field(out, "matrix", reply::matrix(localM, 3));
    field(out, "pivot", reply::matrix(pivotM, 3));
    field(out, "worldMatrix", reply::matrix(worldMm, 4));

    // Empty helpers retain the exact world origin, even far from zero.
    const auto* box = occurrence && occurrence->box.geometry ? &occurrence->box : branch;
    InspectionRow direct;
    if (!box) {
        addOwnerBox(direct, scene, meshes, sl);
        if (direct.geometry) box = &direct;
    }
    if (box) {
        const auto& lo = box->min;
        const auto& hi = box->max;
        auto& bounds = field(out, "bounds", reply::object(3));
        field(bounds, "min", reply::list(lo));
        field(bounds, "max", reply::list(hi));
        field(bounds, "center", !box->geometry ? reply::numbers(wp.x, wp.y, wp.z) :
              reply::numbers(lo[0] * .5 + hi[0] * .5, lo[1] * .5 + hi[1] * .5, lo[2] * .5 + hi[2] * .5));
    } else field(out, "bounds", nullptr);

    const auto& mats = scene.materials();
    auto& tags = field(out, "tags", reply::array());
    const auto tag = [&](std::string_view kind, size_t count = 2) -> FrameValue& {
        auto& row = reply::item(tags, reply::object(count));
        field(row, "kind", kind);
        return row;
    };
    for (const auto& mc : scene.collectEntityMaterialChips(
             eid, meshes ? std::span<const CanonicalMesh>(*meshes) : std::span<const CanonicalMesh>{})) {
        const auto material = mc.materialId < mats.size() ? mats[mc.materialId].uid.toHex() : "";
        auto& row = tag("material", 4);
        field(row, "uid", mc.tagUid.isValid() ? mc.tagUid.toHex() : material);
        field(row, "material", material);
        field(row, "mask", !mc.isUnmasked);
    }
    if (const auto* m = scene.morphTag(eid)) field(tag("morph"), "enabled", !!m->enabled);
    if (const auto* ph = scene.physicsTag(eid)) field(tag("physics"), "enabled", !!ph->enabled);
    if (const auto* cts = scene.curvatureTags(eid))
        for (const auto& ct : *cts) field(tag("curvature"), "enabled", !!ct.retopology);
    if ((meshes && mi < meshes->size() && (*meshes)[mi].hasAuthoredUv) ||
        (!meshes && scene.meshMeta(mi) && scene.meshMeta(mi)->hasUvs())) {
        tag("uv", 1);
    }
    if (plugin) field(out, "plugin", std::move(*plugin));

    // Mesh summary (omitted/null when empty Boolean or no triangles)
    const auto* br = scene.booleanEvalReport(eid);
    const bool isEmptyBool = (k == EntityKind::Boolean && br && br->evaluated && br->empty);
    const u32 displayMesh = occurrence ? occurrence->first : mi;
    if (!isEmptyBool && meshes && displayMesh < meshes->size() && (*meshes)[displayMesh].indices.size() >= 3u) {
        const auto& cm = (*meshes)[displayMesh];
        const u32 vc = countCanonicalLogicalVertices(cm);
        const u32 tc = static_cast<u32>(cm.indices.size() / 3u);
        const bool isGeneratedMesh = (k != EntityKind::Mesh) || (scene.quadPatchTag(eid) != nullptr);
        const std::string_view stName = storageHint && !storageHint->empty() ? std::string_view(*storageHint) : "buffer";
        field(out, "vertices", vc);
        field(out, "triangles", tc);
        auto& mesh = field(out, "mesh", reply::object(5));
        field(mesh, "vertices", vc);
        field(mesh, "triangles", tc);
        field(mesh, "storage", stName);
        field(mesh, "generated", isGeneratedMesh);
        field(mesh, "visible", scene.isSlotVisibleEffective(sl));
    } else if (!isEmptyBool && !meshes && scene.meshMeta(displayMesh) && scene.meshMeta(displayMesh)->triCount > 0u) {
        const auto& meta = *scene.meshMeta(displayMesh);
        const bool isGeneratedMesh = (k != EntityKind::Mesh) || (scene.quadPatchTag(eid) != nullptr);
        const std::string_view stName = storageHint && !storageHint->empty()
            ? std::string_view(*storageHint)
            : ((meta.flags & kHostMeshIsPagedTexture) ? "texture" : "buffer");
        field(out, "vertices", meta.vertexCount);
        field(out, "triangles", meta.triCount);
        auto& mesh = field(out, "mesh", reply::object(5));
        field(mesh, "vertices", meta.vertexCount);
        field(mesh, "triangles", meta.triCount);
        field(mesh, "storage", stName);
        field(mesh, "generated", isGeneratedMesh);
        field(mesh, "visible", scene.isSlotVisibleEffective(sl));
    } else field(out, "mesh", nullptr);

    const auto spline = [&](size_t vertices, size_t segments, size_t cells) {
        auto& row = field(out, "spline", reply::object(3));
        field(row, "vertices", vertices);
        field(row, "segments", segments);
        field(row, "cells", cells);
    };
    // Spline summary (never emitted on plain polygon EntityKind::Mesh)
    bool emittedSpline = false;
    if (k != EntityKind::Mesh) {
        if (const auto* rs = scene.resolvedSplineSummary(eid);
            rs && (rs->vertices > 0u || rs->segments > 0u || rs->cells > 0u)) {
            spline(rs->vertices, rs->segments, rs->cells);
            emittedSpline = true;
        } else if (const auto* sd = scene.splineData(eid);
                   sd && (!sd->cage.vertices.empty() || !sd->cage.segments.empty())) {
            spline(sd->cage.vertices.size(), sd->cage.segments.size(), sd->cage.sourceCells.size());
            emittedSpline = true;
        }
    }
    if (!emittedSpline) field(out, "spline", nullptr);

    // Boolean evaluation report
    if (k == EntityKind::Boolean && br && br->evaluated) {
        auto& eval = field(out, "evaluation", reply::object(2));
        field(eval, "empty", !!br->empty);
        auto& report = field(eval, "report", reply::object(4));
        field(report, "trusted", !!br->trusted);
        field(report, "backend", br->backend);
        field(report, "readbackBytes", br->readbackBytes);
        auto& counts = field(report, "materials", reply::array(br->materialCounts.size()));
        for (const auto& [mid, tris] : br->materialCounts) {
            auto& row = reply::item(counts, reply::object(2));
            field(row, "uid", mid < mats.size() ? mats[mid].uid.toHex() : "");
            field(row, "triangles", tris);
        }
    } else field(out, "evaluation", nullptr);

    std::string buildErr;
    if (k == EntityKind::Cloner) {
        scene.validateGeneratorDiagnostic(eid, &buildErr);
    } else if (const auto* err = scene.effectiveObjectError(eid)) {
        buildErr = *err;
    }
    if (!buildErr.empty()) field(out, "buildError", std::move(buildErr));
    else if (branch) field(out, "buildError", nullptr);

    if (includeChildren && k == EntityKind::Group) {
        const auto kids = scene.childrenOf(eid);
        auto& children = field(out, "children", reply::array(kids.size()));
        for (auto child : kids) {
            const u32 slot = scene.toDense(child);
            const auto hex = scene.guids()[slot].toHex();
            auto& row = reply::item(children, reply::object(5));
            field(row, "id", std::to_string(child.raw));
            field(row, "hash", hex);
            field(row, "guid", hex);
            field(row, "name", scene.names()[slot]);
            field(row, "type", canonicalObjectType(scene, child));
        }
    }
}

// Read only the validated top-level keys. Scanning raw JSON can mistake a
// string value for a key and consume the following, unrelated value.
bool numberField(const FrameValue& params, std::string_view key, f64& out) {
    const auto* v = params.findKey(key);
    if (!v || v->kind != FrameValue::Kind::Double) return false;
    out = v->dblVal;
    return true;
}

bool stringField(const FrameValue& params, std::string_view key, std::string& out) {
    const auto* v = params.findKey(key);
    if (!v || v->kind != FrameValue::Kind::String) return false;
    out = v->strVal;
    return true;
}

bool boolField(const FrameValue& params, std::string_view key, bool& out) {
    const auto* v = params.findKey(key);
    if (!v || v->kind != FrameValue::Kind::Bool) return false;
    out = v->boolVal;
    return true;
}

bool readPatchResolution(const FrameValue& params, SplinePatchMode& mode, u32& subdivision) {
    std::string name;
    if (stringField(params, "mode", name))
        mode = name == "organic" ? SplinePatchMode::Organic : SplinePatchMode::Cad;
    f64 value;
    if (numberField(params, "subdivision", value) || numberField(params, "subdiv", value)) {
        if (!patch_lod::validSubdivision(value)) return false;
        subdivision = static_cast<u32>(value);
    }
    return true;
}

bool validLightRadius(const FrameValue& params, bool point, f64 radius) {
    boolField(params, "point", point);
    if (!numberField(params, "angular size", radius)) numberField(params, "radius", radius);
    return radius >= 0 && radius <= LightParams::maxRadius(point ? LightKind::Point : LightKind::Directional);
}

std::optional<ClonerMode> readClonerMode(const FrameValue& params) {
    std::string mode;
    if (!stringField(params, "type", mode) && !stringField(params, "mode", mode))
        return std::nullopt;
    const auto key = toLowerCopy(mode);
    if (key == "object" || key == "surface") return ClonerMode::Surface;
    if (key == "radial") return ClonerMode::Radial;
    if (key == "linear") return ClonerMode::Linear;
    return ClonerMode::Grid;
}

creation::ObjectType canonicalTypeForCommand(std::string_view lower) noexcept {
    if (const auto direct = creation::parseCanonicalType(lower); direct != creation::ObjectType::Unknown)
        return direct;
    if (lower == "splinepatch" || lower == "patch" || lower == "spline patch") return creation::ObjectType::SplinePatch;
    if (lower == "camera") return creation::ObjectType::Render;
    if (lower == "plant") return creation::ObjectType::Tree;
    if (lower == "ngon") return creation::ObjectType::Polyhedron;
    if (lower == "arc" || lower == "hole") return creation::ObjectType::Spline;
    if (lower == "fileinstance" || lower == "file_instance") return creation::ObjectType::Instance;
    if (lower == "light" || lower == "pointlight" || lower == "sunlight" || lower == "point light" ||
        lower == "directional light" || lower == "point") return creation::ObjectType::Infinite;
    if (lower == "empty") return creation::ObjectType::Group;
    return creation::ObjectType::Unknown;
}

bool normalizeDesktopParams(creation::ObjectType type, const FrameValue& in, FrameValue& out) {
    if (in.kind != FrameValue::Kind::Object) { out = in; return true; }
    out = FrameValue::makeObject();
    out.objectVal.reserve(in.objectVal.size());
    auto mapKey = [type](std::string_view key) -> std::string_view {
        if (creation::isCanonicalParamKey(type, key)) return key;
        if (key == "creaseAngle") return "crease angle";
        switch (type) {
        case creation::ObjectType::Cube:
            if (key == "sizeX" || key == "width") return "size x";
            if (key == "sizeY") return "size y";
            if (key == "sizeZ" || key == "depth") return "size z";
            break;
        case creation::ObjectType::Tube:
            if (key == "outerDiameter") return "outer diameter";
            if (key == "innerDiameter") return "inner diameter";
            break;
        case creation::ObjectType::SplinePatch:
            if (key == "subdiv") return "subdivision";
            break;
        case creation::ObjectType::Boolean:
            if (key == "operation") return "op";
            break;
        case creation::ObjectType::Symmetry:
            if (key == "morph symmetry") return "Morph symmetry";
            if (key == "x") return "X";
            if (key == "y") return "Y";
            if (key == "z") return "Z";
            break;
        case creation::ObjectType::Cloner:
            if (key == "mode") return "type";
            if (key == "random rotation x") return "random angle x";
            if (key == "random rotation y") return "random angle y";
            if (key == "random rotation z") return "random angle z";
            break;
        case creation::ObjectType::Instance:
            if (key == "path") return "file";
            break;
        case creation::ObjectType::Render:
            if (key == "navigation realtime") return "realtime during navigation";
            break;
        case creation::ObjectType::Infinite:
            if (key == "temperature" || key == "temperature k") return "temperature K";
            if (key == "radius") return "angular size";
            break;
        case creation::ObjectType::Tree:
            if (key == "density") return "leaf density";
            if (key == "preset") return "type";
            break;
        case creation::ObjectType::Human:
            if (key == "preset") return "type";
            break;
        case creation::ObjectType::Car:
            if (key == "preset") return "color preset";
            break;
        default: break;
        }
        return key;
    };
    for (const auto& [k, v] : in.objectVal) {
        const auto mapped = mapKey(k);
        if (out.findKey(mapped) != nullptr) return false; // Ambiguous duplicate/alias (e.g. file + path)
        if (type == creation::ObjectType::Cloner && mapped == "type" && v.kind == FrameValue::Kind::String) {
            const std::string lo = toLowerCopy(v.strVal);
            if (lo == "surface") {
                out.set(std::string(mapped), FrameValue::makeString("object"));
                continue;
            }
        }
        out.set(std::string(mapped), v);
    }
    return true;
}

FrameValue currentCanonicalParams(const SceneStore& scene, const std::vector<CanonicalMesh>* meshes,
                                  EntityId id, creation::ObjectType type) {
    const auto* spec = creation::typeSpec(type);
    FrameValue base = FrameValue::makeObject();
    if (!spec) return base;
    visitParameters(scene, meshes, id, spec->key, [&](std::string_view key, const auto& value) {
        FrameValue fv;
        reply::assign(fv, value);
        if (fv.kind == FrameValue::Kind::Double && fv.dblVal == 0.0) fv.dblVal = 0.0;
        base.set(std::string(key), std::move(fv));
    });
    return base;
}

creation::ObjectType nearestNonGroupAncestorType(const SceneStore& scene, EntityId parent) {
    EntityId cur = parent;
    u32 guard = 0u;
    while (cur.isValid() && scene.isAlive(cur) && guard++ <= scene.count()) {
        const u32 slot = scene.toDense(cur);
        if (scene.kinds()[slot] != EntityKind::Group) {
            return creation::parseCanonicalType(canonicalObjectType(scene, cur));
        }
        cur = scene.parentOf(cur);
    }
    return creation::ObjectType::Unknown;
}

bool instanceAcceptsShapeWithParams(const SceneStore& scene, const InstanceParams& ip) {
    if (!ip.externalFile.empty() || !ip.sourceGuid.isValid()) return false;
    const EntityId src = scene.findByGuid(ip.sourceGuid);
    return src.isValid() && scene.isAlive(src) && acceptsShapeInput(scene, src);
}

// Resolve once, before changing parent, name, selection or history. A live
// HASH wins over a display name. Repeated names follow authored row order.
std::optional<Guid128> resolveObjectReference(const SceneStore& scene, std::string_view ref) {
    if (ref.empty() || ref == "Drop object") return Guid128{};
    if (auto guid = Guid128::fromHex(ref); guid && guid->isValid() && scene.isAlive(scene.findByGuid(*guid)))
        return *guid;
    std::optional<Guid128> result;
    i32 first{};
    for (u32 slot = 0; slot < scene.count(); ++slot) {
        if (scene.names()[slot] != ref) continue;
        const auto order = scene.siblingOrderOf(scene.entityIds()[slot]);
        if (!result || order < first) {
            result = scene.guids()[slot];
            first = order;
        }
    }
    return result;
}

bool readTargetReference(const SceneStore& scene, const FrameValue& params, std::optional<Guid128>& result) {
    if (params.kind != FrameValue::Kind::Object) return false;
    if (params.objectVal.empty()) return true;
    const auto* field = params.findKey("object");
    if (params.objectVal.size() != 1 || !field || field->kind != FrameValue::Kind::String) return false;
    result = resolveObjectReference(scene, field->strVal);
    return result.has_value();
}

// Resolve before metadata writes, file access or selection changes.
bool readInstanceSource(const SceneStore& scene, const FrameValue& params, InstanceParams& proposed, bool creating = false) {
    const auto* object = params.findKey("object");
    const auto* file = params.findKey("file");
    const auto* path = params.findKey("path");
    if (file && path) return false;
    if (!file) file = path;
    std::optional<Guid128> guid;
    if (object) {
        if (object->kind != FrameValue::Kind::String) return false;
        guid = resolveObjectReference(scene, object->strVal);
        if (!guid || (!creating && !object->strVal.empty() && !guid->isValid())) return false;
    }
    if (file && (file->kind != FrameValue::Kind::String || file->strVal.find('\0') != std::string::npos)) return false;
    return proposed.applySource(guid ? &*guid : nullptr, file ? &file->strVal : nullptr);
}

} // namespace

bool ai_detail::readNativeParameter(const SceneStore& scene, const std::vector<CanonicalMesh>* meshes,
                                    EntityId id, std::string_view type, std::string_view key, FrameValue& out) {
    out = {};
    bool found = false;
    visitParameters(scene, meshes, id, type, [&](std::string_view name, const auto& value) {
        if (name != key) return;
        found = true;
        // A stored invalid scalar is present. Keep the value null for the descriptor.
        if constexpr (std::is_convertible_v<decltype(value), std::string_view>) {
            if (!fields::validateParamStringUtf8(value)) return;
        }
        reply::assign(out, value);
        if (out.kind == FrameValue::Kind::Double && out.dblVal == 0) out.dblVal = 0;
    });
    return found;
}

FrameValue entityValue(const SceneStore& scene, const std::vector<CanonicalMesh>* meshes,
                       EntityId id, bool includeChildren, const std::string* storageHint) {
    FrameValue out;
    if (scene.isAlive(id))
        describeEntity(out, scene, meshes, id, scene.guids()[scene.toDense(id)].toHex(), includeChildren, storageHint, nullptr);
    return out;
}

namespace ai_detail {

u32 inspectionMeshIndex(SceneStore& scene, std::vector<CanonicalMesh>* meshes,
                        EntityId owner, Mat4d* placement) {
    if (!scene.isAlive(owner)) return kInvalidU32;
    const bool instance = occurrenceOwner(scene.kinds()[scene.toDense(owner)]);
    EntityId source = owner;
    Vec3d origin{};
    if (instance) {
        std::vector<EvaluatedOccurrence> scratch;
        source = EntityId::invalid();
        if (!visitInspectionMeshes(scene, meshes, owner, scratch, [&](const auto& occ, const auto&) {
            source = occ.sourceId;
            if (placement) {
                *placement = occ.world;
                origin = scene.entityMeshLocalOrigin(source);
            }
            return false;
        }) || !scene.isAlive(source)) return kInvalidU32;
    }
    // Publication can replace a leased mesh slot. Read the final index and
    // account only for a change in the already placed source origin.
    if (meshes && !scene.ensureFullPatchMeshes(*meshes, source)) return kInvalidU32;
    const auto slot = scene.toDense(source);
    const auto mi = scene.meshIndices()[slot];
    if (mi == kInvalidU32 || (meshes && mi >= meshes->size())) return kInvalidU32;
    if (placement) {
        if (instance) {
            const auto delta = scene.entityMeshLocalOrigin(source) - origin;
            if (delta.x || delta.y || delta.z)
                *placement = Mat4d::mulAffine(*placement, Mat4d::translation(delta));
        } else {
            const auto& world = scene.worldTransforms()[slot];
            *placement = meshes ? (*meshes)[mi].placedFrame(world) : scene.meshPlacedFrame(mi, world);
        }
    }
    return mi;
}

void registerCoreAppAndCatalogue(CommandBus& bus, SceneStore& scene,
                                 const std::shared_ptr<FrameAiSessionState>& state) {
    // =========================================================================
    // 1. App & Batch (`app.describe`, `api.batch`)
    // =========================================================================
    bus.registerCommand(Operation::AppDescribe,
        [&bus, &scene, state](const CommandArgs&) -> CommandResult {
            const auto meta = collab::appDescribeMeta();
            const auto list = bus.schemas();
            auto names = reply::array(list.size());
            for (const auto* schema : list) reply::item(names, schema->name);
            auto notes = reply::array(meta.notes.size());
            for (std::string_view n : meta.notes) reply::item(notes, std::string(n));
            const std::string_view appName = state ? std::string_view(state->hostAppName) : std::string_view("Frame Native");
            const std::string_view engineName = state ? std::string_view(state->hostEngineName) : std::string_view("DX12 Agility 621 Slang C++23");
            return CommandResult::fields({{"version", std::string(meta.version)}, {"app", appName},
                {"engine", engineName},
                {"units", std::string(meta.units)}, {"toolCount", list.size()},
                {"entities", scene.count()}, {"materials", scene.materials().size()},
                {"shadingMode", static_cast<u32>(scene.savedShadingMode())}, {"displayUnit", static_cast<u32>(scene.savedDisplayUnit())},
                {"notes", std::move(notes)}, {"tools", std::move(names)}});
        });

    bus.registerCommand(Operation::Batch,
        [&bus, &scene](const CommandArgs& args) -> CommandResult {
            const ValueArgument commands{args, "commands"};
            if (!commands.request()) return {false, "Batch commands must be an array"};
            const auto* keepGoing = CommandBus::getArg<bool>(args, "continueOnError");
            const auto* atomicP = CommandBus::getArg<bool>(args, "atomic");
            return executeBatchInput(*commands.request(), !(keepGoing && *keepGoing), atomicP && *atomicP, bus, scene);
        });

    // =========================================================================
    // 2. Scene Catalogue (`scene.catalogue`)
    // =========================================================================
    bus.registerCommand(Operation::SceneCatalogue,
        [](const CommandArgs& args) -> CommandResult {
            const std::string t = toLowerCopy(*CommandBus::getArg<std::string>(args, "type"));
            if (t.empty()) return {false, "type must not be empty", {}, "INVALID_ARGUMENT"};
            const ValueArgument pArg{args, "params"};
            const auto& pView = pArg.value();
            if (args.contains("params") && (!pArg || pView.kind != FrameValue::Kind::Object))
                return {false, "params must be a JSON object", {}, "INVALID_ARGUMENT"};
            const auto objType = canonicalTypeForCommand(t);
            if (objType == creation::ObjectType::Unknown)
                return {false, "Unsupported object type: " + t, {}, "UNSUPPORTED"};
            FrameValue normIn = FrameValue::makeObject();
            if (pView.kind == FrameValue::Kind::Object && !normalizeDesktopParams(objType, pView, normIn))
                return {false, "Conflicting duplicate parameter alias", {}, "INVALID_ARGUMENT"};
            creation::ParamValidationResult vr;
            if (creation::validateAndNormalizeParams(objType, nullptr, normIn, creation::ParamMode::Catalogue, {}, vr) !=
                creation::ParamStatus::Ok) {
                return {false, vr.errorMessage, {}, vr.errorCode ? vr.errorCode : "INVALID_ARGUMENT"};
            }
            const auto* spec = creation::typeSpec(objType);
            auto choices = reply::object();
            for (const auto& def : creation::creationDefaultsForType(objType)) {
                if (def.kind != fields::ValueKind::Enum) continue;
                if (const auto* fSpec = fields::findNativeParam(spec->key, def.key)) {
                    std::vector<std::string> list;
                    if (fields::resolveParamChoices(spec->key, *fSpec, "", list)) {
                        reply::field(choices, std::string(def.key), reply::list(list));
                    }
                }
            }
            auto setChoice = [&](std::string_view key, FrameValue val) {
                if (auto* existing = choices.findKeyMut(key)) *existing = std::move(val);
                else reply::field(choices, std::string(key), std::move(val));
            };
            auto result = CommandResult::fields({{"type", std::string(spec->key)},
                {"params", std::move(vr.effectiveParams)}});
            if (vr.hasHardware) {
                const bool bolt = objType == creation::ObjectType::Bolt;
                setChoice("type", reply::list(vr.hardware.types));
                setChoice("size", reply::list(vr.hardware.sizes));
                reply::field(result.value->root, "size", vr.hardware.size);
                reply::field(result.value->root, "sizes", reply::list(vr.hardware.sizes));
                if (bolt) {
                    reply::field(result.value->root, "length", vr.hardware.lengthMm);
                    reply::field(result.value->root, "lengths", reply::list(vr.hardware.lengths));
                    setChoice("length", reply::list(vr.hardware.lengths));
                }
            }
            reply::field(result.value->root, "choices", std::move(choices));
            return result;
        });
}

} // namespace ai_detail

void registerCanonicalFrameAiCommands(CommandBus& bus,
                                      SceneStore& scene,
                                      std::vector<CanonicalMesh>* meshes,
                                      PluginHost* plugins,
                                      HostViewportAccessor viewport,
                                      std::shared_ptr<ai_detail::FrameAiSessionState> sharedState) {
    auto state = sharedState ? std::move(sharedState) : std::make_shared<FrameAiSessionState>();
    if (!state->fileRuntime) {
        state->fileRuntime = viewport.fileRuntime
            ? viewport.fileRuntime
            : createDefaultHostFileRuntime(scene, meshes, viewport);
    } else if (viewport.fileRuntime) {
        state->fileRuntime = viewport.fileRuntime;
    }
    state->viewport = std::move(viewport);
    bus.projectReply = [&scene, meshes, state](Operation op, CommandResult& result) {
        if (!meshes && state->effects && result.value) return;
        if (op == Operation::Convert && scene.isAlive(result.affectedEntity)) {
            const auto id = result.affectedEntity;
            result = CommandResult::data(entityValue(scene, meshes, id, true), id);
            result.projection = ResultType::BranchObject;
            return;
        }
        const bool promoted = op == Operation::Ungroup || op == Operation::Duplicate ||
            op == Operation::EditPaste || op == Operation::Connect;
        if (!promoted) {
            if (op != Operation::Create && op != Operation::Update && op != Operation::Group) return;
            const auto id = result.affectedEntity;
            if (!scene.isAlive(id)) return;
            if (!describesBranch(scene.kinds()[scene.toDense(id)])) {
                // Non-branch creation already supplies this descriptor. Match
                // it for updates before a later batch step reads the result.
                if (op == Operation::Update) {
                    const auto hint = lookupMeshStorageHint(state.get(), scene.guids()[scene.toDense(id)].toHex());
                    result = CommandResult::data(entityValue(scene, meshes, id, false, hint), id);
                }
                return;
            }
        }
        const bool emptyPaste = op == Operation::EditPaste && !result.affectedEntity.isValid();
        const auto ids = emptyPaste ? std::span<const EntityId>{}
                       : promoted   ? scene.selectionOrder()
                                    : std::span<const EntityId>(&result.affectedEntity, 1);
        const auto [cam, vw, vh] = activePane(*state);
        SceneInspection inspection;
        if (!ids.empty() && !inspection.read(scene, meshes, cam, vh, ids, op == Operation::Create)) {
            result = {false, "Invalid inspection hierarchy or bounds"};
            return;
        }
        const auto project = [&scene, meshes, state](EntityId id, const SceneInspection& view, FrameValue& row) {
            const auto hash = scene.guids()[scene.toDense(id)].toHex();
            describeEntity(row, scene, meshes, id, hash, false, lookupMeshStorageHint(state.get(), hash), &view);
        };
        FrameValue out;
        if (promoted) {
            out = reply::object(1);
            reply::field(out, "objects", reply::array());
            result = CommandResult::data(std::move(out), result.affectedEntity);
            result.value->view("objects", ids.size(), [project, ids, view = std::move(inspection)](size_t i, FrameValue& row) {
                project(ids[i], view, row);
            });
        } else {
            project(result.affectedEntity, inspection, out);
            result = CommandResult::data(std::move(out), result.affectedEntity);
        }
        result.projection = promoted ? ResultType::PromotedObjects : ResultType::BranchObject;
    };
    if (meshes) scene.setSurfaceClonerMeshes(*meshes);
    if (plugins) {
        state->plugins = plugins;
    } else {
        state->ownedPlugins = std::make_shared<PluginHost>();
        state->plugins      = state->ownedPlugins.get();
    }

    auto resolveEditableSpline = makeResolveEditableSpline(scene);

    ai_detail::registerCoreAppAndCatalogue(bus, scene, state);

    // =========================================================================
    // 2. Scene, File & Host (canonical Web schemas!)
    // =========================================================================

    auto normalizeHumanPreset = [](const std::string& raw) -> std::string {
        const std::string g = toLowerCopy(raw);
        if (g == "woman" || g == "female") return "woman";
        return "man";
    };
    auto normalizeHumanPose = [](const std::string& raw) -> std::string {
        const std::string ps = toLowerCopy(raw);
        if (ps == "sit" || ps == "sitting") return "sit";
        if (ps == "walk" || ps == "walking") return "walk";
        return "stand";
    };


    // Shared Web-canonical parameter applier (mm -> scene meters * 0.001, matching index.html definitions)
    auto applyCanonicalParams = [&scene, meshes, state, normalizeHumanPreset, normalizeHumanPose](
            EntityId id, const FrameValue& pj, const std::optional<Guid128>& clonerTarget,
            HistoryEntry* entry = nullptr, bool allowAutoName = true) -> bool {
        if (pj.objectVal.empty() || !id.isValid() || !scene.isAlive(id)) return false;
        const u32 sl = scene.toDense(id);
        const EntityKind kind = scene.kinds()[sl];
        bool changed = false;
        constexpr f64 kMmToM = 0.001;
        f64 nv = 0.0;
        std::string sv;
        bool bv = false;

        // Procedural meshes are derived. Replay the authored values without
        // pinning old GPU slots or rebinding meshes during Undo.
        auto record = [&](EntityMetaField field, const auto& before, const auto& after) {
            if (entry) entry->ops.emplace_back(HistoryEntityMetaOp::make(scene.guids()[sl], field, before, after));
        };
        auto setEq = [&](auto& dst, const auto& val) {
            if (dst != val) { dst = val; changed = true; }
        };
        auto setDbl = [&](f64& dst, f64 val) {
            if (std::abs(dst - val) > 1e-12) { dst = val; changed = true; }
        };
        // Two authored dimensions can round to the same scene coordinate.
        auto setDim = [&](f64& dst, auto& exact, f64 mm) {
            if (mm >= 0.0 && exact.assign(dst, mm, kMmToM)) changed = true;
        };

        // Opaque plugin authoring can bypass the native parameter catalog.
        // Keep float-to-integer conversions defined on those records too.
        auto asU32 = [](f64 v) {
            return static_cast<u32>(std::clamp(v, 0.0, static_cast<f64>(std::numeric_limits<u32>::max())));
        };

        if (kind == EntityKind::ParamSolid) {
            if (const auto* cur = scene.paramSolidDesc(id)) {
                auto ps = *cur;
                if (numberField(pj, "size x", nv))              setDim(ps.sizeX, ps.exactSizeX, nv);
                else if (numberField(pj, "sizeX", nv))          setDim(ps.sizeX, ps.exactSizeX, nv);
                else if (numberField(pj, "width", nv))          setDim(ps.sizeX, ps.exactSizeX, nv);
                if (numberField(pj, "size y", nv))              setDim(ps.sizeY, ps.exactSizeY, nv);
                else if (numberField(pj, "sizeY", nv))          setDim(ps.sizeY, ps.exactSizeY, nv);
                if (numberField(pj, "size z", nv))              setDim(ps.sizeZ, ps.exactSizeZ, nv);
                else if (numberField(pj, "sizeZ", nv))          setDim(ps.sizeZ, ps.exactSizeZ, nv);
                else if (numberField(pj, "depth", nv))          setDim(ps.sizeZ, ps.exactSizeZ, nv);
                if (numberField(pj, "diameter", nv))            setDim(ps.diameter, ps.exactDiameter, nv);
                if (numberField(pj, "outer diameter", nv) || numberField(pj, "outerDiameter", nv)) {
                    setDim(ps.outerDiameter, ps.exactOuterDiameter, nv);
                }
                if (numberField(pj, "inner diameter", nv) || numberField(pj, "innerDiameter", nv)) {
                    setDim(ps.innerDiameter, ps.exactInnerDiameter, nv);
                }
                if (numberField(pj, "height", nv) || numberField(pj, "cylinder height", nv)) {
                    setDim(ps.height, ps.exactHeight, nv);
                }
                if (numberField(pj, "total height", nv)) {
                    setDim(ps.totalHeight, ps.exactTotalHeight, nv);
                }
                if (numberField(pj, "length", nv))              setDim(ps.boltLength, ps.exactBoltLength, nv);
                if (numberField(pj, "angle approximation", nv)) setEq(ps.approxAngleDeg, std::clamp(nv, 1.0, 180.0));
                if (stringField(pj, "type", sv))                setEq(ps.hardwareType, sv);
                if (stringField(pj, "size", sv))                setEq(ps.hardwareSize, sv);
                if (changed) {
                    auto nextName = parametric::editHardware(*cur, ps,
                        allowAutoName ? std::string_view(scene.names()[sl]) : std::string_view{});
                    if (*cur == ps) return false;
                    record(EntityMetaField::ParamSolidDesc, *cur, ps);
                    scene.setParamSolidDesc(id, ps, false);
                    if (allowAutoName && !nextName.empty()) scene.setName(id, std::move(nextName));
                }
            }
        } else if (kind == EntityKind::ParamSpline) {
            if (const auto* cur = scene.paramSplineDesc(id)) {
                auto ps = *cur;
                if (numberField(pj, "side 1", nv))              setDim(ps.side1, ps.exactSide1, nv);
                if (numberField(pj, "side 2", nv))              setDim(ps.side2, ps.exactSide2, nv);
                if (numberField(pj, "diameter", nv))            setDim(ps.diameter, ps.exactDiameter, nv);
                if (numberField(pj, "faces", nv))               setEq(ps.faces, asU32(nv));
                if (stringField(pj, "text", sv))                setEq(ps.text, sv);
                if (numberField(pj, "text height", nv) || numberField(pj, "height", nv)) {
                    setDim(ps.textHeight, ps.exactTextHeight, nv);
                }
                if (numberField(pj, "start diameter", nv))      setDim(ps.startDiameter, ps.exactStartDiameter, nv);
                if (numberField(pj, "end diameter", nv))        setDim(ps.endDiameter, ps.exactEndDiameter, nv);
                if (numberField(pj, "pitch", nv))               setDim(ps.pitch, ps.exactPitch, nv);
                if (numberField(pj, "turns", nv))               setEq(ps.turns, nv);
                if (numberField(pj, "teeth", nv))               setEq(ps.teeth, asU32(nv));
                if (numberField(pj, "module", nv))              setEq(ps.moduleMm, nv);
                if (numberField(pj, "bore diameter", nv))       setDim(ps.boreDiameter, ps.exactBoreDiameter, nv);
                if (stringField(pj, "profile", sv))             setEq(ps.pulleyProfile, sv);
                if (numberField(pj, "angle approximation", nv)) setEq(ps.approxAngleDeg, std::clamp(nv, 1.0, 180.0));
                if (changed) {
                    record(EntityMetaField::ParamSplineDesc, *cur, ps);
                    scene.setParamSplineDesc(id, ps, false);
                }
            }
        } else if (kind == EntityKind::Spline) {
            if (const auto* cur = scene.splineData(id)) {
                auto sd = *cur;
                if (numberField(pj, "angle approximation", nv)) {
                    const f64 ang = std::clamp(nv, 1.0, 180.0);
                    if (std::abs(sd.approxAngleDeg - ang) > 1e-12) {
                        sd.approxAngleDeg = ang;
                        sd.cage.approxAngle = ang;
                        for (auto& seg : sd.cage.segments) seg.approxAngle = ang;
                        record(EntityMetaField::SplineData, *cur, sd);
                        scene.setSplineData(id, sd, false);
                        changed = true;
                    }
                }
            }
        } else if (kind == EntityKind::SplinePatch) {
            if (const auto* cur = scene.splinePatchParams(id)) {
                auto sp = *cur;
                if (!readPatchResolution(pj, sp.mode, sp.subdiv)) return false;
                changed = sp.mode != cur->mode || sp.subdiv != cur->subdiv;
                if (boolField(pj, "auto lod", bv)) setEq(sp.autoLod, bv);
                if (changed) {
                    record(EntityMetaField::SplinePatchParams, *cur, sp);
                    scene.setSplinePatchParams(id, sp, false);
                }
            }
        } else if (kind == EntityKind::Extrude) {
            if (const auto* cur = scene.extrudeParams(id)) {
                auto ep = *cur;
                if (numberField(pj, "offset", nv))       changed |= ep.exactDepth.assign(ep.depth, nv);
                if (boolField(pj, "start cap", bv))      setEq(ep.capStart, bv);
                if (boolField(pj, "end cap", bv))        setEq(ep.capEnd, bv);
                if (numberField(pj, "start fillet", nv)) setDim(ep.startBevelSize, ep.exactStart, nv);
                if (numberField(pj, "end fillet", nv))   setDim(ep.endBevelSize, ep.exactEnd, nv);
                if (stringField(pj, "start fillet type", sv)) setEq(ep.startBevelRound, (toLowerCopy(sv) == "round"));
                if (stringField(pj, "end fillet type", sv))   setEq(ep.endBevelRound, (toLowerCopy(sv) == "round"));
                if (changed) {
                    record(EntityMetaField::ExtrudeParams, *cur, ep);
                    scene.setExtrudeParams(id, ep, false);
                }
            }
        } else if (kind == EntityKind::Lathe) {
            if (const auto* cur = scene.latheParams(id)) {
                auto lp = *cur;
                if (numberField(pj, "angle", nv))    setDbl(lp.angleDeg, std::clamp(nv, 0.0, 360.0));
                if (changed) {
                    record(EntityMetaField::LatheParams, *cur, lp);
                    scene.setLatheParams(id, lp, false);
                }
            }
        } else if (kind == EntityKind::Sweep) {
            if (const auto* cur = scene.sweepParams(id)) {
                auto swp = *cur;
                if (stringField(pj, "movement", sv)) {
                    setEq(swp.parallelMovement, (toLowerCopy(sv) == "parallel"));
                }
                if (changed) {
                    record(EntityMetaField::SweepParams, *cur, swp);
                    scene.setSweepParams(id, swp, false);
                }
            }
        } else if (kind == EntityKind::Boolean) {
            if (const auto* cur = scene.booleanParams(id)) {
                auto bp = *cur;
                if (stringField(pj, "op", sv) || stringField(pj, "operation", sv)) {
                    const std::string lo = toLowerCopy(sv);
                    setEq(bp.op, (lo == "union") ? cad::BooleanOp::Union : (lo == "intersect" ? cad::BooleanOp::Intersect : cad::BooleanOp::Subtract));
                }
                if (changed) {
                    record(EntityMetaField::BooleanParams, *cur, bp);
                    scene.setBooleanParams(id, bp, false);
                }
            }
        } else if (kind == EntityKind::Unite) {
            if (const auto* cur = scene.uniteParams(id)) {
                auto up = *cur;
                if (numberField(pj, "resolution", nv)) setEq(up.resolution, asU32(nv));
                if (numberField(pj, "smoothing", nv))  setEq(up.smoothingMm, std::max(0.0, nv));
                if (numberField(pj, "optimize", nv))   setEq(up.optimize, asU32(nv));
                if (boolField(pj, "fast", bv))         setEq(up.fast, bv);
                if (changed) {
                    record(EntityMetaField::UniteParams, *cur, up);
                    scene.setUniteParams(id, up, false);
                }
            }
        } else if (kind == EntityKind::Symmetry) {
            if (const auto* cur = scene.symmetryParams(id)) {
                auto sp = *cur;
                if (boolField(pj, "X", bv) || boolField(pj, "x", bv)) setEq(sp.axisX, bv);
                if (boolField(pj, "Y", bv) || boolField(pj, "y", bv)) setEq(sp.axisY, bv);
                if (boolField(pj, "Z", bv) || boolField(pj, "z", bv)) setEq(sp.axisZ, bv);
                if (numberField(pj, "offset", nv)) setDbl(sp.offset, nv * kMmToM);
                if (boolField(pj, "weld", bv)) setEq(sp.weld, bv);
                if (boolField(pj, "Morph symmetry", bv) || boolField(pj, "morph symmetry", bv)) {
                    setEq(sp.morphSymmetry, bv);
                }
                if (changed) {
                    record(EntityMetaField::SymmetryParams, *cur, sp);
                    scene.setSymmetryParams(id, sp, false);
                }
            }
        } else if (kind == EntityKind::Cloner) {
            if (const auto* cur = scene.clonerParams(id)) {
                auto cp = *cur;
                if (const auto mode = readClonerMode(pj)) setEq(cp.mode, *mode);
                if (numberField(pj, "count", nv)) {
                    const u32 c = clonerCount(nv);
                    if (cp.mode == ClonerMode::Linear) setEq(cp.countX, c);
                    else setEq(cp.radialOrObjectCount, c);
                }
                if (numberField(pj, "count x", nv))   setEq(cp.countX, clonerCount(nv));
                if (numberField(pj, "count y", nv))   setEq(cp.countY, clonerCount(nv));
                if (numberField(pj, "count z", nv))   setEq(cp.countZ, clonerCount(nv));
                if (numberField(pj, "spacing x", nv)) setEq(cp.spacing.x, nv * kMmToM);
                if (numberField(pj, "spacing y", nv)) setEq(cp.spacing.y, nv * kMmToM);
                if (numberField(pj, "spacing z", nv)) setEq(cp.spacing.z, nv * kMmToM);
                if (numberField(pj, "radius", nv))    setEq(cp.radius, nv * kMmToM);
                if (numberField(pj, "angle", nv))     setEq(cp.endAngleDeg, nv);
                if (clonerTarget) setEq(cp.targetGuid, *clonerTarget);
                if (numberField(pj, "seed", nv))      setEq(cp.seed, clonerSeed(nv));
                if (boolField(pj, "uniform scale", bv)) setEq(cp.uniformScale, bv);
                if (numberField(pj, "random position x", nv)) setEq(cp.randomPos.x, std::max(0.0, nv * kMmToM));
                if (numberField(pj, "random position y", nv)) setEq(cp.randomPos.y, std::max(0.0, nv * kMmToM));
                if (numberField(pj, "random position z", nv)) setEq(cp.randomPos.z, std::max(0.0, nv * kMmToM));
                if (numberField(pj, "random angle x", nv) || numberField(pj, "random rotation x", nv)) setEq(cp.randomAngleDeg.x, std::max(0.0, nv));
                if (numberField(pj, "random angle y", nv) || numberField(pj, "random rotation y", nv)) setEq(cp.randomAngleDeg.y, std::max(0.0, nv));
                if (numberField(pj, "random angle z", nv) || numberField(pj, "random rotation z", nv)) setEq(cp.randomAngleDeg.z, std::max(0.0, nv));
                if (numberField(pj, "random scale x", nv)) setEq(cp.randomScale.x, std::clamp(nv, 0.0, 99.9));
                if (numberField(pj, "random scale y", nv)) setEq(cp.randomScale.y, std::clamp(nv, 0.0, 99.9));
                if (numberField(pj, "random scale z", nv)) setEq(cp.randomScale.z, std::clamp(nv, 0.0, 99.9));
                if (numberField(pj, "step", nv))   setEq(cp.splineStep, std::max(kClonerMinStep, nv * kMmToM));
                if (numberField(pj, "offset", nv)) setEq(cp.splineOffset, nv * kMmToM);
                if (stringField(pj, "align", sv))  setEq(cp.splineAlignTangent, (toLowerCopy(sv) == "tangent"));
                if (stringField(pj, "distribution", sv)) {
                    const std::string ld = toLowerCopy(sv);
                    setEq(cp.surfaceDistribution, static_cast<u8>((ld == "vertex") ? 1u : (ld == "edge" ? 2u : (ld == "poisson" ? 3u : 0u))));
                }
                if (changed) {
                    record(EntityMetaField::ClonerParams, *cur, cp);
                    scene.setClonerParams(id, cp, false);
                }
            }
        } else if (kind == EntityKind::Camera) {
            if (const auto* cur = scene.cameraParams(id)) {
                auto cp = *cur;
                if (numberField(pj, "resolution x", nv)) setEq(cp.resX, CameraParams::clampSamples(nv));
                if (numberField(pj, "resolution y", nv)) setEq(cp.resY, CameraParams::clampSamples(nv));
                if (numberField(pj, "samples", nv))      setEq(cp.samples, CameraParams::clampSamples(nv));
                if (stringField(pj, "renderer", sv))     setEq(cp.usePathTracer, (toLowerCopy(sv).find("viewport") == std::string::npos));
                if (stringField(pj, "realtime", sv))     setEq(cp.realtime, (toLowerCopy(sv) == "on"));
                if (boolField(pj, "realtime during navigation", bv) || boolField(pj, "navigation realtime", bv)) {
                    setEq(cp.realtimeDuringNav, bv);
                }
                if (stringField(pj, "environment", sv))       setEq(cp.environment, sv);
                if (stringField(pj, "environment image", sv)) setEq(cp.envImagePath, sv);
                if (numberField(pj, "fov", nv))               setEq(cp.fovDeg, nv);
                if (changed) {
                    record(EntityMetaField::CameraParams, *cur, cp);
                    scene.setCameraParams(id, cp, false);
                }
            }
        } else if (kind == EntityKind::Light) {
            if (const auto* cur = scene.lightParams(id)) {
                auto lp = *cur;
                if (numberField(pj, "intensity", nv) && nv != lp.percent()) {
                    if (!lp.setPercent(nv)) return false;
                    changed = true;
                }
                if (numberField(pj, "angular size", nv) || numberField(pj, "radius", nv)) {
                    setEq(lp.radius, nv);
                }
                if (numberField(pj, "temperature K", nv) || numberField(pj, "temperature k", nv) ||
                    numberField(pj, "temperature", nv)) {
                    const f32 nextK = static_cast<f32>(std::clamp(nv, 1000.0, 40000.0));
                    if (std::abs(lp.temperatureK - nextK) > 1e-4f) {
                        lp.temperatureK = nextK;
                        lp.color        = kelvinToLinearRgb(lp.temperatureK);
                        changed = true;
                    }
                }
                if (boolField(pj, "point", bv))          setEq(lp.kind, bv ? LightKind::Point : LightKind::Directional);
                if (boolField(pj, "show helper", bv) || boolField(pj, "helper", bv)) {
                    setEq(lp.showHelper, bv);
                }
                if (changed) {
                    record(EntityMetaField::LightParams, *cur, lp);
                    scene.setLightParams(id, lp, false);
                }
            }
        } else if (kind == EntityKind::Plant) {
            if (const auto* cur = scene.plantParams(id)) {
                auto pp = *cur;
                if (patchPlant(pp, pj)) {
                    if (allowAutoName && pp.preset != cur->preset &&
                        scene.names()[sl] == plants::plantPresetDisplayName(cur->preset))
                        scene.setName(id, plants::plantPresetDisplayName(pp.preset));
                    scene.setPlantParams(id, pp, false);
                    scene.markCadDirty();
                    changed = true;
                }
            }
        } else if (kind == EntityKind::StockAsset) {
            if (const auto* cur = scene.stockAssetParams(id)) {
                auto sap = *cur;
                bool reloadHuman = false;
                if (sap.kind == "human") {
                    if (stringField(pj, "type", sv) || stringField(pj, "preset", sv)) {
                        const std::string np = normalizeHumanPreset(sv);
                        if (np != sap.preset) { sap.preset = np; reloadHuman = true; changed = true; }
                    }
                    if (stringField(pj, "pose", sv)) {
                        const std::string npo = normalizeHumanPose(sv);
                        if (npo != sap.pose) { sap.pose = npo; reloadHuman = true; changed = true; }
                    }
                    if (reloadHuman) {
                        sap.librarySlots.clear();
                        if (meshes && state->fileRuntime) {
                            hash::LoadedStockAsset loaded{};
                            std::string loadErr;
                            if (state->fileRuntime->loadStockAsset(sap, scene, loaded, loadErr, 0.001)) {
                                const u32 sSlot = scene.toDense(id);
                                loaded.mesh.name = scene.names()[sSlot];
                                sap.librarySlots = std::move(loaded.librarySlots);
                                scene.setStockAssetParams(id, sap, false);
                                if (loaded.baseMaterialId != kInvalidU32) {
                                    scene.setEntityMaterial(id, loaded.baseMaterialId);
                                }
                                scene.setMaterialTags(id, std::move(loaded.materialTags));
                                const u32 mIdx = scene.meshIndices()[sSlot];
                                if (mIdx < meshes->size() && !isMeshSlotShared(scene, id, mIdx)) {
                                    (*meshes)[mIdx] = std::move(loaded.mesh);
                                    scene.setMeshIndex(id, mIdx, (*meshes)[mIdx].sphere);
                                } else {
                                    const u32 newMi = static_cast<u32>(meshes->size());
                                    const BoundingSphere4f sph = loaded.mesh.sphere;
                                    meshes->push_back(std::move(loaded.mesh));
                                    scene.setMeshIndex(id, newMi, sph);
                                }
                            } else {
                                scene.setStockAssetParams(id, sap, false);
                            }
                        } else {
                            scene.setStockAssetParams(id, sap, false);
                        }
                    }
                } else if (sap.kind == "car") {
                    if (stringField(pj, "color preset", sv) || stringField(pj, "preset", sv)) {
                        const std::string prevPreset = sap.preset.empty() ? "blue" : sap.preset;
                        const u64 matRevBefore = scene.materialRevision();
                        if (scene.applyStockCarColorPreset(id, sv, false)) {
                            const auto* afterSap = scene.stockAssetParams(id);
                            const std::string afterPreset = (afterSap && !afterSap->preset.empty()) ? afterSap->preset : "blue";
                            if (afterPreset != prevPreset || scene.materialRevision() != matRevBefore) {
                                changed = true;
                            }
                        }
                    }
                }
            }
        }

        if (numberField(pj, "crease angle", nv) || numberField(pj, "creaseAngle", nv)) {
            const f64 angle = std::clamp(nv, 0.0, 180.0);
            if (const auto* ppCur = scene.plantParams(id)) {
                if (ppCur->creaseAngleDeg != angle) {
                    plants::PlantParams ppNext = *ppCur;
                    ppNext.creaseAngleDeg = angle;
                    scene.setPlantParams(id, ppNext, false);
                    changed = true;
                }
            }
            if (const auto* sapCur = scene.stockAssetParams(id)) {
                if (sapCur->creaseAngleDeg != angle) {
                    StockAssetParams sapNext = *sapCur;
                    sapNext.creaseAngleDeg = angle;
                    scene.setStockAssetParams(id, sapNext, false);
                    changed = true;
                }
            }
            if (meshes) {
                std::vector<EntityId> creaseOwners;
                const u32 directMi = scene.meshIndices()[scene.toDense(id)];
                if (directMi < meshes->size()) creaseOwners.push_back(id);
                if (scene.kinds()[scene.toDense(id)] == EntityKind::StockAsset) {
                    for (EntityId subId : scene.subtreeOf(id)) {
                        if (!scene.isAlive(subId)) continue;
                        const u32 subMi = scene.meshIndices()[scene.toDense(subId)];
                        if (subMi < meshes->size() &&
                            std::find(creaseOwners.begin(), creaseOwners.end(), subId) == creaseOwners.end()) {
                            creaseOwners.push_back(subId);
                        }
                    }
                }
                for (EntityId ownerId : creaseOwners) {
                    const u32 origMi = scene.meshIndices()[scene.toDense(ownerId)];
                    if (origMi >= meshes->size()) continue;
                    if ((*meshes)[origMi].creaseAngleDeg != angle) {
                        u32 targetMi = origMi;
                        if (isMeshSlotShared(scene, ownerId, origMi)) {
                            targetMi = static_cast<u32>(meshes->size());
                            meshes->push_back((*meshes)[origMi]);
                            scene.setMeshIndex(ownerId, targetMi, (*meshes)[targetMi].sphere);
                        }
                        if (scene.quadPatchTag(ownerId)) {
                            (*meshes)[targetMi].creaseAngleDeg = angle;
                            scene.markCadDirty();
                        } else (*meshes)[targetMi].setPolygonCreaseAngle(angle);
                        changed = true;
                    }
                }
            }
        }
        return changed;
    };

    bus.registerCommand(Operation::Create,
        [&scene, meshes, state, normalizeHumanPreset, normalizeHumanPose, applyCanonicalParams](const CommandArgs& args) -> CommandResult {
            auto* host = meshes ? nullptr : state->effects;
            const auto requestSlot = host ? host->nextRequestSlot() : 0u;
            if (host) {
                if (auto* reply = host->replyFor(requestSlot)) return finishHostReply(*reply);
            }
            const auto& type = *CommandBus::getArg<std::string>(args, "type");
            const auto t = host ? type : toLowerCopy(type);
            const auto* nameArg = CommandBus::getArg<std::string>(args, "name");
            const std::optional<std::string_view> explicitName = nameArg ? std::optional<std::string_view>(*nameArg) : std::nullopt;
            if (explicitName && !fields::validateNativeNameUtf8(*explicitName))
                return {false, "Invalid native name", {}, "INVALID_ARGUMENT"};
            const ValueArgument paramInput{args, "params"};
            const auto& rawParams = paramInput.value();
            if (args.contains("params") && (!paramInput || rawParams.kind != FrameValue::Kind::Object))
                return {false, "params must be a JSON object", {}, "INVALID_ARGUMENT"};

            const auto objType = host ? creation::parseCanonicalType(t) : canonicalTypeForCommand(t);
            const auto* spec = creation::typeSpec(objType);
            if (!spec && host) {
                // External plugin schemas are available only after loading the plugin.
                auto external = commandArgsToFrameValue(scene, args);
                external.set("plugin", FrameValue::makeBool(true));
                host->queueRequest(requestSlot, std::move(external));
                return CommandResult::suspendForHostEffects();
            }
            if (!spec || !(spec->flags & creation::kTypeCreatable))
                return {false, "Unsupported object type: " + t, {}, "UNSUPPORTED"};

            const bool isPointLight = !host && (objType == creation::ObjectType::Infinite) &&
                                      (t == "pointlight" || t == "point light" ||
                                       (rawParams.kind == FrameValue::Kind::Object &&
                                        rawParams.findKey("point") && rawParams.findKey("point")->isBool() &&
                                        rawParams.findKey("point")->boolVal));
            FrameValue pView;
            if (!host && rawParams.kind == FrameValue::Kind::Object &&
                !normalizeDesktopParams(objType, rawParams, pView))
                return {false, "Conflicting duplicate parameter alias", {}, "INVALID_ARGUMENT"};
            creation::ParamValidationResult vr{};
            if (!isPointLight) {
                if (creation::validateAndNormalizeParams(objType, nullptr, host && paramInput ? rawParams : pView,
                        creation::ParamMode::Create, {}, vr) != creation::ParamStatus::Ok)
                    return {false, vr.errorMessage, {}, vr.errorCode ? vr.errorCode : "INVALID_ARGUMENT"};
                pView = std::move(vr.normalizedPatch);
            }

            const auto* parentArg = CommandBus::getArg<EntityId>(args, "parent");
            if (parentArg && parentArg->isValid() && !scene.isAlive(*parentArg)) {
                return {false, "Parent entity not alive", {}, "NOT_FOUND"};
            }
            const EntityId explicitParent = (parentArg && parentArg->isValid()) ? *parentArg : EntityId::invalid();

            const auto* inputs = CommandBus::getArg<std::vector<EntityId>>(args, "inputs");
            const auto sources = inputs ? std::span<const EntityId>(*inputs) : std::span<const EntityId>{};
            if (!sources.empty()) {
                std::vector<creation::CreateInputRow> rows;
                rows.reserve(sources.size());
                for (EntityId inp : sources) {
                    const bool alive = inp.isValid() && scene.isAlive(inp);
                    rows.push_back({alive ? scene.toDense(inp) : kInvalidU32, alive, alive && (!(spec->flags & creation::kTypeShapeOnlyInputs) || acceptsShapeInput(scene, inp))});
                }
                const auto inpStatus = creation::validateCreateInputs(objType, rows);
                if (inpStatus != creation::ParamStatus::Ok) {
                    return {false, creation::paramStatusMessage(inpStatus), {},
                            creation::paramStatusCode(inpStatus) ? creation::paramStatusCode(inpStatus) : "INVALID_ARGUMENT"};
                }
            }

            // Reference & capacity preflight before any scene mutation.
            std::optional<Guid128> reference;
            InstanceParams resolvedInstance{};
            EntityId boundInstanceSource = EntityId::invalid();
            if (objType == creation::ObjectType::Target && !pView.objectVal.empty()) {
                if (!readTargetReference(scene, pView, reference))
                    return {false, "Invalid Target object reference", {}, "INVALID_ARGUMENT"};
            } else if (objType == creation::ObjectType::Cloner) {
                if (const auto* object = pView.findKey("object")) {
                    reference = resolveObjectReference(scene, object->strVal);
                    if (!reference) return {false, "Object reference does not exist", {}, "INVALID_ARGUMENT"};
                }
            } else if (objType == creation::ObjectType::Instance) {
                if (!readInstanceSource(scene, pView, resolvedInstance, true))
                    return {false, "Invalid instance source", {}, "INVALID_ARGUMENT"};
                if (resolvedInstance.externalFile.empty() && resolvedInstance.sourceGuid.isValid()) {
                    boundInstanceSource = scene.findByGuid(resolvedInstance.sourceGuid);
                    if (explicitParent.isValid() &&
                        !scene.isInstanceLinkValid(EntityId::invalid(), boundInstanceSource, explicitParent))
                        return {false, "Instance parent/object would create a cycle", {}, "INVALID_ARGUMENT"};
                }
                if (explicitParent.isValid() &&
                    !creation::instanceAllowedUnderAncestor(
                        nearestNonGroupAncestorType(scene, explicitParent),
                        instanceAcceptsShapeWithParams(scene, resolvedInstance))) {
                    return {false, "Generator input Instance must reference native spline geometry", {}, "INVALID_ARGUMENT"};
                }
            }

            std::string resolvedName;
            {
                const bool hasBoundSrc = boundInstanceSource.isValid() && scene.isAlive(boundInstanceSource);
                const std::string_view srcName = hasBoundSrc
                    ? std::string_view(scene.names()[scene.toDense(boundInstanceSource)]) : std::string_view{};
                const auto& effForName = isPointLight ? pView : vr.effectiveParams;
                const auto nameSt = creation::resolveCreateName(
                    objType, explicitName, effForName, hasBoundSrc, srcName, resolvedName);
                if (nameSt != creation::ParamStatus::Ok) {
                    return {false, creation::paramStatusMessage(nameSt), {}, "INVALID_ARGUMENT"};
                }
                if (!explicitName) {
                    if (isPointLight) resolvedName = "PointLight";
                    else if (t == "arc") resolvedName = "ArcSpline";
                    else if (t == "hole") resolvedName = "HollowProfile";
                }
            }

            if (host) {
                auto plan = commandArgsToFrameValue(scene, args, "params");
                if (objType == creation::ObjectType::Instance && pView.findKey("object"))
                    reference = resolvedInstance.sourceGuid;
                if (reference)
                    pView.set("object", FrameValue::makeString(reference->isValid() ? reference->toHex() : ""));
                plan.set("name", FrameValue::makeString(std::move(resolvedName)));
                plan.set("params", std::move(pView));
                host->queueRequest(requestSlot, std::move(plan));
                return CommandResult::suspendForHostEffects();
            }

            const bool hierarchyOwner = (objType == creation::ObjectType::Group || objType == creation::ObjectType::Target);
            CommandResult res{};
            if ((spec->flags & creation::kTypeSolid) != 0u) {
                res = createSolid(scene, std::string(spec->key), explicitParent);
            } else if (objType == creation::ObjectType::Square || objType == creation::ObjectType::Circle ||
                       objType == creation::ObjectType::Polyhedron || objType == creation::ObjectType::Text ||
                       objType == creation::ObjectType::Helix || objType == creation::ObjectType::Gear ||
                       objType == creation::ObjectType::Pulley) {
                std::string text = "Text";
                stringField(pView, "text", text);
                res = createProfile(scene, std::string(spec->key),
                                    static_cast<u32>(activePane(*state).camera.viewKind()), text, explicitParent);
            } else if (objType == creation::ObjectType::Spline) {
                res = createEditableSpline(scene, t, static_cast<u32>(activePane(*state).camera.viewKind()), explicitParent);
            } else if (objType == creation::ObjectType::SplinePatch) {
                SplinePatchParams patch{};
                if (!readPatchResolution(pView, patch.mode, patch.subdiv))
                    return {false, "Invalid Organic subdivision", {}, "INVALID_ARGUMENT"};
                boolField(pView, "auto lod", patch.autoLod);
                res = createPatch(scene, patch, sources, explicitParent, true);
            } else if (objType == creation::ObjectType::Extrude || objType == creation::ObjectType::Lathe ||
                       objType == creation::ObjectType::Sweep) {
                const auto kind = objType == creation::ObjectType::Extrude ? EntityKind::Extrude
                                : objType == creation::ObjectType::Lathe   ? EntityKind::Lathe
                                                                           : EntityKind::Sweep;
                res = createProfileGenerator(scene, kind, std::optional<std::span<const EntityId>>(sources),
                                             0.01, 0.0, explicitParent);
            } else if (objType == creation::ObjectType::Boolean) {
                res = createBoolean(scene, sources, explicitParent, true);
            } else if (objType == creation::ObjectType::Unite) {
                cad::UniteParams up{};
                f64 resolution;
                if (numberField(pView, "resolution", resolution)) {
                    if (!unite_kernel::valid_resolution(resolution))
                        return {false, "Invalid Unite resolution", {}, "INVALID_ARGUMENT"};
                    up.resolution = static_cast<u32>(resolution);
                }
                res = createUnite(scene, up, sources, explicitParent, true);
            } else if (hierarchyOwner) {
                const std::string_view label = explicitName.value_or(std::string_view{});
                if (objType == creation::ObjectType::Group) {
                    const auto id = scene.createGroup(explicitParent, label);
                    if (!id.isValid()) return {false, "Invalid group parent"};
                    res = {true, "Created Group", id};
                } else {
                    res = createTarget(scene, explicitParent, label, reference.value_or(Guid128{}));
                }
            } else if (objType == creation::ObjectType::Instance) {
                const auto& file = resolvedInstance.externalFile;
                if (t != "fileinstance" && t != "file_instance" && file.empty()) {
                    res = createInstance(scene, boundInstanceSource, explicitParent);
                } else {
                    res = createFileInstance(scene, file, resolvedName, explicitParent);
                }
                if (!file.empty() && res.ok) {
                    if (meshes && state->fileRuntime)
                        (void)state->fileRuntime->refreshLinkedParts(scene, meshes, false);
                }
            } else if (objType == creation::ObjectType::Car || objType == creation::ObjectType::Human) {
                const bool isHuman = (objType == creation::ObjectType::Human);
                StockAssetParams sap{};
                sap.kind = isHuman ? "human" : "car";
                std::string preset, pose;
                if (!stringField(pView, "type", preset)) stringField(pView, "color preset", preset);
                stringField(pView, "pose", pose);
                sap.preset = isHuman ? normalizeHumanPreset(preset) : (preset.empty() ? "blue" : preset);
                sap.pose = isHuman ? normalizeHumanPose(pose) : "stand";
                hash::LoadedStockAsset loaded{};
                std::string error;
                if (!state->fileRuntime || !state->fileRuntime->loadStockAsset(sap, scene, loaded, error, 0.001))
                    return {false, error.empty() ? "Stock asset loader unavailable" : error};
                loaded.mesh.name       = resolvedName;
                sap.librarySlots       = std::move(loaded.librarySlots);
                sap.hasAuthoredCarPaint = loaded.hasAuthoredCarPaint;
                sap.authoredPaintHsl    = loaded.authoredPaintHsl;
                sap.hasAuthoredCarSeams = loaded.hasAuthoredCarSeams;
                sap.authoredSeamsHsl    = loaded.authoredSeamsHsl;
                const std::string desiredPreset = sap.preset;

                EntityCreateDesc d{};
                d.name             = resolvedName;
                d.kind             = EntityKind::StockAsset;
                d.parent           = explicitParent;
                d.stockAssetParams = std::move(sap);
                d.localSphere      = loaded.mesh.sphere;
                d.materialId       = loaded.baseMaterialId;
                d.flags            = kEntityVisible | kEntityEnabled;
                if (state->viewport.addStockMesh) {
                    d.meshIndex = state->viewport.addStockMesh(std::move(loaded.mesh));
                } else if (meshes) {
                    d.meshIndex = static_cast<u32>(meshes->size());
                    meshes->push_back(std::move(loaded.mesh));
                }
                auto beforeSelection = scene.captureSelection();
                const EntityId id = scene.createEntity(d, SceneStore::Insert::Front);
                if (!loaded.materialTags.empty()) scene.setMaterialTags(id, std::move(loaded.materialTags));
                if (!isHuman && desiredPreset != "blue") scene.applyStockCarColorPreset(id, desiredPreset, false);
                HistoryEntry history{};
                history.label = "Create " + resolvedName;
                history.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(id)});
                commitCreationWithSelection(scene, std::move(history), id, std::move(beforeSelection));
                res = {true, "Created " + resolvedName, id};
            } else if (objType == creation::ObjectType::Symmetry) {
                res = createSymmetry(scene, 0, sources, explicitParent, true);
            } else if (objType == creation::ObjectType::Cloner) {
                res = createCloner(scene, readClonerMode(pView).value_or(ClonerMode::Grid), sources,
                                   explicitParent, true, reference.value_or(Guid128{}));
            } else if (objType == creation::ObjectType::Infinite) {
                if (isPointLight && !validLightRadius(rawParams, true, 0))
                    return {false, "Invalid light radius", {}, "INVALID_ARGUMENT"};
                res = createLight(scene, isPointLight, explicitParent);
            } else if (objType == creation::ObjectType::Render) {
                const ViewportCamera& cam = *state->perspective();
                Vec3d rD{}, uD{}, fD{};
                cam.basisFloat64(rD, uD, fD);
                const Vec3d pos = cam.positionWorld();
                Mat4d camPose = Mat4d::identity();
                camPose.m[0]  = fD.x;  camPose.m[1]  = fD.y;  camPose.m[2]  = fD.z;
                camPose.m[4]  = uD.x;  camPose.m[5]  = uD.y;  camPose.m[6]  = uD.z;
                camPose.m[8]  = -rD.x; camPose.m[9]  = -rD.y; camPose.m[10] = -rD.z;
                camPose.m[12] = pos.x; camPose.m[13] = pos.y; camPose.m[14] = pos.z;
                res = createCamera(scene, camPose, {}, explicitParent);
            } else if (objType == creation::ObjectType::Tree) {
                std::string preset = "oak";
                stringField(pView, "type", preset);
                res = createPlant(scene, preset, explicitParent);
            } else {
                return {false, "Unknown scene.create type: " + t, {}, "UNSUPPORTED"};
            }

            if (res.ok && res.affectedEntity.isValid() && scene.isAlive(res.affectedEntity)) {
                if (!hierarchyOwner) {
                    if (objType != creation::ObjectType::Instance && !pView.objectVal.empty()) {
                        applyCanonicalParams(res.affectedEntity, pView, reference, nullptr, false);
                    }
                    scene.setName(res.affectedEntity, resolvedName);
                    scene.refreshLastCreateUndoSnapshot(res.affectedEntity, sources);
                }
                {
                    JobSystem jobs(1);
                    scene.evaluateHierarchy(jobs);
                    if (meshes) scene.publishCad(*meshes);
                    scene.evaluateHierarchy(jobs);
                }
                const EntityId eid = res.affectedEntity;
                if (!hierarchyOwner) return CommandResult::data(entityValue(scene, meshes, eid), eid);
            }
            return res;
        });

    bus.registerCommand(Operation::SceneDelete,
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                auto* fx = state->effects;
                const u32 applySlot = fx->nextRequestSlot();
                if (auto* rep = fx->replyFor(applySlot)) return finishHostReply(*rep);
                const auto& targets = *CommandBus::getArg<std::vector<EntityId>>(args, "ids");
                if (targets.empty()) return CommandResult::fields({{"deleted", reply::array()}});
                std::vector<std::string> deletedHex;
                deletedHex.reserve(targets.size());
                std::unordered_set<u64> seen;
                seen.reserve(targets.size());
                for (EntityId id : targets) {
                    if (!id.isValid() || !scene.isAlive(id)) {
                        return {false, "Entity not alive", {}, "NOT_FOUND"};
                    }
                    if (seen.insert(id.raw).second) {
                        deletedHex.push_back(scene.guids()[scene.toDense(id)].toHex());
                    }
                }
                auto idsArr = reply::array(deletedHex.size());
                for (const auto& hex : deletedHex) reply::item(idsArr, hex);
                fx->queueRequest(applySlot, reply::record({
                    {"phase", "apply"},
                    {"ids", std::move(idsArr)}
                }));
                return CommandResult::suspendForHostEffects();
            }
            const auto& targets = *CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            if (targets.empty()) return CommandResult::fields({{"deleted", reply::array()}});
            std::vector<std::string> deletedHex;
            deletedHex.reserve(targets.size());
            std::unordered_set<u64> seen;
            for (EntityId id : targets) {
                if (!scene.isAlive(id)) return {false, "Entity not alive", {}, "NOT_FOUND"};
                if (seen.insert(id.raw).second) {
                    deletedHex.push_back(scene.guids()[scene.toDense(id)].toHex());
                }
            }
            if (!scene.deleteEntitiesWithUndo(targets, true)) {
                return {false, "Could not delete the selected entities"};
            }
            auto deletedArr = reply::array(deletedHex.size());
            for (const auto& hex : deletedHex) reply::item(deletedArr, hex);
            return CommandResult::fields({{"deleted", std::move(deletedArr)}});
        });

    bus.registerCommand(Operation::Update,
        [&scene, meshes, state, applyCanonicalParams](const CommandArgs& args) -> CommandResult {
            auto* host = meshes ? nullptr : state->effects;
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const u32 sl = scene.toDense(id);
            const Guid128 g = scene.guids()[sl];
            const FrameValue* fieldsIn = nullptr;
            if (host && args.contains("params")) {
                const auto readSlot = host->nextRequestSlot();
                auto* read = host->replyFor(readSlot);
                if (!read) {
                    host->readOwnerFields(readSlot, g);
                    return CommandResult::suspendForHostEffects();
                }
                if (!read->ok) return finishHostReply(*read);
                fieldsIn = &read->data;
            }
            const auto requestSlot = host ? host->nextRequestSlot() : 0u;
            if (host) {
                if (auto* reply = host->replyFor(requestSlot)) return finishHostReply(*reply);
            }
            const EntityKind kind = scene.kinds()[sl];
            const EntityId beforePar = scene.parentOf(id);
            // Stock assets, plants and polygon creases also edit materials or mesh data.
            struct ParamStateBag {
                std::optional<plants::PlantParams>         plant;
                std::optional<std::vector<MaterialFaceTag>> plantMaterialTags;
                std::optional<StockAssetParams>            stockAsset;
                std::vector<std::pair<Guid128, MaterialRecord>> carMaterials;
                std::vector<std::pair<Guid128, std::vector<MaterialFaceTag>>> carSubtreeTags;
                std::optional<CanonicalMesh>               stockMesh;
                u32                                        stockMeshIndex = kInvalidU32;
                std::optional<std::vector<MaterialFaceTag>> stockMaterialTags;
                std::optional<u32>                         stockMaterialId;
                struct MeshCreaseSnap {
                    Guid128 ownerGuid{};
                    u32     meshIndex      = kInvalidU32;
                    f64     creaseAngleDeg = 44.0;
                };
                std::vector<MeshCreaseSnap>                meshCreases;
            };
            auto captureParams = [&](EntityId eid) -> ParamStateBag {
                ParamStateBag b{};
                if (const auto* p = scene.plantParams(eid)) {
                    b.plant = *p;
                    if (const auto* mt = scene.materialTags(eid)) b.plantMaterialTags = *mt;
                    else b.plantMaterialTags = std::vector<MaterialFaceTag>{};
                }
                if (const auto* p = scene.stockAssetParams(eid)) {
                    b.stockAsset = *p;
                    b.stockMaterialId = scene.materialIds()[scene.toDense(eid)];
                    if (const auto* mt = scene.materialTags(eid)) b.stockMaterialTags = *mt;
                    else b.stockMaterialTags = std::vector<MaterialFaceTag>{};
                    if (p->kind == "car") {
                        std::unordered_set<u32> seenMat;
                        auto captureMat = [&](u32 mid) {
                            if (mid == kInvalidU32 || mid >= scene.materials().size() || !seenMat.insert(mid).second) return;
                            b.carMaterials.emplace_back(scene.materials()[mid].uid, scene.materials()[mid]);
                        };
                        captureMat(scene.materialIds()[scene.toDense(eid)]);
                        if (const auto* mt = scene.materialTags(eid)) {
                            for (const auto& tg : *mt) captureMat(tg.materialId);
                        }
                        for (const auto& sl : p->librarySlots) {
                            if (auto ug = Guid128::fromHex(sl.materialUid)) captureMat(scene.findMaterialByGuid(*ug));
                        }
                        for (u32 pm : scene.meshMaterialPalette(scene.meshIndices()[scene.toDense(eid)])) captureMat(pm);
                        for (EntityId subId : scene.subtreeOf(eid)) {
                            if (!scene.isAlive(subId)) continue;
                            const u32 sSlot = scene.toDense(subId);
                            captureMat(scene.materialIds()[sSlot]);
                            if (const auto* smt = scene.materialTags(subId)) {
                                b.carSubtreeTags.emplace_back(scene.guids()[sSlot], *smt);
                                for (const auto& tg : *smt) captureMat(tg.materialId);
                            }
                            for (u32 pm : scene.meshMaterialPalette(scene.meshIndices()[sSlot])) captureMat(pm);
                        }
                    }
                }
                if (meshes) {
                    const u32 slot = scene.toDense(eid);
                    const u32 mIdx = scene.meshIndices()[slot];
                    if (mIdx < meshes->size()) {
                        b.meshCreases.push_back({scene.guids()[slot], mIdx, (*meshes)[mIdx].creaseAngleDeg});
                        if (scene.kinds()[slot] == EntityKind::StockAsset) {
                            b.stockMesh = (*meshes)[mIdx];
                            b.stockMeshIndex = mIdx;
                        }
                    }
                    if (scene.kinds()[slot] == EntityKind::StockAsset) {
                        for (EntityId subId : scene.subtreeOf(eid)) {
                            if (!scene.isAlive(subId)) continue;
                            const u32 subSlot = scene.toDense(subId);
                            const u32 sm = scene.meshIndices()[subSlot];
                            if (sm < meshes->size()) b.meshCreases.push_back({scene.guids()[subSlot], sm, (*meshes)[sm].creaseAngleDeg});
                        }
                    }
                }
                return b;
            };
            auto restoreParams = [meshes](SceneStore& self, EntityId eid, const ParamStateBag& b) {
                if (b.plant) {
                    self.setPlantParams(eid, *b.plant, false);
                    if (b.plantMaterialTags) self.setMaterialTags(eid, *b.plantMaterialTags);
                }
                if (b.stockMaterialTags) { self.setMaterialTags(eid, *b.stockMaterialTags); }
                if (b.stockMaterialId)   { self.setEntityMaterial(eid, *b.stockMaterialId); }
                if (b.stockAsset) {
                    self.setStockAssetParams(eid, *b.stockAsset, false);
                    if (b.stockAsset->kind == "car") {
                        for (const auto& [mUid, mRec] : b.carMaterials) {
                            const u32 mid = self.findMaterialByGuid(mUid);
                            if (mid < self.materials().size()) self.updateMaterial(mid, mRec);
                        }
                        for (const auto& [subGuid, subTags] : b.carSubtreeTags) {
                            const EntityId sid = self.findByGuid(subGuid);
                            if (sid.isValid() && self.isAlive(sid)) self.setMaterialTags(sid, subTags);
                        }
                    }
                }
                if (b.stockMesh && meshes) {
                    const u32 curMi = self.meshIndices()[self.toDense(eid)];
                    const u32 targetMi = (b.stockMeshIndex < meshes->size()) ? b.stockMeshIndex : curMi;
                    if (targetMi < meshes->size()) {
                        if (!isMeshSlotShared(self, eid, targetMi)) {
                            (*meshes)[targetMi] = *b.stockMesh;
                            self.setMeshIndex(eid, targetMi, (*meshes)[targetMi].sphere);
                        } else if (b.stockMeshIndex < meshes->size() &&
                                   (*meshes)[targetMi].positions.size() == b.stockMesh->positions.size() &&
                                   (*meshes)[targetMi].indices.size() == b.stockMesh->indices.size()) {
                            // Rebind to preserved shared original mesh slot without overwriting sibling geometry.
                            self.setMeshIndex(eid, targetMi, (*meshes)[targetMi].sphere);
                        } else {
                            const u32 cowMi = static_cast<u32>(meshes->size());
                            const BoundingSphere4f sph = b.stockMesh->sphere;
                            meshes->push_back(*b.stockMesh);
                            self.setMeshIndex(eid, cowMi, sph);
                        }
                    }
                }
                if (meshes) {
                    for (const auto& mc : b.meshCreases) {
                        if (mc.meshIndex >= meshes->size()) continue;
                        const EntityId ownerEid = self.findByGuid(mc.ownerGuid);
                        if (ownerEid.isValid() && self.isAlive(ownerEid)) {
                            const u32 curMi = self.meshIndices()[self.toDense(ownerEid)];
                            if (curMi != mc.meshIndex) {
                                self.setMeshIndex(ownerEid, mc.meshIndex, (*meshes)[mc.meshIndex].sphere);
                            }
                        }
                        if ((*meshes)[mc.meshIndex].creaseAngleDeg != mc.creaseAngleDeg) {
                            if (self.quadPatchTag(ownerEid)) {
                                (*meshes)[mc.meshIndex].creaseAngleDeg = mc.creaseAngleDeg;
                                self.markCadDirty();
                            } else (*meshes)[mc.meshIndex].setPolygonCreaseAngle(mc.creaseAngleDeg);
                        }
                    }
                }
            };

            std::optional<Guid128> reference;
            std::optional<InstanceParams> instanceSource;
            const bool editsParams = kind != EntityKind::Target && args.contains("params");
            const ValueArgument input{args, "params"};
            const auto& rawPobj = input.value();
            const auto* typeIn = fieldsIn ? fieldsIn->findKey("type") : nullptr;
            const auto* paramsIn = fieldsIn ? fieldsIn->findKey("params") : nullptr;
            if (fieldsIn && (!typeIn || !typeIn->isString() || typeIn->strVal.empty() || !paramsIn || !paramsIn->isObject()))
                return {false, "Missing authored owner fields", {}, "NOT_READY"};
            const auto canonType = fieldsIn ? creation::parseCanonicalType(typeIn->strVal)
                : host ? creation::ObjectType::Unknown : creation::parseCanonicalType(canonicalObjectType(scene, id));
            const bool isPluginOwned = host ? fieldsIn && canonType == creation::ObjectType::Unknown
                : pluginAuthoring(scene, id).has_value();
            if (fieldsIn && !isPluginOwned && creation::typeSpec(canonType)->kind != kind)
                return {false, "Owner type changed during edit", {}, "NOT_READY"};
            FrameValue pobj;
            SceneStore::PropertyUpdate update{id, {}, {}, {}};
            EntityId afterPar = beforePar;

            if (const auto* nm = CommandBus::getArg<std::string>(args, "name")) {
                if (!fields::validateNativeNameUtf8(*nm)) {
                    return {false, "Invalid native name", {}, "INVALID_ARGUMENT"};
                }
                update.name = *nm;
            }
            if (const auto* v = CommandBus::getArg<bool>(args, "visible")) update.visible = *v;
            if (const auto* e = CommandBus::getArg<bool>(args, "enabled")) update.enabled = *e;
            if (const auto* p = CommandBus::getArg<EntityId>(args, "parent")) {
                if (p->isValid() && !scene.isAlive(*p)) return {false, "Parent not found", {}, "NOT_FOUND"};
                afterPar = *p;
            }
            creation::ParamValidationResult vr{};
            FrameValue nativeBase;
            const FrameValue* baseParams = nullptr;
            if (args.contains("params")) {
                if (rawPobj.kind != FrameValue::Kind::Object) {
                    return {false, "params must be a JSON object", {}, "INVALID_ARGUMENT"};
                }
                const bool isPointLight = (kind == EntityKind::Light && scene.lightParams(id) &&
                                           scene.lightParams(id)->kind == LightKind::Point);
                if (!isPluginOwned && !isPointLight && canonType != creation::ObjectType::Unknown) {
                    if (paramsIn) baseParams = paramsIn;
                    else {
                        if (!normalizeDesktopParams(canonType, rawPobj, pobj))
                            return {false, "Conflicting duplicate parameter alias", {}, "INVALID_ARGUMENT"};
                        nativeBase = currentCanonicalParams(scene, meshes, id, canonType);
                        baseParams = &nativeBase;
                    }
                    if (creation::validateAndNormalizeParams(canonType, baseParams, fieldsIn ? rawPobj : pobj,
                                                             creation::ParamMode::Update, {}, vr) !=
                        creation::ParamStatus::Ok) {
                        return {false, vr.errorMessage, {}, vr.errorCode ? vr.errorCode : "INVALID_ARGUMENT"};
                    }
                    pobj = std::move(vr.normalizedPatch);
                } else pobj = rawPobj;
                if (const auto* light = scene.lightParams(id); light &&
                    !validLightRadius(rawPobj, light->kind == LightKind::Point, light->radius))
                    return {false, "Invalid light radius", {}, "INVALID_ARGUMENT"};
                f64 resolution;
                if (const auto* up = scene.uniteParams(id); !host && up && numberField(pobj, "resolution", resolution) &&
                    up->resolution != resolution && (!unite_kernel::valid_resolution(resolution) ||
                    !scene.uniteResolutionFits(static_cast<u32>(resolution), id)))
                    return {false, "Unite exceeds grid precision or memory capacity", {}, "INVALID_ARGUMENT"};
                if (const auto* patch = scene.splinePatchParams(id); !host && patch) {
                    auto mode = patch->mode;
                    auto n = patch->subdiv;
                    if (!readPatchResolution(pobj, mode, n) || (mode == SplinePatchMode::Organic &&
                        (mode != patch->mode || n != patch->subdiv) && !scene.organicPatchFits(n, id, patch->hasPatchUV)))
                        return {false, "Organic subdivision exceeds index or memory capacity", {}, "INVALID_ARGUMENT"};
                }
                if (kind == EntityKind::Instance && !pobj.objectVal.empty()) {
                    const auto* current = scene.instanceParams(id);
                    if (!current) return {false, "Missing instance parameters", {}, "INVALID_ARGUMENT"};
                    auto proposed = *current;
                    if (!readInstanceSource(scene, pobj, proposed))
                        return {false, "Invalid instance source", {}, "INVALID_ARGUMENT"};
                    if (proposed.sourceGuid != current->sourceGuid || beforePar != afterPar)
                        reference = proposed.sourceGuid;
                    if (current->sourceGuid != proposed.sourceGuid || current->externalFile != proposed.externalFile)
                        instanceSource = std::move(proposed);
                } else if (kind == EntityKind::Cloner) {
                    if (const auto* object = pobj.findKey("object"); object && object->kind == FrameValue::Kind::String) {
                        reference = resolveObjectReference(scene, object->strVal);
                        if (!reference) return {false, "Cloner target object not found", {}, "NOT_FOUND"};
                    } else if (readClonerMode(pobj) == ClonerMode::Surface) {
                        // A previously dormant target becomes an input on this edit.
                        const auto* cur = scene.clonerParams(id);
                        if (cur && cur->mode != ClonerMode::Surface && cur->targetGuid.isValid())
                            reference = cur->targetGuid;
                    }
                } else if (kind == EntityKind::Target && !readTargetReference(scene, pobj, reference)) {
                    return {false, "Invalid Target object reference", {}, "INVALID_ARGUMENT"};
                }
            }
            if (kind == EntityKind::Instance && (afterPar != beforePar || instanceSource.has_value())) {
                const InstanceParams* nextIp = instanceSource ? &*instanceSource : scene.instanceParams(id);
                if (afterPar.isValid() && nextIp &&
                    !creation::instanceAllowedUnderAncestor(
                        nearestNonGroupAncestorType(scene, afterPar),
                        instanceAcceptsShapeWithParams(scene, *nextIp))) {
                    return {false, "Generator input Instance must reference native spline geometry", {}, "INVALID_ARGUMENT"};
                }
            }

            // Pre-validate property edits before mutating parent/Target links so failures stay atomic.
            if (update.name || update.visible || update.enabled) {
                editor::property::PropertyBatch previewProps;
                const auto propSt = scene.propertyPlan({&update, 1}, previewProps);
                if (propSt != editor::property::PlanStatus::Ok) {
                    return {false, propSt == editor::property::PlanStatus::InvalidName
                                ? "Invalid native name" : "Invalid property update", {}, "INVALID_ARGUMENT"};
                }
            }
            if (host) {
                auto plan = commandArgsToFrameValue(scene, args, "params");
                if (args.contains("params")) {
                    if (isPluginOwned) plan.set("plugin", FrameValue::makeBool(true));
                    if (kind == EntityKind::Instance && pobj.findKey("object")) {
                        if (const auto* ip = instanceSource ? &*instanceSource : scene.instanceParams(id))
                            reference = ip->sourceGuid;
                    }
                    if (reference && (kind != EntityKind::Instance || pobj.findKey("object")))
                        pobj.set("object", FrameValue::makeString(reference->isValid() ? reference->toHex() : ""));
                    if (baseParams && !update.name) {
                        if (auto name = creation::resolveUpdateAutoName(canonType, scene.names()[sl], false,
                                                                      *baseParams, vr.effectiveParams))
                            plan.set("name", FrameValue::makeString(std::move(*name)));
                    }
                    plan.set("params", std::move(pobj));
                }
                host->queueRequest(requestSlot, std::move(plan));
                return CommandResult::suspendForHostEffects();
            }
            const u64 cadRevBefore = scene.cadGeneratorRevision();
            const bool captureAssets = editsParams && !pobj.objectVal.empty() &&
                (kind == EntityKind::StockAsset || kind == EntityKind::Plant ||
                 pobj.findKey("crease angle") || pobj.findKey("creaseAngle"));
            auto beforeBag = captureAssets ? captureParams(id) : ParamStateBag{};
            HistoryEntry he{};
            he.label = "Update Entity";
            if (kind == EntityKind::Target && reference) {
                if (!scene.updateTargetPlacement(id, afterPar, *reference, he))
                    return {false, "Invalid Target parent or constraint", {}, "INVALID_ARGUMENT"};
            } else if (afterPar != beforePar) {
                if (!scene.reparentEntity(id, afterPar, true, true, &he, reference))
                    return {false, "Invalid parent or dependency cycle", {}, "INVALID_ARGUMENT"};
            } else if (reference && reference->isValid()) {
                const auto source = scene.findByGuid(*reference);
                if (!scene.isAlive(source)) return {false, "Object reference not found", {}, "NOT_FOUND"};
                if (!scene.isInstanceLinkValid(id, source))
                    return {false, "Object reference would create a dependency cycle", {}, "INVALID_ARGUMENT"};
            }
            if (update.name || update.visible || update.enabled) {
                if (!scene.applyProperties({&update, 1}, he))
                    return {false, "Invalid native name", {}, "INVALID_ARGUMENT"};
            }

            bool paramsChanged = false;
            const size_t matsBeforeParams = scene.materials().size();
            if (kind == EntityKind::Instance) {
                if (instanceSource) {
                    const auto& prior = *scene.instanceParams(id);
                    const InstanceBinding binding{g, prior.sourceGuid, instanceSource->sourceGuid};
                    if (prior.externalFile.empty() && instanceSource->externalFile.empty() &&
                        (!prior.sourceGuid.isValid() || scene.isAlive(scene.findByGuid(prior.sourceGuid))) &&
                        instanceTarget(binding, prior.sourceGuid, false))
                        he.ops.emplace_back(binding);
                    else
                        he.ops.emplace_back(HistoryEntityMetaOp::make(g, EntityMetaField::InstanceParams, prior, *instanceSource));
                    scene.setInstanceParams(id, *instanceSource, false);
                }
            } else if (editsParams && !pobj.objectVal.empty()) {
                const auto beforeName = scene.names()[scene.toDense(id)];
                paramsChanged = applyCanonicalParams(id, pobj, reference, &he, !update.name.has_value());
                if (paramsChanged && baseParams) {
                    if (auto autoNext = creation::resolveUpdateAutoName(
                            canonType, beforeName, update.name.has_value(), *baseParams, vr.effectiveParams)) {
                        scene.setName(id, *autoNext);
                    }
                }
                const auto& afterName = scene.names()[scene.toDense(id)];
                if (beforeName != afterName) {
                    editor::property::PropertyBatch nameBatch;
                    const editor::property::PropertyRequest req{g, 0u, editor::property::Name, 0u, beforeName, afterName};
                    if (editor::property::planPropertyEdits({&req, 1}, nameBatch) == editor::property::PlanStatus::Ok && !nameBatch.empty())
                        he.ops.emplace_back(std::move(nameBatch));
                }
            }
            const bool cadDirty = paramsChanged || instanceSource.has_value() ||
                                  (afterPar != beforePar && scene.hasCadGenerators()) ||
                                  (scene.cadGeneratorRevision() != cadRevBefore);
            if (cadDirty) {
                if (meshes) scene.publishCad(*meshes);
            }

            if (captureAssets && paramsChanged) {
                for (size_t mi = matsBeforeParams; mi < scene.materials().size(); ++mi) {
                    he.ops.push_back(HistoryMaterialOp{static_cast<u32>(mi), true, {}, scene.materials()[mi]});
                }
                auto afterBag = captureParams(id);
                auto paramStateBagHeapBytes = [](const ParamStateBag& b) -> u64 {
                    u64 bytes = sizeof(ParamStateBag);
                    if (b.stockMesh) bytes += canonicalMeshHeapBytes(*b.stockMesh);
                    bytes += b.carMaterials.capacity() * sizeof(std::pair<Guid128, MaterialRecord>);
                    bytes += b.carSubtreeTags.capacity() * sizeof(std::pair<Guid128, std::vector<MaterialFaceTag>>);
                    for (const auto& [_, tags] : b.carSubtreeTags) {
                        bytes += tags.capacity() * sizeof(MaterialFaceTag);
                    }
                    if (b.plantMaterialTags) bytes += b.plantMaterialTags->capacity() * sizeof(MaterialFaceTag);
                    if (b.stockMaterialTags) bytes += b.stockMaterialTags->capacity() * sizeof(MaterialFaceTag);
                    bytes += b.meshCreases.capacity() * sizeof(ParamStateBag::MeshCreaseSnap);
                    return bytes;
                };
                HistoryCustomOp op{};
                op.approxBytes = sizeof(op) + paramStateBagHeapBytes(beforeBag) + paramStateBagHeapBytes(afterBag);
                for (const auto& mc : beforeBag.meshCreases) {
                    if (mc.meshIndex != kInvalidU32 &&
                        std::find(op.meshLeases.begin(), op.meshLeases.end(), mc.meshIndex) == op.meshLeases.end()) {
                        op.meshLeases.push_back(mc.meshIndex);
                    }
                }
                for (const auto& mc : afterBag.meshCreases) {
                    if (mc.meshIndex != kInvalidU32 &&
                        std::find(op.meshLeases.begin(), op.meshLeases.end(), mc.meshIndex) == op.meshLeases.end()) {
                        op.meshLeases.push_back(mc.meshIndex);
                    }
                }
                auto replay = [restoreParams, g](ParamStateBag saved) {
                    return [restoreParams, g, saved = std::move(saved)](SceneStore& self) {
                        const EntityId eid = self.findByGuid(g);
                        if (self.isAlive(eid)) restoreParams(self, eid, saved);
                    };
                };
                op.sceneUndoFn = replay(std::move(beforeBag));
                op.sceneRedoFn = replay(std::move(afterBag));
                he.ops.push_back(std::move(op));
            }
            if (!he.ops.empty()) scene.commitHistory(std::move(he));
            return {true, "Updated entity", id};
        });

    // Web-canonical scene.select (object|vertex|edge|polygon + full component validation, BUG-P031)
    bus.registerCommand(Operation::Select,
        [&scene, meshes, state, resolveEditableSpline](const CommandArgs& args) -> CommandResult {
            auto* host = meshes ? nullptr : state->effects;
            const auto& list = *CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            std::string mode = "object";
            if (const auto* m = CommandBus::getArg<std::string>(args, "mode")) mode = *m;
            comp_sel::Mode modeEnum = comp_sel::Mode::Object;
            if (!comp_sel::parseMode(mode, modeEnum)) {
                return {false, "Invalid selection mode: " + mode + " (expected object|vertex|edge|polygon)"};
            }

            const ValueArgument compStr{args, "components"};
            const bool hasComponentsArg = compStr && !compStr.emptyText();
            if (hasComponentsArg && compStr.value().kind != FrameValue::Kind::Array) {
                return {false, "components must be a JSON array"};
            }

            if (host) {
                if (!hasComponentsArg) {
                    const u32 applySlot = host->nextRequestSlot();
                    if (auto* reply = host->replyFor(applySlot)) return finishHostReply(*reply);

                    for (EntityId eid : list) {
                        if (!eid.isValid() || !scene.isAlive(eid)) return {false, "Selected entity is not alive"};
                    }
                    std::vector<EntityId> orderedList;
                    EntityId primary = EntityId::invalid();
                    if (modeEnum == comp_sel::Mode::Object) {
                        std::vector<editor::SelectionRow> rows;
                        rows.reserve(list.size());
                        for (EntityId eid : list) {
                            rows.push_back({scene.toDense(eid), scene.siblingOrderOf(eid)});
                        }
                        const auto plan = editor::orderSelection(rows, false);
                        orderedList.reserve(plan.count);
                        for (u32 i = 0u; i < plan.count; ++i) {
                            orderedList.push_back(scene.entityIds()[rows[i].slot]);
                        }
                        if (plan.count > 0u) primary = scene.entityIds()[plan.primary];
                    } else {
                        orderedList.reserve(list.size());
                        std::unordered_set<u32> seen;
                        seen.reserve(list.size());
                        for (EntityId eid : list) {
                            if (seen.insert(eid.raw).second) orderedList.push_back(eid);
                        }
                        if (!list.empty()) primary = list.front();
                    }

                    auto applyParams = reply::object(6);
                    reply::field(applyParams, "phase", "apply");
                    reply::field(applyParams, "validated", true);
                    auto idsArr = reply::array(orderedList.size());
                    for (EntityId eid : orderedList) {
                        reply::item(idsArr, scene.guids()[scene.toDense(eid)].toHex());
                    }
                    reply::field(applyParams, "ids", std::move(idsArr));
                    if (primary.isValid() && scene.isAlive(primary)) {
                        reply::field(applyParams, "primary", scene.guids()[scene.toDense(primary)].toHex());
                    } else {
                        reply::field(applyParams, "primary", nullptr);
                    }
                    reply::field(applyParams, "mode", mode);
                    reply::field(applyParams, "scope", "objects");
                    host->queueRequest(applySlot, std::move(applyParams));
                    return CommandResult::suspendForHostEffects();
                }

                for (EntityId eid : list) {
                    if (!eid.isValid() || !scene.isAlive(eid)) return {false, "Selected entity is not alive"};
                }
                const auto& components = compStr.value();

                std::vector<EntityId> orderedList;
                EntityId primary = EntityId::invalid();
                u32 ownerCount = 0u;
                EntityId singleEid = EntityId::invalid();
                if (modeEnum == comp_sel::Mode::Object) {
                    std::vector<editor::SelectionRow> rows;
                    rows.reserve(list.size());
                    for (EntityId eid : list) {
                        rows.push_back({scene.toDense(eid), scene.siblingOrderOf(eid)});
                    }
                    const auto plan = editor::orderSelection(rows, false);
                    orderedList.reserve(plan.count);
                    for (u32 i = 0u; i < plan.count; ++i) {
                        orderedList.push_back(scene.entityIds()[rows[i].slot]);
                    }
                    if (plan.count > 0u) primary = scene.entityIds()[plan.primary];
                    ownerCount = static_cast<u32>(orderedList.size());
                    if (ownerCount == 1u) singleEid = orderedList[0];
                } else {
                    ownerCount = static_cast<u32>(list.size());
                    if (ownerCount == 1u) {
                        singleEid = list[0];
                        orderedList.push_back(singleEid);
                        primary = singleEid;
                    }
                }

                const u32 singleSl = singleEid.isValid() ? scene.toDense(singleEid) : kInvalidU32;
                const EntityKind singleRawKind = (singleSl != kInvalidU32) ? scene.kinds()[singleSl] : EntityKind::Unknown;
                const bool needsSplineRead = (ownerCount == 1u) &&
                    (singleRawKind == EntityKind::Spline || singleRawKind == EntityKind::SplinePatch);

                const HostEffectReply* splineRead = nullptr;
                if (needsSplineRead) {
                    const u32 readSlot = host->nextRequestSlot();
                    auto* read = host->replyFor(readSlot);
                    if (!read) {
                        host->readOwnerFields(readSlot, scene.guids()[singleSl]);
                        return CommandResult::suspendForHostEffects();
                    }
                    if (!read->ok) return finishHostReply(*read);
                    splineRead = read;
                }

                const u32 applySlot = host->nextRequestSlot();
                if (auto* reply = host->replyFor(applySlot)) return finishHostReply(*reply);

                comp_sel::TargetKind singleKind = comp_sel::TargetKind::None;
                u32 meshIdx = kInvalidU32;
                std::string splineSourceId;
                if (ownerCount == 1u) {
                    if (needsSplineRead) {
                        if (splineRead->data.getBool("editable")) {
                            singleKind = (singleRawKind == EntityKind::SplinePatch)
                                ? comp_sel::TargetKind::SplinePatch
                                : comp_sel::TargetKind::Spline;
                            splineSourceId = splineRead->data.getString("sourceId");
                        }
                    } else if (singleRawKind == EntityKind::Mesh) {
                        singleKind = comp_sel::TargetKind::Mesh;
                        meshIdx = scene.meshIndices()[singleSl];
                    }
                }

                const comp_sel::Status reqSt = comp_sel::validateSelectRequest(
                    modeEnum, ownerCount, singleKind, true,
                    static_cast<u32>(components.arrayVal.size()));
                if (reqSt != comp_sel::Status::Ok) {
                    return {false, std::string(comp_sel::statusMessage(reqSt))};
                }

                HostMeshMeta selMeshMeta{};
                if (singleKind == comp_sel::TargetKind::Mesh && !scene.resolveMeshMeta(meshIdx, selMeshMeta)) {
                    return {false, "Object has no mesh"};
                }

                FrameValue validatedComps = reply::array(components.arrayVal.size());
                if (!components.arrayVal.empty()) {
                    if (singleKind == comp_sel::TargetKind::Spline || singleKind == comp_sel::TargetKind::SplinePatch) {
                        std::vector<std::string_view> reqToks;
                        reqToks.reserve(components.arrayVal.size());
                        for (const auto& component : components.arrayVal) {
                            if (component.kind != FrameValue::Kind::String) {
                                return {false, "Expected spline component IDs"};
                            }
                            reqToks.emplace_back(component.strVal);
                        }
                        u32 cellCount = 0u;
                        if (modeEnum == comp_sel::Mode::Polygon) {
                            if (!splineRead->data.getBool("cellsOk", true)) {
                                return {false, "Cannot resolve spline cells"};
                            }
                            const f64 cc = splineRead->data.getNumber("cellCount", 0.0);
                            if (!std::isfinite(cc) || cc < 0.0 || cc > static_cast<f64>(UINT32_MAX) || std::trunc(cc) != cc) {
                                return {false, "Cannot resolve spline cells"};
                            }
                            cellCount = static_cast<u32>(cc);
                        }
                        std::vector<std::string_view> vIds;
                        std::unordered_map<std::string_view, u32> vMap;
                        if (const auto* va = splineRead->data.findKey("vertices"); va && va->kind == FrameValue::Kind::Array) {
                            vIds.reserve(va->arrayVal.size());
                            vMap.reserve(va->arrayVal.size());
                            for (const auto& item : va->arrayVal) {
                                if (item.kind == FrameValue::Kind::String) {
                                    const u32 idx = static_cast<u32>(vIds.size());
                                    vIds.emplace_back(item.strVal);
                                    if (!item.strVal.empty()) vMap.emplace(vIds.back(), idx);
                                }
                            }
                        }
                        std::vector<std::string_view> sIds;
                        if (const auto* sa = splineRead->data.findKey("segments"); sa && sa->kind == FrameValue::Kind::Array) {
                            sIds.reserve(sa->arrayVal.size());
                            for (const auto& item : sa->arrayVal) {
                                if (item.kind == FrameValue::Kind::String) sIds.emplace_back(item.strVal);
                            }
                        }
                        std::vector<u32> freeHandleVerts;
                        if (const auto* fa = splineRead->data.findKey("freeHandles"); fa && fa->kind == FrameValue::Kind::Array) {
                            freeHandleVerts.reserve(fa->arrayVal.size());
                            for (const auto& item : fa->arrayVal) {
                                if (item.kind == FrameValue::Kind::String) {
                                    if (const auto it = vMap.find(item.strVal); it != vMap.end()) {
                                        freeHandleVerts.push_back(it->second);
                                    }
                                }
                            }
                        }
                        comp_sel::SplineCageTopologyView topo{};
                        topo.vertexCount     = static_cast<u32>(vIds.size());
                        topo.segmentCount    = static_cast<u32>(sIds.size());
                        topo.vertexIds       = vIds;
                        topo.segmentIds      = sIds;
                        topo.freeHandleVerts = freeHandleVerts;
                        topo.cellCount       = cellCount;

                        std::vector<comp_sel::ResolvedSplineComp> resolved;
                        u32 badIdx = kInvalidU32;
                        const comp_sel::Status st = comp_sel::validateSplineSelectionBatch(
                            modeEnum, topo, reqToks, resolved, &badIdx);
                        if (st != comp_sel::Status::Ok) {
                            const std::string bad = (badIdx < reqToks.size()) ? std::string(reqToks[badIdx]) : std::string{};
                            return {false, "Invalid spline component: " + bad};
                        }
                        validatedComps = reply::array(resolved.size());
                        for (const auto& r : resolved) {
                            switch (r.kind) {
                            case comp_sel::SplineTokenKind::Vertex:     reply::item(validatedComps, vIds[r.index]); break;
                            case comp_sel::SplineTokenKind::Segment:    reply::item(validatedComps, sIds[r.index]); break;
                            case comp_sel::SplineTokenKind::SegHandleA: reply::item(validatedComps, "h:" + std::string(sIds[r.index]) + ":ha"); break;
                            case comp_sel::SplineTokenKind::SegHandleB: reply::item(validatedComps, "h:" + std::string(sIds[r.index]) + ":hb"); break;
                            case comp_sel::SplineTokenKind::FreeIn:     reply::item(validatedComps, "free:" + std::string(vIds[r.index]) + ":in"); break;
                            case comp_sel::SplineTokenKind::FreeOut:    reply::item(validatedComps, "free:" + std::string(vIds[r.index]) + ":out"); break;
                            case comp_sel::SplineTokenKind::Cell:       reply::item(validatedComps, "cell:" + std::to_string(r.index)); break;
                            case comp_sel::SplineTokenKind::Invalid:    break;
                            }
                        }
                    } else {
                        std::vector<i64> ints;
                        if (!integerList(components, ints) || ints.empty()) {
                            return {false, "Invalid mesh component index"};
                        }
                        std::vector<u32> resolved;
                        const comp_sel::Status st = comp_sel::validateMeshSelectionBatch(
                            modeEnum, selMeshMeta.vertexCount, selMeshMeta.triCount, ints, resolved);
                        if (st != comp_sel::Status::Ok) {
                            return {false, "Invalid mesh component index"};
                        }
                        validatedComps = reply::array(resolved.size());
                        for (u32 idx : resolved) reply::item(validatedComps, idx);
                    }
                }

                const std::string_view tkStr =
                    (singleKind == comp_sel::TargetKind::Mesh) ? "mesh"
                    : (singleKind == comp_sel::TargetKind::SplinePatch) ? "spline_patch"
                    : "spline";
                const std::string_view scopeStr = !validatedComps.arrayVal.empty() ? "components" : "objects";
                auto applyParams = reply::object(splineSourceId.empty() ? 8 : 9);
                reply::field(applyParams, "phase", "apply");
                reply::field(applyParams, "validated", true);
                auto idsArr = reply::array(orderedList.size());
                for (EntityId eid : orderedList) {
                    reply::item(idsArr, scene.guids()[scene.toDense(eid)].toHex());
                }
                reply::field(applyParams, "ids", std::move(idsArr));
                reply::field(applyParams, "primary", scene.guids()[scene.toDense(primary)].toHex());
                reply::field(applyParams, "mode", mode);
                reply::field(applyParams, "scope", scopeStr);
                reply::field(applyParams, "targetKind", tkStr);
                if (!splineSourceId.empty()) {
                    reply::field(applyParams, "sourceId", splineSourceId);
                }
                reply::field(applyParams, "components", std::move(validatedComps));
                host->queueRequest(applySlot, std::move(applyParams));
                return CommandResult::suspendForHostEffects();
            }

            for (EntityId eid : list) {
                if (!eid.isValid() || !scene.isAlive(eid)) return {false, "Selected entity is not alive"};
            }

            std::vector<std::string> parsedComps;
            if (hasComponentsArg) {
                const auto& components = compStr.value();

                comp_sel::TargetKind singleKind = comp_sel::TargetKind::None;
                const SplineNodeData* sd = nullptr;
                u32 meshIdx = kInvalidU32;
                if (list.size() == 1u) {
                    const EntityId eid = list[0];
                    const u32 sl = scene.toDense(eid);
                    const EntityKind k = scene.kinds()[sl];
                    const auto [splineEid, resolvedSd] = resolveEditableSpline(eid);
                    (void)splineEid;
                    if (resolvedSd != nullptr && (k == EntityKind::Spline || k == EntityKind::SplinePatch)) {
                        sd = resolvedSd;
                        singleKind = (k == EntityKind::SplinePatch)
                            ? comp_sel::TargetKind::SplinePatch
                            : comp_sel::TargetKind::Spline;
                    } else if (k == EntityKind::Mesh) {
                        singleKind = comp_sel::TargetKind::Mesh;
                        meshIdx = scene.meshIndices()[sl];
                    }
                }
                const comp_sel::Status reqSt = comp_sel::validateSelectRequest(
                    modeEnum, static_cast<u32>(list.size()), singleKind, true,
                    static_cast<u32>(components.arrayVal.size()));
                if (reqSt != comp_sel::Status::Ok) {
                    return {false, std::string(comp_sel::statusMessage(reqSt))};
                }
                HostMeshMeta selMeshMeta{};
                const bool hasSelMesh = (meshes && meshIdx < meshes->size()) ||
                                        (!meshes && scene.resolveMeshMeta(meshIdx, selMeshMeta));
                if (singleKind == comp_sel::TargetKind::Mesh && !hasSelMesh) {
                    return {false, "Object has no mesh"};
                }
                if (!components.arrayVal.empty()) {
                    if (singleKind == comp_sel::TargetKind::Spline || singleKind == comp_sel::TargetKind::SplinePatch) {
                        BuiltSplineTopo bt;
                        if (!BuiltSplineTopo::build(sd->cage, modeEnum == comp_sel::Mode::Polygon, bt)) {
                            return {false, "Cannot resolve spline cells"};
                        }
                        std::vector<std::string_view> reqToks;
                        reqToks.reserve(components.arrayVal.size());
                        for (const auto& component : components.arrayVal) {
                            if (component.kind != FrameValue::Kind::String) {
                                return {false, "Expected spline component IDs"};
                            }
                            reqToks.emplace_back(component.strVal);
                        }
                        std::vector<comp_sel::ResolvedSplineComp> resolved;
                        u32 badIdx = kInvalidU32;
                        const comp_sel::Status st = comp_sel::validateSplineSelectionBatch(
                            modeEnum, bt.view(), reqToks, resolved, &badIdx);
                        if (st != comp_sel::Status::Ok) {
                            const std::string bad = (badIdx < reqToks.size()) ? std::string(reqToks[badIdx]) : std::string{};
                            return {false, "Invalid spline component: " + bad};
                        }
                        parsedComps.reserve(resolved.size());
                        for (const auto& r : resolved) {
                            switch (r.kind) {
                            case comp_sel::SplineTokenKind::Vertex:     parsedComps.push_back(bt.ownedVIds[r.index]); break;
                            case comp_sel::SplineTokenKind::Segment:    parsedComps.push_back(bt.ownedSIds[r.index]); break;
                            case comp_sel::SplineTokenKind::SegHandleA: parsedComps.push_back("h:" + bt.ownedSIds[r.index] + ":ha"); break;
                            case comp_sel::SplineTokenKind::SegHandleB: parsedComps.push_back("h:" + bt.ownedSIds[r.index] + ":hb"); break;
                            case comp_sel::SplineTokenKind::FreeIn:     parsedComps.push_back("free:" + bt.ownedVIds[r.index] + ":in"); break;
                            case comp_sel::SplineTokenKind::FreeOut:    parsedComps.push_back("free:" + bt.ownedVIds[r.index] + ":out"); break;
                            case comp_sel::SplineTokenKind::Cell:       parsedComps.push_back("cell:" + std::to_string(r.index)); break;
                            case comp_sel::SplineTokenKind::Invalid:    break;
                            }
                        }
                    } else {
                        const u32 nVerts = meshes
                            ? mesh_edit::LogicalMeshTopology::build((*meshes)[meshIdx]).logicalVertexCount()
                            : selMeshMeta.vertexCount;
                        const u32 nTris  = meshes
                            ? static_cast<u32>((*meshes)[meshIdx].indices.size() / 3u)
                            : selMeshMeta.triCount;
                        std::vector<i64> ints;
                        if (!integerList(components, ints) || ints.empty()) {
                            return {false, "Invalid mesh component index"};
                        }
                        std::vector<u32> resolved;
                        const comp_sel::Status st = comp_sel::validateMeshSelectionBatch(modeEnum, nVerts, nTris, ints, resolved);
                        if (st != comp_sel::Status::Ok) {
                            return {false, "Invalid mesh component index"};
                        }
                        parsedComps.reserve(resolved.size());
                        for (u32 idx : resolved) parsedComps.push_back(std::to_string(idx));
                    }
                }
            }

            const EntityId primary = list.empty() ? EntityId::invalid() : list.front();
            if (modeEnum == comp_sel::Mode::Object) {
                if (!scene.selectObjectRows(list)) return {false, "Selected object is no longer available"};
            } else scene.setSelectionWithPrimary(list, primary);
            setLiveSelectionMode(state, mode);
            state->selectedComponents = parsedComps;
            bool canComp = false;
            if (modeEnum != comp_sel::Mode::Object && list.size() == 1u) {
                const EntityKind k0 = scene.kinds()[scene.toDense(list[0])];
                canComp = (k0 == EntityKind::Mesh || k0 == EntityKind::Spline || k0 == EntityKind::SplinePatch);
            }
            state->selectionScope = (modeEnum != comp_sel::Mode::Object && (!parsedComps.empty() || canComp)) ? "components" : "objects";
            syncLiveComponentSelection(scene, state);
            if (modeEnum == comp_sel::Mode::Object) return {true, {}, scene.selectedEntity()};

            auto out = reply::object(4);
            reply::field(out, "mode", mode);
            reply::field(out, "count", scene.selectedCount());
            reply::field(out, "ids", selectedHashes(scene));
            auto& components = reply::field(out, "components", reply::array(parsedComps.size()));
            for (auto& key : parsedComps) {
                u32 number{};
                const auto end = key.data() + key.size();
                const auto [next, ec] = std::from_chars(key.data(), end, number);
                if (ec == std::errc{} && next == end) reply::item(components, number);
                else reply::item(components, std::move(key));
            }
            return CommandResult::data(std::move(out), list.empty() ? EntityId::invalid() : list[0]);
        });

    bus.registerCommand(Operation::Inspect,
        [&scene, meshes, state](const CommandArgs&) -> CommandResult {
            if (!meshes && state->effects) {
                auto* fx = state->effects;
                const u32 querySlot = fx->nextRequestSlot();
                if (auto* rep = fx->replyFor(querySlot)) return finishHostReply(*rep);
                fx->queueRequest(querySlot, reply::record({{"phase", "query"}}));
                return CommandResult::suspendForHostEffects();
            }
            u64 totalVerts = 0, totalTris = 0, totalMeshes = 0;
            const auto& mats = scene.materials();
            const std::string liveMode = getLiveSelectionMode(state);
            const u8 activeViewIdx = std::min<u8>(scene.savedActiveViewIndex(), 3u);
            const auto [cam, vw, vh] = activePane(*state);
            const auto record = hash::cameraRecord(scene, state->viewport.mainPerspective ? state->viewport.mainPerspective : &cam);
            const auto camArr = record.values();

            using reply::field;
            auto out = reply::object(14);
            field(out, "count", scene.count());
            field(out, "selected", scene.selectedCount());
            field(out, "materialCount", mats.size());
            field(out, "isolated", scene.isIsolated());
            field(out, "shadingMode", static_cast<u32>(scene.savedShadingMode()));
            auto& view = field(out, "view", reply::object(8));
            field(view, "index", activeViewIdx);
            field(view, "single", scene.savedSingleView());
            field(view, "shading", view::shadingTokenFromSaved(scene.savedViewShading(activeViewIdx)));
            auto& shadings = field(view, "shadings", reply::array(4));
            for (u8 i = 0; i < 4; ++i) reply::item(shadings, view::shadingTokenFromSaved(scene.savedViewShading(i)));
            field(view, "camera", reply::list(camArr));
            field(view, "mode", liveMode);
            field(view, "navigationOwnedByAnimation", scene.isCameraNavigationOwnedByAnimation(scene.firstEnabledCamera()));
            field(view, "solo", scene.isIsolated());
            field(out, "materials", reply::array());
            auto& lights = field(out, "lights", reply::array());
            auto& lighting = field(out, "lighting", reply::object(3));
            field(lighting, "revision", scene.lightRevision());
            field(lighting, "ambient", reply::numbers(0.035, 0.26));
            auto& sources = field(lighting, "sources", reply::array());
            const auto appendLobe = [&](Vec3d direction, const auto& color, f64 sharpness, f64 energy) -> FrameValue& {
                auto& row = reply::item(sources, reply::object(5));
                field(row, "direction", reply::numbers(direction.x, direction.y, direction.z));
                field(row, "sharp", sharpness);
                field(row, "color", reply::numbers(color.x, color.y, color.z));
                field(row, "energy", energy);
                return row;
            };
            for (u32 i = 0; i < scene.count(); ++i) {
                const auto eid = scene.entityIds()[i];
                if (const auto* lp = scene.lightParams(eid)) {
                    const auto dir = normalize(scene.worldTransforms()[i].transformVector({1.0, 0.0, 0.0}));
                    auto& light = reply::item(lights, reply::object(5));
                    const auto hash = scene.guids()[i].toHex();
                    const auto profile = projectLight(lp->intensity, lp->radius);
                    const bool directional = lp->kind == LightKind::Directional;
                    auto& source = appendLobe(directional ? -dir : dir, lp->color, directional ? profile.sharpness : 1.0,
                        scene.isSlotEnabledEffective(i) ? (directional ? profile.energy : lp->intensity) : 0.0);
                    field(source, "hash", hash);
                    field(light, "hash", hash);
                    field(light, "name", scene.names()[i]);
                    field(light, "color", reply::numbers(lp->color.x, lp->color.y, lp->color.z));
                    field(light, "direction", reply::numbers(dir.x, dir.y, dir.z));
                    field(light, "intensity", lp->intensity);
                }
                const auto mi = scene.meshIndices()[i];
                const auto* br = scene.kinds()[i] == EntityKind::Boolean ? scene.booleanEvalReport(eid) : nullptr;
                if (br && br->evaluated && br->empty) continue;
                if (meshes && mi < meshes->size() && (*meshes)[mi].indices.size() >= 3u) {
                    totalVerts += (*meshes)[mi].positions.size();
                    totalTris += (*meshes)[mi].indices.size() / 3u;
                    ++totalMeshes;
                } else if (HostMeshMeta meta{}; !meshes && scene.resolveMeshMeta(mi, meta) && meta.triCount > 0u) {
                    totalVerts += meta.vertexCount;
                    totalTris += meta.triCount;
                    ++totalMeshes;
                }
            }
            for (const auto& fill : studioFillLights(static_cast<u32>(sources.arrayVal.size())))
                appendLobe(fill.direction, fill.color, fill.sharpness, fill.energy);
            pullLiveComponentSelection(scene, state);
            field(out, "selection", liveSelectionValue(scene, liveMode, state->selectionScope, state->selectedComponents));
            field(out, "objects", reply::array());
            field(out, "entities", reply::array());
            auto& stats = field(out, "stats", reply::object(3));
            field(stats, "meshes", totalMeshes);
            field(stats, "vertices", totalVerts);
            field(stats, "triangles", totalTris);

            // Objects use authored order, the native entities list uses dense slots.
            SceneInspection inspection;
            if (!inspection.read(scene, meshes, cam, vh)) return {false, "Invalid inspection hierarchy or bounds"};
            auto result = CommandResult::data(std::move(out));
            result.message.reserve(static_cast<size_t>(scene.count()) * 640);
            result.value->view("materials", mats.size(), [&mats](size_t i, FrameValue& row) {
                const auto& m = mats[i];
                row = reply::object(15);
                field(row, "index", i);
                field(row, "uid", m.uid.toHex());
                field(row, "name", m.name);
                field(row, "h", m.h);
                field(row, "s", m.s);
                field(row, "l", m.l);
                field(row, "emm", m.emm);
                field(row, "rough", m.rough);
                field(row, "metal", m.metal);
                field(row, "opac", m.opac);
                field(row, "bump", m.bump);
                field(row, "heightBump", m.heightBump);
                field(row, "ior", m.ior);
                field(row, "sss", m.sss);
                field(row, "sssRadius", m.sssRadius);
            });
            result.value->view("objects", scene.count(),
                [&scene, meshes, state, view = std::move(inspection)](size_t i, FrameValue& row) {
                    const auto slot = view.order[i];
                    const auto hash = scene.guids()[slot].toHex();
                    describeEntity(row, scene, meshes, scene.entityIds()[slot], hash, false,
                                   lookupMeshStorageHint(state.get(), hash), &view);
                });
            result.value->view("entities", scene.count(), [&scene, meshes](size_t i, FrameValue& row) {
                row = reply::object(6);
                field(row, "id", scene.entityIds()[i].raw);
                field(row, "guid", scene.guids()[i].toHex());
                field(row, "name", scene.names()[i]);
                field(row, "kind", entityKindBadge(scene.kinds()[i]));
                const auto mi = scene.meshIndices()[i];
                if (meshes && mi < meshes->size()) {
                    field(row, "vertices", (*meshes)[mi].positions.size());
                    field(row, "triangles", (*meshes)[mi].indices.size() / 3u);
                } else if (HostMeshMeta meta{}; !meshes && scene.resolveMeshMeta(mi, meta)) {
                    field(row, "vertices", meta.vertexCount);
                    field(row, "triangles", meta.triCount);
                }
            });
            return result;
        });

    const auto localize = [&scene, meshes, state](std::span<const EntityId> ids) -> CommandResult {
        if (!meshes) return {false, "Mesh store unavailable"};
        if (!state->fileRuntime) return {false, "File runtime unavailable"};
        std::string error;
        if (!state->fileRuntime->makeInstancesEditable(scene, *meshes, ids, error))
            return {false, std::move(error)};
        return {true, "Localized Instances", ids.front()};
    };
    auto runConvertOne = [&scene, meshes, localize](EntityId id) -> CommandResult {
        using namespace convert;
        if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive", {}, "NOT_FOUND"};
        if (meshes && !scene.ensureFullPatchMeshes(*meshes)) return {false, "Cannot resolve full patch detail"};

        // Evaluate hierarchy and CAD generators BEFORE classification/baking so dirty/reloaded/undone
        // nested generators (e.g. Boolean(Unite(...))) have fresh meshes/errors ready (C-142).
        {
            JobSystem jobs(1);
            scene.evaluateHierarchy(jobs);
            if (meshes && scene.hasCadGenerators()) {
                scene.publishCad(*meshes);
                scene.evaluateHierarchy(jobs);
            }
        }

        const u32 slot = scene.toDense(id);
        if (scene.kinds()[slot] == EntityKind::Cloner || scene.kinds()[slot] == EntityKind::Symmetry) {
            std::vector<EvaluatedOccurrence> probe;
            (void)scene.collectGeneratorOccurrencesFor(id, probe, true);
        }
        std::vector<SceneNode> cNodes;
        std::vector<RefEdge> cRefs;
        std::vector<u32> cSolo;
        scene.buildConvertInputs(cNodes, cRefs, cSolo);
        CleanupOptions emptyOpts{};
        emptyOpts.ownerSlot = slot;
        ConvertPlan cPlan{};
        const Status st = planConvert(cNodes, cRefs, slot, {}, cSolo, emptyOpts, true, cPlan);
        if (st == Status::Unsupported || st == Status::RejectError || st == Status::RejectMorph || st == Status::InvalidInput) {
            if (st == Status::RejectError) {
                if (const auto* err = scene.effectiveObjectError(id)) return {false, *err, {}, statusCode(st)};
            }
            return {false, statusMessage(st), {}, statusCode(st)};
        }

        if (cPlan.action == ConvertAction::NoOp) {
            // Editable Spline with generated mesh still supports legacy mesh bake if present; otherwise no-op/unsupported.
            if (scene.kinds()[slot] == EntityKind::Spline && scene.meshIndices()[slot] != kInvalidU32) {
                const auto baked = scene.bakeGeneratorToEntities(id, true);
                if (!baked.empty()) return {true, "Baked 1 entity(s)", baked.front()};
            }
            if (scene.kinds()[slot] == EntityKind::Spline) {
                return {true, "Already editable spline", id};
            }
            return {false, "Selected entity is not an active generator", {}, "INVALID_ARGUMENT"};
        }

        if (cPlan.action == ConvertAction::QuadPatchToPatch) {
            if (const QuadPatchTag* qt = scene.quadPatchTag(id); qt != nullptr && meshes) {
                const u32 mIdx = scene.meshIndices()[slot];
                if (mIdx < meshes->size()) {
                    const u32 cells = qt->cells;
                    const CanonicalMesh& srcMesh = (qt->hasSourceBackup && qt->sourceBackup) ? *qt->sourceBackup : (*meshes)[mIdx];
                    const auto qp = cad::QuadSplinePatchParams::forMesh(srcMesh, cells);
                    const u32 subdiv = qp.subdiv;
                    SplineCageData bakedCage{};
                    if (qt->liveCage && qt->appliedCells == cells) {
                        bakedCage = *qt->liveCage;
                    } else {
                        JobSystem jobs(2);
                        if (!cad::convertMeshToQuadSplinePatch(srcMesh, qp, bakedCage, &jobs, nullptr, nullptr, {}, qt->cachedBvh.get())) {
                            return {false, "Quad Patch bake failed"};
                        }
                    }
                    if (!scene.bakeQuadPatchTagToSplinePatchWithUndo(id, std::move(bakedCage), subdiv, *meshes, true)) {
                        return {false, "Quad Patch bake failed"};
                    }
                    return {true, "Baked Quad Patch to editable SplinePatch", id};
                }
            }
            return {false, "Quad Patch bake failed"};
        }

        if (cPlan.action == ConvertAction::MeshToPatch) {
            if (!meshes) return {false, "Mesh store unavailable"};
            if (!scene.convertMeshEntityToSplinePatchInPlace(id, *meshes)) {
                return {false, "Object cannot be converted", {}, "UNSUPPORTED"};
            }
            JobSystem jobs(1);
            scene.evaluateHierarchy(jobs);
            return {true, "Converted mesh to editable SplinePatch", id};
        }

        if (cPlan.action == ConvertAction::UnpackInstance) {
            return localize({&id, 1});
        }

        const auto baked = scene.bakeGeneratorToEntities(id, true);
        if (baked.empty()) return {false, "Selected entity is not an active generator"};
        CommandResult r{true, "Baked " + std::to_string(baked.size()) + " entity(s)", baked.front()};
        JobSystem jobs(1);
        scene.evaluateHierarchy(jobs);
        if (meshes && scene.hasCadGenerators()) {
            scene.publishCad(*meshes);
            scene.evaluateHierarchy(jobs);
        }
        r.affectedEntity = (r.affectedEntity.isValid() && scene.isAlive(r.affectedEntity)) ? r.affectedEntity
                         : (scene.isAlive(id) ? id : EntityId::invalid());
        return r;
    };

    auto mergeSplineCagesInFrame = [&scene](const std::vector<EntityId>& list,
                                            bool fromPatch,
                                            SplineCageData& outCage,
                                            std::vector<EntityId>& outConsumed) -> bool {
        outCage = {};
        outConsumed.clear();
        if (list.empty() || !scene.isAlive(list[0])) return false;
        const u32 baseSl = scene.toDense(list[0]);
        Mat4d baseInv{};
        if (!Mat4d::tryInverseAffine(scene.worldTransforms()[baseSl], baseInv)) return false;

        std::unordered_set<u32> seen;
        spline_generators::CageConnection connection;
        for (EntityId id : list) {
            if (!scene.isAlive(id) || !seen.insert(id.raw).second) continue;
            if (fromPatch) {
                const Mat4d rel = Mat4d::mulAffine(baseInv, scene.worldTransforms()[scene.toDense(id)]);
                bool gotAny = false;
                for (EntityId ch : scene.childrenOf(id)) {
                    std::vector<SplineCageData> inputs;
                    scene.collectSplineCagesInGenSpace(id, ch, inputs);
                    for (const auto& c : inputs) {
                        if (!c.vertices.empty()) { connection.append(outCage, c, rel); gotAny = true; }
                    }
                }
                if (!gotAny) {
                    if (const auto* sd = scene.splineData(id); sd && !sd->cage.vertices.empty()) {
                        connection.append(outCage, sd->cage, rel);
                        gotAny = true;
                    }
                }
                if (gotAny) outConsumed.push_back(id);
            } else {
                const SplineNodeData* sd = scene.splineData(id);
                SplineCageData generated;
                const SplineCageData* cage = sd ? &sd->cage : nullptr;
                if (!cage || cage->vertices.empty()) {
                    if (const auto* ps = scene.paramSplineDesc(id)) parametric::generateParamSpline(*ps, generated);
                    if (generated.vertices.empty()) continue;
                    cage = &generated;
                }
                const Mat4d rel = Mat4d::mulAffine(baseInv, scene.worldTransforms()[scene.toDense(id)]);
                connection.append(outCage, *cage, rel);
                outConsumed.push_back(id);
            }
        }
        if (outConsumed.size() < 2u || outCage.vertices.empty()) return false;
        outCage.nextId = syncSplineNextId(outCage);
        return true;
    };

    auto connectMeshList = [&scene, meshes](const std::vector<EntityId>& list, EntityId& outCreated) -> CommandResult {
        using namespace convert;
        outCreated = EntityId::invalid();
        if (!meshes) return {false, "Mesh store unavailable"};
        if (list.size() < 2u || !scene.isAlive(list[0])) return {false, "Need at least 2 meshes to connect"};
        JobSystem jobs(1);
        scene.evaluateHierarchy(jobs);

        const u32 baseSl = scene.toDense(list[0]);
        const Mat4d baseW = scene.placedEntityWorld(list[0], scene.worldTransforms()[baseSl]);
        Mat4d baseInv{};
        if (!Mat4d::tryInverseAffine(baseW, baseInv)) return {false, "Cannot invert transform"};

        std::vector<mesh_edit::ConnectSource> srcs;
        std::vector<EntityId> consumedIds;
        std::unordered_set<u32> consumedSet;
        for (EntityId id : list) {
            if (!scene.isAlive(id) || !consumedSet.insert(id.raw).second) continue;
            if (scene.morphTag(id) != nullptr || scene.resolveMorphOwner(id).isValid()) {
                return {false, "Finish or remove Morph before changing topology", {}, "INVALID_ARGUMENT"};
            }
            const u32 sl = scene.toDense(id);
            const u32 mi = scene.meshIndices()[sl];
            if (mi >= meshes->size()) continue;
            const Mat4d srcW = scene.placedEntityWorld(id, scene.worldTransforms()[sl]);
            srcs.push_back({&(*meshes)[mi], Mat4d::mulAffine(baseInv, srcW), scene.effectiveMaterialId(id)});
            consumedIds.push_back(id);
        }
        if (srcs.size() < 2u) return {false, "Need at least 2 meshes to connect"};

        const EntityId basePar = scene.parentOf(list[0]);
        const EntityId baseTfPar = scene.transformParentOf(list[0]);
        Mat4d baseLocal = baseW;
        if (baseTfPar.isValid()) {
            Mat4d invTfPar{};
            if (!Mat4d::tryInverseAffine(scene.worldTransforms()[scene.toDense(baseTfPar)], invTfPar)) {
                return {false, "Cannot invert parent transform"};
            }
            baseLocal = Mat4d::mulAffine(invTfPar, baseW);
        }
        if (!SceneFrame(baseLocal).finite()) return {false, "Connected transform is not finite"};

        CanonicalMesh combined{};
        if (!mesh_edit::connectMeshes(srcs, combined)) return {false, "Connect failed"};
        combined.name = scene.names()[baseSl];
        const u32 newMi = static_cast<u32>(meshes->size());
        const BoundingSphere4f sph = combined.sphere;
        meshes->push_back(std::move(combined));

        EntityCreateDesc d{};
        d.name        = (*meshes)[newMi].name;
        d.kind        = EntityKind::Mesh;
        d.parent      = basePar;
        d.local       = baseLocal;
        d.pivot       = scene.pivotFrames()[baseSl];
        d.meshIndex   = newMi;
        d.localSphere = sph;
        d.materialId  = scene.effectiveMaterialId(list[0]);

        HistoryEntry he{};
        he.label = "Connect Meshes";
        const EntityId nid = scene.createEntity(d);
        scene.evaluateHierarchy(jobs);
        he.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(nid)});

        std::vector<SceneNode> cNodes;
        std::vector<RefEdge> cRefs;
        std::vector<u32> cSolo;
        scene.buildConvertInputs(cNodes, cRefs, cSolo);
        std::vector<u32> consumedSlots;
        consumedSlots.reserve(consumedIds.size());
        for (EntityId cid : consumedIds) {
            if (scene.isAlive(cid)) {
                const u32 cs = scene.toDense(cid);
                if (scene.kinds()[cs] == EntityKind::Mesh) consumedSlots.push_back(cs);
            }
        }
        CleanupOptions opts{};
        opts.ownerSlot              = scene.toDense(nid);
        opts.liftExternalDestSlot   = basePar.isValid() ? scene.toDense(basePar) : kInvalidU32;
        opts.liftNestedDestSlot     = scene.toDense(nid);
        opts.removeAllDescendants   = false;
        opts.expandConsumedSubtrees = false;
        opts.soloActive             = scene.isIsolated();
        CleanupPlan cleanup{};
        if (planConsumedCleanup(cNodes, cRefs, consumedSlots, cSolo, opts, cleanup) == Status::Ok) {
            scene.applyConvertCleanup(cleanup, &he, true);
        }
        scene.commitHistory(std::move(he));
        outCreated = nid;
        return {true, "Connected " + std::to_string(srcs.size()) + " meshes", nid};
    };

    bus.registerCommand(Operation::Connect,
        [&scene, meshes, state, localize, runConvertOne, mergeSplineCagesInFrame, connectMeshList](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                auto* fx = state->effects;
                const u32 applySlot = fx->nextRequestSlot();
                if (auto* rep = fx->replyFor(applySlot)) return finishHostReply(*rep);
                const auto& list = *CommandBus::getArg<std::vector<EntityId>>(args, "ids");
                if (list.empty()) {
                    return {false, "Choose convertible geometry", {}, "UNSUPPORTED"};
                }
                std::vector<std::string> idsHex;
                idsHex.reserve(list.size());
                std::unordered_set<u64> seen;
                seen.reserve(list.size());
                for (EntityId id : list) {
                    if (!id.isValid() || !scene.isAlive(id)) {
                        return {false, "Entity not alive", {}, "NOT_FOUND"};
                    }
                    const u32 sl = scene.toDense(id);
                    if (!convert::isConnectableKind(scene.kinds()[sl])) {
                        return {false, "Choose convertible geometry", {}, "UNSUPPORTED"};
                    }
                    if (seen.insert(id.raw).second) {
                        idsHex.push_back(scene.guids()[sl].toHex());
                    }
                }
                auto idsArr = reply::array(idsHex.size());
                for (const auto& hex : idsHex) reply::item(idsArr, hex);
                fx->queueRequest(applySlot, reply::record({
                    {"phase", "apply"},
                    {"ids", std::move(idsArr)}
                }));
                return CommandResult::suspendForHostEffects();
            }
            using namespace convert;
            const auto& list = *CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            if (list.empty()) return {false, "No entities provided to connect", {}, "INVALID_ARGUMENT"};
            if (meshes && !scene.ensureFullPatchMeshes(*meshes)) return {false, "Cannot resolve full patch detail"};

            {
                JobSystem jobs(1);
                scene.evaluateHierarchy(jobs);
                if (meshes && scene.hasCadGenerators()) {
                    scene.publishCad(*meshes);
                    scene.evaluateHierarchy(jobs);
                }
            }

            std::vector<SceneNode> cNodes;
            std::vector<RefEdge> cRefs;
            std::vector<u32> cSolo;
            scene.buildConvertInputs(cNodes, cRefs, cSolo);
            std::vector<u32> reqSlots;
            reqSlots.reserve(list.size());
            for (EntityId id : list) {
                if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive", {}, "NOT_FOUND"};
                reqSlots.push_back(scene.toDense(id));
            }

            ConnectPlan plan{};
            const Status planSt = planConnect(cNodes, reqSlots, plan);
            if (planSt != Status::Ok) {
                return {false, statusMessage(planSt), {}, statusCode(planSt)};
            }

            // Fast path: all top-level roots are Instances -> atomic FileInstanceManager localization.
            if (plan.allInstances) {
                std::vector<EntityId> instIds;
                instIds.reserve(plan.roots.size());
                for (u32 r : plan.roots) instIds.push_back(scene.entityIds()[r]);
                auto result = localize(instIds);
                if (result.ok) result.projection = ResultType::PromotedObjects;
                return result;
            }

            // Resolve every step's slots to stable EntityIds and preserve root request order!
            std::unordered_map<u32, u32> rootRankBySlot;
            rootRankBySlot.reserve(plan.roots.size());
            for (u32 ri = 0u; ri < plan.roots.size(); ++ri) rootRankBySlot[plan.roots[ri]] = ri;

            struct ResolvedStep {
                ConnectStepKind       kind = ConnectStepKind::PassThroughMesh;
                ConvertAction         singleAction = ConvertAction::NoOp;
                std::vector<EntityId> ids;
                std::vector<u32>      ranks;
            };
            std::vector<ResolvedStep> steps;
            steps.reserve(plan.steps.size());
            for (const auto& s : plan.steps) {
                ResolvedStep rs{};
                rs.kind = s.kind;
                rs.singleAction = s.singleAction;
                rs.ids.reserve(s.slots.size());
                rs.ranks.reserve(s.slots.size());
                for (u32 sl : s.slots) {
                    rs.ids.push_back(scene.entityIds()[sl]);
                    const auto it = rootRankBySlot.find(sl);
                    rs.ranks.push_back(it != rootRankBySlot.end() ? it->second : kInvalidU32);
                }
                steps.push_back(std::move(rs));
            }

            const bool ownBatch = (steps.size() > 1u && !scene.inAtomicBatch());
            if (ownBatch && !scene.beginAtomicBatch(steps.size() + 4u)) {
                return {false, "Cannot reserve atomic history", {}, "HISTORY_BUDGET"};
            }
            auto failOut = [&](CommandResult err) -> CommandResult {
                if (ownBatch) scene.rollbackAtomicBatch();
                return err;
            };

            struct RankedId { u32 rank = kInvalidU32; EntityId id = EntityId::invalid(); };
            std::vector<RankedId> converted;
            std::vector<RankedId> meshBucket;
            JobSystem jobs(1);

            for (auto& step : steps) {
                const u32 firstRank = step.ranks.empty() ? kInvalidU32 : step.ranks[0];
                switch (step.kind) {
                case ConnectStepKind::UnpackInstance: {
                    auto r = localize(step.ids);
                    if (!r.ok) return failOut(std::move(r));
                    converted.push_back({firstRank, step.ids[0]});
                    break;
                }
                case ConnectStepKind::QuadPatchToPatch:
                case ConnectStepKind::ConvertSingle: {
                    auto r = runConvertOne(step.ids[0]);
                    if (!r.ok) return failOut(std::move(r));
                    const EntityId outId = r.affectedEntity.isValid() ? r.affectedEntity : step.ids[0];
                    if (step.kind == ConnectStepKind::ConvertSingle && meshes && scene.isAlive(outId) &&
                        scene.kinds()[scene.toDense(outId)] == EntityKind::Mesh &&
                        scene.meshIndices()[scene.toDense(outId)] < meshes->size()) {
                        meshBucket.push_back({firstRank, outId});
                    } else {
                        converted.push_back({firstRank, outId});
                    }
                    break;
                }
                case ConnectStepKind::PassThroughMesh: {
                    meshBucket.push_back({firstRank, step.ids[0]});
                    break;
                }
                case ConnectStepKind::ConnectReplicaGroup: {
                    const EntityId grp = step.ids[0];
                    if (!scene.isAlive(grp)) return failOut({false, "Entity not alive"});
                    const u32 gsl = scene.toDense(grp);
                    const EntityKind gk = scene.kinds()[gsl];
                    scene.evaluateHierarchy(jobs);

                    // Check if replica group has ONLY surfaces (no bare curves) -> collapse to 1 Mesh!
                    bool hasBareCurve = false;
                    {
                        std::vector<EntityId> st = scene.childrenOf(grp);
                        while (!st.empty() && !hasBareCurve) {
                            const EntityId c = st.back(); st.pop_back();
                            if (!scene.isAlive(c)) continue;
                            const u32 cs = scene.toDense(c);
                            if ((scene.flags()[cs] & kEntityEnabled) == 0u) continue;
                            const EntityKind ck = scene.kinds()[cs];
                            if ((ck == EntityKind::Spline || ck == EntityKind::ParamSpline) && scene.meshIndices()[cs] == kInvalidU32) {
                                hasBareCurve = true;
                            } else if (ck == EntityKind::Group || ck == EntityKind::Symmetry || ck == EntityKind::Cloner) {
                                for (EntityId ch : scene.childrenOf(c)) st.push_back(ch);
                            }
                        }
                    }

                    std::vector<EvaluatedOccurrence> occs;
                    if (meshes && !hasBareCurve) {
                        if (gk == EntityKind::Group) {
                            scene.collectEvaluatedOccurrences(occs, false);
                            std::erase_if(occs, [&](const EvaluatedOccurrence& o) {
                                return !(o.ownerId == grp || scene.isAncestorOf(grp, o.ownerId));
                            });
                        } else {
                            if (!scene.collectGeneratorOccurrencesFor(grp, occs, true)) {
                                return failOut({false, "Cannot evaluate generator occurrences"});
                            }
                        }
                    }

                    std::vector<mesh_edit::ConnectSource> srcs;
                    Mat4d baseInv{};
                    if (meshes && !hasBareCurve && !occs.empty() &&
                        Mat4d::tryInverseAffine(scene.worldTransforms()[gsl], baseInv)) {
                        for (const auto& o : occs) {
                            if (o.meshIndex < meshes->size() && !(*meshes)[o.meshIndex].indices.empty()) {
                                srcs.push_back({&(*meshes)[o.meshIndex], Mat4d::mulAffine(baseInv, o.world), o.materialId});
                            }
                        }
                    }

                    if (!srcs.empty()) {
                        CanonicalMesh combined{};
                        if (!mesh_edit::connectMeshes(srcs, combined)) return failOut({false, "Connect failed"});
                        combined.name = scene.names()[gsl];
                        const u32 newMi = static_cast<u32>(meshes->size());
                        const BoundingSphere4f sph = combined.sphere;
                        meshes->push_back(std::move(combined));

                        const EntityId par = scene.parentOf(grp);
                        const EntityId tfPar = scene.transformParentOf(grp);
                        Mat4d localM = scene.worldTransforms()[gsl];
                        if (tfPar.isValid()) {
                            Mat4d invTf{};
                            if (!Mat4d::tryInverseAffine(scene.worldTransforms()[scene.toDense(tfPar)], invTf)) {
                                return failOut({false, "Cannot invert parent transform"});
                            }
                            localM = Mat4d::mulAffine(invTf, localM);
                        }
                        EntityCreateDesc d{};
                        d.name        = (*meshes)[newMi].name;
                        d.kind        = EntityKind::Mesh;
                        d.parent      = par;
                        d.local       = localM;
                        d.pivot       = scene.pivotFrames()[gsl];
                        d.meshIndex   = newMi;
                        d.localSphere = sph;
                        d.materialId  = scene.effectiveMaterialId(grp);

                        HistoryEntry he{};
                        he.label = "Connect Group";
                        const EntityId nid = scene.createEntity(d);
                        he.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(nid)});

                        std::vector<SceneNode> gNodes;
                        std::vector<RefEdge> gRefs;
                        std::vector<u32> gSolo;
                        scene.buildConvertInputs(gNodes, gRefs, gSolo);
                        CleanupOptions gOpts{};
                        gOpts.ownerSlot            = scene.toDense(grp);
                        gOpts.liftExternalDestSlot = par.isValid() ? scene.toDense(par) : kInvalidU32;
                        gOpts.liftNestedDestSlot   = gOpts.liftExternalDestSlot;
                        gOpts.removeAllDescendants = true;
                        gOpts.includeOwnerInDelete = true;
                        gOpts.soloActive           = scene.isIsolated();
                        CleanupPlan gClean{};
                        if (planConsumedCleanup(gNodes, gRefs, {}, gSolo, gOpts, gClean) == Status::Ok) {
                            scene.applyConvertCleanup(gClean, &he, true);
                        }
                        scene.commitHistory(std::move(he));
                        meshBucket.push_back({firstRank, nid});
                    } else {
                        const auto baked = scene.bakeGeneratorToEntities(grp, true);
                        if (baked.empty()) return failOut({false, "Cannot connect empty group or generator"});
                        converted.push_back({firstRank, baked[0]});
                    }
                    break;
                }
                case ConnectStepKind::MergeSplines: {
                    scene.evaluateHierarchy(jobs);
                    SplineNodeData merged{};
                    std::vector<EntityId> consumedSplines;
                    if (!mergeSplineCagesInFrame(step.ids, false, merged.cage, consumedSplines)) {
                        return failOut({false, "Need at least 2 valid splines to connect"});
                    }
                    merged.approxAngleDeg = merged.cage.approxAngle;
                    const u32 baseSl = scene.toDense(step.ids[0]);
                    const EntityId par = scene.parentOf(step.ids[0]);
                    const EntityId tfPar = scene.transformParentOf(step.ids[0]);
                    Mat4d localM = scene.worldTransforms()[baseSl];
                    if (tfPar.isValid()) {
                        Mat4d invTf{};
                        if (!Mat4d::tryInverseAffine(scene.worldTransforms()[scene.toDense(tfPar)], invTf)) {
                            return failOut({false, "Cannot invert parent transform"});
                        }
                        localM = Mat4d::mulAffine(invTf, localM);
                    }
                    EntityCreateDesc d{};
                    d.name        = scene.names()[baseSl];
                    d.kind        = EntityKind::Spline;
                    d.parent      = par;
                    d.local       = localM;
                    d.pivot       = scene.pivotFrames()[baseSl];
                    d.splineData  = std::move(merged);
                    d.localSphere = spline_edit::computeCageSphere(d.splineData.cage);

                    HistoryEntry he{};
                    he.label = "Connect Splines";
                    const EntityId nid = scene.createEntity(d);
                    scene.evaluateHierarchy(jobs);
                    he.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(nid)});

                    std::vector<SceneNode> sNodes;
                    std::vector<RefEdge> sRefs;
                    std::vector<u32> sSolo;
                    scene.buildConvertInputs(sNodes, sRefs, sSolo);
                    std::vector<u32> sSlots;
                    sSlots.reserve(consumedSplines.size());
                    for (EntityId sid : consumedSplines) if (scene.isAlive(sid)) sSlots.push_back(scene.toDense(sid));
                    CleanupOptions sOpts{};
                    sOpts.ownerSlot              = scene.toDense(nid);
                    sOpts.liftExternalDestSlot   = par.isValid() ? scene.toDense(par) : kInvalidU32;
                    sOpts.liftNestedDestSlot     = scene.toDense(nid);
                    sOpts.removeAllDescendants   = false;
                    sOpts.expandConsumedSubtrees = false;
                    sOpts.soloActive             = scene.isIsolated();
                    CleanupPlan sClean{};
                    if (planConsumedCleanup(sNodes, sRefs, sSlots, sSolo, sOpts, sClean) == Status::Ok) {
                        scene.applyConvertCleanup(sClean, &he, true);
                    }
                    scene.commitHistory(std::move(he));
                    scene.markCadDirty();
                    converted.push_back({firstRank, nid});
                    break;
                }
                case ConnectStepKind::MergePatches: {
                    scene.evaluateHierarchy(jobs);
                    SplineCageData mergedCage{};
                    std::vector<EntityId> consumedPatches;
                    if (!mergeSplineCagesInFrame(step.ids, true, mergedCage, consumedPatches)) {
                        return failOut({false, "Need at least 2 valid spline patches to connect"});
                    }
                    const u32 baseSl = scene.toDense(step.ids[0]);
                    const EntityId par = scene.parentOf(step.ids[0]);
                    const EntityId tfPar = scene.transformParentOf(step.ids[0]);
                    Mat4d localM = scene.worldTransforms()[baseSl];
                    if (tfPar.isValid()) {
                        Mat4d invTf{};
                        if (!Mat4d::tryInverseAffine(scene.worldTransforms()[scene.toDense(tfPar)], invTf)) {
                            return failOut({false, "Cannot invert parent transform"});
                        }
                        localM = Mat4d::mulAffine(invTf, localM);
                    }
                    EntityCreateDesc patchD{};
                    patchD.name        = scene.names()[baseSl];
                    patchD.kind        = EntityKind::SplinePatch;
                    patchD.parent      = par;
                    patchD.local       = localM;
                    patchD.pivot       = scene.pivotFrames()[baseSl];
                    patchD.materialId  = scene.effectiveMaterialId(step.ids[0]);
                    if (const auto* pp = scene.splinePatchParams(step.ids[0])) patchD.splinePatchParams = *pp;

                    EntityCreateDesc srcD{};
                    srcD.name        = "Spline";
                    srcD.kind        = EntityKind::Spline;
                    srcD.splineData.cage           = std::move(mergedCage);
                    srcD.splineData.isSurfacePatch = false;
                    srcD.splineData.approxAngleDeg = srcD.splineData.cage.approxAngle;
                    srcD.localSphere = spline_edit::computeCageSphere(srcD.splineData.cage);

                    // Collect consumed SplinePatch roots AND their direct consumed profile spline children.
                    std::vector<EntityId> toRemove = consumedPatches;
                    for (EntityId pid : consumedPatches) {
                        for (EntityId ch : scene.childrenOf(pid)) {
                            std::vector<SplineCageData> inputs;
                            scene.collectSplineCagesInGenSpace(pid, ch, inputs);
                            if (!inputs.empty()) toRemove.push_back(ch);
                        }
                    }

                    HistoryEntry he{};
                    he.label = "Connect Spline Patches";
                    const EntityId nid = scene.createEntity(patchD);
                    srcD.parent = nid;
                    const EntityId srcId = scene.createEntity(srcD);
                    scene.evaluateHierarchy(jobs);
                    he.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(nid)});
                    he.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(srcId)});

                    std::vector<SceneNode> pNodes;
                    std::vector<RefEdge> pRefs;
                    std::vector<u32> pSolo;
                    scene.buildConvertInputs(pNodes, pRefs, pSolo);
                    std::vector<u32> pSlots;
                    pSlots.reserve(toRemove.size());
                    for (EntityId rid : toRemove) if (scene.isAlive(rid)) pSlots.push_back(scene.toDense(rid));
                    CleanupOptions pOpts{};
                    pOpts.ownerSlot              = scene.toDense(nid);
                    pOpts.liftExternalDestSlot   = par.isValid() ? scene.toDense(par) : kInvalidU32;
                    pOpts.liftNestedDestSlot     = scene.toDense(nid);
                    pOpts.removeAllDescendants   = false;
                    pOpts.expandConsumedSubtrees = false;
                    pOpts.soloActive             = scene.isIsolated();
                    CleanupPlan pClean{};
                    if (planConsumedCleanup(pNodes, pRefs, pSlots, pSolo, pOpts, pClean) == Status::Ok) {
                        scene.applyConvertCleanup(pClean, &he, true);
                    }
                    scene.commitHistory(std::move(he));
                    scene.markCadDirty();
                    if (meshes) {
                        scene.publishCad(*meshes);
                        scene.evaluateHierarchy(jobs);
                    }
                    converted.push_back({firstRank, nid});
                    break;
                }
                case ConnectStepKind::MergeMeshes: {
                    for (size_t i = 0u; i < step.ids.size(); ++i) {
                        const u32 rk = (i < step.ranks.size()) ? step.ranks[i] : firstRank;
                        meshBucket.push_back({rk, step.ids[i]});
                    }
                    break;
                }
                }
            }

            if (!meshBucket.empty()) {
                std::stable_sort(meshBucket.begin(), meshBucket.end(),
                                 [](const RankedId& a, const RankedId& b) { return a.rank < b.rank; });
                if (meshBucket.size() >= 2u) {
                    std::vector<EntityId> allMeshes;
                    allMeshes.reserve(meshBucket.size());
                    for (const auto& item : meshBucket) allMeshes.push_back(item.id);
                    EntityId merged = EntityId::invalid();
                    auto r = connectMeshList(allMeshes, merged);
                    if (!r.ok) return failOut(std::move(r));
                    converted.push_back({meshBucket[0].rank, merged});
                } else {
                    converted.push_back(meshBucket[0]);
                }
            }

            if (ownBatch && !scene.commitAtomicBatch()) {
                scene.rollbackAtomicBatch();
                return {false, "Atomic history budget exceeded", {}, "HISTORY_BUDGET"};
            }

            std::stable_sort(converted.begin(), converted.end(),
                             [](const RankedId& a, const RankedId& b) { return a.rank < b.rank; });
            std::vector<EntityId> liveConverted;
            liveConverted.reserve(converted.size());
            for (const auto& item : converted) {
                if (item.id.isValid() && scene.isAlive(item.id)) liveConverted.push_back(item.id);
            }
            if (liveConverted.empty()) return {false, "Nothing was connected"};
            scene.setSelectionWithPrimary(liveConverted, liveConverted[0]);
            scene.evaluateHierarchy(jobs);
            CommandResult out{true, "Connected " + std::to_string(liveConverted.size()) + " object(s)", liveConverted[0]};
            out.projection = ResultType::PromotedObjects;
            return out;
        });

    bus.registerCommand(Operation::Convert,
        [&scene, meshes, state, runConvertOne](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                auto* fx = state->effects;
                const u32 applySlot = fx->nextRequestSlot();
                if (auto* rep = fx->replyFor(applySlot)) return finishHostReply(*rep);
                const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
                if (!id.isValid() || !scene.isAlive(id)) {
                    return {false, "Entity not alive", {}, "NOT_FOUND"};
                }
                const u32 sl = scene.toDense(id);
                if (convert::classifyConvert(scene.kinds()[sl], 0u, true) == convert::ConvertAction::Unsupported) {
                    return {false, "Object cannot be converted", {}, "UNSUPPORTED"};
                }
                fx->queueRequest(applySlot, reply::record({
                    {"phase", "apply"},
                    {"id", scene.guids()[sl].toHex()}
                }));
                return CommandResult::suspendForHostEffects();
            }
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            return runConvertOne(id);
        });

    bus.registerCommand(Operation::SceneNew,
        [&scene, meshes, state](const CommandArgs&) -> CommandResult {
            if (!meshes && state->effects) {
                auto* fx = state->effects;
                const u32 applySlot = fx->nextRequestSlot();
                if (auto* rep = fx->replyFor(applySlot)) {
                    if (rep->ok) state->clearExportHandles();
                    return finishHostReply(*rep);
                }
                fx->queueRequest(applySlot, reply::record({{"phase", "apply"}}));
                return CommandResult::suspendForHostEffects();
            }
            if (state->viewport.onNewScene) {
                auto res = state->viewport.onNewScene();
                if (res.ok) state->clearExportHandles();
                return res;
            }
            scene.clear();
            if (meshes) meshes->clear();
            state->clearExportHandles();
            if (state->fileRuntime) state->fileRuntime->clear();
            state->activeViewIndex  = 0u;
            state->activeViewSingle = true;
            state->viewCams[0].resetEmptyPerspective();
            state->viewCams[1] = ViewportCamera{ViewKind::Top};
            state->viewCams[2] = ViewportCamera{ViewKind::Right};
            state->viewCams[3] = ViewportCamera{ViewKind::Front};
            state->activeViewCam = state->viewCams[0];
            if (state->viewport.setActive) state->viewport.setActive(state->activeViewCam);
            scene.setSavedActiveViewIndex(0u);
            scene.setSavedSingleView(true);
            scene.resetViewShading();
            setLiveSelectionMode(state, "object");
            state->selectionScope   = "objects";
            state->selectedComponents.clear();
            state->meshStorageHints.clear();
            if (state->fileRuntime) state->fileRuntime->noteRootDocumentEvent({}, "reset", scene);
            return {true, "Created new empty scene"};
        });

    bus.registerCommand(Operation::SceneOpen,
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const auto* pa  = CommandBus::getArg<std::string>(args, "path");
            const auto* ua  = CommandBus::getArg<std::string>(args, "url");
            const auto* b64 = CommandBus::getArg<std::string>(args, "base64");
            const auto* nm  = CommandBus::getArg<std::string>(args, "name");
            const bool hasPath = pa && !pa->empty();
            const bool hasUrl  = ua && !ua->empty();
            const bool hasB64  = b64 && !b64->empty();
            const auto restoreView = [&] {
                state->activeViewIndex = scene.savedActiveViewIndex();
                state->activeViewSingle = scene.savedSingleView();
                state->viewCams[0].resetEmptyPerspective();
                state->viewCams[1] = ViewportCamera{ViewKind::Top};
                state->viewCams[2] = ViewportCamera{ViewKind::Right};
                state->viewCams[3] = ViewportCamera{ViewKind::Front};
                if (!scene.savedHashCamera().empty()) {
                    state->viewCams[0].fromHashCameraArray(scene.savedHashCamera());
                    for (u32 vi = 1u; vi < 4u; ++vi) {
                        ViewportCamera::applyHashOrthoView(scene.savedHashCamera(), vi, state->viewCams[vi]);
                    }
                }
                state->activeViewCam = state->viewCams[std::min<u32>(state->activeViewIndex, 3u)];
                if (state->viewport.setActive) state->viewport.setActive(state->activeViewCam);
                state->meshStorageHints.clear();
            };
            if (!hasPath && !hasUrl && !hasB64) return {false, "Provide path, url, or base64"};

            // Priority: path > url > base64 (matching retired main.cpp & Web).
            // Route through GUI viewport hooks BEFORE constructing a headless JobSystem.
            if (hasPath || hasUrl) {
                const std::string p = hasPath ? *pa : *ua;
                if (p.find("#hash=") != std::string::npos || p.find("#scene=") != std::string::npos || p.starts_with("hash=")) {
                    if (state->viewport.onOpenShareUrl) {
                        auto res = state->viewport.onOpenShareUrl(p);
                        if (res.ok) state->clearExportHandles();
                        return res;
                    }
                } else if (state->viewport.onLoadSceneFile) {
                    auto res = state->viewport.onLoadSceneFile(pathFromUtf8(p), false, {}, p);
                    if (res.ok) state->clearExportHandles();
                    return res;
                }
            } else if (hasB64 && state->viewport.onLoadSceneFile) {
                std::vector<u8> raw;
                if (!decodeBase64Any(*b64, raw) || raw.empty()) {
                    return {false, "Invalid base64 payload"};
                }
                const std::string fileName = (nm && !nm->empty()) ? *nm : "scene.hash";
                auto res = state->viewport.onLoadSceneFile(pathFromUtf8(fileName).filename(), false, raw, fileName);
                if (res.ok) state->clearExportHandles();
                return res;
            }

            if (!meshes) {
                if (auto* fx = state->effects) {
                    const u32 slot = fx->nextRequestSlot();
                    if (auto* rep = fx->replyFor(slot)) {
                        if (!rep->ok) {
                            return {false, rep->errorMessage.empty() ? "Failed to open scene" : rep->errorMessage,
                                    EntityId::invalid(), staticErrorCode(rep->errorCode)};
                        }
                        state->clearExportHandles();
                        return CommandResult::data(std::move(rep->data));
                    }
                    auto req = reply::object(4);
                    if (hasPath) reply::field(req, "path", *pa);
                    if (hasUrl)  reply::field(req, "url", *ua);
                    if (hasB64)  reply::field(req, "base64", *b64);
                    if (nm)      reply::field(req, "name", *nm);
                    fx->queueRequest(slot, std::move(req));
                    return CommandResult::suspendForHostEffects();
                }
                return {false, "Host file runtime unavailable without mesh storage", {}, "UNAVAILABLE"};
            }
            JobSystem jobs(2);
            auto& mv = *meshes;

            auto resetOpenedDocument = [&](std::string_view boundPathUtf8, const char* eventKind) {
                if (meshes) scene.setSurfaceClonerMeshes(*meshes);
                state->clearExportHandles();
                if (state->fileRuntime) state->fileRuntime->noteRootDocumentEvent(boundPathUtf8, eventKind, scene);
            };

            if (!hasPath && !hasUrl && hasB64) {
                std::vector<u8> raw;
                if (!decodeBase64Any(*b64, raw) || raw.empty()) {
                    return {false, "Invalid base64 payload"};
                }
                const std::string fileName = (nm && !nm->empty()) ? *nm : "scene.hash";
                const std::string ext = toLowerCopy(pathToUtf8(pathFromUtf8(fileName).extension()));
                bool ok = false;
                std::string err;
                if (ext == ".hash" || ext.empty()) {
                    hash::HashDocument doc{};
                    hash::HashImportResult ir{};
                    if (!hash::decodeHashBytes(raw, doc, &err)) {
                        return {false, err.empty() ? "Invalid HASH payload" : err};
                    }
                    ok = hash::importHashToScene(doc, scene, mv, jobs, ir);
                    if (ok) {
                        restoreView();
                    }
                } else if (state->fileRuntime) {
                    ok = state->fileRuntime->loadExtraFile(fileName, scene, mv, false, raw, err);
                } else {
                    err = "File runtime unavailable";
                }
                if (!ok) return {false, err.empty() ? ("Failed to open base64 " + fileName) : err};
                resetOpenedDocument({}, "reset");
                return {true, "Opened " + fileName};
            }

            const std::string p = hasPath ? *pa : *ua;
            if (p.find("#hash=") != std::string::npos || p.find("#scene=") != std::string::npos || p.starts_with("hash=")) {
                hash::HashImportResult ir{};
                if (!hash::importShareUrlToScene(p, scene, mv, jobs, ir)) return {false, "Invalid #hash share URL"};
                restoreView();
                resetOpenedDocument({}, "reset");
                return {true, "Loaded share URL (" + std::to_string(ir.importedEntities) + " entities)"};
            }
            const std::filesystem::path fp = pathFromUtf8(p);
            const std::string ext = toLowerCopy(pathToUtf8(fp.extension()));
            bool ok = false;
            std::string err;
            if (!state->fileRuntime) return {false, "File runtime unavailable"};
            if (ext == ".hash") {
                hash::HashImportResult ir{};
                ok = state->fileRuntime->loadHashFile(p, scene, mv, false, ir, err);
                if (ok) {
                    restoreView();
                }
            } else {
                ok = state->fileRuntime->loadExtraFile(p, scene, mv, false, {}, err);
            }
            if (!ok) return {false, err.empty() ? ("Failed to open " + p) : err};
            if (ext == ".hash") {
                if (meshes) {
                    state->fileRuntime->setRootScenePathUtf8(p);
                    state->fileRuntime->syncExternalInstances(scene, *meshes, pathToUtf8(fp.parent_path()));
                }
                resetOpenedDocument(p, "opened");
            } else {
                // Non-HASH imports (STL/OBJ/GLB/STEP/SVG/DXF/etc.) must NEVER bind currentFilePath
                // as a direct .hash save target, otherwise pathless scene.save overwrites the CAD file (C-55)!
                if (meshes) scene.evaluateHierarchy(jobs);
                resetOpenedDocument({}, "reset");
            }
            return {true, "Opened " + p};
        });

    bus.registerCommand(Operation::SceneMerge,
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const std::string& p = *CommandBus::getArg<std::string>(args, "url");
            if (p.empty()) return {false, "url must not be empty"};
            const std::filesystem::path fp = pathFromUtf8(p);
            if (state->viewport.onLoadSceneFile) {
                return state->viewport.onLoadSceneFile(fp, true, {}, p);
            }
            if (!meshes) {
                if (auto* fx = state->effects) {
                    const u32 slot = fx->nextRequestSlot();
                    if (auto* rep = fx->replyFor(slot)) {
                        if (!rep->ok) {
                            return {false, rep->errorMessage.empty() ? "Merge failed" : rep->errorMessage,
                                    EntityId::invalid(), staticErrorCode(rep->errorCode)};
                        }
                        return CommandResult::data(std::move(rep->data));
                    }
                    fx->queueRequest(slot, reply::record({{"url", p}}));
                    return CommandResult::suspendForHostEffects();
                }
                return {false, "File runtime unavailable", {}, "UNAVAILABLE"};
            }
            if (!state->fileRuntime) return {false, "File runtime unavailable"};
            auto& mv = *meshes;
            const std::string ext = toLowerCopy(pathToUtf8(fp.extension()));
            bool ok = false;
            std::string err;
            if (ext == ".hash") {
                hash::HashImportResult ir{};
                ok = state->fileRuntime->loadHashFile(p, scene, mv, true, ir, err);
                if (ir.authorError.code)
                    return {false, std::move(ir.authorError.message), EntityId::invalid(), ir.authorError.code};
            } else {
                ok = state->fileRuntime->loadExtraFile(p, scene, mv, true, {}, err);
            }
            if (ok && meshes) scene.setSurfaceClonerMeshes(*meshes);
            return ok ? CommandResult{true, "Merged " + p} : CommandResult{false, err.empty() ? "Merge failed" : err};
        });

    auto exportHashBytesForIds = [&scene, meshes, state](
                                     const std::vector<EntityId>* filterIds,
                                     std::vector<u8>& outBytes,
                                     std::string& outErr) -> bool {
        const std::span<const CanonicalMesh> ms = meshes ? std::span<const CanonicalMesh>(*meshes) : std::span<const CanonicalMesh>{};
        if (!filterIds || filterIds->empty()) {
            if (!hash::exportSceneToHash(scene, ms, outBytes, 1000.0, true, state->perspective())) {
                outErr = "HASH export failed";
                return false;
            }
            return true;
        }
        SceneStore subset;
        if (!buildSubsetSceneForIds(scene, *filterIds, subset, outErr)) return false;
        if (!hash::exportSceneToHash(subset, ms, outBytes, 1000.0, true, state->perspective())) {
            outErr = "HASH subset export failed";
            return false;
        }
        return true;
    };

    auto doSaveHash = [&bus, &scene, meshes, state, exportHashBytesForIds](
                          const std::string& p,
                          bool createOnly = false,
                          const std::vector<EntityId>* filterIds = nullptr,
                          bool bindPath = true,
                          bool alreadyRanBeforeSave = false) -> CommandResult {
        if (p.empty()) return {false, "No save path specified"};
        const std::filesystem::path outPath = pathFromUtf8(p);
        const std::string ext = toLowerCopy(pathToUtf8(outPath.extension()));
        if (ext != ".hash") {
            return {false, "Save path must end in .hash"};
        }
        if (!state->fileRuntime) return {false, "File runtime unavailable"};
        if (createOnly && state->fileRuntime->fileExists(p)) {
            return {false, "FILE_EXISTS: File already exists and createOnly is true: " + p};
        }
        if (!alreadyRanBeforeSave && bus.beforeSave) bus.beforeSave(".hash");
        if (meshes && !scene.ensureFullPatchMeshes(*meshes)) {
            return {false, "Cannot resolve full patch detail"};
        }
        std::vector<u8> bytes;
        std::string expErr;
        if (!exportHashBytesForIds(filterIds, bytes, expErr)) return {false, expErr};
        std::string ioErr;
        if (!state->fileRuntime->writeFileBytes(p, bytes, createOnly, ioErr)) {
            return {false, ioErr + ": " + p};
        }
        if (bindPath) {
            state->fileRuntime->noteRootDocumentEvent(p, "saved", scene);
            if (state->viewport.onSaved) state->viewport.onSaved(outPath);
        }
        return {true, "Saved " + p + " (" + std::to_string(bytes.size()) + " B)"};
    };

    auto checkStrictMaterialsBeforeSave = [&scene, meshes](const CommandArgs& args, std::vector<MaterialDiagnosticWarning>& outWarns) -> bool {
        outWarns = scene.validateMaterials(meshes);
        const bool strict = CommandBus::getArg<bool>(args, "strictMaterials") && *CommandBus::getArg<bool>(args, "strictMaterials");
        return !(strict && !outWarns.empty());
    };
    bus.registerCommand(Operation::SceneSave,
        [&bus, &scene, meshes, state, doSaveHash, checkStrictMaterialsBeforeSave](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                auto* fx = state->effects;
                const u32 applySlot = fx->nextRequestSlot();
                if (auto* rep = fx->replyFor(applySlot)) return finishHostReply(*rep);
                const auto* explicitPath = CommandBus::getArg<std::string>(args, "path");
                if (explicitPath) {
                    if (!hasNonWhitespace(*explicitPath) || hasAsciiControl(*explicitPath)) {
                        return {false, "A nonempty local path is required", {}, "INVALID_ARGUMENT"};
                    }
                    const std::string_view leaf = pathLeafName(*explicitPath);
                    if (leaf.empty() || !endsWithIgnoreCaseAscii(leaf, ".hash")) {
                        return {false, "Project target must end in .hash", {}, "INVALID_ARGUMENT"};
                    }
                }
                const bool strict = CommandBus::getArg<bool>(args, "strictMaterials") && *CommandBus::getArg<bool>(args, "strictMaterials");
                auto req = reply::object(3);
                reply::field(req, "phase", "apply");
                if (explicitPath) reply::field(req, "path", *explicitPath);
                reply::field(req, "strictMaterials", strict);
                fx->queueRequest(applySlot, std::move(req));
                return CommandResult::suspendForHostEffects();
            }
            const auto* explicitPath = CommandBus::getArg<std::string>(args, "path");
            const std::string p = (explicitPath && !explicitPath->empty())
                ? *explicitPath
                : (state->fileRuntime ? state->fileRuntime->rootScenePathUtf8() : std::string{});
            if (p.empty()) return {false, "No active .hash file path; use scene.saveAs with a .hash path"};
            const std::string ext = toLowerCopy(pathToUtf8(pathFromUtf8(p).extension()));
            if (ext != ".hash") {
                if (!explicitPath || explicitPath->empty()) {
                    return {false, "Active file is not a .hash project; use scene.saveAs with a .hash path"};
                }
                return {false, "Save path must end in .hash"};
            }
            if (!state->fileRuntime) return {false, "File runtime unavailable"};
            if (bus.beforeSave) bus.beforeSave(".hash");
            if (meshes && !scene.ensureFullPatchMeshes(*meshes)) {
                return {false, "Cannot resolve full patch detail"};
            }
            std::vector<MaterialDiagnosticWarning> warns;
            if (!checkStrictMaterialsBeforeSave(args, warns)) {
                return {false, "MATERIAL_UNRESOLVED: " + std::to_string(warns.size()) + " unresolved material warning(s) — " + warns[0].message};
            }
            return includeMaterialWarnings(doSaveHash(p, false, nullptr, true, true), std::move(warns), args);
        });

    bus.registerCommand(Operation::SceneSaveAs,
        [&bus, &scene, meshes, state, doSaveHash, exportHashBytesForIds, checkStrictMaterialsBeforeSave](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                auto* fx = state->effects;
                const u32 applySlot = fx->nextRequestSlot();
                if (auto* rep = fx->replyFor(applySlot)) return finishHostReply(*rep);
                const auto* pathArg = CommandBus::getArg<std::string>(args, "path");
                const auto* nameArg = CommandBus::getArg<std::string>(args, "name");
                const auto* idsArg = CommandBus::getArg<std::vector<EntityId>>(args, "ids");
                const auto* incArg = CommandBus::getArg<bool>(args, "includeData");
                const auto* dlArg = CommandBus::getArg<bool>(args, "download");
                const auto* createOnlyArg = CommandBus::getArg<bool>(args, "createOnly");
                const bool strict = CommandBus::getArg<bool>(args, "strictMaterials") && *CommandBus::getArg<bool>(args, "strictMaterials");
                if (pathArg) {
                    if (nameArg || idsArg || incArg || dlArg) {
                        return {false, "Provide path and optional createOnly/strictMaterials for a bound Save As", {}, "INVALID_ARGUMENT"};
                    }
                    if (!hasNonWhitespace(*pathArg) || hasAsciiControl(*pathArg)) {
                        return {false, "A nonempty local path is required", {}, "INVALID_ARGUMENT"};
                    }
                    const std::string_view leaf = pathLeafName(*pathArg);
                    if (leaf.empty() || !endsWithIgnoreCaseAscii(leaf, ".hash")) {
                        return {false, "Project target must end in .hash", {}, "INVALID_ARGUMENT"};
                    }
                    auto req = reply::object(4);
                    reply::field(req, "phase", "apply");
                    reply::field(req, "path", *pathArg);
                    if (createOnlyArg) reply::field(req, "createOnly", *createOnlyArg);
                    reply::field(req, "strictMaterials", strict);
                    fx->queueRequest(applySlot, std::move(req));
                    return CommandResult::suspendForHostEffects();
                }
                if (createOnlyArg) {
                    return {false, "createOnly requires an authorized path", {}, "INVALID_ARGUMENT"};
                }
                const bool hasFilterIds = (idsArg != nullptr);
                if (hasFilterIds && idsArg->empty()) {
                    return {false, "ids must not be empty", {}, "INVALID_ARGUMENT"};
                }
                std::string policyErr;
                if (io::policy::validateExportRequest(
                        "hash", nameArg ? std::string_view(*nameArg) : std::string_view{},
                        hasFilterIds, false, 0u, false, &policyErr) != io::policy::FileError::Ok) {
                    return {false, policyErr.empty() ? "Expected a filename ending in .hash" : policyErr,
                            {}, "INVALID_ARGUMENT"};
                }
                std::vector<std::string> idsHex;
                if (hasFilterIds) {
                    idsHex.reserve(idsArg->size());
                    std::unordered_set<u64> seen;
                    seen.reserve(idsArg->size());
                    for (EntityId id : *idsArg) {
                        if (!id.isValid() || !scene.isAlive(id)) {
                            return {false, "Entity not alive", {}, "NOT_FOUND"};
                        }
                        if (seen.insert(id.raw).second) {
                            idsHex.push_back(scene.guids()[scene.toDense(id)].toHex());
                        }
                    }
                }
                auto req = reply::object(6);
                reply::field(req, "phase", "apply");
                if (nameArg && !nameArg->empty()) reply::field(req, "name", *nameArg);
                if (hasFilterIds) {
                    auto idsArr = reply::array(idsHex.size());
                    for (const auto& hex : idsHex) reply::item(idsArr, hex);
                    reply::field(req, "ids", std::move(idsArr));
                }
                reply::field(req, "includeData", incArg && *incArg);
                reply::field(req, "download", dlArg && *dlArg);
                reply::field(req, "strictMaterials", strict);
                fx->queueRequest(applySlot, std::move(req));
                return CommandResult::suspendForHostEffects();
            }
            const bool createOnly = CommandBus::getArg<bool>(args, "createOnly") && *CommandBus::getArg<bool>(args, "createOnly");
            const auto* idsArg = CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            const bool hasFilterIds = (idsArg && !idsArg->empty());
            const auto* p = CommandBus::getArg<std::string>(args, "path");
            const bool hasPath = (p && !p->empty());
            if (hasPath) {
                const std::string ext = toLowerCopy(pathToUtf8(pathFromUtf8(*p).extension()));
                if (ext != ".hash") {
                    return {false, "Save path must end in .hash"};
                }
                if (!state->fileRuntime) return {false, "File runtime unavailable"};
                if (createOnly && state->fileRuntime->fileExists(*p)) {
                    return {false, "FILE_EXISTS: File already exists and createOnly is true: " + *p};
                }
            } else if (createOnly) {
                return {false, "createOnly requires a file path"};
            }
            if (bus.beforeSave) bus.beforeSave(".hash");
            if (meshes && !scene.ensureFullPatchMeshes(*meshes)) {
                return {false, "Cannot resolve full patch detail"};
            }
            std::vector<MaterialDiagnosticWarning> warns;
            if (!checkStrictMaterialsBeforeSave(args, warns)) {
                return {false, "MATERIAL_UNRESOLVED: " + std::to_string(warns.size()) + " unresolved material warning(s) — " + warns[0].message};
            }
            if (hasPath) {
                return includeMaterialWarnings(doSaveHash(*p, createOnly, hasFilterIds ? idsArg : nullptr, !hasFilterIds, true),
                                               std::move(warns), args);
            }
            std::vector<u8> bytes;
            std::string expErr;
            if (!exportHashBytesForIds(hasFilterIds ? idsArg : nullptr, bytes, expErr)) return {false, expErr};
            const bool inc = CommandBus::getArg<bool>(args, "includeData") ? *CommandBus::getArg<bool>(args, "includeData") : false;
            auto result = CommandResult::fields({{"bytes", bytes.size()}});
            auto& root = result.value->root;
            if (inc) reply::field(root, "base64", hash::encodeBase64(bytes));
            return includeMaterialWarnings(std::move(result), std::move(warns), args, false);
        });

    bus.registerCommand(Operation::SceneExport,
        [&bus, &scene, meshes, state, exportHashBytesForIds](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                auto* fx = state->effects;
                const u32 querySlot = fx->nextRequestSlot();
                if (auto* rep = fx->replyFor(querySlot)) return finishHostReply(*rep);
                std::string fmt = CommandBus::getArg<std::string>(args, "format")
                    ? toLowerCopy(*CommandBus::getArg<std::string>(args, "format"))
                    : std::string("hash");
                if (!fmt.empty() && fmt[0] == '.') fmt.erase(0, 1);
                if (fmt.empty()) fmt = "hash";
                if (fmt != "hash" && fmt != "stl" && fmt != "glb" && fmt != "ply" &&
                    fmt != "vtk" && fmt != "3mf" && fmt != "html") {
                    return {false, "Unsupported export format: " + fmt, {}, "INVALID_ARGUMENT"};
                }
                const auto* nameArg = CommandBus::getArg<std::string>(args, "name");
                const auto* idsArg = CommandBus::getArg<std::vector<EntityId>>(args, "ids");
                const bool hasFilterIds = (idsArg != nullptr);
                if (hasFilterIds && idsArg->empty()) {
                    return {false, "ids must not be empty", {}, "INVALID_ARGUMENT"};
                }
                std::string policyErr;
                if (io::policy::validateExportRequest(
                        fmt, nameArg ? std::string_view(*nameArg) : std::string_view{},
                        hasFilterIds, false, 0u, false, &policyErr) != io::policy::FileError::Ok) {
                    return {false, policyErr.empty() ? ("Expected a filename ending in ." + fmt) : policyErr,
                            {}, "INVALID_ARGUMENT"};
                }
                std::vector<std::string> idsHex;
                if (hasFilterIds) {
                    idsHex.reserve(idsArg->size());
                    std::unordered_set<u64> seen;
                    seen.reserve(idsArg->size());
                    for (EntityId id : *idsArg) {
                        if (!id.isValid() || !scene.isAlive(id)) {
                            return {false, "Entity not alive", {}, "NOT_FOUND"};
                        }
                        if (seen.insert(id.raw).second) {
                            idsHex.push_back(scene.guids()[scene.toDense(id)].toHex());
                        }
                    }
                }
                const bool includeData = CommandBus::getArg<bool>(args, "includeData") && *CommandBus::getArg<bool>(args, "includeData");
                const bool transfer = CommandBus::getArg<bool>(args, "transfer") && *CommandBus::getArg<bool>(args, "transfer");
                const bool download = CommandBus::getArg<bool>(args, "download") && *CommandBus::getArg<bool>(args, "download");
                const bool strict = CommandBus::getArg<bool>(args, "strictMaterials") && *CommandBus::getArg<bool>(args, "strictMaterials");
                auto req = reply::object(8);
                reply::field(req, "phase", "query");
                reply::field(req, "format", fmt);
                if (nameArg && !nameArg->empty()) reply::field(req, "name", *nameArg);
                if (hasFilterIds) {
                    auto idsArr = reply::array(idsHex.size());
                    for (const auto& hex : idsHex) reply::item(idsArr, hex);
                    reply::field(req, "ids", std::move(idsArr));
                }
                reply::field(req, "includeData", includeData);
                reply::field(req, "transfer", transfer);
                reply::field(req, "download", download);
                reply::field(req, "strictMaterials", strict);
                fx->queueRequest(querySlot, std::move(req));
                return CommandResult::suspendForHostEffects();
            }
            const bool strict = CommandBus::getArg<bool>(args, "strictMaterials") && *CommandBus::getArg<bool>(args, "strictMaterials");
            std::string fmt = CommandBus::getArg<std::string>(args, "format") ? toLowerCopy(*CommandBus::getArg<std::string>(args, "format")) : "hash";
            if (!fmt.empty() && fmt[0] == '.') fmt.erase(0, 1);
            if (fmt.empty()) fmt = "hash";
            const auto* idsArg = CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            const bool hasFilterIds = (idsArg && !idsArg->empty());
            std::string policyErr;
            if (io::policy::validateExportRequest(fmt, {}, hasFilterIds, false, 0u, true, &policyErr) != io::policy::FileError::Ok) {
                return {false, policyErr};
            }
            if (bus.beforeSave) bus.beforeSave(fmt);
            // Resolve uncached FileInstances before export.
            if (meshes && fmt != "hash") {
                bool hasUnresolved = false;
                for (u32 i = 0; i < scene.count(); ++i) {
                    if (scene.kinds()[i] == EntityKind::Instance && scene.meshIndices()[i] == kInvalidU32) {
                        if (const auto* ip = scene.instanceParams(scene.entityIds()[i]); ip && !ip->externalFile.empty() && !ip->sourceGuid.isValid()) {
                            hasUnresolved = true; break;
                        }
                    }
                }
                if (hasUnresolved && state->fileRuntime)
                    (void)state->fileRuntime->refreshLinkedParts(scene, meshes, false);
            }
            if (meshes && !scene.ensureFullPatchMeshes(*meshes)) {
                return {false, "Cannot resolve full patch detail"};
            }
            std::vector<MaterialDiagnosticWarning> warns = scene.validateMaterials(meshes);
            const auto pst = io::policy::validateExportRequest(
                fmt, {}, hasFilterIds, strict, static_cast<u32>(warns.size()), true, &policyErr);
            if (pst == io::policy::FileError::MaterialUnresolved) {
                return {false, "MATERIAL_UNRESOLVED: " + std::to_string(warns.size()) + " unresolved material warning(s) — " + warns[0].message};
            }
            if (pst != io::policy::FileError::Ok) {
                return {false, policyErr};
            }
            const std::span<const CanonicalMesh> ms = meshes ? std::span<const CanonicalMesh>(*meshes) : std::span<const CanonicalMesh>{};
            std::vector<u8> bytes;
            bool ok = false;
            std::string hashErr;
            SceneStore subsetScene;
            const SceneStore* exportScene = &scene;
            if (hasFilterIds && fmt != "hash") {
                if (!buildSubsetSceneForIds(scene, *idsArg, subsetScene, hashErr)) return {false, hashErr};
                exportScene = &subsetScene;
            }
            if (fmt == "hash")             ok = exportHashBytesForIds(hasFilterIds ? idsArg : nullptr, bytes, hashErr);
            else if (fmt == "stl")         ok = io::exportSceneToStlBytes(*exportScene, ms, bytes, 1000.0);
            else if (fmt == "obj") {
                std::string objTxt;
                ok = io::exportSceneToObjText(*exportScene, ms, objTxt, nullptr, "", 1000.0);
                bytes.assign(objTxt.begin(), objTxt.end());
            } else if (fmt == "glb")       ok = io::exportSceneToGlbBytes(*exportScene, ms, bytes, {state->viewport.decodeImage, state->viewport.textureHasAlpha}, &hashErr);
            else if (fmt == "gltf")        ok = io::exportSceneToGltfJsonBytes(*exportScene, ms, bytes, {state->viewport.decodeImage, state->viewport.textureHasAlpha}, &hashErr);
            else if (fmt == "ply")         ok = io::exportSceneToPlyBytes(*exportScene, ms, bytes, true, 1000.0);
            else if (fmt == "vtk")         ok = io::exportSceneToVtkBytes(*exportScene, ms, bytes, 1000.0);
            else if (fmt == "3mf")         ok = io::exportSceneTo3mfBytes(*exportScene, ms, bytes, 1000.0);
            else if (fmt == "step" || fmt == "stp") ok = io::exportSceneToStepBytes(*exportScene, ms, bytes, 1000.0);
            else if (fmt == "svg")         ok = io::exportSceneToSvgBytes(*exportScene, ms, bytes, 1000.0);
            else if (fmt == "dxf")         ok = io::exportSceneToDxfBytes(*exportScene, ms, bytes, 1000.0);
            else if (fmt == "html") {
                if (!state->fileRuntime) return {false, "File runtime unavailable"};
                std::string exportTitle = "Frame Scene";
                if (const auto* reqName = CommandBus::getArg<std::string>(args, "name"); reqName && !reqName->empty()) {
                    exportTitle = *reqName;
                }
                const auto* camPtr = state->perspective();
                std::string htmlErr;
                ok = state->fileRuntime->exportHtmlPlayer(*exportScene, ms, bytes, exportTitle, camPtr, htmlErr);
                if (!ok && !htmlErr.empty()) return {false, htmlErr};
            } else if (fmt == "exe") {
                if (!state->fileRuntime) return {false, "File runtime unavailable"};
                std::string exportTitle = "Frame Scene";
                if (const auto* reqName = CommandBus::getArg<std::string>(args, "name"); reqName && !reqName->empty()) {
                    exportTitle = *reqName;
                }
                const auto* camPtr = state->perspective();
                std::string exeErr;
                ok = state->fileRuntime->exportExePlayer(*exportScene, ms, bytes, exportTitle, camPtr, exeErr);
                if (!ok && !exeErr.empty()) return {false, exeErr};
            }
            else return {false, "Unsupported export format: " + fmt};

            if (!ok) return {false, !hashErr.empty() ? hashErr : ("Export failed for format: " + fmt)};
            const u32 handle = state->nextExportHandle++;
            const auto id = std::to_string(handle);
            auto result = CommandResult::fields({{"id", id}, {"transfer", reply::record({{"id", id}})},
                {"handle", handle}, {"format", fmt}, {"bytes", bytes.size()}, {"sha256", sha256Hex(bytes.data(), bytes.size())}});
            if (const auto* inc = CommandBus::getArg<bool>(args, "includeData"); inc && *inc)
                reply::field(result.value->root, "base64", hash::encodeBase64(bytes));
            if (!state->retainExportHandle(id, std::move(bytes))) return {false, "Export handle is still in use"};
            return includeMaterialWarnings(std::move(result), std::move(warns), args);
        });

    bus.registerCommand(Operation::SceneExportRead,
        [meshes, state](const CommandArgs& args) -> CommandResult {
            const std::string& idS = *CommandBus::getArg<std::string>(args, "id");
            auto it = state->exportHandles.find(idS);
            if (it == state->exportHandles.end()) {
                if (!meshes && state->effects) {
                    auto* fx = state->effects;
                    const u32 querySlot = fx->nextRequestSlot();
                    if (auto* rep = fx->replyFor(querySlot)) return finishHostReply(*rep);
                    const auto* offset = CommandBus::getArg<i64>(args, "offset");
                    const auto* length = CommandBus::getArg<i64>(args, "length");
                    const i64 offI = offset ? *offset : 0;
                    const i64 lenI = length ? *length : static_cast<i64>(1024 * 1024);
                    if (offI < 0 || lenI <= 0 || offI > kMaxSafeJsInt || lenI > kMaxSafeJsInt) {
                        return {false, "Offset exceeds file size or length <= 0", {}, "INVALID_ARGUMENT"};
                    }
                    if (idS.empty()) {
                        return {false, "Export transfer not found", {}, "NOT_FOUND"};
                    }
                    fx->queueRequest(querySlot, reply::record({
                        {"phase", "query"},
                        {"id", idS},
                        {"offset", offI},
                        {"length", lenI}
                    }));
                    return CommandResult::suspendForHostEffects();
                }
                return {false, "Export handle not found"};
            }
            const auto& buf = it->second;
            const auto* offset = CommandBus::getArg<i64>(args, "offset");
            const auto* length = CommandBus::getArg<i64>(args, "length");
            const i64 offI = offset ? *offset : 0, lenI = length ? *length : 65536;
            u64 nextOffU = 0u;
            std::string rangeErr;
            if (io::policy::validateExportReadRange(buf.size(), offI, lenI, nextOffU, &rangeErr) != io::policy::FileError::Ok) {
                return {false, rangeErr};
            }
            const size_t off = static_cast<size_t>(offI);
            const size_t nextOff = static_cast<size_t>(nextOffU);
            const size_t cnt = nextOff - off;
            return CommandResult::fields({{"id", idS}, {"offset", off}, {"nextOffset", nextOff}, {"bytes", cnt},
                {"totalBytes", buf.size()}, {"eof", nextOff >= buf.size()},
                {"base64", hash::encodeBase64(std::span<const u8>(buf).subspan(off, cnt))}});
        });

    bus.registerCommand(Operation::SceneExportRelease,
        [meshes, state](const CommandArgs& args) -> CommandResult {
            const std::string& idS = *CommandBus::getArg<std::string>(args, "id");
            if (state->exportHandles.find(idS) == state->exportHandles.end() && !meshes && state->effects) {
                return suspendForHostEffect(*state, reply::record({
                    {"id", idS}
                }));
            }
            const bool existed = state->releaseExportHandle(idS);
            return CommandResult::fields({{"released", existed}});
        });

    bus.registerCommand(Operation::SceneFile,
        [&scene, meshes, state](const CommandArgs&) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendForHostEffect(*state);
            }
            if (!state->fileRuntime) return {false, "File runtime unavailable"};
            return CommandResult::data(state->fileRuntime->projectChanges(scene, 0, SIZE_MAX, std::nullopt));
        });

    bus.registerCommand(Operation::SceneFileChanges,
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const auto* offset = CommandBus::getArg<i64>(args, "offset");
            const auto* limit = CommandBus::getArg<i64>(args, "limit");
            const auto* cursor = CommandBus::getArg<i64>(args, "cursor");
            if ((offset && *offset < 0) || (limit && *limit < 1) || (cursor && *cursor < 0))
                return {false, "Invalid file change range", {}, "INVALID_ARGUMENT"};
            if (!meshes && state->effects) {
                auto* fx = state->effects;
                const u32 querySlot = fx->nextRequestSlot();
                if (auto* rep = fx->replyFor(querySlot)) return finishHostReply(*rep);
                const i64 offI = offset ? *offset : 0;
                const i64 limI = limit ? *limit : 50;
                if (offI > kMaxSafeJsInt || limI > kMaxSafeJsInt || (cursor && *cursor > kMaxSafeJsInt)) {
                    return {false, "Invalid file change range", {}, "INVALID_ARGUMENT"};
                }
                auto req = reply::object(4);
                reply::field(req, "phase", "query");
                reply::field(req, "offset", offI);
                reply::field(req, "limit", limI);
                if (cursor) reply::field(req, "cursor", *cursor);
                fx->queueRequest(querySlot, std::move(req));
                return CommandResult::suspendForHostEffects();
            }
            if (!state->fileRuntime) return {false, "File runtime unavailable"};
            return CommandResult::data(state->fileRuntime->projectChanges(scene,
                offset ? static_cast<size_t>(*offset) : 0, limit ? static_cast<size_t>(*limit) : SIZE_MAX,
                cursor ? std::optional<u64>(*cursor) : std::nullopt));
        });

    bus.registerCommand(Operation::SceneFileWait,
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const auto after = *CommandBus::getArg<i64>(args, "after");
            const auto* timeout = CommandBus::getArg<i64>(args, "timeoutMs");
            if (after < 0 || (timeout && *timeout < 0)) return {false, "Invalid after or timeoutMs"};
            if (!meshes && state->effects) {
                return suspendForHostEffect(*state, reply::record({
                    {"after", after}, {"timeoutMs", timeout ? *timeout : 30000}
                }));
            }
            if (!state->fileRuntime) return {false, "File runtime unavailable"};
            auto res = state->fileRuntime->waitForProjectChange(scene,
                static_cast<u64>(after), timeout ? static_cast<u64>(*timeout) : 30000);
            if (state->fileRuntime->latestWatchCursor() > static_cast<u64>(after))
                (void)state->fileRuntime->refreshLinkedParts(scene, meshes, false);
            return CommandResult::data(std::move(res));
        });

    bus.registerCommand(Operation::SceneFileReload,
        [&bus, &scene, meshes, state](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                auto* fx = state->effects;
                const u32 applySlot = fx->nextRequestSlot();
                if (auto* rep = fx->replyFor(applySlot)) return finishHostReply(*rep);
                const std::string& reqBase = *CommandBus::getArg<std::string>(args, "baseVersion");
                const std::string& reqVer  = *CommandBus::getArg<std::string>(args, "version");
                if (hasAsciiControl(reqBase) || hasAsciiControl(reqVer)) {
                    return {false, "Invalid reload version token", {}, "INVALID_ARGUMENT"};
                }
                fx->queueRequest(applySlot, reply::record({
                    {"phase", "apply"},
                    {"baseVersion", reqBase},
                    {"version", reqVer}
                }));
                return CommandResult::suspendForHostEffects();
            }
            if (!state->fileRuntime) return {false, "File runtime unavailable"};
            const std::string rp = state->fileRuntime->rootScenePathUtf8();
            const std::string& reqBase = *CommandBus::getArg<std::string>(args, "baseVersion");
            const std::string& reqVer  = *CommandBus::getArg<std::string>(args, "version");
            if (!rp.empty()) state->fileRuntime->pollProjectChanges(scene);
            std::string syncErr;
            const auto dec = io::policy::evaluateProjectSync(
                !rp.empty(), state->fileRuntime->isLocalDirty(scene), state->fileRuntime->isRootExternalDirty(), true,
                state->fileRuntime->rootBaseSignature(), state->fileRuntime->rootDiskSignature(),
                reqBase, reqVer, &syncErr);
            if (dec.error != io::policy::FileError::Ok) {
                return {false, syncErr};
            }
            return bus.forward("scene.open", {{"path", rp}});
        });

    bus.registerCommand(Operation::SceneFileRequest,
        [meshes, state](const CommandArgs& args) -> CommandResult {
            const std::string& act = *CommandBus::getArg<std::string>(args, "action");
            std::string reqErr;
            if (io::policy::validateFileRequest(act, &reqErr) != io::policy::FileError::Ok) {
                return {false, reqErr + ": " + act, {}, "INVALID_ARGUMENT"};
            }
            if (!meshes && state->effects) {
                auto* fx = state->effects;
                const u32 applySlot = fx->nextRequestSlot();
                if (auto* rep = fx->replyFor(applySlot)) return finishHostReply(*rep);
                if (act != "open" && act != "saveAs" && act != "save") {
                    return {false, "Expected open, saveAs or save", {}, "INVALID_ARGUMENT"};
                }
                const auto* nameArg = CommandBus::getArg<std::string>(args, "name");
                if (nameArg) {
                    if (act != "saveAs" || nameArg->empty() || nameArg->size() > 255u ||
                        io::policy::validateExportRequest("hash", *nameArg, false, false, 0u, false) != io::policy::FileError::Ok) {
                        return {false, "name must be a .hash filename without a path, for saveAs only", {}, "INVALID_ARGUMENT"};
                    }
                }
                auto req = reply::object(3);
                reply::field(req, "phase", "apply");
                reply::field(req, "action", act);
                if (nameArg) reply::field(req, "name", *nameArg);
                fx->queueRequest(applySlot, std::move(req));
                return CommandResult::suspendForHostEffects();
            }
            state->requestedFilePath = CommandBus::getArg<std::string>(args, "name") ? *CommandBus::getArg<std::string>(args, "name") : act;
            state->pendingFileReq    = true;
            return CommandResult::fields({{"action", act}, {"pending", true}});
        });

    bus.registerCommand(Operation::SceneFileCancel,
        [meshes, state](const CommandArgs&) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendForHostEffect(*state);
            }
            state->pendingFileReq = false;
            state->requestedFilePath.clear();
            return {true, "Cancelled file request"};
        });

    bus.registerCommand(Operation::SceneFileSync,
        [&bus, &scene, meshes, state](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                auto* fx = state->effects;
                const u32 applySlot = fx->nextRequestSlot();
                if (auto* rep = fx->replyFor(applySlot)) return finishHostReply(*rep);
                const bool verify = CommandBus::getArg<bool>(args, "verify") && *CommandBus::getArg<bool>(args, "verify");
                fx->queueRequest(applySlot, reply::record({
                    {"phase", "apply"},
                    {"verify", verify}
                }));
                return CommandResult::suspendForHostEffects();
            }
            auto& files = *state->fileRuntime;
            const std::string rp = files.rootScenePathUtf8();
            files.pollProjectChanges(scene);
            const bool dirty = files.isLocalDirty(scene);
            const auto* verify = CommandBus::getArg<bool>(args, "verify");
            auto update = files.refreshLinkedParts(scene, meshes, verify && *verify);
            files.clearModifiedPartsAfterSync(scene);
            if (!dirty) files.refreshLocalSavedRev(scene);
            if (!rp.empty() && files.isRootExternalDirty()) {
                std::string syncErr;
                const auto dec = io::policy::evaluateProjectSync(true, dirty, true, false, {}, {}, {}, {}, &syncErr);
                if (dec.error != io::policy::FileError::Ok) return {false, syncErr};
                if (dec.shouldReload) return bus.forward("scene.open", {{"path", rp}});
            }
            auto paths = reply::array(update.parts.size());
            for (const auto& part : update.parts) reply::item(paths, part.file);
            auto result = CommandResult::fields({{"synced", true}, {"changed", !update.parts.empty()},
                {"cursor", files.latestWatchCursor()}, {"message", update.message.empty() ? "Synced" : update.message},
                {"changedFiles", std::move(paths)}, {"changedParts", reply::array()}});
            result.value->bind(result.value->root, "changedParts", std::move(update.parts), [](const auto& part, auto& row) {
                row = reply::record({{"id", part.guid.toHex()}, {"name", part.name}, {"file", part.file},
                    {"revision", part.revision}, {"version", part.version}});
            });
            return result;
        });

    bus.registerCommand(Operation::SceneHostConnect,
        [state](const CommandArgs& args) -> CommandResult {
            if (state->effects) {
                auto* fx = state->effects;
                const u32 applySlot = fx->nextRequestSlot();
                if (auto* rep = fx->replyFor(applySlot)) return finishHostReply(*rep);
                const std::string& rawUrl = *CommandBus::getArg<std::string>(args, "url");
                const std::string& token = *CommandBus::getArg<std::string>(args, "token");
                std::string canonicalUrl;
                if (!parseLoopbackFileHostUrl(rawUrl, canonicalUrl) || !isLowerHex64(token)) {
                    const bool looksLikeUrl = rawUrl.find("://") != std::string::npos;
                    return {false, looksLikeUrl
                        ? "Use the exact URL and session token printed by the local Frame file host"
                        : "A loopback file host URL is required",
                        {}, "INVALID_ARGUMENT"};
                }
                fx->queueRequest(applySlot, reply::record({
                    {"phase", "apply"},
                    {"url", std::move(canonicalUrl)},
                    {"token", token}
                }));
                return CommandResult::suspendForHostEffects();
            }
            state->hostConnected   = true;
            state->hostEndpoint    = *CommandBus::getArg<std::string>(args, "url");
            return CommandResult::fields({{"connected", true}, {"url", state->hostEndpoint}});
        });

    bus.registerCommand(Operation::SceneHostDisconnect,
        [state](const CommandArgs&) -> CommandResult {
            if (state->effects) {
                return suspendForHostEffect(*state);
            }
            state->hostConnected = false;
            return CommandResult::fields({{"connected", false}});
        });

    bus.registerCommand(Operation::SceneShare,
        [&bus, &scene, meshes, state](const CommandArgs&) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendForHostEffect(*state);
            }
            if (bus.beforeSave) bus.beforeSave("hash");
            const auto ms = meshes ? std::span<const CanonicalMesh>(*meshes) : std::span<const CanonicalMesh>{};
            std::string url;
            if (!hash::encodeSceneToShareUrl(scene, ms, url, state->perspective(), "https://mozg4d.github.io/frame/"))
                return {false, "Failed to encode share URL"};
            const auto size = url.size();
            return CommandResult::fields({{"url", std::move(url)}, {"length", size}});
        });

    registerEditing(bus, scene, meshes, state);
    registerMaterialsAndPhysics(bus, scene, meshes, state);
    registerAnimationAndUv(bus, scene, meshes, state);
    registerViewAndDiagnostics(bus, scene, meshes, state);
    registerCollaborationAndData(bus, scene, meshes, state);
}

} // namespace frame::editor

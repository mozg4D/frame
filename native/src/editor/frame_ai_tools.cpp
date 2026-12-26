#include "frame_ai_internal.hpp"
#include "editor/fields_contract.hpp"
#include "editor/scene_creation.hpp"
#include "editor/ungroup.hpp"
#include "editor/inspection.hpp"

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <sys/stat.h>
#endif

namespace frame::editor {

using namespace ai_detail;

bool buildSubsetSceneForIds(const SceneStore& scene,
                            const std::vector<EntityId>& filterIds,
                            SceneStore& subset,
                            std::string& outErr) {
    std::unordered_set<u32> keepRaw;
    std::vector<EntityId> queue;
    for (EntityId id : filterIds) {
        if (!id.isValid() || !scene.isAlive(id)) {
            outErr = "Entity not alive in ids filter";
            return false;
        }
        queue.push_back(id);
    }
    auto enqueueWithSubtree = [&](EntityId root) {
        if (!root.isValid() || !scene.isAlive(root)) return;
        for (EntityId sub : scene.subtreeOf(root)) {
            if (keepRaw.insert(sub.raw).second) queue.push_back(sub);
        }
    };
    std::unordered_set<std::string> wantedRootRecIds;
    std::vector<std::string> rootRecQueue;
    const AuthorEnvelope* rootEnv = scene.authorData().find(Guid128{});
    auto enqueueAuthorRecordRefs = [&](const AuthorRecord& rec) {
        auto handleRef = [&](bool unresolved, const std::string& owner, const std::string& kind, const std::string& rid) {
            if (unresolved || owner.empty()) return;
            if (owner == "scene") {
                if (kind == "record" && !rid.empty() && rootEnv && rootEnv->records.contains(rid)) {
                    if (wantedRootRecIds.insert(rid).second) rootRecQueue.push_back(rid);
                }
            } else if (auto og = Guid128::fromHex(owner)) {
                enqueueWithSubtree(scene.findByGuid(*og));
            }
        };
        if (!rec.refsJson.empty()) {
            for (const auto& rj : rec.refsJson) {
                SimpleJson rv{};
                if (!parseSimpleJson(rj, rv) || rv.k != SimpleJson::K::Obj) continue;
                bool unresolved = false;
                if (const SimpleJson* u = rv.find("unresolved"); u && u->k == SimpleJson::K::Bool) unresolved = u->b;
                std::string owner, kind, rid;
                if (const SimpleJson* o = rv.find("owner"); o && o->k == SimpleJson::K::Str) owner = o->s;
                if (const SimpleJson* k = rv.find("kind");  k && k->k == SimpleJson::K::Str) kind = k->s;
                if (const SimpleJson* idv = rv.find("id");  idv && idv->k == SimpleJson::K::Str) rid = idv->s;
                handleRef(unresolved, owner, kind, rid);
            }
        } else if (!rec.rawRefsValue.empty()) {
            hash::FrameValue fv{};
            if (hash::decodeFrameValue(rec.rawRefsValue, fv) && fv.kind == hash::FrameValue::Kind::Array) {
                for (const auto& item : fv.arrayVal) {
                    if (item.kind != hash::FrameValue::Kind::Object) continue;
                    bool unresolved = false;
                    if (const auto* u = item.findKey("unresolved"); u && u->kind == hash::FrameValue::Kind::Bool) unresolved = u->boolVal;
                    std::string owner, kind, rid;
                    if (const auto* o = item.findKey("owner"); o && o->kind == hash::FrameValue::Kind::String) owner = o->strVal;
                    if (const auto* k = item.findKey("kind");  k && k->kind == hash::FrameValue::Kind::String) kind = k->strVal;
                    if (const auto* idv = item.findKey("id");  idv && idv->kind == hash::FrameValue::Kind::String) rid = idv->strVal;
                    handleRef(unresolved, owner, kind, rid);
                }
            }
        }
    };
    size_t qi = 0, rqi = 0;
    while (qi < queue.size() || rqi < rootRecQueue.size()) {
        while (qi < queue.size()) {
            const EntityId cur = queue[qi++];
            enqueueWithSubtree(cur);
            if (const auto* ip = scene.instanceParams(cur); ip && ip->sourceGuid.isValid()) {
                enqueueWithSubtree(scene.findByGuid(ip->sourceGuid));
            }
            if (const auto* tp = scene.targetParams(cur); tp && tp->targetGuid.isValid()) {
                enqueueWithSubtree(scene.findByGuid(tp->targetGuid));
            }
            if (const auto* cp = scene.clonerParams(cur); cp && cp->targetGuid.isValid()) {
                enqueueWithSubtree(scene.findByGuid(cp->targetGuid));
            }
            if (const auto* pt = scene.physicsTag(cur)) {
                for (const Guid128& cg : pt->colliderEntityGuids) {
                    if (cg.isValid()) enqueueWithSubtree(scene.findByGuid(cg));
                }
            }
            if (const AuthorEnvelope* env = scene.authorData().find(scene.guids()[scene.toDense(cur)])) {
                for (const auto& [rid, rec] : env->records) {
                    (void)rid;
                    enqueueAuthorRecordRefs(rec);
                }
            }
        }
        while (rqi < rootRecQueue.size()) {
            const std::string& rid = rootRecQueue[rqi++];
            if (rootEnv) {
                if (auto it = rootEnv->records.find(rid); it != rootEnv->records.end()) {
                    enqueueAuthorRecordRefs(it->second);
                }
            }
        }
    }
    for (const auto& ta : scene.textureAssets()) subset.addTextureAsset(ta);
    for (const auto& m : scene.materials()) subset.addMaterial(m);
    subset.setSavedDisplayUnit(scene.savedDisplayUnit());
    subset.setSavedRescaleUnit(scene.savedRescaleUnit());
    subset.setSavedShadingMode(scene.savedShadingMode());
    subset.setSavedActiveViewIndex(scene.savedActiveViewIndex());
    subset.setSavedSingleView(scene.savedSingleView());
    for (u8 vi = 0; vi < 4u; ++vi) subset.setSavedViewShading(vi, scene.savedViewShading(vi));

    std::unordered_set<Guid128, Guid128Hash> keepGuids;
    std::vector<EntityId> orderedKept;
    orderedKept.reserve(keepRaw.size());
    for (const Guid128& g : scene.orderedGuids()) {
        const EntityId eid = scene.findByGuid(g);
        if (eid.isValid() && keepRaw.contains(eid.raw)) {
            keepGuids.insert(g);
            orderedKept.push_back(eid);
        }
    }
    for (EntityId eid : orderedKept) {
        EntitySnapshot snap = scene.snapshotEntity(eid);
        const EntityId par = scene.parentOf(eid);
        if (par.isValid() && !keepRaw.contains(par.raw)) {
            snap.parentGuid = Guid128{};
            snap.local = scene.liveWorldFrame(scene.toDense(eid));
            if (snap.materialId == kInvalidU32) {
                const u32 effMat = scene.effectiveMaterialId(eid);
                if (effMat != kInvalidU32 && effMat < scene.materials().size()) {
                    snap.materialId = effMat;
                    snap.colorRgba8 = scene.materials()[effMat].previewRgba8();
                }
            }
        }
        subset.restoreEntitySnapshot(snap);
    }
    if (!wantedRootRecIds.empty() && rootEnv) {
        AuthorEnvelope subsetRoot{};
        subsetRoot.version  = rootEnv->version;
        subsetRoot.revision = rootEnv->revision;
        for (const auto& rid : wantedRootRecIds) {
            if (auto it = rootEnv->records.find(rid); it != rootEnv->records.end()) {
                subsetRoot.records.emplace(rid, it->second);
            }
        }
        if (!subsetRoot.records.empty()) {
            subset.authorData().restoreEnvelope(Guid128{}, std::move(subsetRoot));
        }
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

bool writeBytesToFile(const std::filesystem::path& outPath,
                      std::span<const u8> bytes,
                      bool createOnly,
                      std::string& outErr) {
    if (createOnly) {
        std::error_code ec;
        if (std::filesystem::exists(outPath, ec)) {
            outErr = "FILE_EXISTS: File already exists and createOnly is true";
            return false;
        }
#ifdef _WIN32
        int fd = -1;
        const errno_t err = _wsopen_s(&fd, outPath.c_str(),
                                      _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY,
                                      _SH_DENYNO, _S_IREAD | _S_IWRITE);
        if (err != 0 || fd < 0) {
            outErr = (err == EEXIST) ? "FILE_EXISTS: File already exists and createOnly is true"
                                     : "Failed to write file";
            return false;
        }
        FILE* f = _fdopen(fd, "wb");
        if (!f) {
            _close(fd);
            outErr = "Failed to write file";
            return false;
        }
#else
        FILE* f = std::fopen(outPath.c_str(), "wbx");
        if (!f) {
            outErr = (errno == EEXIST) ? "FILE_EXISTS: File already exists and createOnly is true"
                                       : "Failed to write file";
            return false;
        }
#endif
        const size_t wrote = bytes.empty() ? 0u : std::fwrite(bytes.data(), 1u, bytes.size(), f);
        const bool good = (wrote == bytes.size()) && (std::fflush(f) == 0);
        std::fclose(f);
        if (!good) outErr = "Failed to write file";
        return good;
    }
    std::ofstream ofs(outPath, std::ios::binary);
    if (!ofs.is_open()) { outErr = "Failed to write file"; return false; }
    if (!bytes.empty()) {
        ofs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    ofs.flush();
    if (!ofs.good()) { outErr = "Failed to write file"; return false; }
    return true;
}

static std::string selectedHashes(const SceneStore& scene) {
    std::string list = "[";
    list.reserve(2 + scene.selectedCount() * size_t{35});
    for (const auto id : scene.selectionOrder()) {
        if (list.size() > 1) list += ',';
        list += '"' + scene.guids()[scene.toDense(id)].toHex() + '"';
    }
    list += ']';
    return list;
}

static std::string primaryHash(const SceneStore& scene) {
    const auto primary = scene.selectedEntity();
    return scene.isAlive(primary) ? '"' + scene.guids()[scene.toDense(primary)].toHex() + '"' : "null";
}

std::string formatObjectSelectionJson(const SceneStore& scene) {
    const auto objects = selectedHashes(scene);
    return R"({"mode":"object","scope":"objects","count":)" + std::to_string(scene.selectedCount()) +
           R"(,"primary":)" + primaryHash(scene) + R"(,"objects":)" + objects +
           R"(,"ids":)" + objects + R"(,"components":[]})";
}

std::string formatLiveSelectionJson(const SceneStore& scene, std::string_view mode,
                                    std::string_view scope, std::span<const std::string> components,
                                    std::optional<bool> changed) {
    std::string out = R"({"scope":)" + jsonEscapeStr(mode == "object" ? "objects" : scope) +
                      R"(,"mode":)" + jsonEscapeStr(mode) +
                      R"(,"count":)" + std::to_string(scene.selectedCount()) +
                      R"(,"primary":)" + primaryHash(scene) + R"(,"objects":)" + selectedHashes(scene);
    if (changed) out += *changed ? R"(,"changed":true)" : R"(,"changed":false)";
    out += R"(,"components":[)";
    for (size_t i = 0; i < components.size(); ++i) {
        if (i) out += ',';
        out += jsonEscapeStr(components[i]);
    }
    out += "]}";
    return out;
}

namespace {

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

// Borrow each published local box. Never traverse a mesh again per ancestor.
void addLocalBox(InspectionRow& row, const Aabb3f& box, const Mat4d& world) {
    if (box.min.x > box.max.x || box.min.y > box.max.y || box.min.z > box.max.z) return;
    for (unsigned corner = 0; corner < 8; ++corner) {
        const auto p = world.transformPoint({corner & 1u ? box.max.x : box.min.x,
                                             corner & 2u ? box.max.y : box.min.y,
                                             corner & 4u ? box.max.z : box.min.z}) * 1000.0;
        const std::array<double, 3> point{p.x, p.y, p.z};
        if (!row.geometry) {
            row.min = row.max = point;
            row.geometry = 1;
        } else {
            for (unsigned k = 0; k < 3; ++k) {
                row.min[k] = std::min(row.min[k], point[k]);
                row.max[k] = std::max(row.max[k], point[k]);
            }
        }
    }
}

bool describesBranch(EntityKind kind) { return inspectionBranch(inspectionKind(kind)); }

struct SceneInspection {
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
        auto includeMesh = [&](InspectionRow& row, u32 mi, const Mat4d& world) {
            if (meshes && mi < meshes->size() && !(*meshes)[mi].positions.empty())
                addLocalBox(row, (*meshes)[mi].bounds, world);
        };
        for (u32 i = 0; i < order.size(); ++i) {
            const u32 slot = order[i], parent = scene.parentSlots()[slot];
            auto& row = rows[i];
            if (parent != kInvalidU32) row.parent = rank(parent);
            row.kind = inspectionKind(kinds[slot]);
            const auto& world = scene.worldTransforms()[slot];
            if (inspectionBranch(row.kind)) {
                const auto p = world.translationVec();
                const auto mm = scene.worldFrames()[slot].millimetres().translationVec();
                row.min = {mm.x, mm.y, mm.z};
                row.max[0] = camera.worldPerPixelAt(p, height) * 1000.0;
            } else if (row.parent != kInvalidU32) {
                const u32 mi = scene.meshIndices()[slot];
                const Mat4d placedW = (meshes && mi < meshes->size()) ? (*meshes)[mi].placedFrame(world) : world;
                includeMesh(row, mi, placedW);
                if (!row.geometry) {
                    const auto* sd = scene.splineData(scene.entityIds()[slot]);
                    if (sd && !sd->cage.vertices.empty())
                        addLocalBox(row, spline_edit::computeCageAabb(sd->cage), world);
                }
            }
        }
        if (!freshOwner && scene.hasActiveGenerators()) {
            for (const auto& occ : scene.lastEvaluatedOccurrences()) {
                if (!scene.isAlive(occ.ownerId)) continue;
                const u32 i = rank(scene.toDense(occ.ownerId));
                if (i == kInvalidU32) continue;
                auto& row = rows[i];
                if (row.parent != kInvalidU32) includeMesh(row, occ.meshIndex, occ.world);
            }
        }
        return inspectGroups(rows);
    }
};

std::string describeEntity(const SceneStore& scene, const std::vector<CanonicalMesh>* meshes,
                           EntityId eid, bool includeChildren, const std::string* storageHint,
                           const SceneInspection* inspection) {
    if (!eid.isValid() || !scene.isAlive(eid)) return "null";
    const u32 sl = scene.toDense(eid);
    const EntityKind k = scene.kinds()[sl];
    const auto* branch = inspection && describesBranch(k) ? &inspection->rows[inspection->rank(sl)] : nullptr;
    const std::string hashHex = scene.guids()[sl].toHex();
    const u32 pSlot = scene.parentSlots()[sl];
    const u32 mi = scene.meshIndices()[sl];
    const auto localM = scene.localFrames()[sl].millimetres();
    const auto pivotM = scene.pivotFrames()[sl].millimetres();
    const auto worldMm = scene.worldFrames()[sl].millimetres();
    const Vec3d wp = worldMm.translationVec();
    const bool editable = (k == EntityKind::Mesh || k == EntityKind::Spline);

    auto cleanZero = [](f64 v) -> f64 { return (v == 0.0) ? 0.0 : v; };
    // Matrix and pivot rows contain many exact zeros and ones. Skip the
    // floating-point formatter for those values, including negative zero.
    // All other values still use the stream's round-trip precision.
    auto emitFrame = [](std::ostringstream& os, const Mat4d& m, int rows) {
        os.put('[');
        for (int column = 0; column < 4; ++column) {
            for (int row = 0; row < rows; ++row) {
                if (column || row) os.put(',');
                f64 v = m.m[column * 4 + row];
                if (v == 0.0) os.put('0');
                else if (v == 1.0) os.put('1');
                else os << v;
            }
        }
        os.put(']');
    };

    std::ostringstream oss;
    // Position and affine fields must round-trip even for a distant ancestor.
    oss.precision(std::numeric_limits<f64>::max_digits10);
    oss << "{\"id\":" << eid.raw
        << ",\"hash\":" << jsonEscapeStr(hashHex)
        << ",\"guid\":" << jsonEscapeStr(hashHex)
        << ",\"name\":" << jsonEscapeStr(scene.names()[sl])
        << ",\"kind\":" << jsonEscapeStr(entityKindBadge(k))
        << ",\"type\":" << jsonEscapeStr(canonicalObjectType(scene, eid))
        << ",\"parent\":" << (pSlot != kInvalidU32 ? jsonEscapeStr(scene.guids()[pSlot].toHex()) : "null")
        << ",\"visible\":" << ((scene.flags()[sl] & kEntityVisible) ? "true" : "false")
        << ",\"enabled\":" << ((scene.flags()[sl] & kEntityEnabled) ? "true" : "false")
        << ",\"selected\":" << ((scene.flags()[sl] & kEntitySelected) ? "true" : "false")
        << ",\"editable\":" << (editable ? "true" : "false")
        << ",\"pos\":[" << cleanZero(wp.x) << "," << cleanZero(wp.y) << "," << cleanZero(wp.z) << "]";

    oss.precision(12);
    // Direct generator sources (hashes of direct input children)
    oss << ",\"sources\":[";
    {
        bool firstSrc = true;
        if (branch) {
            for (u32 j = branch->firstSource; j != kInvalidU32; j = inspection->rows[j].nextSource) {
                if (!firstSrc) oss << ",";
                firstSrc = false;
                oss << jsonEscapeStr(scene.guids()[inspection->order[j]].toHex());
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
                if (!firstSrc) oss << ",";
                firstSrc = false;
                oss << jsonEscapeStr(scene.guids()[csl].toHex());
            }
        } else if (k == EntityKind::Boolean || k == EntityKind::Unite) {
            for (EntityId ch : scene.childrenOf(eid)) {
                if (!scene.isAlive(ch)) continue;
                if (!firstSrc) oss << ",";
                firstSrc = false;
                oss << jsonEscapeStr(scene.guids()[scene.toDense(ch)].toHex());
            }
        }
    }
    oss << "]";

    // Canonical Web params object (mm / deg)
    oss << ",\"params\":{";
    {
        bool firstP = true;
        auto addNum = [&](std::string_view key, f64 val) {
            if (!firstP) oss << ",";
            firstP = false;
            oss << jsonEscapeStr(key) << ":" << cleanZero(val);
        };
        auto addBool = [&](std::string_view key, bool val) {
            if (!firstP) oss << ",";
            firstP = false;
            oss << jsonEscapeStr(key) << ":" << (val ? "true" : "false");
        };
        auto addStr = [&](std::string_view key, std::string_view val) {
            if (!firstP) oss << ",";
            firstP = false;
            oss << jsonEscapeStr(key) << ":" << jsonEscapeStr(val);
        };
        if (k == EntityKind::ParamSolid) {
            if (const auto* ps = scene.paramSolidDesc(eid)) {
                switch (ps->shape) {
                case SplineShapeType::Cube:
                    addNum("size x", ps->exactSizeX.resolve(ps->sizeX, 1000.0));
                    addNum("size y", ps->exactSizeY.resolve(ps->sizeY, 1000.0));
                    addNum("size z", ps->exactSizeZ.resolve(ps->sizeZ, 1000.0));
                    break;
                case SplineShapeType::Cylinder:
                    addNum("diameter", ps->exactDiameter.resolve(ps->diameter, 1000.0));
                    addNum("height", ps->exactHeight.resolve(ps->height, 1000.0));
                    break;
                case SplineShapeType::Tube:
                    addNum("outer diameter", ps->exactOuterDiameter.resolve(ps->outerDiameter, 1000.0));
                    addNum("inner diameter", ps->exactInnerDiameter.resolve(ps->innerDiameter, 1000.0));
                    addNum("height", ps->exactHeight.resolve(ps->height, 1000.0));
                    break;
                case SplineShapeType::Sphere:
                    addNum("diameter", ps->exactDiameter.resolve(ps->diameter, 1000.0));
                    break;
                case SplineShapeType::Capsule:
                    addNum("diameter", ps->exactDiameter.resolve(ps->diameter, 1000.0));
                    addNum("cylinder height", ps->exactHeight.resolve(ps->height, 1000.0));
                    addNum("total height", ps->exactTotalHeight.resolve(ps->totalHeight, 1000.0));
                    break;
                case SplineShapeType::Nut:
                case SplineShapeType::Washer:
                    addStr("type", ps->hardwareType);
                    addStr("size", ps->hardwareSize);
                    break;
                case SplineShapeType::Bolt:
                    addStr("type", ps->hardwareType);
                    addStr("size", ps->hardwareSize);
                    addNum("length", ps->exactBoltLength.resolve(ps->boltLength, 1000.0));
                    break;
                default: break;
                }
                addNum("angle approximation", ps->approxAngleDeg);
            }
        } else if (k == EntityKind::ParamSpline) {
            if (const auto* ps = scene.paramSplineDesc(eid)) {
                switch (ps->shape) {
                case SplineShapeType::Square:
                    addNum("side 1", ps->exactSide1.resolve(ps->side1, 1000.0));
                    addNum("side 2", ps->exactSide2.resolve(ps->side2, 1000.0));
                    break;
                case SplineShapeType::Circle:
                    addNum("diameter", ps->exactDiameter.resolve(ps->diameter, 1000.0));
                    break;
                case SplineShapeType::Polyhedron:
                    addNum("diameter", ps->exactDiameter.resolve(ps->diameter, 1000.0));
                    addNum("faces", static_cast<f64>(ps->faces));
                    break;
                case SplineShapeType::Text:
                    addStr("text", ps->text);
                    addNum("text height", ps->exactTextHeight.resolve(ps->textHeight, 1000.0));
                    break;
                case SplineShapeType::Helix:
                    addNum("start diameter", ps->exactStartDiameter.resolve(ps->startDiameter, 1000.0));
                    addNum("end diameter", ps->exactEndDiameter.resolve(ps->endDiameter, 1000.0));
                    addNum("pitch", ps->exactPitch.resolve(ps->pitch, 1000.0));
                    addNum("turns", ps->turns);
                    break;
                case SplineShapeType::Gear:
                    addNum("teeth", static_cast<f64>(ps->teeth));
                    addNum("module", ps->moduleMm);
                    addNum("bore diameter", ps->exactBoreDiameter.resolve(ps->boreDiameter, 1000.0));
                    break;
                case SplineShapeType::Pulley:
                    addStr("profile", ps->pulleyProfile);
                    addNum("teeth", static_cast<f64>(ps->teeth));
                    addNum("bore diameter", ps->exactBoreDiameter.resolve(ps->boreDiameter, 1000.0));
                    break;
                default: break;
                }
                addNum("angle approximation", ps->approxAngleDeg);
            }
        } else if (k == EntityKind::Spline) {
            if (const auto* sd = scene.splineData(eid)) {
                addNum("angle approximation", sd->approxAngleDeg);
            }
        } else if (k == EntityKind::SplinePatch) {
            if (const auto* sp = scene.splinePatchParams(eid)) {
                addStr("mode", sp->mode == SplinePatchMode::Organic ? "organic" : "cad");
                addNum("subdivision", static_cast<f64>(sp->subdiv));
                addBool("auto lod", sp->autoLod);
            }
        } else if (k == EntityKind::Extrude) {
            if (const auto* ep = scene.extrudeParams(eid)) {
                const f64 sf = (ep->startBevelSize >= 0.0) ? ep->startBevelSize : ep->bevelSize;
                const f64 ef = (ep->endBevelSize >= 0.0) ? ep->endBevelSize : ep->bevelSize;
                addNum("offset", ep->depth * 1000.0);
                addBool("start cap", ep->capStart);
                addBool("end cap", ep->capEnd);
                addNum("start fillet", sf * 1000.0);
                addNum("end fillet", ef * 1000.0);
                addStr("start fillet type", ep->startBevelRound ? "round" : "flat");
                addStr("end fillet type", ep->endBevelRound ? "round" : "flat");
            }
        } else if (k == EntityKind::Lathe) {
            if (const auto* lp = scene.latheParams(eid)) addNum("angle", lp->angleDeg);
        } else if (k == EntityKind::Sweep) {
            if (const auto* sw = scene.sweepParams(eid)) addStr("movement", sw->parallelMovement ? "parallel" : "tangent");
        } else if (k == EntityKind::Boolean) {
            if (const auto* bp = scene.booleanParams(eid)) {
                const char* opName = (bp->op == cad::BooleanOp::Union) ? "union"
                                   : (bp->op == cad::BooleanOp::Intersect) ? "intersect" : "subtract";
                addStr("op", opName);
            }
        } else if (k == EntityKind::Unite) {
            if (const auto* up = scene.uniteParams(eid)) {
                addNum("resolution", static_cast<f64>(up->resolution));
                addNum("smoothing", up->smoothing * 1000.0);
                addNum("optimize", static_cast<f64>(up->optimize));
                addBool("fast", up->fast);
            }
        } else if (k == EntityKind::Symmetry) {
            if (const auto* sy = scene.symmetryParams(eid)) {
                addBool("X", sy->axisX); addBool("Y", sy->axisY); addBool("Z", sy->axisZ);
                addNum("offset", sy->offset * 1000.0);
                addBool("weld", sy->weld);
                addBool("Morph symmetry", sy->morphSymmetry);
            }
        } else if (k == EntityKind::Cloner) {
            if (const auto* cp = scene.clonerParams(eid)) {
                const char* cmName = (cp->mode == ClonerMode::Linear) ? "linear"
                                   : (cp->mode == ClonerMode::Radial) ? "radial"
                                   : (cp->mode == ClonerMode::Surface) ? "object" : "grid";
                addStr("type", cmName);
                addNum("count x", static_cast<f64>(cp->countX));
                addNum("count y", static_cast<f64>(cp->countY));
                addNum("count z", static_cast<f64>(cp->countZ));
                addNum("count", static_cast<f64>(cp->mode == ClonerMode::Linear ? cp->countX : cp->radialOrObjectCount));
                addNum("spacing x", cp->spacing.x * 1000.0);
                addNum("spacing y", cp->spacing.y * 1000.0);
                addNum("spacing z", cp->spacing.z * 1000.0);
                addNum("radius", cp->radius * 1000.0);
                addNum("angle", cp->endAngleDeg);
                if (cp->targetGuid.isValid()) addStr("object", cp->targetGuid.toHex());
                addNum("seed", static_cast<f64>(cp->seed));
                addBool("uniform scale", cp->uniformScale);
            }
        } else if (k == EntityKind::Instance) {
            if (const auto* ip = scene.instanceParams(eid)) {
                addStr("object", ip->sourceGuid.isValid() ? ip->sourceGuid.toHex() : "");
                if (!ip->externalFile.empty()) addStr("file", ip->externalFile);
            }
        } else if (k == EntityKind::Target) {
            if (const auto* tp = scene.targetParams(eid)) {
                addStr("object", tp->targetGuid.isValid() ? tp->targetGuid.toHex() : "");
            }
        } else if (k == EntityKind::Camera) {
            if (const auto* cp = scene.cameraParams(eid)) {
                addNum("resolution x", static_cast<f64>(cp->resX));
                addNum("resolution y", static_cast<f64>(cp->resY));
                addNum("samples", static_cast<f64>(cp->samples));
                addStr("renderer", cp->usePathTracer ? "Path tracer" : "Viewport");
                addStr("realtime", cp->realtime ? "on" : "off");
                addStr("realtime during navigation", cp->realtimeDuringNav ? "on" : "off");
                addStr("environment", cp->environment);
                addNum("fov", cp->fovDeg);
            }
        } else if (k == EntityKind::Light) {
            if (const auto* lp = scene.lightParams(eid)) {
                addNum("intensity", static_cast<f64>(lp->intensity) * 100.0);
                addNum("angular size", static_cast<f64>(lp->radius));
                addNum("temperature K", static_cast<f64>(lp->temperatureK));
                addBool("point", lp->kind == LightKind::Point);
                addBool("show helper", lp->showHelper);
            }
        } else if (k == EntityKind::Plant) {
            if (const auto* pp = scene.plantParams(eid)) {
                addStr("type", plants::plantPresetId(pp->preset));
                addNum("height", pp->heightMm);
                addNum("trunks", static_cast<f64>(pp->trunks));
                addNum("spread", pp->spread);
                addNum("branching", pp->branching);
                addNum("crookedness", pp->crookedness);
                addNum("trunk thickness", pp->trunkThickness);
                addNum("growth", pp->growth);
                addNum("day of year", pp->dayOfYear);
                addNum("twig thickness", pp->twigThickness);
                addNum("leaf density", pp->density);
                addNum("leaf slenderness", pp->leafSlenderness);
                addNum("seed", static_cast<f64>(pp->seed));
            }
        } else if (k == EntityKind::StockAsset) {
            if (const auto* sap = scene.stockAssetParams(eid)) {
                if (sap->kind == "human") { addStr("type", sap->preset); addStr("pose", sap->pose); }
                else { addStr("color preset", sap->preset); }
            }
        } else if (k == EntityKind::Mesh) {
            if (meshes && mi < meshes->size()) addNum("crease angle", static_cast<f64>((*meshes)[mi].creaseAngleDeg));
        }
    }
    oss << "}";

    // Positions in these Float64 frames are expressed in millimetres.
    oss.precision(std::numeric_limits<f64>::max_digits10);
    oss << ",\"matrix\":"; emitFrame(oss, localM, 3);
    oss << ",\"pivot\":";  emitFrame(oss, pivotM, 3);
    oss << ",\"worldMatrix\":"; emitFrame(oss, worldMm, 4);

    // Empty helpers retain the exact world origin, even far from zero.
    if (branch) {
        const auto& lo = branch->min;
        const auto& hi = branch->max;
        auto point = [&](const std::array<double, 3>& p) {
            oss << '[' << cleanZero(p[0]) << ',' << cleanZero(p[1]) << ',' << cleanZero(p[2]) << ']';
        };
        oss << ",\"bounds\":{\"min\":";
        point(lo);
        oss << ",\"max\":";
        point(hi);
        oss << ",\"center\":";
        if (!branch->geometry) point({wp.x, wp.y, wp.z});
        else point({lo[0] * .5 + hi[0] * .5, lo[1] * .5 + hi[1] * .5, lo[2] * .5 + hi[2] * .5});
        oss << '}';
    } else {
        oss.precision(12);
        const auto worldM = scene.worldTransforms()[sl];
        Vec3d bmin{ 1e30,  1e30,  1e30};
        Vec3d bmax{-1e30, -1e30, -1e30};
        bool hasBounds = false;
        if (meshes && mi < meshes->size() && !(*meshes)[mi].positions.empty()) {
            const Mat4d placedM = (*meshes)[mi].placedFrame(worldM);
            for (const Vec3f& p : (*meshes)[mi].positions) {
                const Vec3d q = placedM.transformPoint({p.x, p.y, p.z}) * 1000.0;
                bmin.x = std::min(bmin.x, q.x); bmin.y = std::min(bmin.y, q.y); bmin.z = std::min(bmin.z, q.z);
                bmax.x = std::max(bmax.x, q.x); bmax.y = std::max(bmax.y, q.y); bmax.z = std::max(bmax.z, q.z);
                hasBounds = true;
            }
        } else if (const auto* sd = scene.splineData(eid); sd && !sd->cage.vertices.empty()) {
            for (const auto& v : sd->cage.vertices) {
                const Vec3d q = worldM.transformPoint(v.pos) * 1000.0;
                bmin.x = std::min(bmin.x, q.x); bmin.y = std::min(bmin.y, q.y); bmin.z = std::min(bmin.z, q.z);
                bmax.x = std::max(bmax.x, q.x); bmax.y = std::max(bmax.y, q.y); bmax.z = std::max(bmax.z, q.z);
                hasBounds = true;
            }
        }
        if (hasBounds) {
            oss << ",\"bounds\":{\"min\":[" << cleanZero(bmin.x) << "," << cleanZero(bmin.y) << "," << cleanZero(bmin.z) << "]"
                << ",\"max\":[" << cleanZero(bmax.x) << "," << cleanZero(bmax.y) << "," << cleanZero(bmax.z) << "]}";
        } else {
            oss << ",\"bounds\":null";
        }
    }

    oss.precision(12);
    // Tags (with canonical `mask` flag on material chips)
    const auto& mats = scene.materials();
    oss << ",\"tags\":[";
    bool firstTag = true;
    const auto matChips = scene.collectEntityMaterialChips(
        eid, meshes ? std::span<const CanonicalMesh>(*meshes) : std::span<const CanonicalMesh>{});
    for (const auto& mc : matChips) {
        if (!firstTag) oss << ",";
        firstTag = false;
        const std::string mUid = (mc.materialId < mats.size()) ? mats[mc.materialId].uid.toHex() : "";
        const std::string tUid = mc.tagUid.isValid() ? mc.tagUid.toHex() : mUid;
        oss << "{\"kind\":\"material\",\"uid\":" << jsonEscapeStr(tUid)
            << ",\"material\":" << jsonEscapeStr(mUid)
            << ",\"mask\":" << (!mc.isUnmasked ? "true" : "false") << "}";
    }
    if (const auto* m = scene.morphTag(eid)) {
        if (!firstTag) oss << ",";
        firstTag = false;
        oss << "{\"kind\":\"morph\",\"enabled\":" << (m->enabled ? "true" : "false") << "}";
    }
    if (const auto* ph = scene.physicsTag(eid)) {
        if (!firstTag) oss << ",";
        firstTag = false;
        oss << "{\"kind\":\"physics\",\"enabled\":" << (ph->enabled ? "true" : "false") << "}";
    }
    if (const auto* cts = scene.curvatureTags(eid)) {
        for (const auto& ct : *cts) {
            if (!firstTag) oss << ",";
            firstTag = false;
            oss << "{\"kind\":\"curvature\",\"enabled\":" << (ct.retopology ? "true" : "false") << "}";
        }
    }
    if (meshes && mi < meshes->size() && (*meshes)[mi].hasAuthoredUv) {
        if (!firstTag) oss << ",";
        firstTag = false;
        oss << "{\"kind\":\"uv\"}";
    }
    oss << "]";

    if (const auto plugin = pluginAuthoring(scene, eid)) {
        if (const auto pluginJson = frameValueJson(*plugin)) {
            oss << ",\"plugin\":" << *pluginJson;
        }
    }

    // Mesh summary (omitted/null when empty Boolean or no triangles)
    const auto* br = scene.booleanEvalReport(eid);
    const bool isEmptyBool = (k == EntityKind::Boolean && br && br->evaluated && br->empty);
    if (!isEmptyBool && meshes && mi < meshes->size() && (*meshes)[mi].indices.size() >= 3u) {
        const auto& cm = (*meshes)[mi];
        const u32 vc = countCanonicalLogicalVertices(cm);
        const u32 tc = static_cast<u32>(cm.indices.size() / 3u);
        const bool isGeneratedMesh = (k != EntityKind::Mesh) || (scene.quadPatchTag(eid) != nullptr);
        const std::string& stName = (storageHint && !storageHint->empty()) ? *storageHint : std::string("buffer");
        oss << ",\"vertices\":" << vc << ",\"triangles\":" << tc
            << ",\"mesh\":{\"vertices\":" << vc << ",\"triangles\":" << tc
            << ",\"storage\":" << jsonEscapeStr(stName)
            << ",\"generated\":" << (isGeneratedMesh ? "true" : "false")
            << ",\"visible\":" << ((scene.flags()[sl] & kEntityVisible) ? "true" : "false") << "}";
    } else {
        oss << ",\"mesh\":null";
    }

    // Spline summary (never emitted on plain polygon EntityKind::Mesh)
    bool emittedSpline = false;
    if (k != EntityKind::Mesh) {
        if (const auto* rs = scene.resolvedSplineSummary(eid);
            rs && (rs->vertices > 0u || rs->segments > 0u || rs->cells > 0u)) {
            oss << ",\"spline\":{\"vertices\":" << rs->vertices
                << ",\"segments\":" << rs->segments
                << ",\"cells\":" << rs->cells << "}";
            emittedSpline = true;
        } else if (const auto* sd = scene.splineData(eid);
                   sd && (!sd->cage.vertices.empty() || !sd->cage.segments.empty())) {
            oss << ",\"spline\":{\"vertices\":" << sd->cage.vertices.size()
                << ",\"segments\":" << sd->cage.segments.size()
                << ",\"cells\":" << sd->cage.sourceCells.size() << "}";
            emittedSpline = true;
        }
    }
    if (!emittedSpline) oss << ",\"spline\":null";

    // Boolean evaluation report
    if (k == EntityKind::Boolean && br && br->evaluated) {
        oss << ",\"evaluation\":{\"empty\":" << (br->empty ? "true" : "false")
            << ",\"report\":{\"trusted\":" << (br->trusted ? "true" : "false")
            << ",\"backend\":" << jsonEscapeStr(br->backend)
            << ",\"readbackBytes\":" << br->readbackBytes
            << ",\"materials\":[";
        for (size_t i = 0; i < br->materialCounts.size(); ++i) {
            if (i > 0) oss << ",";
            const u32 mid = br->materialCounts[i].first;
            const u32 tris = br->materialCounts[i].second;
            const std::string mUid = (mid < mats.size()) ? mats[mid].uid.toHex() : "";
            oss << "{\"uid\":" << jsonEscapeStr(mUid) << ",\"triangles\":" << tris << "}";
        }
        oss << "]}}";
    } else {
        oss << ",\"evaluation\":null";
    }

    std::string buildErr;
    if (k == EntityKind::Cloner) {
        scene.validateGeneratorDiagnostic(eid, &buildErr);
    } else if (const auto* err = scene.effectiveObjectError(eid)) {
        buildErr = *err;
    }
    if (!buildErr.empty()) {
        oss << ",\"buildError\":" << jsonEscapeStr(buildErr);
    } else if (branch) {
        oss << ",\"buildError\":null";
    }

    if (includeChildren && k == EntityKind::Group) {
        const auto kids = scene.childrenOf(eid);
        oss << ",\"children\":[";
        for (size_t ki = 0; ki < kids.size(); ++ki) {
            if (ki > 0) oss << ",";
            const u32 ksl = scene.toDense(kids[ki]);
            const std::string khx = scene.guids()[ksl].toHex();
            oss << "{\"id\":" << kids[ki].raw
                << ",\"hash\":" << jsonEscapeStr(khx)
                << ",\"guid\":" << jsonEscapeStr(khx)
                << ",\"name\":" << jsonEscapeStr(scene.names()[ksl])
                << ",\"type\":" << jsonEscapeStr(canonicalObjectType(scene, kids[ki])) << "}";
        }
        oss << "]";
    }
    oss << "}";
    return oss.str();
}

// Resolve once, before changing parent, name, selection or history. A live
// HASH wins over a display name. Repeated names follow authored row order.
bool readTargetReference(const SceneStore& scene, const SimpleJson& params, std::optional<Guid128>& result) {
    if (params.k != SimpleJson::K::Obj) return false;
    if (params.o.empty()) return true;
    const auto* field = params.find("object");
    if (params.o.size() != 1 || !field || field->k != SimpleJson::K::Str) return false;
    const auto& ref = field->s;
    if (ref.empty() || ref == "Drop object") {
        result = Guid128{};
        return true;
    }
    if (auto guid = Guid128::fromHex(ref); guid && guid->isValid() && scene.isAlive(scene.findByGuid(*guid))) {
        result = *guid;
        return true;
    }
    i32 first{};
    for (u32 slot = 0; slot < scene.count(); ++slot) {
        if (scene.names()[slot] != ref) continue;
        const auto order = scene.siblingOrderOf(scene.entityIds()[slot]);
        if (!result || order < first) {
            result = scene.guids()[slot];
            first = order;
        }
    }
    return result.has_value();
}

} // namespace

std::string formatCanonicalEntityJson(const SceneStore& scene, const std::vector<CanonicalMesh>* meshes,
                                      EntityId id, bool includeChildren, const std::string* storageHint) {
    return describeEntity(scene, meshes, id, includeChildren, storageHint, nullptr);
}

void registerCanonicalFrameAiCommands(CommandBus& bus,
                                      SceneStore& scene,
                                      std::vector<CanonicalMesh>* meshes,
                                      PluginHost* plugins,
                                      HostViewportAccessor viewport) {
    auto state = std::make_shared<FrameAiSessionState>();
    state->viewport = std::move(viewport);
    bus.projectReply = [&scene, meshes, state](Operation op, CommandResult& result) {
        const bool promoted = op == Operation::Ungroup;
        if (!promoted) {
            if (op != Operation::Create && op != Operation::Update && op != Operation::Group) return;
            if (!scene.isAlive(result.affectedEntity) ||
                !describesBranch(scene.kinds()[scene.toDense(result.affectedEntity)])) return;
        }
        const auto ids = promoted ? scene.selectionOrder() : std::span<const EntityId>(&result.affectedEntity, 1);
        ViewportCamera cam = state->activeViewCam;
        u32 vw = state->activeViewW, vh = state->activeViewH;
        if (state->viewport.getActive) state->viewport.getActive(cam, vw, vh);
        SceneInspection inspection;
        if (!ids.empty() && !inspection.read(scene, meshes, cam, vh, ids, op == Operation::Create)) {
            result = {false, "Invalid inspection hierarchy or bounds"};
            return;
        }
        result.message = promoted ? R"({"objects":[)" : "";
        for (size_t i = 0; i < ids.size(); ++i) {
            if (i) result.message += ',';
            const auto hash = scene.guids()[scene.toDense(ids[i])].toHex();
            result.message += describeEntity(scene, meshes, ids[i], false, lookupMeshStorageHint(state.get(), hash), &inspection);
        }
        if (promoted) result.message += "]}";
        result.projection = promoted ? ResultType::PromotedObjects : ResultType::BranchObject;
    };
    state->collabObservedDocGen = scene.documentGeneration();
    if (meshes) scene.setSurfaceClonerMeshes(*meshes);
    if (plugins) {
        state->plugins = plugins;
    } else {
        state->ownedPlugins = std::make_shared<PluginHost>();
        state->plugins      = state->ownedPlugins.get();
    }

    auto resolveEditableSpline = makeResolveEditableSpline(scene);
    auto parseStrictJsonIntArray = makeParseStrictJsonIntArray();
    auto readDouble = makeReadDouble();

    // =========================================================================
    // 1. App & Batch (`app.describe`, `api.batch`)
    // =========================================================================
    bus.registerCommand(
        {"app.describe", "Describe Frame Native runtime capabilities, units, shading modes, and all registered tools", {}},
        [&bus, &scene](const CommandArgs&) -> CommandResult {
            const auto list = bus.schemas();
            std::ostringstream oss;
            oss << "{\"version\":\"1.3.0\",\"app\":\"Frame Native\",\"engine\":\"DX12 Agility 621 + Slang + C++23\""
                << ",\"units\":\"millimetres; rotation degrees; screen CSS pixels\""
                << ",\"toolCount\":" << list.size()
                << ",\"entities\":" << scene.count()
                << ",\"materials\":" << scene.materials().size()
                << ",\"shadingMode\":" << static_cast<u32>(scene.savedShadingMode())
                << ",\"displayUnit\":" << static_cast<u32>(scene.savedDisplayUnit())
                << ",\"tools\":[";
            for (size_t i = 0; i < list.size(); ++i) {
                if (i > 0) oss << ",";
                oss << jsonEscapeStr(list[i]->name);
            }
            oss << "]}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"api.batch", std::string(commandSpec("api.batch")->description),
         {{"commands", ArgType::Any, true}, {"continueOnError", ArgType::Bool, false}, {"atomic", ArgType::Bool, false}}},
        [&bus, &scene](const CommandArgs& args) -> CommandResult {
            const auto* commands = CommandBus::getArg<std::string>(args, "commands");
            if (!commands) return {false, "Batch commands must be an array"};
            const auto* keepGoing = CommandBus::getArg<bool>(args, "continueOnError");
            const auto* atomicP   = CommandBus::getArg<bool>(args, "atomic");
            const std::string response = executeFrameAiJson("{\"op\":\"call\",\"tool\":\"api.batch\",\"args\":{\"commands\":" + *commands +
                ",\"continueOnError\":" + (keepGoing && *keepGoing ? "true" : "false") +
                ",\"atomic\":" + (atomicP && *atomicP ? "true" : "false") + "}}", bus, scene);
            MiniJson result{};
            if (!parseMiniJsonValue(response, result)) return {false, "Invalid batch response"};
            const auto* ok = result.get("ok");
            return {ok && ok->kind == MiniJson::Kind::Bool && ok->bVal, response};
        });

    // =========================================================================
    // 2. Scene, File & Host (canonical Web schemas!)
    // =========================================================================
    auto validateHardwareParamsJson = [](SplineShapeType shape,
                                         std::string curType,
                                         std::string curSize,
                                         const std::string& pJson,
                                         std::string& outErr) -> bool {
        if (shape != SplineShapeType::Nut && shape != SplineShapeType::Washer && shape != SplineShapeType::Bolt) {
            return true;
        }
        SimpleJson pobj{};
        if (!parseSimpleJson(pJson, pobj) || pobj.k != SimpleJson::K::Obj) return true;
        const auto types = parametric::hardwareTypesForShape(shape);
        if (const SimpleJson* tv = pobj.find("type")) {
            if (tv->k != SimpleJson::K::Str) { outErr = "Invalid parameter type"; return false; }
            if (std::find(types.begin(), types.end(), tv->s) == types.end()) {
                outErr = "Type is not listed in this hardware catalogue";
                return false;
            }
            curType = tv->s;
        } else if (curType.empty() && !types.empty()) {
            curType = (shape == SplineShapeType::Bolt) ? "DIN 912" : types.front();
        }
        const auto sizes = parametric::hardwareSizesForType(shape, curType);
        if (const SimpleJson* sv = pobj.find("size")) {
            if (sv->k != SimpleJson::K::Str) { outErr = "Invalid parameter size"; return false; }
            if (std::find(sizes.begin(), sizes.end(), sv->s) == sizes.end()) {
                outErr = "Size is not listed in this hardware catalogue";
                return false;
            }
            curSize = sv->s;
        } else if (curSize.empty() || std::find(sizes.begin(), sizes.end(), curSize) == sizes.end()) {
            curSize = (std::find(sizes.begin(), sizes.end(), "M6") != sizes.end()) ? "M6" : (sizes.empty() ? std::string{} : sizes.front());
        }
        if (shape == SplineShapeType::Bolt) {
            if (const SimpleJson* lv = pobj.find("length")) {
                if (lv->k != SimpleJson::K::Num || !std::isfinite(lv->n)) {
                    outErr = "Invalid parameter length";
                    return false;
                }
                const auto lens = parametric::boltLengthsMmForTypeSize(curType, curSize);
                bool listed = false;
                for (f64 l : lens) {
                    if (std::abs(l - lv->n) <= 1e-6) { listed = true; break; }
                }
                if (!listed) {
                    outErr = "Length is not listed in this hardware catalogue";
                    return false;
                }
            }
        }
        return true;
    };

    bus.registerCommand(
        {"scene.catalogue", "List creatable primitives, splines, CAD generators, DIN hardware, plants, lights, cameras and stock assets",
         {{"type", ArgType::String, true}, {"params", ArgType::Any, false}}},
        [validateHardwareParamsJson](const CommandArgs& args) -> CommandResult {
            const std::string t = toLowerCopy(*CommandBus::getArg<std::string>(args, "type"));
            if (t.empty()) return {false, "type must not be empty"};
            if (t == "nut" || t == "washer" || t == "bolt") {
                const SplineShapeType shape = (t == "nut") ? SplineShapeType::Nut
                                            : (t == "washer") ? SplineShapeType::Washer
                                                              : SplineShapeType::Bolt;
                const std::string* pArg = CommandBus::getArg<std::string>(args, "params");
                const std::string pView = pArg ? *pArg : std::string{};
                const auto types = parametric::hardwareTypesForShape(shape);
                std::string curType = (shape == SplineShapeType::Bolt) ? "DIN 912" : types.front();
                std::string curSize = "M6";
                f64 curLen = 20.0;
                if (!pView.empty()) {
                    std::string err;
                    if (!validateHardwareParamsJson(shape, curType, curSize, pView, err)) return {false, err};
                    std::string sv;
                    f64 nv = 0.0;
                    if (extractJsonStringField(pView, "type", sv)) curType = sv;
                    if (extractJsonStringField(pView, "size", sv)) curSize = sv;
                    if (shape == SplineShapeType::Bolt && extractJsonNumberField(pView, "length", nv)) curLen = nv;
                }
                const auto sizes = parametric::hardwareSizesForType(shape, curType);
                if (std::find(sizes.begin(), sizes.end(), curSize) == sizes.end() && !sizes.empty()) {
                    curSize = (std::find(sizes.begin(), sizes.end(), "M6") != sizes.end()) ? "M6" : sizes.front();
                }
                std::vector<f64> lengths;
                if (shape == SplineShapeType::Bolt) {
                    lengths = parametric::boltLengthsMmForTypeSize(curType, curSize);
                    if (!lengths.empty()) {
                        f64 best = lengths.front(), bestD = std::abs(best - curLen);
                        for (f64 l : lengths) {
                            const f64 d = std::abs(l - curLen);
                            if (d < bestD) { bestD = d; best = l; }
                        }
                        curLen = best;
                    }
                }
                std::ostringstream os;
                os.precision(12);
                os << "{\"type\":" << jsonEscapeStr(t)
                   << ",\"params\":{\"type\":" << jsonEscapeStr(curType) << ",\"size\":" << jsonEscapeStr(curSize);
                if (shape == SplineShapeType::Bolt) os << ",\"length\":" << curLen;
                os << "},\"size\":" << jsonEscapeStr(curSize) << ",\"sizes\":[";
                for (size_t i = 0; i < sizes.size(); ++i) { if (i) os << ","; os << jsonEscapeStr(sizes[i]); }
                os << "]";
                if (shape == SplineShapeType::Bolt) {
                    os << ",\"length\":" << curLen << ",\"lengths\":[";
                    for (size_t i = 0; i < lengths.size(); ++i) { if (i) os << ","; os << lengths[i]; }
                    os << "]";
                }
                os << ",\"choices\":{\"type\":[";
                for (size_t i = 0; i < types.size(); ++i) { if (i) os << ","; os << jsonEscapeStr(types[i]); }
                os << "],\"size\":[";
                for (size_t i = 0; i < sizes.size(); ++i) { if (i) os << ","; os << jsonEscapeStr(sizes[i]); }
                os << "]";
                if (shape == SplineShapeType::Bolt) {
                    os << ",\"length\":[";
                    for (size_t i = 0; i < lengths.size(); ++i) { if (i) os << ","; os << lengths[i]; }
                    os << "]";
                }
                os << "}}";
                return {true, os.str()};
            }
            return {true,
                "{\"type\":" + jsonEscapeStr(t) +
                ",\"solids\":[\"cube\",\"cylinder\",\"tube\",\"sphere\",\"capsule\",\"cone\",\"torus\",\"plane\",\"beveledBox\"],"
                "\"hardware\":[\"nut\",\"washer\",\"bolt\"],"
                "\"splines\":[\"spline\",\"circle\",\"square\",\"polyhedron\",\"text\",\"helix\",\"gear\",\"pulley\",\"arc\",\"hole\"],"
                "\"generators\":[\"splinePatch\",\"extrude\",\"lathe\",\"sweep\",\"boolean\",\"unite\",\"group\",\"instance\",\"symmetry\",\"cloner\",\"fileInstance\"],"
                "\"scene\":[\"light\",\"pointLight\",\"camera\",\"target\"],"
                "\"plants\":[\"oak\",\"spruce\",\"pine\",\"birch\",\"palm\",\"willow\",\"bush\",\"fern\",\"grass\",\"daisy\",\"poppy\",\"lavender\",\"iris\",\"poplar\",\"shrub\",\"tall-grass\"],"
                "\"stock\":[\"car\",\"human\"]}"};
        });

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
    auto applyCanonicalParamsJson = [&scene, meshes, normalizeHumanPreset, normalizeHumanPose](EntityId id, const std::string& pj) -> bool {
        if (pj.empty() || !id.isValid() || !scene.isAlive(id)) return false;
        const u32 sl = scene.toDense(id);
        const EntityKind kind = scene.kinds()[sl];
        bool changed = false;
        constexpr f64 kMmToM = 0.001;
        f64 nv = 0.0;
        std::string sv;
        bool bv = false;

        auto resolveGuidRef = [&](const std::string& ref) -> Guid128 {
            if (ref.empty() || ref == "Drop object") return Guid128{};
            if (auto g = Guid128::fromHex(ref)) return *g;
            for (u32 k = 0; k < scene.count(); ++k) {
                if (scene.names()[k] == ref) return scene.guids()[k];
            }
            return Guid128{};
        };

        auto setEq = [&](auto& dst, const auto& val) {
            if (dst != val) { dst = val; changed = true; }
        };
        auto setDbl = [&](f64& dst, f64 val) {
            if (std::abs(dst - val) > 1e-12) { dst = val; changed = true; }
        };
        auto setFlt = [&](f32& dst, f32 val) {
            if (std::abs(dst - val) > 1e-6f) { dst = val; changed = true; }
        };
        auto clampRoundU32 = [](f64 v, u32 lo, u32 hi) -> u32 {
            if (!std::isfinite(v)) return lo;
            return static_cast<u32>(std::clamp(std::round(v), static_cast<f64>(lo), static_cast<f64>(hi)));
        };

        if (kind == EntityKind::ParamSolid) {
            if (const auto* cur = scene.paramSolidDesc(id)) {
                auto ps = *cur;
                auto setDim = [&](f64& dst, auto& ex, f64 mm, f64 minM = 1e-6) {
                    const f64 nextM = std::max(mm * kMmToM, minM);
                    if (std::abs(dst - nextM) > 1e-12) {
                        dst = nextM;
                        if (mm * kMmToM >= minM) ex.record(mm, dst);
                        changed = true;
                    }
                };
                if (extractJsonNumberField(pj, "size x", nv))              setDim(ps.sizeX, ps.exactSizeX, nv);
                else if (extractJsonNumberField(pj, "sizeX", nv))          setDim(ps.sizeX, ps.exactSizeX, nv);
                else if (extractJsonNumberField(pj, "width", nv))          setDim(ps.sizeX, ps.exactSizeX, nv);
                if (extractJsonNumberField(pj, "size y", nv))              setDim(ps.sizeY, ps.exactSizeY, nv);
                else if (extractJsonNumberField(pj, "sizeY", nv))          setDim(ps.sizeY, ps.exactSizeY, nv);
                if (extractJsonNumberField(pj, "size z", nv))              setDim(ps.sizeZ, ps.exactSizeZ, nv);
                else if (extractJsonNumberField(pj, "sizeZ", nv))          setDim(ps.sizeZ, ps.exactSizeZ, nv);
                else if (extractJsonNumberField(pj, "depth", nv))          setDim(ps.sizeZ, ps.exactSizeZ, nv);
                bool hasDiam = false, hasCylH = false, hasTotH = false;
                if (extractJsonNumberField(pj, "diameter", nv))            { setDim(ps.diameter, ps.exactDiameter, nv); hasDiam = true; }
                if (extractJsonNumberField(pj, "outer diameter", nv) || extractJsonNumberField(pj, "outerDiameter", nv)) {
                    setDim(ps.outerDiameter, ps.exactOuterDiameter, nv);
                }
                if (extractJsonNumberField(pj, "inner diameter", nv) || extractJsonNumberField(pj, "innerDiameter", nv)) {
                    setDim(ps.innerDiameter, ps.exactInnerDiameter, nv);
                }
                if (extractJsonNumberField(pj, "height", nv) || extractJsonNumberField(pj, "cylinder height", nv)) {
                    const f64 minH = (ps.shape == SplineShapeType::Capsule) ? 0.0 : 1e-6;
                    setDim(ps.height, ps.exactHeight, nv, minH);
                    hasCylH = true;
                }
                if (extractJsonNumberField(pj, "total height", nv)) {
                    setDim(ps.totalHeight, ps.exactTotalHeight, nv);
                    hasTotH = true;
                }
                // Synchronize Capsule cylinder height / total height / diameter (BUG-P034)
                if (ps.shape == SplineShapeType::Capsule) {
                    if (hasTotH && !hasCylH) {
                        setDbl(ps.totalHeight, std::max(ps.totalHeight, ps.diameter));
                        setDbl(ps.height, std::max(0.0, ps.totalHeight - ps.diameter));
                    } else if (hasCylH || hasDiam) {
                        setDbl(ps.totalHeight, ps.height + ps.diameter);
                    }
                }
                if (extractJsonNumberField(pj, "length", nv))              setDim(ps.boltLength, ps.exactBoltLength, nv);
                if (extractJsonNumberField(pj, "angle approximation", nv)) setDbl(ps.approxAngleDeg, std::clamp(nv, 3.0, 60.0));
                if (extractJsonStringField(pj, "type", sv))                setEq(ps.hardwareType, sv);
                if (extractJsonStringField(pj, "size", sv))                setEq(ps.hardwareSize, sv);
                if (changed) {
                    const bool isHw = (ps.shape == SplineShapeType::Nut ||
                                       ps.shape == SplineShapeType::Washer ||
                                       ps.shape == SplineShapeType::Bolt);
                    const std::string prevAuto = isHw ? parametric::hardwareAutoName(*cur) : std::string{};
                    if (isHw) parametric::clampHardwareToCatalogue(ps);
                    scene.setParamSolidDesc(id, ps, false);
                    if (isHw) {
                        const std::string curName = scene.names()[sl];
                        if (curName == prevAuto || curName == "Nut" || curName == "Washer" || curName == "Bolt") {
                            const std::string nextAuto = parametric::hardwareAutoName(ps);
                            if (!nextAuto.empty() && nextAuto != curName) scene.setName(id, nextAuto);
                        }
                    }
                    scene.markCadDirty();
                }
            }
        } else if (kind == EntityKind::ParamSpline) {
            if (const auto* cur = scene.paramSplineDesc(id)) {
                auto ps = *cur;
                auto setDim = [&](f64& dst, auto& ex, f64 mm, f64 minM = 1e-6) {
                    const f64 nextM = std::max(mm * kMmToM, minM);
                    if (std::abs(dst - nextM) > 1e-12) {
                        dst = nextM;
                        if (mm * kMmToM >= minM) ex.record(mm, dst);
                        changed = true;
                    }
                };
                if (extractJsonNumberField(pj, "side 1", nv))              setDim(ps.side1, ps.exactSide1, nv);
                if (extractJsonNumberField(pj, "side 2", nv))              setDim(ps.side2, ps.exactSide2, nv);
                if (extractJsonNumberField(pj, "diameter", nv))            setDim(ps.diameter, ps.exactDiameter, nv);
                if (extractJsonNumberField(pj, "faces", nv))               setEq(ps.faces, clampRoundU32(nv, 3u, 256u));
                if (extractJsonStringField(pj, "text", sv))                setEq(ps.text, sv);
                if (extractJsonNumberField(pj, "text height", nv) || extractJsonNumberField(pj, "height", nv)) {
                    setDim(ps.textHeight, ps.exactTextHeight, nv);
                }
                if (extractJsonNumberField(pj, "start diameter", nv))      setDim(ps.startDiameter, ps.exactStartDiameter, nv);
                if (extractJsonNumberField(pj, "end diameter", nv))        setDim(ps.endDiameter, ps.exactEndDiameter, nv);
                if (extractJsonNumberField(pj, "pitch", nv))               setDim(ps.pitch, ps.exactPitch, nv);
                if (extractJsonNumberField(pj, "turns", nv))               setDbl(ps.turns, std::clamp(nv, 0.1, 256.0));
                if (extractJsonNumberField(pj, "teeth", nv))               setEq(ps.teeth, clampRoundU32(nv, 4u, 256u));
                if (extractJsonNumberField(pj, "module", nv))              setDbl(ps.moduleMm, std::clamp(nv, 0.1, 100.0));
                if (extractJsonNumberField(pj, "bore diameter", nv))       setDim(ps.boreDiameter, ps.exactBoreDiameter, nv, 0.0);
                if (extractJsonStringField(pj, "profile", sv))             setEq(ps.pulleyProfile, sv);
                if (extractJsonNumberField(pj, "angle approximation", nv)) setDbl(ps.approxAngleDeg, std::clamp(nv, 3.0, 60.0));
                if (changed) {
                    scene.setParamSplineDesc(id, ps, false);
                    scene.markCadDirty();
                }
            }
        } else if (kind == EntityKind::Spline) {
            if (const auto* cur = scene.splineData(id)) {
                auto sd = *cur;
                if (extractJsonNumberField(pj, "angle approximation", nv)) {
                    const f64 ang = std::clamp(nv, 3.0, 60.0);
                    if (std::abs(sd.approxAngleDeg - ang) > 1e-12) {
                        sd.approxAngleDeg = ang;
                        sd.cage.approxAngle = ang;
                        for (auto& seg : sd.cage.segments) seg.approxAngle = ang;
                        scene.setSplineData(id, sd, false);
                        scene.markCadDirty();
                        changed = true;
                    }
                }
            }
        } else if (kind == EntityKind::SplinePatch) {
            if (const auto* cur = scene.splinePatchParams(id)) {
                auto sp = *cur;
                if (extractJsonStringField(pj, "mode", sv)) {
                    setEq(sp.mode, (toLowerCopy(sv) == "organic") ? SplinePatchMode::Organic : SplinePatchMode::Cad);
                }
                if (extractJsonNumberField(pj, "subdivision", nv) || extractJsonNumberField(pj, "subdiv", nv)) {
                    setEq(sp.subdiv, clampRoundU32(nv, 1u, 256u));
                }
                if (extractJsonBoolField(pj, "auto lod", bv)) setEq(sp.autoLod, bv);
                if (changed) { scene.setSplinePatchParams(id, sp, false); scene.markCadDirty(); }
            }
        } else if (kind == EntityKind::Extrude) {
            if (const auto* cur = scene.extrudeParams(id)) {
                auto ep = *cur;
                if (extractJsonNumberField(pj, "offset", nv))       setDbl(ep.depth, nv * kMmToM);
                if (extractJsonBoolField(pj, "start cap", bv))      setEq(ep.capStart, bv);
                if (extractJsonBoolField(pj, "end cap", bv))        setEq(ep.capEnd, bv);
                if (extractJsonNumberField(pj, "start fillet", nv)) setDbl(ep.startBevelSize, std::max(0.0, nv * kMmToM));
                if (extractJsonNumberField(pj, "end fillet", nv))   setDbl(ep.endBevelSize, std::max(0.0, nv * kMmToM));
                if (extractJsonStringField(pj, "start fillet type", sv)) setEq(ep.startBevelRound, (toLowerCopy(sv) == "round"));
                if (extractJsonStringField(pj, "end fillet type", sv))   setEq(ep.endBevelRound, (toLowerCopy(sv) == "round"));
                if (changed) { scene.setExtrudeParams(id, ep, false); scene.markCadDirty(); }
            }
        } else if (kind == EntityKind::Lathe) {
            if (const auto* cur = scene.latheParams(id)) {
                auto lp = *cur;
                if (extractJsonNumberField(pj, "angle", nv))    setDbl(lp.angleDeg, std::clamp(nv, 0.0, 360.0));
                if (changed) { scene.setLatheParams(id, lp, false); scene.markCadDirty(); }
            }
        } else if (kind == EntityKind::Sweep) {
            if (const auto* cur = scene.sweepParams(id)) {
                auto swp = *cur;
                if (extractJsonStringField(pj, "movement", sv)) {
                    setEq(swp.parallelMovement, (toLowerCopy(sv) == "parallel"));
                }
                if (changed) { scene.setSweepParams(id, swp, false); scene.markCadDirty(); }
            }
        } else if (kind == EntityKind::Boolean) {
            if (const auto* cur = scene.booleanParams(id)) {
                auto bp = *cur;
                if (extractJsonStringField(pj, "op", sv) || extractJsonStringField(pj, "operation", sv)) {
                    const std::string lo = toLowerCopy(sv);
                    setEq(bp.op, (lo == "union") ? cad::BooleanOp::Union : (lo == "intersect" ? cad::BooleanOp::Intersect : cad::BooleanOp::Subtract));
                }
                if (changed) { scene.setBooleanParams(id, bp, false); scene.markCadDirty(); }
            }
        } else if (kind == EntityKind::Unite) {
            if (const auto* cur = scene.uniteParams(id)) {
                auto up = *cur;
                if (extractJsonNumberField(pj, "resolution", nv)) setEq(up.resolution, clampRoundU32(nv, 8u, 2048u));
                if (extractJsonNumberField(pj, "smoothing", nv))  setDbl(up.smoothing, std::max(0.0, nv * kMmToM));
                if (extractJsonNumberField(pj, "optimize", nv))   setEq(up.optimize, clampRoundU32(nv, 0u, 100u));
                if (extractJsonBoolField(pj, "fast", bv))         setEq(up.fast, bv);
                if (changed) { scene.setUniteParams(id, up, false); scene.markCadDirty(); }
            }
        } else if (kind == EntityKind::Symmetry) {
            if (const auto* cur = scene.symmetryParams(id)) {
                auto sp = *cur;
                if (extractJsonBoolField(pj, "X", bv) || extractJsonBoolField(pj, "x", bv)) setEq(sp.axisX, bv);
                if (extractJsonBoolField(pj, "Y", bv) || extractJsonBoolField(pj, "y", bv)) setEq(sp.axisY, bv);
                if (extractJsonBoolField(pj, "Z", bv) || extractJsonBoolField(pj, "z", bv)) setEq(sp.axisZ, bv);
                if (extractJsonNumberField(pj, "offset", nv)) setDbl(sp.offset, nv * kMmToM);
                if (extractJsonBoolField(pj, "weld", bv)) setEq(sp.weld, bv);
                if (extractJsonBoolField(pj, "Morph symmetry", bv) || extractJsonBoolField(pj, "morph symmetry", bv)) {
                    setEq(sp.morphSymmetry, bv);
                }
                if (changed) scene.setSymmetryParams(id, sp, false);
            }
        } else if (kind == EntityKind::Cloner) {
            if (const auto* cur = scene.clonerParams(id)) {
                auto cp = *cur;
                if (extractJsonStringField(pj, "type", sv) || extractJsonStringField(pj, "mode", sv)) {
                    const std::string lo = toLowerCopy(sv);
                    setEq(cp.mode, (lo == "radial") ? ClonerMode::Radial : (lo == "object" || lo == "surface" ? ClonerMode::Surface : (lo == "linear" ? ClonerMode::Linear : ClonerMode::Grid)));
                }
                if (extractJsonNumberField(pj, "count", nv)) {
                    const u32 c = clonerCount(nv);
                    if (cp.mode == ClonerMode::Linear) setEq(cp.countX, c);
                    else setEq(cp.radialOrObjectCount, c);
                }
                if (extractJsonNumberField(pj, "count x", nv))   setEq(cp.countX, clonerCount(nv));
                if (extractJsonNumberField(pj, "count y", nv))   setEq(cp.countY, clonerCount(nv));
                if (extractJsonNumberField(pj, "count z", nv))   setEq(cp.countZ, clonerCount(nv));
                if (extractJsonNumberField(pj, "spacing x", nv)) setDbl(cp.spacing.x, nv * kMmToM);
                if (extractJsonNumberField(pj, "spacing y", nv)) setDbl(cp.spacing.y, nv * kMmToM);
                if (extractJsonNumberField(pj, "spacing z", nv)) setDbl(cp.spacing.z, nv * kMmToM);
                if (extractJsonNumberField(pj, "radius", nv))    setDbl(cp.radius, nv * kMmToM);
                if (extractJsonNumberField(pj, "angle", nv))     setDbl(cp.endAngleDeg, nv);
                if (extractJsonStringField(pj, "object", sv)) {
                    setEq(cp.targetGuid, (sv.empty() || sv == "Drop object") ? Guid128{} : resolveGuidRef(sv));
                }
                if (extractJsonNumberField(pj, "seed", nv))      setEq(cp.seed, clonerSeed(nv));
                if (extractJsonBoolField(pj, "uniform scale", bv)) setEq(cp.uniformScale, bv);
                if (extractJsonNumberField(pj, "random position x", nv)) setDbl(cp.randomPos.x, std::max(0.0, nv * kMmToM));
                if (extractJsonNumberField(pj, "random position y", nv)) setDbl(cp.randomPos.y, std::max(0.0, nv * kMmToM));
                if (extractJsonNumberField(pj, "random position z", nv)) setDbl(cp.randomPos.z, std::max(0.0, nv * kMmToM));
                if (extractJsonNumberField(pj, "random angle x", nv) || extractJsonNumberField(pj, "random rotation x", nv)) setDbl(cp.randomAngleDeg.x, std::max(0.0, nv));
                if (extractJsonNumberField(pj, "random angle y", nv) || extractJsonNumberField(pj, "random rotation y", nv)) setDbl(cp.randomAngleDeg.y, std::max(0.0, nv));
                if (extractJsonNumberField(pj, "random angle z", nv) || extractJsonNumberField(pj, "random rotation z", nv)) setDbl(cp.randomAngleDeg.z, std::max(0.0, nv));
                if (extractJsonNumberField(pj, "random scale x", nv)) setDbl(cp.randomScale.x, std::clamp(nv, 0.0, 99.9));
                if (extractJsonNumberField(pj, "random scale y", nv)) setDbl(cp.randomScale.y, std::clamp(nv, 0.0, 99.9));
                if (extractJsonNumberField(pj, "random scale z", nv)) setDbl(cp.randomScale.z, std::clamp(nv, 0.0, 99.9));
                if (extractJsonNumberField(pj, "step", nv))   setDbl(cp.splineStep, std::max(kClonerMinStep, nv * kMmToM));
                if (extractJsonNumberField(pj, "offset", nv)) setDbl(cp.splineOffset, nv * kMmToM);
                if (extractJsonStringField(pj, "align", sv))  setEq(cp.splineAlignTangent, (toLowerCopy(sv) == "tangent"));
                if (extractJsonBoolField(pj, "align", bv))    setEq(cp.alignToCircle, bv);
                if (extractJsonStringField(pj, "distribution", sv)) {
                    const std::string ld = toLowerCopy(sv);
                    setEq(cp.surfaceDistribution, static_cast<u8>((ld == "vertex") ? 1u : (ld == "edge" ? 2u : (ld == "poisson" ? 3u : 0u))));
                }
                if (changed) scene.setClonerParams(id, cp, false);
            }
        } else if (kind == EntityKind::Instance) {
            if (const auto* cur = scene.instanceParams(id)) {
                auto ip = *cur;
                if (extractJsonStringField(pj, "object", sv)) {
                    const Guid128 nextG = resolveGuidRef(sv);
                    if (ip.sourceGuid != nextG) { ip.sourceGuid = nextG; changed = true; }
                    if (ip.sourceGuid.isValid() && !ip.externalFile.empty()) { ip.externalFile.clear(); changed = true; }
                }
                if (extractJsonStringField(pj, "file", sv) || extractJsonStringField(pj, "path", sv)) {
                    if (ip.externalFile != sv) { ip.externalFile = sv; changed = true; }
                    if (!ip.externalFile.empty() && ip.sourceGuid.isValid()) { ip.sourceGuid = Guid128{}; changed = true; }
                }
                if (changed) scene.setInstanceParams(id, ip, false);
            }
        } else if (kind == EntityKind::Camera) {
            if (const auto* cur = scene.cameraParams(id)) {
                auto cp = *cur;
                if (extractJsonNumberField(pj, "resolution x", nv)) setEq(cp.resX, clampRoundU32(nv, 8u, 8192u));
                if (extractJsonNumberField(pj, "resolution y", nv)) setEq(cp.resY, clampRoundU32(nv, 8u, 8192u));
                if (extractJsonNumberField(pj, "samples", nv))      setEq(cp.samples, clampRoundU32(nv, 1u, static_cast<u32>(INT32_MAX)));
                if (extractJsonStringField(pj, "renderer", sv))     setEq(cp.usePathTracer, (toLowerCopy(sv).find("viewport") == std::string::npos));
                if (extractJsonStringField(pj, "realtime", sv))     setEq(cp.realtime, (toLowerCopy(sv) == "on"));
                else if (extractJsonBoolField(pj, "realtime", bv))  setEq(cp.realtime, bv);
                if (extractJsonStringField(pj, "realtime during navigation", sv) || extractJsonStringField(pj, "navigation realtime", sv)) {
                    setEq(cp.realtimeDuringNav, (toLowerCopy(sv) == "on"));
                } else if (extractJsonBoolField(pj, "realtime during navigation", bv) || extractJsonBoolField(pj, "navigation realtime", bv)) {
                    setEq(cp.realtimeDuringNav, bv);
                }
                if (extractJsonStringField(pj, "environment", sv))       setEq(cp.environment, sv);
                if (extractJsonStringField(pj, "environment image", sv)) setEq(cp.envImagePath, sv);
                if (extractJsonNumberField(pj, "fov", nv))               setDbl(cp.fovDeg, std::clamp(nv, 5.0, 160.0));
                if (changed) scene.setCameraParams(id, cp, false);
            }
        } else if (kind == EntityKind::Light) {
            if (const auto* cur = scene.lightParams(id)) {
                auto lp = *cur;
                if (extractJsonNumberField(pj, "intensity", nv))    setFlt(lp.intensity, static_cast<f32>(std::clamp(nv / 100.0, 0.0, 1e12)));
                if (extractJsonNumberField(pj, "angular size", nv) || extractJsonNumberField(pj, "radius", nv)) {
                    setFlt(lp.radius, static_cast<f32>(std::clamp(nv, 0.0, 1e9)));
                }
                if (extractJsonNumberField(pj, "temperature K", nv) || extractJsonNumberField(pj, "temperature k", nv) ||
                    extractJsonNumberField(pj, "temperature", nv)) {
                    const f32 nextK = static_cast<f32>(std::clamp(nv, 1000.0, 40000.0));
                    if (std::abs(lp.temperatureK - nextK) > 1e-4f) {
                        lp.temperatureK = nextK;
                        lp.color        = kelvinToLinearRgb(lp.temperatureK);
                        changed = true;
                    }
                }
                if (extractJsonBoolField(pj, "point", bv))          setEq(lp.kind, bv ? LightKind::Point : LightKind::Directional);
                if (extractJsonBoolField(pj, "show helper", bv) || extractJsonBoolField(pj, "helper", bv)) {
                    setEq(lp.showHelper, bv);
                }
                if (changed) scene.setLightParams(id, lp, false);
            }
        } else if (kind == EntityKind::Plant) {
            if (const auto* cur = scene.plantParams(id)) {
                auto pp = *cur;
                if (extractJsonStringField(pj, "type", sv) || extractJsonStringField(pj, "preset", sv)) {
                    const std::string oldDefaultName = plants::plantPresetDisplayName(cur->preset);
                    const auto nextPreset = plants::parsePlantPreset(sv);
                    if (nextPreset != cur->preset) {
                        pp = plants::defaultPlantParams(nextPreset, cur->unitScale);
                        // Preserve user common parameters across preset switches (canonical HTML presetPatch!)
                        pp.seed            = cur->seed;
                        pp.growth          = cur->growth;
                        pp.dayOfYear       = cur->dayOfYear;
                        pp.density         = cur->density;
                        pp.twigThickness   = cur->twigThickness;
                        pp.creaseAngleDeg  = cur->creaseAngleDeg;
                        const u32 slot = scene.toDense(id);
                        if (scene.names()[slot] == oldDefaultName) {
                            scene.setName(id, plants::plantPresetDisplayName(nextPreset));
                        }
                        changed = true;
                    }
                }
                if (extractJsonNumberField(pj, "height", nv))           setDbl(pp.heightMm, std::clamp(nv, 100.0, 100000.0));
                if (extractJsonNumberField(pj, "trunks", nv))           setEq(pp.trunks, clampRoundU32(nv, 1u, 8u));
                if (extractJsonNumberField(pj, "spread", nv))           setDbl(pp.spread, std::clamp(nv, 0.0, 100.0));
                if (extractJsonNumberField(pj, "conifer shape", nv))    setDbl(pp.coniferShape, std::clamp(nv, 0.0, 100.0));
                if (extractJsonNumberField(pj, "branching", nv))        setDbl(pp.branching, std::clamp(nv, 0.0, 100.0));
                if (extractJsonNumberField(pj, "crookedness", nv))      setDbl(pp.crookedness, std::clamp(nv, 0.0, 100.0));
                if (extractJsonNumberField(pj, "trunk thickness", nv))  setDbl(pp.trunkThickness, std::clamp(nv, 0.0, 100.0));
                if (extractJsonNumberField(pj, "growth", nv))           setDbl(pp.growth, std::clamp(nv, 0.0, 100.0));
                if (extractJsonNumberField(pj, "day of year", nv))      setDbl(pp.dayOfYear, std::round(std::clamp(nv, 1.0, 365.0)));
                if (extractJsonNumberField(pj, "twig thickness", nv))   setDbl(pp.twigThickness, std::clamp(nv, 0.0, 100.0));
                if (extractJsonNumberField(pj, "leaf density", nv) || extractJsonNumberField(pj, "density", nv)) {
                    setDbl(pp.density, std::clamp(nv, 0.0, 100.0));
                }
                if (extractJsonNumberField(pj, "leaf slenderness", nv)) setDbl(pp.leafSlenderness, std::clamp(nv, 0.0, 100.0));
                if (extractJsonNumberField(pj, "seed", nv))             setEq(pp.seed, clampRoundU32(nv, 0u, 99999u));
                if (changed) { scene.setPlantParams(id, pp, false); scene.markCadDirty(); }
            }
        } else if (kind == EntityKind::StockAsset) {
            if (const auto* cur = scene.stockAssetParams(id)) {
                auto sap = *cur;
                bool reloadHuman = false;
                if (sap.kind == "human") {
                    if (extractJsonStringField(pj, "type", sv) || extractJsonStringField(pj, "preset", sv)) {
                        const std::string np = normalizeHumanPreset(sv);
                        if (np != sap.preset) { sap.preset = np; reloadHuman = true; changed = true; }
                    }
                    if (extractJsonStringField(pj, "pose", sv)) {
                        const std::string npo = normalizeHumanPose(sv);
                        if (npo != sap.pose) { sap.pose = npo; reloadHuman = true; changed = true; }
                    }
                    if (reloadHuman) {
                        sap.librarySlots.clear();
                        if (meshes) {
                            hash::LoadedStockAsset loaded{};
                            std::string loadErr;
                            if (hash::loadStockAssetCombinedMesh(sap, scene, loaded, &loadErr, 0.001)) {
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
                    if (extractJsonStringField(pj, "color preset", sv) || extractJsonStringField(pj, "preset", sv)) {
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

        if (extractJsonNumberField(pj, "crease angle", nv) || extractJsonNumberField(pj, "creaseAngle", nv)) {
            const f32 angle = static_cast<f32>(std::clamp(nv, 0.0, 180.0));
            if (const auto* ppCur = scene.plantParams(id)) {
                if (std::abs(ppCur->creaseAngleDeg - angle) > 1e-4f) {
                    plants::PlantParams ppNext = *ppCur;
                    ppNext.creaseAngleDeg = angle;
                    scene.setPlantParams(id, ppNext, false);
                    changed = true;
                }
            }
            if (const auto* sapCur = scene.stockAssetParams(id)) {
                if (std::abs(sapCur->creaseAngleDeg - angle) > 1e-4f) {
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
                    if (std::abs((*meshes)[origMi].creaseAngleDeg - angle) > 1e-4f) {
                        u32 targetMi = origMi;
                        if (isMeshSlotShared(scene, ownerId, origMi)) {
                            targetMi = static_cast<u32>(meshes->size());
                            meshes->push_back((*meshes)[origMi]);
                            scene.setMeshIndex(ownerId, targetMi, (*meshes)[targetMi].sphere);
                        }
                        (*meshes)[targetMi].creaseAngleDeg = angle;
                        mesh_edit::recomputeCreaseNormalsPreservingUvs((*meshes)[targetMi]);
                        changed = true;
                    }
                }
            }
        }
        return changed;
    };

    bus.registerCommand(
        {"scene.create", "Create a Frame object by canonical type in one Undo transaction. New groups and Targets start at the parent origin.",
         {{"type", ArgType::String, true}, {"name", ArgType::String, false}, {"parent", ArgType::EntityId, false},
          {"inputs", ArgType::EntityList, false}, {"params", ArgType::Any, false}}},
        [&scene, meshes, state, normalizeHumanPreset, normalizeHumanPose, applyCanonicalParamsJson, validateHardwareParamsJson](const CommandArgs& args) -> CommandResult {
            const std::string t = toLowerCopy(*CommandBus::getArg<std::string>(args, "type"));
            const std::string* paramsJson = CommandBus::getArg<std::string>(args, "params");
            const std::string pView = paramsJson ? *paramsJson : std::string{};
            auto validateTubeParamsJson = [](f64 baseOuterMm, f64 baseInnerMm, std::string_view pj, std::string& outErr) -> bool {
                f64 outerMm = baseOuterMm;
                f64 innerMm = baseInnerMm;
                f64 nv = 0.0;
                if (extractJsonNumberField(pj, "outer diameter", nv) || extractJsonNumberField(pj, "outerDiameter", nv)) {
                    if (!std::isfinite(nv) || !(nv > 0.0)) {
                        outErr = "Tube outer diameter must be finite and positive";
                        return false;
                    }
                    outerMm = nv;
                }
                if (extractJsonNumberField(pj, "inner diameter", nv) || extractJsonNumberField(pj, "innerDiameter", nv)) {
                    if (!std::isfinite(nv) || !(nv > 0.0)) {
                        outErr = "Tube inner diameter must be finite and positive";
                        return false;
                    }
                    innerMm = nv;
                }
                if (!(innerMm < outerMm)) {
                    outErr = "Tube inner diameter must be less than outer diameter";
                    return false;
                }
                return true;
            };
            std::optional<Guid128> reference;
            if (t == "target" && !pView.empty()) {
                SimpleJson params{};
                if (!parseSimpleJson(pView, params) || !readTargetReference(scene, params, reference))
                    return {false, "Invalid Target object reference", {}, "INVALID_ARGUMENT"};
            } else if (!pView.empty()) {
                std::string pErr;
                if (!validateCanonicalParamsKeys(t, pView, pErr)) return {false, pErr};
                if (t == "tube") {
                    const parametric::ParamSolidDesc defTube{};
                    if (!validateTubeParamsJson(defTube.outerDiameter * 1000.0, defTube.innerDiameter * 1000.0, pView, pErr)) {
                        return {false, pErr, {}, "INVALID_ARGUMENT"};
                    }
                }
                if (t == "nut" || t == "washer" || t == "bolt") {
                    const SplineShapeType shape = (t == "nut") ? SplineShapeType::Nut
                                                : (t == "washer") ? SplineShapeType::Washer
                                                                  : SplineShapeType::Bolt;
                    if (!validateHardwareParamsJson(shape, "", "", pView, pErr)) return {false, pErr};
                }
            }
            const auto* parentArg = CommandBus::getArg<EntityId>(args, "parent");
            if (parentArg && parentArg->isValid() && !scene.isAlive(*parentArg)) {
                return {false, "Parent entity not alive"};
            }
            const bool groupType = t == "group" || t == "empty";
            const bool hierarchyOwner = groupType || t == "target";
            const bool profileGenerator = t == "extrude" || t == "lathe" || t == "sweep";
            const auto* inputs = CommandBus::getArg<std::vector<EntityId>>(args, "inputs");
            if (inputs && !inputs->empty()) {
                for (EntityId inp : *inputs) {
                    if (!inp.isValid() || !scene.isAlive(inp)) return {false, "Input entity not alive"};
                    if (parentArg && parentArg->isValid() && (*parentArg == inp || scene.isAncestorOf(inp, *parentArg))) {
                        return {false, "Parent/input would create a hierarchy cycle"};
                    }
                }
                if (hierarchyOwner) return {false, "inputs require a generator"};
            }
            const auto sources = inputs ? std::span<const EntityId>(*inputs) : std::span<const EntityId>{};
            const bool hasExplicitInputs = (inputs != nullptr);
            const EntityId explicitParent = (parentArg && parentArg->isValid()) ? *parentArg : EntityId::invalid();

            CommandResult res{};
            const bool solid = t == "cube" || t == "cylinder" || t == "tube" || t == "sphere" ||
                               t == "capsule" || t == "nut" || t == "washer" || t == "bolt";
            if (solid) {
                res = createSolid(scene, t, parentArg ? *parentArg : EntityId::invalid());
            } else if (t == "square" || t == "circle" || t == "polyhedron" || t == "ngon" ||
                       t == "text" || t == "helix" || t == "gear" || t == "pulley") {
                std::string text = "Text";
                extractJsonStringField(pView, "text", text);
                res = createProfile(scene, t, static_cast<u32>(state->activeViewCam.viewKind()), text);
            } else if (t == "spline" || t == "arc" || t == "hole") {
                res = createEditableSpline(scene, t, static_cast<u32>(state->activeViewCam.viewKind()));
            } else if (t == "splinepatch" || t == "spline_patch" || t == "patch" || t == "spline patch") {
                SplinePatchParams patch{};
                f64 sub = 0.0;
                if (extractJsonNumberField(pView, "subdiv", sub) || extractJsonNumberField(pView, "subdivision", sub)) {
                    patch.subdiv = std::isfinite(sub)
                        ? static_cast<u32>(std::clamp(std::round(sub), 1.0, 256.0))
                        : 1u;
                }
                std::string mStr;
                if (extractJsonStringField(pView, "mode", mStr) && mStr == "organic") patch.mode = SplinePatchMode::Organic;
                res = createPatch(scene, patch, sources, explicitParent, hasExplicitInputs);
            } else if (profileGenerator) {
                const auto kind = t == "extrude" ? EntityKind::Extrude : t == "lathe" ? EntityKind::Lathe : EntityKind::Sweep;
                const std::optional<std::span<const EntityId>> optSrc = hasExplicitInputs
                    ? std::optional<std::span<const EntityId>>(sources) : std::nullopt;
                res = createProfileGenerator(scene, kind, optSrc, 0.01, 0.0, explicitParent);
            } else if (t == "boolean") {
                res = createBoolean(scene, sources, explicitParent, hasExplicitInputs);
            } else if (t == "unite") {
                res = createUnite(scene, {}, sources, explicitParent, hasExplicitInputs);
            } else if (hierarchyOwner) {
                const auto* name = CommandBus::getArg<std::string>(args, "name");
                const auto label = name ? std::string_view{*name} : std::string_view{};
                const auto parent = parentArg ? *parentArg : EntityId::invalid();
                if (groupType) {
                    const auto id = scene.createGroup(parent, label);
                    if (!id.isValid()) return {false, "Invalid group parent"};
                    res = {true, "Created Group", id};
                } else res = createTarget(scene, parent, label, reference.value_or(Guid128{}));
            } else if (t == "instance" || t == "fileinstance" || t == "file_instance") {
                std::string file, object;
                if (t == "instance" || !extractJsonStringField(pView, "path", file))
                    extractJsonStringField(pView, "file", file);
                if (t == "instance" && file.empty()) {
                    const bool explicitSource = !sources.empty() || (extractJsonStringField(pView, "object", object) && !object.empty());
                    EntityId source = sources.empty() ? scene.selectedEntity() : sources.front();
                    if (!object.empty()) {
                        EntityId found = EntityId::invalid();
                        if (auto guid = Guid128::fromHex(object)) found = scene.findByGuid(*guid);
                        if (!found.isValid()) {
                            for (u32 k = 0; k < scene.count(); ++k) {
                                if (scene.names()[k] == object) { found = scene.entityIds()[k]; break; }
                            }
                        }
                        if (found.isValid()) source = found;
                    }
                    if (parentArg && parentArg->isValid() && source.isValid() &&
                        !scene.isInstanceLinkValid(EntityId::invalid(), source, *parentArg)) {
                        if (explicitSource) {
                            return {false, "Instance parent/object would create a cycle", {}, "INVALID_ARGUMENT"};
                        }
                        // Auto-inferred selection would cycle with explicit parent: create unbound Instance instead (C-11 / C10-06)
                        source = EntityId::invalid();
                    }
                    res = createInstance(scene, source);
                } else {
                    const auto* name = CommandBus::getArg<std::string>(args, "name");
                    res = createFileInstance(scene, file, name ? *name : "FileInstance");
                }
                if (!file.empty() && res.ok && meshes) {
                    JobSystem jobs(2);
                    std::vector<u32> changedMeshes;
                    const std::filesystem::path rootPath = state->currentFilePath.empty() ? std::filesystem::path{} : pathFromUtf8(state->currentFilePath);
                    state->fileMgr.setRootScenePath(rootPath);
                    state->fileMgr.syncExternalInstances(scene, *meshes, jobs, rootPath.parent_path(), false, changedMeshes);
                }
            } else if (t == "car" || t == "human") {
                StockAssetParams sap{};
                sap.kind = t;
                std::string preset, pose;
                if (!extractJsonStringField(pView, "type", preset) && !extractJsonStringField(pView, "preset", preset))
                    extractJsonStringField(pView, "color preset", preset);
                extractJsonStringField(pView, "pose", pose);
                sap.preset = t == "human" ? normalizeHumanPreset(preset) : (preset.empty() ? "blue" : preset);
                sap.pose = t == "human" ? normalizeHumanPose(pose) : "stand";
                const auto* name = CommandBus::getArg<std::string>(args, "name");
                const std::string displayName = name && !name->empty() ? *name : (t == "human" ? "Human" : "Car");
                hash::LoadedStockAsset loaded{};
                std::string error;
                if (!hash::loadStockAssetCombinedMesh(sap, scene, loaded, &error, 0.001, &state->viewport.stockSearchRoots))
                    return {false, error};
                loaded.mesh.name       = displayName;
                sap.librarySlots       = std::move(loaded.librarySlots);
                sap.hasAuthoredCarPaint = loaded.hasAuthoredCarPaint;
                sap.authoredPaintHsl    = loaded.authoredPaintHsl;
                sap.hasAuthoredCarSeams = loaded.hasAuthoredCarSeams;
                sap.authoredSeamsHsl    = loaded.authoredSeamsHsl;
                const std::string desiredPreset = sap.preset;

                EntityCreateDesc d{};
                d.name             = displayName;
                d.kind             = EntityKind::StockAsset;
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
                if (t == "car" && desiredPreset != "blue") scene.applyStockCarColorPreset(id, desiredPreset, false);
                HistoryEntry history{};
                history.label = "Create " + displayName;
                history.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(id)});
                commitCreationWithSelection(scene, std::move(history), id, std::move(beforeSelection));
                res = {true, "Created " + displayName, id};
            } else if (t == "symmetry") {
                res = createSymmetry(scene, 0, sources, explicitParent, hasExplicitInputs);
            } else if (t == "cloner") {
                res = createCloner(scene, ClonerMode::Grid, sources, explicitParent, hasExplicitInputs);
            } else if (t == "light" || t == "infinite" || t == "pointlight" || t == "sunlight" || t == "point light" || t == "directional light") {
                bool isPt = (t == "pointlight" || t == "point light");
                extractJsonBoolField(pView, "point", isPt);
                res = createLight(scene, isPt);
            } else if (t == "camera" || t == "render") {
                ViewportCamera cam = state->activeViewCam;
                u32 vw = state->activeViewW, vh = state->activeViewH;
                if (state->viewport.getActive) state->viewport.getActive(cam, vw, vh);
                Vec3d rD{}, uD{}, fD{};
                cam.basisFloat64(rD, uD, fD);
                const Vec3d pos = cam.positionWorld();
                Mat4d camPose = Mat4d::identity();
                camPose.m[0]  = fD.x;  camPose.m[1]  = fD.y;  camPose.m[2]  = fD.z;
                camPose.m[4]  = uD.x;  camPose.m[5]  = uD.y;  camPose.m[6]  = uD.z;
                camPose.m[8]  = -rD.x; camPose.m[9]  = -rD.y; camPose.m[10] = -rD.z;
                camPose.m[12] = pos.x; camPose.m[13] = pos.y; camPose.m[14] = pos.z;
                res = createCamera(scene, camPose);
            } else if (t == "plant" || t == "tree") {
                std::string preset = "oak";
                if (!extractJsonStringField(pView, "preset", preset)) extractJsonStringField(pView, "type", preset);
                res = createPlant(scene, preset);
            } else if (t == "plane" || t == "torus" || t == "cone" || t == "beveledbox") {
                EntityCreateDesc d{};
                d.name = CommandBus::getArg<std::string>(args, "name") ? *CommandBus::getArg<std::string>(args, "name") : t;
                d.kind = EntityKind::Mesh;
                f64 sx = 2.0, sz = 2.0;
                extractJsonNumberField(pView, "sizeX", sx);
                extractJsonNumberField(pView, "sizeZ", sz);
                CanonicalMesh cm = (t == "plane") ? primitives::makePlane(static_cast<f32>(sx), static_cast<f32>(sz))
                                 : (t == "torus") ? primitives::makeTorus()
                                 : (t == "cone")  ? primitives::makeCone()
                                                  : primitives::makeBeveledBox();
                cm.name = d.name;
                if (meshes) {
                    d.meshIndex   = static_cast<u32>(meshes->size());
                    d.localSphere = cm.sphere;
                    meshes->push_back(std::move(cm));
                }
                const EntityId id = createSelectedEntityWithUndo(scene, d, "Create " + d.name);
                res = {true, "Created " + d.name, id};
            } else {
                return {false, "Unknown scene.create type: " + t};
            }

            if (res.ok && res.affectedEntity.isValid() && scene.isAlive(res.affectedEntity)) {
                // The hierarchy and solid constructors already placed their
                // objects. Only existing objects retain world pose on a move.
                if (!hierarchyOwner) {
                    if (const auto* nm = CommandBus::getArg<std::string>(args, "name"))
                        scene.setName(res.affectedEntity, *nm);
                    if (!solid && parentArg && parentArg->isValid() && scene.parentOf(res.affectedEntity) != *parentArg)
                        scene.reparentEntity(res.affectedEntity, *parentArg, true, false);
                    if (!pView.empty()) applyCanonicalParamsJson(res.affectedEntity, pView);
                    scene.refreshLastCreateUndoSnapshot(res.affectedEntity, sources);
                }
                {
                    JobSystem jobs(1);
                    scene.evaluateHierarchy(jobs);
                    if (meshes && scene.hasCadGenerators()) {
                        std::vector<u32> reb;
                        scene.evaluateCadGenerators(*meshes, reb);
                    }
                    scene.evaluateHierarchy(jobs);
                }
                const EntityId eid = res.affectedEntity;
                if (!hierarchyOwner) res.message = formatCanonicalEntityJson(scene, meshes, eid, false, nullptr);
            }
            return res;
        });

    bus.registerCommand(
        {"scene.delete", "Delete specified entities by ids (1 Undo)",
         {{"ids", ArgType::EntityList, true}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const auto& targets = *CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            if (targets.empty()) return {false, "No entities to delete"};
            for (EntityId id : targets) if (!scene.isAlive(id)) return {false, "Entity not alive"};
            if (!scene.deleteEntitiesWithUndo(targets, true)) return {false, "Could not delete the selected entities"};
            return {true, "Deleted " + std::to_string(targets.size()) + " entity(s)"};
        });

    bus.registerCommand(
        {"scene.update", "Update entity name, parent, visible, enabled, or params (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"name", ArgType::String, false}, {"parent", ArgType::EntityId, false},
          {"visible", ArgType::Bool, false}, {"enabled", ArgType::Bool, false}, {"params", ArgType::Any, false}}},
        [&scene, meshes, applyCanonicalParamsJson, validateHardwareParamsJson](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const u32 sl = scene.toDense(id);
            const Guid128 g = scene.guids()[sl];
            const EntityKind kind = scene.kinds()[sl];
            const std::string beforeName = scene.names()[sl];
            const bool beforeVis = (scene.flags()[sl] & kEntityVisible) != 0u;
            const bool beforeEn  = (scene.flags()[sl] & kEntityEnabled) != 0u;
            const EntityId beforePar = scene.parentOf(id);
            const auto beforeLocal = scene.localFrames()[sl];

            // Capture full pre-edit parametric state for exact single-Undo restoration (BUG-P028)!
            struct ParamStateBag {
                std::optional<parametric::ParamSolidDesc>  paramSolid;
                std::optional<parametric::ParamSplineDesc> paramSpline;
                std::optional<SplineNodeData>              splineData;
                std::optional<SplinePatchParams>           splinePatch;
                std::optional<cad::ExtrudeParams>          extrude;
                std::optional<cad::LatheParams>            lathe;
                std::optional<cad::SweepParams>            sweep;
                std::optional<BooleanParams>               boolean;
                std::optional<cad::UniteParams>            unite;
                std::optional<SymmetryParams>              symmetry;
                std::optional<ClonerParams>                cloner;
                std::optional<InstanceParams>              instance;
                std::optional<CameraParams>                camera;
                std::optional<LightParams>                 light;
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
                    f32     creaseAngleDeg = 44.0f;
                };
                std::vector<MeshCreaseSnap>                meshCreases;
            };
            auto captureParams = [&](EntityId eid) -> ParamStateBag {
                ParamStateBag b{};
                if (const auto* p = scene.paramSolidDesc(eid))    b.paramSolid  = *p;
                if (const auto* p = scene.paramSplineDesc(eid))   b.paramSpline = *p;
                if (scene.kinds()[scene.toDense(eid)] == EntityKind::Spline) {
                    if (const auto* p = scene.splineData(eid))    b.splineData  = *p;
                }
                if (const auto* p = scene.splinePatchParams(eid)) b.splinePatch = *p;
                if (const auto* p = scene.extrudeParams(eid))     b.extrude     = *p;
                if (const auto* p = scene.latheParams(eid))       b.lathe       = *p;
                if (const auto* p = scene.sweepParams(eid))       b.sweep       = *p;
                if (const auto* p = scene.booleanParams(eid))     b.boolean     = *p;
                if (const auto* p = scene.uniteParams(eid))       b.unite       = *p;
                if (const auto* p = scene.symmetryParams(eid))    b.symmetry    = *p;
                if (const auto* p = scene.clonerParams(eid))      b.cloner      = *p;
                if (const auto* p = scene.instanceParams(eid))    b.instance    = *p;
                if (const auto* p = scene.cameraParams(eid))      b.camera      = *p;
                if (const auto* p = scene.lightParams(eid))       b.light       = *p;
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
                        if (meshes) {
                            const u32 mi = scene.meshIndices()[scene.toDense(eid)];
                            if (mi < meshes->size()) {
                                for (u32 pm : (*meshes)[mi].materialPalette) captureMat(pm);
                            }
                        }
                        for (EntityId subId : scene.subtreeOf(eid)) {
                            if (!scene.isAlive(subId)) continue;
                            const u32 sSlot = scene.toDense(subId);
                            captureMat(scene.materialIds()[sSlot]);
                            if (const auto* smt = scene.materialTags(subId)) {
                                b.carSubtreeTags.emplace_back(scene.guids()[sSlot], *smt);
                                for (const auto& tg : *smt) captureMat(tg.materialId);
                            }
                            if (meshes) {
                                const u32 sm = scene.meshIndices()[sSlot];
                                if (sm < meshes->size()) {
                                    for (u32 pm : (*meshes)[sm].materialPalette) captureMat(pm);
                                }
                            }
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
                bool needCad = false;
                if (b.paramSolid)  { self.setParamSolidDesc(eid, *b.paramSolid, false); needCad = true; }
                if (b.paramSpline) { self.setParamSplineDesc(eid, *b.paramSpline, false); needCad = true; }
                if (b.splineData)  { self.setSplineData(eid, *b.splineData, false); needCad = true; }
                if (b.splinePatch) { self.setSplinePatchParams(eid, *b.splinePatch, false); needCad = true; }
                if (b.extrude)     { self.setExtrudeParams(eid, *b.extrude, false); needCad = true; }
                if (b.lathe)       { self.setLatheParams(eid, *b.lathe, false); needCad = true; }
                if (b.sweep)       { self.setSweepParams(eid, *b.sweep, false); needCad = true; }
                if (b.boolean)     { self.setBooleanParams(eid, *b.boolean, false); needCad = true; }
                if (b.unite)       { self.setUniteParams(eid, *b.unite, false); needCad = true; }
                if (b.symmetry)    { self.setSymmetryParams(eid, *b.symmetry, false); }
                if (b.cloner)      { self.setClonerParams(eid, *b.cloner, false); }
                if (b.instance)    { self.setInstanceParams(eid, *b.instance, false); }
                if (b.camera)      { self.setCameraParams(eid, *b.camera, false); }
                if (b.light)       { self.setLightParams(eid, *b.light, false); }
                if (b.plant) {
                    self.setPlantParams(eid, *b.plant, false);
                    if (b.plantMaterialTags) self.setMaterialTags(eid, *b.plantMaterialTags);
                    needCad = true;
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
                if (needCad) {
                    self.markCadDirty();
                    if (meshes && self.hasCadGenerators()) {
                        std::vector<u32> reb;
                        self.evaluateCadGenerators(*meshes, reb);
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
                        if (std::abs((*meshes)[mc.meshIndex].creaseAngleDeg - mc.creaseAngleDeg) > 1e-4f) {
                            (*meshes)[mc.meshIndex].creaseAngleDeg = mc.creaseAngleDeg;
                            mesh_edit::recomputeCreaseNormalsPreservingUvs((*meshes)[mc.meshIndex]);
                        }
                    }
                }
            };

            std::optional<Guid128> reference;
            const bool editsParams = kind != EntityKind::Target && args.contains("params");
            const ParamStateBag beforeBag = editsParams ? captureParams(id) : ParamStateBag{};

            std::string afterName = beforeName;
            bool afterVis = beforeVis;
            bool afterEn  = beforeEn;
            EntityId afterPar = beforePar;

            if (const auto* nm = CommandBus::getArg<std::string>(args, "name")) {
                if (!fields::validateNativeNameUtf8(*nm)) {
                    return {false, "Invalid native name", {}, "INVALID_ARGUMENT"};
                }
                afterName = *nm;
            }
            if (const auto* v = CommandBus::getArg<bool>(args, "visible")) afterVis = *v;
            if (const auto* e = CommandBus::getArg<bool>(args, "enabled")) afterEn = *e;
            if (const auto* p = CommandBus::getArg<EntityId>(args, "parent")) {
                if (p->isValid() && !scene.isAlive(*p)) return {false, "Parent not found", {}, "NOT_FOUND"};
                afterPar = *p;
            }
            if (const auto* pj = CommandBus::getArg<std::string>(args, "params"); pj && !pj->empty()) {
                SimpleJson pobj{};
                if (!parseSimpleJson(*pj, pobj) || pobj.k != SimpleJson::K::Obj) {
                    return {false, "params must be a JSON object"};
                }
                if (!pluginAuthoring(scene, id).has_value()) {
                    std::string error;
                    if (!validateCanonicalParamsKeys(canonicalObjectType(scene, id), *pj, error)) {
                        return {false, error, {}, "INVALID_ARGUMENT"};
                    }
                }
                if (kind == EntityKind::ParamSolid) {
                    if (const auto* cur = scene.paramSolidDesc(id)) {
                        std::string error;
                        if (!validateHardwareParamsJson(cur->shape, cur->hardwareType, cur->hardwareSize, *pj, error)) {
                            return {false, error};
                        }
                        if (cur->shape == SplineShapeType::Tube) {
                            f64 outerMm = cur->exactOuterDiameter.resolve(cur->outerDiameter, 1000.0);
                            f64 innerMm = cur->exactInnerDiameter.resolve(cur->innerDiameter, 1000.0);
                            f64 nv = 0.0;
                            if (extractJsonNumberField(*pj, "outer diameter", nv) || extractJsonNumberField(*pj, "outerDiameter", nv)) {
                                if (!std::isfinite(nv) || !(nv > 0.0)) return {false, "Tube outer diameter must be finite and positive", {}, "INVALID_ARGUMENT"};
                                outerMm = nv;
                            }
                            if (extractJsonNumberField(*pj, "inner diameter", nv) || extractJsonNumberField(*pj, "innerDiameter", nv)) {
                                if (!std::isfinite(nv) || !(nv > 0.0)) return {false, "Tube inner diameter must be finite and positive", {}, "INVALID_ARGUMENT"};
                                innerMm = nv;
                            }
                            if (!(innerMm < outerMm)) {
                                return {false, "Tube inner diameter must be less than outer diameter", {}, "INVALID_ARGUMENT"};
                            }
                        }
                    }
                }
                if (kind == EntityKind::Boolean) {
                    const SimpleJson* opV = pobj.find("op");
                    if (!opV) opV = pobj.find("operation");
                    if (opV) {
                        if (opV->k != SimpleJson::K::Str) return {false, "Invalid boolean operation"};
                        const std::string lo = toLowerCopy(opV->s);
                        if (lo != "union" && lo != "subtract" && lo != "intersect") {
                            return {false, "Invalid boolean operation: " + opV->s};
                        }
                    }
                } else if (kind == EntityKind::Instance) {
                    if (const SimpleJson* objV = pobj.find("object"); objV && objV->k == SimpleJson::K::Str && !objV->s.empty() && objV->s != "Drop object") {
                        Guid128 refG{};
                        if (auto parsedG = Guid128::fromHex(objV->s)) {
                            refG = *parsedG;
                        } else {
                            for (u32 k = 0; k < scene.count(); ++k) {
                                if (scene.names()[k] == objV->s) { refG = scene.guids()[k]; break; }
                            }
                        }
                        if (refG == g) return {false, "Instance cannot reference itself (cycle rejected)"};
                        const EntityId targetE = refG.isValid() ? scene.findByGuid(refG) : EntityId::invalid();
                        if (!targetE.isValid() || !scene.isAlive(targetE)) {
                            return {false, "Instance source object not found", {}, "NOT_FOUND"};
                        }
                        if (!scene.isInstanceLinkValid(id, targetE, afterPar)) {
                            return {false, "Instance reference would create a cycle", {}, "INVALID_ARGUMENT"};
                        }
                    }
                } else if (kind == EntityKind::Cloner) {
                    if (const SimpleJson* objV = pobj.find("object"); objV && objV->k == SimpleJson::K::Str && !objV->s.empty() && objV->s != "Drop object") {
                        Guid128 refG{};
                        if (auto parsedG = Guid128::fromHex(objV->s)) {
                            refG = *parsedG;
                        } else {
                            for (u32 k = 0; k < scene.count(); ++k) {
                                if (scene.names()[k] == objV->s) { refG = scene.guids()[k]; break; }
                            }
                        }
                        if (refG == g) return {false, "Cloner cannot reference itself (cycle rejected)", {}, "INVALID_ARGUMENT"};
                        const EntityId targetE = refG.isValid() ? scene.findByGuid(refG) : EntityId::invalid();
                        if (!targetE.isValid() || !scene.isAlive(targetE)) {
                            return {false, "Cloner target object not found", {}, "NOT_FOUND"};
                        }
                        if (!scene.isInstanceLinkValid(id, targetE, afterPar)) {
                            return {false, "Cloner target reference would create a cycle", {}, "INVALID_ARGUMENT"};
                        }
                    }
                } else if (kind == EntityKind::Target && !readTargetReference(scene, pobj, reference)) {
                    return {false, "Invalid Target object reference", {}, "INVALID_ARGUMENT"};
                }
            }

            HistoryEntry he{};
            he.label = "Update Entity";
            if (reference) {
                if (!scene.updateTargetPlacement(id, afterPar, *reference, he))
                    return {false, "Invalid Target parent or constraint", {}, "INVALID_ARGUMENT"};
            } else if (afterPar != beforePar && !scene.reparentEntity(id, afterPar, true, true, &he))
                return {false, "Invalid parent or dependency cycle", {}, "INVALID_ARGUMENT"};
            if (afterName != beforeName) scene.setName(id, afterName);
            if (afterVis != beforeVis)   scene.setVisible(id, afterVis);
            std::vector<Guid128> disabledPeerCams;
            if (afterEn && !beforeEn && kind == EntityKind::Camera) {
                for (u32 ci = 0; ci < scene.count(); ++ci) {
                    if (scene.entityIds()[ci] != id && scene.kinds()[ci] == EntityKind::Camera &&
                        (scene.flags()[ci] & kEntityEnabled) != 0) {
                        disabledPeerCams.push_back(scene.guids()[ci]);
                    }
                }
            }
            if (afterEn != beforeEn)     scene.setEnabled(id, afterEn);

            bool paramsChanged = false;
            const size_t matsBeforeParams = scene.materials().size();
            if (const auto* pj = CommandBus::getArg<std::string>(args, "params"); editsParams && pj && !pj->empty()) {
                paramsChanged = applyCanonicalParamsJson(id, *pj);
                // Re-read name after params apply so Hardware/Plant auto-renames are captured for Redo (C-10 / C1-09).
                afterName = scene.names()[scene.toDense(id)];
                if (paramsChanged && meshes && scene.hasCadGenerators()) {
                    std::vector<u32> reb;
                    scene.evaluateCadGenerators(*meshes, reb);
                }
            }

            const auto afterLocal = scene.localFrames()[scene.toDense(id)];
            if (afterName != beforeName || afterVis != beforeVis || afterEn != beforeEn || paramsChanged) {
                for (size_t mi = matsBeforeParams; mi < scene.materials().size(); ++mi) {
                    he.ops.push_back(HistoryMaterialOp{static_cast<u32>(mi), true, {}, scene.materials()[mi]});
                }
                const ParamStateBag afterBag = paramsChanged ? captureParams(id) : ParamStateBag{};
                auto paramStateBagHeapBytes = [](const ParamStateBag& b) -> u64 {
                    u64 bytes = sizeof(ParamStateBag);
                    if (b.splineData) {
                        const auto& c = b.splineData->cage;
                        bytes += c.vertices.capacity() * sizeof(SplineVertex);
                        for (const auto& v : c.vertices) bytes += v.id.capacity();
                        bytes += c.segments.capacity() * sizeof(SplineSegment);
                        for (const auto& s : c.segments) bytes += s.id.capacity();
                        bytes += c.sequences.capacity() * sizeof(SplineSequence);
                        for (const auto& sq : c.sequences) {
                            bytes += sq.id.capacity() + sq.segments.capacity() * sizeof(u32);
                        }
                        bytes += c.sourceCells.capacity() * sizeof(SplineCell);
                        for (const auto& cell : c.sourceCells) {
                            bytes += cell.loops.capacity() * sizeof(decltype(cell.loops)::value_type);
                            for (const auto& lp : cell.loops) bytes += lp.capacity() * sizeof(SplineCellEdgeRef);
                        }
                    }
                    if (b.stockMesh) {
                        const auto& m = *b.stockMesh;
                        bytes += m.name.capacity()
                              + m.positions.capacity() * sizeof(Vec3f)
                              + m.normals.capacity() * sizeof(Vec3f)
                              + m.uvs.capacity() * sizeof(Vec2f)
                              + m.indices.capacity() * sizeof(u32)
                              + m.vertexEdgeFlags.capacity() * sizeof(u32)
                              + m.vertexSoftWeights.capacity() * sizeof(f32)
                              + m.triEdgeFlags.capacity() * sizeof(u8)
                              + m.triCurvatureMask.capacity() * sizeof(u8)
                              + m.triCellIds.capacity() * sizeof(u32)
                              + m.triMaterialIds.capacity() * sizeof(u16)
                              + m.materialPalette.capacity() * sizeof(u32);
                    }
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
                op.approxBytes = 512u + paramStateBagHeapBytes(beforeBag) + paramStateBagHeapBytes(afterBag) +
                                 beforeName.capacity() + afterName.capacity() +
                                 disabledPeerCams.size() * 32u;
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
                op.sceneUndoFn = [restoreParams, g, beforeName, beforeVis, beforeEn, beforeLocal, beforeBag,
                                  paramsChanged, disabledPeerCams](SceneStore& self) {
                    const EntityId eid = self.findByGuid(g);
                    if (!eid.isValid() || !self.isAlive(eid)) return;
                    self.setName(eid, beforeName);
                    self.setVisible(eid, beforeVis);
                    self.setEnabled(eid, beforeEn);
                    for (const auto& pg : disabledPeerCams) {
                        const EntityId pid = self.findByGuid(pg);
                        if (pid.isValid() && self.isAlive(pid)) self.setEnabled(pid, true);
                    }
                    if (paramsChanged) {
                        self.setLocalTransform(eid, beforeLocal);
                        restoreParams(self, eid, beforeBag);
                    }
                };
                op.sceneRedoFn = [restoreParams, g, afterName, afterVis, afterEn, afterLocal, afterBag,
                                  paramsChanged](SceneStore& self) {
                    const EntityId eid = self.findByGuid(g);
                    if (!eid.isValid() || !self.isAlive(eid)) return;
                    self.setName(eid, afterName);
                    self.setVisible(eid, afterVis);
                    self.setEnabled(eid, afterEn);
                    if (paramsChanged) {
                        self.setLocalTransform(eid, afterLocal);
                        restoreParams(self, eid, afterBag);
                    }
                };
                he.ops.push_back(std::move(op));
            }
            if (!he.ops.empty()) scene.commitHistory(std::move(he));
            return {true, "Updated entity", id};
        });

    // Web-canonical scene.select (object|vertex|edge|polygon + full component validation, BUG-P031)
    bus.registerCommand(
        {"scene.select", std::string(commandSpec("scene.select")->description),
         {{"ids", ArgType::EntityList, true}, {"mode", ArgType::String, false}, {"components", ArgType::Any, false}}},
        [&scene, meshes, state, resolveEditableSpline, parseStrictJsonIntArray](const CommandArgs& args) -> CommandResult {
            const auto& list = *CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            std::string mode = "object";
            if (const auto* m = CommandBus::getArg<std::string>(args, "mode")) mode = *m;
            if (mode != "object" && mode != "vertex" && mode != "edge" && mode != "polygon") {
                return {false, "Invalid selection mode: " + mode + " (expected object|vertex|edge|polygon)"};
            }
            for (EntityId eid : list) {
                if (!eid.isValid() || !scene.isAlive(eid)) return {false, "Selected entity is not alive"};
            }

            std::vector<std::string> parsedComps;
            if (const auto* compStr = CommandBus::getArg<std::string>(args, "components"); compStr && !compStr->empty()) {
                // Trim whitespace and verify JSON array
                std::string s = *compStr;
                size_t l = 0, r = s.size();
                while (l < r && std::isspace(static_cast<unsigned char>(s[l]))) ++l;
                while (r > l && std::isspace(static_cast<unsigned char>(s[r - 1]))) --r;
                if (r - l < 2 || s[l] != '[' || s[r - 1] != ']') {
                    return {false, "components must be a JSON array"};
                }
                const std::string inner = s.substr(l + 1, r - l - 2);
                const bool hasItems = inner.find_first_not_of(" \t\r\n") != std::string::npos;
                if (hasItems) {
                    if (list.size() != 1u) {
                        return {false, "Components require one editable object"};
                    }
                    const EntityId eid = list[0];
                    const u32 sl = scene.toDense(eid);
                    const EntityKind k = scene.kinds()[sl];
                    const auto [splineEid, sd] = resolveEditableSpline(eid);
                    (void)splineEid;
                    const bool isEditableSpline = (sd != nullptr && (k == EntityKind::Spline || k == EntityKind::SplinePatch));
                    const bool isEditableMesh   = (k == EntityKind::Mesh);
                    if (!isEditableSpline && !isEditableMesh) {
                        return {false, "Components require one editable object"};
                    }
                    if (isEditableSpline) {
                        if (mode != "vertex" && mode != "edge" && mode != "polygon") {
                            return {false, "Spline components require vertex, edge, or polygon mode"};
                        }
                        const auto strList = parseJsonStringList(inner);
                        if (strList.empty()) return {false, "Invalid spline component list"};
                        for (const auto& ck : strList) {
                            bool ok = false;
                            if (mode == "polygon" && ck.rfind("cell:", 0) == 0) {
                                const long ci = std::strtol(ck.c_str() + 5, nullptr, 10);
                                ok = (ci >= 0 && static_cast<size_t>(ci) < sd->cage.sourceCells.size());
                            } else if (mode == "edge") {
                                for (const auto& sg : sd->cage.segments) if (sg.id == ck) { ok = true; break; }
                            } else {
                                // Vertex mode: accept vertices, segment handles "h:<segId>:ha|hb", and free handles "free:<vertId>:in|out" (BUG-P035)
                                for (const auto& vt : sd->cage.vertices) if (vt.id == ck) { ok = true; break; }
                                if (!ok && ck.rfind("h:", 0) == 0) {
                                    const size_t colon2 = ck.find(':', 2);
                                    if (colon2 != std::string::npos) {
                                        const std::string segId = ck.substr(2, colon2 - 2);
                                        const std::string side  = ck.substr(colon2 + 1);
                                        if (side == "ha" || side == "hb") {
                                            for (const auto& sg : sd->cage.segments) {
                                                if (sg.id == segId) { ok = true; break; }
                                            }
                                        }
                                    }
                                } else if (!ok && ck.rfind("free:", 0) == 0) {
                                    const size_t colon2 = ck.find(':', 5);
                                    if (colon2 != std::string::npos) {
                                        const std::string vertId = ck.substr(5, colon2 - 5);
                                        const std::string side   = ck.substr(colon2 + 1);
                                        if (side == "in" || side == "out") {
                                            for (const auto& fh : sd->cage.freeHandles) {
                                                if (fh.vertex < sd->cage.vertices.size() && sd->cage.vertices[fh.vertex].id == vertId) {
                                                    ok = true;
                                                    break;
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                            if (!ok) return {false, "Invalid spline component: " + ck};
                            parsedComps.push_back(ck);
                        }
                    } else {
                        const u32 mi = scene.meshIndices()[sl];
                        if (!meshes || mi >= meshes->size()) return {false, "Object has no mesh"};
                        if (mode != "vertex" && mode != "polygon") {
                            return {false, "Explicit mesh IDs require vertex or polygon mode"};
                        }
                        const auto& cm = (*meshes)[mi];
                        const size_t limit = (mode == "polygon")
                                                 ? (cm.indices.size() / 3u)
                                                 : static_cast<size_t>(mesh_edit::LogicalMeshTopology::build(cm).logicalVertexCount());
                        // Strictly validate JSON integer elements BEFORE mutating selection (BUG-P041)
                        std::vector<i64> ints;
                        if (!parseStrictJsonIntArray(inner, ints) || ints.empty()) {
                            return {false, "Invalid mesh component index"};
                        }
                        for (i64 idx : ints) {
                            if (idx < 0 || static_cast<size_t>(idx) >= limit) {
                                return {false, "Invalid mesh component index"};
                            }
                            parsedComps.push_back(std::to_string(idx));
                        }
                    }
                }
            }

            const EntityId primary = list.empty() ? EntityId::invalid() : list.front();
            if (mode == "object") {
                if (!scene.selectObjectRows(list)) return {false, "Selected object is no longer available"};
            } else scene.setSelectionWithPrimary(list, primary);
            setLiveSelectionMode(state, mode);
            state->selectedComponents = parsedComps;
            bool canComp = false;
            if (mode != "object" && list.size() == 1u) {
                const EntityKind k0 = scene.kinds()[scene.toDense(list[0])];
                canComp = (k0 == EntityKind::Mesh || k0 == EntityKind::Spline || k0 == EntityKind::SplinePatch);
            }
            state->selectionScope = (mode != "object" && (!parsedComps.empty() || canComp)) ? "components" : "objects";
            if (mode == "object") return {true, {}, scene.selectedEntity()};

            std::ostringstream oss;
            oss << "{\"mode\":" << jsonEscapeStr(mode)
                << ",\"count\":" << scene.selectedCount()
                << ",\"ids\":[";
            const auto selected = scene.selectionOrder();
            for (size_t i = 0; i < selected.size(); ++i) {
                if (i > 0) oss << ",";
                oss << jsonEscapeStr(scene.guids()[scene.toDense(selected[i])].toHex());
            }
            oss << "],\"components\":[";
            for (size_t i = 0; i < parsedComps.size(); ++i) {
                if (i > 0) oss << ",";
                const bool isDigits = !parsedComps[i].empty() && std::all_of(parsedComps[i].begin(), parsedComps[i].end(),
                                                                              [](unsigned char c) { return std::isdigit(c) != 0; });
                if (isDigits) oss << parsedComps[i];
                else oss << jsonEscapeStr(parsedComps[i]);
            }
            oss << "]}";
            return {true, oss.str(), !list.empty() ? list[0] : EntityId::invalid()};
        });

    bus.registerCommand(
        {"scene.inspect", std::string(commandSpec("scene.inspect")->description), {}},
        [&scene, meshes, state](const CommandArgs&) -> CommandResult {
            u64 totalVerts = 0, totalTris = 0, totalMeshes = 0;
            const auto& mats = scene.materials();
            const std::string liveMode = getLiveSelectionMode(state);
            const u8 activeViewIdx = std::min<u8>(scene.savedActiveViewIndex(), 3u);
            ViewportCamera cam = state->activeViewCam;
            u32 vw = state->activeViewW, vh = state->activeViewH;
            if (state->viewport.getActive) state->viewport.getActive(cam, vw, vh);
            const auto record = hash::cameraRecord(scene, state->viewport.mainPerspective ? state->viewport.mainPerspective : &cam);
            const auto camArr = record.values();

            std::ostringstream oss;
            oss.precision(12);
            oss << "{\"count\":" << scene.count()
                << ",\"selected\":" << scene.selectedCount()
                << ",\"materialCount\":" << mats.size()
                << ",\"isolated\":" << (scene.isIsolated() ? "true" : "false")
                << ",\"shadingMode\":" << static_cast<u32>(scene.savedShadingMode())
                << ",\"view\":{\"index\":" << static_cast<u32>(activeViewIdx)
                << ",\"single\":" << (scene.savedSingleView() ? "true" : "false")
                << ",\"shading\":" << jsonEscapeStr(canonicalShadingName(scene.savedViewShading(activeViewIdx)))
                << ",\"shadings\":[" << jsonEscapeStr(canonicalShadingName(scene.savedViewShading(0u))) << ","
                << jsonEscapeStr(canonicalShadingName(scene.savedViewShading(1u))) << ","
                << jsonEscapeStr(canonicalShadingName(scene.savedViewShading(2u))) << ","
                << jsonEscapeStr(canonicalShadingName(scene.savedViewShading(3u))) << "]"
                << ",\"camera\":[";
            oss.precision(std::numeric_limits<f64>::max_digits10);
            for (size_t ci = 0; ci < camArr.size(); ++ci) {
                if (ci > 0) oss << ",";
                oss << (camArr[ci] == 0.0 ? 0.0 : camArr[ci]);
            }
            oss.precision(12);
            oss << "],\"mode\":" << jsonEscapeStr(liveMode)
                << ",\"navigationOwnedByAnimation\":" << (scene.isCameraNavigationOwnedByAnimation(scene.firstEnabledCamera()) ? "true" : "false") << "}"
                << ",\"materials\":[";
            for (size_t i = 0; i < mats.size(); ++i) {
                if (i > 0) oss << ",";
                const auto& m = mats[i];
                oss << "{\"index\":" << i
                    << ",\"uid\":" << jsonEscapeStr(m.uid.toHex())
                    << ",\"name\":" << jsonEscapeStr(m.name)
                    << ",\"h\":" << m.h << ",\"s\":" << m.s << ",\"l\":" << m.l
                    << ",\"emm\":" << m.emm << ",\"rough\":" << m.rough
                    << ",\"metal\":" << m.metal << ",\"opac\":" << m.opac
                    << ",\"bump\":" << m.bump << ",\"ior\":" << m.ior
                    << ",\"sss\":" << m.sss << ",\"sssRadius\":" << m.sssRadius << "}";
            }
            oss << "],\"lights\":[";
            bool firstLight = true;
            std::ostringstream lightingSources;
            auto isLightEnabled = [&](u32 slot) {
                u32 cur = slot;
                u32 guard = 0;
                while (cur < scene.count() && guard++ < 256u) {
                    if ((scene.flags()[cur] & kEntityEnabled) == 0u) return false;
                    const u32 p = scene.parentSlots()[cur];
                    if (p == kInvalidU32 || p >= scene.count()) break;
                    cur = p;
                }
                return true;
            };
            for (u32 i = 0; i < scene.count(); ++i) {
                const EntityId eid = scene.entityIds()[i];
                if (const auto* lp = scene.lightParams(eid)) {
                    if (!firstLight) {
                        oss << ",";
                        lightingSources << ",";
                    }
                    firstLight = false;
                    const Mat4d& wm = scene.worldTransforms()[i];
                    const Vec3d dir = normalize(wm.transformVector({1.0, 0.0, 0.0}));
                    const f64 energy = isLightEnabled(i) ? lp->intensity : 0.0;
                    oss << "{\"hash\":" << jsonEscapeStr(scene.guids()[i].toHex())
                        << ",\"name\":" << jsonEscapeStr(scene.names()[i])
                        << ",\"color\":[" << lp->color.x << "," << lp->color.y << "," << lp->color.z << "]"
                        << ",\"direction\":[" << dir.x << "," << dir.y << "," << dir.z << "]"
                        << ",\"intensity\":" << lp->intensity << "}";
                    lightingSources << "{\"hash\":" << jsonEscapeStr(scene.guids()[i].toHex())
                                    << ",\"energy\":" << energy
                                    << ",\"color\":[" << lp->color.x << "," << lp->color.y << "," << lp->color.z << "]"
                                    << ",\"direction\":[" << dir.x << "," << dir.y << "," << dir.z << "]}";
                }
            }
            oss << "],\"lighting\":{\"revision\":" << scene.lightRevision()
                << ",\"ambient\":[0.035,0.26],\"sources\":[" << lightingSources.str() << "]}"
                << ",\"selection\":" << formatLiveSelectionJson(scene, liveMode, state->selectionScope, state->selectedComponents)
                << ",\"objects\":[";
            const u32 lim = scene.count();
            // Dense slots change on deletion and recreation. Expose authored
            // sibling order through ungroup, Undo and Redo.
            SceneInspection inspection;
            if (!inspection.read(scene, meshes, cam, vh)) return {false, "Invalid inspection hierarchy or bounds"};
            bool firstObject = true;
            for (u32 i : inspection.order) {
                if (!firstObject) oss << ",";
                firstObject = false;
                const EntityId eid = scene.entityIds()[i];
                const u32 mi = scene.meshIndices()[i];
                const std::string hashHex = scene.guids()[i].toHex();
                if (const auto plugin = pluginAuthoring(scene, eid); plugin && !frameValueJson(*plugin)) {
                    return {false, "Plugin authoring metadata contains a non-JSON binary value"};
                }
                const auto* br = scene.booleanEvalReport(eid);
                const bool isEmptyBool = (scene.kinds()[i] == EntityKind::Boolean && br && br->evaluated && br->empty);
                if (!isEmptyBool && meshes && mi < meshes->size() && (*meshes)[mi].indices.size() >= 3u) {
                    totalVerts += (*meshes)[mi].positions.size();
                    totalTris  += (*meshes)[mi].indices.size() / 3u;
                    ++totalMeshes;
                }
                oss << describeEntity(scene, meshes, eid, false, lookupMeshStorageHint(state.get(), hashHex), &inspection);
            }
            oss << "],\"entities\":[";
            for (u32 i = 0; i < lim; ++i) {
                if (i > 0) oss << ",";
                const EntityId eid = scene.entityIds()[i];
                const u32 mi = scene.meshIndices()[i];
                const std::string hashHex = scene.guids()[i].toHex();
                oss << "{\"id\":" << eid.raw
                    << ",\"guid\":" << jsonEscapeStr(hashHex)
                    << ",\"name\":" << jsonEscapeStr(scene.names()[i])
                    << ",\"kind\":" << jsonEscapeStr(entityKindBadge(scene.kinds()[i]));
                if (meshes && mi < meshes->size()) {
                    oss << ",\"vertices\":" << (*meshes)[mi].positions.size()
                        << ",\"triangles\":" << ((*meshes)[mi].indices.size() / 3u);
                }
                oss << "}";
            }
            oss << "],\"stats\":{\"meshes\":" << totalMeshes << ",\"vertices\":" << totalVerts << ",\"triangles\":" << totalTris << "}}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"scene.connect", "Connect specified meshes/splines/groups into one object or bake generator (1 Undo)",
         {{"ids", ArgType::EntityList, true}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const auto& list = *CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            if (list.empty()) return {false, "No entities provided to connect"};
            if (list.size() == 1) {
                const EntityId single = list[0];
                if (!single.isValid() || !scene.isAlive(single)) return {false, "Entity not alive"};
                const u32 ssl = scene.toDense(single);
                if (const auto* ip = scene.instanceParams(single); ip && !ip->externalFile.empty() && meshes) {
                    JobSystem jobs(2);
                    const std::filesystem::path baseDir = state->currentFilePath.empty()
                                                              ? std::filesystem::path{}
                                                              : pathFromUtf8(state->currentFilePath).parent_path();
                    std::vector<EntityId> created;
                    std::string locErr;
                    if (!state->fileMgr.localizeFileInstance(scene, *meshes, jobs, baseDir, single, true, created, &locErr)) {
                        return {false, locErr.empty() ? "Failed to localize FileInstance" : locErr};
                    }
                    return {true, "Localized external FileInstance (" + std::to_string(created.size()) + ")",
                            created.empty() ? EntityId::invalid() : created[0]};
                }
                if (scene.kinds()[ssl] == EntityKind::Group && meshes) {
                    JobSystem jobs(1);
                    scene.evaluateHierarchy(jobs);
                    std::vector<EvaluatedOccurrence> occs;
                    scene.collectEvaluatedOccurrences(occs, false);
                    const Mat4d baseInv = Mat4d::inverseAffine(scene.worldTransforms()[ssl]);
                    std::vector<mesh_edit::ConnectSource> srcs;
                    for (const auto& o : occs) {
                        if ((o.ownerId == single || scene.isAncestorOf(single, o.ownerId)) &&
                            o.meshIndex < meshes->size() && !(*meshes)[o.meshIndex].indices.empty()) {
                            srcs.push_back({&(*meshes)[o.meshIndex], Mat4d::mulAffine(baseInv, o.world), o.materialId});
                        }
                    }
                    if (!srcs.empty()) {
                        CanonicalMesh combined{};
                        if (mesh_edit::connectMeshes(srcs, combined)) {
                            combined.name = scene.names()[ssl] + "_Connected";
                            const u32 newMi = static_cast<u32>(meshes->size());
                            const BoundingSphere4f sph = combined.sphere;
                            meshes->push_back(std::move(combined));
                            const EntityId par = scene.parentOf(single);
                            const EntityId tfPar = scene.transformParentOf(single);
                            const Mat4d localM = tfPar.isValid()
                                ? Mat4d::mulAffine(Mat4d::inverseAffine(scene.worldTransforms()[scene.toDense(tfPar)]), scene.worldTransforms()[ssl])
                                : scene.worldTransforms()[ssl];
                            EntityCreateDesc d{};
                            d.name        = (*meshes)[newMi].name;
                            d.kind        = EntityKind::Mesh;
                            d.parent      = par;
                            d.local       = localM;
                            d.meshIndex   = newMi;
                            d.localSphere = sph;
                            d.materialId  = scene.effectiveMaterialId(single);
                            HistoryEntry he{};
                            he.label = "Connect Group";
                            const EntityId nid = scene.createEntity(d);
                            he.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(nid)});
                            const auto sub = scene.subtreeOf(single);
                            std::unordered_set<u32> subSet;
                            for (EntityId sId : sub) subSet.insert(sId.raw);
                            // Preserve any descendant externally referenced by outside Instances/Targets/Cloners/Physics (C-44 / C21-02a)
                            std::unordered_set<u32> keepExt;
                            for (u32 i = 0; i < scene.count(); ++i) {
                                const EntityId eid = scene.entityIds()[i];
                                if (eid == nid || subSet.contains(eid.raw)) continue;
                                auto markExt = [&](Guid128 rg) {
                                    if (!rg.isValid()) return;
                                    const EntityId re = scene.findByGuid(rg);
                                    if (re.isValid() && subSet.contains(re.raw)) {
                                        for (EntityId ds : scene.subtreeOf(re)) {
                                            if (subSet.contains(ds.raw)) keepExt.insert(ds.raw);
                                        }
                                    }
                                };
                                if (const auto* ip = scene.instanceParams(eid)) markExt(ip->sourceGuid);
                                if (const auto* tp = scene.targetParams(eid))   markExt(tp->targetGuid);
                                if (const auto* cp = scene.clonerParams(eid))   markExt(cp->targetGuid);
                                if (const auto* pt = scene.physicsTag(eid)) {
                                    for (const Guid128& cg : pt->colliderEntityGuids) markExt(cg);
                                }
                            }
                            std::vector<EntityId> toDelete;
                            for (auto it = sub.rbegin(); it != sub.rend(); ++it) {
                                if (!keepExt.contains(it->raw)) toDelete.push_back(*it);
                            }
                            for (EntityId ke : sub) {
                                if (!keepExt.contains(ke.raw) || !scene.isAlive(ke)) continue;
                                const EntityId kePar = scene.parentOf(ke);
                                if (kePar.isValid() && !keepExt.contains(kePar.raw)) {
                                    const u32 ks = scene.toDense(ke);
                                    const Guid128 kG = scene.guids()[ks];
                                    const Guid128 oldPG = scene.guids()[scene.toDense(kePar)];
                                    const Guid128 newPG = par.isValid() ? scene.guids()[scene.toDense(par)] : Guid128{};
                                    const auto beforeLoc = scene.localFrames()[ks];
                                    if (scene.reparentEntity(ke, par, true, false)) {
                                        he.ops.push_back(HistoryReparentOp{kG, oldPG, newPG, beforeLoc, scene.localFrames()[scene.toDense(ke)]});
                                    }
                                }
                            }
                            // Freeze any surviving Target constrained by a deleted entity BEFORE destroying (C-07 / C2-07)
                            TransformDeltaEntry freezeDelta{};
                            if (scene.freezeTargetsForRemovedEntities(toDelete, freezeDelta) && !freezeDelta.items.empty()) {
                                for (const auto& item : freezeDelta.items) scene.setLocalTransform(item.id, item.afterLocal);
                                he.ops.push_back(std::move(freezeDelta));
                            }
                            for (EntityId delId : toDelete) {
                                if (!scene.isAlive(delId)) continue;
                                HistoryEntityDeleteOp delOp{};
                                delOp.snap = scene.snapshotEntity(delId);
                                for (EntityId ch : scene.childrenOf(delId)) {
                                    if (scene.isAlive(ch)) {
                                        delOp.detachedChildren.push_back(scene.guids()[scene.toDense(ch)]);
                                        delOp.detachedChildLocals.push_back(scene.localFrames()[scene.toDense(ch)]);
                                    }
                                }
                                scene.destroyEntity(delId, /*freezeTargetOwner=*/false);
                                he.ops.push_back(std::move(delOp));
                            }
                            scene.commitHistory(std::move(he));
                            scene.selectSingle(nid);
                            return {true, "Connected Group (" + std::to_string(srcs.size()) + " surface(s))", nid};
                        }
                    }
                }
                const auto baked = scene.bakeGeneratorToEntities(single, true);
                if (!baked.empty()) return {true, "Baked generator (" + std::to_string(baked.size()) + ")", baked[0]};
                return {false, "Select >=2 meshes/splines or a generator to connect"};
            }
            if (!meshes) return {false, "Mesh store unavailable"};
            for (EntityId id : list) {
                if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            }
            JobSystem jobs(1);
            scene.evaluateHierarchy(jobs);

            // Check if all selected entities are Spline / ParamSpline -> merge into ONE editable Spline in list[0]'s frame!
            bool allSplines = true;
            for (EntityId id : list) {
                const EntityKind ek = scene.kinds()[scene.toDense(id)];
                if (ek != EntityKind::Spline && ek != EntityKind::ParamSpline) { allSplines = false; break; }
            }
            if (allSplines) {
                const u32 baseSl = scene.toDense(list[0]);
                const Mat4d baseInv = Mat4d::inverseAffine(scene.worldTransforms()[baseSl]);
                SplineNodeData merged{};
                std::vector<EntityId> consumedSplines;
                std::unordered_set<u32> seenS;
                std::unordered_set<std::string> usedVertIds;
                std::unordered_set<std::string> usedSegIds;
                std::unordered_set<std::string> usedSeqIds;
                u32 nextUniqueId = 1u;
                auto allocUniqueId = [&](std::unordered_set<std::string>& used, const char* prefix, std::string id) -> std::string {
                    if (!id.empty() && used.insert(id).second) return id;
                    std::string cand;
                    do {
                        cand = std::string(prefix) + std::to_string(nextUniqueId++);
                    } while (!used.insert(cand).second);
                    return cand;
                };
                for (EntityId id : list) {
                    if (!seenS.insert(id.raw).second) continue;
                    const SplineNodeData* sd = scene.splineData(id);
                    SplineCageData tmpCage{};
                    if (sd && !sd->cage.vertices.empty()) {
                        tmpCage = sd->cage;
                    } else if (const auto* ps = scene.paramSplineDesc(id)) {
                        parametric::generateParamSpline(*ps, tmpCage);
                    }
                    if (tmpCage.vertices.empty()) continue;
                    const Mat4d rel = Mat4d::mulAffine(baseInv, scene.worldTransforms()[scene.toDense(id)]);
                    const u32 vOff = static_cast<u32>(merged.cage.vertices.size());
                    const u32 sOff = static_cast<u32>(merged.cage.segments.size());
                    for (auto v : tmpCage.vertices) {
                        v.id = allocUniqueId(usedVertIds, "v", std::move(v.id));
                        v.pos = rel.transformPoint(v.pos);
                        merged.cage.vertices.push_back(std::move(v));
                    }
                    for (auto seg : tmpCage.segments) {
                        seg.id = allocUniqueId(usedSegIds, "s", std::move(seg.id));
                        seg.a += vOff;
                        seg.b += vOff;
                        seg.ha = rel.transformVector(seg.ha);
                        seg.hb = rel.transformVector(seg.hb);
                        merged.cage.segments.push_back(std::move(seg));
                    }
                    for (auto fh : tmpCage.freeHandles) {
                        fh.vertex += vOff;
                        fh.in = rel.transformVector(fh.in);
                        fh.out = rel.transformVector(fh.out);
                        merged.cage.freeHandles.push_back(std::move(fh));
                    }
                    for (auto seq : tmpCage.sequences) {
                        const std::string oldSeqId = seq.id;
                        seq.id = allocUniqueId(usedSeqIds, "q", std::move(seq.id));
                        if (seq.first != kInvalidU32) seq.first += vOff;
                        for (u32& si : seq.segments) {
                            si += sOff;
                            if (si < merged.cage.segments.size()) merged.cage.segments[si].sequence = seq.id;
                        }
                        if (!oldSeqId.empty()) {
                            for (size_t si = sOff; si < merged.cage.segments.size(); ++si) {
                                if (merged.cage.segments[si].sequence == oldSeqId) {
                                    merged.cage.segments[si].sequence = seq.id;
                                }
                            }
                        }
                        merged.cage.sequences.push_back(std::move(seq));
                    }
                    merged.cage.nextId = std::max(merged.cage.nextId, tmpCage.nextId);
                    consumedSplines.push_back(id);
                }
                if (consumedSplines.size() >= 2 && !merged.cage.vertices.empty()) {
                    merged.cage.nextId = syncSplineNextId(merged.cage);
                    const EntityId par = scene.parentOf(list[0]);
                    const EntityId tfPar = scene.transformParentOf(list[0]);
                    const Mat4d localM = tfPar.isValid()
                        ? Mat4d::mulAffine(Mat4d::inverseAffine(scene.worldTransforms()[scene.toDense(tfPar)]), scene.worldTransforms()[baseSl])
                        : scene.worldTransforms()[baseSl];
                    EntityCreateDesc d{};
                    d.name        = scene.names()[baseSl];
                    d.kind        = EntityKind::Spline;
                    d.parent      = par;
                    d.local       = localM;
                    d.pivot       = scene.pivotFrames()[baseSl];
                    d.splineData  = std::move(merged);
                    d.localSphere = spline_edit::computeCageSphere(d.splineData.cage);
                    d.colorRgba8  = packRgba8(128, 128, 128, 255);
                    std::unordered_set<u32> consumedSplineSet;
                    for (EntityId sid : consumedSplines) consumedSplineSet.insert(sid.raw);
                    std::unordered_set<Guid128, Guid128Hash> externallyRefSplines;
                    for (u32 i = 0; i < scene.count(); ++i) {
                        const EntityId eid = scene.entityIds()[i];
                        if (consumedSplineSet.contains(eid.raw)) continue;
                        if (const auto* ip = scene.instanceParams(eid); ip && ip->sourceGuid.isValid()) externallyRefSplines.insert(ip->sourceGuid);
                        if (const auto* tp = scene.targetParams(eid); tp && tp->targetGuid.isValid()) externallyRefSplines.insert(tp->targetGuid);
                        if (const auto* cp = scene.clonerParams(eid); cp && cp->targetGuid.isValid()) externallyRefSplines.insert(cp->targetGuid);
                        if (const auto* pt = scene.physicsTag(eid)) {
                            for (const auto& cg : pt->colliderEntityGuids) if (cg.isValid()) externallyRefSplines.insert(cg);
                        }
                    }
                    std::vector<EntityId> toDeleteSplines;
                    for (EntityId sid : consumedSplines) {
                        if (!scene.isAlive(sid)) continue;
                        if (externallyRefSplines.contains(scene.guids()[scene.toDense(sid)])) continue;
                        toDeleteSplines.push_back(sid);
                    }
                    auto splineDepth = [&](EntityId eid) -> u32 {
                        u32 dep = 0u;
                        for (EntityId p = scene.parentOf(eid); p.isValid() && dep < scene.count(); p = scene.parentOf(p)) ++dep;
                        return dep;
                    };
                    std::sort(toDeleteSplines.begin(), toDeleteSplines.end(), [&](EntityId a, EntityId b) {
                        return splineDepth(a) > splineDepth(b);
                    });

                    HistoryEntry he{};
                    he.label = "Connect Splines";
                    const EntityId nid = scene.createEntity(d);
                    he.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(nid)});
                    TransformDeltaEntry freezeDelta{};
                    if (scene.freezeTargetsForRemovedEntities(toDeleteSplines, freezeDelta) && !freezeDelta.items.empty()) {
                        for (const auto& item : freezeDelta.items) scene.setLocalTransform(item.id, item.afterLocal);
                        he.ops.push_back(std::move(freezeDelta));
                    }
                    for (EntityId sid : toDeleteSplines) {
                        if (!scene.isAlive(sid)) continue;
                        HistoryEntityDeleteOp delOp{};
                        delOp.snap = scene.snapshotEntity(sid);
                        for (EntityId ch : scene.childrenOf(sid)) {
                            if (scene.isAlive(ch)) {
                                delOp.detachedChildren.push_back(scene.guids()[scene.toDense(ch)]);
                                delOp.detachedChildLocals.push_back(scene.localFrames()[scene.toDense(ch)]);
                            }
                        }
                        scene.destroyEntity(sid, /*freezeTargetOwner=*/false);
                        he.ops.push_back(std::move(delOp));
                    }
                    scene.commitHistory(std::move(he));
                    scene.selectSingle(nid);
                    scene.markCadDirty();
                    return {true, "Connected " + std::to_string(consumedSplines.size()) + " splines", nid};
                }
            }

            const u32 baseSl = scene.toDense(list[0]);
            const Mat4d baseW = scene.placedEntityWorld(list[0], scene.worldTransforms()[baseSl]);
            const Mat4d baseInv = Mat4d::inverseAffine(baseW);
            std::vector<mesh_edit::ConnectSource> srcs;
            std::vector<EntityId> consumedIds;
            std::unordered_set<u32> consumedSet;
            for (EntityId id : list) {
                if (!scene.isAlive(id) || !consumedSet.insert(id.raw).second) continue;
                const u32 sl = scene.toDense(id);
                const u32 mi = scene.meshIndices()[sl];
                if (mi >= meshes->size()) continue;
                const Mat4d srcW = scene.placedEntityWorld(id, scene.worldTransforms()[sl]);
                srcs.push_back({&(*meshes)[mi], Mat4d::mulAffine(baseInv, srcW), scene.effectiveMaterialId(id)});
                consumedIds.push_back(id);
            }
            if (srcs.size() < 2) return {false, "Need at least 2 meshes to connect"};
            const EntityId basePar = scene.parentOf(list[0]);
            const EntityId baseTfPar = scene.transformParentOf(list[0]);
            const Mat4d baseLocal = baseTfPar.isValid()
                ? Mat4d::mulAffine(Mat4d::inverseAffine(scene.worldTransforms()[scene.toDense(baseTfPar)]), baseW)
                : baseW;
            if (!SceneFrame(baseLocal).finite()) return {false, "Connected transform is not finite"};
            CanonicalMesh combined{};
            if (!mesh_edit::connectMeshes(srcs, combined)) return {false, "Connect failed"};
            combined.name = scene.names()[baseSl] + "_Connected";
            const u32 newMi = static_cast<u32>(meshes->size());
            const BoundingSphere4f sph = combined.sphere;
            meshes->push_back(std::move(combined));
            EntityCreateDesc d{};
            d.name = (*meshes)[newMi].name;
            d.kind = EntityKind::Mesh;
            d.parent = basePar;
            d.local = baseLocal;
            d.meshIndex = newMi;
            d.localSphere = sph;
            d.materialId = scene.effectiveMaterialId(list[0]);

            // Determine ordinary independent sources with no external dependants (AGENTS.md Connect contract)
            std::unordered_set<Guid128, Guid128Hash> externallyReferenced;
            for (u32 i = 0; i < scene.count(); ++i) {
                const EntityId eid = scene.entityIds()[i];
                if (consumedSet.contains(eid.raw)) continue;
                const EntityId par = scene.parentOf(eid);
                if (par.isValid() && consumedSet.contains(par.raw)) {
                    externallyReferenced.insert(scene.guids()[scene.toDense(par)]);
                }
                if (const auto* ip = scene.instanceParams(eid); ip && ip->sourceGuid.isValid()) externallyReferenced.insert(ip->sourceGuid);
                if (const auto* tp = scene.targetParams(eid); tp && tp->targetGuid.isValid()) externallyReferenced.insert(tp->targetGuid);
                if (const auto* cp = scene.clonerParams(eid); cp && cp->targetGuid.isValid()) externallyReferenced.insert(cp->targetGuid);
                if (const auto* pt = scene.physicsTag(eid)) {
                    for (const auto& cg : pt->colliderEntityGuids) if (cg.isValid()) externallyReferenced.insert(cg);
                }
            }

            std::vector<EntityId> toDeleteMeshes;
            for (EntityId srcId : consumedIds) {
                if (!scene.isAlive(srcId)) continue;
                const u32 sl = scene.toDense(srcId);
                if (scene.kinds()[sl] != EntityKind::Mesh) continue;
                if (externallyReferenced.contains(scene.guids()[sl])) continue;
                toDeleteMeshes.push_back(srcId);
            }
            // Destroy deepest children BEFORE parents so Undo recreates parents first (C-44 / C21-01)!
            auto meshDepth = [&](EntityId eid) -> u32 {
                u32 dep = 0u;
                for (EntityId p = scene.parentOf(eid); p.isValid() && dep < scene.count(); p = scene.parentOf(p)) ++dep;
                return dep;
            };
            std::sort(toDeleteMeshes.begin(), toDeleteMeshes.end(), [&](EntityId a, EntityId b) {
                return meshDepth(a) > meshDepth(b);
            });

            HistoryEntry he{};
            he.label = "Connect Meshes";
            const EntityId nid = scene.createEntity(d);
            he.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(nid)});
            TransformDeltaEntry freezeDelta{};
            if (scene.freezeTargetsForRemovedEntities(toDeleteMeshes, freezeDelta) && !freezeDelta.items.empty()) {
                for (const auto& item : freezeDelta.items) scene.setLocalTransform(item.id, item.afterLocal);
                he.ops.push_back(std::move(freezeDelta));
            }
            for (EntityId srcId : toDeleteMeshes) {
                if (!scene.isAlive(srcId)) continue;
                HistoryEntityDeleteOp delOp{};
                delOp.snap = scene.snapshotEntity(srcId);
                for (EntityId ch : scene.childrenOf(srcId)) {
                    if (scene.isAlive(ch)) {
                        delOp.detachedChildren.push_back(scene.guids()[scene.toDense(ch)]);
                        delOp.detachedChildLocals.push_back(scene.localFrames()[scene.toDense(ch)]);
                    }
                }
                scene.destroyEntity(srcId, /*freezeTargetOwner=*/false);
                he.ops.push_back(std::move(delOp));
            }
            scene.commitHistory(std::move(he));
            scene.selectSingle(nid);
            return {true, "Connected " + std::to_string(srcs.size()) + " meshes", nid};
        });

    bus.registerCommand(
        {"scene.convert", "Convert generator/parametric object or external FileInstance to editable entities (Make Editable)",
         {{"id", ArgType::EntityId, true}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const u32 slot = scene.toDense(id);
            if (const QuadPatchTag* qt = scene.quadPatchTag(id); qt != nullptr && meshes) {
                const u32 mIdx = scene.meshIndices()[slot];
                if (mIdx < meshes->size()) {
                    const u32 cells  = std::clamp<u32>(qt->cells, 6u, 6000u);
                    const u32 subdiv = (cells <= 200u) ? 6u : (cells <= 800u ? 5u : (cells <= 2500u ? 4u : 3u));
                    const CanonicalMesh& srcMesh = (qt->hasSourceBackup && qt->sourceBackup) ? *qt->sourceBackup : (*meshes)[mIdx];
                    SplineCageData bakedCage{};
                    if (qt->liveCage && qt->appliedCells == cells) {
                        bakedCage = *qt->liveCage;
                    } else {
                        JobSystem jobs(2);
                        cad::QuadSplinePatchParams qp{};
                        qp.targetCells    = cells;
                        qp.creaseAngleDeg = std::clamp(srcMesh.creaseAngleDeg, 5.0f, 175.0f);
                        qp.organicMode    = true;
                        qp.subdiv         = subdiv;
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
            if (scene.kinds()[slot] == EntityKind::Instance) {
                if (const auto* ip = scene.instanceParams(id); ip && !ip->externalFile.empty() && !ip->sourceGuid.isValid()) {
                    if (!meshes) return {false, "Mesh store unavailable for FileInstance localization"};
                    JobSystem jobs(2);
                    const std::filesystem::path baseDir = state->currentFilePath.empty()
                                                              ? std::filesystem::path{}
                                                              : pathFromUtf8(state->currentFilePath).parent_path();
                    std::vector<EntityId> created;
                    std::string err;
                    if (!state->fileMgr.localizeFileInstance(scene, *meshes, jobs, baseDir, id, true, created, &err)) {
                        return {false, err.empty() ? "Failed to localize external FileInstance" : err};
                    }
                    return {true, "Localized " + std::to_string(created.size()) + " entity(s)",
                            created.empty() ? EntityId::invalid() : created[0]};
                }
            }
            // Evaluate hierarchy and CAD generators BEFORE baking so dirty/reloaded/undone
            // nested generators (e.g. Boolean(Unite(...))) have fresh meshes ready (C-142).
            {
                JobSystem jobs(1);
                scene.evaluateHierarchy(jobs);
                if (meshes && scene.hasCadGenerators()) {
                    std::vector<u32> reb;
                    scene.evaluateCadGenerators(*meshes, reb);
                    scene.evaluateHierarchy(jobs);
                }
            }
            const auto baked = scene.bakeGeneratorToEntities(id, true);
            if (baked.empty()) return {false, "Selected entity is not an active generator"};
            CommandResult r{true, "Baked " + std::to_string(baked.size()) + " entity(s)", baked.front()};
            if (r.ok) {
                JobSystem jobs(1);
                scene.evaluateHierarchy(jobs);
                if (meshes && scene.hasCadGenerators()) {
                    std::vector<u32> reb;
                    scene.evaluateCadGenerators(*meshes, reb);
                    scene.evaluateHierarchy(jobs);
                }
                const EntityId eid = (r.affectedEntity.isValid() && scene.isAlive(r.affectedEntity)) ? r.affectedEntity
                                   : (scene.isAlive(id) ? id : EntityId::invalid());
                if (eid.isValid() && scene.isAlive(eid)) {
                    r.affectedEntity = eid;
                    r.message = formatCanonicalEntityJson(scene, meshes, eid, true, nullptr);
                }
            }
            return r;
        });

    bus.registerCommand(
        {"scene.new", "Clear scene to an empty document", {}},
        [&scene, meshes, state](const CommandArgs&) -> CommandResult {
            scene.clear();
            if (meshes) meshes->clear();
            state->clearExportHandles();
            state->currentFilePath.clear();
            state->externalModified = false;
            state->collabDocId    = scene.allocateFreshGuid().toHex();
            state->collabDocEpoch = state->collabDocId;
            state->collabObservedDocGen = scene.documentGeneration();
            state->collabClaims.clear();
            state->collabClaimOrder.clear();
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
            scene.setSavedViewShading(0u, 2u);
            scene.setSavedViewShading(1u, 4u);
            scene.setSavedViewShading(2u, 4u);
            scene.setSavedViewShading(3u, 4u);
            state->viewShadings     = {"solid-isoparms", "isoparms", "isoparms", "isoparms"};
            setLiveSelectionMode(state, "object");
            state->selectionScope   = "objects";
            state->selectedComponents.clear();
            state->meshStorageHints.clear();
            state->fieldCasGeneration = 0;
            state->fieldObservedRevisions.fill(0);
            state->fileMgr.noteRootDocumentEvent({}, "reset", scene);
            return {true, "Created new empty scene"};
        });

    bus.registerCommand(
        {"scene.open", "Open a .hash, .glb, .gltf, .obj, .stl, .ply, .vtk, .3mf, .step, .svg, .dxf file, URL, or base64 payload",
         {{"path", ArgType::String, false}, {"url", ArgType::String, false}, {"base64", ArgType::String, false}, {"name", ArgType::String, false}}},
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
                for (u8 vi = 0; vi < 4u; ++vi)
                    state->viewShadings[vi] = canonicalShadingName(scene.savedViewShading(vi));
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

            JobSystem jobs(2);
            auto& mv = meshes ? *meshes : *(new std::vector<CanonicalMesh>());
            std::unique_ptr<std::vector<CanonicalMesh>> ownedGuard(meshes ? nullptr : &mv);

            auto resetOpenedDocument = [&](const std::string& pathStr, const std::filesystem::path& boundPath, const char* eventKind) {
                if (meshes) scene.setSurfaceClonerMeshes(*meshes);
                state->clearExportHandles();
                state->currentFilePath       = pathStr;
                state->externalModified      = false;
                state->collabDocId           = scene.allocateFreshGuid().toHex();
                state->collabDocEpoch        = state->collabDocId;
                state->collabObservedDocGen  = scene.documentGeneration();
                state->collabClaims.clear();
                state->collabClaimOrder.clear();
                state->fieldCasGeneration      = 0;
                state->fieldObservedReplayRev  = scene.historyReplayRevision();
                state->fieldObservedRevisions.fill(0);
                state->authorAllocations.clear();
                state->authorReservationDocGen = scene.documentGeneration();
                state->fileMgr.setRootScenePath(boundPath);
                state->fileMgr.noteRootDocumentEvent(boundPath, eventKind, scene);
            };

            if (hasB64) {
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
                } else {
                    std::string safeExt;
                    for (char c : ext) {
                        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.') safeExt.push_back(c);
                    }
                    if (safeExt.empty() || safeExt.front() != '.' || safeExt.size() == 1u ||
                        safeExt.find("..") != std::string::npos) {
                        safeExt = ".bin";
                    }
                    std::error_code tmpEc;
                    const auto baseTmp = std::filesystem::temp_directory_path(tmpEc);
                    if (tmpEc) return {false, "Failed to locate temporary directory"};
                    const auto stagingDir = baseTmp / ("frame_open_" + scene.allocateFreshGuid().toHex());
                    if (!std::filesystem::create_directories(stagingDir, tmpEc) || tmpEc) {
                        return {false, "Failed to create isolated staging directory"};
                    }
                    struct TempDirGuard {
                        std::filesystem::path dir;
                        ~TempDirGuard() { std::error_code ec; std::filesystem::remove_all(dir, ec); }
                    } guard{stagingDir};
                    const auto tmpPath = stagingDir / ("import" + safeExt);
                    {
                        std::ofstream ofs(tmpPath, std::ios::binary);
                        if (!ofs.is_open()) return {false, "Failed to stage base64 import"};
                        ofs.write(reinterpret_cast<const char*>(raw.data()), static_cast<std::streamsize>(raw.size()));
                    }
                    io::MeshImportResult ir{};
                    if (ext == ".stl")      ok = io::loadStlFile(tmpPath, scene, mv, jobs, ir, false, 0.001, &err);
                    else if (ext == ".obj") ok = io::loadObjFile(tmpPath, scene, mv, jobs, ir, false, 0.001, &err);
                    else if (ext == ".glb") ok = io::loadGlbFile(tmpPath, scene, mv, jobs, ir, false, &err);
                    else                    ok = io::loadExtraFormatFile(tmpPath, scene, mv, jobs, ir, false, 0.001, &err);
                }
                if (!ok) return {false, err.empty() ? ("Failed to open base64 " + fileName) : err};
                resetOpenedDocument({}, {}, "reset");
                return {true, "Opened " + fileName};
            }

            const std::string p = hasPath ? *pa : *ua;
            if (p.find("#hash=") != std::string::npos || p.find("#scene=") != std::string::npos || p.starts_with("hash=")) {
                hash::HashImportResult ir{};
                if (!hash::importShareUrlToScene(p, scene, mv, jobs, ir)) return {false, "Invalid #hash share URL"};
                restoreView();
                resetOpenedDocument({}, {}, "reset");
                return {true, "Loaded share URL (" + std::to_string(ir.importedEntities) + " entities)"};
            }
            const std::filesystem::path fp = pathFromUtf8(p);
            const std::string ext = toLowerCopy(pathToUtf8(fp.extension()));
            bool ok = false;
            std::string err;
            if (ext == ".hash") {
                hash::HashDocument doc{};
                hash::HashImportResult ir{};
                ok = hash::loadHashFile(fp, doc, &err) && hash::importHashToScene(doc, scene, mv, jobs, ir);
                if (ok) {
                    restoreView();
                }
            } else if (ext == ".stl") {
                io::MeshImportResult ir{};
                ok = io::loadStlFile(fp, scene, mv, jobs, ir, false, 0.001, &err);
            } else if (ext == ".obj") {
                io::MeshImportResult ir{};
                ok = io::loadObjFile(fp, scene, mv, jobs, ir, false, 0.001, &err);
            } else if (ext == ".glb") {
                io::MeshImportResult ir{};
                ok = io::loadGlbFile(fp, scene, mv, jobs, ir, false, &err);
            } else {
                io::MeshImportResult ir{};
                ok = io::loadExtraFormatFile(fp, scene, mv, jobs, ir, false, 0.001, &err);
            }
            if (!ok) return {false, err.empty() ? ("Failed to open " + p) : err};
            if (ext == ".hash") {
                if (meshes) {
                    state->fileMgr.setRootScenePath(fp);
                    std::vector<u32> changedMeshes;
                    state->fileMgr.syncExternalInstances(scene, *meshes, jobs, fp.parent_path(), false, changedMeshes);
                    scene.evaluateHierarchy(jobs);
                }
                resetOpenedDocument(p, fp, "opened");
            } else {
                // Non-HASH imports (STL/OBJ/GLB/STEP/SVG/DXF/etc.) must NEVER bind currentFilePath
                // as a direct .hash save target, otherwise pathless scene.save overwrites the CAD file (C-55)!
                if (meshes) scene.evaluateHierarchy(jobs);
                resetOpenedDocument({}, {}, "reset");
            }
            return {true, "Opened " + p};
        });

    bus.registerCommand(
        {"scene.merge", "Merge an external 3D/CAD/HASH file or URL into the current scene (1 Undo)",
         {{"url", ArgType::String, true}}},
        [&scene, meshes](const CommandArgs& args) -> CommandResult {
            const std::string& p = *CommandBus::getArg<std::string>(args, "url");
            if (p.empty()) return {false, "url must not be empty"};
            JobSystem jobs(2);
            auto& mv = meshes ? *meshes : *(new std::vector<CanonicalMesh>());
            std::unique_ptr<std::vector<CanonicalMesh>> ownedGuard(meshes ? nullptr : &mv);
            const std::filesystem::path fp = pathFromUtf8(p);
            const std::string ext = toLowerCopy(pathToUtf8(fp.extension()));
            bool ok = false;
            std::string err;
            if (ext == ".hash") {
                hash::HashDocument doc{};
                hash::HashImportResult ir{};
                ok = hash::loadHashFile(fp, doc, &err) && hash::mergeHashToScene(doc, scene, mv, jobs, ir, 0.001, true);
            } else if (ext == ".stl") {
                io::MeshImportResult ir{};
                ok = io::loadStlFile(fp, scene, mv, jobs, ir, true, 0.001, &err);
            } else if (ext == ".obj") {
                io::MeshImportResult ir{};
                ok = io::loadObjFile(fp, scene, mv, jobs, ir, true, 0.001, &err);
            } else if (ext == ".glb") {
                io::MeshImportResult ir{};
                ok = io::loadGlbFile(fp, scene, mv, jobs, ir, true, &err);
            } else {
                io::MeshImportResult ir{};
                ok = io::loadExtraFormatFile(fp, scene, mv, jobs, ir, true, 0.001, &err);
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

    auto doSaveHash = [&scene, state, exportHashBytesForIds](
                          const std::string& p,
                          bool createOnly = false,
                          const std::vector<EntityId>* filterIds = nullptr,
                          bool bindPath = true) -> CommandResult {
        if (p.empty()) return {false, "No save path specified"};
        const std::filesystem::path outPath = pathFromUtf8(p);
        const std::string ext = toLowerCopy(pathToUtf8(outPath.extension()));
        if (ext != ".hash") {
            return {false, "Save path must end in .hash"};
        }
        if (createOnly) {
            std::error_code ec;
            if (std::filesystem::exists(outPath, ec)) {
                return {false, "FILE_EXISTS: File already exists and createOnly is true: " + p};
            }
        }
        std::vector<u8> bytes;
        std::string expErr;
        if (!exportHashBytesForIds(filterIds, bytes, expErr)) return {false, expErr};
        std::string ioErr;
        if (!writeBytesToFile(outPath, bytes, createOnly, ioErr)) {
            return {false, ioErr + ": " + p};
        }
        if (bindPath) {
            state->currentFilePath  = p;
            state->externalModified = false;
            state->fileMgr.noteRootDocumentEvent(outPath, "saved", scene);
        }
        return {true, "Saved " + p + " (" + std::to_string(bytes.size()) + " B)"};
    };

    auto checkStrictMaterialsBeforeSave = [&scene, meshes](const CommandArgs& args, std::vector<MaterialDiagnosticWarning>& outWarns) -> bool {
        outWarns = scene.validateMaterials(meshes);
        const bool strict = CommandBus::getArg<bool>(args, "strictMaterials") && *CommandBus::getArg<bool>(args, "strictMaterials");
        return !(strict && !outWarns.empty());
    };
    auto formatMaterialWarningsField = [](const std::vector<MaterialDiagnosticWarning>& warns) -> std::string {
        std::ostringstream os;
        os << ",\"materialWarnings\":[";
        for (size_t i = 0; i < warns.size(); ++i) {
            if (i > 0u) os << ",";
            os << "{\"id\":" << jsonEscapeStr(warns[i].entityHash)
               << ",\"name\":" << jsonEscapeStr(warns[i].entityName)
               << ",\"kind\":" << jsonEscapeStr(warns[i].kind)
               << ",\"surface\":" << jsonEscapeStr(warns[i].surface)
               << ",\"message\":" << jsonEscapeStr(warns[i].message) << "}";
        }
        os << "]";
        return os.str();
    };

    bus.registerCommand(
        {"scene.save", "Save scene to current file path (or provided path). Set strictMaterials:true to reject unresolved material surfaces/masks before saving.",
         {{"path", ArgType::String, false}, {"strictMaterials", ArgType::Bool, false}}},
        [state, doSaveHash, checkStrictMaterialsBeforeSave](const CommandArgs& args) -> CommandResult {
            std::vector<MaterialDiagnosticWarning> warns;
            if (!checkStrictMaterialsBeforeSave(args, warns)) {
                return {false, "MATERIAL_UNRESOLVED: " + std::to_string(warns.size()) + " unresolved material warning(s) — " + warns[0].message};
            }
            const auto* explicitPath = CommandBus::getArg<std::string>(args, "path");
            const std::string p = (explicitPath && !explicitPath->empty()) ? *explicitPath : state->currentFilePath;
            if (p.empty()) return {false, "No active .hash file path; use scene.saveAs with a .hash path"};
            if (!explicitPath || explicitPath->empty()) {
                const std::string ext = toLowerCopy(pathToUtf8(pathFromUtf8(p).extension()));
                if (ext != ".hash") {
                    return {false, "Active file is not a .hash project; use scene.saveAs with a .hash path"};
                }
            }
            return doSaveHash(p, false, nullptr, true);
        });

    bus.registerCommand(
        {"scene.saveAs", "Save scene to a new binary .hash file path or return encoded payload",
         {{"path", ArgType::String, false}, {"name", ArgType::String, false}, {"ids", ArgType::EntityList, false},
          {"includeData", ArgType::Bool, false}, {"download", ArgType::Bool, false}, {"createOnly", ArgType::Bool, false},
          {"strictMaterials", ArgType::Bool, false}}},
        [doSaveHash, exportHashBytesForIds, checkStrictMaterialsBeforeSave, formatMaterialWarningsField](const CommandArgs& args) -> CommandResult {
            std::vector<MaterialDiagnosticWarning> warns;
            if (!checkStrictMaterialsBeforeSave(args, warns)) {
                return {false, "MATERIAL_UNRESOLVED: " + std::to_string(warns.size()) + " unresolved material warning(s) — " + warns[0].message};
            }
            const bool createOnly = CommandBus::getArg<bool>(args, "createOnly") && *CommandBus::getArg<bool>(args, "createOnly");
            const auto* idsArg = CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            const bool hasFilterIds = (idsArg && !idsArg->empty());
            if (const auto* p = CommandBus::getArg<std::string>(args, "path"); p && !p->empty()) {
                return doSaveHash(*p, createOnly, hasFilterIds ? idsArg : nullptr, !hasFilterIds);
            }
            if (createOnly) {
                return {false, "createOnly requires a file path"};
            }
            std::vector<u8> bytes;
            std::string expErr;
            if (!exportHashBytesForIds(hasFilterIds ? idsArg : nullptr, bytes, expErr)) return {false, expErr};
            const bool inc = CommandBus::getArg<bool>(args, "includeData") ? *CommandBus::getArg<bool>(args, "includeData") : false;
            std::ostringstream oss;
            oss << "{\"bytes\":" << bytes.size();
            if (inc) oss << ",\"base64\":" << jsonEscapeStr(hash::encodeBase64(bytes));
            oss << formatMaterialWarningsField(warns) << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"scene.export", "Export scene to format (hash/stl/obj/glb/gltf/ply/vtk/3mf/step/svg/dxf/html/exe), returning transfer handle/data",
         {{"includeData", ArgType::Bool, false}, {"format", ArgType::String, false}, {"ids", ArgType::EntityList, false},
          {"name", ArgType::String, false}, {"transfer", ArgType::Bool, false}, {"download", ArgType::Bool, false},
          {"strictMaterials", ArgType::Bool, false}}},
        [&scene, meshes, state, exportHashBytesForIds, checkStrictMaterialsBeforeSave](const CommandArgs& args) -> CommandResult {
            std::vector<MaterialDiagnosticWarning> warns;
            if (!checkStrictMaterialsBeforeSave(args, warns)) {
                return {false, "MATERIAL_UNRESOLVED: " + std::to_string(warns.size()) + " unresolved material warning(s) — " + warns[0].message};
            }
            std::string fmt = CommandBus::getArg<std::string>(args, "format") ? toLowerCopy(*CommandBus::getArg<std::string>(args, "format")) : "hash";
            if (!fmt.empty() && fmt[0] == '.') fmt.erase(0, 1);
            if (fmt.empty()) fmt = "hash";
            // Ensure any uncached external FileInstances are resolved before export (P14)!
            if (meshes && fmt != "hash") {
                bool hasUnresolved = false;
                for (u32 i = 0; i < scene.count(); ++i) {
                    if (scene.kinds()[i] == EntityKind::Instance && scene.meshIndices()[i] == kInvalidU32) {
                        if (const auto* ip = scene.instanceParams(scene.entityIds()[i]); ip && !ip->externalFile.empty() && !ip->sourceGuid.isValid()) {
                            hasUnresolved = true; break;
                        }
                    }
                }
                if (hasUnresolved) {
                    const bool wasDirty = state->fileMgr.isLocalDirty(scene);
                    JobSystem jobs(2);
                    std::vector<u32> changedMeshes;
                    const std::filesystem::path baseDir = state->currentFilePath.empty()
                                                              ? std::filesystem::path{}
                                                              : pathFromUtf8(state->currentFilePath).parent_path();
                    state->fileMgr.syncExternalInstances(scene, *meshes, jobs, baseDir, false, changedMeshes);
                    scene.evaluateHierarchy(jobs);
                    if (!wasDirty) state->fileMgr.refreshLocalSavedRev(scene);
                }
            }
            const std::span<const CanonicalMesh> ms = meshes ? std::span<const CanonicalMesh>(*meshes) : std::span<const CanonicalMesh>{};
            std::vector<u8> bytes;
            bool ok = false;
            std::string hashErr;
            const auto* idsArg = CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            const bool hasFilterIds = (idsArg && !idsArg->empty());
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
            } else if (fmt == "glb")       ok = io::exportSceneToGlbBytes(*exportScene, ms, bytes);
            else if (fmt == "gltf")        ok = io::exportSceneToGltfJsonBytes(*exportScene, ms, bytes);
            else if (fmt == "ply")         ok = io::exportSceneToPlyBytes(*exportScene, ms, bytes, true, 1000.0);
            else if (fmt == "vtk")         ok = io::exportSceneToVtkBytes(*exportScene, ms, bytes, 1000.0);
            else if (fmt == "3mf")         ok = io::exportSceneTo3mfBytes(*exportScene, ms, bytes, 1000.0);
            else if (fmt == "step" || fmt == "stp") ok = io::exportSceneToStepBytes(*exportScene, ms, bytes, 1000.0);
            else if (fmt == "svg")         ok = io::exportSceneToSvgBytes(*exportScene, ms, bytes, 1000.0);
            else if (fmt == "dxf")         ok = io::exportSceneToDxfBytes(*exportScene, ms, bytes, 1000.0);
            else if (fmt == "html") {
                std::string exportTitle = "Frame Scene";
                if (const auto* reqName = CommandBus::getArg<std::string>(args, "name"); reqName && !reqName->empty()) {
                    exportTitle = *reqName;
                }
                const auto* camPtr = state->perspective();
                const std::filesystem::path baseDir = state->currentFilePath.empty()
                                                          ? std::filesystem::path{}
                                                          : pathFromUtf8(state->currentFilePath).parent_path();
                std::string htmlErr;
                ok = io::exportSceneToHtmlPlayerBytes(*exportScene, ms, bytes, exportTitle, camPtr, baseDir, &htmlErr);
                if (!ok && !htmlErr.empty()) return {false, htmlErr};
            } else if (fmt == "exe") {
                std::string exportTitle = "Frame Scene";
                if (const auto* reqName = CommandBus::getArg<std::string>(args, "name"); reqName && !reqName->empty()) {
                    exportTitle = *reqName;
                }
                const auto* camPtr = state->perspective();
                io::ExePlayerExportOptions exeOpts{};
                exeOpts.title             = exportTitle;
                exeOpts.perspectiveCamera = camPtr;
                if (!state->currentFilePath.empty()) {
                    exeOpts.sceneBaseDir = pathFromUtf8(state->currentFilePath).parent_path();
                }
                std::string exeErr;
                ok = io::exportSceneToExePlayerBytes(*exportScene, ms, bytes, exeOpts, &exeErr);
                if (!ok && !exeErr.empty()) return {false, exeErr};
            }
            else return {false, "Unsupported export format: " + fmt};

            if (!ok) return {false, !hashErr.empty() ? hashErr : ("Export failed for format: " + fmt)};
            const u32 handle = state->nextExportHandle++;
            const auto id = std::to_string(handle);
            const size_t totalBytes = bytes.size();
            const std::string digest = sha256Hex(bytes.data(), bytes.size());
            const bool incData = CommandBus::getArg<bool>(args, "includeData") ? *CommandBus::getArg<bool>(args, "includeData") : false;
            std::string b64;
            if (incData) b64 = hash::encodeBase64(bytes);
            std::ostringstream oss;
            oss << "{\"id\":" << jsonEscapeStr(id)
                << ",\"transfer\":{\"id\":" << jsonEscapeStr(id) << "}"
                << ",\"handle\":" << handle
                << ",\"format\":" << jsonEscapeStr(fmt)
                << ",\"bytes\":" << totalBytes
                << ",\"sha256\":" << jsonEscapeStr(digest);
            if (incData) oss << ",\"base64\":" << jsonEscapeStr(b64);
            oss << "}";
            auto reply = std::move(oss).str();
            if (!state->retainExportHandle(id, std::move(bytes)))
                return {false, "Export handle is still in use"};
            return {true, std::move(reply)};
        });

    bus.registerCommand(
        {"scene.export.read", "Read a base64 chunk from an active export handle",
         {{"id", ArgType::String, true}, {"offset", ArgType::Int, false}, {"length", ArgType::Int, false}}},
        [state, readDouble](const CommandArgs& args) -> CommandResult {
            const std::string& idS = *CommandBus::getArg<std::string>(args, "id");
            auto it = state->exportHandles.find(idS);
            if (it == state->exportHandles.end()) return {false, "Export handle not found"};
            const auto& buf = it->second;
            const i64 offI = static_cast<i64>(std::llround(readDouble(args, "offset", 0.0)));
            const i64 lenI = static_cast<i64>(std::llround(readDouble(args, "length", 65536.0)));
            if (offI < 0 || lenI <= 0 || static_cast<size_t>(offI) > buf.size()) {
                return {false, "Offset exceeds file size or length <= 0"};
            }
            const size_t off = static_cast<size_t>(offI);
            const size_t len = static_cast<size_t>(lenI);
            const size_t cnt = std::min(len, buf.size() - off);
            const size_t nextOff = off + cnt;
            const std::string b64 = hash::encodeBase64(std::span<const u8>(buf.data() + off, cnt));
            std::ostringstream oss;
            oss << "{\"id\":" << jsonEscapeStr(idS)
                << ",\"offset\":" << off
                << ",\"nextOffset\":" << nextOff
                << ",\"bytes\":" << cnt
                << ",\"totalBytes\":" << buf.size()
                << ",\"eof\":" << (nextOff >= buf.size() ? "true" : "false")
                << ",\"base64\":\"" << b64 << "\"}";
            return {true, std::move(oss).str()};
        });

    bus.registerCommand(
        {"scene.export.release", "Release an in-memory export handle",
         {{"id", ArgType::String, true}}},
        [state](const CommandArgs& args) -> CommandResult {
            const std::string& idS = *CommandBus::getArg<std::string>(args, "id");
            const bool existed = state->releaseExportHandle(idS);
            return {true, std::string("{\"released\":") + (existed ? "true" : "false") + "}"};
        });

    bus.registerCommand(
        {"scene.file", "Inspect active scene file path and watcher state", {}},
        [&scene, state](const CommandArgs&) -> CommandResult {
            const std::filesystem::path rp = state->currentFilePath.empty() ? std::filesystem::path{} : pathFromUtf8(state->currentFilePath);
            return {true, state->fileMgr.formatProjectChangesJson(scene, rp, 0u, 50u, std::nullopt)};
        });

    bus.registerCommand(
        {"scene.file.changes", "Report detected external file changes for root document and FileInstances",
         {{"offset", ArgType::Int, false}, {"limit", ArgType::Int, false}, {"cursor", ArgType::Int, false}}},
        [&scene, state, readDouble](const CommandArgs& args) -> CommandResult {
            const u32 offset = static_cast<u32>(std::max<i64>(0, static_cast<i64>(std::llround(readDouble(args, "offset", 0.0)))));
            const u32 limit  = static_cast<u32>(std::clamp<i64>(static_cast<i64>(std::llround(readDouble(args, "limit", 50.0))), 1, 1000));
            std::optional<u64> reqCur;
            if (args.contains("cursor")) {
                reqCur = static_cast<u64>(std::max<i64>(0, static_cast<i64>(std::llround(readDouble(args, "cursor", 0.0)))));
            }
            const std::filesystem::path rp = state->currentFilePath.empty() ? std::filesystem::path{} : pathFromUtf8(state->currentFilePath);
            return {true, state->fileMgr.formatProjectChangesJson(scene, rp, offset, limit, reqCur)};
        });

    bus.registerCommand(
        {"scene.file.wait", "Wait for a saved project or linked-file change after a cursor from scene.file.",
         {{"after", ArgType::Int, true}, {"timeoutMs", ArgType::Int, false}}},
        [&scene, state, readDouble](const CommandArgs& args) -> CommandResult {
            const i64 afterI = static_cast<i64>(std::llround(readDouble(args, "after", 0.0)));
            const i64 tmoI   = static_cast<i64>(std::llround(readDouble(args, "timeoutMs", 30000.0)));
            if (afterI < 0 || tmoI < 0 || tmoI > 60000) return {false, "Invalid after or timeoutMs"};
            const std::filesystem::path rp = state->currentFilePath.empty() ? std::filesystem::path{} : pathFromUtf8(state->currentFilePath);
            return {true, state->fileMgr.waitForProjectChangeJson(scene, rp, static_cast<u64>(afterI), static_cast<u32>(tmoI))};
        });

    bus.registerCommand(
        {"scene.file.reload", "Reload current root file from disk",
         {{"baseVersion", ArgType::String, true}, {"version", ArgType::String, true}}},
        [&bus, &scene, state](const CommandArgs& args) -> CommandResult {
            if (state->currentFilePath.empty()) return {false, "No open file to reload"};
            const std::string& reqBase = *CommandBus::getArg<std::string>(args, "baseVersion");
            const std::string& reqVer  = *CommandBus::getArg<std::string>(args, "version");
            const std::filesystem::path rp = pathFromUtf8(state->currentFilePath);
            state->fileMgr.pollProjectChanges(scene, rp);
            if (reqBase != state->fileMgr.rootBaseSignature()) {
                return {false, "CONFLICT: Stale baseVersion token; reread scene.file before reloading"};
            }
            if (reqVer != state->fileMgr.rootDiskSignature()) {
                return {false, "CONFLICT: Stale version token; reread scene.file.changes before reloading"};
            }
            return bus.dispatch("scene.open", {{"path", state->currentFilePath}});
        });

    bus.registerCommand(
        {"scene.file.request", "Queue a file action request (open|save|saveAs|export)",
         {{"action", ArgType::String, true}, {"name", ArgType::String, false}}},
        [state](const CommandArgs& args) -> CommandResult {
            const std::string& act = *CommandBus::getArg<std::string>(args, "action");
            if (act != "open" && act != "save" && act != "saveAs" && act != "export") {
                return {false, "Invalid file request action (expected open|save|saveAs|export): " + act};
            }
            state->requestedFilePath = CommandBus::getArg<std::string>(args, "name") ? *CommandBus::getArg<std::string>(args, "name") : act;
            state->pendingFileReq    = true;
            return {true, "{\"action\":" + jsonEscapeStr(act) + ",\"pending\":true}"};
        });

    bus.registerCommand(
        {"scene.file.cancel", "Cancel any pending file request", {}},
        [state](const CommandArgs&) -> CommandResult {
            state->pendingFileReq = false;
            state->requestedFilePath.clear();
            return {true, "Cancelled file request"};
        });

    bus.registerCommand(
        {"scene.file.sync", "Synchronize current document with disk",
         {{"verify", ArgType::Bool, false}}},
        [&bus, &scene, meshes, state](const CommandArgs&) -> CommandResult {
            if (state->currentFilePath.empty()) {
                if (meshes) {
                    JobSystem jobs(2);
                    std::vector<u32> changedMeshes;
                    state->fileMgr.syncExternalInstances(scene, *meshes, jobs, {}, true, changedMeshes);
                    scene.evaluateHierarchy(jobs);
                }
                return {true, "No file bound; synced external instances"};
            }
            const std::filesystem::path rp = pathFromUtf8(state->currentFilePath);
            state->fileMgr.pollProjectChanges(scene, rp);
            const bool localDirtyBeforeSync = state->fileMgr.isLocalDirty(scene);
            if (meshes) {
                JobSystem jobs(2);
                std::vector<u32> changedMeshes;
                state->fileMgr.setRootScenePath(rp);
                state->fileMgr.syncExternalInstances(scene, *meshes, jobs, rp.parent_path(), true, changedMeshes);
                scene.evaluateHierarchy(jobs);
                state->fileMgr.clearModifiedPartsAfterSync(scene, rp);
                if (!localDirtyBeforeSync) state->fileMgr.refreshLocalSavedRev(scene);
            }
            if (state->fileMgr.isRootExternalDirty() || state->externalModified) {
                if (localDirtyBeforeSync) {
                    return {false, "CONFLICT: External disk modification detected while local changes exist; reload or saveAs"};
                }
                return bus.dispatch("scene.open", {{"path", state->currentFilePath}});
            }
            if (localDirtyBeforeSync) {
                return bus.dispatch("scene.save", {{"path", state->currentFilePath}});
            }
            return {true, "Synchronized " + state->currentFilePath};
        });

    bus.registerCommand(
        {"scene.host.connect", "Connect to a local Frame host or collaboration session",
         {{"url", ArgType::String, true}, {"token", ArgType::String, true}}},
        [state](const CommandArgs& args) -> CommandResult {
            state->hostConnected   = true;
            state->hostEndpoint    = *CommandBus::getArg<std::string>(args, "url");
            state->collabSessionId = *CommandBus::getArg<std::string>(args, "token");
            ++state->collabRevision;
            return {true, "{\"connected\":true,\"url\":" + jsonEscapeStr(state->hostEndpoint) + "}"};
        });

    bus.registerCommand(
        {"scene.host.disconnect", "Disconnect from local Frame host / collaboration session", {}},
        [state](const CommandArgs&) -> CommandResult {
            state->hostConnected = false;
            return {true, "{\"connected\":false}"};
        });

    bus.registerCommand(
        {"scene.share", "Encode current scene to a #scene=v1. gzip+base64url share link", {}},
        [&scene, meshes](const CommandArgs&) -> CommandResult {
            const std::span<const CanonicalMesh> ms = meshes ? std::span<const CanonicalMesh>(*meshes) : std::span<const CanonicalMesh>{};
            std::string shareUrl;
            if (!hash::encodeSceneToShareUrl(scene, ms, shareUrl, nullptr, "https://frame.app/")) return {false, "Failed to encode share URL"};
            return {true, "{\"url\":" + jsonEscapeStr(shareUrl) + ",\"length\":" + std::to_string(shareUrl.size()) + "}"};
        });

    registerEditing(bus, scene, meshes, state);
    registerMaterialsAndPhysics(bus, scene, meshes, state);
    registerAnimationAndUv(bus, scene, meshes, state);
    registerViewAndDiagnostics(bus, scene, meshes, state);
    registerCollaborationAndData(bus, scene, meshes, state);
}

} // namespace frame::editor

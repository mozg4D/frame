#include "frame_ai_internal.hpp"
#include "editor/selection_tools.hpp"
#include "editor/spline_ops_edit.hpp"
#include "editor/mesh_ops_edit.hpp"
#include "geometry/mesh_incidence.hpp"
#include "geometry/spline_bevel.hpp"
#include "geometry/spline_outline_cage.hpp"

#include <cstring>
#include <numeric>

namespace frame::editor::ai_detail {
namespace {

// The GPU consumes millimetres. The four columns are packed once in their
// destination scalar types and viewed directly by the upload adapter.
CommandResult uploadGeometry(HostEffectContext& fx, u32 slot, hash::FrameValue params,
                             std::span<const f64> positions, std::span<const f64> indices,
                             std::span<const i32> faces = {}, std::span<const f32> uv = {}) {
    const u64 count = static_cast<u64>(positions.size()) + indices.size() + faces.size() + uv.size();
    if (count > UINT32_MAX / sizeof(f32)) return {false, "Upload byte length is not representable", {}, "INVALID_ARGUMENT"};
    std::vector<u8> blob(static_cast<size_t>(count) * sizeof(f32));
    auto* dst = blob.data();
    const auto append = [&](auto value) { std::memcpy(dst, &value, sizeof(value)); dst += sizeof(value); };
    for (auto v : positions) append(static_cast<f32>(v));
    for (auto i : indices) append(static_cast<u32>(i));
    if (!faces.empty()) { std::memcpy(dst, faces.data(), faces.size_bytes()); dst += faces.size_bytes(); }
    if (!uv.empty()) std::memcpy(dst, uv.data(), uv.size_bytes());
    fx.queueRequest(slot, std::move(params), std::move(blob));
    return CommandResult::suspendForHostEffects();
}

bool canonicalMeshMetricsFinite(const CanonicalMesh& cm) {
    if (!std::isfinite(cm.sphere.x) || !std::isfinite(cm.sphere.y) ||
        !std::isfinite(cm.sphere.z) || !std::isfinite(cm.sphere.r)) return false;
    if (!std::isfinite(cm.bounds.min.x) || !std::isfinite(cm.bounds.min.y) || !std::isfinite(cm.bounds.min.z) ||
        !std::isfinite(cm.bounds.max.x) || !std::isfinite(cm.bounds.max.y) || !std::isfinite(cm.bounds.max.z)) return false;
    for (const auto& p : cm.positions) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
    }
    for (const auto& n : cm.normals) {
        if (!std::isfinite(n.x) || !std::isfinite(n.y) || !std::isfinite(n.z)) return false;
    }
    return true;
}

spline_ops::ElemMode splineElementMode(std::string_view mode) {
    if (mode == "vertex") return spline_ops::ElemMode::Vertex;
    if (mode == "edge") return spline_ops::ElemMode::Edge;
    if (mode == "polygon") return spline_ops::ElemMode::Polygon;
    return spline_ops::ElemMode::Object;
}

// Resolve only requested names, borrowing the argument strings. Numeric slots
// and duplicates keep the caller's order in the public tangent reply.
bool splineRows(const CommandArgs& args, const char* field, const auto& items, char prefix,
                std::vector<u32>& rows, std::vector<std::string>* ids = nullptr) {
    if (!args.contains(field)) return true;
    const ValueArgument argument(args, field);
    const auto& list = argument.value();
    if (list.kind != FrameValue::Kind::Array) return false;
    std::unordered_map<std::string_view, u32> names;
    rows.reserve(list.arrayVal.size());
    for (const auto& entry : list.arrayVal) {
        i64 index = -1;
        if (exactIndex(entry, index)) {
            if (index < 0 || static_cast<size_t>(index) >= items.size()) return false;
            rows.push_back(static_cast<u32>(index));
        } else if (entry.kind == FrameValue::Kind::String && !entry.strVal.empty()) {
            names.emplace(entry.strVal, kInvalidU32);
            rows.push_back(kInvalidU32);
        } else return false;
    }
    size_t left = names.size();
    for (u32 i = 0; left && i < items.size(); ++i) {
        const auto& key = items[i].id;
        auto it = key.empty() ? names.find(prefix + std::to_string(i)) : names.find(key);
        if (it == names.end() || it->second != kInvalidU32) continue;
        it->second = i;
        --left;
    }
    if (left) return false;
    if (ids) ids->reserve(rows.size());
    for (size_t i = 0; i < rows.size(); ++i) {
        if (rows[i] == kInvalidU32) rows[i] = names.at(list.arrayVal[i].strVal);
        if (ids) {
            const auto& key = items[rows[i]].id;
            ids->push_back(key.empty() ? prefix + std::to_string(rows[i]) : key);
        }
    }
    return true;
}

HistoryCustomOp splineSelectionHistory(SceneStore& scene, const std::shared_ptr<FrameAiSessionState>& state,
                                       CompSelSnap before, CompSelSnap after) {
    const auto restore = makeRestoreCompSel(scene, state);
    const auto bytes = [](const CompSelSnap& s) {
        u64 size = sizeof(s) + s.owners.capacity() * sizeof(Guid128) +
            s.components.capacity() * sizeof(std::string) + s.mode.capacity() + 1;
        for (const auto& key : s.components) size += key.capacity() + 1;
        return size;
    };
    HistoryCustomOp op{};
    op.approxBytes += bytes(before) + bytes(after);
    op.sceneUndoFn = [restore, snap = std::move(before)](SceneStore& self) { restore(self, snap); };
    op.sceneRedoFn = [restore, snap = std::move(after)](SceneStore& self) { restore(self, snap); };
    return op;
}

// Both object commands measure the same occurrences and delegate all coordinate
// pose, scale-floor, delta, Symmetry conjugation and descendant preflight math
// to the shared portable C++23 editor::transform module.
struct ObjectTransform {
    SceneStore& scene;
    const std::vector<CanonicalMesh>* meshes;
    std::span<const EntityId> roots;
    bool worldSpace;
    u32 leadSl;
    bool symActive = false;
    bool poseOk = true;
    Mat4d symOccMm = Mat4d::identity();
    editor::transform::CoordPose pose{};
    Mat4d basis = Mat4d::identity(); // in metres (translation-aligned to selection frame for cancellation-free bounds)
    TransformDeltaEntry entry;

    ObjectTransform(SceneStore& store, const std::vector<CanonicalMesh>* geometry,
                    std::span<const EntityId> targets, bool world, bool allowSymmetry = true)
        : scene(store), meshes(geometry), roots(targets), worldSpace(world), leadSl(store.toDense(targets.front())) {
        using namespace editor::transform;
        CoordPoseRequest req{};
        req.leadWorld = scene.worldFrames()[leadSl].packedMm();
        req.leadPivot = scene.pivotFrames()[leadSl].packedMm();
        req.flags = kPoseSingleRoot | (worldSpace ? kPoseWorldSpace : 0u);
        if (roots.size() == 1u) {
            const auto& sym = scene.activeSymmetryOccurrence();
            if (allowSymmetry && sym.active && sym.sourceId == roots.front()) {
                symActive = true;
                symOccMm = sym.sourceToOcc;
                symOccMm.m[12] *= 1000.0; symOccMm.m[13] *= 1000.0; symOccMm.m[14] *= 1000.0;
                req.occurrence = symOccMm.packedAffine();
                req.flags |= kPoseHasOccurrence;
            }
        }
        const u32 parent = scene.parentSlots()[leadSl];
        if (!worldSpace && parent != kInvalidU32 && scene.kinds()[parent] != EntityKind::Cloner) {
            req.refWorld = scene.worldFrames()[parent].packedMm();
            req.flags |= kPoseHasRefWorld;
        }
        poseOk = (computeCoordPose(req, pose) == Status::Ok);
        basis = measurementBasis(leadFrame());
    }

    Mat4d leadFrame() const {
        const Mat4d f = Mat4d::mulAffine(scene.worldTransforms()[leadSl], scene.localPivots()[leadSl]);
        return symActive ? Mat4d::mulAffine(scene.activeSymmetryOccurrence().sourceToOcc, f) : f;
    }

    Mat4d measurementBasis(const Mat4d& frame) const {
        return worldSpace ? Mat4d::identity() : Mat4d::rigidFrame(frame);
    }

    Vec3d measureSizeMm(const Mat4d& measBasis, f64* outRestMaxMm = nullptr, f64* outWorldSpanMm = nullptr) const {
        const auto geometry = meshes ? std::span<const CanonicalMesh>(*meshes) : std::span<const CanonicalMesh>{};
        Vec3d lo, hi;
        if (scene.measureObjectBounds(roots, geometry, Mat4d::inverseAffine(measBasis),
                                      symActive ? &scene.activeSymmetryOccurrence().sourceToOcc : nullptr,
                                      lo, hi, outRestMaxMm, outWorldSpanMm)) {
            if (outRestMaxMm) *outRestMaxMm *= 1000.;
            if (outWorldSpanMm) *outWorldSpanMm *= 1000.;
            return (hi - lo) * 1000.;
        }
        const Vec3d fallbackMm = leadFrame().columnLengths() * 1000.0;
        if (outRestMaxMm) *outRestMaxMm = 0.0;
        if (outWorldSpanMm) *outWorldSpanMm = std::max({0.0, fallbackMm.x, fallbackMm.y, fallbackMm.z});
        return fallbackMm;
    }

    static const char* statusError(editor::transform::Status st) {
        using editor::transform::Status;
        switch (st) {
        case Status::BelowMinimumScale: return "Size is below minimum for non-flat dimension";
        case Status::ZeroThickness:     return "Cannot scale a zero-thickness dimension";
        case Status::PivotEditScale:    return "Cannot scale size while Pivot Edit is active";
        case Status::SingularFrame:     return "Transform is not invertible";
        case Status::Overflow:          return "Transform overflows finite range";
        case Status::Cycle:             return "Transform hierarchy cycle";
        default:                        return "Invalid transform";
        }
    }

    const char* stageWorldDelta(const editor::transform::WorldDelta& wd, bool editPivot) {
        using namespace editor::transform;
        std::vector<EntityId> rowIds;
        std::unordered_map<u32, u32> slotToRow;
        auto ensureRow = [&](EntityId eid) -> u32 {
            const u32 sl = scene.toDense(eid);
            auto [it, inserted] = slotToRow.try_emplace(sl, static_cast<u32>(rowIds.size()));
            if (inserted) rowIds.push_back(eid);
            return it->second;
        };
        std::vector<u32> rootRows;
        rootRows.reserve(roots.size());
        for (EntityId rid : roots) {
            const u32 rIdx = ensureRow(rid);
            rootRows.push_back(rIdx);
            const u32 sl = scene.toDense(rid);
            const u32 pSl = scene.parentSlots()[sl];
            if (pSl != kInvalidU32 && scene.kinds()[pSl] != EntityKind::Cloner) {
                ensureRow(scene.entityIds()[pSl]);
            }
            if (!editPivot) {
                std::vector<EntityId> stack;
                for (EntityId ch : scene.childrenOf(rid)) stack.push_back(ch);
                while (!stack.empty()) {
                    const EntityId cur = stack.back();
                    stack.pop_back();
                    if (!scene.isAlive(cur)) continue;
                    const u32 cSl = scene.toDense(cur);
                    const u32 cpSl = scene.parentSlots()[cSl];
                    if (cpSl == kInvalidU32 || scene.kinds()[cpSl] == EntityKind::Cloner) continue;
                    ensureRow(cur);
                    if (scene.kinds()[cSl] != EntityKind::Cloner) {
                        for (EntityId ch : scene.childrenOf(cur)) stack.push_back(ch);
                    }
                }
            }
        }

        std::vector<ObjectDeltaRow> rows(rowIds.size());
        for (size_t i = 0; i < rowIds.size(); ++i) {
            const u32 sl = scene.toDense(rowIds[i]);
            const u32 pSl = scene.parentSlots()[sl];
            u32 txParent = kInvalidU32;
            if (pSl != kInvalidU32 && scene.kinds()[pSl] != EntityKind::Cloner) {
                if (auto it = slotToRow.find(pSl); it != slotToRow.end()) txParent = it->second;
            }
            rows[i].txParent = txParent;
            rows[i].local    = scene.localFrames()[sl].packedMm();
            rows[i].pivot    = scene.pivotFrames()[sl].packedMm();
            rows[i].world    = scene.worldFrames()[sl].packedMm();
        }
        for (u32 rIdx : rootRows) rows[rIdx].flags |= kRootTarget;

        ObjectDeltaHeader hdr{};
        hdr.delta = wd;
        hdr.flags = (editPivot ? kObjDeltaEditPivot : 0u) |
                    (symActive ? kObjDeltaHasOccurrence : 0u) |
                    (wd.stretchKind != kStretchNone ? kObjDeltaCheckInvert : 0u);
        if (symActive) hdr.occurrence = symOccMm.packedAffine();

        const Status st = planObjectDelta(rows, hdr);
        if (st == Status::Unchanged) return nullptr;
        if (st != Status::Ok) return statusError(st);

        entry.items.reserve(rootRows.size());
        for (u32 rIdx : rootRows) {
            if (!(rows[rIdx].flags & kRootChanged)) continue;
            const EntityId id = rowIds[rIdx];
            const u32 sl = scene.toDense(id);
            const auto& before = scene.localFrames()[sl];
            const auto& beforePiv = scene.pivotFrames()[sl];
            if (editPivot) {
                const auto afterPiv = beforePiv.updatedMm(rows[rIdx].pivot);
                entry.items.push_back({id, before, before, beforePiv, afterPiv, true, scene.guids()[sl]});
            } else {
                const auto after = before.updatedMm(rows[rIdx].local);
                entry.items.push_back({id, before, after, beforePiv, beforePiv, false, scene.guids()[sl]});
            }
        }
        return nullptr;
    }

    CommandResult commit(JobSystem& jobs) {
        for (const auto& row : entry.items) {
            if (row.affectsPivot) scene.setLocalPivot(row.id, row.afterPivot);
            else scene.setLocalTransform(row.id, row.afterLocal);
        }
        if (!entry.items.empty()) scene.commitTransformDelta(std::move(entry));
        scene.evaluateHierarchy(jobs);

        ObjectTransform after(scene, meshes, roots, worldSpace, symActive);
        const Vec3d outPos = after.pose.positionMm;
        const Vec3d outRot = after.pose.rotationDeg;
        const Vec3d outSz  = after.measureSizeMm(after.basis);
        return CommandResult::fields({{"position", reply::xyz(outPos)}, {"rotation", reply::xyz(outRot)},
            {"size", reply::xyz(outSz)}}, roots[0]);
    }
};

std::span<const u8> hostReplySplineBytes(const HostEffectReply& rep) noexcept {
    if (rep.data.kind == FrameValue::Kind::Object) {
        if (const auto* cage = rep.data.findKey("cage");
            cage && cage->kind == FrameValue::Kind::TypedBytes && cage->typedVal.arrayKind == 0u &&
            !cage->typedVal.bytes.empty()) {
            return cage->typedVal.bytes;
        }
    }
    if (!rep.blob.empty()) return rep.blob;
    return {};
}

bool readHostU32Strict(const FrameValue& v, u32& out) noexcept {
    i64 iv = -1;
    if (!exactIndex(v, iv) || iv < 0 || static_cast<u64>(iv) > static_cast<u64>(std::numeric_limits<u32>::max())) {
        return false;
    }
    out = static_cast<u32>(iv);
    return true;
}

bool readHostStringArrayStrict(const FrameValue* v, std::vector<std::string>& out) {
    out.clear();
    if (!v || v->kind == FrameValue::Kind::Null || v->kind == FrameValue::Kind::Undefined) return true;
    if (v->kind != FrameValue::Kind::Array) return false;
    out.reserve(v->arrayVal.size());
    for (const auto& el : v->arrayVal) {
        if (el.kind != FrameValue::Kind::String) return false;
        out.push_back(el.strVal);
    }
    return true;
}

bool parseHostVec3Finite(const FrameValue& v, Vec3d& out) noexcept {
    if (v.kind != FrameValue::Kind::Array || v.arrayVal.size() != 3u) return false;
    for (size_t i = 0; i < 3u; ++i) {
        if (v.arrayVal[i].kind != FrameValue::Kind::Double || !std::isfinite(v.arrayVal[i].dblVal)) return false;
    }
    out = {v.arrayVal[0].dblVal, v.arrayVal[1].dblVal, v.arrayVal[2].dblVal};
    return true;
}

void bindSplineReplyImpl(CommandResult& result, std::string_view name,
                         std::shared_ptr<const SplineCageData> cage, bool editable,
                         bool inMetres, bool includeV4CellsWhenNonEditable) {
    const auto vertex = [cage](size_t i) {
        if (i < cage->vertices.size() && !cage->vertices[i].id.empty()) return cage->vertices[i].id;
        return "v" + std::to_string(i);
    };
    const auto edge = [cage](size_t i) {
        if (i < cage->segments.size() && !cage->segments[i].id.empty()) return cage->segments[i].id;
        return "e" + std::to_string(i);
    };
    using namespace reply;
    auto data = record({{"vertices", object()}, {"segments", object()}, {"sequences", array()},
        {"version", cage->version}, {"next", cage->nextId},
        {"approximation", record({{"angle", cage->approxAngle}})}, {"freeHandles", object()}});
    const bool includeCells = (editable || includeV4CellsWhenNonEditable) && cage->version == 4;
    if (includeCells) field(data, "sourceCells", array());
    const auto& body = field(result.value->root, name, std::move(data));
    const auto coords = [inMetres](Vec3d v) { return xyz(inMetres ? splineMillimetres(v) : v); };
    result.value->view(body, "vertices", cage->vertices.size(), [=](size_t i, Value& row) {
        row = coords(cage->vertices[i].pos);
    }, vertex);
    result.value->view(body, "segments", cage->segments.size(), [=](size_t i, Value& row) {
        const auto& s = cage->segments[i];
        row = record({{"id", edge(i)}, {"a", vertex(s.a)}, {"b", vertex(s.b)}, {"sequence", s.sequence},
            {"ha", coords(s.ha)}, {"hb", coords(s.hb)}});
        if (s.hasSoft) field(row, "soft", s.soft);
        if (s.approxAngle) field(row, "approximation", record({{"angle", *s.approxAngle}}));
        if (s.hasBoundary) field(row, "boundary", s.boundary);
    }, edge);
    result.value->view(body, "sequences", cage->sequences.size(), [=](size_t i, Value& row) {
        const auto& seq = cage->sequences[i];
        Value first;
        if (seq.first < cage->vertices.size()) assign(first, vertex(seq.first));
        auto ids = array(seq.segments.size());
        for (const auto si : seq.segments) item(ids, edge(si));
        row = record({{"id", seq.id.empty() ? "s" + std::to_string(i) : seq.id},
            {"closed", seq.closed}, {"first", std::move(first)}, {"segments", std::move(ids)}});
    });
    result.value->view(body, "freeHandles", cage->freeHandles.size(), [=](size_t i, Value& row) {
        const auto& h = cage->freeHandles[i];
        row = record({{"in", coords(h.in)}, {"out", coords(h.out)}});
    }, [=](size_t i) { return vertex(cage->freeHandles[i].vertex); });
    if (includeCells) result.value->view(body, "sourceCells", cage->sourceCells.size(), [=](size_t i, Value& row) {
        const auto& loops = cage->sourceCells[i].loops;
        auto out = array(loops.size());
        for (const auto& loop : loops) {
            auto& chain = item(out, array(loop.size()));
            for (const auto& ref : loop)
                item(chain, record({{"edge", edge(ref.edge)}, {"reversed", ref.reversed}}));
        }
        row = record({{"loops", std::move(out)}});
    });
}

bool parseWebSplineReplaceCage(const FrameValue& root, SplineCageData& cage, std::string& err) {
    cage = SplineCageData{};
    if (root.kind != FrameValue::Kind::Object) {
        err = "Expected vertices, segments and sequences";
        return false;
    }
    const FrameValue* vertsJ = root.findKey("vertices");
    const FrameValue* segsJ  = root.findKey("segments");
    const FrameValue* seqsJ  = root.findKey("sequences");
    if (!vertsJ || vertsJ->kind != FrameValue::Kind::Object ||
        !segsJ || segsJ->kind != FrameValue::Kind::Object ||
        !seqsJ || seqsJ->kind != FrameValue::Kind::Array) {
        err = "Expected vertices, segments and sequences";
        return false;
    }

    const FrameValue* nextJ = root.findKey("next");
    if (!nextJ || !readHostU32Strict(*nextJ, cage.nextId)) {
        err = "Invalid spline cage";
        return false;
    }

    auto readApproxAngle = [](const FrameValue& approx, f64& outAngle) -> bool {
        if (approx.kind != FrameValue::Kind::Object) return false;
        const auto* angle = approx.findKey("angle");
        if (!angle || angle->kind != FrameValue::Kind::Double ||
            !std::isfinite(angle->dblVal) || angle->dblVal <= 0.0) {
            return false;
        }
        outAngle = angle->dblVal;
        return true;
    };
    const FrameValue* approxJ = root.findKey("approximation");
    if (!approxJ || !readApproxAngle(*approxJ, cage.approxAngle)) {
        err = "Invalid spline cage";
        return false;
    }

    const FrameValue* cellsJ = root.findKey("sourceCells");
    const bool hasCellsField = cellsJ && cellsJ->kind != FrameValue::Kind::Null &&
                               cellsJ->kind != FrameValue::Kind::Undefined;
    if (hasCellsField) {
        if (cellsJ->kind != FrameValue::Kind::Array) {
            err = "Invalid authored surface boundary";
            return false;
        }
        cage.version = 4;
    } else if (const FrameValue* verJ = root.findKey("version");
               verJ && verJ->kind != FrameValue::Kind::Null && verJ->kind != FrameValue::Kind::Undefined) {
        i64 vn = -1;
        if (!exactIndex(*verJ, vn) || vn < 1 || vn > std::numeric_limits<u16>::max()) {
            err = "Invalid spline version";
            return false;
        }
        cage.version = static_cast<u16>(vn);
    } else {
        cage.version = 2;
    }

    std::unordered_map<std::string_view, u32> vById;
    vById.reserve(vertsJ->objectVal.size() * 2u + 1u);
    cage.vertices.reserve(vertsJ->objectVal.size());
    for (const auto& [vk, vv] : vertsJ->objectVal) {
        Vec3d p{};
        if (!parseHostVec3Finite(vv, p)) {
            err = "Invalid spline vector";
            return false;
        }
        if (vk.empty() || !vById.emplace(vk, static_cast<u32>(cage.vertices.size())).second) {
            err = "Duplicate or empty spline vertex ID: " + vk;
            return false;
        }
        cage.vertices.push_back({vk, p});
    }

    if (const FrameValue* freeJ = root.findKey("freeHandles");
        freeJ && freeJ->kind != FrameValue::Kind::Null && freeJ->kind != FrameValue::Kind::Undefined) {
        if (freeJ->kind != FrameValue::Kind::Object) {
            err = "Invalid spline free handle";
            return false;
        }
        std::unordered_set<u32> seenFh;
        seenFh.reserve(freeJ->objectVal.size() * 2u + 1u);
        cage.freeHandles.reserve(freeJ->objectVal.size());
        for (const auto& [vk, fv] : freeJ->objectVal) {
            const auto it = vById.find(vk);
            if (it == vById.end() || !seenFh.insert(it->second).second || fv.kind != FrameValue::Kind::Object) {
                err = "Invalid spline free handle";
                return false;
            }
            const auto* inJ  = fv.findKey("in");
            const auto* outJ = fv.findKey("out");
            SplineFreeHandle fh{it->second};
            if (!inJ || !outJ || !parseHostVec3Finite(*inJ, fh.in) || !parseHostVec3Finite(*outJ, fh.out)) {
                err = "Invalid spline free handle";
                return false;
            }
            cage.freeHandles.push_back(fh);
        }
    }

    std::unordered_map<std::string_view, u32> sById;
    sById.reserve(segsJ->objectVal.size() * 2u + 1u);
    cage.segments.reserve(segsJ->objectVal.size());
    for (const auto& [sk, sv] : segsJ->objectVal) {
        if (sv.kind != FrameValue::Kind::Object) {
            err = "Invalid spline segment";
            return false;
        }
        const FrameValue* aJ = sv.findKey("a");
        const FrameValue* bJ = sv.findKey("b");
        if (!aJ || aJ->kind != FrameValue::Kind::String || !bJ || bJ->kind != FrameValue::Kind::String) {
            err = "Invalid spline segment";
            return false;
        }
        const auto itA = vById.find(aJ->strVal);
        const auto itB = vById.find(bJ->strVal);
        if (itA == vById.end() || itB == vById.end() || itA->second == itB->second) {
            err = "Invalid spline segment";
            return false;
        }
        SplineSegment seg{};
        seg.id = sk;
        seg.a  = itA->second;
        seg.b  = itB->second;
        const FrameValue* haJ = sv.findKey("ha");
        const FrameValue* hbJ = sv.findKey("hb");
        if (!haJ || !parseHostVec3Finite(*haJ, seg.ha) || !hbJ || !parseHostVec3Finite(*hbJ, seg.hb)) {
            err = "Invalid spline vector";
            return false;
        }
        if (const FrameValue* seqJ = sv.findKey("sequence");
            seqJ && seqJ->kind != FrameValue::Kind::Null && seqJ->kind != FrameValue::Kind::Undefined) {
            if (seqJ->kind != FrameValue::Kind::String) {
                err = "Invalid spline segment sequence";
                return false;
            }
            seg.sequence = seqJ->strVal;
        }
        if (const FrameValue* softJ = sv.findKey("soft");
            softJ && softJ->kind != FrameValue::Kind::Undefined) {
            if (softJ->kind != FrameValue::Kind::Bool) {
                err = "Invalid spline segment softness";
                return false;
            }
            seg.hasSoft = true;
            seg.soft    = softJ->boolVal;
        }
        if (const FrameValue* segApproxJ = sv.findKey("approximation");
            segApproxJ && segApproxJ->kind != FrameValue::Kind::Null && segApproxJ->kind != FrameValue::Kind::Undefined) {
            f64 segAngle = 0.0;
            if (!readApproxAngle(*segApproxJ, segAngle)) {
                err = "Invalid spline approximation";
                return false;
            }
            seg.approxAngle = segAngle;
        }
        if (const FrameValue* bdJ = sv.findKey("boundary");
            bdJ && bdJ->kind != FrameValue::Kind::Undefined) {
            if (bdJ->kind != FrameValue::Kind::Bool) {
                err = "Invalid spline segment boundary";
                return false;
            }
            seg.hasBoundary = true;
            seg.boundary    = bdJ->boolVal;
        }
        if (sk.empty() || !sById.emplace(sk, static_cast<u32>(cage.segments.size())).second) {
            err = "Duplicate or empty spline segment ID: " + sk;
            return false;
        }
        cage.segments.push_back(std::move(seg));
    }

    cage.sequences.reserve(seqsJ->arrayVal.size());
    for (const auto& sqJ : seqsJ->arrayVal) {
        if (sqJ.kind != FrameValue::Kind::Object) {
            err = "Invalid spline sequence";
            return false;
        }
        SplineSequence seq{};
        if (const FrameValue* idJ = sqJ.findKey("id");
            idJ && idJ->kind != FrameValue::Kind::Null && idJ->kind != FrameValue::Kind::Undefined) {
            if (idJ->kind != FrameValue::Kind::String) {
                err = "Invalid spline sequence";
                return false;
            }
            seq.id = idJ->strVal;
        }
        if (const FrameValue* clJ = sqJ.findKey("closed");
            clJ && clJ->kind != FrameValue::Kind::Null && clJ->kind != FrameValue::Kind::Undefined) {
            if (clJ->kind != FrameValue::Kind::Bool) {
                err = "Invalid spline sequence";
                return false;
            }
            seq.closed = clJ->boolVal;
        }
        if (const FrameValue* fiJ = sqJ.findKey("first");
            fiJ && fiJ->kind != FrameValue::Kind::Null && fiJ->kind != FrameValue::Kind::Undefined) {
            if (fiJ->kind != FrameValue::Kind::String) {
                err = "Invalid spline index";
                return false;
            }
            const auto itF = vById.find(fiJ->strVal);
            if (itF == vById.end()) {
                err = "Invalid spline index";
                return false;
            }
            seq.first = itF->second;
        }
        if (const FrameValue* ssJ = sqJ.findKey("segments");
            ssJ && ssJ->kind != FrameValue::Kind::Null && ssJ->kind != FrameValue::Kind::Undefined) {
            if (ssJ->kind != FrameValue::Kind::Array) {
                err = "Invalid spline sequence";
                return false;
            }
            seq.segments.reserve(ssJ->arrayVal.size());
            for (const auto& sIdJ : ssJ->arrayVal) {
                if (sIdJ.kind != FrameValue::Kind::String) {
                    err = "Invalid spline sequence";
                    return false;
                }
                const auto itS = sById.find(sIdJ.strVal);
                seq.segments.push_back(itS != sById.end() ? itS->second : kInvalidU32);
            }
        }
        cage.sequences.push_back(std::move(seq));
    }

    if (hasCellsField && !cellsJ->arrayVal.empty()) {
        // Pack the shared SLP1 v4 cell section and decode through frame::readSplineCells
        // so both v4 loop objects and v3 legacy vertex-rim arrays match frame_wasm_spline_shape_v1.
        std::vector<u8> cellBytes;
        std::vector<u32> vertexCells;
        auto pushU32 = [&](u32 val) {
            const size_t at = cellBytes.size();
            cellBytes.resize(at + 4u);
            std::memcpy(cellBytes.data() + at, &val, 4u);
        };
        pushU32(static_cast<u32>(cellsJ->arrayVal.size()));
        for (size_t ci = 0; ci < cellsJ->arrayVal.size(); ++ci) {
            const auto& cellJ = cellsJ->arrayVal[ci];
            if (cellJ.kind == FrameValue::Kind::Array) {
                vertexCells.push_back(static_cast<u32>(ci));
                pushU32(1u);
                pushU32(static_cast<u32>(cellJ.arrayVal.size()));
                for (const auto& vEl : cellJ.arrayVal) {
                    if (vEl.kind != FrameValue::Kind::String) {
                        err = "Invalid authored surface boundary";
                        return false;
                    }
                    const auto itV = vById.find(vEl.strVal);
                    if (itV == vById.end()) {
                        err = "Invalid authored surface boundary";
                        return false;
                    }
                    pushU32(itV->second);
                    cellBytes.push_back(0u);
                }
            } else if (cellJ.kind == FrameValue::Kind::Object) {
                const auto* loopsJ = cellJ.findKey("loops");
                if (!loopsJ || loopsJ->kind != FrameValue::Kind::Array) {
                    err = "Invalid spline cell loops";
                    return false;
                }
                pushU32(static_cast<u32>(loopsJ->arrayVal.size()));
                for (const auto& loopJ : loopsJ->arrayVal) {
                    if (loopJ.kind != FrameValue::Kind::Array) {
                        err = "Invalid authored surface boundary";
                        return false;
                    }
                    pushU32(static_cast<u32>(loopJ.arrayVal.size()));
                    for (const auto& refJ : loopJ.arrayVal) {
                        if (refJ.kind != FrameValue::Kind::Object) {
                            err = "Invalid authored surface boundary";
                            return false;
                        }
                        const auto* edgeJ = refJ.findKey("edge");
                        const auto* revJ  = refJ.findKey("reversed");
                        if (!edgeJ || edgeJ->kind != FrameValue::Kind::String ||
                            (revJ && revJ->kind != FrameValue::Kind::Undefined && revJ->kind != FrameValue::Kind::Bool)) {
                            err = "Invalid authored surface boundary";
                            return false;
                        }
                        const auto itE = sById.find(edgeJ->strVal);
                        if (itE == sById.end()) {
                            err = "Invalid authored surface boundary";
                            return false;
                        }
                        pushU32(itE->second);
                        cellBytes.push_back((revJ && revJ->kind == FrameValue::Kind::Bool && revJ->boolVal) ? 1u : 0u);
                    }
                }
            } else {
                err = "Invalid spline cell loops";
                return false;
            }
        }
        size_t used = 0u;
        if (!frame::readSplineCells(cellBytes, cage, used, vertexCells) || used != cellBytes.size()) {
            err = "Invalid authored surface boundary";
            return false;
        }
    }

    return true;
}

reply::Value buildWebOutlineReport(const spline_outline_cage::OutlineApplyResult& res) {
    if (!res.hasReport) return reply::Value{};
    if (res.report.is3D) {
        return reply::record({
            {"backend", res.report.backend},
            {"inputCurves", res.report.inputCurves},
            {"outputCurves", res.report.outputCurves},
            {"offsetCurves", res.report.offsetCurves},
            {"joinCurves", res.report.joinCurves},
            {"maxFitError", res.report.maxFitError},
            {"milliseconds", res.report.milliseconds}
        });
    }
    const auto& st2 = res.report.stats2D;
    auto out = reply::record({
        {"disjointGroups", static_cast<f64>(st2.disjointGroups)},
        {"inputEdges", static_cast<f64>(st2.inputEdges)},
        {"pairTests", static_cast<f64>(st2.pairTests)},
        {"crossings", static_cast<f64>(st2.crossings)},
        {"fitCompactions", st2.fitCompactions},
        {"fitRefinements", st2.fitRefinements},
        {"inwardHandleShrinks", st2.inwardHandleShrinks},
        {"sourceMergeTolerance", st2.sourceMergeTolerance},
        {"backend", st2.backend},
        {"inputCurves", st2.inputCurves},
        {"outputCurves", st2.outputCurves},
        {"outputContours", st2.outputContours},
        {"fitTolerance", st2.fitTolerance},
        {"sampleTolerance", st2.sampleTolerance},
        {"milliseconds", st2.milliseconds}
    });
    if (!st2.fixedCubicMethod.empty()) {
        reply::field(out, "fixedCubicMethod", st2.fixedCubicMethod);
        reply::field(out, "fixedCubicRefined", st2.fixedCubicRefined);
        reply::field(out, "fixedCubicSnapped", st2.fixedCubicSnapped);
        reply::field(out, "fixedCubicProbeError", st2.fixedCubicProbeError);
        reply::field(out, "fixedCubicRejectedContours", st2.fixedCubicRejectedContours);
    }
    return out;
}

} // namespace

void bindSplineReply(CommandResult& result, std::string_view name,
                     std::shared_ptr<const SplineCageData> cage, bool editable) {
    bindSplineReplyImpl(result, name, std::move(cage), editable, true, false);
}

void registerEditing(CommandBus& bus, SceneStore& scene, std::vector<CanonicalMesh>* meshes,
    const std::shared_ptr<FrameAiSessionState>& state) {
    auto resolveEditableSpline = makeResolveEditableSpline(scene);
    auto readDouble = makeReadDouble();
    auto captureCompSel = makeCaptureCompSel(scene, state);
    auto commitMeshUndo = makeCommitMeshUndo(scene, meshes, state);

    // =========================================================================
    // 3. Edit, Selection & Transform (canonical Web schemas!)
    // =========================================================================
    bus.registerCommand(Operation::History,
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const auto& act = *CommandBus::getArg<std::string>(args, "action");
            if (act == "inspect" || act == "status") {
                return CommandResult::fields({{"undoDepth", scene.undoDepth()}, {"redoDepth", scene.redoDepth()},
                    {"historyBytes", scene.historyBytes()}, {"lastUndo", scene.lastUndoLabel()}, {"lastRedo", scene.lastRedoLabel()}});
            }
            if (act != "undo" && act != "redo" && act != "clear") {
                return {false, "Invalid edit.history action: " + act};
            }
            if (!meshes && state->effects) {
                return suspendForHostEffect(*state, reply::record({{"action", act}}));
            }
            if (act == "undo" || act == "redo") {
                const bool back = act == "undo";
                const bool pending = (back ? scene.undoDepth() : scene.redoDepth()) != 0;
                const bool changed = back ? scene.undo() : scene.redo();
                if (pending && !changed)
                    return {false, "Cannot replay this history entry", {}, "HISTORY_CONFLICT"};
                if (changed) {
                    // SceneStore already evaluated animation at the current playhead.
                    JobSystem jobs(1);
                    scene.evaluateHierarchy(jobs);
                    if (meshes) scene.publishCad(*meshes);
                }
                // A shortcut must not serialize a large object selection.
                const auto mode = getLiveSelectionMode(state);
                // A viewport-authored inverse already restored its selection.
                // Consume it before any stale command state can overwrite it.
                if (changed && !pullLiveComponentSelection(scene, state)) syncLiveComponentSelection(scene, state);
                if (mode == "object") return {true, {}};
                return CommandResult::data(liveSelectionValue(scene, mode, state->selectionScope, state->selectedComponents, changed));
            }
            scene.clearHistory();
            return CommandResult::fields({{"undoDepth", scene.undoDepth()}, {"redoDepth", scene.redoDepth()},
                {"historyBytes", scene.historyBytes()}, {"lastUndo", scene.lastUndoLabel()}, {"lastRedo", scene.lastRedoLabel()}});
        });

    bus.registerCommand(Operation::SelectionInvert,
        [&scene, meshes, state, resolveEditableSpline](const CommandArgs&) -> CommandResult {
            if (!meshes && state->effects) {
                auto* fx = state->effects;
                const u32 querySlot = fx->nextRequestSlot();
                auto* queryRep = fx->replyFor(querySlot);
                if (!queryRep) {
                    fx->queueRequest(querySlot, reply::record({{"phase", "query"}}));
                    return CommandResult::suspendForHostEffects();
                }
                if (!queryRep->ok) return finishHostReply(*queryRep);
                const u32 applySlot = fx->nextRequestSlot();
                if (auto* applyRep = fx->replyFor(applySlot)) {
                    return finishHostReply(*applyRep);
                }
                if (queryRep->data.kind != FrameValue::Kind::Object) {
                    return {false, "Invalid selection.invert query reply", {}, "COMMAND_FAILED"};
                }
                const std::string liveMode = queryRep->data.getString("mode");
                comp_sel::Mode modeEnum = comp_sel::Mode::Object;
                const bool validCompMode = comp_sel::parseMode(liveMode, modeEnum) && modeEnum != comp_sel::Mode::Object;
                if (!validCompMode) {
                    if (auto* selObj = queryRep->data.findKeyMut("selection"); selObj && selObj->isObject()) {
                        return CommandResult::data(std::move(*selObj));
                    }
                    return CommandResult::data(liveSelectionValue(scene, liveMode, state->selectionScope, state->selectedComponents));
                }

                const bool hasMeshes = queryRep->data.getBool("hasMeshes", false);
                auto invertedSplines = reply::array();
                if (const auto* splinesVal = queryRep->data.findKey("splines");
                    splinesVal && splinesVal->kind != FrameValue::Kind::Null && splinesVal->kind != FrameValue::Kind::Undefined) {
                    if (splinesVal->kind != FrameValue::Kind::Array) {
                        return {false, "Invalid selection.invert splines payload", {}, "COMMAND_FAILED"};
                    }
                    invertedSplines.arrayVal.reserve(splinesVal->arrayVal.size());
                    for (const auto& entry : splinesVal->arrayVal) {
                        if (entry.kind != FrameValue::Kind::Object) {
                            return {false, "Invalid selection.invert spline entry", {}, "COMMAND_FAILED"};
                        }
                        const std::string targetId = entry.getString("id");
                        if (targetId.empty()) {
                            return {false, "Invalid selection.invert spline owner", {}, "COMMAND_FAILED"};
                        }
                        std::vector<std::string> allKeys, selKeys;
                        if (!readHostStringArrayStrict(entry.findKey("all"), allKeys) ||
                            !readHostStringArrayStrict(entry.findKey("selected"), selKeys)) {
                            return {false, "Invalid selection.invert component keys", {}, "COMMAND_FAILED"};
                        }
                        std::unordered_map<std::string_view, u32> keyToIdx;
                        keyToIdx.reserve(allKeys.size() * 2u + 1u);
                        for (u32 i = 0; i < static_cast<u32>(allKeys.size()); ++i) {
                            keyToIdx.emplace(allKeys[i], i);
                        }
                        std::vector<u32> curIdx, invIdx;
                        curIdx.reserve(selKeys.size());
                        for (const auto& tok : selKeys) {
                            if (const auto it = keyToIdx.find(tok); it != keyToIdx.end()) {
                                curIdx.push_back(it->second);
                            }
                        }
                        if (!comp_sel::invertMeshSelection(modeEnum, static_cast<u32>(allKeys.size()), curIdx, invIdx)) {
                            return {false, "Out of memory inverting selection", {}, "OUT_OF_MEMORY"};
                        }
                        auto compArr = reply::array(invIdx.size());
                        for (u32 idx : invIdx) reply::item(compArr, allKeys[idx]);
                        reply::item(invertedSplines, reply::record({
                            {"id", targetId},
                            {"components", std::move(compArr)}
                        }));
                    }
                }

                if (invertedSplines.arrayVal.empty() && !hasMeshes) {
                    if (auto* selObj = queryRep->data.findKeyMut("selection"); selObj && selObj->isObject()) {
                        return CommandResult::data(std::move(*selObj));
                    }
                    return CommandResult::data(liveSelectionValue(scene, liveMode, state->selectionScope, state->selectedComponents));
                }

                fx->queueRequest(applySlot, reply::record({
                    {"phase", "apply"},
                    {"mode", liveMode},
                    {"splines", std::move(invertedSplines)},
                    {"invertMeshes", hasMeshes}
                }));
                return CommandResult::suspendForHostEffects();
            }
            pullLiveComponentSelection(scene, state);
            const std::string liveMode = getLiveSelectionMode(state);
            comp_sel::Mode modeEnum = comp_sel::Mode::Object;
            if (!comp_sel::parseMode(liveMode, modeEnum) || modeEnum == comp_sel::Mode::Object) {
                return CommandResult::data(liveSelectionValue(scene, liveMode, state->selectionScope, state->selectedComponents));
            }
            const EntityId selId = scene.selectedEntity();
            if (selId.isValid() && scene.isAlive(selId)) {
                const u32 sl = scene.toDense(selId);
                const EntityKind ek = scene.kinds()[sl];
                const auto [splineEid, sd] = resolveEditableSpline(selId);
                (void)splineEid;
                if (sd != nullptr && (ek == EntityKind::Spline || ek == EntityKind::SplinePatch)) {
                    BuiltSplineTopo bt;
                    if (BuiltSplineTopo::build(sd->cage, modeEnum == comp_sel::Mode::Polygon, bt)) {
                        std::vector<u32> currentIdx;
                        currentIdx.reserve(state->selectedComponents.size());
                        if (modeEnum == comp_sel::Mode::Vertex) {
                            std::unordered_map<std::string_view, u32> vMap;
                            vMap.reserve(bt.vIds.size());
                            for (u32 i = 0; i < static_cast<u32>(bt.vIds.size()); ++i) vMap.emplace(bt.vIds[i], i);
                            for (const auto& tok : state->selectedComponents) {
                                if (auto it = vMap.find(tok); it != vMap.end()) currentIdx.push_back(it->second);
                            }
                        } else if (modeEnum == comp_sel::Mode::Edge) {
                            std::unordered_map<std::string_view, u32> sMap;
                            sMap.reserve(bt.sIds.size());
                            for (u32 i = 0; i < static_cast<u32>(bt.sIds.size()); ++i) sMap.emplace(bt.sIds[i], i);
                            for (const auto& tok : state->selectedComponents) {
                                if (auto it = sMap.find(tok); it != sMap.end()) currentIdx.push_back(it->second);
                            }
                        } else if (modeEnum == comp_sel::Mode::Polygon) {
                            for (const auto& tok : state->selectedComponents) {
                                const auto pt = comp_sel::parseSplineToken(tok, comp_sel::Mode::Polygon);
                                if (pt.kind == comp_sel::SplineTokenKind::Cell && pt.cellIdx < bt.cellCount) {
                                    currentIdx.push_back(pt.cellIdx);
                                }
                            }
                        }
                        std::vector<u32> invIdx;
                        if (comp_sel::invertSplineSelection(modeEnum, bt.view(), currentIdx, invIdx)) {
                            std::vector<std::string> inv;
                            inv.reserve(invIdx.size());
                            for (u32 idx : invIdx) {
                                if (modeEnum == comp_sel::Mode::Vertex) inv.push_back(bt.ownedVIds[idx]);
                                else if (modeEnum == comp_sel::Mode::Edge) inv.push_back(bt.ownedSIds[idx]);
                                else inv.push_back("cell:" + std::to_string(idx));
                            }
                            state->selectedComponents = std::move(inv);
                            state->selectionScope = "components";
                            syncLiveComponentSelection(scene, state);
                        }
                    }
                    return CommandResult::data(liveSelectionValue(scene, liveMode, state->selectionScope, state->selectedComponents), selId);
                }
                const u32 mi = scene.meshIndices()[sl];
                if (ek == EntityKind::Mesh && !meshes) {
                    HostMeshMeta meta{};
                    if (scene.resolveMeshMeta(mi, meta)) {
                        if (modeEnum == comp_sel::Mode::Vertex || modeEnum == comp_sel::Mode::Polygon) {
                            const u32 total = (modeEnum == comp_sel::Mode::Vertex) ? meta.vertexCount : meta.triCount;
                            std::vector<u32> curIdx, invIdx;
                            for (const auto& tok : state->selectedComponents) {
                                u32 idx = 0;
                                if (comp_sel::parseStrictU32(tok, idx) && idx < total) curIdx.push_back(idx);
                            }
                            comp_sel::invertMeshSelection(modeEnum, total, curIdx, invIdx);
                            std::vector<std::string> inv;
                            inv.reserve(invIdx.size());
                            for (u32 idx : invIdx) inv.push_back(std::to_string(idx));
                            state->selectedComponents = std::move(inv);
                            state->selectionScope = "components";
                            syncLiveComponentSelection(scene, state);
                            return CommandResult::data(liveSelectionValue(scene, liveMode, state->selectionScope, state->selectedComponents), selId);
                        }
                    }
                }
                if (ek == EntityKind::Mesh && meshes && mi < meshes->size()) {
                    const auto& cm = (*meshes)[mi];
                    const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
                    std::vector<u32> curIdx, invIdx;
                    std::vector<std::string> inv;
                    if (modeEnum == comp_sel::Mode::Vertex) {
                        const u32 nv = topo.logicalVertexCount();
                        for (const auto& tok : state->selectedComponents) {
                            u32 v = 0;
                            if (comp_sel::parseStrictU32(tok, v) && v < nv) curIdx.push_back(v);
                        }
                        comp_sel::invertMeshSelection(modeEnum, nv, curIdx, invIdx);
                        inv.reserve(invIdx.size());
                        for (u32 v : invIdx) inv.push_back(std::to_string(v));
                    } else if (modeEnum == comp_sel::Mode::Edge) {
                        const u32 nv = topo.logicalVertexCount();
                        const u32 ne = static_cast<u32>(topo.uniqueEdges.size());
                        std::unordered_map<mesh_edit::EdgeKey, u32, mesh_edit::EdgeKeyHash> edgeMap;
                        edgeMap.reserve(ne);
                        for (u32 ei = 0; ei < ne; ++ei) edgeMap.emplace(topo.uniqueEdges[ei], ei);
                        for (const auto& tok : state->selectedComponents) {
                            comp_sel::EdgePair ep{};
                            if (comp_sel::parseMeshEdgeKey(tok, nv, ep)) {
                                const auto ekKey = mesh_edit::EdgeKey::make(ep.a, ep.b);
                                if (const auto it = edgeMap.find(ekKey); it != edgeMap.end()) {
                                    curIdx.push_back(it->second);
                                }
                            }
                        }
                        comp_sel::invertMeshSelection(modeEnum, ne, curIdx, invIdx);
                        inv.reserve(invIdx.size());
                        for (u32 ei : invIdx) {
                            const auto ekKey = topo.uniqueEdges[ei];
                            inv.push_back(std::to_string(ekKey.a) + ":" + std::to_string(ekKey.b));
                        }
                    } else if (modeEnum == comp_sel::Mode::Polygon) {
                        const u32 tc = static_cast<u32>(cm.indices.size() / 3u);
                        for (const auto& tok : state->selectedComponents) {
                            u32 f = 0;
                            if (comp_sel::parseStrictU32(tok, f) && f < tc) curIdx.push_back(f);
                        }
                        comp_sel::invertMeshSelection(modeEnum, tc, curIdx, invIdx);
                        inv.reserve(invIdx.size());
                        for (u32 f : invIdx) inv.push_back(std::to_string(f));
                    }
                    state->selectedComponents = std::move(inv);
                    state->selectionScope = "components";
                    syncLiveComponentSelection(scene, state);
                    return CommandResult::data(liveSelectionValue(scene, liveMode, state->selectionScope, state->selectedComponents), selId);
                }
            }
            return CommandResult::data(liveSelectionValue(scene, liveMode, state->selectionScope, state->selectedComponents));
        });

    bus.registerCommand(Operation::SelectionLoop,
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Select a mesh entity"};
            const u32 sl = scene.toDense(id);
            const u32 mi = scene.meshIndices()[sl];
            if (!meshes) {
                HostMeshMeta meta{};
                if (!scene.resolveMeshMeta(mi, meta)) return {false, "Entity has no polygon mesh"};
                const std::string& edgeStr = *CommandBus::getArg<std::string>(args, "edge");
                comp_sel::EdgePair parsed{};
                if (!comp_sel::parseMeshEdgeKey(edgeStr, meta.vertexCount, parsed)) {
                    return {false, std::string(comp_sel::statusMessage(comp_sel::Status::InvalidEdgeKey))};
                }
                if (state->effects) {
                    return suspendForHostEffect(*state, reply::record({
                        {"id", scene.guids()[sl].toHex()},
                        {"edge", edgeStr}
                    }));
                }
                return {false, "Select a mesh entity"};
            }
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            const auto topo = mesh_edit::LogicalMeshTopology::build((*meshes)[mi]);
            if (topo.uniqueEdges.empty()) return {false, "Mesh has no edges"};
            const std::string& edgeStr = *CommandBus::getArg<std::string>(args, "edge");
            comp_sel::EdgePair parsed{};
            if (!comp_sel::parseMeshEdgeKey(edgeStr, topo.logicalVertexCount(), parsed)) {
                return {false, std::string(comp_sel::statusMessage(comp_sel::Status::InvalidEdgeKey))};
            }
            const mesh_edit::EdgeKey seed = mesh_edit::EdgeKey::make(parsed.a, parsed.b);
            if (std::find(topo.uniqueEdges.begin(), topo.uniqueEdges.end(), seed) == topo.uniqueEdges.end()) {
                return {false, "Edge not found in mesh"};
            }
            mesh_edit::web_poly::LoopOrBoundaryOutput loopOut{};
            std::string loopErr;
            if (!mesh_edit::selectEdgeLoopDetailed((*meshes)[mi], topo, seed, loopOut, &loopErr)) {
                return {false, loopErr.empty() ? "Edge loop selection empty" : loopErr};
            }
            if (!loopOut.found || loopOut.vertices.size() < 2u) return {false, "Edge loop selection empty"};
            std::vector<std::string> edgeTokens;
            edgeTokens.reserve(loopOut.vertices.size());
            for (size_t i = 1; i < loopOut.vertices.size(); ++i) {
                const u32 a = loopOut.vertices[i - 1u], b = loopOut.vertices[i];
                edgeTokens.push_back(std::to_string(std::min(a, b)) + ":" + std::to_string(std::max(a, b)));
            }
            if (loopOut.closed && loopOut.vertices.size() >= 3u) {
                const u32 a = loopOut.vertices.back(), b = loopOut.vertices.front();
                edgeTokens.push_back(std::to_string(std::min(a, b)) + ":" + std::to_string(std::max(a, b)));
            }
            scene.selectSingle(id);
            if (getLiveSelectionMode(state) == "vertex") {
                state->selectedComponents.clear();
                state->selectedComponents.reserve(loopOut.vertices.size());
                for (u32 v : loopOut.vertices) state->selectedComponents.push_back(std::to_string(v));
                state->selectionScope = "components";
            } else {
                setLiveSelectionMode(state, "edge");
                state->selectedComponents = edgeTokens;
                state->selectionScope = "components";
            }
            syncLiveComponentSelection(scene, state);
            return CommandResult::fields({{"vertices", reply::list(loopOut.vertices)}, {"edges", reply::list(edgeTokens)},
                {"closed", loopOut.closed}, {"loopEdges", edgeTokens.size()}}, id);
        });

    bus.registerCommand(Operation::SelectionPick,
        [&scene, meshes, state, readDouble, resolveEditableSpline](const CommandArgs& args) -> CommandResult {
            const f64 x = readDouble(args, "x", 0.0);
            const f64 y = readDouble(args, "y", 0.0);
            if (!std::isfinite(x) || !std::isfinite(y)) return {false, "x and y must be finite"};
            const bool connected = CommandBus::getArg<bool>(args, "connected") && *CommandBus::getArg<bool>(args, "connected");
            std::string opStr = "replace";
            if (const auto* o = CommandBus::getArg<std::string>(args, "operation"); o && !o->empty()) {
                opStr = *o;
            }
            comp_sel::SetOp opEnum = comp_sel::SetOp::Replace;
            if (!comp_sel::parseSetOp(opStr, opEnum))
                return {false, std::string(comp_sel::statusMessage(comp_sel::Status::InvalidOp)), {}, "INVALID_ARGUMENT"};
            if (!meshes && state->effects) {
                bool hasView = false;
                i64 viewIdx = 0;
                if (const auto* vp = CommandBus::getArg<i64>(args, "view")) {
                    hasView = true;
                    viewIdx = *vp;
                } else if (const auto* vu = CommandBus::getArg<u32>(args, "view")) {
                    hasView = true;
                    viewIdx = static_cast<i64>(*vu);
                } else if (args.contains("view")) {
                    return {false, "Unknown view instance", {}, "INVALID_ARGUMENT"};
                }
                if (hasView && viewIdx < 0) {
                    return {false, "Unknown view instance", {}, "INVALID_ARGUMENT"};
                }
                const char* opName = opEnum == comp_sel::SetOp::Add ? "add"
                                   : opEnum == comp_sel::SetOp::Toggle ? "toggle"
                                   : "replace";
                return requestHost(*state, [&] {
                    auto params = reply::record({
                        {"phase", "apply"},
                        {"x", x},
                        {"y", y},
                        {"operation", opName},
                        {"connected", connected},
                    });
                    if (hasView) reply::field(params, "view", viewIdx);
                    return params;
                });
            }
            const auto componentPick = [&](EntityId owner, std::vector<std::string> picked) {
                pullLiveComponentSelection(scene, state);
                const bool hit = owner.isValid();
                const auto count = picked.size();
                std::vector<std::string_view> views;
                views.reserve(picked.size());
                for (const auto& s : picked) views.emplace_back(s);
                comp_sel::mergeOrderedStrings(state->selectedComponents, views, opEnum);
                reply::Value id;
                if (hit) {
                    state->selectionScope = "components";
                    reply::assign(id, scene.guids()[scene.toDense(owner)].toHex());
                }
                syncLiveComponentSelection(scene, state);
                auto result = CommandResult::fields({{"hit", hit}, {"id", std::move(id)}}, owner);
                if (connected) reply::field(result.value->root, "connected", reply::record({{"hit", hit}, {"count", count}}));
                return result;
            };
            const std::string liveMode = getLiveSelectionMode(state);
            comp_sel::Mode modeEnum = comp_sel::Mode::Object;
            comp_sel::parseMode(liveMode, modeEnum);

            JobSystem jobs(1);
            scene.evaluateHierarchy(jobs);

            auto [cam, vw, vh] = activePane(*state);
            cam.updateMatrices(static_cast<f32>(vw) / static_cast<f32>(vh), {});
            // Component mode picking on active editable Mesh or Spline
            if (modeEnum != comp_sel::Mode::Object) {
                EntityId target = scene.selectedEntity();
                if (!target.isValid() || !scene.isAlive(target)) {
                    const ScreenPickResult objHit = pickSceneAtScreenPx(scene, meshes, *state, x, y, SplinePick::Object);
                    if (objHit.hit && objHit.ownerId.isValid() && scene.isAlive(objHit.ownerId)) {
                        target = objHit.ownerId;
                        scene.selectSingle(target);
                    }
                }
                if (target.isValid() && scene.isAlive(target) && scene.isSlotVisibleEffective(scene.toDense(target))) {
                    const u32 tSl = scene.toDense(target);
                    const EntityKind tk = scene.kinds()[tSl];
                    const auto [splineEid, sd] = resolveEditableSpline(target);
                    if (sd != nullptr && (tk == EntityKind::Spline || tk == EntityKind::SplinePatch)) {
                        const u32 spSl = scene.toDense(splineEid);
                        const Mat4d& wm = scene.worldTransforms()[spSl];
                        const auto& cage = sd->cage;
                        BuiltSplineTopo bt;
                        BuiltSplineTopo::build(cage, modeEnum == comp_sel::Mode::Polygon, bt);
                        u32 hitV = kInvalidU32, hitS = kInvalidU32, hitCell = kInvalidU32;
                        f64 bestD = 24.0;
                        if (modeEnum == comp_sel::Mode::Vertex) {
                            for (u32 vi = 0; vi < static_cast<u32>(cage.vertices.size()); ++vi) {
                                Vec2f sp{};
                                if (!cam.projectWorldToScreen(wm.transformPoint(cage.vertices[vi].pos), vw, vh, sp)) continue;
                                const f64 d = std::hypot(sp.x - x, sp.y - y);
                                if (d < bestD) { bestD = d; hitV = vi; }
                            }
                        } else if (modeEnum == comp_sel::Mode::Edge) {
                            for (u32 si = 0; si < static_cast<u32>(cage.segments.size()); ++si) {
                                const auto& sg = cage.segments[si];
                                if (sg.a >= cage.vertices.size() || sg.b >= cage.vertices.size()) continue;
                                Vec2f prevSp{};
                                bool hasPrev = false;
                                for (int st = 0; st <= 16; ++st) {
                                    const f64 t = static_cast<f64>(st) / 16.0;
                                    const Vec3d lp = spline_edit::evalCubic(cage.vertices[sg.a].pos, sg.ha, sg.hb, cage.vertices[sg.b].pos, t);
                                    Vec2f sp{};
                                    const bool vis = cam.projectWorldToScreen(wm.transformPoint(lp), vw, vh, sp);
                                    if (vis && hasPrev) {
                                        const f64 dx = sp.x - prevSp.x, dy = sp.y - prevSp.y;
                                        const f64 l2 = dx * dx + dy * dy;
                                        const f64 frac = l2 > 1e-12 ? std::clamp(((x - prevSp.x) * dx + (y - prevSp.y) * dy) / l2, 0.0, 1.0) : 0.0;
                                        const f64 d = std::hypot(x - (prevSp.x + frac * dx), y - (prevSp.y + frac * dy));
                                        if (d < bestD) { bestD = d; hitS = si; }
                                    }
                                    prevSp = sp;
                                    hasPrev = vis;
                                }
                            }
                        } else if (modeEnum == comp_sel::Mode::Polygon && meshes) {
                            const u32 pmi = scene.meshIndices()[tSl];
                            if (pmi < meshes->size() && !(*meshes)[pmi].triCellIds.empty()) {
                                const CanonicalMesh& pcm = (*meshes)[pmi];
                                const u32 nTris = static_cast<u32>(pcm.indices.size() / 3u);
                                const ScreenPickResult pr = pickSceneAtScreenPx(scene, meshes, *state, x, y, SplinePick::Ignore);
                                if (pr.hit && pr.ownerId == target && pr.triIndex < pcm.triCellIds.size()) {
                                    hitCell = pcm.triCellIds[pr.triIndex];
                                } else {
                                    const Mat4d& pwm = scene.worldTransforms()[tSl];
                                    for (u32 fi = 0; fi < nTris && fi < pcm.triCellIds.size(); ++fi) {
                                        const Vec3f& fa = pcm.positions[pcm.indices[fi * 3u + 0u]];
                                        const Vec3f& fb = pcm.positions[pcm.indices[fi * 3u + 1u]];
                                        const Vec3f& fc = pcm.positions[pcm.indices[fi * 3u + 2u]];
                                        Vec2f sa{}, sb{}, sc{};
                                        if (!cam.projectWorldToScreen(pwm.transformPoint({fa.x, fa.y, fa.z}), vw, vh, sa) ||
                                            !cam.projectWorldToScreen(pwm.transformPoint({fb.x, fb.y, fb.z}), vw, vh, sb) ||
                                            !cam.projectWorldToScreen(pwm.transformPoint({fc.x, fc.y, fc.z}), vw, vh, sc)) continue;
                                        const f64 c0 = (sb.x - sa.x) * (y - sa.y) - (sb.y - sa.y) * (x - sa.x);
                                        const f64 c1 = (sc.x - sb.x) * (y - sb.y) - (sc.y - sb.y) * (x - sb.x);
                                        const f64 c2 = (sa.x - sc.x) * (y - sc.y) - (sa.y - sc.y) * (x - sc.x);
                                        if ((c0 >= -1e-4 && c1 >= -1e-4 && c2 >= -1e-4) ||
                                            (c0 <=  1e-4 && c1 <=  1e-4 && c2 <=  1e-4)) {
                                            hitCell = pcm.triCellIds[fi];
                                            break;
                                        }
                                    }
                                }
                            }
                        }
                        if (hitCell != kInvalidU32 && hitCell >= bt.cellCount) hitCell = kInvalidU32;
                        if (hitV != kInvalidU32 || hitS != kInvalidU32 || hitCell != kInvalidU32) {
                            std::vector<std::string> picked;
                            if (connected) {
                                comp_sel::ResolvedSplineComp seedComp{};
                                if (hitV != kInvalidU32) seedComp = {comp_sel::SplineTokenKind::Vertex, hitV};
                                else if (hitS != kInvalidU32) seedComp = {comp_sel::SplineTokenKind::Segment, hitS};
                                else seedComp = {comp_sel::SplineTokenKind::Cell, hitCell};
                                const u32 sv = comp_sel::resolveSplineSeedVertex(bt.view(), seedComp);
                                std::vector<u32> items;
                                if (sv != kInvalidU32 && comp_sel::traverseSplineConnected(modeEnum, bt.view(), std::span<const u32>(&sv, 1u), items)) {
                                    picked.reserve(items.size());
                                    for (u32 idx : items) {
                                        if (modeEnum == comp_sel::Mode::Edge) picked.push_back(bt.ownedSIds[idx]);
                                        else if (modeEnum == comp_sel::Mode::Polygon) picked.push_back("cell:" + std::to_string(idx));
                                        else picked.push_back(bt.ownedVIds[idx]);
                                    }
                                }
                            } else {
                                if (modeEnum == comp_sel::Mode::Edge && hitS != kInvalidU32) picked.push_back(bt.ownedSIds[hitS]);
                                else if (modeEnum == comp_sel::Mode::Polygon && hitCell != kInvalidU32) picked.push_back("cell:" + std::to_string(hitCell));
                                else if (hitV != kInvalidU32) picked.push_back(bt.ownedVIds[hitV]);
                            }
                            return componentPick(target, std::move(picked));
                        }
                        return componentPick(EntityId::invalid(), {});
                    }

                    const u32 mi = scene.meshIndices()[tSl];
                    if (tk == EntityKind::Mesh && meshes && mi < meshes->size() && !(*meshes)[mi].indices.empty()) {
                        const CanonicalMesh& cm = (*meshes)[mi];
                        const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
                        const Mat4d& wm = scene.worldTransforms()[tSl];
                        const u32 nVerts = topo.logicalVertexCount();
                        const u32 nTris  = static_cast<u32>(cm.indices.size() / 3u);
                        u32 hitV = kInvalidU32, hitE = kInvalidU32, hitF = kInvalidU32;
                        if (modeEnum == comp_sel::Mode::Vertex) {
                            f64 bestD = 24.0;
                            for (u32 vi = 0; vi < nVerts; ++vi) {
                                const Vec3f& lp = topo.logicalPositions[vi];
                                Vec2f sp{};
                                if (!cam.projectWorldToScreen(wm.transformPoint({lp.x, lp.y, lp.z}), vw, vh, sp)) continue;
                                const f64 d = std::hypot(sp.x - x, sp.y - y);
                                if (d < bestD) { bestD = d; hitV = vi; }
                            }
                        } else if (modeEnum == comp_sel::Mode::Edge) {
                            f64 bestD = 24.0;
                            for (u32 ei = 0; ei < topo.edgeCount(); ++ei) {
                                const auto ek = topo.uniqueEdges[ei];
                                const Vec3f& pa = topo.logicalPositions[ek.a];
                                const Vec3f& pb = topo.logicalPositions[ek.b];
                                Vec2f sa{}, sb{};
                                if (!cam.projectWorldToScreen(wm.transformPoint({pa.x, pa.y, pa.z}), vw, vh, sa)) continue;
                                if (!cam.projectWorldToScreen(wm.transformPoint({pb.x, pb.y, pb.z}), vw, vh, sb)) continue;
                                const f64 dx = sb.x - sa.x, dy = sb.y - sa.y;
                                const f64 l2 = dx * dx + dy * dy;
                                const f64 frac = l2 > 1e-12 ? std::clamp(((x - sa.x) * dx + (y - sa.y) * dy) / l2, 0.0, 1.0) : 0.0;
                                const f64 d = std::hypot(x - (sa.x + frac * dx), y - (sa.y + frac * dy));
                                if (d < bestD) { bestD = d; hitE = ei; }
                            }
                        } else if (modeEnum == comp_sel::Mode::Polygon) {
                            const ScreenPickResult pr = pickSceneAtScreenPx(scene, meshes, *state, x, y, SplinePick::Ignore);
                            if (pr.hit && pr.ownerId == target && pr.triIndex < nTris) {
                                hitF = pr.triIndex;
                            } else {
                                // Screen-space 2D triangle fallback (covers coplanar ortho triangles)
                                for (u32 fi = 0; fi < nTris; ++fi) {
                                    const Vec3f& fa = cm.positions[cm.indices[fi * 3u + 0u]];
                                    const Vec3f& fb = cm.positions[cm.indices[fi * 3u + 1u]];
                                    const Vec3f& fc = cm.positions[cm.indices[fi * 3u + 2u]];
                                    Vec2f sa{}, sb{}, sc{};
                                    if (!cam.projectWorldToScreen(wm.transformPoint({fa.x, fa.y, fa.z}), vw, vh, sa) ||
                                        !cam.projectWorldToScreen(wm.transformPoint({fb.x, fb.y, fb.z}), vw, vh, sb) ||
                                        !cam.projectWorldToScreen(wm.transformPoint({fc.x, fc.y, fc.z}), vw, vh, sc)) continue;
                                    const f64 c0 = (sb.x - sa.x) * (y - sa.y) - (sb.y - sa.y) * (x - sa.x);
                                    const f64 c1 = (sc.x - sb.x) * (y - sb.y) - (sc.y - sb.y) * (x - sb.x);
                                    const f64 c2 = (sa.x - sc.x) * (y - sc.y) - (sa.y - sc.y) * (x - sc.x);
                                    if ((c0 >= -1e-4 && c1 >= -1e-4 && c2 >= -1e-4) ||
                                        (c0 <=  1e-4 && c1 <=  1e-4 && c2 <=  1e-4)) {
                                        hitF = fi;
                                        break;
                                    }
                                }
                            }
                        }
                        if (hitV != kInvalidU32 || hitE != kInvalidU32 || hitF != kInvalidU32) {
                            std::vector<std::string> picked;
                            if (connected) {
                                std::vector<u32> logicalTris(cm.indices.size());
                                for (size_t i = 0; i < cm.indices.size(); ++i) logicalTris[i] = topo.vertToLogical[cm.indices[i]];
                                std::vector<u32> seeds;
                                if (hitV != kInvalidU32) seeds.push_back(hitV);
                                else if (hitE != kInvalidU32) {
                                    seeds.push_back(topo.uniqueEdges[hitE].a);
                                    seeds.push_back(topo.uniqueEdges[hitE].b);
                                } else {
                                    for (u32 c = 0; c < 3u; ++c) seeds.push_back(logicalTris[static_cast<size_t>(hitF) * 3u + c]);
                                }
                                std::vector<u32> outV, outF;
                                std::vector<comp_sel::EdgePair> outE;
                                comp_sel::traverseMeshConnected(
                                    modeEnum, nVerts, logicalTris, seeds,
                                    modeEnum == comp_sel::Mode::Vertex ? &outV : nullptr,
                                    modeEnum == comp_sel::Mode::Edge ? &outE : nullptr,
                                    modeEnum == comp_sel::Mode::Polygon ? &outF : nullptr);
                                if (modeEnum == comp_sel::Mode::Vertex) {
                                    for (u32 vi : outV) picked.push_back(std::to_string(vi));
                                } else if (modeEnum == comp_sel::Mode::Edge) {
                                    for (const auto& ep : outE) picked.push_back(std::to_string(ep.a) + ":" + std::to_string(ep.b));
                                } else {
                                    for (u32 fi : outF) picked.push_back(std::to_string(fi));
                                }
                            } else {
                                if (modeEnum == comp_sel::Mode::Vertex) picked.push_back(std::to_string(hitV));
                                else if (modeEnum == comp_sel::Mode::Edge) {
                                    const auto ek = topo.uniqueEdges[hitE];
                                    picked.push_back(std::to_string(ek.a) + ":" + std::to_string(ek.b));
                                } else picked.push_back(std::to_string(hitF));
                            }
                            return componentPick(target, std::move(picked));
                        }
                        return componentPick(EntityId::invalid(), {});
                    }
                }
            }

            // Object mode ray-picking (respects Instance owners, hidden ancestors, and visible splines)
            const ScreenPickResult hit = pickSceneAtScreenPx(scene, meshes, *state, x, y, SplinePick::Object);
            if (!hit.hit || !hit.ownerId.isValid() || !scene.isAlive(hit.ownerId)) {
                if (opEnum == comp_sel::SetOp::Replace) scene.clearSelection();
                return CommandResult::fields({{"hit", false}, {"id", nullptr}});
            }
            if (opEnum == comp_sel::SetOp::Replace) {
                scene.selectSingle(hit.ownerId);
            } else if (opEnum == comp_sel::SetOp::Add) {
                scene.setSelected(hit.ownerId, true);
            } else {
                const bool curSel = (scene.flags()[scene.toDense(hit.ownerId)] & kEntitySelected) != 0u;
                scene.setSelected(hit.ownerId, !curSel);
            }
            state->selectionScope = "objects";
            return CommandResult::fields({{"hit", true}, {"id", scene.guids()[scene.toDense(hit.ownerId)].toHex()}}, hit.ownerId);
        });

    bus.registerCommand(Operation::SelectionRectangle,
        [&scene, meshes, state, resolveEditableSpline](const CommandArgs& args) -> CommandResult {
            const ValueArgument rs{args, "rect"};
            if (!rs) return {false, "rect must be [x0,y0,x1,y1]", {}, "INVALID_ARGUMENT"};
            const auto nums = rs.numbers();
            if (nums.size() != 4u) return {false, "rect must be [x0,y0,x1,y1]", {}, "INVALID_ARGUMENT"};
            std::string opStr = "replace";
            if (const auto* o = CommandBus::getArg<std::string>(args, "operation"); o && !o->empty()) {
                opStr = *o;
            }
            comp_sel::SetOp opEnum = comp_sel::SetOp::Replace;
            if (!comp_sel::parseSetOp(opStr, opEnum)) {
                return {false, std::string(comp_sel::statusMessage(comp_sel::Status::InvalidOp)), {}, "INVALID_ARGUMENT"};
            }
            if (!meshes && state->effects) {
                if (!std::isfinite(nums[0]) || !std::isfinite(nums[1]) ||
                    !std::isfinite(nums[2]) || !std::isfinite(nums[3]) ||
                    nums[0] == nums[2] || nums[1] == nums[3]) {
                    return {false, "Selection rectangle must be finite and non-empty", {}, "INVALID_ARGUMENT"};
                }
                const char* opName = opEnum == comp_sel::SetOp::Add ? "add"
                                   : opEnum == comp_sel::SetOp::Toggle ? "toggle"
                                   : "replace";
                return requestHost(*state, [&] {
                    auto rect = reply::array(4);
                    for (f64 v : nums) reply::item(rect, v);
                    return reply::record({
                        {"phase", "apply"},
                        {"rect", std::move(rect)},
                        {"operation", opName},
                    });
                });
            }

            JobSystem jobs(1);
            scene.evaluateHierarchy(jobs);

            auto [cam, vw, vh] = activePane(*state);
            const comp_sel::Status rectSt = comp_sel::validateSelectionRect(
                nums[0], nums[1], nums[2], nums[3], 0.0, 0.0, static_cast<f64>(vw), static_cast<f64>(vh));
            if (rectSt != comp_sel::Status::Ok) {
                return {false, std::string(comp_sel::statusMessage(rectSt)), {}, "INVALID_ARGUMENT"};
            }
            cam.updateMatrices(static_cast<f32>(vw) / static_cast<f32>(vh), {});

            const f64 rx0 = nums[0], ry0 = nums[1], rx1 = nums[2], ry1 = nums[3];
            const f64 cx = 0.5 * (rx0 + rx1);
            const f64 cy = 0.5 * (ry0 + ry1);

            auto ptInRect = [&](Vec2f p) -> bool {
                return std::isfinite(p.x) && std::isfinite(p.y) &&
                       p.x >= rx0 && p.x <= rx1 && p.y >= ry0 && p.y <= ry1;
            };
            auto segHitsRect = [&](Vec2f a, Vec2f b) -> bool {
                return comp_sel::rectHitsSegment2D(a, b, rx0, ry0, rx1, ry1);
            };
            auto triHitsRect = [&](Vec2f a, Vec2f b, Vec2f c) -> bool {
                if (!std::isfinite(a.x) || !std::isfinite(a.y) ||
                    !std::isfinite(b.x) || !std::isfinite(b.y) ||
                    !std::isfinite(c.x) || !std::isfinite(c.y)) return false;
                if ((a.x < rx0 && b.x < rx0 && c.x < rx0) || (a.x > rx1 && b.x > rx1 && c.x > rx1) ||
                    (a.y < ry0 && b.y < ry0 && c.y < ry0) || (a.y > ry1 && b.y > ry1 && c.y > ry1)) {
                    return false;
                }
                if (ptInRect(a) || ptInRect(b) || ptInRect(c)) return true;
                if (segHitsRect(a, b) || segHitsRect(b, c) || segHitsRect(c, a)) return true;
                const f64 d1 = (cx - b.x) * (a.y - b.y) - (a.x - b.x) * (cy - b.y);
                const f64 d2 = (cx - c.x) * (b.y - c.y) - (b.x - c.x) * (cy - c.y);
                const f64 d3 = (cx - a.x) * (c.y - a.y) - (c.x - a.x) * (cy - a.y);
                const bool hasNeg = (d1 < 0.0) || (d2 < 0.0) || (d3 < 0.0);
                const bool hasPos = (d1 > 0.0) || (d2 > 0.0) || (d3 > 0.0);
                return !(hasNeg && hasPos) && (hasNeg || hasPos);
            };

            const std::string liveMode = getLiveSelectionMode(state);
            comp_sel::Mode modeEnum = comp_sel::Mode::Object;
            comp_sel::parseMode(liveMode, modeEnum);
            if (modeEnum != comp_sel::Mode::Object) {
                const EntityId target = scene.selectedEntity();
                std::vector<std::string> hits;
                if (target.isValid() && scene.isAlive(target) && scene.isSlotVisibleEffective(scene.toDense(target))) {
                    const u32 tSl = scene.toDense(target);
                    const EntityKind tk = scene.kinds()[tSl];
                    const auto [splineEid, sd] = resolveEditableSpline(target);
                    if (sd != nullptr && (tk == EntityKind::Spline || tk == EntityKind::SplinePatch)) {
                        const Mat4d& wm = scene.worldTransforms()[scene.toDense(splineEid)];
                        const auto& cage = sd->cage;
                        BuiltSplineTopo bt;
                        BuiltSplineTopo::build(cage, modeEnum == comp_sel::Mode::Polygon, bt);
                        const u32 vc = static_cast<u32>(cage.vertices.size());
                        const u32 sc = static_cast<u32>(cage.segments.size());
                        std::vector<Vec2f> projV(vc);
                        std::vector<u8> visV(vc, 0u);
                        for (u32 vi = 0; vi < vc; ++vi) {
                            if (cam.projectWorldToScreen(wm.transformPoint(cage.vertices[vi].pos), vw, vh, projV[vi])) visV[vi] = 1u;
                        }
                        std::vector<u32> segOffsets;
                        std::vector<Vec2f> segSamples;
                        std::vector<u8> segSampleVis;
                        if (modeEnum != comp_sel::Mode::Vertex) {
                            segOffsets.reserve(static_cast<size_t>(sc) + 1u);
                            segOffsets.push_back(0u);
                            segSamples.reserve(static_cast<size_t>(sc) * 17u);
                            segSampleVis.reserve(static_cast<size_t>(sc) * 17u);
                            for (u32 si = 0; si < sc; ++si) {
                                const auto& sg = cage.segments[si];
                                if (sg.a < vc && sg.b < vc) {
                                    for (int st = 0; st <= 16; ++st) {
                                        const Vec3d lp = spline_edit::evalCubic(cage.vertices[sg.a].pos, sg.ha, sg.hb, cage.vertices[sg.b].pos, static_cast<f64>(st) / 16.0);
                                        Vec2f sp{};
                                        const bool vis = cam.projectWorldToScreen(wm.transformPoint(lp), vw, vh, sp);
                                        segSamples.push_back(sp);
                                        segSampleVis.push_back(vis ? 1u : 0u);
                                    }
                                }
                                segOffsets.push_back(static_cast<u32>(segSamples.size()));
                            }
                        }
                        std::vector<u32> hitIdx;
                        comp_sel::filterSplineMarquee(modeEnum, bt.view(), projV, visV, segOffsets, segSamples, segSampleVis, rx0, ry0, rx1, ry1, hitIdx);
                        if (modeEnum == comp_sel::Mode::Polygon && meshes) {
                            const u32 pmi = scene.meshIndices()[tSl];
                            if (pmi < meshes->size() && !(*meshes)[pmi].triCellIds.empty()) {
                                const CanonicalMesh& pcm = (*meshes)[pmi];
                                const Mat4d& pwm = scene.worldTransforms()[tSl];
                                std::vector<u8> seenCell(bt.cellCount, 0u);
                                for (u32 ci : hitIdx) if (ci < bt.cellCount) seenCell[ci] = 1u;
                                const size_t tc = pcm.indices.size() / 3u;
                                for (size_t fi = 0; fi < tc && fi < pcm.triCellIds.size(); ++fi) {
                                    const u32 ci = pcm.triCellIds[fi];
                                    if (ci >= bt.cellCount || seenCell[ci]) continue;
                                    const Vec3f& p0 = pcm.positions[pcm.indices[fi * 3u + 0u]];
                                    const Vec3f& p1 = pcm.positions[pcm.indices[fi * 3u + 1u]];
                                    const Vec3f& p2 = pcm.positions[pcm.indices[fi * 3u + 2u]];
                                    Vec2f s0{}, s1{}, s2{};
                                    if (cam.projectWorldToScreen(pwm.transformPoint({p0.x, p0.y, p0.z}), vw, vh, s0) &&
                                        cam.projectWorldToScreen(pwm.transformPoint({p1.x, p1.y, p1.z}), vw, vh, s1) &&
                                        cam.projectWorldToScreen(pwm.transformPoint({p2.x, p2.y, p2.z}), vw, vh, s2) &&
                                        triHitsRect(s0, s1, s2)) {
                                        seenCell[ci] = 1u;
                                        hitIdx.push_back(ci);
                                    }
                                }
                                std::sort(hitIdx.begin(), hitIdx.end());
                            }
                        }
                        hits.reserve(hitIdx.size());
                        for (u32 idx : hitIdx) {
                            if (modeEnum == comp_sel::Mode::Vertex) hits.push_back(bt.ownedVIds[idx]);
                            else if (modeEnum == comp_sel::Mode::Edge) hits.push_back(bt.ownedSIds[idx]);
                            else hits.push_back("cell:" + std::to_string(idx));
                        }
                    } else if (tk == EntityKind::Mesh && meshes) {
                        const u32 mi = scene.meshIndices()[tSl];
                        if (mi < meshes->size()) {
                            const CanonicalMesh& cm = (*meshes)[mi];
                            const Mat4d& wm = scene.worldTransforms()[tSl];
                            const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
                            if (modeEnum == comp_sel::Mode::Vertex) {
                                for (u32 lv = 0; lv < topo.logicalVertexCount(); ++lv) {
                                    const Vec3f& lp = topo.logicalPositions[lv];
                                    Vec2f sp{};
                                    if (cam.projectWorldToScreen(wm.transformPoint({lp.x, lp.y, lp.z}), vw, vh, sp) && ptInRect(sp)) {
                                        hits.push_back(std::to_string(lv));
                                    }
                                }
                            } else if (modeEnum == comp_sel::Mode::Edge) {
                                for (const auto& ek : topo.uniqueEdges) {
                                    const Vec3f& pa = topo.logicalPositions[ek.a];
                                    const Vec3f& pb = topo.logicalPositions[ek.b];
                                    Vec2f sa{}, sb{};
                                    if (cam.projectWorldToScreen(wm.transformPoint({pa.x, pa.y, pa.z}), vw, vh, sa) &&
                                        cam.projectWorldToScreen(wm.transformPoint({pb.x, pb.y, pb.z}), vw, vh, sb) &&
                                        segHitsRect(sa, sb)) {
                                        hits.push_back(std::to_string(ek.a) + ":" + std::to_string(ek.b));
                                    }
                                }
                            } else {
                                const size_t tc = cm.indices.size() / 3u;
                                for (size_t fi = 0; fi < tc; ++fi) {
                                    const Vec3f& p0 = cm.positions[cm.indices[fi * 3u + 0u]];
                                    const Vec3f& p1 = cm.positions[cm.indices[fi * 3u + 1u]];
                                    const Vec3f& p2 = cm.positions[cm.indices[fi * 3u + 2u]];
                                    Vec2f s0{}, s1{}, s2{};
                                    if (cam.projectWorldToScreen(wm.transformPoint({p0.x, p0.y, p0.z}), vw, vh, s0) &&
                                        cam.projectWorldToScreen(wm.transformPoint({p1.x, p1.y, p1.z}), vw, vh, s1) &&
                                        cam.projectWorldToScreen(wm.transformPoint({p2.x, p2.y, p2.z}), vw, vh, s2) &&
                                        triHitsRect(s0, s1, s2)) {
                                        hits.push_back(std::to_string(fi));
                                    }
                                }
                            }
                        }
                    }
                }
                pullLiveComponentSelection(scene, state);
                std::vector<std::string_view> views;
                views.reserve(hits.size());
                for (const auto& s : hits) views.emplace_back(s);
                comp_sel::mergeOrderedStrings(state->selectedComponents, views, opEnum);
                state->selectionScope = "components";
                syncLiveComponentSelection(scene, state);
                auto res = liveSelectionValue(scene, liveMode, state->selectionScope, state->selectedComponents);
                reply::field(res, "selected", state->selectedComponents.size());
                return CommandResult::data(std::move(res));
            }

            std::vector<EntityId> hitIds;
            std::unordered_set<u32> seenHits;
            auto recordHit = [&](EntityId eid) {
                if (eid.isValid() && scene.isAlive(eid) && seenHits.insert(eid.raw).second) {
                    hitIds.push_back(eid);
                }
            };

            if (meshes && !meshes->empty()) {
                std::vector<EvaluatedOccurrence> occs;
                scene.collectEvaluatedOccurrences(occs, false);
                for (const auto& occ : occs) {
                    if (!occ.ownerId.isValid() || !scene.isAlive(occ.ownerId) || seenHits.contains(occ.ownerId.raw)) continue;
                    if (!scene.isSlotVisibleEffective(scene.toDense(occ.ownerId))) continue;
                    if (occ.meshIndex >= meshes->size()) continue;
                    const CanonicalMesh& cm = (*meshes)[occ.meshIndex];
                    if (cm.positions.empty()) continue;
                    std::vector<Vec2f> proj(cm.positions.size());
                    std::vector<u8> projOk(cm.positions.size(), 0u);
                    bool hit = false;
                    for (size_t vi = 0; vi < cm.positions.size(); ++vi) {
                        const Vec3f& p = cm.positions[vi];
                        if (cam.projectWorldToScreen(occ.world.transformPoint({p.x, p.y, p.z}), vw, vh, proj[vi])) {
                            projOk[vi] = 1u;
                            if (ptInRect(proj[vi])) { hit = true; break; }
                        }
                    }
                    if (!hit) {
                        const size_t tc = cm.indices.size() / 3u;
                        for (size_t fi = 0; fi < tc; ++fi) {
                            const u32 i0 = cm.indices[fi * 3u + 0u];
                            const u32 i1 = cm.indices[fi * 3u + 1u];
                            const u32 i2 = cm.indices[fi * 3u + 2u];
                            if (i0 < projOk.size() && i1 < projOk.size() && i2 < projOk.size() &&
                                projOk[i0] && projOk[i1] && projOk[i2] &&
                                triHitsRect(proj[i0], proj[i1], proj[i2])) {
                                hit = true;
                                break;
                            }
                        }
                    }
                    if (hit) recordHit(occ.ownerId);
                }
            }

            const u32 cnt = scene.count();
            for (u32 si = 0; si < cnt; ++si) {
                const EntityId eid = scene.entityIds()[si];
                if (seenHits.contains(eid.raw) || !scene.isSlotVisibleEffective(si)) continue;
                const EntityKind k = scene.kinds()[si];
                if (k != EntityKind::Spline && k != EntityKind::ParamSpline && k != EntityKind::SplinePatch) continue;
                const u32 pSl = scene.parentSlots()[si];
                if ((k == EntityKind::Spline || k == EntityKind::ParamSpline) && pSl != kInvalidU32) {
                    const EntityKind pk = scene.kinds()[pSl];
                    if ((pk == EntityKind::SplinePatch || pk == EntityKind::Extrude ||
                         pk == EntityKind::Lathe || pk == EntityKind::Sweep) &&
                        (scene.flags()[pSl] & kEntityEnabled) != 0u &&
                        scene.meshIndices()[pSl] != kInvalidU32) {
                        continue;
                    }
                }
                const auto* sd = scene.splineData(eid);
                if (!sd) continue;
                const Mat4d& wm = scene.worldTransforms()[si];
                bool hit = false;
                for (const auto& v : sd->cage.vertices) {
                    Vec2f sp{};
                    if (cam.projectWorldToScreen(wm.transformPoint(v.pos), vw, vh, sp) && ptInRect(sp)) {
                        hit = true;
                        break;
                    }
                }
                if (!hit) {
                    for (const auto& sg : sd->cage.segments) {
                        if (sg.a >= sd->cage.vertices.size() || sg.b >= sd->cage.vertices.size()) continue;
                        Vec2f prevSp{};
                        bool hasPrev = false;
                        for (int st = 0; st <= 16; ++st) {
                            const Vec3d lp = spline_edit::evalCubic(sd->cage.vertices[sg.a].pos, sg.ha, sg.hb, sd->cage.vertices[sg.b].pos, static_cast<f64>(st) / 16.0);
                            Vec2f sp{};
                            const bool vis = cam.projectWorldToScreen(wm.transformPoint(lp), vw, vh, sp);
                            if (vis && hasPrev && segHitsRect(prevSp, sp)) { hit = true; break; }
                            prevSp = sp;
                            hasPrev = vis;
                        }
                        if (hit) break;
                    }
                }
                if (hit) recordHit(eid);
            }

            if (opEnum == comp_sel::SetOp::Replace) {
                scene.clearSelection();
                for (EntityId eid : hitIds) scene.setSelected(eid, true);
            } else if (opEnum == comp_sel::SetOp::Add) {
                for (EntityId eid : hitIds) scene.setSelected(eid, true);
            } else {
                for (EntityId eid : hitIds) {
                    const bool curSel = (scene.flags()[scene.toDense(eid)] & kEntitySelected) != 0u;
                    scene.setSelected(eid, !curSel);
                }
            }
            state->selectionScope = "objects";
            auto res = liveSelectionValue(scene, liveMode, state->selectionScope, state->selectedComponents);
            reply::field(res, "selected", scene.selectedCount());
            return CommandResult::data(std::move(res));
        });

    bus.registerCommand(Operation::SelectionSoft,
        [state, readDouble](const CommandArgs& args) -> CommandResult {
            const bool nextEnabled = *CommandBus::getArg<bool>(args, "enabled");
            comp_sel::SoftSelectionConfig cfg{state->softSelEnabled, state->softSelRadius};
            std::optional<f64> nextRadius;
            if (args.contains("radius")) nextRadius = readDouble(args, "radius", -1.0);
            const comp_sel::Status st = comp_sel::applySoftSelectionUpdate(cfg, nextEnabled, nextRadius);
            if (st != comp_sel::Status::Ok) {
                return {false, std::string(comp_sel::statusMessage(st)), {}, "INVALID_ARGUMENT"};
            }
            state->softSelEnabled = cfg.enabled;
            state->softSelRadius  = cfg.radiusMm;
            syncLiveSoftSelection(state);
            return CommandResult::fields({{"enabled", cfg.enabled}, {"radius", cfg.radiusMm}});
        });

    const auto numericTransform = [&scene, meshes, state, readDouble, resolveEditableSpline,
                                   captureCompSel, commitMeshUndo](const CommandArgs& args) -> CommandResult {
        auto* fx = meshes ? nullptr : state->effects;
        const u32 slot = fx ? fx->nextRequestSlot() : 0u;
        if (fx) {
            if (auto* rep = fx->replyFor(slot)) return finishHostReply(*rep);
        }
        const auto* reqChannel = CommandBus::getArg<std::string>(args, "channel");
        const bool apply = !reqChannel;
        const Vec3d* reqPos = CommandBus::getArg<Vec3d>(args, "position");
        const Vec3d* reqRot = CommandBus::getArg<Vec3d>(args, "rotation");
        const Vec3d* reqSz  = CommandBus::getArg<Vec3d>(args, "size");
        std::string ch;
        i64 axis = 0;
        f64 val = 0;
        if (apply) {
            if (!reqPos && !reqRot && !reqSz) return {false, "Provide position, rotation, or size", {}, "INVALID_ARGUMENT"};
            if (reqSz && (reqSz->x < 0.0 || reqSz->y < 0.0 || reqSz->z < 0.0))
                return {false, "Invalid size. Components cannot be negative", {}, "INVALID_ARGUMENT"};
        } else {
            ch = toLowerCopy(*reqChannel);
            if (ch == "scale") ch = "size";
            axis = static_cast<i64>(std::llround(readDouble(args, "axis", -1.0)));
            val  = readDouble(args, "value", 0.0);
            if (axis < 0 || axis > 2) return {false, "axis must be 0, 1, or 2", {}, "INVALID_ARGUMENT"};
            if (!std::isfinite(val)) return {false, "value must be finite", {}, "INVALID_ARGUMENT"};
            if (ch != "position" && ch != "rotation" && ch != "size")
                return {false, "channel must be position, rotation, or size", {}, "INVALID_ARGUMENT"};
        }
        const auto* explicitIds = CommandBus::getArg<std::vector<EntityId>>(args, "ids");
        const bool editPivot = !explicitIds && (state->viewport.isPivotEdit ? state->viewport.isPivotEdit() : state->pivotEdit);
        if (editPivot && (reqSz || ch == "size"))
            return {false, "Cannot scale size while Pivot Edit is active", {}, "INVALID_ARGUMENT"};
        bool worldSpace = explicitIds || !(state->viewport.isObjectCoords ? state->viewport.isObjectCoords() : (state->coordSpace == "object"));
        if (const auto* coords = CommandBus::getArg<std::string>(args, "coordinates"); coords && !coords->empty()) {
            const std::string c = toLowerCopy(*coords);
            if (c == "object") worldSpace = false;
            else if (c == "world") worldSpace = true;
            else return {false, "coordinates must be 'world' or 'object'", {}, "INVALID_ARGUMENT"};
        }
        std::vector<EntityId> roots;
        if (explicitIds) {
            if (explicitIds->empty()) return {false, "Provide non-empty transform targets", {}, "INVALID_ARGUMENT"};
            std::unordered_set<u32> requested;
            for (EntityId id : *explicitIds) {
                if (!scene.isAlive(id)) return {false, "Entity not alive", {}, "NOT_FOUND"};
                if (!requested.insert(id.raw).second) return {false, "Provide distinct transform targets", {}, "INVALID_ARGUMENT"};
            }
            roots = scene.distinctRoots(*explicitIds, true);
        } else {
            roots = scene.selectedTransformRoots();
        }
        if (roots.empty()) return {false, "Select objects or components first", {}, "NO_SELECTION"};

        // WebGPU owns the live selection bounds and the transaction that publishes
        // vertices. Its numeric controls use the same transform_edit delta builders.
        if (fx) {
            auto plan = reply::record({
                {"phase", "apply"},
                {"coordinates", worldSpace ? "world" : "object"},
            });
            if (explicitIds) {
                auto idsArr = reply::array(explicitIds->size());
                for (EntityId eid : *explicitIds) {
                    reply::item(idsArr, scene.guids()[scene.toDense(eid)].toHex());
                }
                reply::field(plan, "ids", std::move(idsArr));
            }
            if (!apply) {
                reply::field(plan, "channel", ch);
                reply::field(plan, "axis", axis);
                reply::field(plan, "value", val);
            } else {
                if (reqPos) reply::field(plan, "position", reply::numbers(reqPos->x, reqPos->y, reqPos->z));
                if (reqRot) reply::field(plan, "rotation", reply::numbers(reqRot->x, reqRot->y, reqRot->z));
                if (reqSz)  reply::field(plan, "size",     reply::numbers(reqSz->x,  reqSz->y,  reqSz->z));
            }
            fx->queueRequest(slot, std::move(plan));
            return CommandResult::suspendForHostEffects();
        }
        JobSystem jobs(1);
        scene.evaluateHierarchy(jobs);

        using namespace editor::transform;
        TransformDeltaRequest request{};
        if (editPivot) request.spec.flags |= kApplyEditPivot;
        if (apply) {
            if (reqPos) { request.spec.positionMm = *reqPos; request.spec.flags |= kApplyHasPosition; }
            if (reqRot) { request.spec.rotationDeg = *reqRot; request.spec.flags |= kApplyHasRotation; }
            if (reqSz)  { request.spec.sizeMm = *reqSz; request.spec.flags |= kApplyHasSize | kApplyStrictSize; }
        } else {
            const auto chan = ch == "position" ? Channel::Position : ch == "rotation" ? Channel::Rotation : Channel::Size;
            request.channel = static_cast<u32>(chan);
            request.axis = static_cast<u32>(axis);
            request.value = val;
        }

        const std::string liveMode = getLiveSelectionMode(state);
        if (!explicitIds && !editPivot && liveMode != "object" && !state->selectedComponents.empty()) {
            if (roots.size() != 1u) return {false, "Select one component owner", {}, "INVALID_ARGUMENT"};
            const EntityId compOwner = roots[0];
            const u32 cSl = scene.toDense(compOwner);
            const EntityKind ck = scene.kinds()[cSl];
            const bool move = ch == "position" || (reqPos && !reqRot && !reqSz);
            Mat4d localDelta = Mat4d::identity();
            bool changed = false;

            // The host supplies selected points in metres. Use the same millimetre
            // pose and delta path as the property controls and GPU selection.
            const auto measureComponents = [&](u32 owner, const auto& vertices, auto point) -> CommandResult {
                const auto& world = scene.worldTransforms()[owner];
                Mat4d inv;
                if (!tryInverseAffine(world, inv)) return {false, "Invalid component transform", {}, "INVALID_ARGUMENT"};
                const auto basis = worldSpace ? Mat4d::identity() : Mat4d::rigidFrame(world);
                const Mat4d inBasis = Mat4d::inverseAffine(basis);
                const auto measure = [&](const Mat4d& placement) {
                    constexpr f64 inf = std::numeric_limits<f64>::infinity();
                    Vec3d lo{inf, inf, inf}, hi{-inf, -inf, -inf}, bLo = lo, bHi = hi;
                    const auto include = [](Vec3d& low, Vec3d& high, Vec3d p) {
                        low.x = std::min(low.x, p.x); low.y = std::min(low.y, p.y); low.z = std::min(low.z, p.z);
                        high.x = std::max(high.x, p.x); high.y = std::max(high.y, p.y); high.z = std::max(high.z, p.z);
                    };
                    const auto localToBasis = Mat4d::mulAffine(inBasis, placement);
                    f64 rest = 0;
                    for (u32 i : vertices) {
                        const auto p = point(i);
                        include(lo, hi, placement.transformPoint(p));
                        if (!worldSpace) include(bLo, bHi, localToBasis.transformPoint(p));
                        rest = std::max({rest, std::abs(p.x), std::abs(p.y), std::abs(p.z)});
                    }
                    CoordPoseRequest coords{};
                    coords.flags = worldSpace ? kPoseWorldSpace : kPoseHasLeadOrientation | kPoseHasRefWorld;
                    coords.leadWorld = coords.refWorld = scene.worldFrames()[owner].packedMm();
                    coords.boundsCenterMm = (lo + hi) * 500.0;
                    const Vec3d span = (hi - lo) * 1000.0;
                    request.currentSizeMm = worldSpace ? span : (bHi - bLo) * 1000.0;
                    request.spec.minScaleFloorMm = minimumScaleSize(rest * 1000.0, std::max({span.x, span.y, span.z}));
                    return computeCoordPose(coords, request.pose);
                };
                auto st = measure(world);
                WorldDelta delta{};
                if (st == Status::Ok) st = buildTransformDelta(request, apply, delta);
                if (st == Status::Ok) {
                    const auto d = SceneFrame::fromMm(delta.delta).metres();
                    const auto next = Mat4d::mulAffine(d, world);
                    localDelta = Mat4d::mulAffine(inv, next);
                    if (!localDelta.finite()) return {false, "Component transform overflow", {}, "INVALID_ARGUMENT"};
                    changed = true;
                    st = measure(next);
                }
                if (st != Status::Ok && st != Status::Unchanged)
                    return {false, ObjectTransform::statusError(st), {}, "INVALID_ARGUMENT"};
                return CommandResult::fields({{"position", reply::xyz(request.pose.positionMm)},
                    {"rotation", reply::xyz(request.pose.rotationDeg)}, {"size", reply::xyz(request.currentSizeMm)}}, compOwner);
            };

            // Case 1: Editable polygon Mesh component transform
            if (ck == EntityKind::Mesh) {
                if (!meshes) return {false, "Mesh component transform unavailable without GPU host", {}, "UNAVAILABLE"};
                const u32 mi = scene.meshIndices()[cSl];
                if (mi < meshes->size() && !(*meshes)[mi].positions.empty()) {
                    CanonicalMesh& cm = (*meshes)[mi];
                    const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
                    const u32 nVerts = topo.logicalVertexCount();
                    const u32 nTris  = static_cast<u32>(cm.indices.size() / 3u);
                    mesh_edit::ComponentSelection csel{};
                    csel.meshIndex = mi;
                    const mesh_edit::EditMode em =
                        (liveMode == "vertex") ? mesh_edit::EditMode::Vertex
                      : (liveMode == "edge") ? mesh_edit::EditMode::Edge
                                             : mesh_edit::EditMode::Polygon;
                    for (const auto& tok : state->selectedComponents) {
                        if (em == mesh_edit::EditMode::Edge) {
                            const size_t col = tok.find(':');
                            if (col != std::string::npos) {
                                const long a = std::strtol(tok.substr(0, col).c_str(), nullptr, 10);
                                const long b = std::strtol(tok.substr(col + 1).c_str(), nullptr, 10);
                                if (a >= 0 && b >= 0 && a != b && static_cast<u32>(a) < nVerts && static_cast<u32>(b) < nVerts) {
                                    csel.edges.push_back(mesh_edit::EdgeKey::make(static_cast<u32>(a), static_cast<u32>(b)));
                                }
                            }
                        } else {
                            char* ep = nullptr;
                            const long idx = std::strtol(tok.c_str(), &ep, 10);
                            if (ep && *ep == '\0' && idx >= 0) {
                                if (em == mesh_edit::EditMode::Vertex && static_cast<u32>(idx) < nVerts) csel.vertices.push_back(static_cast<u32>(idx));
                                else if (em == mesh_edit::EditMode::Polygon && static_cast<u32>(idx) < nTris) csel.faces.push_back(static_cast<u32>(idx));
                            }
                        }
                    }
                    const auto affectedVerts = csel.affectedLogicalVertices(cm, topo, em);
                    if (!affectedVerts.empty()) {
                        auto result = measureComponents(cSl, affectedVerts, [&](u32 lv) {
                            const auto& p = topo.logicalPositions[lv];
                            return Vec3d{p.x, p.y, p.z};
                        });
                        if (!result.ok) return result;
                        if (changed) {
                            const CompSelSnap beforeSel = captureCompSel();
                            CanonicalMesh before = cm;
                            CanonicalMesh working = before;
                            std::optional<std::vector<MaterialFaceTag>> beforeMatTags;
                            if (const auto* curTags = scene.materialTags(compOwner); curTags && !curTags->empty()) {
                                beforeMatTags = *curTags;
                            }
                            const std::vector<Vec3f> beforePositions = working.positions;
                            const bool singleVertMove = (move && em == mesh_edit::EditMode::Vertex && csel.vertices.size() == 1u);
                            std::vector<u32> movedAliases;
                            if (singleVertMove) movedAliases = topo.logicalToAliases[csel.vertices[0]];

                            for (u32 lv : affectedVerts) {
                                if (lv >= topo.logicalToAliases.size()) continue;
                                for (u32 aliasIdx : topo.logicalToAliases[lv]) {
                                    if (aliasIdx >= beforePositions.size()) continue;
                                    const Vec3f bp = beforePositions[aliasIdx];
                                    const Vec3f nf = localDelta.transformPoint({bp.x, bp.y, bp.z}).toFloat();
                                    if (!std::isfinite(nf.x) || !std::isfinite(nf.y) || !std::isfinite(nf.z)) {
                                        return {false, "Component transform overflowed Float32 range", {}, "INVALID_ARGUMENT"};
                                    }
                                }
                            }
                            mesh_edit::applyLogicalVertexDelta(working, topo, affectedVerts, beforePositions, localDelta);
                            for (const Vec3f& wp : working.positions) {
                                if (!std::isfinite(wp.x) || !std::isfinite(wp.y) || !std::isfinite(wp.z)) {
                                    return {false, "Component transform overflowed Float32 range", {}, "INVALID_ARGUMENT"};
                                }
                            }
                            working.recomputeBounds();
                            if (!std::isfinite(working.sphere.r) || !std::isfinite(working.sphere.x) ||
                                !std::isfinite(working.sphere.y) || !std::isfinite(working.sphere.z)) {
                                return {false, "Component transform overflowed Float32 range", {}, "INVALID_ARGUMENT"};
                            }

                            if (singleVertMove) {
                                const f32 weldTol = std::max(working.sphere.r * 1e-4f, 1e-4f);
                                std::vector<u32> oldToNewTri;
                                const u32 destLv = mesh_edit::autoWeldSingleVertex(working, csel.vertices[0], weldTol, movedAliases, &oldToNewTri);
                                if (destLv != kInvalidU32) {
                                    state->selectedComponents = {std::to_string(destLv)};
                                    if (!oldToNewTri.empty() && beforeMatTags.has_value()) {
                                        std::vector<i32> srcMap(working.indices.size() / 3u, -1);
                                        for (size_t oldFi = 0; oldFi < oldToNewTri.size(); ++oldFi) {
                                            const u32 nfi = oldToNewTri[oldFi];
                                            if (nfi < srcMap.size()) srcMap[nfi] = static_cast<i32>(oldFi);
                                        }
                                        scene.remapEntityMaterialFaceTagsBySourceFaces(compOwner, srcMap);
                                    }
                                }
                            }
                            mesh_edit::recomputeCreaseNormalsPreservingUvs(working);
                            working.recomputeBounds();
                            u32 targetMi = mi;
                            if (isMeshSlotShared(scene, compOwner, mi)) {
                                targetMi = static_cast<u32>(meshes->size());
                                meshes->push_back(std::move(working));
                            } else {
                                (*meshes)[mi] = std::move(working);
                            }
                            scene.setMeshIndex(compOwner, targetMi, (*meshes)[targetMi].sphere);
                            syncLiveComponentSelection(scene, state);
                            commitMeshUndo(compOwner, targetMi, std::move(before), "Transform Component",
                                           beforeSel, captureCompSel(), std::move(beforeMatTags), true, mi);
                        }
                        return result;
                    }
                }
            }

            // Case 2: Editable Spline component transform (with single-vertex Auto-Weld preserving curved lobes!)
            const auto [splineEid, curSd] = resolveEditableSpline(compOwner);
            if (curSd != nullptr && (ck == EntityKind::Spline || ck == EntityKind::SplinePatch)) {
                const u32 spSl = scene.toDense(splineEid);
                const auto& cage = curSd->cage;
                spline_edit::SplineSelection ssel{};
                for (const auto& tok : state->selectedComponents) {
                    if (liveMode == "vertex") {
                        for (u32 vi = 0; vi < static_cast<u32>(cage.vertices.size()); ++vi) {
                            const std::string vk = cage.vertices[vi].id.empty() ? ("v" + std::to_string(vi)) : cage.vertices[vi].id;
                            if (vk == tok || std::to_string(vi) == tok) { ssel.vertices.push_back(vi); break; }
                        }
                    } else if (liveMode == "edge") {
                        for (u32 si = 0; si < static_cast<u32>(cage.segments.size()); ++si) {
                            const std::string sk = cage.segments[si].id.empty() ? ("e" + std::to_string(si)) : cage.segments[si].id;
                            if (sk == tok || std::to_string(si) == tok) { ssel.segments.push_back(si); break; }
                        }
                    }
                }
                const auto affVerts = ssel.affectedVertices(cage);
                if (!affVerts.empty()) {
                    auto result = measureComponents(spSl, affVerts, [&](u32 i) { return cage.vertices[i].pos; });
                    if (!result.ok) return result;
                    if (changed) {
                        const CompSelSnap beforeSel = captureCompSel();
                        const EntityKind beforeSpKind = scene.kinds()[spSl];
                        std::optional<parametric::ParamSplineDesc> beforeSpParamDesc;
                        if (beforeSpKind == EntityKind::ParamSpline) {
                            if (const auto* pd = scene.paramSplineDesc(splineEid)) beforeSpParamDesc = *pd;
                        }
                        const SplineNodeData beforeSd = *curSd;
                        SplineNodeData nextSd = beforeSd;
                        spline_edit::ControlDrag controls;
                        if (!controls.bind(nextSd.cage, ssel) || !controls.apply(nextSd.cage, localDelta))
                            return {false, "Invalid spline component selection", {}, "INVALID_ARGUMENT"};
                        for (const auto& sv : nextSd.cage.vertices) {
                            if (!std::isfinite(sv.pos.x) || !std::isfinite(sv.pos.y) || !std::isfinite(sv.pos.z)) {
                                return {false, "Spline component transform produced non-finite coordinates", {}, "INVALID_ARGUMENT"};
                            }
                        }
                        for (const auto& sg : nextSd.cage.segments) {
                            if (!std::isfinite(sg.ha.x) || !std::isfinite(sg.ha.y) || !std::isfinite(sg.ha.z) ||
                                !std::isfinite(sg.hb.x) || !std::isfinite(sg.hb.y) || !std::isfinite(sg.hb.z)) {
                                return {false, "Spline component transform produced non-finite handles", {}, "INVALID_ARGUMENT"};
                            }
                        }

                        if (move && liveMode == "vertex" && ssel.vertices.size() == 1u) {
                            const u32 destV = spline_edit::autoWeldSplineVertex(nextSd.cage, ssel.vertices[0]);
                            if (destV != kInvalidU32 && destV < nextSd.cage.vertices.size()) {
                                state->selectedComponents = {nextSd.cage.vertices[destV].id};
                            }
                        }
                        scene.setSplineData(splineEid, nextSd, false);
                        syncLiveComponentSelection(scene, state);
                        scene.markCadDirty();
                        if (meshes) scene.publishCad(*meshes);
                        const CompSelSnap afterSel = captureCompSel();
                        auto restoreCompSelFn = makeRestoreCompSel(scene, state);
                        const Guid128 spGuid = scene.guids()[spSl];
                        HistoryEntry he{};
                        he.label = "Transform Spline Component";
                        HistoryCustomOp op{};
                        op.approxBytes = 2048u;
                        const SceneStore* origScene = &scene;
                        op.sceneUndoFn = [origScene, meshes, restoreCompSelFn, spGuid, beforeSd, beforeSpKind, beforeSpParamDesc, beforeSel](SceneStore& self) {
                            if (EntityId eid = self.findByGuid(spGuid); eid.isValid() && self.isAlive(eid)) {
                                self.restoreSplineDataNoUndo(eid, beforeSd, beforeSpKind, beforeSpParamDesc);
                                self.markCadDirty();
                                if (&self == origScene && meshes && self.hasCadGenerators()) {
                                    self.publishCad(*meshes);
                                }
                            }
                            restoreCompSelFn(self, beforeSel);
                        };
                        op.sceneRedoFn = [origScene, meshes, restoreCompSelFn, spGuid, nextSd, afterSel](SceneStore& self) {
                            if (EntityId eid = self.findByGuid(spGuid); eid.isValid() && self.isAlive(eid)) {
                                self.setSplineData(eid, nextSd, false);
                                self.markCadDirty();
                                if (&self == origScene && meshes && self.hasCadGenerators()) {
                                    self.publishCad(*meshes);
                                }
                            }
                            restoreCompSelFn(self, afterSel);
                        };
                        he.ops.push_back(std::move(op));
                        scene.commitHistory(std::move(he));
                    }
                    return result;
                }
            }
            return {false, "Select editable components first", {}, "NO_SELECTION"};
        }

        ObjectTransform edit(scene, meshes, roots, worldSpace, !explicitIds);
        if (!edit.poseOk) return {false, "Invalid coordinate frame"};
        const EntityId lead = roots.front();
        if (ch == "position" && !editPivot && !edit.symActive && roots.size() == 1 && scene.kinds()[edit.leadSl] != EntityKind::Camera) {
            // Keep the single-axis millimetre write on the portable precision path.
            if (!scene.setObjectPositionMm(lead, static_cast<u32>(axis), val, !worldSpace, true))
                return {false, "Invalid position or parent frame", {}, "INVALID_ARGUMENT"};
        } else {
            request.pose = edit.pose;
            if (reqSz || ch == "size") {
                f64 rest = 0, span = 0;
                request.currentSizeMm = edit.measureSizeMm(edit.basis, &rest, &span);
                request.spec.minScaleFloorMm = minimumScaleSize(rest, span);
            }
            WorldDelta wd{};
            const auto st = buildTransformDelta(request, apply, wd);
            if (st != Status::Ok && st != Status::Unchanged) return {false, ObjectTransform::statusError(st)};
            if (st == Status::Ok) {
                if (auto error = edit.stageWorldDelta(wd, editPivot)) return {false, error};
            }
        }
        if (explicitIds) {
            scene.setSelectionWithPrimary(*explicitIds, explicitIds->front());
            setLiveSelectionMode(state, "object");
            state->selectionScope = "objects";
            state->selectedComponents.clear();
            state->pivotEdit = false;
            state->coordSpace = worldSpace ? "world" : "object";
        }
        return edit.commit(jobs);
    };
    bus.registerCommand(Operation::TransformApply,
        numericTransform);
    bus.registerCommand(Operation::Transform,
        numericTransform);

    bus.registerCommand(Operation::TransformSetLiveBatch,
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const ValueArgument itemsStr{args, "items"};
            if (!itemsStr || itemsStr.emptyText()) return {false, "items must be a non-empty JSON array"};
            std::string coords = "local";
            if (const auto* cArg = CommandBus::getArg<std::string>(args, "coordinates"); cArg && !cArg->empty()) {
                coords = toLowerCopy(*cArg);
                if (coords != "local" && coords != "world") return {false, "coordinates must be 'local' or 'world'"};
            }
            const bool worldSpace = (coords == "world");

            const auto& itemsJ = itemsStr.value();
            if (itemsJ.kind != FrameValue::Kind::Array ||
                itemsJ.arrayVal.empty()) {
                return {false, "Expected a nonempty array of transform items"};
            }

            auto readVec3 = [](const FrameValue* j, Vec3d& out) -> bool {
                if (!j || j->kind != FrameValue::Kind::Array || j->arrayVal.size() != 3u) return false;
                for (size_t k = 0; k < 3u; ++k) {
                    if (j->arrayVal[k].kind != FrameValue::Kind::Double || !std::isfinite(j->arrayVal[k].dblVal)) return false;
                }
                out = {j->arrayVal[0].dblVal, j->arrayVal[1].dblVal, j->arrayVal[2].dblVal};
                return true;
            };

            JobSystem jobs(1);
            if (worldSpace) scene.evaluateHierarchy(jobs);

            using namespace editor::transform;
            std::vector<EntityId> nodeIds;
            std::unordered_map<u32, u32> slotToNode;
            auto ensureNode = [&](EntityId eid) -> u32 {
                const u32 sl = scene.toDense(eid);
                auto [it, inserted] = slotToNode.try_emplace(sl, static_cast<u32>(nodeIds.size()));
                if (inserted) nodeIds.push_back(eid);
                return it->second;
            };
            auto includeAncestorsAndDescendants = [&](EntityId eid) {
                ensureNode(eid);
                u32 curSl = scene.parentSlots()[scene.toDense(eid)];
                while (curSl != kInvalidU32 && scene.kinds()[curSl] != EntityKind::Cloner) {
                    ensureNode(scene.entityIds()[curSl]);
                    curSl = scene.parentSlots()[curSl];
                }
                std::vector<EntityId> stack;
                for (EntityId ch : scene.childrenOf(eid)) stack.push_back(ch);
                while (!stack.empty()) {
                    const EntityId cur = stack.back();
                    stack.pop_back();
                    if (!scene.isAlive(cur)) continue;
                    const u32 cSl = scene.toDense(cur);
                    const u32 cpSl = scene.parentSlots()[cSl];
                    if (cpSl == kInvalidU32 || scene.kinds()[cpSl] == EntityKind::Cloner) continue;
                    ensureNode(cur);
                    if (scene.kinds()[cSl] != EntityKind::Cloner) {
                        for (EntityId ch : scene.childrenOf(cur)) stack.push_back(ch);
                    }
                }
            };

            std::vector<LiveBatchItem> batchItems;
            batchItems.reserve(itemsJ.arrayVal.size());
            EntityId firstId = EntityId::invalid();

            for (const FrameValue& item : itemsJ.arrayVal) {
                if (item.kind != FrameValue::Kind::Object) return {false, "Each item must be an object"};
                const FrameValue* idJ = item.findKey("id");
                if (!idJ || idJ->kind != FrameValue::Kind::String || idJ->strVal.empty()) {
                    return {false, "Each item requires a valid string id"};
                }
                const EntityId eid = resolveArgumentOwner(scene, idJ->strVal);
                if (!eid.isValid() || !scene.isAlive(eid)) {
                    return {false, "Unknown entity id: " + idJ->strVal};
                }
                if (!firstId.isValid()) firstId = eid;
                const FrameValue* matJ = item.findKey("matrix");
                const FrameValue* posJ = item.findKey("position");
                const FrameValue* rotJ = item.findKey("rotation");
                const FrameValue* sclJ = item.findKey("scale");
                if (!matJ && !posJ && !rotJ && !sclJ) {
                    return {false, "Each item requires matrix, position, rotation, or scale"};
                }

                includeAncestorsAndDescendants(eid);
                LiveBatchItem li{};
                li.nodeIndex = slotToNode.at(scene.toDense(eid));
                if (matJ) {
                    if (matJ->kind != FrameValue::Kind::Array || matJ->arrayVal.size() != 16u) {
                        return {false, "matrix must be a 16-element numeric array"};
                    }
                    for (size_t k = 0; k < 16u; ++k) {
                        if (matJ->arrayVal[k].kind != FrameValue::Kind::Double || !std::isfinite(matJ->arrayVal[k].dblVal)) {
                            return {false, "matrix elements must be finite numbers"};
                        }
                        li.matrix[k] = matJ->arrayVal[k].dblVal;
                    }
                    if (std::abs(li.matrix[3]) > 1e-9 || std::abs(li.matrix[7]) > 1e-9 ||
                        std::abs(li.matrix[11]) > 1e-9 || std::abs(li.matrix[15] - 1.0) > 1e-9) {
                        return {false, "matrix must be a valid column-major 4x4 affine matrix"};
                    }
                    li.flags |= kLiveHasMatrix;
                } else {
                    if (posJ) {
                        if (!readVec3(posJ, li.positionMm)) return {false, "position must be a finite 3-vector in mm"};
                        li.flags |= kLiveHasPosition;
                    }
                    if (rotJ) {
                        if (!readVec3(rotJ, li.rotationDeg)) return {false, "rotation must be a finite 3-vector in degrees"};
                        li.flags |= kLiveHasRotation;
                    }
                    if (sclJ) {
                        if (!readVec3(sclJ, li.scale) || li.scale.x <= 0.0 || li.scale.y <= 0.0 || li.scale.z <= 0.0) {
                            return {false, "scale must be a 3-vector of positive finite numbers"};
                        }
                        li.flags |= kLiveHasScale;
                    }
                }
                batchItems.push_back(li);
            }

            std::vector<LiveBatchNode> batchNodes(nodeIds.size());
            for (size_t i = 0; i < nodeIds.size(); ++i) {
                const u32 sl = scene.toDense(nodeIds[i]);
                const u32 pSl = scene.parentSlots()[sl];
                u32 txParent = kInvalidU32;
                if (pSl != kInvalidU32 && scene.kinds()[pSl] != EntityKind::Cloner) {
                    if (auto it = slotToNode.find(pSl); it != slotToNode.end()) txParent = it->second;
                }
                batchNodes[i].txParent = txParent;
                batchNodes[i].local    = scene.localFrames()[sl].packedMm();
                batchNodes[i].world    = scene.liveWorldFrame(sl).packedMm();
            }

            const Status st = planLiveBatch(batchNodes, batchItems, worldSpace);
            if (st != Status::Ok && st != Status::Unchanged) {
                return {false, ObjectTransform::statusError(st)};
            }
            for (size_t i = 0; i < nodeIds.size(); ++i) {
                if (!(batchNodes[i].flags & kLiveUpdated)) continue;
                scene.applyLivePose(nodeIds[i], SceneFrame::fromMm(batchNodes[i].local));
            }
            scene.evaluateHierarchy(jobs);
            if (!meshes && state->effects && !batchItems.empty()) {
                state->effects->emitPostEffect(HostNotice::NotifyProgramTransform, reply::object());
            }

            return CommandResult::fields({{"updated", batchItems.size()}, {"coordinates", coords}}, firstId);
        });

    // =========================================================================
    // 4. Geometry, Mesh, Spline & Instances (16 canonical tools — exact Web schemas)
    // =========================================================================
    struct PendingWebBevel {
        std::string  reqHex;
        reply::Value report;
    };
    bus.registerCommand(Operation::GeometryBevel,
        [&scene, meshes, state, readDouble, captureCompSel,
         pendingBevel = std::optional<PendingWebBevel>{}](const CommandArgs& args) mutable -> CommandResult {
            if (!meshes && state->effects) {
                const EntityId reqId = *CommandBus::getArg<EntityId>(args, "id");
                if (!reqId.isValid() || !scene.isAlive(reqId)) {
                    return {false, "Entity not alive", {}, "NOT_FOUND"};
                }
                const ValueArgument vs{args, "vertices"};
                const ValueArgument es{args, "edges"};
                const bool hasExplicitVerts = vs && !vs.emptyText();
                const bool hasExplicitEdges = es && !es.emptyText();
                if (hasExplicitVerts && hasExplicitEdges) {
                    return {false, "Choose either vertices or edges", {}, "INVALID_ARGUMENT"};
                }
                const f64 sizeVal = readDouble(args, "size", std::numeric_limits<f64>::quiet_NaN());
                if (!std::isfinite(sizeVal) || sizeVal < 0.0) {
                    return {false, "Bevel size must be nonnegative", {}, "INVALID_ARGUMENT"};
                }
                const bool round = CommandBus::getArg<bool>(args, "round") ? *CommandBus::getArg<bool>(args, "round") : true;
                const u32 reqSl = scene.toDense(reqId);
                const EntityKind reqKind = scene.kinds()[reqSl];
                if (reqKind != EntityKind::Spline && reqKind != EntityKind::SplinePatch) {
                    return {false, "Bevel requires an editable spline cage", {}, "UNSUPPORTED"};
                }
                const std::string reqHex = scene.guids()[reqSl].toHex();
                auto* fx = state->effects;
                const u32 querySlot = fx->nextRequestSlot();
                auto* queryRep = fx->replyFor(querySlot);
                if (!queryRep) {
                    pendingBevel.reset();
                    fx->queueRequest(querySlot, reply::record({
                        {"phase", "query"},
                        {"id", reqHex}
                    }));
                    return CommandResult::suspendForHostEffects();
                }
                if (!queryRep->ok) {
                    pendingBevel.reset();
                    return finishHostReply(*queryRep);
                }
                const u32 applySlot = fx->nextRequestSlot();
                if (auto* applyRep = fx->replyFor(applySlot)) {
                    auto saved = std::move(pendingBevel);
                    pendingBevel.reset();
                    if (!applyRep->ok) return finishHostReply(*applyRep);
                    if (!saved) return {false, "Missing pending geometry.bevel state", {}, "COMMAND_FAILED"};
                    return CommandResult::fields({
                        {"id", std::move(saved->reqHex)},
                        {"report", std::move(saved->report)},
                        {"object", std::move(applyRep->data)}
                    }, reqId);
                }
                const auto cageBytes = hostReplySplineBytes(*queryRep);
                if (cageBytes.empty()) {
                    return {false, "Bevel requires an editable spline cage", {}, "UNSUPPORTED"};
                }
                SplineAuthoringBlob decodedBlob{};
                std::string decErr;
                if (!decodeSplineBlob(cageBytes, decodedBlob, &decErr) || !decodedBlob.data) {
                    return {false, decErr.empty() ? "Invalid spline cage payload" : decErr, {}, "INVALID_ARGUMENT"};
                }
                SplineCageData cage = std::move(*decodedBlob.data);
                spline_edit::ensureCanonicalCageIds(cage);

                std::unordered_map<std::string_view, u32> vById, sById;
                vById.reserve(cage.vertices.size() * 2u + 1u);
                for (u32 i = 0; i < static_cast<u32>(cage.vertices.size()); ++i) vById.emplace(cage.vertices[i].id, i);
                sById.reserve(cage.segments.size() * 2u + 1u);
                for (u32 i = 0; i < static_cast<u32>(cage.segments.size()); ++i) sById.emplace(cage.segments[i].id, i);

                std::vector<u32> reqVerts, reqEdges;
                if (hasExplicitVerts) {
                    const auto& arr = vs.value();
                    if (arr.kind == FrameValue::Kind::Array) {
                        for (const auto& el : arr.arrayVal) {
                            i64 iv = -1;
                            if (exactIndex(el, iv)) {
                                if (iv < 0 || static_cast<size_t>(iv) >= cage.vertices.size())
                                    return {false, "Choose valid spline vertices", {}, "INVALID_ARGUMENT"};
                                reqVerts.push_back(static_cast<u32>(iv));
                            } else if (el.kind == FrameValue::Kind::String) {
                                const auto it = vById.find(el.strVal);
                                if (it == vById.end()) return {false, "Choose valid spline vertices", {}, "INVALID_ARGUMENT"};
                                reqVerts.push_back(it->second);
                            } else {
                                return {false, "Choose valid spline vertices", {}, "INVALID_ARGUMENT"};
                            }
                        }
                    } else {
                        return {false, "Choose valid spline vertices", {}, "INVALID_ARGUMENT"};
                    }
                }
                if (hasExplicitEdges) {
                    const auto& arr = es.value();
                    if (arr.kind == FrameValue::Kind::Array) {
                        for (const auto& el : arr.arrayVal) {
                            i64 iv = -1;
                            if (exactIndex(el, iv)) {
                                if (iv < 0 || static_cast<size_t>(iv) >= cage.segments.size())
                                    return {false, "Choose valid spline edges", {}, "INVALID_ARGUMENT"};
                                reqEdges.push_back(static_cast<u32>(iv));
                            } else if (el.kind == FrameValue::Kind::String) {
                                const auto it = sById.find(el.strVal);
                                if (it == sById.end()) return {false, "Choose valid spline edges", {}, "INVALID_ARGUMENT"};
                                reqEdges.push_back(it->second);
                            } else {
                                return {false, "Choose valid spline edges", {}, "INVALID_ARGUMENT"};
                            }
                        }
                    } else {
                        return {false, "Choose valid spline edges", {}, "INVALID_ARGUMENT"};
                    }
                }

                std::vector<std::string> rawSel;
                if (!readHostStringArrayStrict(queryRep->data.findKey("selection"), rawSel)) {
                    return {false, "Invalid bevel selection state", {}, "COMMAND_FAILED"};
                }
                std::vector<u32> selVerts, selSegs, selCells;
                for (const auto& tok : rawSel) {
                    if (const auto it = vById.find(tok); it != vById.end()) selVerts.push_back(it->second);
                    else if (const auto itS = sById.find(tok); itS != sById.end()) selSegs.push_back(itS->second);
                    else if (const auto ci = splineCellIndex(tok); ci) selCells.push_back(*ci);
                }

                std::vector<SplineCell> resolvedCells;
                if (!selCells.empty()) {
                    cage_resolver::ResolveResult resolved{};
                    if (cage_resolver::resolveCage(cage, cage_resolver::ResolveOptions{}, resolved, nullptr)) {
                        resolvedCells.reserve(resolved.fills.size());
                        for (auto& fill : resolved.fills) {
                            resolvedCells.push_back({std::move(fill.loops)});
                        }
                    }
                }
                const auto topo = spline_ops::buildCageTopology(cage, resolvedCells);
                const bool morphLocked = queryRep->data.getBool("morphLocked", false);
                const bool isStandaloneSpline = queryRep->data.getBool("isStandaloneSpline", reqKind == EntityKind::Spline);
                const bool parentIsPatch = queryRep->data.getBool("parentIsPatch", false);

                spline_ops::BevelOpPlan plan{};
                std::string planErr;
                const auto pst = spline_ops::planSplineBevel(
                    topo.view(), morphLocked, isStandaloneSpline, parentIsPatch,
                    sizeVal, round, hasExplicitVerts, reqVerts, hasExplicitEdges, reqEdges,
                    selVerts, selSegs, selCells, plan, &planErr);
                if (pst != spline_ops::Status::Ok && pst != spline_ops::Status::NoOp) {
                    return {false, planErr.empty() ? "Invalid geometry.bevel arguments" : planErr, {}, spline_ops::statusErrorCode(pst)};
                }
                if (pst == spline_ops::Status::NoOp) {
                    reply::Value objVal{};
                    if (auto* obj = queryRep->data.findKeyMut("object"); obj && obj->isObject()) {
                        objVal = std::move(*obj);
                    }
                    return CommandResult::fields({
                        {"id", reqHex},
                        {"report", reply::record({{"amount", 0.0}})},
                        {"object", std::move(objVal)}
                    }, reqId);
                }

                spline_bevel::BevelArgs bargs{};
                bargs.curve = plan.curve;
                bargs.size  = plan.sizeMm;
                bargs.round = plan.round;
                if (plan.curve) {
                    bargs.vertices.reserve(plan.vertices.size());
                    for (u32 vi : plan.vertices) bargs.vertices.push_back(cage.vertices[vi].id);
                } else {
                    bargs.edges.reserve(plan.edges.size());
                    for (u32 ei : plan.edges) bargs.edges.push_back(cage.segments[ei].id);
                }

                spline_bevel::BevelResult bres{};
                std::string berr;
                if (!spline_bevel::bevelCage(cage, bargs, bres, &berr)) {
                    return {false, berr.empty() ? "Spline bevel failed" : berr, {}, "INVALID_ARGUMENT"};
                }

                auto report = bres.report.curve
                    ? reply::record({
                        {"curve", true},
                        {"amount", bres.report.amount},
                        {"limit", bres.report.limit},
                        {"vertices", bres.report.vertices},
                        {"edges", bres.report.edges}
                    })
                    : reply::record({
                        {"amount", bres.report.amount},
                        {"limit", bres.report.limit},
                        {"edges", bres.report.edges},
                        {"faces", bres.report.faces}
                    });

                std::vector<std::string> nextSelection;
                if (bres.report.curve) {
                    nextSelection = std::move(bres.selection);
                } else if (!rawSel.empty()) {
                    std::unordered_set<std::string_view> aliveV;
                    aliveV.reserve(bres.data.vertices.size() * 2u + 1u);
                    for (const auto& v : bres.data.vertices) aliveV.insert(v.id);
                    for (const auto& k : rawSel) {
                        if (aliveV.contains(k)) nextSelection.push_back(k);
                    }
                }

                std::vector<u8> outBlob;
                std::string encErr;
                if (!encodeSplineBlob(decodedBlob.type, {}, &bres.data, 1.0, outBlob, &encErr)) {
                    return {false, encErr.empty() ? "Failed to encode bevelled spline cage" : encErr, {}, "COMMAND_FAILED"};
                }
                std::string srcHex = queryRep->data.getString("sourceId");
                if (srcHex.empty()) srcHex = reqHex;
                pendingBevel = PendingWebBevel{reqHex, std::move(report)};
                fx->queueRequest(applySlot, reply::record({
                    {"phase", "apply"},
                    {"id", reqHex},
                    {"sourceId", srcHex},
                    {"selection", reply::list(nextSelection)}
                }), std::move(outBlob));
                return CommandResult::suspendForHostEffects();
            }
            const EntityId reqId = *CommandBus::getArg<EntityId>(args, "id");
            if (!reqId.isValid() || !scene.isAlive(reqId)) return {false, "Entity not alive"};
            const f64 sizeVal = readDouble(args, "size", std::numeric_limits<f64>::quiet_NaN());
            const bool round = CommandBus::getArg<bool>(args, "round") ? *CommandBus::getArg<bool>(args, "round") : true;

            EntityId id = reqId;
            const SplineNodeData* sd = scene.splineData(reqId);
            if (!sd && scene.kinds()[scene.toDense(reqId)] == EntityKind::SplinePatch) {
                for (EntityId ch : scene.childrenOf(reqId)) {
                    if (const auto* csd = scene.splineData(ch)) { id = ch; sd = csd; break; }
                }
            }
            if (!sd) {
                return {false, "Bevel requires an editable spline cage", {}, "UNSUPPORTED"};
            }

            const bool morphLocked = morphTopologyLocked(scene, id);

            SplineNodeData next = *sd;
            spline_edit::ensureCanonicalCageIds(next.cage);

            std::unordered_map<std::string_view, u32> vById, sById;
            vById.reserve(next.cage.vertices.size() * 2u + 1u);
            for (u32 i = 0; i < next.cage.vertices.size(); ++i) vById.emplace(next.cage.vertices[i].id, i);
            sById.reserve(next.cage.segments.size() * 2u + 1u);
            for (u32 i = 0; i < next.cage.segments.size(); ++i) sById.emplace(next.cage.segments[i].id, i);

            std::vector<u32> reqVerts, reqEdges;
            bool hasExplicitVerts = false, hasExplicitEdges = false;
            if (const ValueArgument vs{args, "vertices"}; vs && !vs.emptyText()) {
                hasExplicitVerts = true;
                const auto& arr = vs.value();
                if (arr.kind == FrameValue::Kind::Array) {
                    for (const auto& el : arr.arrayVal) {
                        i64 iv = -1;
                        if (exactIndex(el, iv)) {
                            if (iv < 0 || static_cast<size_t>(iv) >= next.cage.vertices.size())
                                return {false, "Choose valid spline vertices", {}, "INVALID_ARGUMENT"};
                            reqVerts.push_back(static_cast<u32>(iv));
                        } else if (el.kind == FrameValue::Kind::String) {
                            auto it = vById.find(el.strVal);
                            if (it == vById.end()) return {false, "Choose valid spline vertices", {}, "INVALID_ARGUMENT"};
                            reqVerts.push_back(it->second);
                        } else {
                            return {false, "Choose valid spline vertices", {}, "INVALID_ARGUMENT"};
                        }
                    }
                } else {
                    const auto nums = vs.numbers();
                    if (nums.empty()) return {false, "Choose valid spline vertices", {}, "INVALID_ARGUMENT"};
                    for (f64 n : nums) {
                        if (!std::isfinite(n) || std::trunc(n) != n || n < 0.0 ||
                            n >= static_cast<f64>(next.cage.vertices.size()))
                            return {false, "Choose valid spline vertices", {}, "INVALID_ARGUMENT"};
                        reqVerts.push_back(static_cast<u32>(n));
                    }
                }
            }
            if (const ValueArgument es{args, "edges"}; es && !es.emptyText()) {
                hasExplicitEdges = true;
                const auto& arr = es.value();
                if (arr.kind == FrameValue::Kind::Array) {
                    for (const auto& el : arr.arrayVal) {
                        i64 iv = -1;
                        if (exactIndex(el, iv)) {
                            if (iv < 0 || static_cast<size_t>(iv) >= next.cage.segments.size())
                                return {false, "Choose valid spline edges", {}, "INVALID_ARGUMENT"};
                            reqEdges.push_back(static_cast<u32>(iv));
                        } else if (el.kind == FrameValue::Kind::String) {
                            auto it = sById.find(el.strVal);
                            if (it == sById.end()) return {false, "Choose valid spline edges", {}, "INVALID_ARGUMENT"};
                            reqEdges.push_back(it->second);
                        } else {
                            return {false, "Choose valid spline edges", {}, "INVALID_ARGUMENT"};
                        }
                    }
                } else {
                    const auto nums = es.numbers();
                    if (nums.empty()) return {false, "Choose valid spline edges", {}, "INVALID_ARGUMENT"};
                    for (f64 n : nums) {
                        if (!std::isfinite(n) || std::trunc(n) != n || n < 0.0 ||
                            n >= static_cast<f64>(next.cage.segments.size()))
                            return {false, "Choose valid spline edges", {}, "INVALID_ARGUMENT"};
                        reqEdges.push_back(static_cast<u32>(n));
                    }
                }
            }

            std::vector<u32> selVerts, selSegs, selCells;
            const bool ownerSelected = (scene.selectedEntity() == id || scene.selectedEntity() == reqId);
            if (ownerSelected && !state->selectedComponents.empty()) {
                for (const auto& tok : state->selectedComponents) {
                    if (auto it = vById.find(tok); it != vById.end()) selVerts.push_back(it->second);
                    else if (auto itS = sById.find(tok); itS != sById.end()) selSegs.push_back(itS->second);
                    else if (auto ci = splineCellIndex(tok); ci) selCells.push_back(*ci);
                }
            }

            const std::vector<SplineCell> resolvedCells = next.cage.sourceCells.empty()
                ? resolveSplineCells(next.cage) : next.cage.sourceCells;
            const auto topo = spline_ops::buildCageTopology(next.cage, resolvedCells);
            const u32 idSl = scene.toDense(id);
            const EntityId parentId = scene.parentOf(id);
            const bool isStandaloneSpline = (scene.kinds()[idSl] == EntityKind::Spline && !sd->isSurfacePatch);
            const bool parentIsPatch = (parentId.isValid() && scene.kinds()[scene.toDense(parentId)] == EntityKind::SplinePatch);

            spline_ops::BevelOpPlan plan{};
            std::string planErr;
            const auto pst = spline_ops::planSplineBevel(
                topo.view(), morphLocked, isStandaloneSpline, parentIsPatch,
                sizeVal, round, hasExplicitVerts, reqVerts, hasExplicitEdges, reqEdges,
                selVerts, selSegs, selCells, plan, &planErr);
            if (pst != spline_ops::Status::Ok && pst != spline_ops::Status::NoOp) {
                return {false, planErr.empty() ? "Invalid geometry.bevel arguments" : planErr, {}, spline_ops::statusErrorCode(pst)};
            }

            const std::string reqHex = scene.guids()[scene.toDense(reqId)].toHex();
            if (pst == spline_ops::Status::NoOp) {
                return CommandResult::fields({{"id", reqHex},
                    {"report", reply::record({{"amount", 0.0}})},
                    {"object", entityValue(scene, meshes, reqId)}}, reqId);
            }

            spline_bevel::BevelArgs bargs{};
            bargs.curve = plan.curve;
            bargs.size  = plan.sizeMm * 0.001;
            bargs.round = plan.round;
            if (plan.curve) {
                bargs.vertices.reserve(plan.vertices.size());
                for (u32 vi : plan.vertices) bargs.vertices.push_back(next.cage.vertices[vi].id);
            } else {
                bargs.edges.reserve(plan.edges.size());
                for (u32 ei : plan.edges) bargs.edges.push_back(next.cage.segments[ei].id);
            }

            spline_bevel::BevelResult bres{};
            std::string berr;
            if (!spline_bevel::bevelCage(next.cage, bargs, bres, &berr)) {
                return {false, berr.empty() ? "Spline bevel failed" : berr, {}, "INVALID_ARGUMENT"};
            }
            next.cage = std::move(bres.data);

            std::optional<HistoryCustomOp> selHist;
            if (ownerSelected && getLiveSelectionMode(state) != "object") {
                CompSelSnap before = captureCompSel();
                CompSelSnap after = before;
                if (!bres.selection.empty()) {
                    after.components = bres.selection;
                } else {
                    std::unordered_set<std::string_view> aliveV;
                    for (const auto& v : next.cage.vertices) aliveV.insert(v.id);
                    after.components.clear();
                    for (const auto& k : before.components) {
                        if (aliveV.contains(k)) after.components.push_back(k);
                    }
                }
                if (after.components != before.components) {
                    state->selectedComponents = after.components;
                    selHist = splineSelectionHistory(scene, state, std::move(before), std::move(after));
                }
            }
            scene.setSplineData(id, std::move(next), true, std::move(selHist));
            if (selHist.has_value()) syncLiveComponentSelection(scene, state);
            JobSystem jobs(1);
            scene.evaluateHierarchy(jobs);

            auto report = reply::record({
                {"curve", bres.report.curve},
                {"amount", bres.report.amount * 1000.0},
                {"limit", bres.report.limit * 1000.0},
                {"vertices", bres.report.vertices},
                {"edges", bres.report.edges},
                {"faces", bres.report.faces}
            });
            return CommandResult::fields({{"id", reqHex}, {"report", std::move(report)},
                {"object", entityValue(scene, meshes, reqId)}}, reqId);
        });

    bus.registerCommand(Operation::MeshCreate,
        [&scene, meshes, state, readDouble](const CommandArgs& args) -> CommandResult {
            const std::string nm = CommandBus::getArg<std::string>(args, "name") ? *CommandBus::getArg<std::string>(args, "name") : "Mesh";
            auto* fx = meshes ? nullptr : state->effects;
            const u32 slot = fx ? fx->nextRequestSlot() : 0;
            if (fx) {
                if (auto* rep = fx->replyFor(slot))
                    return finishHostReply(*rep);
            } else if (!meshes) return {false, "Mesh storage unavailable", {}, "UNAVAILABLE"};
            const ValueArgument vStr{args, "vertices"};
            const ValueArgument iStr{args, "indices"};
            if (!vStr || !iStr) return {false, "vertices and indices arrays are required", {}, "INVALID_ARGUMENT"};
            const auto pNums = vStr.numbers();
            const auto iNums = iStr.numbers();
            mesh_ops::MeshCreateRequest creq{};
            if (const auto* st = CommandBus::getArg<std::string>(args, "storage")) creq.storage = *st;
            creq.hasCreaseAngle = args.contains("creaseAngle");
            creq.creaseAngleDeg = creq.hasCreaseAngle ? readDouble(args, "creaseAngle", -1.0) : 44.0;
            creq.verticesMm     = pNums;
            creq.indices        = iNums;
            creq.positionScale  = 0.001;
            mesh_ops::MeshCreatePlan cplan{};
            std::string cerr;
            if (const auto cst = mesh_ops::validateMeshCreate(creq, cplan, &cerr); cst != mesh_ops::Status::Ok) {
                return {false, cerr, {}, mesh_ops::statusErrorCode(cst)};
            }
            const std::string stOut = cplan.storage == mesh_ops::MeshStorageKind::Texture ? "texture" : "buffer";
            if (fx) {
                return uploadGeometry(*fx, slot, reply::record({
                    {"name", nm}, {"storage", stOut}, {"creaseAngle", cplan.creaseAngleDeg},
                    {"vertexCount", cplan.vertexCount}, {"indexCount", iNums.size()}
                }), pNums, iNums);
            }
            const Mat4d meshPivot = polygonBoundsPivot(pNums, 0.001);
            if (!meshPivot.finite()) return {false, "Mesh pivot is not finite", {}, "INVALID_ARGUMENT"};
            CanonicalMesh cm{};
            cm.name = nm;
            cm.positions.resize(cplan.vertexCount);
            for (u32 i = 0; i < cplan.vertexCount; ++i) {
                cm.positions[i] = {
                    static_cast<f32>(pNums[static_cast<size_t>(i) * 3u + 0u] * 0.001),
                    static_cast<f32>(pNums[static_cast<size_t>(i) * 3u + 1u] * 0.001),
                    static_cast<f32>(pNums[static_cast<size_t>(i) * 3u + 2u] * 0.001)
                };
            }
            cm.indices.reserve(iNums.size());
            for (f64 v : iNums) cm.indices.push_back(static_cast<u32>(v));
            cm.captureSourceRows();
            cm.setPolygonCreaseAngle(cplan.creaseAngleDeg);
            cm.recomputeBounds();
            if (!canonicalMeshMetricsFinite(cm)) {
                return {false, "Mesh bounds or normals exceed Float32 finite range", {}, "INVALID_ARGUMENT"};
            }
            EntityCreateDesc d{};
            d.name = nm;
            d.kind = EntityKind::Mesh;
            d.pivot = meshPivot;
            const EntityId id = createSelectedEntityWithUndo(scene, d, "Create Mesh");
            assignDesktopMeshSlot(scene, *meshes, id, std::move(cm));
            scene.refreshLastCreateUndoSnapshot(id);
            {
                JobSystem jobs(1);
                scene.evaluateHierarchy(jobs);
            }
            const std::string hx = scene.guids()[scene.toDense(id)].toHex();
            state->meshStorageHints[hx] = stOut;
            return CommandResult::data(entityValue(scene, meshes, id, false, &stOut), id);
        });

    bus.registerCommand(Operation::MeshInspect,
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Mesh not available"};
            if (!meshes) {
                if (state->effects) {
                    const u32 ownerSl = scene.toDense(id);
                    const std::string ownerHex = scene.guids()[ownerSl].toHex();
                    const auto* overrideAngle = CommandBus::getArg<f64>(args, "angle");
                    if (overrideAngle && (!std::isfinite(*overrideAngle) || *overrideAngle < 0.0 || *overrideAngle > 180.0)) {
                        return {false, "Invalid crease angle", {}, "INVALID_ARGUMENT"};
                    }
                    const auto* topologyArg = CommandBus::getArg<bool>(args, "topology");
                    const bool detail = topologyArg && *topologyArg;

                    const ValueArgument vFilter{args, "vertices"};
                    const ValueArgument fFilter{args, "faces"};
                    std::vector<u32> reqVerts, reqFaces;
                    if (vFilter) {
                        const auto& arr = vFilter.value();
                        if (arr.kind != FrameValue::Kind::Array) {
                            return {false, "IDs must address the current mesh", {}, "INVALID_ARGUMENT"};
                        }
                        reqVerts.reserve(arr.arrayVal.size());
                        for (const auto& el : arr.arrayVal) {
                            u32 vi = 0u;
                            if (!readHostU32Strict(el, vi)) {
                                return {false, "IDs must address the current mesh", {}, "INVALID_ARGUMENT"};
                            }
                            reqVerts.push_back(vi);
                        }
                    }
                    if (fFilter) {
                        const auto& arr = fFilter.value();
                        if (arr.kind != FrameValue::Kind::Array) {
                            return {false, "IDs must address the current mesh", {}, "INVALID_ARGUMENT"};
                        }
                        reqFaces.reserve(arr.arrayVal.size());
                        for (const auto& el : arr.arrayVal) {
                            u32 fi = 0u;
                            if (!readHostU32Strict(el, fi)) {
                                return {false, "IDs must address the current mesh", {}, "INVALID_ARGUMENT"};
                            }
                            reqFaces.push_back(fi);
                        }
                    }

                    auto* fx = state->effects;
                    const u32 querySlot = fx->nextRequestSlot();
                    auto* rep = fx->replyFor(querySlot);
                    if (!rep) {
                        auto req = reply::record({
                            {"phase", "query"},
                            {"id", ownerHex},
                            {"topology", detail}
                        });
                        if (vFilter) reply::field(req, "vertices", reply::list(reqVerts));
                        if (fFilter) reply::field(req, "faces", reply::list(reqFaces));
                        if (overrideAngle) reply::field(req, "angle", *overrideAngle);
                        fx->queueRequest(querySlot, std::move(req));
                        return CommandResult::suspendForHostEffects();
                    }
                    if (!rep->ok) return finishHostReply(*rep);
                    if (rep->data.kind != FrameValue::Kind::Object) {
                        return {false, "Invalid mesh.inspect host reply", {}, "COMMAND_FAILED"};
                    }

                    u32 vc = 0u, tc = 0u, readVerts = 0u, readIndices = 0u, hardWords = 0u;
                    const auto* vcV = rep->data.findKey("vertexCount");
                    const auto* tcV = rep->data.findKey("triangleCount");
                    const auto* rvV = rep->data.findKey("readVertices");
                    const auto* riV = rep->data.findKey("readIndices");
                    if (!vcV || !readHostU32Strict(*vcV, vc) || !tcV || !readHostU32Strict(*tcV, tc) ||
                        !rvV || !readHostU32Strict(*rvV, readVerts) || !riV || !readHostU32Strict(*riV, readIndices)) {
                        return {false, "Invalid mesh.inspect counts", {}, "COMMAND_FAILED"};
                    }
                    if (const auto* hwV = rep->data.findKey("hardWords");
                        hwV && hwV->kind != FrameValue::Kind::Null && hwV->kind != FrameValue::Kind::Undefined) {
                        if (!readHostU32Strict(*hwV, hardWords)) {
                            return {false, "Invalid mesh.inspect hard edge count", {}, "COMMAND_FAILED"};
                        }
                    }
                    if ((readIndices % 3u) != 0u || (hardWords % 2u) != 0u) {
                        return {false, "Invalid mesh.inspect index alignment", {}, "COMMAND_FAILED"};
                    }
                    const u64 expectedBytes = (static_cast<u64>(readVerts) * 3u + readIndices + hardWords) * sizeof(u32);
                    if (expectedBytes != static_cast<u64>(rep->blob.size())) {
                        return {false, "Mismatched mesh.inspect geometry payload", {}, "COMMAND_FAILED"};
                    }
                    for (u32 vi : reqVerts) {
                        if (vi >= vc) return {false, "IDs must address the current mesh", {}, "INVALID_ARGUMENT"};
                    }
                    for (u32 fi : reqFaces) {
                        if (fi >= tc) return {false, "IDs must address the current mesh", {}, "INVALID_ARGUMENT"};
                    }
                    const bool isPatch = rep->data.getBool("patch", false);
                    if (detail && isPatch && overrideAngle) {
                        return {false, "Spline Patch creases use cross tangents, not an angle", {}, "UNSUPPORTED"};
                    }
                    const bool subset = rep->data.getBool("subset", false);
                    const bool all = !vFilter && !fFilter;
                    if (subset) {
                        if (detail || all || readVerts != reqVerts.size() || readIndices != reqFaces.size() * 3u) {
                            return {false, "Inconsistent mesh.inspect subset payload", {}, "COMMAND_FAILED"};
                        }
                    } else if (readVerts != vc || readIndices != tc * 3u) {
                        return {false, "Inconsistent mesh.inspect full geometry payload", {}, "COMMAND_FAILED"};
                    }

                    std::vector<Vec3f> pos(readVerts);
                    std::vector<u32> idx(readIndices);
                    std::vector<u32> hard(hardWords);
                    size_t off = 0u;
                    if (readVerts > 0u) {
                        const size_t nbytes = static_cast<size_t>(readVerts) * sizeof(Vec3f);
                        std::memcpy(pos.data(), rep->blob.data() + off, nbytes);
                        off += nbytes;
                    }
                    if (readIndices > 0u) {
                        const size_t nbytes = static_cast<size_t>(readIndices) * sizeof(u32);
                        std::memcpy(idx.data(), rep->blob.data() + off, nbytes);
                        off += nbytes;
                    }
                    if (hardWords > 0u) {
                        const size_t nbytes = static_cast<size_t>(hardWords) * sizeof(u32);
                        std::memcpy(hard.data(), rep->blob.data() + off, nbytes);
                    }

                    Vec3d localOrigin{0.0, 0.0, 0.0};
                    if (const auto* loV = rep->data.findKey("localOrigin"); loV && loV->isArray()) {
                        (void)parseHostVec3Finite(*loV, localOrigin);
                    }
                    const f64 creaseAngle = overrideAngle ? *overrideAngle : rep->data.getNumber("creaseAngleDeg", 44.0);
                    const f64 completedMs = rep->data.getNumber("completedMs", 0.0);

                    struct VertexRow { u32 id; Vec3f p; };
                    struct FaceRow { u32 id, a, b, c; };
                    const size_t outVCount = all ? static_cast<size_t>(vc) : reqVerts.size();
                    const size_t outFCount = all ? static_cast<size_t>(tc) : reqFaces.size();
                    std::vector<VertexRow> outVerts;
                    outVerts.reserve(outVCount);
                    for (size_t i = 0; i < outVCount; ++i) {
                        const u32 vid = all ? static_cast<u32>(i) : reqVerts[i];
                        const u32 srcIdx = subset ? static_cast<u32>(i) : vid;
                        outVerts.push_back({vid, pos[srcIdx]});
                    }
                    std::vector<FaceRow> outFaces;
                    outFaces.reserve(outFCount);
                    for (size_t i = 0; i < outFCount; ++i) {
                        const u32 fid = all ? static_cast<u32>(i) : reqFaces[i];
                        const size_t k = static_cast<size_t>(subset ? static_cast<u32>(i) : fid) * 3u;
                        outFaces.push_back({fid, idx[k], idx[k + 1u], idx[k + 2u]});
                    }

                    using namespace reply;
                    auto result = CommandResult::data(object(detail ? 8 : 7), id);
                    auto& data = *result.value;
                    auto& root = data.root;
                    field(root, "id", ownerHex);
                    field(root, "localOrigin", xyz(localOrigin));
                    field(root, "vertices", array());
                    field(root, "faces", array());
                    field(root, "vertexCount", vc);
                    field(root, "triangleCount", tc);

                    if (detail) {
                        for (u32 v : idx) {
                            if (v >= readVerts) return {false, "Invalid mesh topology", {}, "INVALID_ARGUMENT"};
                        }
                        for (u32 v : hard) {
                            if (v >= readVerts) return {false, "Invalid mesh topology", {}, "INVALID_ARGUMENT"};
                        }
                        std::optional<std::span<const u32>> hardSpan;
                        if (isPatch) hardSpan.emplace(hard);
                        auto t = geometry::inspectTopology(pos, idx, creaseAngle, hardSpan, true);

                        auto& topo = field(root, "topology", object(11));
                        field(topo, "uniqueVertices", t.uniqueVertices);
                        field(topo, "edges", t.edges);
                        field(topo, "boundary", array());
                        field(topo, "nonmanifold", array());
                        field(topo, "orientationWarnings", t.orientationWarnings);
                        field(topo, "degenerate", array());
                        field(topo, "creases", array());
                        field(topo, "maxAngle", t.maxAngle);
                        field(topo, "signedVolume", t.signedVolume);
                        if (isPatch) field(topo, "angle", nullptr);
                        else field(topo, "angle", creaseAngle);
                        field(topo, "creaseMethod", isPatch ? "cross-tangents" : "dihedral");

                        auto pair = [](auto edge, Value& row) { tuple(row, edge[0], edge[1]); };
                        data.bind(topo, "boundary", std::move(t.boundary), pair);
                        data.bind(topo, "nonmanifold", std::move(t.nonmanifold), pair);
                        data.bind(topo, "degenerate", std::move(t.degenerate), [](u32 f, Value& row) { assign(row, f); });
                        data.bind(topo, "creases", std::move(t.creases), [pair](const auto& e, Value& row) {
                            if (row.objectVal.empty()) {
                                row = object(3);
                                field(row, "vertices", array());
                                field(row, "faces", array());
                                field(row, "angle", 0.);
                            }
                            pair(e.vertices, row.objectVal[0].second);
                            pair(e.faces, row.objectVal[1].second);
                            assign(row.objectVal[2].second, e.angle);
                        });
                    }
                    field(root, "completedMs", completedMs);

                    auto record = [](Value& row, u32 rowId, const char* key, auto... numbers) {
                        if (row.objectVal.empty()) {
                            row = object(2);
                            field(row, "id", rowId);
                            field(row, key, array());
                        }
                        assign(row.objectVal[0].second, rowId);
                        tuple(row.objectVal[1].second, numbers...);
                    };
                    data.bind(root, "vertices", std::move(outVerts), [record](VertexRow v, Value& row) {
                        record(row, v.id, "position", v.p.x, v.p.y, v.p.z);
                    });
                    data.bind(root, "faces", std::move(outFaces), [record](FaceRow f, Value& row) {
                        record(row, f.id, "vertices", f.a, f.b, f.c);
                    });
                    return result;
                }
                return {false, "Mesh not available"};
            }
            const u32 mi = inspectionMeshIndex(scene, meshes, id);
            if (mi >= meshes->size()) return {false, "Object has no mesh", {}, "UNSUPPORTED"};
            const auto& cm = (*meshes)[mi];
            const auto* overrideAngle = CommandBus::getArg<f64>(args, "angle");
            const auto* topology = CommandBus::getArg<bool>(args, "topology");
            const bool detail = topology && *topology;
            if (detail && cm.patchHardEdges && overrideAngle)
                return {false, "Spline Patch creases use cross tangents, not an angle", {}, "UNSUPPORTED"};
            const f64 angle = overrideAngle ? *overrideAngle : cm.creaseAngleDeg;
            const bool authored = cm.hasSourceRows();
            std::vector<u32> rows, first;
            auto t = geometry::inspectTopology(cm.positions, cm.indices, angle, cm.patchHardEdges, detail,
                                               authored ? nullptr : &rows);
            const u32 vc = authored ? static_cast<u32>(cm.sourceRows.count) : t.uniqueVertices;
            const u32 tc = static_cast<u32>(cm.indices.size() / 3u);
            // Authored IDs survive seams and coincident positions. Generated
            // meshes expose dense IDs in first-occurrence order.
            if (!authored) {
                first.reserve(vc);
                for (u32 i = 0; i < rows.size(); ++i) {
                    if (rows[i] != i) rows[i] = rows[rows[i]];
                    else {
                        rows[i] = static_cast<u32>(first.size());
                        first.push_back(i);
                    }
                }
            }
            auto logical = [&](u32 v) { return authored ? cm.sourceRows.source(v) : rows[v]; };
            struct Vertex { u32 id; Vec3f p; };
            struct Face { u32 id, a, b, c; };
            std::vector<Vertex> vertices;
            std::vector<Face> faces;
            const ValueArgument vFilter{args, "vertices"}, fFilter{args, "faces"};
            const bool all = !vFilter && !fFilter;
            auto gather = [all](const ValueArgument& filter, u32 total, auto& list, auto read) {
                if (all) {
                    list.reserve(total);
                    for (u32 i = 0; i < total; ++i) list.push_back(read(i));
                } else if (filter) {
                    const auto& values = filter.value().arrayVal;
                    list.reserve(values.size());
                    for (const auto& v : values) {
                        i64 i = 0;
                        if (!exactIndex(v, i) || i < 0 || i >= total) return false;
                        list.push_back(read(static_cast<u32>(i)));
                    }
                }
                return true;
            };
            if (!gather(vFilter, vc, vertices, [&](u32 v) {
                return Vertex{v, cm.positions[authored ? v : first[v]] * 1000.f};
            })) return {false, "Vertex ID out of range"};
            if (!gather(fFilter, tc, faces, [&](u32 f) {
                const auto* ix = cm.indices.data() + 3 * f;
                return Face{f, logical(ix[0]), logical(ix[1]), logical(ix[2])};
            })) return {false, "Face ID out of range"};

            using namespace reply;
            auto result = CommandResult::data(object(16), id);
            auto& data = *result.value;
            auto& root = data.root;
            field(root, "id", scene.guids()[scene.toDense(id)].toHex());
            field(root, "name", cm.name);
            field(root, "localOrigin", xyz(splineMillimetres(cm.localOrigin)));
            field(root, "vertexCount", vc);
            field(root, "triangleCount", tc);
            field(root, "triangles", tc);
            field(root, "logicalVertices", vc);
            field(root, "edges", t.edges);
            field(root, "creaseAngleDeg", cm.creaseAngleDeg);
            field(root, "hasAuthoredUv", cm.hasAuthoredUv);
            field(root, "boundaryEdges", t.boundaries);
            field(root, "nonManifoldEdges", t.nonmanifolds);
            field(root, "closed", t.boundaries == 0);
            field(root, "vertices", array());
            field(root, "faces", array());
            if (detail) {
                auto& topo = field(root, "topology", object(11));
                field(topo, "uniqueVertices", t.uniqueVertices);
                field(topo, "edges", t.edges);
                field(topo, "boundary", array());
                field(topo, "nonmanifold", array());
                field(topo, "degenerate", array());
                field(topo, "orientationWarnings", t.orientationWarnings);
                field(topo, "signedVolume", t.signedVolume * 1e9);
                if (cm.patchHardEdges) field(topo, "angle", nullptr);
                else field(topo, "angle", angle);
                field(topo, "creaseMethod", cm.patchHardEdges ? "cross-tangents" : "dihedral");
                field(topo, "maxAngle", t.maxAngle);
                field(topo, "creases", array());
                auto remap = [&](auto& edge) {
                    const u32 a = logical(edge[0]), b = logical(edge[1]);
                    edge = {std::min(a, b), std::max(a, b)};
                };
                for (auto& edge : t.boundary) remap(edge);
                for (auto& edge : t.nonmanifold) remap(edge);
                for (auto& edge : t.creases) remap(edge.vertices);
                auto pair = [](auto edge, Value& row) { tuple(row, edge[0], edge[1]); };
                data.bind(topo, "boundary", std::move(t.boundary), pair);
                data.bind(topo, "nonmanifold", std::move(t.nonmanifold), pair);
                data.bind(topo, "degenerate", std::move(t.degenerate), [](u32 f, Value& row) { assign(row, f); });
                data.bind(topo, "creases", std::move(t.creases), [pair](const auto& e, Value& row) {
                    if (row.objectVal.empty()) {
                        row = object(3);
                        field(row, "vertices", array());
                        field(row, "faces", array());
                        field(row, "angle", 0.);
                    }
                    pair(e.vertices, row.objectVal[0].second);
                    pair(e.faces, row.objectVal[1].second);
                    assign(row.objectVal[2].second, e.angle);
                });
            }
            auto record = [](Value& row, u32 i, const char* key, auto... numbers) {
                if (row.objectVal.empty()) {
                    row = object(2);
                    field(row, "id", i);
                    field(row, key, array());
                }
                assign(row.objectVal[0].second, i);
                tuple(row.objectVal[1].second, numbers...);
            };
            data.bind(root, "vertices", std::move(vertices), [record](Vertex v, Value& row) {
                record(row, v.id, "position", v.p.x, v.p.y, v.p.z);
            });
            data.bind(root, "faces", std::move(faces), [record](Face f, Value& row) {
                record(row, f.id, "vertices", f.a, f.b, f.c);
            });
            return result;
        });

    bus.registerCommand(Operation::MeshReplace,
        [&scene, meshes, state, commitMeshUndo](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const u32 entSlot = scene.toDense(id);
            const u32 oldMi = scene.meshIndices()[entSlot];
            HostMeshMeta oldMeta{};
            const bool hadHostMeta = !meshes && scene.resolveMeshMeta(oldMi, oldMeta);
            const bool hadMesh = (meshes && oldMi < meshes->size()) || hadHostMeta;
            auto* quad = scene.quadPatchTag(id);
            auto prior = quad ? quad->sourceBackup : nullptr;
            if (quad && meshes && (!prior || !hadMesh)) return {false, "Quad Patch source unavailable", {}, "NOT_READY"};
            CanonicalMesh before = (meshes && hadMesh && !quad) ? (*meshes)[oldMi] : CanonicalMesh{};
            const CanonicalMesh& source = prior ? *prior : before;
            const u32 oldTriCount = meshes ? static_cast<u32>(source.indices.size() / 3u) : oldMeta.triCount;

            auto* fx = meshes ? nullptr : state->effects;
            const u32 slot = fx ? fx->nextRequestSlot() : 0;
            if (fx) {
                if (auto* rep = fx->replyFor(slot))
                    return finishHostReply(*rep, id);
            } else if (!meshes) return {false, "Mesh storage unavailable", {}, "UNAVAILABLE"};
            const ValueArgument vStr{args, "vertices"};
            const ValueArgument iStr{args, "indices"};
            if (!vStr || !iStr) return {false, "vertices and indices are required", {}, "INVALID_ARGUMENT"};
            const auto pNums = vStr.numbers();
            const auto iNums = iStr.numbers();
            const u32 newVertCount = static_cast<u32>(pNums.size() / 3u);
            const u32 newTriCount  = static_cast<u32>(iNums.size() / 3u);

            bool hasMaskedTag = (oldMeta.flags & kHostMeshHasMaskedMaterial) != 0;
            if (const auto* curTags = scene.materialTags(id)) {
                for (const auto& t : *curTags) {
                    if (!t.faceIndices.empty() || t.authoredFaceMaskBytes > 0u) { hasMaskedTag = true; break; }
                }
            }

            std::vector<i32> sourceFaces;
            bool hasSourceFaces = false;
            if (const ValueArgument sfStr{args, "sourceFaces"}; sfStr && !sfStr.emptyText()) {
                const auto& arr = sfStr.value();
                if (arr.kind != FrameValue::Kind::Array) {
                    return {false, "sourceFaces must map every triangle to an old face or -1", {}, "INVALID_ARGUMENT"};
                }
                sourceFaces.reserve(arr.arrayVal.size());
                for (const auto& el : arr.arrayVal) {
                    i64 sf = -2;
                    if (!exactIndex(el, sf) || sf < -1 || sf > INT32_MAX) {
                        return {false, "sourceFaces must map every triangle to an old face or -1", {}, "INVALID_ARGUMENT"};
                    }
                    sourceFaces.push_back(static_cast<i32>(sf));
                }
                hasSourceFaces = true;
            }

            CanonicalMesh cm{};
            if (meshes) {
                cm.name = scene.names()[entSlot];
                cm.creaseAngleDeg = hadMesh ? source.creaseAngleDeg : 44.0f;
                cm.positions.resize(newVertCount);
                cm.indices.reserve(iNums.size());
            }
            bool allPosFinite = pNums.size() % 3u == 0u;
            for (size_t i = 0; i < newVertCount; ++i) {
                const f64 scale = fx ? 1.0 : 0.001;
                const Vec3f point{static_cast<f32>(pNums[i * 3] * scale),
                                  static_cast<f32>(pNums[i * 3 + 1] * scale),
                                  static_cast<f32>(pNums[i * 3 + 2] * scale)};
                if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z)) {
                    allPosFinite = false;
                    break;
                }
                if (meshes) cm.positions[i] = point;
            }
            bool allIdxInRange = true;
            for (f64 v : iNums) {
                if (!std::isfinite(v) || std::trunc(v) != v || v < 0.0 || v >= newVertCount) {
                    allIdxInRange = false;
                    break;
                }
                if (meshes) cm.indices.push_back(static_cast<u32>(v));
            }
            std::vector<f32> cornerUvs;
            bool hasUvArg = false;
            bool allUvsFinite = true;
            if (const ValueArgument uvStr{args, "uv"}; uvStr && !uvStr.emptyText()) {
                hasUvArg = true;
                cornerUvs = uvStr.floats<f32>(allUvsFinite);
                cm.hasAuthoredUv = true;
            }

            mesh_ops::MeshReplaceCheck repChk{};
            repChk.isMesh               = (scene.kinds()[entSlot] == EntityKind::Mesh);
            repChk.hasMorph             = (oldMeta.flags & kHostMeshHasMorph) || scene.morphTag(id) != nullptr;
            repChk.hasSourceMesh        = hadMesh;
            repChk.hasMaskedMaterialTag = hasMaskedTag;
            repChk.hasAuthoredUv        = meshes ? source.hasAuthoredUv : oldMeta.hasUvs();
            repChk.oldTriangleCount     = oldTriCount;
            repChk.newVertexFloatCount  = static_cast<u32>(pNums.size());
            repChk.newIndexCount        = static_cast<u32>(iNums.size());
            repChk.allPositionsFinite   = allPosFinite;
            repChk.allIndicesInRange    = allIdxInRange;
            repChk.hasSourceFaces       = hasSourceFaces;
            repChk.sourceFaces          = sourceFaces;
            repChk.hasUv                = hasUvArg;
            repChk.uvFloatCount         = static_cast<u32>(cornerUvs.size());
            repChk.allUvsFinite         = allUvsFinite && cornerUvs.size() == repChk.uvFloatCount;
            std::string repErr;
            const auto repSt = mesh_ops::validateMeshReplace(repChk, &repErr);
            if (repSt != mesh_ops::Status::Ok) {
                return {false, repErr, {}, mesh_ops::statusErrorCode(repSt)};
            }
            if (fx) {
                return uploadGeometry(*fx, slot, reply::record({
                    {"id", scene.guids()[entSlot].toHex()},
                    {"vertexCount", newVertCount}, {"indexCount", iNums.size()},
                    {"sourceFaceCount", sourceFaces.size()}, {"uvFloatCount", cornerUvs.size()}
                }), pNums, iNums, sourceFaces, cornerUvs);
            }
            if (hasSourceFaces && source.triMaterialIds.size() == oldTriCount) {
                cm.materialPalette = source.materialPalette;
                cm.triMaterialIds.resize(newTriCount, 0u);
                for (u32 f = 0; f < newTriCount; ++f) {
                    const i32 sf = sourceFaces[f];
                    if (sf >= 0 && static_cast<u32>(sf) < oldTriCount) {
                        cm.triMaterialIds.set(f, source.triMaterialIds[static_cast<size_t>(sf)]);
                    }
                }
            }
            cm.captureSourceRows();
            cm.computeCreaseNormalsPreservingRows(cornerUvs);
            cm.recomputeBounds();
            if (!canonicalMeshMetricsFinite(cm)) {
                return {false, "Mesh bounds or normals exceed Float32 finite range"};
            }
            const u32 outLogVerts = static_cast<u32>(cm.sourceRows.count);
            QuadPatchTag replacement;
            if (quad) {
                replacement.cells = quad->cells;
                replacement.resetSource(std::make_shared<CanonicalMesh>(std::move(cm)));
                cm = {};
                if (!SceneStore::prepareQuadPatch(replacement, cm))
                    return {false, "Could not generate Quad Patch from replacement mesh", {}, "INVALID_ARGUMENT"};
            }
            std::optional<std::vector<MaterialFaceTag>> beforeMatTags;
            if (const auto* curTags = scene.materialTags(id); curTags && !curTags->empty()) {
                beforeMatTags = *curTags;
                if (hasSourceFaces) {
                    scene.remapEntityMaterialFaceTagsBySourceFaces(id, sourceFaces);
                } else {
                    std::vector<i32> clearMap(newTriCount, -1);
                    scene.remapEntityMaterialFaceTagsBySourceFaces(id, clearMap);
                }
            }
            const u32 mi = assignDesktopMeshSlot(scene, *meshes, id, std::move(cm));
            if (quad) {
                *quad = std::move(replacement);
                scene.applyMaterialTagsToMesh(id, (*meshes)[mi]);
            } else if (!hasSourceFaces && beforeMatTags.has_value() && meshes && mi < meshes->size()) {
                (*meshes)[mi].triMaterialIds.clear();
                (*meshes)[mi].materialPalette.clear();
                scene.applyMaterialTagsToMesh(id, (*meshes)[mi]);
            }
            commitMeshUndo(id, mi, std::move(before), "Replace Mesh", std::nullopt, std::nullopt,
                           std::move(beforeMatTags), hadMesh, hadMesh ? oldMi : kInvalidU32, std::nullopt, std::move(prior));
            return CommandResult::fields({{"id", scene.guids()[scene.toDense(id)].toHex()}, {"changed", true},
                {"vertices", outLogVerts}, {"triangles", newTriCount},
                {"object", entityValue(scene, meshes, id)}}, id);
        });

    bus.registerCommand(Operation::MeshEdit,
        [&scene, meshes, state, commitMeshUndo, captureCompSel, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Mesh not available"};
            const u32 entSlot = scene.toDense(id);
            if (scene.kinds()[entSlot] != EntityKind::Mesh || scene.quadPatchTag(id)) {
                return {false, "Use an editable polygon object", {}, "UNSUPPORTED"};
            }
            if (const MorphTag* mt = scene.morphTag(id); mt && mt->mode != MorphMode::Modelling) {
                return {false, "Use Morph Modelling before changing topology", {}, "UNSUPPORTED"};
            }
            const u32 origMi = scene.meshIndices()[entSlot];
            const std::string& rawOp = *CommandBus::getArg<std::string>(args, "op");
            const std::string op = toLowerCopy(rawOp);
            if (!meshes) {
                auto* fx = state->effects;
                if (!fx) return {false, "Mesh not available"};
                const u32 slot = fx->nextRequestSlot();
                if (auto* rep = fx->replyFor(slot)) return finishHostReply(*rep, id);

                HostMeshMeta meta{};
                if (!scene.resolveMeshMeta(origMi, meta)) return {false, "Object has no mesh"};
                const u32 nVerts = meta.vertexCount;
                const u32 nTris  = meta.triCount;

                mesh_ops::MeshOp meshOp = mesh_ops::MeshOp::Delete;
                const char* canonicalOp = nullptr;
                if (op == "addpoint" || op == "add_point") {
                    meshOp = mesh_ops::MeshOp::AddPoint;
                    canonicalOp = "addPoint";
                } else if (op == "linecut" || op == "line_cut") {
                    meshOp = mesh_ops::MeshOp::LineCut;
                    canonicalOp = "lineCut";
                } else if (op == "bridge") {
                    meshOp = mesh_ops::MeshOp::Bridge;
                    canonicalOp = "bridge";
                } else if (op == "closehole" || op == "close_hole" || op == "fillhole") {
                    meshOp = mesh_ops::MeshOp::CloseHole;
                    canonicalOp = "closeHole";
                } else if (op == "delete") {
                    meshOp = mesh_ops::MeshOp::Delete;
                    canonicalOp = "delete";
                } else {
                    return {false, "Unsupported mesh.edit op: " + op, {}, "INVALID_ARGUMENT"};
                }

                const bool useSel = CommandBus::getArg<bool>(args, "useSelection")
                    ? *CommandBus::getArg<bool>(args, "useSelection") : true;
                mesh_ops::MeshEditPlanRequest mreq{};
                mreq.op            = meshOp;
                mreq.isMesh        = true;
                mreq.hasQuadPatch  = false;
                mreq.morphLocked   = false;
                mreq.ownerSelected = (scene.flags()[entSlot] & kEntitySelected) != 0u;
                mreq.useSelection  = useSel;
                mesh_ops::parseElemMode(getLiveSelectionMode(state), mreq.elemMode);
                mreq.vertexCount   = nVerts;
                mreq.triangleCount = nTris;

                auto readExactI64Arg = [&](const std::string& key, i64& outVal) -> int {
                    if (const auto* p = CommandBus::getArg<i64>(args, key)) { outVal = *p; return 1; }
                    if (const auto* u = CommandBus::getArg<u32>(args, key)) { outVal = static_cast<i64>(*u); return 1; }
                    return args.contains(key) ? -1 : 0;
                };
                auto readExactInt = [](const FrameValue& v, i64& out) -> bool {
                    if (v.kind == FrameValue::Kind::Int) { out = v.intVal; return true; }
                    return exactIndex(v, out);
                };
                auto readFiniteNum = [](const FrameValue& v, f64& out) -> bool {
                    if (v.kind == FrameValue::Kind::Double) { out = v.dblVal; return std::isfinite(out); }
                    if (v.kind == FrameValue::Kind::Int) { out = static_cast<f64>(v.intVal); return true; }
                    return false;
                };
                auto readI64List = [&](const ValueArgument& va, std::vector<i64>& out) -> bool {
                    const auto& arr = va.value();
                    if (arr.kind != FrameValue::Kind::Array) return false;
                    out.clear();
                    out.reserve(arr.arrayVal.size());
                    for (const auto& el : arr.arrayVal) {
                        i64 iv = -1;
                        if (!readExactInt(el, iv)) return false;
                        out.push_back(iv);
                    }
                    return true;
                };
                auto readEdgeTokens = [&](const ValueArgument& va, std::vector<std::string>& storage,
                                          std::vector<std::string_view>& views) -> bool {
                    const auto& arr = va.value();
                    if (arr.kind != FrameValue::Kind::Array) return false;
                    storage.clear();
                    views.clear();
                    storage.reserve(arr.arrayVal.size());
                    for (const auto& el : arr.arrayVal) {
                        if (el.kind == FrameValue::Kind::String) {
                            storage.push_back(el.strVal);
                        } else if (el.kind == FrameValue::Kind::Array && el.arrayVal.size() == 2u) {
                            i64 vaIdx = -1, vbIdx = -1;
                            if (!readExactInt(el.arrayVal[0], vaIdx) || !readExactInt(el.arrayVal[1], vbIdx) ||
                                vaIdx < 0 || vbIdx < 0) return false;
                            storage.push_back(std::to_string(vaIdx) + ":" + std::to_string(vbIdx));
                        } else {
                            return false;
                        }
                    }
                    views.reserve(storage.size());
                    for (const auto& s : storage) views.emplace_back(s);
                    return true;
                };

                std::vector<i64> rawVerts, rawFaces;
                std::vector<std::string> rawEdgeStorage;
                std::vector<std::string_view> rawEdgeViews;
                std::vector<Vec2d> linePts;
                bool visOnly = false;

                if (meshOp == mesh_ops::MeshOp::AddPoint) {
                    if (const auto* edgeStr = CommandBus::getArg<std::string>(args, "edge"); edgeStr && !edgeStr->empty()) {
                        mreq.hasEdgeArg = true;
                        mreq.edgeArg = *edgeStr;
                        mreq.hasTArg = args.contains("t");
                        mreq.tArg = readDouble(args, "t", 0.5);
                    }
                    i64 faceVal = -1;
                    const int faceSt = readExactI64Arg("face", faceVal);
                    if (faceSt < 0) return {false, "Invalid face index", {}, "INVALID_ARGUMENT"};
                    if (faceSt > 0) {
                        mreq.hasFaceArg = true;
                        mreq.faceArg = faceVal;
                        if (const auto* bv = CommandBus::getArg<Vec3d>(args, "barycentric")) {
                            mreq.hasBaryArg = true;
                            mreq.baryArg = {bv->x, bv->y, bv->z};
                        }
                    }
                } else if (meshOp == mesh_ops::MeshOp::LineCut) {
                    const ValueArgument lineStr{args, "line"};
                    if (!lineStr || lineStr.emptyText()) {
                        return {false, "lineCut requires at least 2 screen points", {}, "INVALID_ARGUMENT"};
                    }
                    const auto& lArr = lineStr.value();
                    if (lArr.kind == FrameValue::Kind::Array && lArr.arrayVal.size() >= 2u &&
                        lArr.arrayVal[0].kind == FrameValue::Kind::Array) {
                        linePts.reserve(lArr.arrayVal.size());
                        for (const auto& pt : lArr.arrayVal) {
                            f64 px = 0.0, py = 0.0;
                            if (pt.kind != FrameValue::Kind::Array || pt.arrayVal.size() != 2u ||
                                !readFiniteNum(pt.arrayVal[0], px) || !readFiniteNum(pt.arrayVal[1], py)) {
                                return {false, "lineCut requires finite [x, y] screen points", {}, "INVALID_ARGUMENT"};
                            }
                            linePts.push_back({px, py});
                        }
                    } else {
                        const auto nums = lineStr.numbers();
                        if (nums.size() < 4u || (nums.size() % 2u) != 0u) {
                            return {false, "lineCut requires at least 2 screen points", {}, "INVALID_ARGUMENT"};
                        }
                        linePts.reserve(nums.size() / 2u);
                        for (size_t pi = 0; pi < nums.size(); pi += 2u) {
                            if (!std::isfinite(nums[pi]) || !std::isfinite(nums[pi + 1u])) {
                                return {false, "lineCut requires finite [x, y] screen points", {}, "INVALID_ARGUMENT"};
                            }
                            linePts.push_back({nums[pi], nums[pi + 1u]});
                        }
                    }
                    visOnly = CommandBus::getArg<bool>(args, "visibleOnly")
                        ? *CommandBus::getArg<bool>(args, "visibleOnly") : false;
                    if (const ValueArgument fStr{args, "faces"}; fStr && !fStr.emptyText()) {
                        if (!readI64List(fStr, rawFaces)) {
                            return {false, "Invalid Line Cut selection", {}, "INVALID_ARGUMENT"};
                        }
                        mreq.hasExplicitFaces = true;
                        mreq.explicitFaces = rawFaces;
                    }
                    if (const ValueArgument eStr{args, "edges"}; eStr && !eStr.emptyText()) {
                        if (!readEdgeTokens(eStr, rawEdgeStorage, rawEdgeViews)) {
                            return {false, "Invalid Line Cut selection", {}, "INVALID_ARGUMENT"};
                        }
                        mreq.hasExplicitEdges = true;
                        mreq.explicitEdges = rawEdgeViews;
                    }
                } else if (meshOp == mesh_ops::MeshOp::Bridge) {
                    if (const ValueArgument eStr{args, "edges"}; eStr && !eStr.emptyText()) {
                        if (!readEdgeTokens(eStr, rawEdgeStorage, rawEdgeViews)) {
                            return {false, "Invalid bridge edge token", {}, "INVALID_ARGUMENT"};
                        }
                        mreq.hasExplicitEdges = true;
                        mreq.explicitEdges = rawEdgeViews;
                    }
                } else if (meshOp == mesh_ops::MeshOp::CloseHole) {
                    if (const auto* edgeStr = CommandBus::getArg<std::string>(args, "edge"); edgeStr && !edgeStr->empty()) {
                        mreq.hasEdgeArg = true;
                        mreq.edgeArg = *edgeStr;
                    }
                    i64 vertVal = -1;
                    const int vertSt = readExactI64Arg("vertex", vertVal);
                    if (vertSt < 0) return {false, "Vertex index out of range", {}, "INVALID_ARGUMENT"};
                    if (vertSt > 0) {
                        mreq.hasVertexArg = true;
                        mreq.vertexArg = vertVal;
                    }
                } else if (meshOp == mesh_ops::MeshOp::Delete) {
                    if (const auto* modeArg = CommandBus::getArg<std::string>(args, "mode"); modeArg && !modeArg->empty()) {
                        const std::string modeLo = toLowerCopy(*modeArg);
                        if (!mesh_ops::parseElemMode(modeLo, mreq.deleteMode)) {
                            return {false, "Invalid polygon deletion selection", {}, "INVALID_ARGUMENT"};
                        }
                        mreq.hasDeleteMode = true;
                    }
                    if (const ValueArgument vStr{args, "vertices"}; vStr && !vStr.emptyText()) {
                        if (!readI64List(vStr, rawVerts)) {
                            return {false, "Invalid polygon deletion selection", {}, "INVALID_ARGUMENT"};
                        }
                        mreq.hasExplicitVerts = true;
                        mreq.explicitVerts = rawVerts;
                    }
                    if (const ValueArgument eStr{args, "edges"}; eStr && !eStr.emptyText()) {
                        if (!readEdgeTokens(eStr, rawEdgeStorage, rawEdgeViews)) {
                            return {false, "Invalid polygon deletion selection", {}, "INVALID_ARGUMENT"};
                        }
                        mreq.hasExplicitEdges = true;
                        mreq.explicitEdges = rawEdgeViews;
                    }
                    if (const ValueArgument fStr{args, "faces"}; fStr && !fStr.emptyText()) {
                        if (!readI64List(fStr, rawFaces)) {
                            return {false, "Invalid polygon deletion selection", {}, "INVALID_ARGUMENT"};
                        }
                        mreq.hasExplicitFaces = true;
                        mreq.explicitFaces = rawFaces;
                    }
                }

                mesh_ops::MeshEditPlan mplan{};
                std::string planErr;
                const auto mst = mesh_ops::planMeshEdit(mreq, mplan, &planErr);
                if (mst != mesh_ops::Status::Ok) {
                    return {false, planErr, {}, mesh_ops::statusErrorCode(mst)};
                }

                auto fmtEdge = [](const std::array<u32, 2>& e) {
                    return std::to_string(e[0]) + ":" + std::to_string(e[1]);
                };
                auto makeEdgesArr = [&](const std::vector<std::array<u32, 2>>& edges) {
                    auto arr = reply::array(edges.size());
                    for (const auto& e : edges) reply::item(arr, fmtEdge(e));
                    return arr;
                };
                auto makeU32Arr = [](const std::vector<u32>& vals) {
                    auto arr = reply::array(vals.size());
                    for (u32 v : vals) reply::item(arr, v);
                    return arr;
                };

                auto params = reply::record({
                    {"phase", "apply"},
                    {"id", scene.guids()[entSlot].toHex()},
                    {"op", canonicalOp},
                });
                if (meshOp == mesh_ops::MeshOp::AddPoint) {
                    if (mplan.hasEdge) {
                        reply::field(params, "edge", fmtEdge(mplan.edge));
                        reply::field(params, "t", mplan.t);
                    } else if (mplan.hasFace) {
                        reply::field(params, "face", mplan.face);
                        reply::field(params, "barycentric", reply::numbers(mplan.bary[0], mplan.bary[1], mplan.bary[2]));
                    }
                } else if (meshOp == mesh_ops::MeshOp::LineCut) {
                    auto lineArr = reply::array(linePts.size());
                    for (const auto& pt : linePts) {
                        auto pair = reply::array(2);
                        reply::item(pair, pt.x);
                        reply::item(pair, pt.y);
                        reply::item(lineArr, std::move(pair));
                    }
                    reply::field(params, "line", std::move(lineArr));
                    reply::field(params, "visibleOnly", visOnly);
                    reply::field(params, "useSelection", useSel);
                    if (!mplan.faces.empty()) reply::field(params, "faces", makeU32Arr(mplan.faces));
                    if (!mplan.edges.empty()) reply::field(params, "edges", makeEdgesArr(mplan.edges));
                } else if (meshOp == mesh_ops::MeshOp::Bridge) {
                    reply::field(params, "useSelection", useSel);
                    if (!mplan.edges.empty()) reply::field(params, "edges", makeEdgesArr(mplan.edges));
                } else if (meshOp == mesh_ops::MeshOp::CloseHole) {
                    reply::field(params, "useSelection", useSel);
                    if (mplan.hasEdge) reply::field(params, "edge", fmtEdge(mplan.edge));
                    if (mplan.hasVertex) reply::field(params, "vertex", mplan.vertex);
                } else if (meshOp == mesh_ops::MeshOp::Delete) {
                    const char* modeName = mplan.effectiveDeleteMode == mesh_ops::ElemMode::Vertex ? "vertex"
                                         : mplan.effectiveDeleteMode == mesh_ops::ElemMode::Edge   ? "edge"
                                         : "polygon";
                    reply::field(params, "mode", modeName);
                    reply::field(params, "useSelection", useSel);
                    if (!mplan.vertices.empty()) reply::field(params, "vertices", makeU32Arr(mplan.vertices));
                    if (!mplan.edges.empty())    reply::field(params, "edges",    makeEdgesArr(mplan.edges));
                    if (!mplan.faces.empty())    reply::field(params, "faces",    makeU32Arr(mplan.faces));
                }
                fx->queueRequest(slot, std::move(params));
                return CommandResult::suspendForHostEffects();
            }
            if (origMi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            // Copy-on-write if another live entity or history entry shares this mesh slot (C-62 / C-124).
            const bool sharedMeshSlot = isMeshSlotShared(scene, id, origMi);
            const CompSelSnap beforeSel = captureCompSel();
            bool captureSelHistory = false;
            CanonicalMesh before = (*meshes)[origMi];
            CanonicalMesh working = before;
            CanonicalMesh& cm = working;
            std::optional<std::vector<MaterialFaceTag>> beforeMatTags;
            if (const auto* curTags = scene.materialTags(id); curTags && !curTags->empty()) {
                beforeMatTags = *curTags;
            }
            std::vector<i32> sourceFaces;
            bool hasSourceFacesMap = false;
            std::optional<u32> createdVertexOut;

            auto parseEdgeToken = [&](std::string_view tok, u32 maxVerts, mesh_edit::EdgeKey& outEk) -> bool {
                u32 lo = 0u, hi = 0u;
                if (!mesh_ops::parseEdgeKey(tok, maxVerts, lo, hi)) return false;
                outEk = mesh_edit::EdgeKey::make(lo, hi);
                return true;
            };
            auto parseStrictIntList = [&](const FrameValue& arr, u32 limit, std::vector<u32>& out, std::string& err) -> bool {
                if (arr.kind != FrameValue::Kind::Array) {
                    err = "Expected JSON array of integers";
                    return false;
                }
                out.clear();
                out.reserve(arr.arrayVal.size());
                for (const auto& el : arr.arrayVal) {
                    i64 iv = -1;
                    if (!exactIndex(el, iv) || iv < 0 || static_cast<u64>(iv) >= static_cast<u64>(limit)) {
                        err = "Component index must be a valid integer in range";
                        return false;
                    }
                    out.push_back(static_cast<u32>(iv));
                }
                return true;
            };

            if (op == "addpoint" || op == "add_point") {
                const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
                const u32 nVerts = topo.logicalVertexCount();
                const u32 nTris  = static_cast<u32>(cm.indices.size() / 3u);
                mesh_ops::MeshEditPlanRequest mreq{};
                mreq.op = mesh_ops::MeshOp::AddPoint;
                mreq.isMesh = true;
                mreq.hasQuadPatch = false;
                mreq.morphLocked = false;
                mreq.ownerSelected = (scene.selectedEntity() == id);
                mesh_ops::parseElemMode(getLiveSelectionMode(state), mreq.elemMode);
                mreq.vertexCount = nVerts;
                mreq.triangleCount = nTris;
                if (const auto* edgeStr = CommandBus::getArg<std::string>(args, "edge"); edgeStr && !edgeStr->empty()) {
                    mreq.hasEdgeArg = true;
                    mreq.edgeArg = *edgeStr;
                    mreq.hasTArg = args.contains("t");
                    mreq.tArg = readDouble(args, "t", 0.5);
                }
                if (const auto* fp = CommandBus::getArg<i64>(args, "face")) {
                    mreq.hasFaceArg = true;
                    mreq.faceArg = *fp;
                    if (const auto* bv = CommandBus::getArg<Vec3d>(args, "barycentric")) {
                        mreq.hasBaryArg = true;
                        mreq.baryArg = {bv->x, bv->y, bv->z};
                    }
                } else if (args.contains("face")) {
                    return {false, "Invalid face index", {}, "INVALID_ARGUMENT"};
                }
                mesh_ops::MeshEditPlan mplan{};
                std::string planErr;
                const auto mst = mesh_ops::planMeshEdit(mreq, mplan, &planErr);
                if (mst != mesh_ops::Status::Ok) {
                    return {false, planErr, {}, mesh_ops::statusErrorCode(mst)};
                }
                u32 newLv = kInvalidU32;
                std::string polyErr;
                if (mplan.hasEdge) {
                    if (!mesh_edit::addPointOnEdge(cm, mplan.edge[0], mplan.edge[1], mplan.t, newLv, &sourceFaces, &polyErr)) {
                        return {false, polyErr.empty() ? "Failed to insert vertex on edge" : polyErr};
                    }
                } else if (mplan.hasFace) {
                    const Vec3d bary{mplan.bary[0], mplan.bary[1], mplan.bary[2]};
                    if (!mesh_edit::addPointOnFace(cm, mplan.face, bary, newLv, &sourceFaces, &polyErr)) {
                        return {false, polyErr.empty() ? "Failed to insert vertex on face" : polyErr};
                    }
                }
                if (newLv != kInvalidU32) {
                    createdVertexOut = newLv;
                    if (mplan.selectCreatedVertex) {
                        scene.selectSingle(id);
                        setLiveSelectionMode(state, "vertex");
                        state->selectionScope = "components";
                        state->selectedComponents = {std::to_string(newLv)};
                        captureSelHistory = true;
                    }
                }
            } else if (op == "slice" || op == "linecut" || op == "line_cut") {
                const ValueArgument lineStr{args, "line"};
                if (lineStr && !lineStr.emptyText()) {
                    std::vector<Vec2d> linePts;
                    const auto& lArr = lineStr.value();
                    if (lArr.kind == FrameValue::Kind::Array && lArr.arrayVal.size() >= 2u &&
                        lArr.arrayVal[0].kind == FrameValue::Kind::Array) {
                        linePts.reserve(lArr.arrayVal.size());
                        for (const auto& pt : lArr.arrayVal) {
                            if (pt.kind != FrameValue::Kind::Array || pt.arrayVal.size() != 2u ||
                                pt.arrayVal[0].kind != FrameValue::Kind::Double || pt.arrayVal[1].kind != FrameValue::Kind::Double ||
                                !std::isfinite(pt.arrayVal[0].dblVal) || !std::isfinite(pt.arrayVal[1].dblVal)) {
                                return {false, "lineCut requires finite [x, y] screen points"};
                            }
                            linePts.push_back({pt.arrayVal[0].dblVal, pt.arrayVal[1].dblVal});
                        }
                    } else {
                        const auto nums = lineStr.numbers();
                        if (nums.size() < 4u || (nums.size() % 2u) != 0u) return {false, "lineCut requires at least 2 screen points"};
                        linePts.reserve(nums.size() / 2u);
                        for (size_t pi = 0; pi < nums.size(); pi += 2u) linePts.push_back({nums[pi], nums[pi + 1u]});
                    }
                    const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
                    const u32 nVerts = topo.logicalVertexCount();
                    const u32 nTris  = static_cast<u32>(cm.indices.size() / 3u);
                    const bool visOnly = CommandBus::getArg<bool>(args, "visibleOnly") ? *CommandBus::getArg<bool>(args, "visibleOnly") : false;
                    const bool useSel  = CommandBus::getArg<bool>(args, "useSelection") ? *CommandBus::getArg<bool>(args, "useSelection") : true;
                    std::vector<u32> allowedFaces;
                    std::vector<mesh_edit::EdgeKey> allowedEdges;
                    if (const ValueArgument fStr{args, "faces"}; fStr && !fStr.emptyText()) {
                        std::string err;
                        if (!parseStrictIntList(fStr.value(), nTris, allowedFaces, err)) return {false, err};
                    }
                    if (const ValueArgument eStr{args, "edges"}; eStr && !eStr.emptyText()) {
                        const auto& arr = eStr.value();
                        if (arr.kind != FrameValue::Kind::Array) return {false, "Invalid Line Cut selection"};
                        for (const auto& el : arr.arrayVal) {
                            mesh_edit::EdgeKey ek{};
                            if (el.kind != FrameValue::Kind::String || !parseEdgeToken(el.strVal, nVerts, ek)) {
                                return {false, "Invalid Line Cut selection"};
                            }
                            allowedEdges.push_back(ek);
                        }
                    }
                    if (!allowedFaces.empty() && !allowedEdges.empty()) {
                        return {false, "Choose either faces or edges for Line Cut", {}, "INVALID_ARGUMENT"};
                    }
                    if (allowedFaces.empty() && allowedEdges.empty() && useSel && scene.selectedEntity() == id) {
                        if (state->selectionMode == "polygon") {
                            for (const auto& ck : state->selectedComponents) {
                                char* ep = nullptr;
                                const long fi = std::strtol(ck.c_str(), &ep, 10);
                                if (ep && *ep == '\0' && fi >= 0 && static_cast<u32>(fi) < nTris) {
                                    allowedFaces.push_back(static_cast<u32>(fi));
                                }
                            }
                        } else if (state->selectionMode == "edge") {
                            for (const auto& ck : state->selectedComponents) {
                                mesh_edit::EdgeKey ek{};
                                if (parseEdgeToken(ck, nVerts, ek)) allowedEdges.push_back(ek);
                            }
                        }
                    }
                    JobSystem jobs(1);
                    scene.evaluateHierarchy(jobs);
                    auto [cam, vw, vh] = activePane(*state);
                    cam.updateMatrices(static_cast<f32>(vw) / static_cast<f32>(vh), {});
                    mesh_edit::LineCutCameraDesc desc{};
                    desc.worldMatrix     = cm.placedFrame(scene.worldTransforms()[scene.toDense(id)]);
                    desc.camPosWorld     = cam.positionWorld();
                    const Vec3f rv = cam.right(), uv = cam.up(), fv = cam.forward();
                    desc.rightWorld      = {rv.x, rv.y, rv.z};
                    desc.upWorld         = {uv.x, uv.y, uv.z};
                    desc.forwardWorld    = {fv.x, fv.y, fv.z};
                    desc.fovYRad         = static_cast<f64>(cam.fovYRad());
                    desc.orthoHalfHeight = cam.orthoHalfHeight();
                    desc.viewW           = vw;
                    desc.viewH           = vh;
                    desc.ortho           = cam.isOrtho();
                    std::string cutErr;
                    bool cutChanged = false;
                    mesh_edit::lineCutWithCamera(cm, desc, linePts, visOnly, allowedFaces, allowedEdges, &sourceFaces, &cutErr, &cutChanged);
                    if (!cutChanged && !cutErr.empty()) return {false, cutErr};
                } else {
                    CanonicalMesh out{};
                    const auto result = cad::sliceMeshWithPlane(cm, {}, {0.0f, 1.0f, 0.0f}, true, true, out, &sourceFaces);
                    if (result == cad::PlaneSliceResult::Failed) return {false, "Slice failed"};
                    if (result == cad::PlaneSliceResult::Sliced) {
                        cm = std::move(out);
                        hasSourceFacesMap = true;
                    }
                }
            } else if (op == "bridge") {
                const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
                const u32 nVerts = topo.logicalVertexCount();
                const bool useSel = CommandBus::getArg<bool>(args, "useSelection") ? *CommandBus::getArg<bool>(args, "useSelection") : true;
                std::vector<mesh_edit::EdgeKey> edgePair;
                bool hasExplicitEdges = false;
                if (const ValueArgument eStr{args, "edges"}; eStr && !eStr.emptyText()) {
                    const auto& arr = eStr.value();
                    if (arr.kind != FrameValue::Kind::Array) return {false, "edges must be a JSON array"};
                    for (const auto& el : arr.arrayVal) {
                        mesh_edit::EdgeKey ek{};
                        if (el.kind == FrameValue::Kind::String) {
                            if (!parseEdgeToken(el.strVal, nVerts, ek)) return {false, "Invalid bridge edge token"};
                        } else if (el.kind == FrameValue::Kind::Array && el.arrayVal.size() == 2) {
                            i64 va = -1, vb = -1;
                            if (!exactIndex(el.arrayVal[0], va) || !exactIndex(el.arrayVal[1], vb) || va < 0 || vb < 0 || va == vb ||
                                static_cast<u64>(va) >= static_cast<u64>(nVerts) || static_cast<u64>(vb) >= static_cast<u64>(nVerts)) {
                                return {false, "Invalid bridge edge pair"};
                            }
                            ek = mesh_edit::EdgeKey::make(static_cast<u32>(va), static_cast<u32>(vb));
                        } else {
                            return {false, "Invalid bridge edge entry"};
                        }
                        if (std::find(topo.uniqueEdges.begin(), topo.uniqueEdges.end(), ek) == topo.uniqueEdges.end()) {
                            return {false, "Bridge edge not found in mesh"};
                        }
                        edgePair.push_back(ek);
                    }
                    hasExplicitEdges = !edgePair.empty();
                } else if (useSel && state->selectionMode == "edge" && scene.selectedEntity() == id) {
                    for (const auto& tok : state->selectedComponents) {
                        mesh_edit::EdgeKey ek{};
                        if (parseEdgeToken(tok, nVerts, ek)) edgePair.push_back(ek);
                    }
                    hasExplicitEdges = !edgePair.empty();
                }
                std::string brErr;
                const u32 added = mesh_edit::bridge(cm, edgePair, hasExplicitEdges, &sourceFaces, &brErr);
                if (added == 0u) return {false, brErr.empty() ? "Bridge failed: edges must be valid open boundary edges with room for a new face" : brErr};
            } else if (op == "flipnormals" || op == "flip" || op == "reverse") {
                for (size_t i = 0; i + 2 < cm.indices.size(); i += 3) std::swap(cm.indices[i + 1], cm.indices[i + 2]);
                mesh_edit::recomputeCreaseNormalsPreservingUvs(cm);
            } else if (op == "extrude") {
                mesh_edit::ComponentSelection sel{};
                sel.meshIndex = origMi;
                const bool useSel = CommandBus::getArg<bool>(args, "useSelection") ? *CommandBus::getArg<bool>(args, "useSelection") : true;
                if (const ValueArgument fStr{args, "faces"}; fStr && !fStr.emptyText()) {
                    std::string err;
                    if (!parseStrictIntList(fStr.value(), static_cast<u32>(cm.indices.size() / 3u), sel.faces, err)) return {false, err};
                    if (sel.faces.empty()) return {false, "faces must be a non-empty array"};
                } else if (useSel && state->selectionMode == "polygon" && scene.selectedEntity() == id) {
                    const u32 nTris = static_cast<u32>(cm.indices.size() / 3u);
                    for (const auto& ck : state->selectedComponents) {
                        char* ep = nullptr;
                        const long fi = std::strtol(ck.c_str(), &ep, 10);
                        if (ep && *ep == '\0' && fi >= 0 && static_cast<u32>(fi) < nTris) sel.faces.push_back(static_cast<u32>(fi));
                    }
                }
                if (sel.faces.empty()) return {false, "Select or pass at least one face to extrude"};
                mesh_edit::extrudeSelectedFaces(cm, sel, 0.25f);
            } else if (op == "closehole" || op == "close_hole" || op == "fillhole") {
                const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
                const u32 nVerts = topo.logicalVertexCount();
                const u32 nTris  = static_cast<u32>(cm.indices.size() / 3u);
                const bool useSel = CommandBus::getArg<bool>(args, "useSelection") ? *CommandBus::getArg<bool>(args, "useSelection") : true;
                mesh_edit::CloseHoleRequest req{};
                std::vector<mesh_edit::EdgeKey> selEdges;
                std::vector<u32> selVerts, selFaces;
                mesh_ops::MeshEditPlanRequest creq{};
                creq.op = mesh_ops::MeshOp::CloseHole;
                creq.isMesh = true;
                creq.ownerSelected = (scene.selectedEntity() == id);
                creq.useSelection = useSel;
                mesh_ops::parseElemMode(getLiveSelectionMode(state), creq.elemMode);
                creq.vertexCount = nVerts;
                creq.triangleCount = nTris;
                if (const auto* edgeStr = CommandBus::getArg<std::string>(args, "edge"); edgeStr && !edgeStr->empty()) {
                    creq.hasEdgeArg = true;
                    creq.edgeArg = *edgeStr;
                }
                if (const auto* vi = CommandBus::getArg<i64>(args, "vertex")) {
                    creq.hasVertexArg = true;
                    creq.vertexArg = *vi;
                } else if (args.contains("vertex")) {
                    return {false, "Vertex index out of range", {}, "INVALID_ARGUMENT"};
                }
                mesh_ops::MeshEditPlan cplan{};
                std::string cplanErr;
                const auto cst = mesh_ops::planMeshEdit(creq, cplan, &cplanErr);
                if (cst != mesh_ops::Status::Ok) {
                    return {false, cplanErr, {}, mesh_ops::statusErrorCode(cst)};
                }
                if (cplan.hasEdge) {
                    req.hasEdge = true;
                    req.edge    = mesh_edit::EdgeKey::make(cplan.edge[0], cplan.edge[1]);
                } else if (cplan.hasVertex) {
                    req.hasVertex = true;
                    req.vertex    = cplan.vertex;
                } else if (cplan.useActiveSelection && !state->selectedComponents.empty()) {
                    if (state->selectionMode == "edge") {
                        for (const auto& ck : state->selectedComponents) {
                            mesh_edit::EdgeKey ek{};
                            if (parseEdgeToken(ck, nVerts, ek)) selEdges.push_back(ek);
                        }
                        req.selectedEdges = selEdges;
                    } else if (state->selectionMode == "vertex") {
                        for (const auto& ck : state->selectedComponents) {
                            char* ep = nullptr;
                            const long v = std::strtol(ck.c_str(), &ep, 10);
                            if (ep && *ep == '\0' && v >= 0 && static_cast<u32>(v) < nVerts) selVerts.push_back(static_cast<u32>(v));
                        }
                        req.selectedVertices = selVerts;
                    } else if (state->selectionMode == "polygon") {
                        for (const auto& ck : state->selectedComponents) {
                            char* ep = nullptr;
                            const long f = std::strtol(ck.c_str(), &ep, 10);
                            if (ep && *ep == '\0' && f >= 0 && static_cast<u32>(f) < nTris) selFaces.push_back(static_cast<u32>(f));
                        }
                        req.selectedFaces = selFaces;
                    }
                }
                std::string chErr;
                const u32 closed = mesh_edit::closeHole(cm, req, &sourceFaces, &chErr);
                if (closed == 0u) return {false, chErr.empty() ? "Choose one closed boundary" : chErr};
            } else if (op == "delete") {
                const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
                const u32 nVerts = topo.logicalVertexCount();
                const u32 nTris  = static_cast<u32>(cm.indices.size() / 3u);
                const bool useSel = CommandBus::getArg<bool>(args, "useSelection") ? *CommandBus::getArg<bool>(args, "useSelection") : true;
                std::string modeStr = CommandBus::getArg<std::string>(args, "mode") ? toLowerCopy(*CommandBus::getArg<std::string>(args, "mode")) : "";
                if (modeStr.empty()) {
                    if (args.contains("vertices")) modeStr = "vertex";
                    else if (args.contains("edges")) modeStr = "edge";
                    else if (args.contains("faces")) modeStr = "polygon";
                    else if (useSel && !state->selectionMode.empty()) modeStr = state->selectionMode;
                    else modeStr = "polygon";
                }
                mesh_edit::EditMode editMode = mesh_edit::EditMode::Polygon;
                if (modeStr == "vertex") editMode = mesh_edit::EditMode::Vertex;
                else if (modeStr == "edge") editMode = mesh_edit::EditMode::Edge;
                else if (modeStr == "polygon" || modeStr == "face") editMode = mesh_edit::EditMode::Polygon;
                else return {false, "Invalid delete mode: " + modeStr};

                mesh_edit::ComponentSelection sel{};
                sel.meshIndex = origMi;
                if (const ValueArgument fStr{args, "faces"}; fStr && !fStr.emptyText()) {
                    std::string err;
                    if (!parseStrictIntList(fStr.value(), nTris, sel.faces, err)) return {false, err};
                }
                if (const ValueArgument vStr{args, "vertices"}; vStr && !vStr.emptyText()) {
                    std::string err;
                    if (!parseStrictIntList(vStr.value(), nVerts, sel.vertices, err)) return {false, err};
                }
                if (const ValueArgument eStr{args, "edges"}; eStr && !eStr.emptyText()) {
                    const auto& arr = eStr.value();
                    if (arr.kind != FrameValue::Kind::Array) return {false, "edges must be a JSON array"};
                    for (const auto& el : arr.arrayVal) {
                        mesh_edit::EdgeKey ek{};
                        if (el.kind == FrameValue::Kind::String) {
                            if (!parseEdgeToken(el.strVal, nVerts, ek)) return {false, "Invalid edge token"};
                        } else if (el.kind == FrameValue::Kind::Array && el.arrayVal.size() == 2) {
                            i64 va = -1, vb = -1;
                            if (!exactIndex(el.arrayVal[0], va) || !exactIndex(el.arrayVal[1], vb) || va < 0 || vb < 0 || va == vb ||
                                static_cast<u64>(va) >= static_cast<u64>(nVerts) || static_cast<u64>(vb) >= static_cast<u64>(nVerts)) {
                                return {false, "Invalid edge pair"};
                            }
                            ek = mesh_edit::EdgeKey::make(static_cast<u32>(va), static_cast<u32>(vb));
                        } else {
                            return {false, "Invalid edge entry"};
                        }
                        if (std::find(topo.uniqueEdges.begin(), topo.uniqueEdges.end(), ek) == topo.uniqueEdges.end()) {
                            return {false, "Edge not found in mesh"};
                        }
                        sel.edges.push_back(ek);
                    }
                }
                if (useSel && scene.selectedEntity() == id) {
                    if (editMode == mesh_edit::EditMode::Polygon && sel.faces.empty() && state->selectionMode == "polygon") {
                        for (const auto& ck : state->selectedComponents) {
                            char* ep = nullptr;
                            const long fi = std::strtol(ck.c_str(), &ep, 10);
                            if (ep && *ep == '\0' && fi >= 0 && static_cast<u32>(fi) < nTris) sel.faces.push_back(static_cast<u32>(fi));
                        }
                    } else if (editMode == mesh_edit::EditMode::Vertex && sel.vertices.empty() && state->selectionMode == "vertex") {
                        for (const auto& ck : state->selectedComponents) {
                            char* ep = nullptr;
                            const long vi = std::strtol(ck.c_str(), &ep, 10);
                            if (ep && *ep == '\0' && vi >= 0 && static_cast<u32>(vi) < nVerts) sel.vertices.push_back(static_cast<u32>(vi));
                        }
                    } else if (editMode == mesh_edit::EditMode::Edge && sel.edges.empty() && state->selectionMode == "edge") {
                        for (const auto& ck : state->selectedComponents) {
                            mesh_edit::EdgeKey ek{};
                            if (parseEdgeToken(ck, nVerts, ek)) sel.edges.push_back(ek);
                        }
                    }
                }
                const bool hasTarget = (editMode == mesh_edit::EditMode::Vertex && !sel.vertices.empty()) ||
                                       (editMode == mesh_edit::EditMode::Edge && !sel.edges.empty()) ||
                                       (editMode == mesh_edit::EditMode::Polygon && !sel.faces.empty());
                if (!hasTarget) return {false, "No valid components specified for delete"};
                mesh_edit::deleteSelectedComponents(cm, sel, editMode, &sourceFaces);
                hasSourceFacesMap = true;
                if (scene.selectedEntity() == id) state->selectedComponents.clear();
                captureSelHistory = true;
            } else {
                return {false, "Unsupported mesh.edit op: " + op};
            }
            auto meshUnchanged = [](const CanonicalMesh& a, const CanonicalMesh& b) -> bool {
                auto sameVec3 = [](const std::vector<Vec3f>& x, const std::vector<Vec3f>& y) {
                    if (x.size() != y.size()) return false;
                    for (size_t i = 0; i < x.size(); ++i) {
                        if (x[i].x != y[i].x || x[i].y != y[i].y || x[i].z != y[i].z) return false;
                    }
                    return true;
                };
                auto sameVec2 = [](const std::vector<Vec2f>& x, const std::vector<Vec2f>& y) {
                    if (x.size() != y.size()) return false;
                    for (size_t i = 0; i < x.size(); ++i) {
                        if (x[i].x != y[i].x || x[i].y != y[i].y) return false;
                    }
                    return true;
                };
                return sameVec3(a.positions, b.positions) &&
                       sameVec3(a.normals, b.normals) &&
                       sameVec2(a.uvs, b.uvs) &&
                       a.indices == b.indices &&
                       a.vertexEdgeFlags == b.vertexEdgeFlags &&
                       a.vertexSoftWeights == b.vertexSoftWeights &&
                       a.triEdgeFlags == b.triEdgeFlags &&
                       a.triCurvatureMask == b.triCurvatureMask &&
                       a.triCellIds == b.triCellIds &&
                       a.triMaterialIds == b.triMaterialIds &&
                       a.materialPalette == b.materialPalette &&
                       a.hasAuthoredUv == b.hasAuthoredUv &&
                       a.hasCustomUvProjection == b.hasCustomUvProjection &&
                       a.creaseAngleDeg == b.creaseAngleDeg;
            };
            const bool didMutate = !meshUnchanged(before, cm);
            u32 targetMi = origMi;
            if (didMutate) {
                if (sharedMeshSlot) {
                    targetMi = static_cast<u32>(meshes->size());
                    meshes->push_back(std::move(working));
                } else {
                    (*meshes)[origMi] = std::move(working);
                }
                scene.setMeshIndex(id, targetMi, (*meshes)[targetMi].sphere);
            }
            const CanonicalMesh& finalMesh = (*meshes)[targetMi];
            if (didMutate && (hasSourceFacesMap || !sourceFaces.empty()) && beforeMatTags.has_value()) {
                scene.remapEntityMaterialFaceTagsBySourceFaces(id, sourceFaces);
            }
            std::optional<MorphTag> beforeMorph;
            if (didMutate) {
                if (MorphTag* mt = scene.morphTag(id); mt && !mt->isSplineDomain && mt->mode == MorphMode::Modelling) {
                    beforeMorph = *mt;
                    mt->adaptPolygonReference(finalMesh);
                    scene.markCadDirty();
                }
            }
            if (captureSelHistory) {
                syncLiveComponentSelection(scene, state);
                const CompSelSnap afterSel = captureCompSel();
                const bool selChanged = (beforeSel.mode != afterSel.mode || beforeSel.components != afterSel.components ||
                                         beforeSel.owners != afterSel.owners);
                if (didMutate || selChanged) {
                    commitMeshUndo(id, targetMi, std::move(before), "Mesh Edit (" + op + ")", beforeSel, afterSel,
                                   didMutate ? std::move(beforeMatTags) : std::nullopt, true, origMi,
                                   didMutate ? std::move(beforeMorph) : std::nullopt);
                }
            } else if (didMutate) {
                commitMeshUndo(id, targetMi, std::move(before), "Mesh Edit (" + op + ")", std::nullopt, std::nullopt,
                               std::move(beforeMatTags), true, origMi, std::move(beforeMorph));
            }
            const u32 outLogVerts = mesh_edit::LogicalMeshTopology::build(finalMesh).logicalVertexCount();
            const u32 outTris     = static_cast<u32>(finalMesh.indices.size() / 3u);
            auto result = CommandResult::fields({{"id", scene.guids()[scene.toDense(id)].toHex()}, {"changed", didMutate},
                {"vertices", outLogVerts}, {"triangles", outTris},
                {"object", entityValue(scene, meshes, id)}}, id);
            if (createdVertexOut) reply::field(result.value->root, "createdVertex", *createdVertexOut);
            return result;
        });

    bus.registerCommand(Operation::MeshToSplinePatch,
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Mesh not available"};
            const u32 sl = scene.toDense(id);
            const u32 mi = scene.meshIndices()[sl];
            if (!meshes) {
                HostMeshMeta meta{};
                if (!scene.resolveMeshMeta(mi, meta)) return {false, "Entity has no polygon mesh"};
                if (state->effects) {
                    return suspendForHostEffect(*state, reply::record({
                        {"id", scene.guids()[sl].toHex()}
                    }));
                }
                return {false, "Mesh not available"};
            }
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            if (!scene.convertMeshEntityToSplinePatchInPlace(id, *meshes)) {
                return {false, "In-place SplinePatch conversion failed"};
            }
            JobSystem jobs(1);
            scene.evaluateHierarchy(jobs);
            return CommandResult::data(entityValue(scene, meshes, id, false, nullptr), id);
        });

    bus.registerCommand(Operation::SplineInspect,
        [&scene, meshes, state, resolveEditableSpline](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive", {}, "NOT_FOUND"};
            if (!meshes && state->effects) {
                const u32 ownerSl = scene.toDense(id);
                const std::string ownerHex = scene.guids()[ownerSl].toHex();
                const bool wantCells = CommandBus::getArg<bool>(args, "cells") && *CommandBus::getArg<bool>(args, "cells");
                auto* fx = state->effects;
                const u32 querySlot = fx->nextRequestSlot();
                auto* rep = fx->replyFor(querySlot);
                if (!rep) {
                    fx->queueRequest(querySlot, reply::record({
                        {"phase", "query"},
                        {"id", ownerHex}
                    }));
                    return CommandResult::suspendForHostEffects();
                }
                if (!rep->ok) return finishHostReply(*rep);
                const auto cageBytes = hostReplySplineBytes(*rep);
                if (cageBytes.empty()) {
                    return {false, "Object has no spline cage", {}, "UNSUPPORTED"};
                }
                SplineAuthoringBlob decodedBlob{};
                std::string decErr;
                if (!decodeSplineBlob(cageBytes, decodedBlob, &decErr) || !decodedBlob.data) {
                    return {false, decErr.empty() ? "Object has no spline cage" : decErr, {},
                            decodedBlob.data ? "INVALID_ARGUMENT" : "UNSUPPORTED"};
                }
                const bool editable = rep->data.getBool("editable", false);
                const bool sweepPreview = rep->data.getBool("sweepPreview", scene.canPreviewSweep(id));
                std::string srcHex = rep->data.getString("id");
                if (srcHex.empty()) srcHex = ownerHex;

                reply::Value sourcesVal = reply::array();
                if (auto* s = rep->data.findKeyMut("sources"); s && s->isArray()) {
                    sourcesVal = std::move(*s);
                }
                reply::Value reportVal{};
                if (auto* r = rep->data.findKeyMut("report"); r && r->kind != FrameValue::Kind::Undefined) {
                    reportVal = std::move(*r);
                }
                reply::Value displayVal{};
                if (auto* disp = rep->data.findKeyMut("display"); disp && disp->kind != FrameValue::Kind::Undefined) {
                    displayVal = std::move(*disp);
                }

                auto cagePtr = std::make_shared<SplineCageData>(std::move(*decodedBlob.data));
                auto result = CommandResult::fields({
                    {"owner", ownerHex},
                    {"id", srcHex},
                    {"editable", editable},
                    {"sweepPreview", sweepPreview},
                    {"sources", std::move(sourcesVal)},
                    {"report", std::move(reportVal)},
                    {"display", std::move(displayVal)}
                }, id);
                bindSplineReplyImpl(result, "data", cagePtr, editable, false, true);

                if (wantCells) {
                    cage_resolver::ResolveResult resolved{};
                    std::string resErr;
                    if (!cage_resolver::resolveCage(*cagePtr, cage_resolver::ResolveOptions{}, resolved, &resErr)) {
                        return {false, resErr.empty() ? "Failed to resolve spline cells" : resErr, {}, "COMMAND_FAILED"};
                    }
                    const auto edgeId = [cagePtr](u32 ei) {
                        if (ei < cagePtr->segments.size() && !cagePtr->segments[ei].id.empty()) {
                            return cagePtr->segments[ei].id;
                        }
                        return "e" + std::to_string(ei);
                    };
                    reply::field(result.value->root, "cells", reply::array());
                    result.value->bind(result.value->root, "cells", std::move(resolved.fills),
                        [edgeId](const cage_resolver::ResolvedCell& cell, reply::Value& row) {
                            auto loopsOut = reply::array(cell.loops.size());
                            for (const auto& loop : cell.loops) {
                                auto& chain = reply::item(loopsOut, reply::array(loop.size()));
                                for (const auto& ref : loop) {
                                    reply::item(chain, reply::record({
                                        {"edge", edgeId(ref.edge)},
                                        {"reversed", ref.reversed}
                                    }));
                                }
                            }
                            reply::Value areaVal{};
                            if (cell.hasArea) reply::assign(areaVal, cell.area);
                            row = reply::record({
                                {"id", cell.id},
                                {"planar", cell.planar},
                                {"sides", cell.sides},
                                {"area", std::move(areaVal)},
                                {"loops", std::move(loopsOut)}
                            });
                        });
                }
                return result;
            }
            auto [splineEid, sd] = resolveEditableSpline(id);
            std::shared_ptr<SplineNodeData> generated;
            if (!sd) {
                SceneStore::ProfileSurface surface;
                if (!scene.buildGeneratorCage(id, surface, SceneStore::ProfilePurpose::Inspect))
                    return {false, surface.error.empty() ? "Entity has no spline cage" : surface.error};
                generated = std::make_shared<SplineNodeData>();
                generated->cage = std::move(surface.cage);
                generated->isSurfacePatch = true;
                splineEid = id;
                sd = generated.get();
            }
            const u32 ownerSl = scene.toDense(id);
            const u32 srcSl   = scene.toDense(splineEid);
            const bool isPatch = sd->isSurfacePatch || (scene.kinds()[ownerSl] == EntityKind::SplinePatch);
            const bool editable = (scene.kinds()[srcSl] == EntityKind::Spline || scene.kinds()[srcSl] == EntityKind::SplinePatch);
            const u32 subdiv = (scene.splinePatchParams(id)) ? scene.splinePatchParams(id)->subdiv : sd->subdiv;
            // Existing cages are borrowed until the synchronous projection. Only a generated cage needs ownership.
            const std::shared_ptr<const SplineCageData> cage(std::move(generated), &sd->cage);
            auto result = CommandResult::fields({{"owner", scene.guids()[ownerSl].toHex()}, {"id", scene.guids()[srcSl].toHex()},
                {"editable", editable}, {"sweepPreview", scene.canPreviewSweep(splineEid)},
                {"vertices", cage->vertices.size()}, {"segments", cage->segments.size()},
                {"cells", cage->sourceCells.size()}, {"isSurfacePatch", isPatch}, {"subdiv", subdiv}}, id);
            bindSplineReply(result, "data", std::move(cage), editable);
            return result;
        });

    bus.registerCommand(Operation::SplineBorder,
        [&scene, meshes, state, resolveEditableSpline](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                const EntityId reqId = *CommandBus::getArg<EntityId>(args, "id");
                if (!reqId.isValid() || !scene.isAlive(reqId)) {
                    return {false, "Entity not alive", {}, "NOT_FOUND"};
                }
                const u32 reqSl = scene.toDense(reqId);
                const EntityKind reqKind = scene.kinds()[reqSl];
                if (reqKind != EntityKind::Spline && reqKind != EntityKind::SplinePatch) {
                    return {false, "An editable spline is required", {}, "UNSUPPORTED"};
                }
                const bool en = *CommandBus::getArg<bool>(args, "enabled");
                const ValueArgument segArg{args, "segments"};
                if (!segArg || segArg.value().kind != FrameValue::Kind::Array || segArg.value().arrayVal.empty()) {
                    return {false, "Choose valid spline segments", {}, "INVALID_ARGUMENT"};
                }
                std::vector<std::string_view> reqSegTokens;
                reqSegTokens.reserve(segArg.value().arrayVal.size());
                for (const auto& el : segArg.value().arrayVal) {
                    if (el.kind != FrameValue::Kind::String || el.strVal.empty()) {
                        return {false, "Choose valid spline segments", {}, "INVALID_ARGUMENT"};
                    }
                    reqSegTokens.emplace_back(el.strVal);
                }

                const std::string reqHex = scene.guids()[reqSl].toHex();
                auto* fx = state->effects;
                const u32 querySlot = fx->nextRequestSlot();
                auto* queryRep = fx->replyFor(querySlot);
                if (!queryRep) {
                    fx->queueRequest(querySlot, reply::record({
                        {"phase", "query"},
                        {"id", reqHex}
                    }));
                    return CommandResult::suspendForHostEffects();
                }
                if (!queryRep->ok) return finishHostReply(*queryRep);
                const u32 applySlot = fx->nextRequestSlot();
                if (auto* applyRep = fx->replyFor(applySlot)) {
                    return finishHostReply(*applyRep, reqId);
                }
                if (queryRep->data.kind != FrameValue::Kind::Object) {
                    return {false, "Invalid spline.border query reply", {}, "COMMAND_FAILED"};
                }

                std::vector<std::string> segIds;
                if (!readHostStringArrayStrict(queryRep->data.findKey("segmentIds"), segIds)) {
                    return {false, "Invalid spline.border segment list", {}, "COMMAND_FAILED"};
                }
                const auto* bdArr = queryRep->data.findKey("boundaryFlags");
                if (!bdArr || bdArr->kind != FrameValue::Kind::Array || bdArr->arrayVal.size() != segIds.size()) {
                    return {false, "Invalid spline.border boundary flags", {}, "COMMAND_FAILED"};
                }

                std::unordered_map<std::string_view, u32> segById;
                segById.reserve(segIds.size() * 2u + 1u);
                for (u32 i = 0; i < static_cast<u32>(segIds.size()); ++i) segById.emplace(segIds[i], i);

                std::vector<u32> targetSegs;
                targetSegs.reserve(reqSegTokens.size());
                for (std::string_view tok : reqSegTokens) {
                    const auto it = segById.find(tok);
                    if (it == segById.end()) {
                        return {false, "Choose valid spline segments", {}, "INVALID_ARGUMENT"};
                    }
                    targetSegs.push_back(it->second);
                }

                std::vector<std::array<u32, 2>> segEnds(segIds.size(), {0u, 0u});
                std::vector<u8> segFlags(segIds.size(), 0u);
                for (size_t i = 0; i < segIds.size(); ++i) {
                    const auto& bf = bdArr->arrayVal[i];
                    const bool isBd = (bf.kind == FrameValue::Kind::Bool) ? bf.boolVal : (bf.asNumber(0.0) != 0.0);
                    segFlags[i] = isBd ? 1u : 0u;
                }
                spline_ops::CageTopologyView topo{};
                topo.vertexCount = 1u;
                topo.segEnds     = segEnds;
                topo.segFlags    = segFlags;

                const bool morphLocked = queryRep->data.getBool("morphLocked", false);
                spline_ops::BorderOpPlan bplan{};
                std::string berr;
                const auto bst = spline_ops::planSplineBorder(topo, morphLocked, true, en, targetSegs, bplan, &berr);
                if (bst != spline_ops::Status::Ok) {
                    return {false, berr, {}, spline_ops::statusErrorCode(bst)};
                }
                if (bplan.segments.empty()) {
                    if (auto* obj = queryRep->data.findKeyMut("object"); obj && obj->isObject()) {
                        return CommandResult::data(std::move(*obj), reqId);
                    }
                    return {true, en ? "Border enabled" : "Border cleared", reqId};
                }

                auto changedSegs = reply::array(bplan.segments.size());
                for (u32 si : bplan.segments) reply::item(changedSegs, segIds[si]);
                std::string srcHex = queryRep->data.getString("sourceId");
                if (srcHex.empty()) srcHex = reqHex;
                fx->queueRequest(applySlot, reply::record({
                    {"phase", "apply"},
                    {"id", reqHex},
                    {"sourceId", srcHex},
                    {"segments", std::move(changedSegs)},
                    {"enabled", bplan.enabled},
                    {"clearSourceCells", bplan.clearSourceCells}
                }));
                return CommandResult::suspendForHostEffects();
            }
            const EntityId reqId = *CommandBus::getArg<EntityId>(args, "id");
            const auto [id, sd] = resolveEditableSpline(reqId);
            if (!sd) return {false, "Entity has no spline cage"};
            const bool en = *CommandBus::getArg<bool>(args, "enabled");
            const bool morphLocked = morphTopologyLocked(scene, id);
            std::vector<u32> segs;
            if (!splineRows(args, "segments", sd->cage.segments, 'e', segs) || segs.empty())
                return {false, "Choose valid spline segments", {}, "INVALID_ARGUMENT"};
            SplineNodeData next = *sd;
            std::string error;
            const auto status = spline_ops::editSplineBorder(next.cage, segs, morphLocked, en, &error);
            if (status == spline_ops::Status::Ok) scene.setSplineData(id, std::move(next), true);
            else if (status != spline_ops::Status::NoOp)
                return {false, error, {}, spline_ops::statusErrorCode(status)};
            return {true, en ? "Border enabled" : "Border cleared", reqId};
        });

    struct PendingWebDelete {
        std::string srcHex;
        bool        removed = false;
    };
    bus.registerCommand(Operation::SplineDelete,
        [&scene, meshes, state, resolveEditableSpline, captureCompSel,
         pendingDelete = std::optional<PendingWebDelete>{}](const CommandArgs& args) mutable -> CommandResult {
            if (!meshes && state->effects) {
                const EntityId reqId = *CommandBus::getArg<EntityId>(args, "id");
                if (!reqId.isValid() || !scene.isAlive(reqId)) {
                    return {false, "Entity not alive", {}, "NOT_FOUND"};
                }
                const u32 reqSl = scene.toDense(reqId);
                const EntityKind reqKind = scene.kinds()[reqSl];
                if (reqKind != EntityKind::Spline && reqKind != EntityKind::SplinePatch) {
                    return {false, "Choose an editable spline or one Spline Patch source", {}, "UNSUPPORTED"};
                }

                const bool hasVertArg = args.contains("vertices");
                const bool hasSegArg  = args.contains("segments");
                const ValueArgument vArg{args, "vertices"};
                const ValueArgument sArg{args, "segments"};
                if ((hasVertArg && (!vArg || vArg.value().kind != FrameValue::Kind::Array)) ||
                    (hasSegArg && (!sArg || sArg.value().kind != FrameValue::Kind::Array))) {
                    return {false, "Choose existing spline vertices or segments", {}, "INVALID_ARGUMENT"};
                }
                const size_t vCount = hasVertArg ? vArg.value().arrayVal.size() : 0u;
                const size_t sCount = hasSegArg ? sArg.value().arrayVal.size() : 0u;
                if (vCount == 0u && sCount == 0u) {
                    return {false, "Choose existing spline vertices or segments", {}, "INVALID_ARGUMENT"};
                }

                const std::string reqHex = scene.guids()[reqSl].toHex();
                auto* fx = state->effects;
                const u32 querySlot = fx->nextRequestSlot();
                auto* queryRep = fx->replyFor(querySlot);
                if (!queryRep) {
                    pendingDelete.reset();
                    fx->queueRequest(querySlot, reply::record({
                        {"phase", "query"},
                        {"id", reqHex}
                    }));
                    return CommandResult::suspendForHostEffects();
                }
                if (!queryRep->ok) {
                    pendingDelete.reset();
                    return finishHostReply(*queryRep);
                }
                const u32 applySlot = fx->nextRequestSlot();
                if (auto* applyRep = fx->replyFor(applySlot)) {
                    auto saved = std::move(pendingDelete);
                    pendingDelete.reset();
                    if (!applyRep->ok) return finishHostReply(*applyRep);
                    if (!saved) return {false, "Missing pending spline.delete state", {}, "COMMAND_FAILED"};
                    return CommandResult::fields({{"id", std::move(saved->srcHex)}, {"removed", saved->removed}}, reqId);
                }
                const auto cageBytes = hostReplySplineBytes(*queryRep);
                if (cageBytes.empty()) {
                    return {false, "Choose an editable spline or one Spline Patch source", {}, "UNSUPPORTED"};
                }
                SplineAuthoringBlob decodedBlob{};
                std::string decErr;
                if (!decodeSplineBlob(cageBytes, decodedBlob, &decErr) || !decodedBlob.data) {
                    return {false, decErr.empty() ? "Invalid spline cage payload" : decErr, {}, "INVALID_ARGUMENT"};
                }
                SplineCageData cage = std::move(*decodedBlob.data);

                std::vector<u32> reqVerts, reqSegs;
                if (!splineRows(args, "vertices", cage.vertices, 'v', reqVerts) ||
                    !splineRows(args, "segments", cage.segments, 'e', reqSegs)) {
                    return {false, "Choose existing spline vertices or segments", {}, "INVALID_ARGUMENT"};
                }

                const bool morphLocked = queryRep->data.getBool("morphLocked", false);
                const bool ownerSelected = queryRep->data.getBool("ownerSelected", false);
                const auto em = splineElementMode(queryRep->data.getString("elemMode"));
                const auto topo = spline_ops::buildCageTopology(cage);

                spline_ops::DeleteOpPlan dplan{};
                std::string derr;
                const auto dst = spline_ops::planSplineDelete(
                    topo.view(), morphLocked, ownerSelected, em, reqVerts, reqSegs, {}, {}, dplan, &derr);
                if (dst != spline_ops::Status::Ok) {
                    return {false, derr, {}, spline_ops::statusErrorCode(dst)};
                }

                (void)spline_authoring::deleteSplineElements(cage, {dplan.deleteVertices, dplan.deleteSegments, true, {}});
                const bool removed = spline_ops::shouldRemoveEmptyOwner(static_cast<u32>(cage.segments.size()));
                std::string srcHex = queryRep->data.getString("sourceId");
                if (srcHex.empty()) srcHex = reqHex;

                std::vector<u8> outBlob;
                if (!removed) {
                    std::string encErr;
                    if (!encodeSplineBlob(decodedBlob.type, {}, &cage, 1.0, outBlob, &encErr)) {
                        return {false, encErr.empty() ? "Failed to encode spline cage" : encErr, {}, "COMMAND_FAILED"};
                    }
                }
                pendingDelete = PendingWebDelete{srcHex, removed};
                fx->queueRequest(applySlot, reply::record({
                    {"phase", "apply"},
                    {"id", reqHex},
                    {"sourceId", srcHex},
                    {"removeOwner", removed},
                    {"clearSelection", dplan.clearComponentSelection}
                }), std::move(outBlob));
                return CommandResult::suspendForHostEffects();
            }
            const EntityId reqId = *CommandBus::getArg<EntityId>(args, "id");
            const auto [id, sd] = resolveEditableSpline(reqId);
            if (!sd) return {false, "Entity has no spline cage"};
            const bool morphLocked = morphTopologyLocked(scene, id);
            std::vector<u32> reqVerts, reqSegs;
            if (!splineRows(args, "vertices", sd->cage.vertices, 'v', reqVerts) ||
                !splineRows(args, "segments", sd->cage.segments, 'e', reqSegs)) {
                return {false, "Choose existing spline vertices or segments", {}, "INVALID_ARGUMENT"};
            }
            const auto topo = spline_ops::buildCageTopology(sd->cage);
            const bool selected = scene.selectedEntity() == id || scene.selectedEntity() == reqId;
            const std::string liveMode = getLiveSelectionMode(state);
            const auto em = splineElementMode(liveMode);

            spline_ops::DeleteOpPlan dplan{};
            std::string derr;
            const auto dst = spline_ops::planSplineDelete(
                topo.view(), morphLocked, selected, em, reqVerts, reqSegs, {}, {}, dplan, &derr);
            if (dst != spline_ops::Status::Ok) {
                return {false, derr, {}, spline_ops::statusErrorCode(dst)};
            }

            spline_edit::SplineSelection sel{};
            sel.vertices = std::move(dplan.deleteVertices);
            sel.segments = std::move(dplan.deleteSegments);
            SplineNodeData next = *sd;
            spline_edit::deleteSplineSelection(next.cage, sel, true);
            const auto guid = scene.guids()[scene.toDense(id)].toHex();
            const bool removed = spline_ops::shouldRemoveEmptyOwner(static_cast<u32>(next.cage.segments.size()));
            std::optional<HistoryCustomOp> selection;
            if (dplan.clearComponentSelection && !state->selectedComponents.empty()) {
                auto before = captureCompSel();
                CompSelSnap after{before.owners, before.mode, {}};
                selection = splineSelectionHistory(scene, state, std::move(before), std::move(after));
            }
            const bool clearComponents = selection.has_value();
            if (removed) {
                if (!scene.deleteEntitiesWithUndo(std::span<const EntityId>(&id, 1), true, std::move(selection)))
                    return {false, "Cannot remove the last spline segment and its owner"};
            } else {
                scene.setSplineData(id, std::move(next), true, std::move(selection));
            }
            if (clearComponents) {
                state->selectedComponents.clear();
                state->selectionScope = "objects";
                syncLiveComponentSelection(scene, state);
            }
            return CommandResult::fields({{"id", guid}, {"removed", removed}}, reqId);
        });

    bus.registerCommand(Operation::SplineLineCut,
        [&scene, state, meshes, resolveEditableSpline, captureCompSel](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                const EntityId reqId = *CommandBus::getArg<EntityId>(args, "id");
                if (!reqId.isValid() || !scene.isAlive(reqId)) {
                    return {false, "Entity not alive", {}, "NOT_FOUND"};
                }
                const u32 reqSl = scene.toDense(reqId);
                const EntityKind reqKind = scene.kinds()[reqSl];
                if (reqKind != EntityKind::Spline && reqKind != EntityKind::SplinePatch) {
                    return {false, "Choose an editable spline or one Spline Patch source", {}, "UNSUPPORTED"};
                }

                const ValueArgument lineArg{args, "line"};
                if (!lineArg || lineArg.value().kind != FrameValue::Kind::Array ||
                    lineArg.value().arrayVal.size() < 2u) {
                    return {false, "Line Cut requires at least two screen points", {}, "INVALID_ARGUMENT"};
                }
                auto lineOut = reply::array(lineArg.value().arrayVal.size());
                for (const auto& pt : lineArg.value().arrayVal) {
                    if (pt.kind != FrameValue::Kind::Array || pt.arrayVal.size() != 2u ||
                        pt.arrayVal[0].kind != FrameValue::Kind::Double || pt.arrayVal[1].kind != FrameValue::Kind::Double ||
                        !std::isfinite(pt.arrayVal[0].dblVal) || !std::isfinite(pt.arrayVal[1].dblVal)) {
                        return {false, "Expected finite [x,y] screen points", {}, "INVALID_ARGUMENT"};
                    }
                    reply::item(lineOut, reply::numbers(pt.arrayVal[0].dblVal, pt.arrayVal[1].dblVal));
                }

                const bool hasExplicitSegs = args.contains("segments");
                std::vector<std::string_view> reqSegTokens;
                if (hasExplicitSegs) {
                    const ValueArgument segArg{args, "segments"};
                    if (!segArg || segArg.value().kind != FrameValue::Kind::Array) {
                        return {false, "Expected spline segment IDs", {}, "INVALID_ARGUMENT"};
                    }
                    reqSegTokens.reserve(segArg.value().arrayVal.size());
                    for (const auto& v : segArg.value().arrayVal) {
                        if (v.kind != FrameValue::Kind::String) {
                            return {false, "Expected a spline segment ID", {}, "INVALID_ARGUMENT"};
                        }
                        reqSegTokens.emplace_back(v.strVal);
                    }
                }
                const auto* visibleArg = CommandBus::getArg<bool>(args, "visibleOnly");
                const auto* useSelArg  = CommandBus::getArg<bool>(args, "useSelection");
                const bool visibleOnly  = !visibleArg || *visibleArg;
                const bool useSelection = !useSelArg || *useSelArg;

                const std::string reqHex = scene.guids()[reqSl].toHex();
                auto* fx = state->effects;
                const u32 querySlot = fx->nextRequestSlot();
                auto* queryRep = fx->replyFor(querySlot);
                if (!queryRep) {
                    fx->queueRequest(querySlot, reply::record({
                        {"phase", "query"},
                        {"id", reqHex}
                    }));
                    return CommandResult::suspendForHostEffects();
                }
                if (!queryRep->ok) return finishHostReply(*queryRep);
                const u32 applySlot = fx->nextRequestSlot();
                if (auto* applyRep = fx->replyFor(applySlot)) {
                    return finishHostReply(*applyRep, reqId);
                }
                if (queryRep->data.kind != FrameValue::Kind::Object) {
                    return {false, "Invalid spline.lineCut query reply", {}, "COMMAND_FAILED"};
                }

                std::vector<std::string> segIds;
                if (!readHostStringArrayStrict(queryRep->data.findKey("segmentIds"), segIds)) {
                    return {false, "Invalid spline.lineCut segment list", {}, "COMMAND_FAILED"};
                }
                std::unordered_map<std::string_view, u32> segById;
                segById.reserve(segIds.size() * 2u + 1u);
                for (u32 i = 0; i < static_cast<u32>(segIds.size()); ++i) segById.emplace(segIds[i], i);

                std::vector<u32> reqSegs;
                if (hasExplicitSegs) {
                    reqSegs.reserve(reqSegTokens.size());
                    for (std::string_view tok : reqSegTokens) {
                        const auto it = segById.find(tok);
                        if (it == segById.end()) {
                            return {false, "Unknown spline segment", {}, "INVALID_ARGUMENT"};
                        }
                        reqSegs.push_back(it->second);
                    }
                }

                const std::string elemModeStr = queryRep->data.getString("elemMode");
                const auto em = splineElementMode(elemModeStr);
                const bool isPatchSurface = queryRep->data.getBool("isPatchSurface", reqKind == EntityKind::SplinePatch);
                const bool morphLocked    = queryRep->data.getBool("morphLocked", false);
                const bool ownerSelected  = queryRep->data.getBool("ownerSelected", false);
                const bool surfaceShaded  = queryRep->data.getBool("surfaceShaded", true);
                const bool displayReady   = queryRep->data.getBool("displayReady", true);

                u32 cellCount = 0u;
                if (const auto* ccV = queryRep->data.findKey("cellCount");
                    ccV && ccV->kind != FrameValue::Kind::Null && ccV->kind != FrameValue::Kind::Undefined) {
                    if (!readHostU32Strict(*ccV, cellCount)) {
                        return {false, "Invalid spline.lineCut cell count", {}, "COMMAND_FAILED"};
                    }
                }

                std::vector<u32> selSegs, selCells;
                if (!hasExplicitSegs && useSelection && ownerSelected) {
                    std::vector<std::string> rawSel;
                    if (!readHostStringArrayStrict(queryRep->data.findKey("selection"), rawSel)) {
                        return {false, "Invalid spline.lineCut selection", {}, "COMMAND_FAILED"};
                    }
                    if (em == spline_ops::ElemMode::Edge) {
                        for (const auto& tok : rawSel) {
                            if (const auto it = segById.find(tok); it != segById.end()) selSegs.push_back(it->second);
                        }
                    } else if (em == spline_ops::ElemMode::Polygon) {
                        for (const auto& tok : rawSel) {
                            const auto cell = splineCellIndex(tok);
                            if (!cell) return {false, "Invalid selected spline cell", {}, "INVALID_ARGUMENT"};
                            selCells.push_back(*cell);
                        }
                    }
                }

                std::vector<std::array<u32, 2>> segEnds(segIds.size(), {0u, 0u});
                std::vector<u32> cellEdgeOffsets;
                if (cellCount > 0u) cellEdgeOffsets.assign(static_cast<size_t>(cellCount) + 1u, 0u);
                spline_ops::CageTopologyView topo{};
                topo.vertexCount     = 1u;
                topo.segEnds         = segEnds;
                topo.cellEdgeOffsets = cellEdgeOffsets;

                spline_ops::LineCutOpPlan lcPlan{};
                std::string lcErr;
                const auto lcSt = spline_ops::planSplineLineCut(
                    topo, morphLocked, isPatchSurface, ownerSelected, visibleOnly, surfaceShaded,
                    useSelection, em, hasExplicitSegs, reqSegs, selSegs, selCells, lcPlan, &lcErr);
                if (lcSt != spline_ops::Status::Ok) {
                    return {false, lcErr, {}, spline_ops::statusErrorCode(lcSt)};
                }
                if (!displayReady) {
                    return {false, "Spline display is not ready", {}, "NOT_READY"};
                }

                auto plannedSegs = reply::array(lcPlan.segments.size());
                for (u32 si : lcPlan.segments) reply::item(plannedSegs, segIds[si]);
                const char* postModeStr =
                    lcPlan.postSelectMode == spline_ops::ElemMode::Vertex ? "vertex" :
                    lcPlan.postSelectMode == spline_ops::ElemMode::Edge ? "edge" :
                    lcPlan.postSelectMode == spline_ops::ElemMode::Polygon ? "polygon" : "object";
                std::string srcHex = queryRep->data.getString("sourceId");
                if (srcHex.empty()) srcHex = reqHex;
                fx->queueRequest(applySlot, reply::record({
                    {"phase", "apply"},
                    {"id", reqHex},
                    {"sourceId", srcHex},
                    {"line", std::move(lineOut)},
                    {"isPatchSurface", isPatchSurface},
                    {"testDepth", lcPlan.testDepth},
                    {"hasSegmentsFilter", lcPlan.hasSegmentsFilter},
                    {"segments", std::move(plannedSegs)},
                    {"hasCellsFilter", lcPlan.hasCellsFilter},
                    {"cells", reply::list(lcPlan.cells)},
                    {"postSelectMode", postModeStr}
                }));
                return CommandResult::suspendForHostEffects();
            }
            const EntityId reqId = *CommandBus::getArg<EntityId>(args, "id");
            const auto [id, sd] = resolveEditableSpline(reqId);
            if (!sd) return {false, "Entity has no spline cage"};
            const ValueArgument line{args, "line"};
            const auto& list = line.value();
            if (!line || list.kind != FrameValue::Kind::Array ||
                list.arrayVal.size() < 2) {
                return {false, "Line Cut requires at least two screen points", {}, "INVALID_ARGUMENT"};
            }
            spline_line_cut::Options options{};
            options.line.reserve(list.arrayVal.size());
            for (const auto& pt : list.arrayVal) {
                if (pt.kind != FrameValue::Kind::Array || pt.arrayVal.size() != 2 ||
                    pt.arrayVal[0].kind != FrameValue::Kind::Double || pt.arrayVal[1].kind != FrameValue::Kind::Double ||
                    !std::isfinite(pt.arrayVal[0].dblVal) || !std::isfinite(pt.arrayVal[1].dblVal)) {
                    return {false, "Expected finite [x,y] screen points", {}, "INVALID_ARGUMENT"};
                }
                options.line.push_back({pt.arrayVal[0].dblVal, pt.arrayVal[1].dblVal});
            }

            std::unordered_map<std::string_view, u32> segById;
            segById.reserve(sd->cage.segments.size() * 2u + 1u);
            for (u32 i = 0; i < sd->cage.segments.size(); ++i) segById.emplace(sd->cage.segments[i].id, i);

            const auto* useSel = CommandBus::getArg<bool>(args, "useSelection");
            const auto mode = getLiveSelectionMode(state);
            const bool selected = scene.selectedEntity() == id || scene.selectedEntity() == reqId;
            const auto em = splineElementMode(mode);

            bool hasExplicitSegs = false;
            std::vector<u32> reqSegs, selSegs, selCells;
            if (args.contains("segments")) {
                const ValueArgument segs{args, "segments"};
                const auto& array = segs.value();
                if (!segs || array.kind != FrameValue::Kind::Array)
                    return {false, "Expected spline segment IDs", {}, "INVALID_ARGUMENT"};
                hasExplicitSegs = true;
                reqSegs.reserve(array.arrayVal.size());
                for (const auto& v : array.arrayVal) {
                    if (v.kind != FrameValue::Kind::String) return {false, "Expected a spline segment ID", {}, "INVALID_ARGUMENT"};
                    auto it = segById.find(v.strVal);
                    if (it == segById.end()) return {false, "Unknown spline segment", {}, "INVALID_ARGUMENT"};
                    reqSegs.push_back(it->second);
                }
            } else if ((!useSel || *useSel) && selected && !state->selectedComponents.empty()) {
                if (mode == "edge") {
                    for (const auto& tok : state->selectedComponents) {
                        if (auto it = segById.find(tok); it != segById.end()) selSegs.push_back(it->second);
                    }
                } else if (mode == "polygon") {
                    for (const auto& tok : state->selectedComponents) {
                        const auto cell = splineCellIndex(tok);
                        if (!cell) return {false, "Invalid selected spline cell", {}, "INVALID_ARGUMENT"};
                        selCells.push_back(*cell);
                    }
                }
            }

            const bool morphLocked = morphTopologyLocked(scene, id);
            const u32 slot = scene.toDense(id);
            const auto parent = scene.parentOf(id);
            const bool isPatch = sd->isSurfacePatch || scene.kinds()[slot] == EntityKind::SplinePatch ||
                (parent.isValid() && scene.kinds()[scene.toDense(parent)] == EntityKind::SplinePatch);
            const auto* visible = CommandBus::getArg<bool>(args, "visibleOnly");
            const auto shading = scene.savedViewShading(static_cast<u8>(state->activeViewIndex));
            const bool surfaceShaded = state->viewport.surfaceShaded ? state->viewport.surfaceShaded() : (shading < 3 || shading > 5);
            const std::vector<SplineCell> resolvedCells = sd->cage.sourceCells.empty()
                ? resolveSplineCells(sd->cage) : sd->cage.sourceCells;
            const auto topo = spline_ops::buildCageTopology(sd->cage, resolvedCells);

            spline_ops::LineCutOpPlan lcPlan{};
            std::string lcErr;
            const auto lcSt = spline_ops::planSplineLineCut(
                topo.view(), morphLocked, isPatch, selected, !visible || *visible, surfaceShaded,
                !useSel || *useSel, em, hasExplicitSegs, reqSegs, selSegs, selCells, lcPlan, &lcErr);
            if (lcSt != spline_ops::Status::Ok) {
                return {false, lcErr, {}, spline_ops::statusErrorCode(lcSt)};
            }
            options.hasSegmentsFilter = lcPlan.hasSegmentsFilter;
            if (lcPlan.hasSegmentsFilter) {
                options.segments.reserve(lcPlan.segments.size());
                for (u32 si : lcPlan.segments) options.segments.push_back(sd->cage.segments[si].id);
            }
            options.hasCellsFilter = lcPlan.hasCellsFilter;
            options.cells = std::move(lcPlan.cells);

            refreshTransforms(scene, *state);
            const auto [camera, width, height] = activePane(*state);
            spline_line_cut::Result cut{};
            std::string error;
            if (!cutSplineInView(scene, id, meshes ? std::span<const CanonicalMesh>(*meshes) : std::span<const CanonicalMesh>{},
                                 camera, width, height, lcPlan.testDepth, std::move(options), cut, error)) {
                return {false, error};
            }
            if (cut.changed) {
                HistoryCustomOp op{};
                if (lcPlan.postSelectMode != spline_ops::ElemMode::Object) {
                    CompSelSnap before = captureCompSel();
                    CompSelSnap after{before.owners, mode, {}};
                    if (lcPlan.postSelectMode == spline_ops::ElemMode::Edge) after.components = cut.segments;
                    if (lcPlan.postSelectMode == spline_ops::ElemMode::Vertex) after.components = cut.vertices;
                    op = splineSelectionHistory(scene, state, std::move(before), std::move(after));
                    op.sceneRedoFn(scene);
                }
                commitSplineCut(scene, id, cut, std::move(op));
            }
            return CommandResult::fields({{"id", scene.guids()[scene.toDense(id)].toHex()}, {"changed", cut.changed},
                {"vertices", reply::list(cut.vertices)}, {"segments", reply::list(cut.segments)}}, id);
        });

    struct PendingWebOutline {
        std::string  srcHex;
        reply::Value report;
        reply::Value generated;
    };
    bus.registerCommand(Operation::SplineOutline,
        [&scene, meshes, state, readDouble, resolveEditableSpline, captureCompSel,
         pendingOutline = std::optional<PendingWebOutline>{}](const CommandArgs& args) mutable -> CommandResult {
            if (!meshes && state->effects) {
                const EntityId reqId = *CommandBus::getArg<EntityId>(args, "id");
                if (!reqId.isValid() || !scene.isAlive(reqId)) {
                    return {false, "Entity not alive", {}, "NOT_FOUND"};
                }
                const u32 reqSl = scene.toDense(reqId);
                const EntityKind reqKind = scene.kinds()[reqSl];
                if (reqKind != EntityKind::Spline && reqKind != EntityKind::SplinePatch) {
                    return {false, "Choose an editable spline", {}, "UNSUPPORTED"};
                }
                const f64 distMm = readDouble(args, "distance", std::numeric_limits<f64>::quiet_NaN());
                if (!std::isfinite(distMm)) {
                    return {false, "Outline distance must be finite", {}, "INVALID_ARGUMENT"};
                }
                const bool inner = CommandBus::getArg<bool>(args, "inner") ? *CommandBus::getArg<bool>(args, "inner") : false;
                const ValueArgument segArg{args, "segments"};
                const bool hasExplicitSegs = segArg && !segArg.emptyText();
                if (hasExplicitSegs && segArg.value().kind != FrameValue::Kind::Array) {
                    return {false, "segments must be a JSON array", {}, "INVALID_ARGUMENT"};
                }

                const std::string reqHex = scene.guids()[reqSl].toHex();
                auto* fx = state->effects;
                const u32 querySlot = fx->nextRequestSlot();
                auto* queryRep = fx->replyFor(querySlot);
                if (!queryRep) {
                    pendingOutline.reset();
                    fx->queueRequest(querySlot, reply::record({
                        {"phase", "query"},
                        {"id", reqHex}
                    }));
                    return CommandResult::suspendForHostEffects();
                }
                if (!queryRep->ok) {
                    pendingOutline.reset();
                    return finishHostReply(*queryRep);
                }
                const u32 applySlot = fx->nextRequestSlot();
                if (auto* applyRep = fx->replyFor(applySlot)) {
                    auto saved = std::move(pendingOutline);
                    pendingOutline.reset();
                    if (!applyRep->ok) return finishHostReply(*applyRep);
                    if (!saved) return {false, "Missing pending spline.outline state", {}, "COMMAND_FAILED"};
                    return CommandResult::fields({
                        {"id", std::move(saved->srcHex)},
                        {"report", std::move(saved->report)},
                        {"generated", std::move(saved->generated)}
                    }, reqId);
                }
                const auto cageBytes = hostReplySplineBytes(*queryRep);
                if (cageBytes.empty()) {
                    return {false, "Choose an editable spline", {}, "UNSUPPORTED"};
                }
                SplineAuthoringBlob decodedBlob{};
                std::string decErr;
                if (!decodeSplineBlob(cageBytes, decodedBlob, &decErr) || !decodedBlob.data) {
                    return {false, decErr.empty() ? "Invalid spline cage payload" : decErr, {}, "INVALID_ARGUMENT"};
                }
                SplineCageData cage = std::move(*decodedBlob.data);
                spline_edit::ensureCanonicalCageIds(cage);

                std::unordered_map<std::string_view, u32> vById, sById;
                vById.reserve(cage.vertices.size() * 2u + 1u);
                for (u32 i = 0; i < static_cast<u32>(cage.vertices.size()); ++i) vById.emplace(cage.vertices[i].id, i);
                sById.reserve(cage.segments.size() * 2u + 1u);
                for (u32 i = 0; i < static_cast<u32>(cage.segments.size()); ++i) sById.emplace(cage.segments[i].id, i);

                std::vector<u32> reqSegs;
                if (hasExplicitSegs) {
                    for (const auto& el : segArg.value().arrayVal) {
                        i64 iv = -1;
                        if (exactIndex(el, iv)) {
                            if (iv < 0 || static_cast<size_t>(iv) >= cage.segments.size())
                                return {false, "Choose valid spline segments", {}, "INVALID_ARGUMENT"};
                            reqSegs.push_back(static_cast<u32>(iv));
                        } else if (el.kind == FrameValue::Kind::String) {
                            const auto it = sById.find(el.strVal);
                            if (it == sById.end()) return {false, "Choose valid spline segments", {}, "INVALID_ARGUMENT"};
                            reqSegs.push_back(it->second);
                        } else {
                            return {false, "Choose valid spline segments", {}, "INVALID_ARGUMENT"};
                        }
                    }
                }

                std::vector<std::string> rawSel;
                if (!readHostStringArrayStrict(queryRep->data.findKey("selection"), rawSel)) {
                    return {false, "Invalid outline selection state", {}, "COMMAND_FAILED"};
                }
                const bool editingThis = queryRep->data.getBool("editingThis", false);
                std::vector<u32> selVerts, selSegs, selCells;
                if (!hasExplicitSegs && editingThis) {
                    for (const auto& tok : rawSel) {
                        if (const auto it = vById.find(tok); it != vById.end()) selVerts.push_back(it->second);
                        else if (const auto itS = sById.find(tok); itS != sById.end()) selSegs.push_back(itS->second);
                        else if (const auto ci = splineCellIndex(tok); ci) selCells.push_back(*ci);
                    }
                }

                std::vector<SplineCell> resolvedCells;
                if (!selCells.empty()) {
                    cage_resolver::ResolveResult resolved{};
                    if (cage_resolver::resolveCage(cage, cage_resolver::ResolveOptions{}, resolved, nullptr)) {
                        resolvedCells.reserve(resolved.fills.size());
                        for (auto& fill : resolved.fills) resolvedCells.push_back({std::move(fill.loops)});
                    }
                }
                const auto topo = spline_ops::buildCageTopology(cage, resolvedCells);
                const bool morphLocked = queryRep->data.getBool("morphLocked", false);

                spline_ops::OutlineOpPlan oplan{};
                std::string oerr;
                const auto ost = spline_ops::planSplineOutline(
                    topo.view(), morphLocked, distMm, inner, hasExplicitSegs, reqSegs,
                    selVerts, selSegs, selCells, oplan, &oerr);
                if (ost != spline_ops::Status::Ok) {
                    return {false, oerr, {}, spline_ops::statusErrorCode(ost)};
                }

                std::string srcHex = queryRep->data.getString("sourceId");
                if (srcHex.empty()) srcHex = reqHex;
                if (std::abs(oplan.distanceMm) < 1e-12) {
                    return CommandResult::fields({
                        {"id", srcHex},
                        {"report", reply::record({
                            {"distance", 0.0},
                            {"inner", oplan.inner},
                            {"inputCurves", 0u},
                            {"generatedCurves", 0u},
                            {"outputSegments", 0u}
                        })},
                        {"generated", reply::record({{"components", reply::array()}})}
                    }, reqId);
                }

                std::vector<std::string> segIds;
                segIds.reserve(oplan.segments.size());
                for (u32 si : oplan.segments) segIds.push_back(cage.segments[si].id);

                spline_outline_cage::OutlineOptions opts{};
                opts.inner = oplan.inner;
                spline_outline_cage::PreparedSplineOutline prepared{};
                spline_outline_cage::OutlineApplyResult res{};
                std::string kerr;
                if (!spline_outline_cage::prepareSplineOutline(cage, segIds, opts, prepared, &kerr) ||
                    !spline_outline_cage::applySplineOutline(cage, segIds, oplan.distanceMm, opts.inner, prepared, res, &kerr)) {
                    return {false, kerr.empty() ? "Spline outline failed" : kerr, {}, "INVALID_ARGUMENT"};
                }
                if (!res.data.sourceCells.empty()) {
                    res.data.sourceCells.clear();
                    res.data.version = 2;
                }

                auto comps = reply::array(res.generated.components.size());
                for (const auto& c : res.generated.components) {
                    reply::item(comps, reply::record({
                        {"closed", c.closed},
                        {"vertices", reply::list(c.vertices)},
                        {"segments", reply::list(c.segments)},
                        {"sourceSegments", reply::list(c.sourceSegments)}
                    }));
                }
                auto generated = reply::record({
                    {"vertices", reply::list(res.generated.vertices)},
                    {"segments", reply::list(res.generated.segments)},
                    {"components", std::move(comps)}
                });
                auto reportVal = buildWebOutlineReport(res);

                std::vector<u8> outBlob;
                std::string encErr;
                if (!encodeSplineBlob(decodedBlob.type, {}, &res.data, 1.0, outBlob, &encErr)) {
                    return {false, encErr.empty() ? "Failed to encode outlined spline cage" : encErr, {}, "COMMAND_FAILED"};
                }
                auto applyParams = reply::record({
                    {"phase", "apply"},
                    {"id", reqHex},
                    {"sourceId", srcHex}
                });
                if (!rawSel.empty()) {
                    std::unordered_set<std::string_view> alive;
                    alive.reserve((res.data.vertices.size() + res.data.segments.size()) * 2u + 1u);
                    for (const auto& v : res.data.vertices) alive.insert(v.id);
                    for (const auto& s : res.data.segments) alive.insert(s.id);
                    std::vector<std::string> nextSel;
                    nextSel.reserve(rawSel.size());
                    for (const auto& k : rawSel) {
                        if (alive.contains(k)) nextSel.push_back(k);
                    }
                    reply::field(applyParams, "selection", reply::list(nextSel));
                }
                pendingOutline = PendingWebOutline{srcHex, std::move(reportVal), std::move(generated)};
                fx->queueRequest(applySlot, std::move(applyParams), std::move(outBlob));
                return CommandResult::suspendForHostEffects();
            }
            const EntityId reqId = *CommandBus::getArg<EntityId>(args, "id");
            const auto [id, sd] = resolveEditableSpline(reqId);
            if (!sd) return {false, "Choose an editable spline", {}, "UNSUPPORTED"};
            const bool morphLocked = morphTopologyLocked(scene, id);
            const f64 distMm = readDouble(args, "distance", std::numeric_limits<f64>::quiet_NaN());
            const bool inner = CommandBus::getArg<bool>(args, "inner") ? *CommandBus::getArg<bool>(args, "inner") : false;

            SplineNodeData next = *sd;
            spline_edit::ensureCanonicalCageIds(next.cage);
            std::unordered_map<std::string_view, u32> vById, sById;
            vById.reserve(next.cage.vertices.size() * 2u + 1u);
            for (u32 i = 0; i < next.cage.vertices.size(); ++i) vById.emplace(next.cage.vertices[i].id, i);
            sById.reserve(next.cage.segments.size() * 2u + 1u);
            for (u32 i = 0; i < next.cage.segments.size(); ++i) sById.emplace(next.cage.segments[i].id, i);

            bool hasExplicitSegs = false;
            std::vector<u32> reqSegs, selVerts, selSegs, selCells;
            if (const ValueArgument sStr{args, "segments"}; sStr && !sStr.emptyText()) {
                hasExplicitSegs = true;
                const auto& arr = sStr.value();
                if (arr.kind != FrameValue::Kind::Array) {
                    return {false, "segments must be a JSON array", {}, "INVALID_ARGUMENT"};
                }
                for (const auto& el : arr.arrayVal) {
                    i64 iv = -1;
                    if (exactIndex(el, iv)) {
                        if (iv < 0 || static_cast<size_t>(iv) >= next.cage.segments.size())
                            return {false, "Choose valid spline segments", {}, "INVALID_ARGUMENT"};
                        reqSegs.push_back(static_cast<u32>(iv));
                    } else if (el.kind == FrameValue::Kind::String) {
                        auto it = sById.find(el.strVal);
                        if (it == sById.end()) return {false, "Choose valid spline segments", {}, "INVALID_ARGUMENT"};
                        reqSegs.push_back(it->second);
                    } else {
                        return {false, "Choose valid spline segments", {}, "INVALID_ARGUMENT"};
                    }
                }
            } else if ((scene.selectedEntity() == id || scene.selectedEntity() == reqId) && !state->selectedComponents.empty()) {
                for (const auto& tok : state->selectedComponents) {
                    if (auto it = vById.find(tok); it != vById.end()) selVerts.push_back(it->second);
                    else if (auto itS = sById.find(tok); itS != sById.end()) selSegs.push_back(itS->second);
                    else if (auto ci = splineCellIndex(tok); ci) selCells.push_back(*ci);
                }
            }

            const std::vector<SplineCell> resolvedCells = next.cage.sourceCells.empty()
                ? resolveSplineCells(next.cage) : next.cage.sourceCells;
            const auto topo = spline_ops::buildCageTopology(next.cage, resolvedCells);
            spline_ops::OutlineOpPlan oplan{};
            std::string oerr;
            const auto ost = spline_ops::planSplineOutline(
                topo.view(), morphLocked, distMm, inner, hasExplicitSegs, reqSegs,
                selVerts, selSegs, selCells, oplan, &oerr);
            if (ost != spline_ops::Status::Ok) {
                return {false, oerr, {}, spline_ops::statusErrorCode(ost)};
            }

            std::vector<std::string> segIds;
            segIds.reserve(oplan.segments.size());
            for (u32 si : oplan.segments) segIds.push_back(next.cage.segments[si].id);

            spline_outline_cage::OutlineOptions opts{};
            opts.inner = oplan.inner;
            spline_outline_cage::PreparedSplineOutline prepared{};
            spline_outline_cage::OutlineApplyResult res{};
            std::string kerr;
            const f64 dist = oplan.distanceMm * 0.001;
            if (std::abs(dist) >= 1e-12) {
                if (!spline_outline_cage::prepareSplineOutline(next.cage, segIds, opts, prepared, &kerr) ||
                    !spline_outline_cage::applySplineOutline(next.cage, segIds, dist, opts.inner, prepared, res, &kerr)) {
                    return {false, kerr.empty() ? "Spline outline failed" : kerr, {}, "INVALID_ARGUMENT"};
                }
                next.cage = std::move(res.data);
                if (!next.cage.sourceCells.empty()) {
                    next.cage.sourceCells.clear();
                    next.cage.version = 2;
                }
                std::optional<HistoryCustomOp> selHist;
                if ((scene.selectedEntity() == id || scene.selectedEntity() == reqId) && !state->selectedComponents.empty()) {
                    CompSelSnap before = captureCompSel();
                    std::unordered_set<std::string_view> alive;
                    for (const auto& v : next.cage.vertices) alive.insert(v.id);
                    for (const auto& s : next.cage.segments) alive.insert(s.id);
                    CompSelSnap after = before;
                    after.components.clear();
                    for (const auto& k : before.components) if (alive.contains(k)) after.components.push_back(k);
                    if (after.components != before.components) {
                        state->selectedComponents = after.components;
                        selHist = splineSelectionHistory(scene, state, std::move(before), std::move(after));
                    }
                }
                scene.setSplineData(id, std::move(next), true, std::move(selHist));
                if (selHist.has_value()) syncLiveComponentSelection(scene, state);
            }

            auto comps = reply::array(res.generated.components.size());
            for (const auto& c : res.generated.components) {
                reply::item(comps, reply::record({
                    {"closed", c.closed},
                    {"vertices", reply::list(c.vertices)},
                    {"segments", reply::list(c.segments)},
                    {"sourceSegments", reply::list(c.sourceSegments)}
                }));
            }
            auto generated = reply::record({
                {"vertices", reply::list(res.generated.vertices)},
                {"segments", reply::list(res.generated.segments)},
                {"components", std::move(comps)}
            });
            reply::Value reportVal{};
            if (res.hasReport) {
                if (res.report.is3D) {
                    reportVal = reply::record({
                        {"backend", res.report.backend},
                        {"inputCurves", res.report.inputCurves},
                        {"outputCurves", res.report.outputCurves},
                        {"offsetCurves", res.report.offsetCurves},
                        {"joinCurves", res.report.joinCurves},
                        {"maxFitError", res.report.maxFitError},
                        {"milliseconds", res.report.milliseconds}
                    });
                } else {
                    const auto& st2 = res.report.stats2D;
                    reportVal = reply::record({
                        {"backend", st2.backend},
                        {"inputCurves", st2.inputCurves},
                        {"outputCurves", st2.outputCurves},
                        {"outputContours", st2.outputContours},
                        {"fitTolerance", st2.fitTolerance},
                        {"sampleTolerance", st2.sampleTolerance},
                        {"milliseconds", st2.milliseconds}
                    });
                }
            }
            return CommandResult::fields({
                {"id", scene.guids()[scene.toDense(id)].toHex()},
                {"addedSegments", res.generated.segments.size()},
                {"generated", std::move(generated)},
                {"report", std::move(reportVal)}
            }, reqId);
        });

    bus.registerCommand(Operation::SplineRebuild,
        [&scene, meshes, state, resolveEditableSpline](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive", {}, "NOT_FOUND"};
            if (!meshes && state->effects) {
                const u32 sl = scene.toDense(id);
                const EntityKind k = scene.kinds()[sl];
                const bool isGeneratedSurface =
                    k == EntityKind::SplinePatch || k == EntityKind::Extrude ||
                    k == EntityKind::Sweep || k == EntityKind::Lathe ||
                    k == EntityKind::Boolean || k == EntityKind::Unite ||
                    k == EntityKind::ParamSolid;
                if (!isGeneratedSurface) {
                    return {false, "A generated spline surface is required", {}, "UNSUPPORTED"};
                }
                auto* fx = state->effects;
                const u32 applySlot = fx->nextRequestSlot();
                if (auto* applyRep = fx->replyFor(applySlot)) {
                    return finishHostReply(*applyRep, id);
                }
                fx->queueRequest(applySlot, reply::record({
                    {"phase", "apply"},
                    {"id", scene.guids()[sl].toHex()}
                }));
                return CommandResult::suspendForHostEffects();
            }
            const auto [splineEid, sd] = resolveEditableSpline(id);
            (void)splineEid;
            if (!sd && scene.kinds()[scene.toDense(id)] != EntityKind::SplinePatch) {
                return {false, "Entity has no spline cage"};
            }
            JobSystem jobs(1);
            scene.evaluateHierarchy(jobs);
            scene.markCadDirty();
            if (meshes) scene.publishCad(*meshes);
            return {true, "Rebuilt spline surface", id};
        });

    bus.registerCommand(Operation::SplineReplace,
        [&scene, meshes, state, resolveEditableSpline](const CommandArgs& args) -> CommandResult {
            const EntityId reqId = *CommandBus::getArg<EntityId>(args, "id");
            if (!reqId.isValid() || !scene.isAlive(reqId)) return {false, "Entity not alive", {}, "NOT_FOUND"};
            const bool preview = CommandBus::getArg<bool>(args, "preview") && *CommandBus::getArg<bool>(args, "preview");
            const u32 reqSl = scene.toDense(reqId);
            const EntityKind reqKind = scene.kinds()[reqSl];
            if (!meshes && state->effects) {
                if (reqKind == EntityKind::SplinePatch) {
                    const auto kids = scene.childrenOf(reqId);
                    if (!kids.empty()) {
                        u32 splineKids = 0u;
                        bool hasParamSpline = false;
                        bool hasInstance = false;
                        for (EntityId ch : kids) {
                            if (!scene.isAlive(ch)) continue;
                            const EntityKind ck = scene.kinds()[scene.toDense(ch)];
                            if (ck == EntityKind::Spline) ++splineKids;
                            else if (ck == EntityKind::ParamSpline) hasParamSpline = true;
                            else if (ck == EntityKind::Instance) hasInstance = true;
                        }
                        if (hasParamSpline || splineKids > 1u || (splineKids == 0u && !hasInstance)) {
                            return {false, "Address one editable source spline", {}, "INVALID_ARGUMENT"};
                        }
                    }
                } else if (reqKind != EntityKind::Spline) {
                    return {false, "Convert to an editable spline/patch first", {}, "UNSUPPORTED"};
                }

                auto* fx = state->effects;
                const u32 applySlot = fx->nextRequestSlot();
                if (auto* applyRep = fx->replyFor(applySlot)) {
                    return finishHostReply(*applyRep, reqId);
                }

                const ValueArgument dStr{args, "data"};
                if (!dStr || dStr.emptyText()) {
                    return {false, "Expected vertices, segments and sequences", {}, "INVALID_ARGUMENT"};
                }
                if (preview && dStr.value().kind != FrameValue::Kind::Object) {
                    return {false, "Sweep preview needs a structured spline cage", {}, "INVALID_ARGUMENT"};
                }
                SplineCageData cage{};
                std::string parseErr;
                if (!parseWebSplineReplaceCage(dStr.value(), cage, parseErr)) {
                    return {false, parseErr, {}, "INVALID_ARGUMENT"};
                }
                const SplineShapeType shapeType = (reqKind == EntityKind::SplinePatch)
                    ? SplineShapeType::SplinePatch : SplineShapeType::Spline;
                std::vector<u8> outBlob;
                std::string codecErr;
                if (!encodeSplineBlob(shapeType, {}, &cage, 1.0, outBlob, &codecErr)) {
                    return {false, codecErr.empty() ? "Invalid spline cage" : codecErr, {}, "INVALID_ARGUMENT"};
                }
                SplineAuthoringBlob roundTrip{};
                if (!decodeSplineBlob(outBlob, roundTrip, &codecErr) || !roundTrip.data) {
                    return {false, codecErr.empty() ? "Invalid spline cage" : codecErr, {}, "INVALID_ARGUMENT"};
                }
                const auto val = spline_authoring::validateSpline(*roundTrip.data);
                if (!val.ok) {
                    std::string joined;
                    for (size_t i = 0; i < val.errors.size(); ++i) {
                        if (i) joined += "; ";
                        joined += val.errors[i];
                    }
                    return {false, joined.empty() ? "Invalid spline cage" : joined, {}, "INVALID_ARGUMENT"};
                }

                auto applyReq = reply::record({
                    {"phase", "apply"},
                    {"id", scene.guids()[reqSl].toHex()}
                });
                if (preview) reply::field(applyReq, "preview", true);
                fx->queueRequest(applySlot, std::move(applyReq), std::move(outBlob));
                return CommandResult::suspendForHostEffects();
            }
            if (reqKind == EntityKind::ParamSpline) {
                return {false, "Parametric spline is not editable; make it editable first"};
            }
            const auto [resId, curSd] = resolveEditableSpline(reqId);
            if (!curSd && reqKind == EntityKind::SplinePatch) {
                return {false, "SplinePatch has multiple or non-editable sources; edit a specific source spline"};
            }
            if (!curSd && reqKind != EntityKind::Spline) {
                return {false, "Entity is not a spline"};
            }
            const EntityId id = resId.isValid() ? resId : reqId;
            if (scene.kinds()[scene.toDense(id)] != EntityKind::Spline) {
                return {false, "Parametric spline is not editable; make it editable first"};
            }
            const ValueArgument dStr{args, "data"};
            if (!dStr || dStr.emptyText()) return {false, "data is required"};
            const auto& root = dStr.value();
            if (root.kind == FrameValue::Kind::Undefined) return {false, "data must be valid JSON"};
            if (preview && root.kind != FrameValue::Kind::Object) {
                return {false, "Sweep preview needs a structured spline cage", {}, "INVALID_ARGUMENT"};
            }

            auto replaced = [&](std::string message) {
                if (meshes) scene.publishCad(*meshes);
                auto result = entityValue(scene, meshes, reqId);
                reply::field(result, "message", std::move(message));
                return CommandResult::data(std::move(result), reqId);
            };
            auto parseVec3Mm = [](const FrameValue& j, Vec3d& out) -> bool {
                if (j.kind != FrameValue::Kind::Array || j.arrayVal.size() != 3u) return false;
                for (size_t i = 0; i < 3u; ++i) {
                    if (j.arrayVal[i].kind != FrameValue::Kind::Double || !std::isfinite(j.arrayVal[i].dblVal)) return false;
                }
                out = {j.arrayVal[0].dblVal, j.arrayVal[1].dblVal, j.arrayVal[2].dblVal};
                return true;
            };

            SplineNodeData next{};
            if (curSd) next = *curSd;
            next.cage = SplineCageData{};

            if (root.kind == FrameValue::Kind::Array) {
                if (root.arrayVal.size() < 2u) return {false, "data must include at least 2 control points"};
                std::vector<Vec3d> pts;
                pts.reserve(root.arrayVal.size());
                for (const auto& el : root.arrayVal) {
                    Vec3d p{};
                    if (!parseVec3Mm(el, p)) return {false, "Each spline point must be a finite [x,y,z] triple"};
                    pts.push_back(p * 0.001);
                }
                u32 prev = kInvalidU32;
                for (const Vec3d& p : pts) {
                    prev = spline_edit::appendSplinePoint(next.cage, p, prev, false, false);
                }
                scene.setSplineData(id, next, true);
                return replaced("Replaced spline cage (" + std::to_string(pts.size()) + " pts)");
            }

            if (root.kind == FrameValue::Kind::Object) {
                const FrameValue* vertsJ = root.findKey("vertices");
                const FrameValue* segsJ  = root.findKey("segments");
                if (!vertsJ || vertsJ->kind != FrameValue::Kind::Object || vertsJ->objectVal.empty()) {
                    return {false, "Structured spline data requires non-empty 'vertices' object"};
                }
                if (!segsJ || segsJ->kind != FrameValue::Kind::Object) {
                    return {false, "Structured spline data requires 'segments' object"};
                }
                std::unordered_map<std::string, u32> vertIdxById;
                std::unordered_map<std::string, u32> segIdxById;
                auto readAngle = [](const FrameValue& approx, f64& value) {
                    const auto* angle = approx.findKey("angle");
                    if (!angle || angle->kind != FrameValue::Kind::Double || !std::isfinite(angle->dblVal) || angle->dblVal <= 0) return false;
                    value = angle->dblVal;
                    return true;
                };
                if (const auto* version = root.findKey("version")) {
                    i64 n;
                    if (!exactIndex(*version, n) || n < 1 || n > std::numeric_limits<u16>::max())
                        return {false, "Invalid spline version"};
                    next.cage.version = static_cast<u16>(n);
                }
                if (const auto* approx = root.findKey("approximation"); approx && !readAngle(*approx, next.cage.approxAngle))
                    return {false, "Invalid spline approximation"};
                for (const auto& [vk, vv] : vertsJ->objectVal) {
                    Vec3d p{};
                    if (!parseVec3Mm(vv, p)) return {false, "Structured vertex '" + vk + "' must be a finite [x,y,z] triple"};
                    const u32 idx = static_cast<u32>(next.cage.vertices.size());
                    if (vk.empty() || !vertIdxById.emplace(vk, idx).second) {
                        return {false, "Duplicate or empty spline vertex ID: " + vk};
                    }
                    next.cage.vertices.push_back({vk, p});
                }
                if (const auto* free = root.findKey("freeHandles")) {
                    if (free->kind != FrameValue::Kind::Object) return {false, "freeHandles must be an object"};
                    std::unordered_set<u32> seen;
                    for (const auto& [v, pair] : free->objectVal) {
                        const auto it = vertIdxById.find(v);
                        if (it == vertIdxById.end() || !seen.insert(it->second).second)
                            return {false, "Invalid free handle vertex: " + v};
                        const auto* in = pair.findKey("in");
                        const auto* out = pair.findKey("out");
                        SplineFreeHandle h{it->second};
                        if (!in || !out || !parseVec3Mm(*in, h.in) || !parseVec3Mm(*out, h.out))
                            return {false, "Invalid free handles at vertex: " + v};
                        next.cage.freeHandles.push_back(h);
                    }
                }
                for (const auto& [sk, sv] : segsJ->objectVal) {
                    if (sv.kind != FrameValue::Kind::Object) return {false, "Segment '" + sk + "' must be a JSON object"};
                    const FrameValue* aJ = sv.findKey("a");
                    const FrameValue* bJ = sv.findKey("b");
                    if (!aJ || aJ->kind != FrameValue::Kind::String || !bJ || bJ->kind != FrameValue::Kind::String) {
                        return {false, "Segment '" + sk + "' requires string endpoints 'a' and 'b'"};
                    }
                    auto itA = vertIdxById.find(aJ->strVal);
                    auto itB = vertIdxById.find(bJ->strVal);
                    if (itA == vertIdxById.end() || itB == vertIdxById.end()) {
                        return {false, "Segment '" + sk + "' references unknown vertex"};
                    }
                    if (itA->second == itB->second) {
                        return {false, "Segment '" + sk + "' cannot connect a vertex to itself"};
                    }
                    SplineSegment seg{};
                    seg.id = sk;
                    seg.a  = itA->second;
                    seg.b  = itB->second;
                    if (const FrameValue* haJ = sv.findKey("ha")) {
                        if (!parseVec3Mm(*haJ, seg.ha)) return {false, "Segment '" + sk + "' has invalid 'ha'"};
                    }
                    if (const FrameValue* hbJ = sv.findKey("hb")) {
                        if (!parseVec3Mm(*hbJ, seg.hb)) return {false, "Segment '" + sk + "' has invalid 'hb'"};
                    }
                    if (const auto* sequence = sv.findKey("sequence")) {
                        if (sequence->kind != FrameValue::Kind::String) return {false, "Invalid spline segment sequence"};
                        seg.sequence = sequence->strVal;
                    }
                    if (const auto* soft = sv.findKey("soft")) {
                        if (soft->kind != FrameValue::Kind::Bool) return {false, "Invalid spline segment softness"};
                        seg.hasSoft = true;
                        seg.soft = soft->boolVal;
                    }
                    if (const auto* approx = sv.findKey("approximation")) {
                        f64 angle;
                        if (!readAngle(*approx, angle)) return {false, "Invalid spline segment approximation"};
                        seg.approxAngle = angle;
                    }
                    if (const FrameValue* bdJ = sv.findKey("boundary")) {
                        if (bdJ->kind != FrameValue::Kind::Bool) return {false, "Segment '" + sk + "' has invalid 'boundary'"};
                        seg.hasBoundary = true;
                        seg.boundary    = bdJ->boolVal;
                    }
                    const u32 idx = static_cast<u32>(next.cage.segments.size());
                    if (sk.empty() || !segIdxById.emplace(sk, idx).second) {
                        return {false, "Duplicate or empty spline segment ID: " + sk};
                    }
                    next.cage.segments.push_back(std::move(seg));
                }
                if (const FrameValue* seqsJ = root.findKey("sequences")) {
                    if (seqsJ->kind != FrameValue::Kind::Array) return {false, "sequences must be a JSON array"};
                    std::vector<bool> owned(next.cage.segments.size());
                    for (size_t i = 0; i < seqsJ->arrayVal.size(); ++i) {
                        const auto& sqJ = seqsJ->arrayVal[i];
                        if (sqJ.kind != FrameValue::Kind::Object) return {false, "Each sequence must be a JSON object"};
                        SplineSequence seq{};
                        if (const FrameValue* idJ = sqJ.findKey("id"); idJ && idJ->kind == FrameValue::Kind::String) seq.id = idJ->strVal;
                        else seq.id = "s" + std::to_string(i);
                        if (const FrameValue* clJ = sqJ.findKey("closed"); clJ && clJ->kind == FrameValue::Kind::Bool) seq.closed = clJ->boolVal;
                        if (const FrameValue* fiJ = sqJ.findKey("first"); fiJ && fiJ->kind == FrameValue::Kind::String) {
                            auto itF = vertIdxById.find(fiJ->strVal);
                            if (itF == vertIdxById.end()) return {false, "Sequence first vertex not found"};
                            seq.first = itF->second;
                        }
                        if (const FrameValue* ssJ = sqJ.findKey("segments")) {
                            if (ssJ->kind != FrameValue::Kind::Array) return {false, "Sequence segments must be an array"};
                            for (const auto& sIdJ : ssJ->arrayVal) {
                                if (sIdJ.kind != FrameValue::Kind::String) return {false, "Sequence segment ID must be a string"};
                                auto itS = segIdxById.find(sIdJ.strVal);
                                if (itS == segIdxById.end()) return {false, "Sequence references unknown segment"};
                                auto& edge = next.cage.segments[itS->second];
                                if (owned[itS->second] || (!edge.sequence.empty() && edge.sequence != seq.id))
                                    return {false, "Invalid spline segment ownership"};
                                owned[itS->second] = true;
                                edge.sequence = seq.id;
                                seq.segments.push_back(itS->second);
                            }
                        }
                        next.cage.sequences.push_back(std::move(seq));
                    }
                }
                if (const auto* cells = root.findKey("sourceCells")) {
                    if (cells->kind != FrameValue::Kind::Array) return {false, "Invalid spline source cells"};
                    next.cage.version = 4;
                    for (const auto& cell : cells->arrayVal) {
                        const auto* loops = cell.findKey("loops");
                        if (!loops || loops->kind != FrameValue::Kind::Array)
                            return {false, "Invalid authored surface cell"};
                        auto& out = next.cage.sourceCells.emplace_back();
                        for (const auto& refs : loops->arrayVal) {
                            if (refs.kind != FrameValue::Kind::Array)
                                return {false, "Invalid authored surface boundary"};
                            auto& loop = out.loops.emplace_back();
                            loop.reserve(refs.arrayVal.size());
                            for (const auto& ref : refs.arrayVal) {
                                const auto* edge = ref.findKey("edge");
                                const auto* reverse = ref.findKey("reversed");
                                if (!edge || edge->kind != FrameValue::Kind::String || (reverse && reverse->kind != FrameValue::Kind::Bool))
                                    return {false, "Invalid authored surface edge"};
                                const auto it = segIdxById.find(edge->strVal);
                                if (it == segIdxById.end()) return {false, "Unknown authored surface edge"};
                                loop.push_back({it->second, reverse && reverse->boolVal});
                            }
                        }
                    }
                    if (!validSplineBoundaries(next.cage)) return {false, "Invalid authored surface boundary"};
                }
                if (const auto* counter = root.findKey("next")) {
                    i64 n;
                    if (!exactIndex(*counter, n) || n < 0 || n > std::numeric_limits<u32>::max())
                        return {false, "Invalid spline ID counter"};
                    next.cage.nextId = static_cast<u32>(n);
                } else next.cage.nextId = syncSplineNextId(next.cage);
                // Match the Web kernel's validation units before committing the scene in metres.
                std::string problem;
                if (!spline_authoring::validateSplineEdit(next.cage, &problem)) return {false, std::move(problem)};
                rescaleSplineCage(next.cage, 0.001);
                if (preview) {
                    if (!scene.queueSweepPreview(id, std::move(next.cage))) {
                        return {false, "Sweep input is not ready for preview", {}, "INVALID_ARGUMENT"};
                    }
                    return replaced("Previewed Sweep");
                }
                scene.setSplineData(id, next, true);
                return replaced("Replaced structured spline cage (" + std::to_string(next.cage.vertices.size()) + " pts)");
            }

            return {false, "data must be a point array or structured cage object"};
        });

    bus.registerCommand(Operation::SplineTangents,
        [&scene, meshes, state, resolveEditableSpline](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                const EntityId reqId = *CommandBus::getArg<EntityId>(args, "id");
                if (!reqId.isValid() || !scene.isAlive(reqId)) {
                    return {false, "Entity not alive", {}, "NOT_FOUND"};
                }
                const u32 reqSl = scene.toDense(reqId);
                const EntityKind reqKind = scene.kinds()[reqSl];
                if (reqKind != EntityKind::Spline && reqKind != EntityKind::SplinePatch) {
                    return {false, "An editable spline is required", {}, "UNSUPPORTED"};
                }
                const std::string m = *CommandBus::getArg<std::string>(args, "action");
                spline_ops::TangentAction act{};
                if (!spline_ops::parseTangentAction(m, act)) {
                    return {false, "Unknown spline.tangents action: " + m, {}, "INVALID_ARGUMENT"};
                }
                const ValueArgument vArg{args, "vertices"};
                if (!vArg || vArg.value().kind != FrameValue::Kind::Array || vArg.value().arrayVal.empty()) {
                    return {false, "Choose valid spline vertices", {}, "INVALID_ARGUMENT"};
                }
                std::vector<std::string> origVerts;
                origVerts.reserve(vArg.value().arrayVal.size());
                for (const auto& el : vArg.value().arrayVal) {
                    if (el.kind != FrameValue::Kind::String || el.strVal.empty()) {
                        return {false, "Choose valid spline vertices", {}, "INVALID_ARGUMENT"};
                    }
                    origVerts.push_back(el.strVal);
                }

                const std::string reqHex = scene.guids()[reqSl].toHex();
                auto* fx = state->effects;
                const u32 querySlot = fx->nextRequestSlot();
                auto* queryRep = fx->replyFor(querySlot);
                if (!queryRep) {
                    fx->queueRequest(querySlot, reply::record({
                        {"phase", "query"},
                        {"id", reqHex}
                    }));
                    return CommandResult::suspendForHostEffects();
                }
                if (!queryRep->ok) return finishHostReply(*queryRep);
                if (queryRep->data.kind != FrameValue::Kind::Object) {
                    return {false, "Invalid spline.tangents query reply", {}, "COMMAND_FAILED"};
                }
                std::string srcHex = queryRep->data.getString("sourceId");
                if (srcHex.empty()) srcHex = reqHex;
                const u32 applySlot = fx->nextRequestSlot();
                if (auto* applyRep = fx->replyFor(applySlot)) {
                    if (!applyRep->ok) return finishHostReply(*applyRep);
                    return CommandResult::fields({
                        {"id", srcHex},
                        {"vertices", reply::list(origVerts)}
                    }, reqId);
                }

                std::vector<std::string> vertexIds;
                if (!readHostStringArrayStrict(queryRep->data.findKey("vertexIds"), vertexIds)) {
                    return {false, "Invalid spline.tangents vertex list", {}, "COMMAND_FAILED"};
                }
                std::unordered_map<std::string_view, u32> vById;
                vById.reserve(vertexIds.size() * 2u + 1u);
                for (u32 i = 0; i < static_cast<u32>(vertexIds.size()); ++i) vById.emplace(vertexIds[i], i);

                std::vector<u32> vertIdx;
                vertIdx.reserve(origVerts.size());
                for (const auto& tok : origVerts) {
                    const auto it = vById.find(tok);
                    if (it == vById.end()) {
                        return {false, "Unknown spline vertex", {}, "INVALID_ARGUMENT"};
                    }
                    vertIdx.push_back(it->second);
                }

                spline_ops::CageTopologyView topo{};
                topo.vertexCount = static_cast<u32>(vertexIds.size());
                spline_ops::TangentOpPlan tplan{};
                std::string terr;
                const auto tst = spline_ops::planSplineTangents(topo, static_cast<u8>(act), vertIdx, {}, tplan, &terr);
                if (tst != spline_ops::Status::Ok) {
                    return {false, terr, {}, spline_ops::statusErrorCode(tst)};
                }

                auto plannedVerts = reply::array(tplan.vertices.size());
                for (u32 vi : tplan.vertices) reply::item(plannedVerts, vertexIds[vi]);
                fx->queueRequest(applySlot, reply::record({
                    {"phase", "apply"},
                    {"id", reqHex},
                    {"sourceId", srcHex},
                    {"action", m},
                    {"vertices", std::move(plannedVerts)}
                }));
                return CommandResult::suspendForHostEffects();
            }
            const EntityId reqId = *CommandBus::getArg<EntityId>(args, "id");
            const auto [id, sd] = resolveEditableSpline(reqId);
            if (!sd) return {false, "Entity has no spline cage"};
            const std::string m = *CommandBus::getArg<std::string>(args, "action");
            spline_ops::TangentAction act{};
            if (!spline_ops::parseTangentAction(m, act)) {
                return {false, "Unknown spline.tangents action: " + m, {}, "INVALID_ARGUMENT"};
            }
            std::vector<u32> verts;
            std::vector<std::string> vertIdsOut;
            if (!splineRows(args, "vertices", sd->cage.vertices, 'v', verts, &vertIdsOut))
                return {false, "Choose valid spline vertices", {}, "INVALID_ARGUMENT"};
            // Named vertex commands have no segment or handle references.
            spline_ops::CageTopologyView topo{};
            topo.vertexCount = static_cast<u32>(sd->cage.vertices.size());
            spline_ops::TangentOpPlan tplan{};
            std::string terr;
            const auto tst = spline_ops::planSplineTangents(topo, static_cast<u8>(act), verts, {}, tplan, &terr);
            if (tst != spline_ops::Status::Ok) {
                return {false, terr, {}, spline_ops::statusErrorCode(tst)};
            }
            SplineNodeData next = *sd;
            if (spline_edit::setVertexHandles(next.cage, tplan.vertices, tplan.action))
                scene.setSplineData(id, std::move(next), true);
            return CommandResult::fields({{"id", scene.guids()[scene.toDense(id)].toHex()},
                {"vertices", reply::list(vertIdsOut)}}, reqId);
        });

    bus.registerCommand(Operation::InstanceFiles,
        [&scene, meshes, state](const CommandArgs&) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendForHostEffect(*state);
            }
            auto instances = reply::array();
            for (u32 i = 0; i < scene.count(); ++i) {
                const EntityId eid = scene.entityIds()[i];
                if (const auto* ip = scene.instanceParams(eid); ip && !ip->externalFile.empty()) {
                    const auto* err = scene.entityError(eid);
                    const std::string hex = scene.guids()[i].toHex();
                    reply::Value errVal{};
                    if (err) reply::assign(errVal, *err);
                    reply::item(instances, reply::record({
                        {"hash", hex},
                        {"id", hex},
                        {"name", scene.names()[i]},
                        {"file", ip->externalFile},
                        {"path", ip->externalFile},
                        {"source", ip->externalFile},
                        {"status", err ? "error" : "ready"},
                        {"version", scene.structureRevision()},
                        {"error", std::move(errVal)},
                        {"root", hex}
                    }));
                }
            }
            return CommandResult::fields({{"mounts", reply::array()}, {"instances", std::move(instances)}});
        });
}

} // namespace frame::editor::ai_detail

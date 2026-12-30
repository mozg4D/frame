#include "frame_ai_internal.hpp"
#include "editor/selection_tools.hpp"
#include "editor/inspection.hpp"
#include "geometry/mesh_incidence.hpp"

#include <numeric>

namespace frame::editor::ai_detail {
namespace {

bool mat4dAllFinite(const Mat4d& m) {
    for (f64 v : m.m) {
        if (!std::isfinite(v)) return false;
    }
    return true;
}

bool sceneFrameMatFinite(const Mat4d& m) {
    return mat4dAllFinite(m) && SceneFrame(m).finite();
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

// Both edits retain the same owner and component representation across
// replay. The restored object may have a different transient EntityId.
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
        const Mat4d bInv = Mat4d::inverseAffine(measBasis);
        PointBounds bounds;
        PointBounds worldBox;
        f64 restMaxM = 0.0;
        std::unordered_set<u32> subRaws, occOwners;
        std::vector<EvaluatedOccurrence> freshOccs;
        for (EntityId eid : roots) {
            for (EntityId desc : scene.subtreeOf(eid)) {
                if (!scene.isAlive(desc)) continue;
                subRaws.insert(desc.raw);
                const EntityKind dk = scene.kinds()[scene.toDense(desc)];
                if (dk == EntityKind::Cloner || dk == EntityKind::Instance || dk == EntityKind::Symmetry) {
                    scene.collectGeneratorOccurrencesFor(desc, freshOccs);
                }
            }
        }
        for (const auto& occ : freshOccs) {
            if (!subRaws.contains(occ.ownerId.raw)) continue;
            if (meshes && occ.meshIndex < meshes->size() && !(*meshes)[occ.meshIndex].positions.empty()) {
                occOwners.insert(occ.ownerId.raw);
                const auto& cm = (*meshes)[occ.meshIndex];
                if (outRestMaxMm) {
                    const auto& b = cm.bounds;
                    restMaxM = std::max({restMaxM, static_cast<f64>(std::abs(b.min.x)), static_cast<f64>(std::abs(b.max.x)),
                                                   static_cast<f64>(std::abs(b.min.y)), static_cast<f64>(std::abs(b.max.y)),
                                                   static_cast<f64>(std::abs(b.min.z)), static_cast<f64>(std::abs(b.max.z))});
                }
                const Mat4d occW = symActive
                    ? Mat4d::mulAffine(scene.activeSymmetryOccurrence().sourceToOcc, occ.world)
                    : occ.world;
                const Mat4d m = Mat4d::mulAffine(bInv, occW);
                bounds.addPoints(m, cm.positions);
                if (outWorldSpanMm) worldBox.addPoints(occW, cm.positions);
            }
        }
        auto consumedBySelectedGen = [&](EntityId desc) -> bool {
            EntityId cur = scene.parentOf(desc);
            while (cur.isValid() && scene.isAlive(cur)) {
                if (occOwners.contains(cur.raw)) {
                    const EntityKind pk = scene.kinds()[scene.toDense(cur)];
                    if (pk == EntityKind::Cloner || pk == EntityKind::Symmetry ||
                        pk == EntityKind::Boolean || pk == EntityKind::Unite) {
                        return true;
                    }
                }
                cur = scene.parentOf(cur);
            }
            return false;
        };
        for (EntityId eid : roots) {
            for (EntityId desc : scene.subtreeOf(eid)) {
                if (!scene.isAlive(desc) || occOwners.contains(desc.raw) || consumedBySelectedGen(desc)) continue;
                const u32 sl = scene.toDense(desc);
                const Mat4d wM = symActive
                    ? Mat4d::mulAffine(scene.activeSymmetryOccurrence().sourceToOcc, scene.worldTransforms()[sl])
                    : scene.worldTransforms()[sl];
                const Mat4d m = Mat4d::mulAffine(bInv, wM);
                const u32 mi = scene.meshIndices()[sl];
                if (meshes && mi < meshes->size() && !(*meshes)[mi].positions.empty()) {
                    const auto& mesh = (*meshes)[mi];
                    if (outRestMaxMm) {
                        const auto& b = mesh.bounds;
                        restMaxM = std::max({restMaxM, static_cast<f64>(std::abs(b.min.x)), static_cast<f64>(std::abs(b.max.x)),
                                                       static_cast<f64>(std::abs(b.min.y)), static_cast<f64>(std::abs(b.max.y)),
                                                       static_cast<f64>(std::abs(b.min.z)), static_cast<f64>(std::abs(b.max.z))});
                    }
                    bounds.addPoints(mesh.placedFrame(m), mesh.positions);
                    if (outWorldSpanMm) worldBox.addPoints(mesh.placedFrame(wM), mesh.positions);
                } else if (const auto* sd = scene.splineData(desc); sd && !sd->cage.vertices.empty()) {
                    for (const auto& v : sd->cage.vertices) {
                        if (outRestMaxMm) restMaxM = std::max({restMaxM, std::abs(v.pos.x), std::abs(v.pos.y), std::abs(v.pos.z)});
                        bounds.add(m.transformPoint(v.pos));
                        if (outWorldSpanMm) worldBox.add(wM.transformPoint(v.pos));
                    }
                }
            }
        }
        if (!bounds.empty()) {
            const Vec3d szMm = (bounds.max - bounds.min) * 1000.0;
            if (outRestMaxMm) *outRestMaxMm = restMaxM * 1000.0;
            if (outWorldSpanMm) {
                const Vec3d ws = (worldBox.max - worldBox.min) * 1000.0;
                *outWorldSpanMm = std::max({0.0, ws.x, ws.y, ws.z});
            }
            return szMm;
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

} // namespace

void bindSplineReply(CommandResult& result, std::string_view name,
                     std::shared_ptr<const SplineCageData> cage, bool editable) {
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
    const bool includeCells = editable && cage->version == 4;
    if (includeCells) field(data, "sourceCells", array());
    const auto& body = field(result.value->root, name, std::move(data));
    const auto mm = [](Vec3d v) { return xyz(splineMillimetres(v)); };
    result.value->view(body, "vertices", cage->vertices.size(), [=](size_t i, Value& row) {
        row = mm(cage->vertices[i].pos);
    }, vertex);
    result.value->view(body, "segments", cage->segments.size(), [=](size_t i, Value& row) {
        const auto& s = cage->segments[i];
        row = record({{"id", edge(i)}, {"a", vertex(s.a)}, {"b", vertex(s.b)}, {"sequence", s.sequence},
            {"ha", mm(s.ha)}, {"hb", mm(s.hb)}});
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
        row = record({{"in", mm(h.in)}, {"out", mm(h.out)}});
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

void registerEditing(CommandBus& bus, SceneStore& scene, std::vector<CanonicalMesh>* meshes,
    const std::shared_ptr<FrameAiSessionState>& state) {
    auto resolveEditableSpline = makeResolveEditableSpline(scene);
    auto readDouble = makeReadDouble();
    auto captureCompSel = makeCaptureCompSel(scene, state);
    auto commitMeshUndo = makeCommitMeshUndo(scene, meshes, state);
    auto ensureMeshSlot = makeEnsureMeshSlot(scene, meshes);

    // =========================================================================
    // 3. Edit, Selection & Transform (canonical Web schemas!)
    // =========================================================================
    bus.registerCommand(
        {"edit.history", std::string(commandSpec("edit.history")->description),
         {{"action", ArgType::String, true}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const auto& act = *CommandBus::getArg<std::string>(args, "action");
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
                if (changed) syncLiveComponentSelection(scene, state);
                if (mode == "object") return {true, {}};
                return CommandResult::data(liveSelectionValue(scene, mode, state->selectionScope, state->selectedComponents, changed));
            }
            if (act == "inspect" || act == "status" || act == "clear") {
                if (act == "clear") scene.clearHistory();
                return CommandResult::fields({{"undoDepth", scene.undoDepth()}, {"redoDepth", scene.redoDepth()},
                    {"historyBytes", scene.historyBytes()}, {"lastUndo", scene.lastUndoLabel()}, {"lastRedo", scene.lastRedoLabel()}});
            }
            return {false, "Invalid edit.history action: " + act};
        });

    bus.registerCommand(
        {"selection.invert", std::string(publicCommand("selection.invert")->description), {}},
        [&scene, meshes, state, resolveEditableSpline](const CommandArgs&) -> CommandResult {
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

    bus.registerCommand(
        {"selection.loop", "Select continuous edge loop from seed edge ('a:b') on entity mesh",
         {{"id", ArgType::EntityId, true}, {"edge", ArgType::String, true}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Select a mesh entity"};
            const u32 mi = scene.meshIndices()[scene.toDense(id)];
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

    bus.registerCommand(
        {"selection.pick", "Pick entity or component at viewport CSS screen coordinates (x, y)",
         {{"x", ArgType::Double, true}, {"y", ArgType::Double, true}, {"view", ArgType::Int, false},
          {"connected", ArgType::Bool, false}, {"operation", ArgType::String, false}}},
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

    bus.registerCommand(
        {"selection.rectangle", "Select entities within a viewport rectangle [x0, y0, x1, y1]",
         {{"rect", ArgType::Any, true}, {"operation", ArgType::String, false}}},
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

    bus.registerCommand(
        {"selection.soft", "Configure geodesic Soft Selection (enabled, radius)",
         {{"enabled", ArgType::Bool, true}, {"radius", ArgType::Double, false}}},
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

    bus.registerCommand(
        {"transform.apply", "Set absolute Position/Rotation/Size in ONE native Undo (mm/deg, world or object coordinates)",
         {{"ids", ArgType::EntityList, false}, {"position", ArgType::Vec3d, false}, {"rotation", ArgType::Vec3d, false},
          {"size", ArgType::Vec3d, false}, {"coordinates", ArgType::String, false}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const Vec3d* reqPos = CommandBus::getArg<Vec3d>(args, "position");
            const Vec3d* reqRot = CommandBus::getArg<Vec3d>(args, "rotation");
            const Vec3d* reqSz  = CommandBus::getArg<Vec3d>(args, "size");
            if (!reqPos && !reqRot && !reqSz) return {false, "Provide position, rotation, or size"};
            if (reqSz && (reqSz->x < 0.0 || reqSz->y < 0.0 || reqSz->z < 0.0)) {
                return {false, "Size components must be non-negative"};
            }
            const auto* explicitIds = CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            const bool livePivot = state->viewport.isPivotEdit ? state->viewport.isPivotEdit() : state->pivotEdit;
            const bool liveObj   = state->viewport.isObjectCoords ? state->viewport.isObjectCoords() : (state->coordSpace == "object");
            const bool editPivot = !explicitIds && livePivot;
            if (editPivot && reqSz) return {false, "Cannot scale size while Pivot Edit is active"};
            std::vector<EntityId> roots;
            if (explicitIds) {
                if (explicitIds->empty()) return {false, "Provide non-empty transform targets"};
                std::unordered_set<u32> requested;
                for (EntityId id : *explicitIds) {
                    if (!scene.isAlive(id)) return {false, "Entity not alive"};
                    if (!requested.insert(id.raw).second) return {false, "Provide distinct transform targets"};
                }
                roots = scene.distinctRoots(*explicitIds, true);
            } else {
                roots = scene.selectedTransformRoots();
            }
            if (roots.empty()) return {false, "No entities selected"};

            bool worldSpace = explicitIds ? true : !liveObj;
            if (const auto* coords = CommandBus::getArg<std::string>(args, "coordinates"); coords && !coords->empty()) {
                const std::string c = toLowerCopy(*coords);
                if (c == "object") worldSpace = false;
                else if (c == "world") worldSpace = true;
                else return {false, "coordinates must be 'world' or 'object'"};
            }

            JobSystem jobs(1);
            scene.evaluateHierarchy(jobs);

            ObjectTransform edit(scene, meshes, roots, worldSpace, !explicitIds);
            if (!edit.poseOk) return {false, "Invalid coordinate frame"};
            using namespace editor::transform;
            ApplySpec spec{};
            if (reqPos) { spec.positionMm = *reqPos; spec.flags |= kApplyHasPosition; }
            if (reqRot) { spec.rotationDeg = *reqRot; spec.flags |= kApplyHasRotation; }
            Vec3d currentSz{};
            if (reqSz) {
                f64 restMaxMm = 0.0, worldSpanMm = 0.0;
                currentSz = edit.measureSizeMm(edit.basis, &restMaxMm, &worldSpanMm);
                spec.sizeMm          = *reqSz;
                spec.minScaleFloorMm = minimumScaleSize(restMaxMm, worldSpanMm);
                spec.flags          |= kApplyHasSize | kApplyStrictSize;
            }
            if (editPivot) spec.flags |= kApplyEditPivot;
            WorldDelta wd{};
            const Status st = buildTransformApplyDelta(edit.pose, currentSz, spec, wd);
            if (st != Status::Ok && st != Status::Unchanged) return {false, ObjectTransform::statusError(st)};
            if (st == Status::Ok) {
                if (auto error = edit.stageWorldDelta(wd, editPivot)) return {false, error};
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
        });

    bus.registerCommand(
        {"transform.set", "Set absolute channel (position|rotation|size) axis (0|1|2) value on entities or components (1 Undo)",
         {{"ids", ArgType::EntityList, false}, {"channel", ArgType::String, true}, {"axis", ArgType::Int, true},
          {"value", ArgType::Double, true}, {"coordinates", ArgType::String, false}}},
        [&scene, meshes, state, readDouble, resolveEditableSpline, captureCompSel, commitMeshUndo](const CommandArgs& args) -> CommandResult {
            const auto* explicitIds = CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            const bool livePivot = state->viewport.isPivotEdit ? state->viewport.isPivotEdit() : state->pivotEdit;
            const bool liveObj   = state->viewport.isObjectCoords ? state->viewport.isObjectCoords() : (state->coordSpace == "object");
            const bool editPivot = !explicitIds && livePivot;
            std::vector<EntityId> roots;
            if (explicitIds) {
                std::unordered_set<u32> requested;
                for (EntityId id : *explicitIds) {
                    if (!scene.isAlive(id)) return {false, "Entity not alive"};
                    if (!requested.insert(id.raw).second) return {false, "Provide distinct transform targets"};
                }
                roots = scene.distinctRoots(*explicitIds, true);
            } else {
                roots = scene.selectedTransformRoots();
            }
            if (roots.empty()) return {false, "No entities selected"};
            const std::string ch = toLowerCopy(*CommandBus::getArg<std::string>(args, "channel"));
            const i64 axis = static_cast<i64>(std::llround(readDouble(args, "axis", -1.0)));
            const f64 val  = readDouble(args, "value", 0.0);
            if (axis < 0 || axis > 2) return {false, "axis must be 0, 1, or 2"};
            if (!std::isfinite(val)) return {false, "value must be finite"};
            if (ch != "position" && ch != "rotation" && ch != "size" && ch != "scale") {
                return {false, "channel must be position, rotation, or size"};
            }
            if (editPivot && (ch == "size" || ch == "scale")) {
                return {false, "Cannot scale size while Pivot Edit is active"};
            }
            bool worldSpace = explicitIds || !liveObj;
            if (const auto* coords = CommandBus::getArg<std::string>(args, "coordinates"); coords && !coords->empty()) {
                const std::string c = toLowerCopy(*coords);
                if (c == "object") worldSpace = false;
                else if (c == "world") worldSpace = true;
                else return {false, "coordinates must be 'world' or 'object'"};
            }
            JobSystem jobs(1);
            scene.evaluateHierarchy(jobs);

            // Component-mode transform (editable Mesh or Spline) with single-vertex Move Auto-Weld!
            const std::string liveMode = getLiveSelectionMode(state);
            if (!explicitIds && !editPivot && liveMode != "object" && !state->selectedComponents.empty() && roots.size() == 1u) {
                const EntityId compOwner = roots[0];
                const u32 cSl = scene.toDense(compOwner);
                const EntityKind ck = scene.kinds()[cSl];
                const Mat4d worldM = scene.worldTransforms()[cSl];
                const Mat4d invWorldM = Mat4d::inverseAffine(worldM);

                // Case 1: Editable polygon Mesh component transform
                if (ck == EntityKind::Mesh && meshes) {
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
                            const Mat4d objBasis = Mat4d::polarDecomposeBasis(worldM);
                            const Mat4d invObjBasis = Mat4d::inverseAffine(objBasis);
                            Vec3d bmin{ 1e30,  1e30,  1e30}, bmax{-1e30, -1e30, -1e30};
                            Vec3d lmin{ 1e30,  1e30,  1e30}, lmax{-1e30, -1e30, -1e30};
                            for (u32 lv : affectedVerts) {
                                const Vec3f& lp = topo.logicalPositions[lv];
                                const Vec3d lpD{lp.x, lp.y, lp.z};
                                lmin.x = std::min(lmin.x, lpD.x); lmin.y = std::min(lmin.y, lpD.y); lmin.z = std::min(lmin.z, lpD.z);
                                lmax.x = std::max(lmax.x, lpD.x); lmax.y = std::max(lmax.y, lpD.y); lmax.z = std::max(lmax.z, lpD.z);
                                const Vec3d wPos = worldM.transformPoint(lpD);
                                const Vec3d bp = worldSpace ? wPos : invObjBasis.transformVector(wPos);
                                bmin.x = std::min(bmin.x, bp.x); bmin.y = std::min(bmin.y, bp.y); bmin.z = std::min(bmin.z, bp.z);
                                bmax.x = std::max(bmax.x, bp.x); bmax.y = std::max(bmax.y, bp.y); bmax.z = std::max(bmax.z, bp.z);
                            }
                            const Vec3d centerB = (bmin + bmax) * 0.5;
                            const Vec3d centerW = worldSpace ? centerB : objBasis.transformVector(centerB);
                            const Vec3d centerPosM = worldSpace ? centerB : (lmin + lmax) * 0.5;
                            const Vec3d curPosMm = centerPosM * 1000.0;
                            const Vec3d curSzMm  = (bmax - bmin) * 1000.0;

                            Mat4d localDelta = Mat4d::identity();
                            bool isNoOp = false;
                            if (ch == "position") {
                                Vec3d reqPos = curPosMm;
                                if (axis == 0) reqPos.x = val; else if (axis == 1) reqPos.y = val; else reqPos.z = val;
                                const Vec3d dM = (reqPos - curPosMm) * 0.001;
                                if (length(dM) <= 1e-12) isNoOp = true;
                                else {
                                    const Mat4d dW = worldSpace ? Mat4d::translation(dM)
                                                                : Mat4d::mulAffine(worldM, Mat4d::mulAffine(Mat4d::translation(dM), invWorldM));
                                    localDelta = Mat4d::mulAffine(invWorldM, Mat4d::mulAffine(dW, worldM));
                                }
                            } else if (ch == "rotation") {
                                if (std::abs(val) <= 1e-12) isNoOp = true;
                                else {
                                    Vec3d rad{0.0, 0.0, 0.0};
                                    if (axis == 0) rad.x = val * (kPiD / 180.0);
                                    else if (axis == 1) rad.y = val * (kPiD / 180.0);
                                    else rad.z = val * (kPiD / 180.0);
                                    const Mat4d rotM = Mat4d::trs({0, 0, 0}, rad, {1, 1, 1});
                                    const Mat4d rotW = worldSpace ? rotM
                                                                  : Mat4d::mulAffine(objBasis, Mat4d::mulAffine(rotM, invObjBasis));
                                    const Mat4d dW = Mat4d::mulAffine(Mat4d::translation(centerW),
                                                     Mat4d::mulAffine(rotW, Mat4d::translation(centerW * -1.0)));
                                    localDelta = Mat4d::mulAffine(invWorldM, Mat4d::mulAffine(dW, worldM));
                                }
                            } else {
                                const f64 curExt = (axis == 0) ? curSzMm.x : ((axis == 1) ? curSzMm.y : curSzMm.z);
                                if (curExt <= 1e-9) {
                                    if (std::abs(val) > 1e-9) return {false, "Cannot scale a zero-thickness dimension"};
                                    isNoOp = true;
                                } else {
                                    if (val <= 1e-9) return {false, "Size is below minimum for non-flat dimension"};
                                    const f64 ratio = val / curExt;
                                    if (std::abs(ratio - 1.0) <= 1e-12) isNoOp = true;
                                    else {
                                        const Vec3d ax = worldSpace
                                            ? Vec3d{axis == 0 ? 1.0 : 0.0, axis == 1 ? 1.0 : 0.0, axis == 2 ? 1.0 : 0.0}
                                            : Vec3d{objBasis.m[axis * 4], objBasis.m[axis * 4 + 1], objBasis.m[axis * 4 + 2]};
                                        const Mat4d dW = Mat4d::applyStretchAbout(Mat4d::identity(), ax, ratio, centerW);
                                        localDelta = Mat4d::mulAffine(invWorldM, Mat4d::mulAffine(dW, worldM));
                                    }
                                }
                            }

                            if (!isNoOp) {
                                const CompSelSnap beforeSel = captureCompSel();
                                CanonicalMesh before = cm;
                                CanonicalMesh working = before;
                                std::optional<std::vector<MaterialFaceTag>> beforeMatTags;
                                if (const auto* curTags = scene.materialTags(compOwner); curTags && !curTags->empty()) {
                                    beforeMatTags = *curTags;
                                }
                                const std::vector<Vec3f> beforePositions = working.positions;
                                const bool singleVertMove = (ch == "position" && em == mesh_edit::EditMode::Vertex && csel.vertices.size() == 1u);
                                std::vector<u32> movedAliases;
                                if (singleVertMove) movedAliases = topo.logicalToAliases[csel.vertices[0]];

                                if (!mat4dAllFinite(localDelta)) {
                                    return {false, "Component transform overflowed Float32 range", {}, "INVALID_ARGUMENT"};
                                }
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
                                commitMeshUndo(compOwner, targetMi, std::move(before), "Transform Component",
                                               beforeSel, captureCompSel(), std::move(beforeMatTags), true, mi);
                            }
                            Vec3d outPos = curPosMm;
                            if (ch == "position") { if (axis == 0) outPos.x = val; else if (axis == 1) outPos.y = val; else outPos.z = val; }
                            return CommandResult::fields({{"position", reply::xyz(outPos)}, {"rotation", reply::numbers(0, 0, 0)},
                                {"size", reply::xyz(curSzMm)}}, compOwner);
                        }
                    }
                }

                // Case 2: Editable Spline component transform (with single-vertex Auto-Weld preserving curved lobes!)
                const auto [splineEid, curSd] = resolveEditableSpline(compOwner);
                if (curSd != nullptr && (ck == EntityKind::Spline || ck == EntityKind::SplinePatch)) {
                    const u32 spSl = scene.toDense(splineEid);
                    const Mat4d spWorldM = scene.worldTransforms()[spSl];
                    const Mat4d spInvWorldM = Mat4d::inverseAffine(spWorldM);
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
                        Vec3d bmin{ 1e30,  1e30,  1e30}, bmax{-1e30, -1e30, -1e30};
                        for (u32 vi : affVerts) {
                            const Vec3d wp = worldSpace ? spWorldM.transformPoint(cage.vertices[vi].pos) : cage.vertices[vi].pos;
                            bmin.x = std::min(bmin.x, wp.x); bmin.y = std::min(bmin.y, wp.y); bmin.z = std::min(bmin.z, wp.z);
                            bmax.x = std::max(bmax.x, wp.x); bmax.y = std::max(bmax.y, wp.y); bmax.z = std::max(bmax.z, wp.z);
                        }
                        const Vec3d centerM = (bmin + bmax) * 0.5;
                        const Vec3d centerW = worldSpace ? centerM : spWorldM.transformPoint(centerM);
                        const Vec3d curPosMm = centerM * 1000.0;
                        const Vec3d curSzMm  = (bmax - bmin) * 1000.0;

                        Mat4d localDelta = Mat4d::identity();
                        bool isNoOp = false;
                        if (ch == "position") {
                            Vec3d reqPos = curPosMm;
                            if (axis == 0) reqPos.x = val; else if (axis == 1) reqPos.y = val; else reqPos.z = val;
                            const Vec3d dM = (reqPos - curPosMm) * 0.001;
                            if (length(dM) <= 1e-12) isNoOp = true;
                            else {
                                const Mat4d dW = worldSpace ? Mat4d::translation(dM)
                                                            : Mat4d::mulAffine(spWorldM, Mat4d::mulAffine(Mat4d::translation(dM), spInvWorldM));
                                localDelta = Mat4d::mulAffine(spInvWorldM, Mat4d::mulAffine(dW, spWorldM));
                            }
                        } else if (ch == "rotation") {
                            if (std::abs(val) <= 1e-12) isNoOp = true;
                            else {
                                Vec3d rad{0.0, 0.0, 0.0};
                                if (axis == 0) rad.x = val * (kPiD / 180.0);
                                else if (axis == 1) rad.y = val * (kPiD / 180.0);
                                else rad.z = val * (kPiD / 180.0);
                                const Mat4d rotM = Mat4d::trs({0, 0, 0}, rad, {1, 1, 1});
                                const Mat4d dW = Mat4d::mulAffine(Mat4d::translation(centerW),
                                                 Mat4d::mulAffine(rotM, Mat4d::translation(centerW * -1.0)));
                                localDelta = Mat4d::mulAffine(spInvWorldM, Mat4d::mulAffine(dW, spWorldM));
                            }
                        } else {
                            const f64 curExt = (axis == 0) ? curSzMm.x : ((axis == 1) ? curSzMm.y : curSzMm.z);
                            if (curExt <= 1e-9) {
                                if (std::abs(val) > 1e-9) return {false, "Cannot scale a zero-thickness dimension"};
                                isNoOp = true;
                            } else {
                                if (val <= 1e-9) return {false, "Size is below minimum for non-flat dimension"};
                                const f64 ratio = val / curExt;
                                if (std::abs(ratio - 1.0) <= 1e-12) isNoOp = true;
                                else {
                                    Vec3d ax{axis == 0 ? 1.0 : 0.0, axis == 1 ? 1.0 : 0.0, axis == 2 ? 1.0 : 0.0};
                                    const Mat4d dW = Mat4d::applyStretchAbout(Mat4d::identity(), ax, ratio, centerW);
                                    localDelta = Mat4d::mulAffine(spInvWorldM, Mat4d::mulAffine(dW, spWorldM));
                                }
                            }
                        }

                        if (!isNoOp) {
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

                            if (ch == "position" && liveMode == "vertex" && ssel.vertices.size() == 1u) {
                                const u32 destV = spline_edit::autoWeldSplineVertex(nextSd.cage, ssel.vertices[0]);
                                if (destV != kInvalidU32 && destV < nextSd.cage.vertices.size()) {
                                    state->selectedComponents = {nextSd.cage.vertices[destV].id};
                                }
                            }
                            scene.setSplineData(splineEid, nextSd, false);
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
                        Vec3d outPos = curPosMm;
                        if (ch == "position") { if (axis == 0) outPos.x = val; else if (axis == 1) outPos.y = val; else outPos.z = val; }
                        return CommandResult::fields({{"position", reply::xyz(outPos)}, {"rotation", reply::numbers(0, 0, 0)},
                            {"size", reply::xyz(curSzMm)}}, compOwner);
                    }
                }
            }

            ObjectTransform edit(scene, meshes, roots, worldSpace, !explicitIds);
            if (!edit.poseOk) return {false, "Invalid coordinate frame"};
            const EntityId lead = roots.front();
            if (ch == "position" && !editPivot && !edit.symActive && roots.size() == 1 && scene.kinds()[edit.leadSl] != EntityKind::Camera) {
                // Keep the single-axis millimetre write on the portable precision path.
                if (!scene.setObjectPositionMm(lead, static_cast<u32>(axis), val, !worldSpace, true))
                    return {false, "Invalid position or parent frame", {}, "INVALID_ARGUMENT"};
            } else {
                using namespace editor::transform;
                const Channel chan = (ch == "position") ? Channel::Position
                                   : ((ch == "rotation") ? Channel::Rotation : Channel::Size);
                Vec3d currentSz{};
                f64 minFloorMm = 0.0;
                if (chan == Channel::Size) {
                    f64 restMaxMm = 0.0, worldSpanMm = 0.0;
                    currentSz  = edit.measureSizeMm(edit.basis, &restMaxMm, &worldSpanMm);
                    minFloorMm = minimumScaleSize(restMaxMm, worldSpanMm);
                }
                WorldDelta wd{};
                const Status st = buildNumericDelta(edit.pose, currentSz, minFloorMm, chan,
                                                    static_cast<u32>(axis), val, editPivot, false, wd);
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
        });

    bus.registerCommand(
        {"transform.setLiveBatch",
         "High-rate non-Undo batch transform update for virtual controllers and live kinematics (mm/degrees).",
         {{"items", ArgType::Any, true}, {"coordinates", ArgType::String, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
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

            auto resolveIdToken = [&](const std::string& tok) -> EntityId {
                if (auto g = Guid128::fromHex(tok)) {
                    const EntityId eid = scene.findByGuid(*g);
                    if (eid.isValid() && scene.isAlive(eid)) return eid;
                }
                for (u32 i = 0; i < scene.count(); ++i) {
                    if (scene.names()[i] == tok) return scene.entityIds()[i];
                }
                return EntityId::invalid();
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
                const EntityId eid = resolveIdToken(idJ->strVal);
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
                const EntityId eid = nodeIds[i];
                const u32 sl = scene.toDense(eid);
                scene.setLocalTransform(eid, SceneFrame::fromMm(batchNodes[i].local));
                scene.markLivePoseOverridden(scene.guids()[sl]);
            }
            scene.evaluateHierarchy(jobs);

            return CommandResult::fields({{"updated", batchItems.size()}, {"coordinates", coords}}, firstId);
        });

    // =========================================================================
    // 4. Geometry, Mesh, Spline & Instances (16 canonical tools — exact Web schemas)
    // =========================================================================
    bus.registerCommand(
        {"geometry.bevel", "Bevel spline corners or polygon edges/vertices on an entity (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"size", ArgType::Double, true},
          {"edges", ArgType::Any, false}, {"vertices", ArgType::Any, false}, {"round", ArgType::Bool, false}}},
        [&scene, meshes, commitMeshUndo, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId reqId = *CommandBus::getArg<EntityId>(args, "id");
            if (!reqId.isValid() || !scene.isAlive(reqId)) return {false, "Entity not alive"};
            const f64 sizeVal = readDouble(args, "size", 0.0);
            if (!std::isfinite(sizeVal) || sizeVal < 0.0) return {false, "size must be finite and >= 0"};
            EntityId id = reqId;
            const SplineNodeData* sd = scene.splineData(reqId);
            if (!sd && scene.kinds()[scene.toDense(reqId)] == EntityKind::SplinePatch) {
                for (EntityId ch : scene.childrenOf(reqId)) {
                    if (const auto* csd = scene.splineData(ch)) { id = ch; sd = csd; break; }
                }
            }
            if (sd) {
                if (sizeVal == 0.0) return {true, "Beveled 0 spline corner(s)", reqId};
                const f64 radius = sizeVal * 0.001;
                const bool round = CommandBus::getArg<bool>(args, "round") ? *CommandBus::getArg<bool>(args, "round") : true;
                SplineNodeData next = *sd;
                std::vector<u32> verts, edges;
                bool hasExplicitVerts = false;
                bool hasExplicitEdges = false;
                if (const ValueArgument vs{args, "vertices"}; vs && !vs.emptyText()) {
                    hasExplicitVerts = true;
                    const auto& arr = vs.value();
                    if (arr.kind == FrameValue::Kind::Array) {
                        for (const auto& el : arr.arrayVal) {
                            i64 iv = -1;
                            if (exactIndex(el, iv)) {
                                if (iv < 0 || static_cast<size_t>(iv) >= next.cage.vertices.size()) {
                                    return {false, "Unknown spline vertex ID"};
                                }
                                verts.push_back(static_cast<u32>(iv));
                            } else if (el.kind == FrameValue::Kind::String) {
                                bool foundV = false;
                                for (u32 i = 0; i < next.cage.vertices.size(); ++i) {
                                    const std::string vk = next.cage.vertices[i].id.empty() ? ("v" + std::to_string(i)) : next.cage.vertices[i].id;
                                    if (vk == el.strVal || next.cage.vertices[i].id == el.strVal) { verts.push_back(i); foundV = true; break; }
                                }
                                if (!foundV) return {false, "Unknown spline vertex ID"};
                            } else {
                                return {false, "Invalid spline vertex ID"};
                            }
                        }
                    } else {
                        const auto nums = vs.numbers();
                        if (nums.empty()) return {false, "Unknown spline vertex ID"};
                        for (f64 n : nums) {
                            if (!std::isfinite(n) || std::trunc(n) != n || n < 0.0 ||
                                n >= static_cast<f64>(next.cage.vertices.size())) {
                                return {false, "Unknown spline vertex ID"};
                            }
                            verts.push_back(static_cast<u32>(n));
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
                                if (iv < 0 || static_cast<size_t>(iv) >= next.cage.segments.size()) {
                                    return {false, "Unknown spline edge ID"};
                                }
                                edges.push_back(static_cast<u32>(iv));
                            } else if (el.kind == FrameValue::Kind::String) {
                                bool foundE = false;
                                for (u32 i = 0; i < next.cage.segments.size(); ++i) {
                                    const std::string ek = next.cage.segments[i].id.empty() ? ("e" + std::to_string(i)) : next.cage.segments[i].id;
                                    if (ek == el.strVal || next.cage.segments[i].id == el.strVal) { edges.push_back(i); foundE = true; break; }
                                }
                                if (!foundE) return {false, "Unknown spline edge ID"};
                            } else {
                                return {false, "Invalid spline edge ID"};
                            }
                        }
                    } else {
                        const auto nums = es.numbers();
                        if (nums.empty()) return {false, "Unknown spline edge ID"};
                        for (f64 n : nums) {
                            if (!std::isfinite(n) || std::trunc(n) != n || n < 0.0 ||
                                n >= static_cast<f64>(next.cage.segments.size())) {
                                return {false, "Unknown spline edge ID"};
                            }
                            edges.push_back(static_cast<u32>(n));
                        }
                    }
                }
                if ((hasExplicitVerts || hasExplicitEdges) && verts.empty() && edges.empty()) {
                    return {false, "No valid vertices or edges specified for bevel"};
                }
                if (!edges.empty() && verts.empty()) {
                    const u32 count = spline_edit::bevelSplineCageEdges(next.cage, edges, radius, round);
                    if (count > 0u) scene.setSplineData(id, next, true);
                    return {true, "Beveled " + std::to_string(count) + " spline edge(s)", reqId};
                }
                if (verts.empty()) {
                    verts.resize(next.cage.vertices.size());
                    for (u32 i = 0; i < verts.size(); ++i) verts[i] = i;
                }
                const u32 count = spline_edit::bevelSplineVertices(next.cage, verts, radius, round);
                if (count > 0u) scene.setSplineData(id, next, true);
                return {true, "Beveled " + std::to_string(count) + " spline corner(s)", reqId};
            }
            return {false, "Polygon bevel is unavailable; select an editable spline"};
        });

    bus.registerCommand(
        {"mesh.create", "Create a polygon mesh from flat vertices (mm) and triangle indices (1 Undo)",
         {{"name", ArgType::String, false}, {"vertices", ArgType::Any, true}, {"indices", ArgType::Any, true},
          {"storage", ArgType::String, false}, {"creaseAngle", ArgType::Double, false}}},
        [&scene, meshes, state, ensureMeshSlot, readDouble](const CommandArgs& args) -> CommandResult {
            const std::string nm = CommandBus::getArg<std::string>(args, "name") ? *CommandBus::getArg<std::string>(args, "name") : "Mesh";
            if (const auto* st = CommandBus::getArg<std::string>(args, "storage"); st && !st->empty()) {
                const std::string ls = toLowerCopy(*st);
                if (ls != "auto" && ls != "buffer" && ls != "texture") {
                    return {false, "storage must be auto, buffer, or texture"};
                }
            }
            f64 creaseDeg = 44.0;
            if (args.contains("creaseAngle")) {
                creaseDeg = readDouble(args, "creaseAngle", -1.0);
                if (!std::isfinite(creaseDeg) || creaseDeg < 0.0 || creaseDeg > 180.0) {
                    return {false, "creaseAngle must be within [0, 180]"};
                }
            }
            const ValueArgument vStr{args, "vertices"};
            const ValueArgument iStr{args, "indices"};
            if (!vStr || !iStr) return {false, "vertices and indices arrays are required"};
            const auto pNums = vStr.numbers();
            const auto iNums = iStr.numbers();
            if (pNums.size() < 9u || (pNums.size() % 3u) != 0u) return {false, "vertices requires 3*N finite numbers (N>=3)"};
            if (iNums.size() < 3u || (iNums.size() % 3u) != 0u) return {false, "indices requires 3*M valid triangle indices"};
            CanonicalMesh cm{};
            cm.name = nm;
            cm.positions.resize(pNums.size() / 3u);
            for (size_t i = 0; i < cm.positions.size(); ++i) {
                const f32 x = static_cast<f32>(pNums[i * 3 + 0] * 0.001);
                const f32 y = static_cast<f32>(pNums[i * 3 + 1] * 0.001);
                const f32 z = static_cast<f32>(pNums[i * 3 + 2] * 0.001);
                if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) {
                    return {false, "Vertex coordinates exceed Float32 range"};
                }
                cm.positions[i] = {x, y, z};
            }
            cm.indices.reserve(iNums.size());
            for (f64 v : iNums) {
                if (!std::isfinite(v) || std::trunc(v) != v || v < 0.0 || v >= static_cast<f64>(cm.positions.size())) {
                    return {false, "indices must be non-negative integers within vertex range"};
                }
                cm.indices.push_back(static_cast<u32>(v));
            }
            cm.captureSourceRows();
            cm.setPolygonCreaseAngle(creaseDeg);
            cm.recomputeBounds();
            const Mat4d meshPivot = polygonBoundsPivot(pNums, 0.001);
            if (!canonicalMeshMetricsFinite(cm) || !mat4dAllFinite(meshPivot)) {
                return {false, "Mesh bounds or normals exceed Float32 finite range"};
            }
            EntityCreateDesc d{};
            d.name = nm;
            d.kind = EntityKind::Mesh;
            d.pivot = meshPivot;
            const EntityId id = createSelectedEntityWithUndo(scene, d, "Create Mesh");
            ensureMeshSlot(id, std::move(cm));
            scene.refreshLastCreateUndoSnapshot(id);
            {
                JobSystem jobs(1);
                scene.evaluateHierarchy(jobs);
            }
            const std::string hx = scene.guids()[scene.toDense(id)].toHex();
            const std::string stOut = (CommandBus::getArg<std::string>(args, "storage") &&
                                       toLowerCopy(*CommandBus::getArg<std::string>(args, "storage")) == "texture")
                                          ? "texture" : "buffer";
            state->meshStorageHints[hx] = stOut;
            return CommandResult::data(entityValue(scene, meshes, id, false, &stOut), id);
        });

    bus.registerCommand(
        {"mesh.inspect", "Inspect canonical polygon mesh vertex/triangle counts, positions, faces, bounds, creaseAngle, UV & manifold health",
         {{"id", ArgType::EntityId, true}, {"vertices", ArgType::Any, false}, {"faces", ArgType::Any, false},
          {"topology", ArgType::Bool, false}, {"angle", ArgType::Double, false}}},
        [&scene, meshes](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Mesh not available"};
            const auto* mesh = inspectionMesh(scene, *meshes, id);
            if (!mesh) return {false, "Object has no mesh", {}, "UNSUPPORTED"};
            const auto& cm = *mesh;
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
            auto result = CommandResult::data(object(15), id);
            auto& data = *result.value;
            auto& root = data.root;
            field(root, "id", scene.guids()[scene.toDense(id)].toHex());
            field(root, "name", cm.name);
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

    bus.registerCommand(
        {"mesh.replace", "Replace canonical mesh vertices/indices on an entity (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"vertices", ArgType::Any, true}, {"indices", ArgType::Any, true},
          {"sourceFaces", ArgType::Any, false}, {"uv", ArgType::Any, false}}},
        [&scene, meshes, ensureMeshSlot, commitMeshUndo](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const u32 entSlot = scene.toDense(id);
            if (scene.kinds()[entSlot] != EntityKind::Mesh || scene.morphTag(id) != nullptr) {
                return {false, "Choose editable polygons without Morph"};
            }
            const ValueArgument vStr{args, "vertices"};
            const ValueArgument iStr{args, "indices"};
            if (!vStr || !iStr) return {false, "vertices and indices are required"};
            const auto pNums = vStr.numbers();
            const auto iNums = iStr.numbers();
            if (pNums.size() < 9u || (pNums.size() % 3u) != 0u || iNums.size() < 3u || (iNums.size() % 3u) != 0u) {
                return {false, "Invalid vertices or indices"};
            }
            const u32 oldMi = scene.meshIndices()[scene.toDense(id)];
            const bool hadMesh = (meshes && oldMi < meshes->size());
            auto* quad = scene.quadPatchTag(id);
            auto prior = quad ? quad->sourceBackup : nullptr;
            if (quad && (!prior || !hadMesh)) return {false, "Quad Patch source unavailable", {}, "NOT_READY"};
            CanonicalMesh before = hadMesh && !quad ? (*meshes)[oldMi] : CanonicalMesh{};
            const CanonicalMesh& source = prior ? *prior : before;
            const u32 oldTriCount = static_cast<u32>(source.indices.size() / 3u);
            const u32 newTriCount = static_cast<u32>(iNums.size() / 3u);

            std::vector<i32> sourceFaces;
            bool hasSourceFaces = false;
            if (const ValueArgument sfStr{args, "sourceFaces"}; sfStr && !sfStr.emptyText()) {
                const auto& arr = sfStr.value();
                if (arr.kind != FrameValue::Kind::Array || arr.arrayVal.size() != newTriCount) {
                    return {false, "sourceFaces must map every triangle to an old face or -1"};
                }
                sourceFaces.reserve(newTriCount);
                for (const auto& el : arr.arrayVal) {
                    i64 sf = -2;
                    if (!exactIndex(el, sf) || sf < -1 || sf >= static_cast<i64>(oldTriCount)) {
                        return {false, "sourceFaces must map every triangle to an old face or -1"};
                    }
                    sourceFaces.push_back(static_cast<i32>(sf));
                }
                hasSourceFaces = true;
            }

            CanonicalMesh cm{};
            cm.name = scene.names()[scene.toDense(id)];
            cm.creaseAngleDeg = hadMesh ? source.creaseAngleDeg : 44.0f;
            cm.positions.resize(pNums.size() / 3u);
            for (size_t i = 0; i < cm.positions.size(); ++i) {
                const f32 x = static_cast<f32>(pNums[i * 3 + 0] * 0.001);
                const f32 y = static_cast<f32>(pNums[i * 3 + 1] * 0.001);
                const f32 z = static_cast<f32>(pNums[i * 3 + 2] * 0.001);
                if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) {
                    return {false, "Vertex coordinates exceed Float32 range"};
                }
                cm.positions[i] = {x, y, z};
            }
            for (f64 v : iNums) {
                if (!std::isfinite(v) || std::trunc(v) != v || v < 0.0 || v >= static_cast<f64>(cm.positions.size())) {
                    return {false, "Index out of range"};
                }
                cm.indices.push_back(static_cast<u32>(v));
            }
            std::vector<f32> cornerUvs;
            if (const ValueArgument uvStr{args, "uv"}; uvStr && !uvStr.emptyText()) {
                const auto uNums = uvStr.numbers();
                if (uNums.size() == static_cast<size_t>(newTriCount) * 6u) {
                    cornerUvs.reserve(uNums.size());
                    for (f64 value : uNums) {
                        const f32 uv = static_cast<f32>(value);
                        if (!std::isfinite(uv)) return {false, "Provide finite UVs for every new triangle corner"};
                        cornerUvs.push_back(uv);
                    }
                    cm.hasAuthoredUv = true;
                } else if (uNums.size() == cm.positions.size() * 2u) {
                    cm.uvs.resize(cm.positions.size());
                    for (size_t i = 0; i < cm.positions.size(); ++i) {
                        const f32 u = static_cast<f32>(uNums[i * 2u]);
                        const f32 v = static_cast<f32>(uNums[i * 2u + 1u]);
                        if (!std::isfinite(u) || !std::isfinite(v)) {
                            return {false, "Provide finite UVs for every new triangle corner"};
                        }
                        cm.uvs[i] = {u, v};
                    }
                    cm.hasAuthoredUv = true;
                } else {
                    return {false, "Provide finite UVs for every new triangle corner"};
                }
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
            const u32 mi = ensureMeshSlot(id, std::move(cm));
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
                {"vertices", outLogVerts}, {"triangles", newTriCount}}, id);
        });

    bus.registerCommand(
        {"mesh.edit", "Execute polygon mesh edit op (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"op", ArgType::String, true}, {"mode", ArgType::String, false},
          {"vertices", ArgType::Any, false}, {"faces", ArgType::Any, false}, {"edge", ArgType::String, false},
          {"t", ArgType::Double, false}, {"face", ArgType::Int, false}, {"barycentric", ArgType::Vec3d, false},
          {"visibleOnly", ArgType::Bool, false}, {"useSelection", ArgType::Bool, false}, {"edges", ArgType::Any, false},
          {"vertex", ArgType::Int, false}, {"line", ArgType::Any, false}}},
        [&scene, meshes, state, commitMeshUndo, captureCompSel, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Mesh not available"};
            const u32 entSlot = scene.toDense(id);
            if (scene.kinds()[entSlot] != EntityKind::Mesh || scene.quadPatchTag(id)) {
                return {false, "Use an editable polygon object", {}, "UNSUPPORTED"};
            }
            if (const MorphTag* mt = scene.morphTag(id); mt && mt->mode != MorphMode::Modelling) {
                return {false, "Use Morph Modelling before changing topology", {}, "UNSUPPORTED"};
            }
            const u32 origMi = scene.meshIndices()[entSlot];
            if (origMi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            const std::string op = toLowerCopy(*CommandBus::getArg<std::string>(args, "op"));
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
                const size_t colon = tok.find(':');
                if (colon == std::string_view::npos || colon == 0 || colon + 1 >= tok.size()) return false;
                char* e1 = nullptr; char* e2 = nullptr;
                const std::string sa(tok.substr(0, colon));
                const std::string sb(tok.substr(colon + 1));
                const long a = std::strtol(sa.c_str(), &e1, 10);
                const long b = std::strtol(sb.c_str(), &e2, 10);
                if (!e1 || *e1 != '\0' || !e2 || *e2 != '\0' || a < 0 || b < 0 || a == b) return false;
                if (static_cast<u32>(a) >= maxVerts || static_cast<u32>(b) >= maxVerts) return false;
                outEk = mesh_edit::EdgeKey::make(static_cast<u32>(a), static_cast<u32>(b));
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
                    if (!exactIndex(el, iv) || iv < 0 || static_cast<u32>(iv) >= limit) {
                        err = "Component index must be a valid integer in range";
                        return false;
                    }
                    out.push_back(static_cast<u32>(iv));
                }
                return true;
            };

            if (op == "subdivide") {
                const size_t oldTc = cm.indices.size() / 3u;
                CanonicalMesh out{};
                if (!cad::subdivideMesh(cm, 1u, true, out)) return {false, "Subdivide failed"};
                cm = std::move(out);
                if (cm.indices.size() / 3u == oldTc * 4u) {
                    sourceFaces.resize(oldTc * 4u);
                    for (size_t t = 0u; t < oldTc; ++t) {
                        for (size_t k = 0u; k < 4u; ++k) sourceFaces[t * 4u + k] = static_cast<i32>(t);
                    }
                    hasSourceFacesMap = true;
                }
            } else if (op == "smooth") {
                cad::smoothMeshTaubin(cm, 3u);
            } else if (op == "addpoint" || op == "add_point") {
                u32 newLv = kInvalidU32;
                std::string polyErr;
                if (const auto* edgeStr = CommandBus::getArg<std::string>(args, "edge"); edgeStr && !edgeStr->empty()) {
                    const size_t colon = edgeStr->find(':');
                    if (colon == std::string::npos) return {false, "edge must be 'u:v'"};
                    const std::string sa = edgeStr->substr(0, colon);
                    const std::string sb = edgeStr->substr(colon + 1);
                    char* e1 = nullptr; char* e2 = nullptr;
                    const long a = std::strtol(sa.c_str(), &e1, 10);
                    const long b = std::strtol(sb.c_str(), &e2, 10);
                    if (!e1 || *e1 != '\0' || !e2 || *e2 != '\0' || a < 0 || b < 0 || a == b) {
                        return {false, "Invalid edge vertex indices"};
                    }
                    const u32 lowV  = static_cast<u32>(std::min(a, b));
                    const u32 highV = static_cast<u32>(std::max(a, b));
                    const f64 t = readDouble(args, "t", 0.5);
                    if (!std::isfinite(t) || !(t > 0.0 && t < 1.0)) {
                        return {false, "Edge point must lie strictly inside the edge"};
                    }
                    if (!mesh_edit::addPointOnEdge(cm, lowV, highV, t, newLv, &sourceFaces, &polyErr)) {
                        return {false, polyErr.empty() ? "Failed to insert vertex on edge" : polyErr};
                    }
                } else if (args.contains("face")) {
                    const i64 fi = *CommandBus::getArg<i64>(args, "face");
                    if (fi < 0 || static_cast<size_t>(fi) * 3u >= cm.indices.size()) return {false, "Invalid face index"};
                    Vec3d bary{1.0 / 3.0, 1.0 / 3.0, 1.0 / 3.0};
                    if (const auto* bv = CommandBus::getArg<Vec3d>(args, "barycentric")) {
                        bary = *bv;
                        const f64 bSum = bary.x + bary.y + bary.z;
                        if (!std::isfinite(bary.x) || !std::isfinite(bary.y) || !std::isfinite(bary.z) ||
                            !(bary.x > 0.0 && bary.y > 0.0 && bary.z > 0.0) || std::abs(bSum - 1.0) > 1e-8) {
                            return {false, "Point must lie inside the triangle"};
                        }
                    }
                    if (!mesh_edit::addPointOnFace(cm, static_cast<u32>(fi), bary, newLv, &sourceFaces, &polyErr)) {
                        return {false, polyErr.empty() ? "Failed to insert vertex on face" : polyErr};
                    }
                } else {
                    return {false, "addPoint requires edge or face"};
                }
                if (newLv != kInvalidU32) {
                    createdVertexOut = newLv;
                    scene.selectSingle(id);
                    setLiveSelectionMode(state, "vertex");
                    state->selectionScope = "components";
                    state->selectedComponents = {std::to_string(newLv)};
                    captureSelHistory = true;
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
                                static_cast<u32>(va) >= nVerts || static_cast<u32>(vb) >= nVerts) {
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
                if (const auto* edgeStr = CommandBus::getArg<std::string>(args, "edge"); edgeStr && !edgeStr->empty()) {
                    mesh_edit::EdgeKey ek{};
                    if (!parseEdgeToken(*edgeStr, nVerts, ek)) return {false, "Invalid boundary edge token"};
                    req.hasEdge = true;
                    req.edge    = ek;
                } else if (const auto* vi = CommandBus::getArg<i64>(args, "vertex")) {
                    if (*vi < 0 || static_cast<u32>(*vi) >= nVerts) return {false, "Vertex index out of range"};
                    req.hasVertex = true;
                    req.vertex    = static_cast<u32>(*vi);
                } else if (useSel && scene.selectedEntity() == id && !state->selectedComponents.empty()) {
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
                const bool useSel = CommandBus::getArg<bool>(args, "useSelection") ? *CommandBus::getArg<bool>(args, "useSelection") : false;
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
                                static_cast<u32>(va) >= nVerts || static_cast<u32>(vb) >= nVerts) {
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
                {"vertices", outLogVerts}, {"triangles", outTris}}, id);
            if (createdVertexOut) reply::field(result.value->root, "createdVertex", *createdVertexOut);
            return result;
        });

    bus.registerCommand(
        {"mesh.toSplinePatch", "Convert a polygon mesh entity into an editable SplinePatch in-place (1 Undo)",
         {{"id", ArgType::EntityId, true}}},
        [&scene, meshes](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Mesh not available"};
            const u32 mi = scene.meshIndices()[scene.toDense(id)];
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            SplineCageData cage{};
            const f32 ang = static_cast<f32>(std::clamp((*meshes)[mi].creaseAngleDeg, 1.0, 180.0));
            if (!spline_edit::convertMeshToSplinePatch((*meshes)[mi], cage, ang)) return {false, "To SplinePatch failed"};
            if (!scene.convertMeshEntityToSplinePatchInPlace(id, std::move(cage), *meshes, true)) {
                return {false, "In-place SplinePatch conversion failed"};
            }
            JobSystem jobs(1);
            scene.evaluateHierarchy(jobs);
            return CommandResult::data(entityValue(scene, meshes, id, false, nullptr), id);
        });

    bus.registerCommand(
        {"spline.inspect", "Inspect spline/SplinePatch cage vertices, segments, cells, and patch settings",
         {{"id", ArgType::EntityId, true}, {"cells", ArgType::Bool, false}}},
        [&scene, resolveEditableSpline](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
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
                {"editable", editable}, {"vertices", cage->vertices.size()}, {"segments", cage->segments.size()},
                {"cells", cage->sourceCells.size()}, {"isSurfacePatch", isPatch}, {"subdiv", subdiv}}, id);
            bindSplineReply(result, "data", std::move(cage), editable);
            return result;
        });

    bus.registerCommand(
        {"spline.border", "Enable or disable SplinePatch border constraint on spline segments (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"segments", ArgType::Any, true}, {"enabled", ArgType::Bool, true}}},
        [&scene, resolveEditableSpline](const CommandArgs& args) -> CommandResult {
            const EntityId reqId = *CommandBus::getArg<EntityId>(args, "id");
            const auto [id, sd] = resolveEditableSpline(reqId);
            if (!sd) return {false, "Entity has no spline cage"};
            const bool en = *CommandBus::getArg<bool>(args, "enabled");
            SplineNodeData next = *sd;
            std::vector<u32> segs;
            const ValueArgument sStr{args, "segments"};
            if (!sStr || sStr.emptyText()) return {false, "segments array is required"};
            const auto& arr = sStr.value();
            if (arr.kind != FrameValue::Kind::Array || arr.arrayVal.empty()) {
                return {false, "segments must be a non-empty JSON array"};
            }
            for (const auto& el : arr.arrayVal) {
                i64 iv = -1;
                if (exactIndex(el, iv)) {
                    if (iv < 0 || static_cast<size_t>(iv) >= next.cage.segments.size()) {
                        return {false, "Spline segment index out of range"};
                    }
                    segs.push_back(static_cast<u32>(iv));
                } else if (el.kind == FrameValue::Kind::String) {
                    bool matched = false;
                    for (u32 i = 0; i < next.cage.segments.size(); ++i) {
                        const std::string sk = next.cage.segments[i].id.empty() ? ("e" + std::to_string(i)) : next.cage.segments[i].id;
                        if (sk == el.strVal || next.cage.segments[i].id == el.strVal) {
                            segs.push_back(i);
                            matched = true;
                            break;
                        }
                    }
                    if (!matched) return {false, "Unknown spline segment: " + el.strVal};
                } else {
                    return {false, "Invalid spline segment reference"};
                }
            }
            bool borderChanged = false;
            for (u32 si : segs) {
                if (!next.cage.segments[si].hasBoundary || next.cage.segments[si].boundary != en) {
                    next.cage.segments[si].hasBoundary = true;
                    next.cage.segments[si].boundary    = en;
                    borderChanged = true;
                }
            }
            if (borderChanged) {
                next.cage.sourceCells.clear();
                scene.setSplineData(id, next, true);
            }
            return {true, en ? "Border enabled" : "Border cleared", reqId};
        });

    bus.registerCommand(
        {"spline.delete", "Delete specified spline vertices or segments (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"vertices", ArgType::Any, false}, {"segments", ArgType::Any, false}}},
        [&scene, state, resolveEditableSpline, captureCompSel](const CommandArgs& args) -> CommandResult {
            const EntityId reqId = *CommandBus::getArg<EntityId>(args, "id");
            const auto [id, sd] = resolveEditableSpline(reqId);
            if (!sd) return {false, "Entity has no spline cage"};
            // Resolve requested IDs in one pass per collection. The native
            // command bus also accepts indices for its in-process callers.
            auto resolve = [&](const char* field, const auto& items, char prefix, std::vector<u32>& indices) {
                if (!args.contains(field)) return true;
                const ValueArgument values(args, field);
                const auto& list = values.value();
                if (list.kind != FrameValue::Kind::Array) return false;
                std::unordered_set<std::string_view> names;
                for (const auto& entry : list.arrayVal) {
                    i64 index = -1;
                    if (exactIndex(entry, index)) {
                        if (index < 0 || static_cast<size_t>(index) >= items.size()) return false;
                        indices.push_back(static_cast<u32>(index));
                    } else if (entry.kind == FrameValue::Kind::String && !entry.strVal.empty()) {
                        names.insert(entry.strVal);
                    } else return false;
                }
                for (u32 i = 0; i < items.size() && !names.empty(); ++i) {
                    const auto& key = items[i].id;
                    if (key.empty() ? names.erase(prefix + std::to_string(i)) : names.erase(key)) indices.push_back(i);
                }
                return names.empty();
            };
            spline_edit::SplineSelection sel{};
            if (!resolve("vertices", sd->cage.vertices, 'v', sel.vertices) ||
                !resolve("segments", sd->cage.segments, 'e', sel.segments) || sel.empty()) {
                return {false, "Choose existing spline vertices or segments", {}, "INVALID_ARGUMENT"};
            }

            SplineNodeData next = *sd;
            spline_edit::deleteSplineSelection(next.cage, sel, true);
            const auto guid = scene.guids()[scene.toDense(id)].toHex();
            const bool removed = next.cage.segments.empty();
            const bool selected = scene.selectedEntity() == id || scene.selectedEntity() == reqId;
            std::optional<HistoryCustomOp> selection;
            if (selected && getLiveSelectionMode(state) != "object" && !state->selectedComponents.empty()) {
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
            }
            return CommandResult::fields({{"id", guid}, {"removed", removed}}, reqId);
        });

    bus.registerCommand(
        {"spline.lineCut", "Cut an editable spline with a finite polyline in active viewport screen coordinates (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"line", ArgType::Any, true},
          {"visibleOnly", ArgType::Bool, false}, {"useSelection", ArgType::Bool, false}, {"segments", ArgType::Any, false}}},
        [&scene, state, meshes, resolveEditableSpline, captureCompSel](const CommandArgs& args) -> CommandResult {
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
            const auto* useSel = CommandBus::getArg<bool>(args, "useSelection");
            const auto mode = getLiveSelectionMode(state);
            const bool selected = scene.selectedEntity() == id || scene.selectedEntity() == reqId;
            if (args.contains("segments")) {
                const ValueArgument segs{args, "segments"};
                const auto& array = segs.value();
                if (!segs || array.kind != FrameValue::Kind::Array)
                    return {false, "Expected spline segment IDs", {}, "INVALID_ARGUMENT"};
                options.hasSegmentsFilter = true;
                options.segments.reserve(array.arrayVal.size());
                for (auto& v : array.arrayVal) {
                    if (v.kind != FrameValue::Kind::String) return {false, "Expected a spline segment ID", {}, "INVALID_ARGUMENT"};
                    options.segments.push_back(std::move(v.strVal));
                }
            } else if ((!useSel || *useSel) && selected && !state->selectedComponents.empty()) {
                if (mode == "edge") {
                    options.hasSegmentsFilter = true;
                    options.segments = state->selectedComponents;
                } else if (mode == "polygon") {
                    for (const auto& tok : state->selectedComponents) {
                        const auto cell = splineCellIndex(tok);
                        if (!cell) return {false, "Invalid selected spline cell"};
                        options.cells.push_back(*cell);
                    }
                    options.hasCellsFilter = !options.cells.empty();
                }
            }

            refreshTransforms(scene, *state);
            const auto [camera, width, height] = activePane(*state);
            const auto* visible = CommandBus::getArg<bool>(args, "visibleOnly");
            const auto shading = scene.savedViewShading(static_cast<u8>(state->activeViewIndex));
            const bool testDepth = (!visible || *visible) && (state->viewport.surfaceShaded ?
                state->viewport.surfaceShaded() : (shading < 3 || shading > 5));
            spline_line_cut::Result cut{};
            std::string error;
            if (!cutSplineInView(scene, id, meshes ? std::span<const CanonicalMesh>(*meshes) : std::span<const CanonicalMesh>{},
                                 camera, width, height, testDepth, std::move(options), cut, error)) {
                return {false, error};
            }
            if (cut.changed) {
                HistoryCustomOp op{};
                if (selected && mode != "object") {
                    CompSelSnap before = captureCompSel();
                    CompSelSnap after{before.owners, mode, {}};
                    if (mode == "edge") after.components = cut.segments;
                    if (mode == "vertex") after.components = cut.vertices;
                    op = splineSelectionHistory(scene, state, std::move(before), std::move(after));
                    op.sceneRedoFn(scene);
                }
                commitSplineCut(scene, id, cut, std::move(op));
            }
            return CommandResult::fields({{"id", scene.guids()[scene.toDense(id)].toHex()}, {"changed", cut.changed},
                {"vertices", reply::list(cut.vertices)}, {"segments", reply::list(cut.segments)}}, id);
        });

    bus.registerCommand(
        {"spline.outline", "Offset spline segments with optional inner/connect quad ring (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"distance", ArgType::Double, true},
          {"segments", ArgType::Any, false}, {"inner", ArgType::Bool, false}}},
        [&scene, readDouble, resolveEditableSpline](const CommandArgs& args) -> CommandResult {
            const EntityId reqId = *CommandBus::getArg<EntityId>(args, "id");
            const auto [id, sd] = resolveEditableSpline(reqId);
            if (!sd) return {false, "Entity has no spline cage"};
            SplineNodeData next = *sd;
            const f64 distMm = readDouble(args, "distance", 200.0);
            if (!std::isfinite(distMm)) return {false, "distance must be finite"};
            std::vector<u32> segs;
            if (const ValueArgument sStr{args, "segments"}; sStr && !sStr.emptyText()) {
                const auto& arr = sStr.value();
                if (arr.kind != FrameValue::Kind::Array) {
                    return {false, "segments must be a JSON array"};
                }
                for (const auto& el : arr.arrayVal) {
                    i64 iv = -1;
                    if (exactIndex(el, iv)) {
                        if (iv < 0 || static_cast<size_t>(iv) >= next.cage.segments.size()) {
                            return {false, "Spline segment index out of range"};
                        }
                        segs.push_back(static_cast<u32>(iv));
                    } else if (el.kind == FrameValue::Kind::String) {
                        bool matched = false;
                        for (u32 i = 0; i < next.cage.segments.size(); ++i) {
                            const std::string sk = next.cage.segments[i].id.empty() ? ("e" + std::to_string(i)) : next.cage.segments[i].id;
                            if (sk == el.strVal || next.cage.segments[i].id == el.strVal) {
                                segs.push_back(i);
                                matched = true;
                                break;
                            }
                        }
                        if (!matched) return {false, "Unknown spline segment: " + el.strVal};
                    } else {
                        return {false, "Invalid spline segment reference"};
                    }
                }
                if (segs.empty()) return {false, "segments must not be empty"};
            } else {
                segs.resize(next.cage.segments.size());
                for (u32 i = 0; i < segs.size(); ++i) segs[i] = i;
            }
            const bool inner = CommandBus::getArg<bool>(args, "inner") ? *CommandBus::getArg<bool>(args, "inner") : false;
            const f64 dist = distMm * 0.001;
            const auto added = spline_edit::outlineSplineSelection(next.cage, segs, dist, inner);
            if (!added.empty()) scene.setSplineData(id, next, true);
            auto ids = reply::array(added.size());
            for (const u32 si : added) {
                const bool named = si < next.cage.segments.size() && !next.cage.segments[si].id.empty();
                reply::item(ids, named ? next.cage.segments[si].id : "e" + std::to_string(si));
            }
            return CommandResult::fields({{"addedSegments", added.size()},
                {"generated", reply::record({{"segments", std::move(ids)}})},
                {"report", reply::record({{"backend", "offset-analytic-cubic-r48"}})}}, reqId);
        });

    bus.registerCommand(
        {"spline.rebuild", "Rebuild SplinePatch surface cells and evaluate live CAD surface",
         {{"id", ArgType::EntityId, true}}},
        [&scene, meshes, resolveEditableSpline](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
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

    bus.registerCommand(
        {"spline.replace", "Replace spline cage data from structured data object (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"data", ArgType::Any, true}}},
        [&scene, meshes, resolveEditableSpline](const CommandArgs& args) -> CommandResult {
            const EntityId reqId = *CommandBus::getArg<EntityId>(args, "id");
            if (!reqId.isValid() || !scene.isAlive(reqId)) return {false, "Entity not alive"};
            const EntityKind reqKind = scene.kinds()[scene.toDense(reqId)];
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

            auto replaced = [&](std::string message) {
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
                const auto validation = spline_authoring::validateSpline(next.cage);
                if (!validation.ok) return {false, validation.errors.front()};
                rescaleSplineCage(next.cage, 0.001);
                scene.setSplineData(id, next, true);
                return replaced("Replaced structured spline cage (" + std::to_string(next.cage.vertices.size()) + " pts)");
            }

            return {false, "data must be a point array or structured cage object"};
        });

    bus.registerCommand(
        {"spline.tangents", "Set spline vertex tangent action (equal|hard|smooth|break|soft) (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"vertices", ArgType::Any, true}, {"action", ArgType::String, true}}},
        [&scene, resolveEditableSpline](const CommandArgs& args) -> CommandResult {
            const EntityId reqId = *CommandBus::getArg<EntityId>(args, "id");
            const auto [id, sd] = resolveEditableSpline(reqId);
            if (!sd) return {false, "Entity has no spline cage"};
            const std::string m = toLowerCopy(*CommandBus::getArg<std::string>(args, "action"));
            if (m != "hard" && m != "soft" && m != "equal" && m != "smooth" && m != "break") {
                return {false, "Unknown spline.tangents action: " + m};
            }
            SplineNodeData next = *sd;
            std::vector<u32> verts;
            const ValueArgument vStr{args, "vertices"};
            if (!vStr || vStr.emptyText()) return {false, "vertices array is required"};
            const auto& arr = vStr.value();
            if (arr.kind != FrameValue::Kind::Array || arr.arrayVal.empty()) {
                return {false, "vertices must be a non-empty JSON array"};
            }
            std::unordered_map<std::string, u32> byId;
            for (const auto& el : arr.arrayVal) {
                i64 iv = -1;
                if (exactIndex(el, iv)) {
                    if (iv < 0 || static_cast<size_t>(iv) >= next.cage.vertices.size()) {
                        return {false, "Spline vertex index out of range"};
                    }
                    verts.push_back(static_cast<u32>(iv));
                } else if (el.kind == FrameValue::Kind::String) {
                    if (byId.empty()) {
                        byId.reserve(next.cage.vertices.size());
                        for (u32 i = 0; i < next.cage.vertices.size(); ++i) {
                            const auto& key = next.cage.vertices[i].id;
                            byId.try_emplace(key, i);
                            if (key.empty()) byId.try_emplace("v" + std::to_string(i), i);
                        }
                    }
                    const auto it = byId.find(el.strVal);
                    if (it == byId.end()) return {false, "Unknown spline vertex: " + el.strVal};
                    verts.push_back(it->second);
                } else {
                    return {false, "Invalid spline vertex reference"};
                }
            }
            using Mode = spline_edit::TangentMode;
            const auto mode = m == "equal" ? Mode::Equal :
                              m == "hard" || m == "break" ? Mode::Hard : Mode::Soft;
            if (spline_edit::setVertexHandles(next.cage, verts, mode)) scene.setSplineData(id, next, true);
            return {true, "Updated spline tangents (" + m + ")", reqId};
        });

    bus.registerCommand(
        {"instance.files", "List external FileInstance links in the scene", {}},
        [&scene](const CommandArgs&) -> CommandResult {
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

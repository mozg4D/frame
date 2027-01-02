#include "frame_ai_internal.hpp"
#include "editor/morph_edit.hpp"
#include "editor/plugin_contract.hpp"
#include "scene/scene_store_internal.hpp"
#include "io/web_io.hpp"

namespace frame::editor::ai_detail {

static void bindMaterialWarnings(CommandResult& result, const char* field,
                                 std::vector<MaterialDiagnosticWarning> warnings, bool full) {
    auto& root = result.value->root;
    reply::field(root, field, reply::array());
    result.value->bind(root, field, std::move(warnings), [full](const auto& w, auto& row) {
        row = reply::record({{"id", w.entityHash}, {"name", w.entityName}, {"kind", w.kind},
            {"tagUid", w.tagUid}, {"surface", w.surface}, {"message", w.message}});
        if (full) {
            reply::field(row, "missingKeys", reply::list(w.missingKeys));
            reply::field(row, "outOfRangeCells", reply::list(w.outOfRangeCells));
        }
    });
}

CommandResult includeMaterialWarnings(CommandResult result, std::vector<MaterialDiagnosticWarning> warnings,
                                      const CommandArgs& args, bool always) {
    const auto* strict = CommandBus::getArg<bool>(args, "strictMaterials");
    if (result.ok && (always || !warnings.empty() || (strict && *strict))) {
        if (!result.value) result = CommandResult::fields({{"message", result.message}});
        bindMaterialWarnings(result, "materialWarnings", std::move(warnings), true);
    }
    return result;
}

static CommandResult materialReport(std::vector<MaterialDiagnosticWarning> warnings, std::string_view owner = {},
                                    size_t objects = 0, size_t tags = 0, size_t surfaces = 0) {
    auto result = CommandResult::fields({{"ok", warnings.empty()}, {"valid", warnings.empty()}});
    auto& root = result.value->root;
    const bool full = owner.empty();
    if (full) {
        reply::field(root, "checkedObjects", objects);
        reply::field(root, "checkedTags", tags);
        reply::field(root, "checkedSurfaces", surfaces);
    } else reply::field(root, "id", owner);
    reply::field(root, "warningCount", warnings.size());
    bindMaterialWarnings(result, "warnings", std::move(warnings), full);
    return result;
}

static u32 readHostU32(const FrameValue& v, u32 def = 0u) noexcept {
    if (v.kind == FrameValue::Kind::Int && v.intVal >= 0 && v.intVal <= static_cast<i64>(UINT32_MAX)) {
        return static_cast<u32>(v.intVal);
    }
    if (v.kind == FrameValue::Kind::Double && std::isfinite(v.dblVal) &&
        v.dblVal >= 0.0 && v.dblVal <= static_cast<f64>(UINT32_MAX)) {
        return static_cast<u32>(v.dblVal);
    }
    return def;
}

static void readHostStringArray(const FrameValue* arr, std::vector<std::string>& out) {
    out.clear();
    if (!arr || !arr->isArray()) return;
    out.reserve(arr->arrayVal.size());
    for (const auto& el : arr->arrayVal) {
        if (el.isString()) out.push_back(el.strVal);
    }
}

static void readHostU32Array(const FrameValue* arr, std::vector<u32>& out) {
    out.clear();
    if (!arr || !arr->isArray()) return;
    out.reserve(arr->arrayVal.size());
    for (const auto& el : arr->arrayVal) {
        if (el.isNumber()) out.push_back(readHostU32(el));
    }
}

static void readHostNamedSurfaces(const FrameValue* arr, std::vector<NamedSurfaceDef>& out) {
    out.clear();
    if (!arr || !arr->isArray()) return;
    out.reserve(arr->arrayVal.size());
    for (const auto& el : arr->arrayVal) {
        if (!el.isObject()) continue;
        const auto* nm = el.findKey("name");
        if (!nm || !nm->isString()) continue;
        NamedSurfaceDef def{};
        def.name = nm->strVal;
        readHostU32Array(el.findKey("cells"), def.cellIndices);
        readHostStringArray(el.findKey("cellKeys"), def.cellKeys);
        out.push_back(std::move(def));
    }
}

struct HostMaterialDiagStorage {
    struct OwnedTag {
        std::string              uid;
        bool                     validMaterial      = true;
        bool                     hasPersistentCells = false;
        bool                     hasFaceMask        = false;
        bool                     stalePatch         = false;
        bool                     anyFaceOob         = false;
        u32                      maskActualBytes    = 0u;
        u32                      maskTriangleCount  = 0u;
        std::string              surface;
        std::vector<std::string> surfaces;
        std::vector<u32>         cells;
        std::vector<std::string> cellKeys;
    };

    std::string                                     hash;
    std::string                                     name;
    bool                                            hasMesh       = false;
    u32                                             triangleCount = 0u;
    std::optional<PatchCellIndex>                   index;
    std::vector<NamedSurfaceDef>                    ownedSurfaces;
    std::vector<std::vector<std::string_view>>      surfKeyViews;
    std::vector<material::NamedSurfaceSpec>         surfSpecs;
    std::vector<OwnedTag>                           ownedTags;
    std::vector<std::vector<std::string_view>>      tagSurfViews;
    std::vector<std::vector<std::string_view>>      tagKeyViews;
    std::vector<material::DiagnosticTagInput>       tagSpecs;

    void populate(const FrameValue& obj, std::string_view fallbackHash, std::string_view fallbackName,
                  const char* surfacesField) {
        const auto* hv = obj.findKey("hash");
        const auto* nv = obj.findKey("name");
        hash = (hv && hv->isString()) ? hv->strVal : std::string(fallbackHash);
        name = (nv && nv->isString()) ? nv->strVal : std::string(fallbackName);
        hasMesh = obj.getBool("hasMesh", false);
        if (const auto* tc = obj.findKey("triangleCount")) triangleCount = readHostU32(*tc);

        std::vector<std::string> keys;
        readHostStringArray(obj.findKey("cellKeys"), keys);
        if (!keys.empty()) index.emplace(std::move(keys));

        const FrameValue* surfsVal = obj.findKey(surfacesField);
        if (!surfsVal && std::strcmp(surfacesField, "surfaces") != 0) surfsVal = obj.findKey("surfaces");
        readHostNamedSurfaces(surfsVal, ownedSurfaces);
        surfKeyViews.resize(ownedSurfaces.size());
        surfSpecs.reserve(ownedSurfaces.size());
        for (size_t i = 0; i < ownedSurfaces.size(); ++i) {
            surfKeyViews[i].reserve(ownedSurfaces[i].cellKeys.size());
            for (const auto& k : ownedSurfaces[i].cellKeys) surfKeyViews[i].emplace_back(k);
            surfSpecs.push_back({ownedSurfaces[i].name, ownedSurfaces[i].cellIndices, surfKeyViews[i]});
        }

        if (const auto* tagsVal = obj.findKey("tags"); tagsVal && tagsVal->isArray()) {
            ownedTags.reserve(tagsVal->arrayVal.size());
            for (const auto& el : tagsVal->arrayVal) {
                if (!el.isObject()) continue;
                OwnedTag t{};
                t.uid = el.getString("uid");
                t.validMaterial = el.getBool("validMaterial", true);
                t.hasPersistentCells = el.getBool("hasPersistentCells", false);
                t.hasFaceMask = el.getBool("hasFaceMask", false);
                t.stalePatch = el.getBool("stalePatch", false);
                t.anyFaceOob = el.getBool("anyFaceOob", false);
                if (const auto* mb = el.findKey("maskActualBytes")) t.maskActualBytes = readHostU32(*mb);
                if (const auto* mt = el.findKey("maskTriangleCount")) t.maskTriangleCount = readHostU32(*mt);
                t.surface = el.getString("surface");
                readHostStringArray(el.findKey("surfaces"), t.surfaces);
                readHostU32Array(el.findKey("cells"), t.cells);
                readHostStringArray(el.findKey("cellKeys"), t.cellKeys);
                ownedTags.push_back(std::move(t));
            }
        }
        tagSurfViews.resize(ownedTags.size());
        tagKeyViews.resize(ownedTags.size());
        tagSpecs.reserve(ownedTags.size());
        for (size_t i = 0; i < ownedTags.size(); ++i) {
            const auto& t = ownedTags[i];
            tagSurfViews[i].reserve(t.surfaces.size());
            for (const auto& s : t.surfaces) tagSurfViews[i].emplace_back(s);
            tagKeyViews[i].reserve(t.cellKeys.size());
            for (const auto& k : t.cellKeys) tagKeyViews[i].emplace_back(k);
            material::DiagnosticTagInput dt{};
            dt.tagUid             = t.uid;
            dt.validMaterial      = t.validMaterial;
            dt.hasPersistentCells = t.hasPersistentCells;
            dt.surfaceName        = t.surface;
            dt.surfaceNames       = tagSurfViews[i];
            dt.cellIndices        = t.cells;
            dt.cellKeys           = tagKeyViews[i];
            dt.hasFaceMask        = t.hasFaceMask;
            dt.stalePatch         = t.stalePatch;
            dt.anyFaceOob         = t.anyFaceOob;
            dt.maskActualBytes    = t.maskActualBytes;
            dt.maskTriangleCount  = t.maskTriangleCount;
            tagSpecs.push_back(dt);
        }
    }

    material::DiagnosticObjectInput inputView() const noexcept {
        material::DiagnosticObjectInput inp{};
        inp.entityHash    = hash;
        inp.entityName    = name;
        inp.hasMesh       = hasMesh;
        inp.triangleCount = triangleCount;
        inp.cellIndex     = index ? &*index : nullptr;
        inp.surfaces      = surfSpecs;
        inp.tags          = tagSpecs;
        return inp;
    }
};

static material::DiagnosticReport diagnoseHostMaterialObjects(const FrameValue& objectsArr) {
    std::vector<HostMaterialDiagStorage> storage;
    storage.reserve(objectsArr.arrayVal.size());
    for (const auto& el : objectsArr.arrayVal) {
        if (!el.isObject()) continue;
        storage.emplace_back().populate(el, {}, {}, "surfaces");
    }
    std::vector<material::DiagnosticObjectInput> inputs;
    inputs.reserve(storage.size());
    for (const auto& st : storage) inputs.push_back(st.inputView());
    return material::diagnoseMaterials(inputs);
}

static material::DiagnosticReport diagnoseSingleHostMaterialOwner(std::string_view ownerHash,
                                                                  std::string_view ownerName,
                                                                  const FrameValue& row) {
    HostMaterialDiagStorage st{};
    st.populate(row, ownerHash, ownerName, "namedSurfaces");
    const material::DiagnosticObjectInput inp = st.inputView();
    return material::diagnoseMaterials({&inp, 1u});
}

struct HostMaterialRow {
    Guid128          uid{};
    std::string_view uidHex;
    std::string_view name;
    bool             isDefault = false;
    bool             hasUv     = false;
};

static bool parseHostMaterialTable(const FrameValue* matsVal,
                                   std::vector<HostMaterialRow>& outRows,
                                   std::vector<material::LookupRow>& outLookup) {
    outRows.clear();
    outLookup.clear();
    if (!matsVal || !matsVal->isArray()) return false;
    outRows.reserve(matsVal->arrayVal.size());
    outLookup.reserve(matsVal->arrayVal.size());
    for (const auto& el : matsVal->arrayVal) {
        if (!el.isObject()) continue;
        const auto* uV = el.findKey("uid");
        const auto* nV = el.findKey("name");
        if (!uV || !uV->isString() || !nV || !nV->isString()) continue;
        HostMaterialRow row{};
        if (auto g = Guid128::fromHex(uV->strVal)) row.uid = *g;
        row.uidHex    = uV->strVal;
        row.name      = nV->strVal;
        row.isDefault = el.getBool("isDefault", false);
        row.hasUv     = el.getBool("hasUv", false);
        outLookup.push_back({row.uid, row.name});
        outRows.push_back(row);
    }
    return true;
}

static bool readHostVec3d(const FrameValue* v, Vec3d& out) noexcept {
    if (!v || !v->isArray() || v->arrayVal.size() != 3u) return false;
    for (size_t i = 0; i < 3u; ++i) {
        if (!v->arrayVal[i].isNumber()) return false;
    }
    const f64 x = v->arrayVal[0].asNumber(std::numeric_limits<f64>::quiet_NaN());
    const f64 y = v->arrayVal[1].asNumber(std::numeric_limits<f64>::quiet_NaN());
    const f64 z = v->arrayVal[2].asNumber(std::numeric_limits<f64>::quiet_NaN());
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return false;
    out = {x, y, z};
    return true;
}

static bool parseHostMorphReference(const FrameValue& refVal, morph_math::ReferenceData& outRef) {
    outRef = {};
    if (!refVal.isObject()) return false;
    if (const auto* verts = refVal.findKey("vertices"); verts && verts->isObject()) {
        outRef.vertices.reserve(verts->objectVal.size());
        for (const auto& [vid, ptVal] : verts->objectVal) {
            Vec3d pt{};
            if (!readHostVec3d(&ptVal, pt)) return false;
            outRef.vertices.emplace_back(vid, pt);
        }
    }
    if (const auto* segs = refVal.findKey("segments"); segs && segs->isObject()) {
        outRef.segments.reserve(segs->objectVal.size());
        for (const auto& [sid, segVal] : segs->objectVal) {
            if (!segVal.isObject()) return false;
            morph_math::SegmentDef sd{};
            sd.id = sid;
            sd.a  = segVal.getString("a");
            sd.b  = segVal.getString("b");
            if (const auto* ha = segVal.findKey("ha")) {
                if (!readHostVec3d(ha, sd.ha)) return false;
            }
            if (const auto* hb = segVal.findKey("hb")) {
                if (!readHostVec3d(hb, sd.hb)) return false;
            }
            outRef.segments.push_back(std::move(sd));
        }
    }
    if (const auto* fhs = refVal.findKey("freeHandles"); fhs && fhs->isObject()) {
        outRef.freeHandles.reserve(fhs->objectVal.size());
        for (const auto& [vid, fhVal] : fhs->objectVal) {
            if (!fhVal.isObject()) return false;
            morph_math::FreeHandleDef fh{};
            fh.vertexId = vid;
            if (const auto* inV = fhVal.findKey("in"); inV && inV->kind != FrameValue::Kind::Null && inV->kind != FrameValue::Kind::Undefined) {
                if (!readHostVec3d(inV, fh.in)) return false;
                fh.hasIn = true;
            }
            if (const auto* outV = fhVal.findKey("out"); outV && outV->kind != FrameValue::Kind::Null && outV->kind != FrameValue::Kind::Undefined) {
                if (!readHostVec3d(outV, fh.out)) return false;
                fh.hasOut = true;
            }
            outRef.freeHandles.push_back(std::move(fh));
        }
    }
    return true;
}

static void parseHostCurveMeta(const FrameValue* cmVal, std::vector<morph_math::MorphCurveMetaEntry>& outMeta) {
    outMeta.clear();
    if (!cmVal || !cmVal->isObject()) return;
    auto readOpt3 = [](const FrameValue* arr, bool& hasField, u8& mask, std::array<f64, 3>& out) {
        if (!arr || !arr->isArray()) return;
        hasField = true;
        mask = 0u;
        out = {0.0, 0.0, 0.0};
        for (size_t a = 0; a < 3u && a < arr->arrayVal.size(); ++a) {
            const auto& el = arr->arrayVal[a];
            if (el.isNumber()) {
                const f64 v = el.asNumber(std::numeric_limits<f64>::quiet_NaN());
                if (std::isfinite(v)) {
                    mask |= static_cast<u8>(1u << a);
                    out[a] = v;
                }
            }
        }
    };
    outMeta.reserve(cmVal->objectVal.size());
    for (const auto& [path, rowsVal] : cmVal->objectVal) {
        if (!rowsVal.isArray()) continue;
        morph_math::MorphCurveMetaEntry entry{};
        entry.path = path;
        entry.keys.reserve(rowsVal.arrayVal.size());
        for (const auto& row : rowsVal.arrayVal) {
            if (!row.isArray() || row.arrayVal.empty() || !row.arrayVal[0].isNumber()) continue;
            morph_math::MorphCurveKeyMeta k{};
            k.frame = row.arrayVal[0].asNumber(0.0);
            if (row.arrayVal.size() >= 2u && row.arrayVal[1].isObject()) {
                const auto& fd = row.arrayVal[1];
                if (const auto* ax = fd.findKey("axes"); ax && ax->isArray()) {
                    k.hasAxes = true;
                    k.axes.reserve(ax->arrayVal.size());
                    for (const auto& a : ax->arrayVal) {
                        k.axes.push_back(static_cast<u8>(readHostU32(a) & 0xffu));
                    }
                }
                if (const auto* iv = fd.findKey("interp"); iv && iv->isString()) {
                    k.hasInterp = true;
                    k.interpSoft = (iv->strVal != "hard");
                }
                if (const auto* mv = fd.findKey("modes"); mv && mv->isArray()) {
                    k.hasModes = true;
                    for (size_t a = 0; a < 3u; ++a) {
                        const bool isHard = (a < mv->arrayVal.size() && mv->arrayVal[a].isString() &&
                                             mv->arrayVal[a].strVal == "hard");
                        k.modesSoft[a] = !isHard;
                    }
                }
                if (const auto* av = fd.findKey("auto"); av && av->isArray()) {
                    k.hasAuto = true;
                    for (size_t a = 0; a < 3u && a < av->arrayVal.size(); ++a) {
                        k.autoFlags[a] = av->arrayVal[a].isBool() && av->arrayVal[a].boolVal;
                    }
                }
                readOpt3(fd.findKey("tin"), k.hasTin, k.tinMask, k.tin);
                readOpt3(fd.findKey("tout"), k.hasTout, k.toutMask, k.tout);
                readOpt3(fd.findKey("hin"), k.hasHin, k.hinMask, k.hin);
                readOpt3(fd.findKey("hout"), k.hasHout, k.houtMask, k.hout);
            }
            entry.keys.push_back(std::move(k));
        }
        outMeta.push_back(std::move(entry));
    }
}

static FrameValue serializeMorphFrameFv(const morph_math::MorphFrame& f) {
    auto anchor = reply::record({
        {"ids", reply::list(f.anchor.ids)},
        {"w", reply::list(f.anchor.w)},
    });
    if (f.anchor.hasOffset) {
        reply::field(anchor, "offset", reply::xyz(f.anchor.offset));
    }
    auto axes = reply::array(3);
    for (size_t i = 0; i < 3u; ++i) reply::item(axes, f.axes[i]);
    return reply::record({
        {"anchor", std::move(anchor)},
        {"axes", std::move(axes)},
    });
}

static FrameValue serializeMorphKeyFv(const morph_math::MorphKey& k) {
    auto out = reply::object(4);
    reply::field(out, "q", k.q);
    if (k.hasSlopeIn) reply::field(out, "slopeIn", k.slopeIn);
    if (k.hasSlopeOut) reply::field(out, "slopeOut", k.slopeOut);
    auto regs = reply::array(k.regions.size());
    for (const auto& rg : k.regions) {
        auto rObj = reply::object(rg.referenceFrame ? 6 : 5);
        reply::field(rObj, "ids", reply::list(rg.ids));
        reply::field(rObj, "frame", serializeMorphFrameFv(rg.frame));
        if (rg.referenceFrame) reply::field(rObj, "referenceFrame", true);
        auto rot = reply::array(4);
        for (size_t i = 0; i < 4u; ++i) reply::item(rot, rg.r[i]);
        reply::field(rObj, "r", std::move(rot));
        reply::field(rObj, "t", reply::xyz(rg.t));
        reply::field(rObj, "s", reply::xyz(rg.s));
        reply::item(regs, std::move(rObj));
    }
    reply::field(out, "regions", std::move(regs));
    return out;
}

static FrameValue serializeMorphGroupFv(const morph_math::MorphTransformGroup& g) {
    return reply::record({
        {"ids", reply::list(g.ids)},
        {"frame", serializeMorphFrameFv(g.frame)},
    });
}

static FrameValue serializeCurveMetaFv(const std::vector<morph_math::MorphCurveMetaEntry>& meta) {
    auto makeOpt3 = [](u8 mask, const std::array<f64, 3>& vals) {
        auto arr = reply::array(3);
        for (size_t a = 0; a < 3u; ++a) {
            if ((mask & static_cast<u8>(1u << a)) != 0u) reply::item(arr, vals[a]);
            else reply::item(arr, nullptr);
        }
        return arr;
    };
    auto out = reply::object(meta.size());
    for (const auto& entry : meta) {
        auto rows = reply::array(entry.keys.size());
        for (const auto& k : entry.keys) {
            auto fd = reply::object(8);
            if (k.hasAxes) {
                auto ax = reply::array(k.axes.size());
                for (u8 a : k.axes) reply::item(ax, static_cast<u32>(a));
                reply::field(fd, "axes", std::move(ax));
            }
            if (k.hasInterp) reply::field(fd, "interp", k.interpSoft ? "soft" : "hard");
            if (k.hasModes) {
                auto mv = reply::array(3);
                for (size_t a = 0; a < 3u; ++a) reply::item(mv, k.modesSoft[a] ? "soft" : "hard");
                reply::field(fd, "modes", std::move(mv));
            }
            if (k.hasAuto) {
                auto av = reply::array(3);
                for (size_t a = 0; a < 3u; ++a) reply::item(av, k.autoFlags[a]);
                reply::field(fd, "auto", std::move(av));
            }
            if (k.hasTin) reply::field(fd, "tin", makeOpt3(k.tinMask, k.tin));
            if (k.hasTout) reply::field(fd, "tout", makeOpt3(k.toutMask, k.tout));
            if (k.hasHin) reply::field(fd, "hin", makeOpt3(k.hinMask, k.hin));
            if (k.hasHout) reply::field(fd, "hout", makeOpt3(k.houtMask, k.hout));
            auto row = reply::array(2);
            reply::item(row, k.frame);
            reply::item(row, std::move(fd));
            reply::item(rows, std::move(row));
        }
        reply::field(out, entry.path, std::move(rows));
    }
    return out;
}

static auto prepareMorphUndo(SceneStore& scene, EntityId id, std::vector<CanonicalMesh>* meshes,
                             bool clip = false) {
    struct MorphSnap {
        Guid128                       guid{};
        std::optional<MorphTag>       tag;
        u32                           meshIdx = kInvalidU32;
        std::optional<CanonicalMesh>  mesh;
        std::optional<SplineNodeData> spline;
        Guid128                       splineOwnerGuid{};
        std::vector<AnimationTrack>   ownerAnimTracks;
        TimelineState                 timeline{};

        u64 retainedBytes() const {
            u64 bytes = sizeof(*this) + store_detail::vectorHeapBytes(ownerAnimTracks);
            if (mesh) bytes += canonicalMeshHeapBytes(*mesh);
            if (tag) bytes += morphTagHeapBytes(*tag);
            if (spline) bytes += store_detail::splineCageHeapBytes(spline->cage);
            for (const auto& track : ownerAnimTracks) {
                bytes += store_detail::vectorHeapBytes(track.keys) + store_detail::stringHeapBytes(track.propertyPath);
            }
            return bytes;
        }
    };
    auto captureMorphSnap = [&scene, meshes, id]() -> MorphSnap {
        MorphSnap s{};
        s.guid = scene.guids()[scene.toDense(id)];
        if (const auto* cur = scene.morphTag(id)) s.tag = *cur;
        s.meshIdx = scene.meshIndices()[scene.toDense(id)];
        if (meshes && s.meshIdx < meshes->size()) s.mesh = (*meshes)[s.meshIdx];
        const EntityId spSrc = scene.resolveSplineSource(id);
        const EntityId spOwner = spSrc.isValid() ? spSrc : id;
        if (spOwner.isValid() && scene.isAlive(spOwner)) {
            s.splineOwnerGuid = scene.guids()[scene.toDense(spOwner)];
            if (const auto* sd = scene.splineData(spOwner)) s.spline = *sd;
        }
        for (const auto& tr : scene.animation().tracks()) {
            if (tr.targetGuid == s.guid) s.ownerAnimTracks.push_back(tr);
        }
        s.timeline = scene.animation().timeline();
        return s;
    };
    auto restoreMorphSnap = [meshes, clip](SceneStore& self, const MorphSnap& s, bool restoreAnimTracks, bool restoreTimeline) {
        const EntityId eid = self.findByGuid(s.guid);
        if (!eid.isValid() || !self.isAlive(eid)) return;
        if (s.tag) self.ensureMorphTag(eid) = *s.tag;
        else self.removeMorphTag(eid);
        if (s.mesh && meshes && s.meshIdx < meshes->size()) {
            (*meshes)[s.meshIdx] = *s.mesh;
            self.setMeshIndex(eid, s.meshIdx, (*meshes)[s.meshIdx].sphere);
        }
        if (s.spline && s.splineOwnerGuid.isValid()) {
            const EntityId spOwner = self.findByGuid(s.splineOwnerGuid);
            if (spOwner.isValid() && self.isAlive(spOwner)) {
                self.setSplineData(spOwner, *s.spline, false);
            }
        }
        if (restoreAnimTracks) {
            auto& trks = self.animation().tracksMut();
            std::erase_if(trks, [&](const AnimationTrack& t) { return t.targetGuid == s.guid; });
            trks.insert(trks.end(), s.ownerAnimTracks.begin(), s.ownerAnimTracks.end());
        }
        if (restoreTimeline) {
            if (clip) self.animation().timeline().endFrame = s.timeline.endFrame;
            else self.animation().timeline() = s.timeline;
        }
        self.markCadDirty();
    };
    MorphSnap before = captureMorphSnap();
    return [&scene, captureMorphSnap, restoreMorphSnap, before = std::move(before), clip](const std::string& label) mutable {
        MorphSnap after = captureMorphSnap();
        const bool animChanged = clip || [&]() {
            if (before.ownerAnimTracks.size() != after.ownerAnimTracks.size()) return true;
            for (size_t i = 0u; i < before.ownerAnimTracks.size(); ++i) {
                if (before.ownerAnimTracks[i].propertyPath != after.ownerAnimTracks[i].propertyPath ||
                    before.ownerAnimTracks[i].channel != after.ownerAnimTracks[i].channel ||
                    before.ownerAnimTracks[i].keys.size() != after.ownerAnimTracks[i].keys.size()) return true;
            }
            return false;
        }();
        const bool tlChanged = (before.timeline.startFrame != after.timeline.startFrame ||
                                before.timeline.endFrame != after.timeline.endFrame ||
                                before.timeline.currentFrame != after.timeline.currentFrame ||
                                before.timeline.loop != after.timeline.loop);
        HistoryEntry he{};
        he.label = label;
        HistoryCustomOp op{};
        op.approxBytes = before.retainedBytes() + after.retainedBytes();
        if (before.meshIdx != kInvalidU32) op.meshLeases.push_back(before.meshIdx);
        if (after.meshIdx != kInvalidU32 && after.meshIdx != before.meshIdx) op.meshLeases.push_back(after.meshIdx);
        op.sceneUndoFn = [restoreMorphSnap, b = std::move(before), animChanged, tlChanged](SceneStore& self) {
            restoreMorphSnap(self, b, animChanged, tlChanged);
        };
        op.sceneRedoFn = [restoreMorphSnap, a = std::move(after), animChanged, tlChanged](SceneStore& self) {
            restoreMorphSnap(self, a, animChanged, tlChanged);
        };
        he.ops.push_back(std::move(op));
        scene.commitHistory(std::move(he));
    };
}

std::optional<CommandResult> PhysicsEdit::read(HostEffectContext& host, bool withVertices) {
    const u32 readSlot = host.nextRequestSlot();
    auto* row = host.replyFor(readSlot);
    if (!row) {
        host.readOwnerFields(readSlot, owner);
        return CommandResult::suspendForHostEffects();
    }
    if (!row->ok) return finishHostReply(*row);
    slot = host.nextRequestSlot();
    if (auto* result = host.replyFor(slot)) return finishHostReply(*result);
    const auto* config = row->data.findKey("config");
    if (!config) return CommandResult{false, "Missing physics metadata", {}, "INVALID_ARGUMENT"};
    if (config->kind != FrameValue::Kind::Null) {
        std::string error;
        if (!hash::readPhysicsConfig(*config, before.emplace(), error))
            return CommandResult{false, error, {}, "INVALID_ARGUMENT"};
    }
    if (withVertices && !hash::physicsVertexIds(row->data.findKey("vertices"), vertices))
        return CommandResult{false, "Missing physics vertex IDs", {}, "INVALID_ARGUMENT"};
    return {};
}

CommandResult PhysicsEdit::publish(HostEffectContext& host, physics_edit::Status status,
                                   const physics_edit::PhysicsConfigPlan& plan) const {
    auto params = reply::record({{"id", owner.toHex()}});
    // Absence requests inspection only. Null explicitly removes the tag.
    if (status == physics_edit::Status::Ok)
        reply::field(params, "config", plan.removed ? FrameValue::makeNull() : hash::physicsConfig(plan.next));
    host.queueRequest(slot, std::move(params));
    return CommandResult::suspendForHostEffects();
}

static void nativePhysicsIds(const SplineNodeData* sd, size_t count,
                             std::vector<std::string_view>& ids, std::vector<std::string>& fallback) {
    ids.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        if (sd && !sd->cage.vertices[i].id.empty()) ids.push_back(sd->cage.vertices[i].id);
        else {
            if (fallback.empty()) fallback.reserve(count - i);
            ids.push_back(fallback.emplace_back("v" + std::to_string(i)));
        }
    }
}

void registerMaterialsAndPhysics(CommandBus& bus, SceneStore& scene, std::vector<CanonicalMesh>* meshes,
    const std::shared_ptr<FrameAiSessionState>& state) {
    auto readDouble = makeReadDouble();

    // =========================================================================
    // 5. Materials & Tags (exact Web canonical schemas)
    // =========================================================================
    bus.registerCommand(Operation::MaterialRemove,
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            const std::string* tagArg = CommandBus::getArg<std::string>(args, "tag");
            if (!meshes && state->effects) {
                if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive", {}, "NOT_FOUND"};
                std::optional<Guid128> targetUid;
                if (tagArg && !tagArg->empty()) {
                    targetUid = Guid128::fromHex(*tagArg);
                    if (!targetUid) return {false, "Invalid material tag UID: " + *tagArg, {}, "INVALID_ARGUMENT"};
                }
                const std::string ownerHex = scene.guids()[scene.toDense(id)].toHex();
                auto* fx = state->effects;
                const u32 querySlot = fx->nextRequestSlot();
                auto* queryRep = fx->replyFor(querySlot);
                if (!queryRep) {
                    fx->queueRequest(querySlot, reply::record({
                        {"phase", "query"},
                        {"id", ownerHex},
                    }));
                    return CommandResult::suspendForHostEffects();
                }
                if (!queryRep->ok) return finishHostReply(*queryRep);
                const u32 applySlot = fx->nextRequestSlot();
                if (auto* applyRep = fx->replyFor(applySlot)) {
                    return finishHostReply(*applyRep, id);
                }
                const auto* tagsVal = queryRep->data.findKey("tags");
                if (!tagsVal || !tagsVal->isArray()) {
                    return {false, "Missing host material tags", {}, "INVALID_ARGUMENT"};
                }
                if (targetUid) {
                    bool found = false;
                    for (const auto& el : tagsVal->arrayVal) {
                        if (!el.isString()) continue;
                        if (auto g = Guid128::fromHex(el.strVal); g && *g == *targetUid) {
                            found = true;
                            break;
                        }
                    }
                    if (!found) return {false, "Material tag not found: " + *tagArg, {}, "NOT_FOUND"};
                    fx->queueRequest(applySlot, reply::record({
                        {"phase", "apply"},
                        {"id", ownerHex},
                        {"tag", targetUid->toHex()},
                    }));
                    return CommandResult::suspendForHostEffects();
                }
                if (tagsVal->arrayVal.empty()) {
                    if (const auto* obj = queryRep->data.findKey("object"); obj && obj->isObject()) {
                        return CommandResult::data(*obj, id);
                    }
                    return {true, "No material assignment to remove", id};
                }
                fx->queueRequest(applySlot, reply::record({
                    {"phase", "apply"},
                    {"id", ownerHex},
                }));
                return CommandResult::suspendForHostEffects();
            }
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const u32 sl = scene.toDense(id);
            const auto* beforeTags = scene.materialTags(id);
            const bool hadNoTags = (!beforeTags || beforeTags->empty());
            u32 afterBase = scene.materialIds()[sl];
            std::vector<MaterialFaceTag> afterTags;
            if (tagArg && !tagArg->empty()) {
                const auto targetUid = Guid128::fromHex(*tagArg);
                if (!targetUid) return {false, "Invalid material tag UID: " + *tagArg};
                if (beforeTags) afterTags = *beforeTags;
                auto it = std::find_if(afterTags.begin(), afterTags.end(),
                    [&](const MaterialFaceTag& t) { return t.tagUid == *targetUid; });
                if (it == afterTags.end()) return {false, "Material tag not found: " + *tagArg};
                const bool removedWasUnmasked = SceneStore::isUnmaskedMaterialTag(*it);
                afterTags.erase(it);
                if (removedWasUnmasked) {
                    afterBase = kInvalidU32;
                    for (const auto& t : afterTags) {
                        if (SceneStore::isUnmaskedMaterialTag(t) && t.materialId < scene.materials().size()) {
                            afterBase = t.materialId;
                        }
                    }
                }
            } else {
                if (afterBase == kInvalidU32 && hadNoTags)
                    return {true, "No material assignment to remove", id};
                afterBase = kInvalidU32;
            }
            HistoryEntry history{"Remove Material", {}};
            scene.appendMaterialTagEdit(history, id, afterBase, std::move(afterTags), meshes);
            scene.commitHistory(std::move(history));

            return {true, "Removed material assignment", id};
        });

    bus.registerCommand(Operation::MaterialAssign,
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!meshes && state->effects) {
                if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive", {}, "NOT_FOUND"};
                const std::string& matTok = *CommandBus::getArg<std::string>(args, "material");
                if (matTok.empty()) return {false, "Material UID not found", {}, "NOT_FOUND"};
                const bool useSel = CommandBus::getArg<bool>(args, "selection") ? *CommandBus::getArg<bool>(args, "selection") : false;
                const ValueArgument facesStr{args, "faces"};
                const ValueArgument cellsStr{args, "cells"};
                const std::string* surfaceStr  = CommandBus::getArg<std::string>(args, "surface");
                const ValueArgument surfacesStr{args, "surfaces"};
                const bool hasFaces    = static_cast<bool>(facesStr);
                const bool hasCells    = static_cast<bool>(cellsStr);
                const bool hasSurfaces = ((surfaceStr && !surfaceStr->empty()) || static_cast<bool>(surfacesStr));
                const int modeCount = (useSel ? 1 : 0) + (hasFaces ? 1 : 0) + (hasCells ? 1 : 0) + (hasSurfaces ? 1 : 0);
                if (modeCount > 1) {
                    return {false, "Choose at most one of selection, faces, cells, or surface/surfaces", {}, "INVALID_ARGUMENT"};
                }

                std::vector<u32> reqFaces;
                if (hasFaces) {
                    std::vector<i64> rawFaces;
                    if (!integerList(facesStr.value(), rawFaces) || rawFaces.empty()) {
                        return {false, "faces must be a non-empty array of valid triangle indices", {}, "INVALID_ARGUMENT"};
                    }
                    std::unordered_set<u32> seen;
                    seen.reserve(rawFaces.size());
                    for (i64 fi : rawFaces) {
                        if (fi < 0 || fi > static_cast<i64>(UINT32_MAX)) {
                            return {false, "Faces must address the current mesh", {}, "INVALID_ARGUMENT"};
                        }
                        const u32 ufi = static_cast<u32>(fi);
                        if (seen.insert(ufi).second) reqFaces.push_back(ufi);
                    }
                    std::sort(reqFaces.begin(), reqFaces.end());
                }

                std::vector<material::CellArgItem> parsedCellItems;
                if (hasCells) {
                    const auto& cj = cellsStr.value();
                    if (cj.kind != FrameValue::Kind::Array || cj.arrayVal.empty()) {
                        return {false, "cells must be a non-empty array of cell indices or canonical cell keys", {}, "INVALID_ARGUMENT"};
                    }
                    parsedCellItems.reserve(cj.arrayVal.size());
                    for (const auto& el : cj.arrayVal) {
                        if ((el.kind == FrameValue::Kind::Int || el.kind == FrameValue::Kind::Double) &&
                            std::isfinite(el.asNumber()) && el.asNumber() >= 0.0 &&
                            el.asNumber() <= static_cast<f64>(UINT32_MAX) &&
                            std::trunc(el.asNumber()) == el.asNumber()) {
                            parsedCellItems.push_back({false, static_cast<i64>(el.asNumber()), {}});
                        } else if (el.kind == FrameValue::Kind::String) {
                            parsedCellItems.push_back({true, -1, el.strVal});
                        } else {
                            return {false, "cells elements must be integer cell indices or edge-key strings", {}, "INVALID_ARGUMENT"};
                        }
                    }
                }

                std::vector<std::string> surfNames;
                bool useSurfacesArray = false;
                if (hasSurfaces) {
                    if (surfaceStr && !surfaceStr->empty()) {
                        surfNames.push_back(*surfaceStr);
                    }
                    if (surfacesStr) {
                        const auto& sj = surfacesStr.value();
                        if (sj.kind != FrameValue::Kind::Array || sj.arrayVal.empty()) {
                            return {false, "surfaces must be a non-empty array of named surface strings", {}, "INVALID_ARGUMENT"};
                        }
                        useSurfacesArray = true;
                        for (const auto& el : sj.arrayVal) {
                            if (el.kind != FrameValue::Kind::String || el.strVal.empty()) {
                                return {false, "surfaces elements must be non-empty strings", {}, "INVALID_ARGUMENT"};
                            }
                            if (std::find(surfNames.begin(), surfNames.end(), el.strVal) == surfNames.end()) {
                                surfNames.push_back(el.strVal);
                            }
                        }
                    }
                    if (surfNames.empty()) {
                        return {false, "Provide at least one named surface", {}, "INVALID_ARGUMENT"};
                    }
                }

                const std::string ownerHex = scene.guids()[scene.toDense(id)].toHex();
                auto* fx = state->effects;
                const u32 querySlot = fx->nextRequestSlot();
                auto* queryRep = fx->replyFor(querySlot);
                if (!queryRep) {
                    auto qReq = reply::record({
                        {"phase", "query"},
                        {"id", ownerHex},
                    });
                    if (useSel) reply::field(qReq, "selection", true);
                    if (hasFaces) reply::field(qReq, "needMesh", true);
                    if (hasCells) reply::field(qReq, "needCells", true);
                    if (hasSurfaces) reply::field(qReq, "needSurfaces", true);
                    fx->queueRequest(querySlot, std::move(qReq));
                    return CommandResult::suspendForHostEffects();
                }
                if (!queryRep->ok) return finishHostReply(*queryRep);

                const u32 applySlot = fx->nextRequestSlot();
                if (auto* applyRep = fx->replyFor(applySlot)) {
                    return finishHostReply(*applyRep, id);
                }

                std::vector<HostMaterialRow> hostMats;
                std::vector<material::LookupRow> matLookup;
                if (!parseHostMaterialTable(queryRep->data.findKey("materials"), hostMats, matLookup)) {
                    return {false, "Missing host material table", {}, "INVALID_ARGUMENT"};
                }
                const u32 mid = material::resolveMaterialToken(matLookup, matTok);
                if (mid >= hostMats.size()) {
                    return {false, "Material UID not found", {}, "NOT_FOUND"};
                }
                if (!queryRep->data.getBool("canAssign", false)) {
                    return {false, "A mesh, native generator, group or plugin material owner is required", {}, "UNSUPPORTED"};
                }
                const std::string resolvedUid(hostMats[mid].uidHex);
                std::string resolvedOwnerHex = queryRep->data.getString("ownerId");
                if (resolvedOwnerHex.empty()) resolvedOwnerHex = ownerHex;

                std::vector<u32> resolvedCells;
                std::vector<std::string> resolvedCellKeys;
                if (hasSurfaces) {
                    const auto* nsVal = queryRep->data.findKey("namedSurfaces");
                    std::unordered_set<std::string_view> knownSurfaces;
                    if (nsVal && nsVal->isArray()) {
                        knownSurfaces.reserve(nsVal->arrayVal.size() * 2u + 1u);
                        for (const auto& el : nsVal->arrayVal) {
                            if (el.isString()) {
                                knownSurfaces.insert(el.strVal);
                            } else if (el.isObject()) {
                                if (const auto* nm = el.findKey("name"); nm && nm->isString()) {
                                    knownSurfaces.insert(nm->strVal);
                                }
                            }
                        }
                    }
                    for (const auto& sn : surfNames) {
                        if (!knownSurfaces.contains(sn)) {
                            return {false, "Named surface not found: " + sn, {}, "NOT_FOUND"};
                        }
                    }
                } else if (hasCells) {
                    std::vector<std::string> hostCellKeys;
                    readHostStringArray(queryRep->data.findKey("cellKeys"), hostCellKeys);
                    PatchCellIndex idx(std::move(hostCellKeys));
                    std::string cellErr;
                    const auto st = material::resolveCellsArgument(idx, parsedCellItems, resolvedCells, resolvedCellKeys, cellErr);
                    if (st != material::Status::Ok) {
                        return {false, cellErr, {}, material::statusErrorCode(st)};
                    }
                } else if (hasFaces) {
                    const bool hasMesh = queryRep->data.getBool("hasMesh", false);
                    const auto* tcVal = queryRep->data.findKey("triangleCount");
                    const u32 triCount = tcVal ? readHostU32(*tcVal) : 0u;
                    if (!hasMesh || reqFaces.back() >= triCount) {
                        return {false, "Faces must address the current mesh", {}, "INVALID_ARGUMENT"};
                    }
                }

                auto applyReq = reply::record({
                    {"phase", "apply"},
                    {"id", resolvedOwnerHex},
                    {"uid", resolvedUid},
                });
                if (useSel) {
                    reply::field(applyReq, "mode", "selection");
                } else if (hasFaces) {
                    reply::field(applyReq, "mode", "faces");
                    reply::field(applyReq, "faces", reply::list(reqFaces));
                } else if (hasCells) {
                    reply::field(applyReq, "mode", "cells");
                    reply::field(applyReq, "cells", reply::list(resolvedCells));
                    reply::field(applyReq, "cellKeys", reply::list(resolvedCellKeys));
                } else if (hasSurfaces) {
                    reply::field(applyReq, "mode", "surfaces");
                    if (useSurfacesArray) {
                        reply::field(applyReq, "surfaces", reply::list(surfNames));
                    } else {
                        reply::field(applyReq, "surface", surfNames[0]);
                    }
                } else {
                    reply::field(applyReq, "mode", "object");
                }
                fx->queueRequest(applySlot, std::move(applyReq));
                return CommandResult::suspendForHostEffects();
            }
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            u32 matId = kInvalidU32;
            if (!resolveMaterialToken(scene, *CommandBus::getArg<std::string>(args, "material"), matId) ||
                matId >= scene.materials().size()) {
                return {false, "Material not found"};
            }
            const bool useSel = CommandBus::getArg<bool>(args, "selection") ? *CommandBus::getArg<bool>(args, "selection") : false;
            const ValueArgument facesStr{args, "faces"};
            const ValueArgument cellsStr{args, "cells"};
            const std::string* surfaceStr  = CommandBus::getArg<std::string>(args, "surface");
            const ValueArgument surfacesStr{args, "surfaces"};
            const bool hasFaces    = (static_cast<bool>(facesStr));
            const bool hasCells    = (static_cast<bool>(cellsStr));
            const bool hasSurfaces = ((surfaceStr && !surfaceStr->empty()) || static_cast<bool>(surfacesStr));
            const int modeCount = (useSel ? 1 : 0) + (hasFaces ? 1 : 0) + (hasCells ? 1 : 0) + (hasSurfaces ? 1 : 0);
            if (modeCount > 1) return {false, "Choose at most one of selection, faces, cells, or surface/surfaces"};
            if (meshes && scene.hasReducedPatchMeshes()) (void)scene.ensureFullPatchMeshes(*meshes);
            if (modeCount == 0) {
                scene.setEntityMaterialWithUndo(std::span<const EntityId>(&id, 1), matId);
                return {true, "Assigned material", id};
            }

            const EntityId resolvedTarget = scene.resolveMaterialSurfaceOwner(id);
            const EntityId target = resolvedTarget.isValid() ? resolvedTarget : id;
            const u32 slot = scene.toDense(target);
            const u32 mi = scene.meshIndices()[slot];
            size_t triCount = 0u;
            if (meshes && mi < meshes->size()) {
                triCount = (*meshes)[mi].indices.size() / 3u;
            } else {
                HostMeshMeta meta{};
                if (scene.resolveMeshMeta(mi, meta)) triCount = meta.triCount;
            }
            const PatchCellIndex index((hasCells || useSel) ? scene.patchCellKeysForEntity(target) : std::vector<std::string>{});
            const auto& entityCellKeys = index.keys;

            std::vector<u32> maskFaces;
            std::vector<u32> maskCells;
            std::vector<std::string> maskCellKeys;
            std::string surfSingle;
            std::vector<std::string> surfList;

            if (hasFaces) {
                std::vector<i64> rawFaces;
                if (!integerList(facesStr.value(), rawFaces) || rawFaces.empty()) {
                    return {false, "faces must be a non-empty array of valid triangle indices"};
                }
                std::unordered_set<u32> seen;
                for (i64 fi : rawFaces) {
                    if (fi < 0 || static_cast<size_t>(fi) >= triCount) return {false, "Face index out of range"};
                    const u32 ufi = static_cast<u32>(fi);
                    if (seen.insert(ufi).second) maskFaces.push_back(ufi);
                }
                std::sort(maskFaces.begin(), maskFaces.end());
            } else if (hasCells) {
                const auto& cj = cellsStr.value();
                if (cj.kind != FrameValue::Kind::Array || cj.arrayVal.empty()) {
                    return {false, "cells must be a non-empty array of cell indices or canonical cell keys", {}, "INVALID_ARGUMENT"};
                }
                std::vector<material::CellArgItem> items;
                items.reserve(cj.arrayVal.size());
                for (const auto& el : cj.arrayVal) {
                    if ((el.kind == FrameValue::Kind::Int || el.kind == FrameValue::Kind::Double) &&
                        std::isfinite(el.asNumber()) && el.asNumber() >= 0 && el.asNumber() <= UINT32_MAX &&
                        std::trunc(el.asNumber()) == el.asNumber()) {
                        items.push_back({false, static_cast<i64>(el.asNumber()), {}});
                    } else if (el.kind == FrameValue::Kind::String) {
                        items.push_back({true, -1, el.strVal});
                    } else {
                        return {false, "cells elements must be integer cell indices or edge-key strings", {}, "INVALID_ARGUMENT"};
                    }
                }
                std::string cellErr;
                const auto st = material::resolveCellsArgument(index, items, maskCells, maskCellKeys, cellErr);
                if (st != material::Status::Ok) {
                    return {false, cellErr, {}, material::statusErrorCode(st)};
                }
            } else if (hasSurfaces) {
                const auto* defs = scene.namedSurfaces(target);
                auto hasDef = [&](const std::string& name) -> bool {
                    if (!defs) return false;
                    for (const auto& d : *defs) if (d.name == name) return true;
                    return false;
                };
                if (surfaceStr && !surfaceStr->empty()) {
                    if (!hasDef(*surfaceStr)) return {false, "Named surface not found: " + *surfaceStr};
                    surfSingle = *surfaceStr;
                }
                if (surfacesStr) {
                    const auto& sj = surfacesStr.value();
                    if (sj.kind != FrameValue::Kind::Array || sj.arrayVal.empty()) {
                        return {false, "surfaces must be a non-empty array of named surface strings"};
                    }
                    for (const auto& el : sj.arrayVal) {
                        if (el.kind != FrameValue::Kind::String || el.strVal.empty()) return {false, "surfaces elements must be non-empty strings"};
                        if (!hasDef(el.strVal)) return {false, "Named surface not found: " + el.strVal};
                        if (std::find(surfList.begin(), surfList.end(), el.strVal) == surfList.end()) surfList.push_back(el.strVal);
                    }
                    if (surfList.size() == 1u && surfSingle.empty()) {
                        surfSingle = surfList[0];
                        surfList.clear();
                    }
                }
            } else {
                const EntityId sel = scene.selectedEntity();
                const bool selMatches = (sel == target) ||
                    (sel.isValid() && scene.isAlive(sel) && scene.resolveMaterialSurfaceOwner(sel) == target);
                if (!selMatches || state->selectedComponents.empty()) {
                    return {false, "No selected faces or cells on target entity"};
                }
                std::vector<u32> selCellMap;
                if (sel != target) {
                    const std::string prefix = scene.guids()[scene.toDense(sel)].toHex() + "|";
                    for (u32 pi = 0u; pi < static_cast<u32>(entityCellKeys.size()); ++pi) {
                        if (entityCellKeys[pi].starts_with(prefix)) selCellMap.push_back(pi);
                    }
                }
                bool anyCell = false, anyFace = false;
                std::unordered_set<u32> seen;
                for (const auto& ck : state->selectedComponents) {
                    if (ck.rfind("cell:", 0) == 0) {
                        anyCell = true;
                        const std::string numStr = ck.substr(5);
                        char* ep = nullptr;
                        const long ci = std::strtol(numStr.c_str(), &ep, 10);
                        u32 uci = kInvalidU32;
                        if (sel == target) {
                            if (numStr.empty() || !ep || *ep != '\0' || ci < 0 || static_cast<size_t>(ci) >= entityCellKeys.size()) {
                                return {false, "Selected cell index out of range"};
                            }
                            uci = static_cast<u32>(ci);
                        } else {
                            if (numStr.empty() || !ep || *ep != '\0' || ci < 0 || static_cast<size_t>(ci) >= selCellMap.size()) {
                                return {false, "Selected cell index out of range"};
                            }
                            uci = selCellMap[static_cast<size_t>(ci)];
                        }
                        if (seen.insert(uci).second) maskCells.push_back(uci);
                    } else {
                        if (sel != target) return {false, "No valid selected faces or cells"};
                        anyFace = true;
                        char* ep = nullptr;
                        const long fi = std::strtol(ck.c_str(), &ep, 10);
                        if (ck.empty() || !ep || *ep != '\0' || fi < 0 || static_cast<size_t>(fi) >= triCount) {
                            return {false, "Selected face index out of range"};
                        }
                        if (seen.insert(static_cast<u32>(fi)).second) maskFaces.push_back(static_cast<u32>(fi));
                    }
                }
                if (anyCell && anyFace) return {false, "Cannot mix polygon face and spline cell selections"};
                std::sort(maskFaces.begin(), maskFaces.end());
                std::sort(maskCells.begin(), maskCells.end());
                for (u32 uci : maskCells) {
                    if (!entityCellKeys[uci].empty()) maskCellKeys.push_back(entityCellKeys[uci]);
                }
                if (maskFaces.empty() && maskCells.empty()) return {false, "No valid selected faces or cells"};
            }

            MaterialFaceTag newTag{};
            newTag.materialId   = matId;
            newTag.faceIndices  = std::move(maskFaces);
            newTag.cellIndices  = std::move(maskCells);
            newTag.cellKeys     = std::move(maskCellKeys);
            newTag.surfaceName  = std::move(surfSingle);
            newTag.surfaceNames = std::move(surfList);
            if (!scene.assignMaskedMaterialWithUndo(target, std::move(newTag), meshes))
                return {false, "Invalid material mask or stale patch selection"};

            return {true, "Assigned masked material", target};
        });

    bus.registerCommand(Operation::MaterialSurfaces,
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) {
                return {false, "Entity not alive", {}, (!meshes && state->effects) ? "NOT_FOUND" : nullptr};
            }
            const std::string action = CommandBus::getArg<std::string>(args, "action") ? *CommandBus::getArg<std::string>(args, "action") : "list";
            if (action != "list" && action != "set" && action != "delete" && action != "validate") {
                return {false, "action must be list, set, delete or validate", {}, "INVALID_ARGUMENT"};
            }
            const u32 sl = scene.toDense(id);
            const std::string hashHex = scene.guids()[sl].toHex();
            const std::string* nameP = CommandBus::getArg<std::string>(args, "name");
            const bool useSel = CommandBus::getArg<bool>(args, "selection") ? *CommandBus::getArg<bool>(args, "selection") : false;
            const ValueArgument cellsStr{args, "cells"};
            std::vector<material::CellArgItem> parsedCellItems;
            if (action == "set" || action == "delete") {
                std::string nameErr;
                if (!nameP || !material::validateNamedSurfaceName(*nameP, nameErr)) {
                    return {false, nameErr.empty() ? ("name is required for action '" + action + "'") : nameErr, {}, "INVALID_ARGUMENT"};
                }
                if (action == "set") {
                    if (cellsStr) {
                        const auto& cj = cellsStr.value();
                        if (cj.kind != FrameValue::Kind::Array || cj.arrayVal.empty()) {
                            return {false, "cells must be a non-empty array of cell indices or cell keys", {}, "INVALID_ARGUMENT"};
                        }
                        parsedCellItems.reserve(cj.arrayVal.size());
                        for (const auto& el : cj.arrayVal) {
                            if ((el.kind == FrameValue::Kind::Int || el.kind == FrameValue::Kind::Double) &&
                                std::isfinite(el.asNumber()) && el.asNumber() >= 0 && el.asNumber() <= UINT32_MAX &&
                                std::trunc(el.asNumber()) == el.asNumber()) {
                                parsedCellItems.push_back({false, static_cast<i64>(el.asNumber()), {}});
                            } else if (el.kind == FrameValue::Kind::String) {
                                parsedCellItems.push_back({true, -1, el.strVal});
                            } else {
                                return {false, "cells elements must be integer indices or edge-key strings", {}, "INVALID_ARGUMENT"};
                            }
                        }
                    } else if (!useSel) {
                        return {false, "Specify cells or selection:true when defining a named surface", {}, "INVALID_ARGUMENT"};
                    }
                }
            }

            if (!meshes && state->effects) {
                auto* fx = state->effects;
                const u32 querySlot = fx->nextRequestSlot();
                auto* queryRep = fx->replyFor(querySlot);
                if (!queryRep) {
                    auto req = reply::record({
                        {"phase", "query"},
                        {"id", hashHex},
                        {"action", action},
                    });
                    if (action == "set" && !cellsStr && useSel) {
                        reply::field(req, "selection", true);
                    }
                    fx->queueRequest(querySlot, std::move(req));
                    return CommandResult::suspendForHostEffects();
                }
                if (!queryRep->ok) return finishHostReply(*queryRep);
                if (action == "validate") {
                    auto report = diagnoseSingleHostMaterialOwner(hashHex, scene.names()[sl], queryRep->data);
                    return materialReport(std::move(report.warnings), hashHex);
                }

                struct Span { u32 first = 0, count = 0; };
                auto parseSpans = [](const FrameValue* rv, size_t n) -> std::vector<Span> {
                    std::vector<Span> spans(n);
                    if (rv && rv->isArray()) {
                        for (size_t i = 0; i < n && i < rv->arrayVal.size(); ++i) {
                            const auto& pair = rv->arrayVal[i];
                            if (pair.isArray() && pair.arrayVal.size() >= 2u) {
                                spans[i].first = readHostU32(pair.arrayVal[0]);
                                spans[i].count = readHostU32(pair.arrayVal[1]);
                            }
                        }
                    }
                    return spans;
                };
                auto emitHostList = [&](std::vector<std::string> keys, std::vector<Span> spans,
                                        const std::vector<NamedSurfaceDef>& defs) -> CommandResult {
                    PatchCellIndex idx(std::move(keys));
                    std::vector<std::vector<std::string_view>> surfKeyViews(defs.size());
                    std::vector<material::NamedSurfaceSpec> surfSpecs;
                    surfSpecs.reserve(defs.size());
                    for (size_t i = 0; i < defs.size(); ++i) {
                        surfKeyViews[i].reserve(defs[i].cellKeys.size());
                        for (const auto& k : defs[i].cellKeys) surfKeyViews[i].emplace_back(k);
                        surfSpecs.push_back({defs[i].name, defs[i].cellIndices, surfKeyViews[i]});
                    }
                    auto surfaces = reply::array(defs.size());
                    for (const auto& d : defs) {
                        material::ResolvedTagCells resolved;
                        material::resolveTagCells(idx, surfSpecs, d.name, {}, {}, {}, resolved);
                        reply::item(surfaces, reply::record({
                            {"name", d.name},
                            {"cells", reply::list(d.cellIndices)},
                            {"cellKeys", reply::list(d.cellKeys)},
                            {"resolvedCount", resolved.cellIndices.size()},
                            {"unresolvedKeys", reply::list(resolved.missingKeys)},
                            {"valid", resolved.missingKeys.empty() && resolved.outOfRangeCells.empty()}
                        }));
                    }
                    auto result = CommandResult::fields({
                        {"id", hashHex},
                        {"cellCount", idx.keys.size()},
                        {"cells", reply::array()},
                        {"surfaces", std::move(surfaces)}
                    });
                    const size_t count = spans.size();
                    result.value->view("cells", count, [keysOut = std::move(idx.keys), spansOut = std::move(spans)](size_t i, auto& row) {
                        row = reply::record({
                            {"index", i},
                            {"key", keysOut[i]},
                            {"triStart", spansOut[i].first},
                            {"triCount", spansOut[i].count}
                        });
                    });
                    return result;
                };

                std::vector<std::string> hostCellKeys;
                readHostStringArray(queryRep->data.findKey("cellKeys"), hostCellKeys);
                std::vector<Span> hostSpans = parseSpans(queryRep->data.findKey("ranges"), hostCellKeys.size());
                std::vector<NamedSurfaceDef> hostSurfaces;
                readHostNamedSurfaces(queryRep->data.findKey("namedSurfaces"), hostSurfaces);

                if (action == "list") {
                    return emitHostList(std::move(hostCellKeys), std::move(hostSpans), hostSurfaces);
                }

                NamedSurfaceDef setDef{};
                if (action == "delete") {
                    const size_t prevSz = hostSurfaces.size();
                    std::erase_if(hostSurfaces, [&](const NamedSurfaceDef& d) { return d.name == *nameP; });
                    if (hostSurfaces.size() == prevSz) {
                        return {false, "Named surface not found: " + *nameP, {}, "NOT_FOUND"};
                    }
                } else {
                    setDef.name = *nameP;
                    if (cellsStr) {
                        PatchCellIndex idx(hostCellKeys);
                        std::string cellErr;
                        const auto st = material::resolveCellsArgument(idx, parsedCellItems, setDef.cellIndices, setDef.cellKeys, cellErr);
                        if (st != material::Status::Ok) {
                            return {false, cellErr, {}, material::statusErrorCode(st)};
                        }
                    } else {
                        if (!queryRep->data.getBool("hasEditableCells", false) || hostCellKeys.empty()) {
                            return {false, "Target object has no editable Spline Patch cells", {}, "UNSUPPORTED"};
                        }
                        std::vector<u32> rawSel;
                        readHostU32Array(queryRep->data.findKey("selectedPatchCells"), rawSel);
                        std::unordered_set<u32> seen;
                        for (u32 ci : rawSel) {
                            if (ci < hostCellKeys.size() && seen.insert(ci).second) {
                                setDef.cellIndices.push_back(ci);
                            }
                        }
                        if (setDef.cellIndices.empty()) {
                            return {false, "No valid patch cells selected", {}, "INVALID_ARGUMENT"};
                        }
                        std::sort(setDef.cellIndices.begin(), setDef.cellIndices.end());
                        for (u32 ci : setDef.cellIndices) {
                            if (!hostCellKeys[ci].empty()) setDef.cellKeys.push_back(hostCellKeys[ci]);
                        }
                    }
                    bool replaced = false;
                    for (auto& existing : hostSurfaces) {
                        if (existing.name == setDef.name) {
                            existing = setDef;
                            replaced = true;
                            break;
                        }
                    }
                    if (!replaced) hostSurfaces.push_back(setDef);
                }

                const u32 applySlot = fx->nextRequestSlot();
                if (auto* applyRep = fx->replyFor(applySlot)) {
                    if (!applyRep->ok) return finishHostReply(*applyRep);
                    if (applyRep->data.isObject() && applyRep->data.findKey("namedSurfaces")) {
                        std::vector<std::string> postKeys;
                        readHostStringArray(applyRep->data.findKey("cellKeys"), postKeys);
                        std::vector<Span> postSpans = parseSpans(applyRep->data.findKey("ranges"), postKeys.size());
                        std::vector<NamedSurfaceDef> postSurfaces;
                        readHostNamedSurfaces(applyRep->data.findKey("namedSurfaces"), postSurfaces);
                        return emitHostList(std::move(postKeys), std::move(postSpans), postSurfaces);
                    }
                    return emitHostList(std::move(hostCellKeys), std::move(hostSpans), hostSurfaces);
                }

                if (action == "delete") {
                    fx->queueRequest(applySlot, reply::record({
                        {"phase", "apply"},
                        {"id", hashHex},
                        {"action", "delete"},
                        {"name", *nameP},
                    }));
                } else {
                    fx->queueRequest(applySlot, reply::record({
                        {"phase", "apply"},
                        {"id", hashHex},
                        {"action", "set"},
                        {"name", setDef.name},
                        {"cells", reply::list(setDef.cellIndices)},
                        {"cellKeys", reply::list(setDef.cellKeys)},
                    }));
                }
                return CommandResult::suspendForHostEffects();
            }

            if (meshes && scene.hasReducedPatchMeshes()) (void)scene.ensureFullPatchMeshes(*meshes);
            const EntityId resolvedTarget = (action == "set" && useSel) ? scene.resolveMaterialSurfaceOwner(id) : id;
            const EntityId target = resolvedTarget.isValid() ? resolvedTarget : id;
            const u32 targetSl = scene.toDense(target);
            const std::string targetHex = scene.guids()[targetSl].toHex();

            PatchCellIndex index(scene.patchCellKeysForEntity(target));
            auto& cellKeys = index.keys;
            const u32 mi = scene.meshIndices()[targetSl];
            const CanonicalMesh* cm = (meshes && mi < meshes->size()) ? &(*meshes)[mi] : nullptr;

            auto emitList = [&](const std::vector<u32>* hostSpanPairs = nullptr) {
                struct Span { u32 first = 0, count = 0; };
                std::vector<Span> spans(cellKeys.size());
                if (cm) {
                    for (u32 ti = 0; ti < cm->triCellIds.size(); ++ti) {
                        const u32 ci = cm->triCellIds[ti];
                        if (ci < spans.size() && !spans[ci].count++) spans[ci].first = ti;
                    }
                } else if (hostSpanPairs) {
                    for (size_t i = 0; i < spans.size() && i * 2u + 1u < hostSpanPairs->size(); ++i) {
                        spans[i].first = (*hostSpanPairs)[i * 2u + 0u];
                        spans[i].count = (*hostSpanPairs)[i * 2u + 1u];
                    }
                }
                auto surfaces = reply::array();
                if (const auto* defs = scene.namedSurfaces(target)) {
                    for (const auto& d : *defs) {
                        std::vector<std::string> unres;
                        std::vector<u32> resolved, bad;
                        MaterialFaceTag tag;
                        tag.surfaceName = d.name;
                        scene.resolveMaterialTagCells(target, tag, resolved, nullptr, &unres, &bad, &index);
                        reply::item(surfaces, reply::record({{"name", d.name}, {"cells", reply::list(d.cellIndices)},
                            {"cellKeys", reply::list(d.cellKeys)}, {"resolvedCount", resolved.size()},
                            {"unresolvedKeys", reply::list(unres)}, {"valid", unres.empty() && bad.empty()}}));
                    }
                }
                auto result = CommandResult::fields({{"id", targetHex}, {"cellCount", cellKeys.size()},
                    {"cells", reply::array()}, {"surfaces", std::move(surfaces)}});
                const size_t count = spans.size();
                result.value->view("cells", count, [keys = std::move(cellKeys), spans = std::move(spans)](size_t i, auto& row) {
                    row = reply::record({{"index", i}, {"key", keys[i]}, {"triStart", spans[i].first}, {"triCount", spans[i].count}});
                });
                return result;
            };

            if (action == "list") {

                return emitList();
            }
            if (action == "validate") return materialReport(scene.validateMaterials(meshes, target), targetHex);

            std::vector<NamedSurfaceDef> before;
            if (const auto* cur = scene.namedSurfaces(target)) before = *cur;
            std::vector<NamedSurfaceDef> after = before;

            if (action == "delete") {
                const size_t prevSz = after.size();
                std::erase_if(after, [&](const NamedSurfaceDef& d) { return d.name == *nameP; });
                if (after.size() == prevSz) return {false, "Named surface not found: " + *nameP, {}, "NOT_FOUND"};
            } else {
                // action == "set"
                NamedSurfaceDef def{};
                def.name = *nameP;
                if (cellsStr) {
                    std::string cellErr;
                    const auto st = material::resolveCellsArgument(index, parsedCellItems, def.cellIndices, def.cellKeys, cellErr);
                    if (st != material::Status::Ok) {
                        return {false, cellErr, {}, material::statusErrorCode(st)};
                    }
                } else if (useSel) {
                    const EntityId sel = scene.selectedEntity();
                    const bool selMatches = (sel == target) ||
                        (sel.isValid() && scene.isAlive(sel) && scene.resolveMaterialSurfaceOwner(sel) == target);
                    if (!selMatches || state->selectedComponents.empty()) return {false, "No selected cells on target entity"};
                    std::vector<u32> selCellMap;
                    if (sel != target) {
                        const std::string prefix = scene.guids()[scene.toDense(sel)].toHex() + "|";
                        for (u32 pi = 0u; pi < static_cast<u32>(cellKeys.size()); ++pi) {
                            if (cellKeys[pi].starts_with(prefix)) selCellMap.push_back(pi);
                        }
                    }
                    std::unordered_set<u32> seen;
                    for (const auto& ck : state->selectedComponents) {
                        const auto pt = comp_sel::parseSplineToken(ck, comp_sel::Mode::Polygon);
                        if (pt.kind != comp_sel::SplineTokenKind::Cell) continue;
                        u32 resolvedCi = kInvalidU32;
                        if (sel == target) {
                            if (pt.cellIdx < cellKeys.size()) resolvedCi = pt.cellIdx;
                        } else if (pt.cellIdx < selCellMap.size()) {
                            resolvedCi = selCellMap[pt.cellIdx];
                        }
                        if (resolvedCi != kInvalidU32 && seen.insert(resolvedCi).second) {
                            def.cellIndices.push_back(resolvedCi);
                        }
                    }
                    if (def.cellIndices.empty()) return {false, "No valid patch cells selected"};
                    std::sort(def.cellIndices.begin(), def.cellIndices.end());
                    for (u32 ci : def.cellIndices) {
                        if (!cellKeys[ci].empty()) def.cellKeys.push_back(cellKeys[ci]);
                    }
                } else {
                    return {false, "Specify cells or selection:true when defining a named surface"};
                }
                bool replaced = false;
                for (auto& existing : after) {
                    if (existing.name == def.name) { existing = std::move(def); replaced = true; break; }
                }
                if (!replaced) after.push_back(std::move(def));
            }

            const Guid128 ownerGuid = scene.guids()[targetSl];
            const u32 origMi = scene.meshIndices()[targetSl];
            u32 targetMi = origMi;
            const bool didCow = (meshes && origMi < meshes->size() && isMeshSlotShared(scene, target, origMi));
            if (didCow) {
                targetMi = static_cast<u32>(meshes->size());
                meshes->push_back((*meshes)[origMi]);
            }
            // Preserve direct multi-material mesh palettes when no materialTags_ exist (C-130 / C63-01).
            FaceMaterialSlots beforeTriMats;
            std::vector<Guid128> beforePalGuids;
            std::vector<u32> beforePalFallback;
            if (meshes && origMi < meshes->size()) {
                const auto& origCm = (*meshes)[origMi];
                beforeTriMats = origCm.triMaterialIds;
                beforePalFallback = origCm.materialPalette;
                beforePalGuids.reserve(origCm.materialPalette.size());
                for (u32 pm : origCm.materialPalette) {
                    beforePalGuids.push_back(pm < scene.materials().size() ? scene.materials()[pm].uid : Guid128{});
                }
            }
            auto applySurfs = [meshes, state, ownerGuid, origMi, targetMi, didCow,
                               beforeTriMats = std::move(beforeTriMats),
                               beforePalGuids = std::move(beforePalGuids),
                               beforePalFallback = std::move(beforePalFallback)](
                SceneStore& self, const std::vector<NamedSurfaceDef>& s, bool isUndoStep) {
                const EntityId eid = self.findByGuid(ownerGuid);
                if (!eid.isValid() || !self.isAlive(eid)) return;
                self.setNamedSurfaces(eid, s);
                auto* liveMeshes = self.canonicalMeshesMut() ? self.canonicalMeshesMut() : meshes;
                if (liveMeshes) {
                    const u32 desiredMi = isUndoStep ? origMi : targetMi;
                    if (didCow && desiredMi < liveMeshes->size()) {
                        self.setMeshIndex(eid, desiredMi, (*liveMeshes)[desiredMi].sphere);
                    }
                    if (!(didCow && isUndoStep)) {
                        const u32 mIdx = self.meshIndices()[self.toDense(eid)];
                        if (mIdx < liveMeshes->size()) {
                            auto& m = (*liveMeshes)[mIdx];
                            const auto* tags = self.materialTags(eid);
                            if (tags && !tags->empty()) {
                                m.triMaterialIds.clear();
                                m.materialPalette.clear();
                                self.applyMaterialTagsToMesh(eid, m);
                            } else if (!beforeTriMats.empty() && !beforePalGuids.empty()) {
                                m.triMaterialIds = beforeTriMats;
                                m.materialPalette.resize(beforePalGuids.size());
                                for (size_t pi = 0; pi < beforePalGuids.size(); ++pi) {
                                    const u32 resolved = beforePalGuids[pi].isValid()
                                        ? self.findMaterialByGuid(beforePalGuids[pi]) : kInvalidU32;
                                    m.materialPalette[pi] = (resolved != kInvalidU32)
                                        ? resolved
                                        : (pi < beforePalFallback.size() && beforePalFallback[pi] < self.materials().size()
                                               ? beforePalFallback[pi] : 0u);
                                }
                            }
                        }
                    }
                }
                self.markMeshPaletteDirty();
            };
            applySurfs(scene, after, false);
            HistoryCustomOp op{};
            op.approxBytes = 256u * (before.size() + after.size() + 1u);
            if (meshes && origMi < meshes->size()) op.meshLeases.push_back(origMi);
            if (didCow && targetMi != origMi) op.meshLeases.push_back(targetMi);
            op.sceneUndoFn = [applySurfs, b = std::move(before)](SceneStore& self) { applySurfs(self, b, true); };
            op.sceneRedoFn = [applySurfs, a = std::move(after)](SceneStore& self) { applySurfs(self, a, false); };
            scene.commitHistory(HistoryEntry{"Edit Named Surfaces", {std::move(op)}});
            return emitList();
        });

    bus.registerCommand(Operation::DiagnosticsMaterials,
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            EntityId filter = EntityId::invalid();
            if (const auto* idp = CommandBus::getArg<EntityId>(args, "id"); idp && idp->isValid()) {
                if (!scene.isAlive(*idp)) {
                    return {false, "Entity not alive", {}, (!meshes && state->effects) ? "NOT_FOUND" : nullptr};
                }
                filter = *idp;
            }
            if (!meshes && state->effects) {
                auto* fx = state->effects;
                const u32 slot = fx->nextRequestSlot();
                auto* rep = fx->replyFor(slot);
                if (!rep) {
                    auto req = reply::record({{"phase", "query"}});
                    if (filter.isValid()) {
                        reply::field(req, "id", scene.guids()[scene.toDense(filter)].toHex());
                    }
                    fx->queueRequest(slot, std::move(req));
                    return CommandResult::suspendForHostEffects();
                }
                if (!rep->ok) return finishHostReply(*rep);
                const auto* objectsVal = rep->data.findKey("objects");
                if (!objectsVal || !objectsVal->isArray()) {
                    return {false, "Missing host material diagnostic objects", {}, "INVALID_ARGUMENT"};
                }
                auto report = diagnoseHostMaterialObjects(*objectsVal);
                return materialReport(std::move(report.warnings), {},
                                      report.checkedObjects, report.checkedTags, report.checkedSurfaces);
            }
            size_t checkedObjects = 0, checkedTags = 0, checkedSurfaces = 0;
            for (u32 i = 0; i < scene.count(); ++i) {
                const EntityId eid = scene.entityIds()[i];
                if (filter.isValid() && eid != filter) continue;
                ++checkedObjects;
                if (const auto* tags = scene.materialTags(eid)) checkedTags += static_cast<u32>(tags->size());
                if (const auto* ns = scene.namedSurfaces(eid)) checkedSurfaces += static_cast<u32>(ns->size());
            }
            return materialReport(scene.validateMaterials(meshes, filter), {}, checkedObjects, checkedTags, checkedSurfaces);
        });

    bus.registerCommand(Operation::MaterialTexture,
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const std::string& matTok = *CommandBus::getArg<std::string>(args, "material");
            const std::string& name = *CommandBus::getArg<std::string>(args, "slot");
            const auto* asset = CommandBus::getArg<std::string>(args, "asset");
            const auto* url = CommandBus::getArg<std::string>(args, "url");
            const auto* b64 = CommandBus::getArg<std::string>(args, "base64");
            const auto* channel = CommandBus::getArg<std::string>(args, "channel");
            const auto* rem = CommandBus::getArg<bool>(args, "remove");
            const auto* pack = CommandBus::getArg<bool>(args, "packed");
            if (!meshes && state->effects) {
                if (matTok.empty()) return {false, "Material UID not found", {}, "NOT_FOUND"};
                u32 slot = kInvalidU32;
                bool numeric = false;
                if (!material::parseTextureSlot(name, slot, numeric) || slot == kMapMetalRough) {
                    return {false, "Unsupported texture slot: " + name, {}, "INVALID_ARGUMENT"};
                }
                u32 chIdx = kInvalidU32;
                if (channel && !material::parseTextureChannel(*channel, chIdx)) {
                    return {false, "Unsupported texture channel", {}, "INVALID_ARGUMENT"};
                }
                const bool remove = rem && *rem;
                const bool packed = pack && *pack;
                const u32 sources = static_cast<u32>(!!asset) + static_cast<u32>(!!url) + static_cast<u32>(!!b64);

                auto* fx = state->effects;
                const u32 querySlot = fx->nextRequestSlot();
                auto* queryRep = fx->replyFor(querySlot);
                if (!queryRep) {
                    auto qReq = reply::record({{"phase", "query"}});
                    if (asset) reply::field(qReq, "asset", *asset);
                    if (slot == kMapAo && !remove) reply::field(qReq, "needUv", true);
                    fx->queueRequest(querySlot, std::move(qReq));
                    return CommandResult::suspendForHostEffects();
                }
                if (!queryRep->ok) return finishHostReply(*queryRep);

                const u32 applySlot = fx->nextRequestSlot();
                if (auto* applyRep = fx->replyFor(applySlot)) {
                    if (!applyRep->ok) return finishHostReply(*applyRep);
                    const std::string outMat = applyRep->data.getString("material");
                    const auto* outAssetsVal = applyRep->data.findKey("assets");
                    if (outMat.empty() || !outAssetsVal || !outAssetsVal->isArray() ||
                        outAssetsVal->arrayVal.size() != kMapSlotCount) {
                        return {false, "Invalid host material texture reply", {}, "INVALID_ARGUMENT"};
                    }
                    auto outAssets = reply::array(kMapSlotCount);
                    for (const auto& el : outAssetsVal->arrayVal) {
                        if (el.isString()) reply::item(outAssets, el.strVal);
                        else reply::item(outAssets, nullptr);
                    }
                    return CommandResult::fields({
                        {"material", outMat},
                        {"slot", name},
                        {"assets", std::move(outAssets)},
                    });
                }

                std::vector<HostMaterialRow> hostMats;
                std::vector<material::LookupRow> matLookup;
                if (!parseHostMaterialTable(queryRep->data.findKey("materials"), hostMats, matLookup)) {
                    return {false, "Missing host material table", {}, "INVALID_ARGUMENT"};
                }
                const u32 mid = material::resolveMaterialToken(matLookup, matTok);
                if (mid >= hostMats.size()) {
                    return {false, "Material UID not found", {}, "NOT_FOUND"};
                }

                material::TextureEditRequest treq{};
                treq.slot        = slot;
                treq.numeric     = false;
                treq.isDefault   = false;
                treq.remove      = remove;
                treq.packed      = packed;
                treq.hasChannel  = (channel != nullptr);
                treq.channel     = chIdx;
                treq.sourceCount = sources;
                treq.hasUv       = hostMats[mid].hasUv;
                {
                    MaterialRecord dryRun{};
                    bool dummyChanged = false, dummyInitBump = false;
                    std::string texErr;
                    const auto st = material::planAndApplyTextureEdit(dryRun, treq, dummyChanged, dummyInitBump, texErr);
                    if (st != material::Status::Ok) {
                        return {false, texErr, {}, material::statusErrorCode(st)};
                    }
                }

                std::vector<u8> decodedBytes;
                if (!remove) {
                    if (asset) {
                        if (!queryRep->data.getBool("assetExists", false)) {
                            return {false, "Texture asset UID not found", {}, "NOT_FOUND"};
                        }
                    } else if (url) {
                        if (url->empty()) return {false, "Empty texture URL", {}, "INVALID_ARGUMENT"};
                    } else if (b64) {
                        if (!decodeBase64Any(*b64, decodedBytes) || decodedBytes.empty()) {
                            return {false, "Invalid base64", {}, "INVALID_ARGUMENT"};
                        }
                    }
                }

                auto applyReq = reply::record({
                    {"phase", "apply"},
                    {"uid", std::string(hostMats[mid].uidHex)},
                    {"slot", name},
                    {"slotIndex", slot},
                    {"remove", remove},
                    {"packed", packed},
                });
                if (channel) reply::field(applyReq, "channel", chIdx);
                if (asset) reply::field(applyReq, "asset", *asset);
                if (url) reply::field(applyReq, "url", *url);
                if (const auto* fileName = CommandBus::getArg<std::string>(args, "name"); fileName && !fileName->empty()) {
                    reply::field(applyReq, "name", *fileName);
                }
                if (b64) {
                    reply::field(applyReq, "hasBlob", true);
                    fx->queueRequest(applySlot, std::move(applyReq), std::move(decodedBytes));
                } else {
                    fx->queueRequest(applySlot, std::move(applyReq));
                }
                return CommandResult::suspendForHostEffects();
            }
            u32 mid = kInvalidU32;
            if (!resolveMaterialToken(scene, matTok, mid) || mid >= scene.materials().size())
                return {false, "Material not found", {}, "NOT_FOUND"};
            u32 slot = kInvalidU32;
            bool numeric = false;
            if (!material::parseTextureSlot(name, slot, numeric)) {
                return {false, "Unsupported texture slot: " + name, {}, "INVALID_ARGUMENT"};
            }
            const bool remove = rem && *rem;
            const u32 sources = static_cast<u32>(!!asset) + static_cast<u32>(!!url) + static_cast<u32>(!!b64);
            material::TextureEditRequest treq{};
            treq.slot        = slot;
            treq.numeric     = numeric;
            treq.isDefault   = scene.isDefaultMaterial(mid);
            treq.remove      = remove;
            treq.packed      = pack && *pack;
            treq.hasChannel  = (channel != nullptr);
            treq.sourceCount = sources;
            if (!remove && !sources && !channel && !treq.packed) {
                // Preserve the desktop slot query.
                return CommandResult::fields({{"materialId", mid}, {"slot", toLowerCopy(name)}, {"assetId", scene.materials()[mid].mapAssets[slot]}});
            }
            if (channel && !material::parseTextureChannel(*channel, treq.channel)) {
                return {false, "Unsupported texture channel", {}, "INVALID_ARGUMENT"};
            }
            if (treq.packed || slot == kMapAo) {
                treq.hasUv = scene.materialHasUv(mid, meshes ? std::span<const CanonicalMesh>(*meshes) : std::span<const CanonicalMesh>{});
            }
            {
                MaterialRecord dryRun = scene.materials()[mid];
                bool dummyChanged = false, dummyInitBump = false;
                std::string texErr;
                const auto st = material::planAndApplyTextureEdit(dryRun, treq, dummyChanged, dummyInitBump, texErr);
                if (st != material::Status::Ok) {
                    return {false, texErr, {}, material::statusErrorCode(st)};
                }
            }
            MaterialMapEdit op{};
            op.channel    = treq.hasChannel ? treq.channel : kInvalidU32;
            op.packed     = treq.packed;
            op.uv         = treq.hasUv;
            op.initNormal = !numeric;
            if (remove) {
                scene.clearMaterialMapWithUndo(mid, slot);
            } else {
                u32 aid = kInvalidU32;
                if (asset) {
                    for (u32 i = 0; i < scene.textureAssets().size(); ++i) {
                        if (scene.textureAssets()[i].uid.toHex() == *asset || std::to_string(i) == *asset) { aid = i; break; }
                    }
                    if (aid == kInvalidU32) return {false, "Texture asset not found", {}, "NOT_FOUND"};
                } else {
                    op.load = true;
                    TextureAssetRecord rec;
                    const auto* fileName = CommandBus::getArg<std::string>(args, "name");
                    rec.path = url ? *url : fileName ? *fileName : "embedded.png";
                    if (url && url->empty()) return {false, "Empty texture URL", {}, "INVALID_ARGUMENT"};
                    if (b64 && (!decodeBase64Any(*b64, rec.encodedBytes) || rec.encodedBytes.empty()))
                        return {false, "Invalid base64 texture payload", {}, "INVALID_ARGUMENT"};
                    if (state->viewport.decodeImage) {
                        std::vector<u8> rgba;
                        if (!state->viewport.decodeImage(rec, rgba, rec.width, rec.height))
                            return {false, "Invalid image", {}, "INVALID_ARGUMENT"};
                        op.alpha = slot == kMapColor && MaterialRecord::hasAlpha(rgba);
                    }
                    aid = scene.addTextureAsset(std::move(rec));
                }
                scene.setMaterialMapAssetWithUndo(mid, slot, aid, op);
            }
            const auto& material = scene.materials()[mid];
            auto assets = reply::array(kMapSlotCount);
            for (const u32 id : material.mapAssets) {
                if (id < scene.textureAssets().size()) reply::item(assets, scene.textureAssets()[id].uid.toHex());
                else reply::item(assets, nullptr);
            }
            return CommandResult::fields({{"material", material.uid.toHex()}, {"slot", name}, {"assets", std::move(assets)}});
        });

    auto findPluginTagDecl = [state](std::string_view kind, FrameValue& outMeta) -> bool {
        if (!state || !state->plugins) return false;
        for (const auto& pm : state->plugins->all()) {
            if (!pm.enabled) continue;
            const FrameValue* tags = pm.metadata.findKey("tags");
            if (!tags || tags->kind != FrameValue::Kind::Array) continue;
            for (const auto& t : tags->arrayVal) {
                if (t.kind == FrameValue::Kind::String) {
                    if (t.strVal != kind) continue;
                    FrameValue emptyDecl = FrameValue::makeObject();
                    emptyDecl.set("fields", FrameValue::makeObject());
                    std::string err;
                    if (plugin::validatePluginTagDeclaration(emptyDecl, outMeta, err) == plugin::PluginStatus::Ok) {
                        return true;
                    }
                    continue;
                }
                if (t.kind != FrameValue::Kind::Object) continue;
                const FrameValue* kv = t.findKey("kind");
                if (!kv || kv->kind != FrameValue::Kind::String || kv->strVal != kind) continue;
                std::string err;
                if (plugin::validatePluginTagDeclaration(t, outMeta, err) == plugin::PluginStatus::Ok) {
                    return true;
                }
            }
        }
        return false;
    };

    auto readOpaqueAuthoring = [&scene](EntityId eid, FrameValue& outRoot) -> bool {
        outRoot = FrameValue::makeObject();
        const auto* raw = scene.opaqueObjectParams(eid);
        if (!raw || raw->empty()) return true;
        return hash::decodeFrameValue(*raw, outRoot) && outRoot.kind == FrameValue::Kind::Object;
    };

    auto authoringBucket = [](FrameValue& root) -> FrameValue& {
        if (FrameValue* inner = root.findKeyMut("__frameHashOpaqueAuthoring");
            inner && inner->kind == FrameValue::Kind::Object) {
            return *inner;
        }
        return root;
    };

    auto authoringBucketConst = [](const FrameValue& root) -> const FrameValue& {
        if (const FrameValue* inner = root.findKey("__frameHashOpaqueAuthoring");
            inner && inner->kind == FrameValue::Kind::Object) {
            return *inner;
        }
        return root;
    };

    bus.registerCommand(Operation::TagList,
        [&scene, state](const CommandArgs&) -> CommandResult {
            if (state && state->effects) {
                return suspendForHostEffect(*state);
            }
            u32 morphCnt = 0, physCnt = 0, curvCnt = 0, matCnt = 0;
            for (u32 i = 0; i < scene.count(); ++i) {
                const EntityId eid = scene.entityIds()[i];
                if (scene.morphTag(eid)) ++morphCnt;
                if (scene.physicsTag(eid)) ++physCnt;
                if (const auto* cts = scene.curvatureTags(eid)) curvCnt += static_cast<u32>(cts->size());
                matCnt += static_cast<u32>(scene.collectEntityMaterialChips(eid).size());
            }
            std::vector<std::string> kinds{"morph", "physics", "curvature", "material"};
            if (state && state->plugins) {
                for (const auto& pm : state->plugins->all()) {
                    if (!pm.enabled) continue;
                    for (const auto& tk : pm.tags) {
                        if (std::find(kinds.begin(), kinds.end(), tk) == kinds.end()) kinds.push_back(tk);
                    }
                }
            }
            return CommandResult::fields({{"kinds", reply::list(kinds)},
                {"morph", morphCnt}, {"physics", physCnt}, {"curvature", curvCnt}, {"material", matCnt}});
        });

    bus.registerCommand(Operation::TagRead,
        [&scene, meshes, state, findPluginTagDecl, readOpaqueAuthoring, authoringBucketConst](const CommandArgs& args) -> CommandResult {
            const auto& ids = *CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            const std::string rawK = *CommandBus::getArg<std::string>(args, "kind");
            if (!meshes && state->effects) {
                if (ids.empty()) return {false, "Choose at least one object", {}, "INVALID_ARGUMENT"};
                for (EntityId id : ids) {
                    if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive", {}, "NOT_FOUND"};
                }
                if (!plugin::isValidTagKind(rawK)) {
                    return {false, "Unknown plugin tag", {}, "INVALID_ARGUMENT"};
                }
                auto* fx = state->effects;
                const u32 querySlot = fx->nextRequestSlot();
                auto* queryRep = fx->replyFor(querySlot);
                if (!queryRep) {
                    auto idsArr = reply::array(ids.size());
                    for (EntityId id : ids) reply::item(idsArr, scene.guids()[scene.toDense(id)].toHex());
                    fx->queueRequest(querySlot, reply::record({
                        {"phase", "query"},
                        {"ids", std::move(idsArr)},
                        {"kind", rawK},
                    }));
                    return CommandResult::suspendForHostEffects();
                }
                if (!queryRep->ok) return finishHostReply(*queryRep);

                const FrameValue* decl = queryRep->data.findKey("decl");
                if (!decl || !decl->isObject()) {
                    return {false, "Unknown plugin tag", {}, "INVALID_ARGUMENT"};
                }
                const FrameValue* objs = queryRep->data.findKey("objects");
                if (!objs || !objs->isArray() || objs->arrayVal.size() != ids.size()) {
                    return {false, "Missing host tag objects", {}, "INVALID_ARGUMENT"};
                }
                const FrameValue emptyObj = FrameValue::makeObject();
                auto outObjects = reply::array(ids.size());
                for (size_t i = 0; i < ids.size(); ++i) {
                    const auto& row = objs->arrayVal[i];
                    if (!row.isObject()) {
                        return {false, "Invalid host tag object row", {}, "INVALID_ARGUMENT"};
                    }
                    const std::string fallbackHex = scene.guids()[scene.toDense(ids[i])].toHex();
                    auto outTags = reply::array();
                    if (const auto* tagsVal = row.findKey("tags"); tagsVal && tagsVal->isArray()) {
                        for (const auto& t : tagsVal->arrayVal) {
                            if (!t.isObject()) {
                                return {false, "Invalid plugin tag entry", {}, "INVALID_ARGUMENT"};
                            }
                            const FrameValue* tp = t.findKey("params");
                            if (tp && tp->kind != FrameValue::Kind::Undefined && !tp->isObject()) {
                                return {false, "Invalid plugin tag parameters", {}, "INVALID_ARGUMENT"};
                            }
                            const FrameValue& inParams = (tp && tp->isObject()) ? *tp : emptyObj;
                            FrameValue normParams{};
                            std::string pErr;
                            if (plugin::validatePluginTagParams(*decl, inParams, false, normParams, pErr) !=
                                plugin::PluginStatus::Ok) {
                                return {false, pErr.empty() ? "Invalid plugin tag parameters" : pErr, {}, "INVALID_ARGUMENT"};
                            }
                            auto outTag = reply::object(3);
                            if (const auto* uv = t.findKey("uid")) {
                                if (uv->isString()) reply::field(outTag, "uid", uv->strVal);
                                else if (uv->kind == FrameValue::Kind::Null) reply::field(outTag, "uid", nullptr);
                            }
                            reply::field(outTag, "kind", rawK);
                            reply::field(outTag, "params", std::move(normParams));
                            reply::item(outTags, std::move(outTag));
                        }
                    }
                    auto outRow = reply::object(3);
                    if (const auto* idV = row.findKey("id"); idV && idV->kind != FrameValue::Kind::Undefined) {
                        reply::field(outRow, "id", *idV);
                    } else {
                        reply::field(outRow, "id", fallbackHex);
                    }
                    if (const auto* hashV = row.findKey("hash"); hashV && (hashV->isString() || hashV->kind == FrameValue::Kind::Null)) {
                        reply::field(outRow, "hash", *hashV);
                    } else {
                        reply::field(outRow, "hash", fallbackHex);
                    }
                    reply::field(outRow, "tags", std::move(outTags));
                    reply::item(outObjects, std::move(outRow));
                }
                return CommandResult::fields({{"objects", std::move(outObjects)}}, ids[0]);
            }
            if (ids.empty()) return {false, "ids must not be empty"};
            const std::string k = toLowerCopy(rawK);
            const bool isBuiltin = (k == "morph" || k == "physics" || k == "curvature");
            FrameValue plugDecl{};
            const bool isPlugin = !isBuiltin && findPluginTagDecl(rawK, plugDecl);
            if (!isBuiltin && !isPlugin) {

                return {false, "Unknown tag kind: " + k};
            }
            for (auto id : ids) if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            auto result = CommandResult::fields({{"kind", isPlugin ? rawK : k}, {"items", reply::array()}}, ids[0]);
            if (isPlugin) {
                std::vector<FrameValue> normalizedItems;
                normalizedItems.reserve(ids.size());
                const FrameValue emptyObj = FrameValue::makeObject();
                for (EntityId id : ids) {
                    FrameValue auth{};
                    if (!readOpaqueAuthoring(id, auth)) return {false, "Invalid object authoring state"};
                    const FrameValue& bucket = authoringBucketConst(auth);
                    FrameValue tagsArr = reply::array();
                    if (const FrameValue* tags = bucket.findKey("tags"); tags && tags->kind == FrameValue::Kind::Array) {
                        for (const auto& t : tags->arrayVal) {
                            if (t.kind != FrameValue::Kind::Object) continue;
                            const FrameValue* tk = t.findKey("kind");
                            if (!tk || tk->kind != FrameValue::Kind::String || tk->strVal != rawK) continue;
                            const FrameValue* tp = t.findKey("params");
                            const FrameValue& inParams = (tp && tp->kind == FrameValue::Kind::Object) ? *tp : emptyObj;
                            FrameValue normParams{};
                            std::string pErr;
                            if (plugin::validatePluginTagParams(plugDecl, inParams, false, normParams, pErr) !=
                                plugin::PluginStatus::Ok) {
                                return {false, pErr.empty() ? "Invalid plugin tag parameters" : pErr};
                            }
                            FrameValue copy = t;
                            copy.set("params", std::move(normParams));
                            reply::item(tagsArr, std::move(copy));
                        }
                    }
                    const bool present = !tagsArr.arrayVal.empty();
                    normalizedItems.push_back(reply::record({{"id", id.raw}, {"present", present}, {"tags", std::move(tagsArr)}}));
                }
                result.value->bind(result.value->root, "items", std::move(normalizedItems), [](const FrameValue& row, auto& item) {
                    item = row;
                });
                return result;
            }
            result.value->bind(result.value->root, "items", ids, [&scene, k](EntityId id, auto& item) {
                if (k == "morph") {
                    if (const auto* t = scene.morphTag(id)) {
                        item = reply::record({{"id", id.raw}, {"present", true}, {"enabled", t->enabled}, {"poses", t->poses.size()}});
                        return;
                    }
                } else if (k == "physics") {
                    if (const auto* t = scene.physicsTag(id)) {
                        item = reply::record({{"id", id.raw}, {"present", true}, {"enabled", t->enabled}, {"damping", t->damping}});
                        return;
                    }
                } else if (const auto* t = scene.curvatureTags(id); t && !t->empty()) {
                    item = reply::record({{"id", id.raw}, {"present", true},
                        {"angleDeg", t->front().angleDeg}, {"retopology", t->front().retopology}});
                    return;
                }
                item = reply::record({{"id", id.raw}, {"present", false}});
            });
            return result;
        });

    bus.registerCommand(Operation::TagSet,
        [&scene, meshes, state, findPluginTagDecl, readOpaqueAuthoring, authoringBucket, authoringBucketConst](const CommandArgs& args) -> CommandResult {
            const auto& ids = *CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            const std::string rawK = *CommandBus::getArg<std::string>(args, "kind");
            if (!meshes && state->effects) {
                if (ids.empty()) return {false, "Choose at least one object", {}, "INVALID_ARGUMENT"};
                for (EntityId id : ids) {
                    if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive", {}, "NOT_FOUND"};
                }
                if (!plugin::isValidTagKind(rawK)) {
                    return {false, "Unknown plugin tag", {}, "INVALID_ARGUMENT"};
                }
                const bool en = *CommandBus::getArg<bool>(args, "enabled");
                const ValueArgument pStr{args, "params"};
                const bool hasParams = (pStr && !pStr.emptyText());
                if (hasParams && !pStr.value().isObject()) {
                    return {false, "params must be an object", {}, "INVALID_ARGUMENT"};
                }
                if (!en && hasParams) {
                    return {false, "Removing a tag cannot set parameters", {}, "INVALID_ARGUMENT"};
                }
                const auto* uidArg = CommandBus::getArg<std::string>(args, "uid");
                if (uidArg && !plugin::isValidHex32(*uidArg)) {
                    return {false, "Invalid plugin tag UID", {}, "INVALID_ARGUMENT"};
                }
                const bool addFlag = CommandBus::getArg<bool>(args, "add") ? *CommandBus::getArg<bool>(args, "add") : false;
                if (addFlag && (!en || uidArg != nullptr)) {
                    return {false, "Adding another tag instance requires a multiple-instance tag", {}, "INVALID_ARGUMENT"};
                }
                std::vector<EntityId> uniqueIds;
                uniqueIds.reserve(ids.size());
                for (EntityId id : ids) {
                    if (std::find(uniqueIds.begin(), uniqueIds.end(), id) == uniqueIds.end()) uniqueIds.push_back(id);
                }

                auto* fx = state->effects;
                const u32 querySlot = fx->nextRequestSlot();
                auto* queryRep = fx->replyFor(querySlot);
                if (!queryRep) {
                    auto uniqArr = reply::array(uniqueIds.size());
                    for (EntityId id : uniqueIds) reply::item(uniqArr, scene.guids()[scene.toDense(id)].toHex());
                    fx->queueRequest(querySlot, reply::record({
                        {"phase", "queryAsync"},
                        {"ids", std::move(uniqArr)},
                        {"kind", rawK},
                    }));
                    return CommandResult::suspendForHostEffects();
                }
                if (!queryRep->ok) return finishHostReply(*queryRep);

                const u32 applySlot = fx->nextRequestSlot();
                if (auto* applyRep = fx->replyFor(applySlot)) {
                    return finishHostReply(*applyRep, uniqueIds[0]);
                }

                const FrameValue* decl = queryRep->data.findKey("decl");
                if (!decl || !decl->isObject()) {
                    return {false, "Unknown plugin tag", {}, "INVALID_ARGUMENT"};
                }
                const FrameValue* targetsVal = queryRep->data.findKey("targets");
                if (!targetsVal || !targetsVal->isArray() || targetsVal->arrayVal.size() != uniqueIds.size()) {
                    return {false, "Missing host tag targets", {}, "INVALID_ARGUMENT"};
                }
                std::vector<plugin::ExistingTagSummary> existing;
                for (u32 ti = 0u; ti < static_cast<u32>(uniqueIds.size()); ++ti) {
                    const auto& row = targetsVal->arrayVal[ti];
                    if (!row.isObject()) {
                        return {false, "Invalid host tag target", {}, "INVALID_ARGUMENT"};
                    }
                    const FrameValue* tags = row.findKey("tags");
                    if (!tags || !tags->isArray()) continue;
                    for (const auto& t : tags->arrayVal) {
                        if (!t.isObject()) continue;
                        const FrameValue* tk = t.findKey("kind");
                        const FrameValue* tu = t.findKey("uid");
                        if (!tk || !tk->isString()) continue;
                        plugin::ExistingTagSummary s{};
                        s.targetIndex = ti;
                        s.kind = tk->strVal;
                        if (tu && tu->isString()) s.uid = tu->strVal;
                        s.params = t.findKey("params");
                        existing.push_back(s);
                    }
                }

                plugin::TagSetPlan plan;
                std::string planErr;
                const auto st = plugin::planPluginTagSet(
                    *decl, rawK, static_cast<u32>(uniqueIds.size()), en, addFlag,
                    uidArg ? std::optional<std::string_view>(*uidArg) : std::nullopt,
                    hasParams ? &pStr.value() : nullptr, existing, plan, planErr);
                if (st != plugin::PluginStatus::Ok) {
                    return {false, planErr.empty() ? "Invalid plugin tag parameters" : planErr, {},
                            st == plugin::PluginStatus::TagNotFound ? "NOT_FOUND" : "INVALID_ARGUMENT"};
                }

                auto stepsArr = reply::array();
                bool anyChanged = false;
                for (u32 ti = 0u; ti < static_cast<u32>(uniqueIds.size()); ++ti) {
                    const auto& step = plan.targets[ti];
                    if (step.action == plugin::TagPlanAction::Noop) continue;
                    anyChanged = true;
                    auto row = reply::object(4);
                    reply::field(row, "id", scene.guids()[scene.toDense(uniqueIds[ti])].toHex());
                    if (step.action == plugin::TagPlanAction::Add) {
                        reply::field(row, "action", "add");
                        reply::field(row, "params", plan.params(step));
                    } else if (step.action == plugin::TagPlanAction::Update) {
                        reply::field(row, "action", "update");
                        if (step.matchedTag < existing.size() && !existing[step.matchedTag].uid.empty()) {
                            reply::field(row, "uid", existing[step.matchedTag].uid);
                        }
                        reply::field(row, "params", plan.params(step));
                    } else if (step.action == plugin::TagPlanAction::Remove) {
                        reply::field(row, "action", "remove");
                        if (uidArg) {
                            reply::field(row, "uid", *uidArg);
                        }
                    }
                    reply::item(stepsArr, std::move(row));
                }

                auto origIdsArr = reply::array(ids.size());
                for (EntityId id : ids) reply::item(origIdsArr, scene.guids()[scene.toDense(id)].toHex());
                fx->queueRequest(applySlot, reply::record({
                    {"phase", "apply"},
                    {"ids", std::move(origIdsArr)},
                    {"kind", rawK},
                    {"enabled", en},
                    {"changed", anyChanged},
                    {"steps", std::move(stepsArr)},
                }));
                return CommandResult::suspendForHostEffects();
            }
            if (ids.empty()) return {false, "ids must not be empty"};
            const std::string k = toLowerCopy(rawK);
            const bool isBuiltin = (k == "morph" || k == "physics" || k == "curvature");
            FrameValue plugDecl{};
            const bool isPlugin = !isBuiltin && findPluginTagDecl(rawK, plugDecl);
            if (!isBuiltin && !isPlugin) {

                return {false, "Unknown tag kind: " + k};
            }
            for (EntityId id : ids) {
                if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            }

            const bool en = *CommandBus::getArg<bool>(args, "enabled");
            const ValueArgument pStr{args, "params"};
            const auto& pObj = pStr.value();
            const bool hasParams = (pStr && !pStr.emptyText());
            if (isPlugin) {
                if (hasParams && pObj.kind != FrameValue::Kind::Object) {
                    return {false, "params must be a JSON object"};
                }
                const auto* uidArg = CommandBus::getArg<std::string>(args, "uid");
                const bool addFlag = CommandBus::getArg<bool>(args, "add") ? *CommandBus::getArg<bool>(args, "add") : false;
                std::vector<EntityId> uniqueIds;
                uniqueIds.reserve(ids.size());
                for (EntityId id : ids) {
                    if (std::find(uniqueIds.begin(), uniqueIds.end(), id) == uniqueIds.end()) uniqueIds.push_back(id);
                }
                std::vector<FrameValue> roots(uniqueIds.size());
                std::vector<plugin::ExistingTagSummary> existing;
                for (u32 ti = 0u; ti < uniqueIds.size(); ++ti) {
                    if (!readOpaqueAuthoring(uniqueIds[ti], roots[ti])) {
                        return {false, "Invalid object authoring state"};
                    }
                    const FrameValue& bucket = authoringBucketConst(roots[ti]);
                    if (const FrameValue* tags = bucket.findKey("tags"); tags && tags->kind == FrameValue::Kind::Array) {
                        for (const auto& t : tags->arrayVal) {
                            if (t.kind != FrameValue::Kind::Object) continue;
                            const FrameValue* tk = t.findKey("kind");
                            const FrameValue* tu = t.findKey("uid");
                            if (!tk || tk->kind != FrameValue::Kind::String) continue;
                            plugin::ExistingTagSummary s{};
                            s.targetIndex = ti;
                            s.kind = tk->strVal;
                            if (tu && tu->kind == FrameValue::Kind::String) s.uid = tu->strVal;
                            s.params = t.findKey("params");
                            existing.push_back(s);
                        }
                    }
                }
                plugin::TagSetPlan plan;
                std::string planErr;
                const auto st = plugin::planPluginTagSet(
                    plugDecl, rawK, static_cast<u32>(uniqueIds.size()), en, addFlag,
                    uidArg ? std::optional<std::string_view>(*uidArg) : std::nullopt,
                    hasParams ? &pObj : nullptr, existing, plan, planErr);
                if (st != plugin::PluginStatus::Ok) {
                    return {false, planErr, {}, st == plugin::PluginStatus::TagNotFound ? "NOT_FOUND" : "INVALID_ARGUMENT"};
                }
                bool anyChanged = false;
                for (const auto& p : plan.targets) if (p.action != plugin::TagPlanAction::Noop) { anyChanged = true; break; }
                if (!anyChanged) return {true, "Updated " + rawK + " tag", uniqueIds[0]};

                struct OpaqueSnap { Guid128 guid; std::optional<std::vector<u8>> bytes; };
                std::vector<OpaqueSnap> beforeSnaps, afterSnaps;
                std::vector<std::pair<EntityId, std::vector<u8>>> stagedWrites;
                beforeSnaps.reserve(uniqueIds.size());
                afterSnaps.reserve(uniqueIds.size());
                stagedWrites.reserve(uniqueIds.size());
                for (u32 ti = 0u; ti < uniqueIds.size(); ++ti) {
                    const EntityId eid = uniqueIds[ti];
                    const Guid128 guid = scene.guids()[scene.toDense(eid)];
                    const auto* prev = scene.opaqueObjectParams(eid);
                    beforeSnaps.push_back({guid, prev ? std::optional<std::vector<u8>>(*prev) : std::nullopt});
                    const auto& step = plan.targets[ti];
                    if (step.action != plugin::TagPlanAction::Noop) {
                        FrameValue& auth = authoringBucket(roots[ti]);
                        FrameValue* tags = auth.findKeyMut("tags");
                        if (!tags || tags->kind != FrameValue::Kind::Array) {
                            auth.set("tags", FrameValue::makeArray());
                            tags = auth.findKeyMut("tags");
                        }
                        if (step.action == plugin::TagPlanAction::Add) {
                            FrameValue nt = FrameValue::makeObject();
                            nt.objectVal.emplace_back("kind", FrameValue::makeString(rawK));
                            nt.objectVal.emplace_back("uid", FrameValue::makeString(scene.allocateFreshGuid().toHex()));
                            nt.objectVal.emplace_back("params", plan.params(step));
                            tags->arrayVal.push_back(std::move(nt));
                        } else if (step.action == plugin::TagPlanAction::Update) {
                            const auto& matched = existing[step.matchedTag];
                            for (auto& t : tags->arrayVal) {
                                if (t.kind != FrameValue::Kind::Object) continue;
                                const FrameValue* tk = t.findKey("kind");
                                const FrameValue* tu = t.findKey("uid");
                                if (tk && tk->kind == FrameValue::Kind::String && tk->strVal == rawK &&
                                    (matched.uid.empty() || (tu && tu->kind == FrameValue::Kind::String && tu->strVal == matched.uid))) {
                                    t.set("params", plan.params(step));
                                    break;
                                }
                            }
                        } else if (step.action == plugin::TagPlanAction::Remove) {
                            const bool byUid = uidArg && !uidArg->empty();
                            tags->arrayVal.erase(std::remove_if(tags->arrayVal.begin(), tags->arrayVal.end(), [&](const FrameValue& t) {
                                if (t.kind != FrameValue::Kind::Object) return false;
                                const FrameValue* tk = t.findKey("kind");
                                if (!tk || tk->kind != FrameValue::Kind::String || tk->strVal != rawK) return false;
                                if (!byUid) return true;
                                const FrameValue* tu = t.findKey("uid");
                                return tu && tu->kind == FrameValue::Kind::String && tu->strVal == *uidArg;
                            }), tags->arrayVal.end());
                        }
                        std::vector<u8> encoded;
                        if (!hash::encodeFrameValue(roots[ti], encoded)) return {false, "Failed to encode plugin tag"};
                        afterSnaps.push_back({guid, encoded});
                        stagedWrites.emplace_back(eid, std::move(encoded));
                    } else {
                        afterSnaps.push_back(beforeSnaps.back());
                    }
                }
                for (auto& [eid, encoded] : stagedWrites) {
                    scene.setOpaqueObjectParams(eid, std::move(encoded));
                }
                u64 retainedBytes = 256u;
                for (const auto& s : beforeSnaps) retainedBytes += sizeof(OpaqueSnap) + (s.bytes ? s.bytes->size() : 0u);
                for (const auto& s : afterSnaps)  retainedBytes += sizeof(OpaqueSnap) + (s.bytes ? s.bytes->size() : 0u);
                auto restoreOpaque = [](SceneStore& self, const std::vector<OpaqueSnap>& snaps) {
                    for (const auto& s : snaps) {
                        const EntityId eid = self.findByGuid(s.guid);
                        if (!eid.isValid() || !self.isAlive(eid)) continue;
                        if (s.bytes) self.setOpaqueObjectParams(eid, *s.bytes);
                        else self.setOpaqueObjectParams(eid, {});
                    }
                };
                HistoryEntry he{};
                he.label = "Set " + rawK + " Tag";
                HistoryCustomOp op{};
                op.approxBytes = retainedBytes;
                op.sceneUndoFn = [restoreOpaque, bs = std::move(beforeSnaps)](SceneStore& self) { restoreOpaque(self, bs); };
                op.sceneRedoFn = [restoreOpaque, as = std::move(afterSnaps)](SceneStore& self) { restoreOpaque(self, as); };
                he.ops.push_back(std::move(op));
                scene.commitHistory(std::move(he));
                return {true, "Updated " + rawK + " tag", uniqueIds[0]};
            }
            if (hasParams) {
                if (pObj.kind != FrameValue::Kind::Object) {
                    return {false, "params must be a JSON object"};
                }
                if (k == "physics") {
                    if (const FrameValue* dv = pObj.findKey("damping")) {
                        if (dv->kind != FrameValue::Kind::Double || !std::isfinite(dv->dblVal) || dv->dblVal < 0.0 || dv->dblVal > 1.0) {
                            return {false, "damping must be a finite number in [0, 1]"};
                        }
                    }
                    if (const FrameValue* sv = pObj.findKey("stiffness")) {
                        if (sv->kind != FrameValue::Kind::Double || !std::isfinite(sv->dblVal) || sv->dblVal < 0.0 || sv->dblVal > 1.0) {
                            return {false, "stiffness must be a finite number in [0, 1]"};
                        }
                    }
                    if (const FrameValue* bv = pObj.findKey("bendStiffness")) {
                        if (bv->kind != FrameValue::Kind::Double || !std::isfinite(bv->dblVal) || bv->dblVal < 0.0 || bv->dblVal > 1.0) {
                            return {false, "bendStiffness must be a finite number in [0, 1]"};
                        }
                    }
                    if (const FrameValue* fv = pObj.findKey("followStiffness")) {
                        if (fv->kind != FrameValue::Kind::Double || !std::isfinite(fv->dblVal) || fv->dblVal < 0.0 || fv->dblVal > 1.0) {
                            return {false, "followStiffness must be a finite number in [0, 1]"};
                        }
                    }
                    if (const FrameValue* dm = pObj.findKey("defaultMass")) {
                        if (dm->kind != FrameValue::Kind::Double || !std::isfinite(dm->dblVal) || dm->dblVal < 0.0) {
                            return {false, "defaultMass must be >= 0"};
                        }
                    }
                    if (const FrameValue* iv = pObj.findKey("substeps")) {
                        if (!SplinePhysicsTag::validSubsteps(iv->asNumber(0))) {
                            return {false, "substeps must be a positive uint32"};
                        }
                    }
                    if (const FrameValue* gv = pObj.findKey("gravity")) {
                        if (gv->kind != FrameValue::Kind::Array || gv->arrayVal.size() != 3u) {
                            return {false, "gravity must be a 3-element numeric array"};
                        }
                        for (size_t gi = 0u; gi < 3u; ++gi) {
                            if (gv->arrayVal[gi].kind != FrameValue::Kind::Double || !std::isfinite(gv->arrayVal[gi].dblVal)) {
                                return {false, "gravity elements must be finite numbers"};
                            }
                        }
                    }
                } else if (k == "curvature") {
                    if (const FrameValue* sv = pObj.findKey("smooth")) {
                        if (sv->kind != FrameValue::Kind::Double || !CurvatureTag::validDistance(sv->dblVal, 0.001)) {
                            return {false, "smooth must be non-negative"};
                        }
                    }
                    if (const FrameValue* av = pObj.findKey("angle")) {
                        if (av->kind != FrameValue::Kind::Double || !CurvatureTag::validAngle(av->dblVal)) {
                            return {false, "angle must be greater than zero and at most 180 degrees"};
                        }
                    }
                    if (const FrameValue* dv = pObj.findKey("deviation")) {
                        if (dv->kind != FrameValue::Kind::Double || !CurvatureTag::validDistance(dv->dblVal, 0.001)) {
                            return {false, "deviation must be non-negative"};
                        }
                    }
                    if (const FrameValue* mv = pObj.findKey("mode")) {
                        if (mv->kind != FrameValue::Kind::String) {
                            return {false, "Curvature mode must be 'bend' or 'gaussian'", {}, "INVALID_ARGUMENT"};
                        }
                        const std::string mlo = toLowerCopy(mv->strVal);
                        if (mlo != "bend" && mlo != "gaussian") {
                            return {false, "Unknown curvature mode: " + mv->strVal, {}, "INVALID_ARGUMENT"};
                        }
                    }
                }
            }

            if (k == "morph") {
                for (EntityId id : ids) {
                    const EntityKind ek = scene.kinds()[scene.toDense(id)];
                    if (!scene.resolveSplineSource(id).isValid() &&
                        ek != EntityKind::Mesh && ek != EntityKind::Spline && ek != EntityKind::SplinePatch) {
                        return {false, "Morph tag requires a polygon Mesh, Spline, or SplinePatch", {}, "UNSUPPORTED"};
                    }
                }
            } else if (k == "physics") {
                for (EntityId id : ids) {
                    const EntityKind ek = scene.kinds()[scene.toDense(id)];
                    if (!scene.resolveSplineSource(id).isValid() &&
                        ek != EntityKind::Spline && ek != EntityKind::SplinePatch) {
                        return {false, "Physics tag requires a Spline or SplinePatch", {}, "UNSUPPORTED"};
                    }
                }
            }

            struct TagSnap {
                Guid128 guid{};
                std::optional<MorphTag>                  morph;
                std::optional<SplinePhysicsTag>          physics;
                std::optional<std::vector<CurvatureTag>> curvature;
            };
            auto captureTag = [&](EntityId id) -> TagSnap {
                TagSnap s{};
                s.guid = scene.guids()[scene.toDense(id)];
                if (k == "morph") {
                    if (const auto* mt = scene.morphTag(id)) s.morph = *mt;
                } else if (k == "physics") {
                    if (const auto* pt = scene.physicsTag(id)) s.physics = *pt;
                } else if (k == "curvature") {
                    if (const auto* cts = scene.curvatureTags(id)) s.curvature = *cts;
                }
                return s;
            };
            auto restoreTag = [k](SceneStore& self, const TagSnap& s) {
                const EntityId eid = self.findByGuid(s.guid);
                if (!eid.isValid() || !self.isAlive(eid)) return;
                if (k == "morph") {
                    if (s.morph) self.ensureMorphTag(eid) = *s.morph;
                    else self.removeMorphTag(eid);
                } else if (k == "physics") {
                    if (s.physics) self.ensurePhysicsTag(eid) = *s.physics;
                    else self.removePhysicsTag(eid);
                } else if (k == "curvature") {
                    self.removeCurvatureTag(eid);
                    if (s.curvature) {
                        for (const auto& ct : *s.curvature) self.addCurvatureTag(eid, ct);
                    }
                }
                self.markCadDirty();
            };

            std::vector<TagSnap> beforeSnaps;
            beforeSnaps.reserve(ids.size());
            for (EntityId id : ids) beforeSnaps.push_back(captureTag(id));

            bool anyTagChanged = false;
            for (EntityId id : ids) {
                if (k == "morph") {
                    const bool existed = (scene.morphTag(id) != nullptr);
                    const bool prevEn = existed && scene.morphTag(id)->enabled;
                    if (!existed || prevEn != en) anyTagChanged = true;
                    auto& mt = scene.ensureMorphTag(id);
                    if (!existed) {
                        const EntityId splineSrc = scene.resolveSplineSource(id);
                        if (splineSrc.isValid()) {
                            if (const auto* sd = scene.splineData(splineSrc)) mt.captureSplineRest(sd->cage);
                        } else {
                            const u32 mi = scene.meshIndices()[scene.toDense(id)];
                            if (meshes && mi < meshes->size()) mt.capturePolygonRest((*meshes)[mi]);
                        }
                    }
                    mt.enabled = en;
                } else if (k == "physics") {
                    const bool existed = (scene.physicsTag(id) != nullptr);
                    const SplinePhysicsTag prevCopy = existed ? *scene.physicsTag(id) : SplinePhysicsTag{};
                    auto& pt = scene.ensurePhysicsTag(id);
                    pt.enabled = en;
                    if (hasParams) {
                        if (const FrameValue* dv = pObj.findKey("damping"); dv && dv->kind == FrameValue::Kind::Double && std::isfinite(dv->dblVal)) {
                            pt.damping = std::clamp(dv->dblVal, 0.0, 1.0);
                        }
                        if (const FrameValue* sv = pObj.findKey("stiffness"); sv && sv->kind == FrameValue::Kind::Double && std::isfinite(sv->dblVal)) {
                            pt.stretchStiff = std::clamp(sv->dblVal, 0.0, 1.0);
                        }
                        if (const FrameValue* bv = pObj.findKey("bendStiffness"); bv && bv->kind == FrameValue::Kind::Double && std::isfinite(bv->dblVal)) {
                            pt.bendStiff = std::clamp(bv->dblVal, 0.0, 1.0);
                        }
                        if (const FrameValue* fv = pObj.findKey("followStiffness"); fv && fv->kind == FrameValue::Kind::Double && std::isfinite(fv->dblVal)) {
                            pt.followStiff = std::clamp(fv->dblVal, 0.0, 1.0);
                        }
                        if (const FrameValue* mv = pObj.findKey("defaultMass"); mv && mv->kind == FrameValue::Kind::Double && std::isfinite(mv->dblVal)) {
                            pt.vertexMass = mv->dblVal;
                            if (const auto* data = scene.splineData(scene.resolveSplineSource(id))) pt.syncNamedMasses(data->cage);
                        }
                        if (const FrameValue* iv = pObj.findKey("substeps")) {
                            pt.iterations = static_cast<u32>(iv->asNumber(0));
                        }
                        if (const FrameValue* gv = pObj.findKey("gravity"); gv && gv->kind == FrameValue::Kind::Array && gv->arrayVal.size() == 3u &&
                            gv->arrayVal[0].kind == FrameValue::Kind::Double && gv->arrayVal[1].kind == FrameValue::Kind::Double && gv->arrayVal[2].kind == FrameValue::Kind::Double &&
                            std::isfinite(gv->arrayVal[0].dblVal) && std::isfinite(gv->arrayVal[1].dblVal) && std::isfinite(gv->arrayVal[2].dblVal)) {
                            pt.gravity = Vec3d{gv->arrayVal[0].dblVal, gv->arrayVal[1].dblVal, gv->arrayVal[2].dblVal} * 0.001;
                        }
                    }
                    if (!existed || pt.enabled != prevCopy.enabled || pt.damping != prevCopy.damping ||
                        pt.stretchStiff != prevCopy.stretchStiff || pt.bendStiff != prevCopy.bendStiff ||
                        pt.followStiff != prevCopy.followStiff || pt.vertexMass != prevCopy.vertexMass ||
                        pt.iterations != prevCopy.iterations || pt.gravity.x != prevCopy.gravity.x ||
                        pt.gravity.y != prevCopy.gravity.y || pt.gravity.z != prevCopy.gravity.z ||
                        pt.vertexMasses != prevCopy.vertexMasses) {
                        anyTagChanged = true;
                    }
                } else if (k == "curvature") {
                    const bool existed = (scene.curvatureTags(id) != nullptr && !scene.curvatureTags(id)->empty());
                    const CurvatureTag prevCopy = existed ? scene.curvatureTags(id)->front() : CurvatureTag{};
                    auto& ct = scene.ensureCurvatureTag(id);
                    ct.retopology = en;
                    if (hasParams) {
                        if (const FrameValue* av = pObj.findKey("angle"); av && av->kind == FrameValue::Kind::Double) {
                            ct.angleDeg = av->dblVal;
                        }
                        if (const FrameValue* sv = pObj.findKey("smooth"); sv && sv->kind == FrameValue::Kind::Double) {
                            ct.smooth = sv->dblVal * 0.001;
                        }
                        if (const FrameValue* dv = pObj.findKey("deviation"); dv && dv->kind == FrameValue::Kind::Double) {
                            ct.deviation = dv->dblVal * 0.001;
                        }
                        if (const FrameValue* mv = pObj.findKey("mode"); mv && mv->kind == FrameValue::Kind::String) {
                            ct.mode = (toLowerCopy(mv->strVal) == "gaussian") ? CurvatureMode::Gaussian : CurvatureMode::Bend;
                        }
                    }
                    if (!existed || ct.retopology != prevCopy.retopology || ct.angleDeg != prevCopy.angleDeg ||
                        ct.smooth != prevCopy.smooth || ct.deviation != prevCopy.deviation || ct.mode != prevCopy.mode) {
                        anyTagChanged = true;
                        scene.markCadDirty();
                    }
                }
            }

            if (!anyTagChanged) {
                return {true, "Updated " + k + " tag", ids[0]};
            }


            std::vector<TagSnap> afterSnaps;
            afterSnaps.reserve(ids.size());
            for (EntityId id : ids) afterSnaps.push_back(captureTag(id));

            HistoryEntry he{};
            he.label = "Set " + k + " Tag";
            HistoryCustomOp op{};
            op.approxBytes = 512u * ids.size();
            op.sceneUndoFn = [restoreTag, bs = std::move(beforeSnaps)](SceneStore& self) {
                for (const auto& s : bs) restoreTag(self, s);
            };
            op.sceneRedoFn = [restoreTag, as = std::move(afterSnaps)](SceneStore& self) {
                for (const auto& s : as) restoreTag(self, s);
            };
            he.ops.push_back(std::move(op));
            scene.commitHistory(std::move(he));
            return {true, "Updated " + k + " tag", ids[0]};
        });

    // =========================================================================
    // 6. Morph & Physics (exact Web canonical schemas)
    // =========================================================================
    bus.registerCommand(Operation::MorphEdit,
        [&scene, meshes, state, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!meshes && state->effects) {
                if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive", {}, "NOT_FOUND"};
                const u32 sl = scene.toDense(id);
                const EntityKind ek = scene.kinds()[sl];
                if (ek != EntityKind::Mesh && ek != EntityKind::Spline && ek != EntityKind::SplinePatch) {
                    return {false, "Convert to editable geometry before Morph", {}, "UNSUPPORTED"};
                }
                const std::string& rawAct = *CommandBus::getArg<std::string>(args, "action");
                morph_edit::Action parsedAct = morph_edit::Action::Inspect;
                if (rawAct == "create") parsedAct = morph_edit::Action::Create;
                else if (rawAct == "add") parsedAct = morph_edit::Action::Add;
                else if (rawAct == "capture") parsedAct = morph_edit::Action::Capture;
                else if (rawAct == "mode") parsedAct = morph_edit::Action::Mode;
                else if (rawAct == "set") parsedAct = morph_edit::Action::Set;
                else if (rawAct == "solve") parsedAct = morph_edit::Action::Solve;
                else if (rawAct == "key") parsedAct = morph_edit::Action::Key;
                else if (rawAct == "options") parsedAct = morph_edit::Action::Options;
                else if (rawAct == "inspect") parsedAct = morph_edit::Action::Inspect;
                else if (rawAct == "remove") parsedAct = morph_edit::Action::Remove;
                else return {false, "Unknown morph.edit action: " + rawAct, {}, "INVALID_ARGUMENT"};

                const std::string ownerHex = scene.guids()[sl].toHex();
                auto* fx = state->effects;
                const auto* refFlag = CommandBus::getArg<bool>(args, "reference");
                const bool showReference = refFlag && *refFlag;

                if (parsedAct == morph_edit::Action::Inspect) {
                    const u32 qSlot = fx->nextRequestSlot();
                    if (auto* qRep = fx->replyFor(qSlot)) {
                        return finishHostReply(*qRep, id);
                    }
                    fx->queueRequest(qSlot, reply::record({
                        {"phase", showReference ? "queryAsync" : "query"},
                        {"id", ownerHex},
                        {"action", "inspect"},
                        {"reference", showReference},
                    }));
                    return CommandResult::suspendForHostEffects();
                }

                morph_edit::MorphEditRequest mreq{};
                mreq.action = parsedAct;
                mreq.supportedOwner = true;

                const auto* modeArg = CommandBus::getArg<std::string>(args, "mode");
                if (modeArg) {
                    if (!morph_edit::parseMode(*modeArg, mreq.reqMode)) {
                        return {false, "Unknown Morph mode: " + *modeArg, {}, "INVALID_ARGUMENT"};
                    }
                    mreq.hasMode = true;
                }
                if (parsedAct == morph_edit::Action::Mode && !mreq.hasMode) {
                    return {false, "mode is required", {}, "INVALID_ARGUMENT"};
                }

                if (const auto* nameArg = CommandBus::getArg<std::string>(args, "name")) {
                    mreq.hasName = true;
                    mreq.name = *nameArg;
                }
                if (const auto* poseArg = CommandBus::getArg<std::string>(args, "pose")) {
                    mreq.hasPoseToken = true;
                    mreq.poseToken = *poseArg;
                }
                if (args.contains("min")) {
                    const f64 mn = readDouble(args, "min", std::numeric_limits<f64>::quiet_NaN());
                    if (!std::isfinite(mn)) return {false, "Invalid Morph limits", {}, "INVALID_ARGUMENT"};
                    mreq.hasMin = true;
                    mreq.minVal = mn;
                }
                if (args.contains("max")) {
                    const f64 mx = readDouble(args, "max", std::numeric_limits<f64>::quiet_NaN());
                    if (!std::isfinite(mx)) return {false, "Invalid Morph limits", {}, "INVALID_ARGUMENT"};
                    mreq.hasMax = true;
                    mreq.maxVal = mx;
                }
                if (mreq.hasMin && mreq.hasMax) {
                    std::string limErr;
                    if (morph_edit::validateMorphLimits(mreq.minVal, mreq.maxVal, &limErr) != morph_edit::Status::Ok) {
                        return {false, limErr, {}, "INVALID_ARGUMENT"};
                    }
                } else if (parsedAct == morph_edit::Action::Add && (mreq.hasMin || mreq.hasMax)) {
                    std::string limErr;
                    if (morph_edit::validateMorphLimits(mreq.hasMin ? mreq.minVal : 0.0,
                                                        mreq.hasMax ? mreq.maxVal : 1.0, &limErr) != morph_edit::Status::Ok) {
                        return {false, limErr, {}, "INVALID_ARGUMENT"};
                    }
                }

                const auto* interpArg = CommandBus::getArg<std::string>(args, "interpolation");
                if (interpArg) {
                    if (!morph_edit::parseInterp(*interpArg, mreq.interp)) {
                        return {false, "Unknown Morph interpolation: " + *interpArg, {}, "INVALID_ARGUMENT"};
                    }
                    mreq.hasInterp = true;
                }
                if (const auto* ncArg = CommandBus::getArg<bool>(args, "nativeCurves")) {
                    mreq.hasNativeCurves = true;
                    mreq.nativeCurves = *ncArg;
                }
                if (args.contains("frame")) {
                    const f64 fr = readDouble(args, "frame", std::numeric_limits<f64>::quiet_NaN());
                    if (!std::isfinite(fr) || fr < 0.0 || fr > 100.0 || std::floor(fr) != fr) {
                        return {false, "Invalid Morph frame", {}, "INVALID_ARGUMENT"};
                    }
                    mreq.frame = fr;
                }

                const ValueArgument valsArg{args, "values"};
                if (valsArg && !valsArg.emptyText()) {
                    const auto& obj = valsArg.value();
                    if (!obj.isObject()) {
                        return {false, "Unknown Morph or invalid percentage", {}, "INVALID_ARGUMENT"};
                    }
                    mreq.valueUpdates.reserve(obj.objectVal.size());
                    for (const auto& [pk, pv] : obj.objectVal) {
                        if (!pv.isNumber()) {
                            return {false, "Unknown Morph or invalid percentage", {}, "INVALID_ARGUMENT"};
                        }
                        const f64 v = pv.asNumber(std::numeric_limits<f64>::quiet_NaN());
                        if (!std::isfinite(v)) {
                            return {false, "Unknown Morph or invalid percentage", {}, "INVALID_ARGUMENT"};
                        }
                        mreq.valueUpdates.emplace_back(pk, v);
                    }
                }

                const ValueArgument deltasArg{args, "deltas"};
                const ValueArgument regionsArg{args, "regions"};
                const ValueArgument groupsArg{args, "groups"};
                const bool hasDeltasArg  = (deltasArg && !deltasArg.emptyText());
                const bool hasRegionsArg = (regionsArg && !regionsArg.emptyText());
                const bool hasGroupsArg  = (groupsArg && !groupsArg.emptyText());
                if (hasRegionsArg && hasDeltasArg) {
                    return {false, "Choose region keys or sparse deltas", {}, "INVALID_ARGUMENT"};
                }

                if (hasDeltasArg) {
                    const auto& arr = deltasArg.value();
                    if (!arr.isArray()) return {false, "Invalid sparse delta", {}, "INVALID_ARGUMENT"};
                    mreq.hasDeltas = true;
                    mreq.deltas.reserve(arr.arrayVal.size());
                    for (const auto& row : arr.arrayVal) {
                        Vec3d dv{};
                        if (!row.isArray() || row.arrayVal.size() != 2u || !row.arrayVal[0].isString() ||
                            !readHostVec3d(&row.arrayVal[1], dv)) {
                            return {false, "Invalid sparse delta", {}, "INVALID_ARGUMENT"};
                        }
                        mreq.deltas.push_back({row.arrayVal[0].strVal, dv});
                    }
                }

                if (hasRegionsArg) {
                    const auto& arr = regionsArg.value();
                    if (!arr.isArray()) return {false, "Invalid Morph regions", {}, "INVALID_ARGUMENT"};
                    mreq.hasRegions = true;
                    mreq.regions.reserve(arr.arrayVal.size());
                    for (const auto& rj : arr.arrayVal) {
                        if (!rj.isObject() ||
                            !commandKeys(rj, {"controls", "center", "axis", "angle", "position", "scale", "referenceFrame"})) {
                            return {false, "Invalid Morph region", {}, "INVALID_ARGUMENT"};
                        }
                        const auto* ctrls = rj.findKey("controls");
                        const auto* cen = rj.findKey("center");
                        const auto* ax = rj.findKey("axis");
                        const auto* ang = rj.findKey("angle");
                        morph_edit::RawRegionInput rr{};
                        if (!ctrls || !ctrls->isArray() || !readHostVec3d(cen, rr.centerMm) ||
                            !readHostVec3d(ax, rr.axis) || !ang || !ang->isNumber()) {
                            return {false, "Invalid Morph region", {}, "INVALID_ARGUMENT"};
                        }
                        rr.angleDeg = ang->asNumber(std::numeric_limits<f64>::quiet_NaN());
                        if (!std::isfinite(rr.angleDeg)) {
                            return {false, "Invalid Morph region", {}, "INVALID_ARGUMENT"};
                        }
                        rr.controls.reserve(ctrls->arrayVal.size());
                        for (const auto& cv : ctrls->arrayVal) {
                            if (!cv.isString()) return {false, "Invalid Morph region", {}, "INVALID_ARGUMENT"};
                            rr.controls.push_back(cv.strVal);
                        }
                        if (const auto* pos = rj.findKey("position"); pos && pos->kind != FrameValue::Kind::Undefined) {
                            if (!readHostVec3d(pos, rr.positionMm)) {
                                return {false, "Invalid Morph region", {}, "INVALID_ARGUMENT"};
                            }
                            rr.hasPosition = true;
                        }
                        if (const auto* scl = rj.findKey("scale"); scl && scl->kind != FrameValue::Kind::Undefined) {
                            if (!readHostVec3d(scl, rr.scale)) {
                                return {false, "Invalid Morph region", {}, "INVALID_ARGUMENT"};
                            }
                            rr.hasScale = true;
                        }
                        if (const auto* rf = rj.findKey("referenceFrame"); rf && rf->kind != FrameValue::Kind::Undefined) {
                            if (!rf->isBool()) return {false, "Invalid Morph region", {}, "INVALID_ARGUMENT"};
                            rr.referenceFrame = rf->boolVal;
                        }
                        mreq.regions.push_back(std::move(rr));
                    }
                }

                if (hasGroupsArg) {
                    const auto& arr = groupsArg.value();
                    if (!arr.isArray()) return {false, "Invalid Morph transform group", {}, "INVALID_ARGUMENT"};
                    mreq.hasGroups = true;
                    mreq.groups.reserve(arr.arrayVal.size());
                    for (const auto& gj : arr.arrayVal) {
                        if (!gj.isObject()) return {false, "Invalid Morph transform group", {}, "INVALID_ARGUMENT"};
                        const auto* ctrls = gj.findKey("controls");
                        const auto* axes = gj.findKey("axes");
                        if (!ctrls || !ctrls->isArray() || !axes || !axes->isArray() || axes->arrayVal.size() != 3u) {
                            return {false, "Invalid Morph transform group", {}, "INVALID_ARGUMENT"};
                        }
                        morph_edit::RawGroupInput rg{};
                        rg.controls.reserve(ctrls->arrayVal.size());
                        for (const auto& cv : ctrls->arrayVal) {
                            if (!cv.isString()) return {false, "Invalid Morph transform group", {}, "INVALID_ARGUMENT"};
                            rg.controls.push_back(cv.strVal);
                        }
                        for (size_t a = 0; a < 3u; ++a) {
                            if (!axes->arrayVal[a].isString()) return {false, "Invalid Morph transform group", {}, "INVALID_ARGUMENT"};
                            rg.axes[a] = axes->arrayVal[a].strVal;
                        }
                        if (const auto* cv = gj.findKey("center"); cv && cv->kind != FrameValue::Kind::Undefined) {
                            if (!readHostVec3d(cv, rg.centerMm)) {
                                return {false, "Invalid Morph transform group", {}, "INVALID_ARGUMENT"};
                            }
                            rg.hasCenter = true;
                        }
                        mreq.groups.push_back(std::move(rg));
                    }
                }

                const bool needRef = mreq.hasRegions || mreq.hasDeltas || mreq.hasGroups;
                const bool needSyncTracks = mreq.hasRegions || mreq.hasMin || mreq.hasMax;
                const bool needCurveMeta = !mreq.hasDeltas && parsedAct != morph_edit::Action::Add && needSyncTracks;

                const u32 querySlot = fx->nextRequestSlot();
                auto* queryRep = fx->replyFor(querySlot);
                if (!queryRep) {
                    auto qReq = reply::record({
                        {"phase", needRef ? "queryAsync" : "query"},
                        {"id", ownerHex},
                        {"action", rawAct},
                    });
                    if (needRef) reply::field(qReq, "needReference", true);
                    if (needSyncTracks) reply::field(qReq, "syncTracks", true);
                    if (needCurveMeta) reply::field(qReq, "needCurveMeta", true);
                    fx->queueRequest(querySlot, std::move(qReq));
                    return CommandResult::suspendForHostEffects();
                }
                if (!queryRep->ok) return finishHostReply(*queryRep);

                const u32 applySlot = fx->nextRequestSlot();
                if (auto* applyRep = fx->replyFor(applySlot)) {
                    return finishHostReply(*applyRep, id);
                }

                morph_edit::MorphTagSnapshot snap{};
                snap.exists = queryRep->data.getBool("exists", false);
                snap.isSpline = queryRep->data.getBool("isSpline", false);
                if (const auto* mv = queryRep->data.findKey("mode"); mv && mv->isString()) {
                    u8 parsedMode = 1u;
                    if (morph_edit::parseMode(mv->strVal, parsedMode)) snap.mode = parsedMode;
                }
                snap.activeId = queryRep->data.getString("activeId");
                const bool morphPoseOpen = queryRep->data.getBool("morphPoseOpen", false);

                struct HostPoseMeta {
                    std::string interpolation;
                    bool        nativeCurves = false;
                };
                std::vector<HostPoseMeta> poseMeta;
                if (const auto* posesVal = queryRep->data.findKey("poses"); posesVal && posesVal->isArray()) {
                    snap.poses.reserve(posesVal->arrayVal.size());
                    poseMeta.reserve(posesVal->arrayVal.size());
                    for (const auto& pv : posesVal->arrayVal) {
                        if (!pv.isObject()) continue;
                        morph_edit::MorphPoseSummary ps{};
                        ps.id = pv.getString("id");
                        ps.name = pv.getString("name");
                        ps.minVal = pv.getNumber("min", 0.0);
                        ps.maxVal = pv.getNumber("max", 1.0);
                        ps.weightPct = pv.getNumber("weight", 0.0);
                        if (const auto* kps = pv.findKey("keyPositions"); kps && kps->isArray()) {
                            ps.keyPositions.reserve(kps->arrayVal.size());
                            for (const auto& qv : kps->arrayVal) {
                                ps.keyPositions.push_back(qv.asNumber(std::numeric_limits<f64>::quiet_NaN()));
                            }
                        }
                        if (needCurveMeta) {
                            parseHostCurveMeta(pv.findKey("curveMeta"), ps.curveMeta);
                        }
                        snap.poses.push_back(std::move(ps));
                        poseMeta.push_back({pv.getString("interpolation"), pv.getBool("nativeCurves", false)});
                    }
                }

                morph_math::ReferenceData refData{};
                morph_math::PointMap refPts{};
                bool hasRefPts = false;
                std::vector<std::string> validKeyStorage;
                std::unordered_set<std::string_view> validKeys;
                bool hasValidKeys = false;
                if (needRef && snap.exists) {
                    const auto* refVal = queryRep->data.findKey("reference");
                    if (!refVal || !parseHostMorphReference(*refVal, refData)) {
                        return {false, "Missing host Morph reference geometry", {}, "INVALID_ARGUMENT"};
                    }
                    refPts = morph_math::extractPoints(refData);
                    hasRefPts = true;
                    if (mreq.hasDeltas) {
                        validKeyStorage.reserve(refData.vertices.size() + refData.segments.size() * 2u +
                                                refData.freeHandles.size() * 2u);
                        for (const auto& [vid, _] : refData.vertices) {
                            validKeyStorage.push_back(snap.isSpline ? ("v:" + vid) : vid);
                        }
                        if (snap.isSpline) {
                            for (const auto& seg : refData.segments) {
                                validKeyStorage.push_back("ha:" + seg.id);
                                validKeyStorage.push_back("hb:" + seg.id);
                            }
                            for (const auto& fh : refData.freeHandles) {
                                if (fh.hasIn) validKeyStorage.push_back("fi:" + fh.vertexId);
                                if (fh.hasOut) validKeyStorage.push_back("fo:" + fh.vertexId);
                            }
                        }
                        validKeys.reserve(validKeyStorage.size() * 2u + 1u);
                        for (const auto& s : validKeyStorage) validKeys.insert(s);
                        hasValidKeys = true;
                    }
                }

                morph_edit::MorphEditPlan plan{};
                std::string planErr;
                morph_edit::Status st = morph_edit::planMorphEdit(
                    snap, mreq,
                    hasValidKeys ? &validKeys : nullptr,
                    hasRefPts ? &refPts : nullptr,
                    plan, &planErr);
                if (st != morph_edit::Status::Ok && st != morph_edit::Status::NoOp) {
                    return {false, planErr.empty() ? "Invalid Morph edit" : planErr, {}, morph_edit::statusErrorCode(st)};
                }
                if (parsedAct == morph_edit::Action::Add && snap.exists && (!mreq.hasName || mreq.name.empty())) {
                    const std::string defName = "Morph " + std::to_string(snap.poses.size() + 1u);
                    for (const auto& p : snap.poses) {
                        if (p.name == defName) {
                            return {false, "Morph name already exists", {}, "INVALID_ARGUMENT"};
                        }
                    }
                }

                const auto interpLabel = [](morph_math::InterpKind ik) -> const char* {
                    return ik == morph_math::InterpKind::Linear ? "Linear"
                         : (ik == morph_math::InterpKind::Spline ? "Spline" : "Arc");
                };

                bool isNoOp = (st == morph_edit::Status::NoOp && snap.exists);
                if (!isNoOp && parsedAct == morph_edit::Action::Set && snap.exists && snap.mode == 0u &&
                    !morphPoseOpen && !mreq.hasDeltas && !mreq.hasRegions && !mreq.hasGroups) {
                    const bool hasActive = plan.resolvedPoseIdx < snap.poses.size();
                    const bool poseSame = !mreq.hasPoseToken ||
                                          (hasActive && snap.activeId == snap.poses[plan.resolvedPoseIdx].id);
                    const bool minSame = !mreq.hasMin ||
                                         (hasActive && mreq.minVal == snap.poses[plan.resolvedPoseIdx].minVal);
                    const bool maxSame = !mreq.hasMax ||
                                         (hasActive && mreq.maxVal == snap.poses[plan.resolvedPoseIdx].maxVal);
                    const bool interpSame = !mreq.hasInterp ||
                                            (hasActive && poseMeta[plan.resolvedPoseIdx].interpolation == interpLabel(mreq.interp));
                    const bool ncSame = !mreq.hasNativeCurves ||
                                        (hasActive && poseMeta[plan.resolvedPoseIdx].nativeCurves == mreq.nativeCurves);
                    bool weightsSame = true;
                    for (const auto& [pi, pct] : plan.resolvedWeights) {
                        if (pi >= snap.poses.size() || snap.poses[pi].weightPct != pct) {
                            weightsSame = false;
                            break;
                        }
                    }
                    if (poseSame && minSame && maxSame && interpSame && ncSame && weightsSame) {
                        isNoOp = true;
                    }
                }

                if (isNoOp) {
                    const auto* objV = queryRep->data.findKey("object");
                    const auto* tagV = queryRep->data.findKey("tag");
                    if (objV && objV->isObject() && tagV && tagV->isObject()) {
                        return CommandResult::fields({{"object", *objV}, {"tag", *tagV}}, id);
                    }
                }

                const std::vector<morph_math::MorphCurveMetaEntry>* updatedCurveMeta = nullptr;
                if (!isNoOp && needCurveMeta && plan.resolvedPoseIdx < snap.poses.size()) {
                    auto& src = snap.poses[plan.resolvedPoseIdx];
                    if (!src.curveMeta.empty()) {
                        const auto trSt = morph_edit::updatePoseTracks(
                            src.minVal, src.maxVal, plan.resolvedMin, plan.resolvedMax,
                            src.keyPositions, src.curveMeta,
                            mreq.hasRegions ? &plan.authored.key : nullptr, &planErr);
                        if (trSt != morph_edit::Status::Ok) {
                            return {false, planErr.empty() ? "Invalid Morph track timing" : planErr, {},
                                    morph_edit::statusErrorCode(trSt)};
                        }
                        updatedCurveMeta = &src.curveMeta;
                    }
                }

                auto applyReq = reply::record({
                    {"phase", "apply"},
                    {"id", ownerHex},
                    {"action", rawAct},
                });
                if (isNoOp) reply::field(applyReq, "noop", true);
                if (mreq.hasName) reply::field(applyReq, "name", mreq.name);
                if (mreq.hasMode) {
                    const char* modeLabel = mreq.reqMode == 0u ? "Solve" : (mreq.reqMode == 2u ? "Edit" : "Modelling");
                    reply::field(applyReq, "mode", modeLabel);
                }
                if (mreq.hasPoseToken) reply::field(applyReq, "pose", mreq.poseToken);
                if (plan.resolvedPoseIdx != kInvalidU32) {
                    reply::field(applyReq, "resolvedPoseIdx", plan.resolvedPoseIdx);
                }
                if (mreq.hasMin) reply::field(applyReq, "min", plan.resolvedMin);
                if (mreq.hasMax) reply::field(applyReq, "max", plan.resolvedMax);
                if (mreq.hasInterp) reply::field(applyReq, "interpolation", interpLabel(mreq.interp));
                if (mreq.hasNativeCurves) reply::field(applyReq, "nativeCurves", mreq.nativeCurves);
                if (!plan.resolvedWeights.empty()) {
                    auto wObj = reply::object(plan.resolvedWeights.size());
                    for (const auto& [pi, pct] : plan.resolvedWeights) {
                        if (pi < snap.poses.size()) reply::field(wObj, snap.poses[pi].name, pct);
                    }
                    reply::field(applyReq, "values", std::move(wObj));
                }
                if (mreq.hasDeltas) {
                    auto dArr = reply::array(mreq.deltas.size());
                    for (const auto& rd : mreq.deltas) {
                        auto pair = reply::array(2);
                        reply::item(pair, rd.key);
                        reply::item(pair, reply::xyz(rd.deltaMm));
                        reply::item(dArr, std::move(pair));
                    }
                    reply::field(applyReq, "deltas", std::move(dArr));
                }
                if (mreq.hasRegions) {
                    reply::field(applyReq, "frame", mreq.frame);
                    reply::field(applyReq, "key", serializeMorphKeyFv(plan.authored.key));
                    reply::field(applyReq, "keyOrder", reply::list(plan.authored.order));
                }
                if (mreq.hasGroups) {
                    auto gArr = reply::array(plan.authored.groups.size());
                    for (const auto& g : plan.authored.groups) {
                        reply::item(gArr, serializeMorphGroupFv(g));
                    }
                    reply::field(applyReq, "groups", std::move(gArr));
                }
                if (updatedCurveMeta) {
                    reply::field(applyReq, "curveMeta", serializeCurveMetaFv(*updatedCurveMeta));
                }
                fx->queueRequest(applySlot, std::move(applyReq));
                return CommandResult::suspendForHostEffects();
            }
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const std::string act = toLowerCopy(*CommandBus::getArg<std::string>(args, "action"));

            const auto* reference = CommandBus::getArg<bool>(args, "reference");
            auto tagResult = [id, showReference = reference && *reference](const MorphTag& mt, bool inspect = false, reply::Value solve = {}) {
                const char* mode = mt.mode == MorphMode::Solve ? "Solve" : (mt.mode == MorphMode::Edit ? "Edit" : "Modelling");
                const char* domain = mt.isSplineDomain ? "spline" : "polygon";
                auto params = reply::object(mt.poses.size() + 1);
                reply::field(params, "mode", mode);
                for (const auto& p : mt.poses) reply::field(params, p.name, p.weight);
                auto tag = reply::record({{"uid", mt.uid}, {"kind", "morph"}, {"domain", domain},
                    {"active", mt.activePoseId.empty() ? nullptr : mt.activePoseId.c_str()},
                    {"params", std::move(params)}, {"poses", reply::array()}});
                auto result = inspect ? CommandResult::fields({{"present", true}, {"enabled", mt.enabled},
                    {"domain", domain}, {"mode", mode}, {"hasReference", !mt.restCage.vertices.empty() || !mt.restPositions.empty()},
                    {"tag", std::move(tag)}, {"poses", reply::array()}}, id)
                    : CommandResult::fields({{"tag", std::move(tag)}}, id);
                auto& data = *result.value;
                if (solve.kind == reply::Kind::Object) reply::field(data.root, "result", std::move(solve));
                if (inspect && showReference) {
                    if (mt.isSplineDomain) {
                        bindSplineReply(result, "reference", std::shared_ptr<const SplineCageData>(
                            std::shared_ptr<const SplineCageData>{}, &mt.restCage), true);
                    } else {
                        const auto ref = std::make_shared<const morph_math::ReferenceData>(mt.buildReferenceData());
                        const auto& body = reply::field(data.root, "reference", reply::record({
                            {"vertices", reply::object()}, {"segments", reply::object()}, {"freeHandles", reply::object()}}));
                        data.view(body, "vertices", ref->vertices.size(), [ref](size_t i, auto& row) {
                            row = reply::xyz(splineMillimetres(ref->vertices[i].second));
                        }, [ref](size_t i) { return ref->vertices[i].first; });
                        data.view(body, "segments", ref->segments.size(), [ref](size_t i, auto& row) {
                            const auto& seg = ref->segments[i];
                            row = reply::record({{"id", seg.id}, {"a", seg.a}, {"b", seg.b},
                                {"ha", reply::xyz(seg.ha)}, {"hb", reply::xyz(seg.hb)}});
                        }, [ref](size_t i) { return ref->segments[i].id; });
                    }
                }
                data.view(*data.root.findKey("tag"), "poses", mt.poses.size(), [&mt](size_t i, auto& row) {
                    const auto& p = mt.poses[i];
                    const char* interp = p.interp == MorphInterp::Arc ? "Arc" : (p.interp == MorphInterp::Spline ? "Spline" : "Linear");
                    row = reply::record({{"id", p.id}, {"name", p.name}, {"weight", p.weight}, {"min", p.minWeight},
                        {"max", p.maxWeight}, {"interpolation", interp}, {"nativeCurves", p.nativeCurves},
                        {"keyCount", p.keys.size()}, {"deltaCount", p.deltas.size() + p.handleDeltas.size()},
                        {"groupCount", p.transformGroups.size()}});
                });
                if (inspect) data.view("poses", mt.poses.size(), [&mt](size_t i, auto& row) {
                    const auto& p = mt.poses[i];
                    row = reply::record({{"id", p.id}, {"name", p.name}, {"weight", p.weight}});
                });
                return result;
            };

            if (act == "inspect") {
                const auto* mt = scene.morphTag(id);
                if (!mt) return CommandResult::fields({{"present", false}, {"poses", reply::array()}}, id);
                return tagResult(*mt, true);
            }



            auto commitMorphUndo = prepareMorphUndo(scene, id, meshes);
            auto evalNow = [&]() {
                scene.markCadDirty();
                if (meshes) scene.publishCad(*meshes);

            };

            if (act == "addtag" || act == "create") {
                const EntityKind ek = scene.kinds()[scene.toDense(id)];
                const EntityId splineSrc = scene.resolveSplineSource(id);
                if (!splineSrc.isValid() && ek != EntityKind::Mesh && ek != EntityKind::Spline && ek != EntityKind::SplinePatch) {
                    return {false, "Morph tag requires a polygon Mesh, Spline, or SplinePatch"};
                }
                auto& mt = scene.ensureMorphTag(id);
                if (mt.uid.empty()) mt.uid = scene.allocateFreshGuid().toHex();
                if (splineSrc.isValid()) {
                    if (const auto* sd = scene.splineData(splineSrc)) mt.captureSplineRest(sd->cage);
                } else {
                    const u32 mi = scene.meshIndices()[scene.toDense(id)];
                    if (meshes && mi < meshes->size()) mt.capturePolygonRest((*meshes)[mi]);
                }
                commitMorphUndo("Attach Morph Tag");
                return tagResult(mt);
            }

            auto* mt = scene.morphTag(id);
            if (!mt) return {false, "Entity has no MorphTag"};

            auto resolvePoseIdx = [&](const std::string* tok) -> u32 {
                if (tok && !tok->empty()) {
                    for (u32 i = 0; i < mt->poses.size(); ++i) {
                        if (mt->poses[i].id == *tok || mt->poses[i].name == *tok) return i;
                    }
                    char* end = nullptr;
                    const long v = std::strtol(tok->c_str(), &end, 10);
                    if (end && *end == '\0' && v >= 0 && static_cast<size_t>(v) < mt->poses.size()) return static_cast<u32>(v);
                    return kInvalidU32;
                }
                if (!mt->activePoseId.empty()) {
                    for (u32 i = 0; i < mt->poses.size(); ++i) {
                        if (mt->poses[i].id == mt->activePoseId) return i;
                    }
                }
                return (mt->activePoseIndex < mt->poses.size()) ? mt->activePoseIndex : (mt->poses.empty() ? kInvalidU32 : 0u);
            };
            const std::string* poseTok = CommandBus::getArg<std::string>(args, "pose");

            if (act == "add" || act == "newpose") {
                const f64 mn = readDouble(args, "min", 0.0);
                const f64 mx = readDouble(args, "max", 1.0);
                std::string err;
                if (morph_edit::validateMorphLimits(mn, mx, &err) != morph_edit::Status::Ok) {
                    return {false, err, {}, "INVALID_ARGUMENT"};
                }
                const std::string nm = CommandBus::getArg<std::string>(args, "name")
                                           ? *CommandBus::getArg<std::string>(args, "name")
                                           : ("Morph " + std::to_string(mt->poses.size() + 1u));
                for (const auto& ex : mt->poses) {
                    if (ex.name == nm) return {false, "Morph name already exists", {}, "INVALID_ARGUMENT"};
                }
                MorphInterp interp = MorphInterp::Arc;
                if (const auto* is = CommandBus::getArg<std::string>(args, "interpolation"); is && !is->empty()) {
                    morph_math::InterpKind ik{};
                    if (!morph_edit::parseInterp(*is, ik)) return {false, "Unknown Morph interpolation: " + *is, {}, "INVALID_ARGUMENT"};
                    interp = (ik == morph_math::InterpKind::Linear) ? MorphInterp::Linear
                           : (ik == morph_math::InterpKind::Spline ? MorphInterp::Spline : MorphInterp::Arc);
                }
                MorphPose p{};
                p.id = scene.allocateFreshGuid().toHex();
                p.name = nm;
                p.minWeight = mn;
                p.maxWeight = mx;
                p.interp = interp;
                if (const auto* nc = CommandBus::getArg<bool>(args, "nativeCurves")) p.nativeCurves = *nc;
                p.hasKeysField = true;
                MorphKeyFrame k0{};
                k0.q = 0.0;
                p.keys.push_back(std::move(k0));
                mt->poses.push_back(std::move(p));
                mt->activePoseIndex = static_cast<u32>(mt->poses.size() - 1u);
                mt->activePoseId = mt->poses.back().id;
                ++mt->evalRevision;
                commitMorphUndo("Add Morph Pose");
                return tagResult(*mt);
            }

            if (act == "capturepose" || act == "addpose" || act == "capture") {
                const EntityId splineSrc = scene.resolveSplineSource(id);
                if (act == "capture" && !mt->poses.empty()) {
                    const u32 idx = resolvePoseIdx(poseTok);
                    if (idx >= mt->poses.size()) return {false, "Pose not found"};
                    auto& pose = mt->poses[idx];
                    const morph_math::ReferenceData ref = mt->buildReferenceData();
                    morph_math::PointMap target = morph_math::extractPoints(ref);
                    if (mt->isSplineDomain && splineSrc.isValid()) {
                        if (const auto* sd = scene.splineData(splineSrc)) {
                            MorphTag tmpTag = *mt;
                            tmpTag.restCage = sd->cage;
                            target = morph_math::extractPoints(tmpTag.buildReferenceData());
                        }
                    } else {
                        const u32 mi = scene.meshIndices()[scene.toDense(id)];
                        if (meshes && mi < meshes->size()) {
                            const auto& cm = (*meshes)[mi];
                            if (!mt->polygonLogicalAliases.empty()) {
                                for (size_t li = 0; li < mt->polygonLogicalAliases.size() && li < ref.vertices.size(); ++li) {
                                    for (u32 alias : mt->polygonLogicalAliases[li]) {
                                        if (alias < cm.positions.size()) {
                                            const Vec3f& pt = cm.positions[alias];
                                            target.set(ref.vertices[li].first, {pt.x, pt.y, pt.z});
                                            break;
                                        }
                                    }
                                }
                            } else {
                                for (size_t vi = 0; vi < cm.positions.size() && vi < ref.vertices.size(); ++vi) {
                                    const Vec3f& pt = cm.positions[vi];
                                    target.set(ref.vertices[vi].first, {pt.x, pt.y, pt.z});
                                }
                            }
                        }
                    }
                    const f64 q = pose.maxWeight;
                    morph_math::MorphKey captured{};
                    std::string err;
                    if (!morph_math::capturePoseKey(ref, target, q, captured, &err)) {
                        return {false, err.empty() ? "Morph capture failed" : err};
                    }
                    if (pose.keys.empty()) {
                        MorphKeyFrame k0{};
                        k0.q = pose.minWeight;
                        pose.keys.push_back(std::move(k0));
                    }
                    pose.keys.erase(
                        std::remove_if(pose.keys.begin(), pose.keys.end(),
                                       [q](const MorphKeyFrame& k) { return std::abs(k.q - q) <= 1e-9; }),
                        pose.keys.end());
                    pose.keys.push_back(std::move(captured));
                    std::sort(pose.keys.begin(), pose.keys.end(), [](const MorphKeyFrame& a, const MorphKeyFrame& b) { return a.q < b.q; });
                    pose.hasKeysField = true;
                    pose.deltas.clear();
                    pose.handleDeltas.clear();
                    ++mt->evalRevision;
                    commitMorphUndo("Capture Morph Pose");
                    return tagResult(*mt);
                }
                const std::string nm = CommandBus::getArg<std::string>(args, "name") ? *CommandBus::getArg<std::string>(args, "name") : ("Pose " + std::to_string(mt->poses.size() + 1));
                if (mt->isSplineDomain && splineSrc.isValid()) {
                    if (const auto* sd = scene.splineData(splineSrc)) mt->addPoseFromSpline(sd->cage, nm);
                } else {
                    const u32 mi = scene.meshIndices()[scene.toDense(id)];
                    if (meshes && mi < meshes->size()) mt->addPoseFromPolygon((*meshes)[mi], nm);
                    else if (const auto* sd = scene.splineData(id)) mt->addPoseFromSpline(sd->cage, nm);
                }
                mt->activePoseIndex = static_cast<u32>(mt->poses.size() - 1u);
                mt->activePoseId = mt->poses.back().id;
                commitMorphUndo("Add Morph Pose");
                return tagResult(*mt);
            }

            if (act == "setmode" || act == "mode") {
                const auto* modeArg = CommandBus::getArg<std::string>(args, "mode");
                if (!modeArg || modeArg->empty()) return {false, "mode is required (Solve|Edit|Modelling)"};
                const std::string m = toLowerCopy(*modeArg);
                const MorphMode prevMode = mt->mode;
                if (m == "solve" || m == "edit" || m == "modelling" || m == "modeling") {
                    if (prevMode == MorphMode::Modelling && m != "modelling" && m != "modeling") {
                        const EntityId splineSrc = scene.resolveSplineSource(id);
                        if (mt->isSplineDomain && splineSrc.isValid()) {
                            if (const auto* sd = scene.splineData(splineSrc)) mt->adaptSplineReference(sd->cage);
                        } else {
                            const u32 mi = scene.meshIndices()[scene.toDense(id)];
                            if (meshes && mi < meshes->size()) mt->adaptPolygonReference((*meshes)[mi]);
                        }
                    }
                    if (m == "edit") {
                        scene.enterMorphEditSession(id);
                    } else {
                        if (mt->editSession.active) scene.exitMorphEditSession(id);
                        mt->mode = (m == "solve") ? MorphMode::Solve : MorphMode::Modelling;
                    }
                } else {
                    return {false, "Unknown Morph mode: " + *modeArg + " (expected Solve|Edit|Modelling)"};
                }
                evalNow();
                commitMorphUndo("Set Morph Mode");
                return tagResult(*mt);
            }

            if (act == "solve") {
                if (mt->mode != MorphMode::Solve || mt->poses.empty()) {
                    return tagResult(*mt);
                }
                const morph_math::MorphModel model = mt->buildMathModel(-1, 1.0);
                const morph_math::PointMap restPts = morph_math::extractPoints(model.reference);
                morph_math::PointMap observed = restPts;
                const EntityId splineSrc = scene.resolveSplineSource(id);
                if (mt->isSplineDomain && splineSrc.isValid()) {
                    if (const auto* sd = scene.splineData(splineSrc)) {
                        MorphTag tmpTag = *mt;
                        tmpTag.restCage = sd->cage;
                        observed = morph_math::extractPoints(tmpTag.buildReferenceData());
                    }
                } else {
                    const u32 mi = scene.meshIndices()[scene.toDense(id)];
                    if (meshes && mi < meshes->size()) {
                        const auto& cm = (*meshes)[mi];
                        if (!mt->polygonLogicalAliases.empty()) {
                            for (size_t li = 0; li < mt->polygonLogicalAliases.size() && li < model.reference.vertices.size(); ++li) {
                                for (u32 alias : mt->polygonLogicalAliases[li]) {
                                    if (alias < cm.positions.size()) {
                                        const Vec3f& pt = cm.positions[alias];
                                        observed.set(model.reference.vertices[li].first, {pt.x, pt.y, pt.z});
                                        break;
                                    }
                                }
                            }
                        } else {
                            for (size_t vi = 0; vi < cm.positions.size() && vi < model.reference.vertices.size(); ++vi) {
                                const Vec3f& pt = cm.positions[vi];
                                observed.set(model.reference.vertices[vi].first, {pt.x, pt.y, pt.z});
                            }
                        }
                    }
                }
                std::vector<morph_math::InverseTarget> targets;
                std::unordered_set<std::string> seen;
                if (state && !state->selectedComponents.empty()) {
                    for (const auto& c : state->selectedComponents) {
                        std::string k = morph_math::mathKeyFromRaw(c);
                        if (!mt->isSplineDomain && !mt->polygonVertexIds.empty()) {
                            char* ep = nullptr;
                            const long iv = std::strtol(k.c_str(), &ep, 10);
                            if (ep && *ep == '\0' && iv >= 0 && static_cast<size_t>(iv) < mt->polygonVertexIds.size()) {
                                k = mt->polygonVertexIds[static_cast<size_t>(iv)];
                            }
                        }
                        if (const Vec3d* obs = observed.find(k); obs && restPts.contains(k) && seen.insert(k).second) {
                            targets.push_back({k, *obs, 1.0});
                        }
                    }
                }
                if (targets.empty()) {
                    for (size_t i = 0; i < restPts.size(); ++i) {
                        const Vec3d* obs = observed.find(restPts.ids[i]);
                        if (obs && length(*obs - restPts.pts[i]) > 1e-9 && seen.insert(restPts.ids[i]).second) {
                            targets.push_back({restPts.ids[i], *obs, 1.0});
                        }
                    }
                }
                if (targets.empty()) {
                    return tagResult(*mt);
                }
                morph_math::InverseOptions opts{};
                // Keep the API solver in millimetres, including the damping,
                // cost improvement, pivot and restart comparisons.
                opts.tolerance = 1e-6;
                opts.residualScale = 1000.;
                const auto res = morph_math::solveInverse(model, targets, opts);
                if (!mt->commitSolvedWeights(model, res))
                    return {false, res.failure ? res.failure : "Morph result exceeds Float32 display range", {}, "INVALID_ARGUMENT"};
                evalNow();
                commitMorphUndo("Solve Morph");
                return tagResult(*mt, false, reply::record({{"values", reply::list(res.values)},
                    {"iterations", res.iterations}, {"error", res.error}, {"converged", res.converged}, {"active", res.active}}));
            }

            const u32 idx = resolvePoseIdx(poseTok);
            if (act == "renamepose" || act == "rename") {
                const auto* nm = CommandBus::getArg<std::string>(args, "name");
                const std::string oldName = (idx < mt->poses.size()) ? mt->poses[idx].name : std::string{};
                if (idx >= mt->poses.size() || !nm || !mt->renamePose(idx, *nm)) return {false, "Rename pose failed"};
                scene.animation().renameMorphPoseTracks(scene.guids()[scene.toDense(id)], mt->uid, oldName, *nm);
                commitMorphUndo("Rename Morph Pose");
                return {true, "Renamed pose", id};
            }
            if (act == "remove" && (!poseTok || poseTok->empty())) {
                if (mt->editSession.active) scene.exitMorphEditSession(id);
                scene.removeMorphTag(id);
                evalNow();
                commitMorphUndo("Remove Morph Tag");
                return {true, "Removed MorphTag", id};
            }
            if (act == "deletepose" || act == "delete" || act == "remove") {
                if (idx >= mt->poses.size()) return {false, "Pose not found"};
                const std::string removedName = mt->poses[idx].name;
                scene.animation().removeMorphPoseTracks(scene.guids()[scene.toDense(id)], mt->uid, removedName, idx);
                mt->removePose(idx);
                evalNow();
                commitMorphUndo("Delete Morph Pose");
                return {true, "Deleted pose", id};
            }

            if (act == "set" || act == "key" || act == "options" || act == "setweight" || act == "weights" || act == "values") {
                const bool hasPoseEdit = args.contains("regions") || args.contains("deltas") || args.contains("groups") ||
                                         args.contains("interpolation") || args.contains("nativeCurves") ||
                                         args.contains("min") || args.contains("max") || act == "key" || act == "options";
                if (hasPoseEdit && idx >= mt->poses.size()) return {false, "Add or select a Morph first"};
                if (args.contains("regions") && args.contains("deltas")) return {false, "Choose region keys or sparse deltas"};

                // Stage ALL mutations onto a temporary copy so late validation failures never partially mutate the live MorphTag (C44-03).
                MorphTag working = *mt;
                const bool hadStructuralEdit = args.contains("deltas") || args.contains("regions") || args.contains("groups");
                const bool explicitPoseSel = (poseTok && !poseTok->empty() && idx < working.poses.size());
                if (explicitPoseSel) {
                    working.activePoseIndex = idx;
                    working.activePoseId = working.poses[idx].id;
                }

                if (const ValueArgument dStr{args, "deltas"}; dStr && !dStr.emptyText()) {
                    const auto& arr = dStr.value();
                    if (arr.kind != FrameValue::Kind::Array) {
                        return {false, "Invalid sparse delta array"};
                    }
                    auto& p = working.poses[idx];
                    MorphInterp nextInterp = p.interp;
                    if (const auto* is = CommandBus::getArg<std::string>(args, "interpolation"); is && !is->empty()) {
                        const std::string lo = toLowerCopy(*is);
                        if (lo == "linear") nextInterp = MorphInterp::Linear;
                        else if (lo == "arc") nextInterp = MorphInterp::Arc;
                        else if (lo == "spline") nextInterp = MorphInterp::Spline;
                        else return {false, "Unknown Morph interpolation: " + *is};
                    }
                    p.keys.clear();
                    p.hasKeysField = false;
                    p.curveMeta.clear();
                    p.nativeCurves = false;
                    p.deltas.clear();
                    p.handleDeltas.clear();
                    const morph_math::ReferenceData ref = working.buildReferenceData();
                    std::unordered_map<std::string, u32> vIdxMap;
                    std::vector<std::string> validKeyStorage;
                    validKeyStorage.reserve(ref.vertices.size() + ref.segments.size() * 2u + ref.freeHandles.size() * 2u);
                    for (u32 i = 0; i < ref.vertices.size(); ++i) {
                        vIdxMap.emplace(ref.vertices[i].first, i);
                        validKeyStorage.push_back(working.isSplineDomain ? ("v:" + ref.vertices[i].first) : ref.vertices[i].first);
                    }
                    if (working.isSplineDomain) {
                        for (const auto& e : ref.segments) {
                            validKeyStorage.push_back("ha:" + e.id);
                            validKeyStorage.push_back("hb:" + e.id);
                        }
                        for (const auto& h : ref.freeHandles) {
                            if (h.hasIn)  validKeyStorage.push_back("fi:" + h.vertexId);
                            if (h.hasOut) validKeyStorage.push_back("fo:" + h.vertexId);
                        }
                    }
                    std::unordered_set<std::string_view> validKeys;
                    validKeys.reserve(validKeyStorage.size() * 2u + 1u);
                    for (const auto& s : validKeyStorage) validKeys.emplace(s);
                    std::vector<morph_edit::RawDelta> rawDeltas;
                    rawDeltas.reserve(arr.arrayVal.size());
                    for (const auto& row : arr.arrayVal) {
                        if (row.kind != FrameValue::Kind::Array || row.arrayVal.size() != 2u || row.arrayVal[0].kind != FrameValue::Kind::String ||
                            row.arrayVal[1].kind != FrameValue::Kind::Array || row.arrayVal[1].arrayVal.size() != 3u ||
                            row.arrayVal[1].arrayVal[0].kind != FrameValue::Kind::Double || row.arrayVal[1].arrayVal[1].kind != FrameValue::Kind::Double ||
                            row.arrayVal[1].arrayVal[2].kind != FrameValue::Kind::Double) {
                            return {false, "Invalid sparse delta", {}, "INVALID_ARGUMENT"};
                        }
                        const std::string& rawKey = row.arrayVal[0].strVal;
                        std::string normKey = rawKey;
                        if (working.isSplineDomain && !rawKey.starts_with("v:") && !rawKey.starts_with("ha:") &&
                            !rawKey.starts_with("hb:") && !rawKey.starts_with("fi:") && !rawKey.starts_with("fo:")) {
                            normKey = "v:" + rawKey;
                        }
                        rawDeltas.push_back({std::move(normKey), {
                            row.arrayVal[1].arrayVal[0].dblVal,
                            row.arrayVal[1].arrayVal[1].dblVal,
                            row.arrayVal[1].arrayVal[2].dblVal
                        }});
                    }
                    std::string dErr;
                    if (morph_edit::validateMorphDeltas(validKeys, rawDeltas, &dErr) != morph_edit::Status::Ok) {
                        return {false, dErr, {}, "INVALID_ARGUMENT"};
                    }
                    for (const auto& rd : rawDeltas) {
                        const Vec3f dv{
                            static_cast<f32>(rd.deltaMm.x * 0.001),
                            static_cast<f32>(rd.deltaMm.y * 0.001),
                            static_cast<f32>(rd.deltaMm.z * 0.001),
                        };
                        if (rd.key.starts_with("ha:") || rd.key.starts_with("hb:") ||
                            rd.key.starts_with("fi:") || rd.key.starts_with("fo:")) {
                            p.handleDeltas.emplace_back(rd.key, dv);
                        } else {
                            const std::string mk = morph_math::mathKeyFromRaw(rd.key);
                            const auto vit = vIdxMap.find(mk);
                            if (vit == vIdxMap.end()) return {false, "Unknown Morph delta control: " + rd.key, {}, "INVALID_ARGUMENT"};
                            if (!working.isSplineDomain && !working.polygonLogicalAliases.empty() && vit->second < working.polygonLogicalAliases.size()) {
                                for (u32 alias : working.polygonLogicalAliases[vit->second]) p.deltas.emplace_back(alias, dv);
                            } else {
                                p.deltas.emplace_back(vit->second, dv);
                            }
                        }
                    }
                    p.interp = nextInterp;
                    if (nextInterp != MorphInterp::Linear) {
                        // Exact PWA parity: non-Linear sparse deltas are captured into region keys!
                        const morph_math::MorphModel tmpM = working.buildMathModel(static_cast<i32>(idx), 1.0);
                        if (!tmpM.morphs.empty()) {
                            p.keys = tmpM.morphs[0].keys;
                            p.hasKeysField = true;
                            p.deltas.clear();
                            p.handleDeltas.clear();
                        }
                    }
                }

                if (idx < working.poses.size()) {
                    const f64 nextMin = args.contains("min") ? readDouble(args, "min", working.poses[idx].minWeight) : working.poses[idx].minWeight;
                    const f64 nextMax = args.contains("max") ? readDouble(args, "max", working.poses[idx].maxWeight) : working.poses[idx].maxWeight;
                    std::string error;
                    if (morph_edit::validateMorphLimits(nextMin, nextMax, &error) != morph_edit::Status::Ok)
                        return {false, error, {}, "INVALID_ARGUMENT"};
                    working.poses[idx].minWeight = nextMin;
                    working.poses[idx].maxWeight = nextMax;
                }

                morph_edit::MorphEditRequest keyEdit;
                const auto normalizeControl = [&](const std::string& value) {
                    if (working.isSplineDomain && !value.starts_with("v:") && !value.starts_with("ha:") &&
                        !value.starts_with("hb:") && !value.starts_with("fi:") && !value.starts_with("fo:"))
                        return "v:" + value;
                    return value;
                };
                if (const ValueArgument rStr{args, "regions"}; rStr && !rStr.emptyText()) {
                    const auto& arr = rStr.value();
                    if (arr.kind != FrameValue::Kind::Array) {
                        return {false, "Invalid Morph regions", {}, "INVALID_ARGUMENT"};
                    }
                    keyEdit.hasRegions = true;
                    if (const auto* frame = CommandBus::getArg<i64>(args, "frame"))
                        keyEdit.frame = static_cast<f64>(*frame);
                    auto& rawRegs = keyEdit.regions;
                    rawRegs.reserve(arr.arrayVal.size());
                    for (const auto& rj : arr.arrayVal) {
                        if (rj.kind != FrameValue::Kind::Object) return {false, "Invalid Morph region", {}, "INVALID_ARGUMENT"};
                        const auto* ctrls = rj.findKey("controls");
                        const auto* cen = rj.findKey("center");
                        const auto* ax = rj.findKey("axis");
                        const auto* ang = rj.findKey("angle");
                        if (!ctrls || ctrls->kind != FrameValue::Kind::Array || ctrls->arrayVal.empty() ||
                            !cen || cen->kind != FrameValue::Kind::Array || cen->arrayVal.size() != 3u ||
                            cen->arrayVal[0].kind != FrameValue::Kind::Double || cen->arrayVal[1].kind != FrameValue::Kind::Double || cen->arrayVal[2].kind != FrameValue::Kind::Double ||
                            !ax || ax->kind != FrameValue::Kind::Array || ax->arrayVal.size() != 3u ||
                            ax->arrayVal[0].kind != FrameValue::Kind::Double || ax->arrayVal[1].kind != FrameValue::Kind::Double || ax->arrayVal[2].kind != FrameValue::Kind::Double ||
                            !ang || ang->kind != FrameValue::Kind::Double) {
                            return {false, "Invalid Morph region", {}, "INVALID_ARGUMENT"};
                        }
                        morph_edit::RawRegionInput rr{};
                        rr.controls.reserve(ctrls->arrayVal.size());
                        for (const auto& cv : ctrls->arrayVal) {
                            if (cv.kind != FrameValue::Kind::String) return {false, "Invalid Morph region", {}, "INVALID_ARGUMENT"};
                            rr.controls.push_back(normalizeControl(cv.strVal));
                        }
                        rr.centerMm = {cen->arrayVal[0].dblVal, cen->arrayVal[1].dblVal, cen->arrayVal[2].dblVal};
                        rr.axis     = {ax->arrayVal[0].dblVal, ax->arrayVal[1].dblVal, ax->arrayVal[2].dblVal};
                        rr.angleDeg = ang->dblVal;
                        if (const auto* pos = rj.findKey("position"); pos && pos->kind == FrameValue::Kind::Array && pos->arrayVal.size() == 3u) {
                            if (pos->arrayVal[0].kind != FrameValue::Kind::Double || pos->arrayVal[1].kind != FrameValue::Kind::Double || pos->arrayVal[2].kind != FrameValue::Kind::Double)
                                return {false, "Morph region position must be finite and within Float32 range", {}, "INVALID_ARGUMENT"};
                            rr.hasPosition = true;
                            rr.positionMm = {pos->arrayVal[0].dblVal, pos->arrayVal[1].dblVal, pos->arrayVal[2].dblVal};
                        }
                        if (const auto* scl = rj.findKey("scale"); scl && scl->kind == FrameValue::Kind::Array && scl->arrayVal.size() == 3u) {
                            if (scl->arrayVal[0].kind != FrameValue::Kind::Double || scl->arrayVal[1].kind != FrameValue::Kind::Double || scl->arrayVal[2].kind != FrameValue::Kind::Double)
                                return {false, "Invalid Morph region", {}, "INVALID_ARGUMENT"};
                            rr.hasScale = true;
                            rr.scale = {scl->arrayVal[0].dblVal, scl->arrayVal[1].dblVal, scl->arrayVal[2].dblVal};
                        }
                        if (const auto* rf = rj.findKey("referenceFrame"); rf && rf->kind == FrameValue::Kind::Bool) {
                            rr.referenceFrame = rf->boolVal;
                        }
                        rawRegs.push_back(std::move(rr));
                    }
                }

                if (const ValueArgument gStr{args, "groups"}; gStr && !gStr.emptyText()) {
                    const auto& arr = gStr.value();
                    if (arr.kind != FrameValue::Kind::Array) {
                        return {false, "Invalid Morph transform groups"};
                    }
                    keyEdit.hasGroups = true;
                    auto& rawGroups = keyEdit.groups;
                    rawGroups.reserve(arr.arrayVal.size());
                    for (const auto& gj : arr.arrayVal) {
                        if (gj.kind != FrameValue::Kind::Object) return {false, "Invalid Morph transform group", {}, "INVALID_ARGUMENT"};
                        const auto* ctrls = gj.findKey("controls");
                        const auto* axes = gj.findKey("axes");
                        if (!ctrls || ctrls->kind != FrameValue::Kind::Array || ctrls->arrayVal.empty() ||
                            !axes || axes->kind != FrameValue::Kind::Array || axes->arrayVal.size() != 3u) {
                            return {false, "Invalid Morph transform group", {}, "INVALID_ARGUMENT"};
                        }
                        morph_edit::RawGroupInput rg{};
                        for (const auto& cv : ctrls->arrayVal) {
                            if (cv.kind != FrameValue::Kind::String) return {false, "Invalid Morph transform group", {}, "INVALID_ARGUMENT"};
                            rg.controls.push_back(normalizeControl(cv.strVal));
                        }
                        for (size_t a = 0; a < 3u; ++a) {
                            if (axes->arrayVal[a].kind != FrameValue::Kind::String) return {false, "Invalid Morph transform group", {}, "INVALID_ARGUMENT"};
                            rg.axes[a] = normalizeControl(axes->arrayVal[a].strVal);
                        }
                        if (const auto* cv = gj.findKey("center"); cv && cv->kind == FrameValue::Kind::Array && cv->arrayVal.size() == 3u) {
                            if (cv->arrayVal[0].kind != FrameValue::Kind::Double || cv->arrayVal[1].kind != FrameValue::Kind::Double || cv->arrayVal[2].kind != FrameValue::Kind::Double) {
                                return {false, "Morph transform group center must be finite and within Float32 range", {}, "INVALID_ARGUMENT"};
                            }
                            rg.hasCenter = true;
                            rg.centerMm = {cv->arrayVal[0].dblVal, cv->arrayVal[1].dblVal, cv->arrayVal[2].dblVal};
                        }
                        rawGroups.push_back(std::move(rg));
                    }
                }
                const bool retime = idx < working.poses.size() && !working.poses[idx].curveMeta.empty() &&
                    (args.contains("min") || args.contains("max"));
                if (keyEdit.hasRegions || keyEdit.hasGroups || retime) {
                    auto& pose = working.poses[idx];
                    std::vector<f64> positions;
                    if (keyEdit.hasRegions || retime) {
                        positions.reserve(pose.keys.size());
                        for (const auto& k : pose.keys) positions.push_back(k.q);
                    }
                    morph_edit::KeyEdit prepared;
                    std::string error;
                    if (keyEdit.hasRegions || keyEdit.hasGroups) {
                        const auto points = morph_math::extractPoints(working.buildReferenceData());
                        const auto status = morph_edit::prepareKeyEdit(working.isSplineDomain, points, .001, keyEdit,
                            pose.minWeight, pose.maxWeight, positions, prepared, &error);
                        if (status != morph_edit::Status::Ok) return {false, error, {}, "INVALID_ARGUMENT"};
                    }
                    const auto& before = mt->poses[idx];
                    if (morph_edit::updatePoseTracks(before.minWeight, before.maxWeight,
                            pose.minWeight, pose.maxWeight, positions, pose.curveMeta,
                            keyEdit.hasRegions ? &prepared.key : nullptr, &error) != morph_edit::Status::Ok)
                        return {false, error, {}, "INVALID_ARGUMENT"};
                    if (keyEdit.hasRegions) {
                        std::vector<MorphKeyFrame> keys;
                        keys.reserve(prepared.order.size());
                        for (const auto i : prepared.order)
                            keys.push_back(std::move(i == kInvalidU32 ? prepared.key : pose.keys[i]));
                        pose.keys = std::move(keys);
                        pose.hasKeysField = true;
                        pose.deltas.clear();
                        pose.handleDeltas.clear();
                    }
                    if (keyEdit.hasGroups) pose.transformGroups = std::move(prepared.groups);
                }

                if (idx < working.poses.size()) {
                    if (const auto* nc = CommandBus::getArg<bool>(args, "nativeCurves")) working.poses[idx].nativeCurves = *nc;
                    if (const auto* interpArg = CommandBus::getArg<std::string>(args, "interpolation"); interpArg && !interpArg->empty()) {
                        const std::string s = toLowerCopy(*interpArg);
                        if (s == "arc") working.poses[idx].interp = MorphInterp::Arc;
                        else if (s == "spline") working.poses[idx].interp = MorphInterp::Spline;
                        else if (s == "linear") working.poses[idx].interp = MorphInterp::Linear;
                        else return {false, "Unknown Morph interpolation: " + *interpArg};
                    }
                }

                if (const ValueArgument vals{args, "values"}; vals && !vals.emptyText()) {
                    const auto& obj = vals.value();
                    if (obj.kind != FrameValue::Kind::Object) {
                        return {false, "values must be a JSON object mapping pose names to finite numbers"};
                    }
                    const auto index = working.indexPoses();
                    for (const auto& [pk, pv] : obj.objectVal) {
                        if (pv.kind != FrameValue::Kind::Double || !std::isfinite(pv.dblVal)) {
                            return {false, "Morph weight for '" + pk + "' must be a finite number"};
                        }
                        const auto it = index.find(pk);
                        if (it == index.end()) return {false, "Unknown morph pose: " + pk};
                        working.setPoseWeight(it->second, pv.dblVal);
                    }
                } else if ((act == "setweight" || act == "weights" || act == "values") && idx < working.poses.size()) {
                    const f64 w = readDouble(args, "max", working.poses[idx].weight);
                    if (!std::isfinite(w)) return {false, "Morph weight must be a finite number", {}, "INVALID_ARGUMENT"};
                    working.setPoseWeight(idx, w);
                }

                bool changed = hadStructuralEdit || mt->editSession.active ||
                               (explicitPoseSel && (working.activePoseIndex != mt->activePoseIndex || working.activePoseId != mt->activePoseId)) ||
                               (working.poses.size() != mt->poses.size());
                if (!changed) {
                    for (size_t i = 0; i < working.poses.size(); ++i) {
                        const auto& a = mt->poses[i];
                        const auto& b = working.poses[i];
                        if (a.weight != b.weight || a.minWeight != b.minWeight || a.maxWeight != b.maxWeight ||
                            a.interp != b.interp || a.nativeCurves != b.nativeCurves) {
                            changed = true;
                            break;
                        }
                    }
                }
                if (!changed) {
                    return tagResult(*mt);
                }
                if (!working.weightsRepresentable())
                    return {false, "Morph exceeds Float32 display range", {}, "INVALID_ARGUMENT"};
                working.mode = MorphMode::Solve;
                if (mt->editSession.active) scene.exitMorphEditSession(id);
                working.editSession = mt->editSession;
                *mt = std::move(working);
                ++mt->evalRevision;
                evalNow();
                commitMorphUndo("Edit Morph");
                return tagResult(*mt);
            }

            if (act == "setinterp" || act == "interpolation") {
                const auto* interpArg = CommandBus::getArg<std::string>(args, "interpolation");
                const std::string s = interpArg ? toLowerCopy(*interpArg) : "linear";
                if (s != "linear" && s != "arc" && s != "spline") return {false, "Unknown Morph interpolation: " + s};
                const MorphInterp mi = (s == "arc") ? MorphInterp::Arc : (s == "spline" ? MorphInterp::Spline : MorphInterp::Linear);
                if (idx >= mt->poses.size() || !mt->setPoseInterp(idx, mi)) return {false, "Pose not found"};
                evalNow();
                commitMorphUndo("Set Morph Interpolation");
                return {true, "Updated Morph interp", id};
            }
            return {false, "Unknown morph.edit action: " + act};
        });

    bus.registerCommand(Operation::MorphImportSkeleton,
        [&scene, meshes, state, readDouble](const CommandArgs& args) -> CommandResult {
            const auto* inspect = CommandBus::getArg<bool>(args, "inspectOnly");
            const auto* clear = CommandBus::getArg<bool>(args, "clearExisting");
            const auto* name = CommandBus::getArg<std::string>(args, "name");
            const auto* mode = CommandBus::getArg<std::string>(args, "mode");
            const auto* b64 = CommandBus::getArg<std::string>(args, "base64");
            const auto* url = CommandBus::getArg<std::string>(args, "url");
            const auto* id = CommandBus::getArg<EntityId>(args, "id");
            if (((b64 == nullptr) == (url == nullptr)) || (b64 && b64->empty()) || (url && url->empty()))
                return {false, "Provide exactly one of url or base64", {}, "INVALID_ARGUMENT"};
            if (args.contains("id") && (!id || !scene.isAlive(*id))) return {false, "Skeleton target not found", {}, "NOT_FOUND"};
            if (!meshes && state->effects && !(inspect && *inspect)) {
                auto* fx = state->effects;
                const u32 applySlot = fx->nextRequestSlot();
                if (auto* applyRep = fx->replyFor(applySlot)) {
                    return finishHostReply(*applyRep, id ? *id : EntityId::invalid());
                }
                if (id) {
                    const EntityKind ek = scene.kinds()[scene.toDense(*id)];
                    if (ek != EntityKind::Mesh && ek != EntityKind::Spline && ek != EntityKind::SplinePatch) {
                        return {false, "Morph requires an editable spline or polygon mesh", {}, "UNSUPPORTED"};
                    }
                    if (scene.quadPatchTag(*id)) {
                        return {false, "Morph requires an editable source mesh", {}, "UNSUPPORTED"};
                    }
                }
                if (mode && *mode != "keyframes" && *mode != "poses") {
                    return {false, "mode must be 'keyframes' or 'poses'", {}, "INVALID_ARGUMENT"};
                }
                const bool keyframesMode = !mode || *mode == "keyframes";
                const f64 skin = readDouble(args, "skin", 0.0);
                const f64 clip = readDouble(args, "animation", 0.0);
                if (!(std::isfinite(skin) && skin >= 0.0 && skin <= static_cast<f64>(UINT32_MAX) && std::floor(skin) == skin &&
                      std::isfinite(clip) && clip >= 0.0 && clip <= static_cast<f64>(UINT32_MAX) && std::floor(clip) == clip)) {
                    return {false, "Invalid skeleton skin or animation index", {}, "INVALID_ARGUMENT"};
                }
                const f64 fps = readDouble(args, "fps", 60.0);
                const f64 frameStart = readDouble(args, "frameStart", 0.0);
                const f64 frameEnd = args.contains("frameEnd") ? readDouble(args, "frameEnd", -1.0) : -1.0;
                const auto validFrame = [](f64 v) {
                    return std::isfinite(v) && v >= 0.0 && v <= TimelineState::maxExactFrame && std::floor(v) == v;
                };
                if (!(std::isfinite(fps) && fps > 0.0) || !validFrame(frameStart) ||
                    (frameEnd != -1.0 && (!validFrame(frameEnd) || frameEnd < frameStart))) {
                    return {false, "Invalid skeleton timing", {}, "INVALID_ARGUMENT"};
                }
                std::vector<f64> parsedTimes;
                bool hasTimes = false;
                if (const ValueArgument times{args, "times"}; times) {
                    const auto& ta = times.value();
                    if (!ta.isArray()) {
                        return {false, "Invalid skeleton sample times", {}, "INVALID_ARGUMENT"};
                    }
                    hasTimes = true;
                    parsedTimes.reserve(ta.arrayVal.size());
                    for (const auto& tv : ta.arrayVal) {
                        if (!tv.isNumber()) {
                            return {false, "Invalid skeleton sample time", {}, "INVALID_ARGUMENT"};
                        }
                        const f64 t = tv.asNumber(-1.0);
                        if (!(std::isfinite(t) && t >= 0.0)) {
                            return {false, "Invalid skeleton sample time", {}, "INVALID_ARGUMENT"};
                        }
                        parsedTimes.push_back(t);
                    }
                }
                const bool hasSamples = args.contains("samples");
                const f64 reqSamples = hasSamples ? readDouble(args, "samples", 0.0) : 0.0;
                if (hasSamples && !(std::isfinite(reqSamples) && reqSamples >= 1.0 &&
                                    reqSamples <= static_cast<f64>(UINT32_MAX) && std::floor(reqSamples) == reqSamples)) {
                    return {false, "Invalid skeleton sample count", {}, "INVALID_ARGUMENT"};
                }
                const f64 knownSamples = !parsedTimes.empty() ? static_cast<f64>(parsedTimes.size()) : reqSamples;
                if (keyframesMode && knownSamples >= 1.0) {
                    if ((frameEnd >= 0.0 && (frameEnd - frameStart) < (knownSamples - 1.0)) ||
                        ((knownSamples - 1.0) > (TimelineState::maxExactFrame - frameStart))) {
                        return {false, "Skeleton samples require distinct representable key frames", {}, "INVALID_ARGUMENT"};
                    }
                }
                std::vector<u8> decodedBytes;
                if (b64) {
                    if (!decodeBase64Any(*b64, decodedBytes) || decodedBytes.empty()) {
                        return {false, "Invalid base64 glTF/GLB payload", {}, "INVALID_ARGUMENT"};
                    }
                }

                auto applyReq = reply::record({
                    {"phase", "apply"},
                    {"mode", keyframesMode ? "keyframes" : "poses"},
                    {"skin", static_cast<u32>(skin)},
                    {"animation", static_cast<u32>(clip)},
                    {"fps", fps},
                    {"frameStart", frameStart},
                    {"clearExisting", clear && *clear},
                });
                if (hasSamples) reply::field(applyReq, "samples", static_cast<u32>(reqSamples));
                if (frameEnd >= 0.0) reply::field(applyReq, "frameEnd", frameEnd);
                if (hasTimes) reply::field(applyReq, "times", reply::list(parsedTimes));
                if (name && !name->empty()) reply::field(applyReq, "name", *name);
                if (id) reply::field(applyReq, "id", scene.guids()[scene.toDense(*id)].toHex());
                if (url) {
                    reply::field(applyReq, "url", *url);
                    fx->queueRequest(applySlot, std::move(applyReq));
                } else {
                    reply::field(applyReq, "hasBlob", true);
                    fx->queueRequest(applySlot, std::move(applyReq), std::move(decodedBytes));
                }
                return CommandResult::suspendForHostEffects();
            }

            io::ParsedGltfScene data{};
            std::string error;
            {
                std::vector<u8> bytes;
                if (b64) {
                    if (!decodeBase64Any(*b64, bytes) || bytes.empty())
                        return {false, "Invalid base64 glTF/GLB payload", {}, "INVALID_ARGUMENT"};
                } else {
                    std::string readErr;
                    if (meshes && state->fileRuntime && state->fileRuntime->readFileBytes(*url, bytes, readErr)) {
                        // loaded via host file runtime
                    } else if (!meshes && state->effects) {
                        auto* fx = state->effects;
                        const u32 slot = fx->nextRequestSlot();
                        if (auto* rep = fx->replyFor(slot)) {
                            if (!rep->ok) {
                                return {false, rep->errorMessage.empty() ? ("Failed to open glTF/GLB skeleton file: " + *url) : rep->errorMessage,
                                        EntityId::invalid(), staticErrorCode(rep->errorCode)};
                            }
                            bytes = std::move(rep->blob);
                        } else {
                            fx->queueRequest(slot, reply::record({
                                {"inspectOnly", true}, {"url", *url}
                            }));
                            return CommandResult::suspendForHostEffects();
                        }
                    } else {
                        return {false, "Failed to open glTF/GLB skeleton file: " + *url, {}, "NOT_FOUND"};
                    }
                }
                io::GltfDecodeOptions opts{};
                opts.units = 1;
                opts.allowSkeletonOnly = id || (inspect && *inspect);
                if (!io::decodeGltfWeb(bytes, {}, data, &error, opts))
                    return {false, error.empty() ? "Failed to decode glTF skeleton" : error, {}, "INVALID_ARGUMENT"};
            }
            const auto& sk = data.skeletonData;
            if (sk.skins.empty()) return {false, "glTF/GLB contains no skins", {}, "INVALID_ARGUMENT"};
            if (inspect && *inspect) {
                auto skins = reply::array(), anims = reply::array(), sources = reply::array();
                for (const auto& s : sk.skins) {
                    auto joints = reply::array();
                    for (i32 i : s.joints) reply::item(joints, size_t(i) < sk.nodes.size() && !sk.nodes[i].name.empty()
                        ? sk.nodes[i].name : "Node " + std::to_string(i));
                    reply::item(skins, reply::record({{"index", s.index}, {"name", s.name}, {"jointCount", s.joints.size()},
                                                      {"joints", std::move(joints)}}));
                }
                for (const auto& a : sk.animations)
                    reply::item(anims, reply::record({{"index", a.index}, {"name", a.name}, {"duration", a.duration},
                                                      {"channels", a.channels.size()}}));
                for (const auto& sm : sk.skinnedMeshes) {
                    if (size_t(sm.meshIndex) >= data.meshes.size()) continue;
                    const auto& mesh = data.meshes[sm.meshIndex];
                    reply::item(sources, reply::record({{"name", sm.name}, {"skinIndex", sm.skinIndex},
                        {"vertices", mesh.positions.size()/3}, {"triangles", mesh.indices.size()/3}}));
                }
                return CommandResult::fields({{"skins", std::move(skins)}, {"animations", std::move(anims)},
                                              {"skinnedMeshes", std::move(sources)}});
            }

            io::GltfSkeletonImport req;
            req.target = id ? *id : EntityId::invalid();
            const f64 skin = readDouble(args, "skin", 0), clip = readDouble(args, "animation", 0);
            if (!(skin >= 0 && skin < sk.skins.size() && std::floor(skin) == skin &&
                  clip >= 0 && (clip == 0 || clip < sk.animations.size()) && std::floor(clip) == clip))
                return {false, "Invalid skeleton skin or animation index", {}, "INVALID_ARGUMENT"};
            req.skinIndex = static_cast<size_t>(skin);
            req.animationIndex = static_cast<size_t>(clip);
            req.clearExisting = clear && *clear;
            const auto* anim = sk.animations.empty() ? nullptr : &sk.animations[req.animationIndex];
            req.timing.keyframes = !mode || *mode == "keyframes";
            req.timing.duration = anim && anim->duration > 0 ? anim->duration : 1;
            req.timing.samples = readDouble(args, "samples", 0);
            req.timing.fps = readDouble(args, "fps", 60);
            req.timing.frameStart = readDouble(args, "frameStart", 0);
            req.timing.frameEnd = readDouble(args, "frameEnd", -1);
            if (const ValueArgument times{args, "times"}; times) {
                const auto& a = times.value();
                if (a.kind != FrameValue::Kind::Array) return {false, "Invalid skeleton sample times", {}, "INVALID_ARGUMENT"};
                for (const auto& t : a.arrayVal) req.times.push_back(t.asNumber(-1));
            }
            if (id) {
                const auto* quad = scene.quadPatchTag(*id);
                if (quad) return {false, "Morph requires an editable source mesh", {}, "UNSUPPORTED"};
            }
            if (!meshes) return {false, "Skeleton import needs mesh storage", {}, "UNAVAILABLE"};
            auto& dest = *meshes;
            JobSystem jobs(1);
            auto run = [&] { return io::importSkeleton(data, name ? *name : "skeleton.glb", scene, dest, jobs, req, &error); };
            if (id) {
                auto commit = prepareMorphUndo(scene, *id, meshes, true);
                if (!run()) return {false, error, {}, "INVALID_ARGUMENT"};
                if (meshes) scene.publishCad(*meshes);
                commit("Import Skeleton Morph");
            } else if (!run()) return {false, error, {}, "INVALID_ARGUMENT"};
            const auto& tag = *scene.morphTag(req.target);
            auto poses = reply::array();
            for (size_t i = req.firstPose; i < tag.poses.size(); ++i) {
                const auto& p = tag.poses[i];
                reply::item(poses, reply::record({{"id", p.id}, {"name", p.name},
                                                   {"deltas", p.deltas.size()+p.handleDeltas.size()}}));
            }
            return CommandResult::fields({{"id", scene.guids()[scene.toDense(req.target)].toHex()},
                {"domain", tag.isSplineDomain ? "spline" : "polygon"}, {"mode", req.timing.keyframes ? "keyframes" : "poses"},
                {"animation", anim && !anim->name.empty() ? anim->name.c_str() : nullptr},
                {"duration", req.timing.duration}, {"poseCount", tag.poses.size()-req.firstPose},
                {"poses", std::move(poses)}, {"frames", reply::list(req.frames)}}, req.target);
        });

    auto formatPhysicsInspect = [](EntityId id, std::string_view guidHex,
                                   const physics_edit::PhysicsConfigMm& cfg,
                                   reply::Value configVal,
                                   const physics_edit::PhysicsMassSummary& counts,
                                   bool initialized, size_t particles, u64 simStep,
                                   f64 kineticMm, f64 maxDispMm, size_t colliderCount) -> CommandResult {
        reply::Value ground;
        if (cfg.hasGroundY) reply::assign(ground, cfg.groundYMm);
        return CommandResult::fields({{"id", guidHex},
            {"config", std::move(configVal)},
            {"version", cfg.version}, {"enabled", cfg.enabled}, {"initialized", initialized},
            {"particles", particles}, {"vertexCount", counts.vertexCount}, {"dynamicVertices", counts.dynamicVertices},
            {"pinnedVertices", counts.pinnedVertices}, {"step", simStep}, {"kineticEnergy", kineticMm},
            {"maxDisplacement", maxDispMm}, {"substeps", cfg.substeps},
            {"defaultMass", cfg.defaultMass}, {"damping", cfg.damping}, {"stiffness", cfg.stiffness},
            {"bendStiffness", cfg.bendStiffness}, {"followStiffness", cfg.followStiffness}, {"groundY", std::move(ground)},
            {"colliders", colliderCount},
            {"gravity", reply::xyz(cfg.gravityMm)}}, id);
    };

    auto buildPhysicsInspectResult = [&scene, formatPhysicsInspect](EntityId id, const SplinePhysicsTag& pt) -> CommandResult {
        const EntityId splineSrc = scene.resolveSplineSource(id);
        const auto* sd = splineSrc.isValid() ? scene.splineData(splineSrc) : nullptr;
        std::vector<std::string> fallback;
        std::vector<std::string_view> vertIds;
        nativePhysicsIds(sd, sd ? sd->cage.vertices.size() : pt.particleCount(), vertIds, fallback);
        const auto cfg = physics_edit::configuration(pt, vertIds);
        const auto counts = physics_edit::summarizePhysicsCounts(cfg, vertIds);
        return formatPhysicsInspect(id, scene.guids()[scene.toDense(id)].toHex(), cfg,
                                    hash::physicsConfig(scene, id, pt, 1000.0), counts,
                                    pt.initialized, pt.particleCount(), pt.simStep,
                                    pt.lastKinetic * 1e6, pt.lastMaxDisp * 1000.0,
                                    pt.colliders.size() + pt.colliderEntityGuids.size());
    };

    auto buildHostPhysicsInspectResult = [formatPhysicsInspect](EntityId id, std::string_view guidHex,
                                                                const FrameValue& data) -> CommandResult {
        const auto* cfgVal = data.findKey("config");
        if (!cfgVal) return {false, "Missing physics metadata", {}, "INVALID_ARGUMENT"};
        std::optional<physics_edit::PhysicsConfigMm> cfgOpt;
        if (cfgVal->kind != FrameValue::Kind::Null && cfgVal->kind != FrameValue::Kind::Undefined) {
            std::string err;
            if (!hash::readPhysicsConfig(*cfgVal, cfgOpt.emplace(), err)) {
                return {false, err, {}, "INVALID_ARGUMENT"};
            }
        }
        std::vector<std::string_view> vertIds;
        if (!hash::physicsVertexIds(data.findKey("vertices"), vertIds)) {
            return {false, "Missing physics vertex IDs", {}, "INVALID_ARGUMENT"};
        }
        const bool initialized = cfgOpt.has_value() && data.getBool("initialized", false);
        const f64 partRaw = data.getNumber("particles", 0.0);
        const size_t particles = (cfgOpt.has_value() && std::isfinite(partRaw) && partRaw >= 0.0)
            ? static_cast<size_t>(partRaw) : 0u;
        const f64 stepRaw = data.getNumber("step", 0.0);
        const u64 simStep = (cfgOpt.has_value() && std::isfinite(stepRaw) && stepRaw >= 0.0)
            ? static_cast<u64>(stepRaw) : 0ull;
        const f64 kinetic = cfgOpt.has_value() ? data.getNumber("kineticEnergy", 0.0) : 0.0;
        const f64 maxDisp = cfgOpt.has_value() ? data.getNumber("maxDisplacement", 0.0) : 0.0;
        if (cfgOpt) {
            const auto counts = physics_edit::summarizePhysicsCounts(*cfgOpt, vertIds);
            return formatPhysicsInspect(id, guidHex, *cfgOpt, hash::physicsConfig(*cfgOpt), counts,
                                        initialized, particles, simStep, kinetic, maxDisp, cfgOpt->colliders.size());
        }
        physics_edit::PhysicsConfigMm def{};
        def.enabled = false;
        const auto counts = physics_edit::summarizePhysicsCounts(def, vertIds);
        return formatPhysicsInspect(id, guidHex, def, FrameValue::makeNull(), counts,
                                    false, 0u, 0ull, 0.0, 0.0, 0u);
    };

    bus.registerCommand(Operation::PhysicsInspect,
        [&scene, meshes, state, buildPhysicsInspectResult, buildHostPhysicsInspectResult](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!meshes && state->effects) {
                if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive", {}, "NOT_FOUND"};
                const u32 sl = scene.toDense(id);
                const EntityKind ek = scene.kinds()[sl];
                if (ek != EntityKind::Spline && ek != EntityKind::SplinePatch) {
                    return {false, "Physics requires an editable spline or spline_patch", {}, "UNSUPPORTED"};
                }
                const std::string ownerHex = scene.guids()[sl].toHex();
                auto* fx = state->effects;
                const u32 slot = fx->nextRequestSlot();
                auto* rep = fx->replyFor(slot);
                if (!rep) {
                    fx->queueRequest(slot, reply::record({
                        {"phase", "query"},
                        {"id", ownerHex},
                    }));
                    return CommandResult::suspendForHostEffects();
                }
                if (!rep->ok) return finishHostReply(*rep);
                return buildHostPhysicsInspectResult(id, ownerHex, rep->data);
            }
            const auto* pt = (id.isValid() && scene.isAlive(id)) ? scene.physicsTag(id) : nullptr;
            if (!pt) return {false, "Entity has no SplinePhysicsTag"};
            return buildPhysicsInspectResult(id, *pt);
        });

    bus.registerCommand(Operation::PhysicsReset,
        [&scene, meshes, state, buildPhysicsInspectResult, buildHostPhysicsInspectResult](const CommandArgs& args) -> CommandResult {
            const auto* idArg = CommandBus::getArg<EntityId>(args, "id");
            if (!meshes && state->effects) {
                auto* fx = state->effects;
                if (idArg && idArg->isValid()) {
                    const EntityId id = *idArg;
                    if (!scene.isAlive(id)) return {false, "Entity not alive", {}, "NOT_FOUND"};
                    const u32 sl = scene.toDense(id);
                    const EntityKind ek = scene.kinds()[sl];
                    if (ek != EntityKind::Spline && ek != EntityKind::SplinePatch) {
                        return {false, "Physics requires an editable spline or spline_patch", {}, "UNSUPPORTED"};
                    }
                    const std::string ownerHex = scene.guids()[sl].toHex();
                    const u32 slot = fx->nextRequestSlot();
                    auto* rep = fx->replyFor(slot);
                    if (!rep) {
                        fx->queueRequest(slot, reply::record({
                            {"phase", "apply"},
                            {"id", ownerHex},
                        }));
                        return CommandResult::suspendForHostEffects();
                    }
                    if (!rep->ok) return finishHostReply(*rep);
                    auto res = buildHostPhysicsInspectResult(id, ownerHex, rep->data);
                    if (res.ok) res.message = "Physics reset to rest cage";
                    return res;
                }
                const u32 slot = fx->nextRequestSlot();
                auto* rep = fx->replyFor(slot);
                if (!rep) {
                    fx->queueRequest(slot, reply::record({{"phase", "apply"}}));
                    return CommandResult::suspendForHostEffects();
                }
                if (!rep->ok) return finishHostReply(*rep);
                const auto* resetVal = rep->data.findKey("reset");
                if (!resetVal || !resetVal->isArray()) {
                    return {false, "Missing physics reset list", {}, "INVALID_ARGUMENT"};
                }
                auto resetIds = reply::array(resetVal->arrayVal.size());
                for (const auto& el : resetVal->arrayVal) {
                    if (el.isString()) reply::item(resetIds, el.strVal);
                }
                auto res = CommandResult::fields({{"reset", std::move(resetIds)}});
                res.message = "Physics reset to rest cage";
                return res;
            }
            if (!idArg || !idArg->isValid()) {
                auto resetIds = reply::array();
                for (u32 sl = 0u; sl < scene.count(); ++sl) {
                    const EntityId eid = scene.entityIds()[sl];
                    if (scene.physicsTag(eid)) {
                        const auto h = scene.guids()[sl].toHex();
                        reply::item(resetIds, h);
                    }
                }
                scene.restoreAllSplinePhysicsToRest();
                if (meshes) scene.publishCad(*meshes);

                auto res = CommandResult::fields({{"reset", std::move(resetIds)}});
                res.message = "Physics reset to rest cage";
                return res;
            }
            const EntityId id = *idArg;
            auto* pt = scene.isAlive(id) ? scene.physicsTag(id) : nullptr;
            const EntityId src = scene.resolveSplineSource(id);
            auto* sd = src.isValid() ? scene.splineDataMut(src) : nullptr;
            if (!pt || !sd) return {false, "Entity requires Spline/SplinePatch + SplinePhysicsTag"};
            pt->restoreToRest(sd->cage);
            scene.markCadDirty();
            if (meshes) scene.publishCad(*meshes);

            auto res = buildPhysicsInspectResult(id, *pt);
            res.message = "Physics reset to rest cage";
            return res;
        });

    bus.registerCommand(Operation::PhysicsSetMasses,
        [&scene, meshes, state, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            auto* host = meshes ? nullptr : state->effects;
            PhysicsEdit edit{scene.guids()[scene.toDense(id)]};
            const SplineNodeData* sd = nullptr;
            std::vector<std::string> fallback;
            if (host) {
                if (auto result = edit.read(*host, true)) return std::move(*result);
            } else {
                const EntityId source = scene.resolveSplineSource(id);
                sd = source.isValid() ? scene.splineData(source) : nullptr;
                if (!sd) return {false, "Physics requires a spline cage", {}, "UNSUPPORTED"};
                nativePhysicsIds(sd, sd->cage.vertices.size(), edit.vertices, fallback);
                if (const auto* tag = scene.physicsTag(id))
                    edit.before = physics_edit::configuration(*tag, edit.vertices);
            }

            physics_edit::PhysicsMassPatch patch{};
            if (const auto* rep = CommandBus::getArg<bool>(args, "replace"); rep && *rep) patch.replace = true;
            if (args.contains("defaultMass")) {
                patch.hasDefaultMass = true;
                patch.defaultMass = readDouble(args, "defaultMass", -1.0);
            }
            std::string err;
            if (const ValueArgument input{args, "masses"}; input && !input.emptyText() &&
                !hash::readPhysicsMasses(input.value(), patch.masses, err))
                return {false, err, {}, "INVALID_ARGUMENT"};

            physics_edit::PhysicsConfigPlan plan{};
            const auto st = physics_edit::planPhysicsSetMasses(edit.before, edit.vertices, patch, plan, &err);
            if (st != physics_edit::Status::Ok && st != physics_edit::Status::NoOp)
                return {false, err, {}, physics_edit::statusErrorCode(st)};
            if (host) return edit.publish(*host, st, plan);
            if (st == physics_edit::Status::NoOp) return {true, "Updated physics masses", id};

            const Guid128 targetGuid = edit.owner;
            const auto* tag = scene.physicsTag(id);
            const std::optional<SplinePhysicsTag> beforeTag = tag ? std::optional(*tag) : std::nullopt;
            auto& pt = scene.ensurePhysicsTag(id);
            pt.vertexMass = plan.next.defaultMass;
            pt.namedMasses = std::move(plan.next.masses);
            if (pt.namedMasses.empty()) pt.vertexMasses.clear();
            else pt.syncNamedMasses(sd->cage);
            const SplinePhysicsTag afterTag = pt;
            HistoryCustomOp op{};
            op.approxBytes = 512u;
            op.sceneUndoFn = [targetGuid, beforeTag](SceneStore& self) {
                if (EntityId eid = self.findByGuid(targetGuid); eid.isValid()) {
                    if (beforeTag) self.ensurePhysicsTag(eid) = *beforeTag;
                    else self.removePhysicsTag(eid);
                }
            };
            op.sceneRedoFn = [targetGuid, afterTag](SceneStore& self) {
                if (EntityId eid = self.findByGuid(targetGuid); eid.isValid()) {
                    self.ensurePhysicsTag(eid) = afterTag;
                }
            };
            scene.commitHistory(HistoryEntry{"Set Physics Masses", {std::move(op)}});
            return {true, "Updated physics masses", id};
        });

    bus.registerCommand(Operation::PhysicsStep,
        [&scene, meshes, state, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId onlyId = CommandBus::getArg<EntityId>(args, "id") ? *CommandBus::getArg<EntityId>(args, "id") : EntityId::invalid();
            const i64 reqSteps = CommandBus::getArg<i64>(args, "steps") ? *CommandBus::getArg<i64>(args, "steps") : 1;
            const f64 dt = readDouble(args, "dt", 1.0 / 60.0);
            if (reqSteps < 1 || reqSteps > TimelineState::maxExactFrame || !(dt > 0) || !std::isfinite(dt))
                return {false, "Expected exact positive steps and finite dt", {}, "INVALID_ARGUMENT"};
            if (!meshes && state->effects) return requestHost(*state, [&] {
                auto request = reply::record({{"steps", reqSteps}, {"dt", dt}});
                if (onlyId.isValid()) reply::field(request, "id", scene.guids()[scene.toDense(onlyId)].toHex());
                return request;
            });
            struct Target {
                EntityId id, source;
                std::optional<SplinePhysicsTag> tag;
                std::vector<Vec3d> pose;
            };
            std::vector<Target> targets;
            auto add = [&](EntityId id) {
                const auto* pt = scene.physicsTag(id);
                if (!pt || !pt->enabled) return;
                const EntityId source = scene.resolveSplineSource(id);
                if (source.isValid()) targets.push_back({id, source, {}, {}});
            };
            if (onlyId.isValid()) add(onlyId);
            else for (const auto id : scene.entityIds()) add(id);
            if (targets.empty()) return {false, "No enabled physics spline targets found", {}, "INVALID_ARGUMENT"};
            // A single step already uses scratch storage until success. For
            // interacting targets or multiple frames, preserve only cage state.
            const bool rollback = reqSteps > 1 || targets.size() > 1;
            for (auto& t : targets) {
                const auto* pt = scene.physicsTag(t.id);
                physics_edit::PhysicsStepPlan stepPlan{};
                std::string stepErr;
                const auto stepSt = physics_edit::planPhysicsStep(pt->simStep, pt->enabled, static_cast<f64>(reqSteps), dt, stepPlan, &stepErr);
                if (stepSt != physics_edit::Status::Ok)
                    return {false, stepErr, {}, physics_edit::statusErrorCode(stepSt)};
                if (rollback || !pt->initialized) t.tag = *pt;
                if (!rollback) continue;
                const auto& cage = scene.splineData(t.source)->cage;
                t.pose.reserve(cage.vertices.size() + 2 * cage.segments.size());
                for (const auto& v : cage.vertices) t.pose.push_back(v.pos);
                for (const auto& s : cage.segments) { t.pose.push_back(s.ha); t.pose.push_back(s.hb); }
            }
            std::vector<u32> reb;
            PhysicsProgress progress{SceneStore::physicsCheckpoint};
            i64 stepped = 0;
            while (stepped < reqSteps) {
                progress.stationary = targets.size() == 1;
                const bool okStep = scene.stepSplinePhysics(dt, meshes, reb, {}, onlyId, &progress);
                if (!okStep) {
                    for (auto& t : targets) {
                        if (t.tag) *scene.physicsTag(t.id) = std::move(*t.tag);
                        if (t.pose.empty()) continue;
                        auto& cage = scene.splineDataMut(t.source)->cage;
                        auto it = t.pose.begin();
                        for (auto& v : cage.vertices) v.pos = *it++;
                        for (auto& s : cage.segments) { s.ha = *it++; s.hb = *it++; }
                    }
                    if (rollback && meshes) scene.evaluateCadGenerators(*meshes, reb);
                    if (progress.cancelled) return {false, "Physics cancelled", {}, "CANCELLED"};
                    return {false, "Invalid physics state or numeric overflow", {}, "INVALID_ARGUMENT"};
                }
                ++stepped;
                if (progress.stationary) {
                    scene.physicsTag(targets.front().id)->simStep += static_cast<u64>(reqSteps - stepped);
                    stepped = reqSteps;
                }
            }

            if (onlyId.isValid() && scene.isAlive(onlyId)) {
                if (const auto* pt = scene.physicsTag(onlyId))
                    return CommandResult::fields({{"steps", stepped}, {"step", pt->simStep},
                        {"dynamicVertices", pt->lastDynamicVerts}, {"pinnedVertices", pt->lastPinnedVerts},
                        {"kineticEnergy", pt->lastKinetic * 1e6}, {"maxDisplacement", pt->lastMaxDisp * 1000.0}});
            }
            return CommandResult::fields({{"steps", stepped}});
        });
}

} // namespace frame::editor::ai_detail

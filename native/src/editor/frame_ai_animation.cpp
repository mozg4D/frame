#include "frame_ai_internal.hpp"
#include "editor/animation_edit.hpp"
#include "geometry/cage_resolver.hpp"
#include "core/expansion_budget.hpp"

#include <algorithm>
#include <bit>
#include <limits>
#include <numeric>

namespace frame::editor::ai_detail {

namespace {
struct UvCell {
    std::string key;
    std::vector<u32> vertices;
};

// Resolve source cells before tessellation. Generated triangles may belong to
// a viewport LOD and cannot supply stable corner order or cell identifiers.
static bool patchCells(SceneStore& scene, EntityId id, SceneStore::ProfileSurface& profile, std::vector<UvCell>& cells) {
    if (!scene.buildGeneratorCage(id, profile, SceneStore::ProfilePurpose::Inspect)) return false;
    auto& cage = profile.cage;
    rescaleSplineCage(cage, 1000);
    auto add = [&](const auto& faces) {
        cells.reserve(faces.size());
        std::vector<std::string> ids;
        for (const auto& face : faces) {
            if (face.loops.empty() || face.loops.front().size() < 2) return false;
            auto& cell = cells.emplace_back();
            ids.clear();
            for (const auto& ref : face.loops.front()) {
                if (ref.edge >= cage.segments.size()) return false;
                const auto& edge = cage.segments[ref.edge];
                const u32 v = ref.reversed ? edge.b : edge.a;
                if (v >= cage.vertices.size()) return false;
                cell.vertices.push_back(v);
                ids.push_back(edge.id.empty() ? "e" + std::to_string(ref.edge) : edge.id);
            }
            std::sort(ids.begin(), ids.end());
            for (const auto& key : ids) {
                if (!cell.key.empty()) cell.key += '|';
                cell.key += key;
            }
        }
        return !cells.empty();
    };
    if (!cage.sourceCells.empty()) return add(cage.sourceCells);
    cage_resolver::ResolveResult resolved;
    return cage_resolver::resolveCage(cage, {}, resolved, nullptr) && add(resolved.fills);
}

static bool uvSubset(const CommandArgs& args, const char* key, size_t count, std::vector<u32>& out) {
    if (ValueArgument arg{args, key}; arg) {
        const auto& list = arg.value();
        if (!list.isArray()) return false;
        std::vector<i64> raw;
        raw.reserve(list.arrayVal.size());
        for (const auto& item : list.arrayVal) {
            const f64 i = item.asNumber(-1);
            if (!item.isNumber() || !std::isfinite(i) || std::floor(i) != i) return false;
            raw.push_back(static_cast<i64>(i));
        }
        std::string err;
        return uv::validateUvSubset(raw, static_cast<u32>(count), false, out, err) == uv::Status::Ok;
    }
    out.resize(count);
    std::iota(out.begin(), out.end(), 0u);
    return true;
}

static const TextureAssetRecord* uvTexture(const SceneStore& scene, EntityId id) {
    u32 material = scene.effectiveMaterialId(id);
    for (EntityId owner = id; scene.isAlive(owner); owner = scene.parentOf(owner)) {
        if (const auto* tags = scene.materialTags(owner); tags && !tags->empty()) {
            material = tags->back().materialId;
            break;
        }
    }
    if (material >= scene.materials().size()) return nullptr;
    const u32 asset = scene.materials()[material].mapAssets[kMapColor];
    return asset < scene.textureAssets().size() ? &scene.textureAssets()[asset] : nullptr;
}

static reply::Value uvTextureInfo(const SceneStore& scene, EntityId id) {
    const auto* asset = uvTexture(scene, id);
    if (!asset) return {};
    return reply::record({{"uid", asset->uid.toHex()}, {"width", asset->width}, {"height", asset->height},
        {"tier", nullptr}, {"atlasWidth", 0}, {"atlasHeight", 0}, {"hasAlpha", nullptr}});
}

static bool measurePatch(uv_tools::LoopStats& stats, const PatchUvTable* table, const std::vector<UvCell>& cells) {
    if (!table) return true;
    std::vector<std::span<const Vec2d>> loops;
    ExpansionBudget heap{ExpansionBudget::available()};
    if (cells.size() > loops.max_size() || !heap.take(cells.size() * sizeof(loops.front()))) return false;
    loops.reserve(cells.size());
    for (size_t i = 0; i < cells.size(); ++i) loops.push_back(table->loop(i, cells[i].key));
    return uv_tools::measureUv(stats, {}, loops, heap.remaining);
}

static void patchStats(reply::Value& out, const uv_tools::LoopStats& s) {
    reply::field(out, "bounds", reply::record({{"min", reply::numbers(s.min.x, s.min.y)}, {"max", reply::numbers(s.max.x, s.max.y)}}));
    reply::field(out, "uvArea", s.area);
    reply::field(out, "flippedCount", s.flipped);
    reply::field(out, "outOfUnitRangeCount", s.outside);
    reply::field(out, "islandCount", s.islands);
}

static CommandResult patchCommand(SceneStore& scene, EntityId id, const CommandArgs& args, Operation op,
    uv_tools::UvFaces projection = {}, const std::function<bool(std::span<Vec2d>)>& transform = {},
    FrameAiSessionState* state = nullptr, bool hasMeshes = true) {
    const auto hash = scene.guids()[scene.toDense(id)].toHex();
    const auto* current = scene.splinePatchParams(id);
    const auto* table = current && current->hasPatchUV ? &current->patchUV : nullptr;
    if (op == Operation::UvSet) {
        if (const auto* remove = CommandBus::getArg<bool>(args, "remove"); remove && *remove) {
            if (args.contains("cells") || args.contains("triangles"))
                return {false, "remove cannot be combined with cells or triangles", {}, "INVALID_ARGUMENT"};
            if (table) {
                auto next = *current;
                next.hasPatchUV = false;
                next.patchUV = {};
                scene.setSplinePatchParams(id, next, true);
                if (!hasMeshes && state && state->effects) {
                    state->effects->emitPostEffect(HostEffectKind::CadPublish, reply::record({
                        {"owners", reply::list(std::array<std::string, 1>{hash})},
                        {"forceFullLod", false}
                    }));
                }
            }
            return CommandResult::fields({{"id", hash}, {"hasUV", false}}, id);
        }
        if (!args.contains("cells")) return {false, "spline_patch requires cells", {}, "INVALID_ARGUMENT"};
    }
    SceneStore::ProfileSurface profile;
    std::vector<UvCell> cells;
    if (!patchCells(scene, id, profile, cells)) return {false, "Spline patch has no resolved cells", {}, "NOT_READY"};
    const auto& vertices = profile.cage.vertices;
    if (op == Operation::UvInspect) {
        const auto* maxItems = CommandBus::getArg<i64>(args, "maxItems");
        if (maxItems && *maxItems < 1) return {false, "maxItems must be positive", {}, "INVALID_ARGUMENT"};
        auto result = CommandResult::fields({{"id", hash}, {"objectType", "spline_patch"}, {"domain", "patch"},
            {"hasUV", table != nullptr}, {"tagUid", nullptr}, {"cellCount", cells.size()}, {"texture", uvTextureInfo(scene, id)}}, id);
        auto& root = result.value->root;
        if (table && table->uid.isValid()) reply::assign(*root.findKeyMut("tagUid"), table->uid.toHex());
        uv_tools::LoopStats stats;
        if (!measurePatch(stats, table, cells)) return {false, "Invalid UV coordinates or insufficient memory for statistics", {}, "INVALID_ARGUMENT"};
        patchStats(root, stats);
        if (const auto* include = CommandBus::getArg<bool>(args, "includeCells"); include && *include) {
            const size_t n = maxItems ? std::min(cells.size(), static_cast<size_t>(*maxItems)) : cells.size();
            auto& rows = reply::field(root, "cells", reply::array(n));
            for (size_t i = 0; i < n; ++i) {
                const auto& cell = cells[i];
                auto names = reply::array(cell.vertices.size());
                for (const auto v : cell.vertices)
                    reply::item(names, vertices[v].id.empty() ? "v" + std::to_string(v) : vertices[v].id);
                reply::Value uv;
                if (table) for (auto p : table->loop(i, cell.key)) {
                    if (!uv.isArray()) uv = reply::array(cell.vertices.size());
                    reply::item(uv, reply::numbers(p.x, p.y));
                }
                reply::item(rows, reply::record({{"index", i}, {"edgeKey", cell.key}, {"sides", cell.vertices.size()},
                    {"vertices", std::move(names)}, {"uv", std::move(uv)}}));
            }
        }
        return result;
    }
    std::vector<u32> selected, counts;
    std::vector<Vec2d> coords;
    if (op == Operation::UvSet) {
        const ValueArgument arg{args, "cells"};
        const auto& entries = arg.value();
        if (!entries.isArray() || entries.arrayVal.empty()) return {false, "cells must not be empty", {}, "INVALID_ARGUMENT"};
        std::unordered_map<std::string_view, u32> keys;
        for (const auto& entry : entries.arrayVal) {
            size_t i = cells.size();
            if (const auto* index = entry.findKey("index")) {
                const f64 n = index->asNumber(-1);
                if (index->isNumber() && n >= 0 && n < cells.size() && std::floor(n) == n) i = static_cast<size_t>(n);
            } else if (const auto* key = entry.findKey("edgeKey"); key && key->isString()) {
                if (keys.empty()) for (u32 k = 0; k < cells.size(); ++k) keys[cells[k].key] = k;
                if (const auto it = keys.find(key->strVal); it != keys.end()) i = it->second;
            }
            if (i == cells.size()) return {false, "Unknown spline patch cell", {}, "INVALID_ARGUMENT"};
            const auto* points = entry.findKey("uv");
            if (!points || !points->isArray() || points->arrayVal.size() != cells[i].vertices.size())
                return {false, "UV corner count does not match the cell", {}, "INVALID_ARGUMENT"};
            for (const auto& p : points->arrayVal) {
                if (!p.isArray() || p.arrayVal.size() != 2 || !p.arrayVal[0].isNumber() || !p.arrayVal[1].isNumber())
                    return {false, "UV coordinates must be [u,v] pairs", {}, "INVALID_ARGUMENT"};
                const Vec2d uv{p.arrayVal[0].asNumber(NAN), p.arrayVal[1].asNumber(NAN)};
                if (!std::isfinite(static_cast<f32>(uv.x)) || !std::isfinite(static_cast<f32>(uv.y)))
                    return {false, "UV coordinates overflow finite Float32 range", {}, "INVALID_ARGUMENT"};
                coords.push_back(uv);
            }
            selected.push_back(static_cast<u32>(i));
            counts.push_back(static_cast<u32>(points->arrayVal.size()));
        }
    } else {
        if (!uvSubset(args, "cells", cells.size(), selected)) return {false, "Invalid cell index", {}, "INVALID_ARGUMENT"};
        if (op == Operation::UvUnwrap) {
            std::vector<Vec3d> corners;
            for (const auto i : selected) {
                counts.push_back(static_cast<u32>(cells[i].vertices.size()));
                for (auto v : cells[i].vertices) corners.push_back(vertices[v].pos);
            }
            projection.counts = counts;
            projection.corners = corners;
            coords.resize(corners.size());
            if (!uv_tools::projectUvFaces(projection, {}, coords)) return {false, "Invalid UV projection", {}, "INVALID_ARGUMENT"};
        } else {
            if (!table) return {false, "Spline patch has no UV tag", {}, "INVALID_ARGUMENT"};
            for (const auto i : selected) {
                const auto loop = table->loop(i, cells[i].key);
                counts.push_back(static_cast<u32>(loop.size()));
                coords.insert(coords.end(), loop.begin(), loop.end());
            }
            if (!transform(coords)) return {false, "UV transform produced non-finite coordinates", {}, "INVALID_ARGUMENT"};
        }
    }
    auto next = current ? *current : SplinePatchParams{};
    auto& uv = next.patchUV;
    uv.byIndex.resize(cells.size());
    bool changed = false;
    size_t at = 0;
    for (size_t k = 0; k < selected.size(); ++k) {
        const size_t i = selected[k], n = counts[k];
        if (!n) continue;
        const auto old = uv.loop(i, cells[i].key);
        const auto loop = std::span(coords).subspan(at, n);
        at += n;
        if (old.size() == n && std::equal(loop.begin(), loop.end(), old.begin(),
            [](Vec2d p, Vec2d q) { return p.x == q.x && p.y == q.y; })) continue;
        changed = true;
        uv.byIndex[i].assign(loop.begin(), loop.end());
        uv.byKey[cells[i].key] = uv.byIndex[i];
    }
    uv_tools::LoopStats stats;
    if (op != Operation::UvSet && !measurePatch(stats, &uv, cells))
        return {false, "Invalid UV coordinates or insufficient memory for statistics", {}, "INVALID_ARGUMENT"};
    if (changed) {
        if (!uv.uid.isValid()) uv.uid = scene.allocateFreshGuid();
        ++uv.revision;
        next.hasPatchUV = true;
        scene.setSplinePatchParams(id, next, true);
        if (!hasMeshes && state && state->effects) {
            state->effects->emitPostEffect(HostEffectKind::CadPublish, reply::record({
                {"owners", reply::list(std::array<std::string, 1>{hash})},
                {"forceFullLod", false}
            }));
        }
    }
    if (op == Operation::UvSet)
        return CommandResult::fields({{"id", hash}, {"hasUV", true}, {"domain", "patch"}, {"cellCount", cells.size()},
            {"updated", selected.size()}, {"revision", uv.revision}}, id);
    auto result = CommandResult::fields({{"id", hash}, {"domain", "patch"}}, id);
    if (op == Operation::UvUnwrap) {
        const auto* method = CommandBus::getArg<std::string>(args, "method");
        reply::field(result.value->root, "method", method ? *method : "atlas");
        reply::field(result.value->root, "cellCount", selected.size());
    } else reply::field(result.value->root, "transformed", selected.size());
    patchStats(result.value->root, stats);
    return result;
}
} // namespace

void registerAnimationAndUv(CommandBus& bus, SceneStore& scene, std::vector<CanonicalMesh>* meshes,
    const std::shared_ptr<FrameAiSessionState>& state) {
    auto readDouble = makeReadDouble();
    auto resolveEntity = makeResolveEntity(scene);
    auto commitMeshUndo = makeCommitMeshUndo(scene, meshes, state);

    // =========================================================================
    // 7. Animation & Curves (12 canonical tools — exact Web schemas)
    // =========================================================================
    bus.registerCommand(
        {"animation.capture", "Capture PSR keyframes for entity at current frame",
         {{"id", ArgType::EntityId, false}, {"vertices", ArgType::Any, false}}},
        [&scene, meshes, state, resolveEntity](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, HostEffectKind::MorphPolygonOp, "animCapture", args);
            }
            const EntityId id = resolveEntity(args, "id");
            if (!scene.isAlive(id)) return {false, "Select an entity to keyframe"};
            const f64 frame = scene.animation().timeline().currentFrame;
            if (!scene.animation().setEntityPsrKeysWithUndo(scene, id, frame)) return {false, "Failed to set keyframe"};
            return {true, "Keyframed @" + std::to_string(std::llround(frame)), id};
        });

    bus.registerCommand(
        {"animation.inspect", "Inspect timeline range, playhead, FPS, playback state, and tracks",
         {{"id", ArgType::Any, false}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, HostEffectKind::MorphPolygonOp, "animInspect", args);
            }
            const auto& tl = scene.animation().timeline();
            Guid128 filterGuid{};
            if (const auto* eid = CommandBus::getArg<EntityId>(args, "id"); eid && eid->isValid() && scene.isAlive(*eid)) {
                filterGuid = scene.guids()[scene.toDense(*eid)];
            } else if (const auto* sid = CommandBus::getArg<std::string>(args, "id"); sid && !sid->empty()) {
                if (sid->starts_with("mat:")) {
                    if (const auto mg = Guid128::fromHex(sid->substr(4))) filterGuid = *mg;
                } else if (const auto g = Guid128::fromHex(*sid)) {
                    const EntityId e = scene.findByGuid(*g);
                    if (e.isValid() && scene.isAlive(e)) filterGuid = *g;
                }
            }
            const auto& tracks = scene.animation().tracks();
            auto channels = reply::array(filterGuid.isValid() ? 0 : tracks.size());
            for (const auto& tr : tracks) {
                if (filterGuid.isValid() && tr.targetGuid != filterGuid) continue;
                const std::string_view path = tr.channel == AnimChannelKind::CustomProperty && !tr.propertyPath.empty()
                    ? std::string_view(tr.propertyPath) : animChannelName(tr.channel);
                reply::item(channels, reply::record({{"target", tr.targetGuid.toHex()}, {"path", path}, {"keys", tr.keys.size()}}));
            }
            return CommandResult::fields({{"currentFrame", tl.currentFrame}, {"frame", tl.currentFrame},
                {"startFrame", tl.startFrame}, {"endFrame", tl.endFrame}, {"total", tl.endFrame}, {"fps", tl.fps},
                {"playing", tl.playing}, {"loop", tl.loop}, {"tracks", tracks.size()}, {"channels", std::move(channels)}});
        });

    bus.registerCommand(
        {"animation.key", "Set a keyframe on an entity or material channel/path at frame",
         {{"id", ArgType::Any, true}, {"path", ArgType::String, true},
          {"frame", ArgType::Int, true}, {"value", ArgType::Any, true}, {"interpolation", ArgType::String, false}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, HostEffectKind::MorphPolygonOp, "animKey", args);
            }
            EntityId id = EntityId::invalid();
            Guid128 g{};
            bool isMatTarget = false;
            if (const auto* eid = CommandBus::getArg<EntityId>(args, "id")) {
                id = *eid;
                if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
                g = scene.guids()[scene.toDense(id)];
            } else if (const auto* iRaw = CommandBus::getArg<i64>(args, "id")) {
                id = EntityId{static_cast<u32>(*iRaw)};
                if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
                g = scene.guids()[scene.toDense(id)];
            } else if (const auto* sId = CommandBus::getArg<std::string>(args, "id"); sId && !sId->empty()) {
                if (sId->rfind("mat:", 0) == 0) {
                    const auto mg = Guid128::fromHex(sId->substr(4));
                    if (!mg) return {false, "Invalid material UID"};
                    const u32 mid = scene.findMaterialByGuid(*mg);
                    if (mid >= scene.materials().size() || scene.isDefaultMaterial(mid)) {
                        return {false, "Address an editable material"};
                    }
                    g = *mg;
                    isMatTarget = true;
                } else if (auto eg = Guid128::fromHex(*sId)) {
                    id = scene.findByGuid(*eg);
                    if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
                    g = *eg;
                } else {
                    char* ep = nullptr;
                    const unsigned long raw = std::strtoul(sId->c_str(), &ep, 10);
                    if (ep && *ep == '\0') id = EntityId{static_cast<u32>(raw)};
                    if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
                    g = scene.guids()[scene.toDense(id)];
                }
            } else {
                return {false, "id is required"};
            }
            const std::string& path = *CommandBus::getArg<std::string>(args, "path");
            const std::string pLo = toLowerCopy(path);
            const i64 fInt = *CommandBus::getArg<i64>(args, "frame");
            const f64 frame = static_cast<f64>(fInt);

            const bool isPsr = (!isMatTarget && (pLo == "position" || pLo == "rotation" || pLo == "scale"));
            bool hasExplicitInterp = false;
            anim::KeyMode reqMode = isPsr ? anim::KeyMode::Soft : anim::KeyMode::Hard;
            if (const auto* is = CommandBus::getArg<std::string>(args, "interpolation"); is && !is->empty()) {
                const std::string il = toLowerCopy(*is);
                hasExplicitInterp = true;
                if (il == "hard" || il == "linear") reqMode = anim::KeyMode::Hard;
                else if (il == "soft" || il == "cubic" || il == "bezier") reqMode = anim::KeyMode::Soft;
                else if (il == "step") reqMode = anim::KeyMode::Step;
                else return {false, "Invalid interpolation mode: " + *is, {}, "INVALID_ARGUMENT"};
            }

            std::vector<f64> vals;
            if (const auto* d = CommandBus::getArg<f64>(args, "value")) vals.push_back(*d);
            else if (const auto* iv = CommandBus::getArg<i64>(args, "value")) vals.push_back(static_cast<f64>(*iv));
            else if (const auto* v3 = CommandBus::getArg<Vec3d>(args, "value")) {
                vals = {v3->x, v3->y, v3->z};
            } else if (const ValueArgument s{args, "value"}) {
                vals = s.numbers();
            }
            if (vals.empty()) return {false, "value is required", {}, "INVALID_ARGUMENT"};

            if (path.starts_with("morph.") || path.starts_with("tag:")) {
                const auto* mt = scene.morphTag(id);
                const u32 pose = mt ? mt->poseForTrack(path) : kInvalidU32;
                if (pose != kInvalidU32 && (vals.size() != 1 || !mt->weightsRepresentable(pose, vals.front())))
                    return {false, "Morph key exceeds Float32 display range", {}, "INVALID_ARGUMENT"};
                if (pose == kInvalidU32 && path.starts_with("morph."))
                    return {false, "Unknown Morph pose", {}, "INVALID_ARGUMENT"};
            }

            anim_edit::KeyEditRequest keq{};
            keq.op = anim_edit::KeyOp::PutKey;
            keq.dims = isPsr ? 3u : 1u;
            keq.interp = reqMode;
            keq.hasExplicitInterp = hasExplicitInterp;
            keq.isPsr = isPsr;
            keq.psrGroup = (pLo == "position") ? 0u : (pLo == "rotation" ? 1u : 2u);
            keq.isMorphPoseTrack = path.starts_with("pose:");
            keq.morphEditActive = scene.hasActiveMorphEditSession();
            keq.axisMask = isPsr ? 7u : 1u;
            keq.frame = frame;
            keq.endFrame = scene.animation().timeline().endFrame;

            AnimChannelKind targetCh[3]{AnimChannelKind::CustomProperty, AnimChannelKind::CustomProperty, AnimChannelKind::CustomProperty};
            std::string targetProp;
            if (isMatTarget) {
                std::string prop = path;
                if (prop.rfind("material:", 0) == 0) prop.erase(0, 9);
                else if (prop.rfind("mat.", 0) == 0) prop.erase(0, 4);
                if (vals.size() != 1 || !MaterialRecord{}.setNumber(prop, vals[0]))
                    return {false, "Invalid material key", {}, "INVALID_ARGUMENT"};
                if (prop == "h") targetCh[0] = AnimChannelKind::MatHue;
                else if (prop == "rough") targetCh[0] = AnimChannelKind::MatRough;
                else if (prop == "metal") targetCh[0] = AnimChannelKind::MatMetal;
                else if (prop == "opac") targetCh[0] = AnimChannelKind::MatOpac;
                else { targetCh[0] = AnimChannelKind::CustomProperty; targetProp = "mat." + prop; }
            } else if (isPsr) {
                if (vals.size() != 3u) return {false, "PSR key requires a 3-element vector", {}, "INVALID_ARGUMENT"};
                targetCh[0] = (pLo == "position") ? AnimChannelKind::PosX : (pLo == "rotation" ? AnimChannelKind::RotX : AnimChannelKind::SclX);
                targetCh[1] = (pLo == "position") ? AnimChannelKind::PosY : (pLo == "rotation" ? AnimChannelKind::RotY : AnimChannelKind::SclY);
                targetCh[2] = (pLo == "position") ? AnimChannelKind::PosZ : (pLo == "rotation" ? AnimChannelKind::RotZ : AnimChannelKind::SclZ);
                keq.checkPsrWorld = true;
                keq.localMm = scene.localFrames()[scene.toDense(id)].millimetres();
                keq.parentWorldMm = scene.animation().evaluateParentWorldMm(scene, id, frame);
            } else if (path == "param:intensity" && scene.lightParams(id)) {
                if (vals.size() != 1) return {false, "Invalid light intensity", {}, "INVALID_ARGUMENT"};
                keq.hasRangeBounds = true;
                keq.minVal = 0.0;
                keq.maxVal = maxLightPercent;
                targetCh[0] = AnimChannelKind::LightIntensity;
            } else {
                if (const auto* light = scene.lightParams(id)) {
                    if (path == "light.intensity") {
                        if (vals.size() != 1) return {false, "Invalid light key", {}, "INVALID_ARGUMENT"};
                        keq.hasRangeBounds = true; keq.minVal = 0.0; keq.maxVal = maxLightIntensity;
                    } else if (path == "light.radius" || path == "param:angular size") {
                        if (vals.size() != 1) return {false, "Invalid light key", {}, "INVALID_ARGUMENT"};
                        keq.hasRangeBounds = true; keq.minVal = 0.0; keq.maxVal = LightParams::maxRadius(light->kind);
                    } else if (path == "light.temperatureK" || path == "param:temperature K") {
                        if (vals.size() != 1) return {false, "Invalid light key", {}, "INVALID_ARGUMENT"};
                        keq.hasRangeBounds = true; keq.minVal = 1000.0; keq.maxVal = 40000.0;
                    }
                }
                targetCh[0] = AnimChannelKind::CustomProperty;
                targetProp = path;
            }
            for (u32 a = 0; a < keq.dims; ++a) keq.values[a] = vals[a];

            auto& anim = scene.animation();
            std::vector<anim::AxisKey> axes[3];
            for (u32 a = 0; a < keq.dims; ++a) {
                if (const auto* tr = anim.findTrack(g, targetCh[a], targetProp)) {
                    axes[a] = AnimationSystem::toAxisKeys(tr->keys);
                }
            }
            anim_edit::KeyEditResult ker{};
            std::string planErr;
            const auto planSt = anim_edit::planKeyEdit(keq, axes, ker, &planErr);
            if (planSt == anim_edit::Status::NoOp) {
                return CommandResult::fields({{"id", g.toHex()}, {"path", path}, {"frame", fInt}}, id);
            }
            if (planSt != anim_edit::Status::Ok) {
                return {false, planErr, {}, anim_edit::statusErrorCode(planSt)};
            }

            std::vector<AnimationTrack> beforeTracks = anim.tracks();
            const f64 beforeEndFrame = anim.timeline().endFrame;
            std::vector<std::function<void(SceneStore&)>> restoreBefore;
            for (u32 a = 0; a < keq.dims; ++a) {
                if (auto fn = anim.captureUnkeyedAuthoringRestorer(scene, g, targetCh[a], targetProp)) {
                    restoreBefore.push_back(std::move(fn));
                }
            }
            for (u32 a = 0; a < keq.dims; ++a) {
                AnimationTrack* tr = anim.findTrack(g, targetCh[a], targetProp);
                if (!tr) {
                    AnimationTrack nt{};
                    nt.targetGuid = g;
                    nt.channel = targetCh[a];
                    nt.propertyPath = targetProp;
                    anim.tracksMut().push_back(std::move(nt));
                    tr = &anim.tracksMut().back();
                } else {
                    (void)anim.tracksMut();
                }
                tr->keys = AnimationSystem::fromAxisKeys(axes[a]);
                tr->recomputeAutoTangents();
            }
            if (isPsr) {
                auto worldMatSafe = [](const Mat4d& m) -> bool {
                    for (f64 v : m.m) if (!std::isfinite(v)) return false;
                    return SceneFrame::fromMm(m).finite();
                };
                if (!worldMatSafe(anim.evaluateEntityWorldMm(scene, id, frame)) ||
                    !worldMatSafe(anim.evaluateEntityWorldMm(scene, id, anim.timeline().currentFrame))) {
                    anim.tracksMut() = std::move(beforeTracks);
                    anim.timeline().endFrame = beforeEndFrame;
                    return {false, "Animated transform overflows finite range", {}, "INVALID_ARGUMENT"};
                }
            }

            const f64 afterEndFrame = ker.nextEndFrame;
            anim.timeline().endFrame = afterEndFrame;
            std::vector<AnimationTrack> afterTracks = anim.tracks();
            HistoryCustomOp op{};
            op.approxBytes = AnimationSystem::trackSnapshotBytes(beforeTracks) +
                             AnimationSystem::trackSnapshotBytes(afterTracks) +
                             sizeof(op) +
                             restoreBefore.capacity() * (sizeof(std::function<void(SceneStore&)>) + 256u) + 256u;
            op.sceneUndoFn = [b = std::move(beforeTracks), beforeEndFrame,
                              restore = std::move(restoreBefore)](SceneStore& self) {
                self.animation().tracksMut() = b;
                self.animation().timeline().endFrame = beforeEndFrame;
                for (const auto& apply : restore) apply(self);
                self.animation().evaluateIntoScene(self, self.animation().timeline().currentFrame);
            };
            op.sceneRedoFn = [a = std::move(afterTracks), afterEndFrame](SceneStore& self) {
                self.animation().tracksMut() = a;
                self.animation().timeline().endFrame = afterEndFrame;
                self.animation().evaluateIntoScene(self, self.animation().timeline().currentFrame);
            };
            scene.commitHistory(HistoryEntry{"Set Animation Key", {std::move(op)}});
            anim.evaluateIntoScene(scene, anim.timeline().currentFrame);
            JobSystem jobs(1);
            scene.evaluateHierarchy(jobs);
            return CommandResult::fields({{"id", g.toHex()}, {"path", path}, {"frame", fInt}}, id);
        });

    auto applyTimelineTransportCmd = [&scene, state](anim_edit::TransportOp op, bool loopVal, const char* msg) -> CommandResult {
        auto& tl = scene.animation().timeline();
        anim_edit::TimelineClock clock{};
        clock.fps = tl.fps;
        clock.startFrame = tl.startFrame;
        clock.endFrame = tl.endFrame;
        clock.currentFrame = tl.currentFrame;
        clock.flags = (tl.playing ? anim_edit::kClockPlaying : 0u) |
                      (tl.loop ? anim_edit::kClockLoop : 0u) |
                      (scene.hasActiveMorphEditSession() ? anim_edit::kClockMorphEdit : 0u);
        anim_edit::applyTimelineTransport(clock, op, loopVal);
        if (op == anim_edit::TransportOp::Play) scene.animation().resetPlaybackClock();
        else if (op == anim_edit::TransportOp::Pause) scene.animation().stopPlayback();
        tl.playing = (clock.flags & anim_edit::kClockPlaying) != 0u;
        tl.loop    = (clock.flags & anim_edit::kClockLoop) != 0u;
        if (state) {
            ++state->timelineRevision;
            if (state->effects) {
                const char* opStr = (op == anim_edit::TransportOp::Play) ? "play"
                                  : (op == anim_edit::TransportOp::Pause) ? "pause" : "loop";
                state->effects->emitPostEffect(HostEffectKind::AnimTransport, reply::record({
                    {"op", opStr}, {"frame", tl.currentFrame}, {"loop", tl.loop}, {"playing", tl.playing}
                }));
            }
        }
        auto res = CommandResult::fields({
            {"frame", tl.currentFrame}, {"currentFrame", tl.currentFrame},
            {"startFrame", tl.startFrame}, {"endFrame", tl.endFrame},
            {"total", tl.endFrame}, {"fps", tl.fps},
            {"playing", tl.playing}, {"loop", tl.loop}
        });
        res.message = msg;
        return res;
    };

    bus.registerCommand(
        {"animation.loop", "Enable or disable timeline loop playback",
         {{"enabled", ArgType::Bool, true}}},
        [applyTimelineTransportCmd](const CommandArgs& args) -> CommandResult {
            const bool en = *CommandBus::getArg<bool>(args, "enabled");
            return applyTimelineTransportCmd(anim_edit::TransportOp::SetLoop, en, en ? "Loop ON" : "Loop OFF");
        });

    bus.registerCommand({"animation.play", "Start timeline playback", {}},
        [applyTimelineTransportCmd](const CommandArgs&) -> CommandResult {
            return applyTimelineTransportCmd(anim_edit::TransportOp::Play, false, "Playing");
        });
    bus.registerCommand({"animation.pause", "Pause timeline playback", {}},
        [applyTimelineTransportCmd](const CommandArgs&) -> CommandResult {
            return applyTimelineTransportCmd(anim_edit::TransportOp::Pause, false, "Paused");
        });

    bus.registerCommand(
        {"animation.seek", "Seek timeline to frame and evaluate animation",
         {{"frame", ArgType::Int, true}, {"fromFrame", ArgType::Int, false}, {"includeObjects", ArgType::Bool, false}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, HostEffectKind::MorphPolygonOp, "animSeek", args);
            }
            const i64 fInt = *CommandBus::getArg<i64>(args, "frame");
            auto& tl = scene.animation().timeline();
            anim_edit::TimelineClock clock{};
            clock.fps = tl.fps;
            clock.startFrame = tl.startFrame;
            clock.endFrame = tl.endFrame;
            clock.currentFrame = tl.currentFrame;
            clock.flags = (tl.playing ? anim_edit::kClockPlaying : 0u) |
                          (tl.loop ? anim_edit::kClockLoop : 0u) |
                          (scene.hasActiveMorphEditSession() ? anim_edit::kClockMorphEdit : 0u);
            std::optional<f64> fromOpt;
            if (const auto* fromF = CommandBus::getArg<i64>(args, "fromFrame")) fromOpt = static_cast<f64>(*fromF);
            anim_edit::PhysicsClockAction physAction = anim_edit::PhysicsClockAction::None;
            std::string err;
            const auto st = anim_edit::planSeek(clock, static_cast<f64>(fInt), fromOpt, physAction, &err);
            if (st != anim_edit::Status::Ok) {
                return {false, err, {}, anim_edit::statusErrorCode(st)};
            }
            scene.animation().stopPlayback();
            tl.endFrame = clock.endFrame;
            tl.currentFrame = clock.currentFrame;
            if (physAction == anim_edit::PhysicsClockAction::ResetAtZero) {
                scene.restoreAllSplinePhysicsToRest();
            }
            scene.animation().evaluateIntoScene(scene, clock.currentFrame);
            if (meshes) {
                scene.animation().evaluatePointDeforms(scene, *meshes, clock.currentFrame);
                if (physAction == anim_edit::PhysicsClockAction::ResetAtZero && scene.hasActivePhysics()) {
                    scene.publishCad(*meshes);
                }
            } else if (state && state->effects) {
                state->effects->emitPostEffect(HostEffectKind::AnimEvaluatePointDeforms, reply::record({
                    {"frame", clock.currentFrame},
                    {"forcePublish", physAction == anim_edit::PhysicsClockAction::ResetAtZero && scene.hasActivePhysics()}
                }));
            }
            if (state) {
                ++state->timelineRevision;
                if (state->effects) {
                    state->effects->emitPostEffect(HostEffectKind::AnimTransport, reply::record({
                        {"op", "seek"}, {"frame", clock.currentFrame}, {"loop", tl.loop}, {"playing", false}
                    }));
                }
            }
            JobSystem jobs(1);
            scene.evaluateHierarchy(jobs);
            return CommandResult::fields({{"frame", fInt}});
        });

    bus.registerCommand(
        {"animation.sampleTransforms", "Sample entity world transforms at timeSec",
         {{"ids", ArgType::EntityList, true}, {"timeSec", ArgType::Double, true}}},
        [&scene, meshes, state, readDouble](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, HostEffectKind::MorphPolygonOp, "animSampleTransforms", args);
            }
            if (scene.hasActiveMorphEditSession()) {
                return {false, "Physical transforms require the normal animation timeline", {}, "BUSY"};
            }
            const auto& ids = *CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            const auto& tl = scene.animation().timeline();
            const f64 tSec = readDouble(args, "timeSec", 0.0), frame = tSec * tl.fps;
            if (!std::isfinite(frame) || tSec < 0 || frame > tl.endFrame + 1e-9)
                return {false, "Physical sample time lies outside the native timeline", {}, "INVALID_ARGUMENT"};
            using Samples = std::vector<SceneStore::TimedTransform>;
            const auto samples = std::make_shared<const Samples>(scene.sampleWorldTransforms(ids, frame));
            if (samples->empty())
                return {false, "Expected distinct existing owners with finite transforms", {}, "INVALID_ARGUMENT"};
            auto result = CommandResult::fields({{"timeSec", tSec}, {"frame", frame}, {"fps", tl.fps},
                {"objects", reply::array()}, {"items", reply::array()}}, ids[0]);
            result.value->view("objects", samples->size(), [samples](size_t i, auto& row) {
                const auto& [id, world] = (*samples)[i];
                row = reply::record({{"id", id.toHex()}, {"world", reply::matrix(world.millimetres(), 4)}});
            });
            // Retain the desktop wire view (metre position, millimetre matrix)
            // over the very same immutable sample, including in atomic batches.
            result.value->view("items", samples->size(), [samples](size_t i, auto& row) {
                const auto& [id, world] = (*samples)[i];
                const auto wm = world.millimetres();
                row = reply::record({{"id", id.toHex()}, {"pos", reply::xyz(wm.translationVec() * .001)},
                    {"matrix", reply::matrix(wm, 4)}});
            });
            return result;
        });

    bus.registerCommand(
        {"animation.tangent", "Configure keyframe tangent handle vector on an entity's tracks",
         {{"id", ArgType::EntityId, true}, {"frame", ArgType::Int, true},
          {"side", ArgType::String, true}, {"vector", ArgType::Vec3d, true}, {"independent", ArgType::Bool, false}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, HostEffectKind::MorphPolygonOp, "animTangent", args);
            }
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const Guid128 g = scene.guids()[scene.toDense(id)];
            const f64 targetF = static_cast<f64>(*CommandBus::getArg<i64>(args, "frame"));
            const std::string side = toLowerCopy(*CommandBus::getArg<std::string>(args, "side"));
            if (side != "in" && side != "out") {
                return {false, "Invalid tangent side: " + side + " (expected in|out)", {}, "INVALID_ARGUMENT"};
            }
            const Vec3d vec = *CommandBus::getArg<Vec3d>(args, "vector");
            const bool indep = CommandBus::getArg<bool>(args, "independent") ? *CommandBus::getArg<bool>(args, "independent") : false;

            const AnimChannelKind posChs[3]{AnimChannelKind::PosX, AnimChannelKind::PosY, AnimChannelKind::PosZ};
            struct TrackKeysSnap {
                AnimChannelKind       channel;
                std::vector<Keyframe> keys;
            };
            const auto pm = scene.localFrames()[scene.toDense(id)].packedMm();
            const f64 baseVals[3]{pm[9], pm[10], pm[11]};
            std::vector<anim::AxisKey> axes[3];
            std::vector<TrackKeysSnap> beforeSnaps, afterSnaps;
            for (int a = 0; a < 3; ++a) {
                if (const auto* tr = scene.animation().findTrack(g, posChs[a])) {
                    axes[a] = AnimationSystem::toAxisKeys(tr->keys);
                    beforeSnaps.push_back({posChs[a], tr->keys});
                } else {
                    beforeSnaps.push_back({posChs[a], {}});
                }
            }
            bool anyChanged = false;
            std::string err;
            const auto st = anim_edit::editSpatialTangent(axes, targetF, side == "out", vec, indep, anyChanged, &err, baseVals);
            if (st != anim_edit::Status::Ok && st != anim_edit::Status::NoOp) {
                return {false, err, {}, anim_edit::statusErrorCode(st)};
            }
            u32 touched = 0;
            for (int a = 0; a < 3; ++a) {
                if (!axes[a].empty()) ++touched;
            }
            if (st == anim_edit::Status::Ok && anyChanged) {
                for (int a = 0; a < 3; ++a) {
                    if (axes[a].empty()) {
                        afterSnaps.push_back({posChs[a], {}});
                        continue;
                    }
                    AnimationTrack* tr = scene.animation().findTrack(g, posChs[a]);
                    if (!tr) {
                        scene.animation().setKey(g, posChs[a], targetF, baseVals[a], InterpMode::CubicBezier);
                        tr = scene.animation().findTrack(g, posChs[a]);
                    }
                    if (tr) {
                        (void)scene.animation().tracksMut();
                        tr->keys = AnimationSystem::fromAxisKeys(axes[a]);
                        tr->recomputeAutoTangents();
                        afterSnaps.push_back({posChs[a], tr->keys});
                    }
                }
                HistoryEntry he{};
                he.label = "Edit Animation Tangent";
                HistoryCustomOp op{};
                op.approxBytes = 512u;
                auto applySnap = [g](SceneStore& self, const std::vector<TrackKeysSnap>& snaps) {
                    for (const auto& s : snaps) {
                        if (s.keys.empty()) {
                            if (auto* tr = self.animation().findTrack(g, s.channel)) tr->keys.clear();
                        } else {
                            AnimationTrack* tr = self.animation().findTrack(g, s.channel);
                            if (!tr) {
                                self.animation().setKey(g, s.channel, s.keys[0].frame, s.keys[0].value, s.keys[0].interp);
                                tr = self.animation().findTrack(g, s.channel);
                            }
                            if (tr) tr->keys = s.keys;
                        }
                    }
                    self.animation().pruneEmptyTracks();
                    self.animation().evaluateIntoScene(self, self.animation().timeline().currentFrame);
                    JobSystem jobs(1);
                    self.evaluateHierarchy(jobs);
                };
                op.sceneUndoFn = [applySnap, bs = std::move(beforeSnaps)](SceneStore& self) { applySnap(self, bs); };
                op.sceneRedoFn = [applySnap, as = std::move(afterSnaps)](SceneStore& self) { applySnap(self, as); };
                he.ops.push_back(std::move(op));
                scene.commitHistory(std::move(he));
                scene.animation().evaluateIntoScene(scene, scene.animation().timeline().currentFrame);
                JobSystem jobs(1);
                scene.evaluateHierarchy(jobs);
            }
            if (!touched) return {false, R"({"updatedKeys":0})", id};
            return CommandResult::fields({{"updatedKeys", touched}}, id);
        });

    bus.registerCommand(
        {"animation.trajectory", "Sample 3D motion path trajectory and keyframe points for an entity",
         {{"id", ArgType::EntityId, true}, {"frame", ArgType::Int, false}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, HostEffectKind::MorphPolygonOp, "animTrajectory", args);
            }
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const f64 reqFrame = CommandBus::getArg<i64>(args, "frame")
                                     ? static_cast<f64>(*CommandBus::getArg<i64>(args, "frame"))
                                     : scene.animation().timeline().currentFrame;
            anim_edit::TimedGraphResult traj{};
            std::string err;
            if (!scene.sampleTimedTrajectory(id, reqFrame, 32u, traj, &err) || traj.trajectoryKeys.empty()) {
                return CommandResult::fields({{"samples", reply::array()}, {"keys", reply::array()}, {"sample", nullptr}}, id);
            }
            auto keyRows = reply::array(traj.trajectoryKeys.size());
            for (const auto& tk : traj.trajectoryKeys) {
                reply::item(keyRows, reply::record({{"frame", tk.frame}, {"position", reply::xyz(tk.localPos)},
                    {"in", reply::xyz(tk.inVec)}, {"out", reply::xyz(tk.outVec)}, {"world", reply::xyz(tk.worldPos)}}));
            }
            auto result = CommandResult::fields({{"samples", reply::array()}, {"keys", std::move(keyRows)},
                {"sample", reply::record({{"frame", reqFrame}, {"position", reply::xyz(traj.sampleLocal)},
                                          {"world", reply::xyz(traj.sampleWorld)}})}}, id);
            result.value->bind(result.value->root, "samples", std::move(traj.trajectorySamples),
                [](const Vec3d& p, auto& row) { row = reply::xyz(p); });
            return result;
        });

    bus.registerCommand(
        {"curves.inspect", "Inspect Curves Editor visibility, mode, and animated track count", {}},
        [&scene, state](const CommandArgs&) -> CommandResult {
            if (!state->viewport.getCurvesState && state->effects) {
                return suspendForHostEffect(*state, HostEffectKind::ViewWindowOp,
                    reply::record({{"op", "curvesInspect"}}));
            }
            bool open = state->curvesVisible;
            std::string mode = state->curvesMode;
            std::vector<u32> axes = state->curvesAxes;
            u32 channels = static_cast<u32>(scene.animation().tracks().size());
            u32 samples = 0u, triangles = 0u;
            if (state->viewport.getCurvesState) {
                state->viewport.getCurvesState(open, mode, axes, channels, samples, triangles);
            }
            return CommandResult::fields({{"open", open}, {"visible", open}, {"mode", std::move(mode)},
                {"axes", reply::list(axes)}, {"tracks", scene.animation().tracks().size()},
                {"samples", samples}, {"triangles", triangles}});
        });

    bus.registerCommand(
        {"curves.view", "Configure Curves Editor visibility, mode, axes, and fit",
         {{"open", ArgType::Bool, false}, {"mode", ArgType::String, false},
          {"axes", ArgType::Any, false}, {"fit", ArgType::Bool, false}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, HostEffectKind::ViewWindowOp, "curvesView", args);
            }
            anim_edit::CurvesViewState cvState{};
            cvState.open = state->curvesVisible;
            cvState.mode = (state->curvesMode == "3d") ? 2u : (state->curvesMode == "2d" ? 1u : 0u);
            cvState.depAxisCount = static_cast<u32>(std::min<size_t>(state->curvesAxes.size(), 3u));
            for (u32 i = 0; i < cvState.depAxisCount; ++i) cvState.axes[i] = state->curvesAxes[i];

            anim_edit::CurvesViewRequest cvReq{};
            if (const auto* op = CommandBus::getArg<bool>(args, "open")) { cvReq.hasOpen = true; cvReq.open = *op; }
            if (const auto* m = CommandBus::getArg<std::string>(args, "mode")) {
                const std::string lm = toLowerCopy(*m);
                cvReq.hasMode = true;
                if (lm == "time") cvReq.mode = 0u;
                else if (lm == "2d") cvReq.mode = 1u;
                else if (lm == "3d") cvReq.mode = 2u;
                else return {false, "Invalid curves mode: " + *m + " (expected time|2d|3d)", {}, "INVALID_ARGUMENT"};
            }
            std::vector<u32> parsedAxes;
            if (const ValueArgument aStr{args, "axes"}; aStr && !aStr.emptyText()) {
                const auto& arr = aStr.value();
                if (arr.kind != FrameValue::Kind::Array || arr.arrayVal.empty()) {
                    return {false, "axes must be a non-empty JSON array of channel indices", {}, "INVALID_ARGUMENT"};
                }
                for (const auto& el : arr.arrayVal) {
                    i64 iv = -1;
                    if (!exactIndex(el, iv) || iv < 0 || iv > static_cast<i64>(UINT32_MAX)) {
                        return {false, "Curves axis index out of range", {}, "INVALID_ARGUMENT"};
                    }
                    parsedAxes.push_back(static_cast<u32>(iv));
                }
                cvReq.hasAxes = true;
                cvReq.axes = parsedAxes;
            }
            cvReq.fit = CommandBus::getArg<bool>(args, "fit") ? *CommandBus::getArg<bool>(args, "fit") : false;

            const u32 trackCount = static_cast<u32>(scene.animation().tracks().size());
            std::string err;
            const auto st = anim_edit::planCurvesView(cvState, trackCount, cvReq, &err);
            if (st != anim_edit::Status::Ok && st != anim_edit::Status::NoOp) {
                return {false, err, {}, anim_edit::statusErrorCode(st)};
            }

            state->curvesVisible = cvState.open;
            state->curvesMode = (cvState.mode == 2u) ? "3d" : (cvState.mode == 1u ? "2d" : "time");
            state->curvesAxes.clear();
            for (u32 i = 0; i < cvState.depAxisCount; ++i) state->curvesAxes.push_back(cvState.axes[i]);
            if (state->viewport.setCurvesView) {
                state->viewport.setCurvesView(state->curvesVisible, state->curvesMode, state->curvesAxes, cvState.fit);
            } else if (state->effects) {
                ++state->viewRevision;
                state->effects->emitPostEffect(HostEffectKind::CurvesViewUpdate, reply::record({
                    {"open", state->curvesVisible}, {"mode", state->curvesMode},
                    {"axes", reply::list(state->curvesAxes)}, {"fit", cvState.fit}
                }));
            }

            return CommandResult::fields({{"open", state->curvesVisible}, {"mode", state->curvesMode},
                {"axes", reply::list(state->curvesAxes)}});
        });

    // =========================================================================
    // 8. UV Tools (6 canonical tools — exact Web schemas)
    // =========================================================================
    bus.registerCommand(
        {"uv.inspect", "Inspect UV diagnostics (islands, coverage, flipped tris, texel density, custom cubic box projection)",
         {{"id", ArgType::EntityId, true}, {"includeCells", ArgType::Bool, false},
          {"includeTriangles", ArgType::Bool, false}, {"maxItems", ArgType::Int, false}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, HostEffectKind::UvBufferOp, "uvInspect", args);
            }
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            if (scene.kinds()[scene.toDense(id)] == EntityKind::SplinePatch)
                return patchCommand(scene, id, args, Operation::UvInspect);
            if (!meshes) {
                if (state && state->effects) {
                    return suspendForHostEffect(*state, HostEffectKind::UvBufferOp,
                        reply::record({{"op", "inspect"}, {"args", commandArgsToFrameValue(scene, args)}}));
                }
                return {false, "Mesh not available"};
            }
            const u32 slot = scene.toDense(id);
            const u32 mi = scene.meshIndices()[slot];
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            const CanonicalMesh& cm = (*meshes)[mi];
            const size_t tc = cm.indices.size() / 3u;
            const bool hasUv = cm.hasAuthoredUv && cm.uvs.size() == cm.positions.size();
            uv_tools::LoopStats stats{};
            if (hasUv && tc > 0u) {
                std::vector<Vec2f> cornerUvs(tc * 3u);
                for (size_t c = 0; c < tc * 3u; ++c) {
                    const u32 vi = cm.indices[c];
                    cornerUvs[c] = (vi < cm.uvs.size()) ? cm.uvs[vi] : Vec2f{0.0f, 0.0f};
                }
                if (!uv_tools::measureUv(stats, cornerUvs, {}, ExpansionBudget::available())) {
                    return {false, "Invalid UV coordinates or insufficient memory for statistics", {}, "INVALID_ARGUMENT"};
                }
            }
            const auto d = uv_tools::computeUvDiagnostics(cm);
            const bool incTris = CommandBus::getArg<bool>(args, "includeTriangles") ? *CommandBus::getArg<bool>(args, "includeTriangles") : false;
            const auto* maxItems = CommandBus::getArg<i64>(args, "maxItems");
            if (maxItems && *maxItems < 1) return {false, "maxItems must be positive", {}, "INVALID_ARGUMENT"};
            const auto plugin = pluginAuthoring(scene, id);
            auto result = CommandResult::fields({{"id", scene.guids()[slot].toHex()},
                {"objectType", objectType(scene, id, plugin ? &*plugin : nullptr)},
                {"domain", "mesh"}, {"hasUV", hasUv}, {"hasAuthoredUv", hasUv},
                {"tagUid", nullptr}, {"triangleCount", tc}, {"texture", uvTextureInfo(scene, id)},
                {"coverage", d.uvCoverage}, {"islands", stats.islands}, {"flippedTris", stats.flipped},
                {"hasCustomUvProjection", cm.hasCustomUvProjection}}, id);
            patchStats(result.value->root, stats);
            if (incTris && hasUv) {
                reply::field(result.value->root, "triangles", reply::array());
                result.value->view("triangles", maxItems ? std::min(tc, static_cast<size_t>(*maxItems)) : tc,
                    [&cm](size_t f, auto& row) {
                        auto uv = reply::array(3);
                        for (size_t i = f * 3; i < f * 3 + 3; ++i) {
                            const auto& p = cm.uvs[cm.indices[i]];
                            reply::item(uv, reply::numbers(p.x, p.y));
                        }
                        row = reply::record({{"face", f}, {"uv", std::move(uv)}});
                    });
            }
            return result;
        });

    auto remapPolygonMorphForUvMesh = [](const CanonicalMesh& before, const CanonicalMesh& next, MorphTag& mt) -> bool {
        if (mt.isSplineDomain || mt.restPositions.empty()) return true;
        const size_t beforeCount = before.positions.size();
        const size_t newCount = next.positions.size();
        if (mt.restPositions.size() != beforeCount) return false;
        if (newCount == beforeCount && next.indices == before.indices) return true;
        if (next.indices.size() != before.indices.size()) return false;

        std::vector<u32> newToOld(newCount, kInvalidU32);
        for (size_t c = 0u; c < next.indices.size(); ++c) {
            const u32 nv = next.indices[c];
            const u32 ov = before.indices[c];
            if (nv >= newCount || ov >= beforeCount) return false;
            if (newToOld[nv] == kInvalidU32) newToOld[nv] = ov;
        }
        for (size_t nv = 0u; nv < newCount; ++nv) {
            if (newToOld[nv] == kInvalidU32) {
                if (nv < beforeCount) newToOld[nv] = static_cast<u32>(nv);
                else return false;
            }
        }
        std::vector<std::vector<u32>> oldToNew(beforeCount);
        for (size_t nv = 0u; nv < newCount; ++nv) {
            oldToNew[newToOld[nv]].push_back(static_cast<u32>(nv));
        }

        std::vector<Vec3f> newRest(newCount);
        for (size_t nv = 0u; nv < newCount; ++nv) {
            newRest[nv] = mt.restPositions[newToOld[nv]];
        }
        mt.restPositions = std::move(newRest);
        mt.restIndices = next.indices;

        for (auto& pose : mt.poses) {
            std::vector<std::pair<u32, Vec3f>> remapped;
            remapped.reserve(pose.deltas.size() * 2u);
            std::unordered_set<u32> emitted;
            for (const auto& [ov, dv] : pose.deltas) {
                if (ov >= beforeCount) continue;
                for (u32 nv : oldToNew[ov]) {
                    if (emitted.insert(nv).second) remapped.emplace_back(nv, dv);
                }
            }
            pose.deltas = std::move(remapped);
        }

        if (!mt.polygonVertexIds.empty()) {
            if (mt.polygonVertexIds.size() != beforeCount) {
                mt.polygonVertexIds.clear();
            } else if (newCount == beforeCount) {
                std::vector<std::string> newIds(newCount);
                for (size_t nv = 0u; nv < newCount; ++nv) newIds[nv] = mt.polygonVertexIds[newToOld[nv]];
                mt.polygonVertexIds = std::move(newIds);
            } else {
                bool anyRegionKeys = false;
                for (const auto& pose : mt.poses) {
                    if (!pose.keys.empty() || pose.hasKeysField || pose.nativeCurves) {
                        anyRegionKeys = true;
                        break;
                    }
                }
                if (anyRegionKeys) {
                    const morph_math::MorphModel beforeModel = mt.buildMathModel(-1, 1.0);
                    std::vector<std::string> beforeIds;
                    beforeIds.reserve(beforeModel.reference.vertices.size());
                    for (const auto& [vid, _] : beforeModel.reference.vertices) beforeIds.push_back(vid);
                    std::vector<f32> flatPos(next.positions.size() * 3u);
                    for (size_t i = 0u; i < next.positions.size(); ++i) {
                        flatPos[i * 3u + 0u] = next.positions[i].x;
                        flatPos[i * 3u + 1u] = next.positions[i].y;
                        flatPos[i * 3u + 2u] = next.positions[i].z;
                    }
                    const auto adapted = morph_math::adaptPolygonModel(beforeModel, beforeIds, flatPos, next.indices);
                    for (size_t pi = 0u; pi < mt.poses.size() && pi < adapted.morphs.size(); ++pi) {
                        if (!mt.poses[pi].keys.empty() || mt.poses[pi].hasKeysField || mt.poses[pi].nativeCurves) {
                            mt.poses[pi].keys = adapted.morphs[pi].keys;
                        }
                    }
                    mt.polygonVertexIds = adapted.vertexIds;
                } else {
                    const auto oldIds = std::move(mt.polygonVertexIds);
                    std::vector<std::string> newIds(newCount);
                    std::unordered_set<std::string> usedIds(oldIds.begin(), oldIds.end());
                    std::unordered_map<std::string, std::vector<std::string>> expandedByOldId;
                    for (size_t ov = 0u; ov < beforeCount; ++ov) {
                        const auto& list = oldToNew[ov];
                        if (list.empty()) continue;
                        std::vector<std::string> exp;
                        exp.reserve(list.size());
                        for (size_t k = 0u; k < list.size(); ++k) {
                            std::string idStr = oldIds[ov];
                            if (k > 0u) {
                                u32 suffix = static_cast<u32>(k);
                                do {
                                    idStr = oldIds[ov] + "#" + std::to_string(suffix++);
                                } while (!usedIds.insert(idStr).second);
                            }
                            newIds[list[k]] = idStr;
                            exp.push_back(std::move(idStr));
                        }
                        if (exp.size() > 1u) expandedByOldId.emplace(oldIds[ov], std::move(exp));
                    }
                    for (auto& pose : mt.poses) {
                        for (auto& tg : pose.transformGroups) {
                            std::vector<std::string> nextTg;
                            nextTg.reserve(tg.ids.size());
                            for (const auto& idStr : tg.ids) {
                                if (auto it = expandedByOldId.find(idStr); it != expandedByOldId.end()) {
                                    nextTg.insert(nextTg.end(), it->second.begin(), it->second.end());
                                } else {
                                    nextTg.push_back(idStr);
                                }
                            }
                            tg.ids = std::move(nextTg);
                        }
                    }
                    mt.polygonVertexIds = std::move(newIds);
                }
                mt.polygonLogicalAliases.clear();
                ++mt.evalRevision;
                return true;
            }
        }

        if (!mt.polygonLogicalAliases.empty()) {
            for (auto& group : mt.polygonLogicalAliases) {
                std::vector<u32> nextGroup;
                std::unordered_set<u32> seen;
                for (u32 oa : group) {
                    if (oa >= beforeCount) continue;
                    for (u32 nv : oldToNew[oa]) {
                        if (seen.insert(nv).second) nextGroup.push_back(nv);
                    }
                }
                group = std::move(nextGroup);
            }
        } else if (newCount != beforeCount) {
            mt.polygonLogicalAliases = std::move(oldToNew);
        }
        ++mt.evalRevision;
        return true;
    };

    bus.registerCommand(
        {"uv.unwrap", "Run Smart UV Unwrap or projection & shelf packing on entity mesh (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"method", ArgType::String, false}, {"axis", ArgType::String, false},
          {"padding", ArgType::Double, false}, {"scale", ArgType::Double, false},
          {"cells", ArgType::Any, false}, {"faces", ArgType::Any, false}}},
        [&scene, meshes, state, commitMeshUndo, readDouble, remapPolygonMorphForUvMesh](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, HostEffectKind::UvBufferOp, "uvUnwrap", args);
            }
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!scene.isAlive(id)) return {false, "Mesh not available"};
            const u32 slot = scene.toDense(id);
            const auto* method = CommandBus::getArg<std::string>(args, "method");
            const std::string name = method ? toLowerCopy(*method) : "atlas";
            const auto* axis = CommandBus::getArg<std::string>(args, "axis");
            const std::string direction = axis ? toLowerCopy(*axis) : "y";
            uv::UnwrapPlan plan{};
            std::string uErr;
            if (uv::parseUnwrapRequest(name, direction, readDouble(args, "padding", .01), readDouble(args, "scale", 1.0), plan, uErr) != uv::Status::Ok) {
                return {false, uErr, {}, "INVALID_ARGUMENT"};
            }
            uv_tools::UvFaces faces;
            faces.method = plan.method;
            faces.axis = plan.axis;
            faces.padding = plan.padding;
            faces.scale = plan.scale;
            if (scene.kinds()[slot] == EntityKind::SplinePatch)
                return patchCommand(scene, id, args, Operation::UvUnwrap, faces, {}, state.get(), meshes != nullptr);
            const u32 origMi = scene.meshIndices()[slot];
            if (!meshes) {
                HostMeshMeta meta{};
                if (!scene.resolveMeshMeta(origMi, meta)) return {false, "Entity has no polygon mesh"};
                const bool partial = args.contains("faces");
                std::vector<u32> subset;
                if (partial && !uvSubset(args, "faces", meta.triCount, subset))
                    return {false, "Invalid face index", {}, "INVALID_ARGUMENT"};
                if (partial && subset.empty()) return CommandResult::fields({{"id", scene.guids()[slot].toHex()},
                    {"domain", "mesh"}, {"method", name}, {"triangleCount", 0}}, id);
                if (state->effects) {
                    hash::FrameValue params = commandArgsToFrameValue(scene, args);
                    params.set("op", hash::FrameValue::makeString("unwrap"));
                    params.set("meshIndex", hash::FrameValue::makeNumber(static_cast<f64>(origMi)));
                    params.set("method", hash::FrameValue::makeString(name));
                    params.set("axis", hash::FrameValue::makeString(direction));
                    params.set("padding", hash::FrameValue::makeNumber(plan.padding));
                    params.set("scale", hash::FrameValue::makeNumber(plan.scale));
                    return suspendForHostEffect(*state, HostEffectKind::UvBufferOp, std::move(params));
                }
                return {false, "Entity has no polygon mesh"};
            }
            if (origMi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            const auto& source = (*meshes)[origMi];
            faces.positions = source.positions;
            faces.indices = source.indices;
            const bool partial = args.contains("faces");
            const size_t total = source.indices.size() / 3;
            std::vector<u32> subset;
            if (partial && !uvSubset(args, "faces", total, subset)) return {false, "Invalid face index", {}, "INVALID_ARGUMENT"};
            if (partial && subset.empty()) return CommandResult::fields({{"id", scene.guids()[slot].toHex()},
                {"domain", "mesh"}, {"method", name}, {"triangleCount", 0}}, id);
            faces.subset = subset;
            std::vector<Vec2f> projected(partial ? subset.size() * 3 : source.indices.size());
            if (!uv_tools::projectUvFaces(faces, projected, {})) return {false, "Invalid UV projection", {}, "INVALID_ARGUMENT"};
            if (partial) {
                std::vector<Vec2f> all(source.indices.size());
                if (source.hasAuthoredUv) for (size_t i = 0; i < all.size(); ++i) {
                    if (source.indices[i] >= source.uvs.size()) return {false, "Invalid source UVs", {}, "INVALID_ARGUMENT"};
                    all[i] = source.uvs[source.indices[i]];
                }
                for (size_t i = 0; i < subset.size(); ++i)
                    std::copy_n(projected.data() + 3 * i, 3, all.data() + 3 * subset[i]);
                projected = std::move(all);
            }
            CanonicalMesh before = source, working = source;
            working.hasAuthoredUv = true;
            working.computeCreaseNormals(projected);
            working.recomputeBounds();
            std::optional<MorphTag> beforeMorph;
            if (MorphTag* mt = scene.morphTag(id); mt && !mt->isSplineDomain && !mt->restPositions.empty()) {
                MorphTag remapped = *mt;
                if (!remapPolygonMorphForUvMesh(before, working, remapped)) {
                    return {false, "UV unwrap cannot preserve polygon Morph vertex domain", {}, "UNSUPPORTED"};
                }
                beforeMorph = *mt;
                *mt = std::move(remapped);
                scene.markCadDirty();
            }
            u32 targetMi = origMi;
            if (isMeshSlotShared(scene, id, origMi)) {
                targetMi = static_cast<u32>(meshes->size());
                meshes->push_back(std::move(working));
            } else {
                (*meshes)[origMi] = std::move(working);
            }
            scene.setMeshIndex(id, targetMi, (*meshes)[targetMi].sphere);
            commitMeshUndo(id, targetMi, std::move(before), "UV Unwrap", std::nullopt, std::nullopt, std::nullopt, true, origMi, std::move(beforeMorph));
            const auto d = uv_tools::computeUvDiagnostics((*meshes)[targetMi]);
            return CommandResult::fields({{"id", scene.guids()[slot].toHex()}, {"domain", "mesh"}, {"method", name},
                {"triangleCount", partial ? subset.size() : total}, {"islandCount", d.islandCount}, {"islands", d.islandCount},
                {"coverage", d.uvCoverage}}, id);
        });

    bus.registerCommand(
        {"uv.set", "Set or remove explicit cell/triangle UVs on entity mesh (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"cells", ArgType::Any, false},
          {"triangles", ArgType::Any, false}, {"remove", ArgType::Bool, false}}},
        [&scene, meshes, state, commitMeshUndo, remapPolygonMorphForUvMesh](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, HostEffectKind::UvBufferOp, "uvSet", args);
            }
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            if (scene.kinds()[scene.toDense(id)] == EntityKind::SplinePatch)
                return patchCommand(scene, id, args, Operation::UvSet);
            if (!meshes) {
                if (state && state->effects) {
                    return suspendForHostEffect(*state, HostEffectKind::UvBufferOp,
                        reply::record({{"op", "set"}, {"args", commandArgsToFrameValue(scene, args)}}));
                }
                return {false, "Mesh not available"};
            }
            const u32 origMi = scene.meshIndices()[scene.toDense(id)];
            if (origMi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            const bool hasRemove = (CommandBus::getArg<bool>(args, "remove") && *CommandBus::getArg<bool>(args, "remove"));
            const ValueArgument triStr{args, "triangles"};
            const bool hasTriangles = (triStr && !triStr.emptyText());
            const bool hasCells = args.contains("cells");
            if (hasRemove && (hasTriangles || hasCells)) {
                return {false, "remove cannot be combined with cells or triangles", {}, "INVALID_ARGUMENT"};
            }
            if (hasCells) return {false, "uv.set cells requires a spline_patch", {}, "INVALID_ARGUMENT"};
            CanonicalMesh before = (*meshes)[origMi];
            auto publishUvMesh = [&](CanonicalMesh&& next, const std::string& label, std::optional<MorphTag> beforeMorph = std::nullopt) {
                u32 targetMi = origMi;
                if (isMeshSlotShared(scene, id, origMi)) {
                    targetMi = static_cast<u32>(meshes->size());
                    meshes->push_back(std::move(next));
                } else {
                    (*meshes)[origMi] = std::move(next);
                }
                scene.setMeshIndex(id, targetMi, (*meshes)[targetMi].sphere);
                commitMeshUndo(id, targetMi, std::move(before), label, std::nullopt, std::nullopt, std::nullopt, true, origMi, std::move(beforeMorph));
            };
            if (hasRemove) {
                if (!before.hasAuthoredUv && before.uvs.empty()) {
                    return CommandResult::fields({{"hasUV", false}}, id);
                }
                CanonicalMesh next = before;
                next.hasAuthoredUv = false;
                next.uvs.clear();
                publishUvMesh(std::move(next), "Remove UVs");
                return CommandResult::fields({{"hasUV", false}}, id);
            }
            if (hasTriangles) {
                const auto nums = triStr.numbers();
                const size_t tc = before.indices.size() / 3u;
                if (nums.size() != tc * 6u) {
                    return {false, "triangles requires exactly 6 * triangleCount finite UV floats"};
                }
                CanonicalMesh next = before;
                const size_t cornerCount = tc * 3u;
                next.positions.resize(cornerCount);
                next.normals.resize(cornerCount);
                next.uvs.resize(cornerCount);
                next.indices.resize(cornerCount);
                const bool hasEdgeFlags   = !before.vertexEdgeFlags.empty();
                const bool hasSoftWeights = !before.vertexSoftWeights.empty();
                if (hasEdgeFlags)   next.vertexEdgeFlags.resize(cornerCount);
                if (hasSoftWeights) next.vertexSoftWeights.resize(cornerCount);
                for (size_t f = 0; f < tc; ++f) {
                    for (size_t k = 0; k < 3u; ++k) {
                        const size_t ci = f * 3u + k;
                        const u32 oldVi = before.indices[ci];
                        next.positions[ci] = before.positions[oldVi];
                        next.normals[ci] = (oldVi < before.normals.size()) ? before.normals[oldVi] : Vec3f{0.0f, 1.0f, 0.0f};
                        if (hasEdgeFlags)   next.vertexEdgeFlags[ci]   = (oldVi < before.vertexEdgeFlags.size()) ? before.vertexEdgeFlags[oldVi] : 0u;
                        if (hasSoftWeights) next.vertexSoftWeights[ci] = (oldVi < before.vertexSoftWeights.size()) ? before.vertexSoftWeights[oldVi] : 0.0f;
                        const f32 u = static_cast<f32>(nums[ci * 2u + 0u]);
                        const f32 v = static_cast<f32>(nums[ci * 2u + 1u]);
                        if (!std::isfinite(u) || !std::isfinite(v)) return {false, "UV coordinates must be finite"};
                        next.uvs[ci] = {u, v};
                        next.indices[ci] = static_cast<u32>(ci);
                    }
                }
                next.hasAuthoredUv = true;
                next.recomputeBounds();
                std::optional<MorphTag> beforeMorph;
                if (MorphTag* mt = scene.morphTag(id); mt && !mt->isSplineDomain && !mt->restPositions.empty()) {
                    MorphTag remapped = *mt;
                    if (!remapPolygonMorphForUvMesh(before, next, remapped)) {
                        return {false, "uv.set cannot preserve polygon Morph vertex domain", {}, "UNSUPPORTED"};
                    }
                    beforeMorph = *mt;
                    *mt = std::move(remapped);
                    scene.markCadDirty();
                }
                publishUvMesh(std::move(next), "Set UVs", std::move(beforeMorph));
                return CommandResult::fields({{"hasUV", true}, {"domain", "mesh"}, {"triangleCount", tc}}, id);
            }
            return {false, "uv.set requires triangles, cells, or remove:true", {}, "INVALID_ARGUMENT"};
        });

    bus.registerCommand(
        {"uv.transform", "Translate, rotate, scale, flip, or normalize UVs on entity mesh (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"translate", ArgType::Any, false}, {"scale", ArgType::Any, false},
          {"rotate", ArgType::Double, false}, {"pivot", ArgType::Any, false}, {"flipU", ArgType::Bool, false},
          {"flipV", ArgType::Bool, false}, {"normalize", ArgType::Bool, false}, {"padding", ArgType::Double, false},
          {"cells", ArgType::Any, false}, {"faces", ArgType::Any, false}}},
        [&scene, meshes, state, commitMeshUndo, readDouble, remapPolygonMorphForUvMesh](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, HostEffectKind::UvBufferOp, "uvTransform", args);
            }
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            std::vector<f64> tNums, sNums, pNums;
            if (const ValueArgument tStr{args, "translate"}; tStr && !tStr.emptyText()) {
                tNums = tStr.numbers();
                if (tNums.size() != 2u) return {false, "UV translate requires [u, v] finite numbers", {}, "INVALID_ARGUMENT"};
            }
            if (const ValueArgument sStr{args, "scale"}; sStr && !sStr.emptyText()) {
                sNums = sStr.numbers();
                if (sNums.size() != 1u && sNums.size() != 2u) return {false, "UV scale requires [u, v] or scalar finite number", {}, "INVALID_ARGUMENT"};
            }
            if (const ValueArgument pStr{args, "pivot"}; pStr && !pStr.emptyText()) {
                pNums = pStr.numbers();
                if (pNums.size() != 2u) return {false, "UV pivot requires [u, v] finite numbers", {}, "INVALID_ARGUMENT"};
            }
            const bool flipU = (CommandBus::getArg<bool>(args, "flipU") && *CommandBus::getArg<bool>(args, "flipU"));
            const bool flipV = (CommandBus::getArg<bool>(args, "flipV") && *CommandBus::getArg<bool>(args, "flipV"));
            const bool doNormalize = (CommandBus::getArg<bool>(args, "normalize") && *CommandBus::getArg<bool>(args, "normalize"));
            const f64 rotD = readDouble(args, "rotate", 0.0);
            const f64 pad = args.contains("padding") ? readDouble(args, "padding", 0.01) : 0.01;
            uv::TransformPlan tplan{};
            std::string tErr;
            if (uv::validateTransformRequest(tNums, sNums, flipU, flipV, rotD, pNums, doNormalize, pad, tplan, tErr) != uv::Status::Ok) {
                return {false, tErr, {}, "INVALID_ARGUMENT"};
            }
            const auto transform = [&](std::span<Vec2d> points) {
                return uv_tools::transformUvPoints(points, {tplan.sx, tplan.sy}, {tplan.tx, tplan.ty}, tplan.rotateDeg,
                    tplan.hasPivot ? std::optional<Vec2d>{{tplan.pu, tplan.pv}} : std::nullopt, tplan.normalize, tplan.padding);
            };
            if (scene.kinds()[scene.toDense(id)] == EntityKind::SplinePatch)
                return patchCommand(scene, id, args, Operation::UvTransform, {}, transform);
            if (args.contains("cells")) return {false, "cells is only supported on spline_patch", {}, "INVALID_ARGUMENT"};
            if (!meshes) {
                if (state && state->effects) {
                    return suspendForHostEffect(*state, HostEffectKind::UvBufferOp,
                        reply::record({{"op", "transform"}, {"args", commandArgsToFrameValue(scene, args)}}));
                }
                return {false, "Mesh not available"};
            }
            const u32 origMi = scene.meshIndices()[scene.toDense(id)];
            if (origMi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            CanonicalMesh before = (*meshes)[origMi];
            if (before.uvs.empty() || before.uvs.size() != before.positions.size())
                return {false, "Mesh has no UV coordinates", {}, "INVALID_ARGUMENT"};
            const size_t tc = before.indices.size() / 3;
            std::vector<u32> selectedFaces;
            if (!uvSubset(args, "faces", tc, selectedFaces)) return {false, "Invalid face index", {}, "INVALID_ARGUMENT"};
            if (args.contains("faces")) {
                std::vector<bool> seen(tc);
                std::erase_if(selectedFaces, [&](u32 fi) { if (seen[fi]) return true; seen[fi] = true; return false; });
            }
            std::vector<Vec2d> outCorners;
            outCorners.reserve(selectedFaces.size() * 3);
            for (const auto fi : selectedFaces) for (size_t k = 0; k < 3; ++k) {
                const auto v = before.indices[size_t(fi) * 3 + k];
                if (v >= before.uvs.size()) return {false, "Invalid UV index", {}, "INVALID_ARGUMENT"};
                outCorners.push_back({before.uvs[v].x, before.uvs[v].y});
            }
            if (!transform(outCorners)) return {false, "UV transform produced non-finite coordinates", {}, "INVALID_ARGUMENT"};

            CanonicalMesh working = before;
            const bool isFullMesh = (selectedFaces.size() == tc);
            std::vector<u8> isSelFace(tc, isFullMesh ? 1u : 0u);
            std::vector<u8> usedByUnsel(before.positions.size(), 0u);
            if (!isFullMesh) {
                for (u32 fi : selectedFaces) isSelFace[fi] = 1u;
                for (size_t fi = 0; fi < tc; ++fi) {
                    if (isSelFace[fi]) continue;
                    for (size_t k = 0; k < 3u; ++k) {
                        const u32 vi = before.indices[fi * 3u + k];
                        if (vi < usedByUnsel.size()) usedByUnsel[vi] = 1u;
                    }
                }
            }
            const bool hasNrm = (working.normals.size() == working.positions.size());
            const bool hasEf  = (working.vertexEdgeFlags.size() == working.positions.size());
            const bool hasSw  = (working.vertexSoftWeights.size() == working.positions.size());
            std::unordered_map<u32, u32> splitMap;
            bool uvChanged = false;
            for (size_t sIdx = 0; sIdx < selectedFaces.size(); ++sIdx) {
                const u32 fi = selectedFaces[sIdx];
                for (size_t k = 0; k < 3u; ++k) {
                    const size_t ci = static_cast<size_t>(fi) * 3u + k;
                    const u32 oldVi = before.indices[ci];
                    const Vec2f nextUv{static_cast<f32>(outCorners[sIdx * 3u + k].x),
                                       static_cast<f32>(outCorners[sIdx * 3u + k].y)};
                    if (nextUv.x != before.uvs[oldVi].x || nextUv.y != before.uvs[oldVi].y) {
                        uvChanged = true;
                    }
                    u32 dstVi = oldVi;
                    if (!isFullMesh && oldVi < usedByUnsel.size() && usedByUnsel[oldVi]) {
                        auto it = splitMap.find(oldVi);
                        if (it == splitMap.end()) {
                            dstVi = static_cast<u32>(working.positions.size());
                            working.positions.push_back(before.positions[oldVi]);
                            if (hasNrm) working.normals.push_back(before.normals[oldVi]);
                            working.uvs.push_back(before.uvs[oldVi]);
                            if (hasEf) working.vertexEdgeFlags.push_back(before.vertexEdgeFlags[oldVi]);
                            if (hasSw) working.vertexSoftWeights.push_back(before.vertexSoftWeights[oldVi]);
                            splitMap.emplace(oldVi, dstVi);
                        } else {
                            dstVi = it->second;
                        }
                        working.indices[ci] = dstVi;
                    }
                    working.uvs[dstVi] = nextUv;
                }
            }
            if (uvChanged || !before.hasAuthoredUv) {
                working.hasAuthoredUv = true;
                std::optional<MorphTag> beforeMorph;
                if (!splitMap.empty()) {
                    if (MorphTag* mt = scene.morphTag(id); mt && !mt->isSplineDomain && !mt->restPositions.empty()) {
                        MorphTag remapped = *mt;
                        if (!remapPolygonMorphForUvMesh(before, working, remapped)) {
                            return {false, "uv.transform cannot preserve polygon Morph vertex domain", {}, "UNSUPPORTED"};
                        }
                        beforeMorph = *mt;
                        *mt = std::move(remapped);
                        scene.markCadDirty();
                    }
                }
                u32 targetMi = origMi;
                if (isMeshSlotShared(scene, id, origMi)) {
                    targetMi = static_cast<u32>(meshes->size());
                    meshes->push_back(std::move(working));
                } else {
                    (*meshes)[origMi] = std::move(working);
                }
                scene.setMeshIndex(id, targetMi, (*meshes)[targetMi].sphere);
                commitMeshUndo(id, targetMi, std::move(before), "Transform UVs", std::nullopt, std::nullopt, std::nullopt, true, origMi, std::move(beforeMorph));
            }
            return {true, "Transformed UVs", id};
        });

    bus.registerCommand(
        {"uv.renderTemplate", "Render the UV layout as a PNG template",
         {{"id", ArgType::EntityId, true}, {"width", ArgType::Int, false}, {"height", ArgType::Int, false},
          {"background", ArgType::String, false}, {"lineColor", ArgType::String, false}, {"lineWidth", ArgType::Double, false},
          {"fillIslands", ArgType::Bool, false}, {"includeTexture", ArgType::Bool, false}, {"labels", ArgType::Bool, false}}},
        [&scene, meshes, state, readDouble](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, HostEffectKind::UvBufferOp, "uvRenderTemplate", args);
            }
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!scene.isAlive(id)) return {false, "Mesh not available"};
            const u32 slot = scene.toDense(id);
            const f64 w = readDouble(args, "width", 1024), h = readDouble(args, "height", 1024);
            auto enabled = [&](const char* key) {
                const auto* value = CommandBus::getArg<bool>(args, key);
                return value && *value;
            };
            uv_tools::UvTemplate layout;
            layout.lineWidth = readDouble(args, "lineWidth", 0);
            layout.fill = enabled("fillIslands");
            layout.labels = enabled("labels");
            const auto* bgArg = CommandBus::getArg<std::string>(args, "background");
            const auto* inkArg = CommandBus::getArg<std::string>(args, "lineColor");
            std::string optErr;
            if (uv::validateTemplateOptions(w, h, args.contains("lineWidth"), layout.lineWidth,
                    bgArg ? std::string_view(*bgArg) : std::string_view{},
                    inkArg ? std::string_view(*inkArg) : std::string_view{},
                    layout.width, layout.height, layout.background, layout.ink, optErr) != uv::Status::Ok) {
                return {false, optErr, {}, "INVALID_ARGUMENT"};
            }

            std::vector<Vec2f> points;
            std::vector<u32> counts;
            layout.patch = scene.kinds()[slot] == EntityKind::SplinePatch;
            if (layout.patch) {
                const auto* patch = scene.splinePatchParams(id);
                SceneStore::ProfileSurface profile;
                std::vector<UvCell> cells;
                if (patch && patch->hasPatchUV && patchCells(scene, id, profile, cells)) {
                    counts.resize(cells.size());
                    for (size_t i = 0; i < cells.size(); ++i) {
                        const auto loop = patch->patchUV.loop(i, cells[i].key);
                        if (loop.size() < 2) continue;
                        counts[i] = static_cast<u32>(loop.size());
                        for (auto p : loop) points.push_back({static_cast<f32>(p.x), static_cast<f32>(p.y)});
                    }
                    layout.points = points;
                    layout.counts = counts;
                }
            } else {
                const u32 mi = scene.meshIndices()[slot];
                if (!meshes) {
                    HostMeshMeta meta{};
                    if (!scene.resolveMeshMeta(mi, meta) || !meta.hasUvs())
                        return {false, "Object has no UV coordinates", {}, "INVALID_ARGUMENT"};
                    if (state->effects) {
                        hash::FrameValue params = commandArgsToFrameValue(scene, args);
                        params.set("op", hash::FrameValue::makeString("renderTemplate"));
                        params.set("meshIndex", hash::FrameValue::makeNumber(static_cast<f64>(mi)));
                        return suspendForHostEffect(*state, HostEffectKind::UvBufferOp, std::move(params));
                    }
                    return {false, "Object has no UV coordinates", {}, "INVALID_ARGUMENT"};
                }
                const auto* mesh = mi < meshes->size() ? &(*meshes)[mi] : nullptr;
                if (!mesh || !mesh->hasAuthoredUv || mesh->uvs.size() != mesh->positions.size())
                    return {false, "Object has no UV coordinates", {}, "INVALID_ARGUMENT"};
                layout.points = mesh->uvs;
                layout.indices = mesh->indices;
            }
            std::vector<u8> texture;
            if (const auto* asset = enabled("includeTexture") ? uvTexture(scene, id) : nullptr) {
                if (state->viewport.decodeImage && !asset->encodedBytes.empty() &&
                    state->viewport.decodeImage(*asset, texture, layout.textureWidth, layout.textureHeight)) {
                    layout.texture = texture;
                } else if (!state->viewport.decodeImage && state->effects) {
                    auto* fx = state->effects;
                    const u32 rSlot = fx->nextRequestSlot();
                    if (const auto* rep = fx->replyFor(rSlot)) {
                        if (!rep->ok || rep->blob.empty())
                            return {false, rep->errorMessage.empty() ? "Cannot decode UV template texture" : rep->errorMessage,
                                    {}, staticErrorCode(rep->errorCode.empty() ? "INVALID_ARGUMENT" : rep->errorCode)};
                        layout.textureWidth  = static_cast<u32>(rep->data.findKey("width") ? rep->data.findKey("width")->asNumber(0) : 0);
                        layout.textureHeight = static_cast<u32>(rep->data.findKey("height") ? rep->data.findKey("height")->asNumber(0) : 0);
                        texture = rep->blob;
                        layout.texture = texture;
                    } else {
                        fx->queueRequest(rSlot, HostEffectKind::ImageDecode, reply::record({
                            {"op", "decodeRgba"}, {"assetUid", asset->uid.toHex()}, {"path", asset->path}
                        }), asset->encodedBytes);
                        return CommandResult::suspendForHostEffects();
                    }
                } else {
                    return {false, "Cannot decode UV template texture", {}, "INVALID_ARGUMENT"};
                }
            }

            std::vector<u8> png;
            u32 elements;
            if (!uv_tools::renderUvTemplate(layout, png, elements, ExpansionBudget::available()))
                return {false, "Invalid UV layout or insufficient memory for template", {}, "INVALID_ARGUMENT"};
            auto base64 = hash::encodeBase64(png);
            auto dataUrl = "data:image/png;base64," + base64;
            return CommandResult::fields({{"id", scene.guids()[slot].toHex()}, {"width", w}, {"height", h},
                {"elements", elements}, {"mime", "image/png"}, {"bytes", png.size()},
                {"base64", std::move(base64)}, {"dataUrl", std::move(dataUrl)}}, id);
        });

    bus.registerCommand(
        {"uv.window", "Open, focus, close, or inspect the detached uvedit UV inspection window.",
         {{"action", ArgType::String, true}, {"id", ArgType::EntityId, false}}},
        [&scene, state](const CommandArgs& args) -> CommandResult {
            const std::string act = toLowerCopy(*CommandBus::getArg<std::string>(args, "action"));
            if (act != "open" && act != "focus" && act != "close" && act != "status" && act != "inspect" && act != "toggle") {
                return {false, "Invalid uv.window action: " + act, {}, "INVALID_ARGUMENT"};
            }
            if (!state->effects) {
                if (const auto* eid = CommandBus::getArg<EntityId>(args, "id"); eid && eid->isValid() && scene.isAlive(*eid)) {
                    scene.selectSingle(*eid);
                }
            }
            if (const auto& uv = state->viewport.uvWindow; uv && uv->isOpen) {
                if (act == "open" || act == "focus") {
                    if (uv->openOrFocus) uv->openOrFocus();
                } else if (act == "close") {
                    if (uv->close) uv->close();
                } else if (act == "toggle") {
                    if (uv->isOpen()) { if (uv->close) uv->close(); }
                    else { if (uv->openOrFocus) uv->openOrFocus(); }
                }
                const bool open = uv->isOpen();
                state->uvWindowOpen = open;
                return CommandResult::fields({{"open", open}});
            }
            if (state->effects) {
                auto* fx = state->effects;
                const u32 rSlot = fx->nextRequestSlot();
                if (const auto* rep = fx->replyFor(rSlot)) {
                    if (!rep->ok) {
                        return {false, rep->errorMessage.empty() ? "UV window operation failed" : rep->errorMessage,
                                {}, staticErrorCode(rep->errorCode)};
                    }
                    if (const auto* o = rep->data.findKey("open"); o && o->kind == FrameValue::Kind::Bool) {
                        state->uvWindowOpen = o->boolVal;
                    }
                    ++state->viewRevision;
                    return CommandResult::data(rep->data);
                }
                hash::FrameValue params = commandArgsToFrameValue(scene, args);
                params.set("op", hash::FrameValue::makeString("uvWindow"));
                params.set("action", hash::FrameValue::makeString(act));
                fx->queueRequest(rSlot, HostEffectKind::ViewWindowOp, std::move(params));
                return CommandResult::suspendForHostEffects();
            }
            if (act == "open" || act == "focus") state->uvWindowOpen = true;
            else if (act == "close") state->uvWindowOpen = false;
            else if (act == "toggle") state->uvWindowOpen = !state->uvWindowOpen;
            return CommandResult::fields({{"open", state->uvWindowOpen}});
        });
}

} // namespace frame::editor::ai_detail

#include "frame_ai_internal.hpp"
#include "editor/animation_edit.hpp"
#include "geometry/cage_resolver.hpp"
#include "core/expansion_budget.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <limits>
#include <numeric>

namespace frame::editor::ai_detail {

namespace {
// The web session already owns transforms, enabled Target bindings, order,
// explicit pivots and the clock. Ask the host only for the live PSR key
// intervals and the implicit geometry pivots needed by orientation.
std::vector<u8> timedBindings(const SceneStore& scene, HostEffectContext::TimedRead& read) {
    const auto& graph = read.graph;
    std::vector<u8> rows(graph.nodes.size() * 17u);
    for (const auto& node : graph.nodes)
        if (node.targetSlot < graph.nodes.size()) rows[node.targetSlot * 17u + 16u] = 1u;
    for (u32 i = 0; i < graph.nodes.size(); ++i) {
        const auto dense = scene.toDense(graph.owners[i]);
        auto* row = rows.data() + i * 17u;
        scene.guids()[dense].toWireBytes(row);
        row[16] = (row[16] || (graph.nodes[i].flags & anim_edit::kGraphNodeCamera)) &&
                  !scene.hasExplicitPivot(dense);
        if (row[16]) read.pivots.push_back(i);
    }
    return rows;
}

bool bindTimedChannels(HostEffectContext::TimedRead& read, anim_edit::TimedGraphRequest& req,
                       std::span<const u8> bytes, std::vector<anim::AxisKey>& keys) {
    struct Header { f64 endFrame; u32 morph, tracks; } h{};
    static_assert(sizeof(Header) == 16);
    if (bytes.size() < sizeof(h)) return false;
    std::memcpy(&h, bytes.data(), sizeof(h));
    bytes = bytes.subspan(sizeof(h));
    if (!std::isfinite(h.endFrame) || h.endFrame < 0 || h.morph > 1) return false;
    req.endFrame = h.endFrame;
    req.morphEditActive = h.morph != 0;
    for (const auto slot : read.pivots) {
        PackedFrame pivot;
        if (bytes.size() < sizeof(pivot)) return false;
        std::memcpy(pivot.data(), bytes.data(), sizeof(pivot));
        bytes = bytes.subspan(sizeof(pivot));
        auto& matrix = read.graph.nodes[slot].pivotMm;
        matrix = Mat4d::unpackAffine(pivot.data());
        if (!matrix.finite()) return false;
    }
    return anim_edit::readTimedTracks(bytes, h.tracks, static_cast<u32>(read.graph.nodes.size()),
                                      read.graph.tracks, keys);
}

// Commands share a single graph binding and evaluator. A physical-time
// read needs one key interval per channel. A trajectory needs all intervals.
std::optional<CommandResult> evaluateTimedRead(SceneStore& scene, HostEffectContext* host,
                                              std::span<const EntityId> ids,
                                              anim_edit::TimedGraphRequest& req,
                                              anim_edit::TimedGraphResult& out) {
    const auto& tl = scene.animation().timeline();
    req.fps = tl.fps;
    req.startFrame = tl.startFrame;
    req.endFrame = tl.endFrame;
    const bool trajectory = req.mode == anim_edit::TimedGraphMode::Trajectory;
    const auto slot = host ? host->nextRequestSlot() : 0u;
    auto* replyData = host ? host->replyFor(slot) : nullptr;
    if (replyData && !replyData->ok) return finishHostReply(*replyData);
    if (host && !replyData) host->timedGraph = std::make_unique<HostEffectContext::TimedRead>();
    if (host && !host->timedGraph) return CommandResult{false, "Missing timed graph", {}, "STALE_FRAME"};
    SceneStore::TimedGraph local;
    auto& graph = host ? host->timedGraph->graph : local;
    std::vector<anim::AxisKey> keys;
    if (!replyData) {
        if (!scene.bindTimedGraph(ids, graph, !host)) {
            if (trajectory) return std::nullopt;
            return CommandResult{false, "Expected distinct existing owners with finite transforms", {}, "INVALID_ARGUMENT"};
        }
        if (host) {
            const f64 frame = req.frameFromSeconds();
            host->queueRequest(slot, trajectory ? hash::FrameValue::makeNull()
                                                : hash::FrameValue::makeNumber(std::isfinite(frame) ? frame : 0.0),
                               timedBindings(scene, *host->timedGraph));
            return CommandResult::suspendForHostEffects();
        }
        req.morphEditActive = scene.hasActiveMorphEditSession();
    } else if (!bindTimedChannels(*host->timedGraph, req, replyData->blob, keys)) {
        return CommandResult{false, "Invalid timed channel read", {}, "INVALID_ARGUMENT"};
    }
    std::string error;
    const auto status = graph.evaluate(req, out, &error);
    if (status != anim_edit::Status::Ok) {
        if (!trajectory) return CommandResult{false, error, {}, anim_edit::statusErrorCode(status)};
        out = {}; // An unavailable trajectory has no keys on either host.
    }
    return std::nullopt;
}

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

static bool uvSubset(const CommandArgs& args, const char* key, size_t count, std::vector<u32>& out,
                     std::vector<u8>* membership = nullptr) {
    if (ValueArgument arg{args, key}; arg) {
        const auto& list = arg.value();
        if (!list.isArray() || count > UINT32_MAX) return false;
        std::vector<f64> raw;
        raw.reserve(list.arrayVal.size());
        for (const auto& item : list.arrayVal) {
            if (!item.isNumber()) return false;
            raw.push_back(item.asNumber(-1));
        }
        std::string error;
        return uv::validateUvSubset(raw, static_cast<u32>(count), membership, out, error) == uv::Status::Ok;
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
    ExpansionBudget heap;
    if (cells.size() > loops.max_size() || !heap.take(cells.size() * sizeof(loops.front()))) return false;
    loops.reserve(cells.size());
    for (size_t i = 0; i < cells.size(); ++i) loops.push_back(table->loop(i, cells[i].key));
    return uv_tools::measureUv(stats, {}, loops, heap.remaining);
}

static void publishUvStats(reply::Value& out, const uv_tools::LoopStats& s) {
    reply::field(out, "bounds", reply::record({{"min", reply::numbers(s.min.x, s.min.y)}, {"max", reply::numbers(s.max.x, s.max.y)}}));
    reply::field(out, "uvArea", s.area);
    reply::field(out, "flippedCount", s.flipped);
    reply::field(out, "outOfUnitRangeCount", s.outside);
    reply::field(out, "islandCount", s.islands);
}

static CommandResult patchCommand(SceneStore& scene, EntityId id, const CommandArgs& args, Operation op,
    uv_tools::UvFaces projection = {}, const uv::TransformPlan& transform = {}) {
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
        publishUvStats(root, stats);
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
            if (!points || !points->isArray() || points->arrayVal.size() > UINT32_MAX)
                return {false, "UV corner count does not match the cell", {}, "INVALID_ARGUMENT"};
            for (const auto& p : points->arrayVal) {
                if (!p.isArray() || p.arrayVal.size() != 2 || !p.arrayVal[0].isNumber() || !p.arrayVal[1].isNumber())
                    return {false, "UV coordinates must be [u,v] pairs", {}, "INVALID_ARGUMENT"};
                coords.push_back({p.arrayVal[0].asNumber(NAN), p.arrayVal[1].asNumber(NAN)});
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
            if (!transform.apply(coords)) return {false, "UV transform produced non-finite coordinates", {}, "INVALID_ARGUMENT"};
        }
    }
    std::optional<SplinePatchParams> next;
    const auto* active = table;
    size_t at = 0;
    std::string error;
    for (size_t k = 0; k < selected.size(); ++k) {
        const size_t i = selected[k], n = counts[k];
        const auto old = active ? active->loop(i, cells[i].key) : std::span<const Vec2d>{};
        const auto loop = std::span(coords).subspan(at, n);
        at += n;
        const auto sides = op == Operation::UvSet ? std::optional{cells[i].vertices.size()} : std::nullopt;
        bool changed;
        if (uv::patchLoopChange(old, loop, sides, changed, error) != uv::Status::Ok)
            return {false, error, {}, "INVALID_ARGUMENT"};
        if (!changed) continue;
        if (!next) {
            if (current) next.emplace(*current);
            else next.emplace();
            next->patchUV.byIndex.resize(cells.size());
            active = &next->patchUV;
        }
        auto& row = next->patchUV.byIndex[i];
        row.assign(loop.begin(), loop.end());
        next->patchUV.byKey[cells[i].key] = row;
    }
    uv_tools::LoopStats stats;
    if (op != Operation::UvSet && !measurePatch(stats, active, cells))
        return {false, "Invalid UV coordinates or insufficient memory for statistics", {}, "INVALID_ARGUMENT"};
    if (next) {
        auto& uv = next->patchUV;
        if (!uv.uid.isValid()) uv.uid = scene.allocateFreshGuid();
        ++uv.revision;
        next->hasPatchUV = true;
        scene.setSplinePatchParams(id, *next, true);
    }
    if (op == Operation::UvSet)
        return CommandResult::fields({{"id", hash}, {"hasUV", true}, {"domain", "patch"}, {"cellCount", cells.size()},
            {"updated", selected.size()}, {"revision", active ? active->revision : 0u}}, id);
    auto result = CommandResult::fields({{"id", hash}, {"domain", "patch"}}, id);
    if (op == Operation::UvUnwrap) {
        const auto* method = CommandBus::getArg<std::string>(args, "method");
        reply::field(result.value->root, "method", method ? *method : "atlas");
        reply::field(result.value->root, "cellCount", selected.size());
    } else reply::field(result.value->root, "transformed", selected.size());
    publishUvStats(result.value->root, stats);
    return result;
}
} // namespace

void registerAnimationAndUv(CommandBus& bus, SceneStore& scene, std::vector<CanonicalMesh>* meshes,
    const std::shared_ptr<FrameAiSessionState>& state) {
    auto readDouble = makeReadDouble();
    auto resolveEntity = makeResolveEntity(scene);

    // =========================================================================
    // 7. Animation & Curves (12 canonical tools — exact Web schemas)
    // =========================================================================
    bus.registerCommand(Operation::AnimationCapture,
        [&scene, meshes, state, resolveEntity](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, args);
            }
            const EntityId id = resolveEntity(args, "id");
            if (!scene.isAlive(id)) return {false, "Select an entity to keyframe"};
            const f64 frame = scene.animation().timeline().currentFrame;
            if (!scene.animation().setEntityPsrKeysWithUndo(scene, id, frame)) return {false, "Failed to set keyframe"};
            return {true, "Keyframed @" + std::to_string(std::llround(frame)), id};
        });

    bus.registerCommand(Operation::AnimationInspect,
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, args);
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

    bus.registerCommand(Operation::AnimationKey,
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, args);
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
                const auto pose = scene.readAuthorPose(id, frame);
                if (!pose) return {false, "Invalid animated pose", {}, "INVALID_ARGUMENT"};
                keq.checkPsrWorld = true;
                keq.localMm = pose->local;
                keq.parentWorldMm = pose->parent;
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
                const auto worldSafe = [&](f64 time) {
                    const auto pose = scene.readAuthorPose(id, time);
                    return pose && SceneFrame::fromMm(pose->world).finite();
                };
                const auto current = anim.timeline().currentFrame;
                if (!worldSafe(frame) || (current != frame && !worldSafe(current))) {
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
        auto clock = anim_edit::makeTimelineClock(tl, scene.hasActiveMorphEditSession());
        anim_edit::applyTimelineTransport(clock, op, loopVal);
        if (op == anim_edit::TransportOp::Play) scene.animation().resetPlaybackClock();
        else if (op == anim_edit::TransportOp::Pause) scene.animation().stopPlayback();
        anim_edit::writeTimelineClock(tl, clock);
        if (state) {
            ++state->timelineRevision;
            if (state->effects) {
                const char* opStr = (op == anim_edit::TransportOp::Play) ? "play"
                                  : (op == anim_edit::TransportOp::Pause) ? "pause" : "loop";
                state->effects->emitPostEffect(HostNotice::AnimTransport, reply::record({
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

    bus.registerCommand(Operation::AnimationLoop,
        [applyTimelineTransportCmd](const CommandArgs& args) -> CommandResult {
            const bool en = *CommandBus::getArg<bool>(args, "enabled");
            return applyTimelineTransportCmd(anim_edit::TransportOp::SetLoop, en, en ? "Loop ON" : "Loop OFF");
        });

    bus.registerCommand(Operation::AnimationPlay,
        [applyTimelineTransportCmd](const CommandArgs&) -> CommandResult {
            return applyTimelineTransportCmd(anim_edit::TransportOp::Play, false, "Playing");
        });
    bus.registerCommand(Operation::AnimationPause,
        [applyTimelineTransportCmd](const CommandArgs&) -> CommandResult {
            return applyTimelineTransportCmd(anim_edit::TransportOp::Pause, false, "Paused");
        });

    bus.registerCommand(Operation::AnimationSeek,
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, args);
            }
            const i64 fInt = *CommandBus::getArg<i64>(args, "frame");
            auto& tl = scene.animation().timeline();
            auto clock = anim_edit::makeTimelineClock(tl, scene.hasActiveMorphEditSession());
            std::optional<f64> fromOpt;
            if (const auto* fromF = CommandBus::getArg<i64>(args, "fromFrame")) fromOpt = static_cast<f64>(*fromF);
            anim_edit::PhysicsClockAction physAction = anim_edit::PhysicsClockAction::None;
            std::string err;
            const auto st = anim_edit::planSeek(clock, static_cast<f64>(fInt), fromOpt, physAction, &err);
            if (st != anim_edit::Status::Ok) {
                return {false, err, {}, anim_edit::statusErrorCode(st)};
            }
            scene.animation().stopPlayback();
            anim_edit::writeTimelineClock(tl, clock);
            if (physAction == anim_edit::PhysicsClockAction::ResetAtZero) {
                scene.restoreAllSplinePhysicsToRest();
            }
            scene.animation().evaluateIntoScene(scene, clock.currentFrame);
            if (meshes) {
                scene.animation().evaluatePointDeforms(scene, *meshes, clock.currentFrame);
                if (physAction == anim_edit::PhysicsClockAction::ResetAtZero && scene.hasActivePhysics()) {
                    scene.publishCad(*meshes);
                }
            }
            if (state) {
                ++state->timelineRevision;
            }
            JobSystem jobs(1);
            scene.evaluateHierarchy(jobs);
            return CommandResult::fields({{"frame", fInt}});
        });

    bus.registerCommand(Operation::AnimationSampleTransforms,
        [&scene, meshes, state, readDouble](const CommandArgs& args) -> CommandResult {
            const auto& ids = *CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            anim_edit::TimedGraphRequest req{};
            req.timeSecOrFrame = readDouble(args, "timeSec", 0.0);
            auto* host = meshes ? nullptr : state->effects;
            anim_edit::TimedGraphResult out;
            if (auto stop = evaluateTimedRead(scene, host, ids, req, out)) return std::move(*stop);
            struct Samples { std::vector<Guid128> ids; std::vector<Mat4d> worlds; };
            auto samples = std::make_shared<Samples>();
            samples->worlds = std::move(out.worldsMm);
            samples->ids.reserve(ids.size());
            for (const auto id : ids) samples->ids.push_back(scene.guids()[scene.toDense(id)]);
            auto result = CommandResult::fields({{"timeSec", req.timeSecOrFrame}, {"frame", out.evaluatedFrame},
                {"fps", req.fps}, {"objects", reply::array()}}, host ? EntityId::invalid() : ids.front());
            if (!host) reply::field(result.value->root, "items", reply::array());
            result.value->view("objects", ids.size(), [samples](size_t i, auto& row) {
                row = reply::record({{"id", samples->ids[i].toHex()}, {"world", reply::matrix(samples->worlds[i], 4)}});
            });
            // Desktop also exposes the legacy metre position and mm matrix.
            // Both lazy views retain their ordered sample across later batch edits.
            if (!host) {
                result.value->view("items", ids.size(), [samples](size_t i, auto& row) {
                    const auto& wm = samples->worlds[i];
                    row = reply::record({{"id", samples->ids[i].toHex()}, {"pos", reply::xyz(wm.translationVec() * .001)},
                        {"matrix", reply::matrix(wm, 4)}});
                });
            }
            return result;
        });

    bus.registerCommand(Operation::AnimationTangent,
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, args);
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

    bus.registerCommand(Operation::AnimationTrajectory,
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const auto* frame = CommandBus::getArg<i64>(args, "frame");
            auto* host = meshes ? nullptr : state->effects;
            anim_edit::TimedGraphRequest req{};
            req.mode = anim_edit::TimedGraphMode::Trajectory;
            req.hasSampleFrame = frame || !host;
            req.timeSecOrFrame = frame ? static_cast<f64>(*frame) : scene.animation().timeline().currentFrame;
            req.sampleCount = host ? 0u : 32u;
            anim_edit::TimedGraphResult traj;
            if (auto stop = evaluateTimedRead(scene, host, {&id, 1}, req, traj)) return std::move(*stop);

            // Desktop includes a uniform polyline and a nullable current sample.
            // The browser reports a sample only for an explicit keyed query.
            auto result = host
                ? CommandResult::fields({{"id", scene.guids()[scene.toDense(id)].toHex()}, {"keys", reply::array()}})
                : CommandResult::fields({{"samples", reply::array()}, {"keys", reply::array()}}, id);
            if (traj.hasSample)
                reply::field(result.value->root, "sample",
                             reply::record({{"frame", traj.evaluatedFrame}, {"position", reply::xyz(traj.sampleLocal)},
                                            {"world", reply::xyz(traj.sampleWorld)}}));
            else if (!host) reply::field(result.value->root, "sample", nullptr);
            result.value->bind(result.value->root, "keys", std::move(traj.trajectoryKeys),
                [web = host != nullptr](const auto& tk, auto& row) {
                    row = reply::object(5);
                    reply::field(row, "frame", tk.frame);
                    reply::field(row, "position", reply::xyz(tk.localPos));
                    if (web) reply::field(row, "world", reply::xyz(tk.worldPos));
                    reply::field(row, "in", reply::xyz(tk.inVec));
                    reply::field(row, "out", reply::xyz(tk.outVec));
                    if (!web) reply::field(row, "world", reply::xyz(tk.worldPos));
                });
            if (!host)
                result.value->bind(result.value->root, "samples", std::move(traj.trajectorySamples),
                    [](const Vec3d& p, auto& row) { row = reply::xyz(p); });
            return result;
        });

    bus.registerCommand(Operation::CurvesInspect,
        [&scene, state](const CommandArgs&) -> CommandResult {
            if (!state->viewport.getCurvesState && state->effects) {
                return suspendForHostEffect(*state);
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

    bus.registerCommand(Operation::CurvesView,
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, args);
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
            }

            return CommandResult::fields({{"open", state->curvesVisible}, {"mode", state->curvesMode},
                {"axes", reply::list(state->curvesAxes)}});
        });

    // =========================================================================
    // 8. UV Tools (6 canonical tools — exact Web schemas)
    // =========================================================================
    bus.registerCommand(Operation::UvInspect,
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, args);
            }
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            if (scene.kinds()[scene.toDense(id)] == EntityKind::SplinePatch)
                return patchCommand(scene, id, args, Operation::UvInspect);
            if (!meshes) {
                return {false, "Mesh not available"};
            }
            const u32 slot = scene.toDense(id);
            const u32 mi = scene.meshIndices()[slot];
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            const CanonicalMesh& cm = (*meshes)[mi];
            const size_t tc = cm.indices.size() / 3u;
            const bool hasUv = cm.hasAuthoredUv && cm.uvs.size() == cm.positions.size();
            uv_tools::LoopStats stats{};
            f32 coverage = 0;
            if (hasUv && tc && !uv_tools::measureUv(stats, cm.uvs, {}, ExpansionBudget::available(), cm.indices, &coverage))
                return {false, "Invalid UV coordinates or insufficient memory for statistics", {}, "INVALID_ARGUMENT"};
            const bool incTris = CommandBus::getArg<bool>(args, "includeTriangles") ? *CommandBus::getArg<bool>(args, "includeTriangles") : false;
            const auto* maxItems = CommandBus::getArg<i64>(args, "maxItems");
            if (maxItems && *maxItems < 1) return {false, "maxItems must be positive", {}, "INVALID_ARGUMENT"};
            const auto plugin = pluginAuthoring(scene, id);
            auto result = CommandResult::fields({{"id", scene.guids()[slot].toHex()},
                {"objectType", objectType(scene, id, plugin ? &*plugin : nullptr)},
                {"domain", "mesh"}, {"hasUV", hasUv}, {"hasAuthoredUv", hasUv},
                {"tagUid", nullptr}, {"triangleCount", tc}, {"texture", uvTextureInfo(scene, id)},
                {"coverage", coverage}, {"islands", stats.islands}, {"flippedTris", stats.flipped},
                {"hasCustomUvProjection", cm.hasCustomUvProjection}}, id);
            publishUvStats(result.value->root, stats);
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

    const auto publishUvMesh = [&scene, meshes, commit = makeCommitMeshUndo(scene, meshes, state)](
        EntityId id, u32 original, std::optional<std::span<const Vec2f>> corners,
        const char* label, CommandResult result, std::optional<std::span<const u32>> faces = {},
        std::span<const u8> membership = {}) -> CommandResult {
        auto* tag = corners ? scene.morphTag(id) : nullptr;
        if (tag && (tag->isSplineDomain || tag->restPositions.empty())) tag = nullptr;
        const auto& source = (*meshes)[original];
        CanonicalMesh next = source;
        std::optional<MorphTag> remapped;
        if (corners) {
            std::vector<u32> splitSources;
            if (!next.assignCornerUvs(*corners, tag ? &splitSources : nullptr, faces, membership))
                return {false, "Invalid UV index", {}, "INVALID_ARGUMENT"};
            if (!splitSources.empty()) {
                remapped = *tag;
                if (!remapped->appendPolygonRows(next, splitSources))
                    return {false, "Cannot preserve polygon Morph vertex domain", {}, "UNSUPPORTED"};
                ++remapped->evalRevision;
            }
        } else {
            next.hasAuthoredUv = false;
            next.uvs.clear();
        }
        // The slot assignment can grow the mesh vector. No borrowed mesh or
        // corner span is read after it. Morph validation has already succeeded.
        CanonicalMesh displaced;
        const u32 slot = assignDesktopMeshSlot(scene, *meshes, id, std::move(next), &displaced);
        if (remapped) {
            std::swap(*tag, *remapped);
            scene.markCadDirty();
        }
        commit(id, slot, std::move(displaced), label, std::nullopt, std::nullopt, std::nullopt,
               true, original, std::move(remapped));
        return result;
    };

    bus.registerCommand(Operation::UvUnwrap,
        [&scene, meshes, state, publishUvMesh, readDouble](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, args);
            }
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!scene.isAlive(id)) return {false, "Mesh not available"};
            const u32 slot = scene.toDense(id);
            const auto* method = CommandBus::getArg<std::string>(args, "method");
            const std::string name = method ? toLowerCopy(*method) : "atlas";
            const auto* axis = CommandBus::getArg<std::string>(args, "axis");
            const std::string direction = axis ? toLowerCopy(*axis) : "y";
            uv_tools::UvFaces faces{};
            std::string uErr;
            if (uv::parseUnwrapRequest(name, direction, readDouble(args, "padding", .01), readDouble(args, "scale", 1.0), faces, uErr) != uv::Status::Ok) {
                return {false, uErr, {}, "INVALID_ARGUMENT"};
            }
            if (scene.kinds()[slot] == EntityKind::SplinePatch)
                return patchCommand(scene, id, args, Operation::UvUnwrap, faces);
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
            std::vector<Vec2f> projected(source.indices.size());
            if (partial) {
                faces.subset = subset;
                if (source.hasAuthoredUv) for (size_t i = 0; i < projected.size(); ++i) {
                    if (source.indices[i] >= source.uvs.size()) return {false, "Invalid source UVs", {}, "INVALID_ARGUMENT"};
                    projected[i] = source.uvs[source.indices[i]];
                }
            }
            if (!uv_tools::projectUvFaces(faces, projected, {})) return {false, "Invalid UV projection", {}, "INVALID_ARGUMENT"};
            uv_tools::LoopStats stats{};
            f32 coverage = 0;
            if (!uv_tools::measureUv(stats, projected, {}, ExpansionBudget::available(), {}, &coverage))
                return {false, "Invalid UV coordinates or insufficient memory for statistics", {}, "INVALID_ARGUMENT"};
            auto result = CommandResult::fields({{"id", scene.guids()[slot].toHex()}, {"domain", "mesh"}, {"method", name},
                {"triangleCount", partial ? subset.size() : total}, {"islands", stats.islands}, {"coverage", coverage}}, id);
            publishUvStats(result.value->root, stats);
            if (partial && subset.empty() && source.hasAuthoredUv) return result;
            return publishUvMesh(id, origMi, projected, "UV Unwrap", std::move(result));
        });

    bus.registerCommand(Operation::UvSet,
        [&scene, meshes, state, publishUvMesh](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, args);
            }
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            if (scene.kinds()[scene.toDense(id)] == EntityKind::SplinePatch)
                return patchCommand(scene, id, args, Operation::UvSet);
            if (!meshes) {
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
            const auto& before = (*meshes)[origMi];
            if (hasRemove) {
                if (!before.hasAuthoredUv && before.uvs.empty()) {
                    return CommandResult::fields({{"hasUV", false}}, id);
                }
                return publishUvMesh(id, origMi, std::nullopt, "Remove UVs", CommandResult::fields({{"hasUV", false}}, id));
            }
            if (hasTriangles) {
                const auto nums = triStr.numbers();
                const size_t tc = before.indices.size() / 3u;
                if (nums.size() != tc * 6u) {
                    return {false, "triangles requires exactly 6 * triangleCount finite UV floats"};
                }
                std::vector<Vec2f> corners(tc * 3u);
                for (size_t c = 0; c < corners.size(); ++c) {
                    const Vec2f uv{static_cast<f32>(nums[c * 2]), static_cast<f32>(nums[c * 2 + 1])};
                    if (!std::isfinite(uv.x) || !std::isfinite(uv.y))
                        return {false, "UV coordinates must be finite", {}, "INVALID_ARGUMENT"};
                    corners[c] = uv;
                }
                return publishUvMesh(id, origMi, corners, "Set UVs",
                    CommandResult::fields({{"hasUV", true}, {"domain", "mesh"}, {"triangleCount", tc}}, id));
            }
            return {false, "uv.set requires triangles, cells, or remove:true", {}, "INVALID_ARGUMENT"};
        });

    bus.registerCommand(Operation::UvTransform,
        [&scene, meshes, state, publishUvMesh, readDouble](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, args);
            }
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const auto vectorArg = [&](const char* key, std::vector<f64>& storage) -> uv::VectorInput {
                const ValueArgument value{args, key};
                if (!value || value.emptyText()) return std::nullopt;
                storage = value.numbers();
                return std::span<const f64>(storage);
            };
            const auto flag = [&](const char* key) {
                const auto* value = CommandBus::getArg<bool>(args, key);
                return value && *value;
            };
            std::vector<f64> t, s, p;
            uv::TransformPlan plan{};
            std::string error;
            if (uv::validateTransformRequest(vectorArg("translate", t), vectorArg("scale", s),
                    flag("flipU"), flag("flipV"), readDouble(args, "rotate", 0), vectorArg("pivot", p),
                    flag("normalize"), readDouble(args, "padding", .01), plan, error) != uv::Status::Ok)
                return {false, error, {}, "INVALID_ARGUMENT"};
            if (scene.kinds()[scene.toDense(id)] == EntityKind::SplinePatch)
                return patchCommand(scene, id, args, Operation::UvTransform, {}, plan);
            if (args.contains("cells")) return {false, "cells is only supported on spline_patch", {}, "INVALID_ARGUMENT"};
            if (!meshes) {
                return {false, "Mesh not available"};
            }
            const u32 origMi = scene.meshIndices()[scene.toDense(id)];
            if (origMi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            const auto& source = (*meshes)[origMi];
            if (source.uvs.empty() || source.uvs.size() != source.positions.size())
                return {false, "Mesh has no UV coordinates", {}, "INVALID_ARGUMENT"};
            const size_t tc = source.indices.size() / 3;
            std::vector<u32> selectedFaces;
            std::vector<u8> isSelFace;
            std::optional<std::span<const u32>> subset;
            if (args.contains("faces")) {
                if (!uvSubset(args, "faces", tc, selectedFaces, &isSelFace))
                    return {false, "Invalid face index", {}, "INVALID_ARGUMENT"};
                subset = selectedFaces;
            }
            const auto count = subset ? subset->size() : tc;
            std::vector<Vec2f> outCorners(count * 3);
            bool changed = false;
            if (tc && !plan.applyFaces(source.uvs, source.indices, subset, outCorners, changed, error))
                return {false, error, {}, "INVALID_ARGUMENT"};
            if (!changed && source.hasAuthoredUv) return {true, "Transformed UVs", id};

            return publishUvMesh(id, origMi, outCorners, "Transform UVs", {true, "Transformed UVs", id},
                                 subset, isSelFace);
        });

    bus.registerCommand(Operation::UvRenderTemplate,
        [&scene, meshes, state, readDouble](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, args);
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

    bus.registerCommand(Operation::UvWindow,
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
                if (auto* rep = fx->replyFor(rSlot)) {
                    if (!rep->ok) {
                        return {false, rep->errorMessage.empty() ? "UV window operation failed" : rep->errorMessage,
                                {}, staticErrorCode(rep->errorCode)};
                    }
                    if (const auto* o = rep->data.findKey("open"); o && o->kind == FrameValue::Kind::Bool) {
                        state->uvWindowOpen = o->boolVal;
                    }
                    ++state->viewRevision;
                    return CommandResult::data(std::move(rep->data));
                }
                hash::FrameValue params = commandArgsToFrameValue(scene, args);
                params.set("action", hash::FrameValue::makeString(act));
                fx->queueRequest(rSlot, std::move(params));
                return CommandResult::suspendForHostEffects();
            }
            if (act == "open" || act == "focus") state->uvWindowOpen = true;
            else if (act == "close") state->uvWindowOpen = false;
            else if (act == "toggle") state->uvWindowOpen = !state->uvWindowOpen;
            return CommandResult::fields({{"open", state->uvWindowOpen}});
        });
}

} // namespace frame::editor::ai_detail

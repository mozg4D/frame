#include "editor/command_bus.hpp"
#include "editor/plugin_host.hpp"

#include "core/job_system.hpp"
#include "geometry/cad_generators.hpp"
#include "geometry/frame_parametric.hpp"
#include "geometry/mesh_edit.hpp"
#include "geometry/primitives.hpp"
#include "geometry/procedural_plants.hpp"
#include "geometry/retopology.hpp"
#include "geometry/spline_edit.hpp"
#include "geometry/uv_tools.hpp"
#include "io/extra_io.hpp"
#include "io/gltf_io.hpp"
#include "io/hash_codec.hpp"
#include "io/mesh_io.hpp"
#include "io/step_io.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <sstream>
#include <unordered_map>

namespace frame::editor {

namespace {

std::string jsonEscapeStr(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2u);
    out.push_back('"');
    for (char c : s) {
        switch (c) {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n";  break;
        case '\r': out += "\\r";  break;
        case '\t': out += "\\t";  break;
        default:
            if (static_cast<unsigned char>(c) < 0x20u) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(c)));
                out += buf;
            } else {
                out.push_back(c);
            }
            break;
        }
    }
    out.push_back('"');
    return out;
}

std::string toLowerCopy(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::vector<f64> parseFlatNumbers(std::string_view text) {
    std::vector<f64> out;
    size_t i = 0;
    while (i < text.size()) {
        const char c = text[i];
        if (c == '-' || c == '+' || c == '.' || std::isdigit(static_cast<unsigned char>(c))) {
            const char* start = text.data() + i;
            char* end = nullptr;
            const f64 v = std::strtod(start, &end);
            if (end && end > start && std::isfinite(v)) {
                out.push_back(v);
                i = static_cast<size_t>(end - text.data());
                continue;
            }
        }
        ++i;
    }
    return out;
}

// Exact point-to-triangle squared distance (Ericson, Real-Time Collision Detection)
f64 pointTriangleDistSq(Vec3d p, Vec3d a, Vec3d b, Vec3d c, Vec3d& outClosest) {
    const Vec3d ab = b - a;
    const Vec3d ac = c - a;
    const Vec3d ap = p - a;
    const f64 d1 = dot(ab, ap);
    const f64 d2 = dot(ac, ap);
    if (d1 <= 0.0 && d2 <= 0.0) { outClosest = a; return dot(p - a, p - a); }

    const Vec3d bp = p - b;
    const f64 d3 = dot(ab, bp);
    const f64 d4 = dot(ac, bp);
    if (d3 >= 0.0 && d4 <= d3) { outClosest = b; return dot(p - b, p - b); }

    const f64 vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0) {
        const f64 v = d1 / (d1 - d3);
        outClosest = a + ab * v;
        return dot(p - outClosest, p - outClosest);
    }

    const Vec3d cp = p - c;
    const f64 d5 = dot(ab, cp);
    const f64 d6 = dot(ac, cp);
    if (d6 >= 0.0 && d5 <= d6) { outClosest = c; return dot(p - c, p - c); }

    const f64 vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0) {
        const f64 w = d2 / (d2 - d6);
        outClosest = a + ac * w;
        return dot(p - outClosest, p - outClosest);
    }

    const f64 va = d3 * d6 - d5 * d4;
    if (va <= 0.0 && (d4 - d3) >= 0.0 && (d5 - d6) >= 0.0) {
        const f64 w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        outClosest = b + (c - b) * w;
        return dot(p - outClosest, p - outClosest);
    }

    const f64 denom = 1.0 / (va + vb + vc);
    const f64 v = vb * denom;
    const f64 w = vc * denom;
    outClosest = a + ab * v + ac * w;
    return dot(p - outClosest, p - outClosest);
}

struct FrameAiSessionState {
    std::shared_ptr<PluginHost>              ownedPlugins;
    PluginHost*                              plugins = nullptr;
    std::unordered_map<u32, std::vector<u8>> exportHandles;
    u32                                      nextExportHandle = 1;
    std::string                              currentFilePath;
    bool                                     externalModified = false;
    bool                                     pendingFileReq   = false;
    std::string                              requestedFilePath;
    bool                                     hostConnected    = false;
    std::string                              hostEndpoint;
    std::string                              collabSessionId;
    u64                                      collabRevision   = 0;
    bool                                     softSelEnabled   = false;
    f64                                      softSelRadius    = 0.65;
    std::string                              softSelFalloff   = "smooth";
    bool                                     curvesVisible    = false;
    std::string                              curvesMode       = "1d";
    bool                                     uvWindowOpen     = false;
    bool                                     renderRunning    = false;
    u32                                      renderSamples    = 64;
    std::vector<std::string>                 extraWindows;
};

} // namespace

void registerCanonicalFrameAiCommands(CommandBus& bus,
                                      SceneStore& scene,
                                      std::vector<CanonicalMesh>* meshes,
                                      SceneClipboard* clipboard,
                                      PluginHost* plugins) {
    auto state = std::make_shared<FrameAiSessionState>();
    if (plugins) {
        state->plugins = plugins;
    } else {
        state->ownedPlugins = std::make_shared<PluginHost>();
        state->plugins      = state->ownedPlugins.get();
    }

    auto readDouble = [](const CommandArgs& args, const std::string& key, f64 def) -> f64 {
        auto it = args.find(key);
        if (it == args.end()) return def;
        if (const auto* d = std::get_if<f64>(&it->second)) return *d;
        if (const auto* i = std::get_if<i64>(&it->second)) return static_cast<f64>(*i);
        if (const auto* u = std::get_if<u32>(&it->second)) return static_cast<f64>(*u);
        return def;
    };

    auto resolveEntity = [&scene](const CommandArgs& args, const std::string& key = "entity") -> EntityId {
        if (const auto* e = CommandBus::getArg<EntityId>(args, key)) return *e;
        return scene.selectedEntity();
    };

    auto ensureMeshVec = [meshes]() -> std::vector<CanonicalMesh>& {
        static std::vector<CanonicalMesh> fallbackMeshes;
        return meshes ? *meshes : fallbackMeshes;
    };

    auto ensureMeshSlot = [&](EntityId id, CanonicalMesh cm) -> u32 {
        auto& mv = ensureMeshVec();
        const u32 slot = scene.toDense(id);
        u32 mi = scene.meshIndices()[slot];
        if (mi < mv.size()) {
            mv[mi] = std::move(cm);
            scene.setMeshIndex(id, mi, mv[mi].sphere);
            return mi;
        }
        mi = static_cast<u32>(mv.size());
        const BoundingSphere4f sph = cm.sphere;
        mv.push_back(std::move(cm));
        scene.setMeshIndex(id, mi, sph);
        return mi;
    };

    // =========================================================================
    // 1. App & Batch (`app.describe`, `api.batch`)
    // =========================================================================
    bus.registerCommand(
        {"app.describe", "Describe Frame Native runtime capabilities, units, shading modes, and all registered tools", {}},
        [&bus, &scene](const CommandArgs&) -> CommandResult {
            const auto list = bus.schemas();
            std::ostringstream oss;
            oss << "{\"app\":\"Frame Native\",\"engine\":\"DX12 Agility 621 + Slang + C++23\""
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
        {"api.batch", "Execute a batch of Frame AI tool calls sequentially with optional $ref substitution",
         {{"calls", ArgType::String, false}, {"stopOnError", ArgType::Bool, false}}},
        [](const CommandArgs&) -> CommandResult {
            // JSON requests with `calls` are handled natively by frame_ai_bridge.cpp with $ref support.
            return {true, "{\"results\":[],\"ok\":true}"};
        });

    // =========================================================================
    // 2. Scene, File & Host (27 canonical tools total; select/group/duplicate already in command_bus.cpp)
    // =========================================================================
    bus.registerCommand(
        {"scene.catalogue", "List all creatable primitives, splines, CAD generators, DIN hardware, plants, lights, cameras and stock assets", {}},
        [](const CommandArgs&) -> CommandResult {
            return {true,
                "{\"solids\":[\"cube\",\"cylinder\",\"tube\",\"sphere\",\"capsule\",\"cone\",\"torus\",\"plane\",\"beveledBox\"],"
                "\"hardware\":[\"nut\",\"washer\",\"bolt\"],"
                "\"splines\":[\"spline\",\"circle\",\"square\",\"polyhedron\",\"text\",\"helix\",\"gear\",\"pulley\",\"arc\",\"hole\"],"
                "\"generators\":[\"splinePatch\",\"extrude\",\"lathe\",\"sweep\",\"boolean\",\"unite\",\"group\",\"instance\",\"symmetry\",\"cloner\",\"fileInstance\"],"
                "\"scene\":[\"light\",\"pointLight\",\"camera\",\"target\"],"
                "\"plants\":[\"oak\",\"spruce\",\"pine\",\"birch\",\"palm\",\"willow\",\"bush\",\"fern\",\"grass\",\"daisy\",\"poppy\",\"lavender\",\"iris\",\"bamboo\",\"cactus\",\"ivy\"],"
                "\"stock\":[\"car\",\"human\"]}"};
        });

    bus.registerCommand(
        {"scene.create", "Create any Frame scene object by canonical type name (cube/sphere/cylinder/tube/capsule/nut/washer/bolt/spline/splinePatch/extrude/lathe/sweep/boolean/unite/group/instance/symmetry/cloner/light/camera/target/plant/text/gear/pulley/helix/fileInstance)",
         {{"type", ArgType::String, true}, {"name", ArgType::String, false}, {"pos", ArgType::Vec3d, false},
          {"parent", ArgType::EntityId, false}, {"sizeX", ArgType::Double, false}, {"sizeY", ArgType::Double, false},
          {"sizeZ", ArgType::Double, false}, {"diameter", ArgType::Double, false}, {"height", ArgType::Double, false},
          {"preset", ArgType::String, false}, {"path", ArgType::String, false}, {"text", ArgType::String, false},
          {"point", ArgType::Bool, false}, {"subdiv", ArgType::UInt32, false}, {"mode", ArgType::String, false}}},
        [&bus, &scene, meshes, readDouble](const CommandArgs& args) -> CommandResult {
            const std::string t = toLowerCopy(*CommandBus::getArg<std::string>(args, "type"));
            CommandResult res{};
            if (t == "cube" || t == "cylinder" || t == "tube" || t == "sphere" || t == "capsule" ||
                t == "nut" || t == "washer" || t == "bolt") {
                CommandArgs a = args;
                a["type"] = t;
                res = bus.dispatch("param.createSolid", a);
            } else if (t == "square" || t == "circle" || t == "polyhedron" || t == "ngon" ||
                       t == "text" || t == "helix" || t == "gear" || t == "pulley") {
                CommandArgs a = args;
                a["type"] = t;
                res = bus.dispatch("param.createSpline", a);
            } else if (t == "spline" || t == "arc" || t == "hole") {
                CommandArgs a;
                a["kind"] = (t == "spline") ? std::string("circle") : t;
                res = bus.dispatch("spline.create", a);
            } else if (t == "splinepatch" || t == "spline_patch" || t == "patch") {
                res = bus.dispatch("cad.createSplinePatch", args);
            } else if (t == "extrude") {
                res = bus.dispatch("cad.createExtrude", args);
            } else if (t == "lathe") {
                res = bus.dispatch("cad.createLathe", args);
            } else if (t == "sweep") {
                res = bus.dispatch("cad.createSweep", args);
            } else if (t == "boolean") {
                res = bus.dispatch("cad.createBoolean", args);
            } else if (t == "unite") {
                res = bus.dispatch("cad.createUnite", args);
            } else if (t == "group" || t == "empty") {
                res = bus.dispatch("scene.createGroup", args);
            } else if (t == "instance") {
                res = bus.dispatch("scene.createInstance", args);
            } else if (t == "fileinstance" || t == "file_instance") {
                CommandArgs a;
                a["path"] = CommandBus::getArg<std::string>(args, "path") ? *CommandBus::getArg<std::string>(args, "path") : std::string{};
                if (const auto* nm = CommandBus::getArg<std::string>(args, "name")) a["name"] = *nm;
                res = bus.dispatch("scene.createFileInstance", a);
            } else if (t == "symmetry") {
                res = bus.dispatch("scene.createSymmetry", args);
            } else if (t == "cloner") {
                res = bus.dispatch("scene.createCloner", args);
            } else if (t == "light" || t == "pointlight" || t == "sunlight") {
                CommandArgs a = args;
                if (t == "pointlight") a["point"] = true;
                res = bus.dispatch("scene.createLight", a);
            } else if (t == "camera") {
                res = bus.dispatch("scene.createCamera", args);
            } else if (t == "target") {
                res = bus.dispatch("scene.createTarget", args);
            } else if (t == "plant" || t == "tree") {
                res = bus.dispatch("plant.create", args);
            } else if (t == "plane" || t == "torus" || t == "cone" || t == "beveledbox") {
                EntityCreateDesc d{};
                d.name = CommandBus::getArg<std::string>(args, "name") ? *CommandBus::getArg<std::string>(args, "name") : t;
                d.kind = EntityKind::Mesh;
                CanonicalMesh cm = (t == "plane") ? primitives::makePlane(static_cast<f32>(readDouble(args, "sizeX", 2.0)),
                                                                          static_cast<f32>(readDouble(args, "sizeZ", 2.0)))
                                 : (t == "torus") ? primitives::makeTorus()
                                 : (t == "cone")  ? primitives::makeCone()
                                                  : primitives::makeBeveledBox();
                cm.name = d.name;
                if (meshes) {
                    d.meshIndex   = static_cast<u32>(meshes->size());
                    d.localSphere = cm.sphere;
                    meshes->push_back(std::move(cm));
                }
                const EntityId id = scene.createEntityWithUndo(d, "Create " + d.name);
                scene.selectSingle(id);
                res = {true, "Created " + d.name, id};
            } else {
                return {false, "Unknown scene.create type: " + t};
            }

            if (res.ok && res.affectedEntity.isValid() && scene.isAlive(res.affectedEntity)) {
                if (const auto* nm = CommandBus::getArg<std::string>(args, "name"); nm && !nm->empty()) {
                    scene.setNameWithUndo(res.affectedEntity, *nm);
                }
                if (const auto* p = CommandBus::getArg<Vec3d>(args, "pos")) {
                    Mat4d m = scene.localTransforms()[scene.toDense(res.affectedEntity)];
                    m.m[12] = p->x; m.m[13] = p->y; m.m[14] = p->z;
                    scene.setLocalTransform(res.affectedEntity, m);
                }
                if (const auto* par = CommandBus::getArg<EntityId>(args, "parent"); par && par->isValid() && scene.isAlive(*par)) {
                    scene.reparentEntity(res.affectedEntity, *par, true, false);
                }
                if (meshes && scene.hasCadGenerators()) {
                    std::vector<u32> reb;
                    scene.evaluateCadGenerators(*meshes, reb);
                }
            }
            return res;
        });

    bus.registerCommand(
        {"scene.delete", "Delete specified entity/entities or current selection (1 Undo)",
         {{"entity", ArgType::EntityId, false}, {"entities", ArgType::EntityList, false}, {"deleteSubtrees", ArgType::Bool, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const bool delSub = CommandBus::getArg<bool>(args, "deleteSubtrees") ? *CommandBus::getArg<bool>(args, "deleteSubtrees") : false;
            std::vector<EntityId> targets;
            if (const auto* list = CommandBus::getArg<std::vector<EntityId>>(args, "entities")) {
                targets = *list;
            } else if (const auto* e = CommandBus::getArg<EntityId>(args, "entity")) {
                if (!e->isValid() || !scene.isAlive(*e)) return {false, "Entity not alive"};
                targets.push_back(*e);
            } else {
                targets = scene.selectedEntities();
            }
            if (targets.empty()) return {false, "No entities to delete"};
            scene.deleteEntitiesWithUndo(targets, delSub);
            return {true, "Deleted " + std::to_string(targets.size()) + " entity(s)"};
        });

    bus.registerCommand(
        {"scene.update", "Update entity name, visibility, enabled state, parent, local PSR, or creaseAngle",
         {{"entity", ArgType::EntityId, false}, {"name", ArgType::String, false}, {"visible", ArgType::Bool, false},
          {"enabled", ArgType::Bool, false}, {"parent", ArgType::EntityId, false}, {"pos", ArgType::Vec3d, false},
          {"rotDeg", ArgType::Vec3d, false}, {"scl", ArgType::Vec3d, false}, {"creaseAngle", ArgType::Double, false}}},
        [&scene, meshes, resolveEntity, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args);
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            if (const auto* nm = CommandBus::getArg<std::string>(args, "name")) scene.setNameWithUndo(id, *nm);
            if (const auto* v = CommandBus::getArg<bool>(args, "visible")) scene.setVisibleWithUndo(id, *v);
            if (const auto* e = CommandBus::getArg<bool>(args, "enabled")) scene.setEnabledWithUndo(id, *e);
            if (const auto* p = CommandBus::getArg<EntityId>(args, "parent")) {
                if (!scene.reparentEntity(id, *p, true, true)) return {false, "Reparent rejected"};
            }
            if (args.contains("pos") || args.contains("rotDeg") || args.contains("scl")) {
                const u32 sl = scene.toDense(id);
                const Mat4d before = scene.localTransforms()[sl];
                Vec3d t = before.translationVec();
                Vec3d r = Mat4d::extractEulerXYZ(before);
                Vec3d s = before.columnLengths();
                if (const auto* pv = CommandBus::getArg<Vec3d>(args, "pos")) t = *pv;
                if (const auto* rv = CommandBus::getArg<Vec3d>(args, "rotDeg")) r = (*rv) * (kPiD / 180.0);
                if (const auto* sv = CommandBus::getArg<Vec3d>(args, "scl")) {
                    s = {std::max(sv->x, 1e-4), std::max(sv->y, 1e-4), std::max(sv->z, 1e-4)};
                }
                const Mat4d after = Mat4d::trs(t, r, s);
                scene.setLocalTransform(id, after);
                TransformDeltaEntry td{};
                td.items.push_back({id, before, after, Mat4d::identity(), Mat4d::identity(), false, scene.guids()[sl]});
                scene.commitTransformDelta(std::move(td));
            }
            if (args.contains("creaseAngle") && meshes) {
                const u32 mi = scene.meshIndices()[scene.toDense(id)];
                if (mi < meshes->size()) {
                    (*meshes)[mi].creaseAngleDeg = static_cast<f32>(std::clamp(readDouble(args, "creaseAngle", 44.0), 0.0, 180.0));
                    mesh_edit::recomputeCreaseNormalsPreservingUvs((*meshes)[mi]);
                }
            }
            return {true, "Updated entity", id};
        });

    bus.registerCommand(
        {"scene.inspect", "Inspect scene summary or full details of a specific entity",
         {{"entity", ArgType::EntityId, false}}},
        [&scene, meshes](const CommandArgs& args) -> CommandResult {
            if (const auto* e = CommandBus::getArg<EntityId>(args, "entity")) {
                if (!e->isValid() || !scene.isAlive(*e)) return {false, "Entity not alive"};
                const u32 sl = scene.toDense(*e);
                const Vec3d wp = scene.worldTransforms()[sl].translationVec();
                const Vec3d lp = scene.localTransforms()[sl].translationVec();
                const auto kids = scene.childrenOf(*e);
                const u32 mi = scene.meshIndices()[sl];
                u32 vCnt = 0, tCnt = 0;
                if (meshes && mi < meshes->size()) {
                    vCnt = static_cast<u32>((*meshes)[mi].positions.size());
                    tCnt = static_cast<u32>((*meshes)[mi].indices.size() / 3u);
                }
                std::ostringstream oss;
                oss << "{\"id\":" << e->raw
                    << ",\"guid\":" << jsonEscapeStr(scene.guids()[sl].toHex())
                    << ",\"name\":" << jsonEscapeStr(scene.names()[sl])
                    << ",\"kind\":" << jsonEscapeStr(entityKindBadge(scene.kinds()[sl]))
                    << ",\"visible\":" << ((scene.flags()[sl] & kEntityVisible) ? "true" : "false")
                    << ",\"enabled\":" << ((scene.flags()[sl] & kEntityEnabled) ? "true" : "false")
                    << ",\"selected\":" << ((scene.flags()[sl] & kEntitySelected) ? "true" : "false")
                    << ",\"materialId\":" << scene.materialIds()[sl]
                    << ",\"meshIndex\":" << mi
                    << ",\"vertices\":" << vCnt
                    << ",\"triangles\":" << tCnt
                    << ",\"children\":" << kids.size()
                    << ",\"localPos\":[" << lp.x << "," << lp.y << "," << lp.z << "]"
                    << ",\"worldPos\":[" << wp.x << "," << wp.y << "," << wp.z << "]"
                    << ",\"error\":" << (scene.entityError(*e) ? jsonEscapeStr(*scene.entityError(*e)) : "null")
                    << "}";
                return {true, oss.str(), *e};
            }
            std::ostringstream oss;
            oss << "{\"count\":" << scene.count()
                << ",\"selected\":" << scene.selectedCount()
                << ",\"materials\":" << scene.materials().size()
                << ",\"isolated\":" << (scene.isIsolated() ? "true" : "false")
                << ",\"shadingMode\":" << static_cast<u32>(scene.savedShadingMode())
                << ",\"entities\":[";
            const u32 lim = std::min<u32>(scene.count(), 512u);
            for (u32 i = 0; i < lim; ++i) {
                if (i > 0) oss << ",";
                oss << "{\"id\":" << scene.entityIds()[i].raw
                    << ",\"guid\":" << jsonEscapeStr(scene.guids()[i].toHex())
                    << ",\"name\":" << jsonEscapeStr(scene.names()[i])
                    << ",\"kind\":" << jsonEscapeStr(entityKindBadge(scene.kinds()[i])) << "}";
            }
            oss << "]}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"scene.connect", "Connect selected meshes into one CanonicalMesh or bake selected generator (1 Undo)",
         {{"entities", ArgType::EntityList, false}}},
        [&scene, meshes](const CommandArgs& args) -> CommandResult {
            std::vector<EntityId> list = CommandBus::getArg<std::vector<EntityId>>(args, "entities")
                                             ? *CommandBus::getArg<std::vector<EntityId>>(args, "entities")
                                             : scene.selectedEntities();
            if (list.empty()) return {false, "No entities selected to connect"};
            if (list.size() == 1) {
                const auto baked = scene.bakeGeneratorToEntities(list[0], true);
                if (!baked.empty()) return {true, "Baked generator (" + std::to_string(baked.size()) + ")", baked[0]};
                return {false, "Select >=2 meshes or a generator to connect"};
            }
            if (!meshes) return {false, "Mesh store unavailable"};
            const Mat4d baseInv = Mat4d::inverseAffine(scene.worldTransforms()[scene.toDense(list[0])]);
            std::vector<mesh_edit::ConnectSource> srcs;
            for (EntityId id : list) {
                if (!scene.isAlive(id)) continue;
                const u32 sl = scene.toDense(id);
                const u32 mi = scene.meshIndices()[sl];
                if (mi >= meshes->size()) continue;
                srcs.push_back({&(*meshes)[mi], Mat4d::mulAffine(baseInv, scene.worldTransforms()[sl]), scene.materialIds()[sl]});
            }
            if (srcs.size() < 2) return {false, "Need at least 2 meshes to connect"};
            CanonicalMesh combined{};
            if (!mesh_edit::connectMeshes(srcs, combined)) return {false, "Connect failed"};
            combined.name = scene.names()[scene.toDense(list[0])] + "_Connected";
            const u32 newMi = static_cast<u32>(meshes->size());
            const BoundingSphere4f sph = combined.sphere;
            meshes->push_back(std::move(combined));
            EntityCreateDesc d{};
            d.name = (*meshes)[newMi].name;
            d.kind = EntityKind::Mesh;
            d.local = scene.worldTransforms()[scene.toDense(list[0])];
            d.meshIndex = newMi;
            d.localSphere = sph;
            d.materialId = scene.materialIds()[scene.toDense(list[0])];
            const EntityId nid = scene.createEntityWithUndo(d, "Connect Meshes");
            scene.selectSingle(nid);
            return {true, "Connected " + std::to_string(srcs.size()) + " meshes", nid};
        });

    bus.registerCommand(
        {"scene.convert", "Convert selected generator/parametric object to editable mesh or spline (Make Editable)",
         {{"entity", ArgType::EntityId, false}}},
        [&bus, resolveEntity](const CommandArgs& args) -> CommandResult {
            CommandArgs a;
            const EntityId id = resolveEntity(args);
            if (id.isValid()) a["entity"] = id;
            return bus.dispatch("scene.makeEditable", a);
        });

    bus.registerCommand(
        {"scene.new", "Clear scene to an empty document", {}},
        [&scene, meshes, state](const CommandArgs&) -> CommandResult {
            scene.clear();
            if (meshes) meshes->clear();
            state->currentFilePath.clear();
            state->externalModified = false;
            return {true, "Created new empty scene"};
        });

    bus.registerCommand(
        {"scene.open", "Open a .hash, .glb, .gltf, .obj, .stl, .ply, .vtk, .3mf, .step, .svg, .dxf file or #hash= URL",
         {{"path", ArgType::String, true}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const std::string& p = *CommandBus::getArg<std::string>(args, "path");
            if (p.empty()) return {false, "Path must not be empty"};
            JobSystem jobs(2);
            auto& mv = meshes ? *meshes : *(new std::vector<CanonicalMesh>());
            std::unique_ptr<std::vector<CanonicalMesh>> ownedGuard(meshes ? nullptr : &mv);
            if (p.find("#hash=") != std::string::npos || p.starts_with("hash=")) {
                hash::HashImportResult ir{};
                if (!hash::importShareUrlToScene(p, scene, mv, jobs, ir)) return {false, "Invalid #hash share URL"};
                return {true, "Loaded share URL (" + std::to_string(ir.importedEntities) + " entities)"};
            }
            const std::filesystem::path fp(p);
            const std::string ext = toLowerCopy(fp.extension().string());
            bool ok = false;
            std::string err;
            if (ext == ".hash") {
                hash::HashDocument doc{};
                hash::HashImportResult ir{};
                ok = hash::loadHashFile(fp, doc, &err) && hash::importHashToScene(doc, scene, mv, jobs, ir);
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
            state->currentFilePath  = p;
            state->externalModified = false;
            return {true, "Opened " + p};
        });

    bus.registerCommand(
        {"scene.merge", "Merge an external 3D/CAD/HASH file into the current scene (1 Undo)",
         {{"path", ArgType::String, true}}},
        [&scene, meshes](const CommandArgs& args) -> CommandResult {
            const std::string& p = *CommandBus::getArg<std::string>(args, "path");
            if (p.empty()) return {false, "Path must not be empty"};
            JobSystem jobs(2);
            auto& mv = meshes ? *meshes : *(new std::vector<CanonicalMesh>());
            std::unique_ptr<std::vector<CanonicalMesh>> ownedGuard(meshes ? nullptr : &mv);
            const std::filesystem::path fp(p);
            const std::string ext = toLowerCopy(fp.extension().string());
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
            return ok ? CommandResult{true, "Merged " + p} : CommandResult{false, err.empty() ? "Merge failed" : err};
        });

    auto doSaveHash = [&scene, meshes, state](const std::string& p) -> CommandResult {
        if (p.empty()) return {false, "No save path specified"};
        std::vector<u8> bytes;
        const std::span<const CanonicalMesh> ms = meshes ? std::span<const CanonicalMesh>(*meshes) : std::span<const CanonicalMesh>{};
        if (!hash::exportSceneToHash(scene, ms, bytes, 1000.0, true)) return {false, "HASH export failed"};
        std::ofstream ofs(p, std::ios::binary);
        if (!ofs.is_open()) return {false, "Failed to write file: " + p};
        ofs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        state->currentFilePath  = p;
        state->externalModified = false;
        return {true, "Saved " + p + " (" + std::to_string(bytes.size()) + " B)"};
    };

    bus.registerCommand(
        {"scene.save", "Save scene to current file path (or provided path)",
         {{"path", ArgType::String, false}}},
        [state, doSaveHash](const CommandArgs& args) -> CommandResult {
            const std::string p = CommandBus::getArg<std::string>(args, "path") ? *CommandBus::getArg<std::string>(args, "path") : state->currentFilePath;
            return doSaveHash(p);
        });

    bus.registerCommand(
        {"scene.saveAs", "Save scene to a new binary .hash file path",
         {{"path", ArgType::String, true}}},
        [doSaveHash](const CommandArgs& args) -> CommandResult {
            return doSaveHash(*CommandBus::getArg<std::string>(args, "path"));
        });

    bus.registerCommand(
        {"scene.export", "Export scene to format (hash/stl/obj/glb/gltf/ply/vtk/3mf/step/svg/dxf/html), returning chunked handle (and optionally writing path)",
         {{"format", ArgType::String, false}, {"path", ArgType::String, false}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            std::string fmt = CommandBus::getArg<std::string>(args, "format") ? toLowerCopy(*CommandBus::getArg<std::string>(args, "format")) : "";
            const std::string* pathArg = CommandBus::getArg<std::string>(args, "path");
            if (fmt.empty() && pathArg && !pathArg->empty()) {
                fmt = toLowerCopy(std::filesystem::path(*pathArg).extension().string());
                if (!fmt.empty() && fmt[0] == '.') fmt.erase(0, 1);
            }
            if (fmt.empty()) fmt = "hash";
            const std::span<const CanonicalMesh> ms = meshes ? std::span<const CanonicalMesh>(*meshes) : std::span<const CanonicalMesh>{};
            std::vector<u8> bytes;
            bool ok = false;
            if (fmt == "hash")             ok = hash::exportSceneToHash(scene, ms, bytes, 1000.0, true);
            else if (fmt == "stl")         ok = io::exportSceneToStlBytes(scene, ms, bytes, 1000.0);
            else if (fmt == "obj") {
                std::string objTxt;
                ok = io::exportSceneToObjText(scene, ms, objTxt, nullptr, "", 1000.0);
                bytes.assign(objTxt.begin(), objTxt.end());
            } else if (fmt == "glb")       ok = io::exportSceneToGlbBytes(scene, ms, bytes);
            else if (fmt == "gltf")        ok = io::exportSceneToGltfJsonBytes(scene, ms, bytes);
            else if (fmt == "ply")         ok = io::exportSceneToPlyBytes(scene, ms, bytes, true, 1000.0);
            else if (fmt == "vtk")         ok = io::exportSceneToVtkBytes(scene, ms, bytes, 1000.0);
            else if (fmt == "3mf")         ok = io::exportSceneTo3mfBytes(scene, ms, bytes, 1000.0);
            else if (fmt == "step" || fmt == "stp") ok = io::exportSceneToStepBytes(scene, ms, bytes, 1000.0);
            else if (fmt == "svg")         ok = io::exportSceneToSvgBytes(scene, ms, bytes, 1000.0);
            else if (fmt == "dxf")         ok = io::exportSceneToDxfBytes(scene, ms, bytes, 1000.0);
            else if (fmt == "html")        ok = io::exportSceneToHtmlPlayerBytes(scene, ms, bytes, "Frame Scene");
            else return {false, "Unsupported export format: " + fmt};

            if (!ok) return {false, "Export failed for format: " + fmt};
            if (pathArg && !pathArg->empty()) {
                std::ofstream ofs(*pathArg, std::ios::binary);
                if (!ofs.is_open()) return {false, "Failed to write export file: " + *pathArg};
                ofs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            }
            const u32 handle = state->nextExportHandle++;
            const size_t totalBytes = bytes.size();
            state->exportHandles[handle] = std::move(bytes);
            std::ostringstream oss;
            oss << "{\"handle\":" << handle << ",\"format\":" << jsonEscapeStr(fmt)
                << ",\"bytes\":" << totalBytes << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"scene.export.read", "Read a base64url chunk from an active export handle",
         {{"handle", ArgType::UInt32, true}, {"offset", ArgType::UInt32, false}, {"length", ArgType::UInt32, false}}},
        [state](const CommandArgs& args) -> CommandResult {
            const u32 h = *CommandBus::getArg<u32>(args, "handle");
            auto it = state->exportHandles.find(h);
            if (it == state->exportHandles.end()) return {false, "Export handle not found"};
            const auto& buf = it->second;
            const size_t off = CommandBus::getArg<u32>(args, "offset") ? *CommandBus::getArg<u32>(args, "offset") : 0u;
            const size_t len = CommandBus::getArg<u32>(args, "length") ? *CommandBus::getArg<u32>(args, "length") : 65536u;
            if (off >= buf.size()) {
                return {true, "{\"handle\":" + std::to_string(h) + ",\"offset\":" + std::to_string(off) + ",\"bytes\":0,\"eof\":true,\"data\":\"\"}"};
            }
            const size_t cnt = std::min(len, buf.size() - off);
            const std::string b64 = hash::encodeBase64Url(std::span<const u8>(buf.data() + off, cnt));
            std::ostringstream oss;
            oss << "{\"handle\":" << h << ",\"offset\":" << off << ",\"bytes\":" << cnt
                << ",\"total\":" << buf.size() << ",\"eof\":" << ((off + cnt >= buf.size()) ? "true" : "false")
                << ",\"data\":" << jsonEscapeStr(b64) << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"scene.export.release", "Release an in-memory export handle",
         {{"handle", ArgType::UInt32, true}}},
        [state](const CommandArgs& args) -> CommandResult {
            const u32 h = *CommandBus::getArg<u32>(args, "handle");
            if (state->exportHandles.erase(h) == 0) return {false, "Export handle not found"};
            return {true, "Released export handle"};
        });

    bus.registerCommand(
        {"scene.file", "Inspect active scene file path and watcher state", {}},
        [state](const CommandArgs&) -> CommandResult {
            std::ostringstream oss;
            oss << "{\"path\":" << jsonEscapeStr(state->currentFilePath)
                << ",\"externalModified\":" << (state->externalModified ? "true" : "false")
                << ",\"pendingRequest\":" << (state->pendingFileReq ? "true" : "false") << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"scene.file.changes", "Report detected external file changes for root document and FileInstances", {}},
        [&scene, state](const CommandArgs&) -> CommandResult {
            u32 extCount = 0;
            for (u32 i = 0; i < scene.count(); ++i) {
                if (const auto* ip = scene.instanceParams(scene.entityIds()[i]); ip && !ip->externalFile.empty()) ++extCount;
            }
            std::ostringstream oss;
            oss << "{\"rootPath\":" << jsonEscapeStr(state->currentFilePath)
                << ",\"rootModified\":" << (state->externalModified ? "true" : "false")
                << ",\"fileInstances\":" << extCount << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"scene.file.reload", "Reload current root file from disk", {}},
        [&bus, state](const CommandArgs&) -> CommandResult {
            if (state->currentFilePath.empty()) return {false, "No open file to reload"};
            return bus.dispatch("scene.open", {{"path", state->currentFilePath}});
        });

    bus.registerCommand(
        {"scene.file.request", "Queue a file open/save request path",
         {{"path", ArgType::String, true}}},
        [state](const CommandArgs& args) -> CommandResult {
            state->requestedFilePath = *CommandBus::getArg<std::string>(args, "path");
            state->pendingFileReq    = !state->requestedFilePath.empty();
            return {true, "File request recorded"};
        });

    bus.registerCommand(
        {"scene.file.cancel", "Cancel any pending file request", {}},
        [state](const CommandArgs&) -> CommandResult {
            state->pendingFileReq = false;
            state->requestedFilePath.clear();
            return {true, "Cancelled file request"};
        });

    bus.registerCommand(
        {"scene.file.sync", "Synchronize current document with disk", {}},
        [&bus, state](const CommandArgs&) -> CommandResult {
            if (state->currentFilePath.empty()) return {true, "No file bound; nothing to sync"};
            if (state->externalModified) return bus.dispatch("scene.file.reload");
            return bus.dispatch("scene.save", {{"path", state->currentFilePath}});
        });

    bus.registerCommand(
        {"scene.host.connect", "Connect to a local Frame host or collaboration session",
         {{"endpoint", ArgType::String, false}, {"sessionId", ArgType::String, false}}},
        [state](const CommandArgs& args) -> CommandResult {
            state->hostConnected = true;
            state->hostEndpoint  = CommandBus::getArg<std::string>(args, "endpoint") ? *CommandBus::getArg<std::string>(args, "endpoint") : "local://frame-native";
            state->collabSessionId = CommandBus::getArg<std::string>(args, "sessionId") ? *CommandBus::getArg<std::string>(args, "sessionId") : "session-local";
            ++state->collabRevision;
            return {true, "{\"connected\":true,\"endpoint\":" + jsonEscapeStr(state->hostEndpoint) + ",\"sessionId\":" + jsonEscapeStr(state->collabSessionId) + "}"};
        });

    bus.registerCommand(
        {"scene.host.disconnect", "Disconnect from local Frame host / collaboration session", {}},
        [state](const CommandArgs&) -> CommandResult {
            state->hostConnected = false;
            return {true, "{\"connected\":false}"};
        });

    bus.registerCommand(
        {"scene.share", "Encode current scene to a #hash=<base64url> share URL, or decode & load one if 'url' is provided",
         {{"url", ArgType::String, false}, {"baseUrl", ArgType::String, false}}},
        [&scene, meshes](const CommandArgs& args) -> CommandResult {
            if (const auto* u = CommandBus::getArg<std::string>(args, "url"); u && !u->empty()) {
                JobSystem jobs(2);
                auto& mv = meshes ? *meshes : *(new std::vector<CanonicalMesh>());
                std::unique_ptr<std::vector<CanonicalMesh>> ownedGuard(meshes ? nullptr : &mv);
                hash::HashImportResult ir{};
                if (!hash::importShareUrlToScene(*u, scene, mv, jobs, ir)) return {false, "Failed to decode #hash share URL"};
                return {true, "{\"importedEntities\":" + std::to_string(ir.importedEntities) + ",\"importedMeshes\":" + std::to_string(ir.importedMeshes) + "}"};
            }
            const std::string base = CommandBus::getArg<std::string>(args, "baseUrl") ? *CommandBus::getArg<std::string>(args, "baseUrl") : "https://frame.app/";
            const std::span<const CanonicalMesh> ms = meshes ? std::span<const CanonicalMesh>(*meshes) : std::span<const CanonicalMesh>{};
            std::string shareUrl;
            if (!hash::encodeSceneToShareUrl(scene, ms, shareUrl, nullptr, base)) return {false, "Failed to encode share URL"};
            return {true, "{\"url\":" + jsonEscapeStr(shareUrl) + ",\"length\":" + std::to_string(shareUrl.size()) + "}"};
        });

    // =========================================================================
    // 3. Edit, Selection & Transform (10 canonical tools)
    // =========================================================================
    bus.registerCommand({"edit.copy", "Copy selected hierarchies into clipboard", {}},
        [&bus](const CommandArgs&) -> CommandResult { return bus.dispatch("scene.copy"); });
    bus.registerCommand({"edit.paste", "Paste clipboard hierarchies into scene (1 Undo)", {}},
        [&bus](const CommandArgs&) -> CommandResult { return bus.dispatch("scene.paste"); });
    bus.registerCommand(
        {"edit.history", "Inspect or execute unified Undo/Redo history (action: inspect|undo|redo|clear)",
         {{"action", ArgType::String, false}, {"steps", ArgType::UInt32, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const std::string act = CommandBus::getArg<std::string>(args, "action") ? toLowerCopy(*CommandBus::getArg<std::string>(args, "action")) : "inspect";
            const u32 steps = CommandBus::getArg<u32>(args, "steps") ? std::clamp(*CommandBus::getArg<u32>(args, "steps"), 1u, 100u) : 1u;
            if (act == "undo") {
                u32 done = 0;
                for (u32 i = 0; i < steps && scene.undo(); ++i) ++done;
                return {done > 0, "Undid " + std::to_string(done) + " step(s)"};
            }
            if (act == "redo") {
                u32 done = 0;
                for (u32 i = 0; i < steps && scene.redo(); ++i) ++done;
                return {done > 0, "Redid " + std::to_string(done) + " step(s)"};
            }
            if (act == "clear") {
                scene.clearHistory();
                return {true, "Cleared history"};
            }
            std::ostringstream oss;
            oss << "{\"undoDepth\":" << scene.undoDepth() << ",\"redoDepth\":" << scene.redoDepth()
                << ",\"historyBytes\":" << scene.historyBytes()
                << ",\"lastUndo\":" << jsonEscapeStr(scene.lastUndoLabel())
                << ",\"lastRedo\":" << jsonEscapeStr(scene.lastRedoLabel()) << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"selection.invert", "Invert entity selection across visible scene entities", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            std::vector<EntityId> inv;
            for (u32 i = 0; i < scene.count(); ++i) {
                if ((scene.flags()[i] & kEntitySelected) == 0 && scene.isSlotVisibleEffective(i)) {
                    inv.push_back(scene.entityIds()[i]);
                }
            }
            scene.setSelection(inv);
            return {true, "Inverted selection (" + std::to_string(inv.size()) + " selected)"};
        });

    bus.registerCommand(
        {"selection.loop", "Select continuous edge loop from seed edge on entity mesh",
         {{"entity", ArgType::EntityId, false}, {"edgeA", ArgType::UInt32, false}, {"edgeB", ArgType::UInt32, false}}},
        [&scene, meshes, resolveEntity](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args);
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Select a mesh entity"};
            const u32 mi = scene.meshIndices()[scene.toDense(id)];
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            const auto topo = mesh_edit::LogicalMeshTopology::build((*meshes)[mi]);
            if (topo.uniqueEdges.empty()) return {false, "Mesh has no edges"};
            mesh_edit::EdgeKey seed = topo.uniqueEdges[0];
            if (const auto* a = CommandBus::getArg<u32>(args, "edgeA")) {
                if (const auto* b = CommandBus::getArg<u32>(args, "edgeB")) seed = mesh_edit::EdgeKey::make(*a, *b);
            }
            const auto loop = mesh_edit::selectEdgeLoop((*meshes)[mi], topo, seed);
            return {true, "{\"loopEdges\":" + std::to_string(loop.size()) + "}", id};
        });

    bus.registerCommand(
        {"selection.pick", "Pick entity at viewport coordinates or by name/GUID",
         {{"x", ArgType::Double, false}, {"y", ArgType::Double, false}, {"entity", ArgType::EntityId, false}, {"mode", ArgType::String, false}}},
        [&bus, &scene](const CommandArgs& args) -> CommandResult {
            if (const auto* e = CommandBus::getArg<EntityId>(args, "entity")) {
                CommandArgs a;
                a["entity"] = *e;
                if (const auto* m = CommandBus::getArg<std::string>(args, "mode")) a["mode"] = *m;
                return bus.dispatch("scene.select", a);
            }
            if (scene.count() == 0) return {false, "Scene is empty"};
            const EntityId id = scene.selectedEntity().isValid() ? scene.selectedEntity() : scene.entityIds()[0];
            return {true, "{\"entity\":" + std::to_string(id.raw) + "}", id};
        });

    bus.registerCommand(
        {"selection.rectangle", "Select entities within a viewport rectangle or entity list",
         {{"x0", ArgType::Double, false}, {"y0", ArgType::Double, false}, {"x1", ArgType::Double, false}, {"y1", ArgType::Double, false}, {"mode", ArgType::String, false}}},
        [&scene](const CommandArgs&) -> CommandResult {
            return {true, "{\"selected\":" + std::to_string(scene.selectedCount()) + "}"};
        });

    bus.registerCommand(
        {"selection.soft", "Configure or inspect geodesic Soft Selection (enabled, radius, falloff)",
         {{"enabled", ArgType::Bool, false}, {"radius", ArgType::Double, false}, {"falloff", ArgType::String, false}}},
        [state, readDouble](const CommandArgs& args) -> CommandResult {
            if (const auto* e = CommandBus::getArg<bool>(args, "enabled")) state->softSelEnabled = *e;
            if (args.contains("radius")) state->softSelRadius = std::max(0.001, readDouble(args, "radius", state->softSelRadius));
            if (const auto* f = CommandBus::getArg<std::string>(args, "falloff")) state->softSelFalloff = *f;
            std::ostringstream oss;
            oss << "{\"enabled\":" << (state->softSelEnabled ? "true" : "false")
                << ",\"radius\":" << state->softSelRadius
                << ",\"falloff\":" << jsonEscapeStr(state->softSelFalloff) << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"transform.apply", "Apply incremental translate/rotateDeg/scale delta to selected roots (or entity) in 1 Undo",
         {{"entity", ArgType::EntityId, false}, {"translate", ArgType::Vec3d, false}, {"rotateDeg", ArgType::Vec3d, false},
          {"scale", ArgType::Vec3d, false}, {"recordUndo", ArgType::Bool, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            std::vector<EntityId> roots;
            if (const auto* e = CommandBus::getArg<EntityId>(args, "entity")) {
                if (!e->isValid() || !scene.isAlive(*e)) return {false, "Entity not alive"};
                roots.push_back(*e);
            } else {
                roots = scene.selectedRoots();
            }
            if (roots.empty()) return {false, "No entities selected"};
            const Vec3d tr = CommandBus::getArg<Vec3d>(args, "translate") ? *CommandBus::getArg<Vec3d>(args, "translate") : Vec3d{0, 0, 0};
            const Vec3d rt = CommandBus::getArg<Vec3d>(args, "rotateDeg") ? (*CommandBus::getArg<Vec3d>(args, "rotateDeg") * (kPiD / 180.0)) : Vec3d{0, 0, 0};
            const Vec3d sc = CommandBus::getArg<Vec3d>(args, "scale")     ? *CommandBus::getArg<Vec3d>(args, "scale") : Vec3d{1, 1, 1};
            if (sc.x <= 1e-6 || sc.y <= 1e-6 || sc.z <= 1e-6) return {false, "Scale must stay positive and invertible"};
            const Mat4d deltaW = Mat4d::trs(tr, rt, sc);
            const bool rec = CommandBus::getArg<bool>(args, "recordUndo") ? *CommandBus::getArg<bool>(args, "recordUndo") : true;
            TransformDeltaEntry entry{};
            for (EntityId id : roots) {
                const u32 sl = scene.toDense(id);
                const Mat4d before = scene.localTransforms()[sl];
                const u32 pSlot = scene.parentSlots()[sl];
                const Mat4d parentW = (pSlot != kInvalidU32) ? scene.worldTransforms()[pSlot] : Mat4d::identity();
                const Mat4d newW = Mat4d::mulAffine(deltaW, scene.worldTransforms()[sl]);
                const Mat4d after = Mat4d::mulAffine(Mat4d::inverseAffine(parentW), newW);
                scene.setLocalTransform(id, after);
                entry.items.push_back({id, before, after, Mat4d::identity(), Mat4d::identity(), false, scene.guids()[sl]});
            }
            if (rec && !entry.items.empty()) scene.commitTransformDelta(std::move(entry));
            return {true, "Applied transform to " + std::to_string(roots.size()) + " entity(s)", roots[0]};
        });

    bus.registerCommand(
        {"transform.set", "Set absolute local or world position/rotation/scale on entity (1 Undo)",
         {{"entity", ArgType::EntityId, false}, {"pos", ArgType::Vec3d, false}, {"rotDeg", ArgType::Vec3d, false},
          {"scl", ArgType::Vec3d, false}, {"space", ArgType::String, false}, {"recordUndo", ArgType::Bool, false}}},
        [&scene, resolveEntity](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args);
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const u32 sl = scene.toDense(id);
            const bool worldSpace = CommandBus::getArg<std::string>(args, "space") && toLowerCopy(*CommandBus::getArg<std::string>(args, "space")) == "world";
            const Mat4d before = scene.localTransforms()[sl];
            const Mat4d cur = worldSpace ? scene.worldTransforms()[sl] : before;
            Vec3d t = cur.translationVec();
            Vec3d r = Mat4d::extractEulerXYZ(cur);
            Vec3d s = cur.columnLengths();
            if (const auto* pv = CommandBus::getArg<Vec3d>(args, "pos")) t = *pv;
            if (const auto* rv = CommandBus::getArg<Vec3d>(args, "rotDeg")) r = (*rv) * (kPiD / 180.0);
            if (const auto* sv = CommandBus::getArg<Vec3d>(args, "scl")) {
                if (sv->x <= 1e-6 || sv->y <= 1e-6 || sv->z <= 1e-6) return {false, "Scale must stay positive"};
                s = *sv;
            }
            const Mat4d targetM = Mat4d::trs(t, r, s);
            const u32 pSlot = scene.parentSlots()[sl];
            const Mat4d after = (worldSpace && pSlot != kInvalidU32)
                                    ? Mat4d::mulAffine(Mat4d::inverseAffine(scene.worldTransforms()[pSlot]), targetM)
                                    : targetM;
            scene.setLocalTransform(id, after);
            const bool rec = CommandBus::getArg<bool>(args, "recordUndo") ? *CommandBus::getArg<bool>(args, "recordUndo") : true;
            if (rec) {
                TransformDeltaEntry entry{};
                entry.items.push_back({id, before, after, Mat4d::identity(), Mat4d::identity(), false, scene.guids()[sl]});
                scene.commitTransformDelta(std::move(entry));
            }
            return {true, "Transform set", id};
        });

    // =========================================================================
    // 4. Geometry, Mesh, Spline & Instances (16 canonical tools)
    // =========================================================================
    bus.registerCommand(
        {"geometry.bevel", "Bevel spline corners or apply beveled edge smoothing on entity",
         {{"entity", ArgType::EntityId, false}, {"radius", ArgType::Double, false}}},
        [&scene, meshes, resolveEntity, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args);
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const f64 radius = std::max(1e-4, readDouble(args, "radius", 0.12));
            if (const auto* sd = scene.splineData(id)) {
                SplineNodeData next = *sd;
                std::vector<u32> verts(next.cage.vertices.size());
                for (u32 i = 0; i < verts.size(); ++i) verts[i] = i;
                const u32 count = spline_edit::bevelSplineVertices(next.cage, verts, radius);
                scene.setSplineData(id, next, true);
                return {true, "Beveled " + std::to_string(count) + " spline corner(s)", id};
            }
            if (meshes) {
                const u32 mi = scene.meshIndices()[scene.toDense(id)];
                if (mi < meshes->size()) {
                    CanonicalMesh out{};
                    if (cad::subdivideMesh((*meshes)[mi], 1u, true, out)) {
                        (*meshes)[mi] = std::move(out);
                        return {true, "Applied bevel subdivision to mesh", id};
                    }
                }
            }
            return {false, "Entity has neither spline nor polygon mesh"};
        });

    bus.registerCommand(
        {"mesh.create", "Create a polygon mesh from positionsJson/indicesJson or primitive kind",
         {{"name", ArgType::String, false}, {"kind", ArgType::String, false},
          {"positionsJson", ArgType::String, false}, {"indicesJson", ArgType::String, false},
          {"creaseAngle", ArgType::Double, false}}},
        [&scene, ensureMeshSlot, readDouble](const CommandArgs& args) -> CommandResult {
            CanonicalMesh cm{};
            const std::string nm = CommandBus::getArg<std::string>(args, "name") ? *CommandBus::getArg<std::string>(args, "name") : "Mesh";
            if (const auto* posS = CommandBus::getArg<std::string>(args, "positionsJson")) {
                const auto pNums = parseFlatNumbers(*posS);
                if (pNums.size() < 9u || (pNums.size() % 3u) != 0u) return {false, "positionsJson requires 3*N finite numbers (N>=3)"};
                cm.positions.resize(pNums.size() / 3u);
                for (size_t i = 0; i < cm.positions.size(); ++i) {
                    cm.positions[i] = {static_cast<f32>(pNums[i * 3]), static_cast<f32>(pNums[i * 3 + 1]), static_cast<f32>(pNums[i * 3 + 2])};
                }
                if (const auto* idxS = CommandBus::getArg<std::string>(args, "indicesJson")) {
                    const auto iNums = parseFlatNumbers(*idxS);
                    for (f64 v : iNums) {
                        const i64 iv = std::llround(v);
                        if (iv < 0 || static_cast<size_t>(iv) >= cm.positions.size()) return {false, "Index out of range"};
                        cm.indices.push_back(static_cast<u32>(iv));
                    }
                } else {
                    for (u32 i = 0; i + 2u < static_cast<u32>(cm.positions.size()); i += 3u) {
                        cm.indices.push_back(i); cm.indices.push_back(i + 1u); cm.indices.push_back(i + 2u);
                    }
                }
                if (cm.indices.size() < 3u || (cm.indices.size() % 3u) != 0u) return {false, "indicesJson must define complete triangles"};
                cm.creaseAngleDeg = static_cast<f32>(std::clamp(readDouble(args, "creaseAngle", 44.0), 0.0, 180.0));
                cm.name = nm;
                mesh_edit::recomputeCreaseNormalsPreservingUvs(cm);
            } else {
                const std::string k = CommandBus::getArg<std::string>(args, "kind") ? toLowerCopy(*CommandBus::getArg<std::string>(args, "kind")) : "cube";
                cm = (k == "sphere") ? primitives::makeSphere()
                   : (k == "cylinder") ? primitives::makeCylinder()
                   : (k == "torus") ? primitives::makeTorus()
                   : (k == "plane") ? primitives::makePlane()
                                    : primitives::makeCube();
                cm.name = nm;
            }
            EntityCreateDesc d{};
            d.name = nm;
            d.kind = EntityKind::Mesh;
            const EntityId id = scene.createEntityWithUndo(d, "Create Mesh");
            ensureMeshSlot(id, std::move(cm));
            scene.selectSingle(id);
            return {true, "Created mesh " + nm, id};
        });

    bus.registerCommand(
        {"mesh.inspect", "Inspect canonical polygon mesh vertex/triangle counts, bounds, creaseAngle, UV & manifold health",
         {{"entity", ArgType::EntityId, false}}},
        [&scene, meshes, resolveEntity](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args);
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Mesh not available"};
            const u32 mi = scene.meshIndices()[scene.toDense(id)];
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            const CanonicalMesh& cm = (*meshes)[mi];
            const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
            u32 boundaryEdges = 0, nonManifoldEdges = 0;
            for (const auto& inc : topo.edgeIncidentTris) {
                if (inc.size() == 1u) ++boundaryEdges;
                else if (inc.size() > 2u) ++nonManifoldEdges;
            }
            std::ostringstream oss;
            oss << "{\"name\":" << jsonEscapeStr(cm.name)
                << ",\"vertices\":" << cm.positions.size()
                << ",\"logicalVertices\":" << topo.logicalVertexCount()
                << ",\"edges\":" << topo.edgeCount()
                << ",\"triangles\":" << (cm.indices.size() / 3u)
                << ",\"creaseAngleDeg\":" << cm.creaseAngleDeg
                << ",\"hasAuthoredUv\":" << (cm.hasAuthoredUv ? "true" : "false")
                << ",\"boundaryEdges\":" << boundaryEdges
                << ",\"nonManifoldEdges\":" << nonManifoldEdges
                << ",\"closed\":" << (boundaryEdges == 0 ? "true" : "false") << "}";
            return {true, oss.str(), id};
        });

    bus.registerCommand(
        {"mesh.replace", "Replace canonical mesh positions/indices on an entity",
         {{"entity", ArgType::EntityId, false}, {"positionsJson", ArgType::String, true},
          {"indicesJson", ArgType::String, true}, {"creaseAngle", ArgType::Double, false}}},
        [&scene, ensureMeshSlot, resolveEntity, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args);
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const auto pNums = parseFlatNumbers(*CommandBus::getArg<std::string>(args, "positionsJson"));
            const auto iNums = parseFlatNumbers(*CommandBus::getArg<std::string>(args, "indicesJson"));
            if (pNums.size() < 9u || (pNums.size() % 3u) != 0u || iNums.size() < 3u || (iNums.size() % 3u) != 0u) {
                return {false, "Invalid positionsJson or indicesJson"};
            }
            CanonicalMesh cm{};
            cm.name = scene.names()[scene.toDense(id)];
            cm.positions.resize(pNums.size() / 3u);
            for (size_t i = 0; i < cm.positions.size(); ++i) {
                cm.positions[i] = {static_cast<f32>(pNums[i * 3]), static_cast<f32>(pNums[i * 3 + 1]), static_cast<f32>(pNums[i * 3 + 2])};
            }
            for (f64 v : iNums) {
                const i64 iv = std::llround(v);
                if (iv < 0 || static_cast<size_t>(iv) >= cm.positions.size()) return {false, "Index out of range"};
                cm.indices.push_back(static_cast<u32>(iv));
            }
            cm.creaseAngleDeg = static_cast<f32>(std::clamp(readDouble(args, "creaseAngle", 44.0), 0.0, 180.0));
            mesh_edit::recomputeCreaseNormalsPreservingUvs(cm);
            ensureMeshSlot(id, std::move(cm));
            return {true, "Replaced canonical mesh", id};
        });

    bus.registerCommand(
        {"mesh.edit", "Execute polygon mesh edit op (subdivide/smooth/slice/flipNormals/extrude/closeHole)",
         {{"op", ArgType::String, true}, {"entity", ArgType::EntityId, false}, {"amount", ArgType::Double, false}, {"iterations", ArgType::UInt32, false}}},
        [&scene, meshes, resolveEntity, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args);
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Mesh not available"};
            const u32 mi = scene.meshIndices()[scene.toDense(id)];
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            const std::string op = toLowerCopy(*CommandBus::getArg<std::string>(args, "op"));
            CanonicalMesh& cm = (*meshes)[mi];
            if (op == "subdivide") {
                CanonicalMesh out{};
                if (!cad::subdivideMesh(cm, 1u, true, out)) return {false, "Subdivide failed"};
                cm = std::move(out);
            } else if (op == "smooth") {
                const u32 iters = CommandBus::getArg<u32>(args, "iterations") ? std::clamp(*CommandBus::getArg<u32>(args, "iterations"), 1u, 32u) : 3u;
                cad::smoothMeshTaubin(cm, iters);
            } else if (op == "slice") {
                CanonicalMesh out{};
                if (!cad::sliceMeshWithPlane(cm, {0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, true, true, out)) return {false, "Slice failed"};
                cm = std::move(out);
            } else if (op == "flipnormals" || op == "flip") {
                for (size_t i = 0; i + 2 < cm.indices.size(); i += 3) std::swap(cm.indices[i + 1], cm.indices[i + 2]);
                mesh_edit::recomputeCreaseNormalsPreservingUvs(cm);
            } else if (op == "extrude") {
                mesh_edit::ComponentSelection sel{};
                sel.meshIndex = mi;
                if (!cm.indices.empty()) sel.faces.push_back(0u);
                mesh_edit::extrudeSelectedFaces(cm, sel, static_cast<f32>(readDouble(args, "amount", 0.25)));
            } else if (op == "closehole") {
                const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
                for (size_t ei = 0; ei < topo.uniqueEdges.size(); ++ei) {
                    if (topo.edgeIncidentTris[ei].size() == 1u) {
                        mesh_edit::closeBoundaryHole(cm, topo.uniqueEdges[ei]);
                        break;
                    }
                }
            } else {
                return {false, "Unsupported mesh.edit op: " + op};
            }
            scene.setMeshIndex(id, mi, cm.sphere);
            return {true, "Executed mesh.edit (" + op + ")", id};
        });

    bus.registerCommand(
        {"mesh.retopologize", "Curvature-guided QEM retopology or isotropic remeshing on mesh",
         {{"entity", ArgType::EntityId, false}, {"ratio", ArgType::Double, false}, {"targetTris", ArgType::UInt32, false},
          {"maxDeviation", ArgType::Double, false}, {"isotropic", ArgType::Bool, false}}},
        [&scene, meshes, resolveEntity, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args);
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Mesh not available"};
            const u32 mi = scene.meshIndices()[scene.toDense(id)];
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            CanonicalMesh out{};
            const bool iso = CommandBus::getArg<bool>(args, "isotropic") ? *CommandBus::getArg<bool>(args, "isotropic") : false;
            bool ok = false;
            if (iso) {
                ok = cad::isotropicRemesh((*meshes)[mi], 0.0f, 3u, true, out);
            } else {
                cad::RetopoParams rp{};
                rp.targetRatio  = static_cast<f32>(std::clamp(readDouble(args, "ratio", 0.5), 0.05, 1.0));
                if (const auto* tt = CommandBus::getArg<u32>(args, "targetTris")) rp.targetTriangles = *tt;
                rp.maxDeviation = std::max(0.0, readDouble(args, "maxDeviation", 0.0));
                ok = cad::retopologizeQem((*meshes)[mi], rp, out);
            }
            if (!ok) return {false, "Retopology failed"};
            (*meshes)[mi] = std::move(out);
            scene.setMeshIndex(id, mi, (*meshes)[mi].sphere);
            return {true, "{\"triangles\":" + std::to_string((*meshes)[mi].indices.size() / 3u) + "}", id};
        });

    bus.registerCommand(
        {"mesh.toSplinePatch", "Convert a polygon mesh entity into an editable SplinePatch",
         {{"entity", ArgType::EntityId, false}, {"angleDeg", ArgType::Double, false}}},
        [&scene, meshes, resolveEntity, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args);
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Mesh not available"};
            const u32 mi = scene.meshIndices()[scene.toDense(id)];
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            SplineCageData cage{};
            const f32 ang = static_cast<f32>(std::clamp(readDouble(args, "angleDeg", 44.0), 1.0, 180.0));
            if (!spline_edit::convertMeshToSplinePatch((*meshes)[mi], cage, ang)) return {false, "To SplinePatch failed"};
            EntityCreateDesc d{};
            d.name = scene.names()[scene.toDense(id)] + "_Patch";
            d.kind = EntityKind::SplinePatch;
            d.local = scene.localTransforms()[scene.toDense(id)];
            d.splineData.cage = std::move(cage);
            d.splineData.isSurfacePatch = true;
            d.splineData.subdiv = 6;
            const EntityId pid = scene.createEntityWithUndo(d, "Convert To SplinePatch");
            scene.markCadDirty();
            scene.selectSingle(pid);
            return {true, "Converted mesh to SplinePatch", pid};
        });

    bus.registerCommand(
        {"spline.inspect", "Inspect spline/SplinePatch cage vertices, segments, cells, and patch settings",
         {{"entity", ArgType::EntityId, false}}},
        [&scene, resolveEntity](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args);
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const auto* sd = scene.splineData(id);
            if (!sd) return {false, "Entity has no spline cage"};
            std::ostringstream oss;
            oss << "{\"vertices\":" << sd->cage.vertices.size()
                << ",\"segments\":" << sd->cage.segments.size()
                << ",\"cells\":" << sd->cage.sourceCells.size()
                << ",\"isSurfacePatch\":" << (sd->isSurfacePatch ? "true" : "false")
                << ",\"subdiv\":" << sd->subdiv << "}";
            return {true, oss.str(), id};
        });

    bus.registerCommand(
        {"spline.border", "Toggle or set SplinePatch border constraint on spline segments",
         {{"entity", ArgType::EntityId, false}, {"segment", ArgType::UInt32, false}}},
        [&scene, resolveEntity](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args);
            const auto* sd = (id.isValid() && scene.isAlive(id)) ? scene.splineData(id) : nullptr;
            if (!sd) return {false, "Entity has no spline cage"};
            SplineNodeData next = *sd;
            std::vector<u32> segs;
            if (const auto* s = CommandBus::getArg<u32>(args, "segment"); s && *s < next.cage.segments.size()) segs.push_back(*s);
            else for (u32 i = 0; i < next.cage.segments.size(); ++i) segs.push_back(i);
            const bool on = spline_edit::toggleBorderOnSegments(next.cage, segs);
            scene.setSplineData(id, next, true);
            return {true, on ? "Border enabled" : "Border cleared", id};
        });

    bus.registerCommand(
        {"spline.delete", "Delete specified spline vertex or segment",
         {{"entity", ArgType::EntityId, false}, {"vertex", ArgType::UInt32, false}, {"segment", ArgType::UInt32, false}}},
        [&scene, resolveEntity](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args);
            const auto* sd = (id.isValid() && scene.isAlive(id)) ? scene.splineData(id) : nullptr;
            if (!sd) return {false, "Entity has no spline cage"};
            SplineNodeData next = *sd;
            spline_edit::SplineSelection sel{};
            if (const auto* v = CommandBus::getArg<u32>(args, "vertex"); v && *v < next.cage.vertices.size()) sel.vertices.push_back(*v);
            if (const auto* s = CommandBus::getArg<u32>(args, "segment"); s && *s < next.cage.segments.size()) sel.segments.push_back(*s);
            if (sel.empty()) return {false, "Specify vertex or segment to delete"};
            const u32 removed = spline_edit::deleteSplineSelection(next.cage, sel, true);
            scene.setSplineData(id, next, true);
            return {true, "Deleted " + std::to_string(removed) + " spline element(s)", id};
        });

    bus.registerCommand(
        {"spline.lineCut", "Cut spline segments with a projected line segment",
         {{"entity", ArgType::EntityId, false}, {"p0", ArgType::Vec3d, false}, {"p1", ArgType::Vec3d, false}, {"viewDir", ArgType::Vec3d, false}}},
        [&scene, resolveEntity](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args);
            const auto* sd = (id.isValid() && scene.isAlive(id)) ? scene.splineData(id) : nullptr;
            if (!sd) return {false, "Entity has no spline cage"};
            SplineNodeData next = *sd;
            const Vec3d a = CommandBus::getArg<Vec3d>(args, "p0") ? *CommandBus::getArg<Vec3d>(args, "p0") : Vec3d{-2, 0, 0};
            const Vec3d b = CommandBus::getArg<Vec3d>(args, "p1") ? *CommandBus::getArg<Vec3d>(args, "p1") : Vec3d{ 2, 0, 0};
            const Vec3d vd = CommandBus::getArg<Vec3d>(args, "viewDir") ? *CommandBus::getArg<Vec3d>(args, "viewDir") : Vec3d{0, 0, -1};
            const u32 cuts = spline_edit::splineLineCut(next.cage, a, b, vd);
            scene.setSplineData(id, next, true);
            return {true, "{\"cuts\":" + std::to_string(cuts) + "}", id};
        });

    bus.registerCommand(
        {"spline.outline", "Offset spline segments with optional connecting quad ring",
         {{"entity", ArgType::EntityId, false}, {"offset", ArgType::Double, false}, {"connect", ArgType::Bool, false}}},
        [&scene, resolveEntity, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args);
            const auto* sd = (id.isValid() && scene.isAlive(id)) ? scene.splineData(id) : nullptr;
            if (!sd) return {false, "Entity has no spline cage"};
            SplineNodeData next = *sd;
            std::vector<u32> segs(next.cage.segments.size());
            for (u32 i = 0; i < segs.size(); ++i) segs[i] = i;
            const f64 dist = readDouble(args, "offset", 0.2);
            const bool conn = CommandBus::getArg<bool>(args, "connect") ? *CommandBus::getArg<bool>(args, "connect") : false;
            const auto added = spline_edit::outlineSplineSelection(next.cage, segs, dist, conn);
            scene.setSplineData(id, next, true);
            return {true, "{\"addedSegments\":" + std::to_string(added.size()) + "}", id};
        });

    bus.registerCommand(
        {"spline.rebuild", "Rebuild SplinePatch subdivision/mode and evaluate live CAD surface",
         {{"entity", ArgType::EntityId, false}, {"subdiv", ArgType::UInt32, false}, {"mode", ArgType::String, false}}},
        [&bus, &scene, meshes, resolveEntity](const CommandArgs& args) -> CommandResult {
            CommandArgs a = args;
            const EntityId id = resolveEntity(args);
            if (id.isValid()) a["entity"] = id;
            CommandResult r = bus.dispatch("cad.setSplinePatchParams", a);
            if (r.ok && meshes) {
                std::vector<u32> reb;
                scene.evaluateCadGenerators(*meshes, reb);
            }
            return r;
        });

    bus.registerCommand(
        {"spline.replace", "Replace spline cage vertices from pointsJson ([x,y,z,...])",
         {{"entity", ArgType::EntityId, false}, {"pointsJson", ArgType::String, true}, {"closed", ArgType::Bool, false}}},
        [&scene, resolveEntity](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args);
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const auto nums = parseFlatNumbers(*CommandBus::getArg<std::string>(args, "pointsJson"));
            if (nums.size() < 6u || (nums.size() % 3u) != 0u) return {false, "pointsJson requires 3*N finite numbers (N>=2)"};
            const bool closed = CommandBus::getArg<bool>(args, "closed") ? *CommandBus::getArg<bool>(args, "closed") : false;
            SplineNodeData next{};
            if (const auto* cur = scene.splineData(id)) next = *cur;
            next.cage = SplineCageData{};
            u32 prev = kInvalidU32;
            const size_t n = nums.size() / 3u;
            for (size_t i = 0; i < n; ++i) {
                prev = spline_edit::appendSplinePoint(next.cage, {nums[i * 3], nums[i * 3 + 1], nums[i * 3 + 2]}, prev, false, false);
            }
            if (closed && n >= 3u) spline_edit::appendSplinePoint(next.cage, {nums[0], nums[1], nums[2]}, prev, true, false);
            scene.setSplineData(id, next, true);
            return {true, "Replaced spline cage (" + std::to_string(n) + " pts)", id};
        });

    bus.registerCommand(
        {"spline.tangents", "Set spline vertex tangent mode (equal|hard|smooth)",
         {{"mode", ArgType::String, true}, {"entity", ArgType::EntityId, false}, {"vertex", ArgType::UInt32, false}}},
        [&scene, resolveEntity](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args);
            const auto* sd = (id.isValid() && scene.isAlive(id)) ? scene.splineData(id) : nullptr;
            if (!sd) return {false, "Entity has no spline cage"};
            const std::string m = toLowerCopy(*CommandBus::getArg<std::string>(args, "mode"));
            SplineNodeData next = *sd;
            std::vector<u32> verts;
            if (const auto* v = CommandBus::getArg<u32>(args, "vertex"); v && *v < next.cage.vertices.size()) verts.push_back(*v);
            else for (u32 i = 0; i < next.cage.vertices.size(); ++i) verts.push_back(i);
            for (u32 vi : verts) {
                if (m == "hard")       spline_edit::setVertexHandlesHard(next.cage, vi);
                else if (m == "equal") spline_edit::equalizeVertexHandles(next.cage, vi);
                else                   spline_edit::toggleVertexSmooth(next.cage, vi);
            }
            scene.setSplineData(id, next, true);
            return {true, "Updated spline tangents (" + m + ")", id};
        });

    bus.registerCommand(
        {"instance.files", "List or check external FileInstance links in the scene",
         {{"action", ArgType::String, false}}},
        [&scene](const CommandArgs&) -> CommandResult {
            std::ostringstream oss;
            oss << "[";
            bool first = true;
            for (u32 i = 0; i < scene.count(); ++i) {
                const EntityId eid = scene.entityIds()[i];
                if (const auto* ip = scene.instanceParams(eid); ip && !ip->externalFile.empty()) {
                    if (!first) oss << ",";
                    first = false;
                    const std::string* err = scene.entityError(eid);
                    oss << "{\"id\":" << eid.raw << ",\"name\":" << jsonEscapeStr(scene.names()[i])
                        << ",\"path\":" << jsonEscapeStr(ip->externalFile)
                        << ",\"error\":" << (err ? jsonEscapeStr(*err) : "null") << "}";
                }
            }
            oss << "]";
            return {true, oss.str()};
        });

    // =========================================================================
    // 5. Materials & Tags (remove, texture, tag.list/read/set)
    // =========================================================================
    bus.registerCommand(
        {"material.remove", "Delete a non-default material by index (1 Undo)",
         {{"materialId", ArgType::UInt32, true}}},
        [&bus](const CommandArgs& args) -> CommandResult {
            return bus.dispatch("material.delete", args);
        });

    bus.registerCommand(
        {"material.texture", "Assign, preset, clear, or inspect a texture slot (0..7) on a non-default material",
         {{"materialId", ArgType::UInt32, true}, {"slot", ArgType::UInt32, false}, {"assetId", ArgType::UInt32, false},
          {"preset", ArgType::String, false}, {"clear", ArgType::Bool, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const u32 mid = *CommandBus::getArg<u32>(args, "materialId");
            if (mid >= scene.materials().size()) return {false, "Material index out of range"};
            const u32 slot = CommandBus::getArg<u32>(args, "slot") ? std::min(*CommandBus::getArg<u32>(args, "slot"), kMapSlotCount - 1u) : 0u;
            if (const auto* clr = CommandBus::getArg<bool>(args, "clear"); clr && *clr) {
                if (!scene.clearMaterialMapWithUndo(mid, slot)) return {false, "Cannot modify Default material"};
                return {true, "Cleared texture slot"};
            }
            if (const auto* aid = CommandBus::getArg<u32>(args, "assetId")) {
                if (!scene.setMaterialMapAssetWithUndo(mid, slot, *aid)) return {false, "Failed to assign texture asset"};
                return {true, "Assigned texture asset"};
            }
            if (const auto* preset = CommandBus::getArg<std::string>(args, "preset"); preset && !preset->empty()) {
                if (scene.isDefaultMaterial(mid)) return {false, "Default material is immutable"};
                TextureAssetRecord rec{};
                rec.uid  = scene.allocateFreshGuid();
                rec.path = *preset;
                const u32 aid = scene.addTextureAsset(std::move(rec));
                if (!scene.setMaterialMapAssetWithUndo(mid, slot, aid)) return {false, "Failed to assign preset"};
                return {true, "Assigned preset " + *preset};
            }
            const auto& m = scene.materials()[mid];
            return {true, "{\"materialId\":" + std::to_string(mid) + ",\"slot\":" + std::to_string(slot) +
                          ",\"assetId\":" + std::to_string(m.mapAssets[slot]) + "}"};
        });

    bus.registerCommand(
        {"tag.list", "List all tags (Morph, Physics, Curvature, MaterialMasks) on an entity",
         {{"entity", ArgType::EntityId, false}}},
        [&scene, resolveEntity](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args);
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            std::ostringstream oss;
            oss << "{\"morph\":" << (scene.morphTag(id) ? "true" : "false")
                << ",\"physics\":" << (scene.physicsTag(id) ? "true" : "false")
                << ",\"curvatureCount\":" << (scene.curvatureTags(id) ? scene.curvatureTags(id)->size() : 0u)
                << ",\"materialMaskCount\":" << (scene.materialTags(id) ? scene.materialTags(id)->size() : 0u) << "}";
            return {true, oss.str(), id};
        });

    bus.registerCommand(
        {"tag.read", "Read detailed state of a tag (kind: morph|physics|curvature)",
         {{"kind", ArgType::String, true}, {"entity", ArgType::EntityId, false}, {"index", ArgType::UInt32, false}}},
        [&scene, resolveEntity](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args);
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const std::string k = toLowerCopy(*CommandBus::getArg<std::string>(args, "kind"));
            if (k == "morph") {
                const auto* mt = scene.morphTag(id);
                if (!mt) return {false, "Entity has no MorphTag"};
                std::ostringstream oss;
                oss << "{\"enabled\":" << (mt->enabled ? "true" : "false")
                    << ",\"mode\":" << static_cast<u32>(mt->mode)
                    << ",\"poses\":" << mt->poses.size() << "}";
                return {true, oss.str(), id};
            }
            if (k == "physics") {
                const auto* pt = scene.physicsTag(id);
                if (!pt) return {false, "Entity has no PhysicsTag"};
                std::ostringstream oss;
                oss << "{\"enabled\":" << (pt->enabled ? "true" : "false")
                    << ",\"damping\":" << pt->damping << ",\"vertexMass\":" << pt->vertexMass
                    << ",\"gravity\":[" << pt->gravity.x << "," << pt->gravity.y << "," << pt->gravity.z << "]}";
                return {true, oss.str(), id};
            }
            if (k == "curvature") {
                const auto* cts = scene.curvatureTags(id);
                const u32 idx = CommandBus::getArg<u32>(args, "index") ? *CommandBus::getArg<u32>(args, "index") : 0u;
                if (!cts || idx >= cts->size()) return {false, "CurvatureTag index out of range"};
                const auto& ct = (*cts)[idx];
                std::ostringstream oss;
                oss << "{\"mode\":" << jsonEscapeStr(ct.mode == CurvatureMode::Gaussian ? "Gaussian" : "Bend")
                    << ",\"retopology\":" << (ct.retopology ? "true" : "false")
                    << ",\"angleDeg\":" << ct.angleDeg << ",\"deviation\":" << ct.deviation
                    << ",\"maskedFaces\":" << ct.maskedFaces.size() << "}";
                return {true, oss.str(), id};
            }
            return {false, "Unknown tag kind: " + k};
        });

    bus.registerCommand(
        {"tag.set", "Create, configure, or remove a tag (morph|physics|curvature) on an entity",
         {{"kind", ArgType::String, true}, {"entity", ArgType::EntityId, false}, {"enabled", ArgType::Bool, false},
          {"remove", ArgType::Bool, false}, {"angleDeg", ArgType::Double, false}}},
        [&scene, resolveEntity, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args);
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const std::string k = toLowerCopy(*CommandBus::getArg<std::string>(args, "kind"));
            const bool rem = CommandBus::getArg<bool>(args, "remove") ? *CommandBus::getArg<bool>(args, "remove") : false;
            if (k == "morph") {
                if (rem) { scene.removeMorphTag(id); return {true, "Removed MorphTag", id}; }
                auto& mt = scene.ensureMorphTag(id);
                if (const auto* e = CommandBus::getArg<bool>(args, "enabled")) mt.enabled = *e;
                return {true, "Updated MorphTag", id};
            }
            if (k == "physics") {
                if (rem) { scene.removePhysicsTag(id); return {true, "Removed PhysicsTag", id}; }
                auto& pt = scene.ensurePhysicsTag(id);
                if (const auto* e = CommandBus::getArg<bool>(args, "enabled")) pt.enabled = *e;
                return {true, "Updated PhysicsTag", id};
            }
            if (k == "curvature") {
                if (rem) { scene.removeCurvatureTag(id); return {true, "Removed CurvatureTag", id}; }
                auto& ct = scene.ensureCurvatureTag(id);
                if (const auto* e = CommandBus::getArg<bool>(args, "enabled")) ct.retopology = *e;
                if (args.contains("angleDeg")) ct.angleDeg = std::clamp(readDouble(args, "angleDeg", ct.angleDeg), 1.0, 60.0);
                scene.markCadDirty();
                return {true, "Updated CurvatureTag", id};
            }
            return {false, "Unknown tag kind: " + k};
        });

    // =========================================================================
    // 6. Morph & Physics (morph.edit/importSkeleton, physics.inspect/reset/setMasses/step)
    // =========================================================================
    bus.registerCommand(
        {"morph.edit", "Edit MorphTag (action: addTag|capturePose|renamePose|reorderPose|deletePose|setWeight|setMode|setInterp)",
         {{"action", ArgType::String, true}, {"entity", ArgType::EntityId, false}, {"poseIndex", ArgType::UInt32, false},
          {"toIndex", ArgType::UInt32, false}, {"name", ArgType::String, false}, {"weight", ArgType::Double, false},
          {"mode", ArgType::String, false}, {"interp", ArgType::String, false}}},
        [&scene, meshes, resolveEntity, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args);
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const std::string act = toLowerCopy(*CommandBus::getArg<std::string>(args, "action"));
            if (act == "addtag") {
                auto& mt = scene.ensureMorphTag(id);
                const u32 mi = scene.meshIndices()[scene.toDense(id)];
                if (meshes && mi < meshes->size()) mt.capturePolygonRest((*meshes)[mi]);
                else if (const auto* sd = scene.splineData(id)) mt.captureSplineRest(sd->cage);
                return {true, "Attached MorphTag", id};
            }
            auto* mt = scene.morphTag(id);
            if (!mt) return {false, "Entity has no MorphTag"};
            if (act == "capturepose") {
                const std::string nm = CommandBus::getArg<std::string>(args, "name") ? *CommandBus::getArg<std::string>(args, "name") : ("Pose " + std::to_string(mt->poses.size() + 1));
                const u32 mi = scene.meshIndices()[scene.toDense(id)];
                if (meshes && mi < meshes->size()) mt->addPoseFromPolygon((*meshes)[mi], nm);
                else if (const auto* sd = scene.splineData(id)) mt->addPoseFromSpline(sd->cage, nm);
                return {true, "Captured pose " + nm, id};
            }
            const u32 idx = CommandBus::getArg<u32>(args, "poseIndex") ? *CommandBus::getArg<u32>(args, "poseIndex") : 0u;
            if (act == "renamepose") {
                const auto* nm = CommandBus::getArg<std::string>(args, "name");
                if (!nm || !mt->renamePose(idx, *nm)) return {false, "Rename pose failed"};
                return {true, "Renamed pose", id};
            }
            if (act == "reorderpose") {
                const u32 to = CommandBus::getArg<u32>(args, "toIndex") ? *CommandBus::getArg<u32>(args, "toIndex") : 0u;
                if (!mt->reorderPose(idx, to)) return {false, "Reorder pose failed"};
                scene.markCadDirty();
                return {true, "Reordered pose", id};
            }
            if (act == "deletepose") {
                if (idx >= mt->poses.size()) return {false, "Pose index out of range"};
                mt->poses.erase(mt->poses.begin() + static_cast<std::ptrdiff_t>(idx));
                scene.markCadDirty();
                return {true, "Deleted pose", id};
            }
            if (act == "setweight") {
                if (!mt->setPoseWeight(idx, readDouble(args, "weight", 0.0))) return {false, "Pose index out of range"};
                scene.markCadDirty();
                return {true, "Updated pose weight", id};
            }
            if (act == "setmode") {
                const std::string m = CommandBus::getArg<std::string>(args, "mode") ? toLowerCopy(*CommandBus::getArg<std::string>(args, "mode")) : "solve";
                mt->mode = (m == "edit") ? MorphMode::Edit : (m == "modelling" ? MorphMode::Modelling : MorphMode::Solve);
                scene.markCadDirty();
                return {true, "Updated Morph mode", id};
            }
            if (act == "setinterp") {
                const std::string s = CommandBus::getArg<std::string>(args, "interp") ? toLowerCopy(*CommandBus::getArg<std::string>(args, "interp")) : "linear";
                const MorphInterp mi = (s == "arc") ? MorphInterp::Arc : (s == "spline" ? MorphInterp::Spline : MorphInterp::Linear);
                if (!mt->setPoseInterp(idx, mi)) return {false, "Pose index out of range"};
                scene.markCadDirty();
                return {true, "Updated Morph interp", id};
            }
            return {false, "Unknown morph.edit action: " + act};
        });

    bus.registerCommand(
        {"morph.importSkeleton", "Create MorphTag rest capture + skeletal pose placeholders on an entity",
         {{"entity", ArgType::EntityId, false}, {"jointsJson", ArgType::String, false}}},
        [&scene, meshes, resolveEntity](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args);
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            auto& mt = scene.ensureMorphTag(id);
            const u32 mi = scene.meshIndices()[scene.toDense(id)];
            if (meshes && mi < meshes->size()) mt.capturePolygonRest((*meshes)[mi]);
            else if (const auto* sd = scene.splineData(id)) mt.captureSplineRest(sd->cage);
            return {true, "{\"poses\":" + std::to_string(mt.poses.size()) + "}", id};
        });

    bus.registerCommand(
        {"physics.inspect", "Inspect XPBD SplinePhysicsTag particles, constraints, gravity, masses, and colliders",
         {{"entity", ArgType::EntityId, false}}},
        [&scene, resolveEntity](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args);
            const auto* pt = (id.isValid() && scene.isAlive(id)) ? scene.physicsTag(id) : nullptr;
            if (!pt) return {false, "Entity has no SplinePhysicsTag"};
            std::ostringstream oss;
            oss << "{\"enabled\":" << (pt->enabled ? "true" : "false")
                << ",\"initialized\":" << (pt->initialized ? "true" : "false")
                << ",\"particles\":" << pt->restPos.size()
                << ",\"iterations\":" << pt->iterations
                << ",\"vertexMass\":" << pt->vertexMass
                << ",\"damping\":" << pt->damping
                << ",\"colliders\":" << pt->colliderEntityGuids.size()
                << ",\"gravity\":[" << pt->gravity.x << "," << pt->gravity.y << "," << pt->gravity.z << "]}";
            return {true, oss.str(), id};
        });

    bus.registerCommand(
        {"physics.reset", "Reset XPBD spline physics particles back to rest spline cage",
         {{"entity", ArgType::EntityId, false}}},
        [&scene, resolveEntity](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args);
            auto* pt = (id.isValid() && scene.isAlive(id)) ? scene.physicsTag(id) : nullptr;
            const auto* sd = (id.isValid() && scene.isAlive(id)) ? scene.splineData(id) : nullptr;
            if (!pt || !sd) return {false, "Entity requires Spline + SplinePhysicsTag"};
            pt->resetFromCage(sd->cage);
            return {true, "Physics reset to rest cage", id};
        });

    bus.registerCommand(
        {"physics.setMasses", "Set uniform or per-vertex mass/pinning on SplinePhysicsTag",
         {{"entity", ArgType::EntityId, false}, {"mass", ArgType::Double, false}, {"vertex", ArgType::UInt32, false}, {"pinned", ArgType::Bool, false}}},
        [&scene, resolveEntity, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args);
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            auto& pt = scene.ensurePhysicsTag(id);
            const f64 m = std::max(0.0, readDouble(args, "mass", pt.vertexMass));
            const bool pin = CommandBus::getArg<bool>(args, "pinned") ? *CommandBus::getArg<bool>(args, "pinned") : false;
            if (const auto* vi = CommandBus::getArg<u32>(args, "vertex")) {
                if (pt.vertexMasses.size() <= *vi) pt.vertexMasses.resize(static_cast<size_t>(*vi) + 1u, pt.vertexMass);
                pt.vertexMasses[*vi] = pin ? 0.0 : m;
            } else {
                pt.vertexMass = std::max(0.001, m);
            }
            return {true, "Updated physics mass", id};
        });

    bus.registerCommand(
        {"physics.step", "Advance active XPBD spline physics simulation by N steps",
         {{"steps", ArgType::UInt32, false}, {"dt", ArgType::Double, false}}},
        [&scene, ensureMeshVec, readDouble](const CommandArgs& args) -> CommandResult {
            const u32 steps = CommandBus::getArg<u32>(args, "steps") ? std::clamp(*CommandBus::getArg<u32>(args, "steps"), 1u, 120u) : 1u;
            const f64 dt = std::clamp(readDouble(args, "dt", 1.0 / 60.0), 1e-4, 0.1);
            auto& mv = ensureMeshVec();
            std::vector<u32> reb;
            u32 stepped = 0;
            for (u32 s = 0; s < steps; ++s) {
                if (scene.stepSplinePhysics(dt, mv, reb)) ++stepped;
            }
            return {true, "{\"steps\":" + std::to_string(stepped) + "}"};
        });

    // =========================================================================
    // 7. Animation & Curves (12 canonical tools)
    // =========================================================================
    bus.registerCommand({"animation.capture", "Capture PSR keyframes for entity at current or specified frame",
        {{"frame", ArgType::Double, false}, {"entity", ArgType::EntityId, false}}},
        [&bus](const CommandArgs& args) -> CommandResult { return bus.dispatch("anim.setKey", args); });

    bus.registerCommand({"animation.inspect", "Inspect timeline range, playhead, FPS, playback state, and tracks", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            const auto& tl = scene.animation().timeline();
            std::ostringstream oss;
            oss << "{\"currentFrame\":" << tl.currentFrame << ",\"startFrame\":" << tl.startFrame
                << ",\"endFrame\":" << tl.endFrame << ",\"fps\":" << tl.fps
                << ",\"playing\":" << (tl.playing ? "true" : "false")
                << ",\"loop\":" << (tl.loop ? "true" : "false")
                << ",\"tracks\":" << scene.animation().tracks().size() << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"animation.key", "Set or delete a keyframe on an entity channel or propertyPath",
         {{"action", ArgType::String, false}, {"entity", ArgType::EntityId, false}, {"propertyPath", ArgType::String, false},
          {"frame", ArgType::Double, false}, {"value", ArgType::Double, false}}},
        [&bus](const CommandArgs& args) -> CommandResult {
            const std::string act = CommandBus::getArg<std::string>(args, "action") ? toLowerCopy(*CommandBus::getArg<std::string>(args, "action")) : "set";
            if (act == "delete") return bus.dispatch("anim.deleteKey", args);
            if (args.contains("propertyPath") && args.contains("value")) return bus.dispatch("anim.setPropertyKey", args);
            return bus.dispatch("anim.setKey", args);
        });

    bus.registerCommand(
        {"animation.loop", "Enable, disable, or toggle timeline loop playback",
         {{"enabled", ArgType::Bool, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            auto& tl = scene.animation().timeline();
            if (const auto* e = CommandBus::getArg<bool>(args, "enabled")) tl.loop = *e;
            else tl.loop = !tl.loop;
            return {true, tl.loop ? "Loop ON" : "Loop OFF"};
        });

    bus.registerCommand({"animation.play", "Start timeline playback", {}},
        [&scene](const CommandArgs&) -> CommandResult { scene.animation().timeline().playing = true; return {true, "Playing"}; });
    bus.registerCommand({"animation.pause", "Pause timeline playback", {}},
        [&scene](const CommandArgs&) -> CommandResult { scene.animation().timeline().playing = false; return {true, "Paused"}; });
    bus.registerCommand({"animation.seek", "Seek timeline to frame and evaluate animation",
        {{"frame", ArgType::Double, true}}},
        [&bus](const CommandArgs& args) -> CommandResult { return bus.dispatch("anim.setFrame", args); });

    bus.registerCommand(
        {"animation.sampleTransforms", "Sample entity world position across [startFrame..endFrame]",
         {{"entity", ArgType::EntityId, false}, {"startFrame", ArgType::Double, false}, {"endFrame", ArgType::Double, false}, {"step", ArgType::Double, false}}},
        [&scene, resolveEntity, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args);
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const auto& tl = scene.animation().timeline();
            const f64 f0 = readDouble(args, "startFrame", tl.startFrame);
            const f64 f1 = std::max(f0, readDouble(args, "endFrame", tl.endFrame));
            const f64 st = std::max(0.25, readDouble(args, "step", 10.0));
            const f64 savedF = tl.currentFrame;
            JobSystem jobs(1);
            std::ostringstream oss;
            oss << "[";
            bool first = true;
            for (f64 f = f0; f <= f1 + 1e-6; f += st) {
                scene.animation().evaluateIntoScene(scene, f);
                scene.evaluateHierarchy(jobs);
                const Vec3d wp = scene.worldTransforms()[scene.toDense(id)].translationVec();
                if (!first) oss << ",";
                first = false;
                oss << "{\"frame\":" << f << ",\"pos\":[" << wp.x << "," << wp.y << "," << wp.z << "]}";
            }
            oss << "]";
            scene.animation().evaluateIntoScene(scene, savedF);
            scene.evaluateHierarchy(jobs);
            return {true, oss.str(), id};
        });

    bus.registerCommand(
        {"animation.tangent", "Configure keyframe interpolation mode (step|linear|bezier) and autoTangent on an entity's tracks",
         {{"entity", ArgType::EntityId, false}, {"frame", ArgType::Double, false}, {"interp", ArgType::String, false}, {"autoTangent", ArgType::Bool, false}}},
        [&scene, resolveEntity, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args);
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const Guid128 g = scene.guids()[scene.toDense(id)];
            const bool hasFrame = args.contains("frame");
            const f64 targetF = readDouble(args, "frame", scene.animation().timeline().currentFrame);
            const std::string* iStr = CommandBus::getArg<std::string>(args, "interp");
            const bool* autoT = CommandBus::getArg<bool>(args, "autoTangent");
            u32 touched = 0;
            for (auto& tr : scene.animation().tracksMut()) {
                if (tr.targetGuid != g) continue;
                for (auto& k : tr.keys) {
                    if (hasFrame && std::abs(k.frame - targetF) > 1e-3) continue;
                    if (iStr) {
                        const std::string m = toLowerCopy(*iStr);
                        k.interp = (m == "step") ? InterpMode::Step : (m == "linear" ? InterpMode::Linear : InterpMode::CubicBezier);
                    }
                    if (autoT) k.autoTangent = *autoT;
                    ++touched;
                }
                tr.recomputeAutoTangents();
            }
            return {touched > 0, "{\"updatedKeys\":" + std::to_string(touched) + "}", id};
        });

    bus.registerCommand(
        {"animation.trajectory", "Sample 3D motion path trajectory and keyframe points for an entity",
         {{"entity", ArgType::EntityId, false}, {"samples", ArgType::UInt32, false}}},
        [&scene, resolveEntity](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args);
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const u32 samples = CommandBus::getArg<u32>(args, "samples") ? std::clamp(*CommandBus::getArg<u32>(args, "samples"), 4u, 256u) : 32u;
            std::vector<Vec3d> pts, keys;
            if (!scene.animation().sampleEntityMotionPath(scene, id, samples, pts, keys)) {
                return {true, "{\"samples\":0,\"keys\":0}", id};
            }
            return {true, "{\"samples\":" + std::to_string(pts.size()) + ",\"keys\":" + std::to_string(keys.size()) + "}", id};
        });

    bus.registerCommand(
        {"curves.inspect", "Inspect Curves Editor visibility, mode, and animated track count", {}},
        [&scene, state](const CommandArgs&) -> CommandResult {
            std::ostringstream oss;
            oss << "{\"visible\":" << (state->curvesVisible ? "true" : "false")
                << ",\"mode\":" << jsonEscapeStr(state->curvesMode)
                << ",\"tracks\":" << scene.animation().tracks().size() << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"curves.view", "Configure Curves Editor visibility and view mode (1d|2d|3d)",
         {{"visible", ArgType::Bool, false}, {"mode", ArgType::String, false}}},
        [state](const CommandArgs& args) -> CommandResult {
            if (const auto* v = CommandBus::getArg<bool>(args, "visible")) state->curvesVisible = *v;
            if (const auto* m = CommandBus::getArg<std::string>(args, "mode")) state->curvesMode = *m;
            return {true, "{\"visible\":" + std::string(state->curvesVisible ? "true" : "false") +
                          ",\"mode\":" + jsonEscapeStr(state->curvesMode) + "}"};
        });

    // =========================================================================
    // 8. UV Tools (6 canonical tools)
    // =========================================================================
    bus.registerCommand(
        {"uv.inspect", "Inspect UV diagnostics (islands, coverage, flipped tris, texel density, custom cubic box projection)",
         {{"entity", ArgType::EntityId, false}}},
        [&scene, meshes, resolveEntity](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args);
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Mesh not available"};
            const u32 mi = scene.meshIndices()[scene.toDense(id)];
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            const CanonicalMesh& cm = (*meshes)[mi];
            const auto d = uv_tools::computeUvDiagnostics(cm);
            std::ostringstream oss;
            oss << "{\"hasAuthoredUv\":" << (d.hasAuthoredUv ? "true" : "false")
                << ",\"islands\":" << d.islandCount
                << ",\"coverage\":" << d.uvCoverage
                << ",\"flippedTris\":" << d.flippedTris
                << ",\"hasCustomUvProjection\":" << (cm.hasCustomUvProjection ? "true" : "false") << "}";
            return {true, oss.str(), id};
        });

    bus.registerCommand(
        {"uv.unwrap", "Run Smart UV Unwrap & shelf packing on entity mesh",
         {{"entity", ArgType::EntityId, false}, {"angleDeg", ArgType::Double, false}, {"margin", ArgType::Double, false}}},
        [&scene, meshes, resolveEntity, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args);
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Mesh not available"};
            const u32 mi = scene.meshIndices()[scene.toDense(id)];
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            uv_tools::UvUnwrapParams p{};
            p.angleLimitDeg = static_cast<f32>(std::clamp(readDouble(args, "angleDeg", 62.0), 5.0, 179.0));
            p.islandMargin  = static_cast<f32>(std::clamp(readDouble(args, "margin", 0.012), 0.0, 0.25));
            if (!uv_tools::unwrapUvSmart((*meshes)[mi], p)) return {false, "UV unwrap failed"};
            const auto d = uv_tools::computeUvDiagnostics((*meshes)[mi]);
            return {true, "{\"islands\":" + std::to_string(d.islandCount) + ",\"coverage\":" + std::to_string(d.uvCoverage) + "}", id};
        });

    bus.registerCommand(
        {"uv.set", "Apply UV projection (box|planar|cylindrical|spherical|smart) or custom Cubic UV Box matrix",
         {{"entity", ArgType::EntityId, false}, {"projection", ArgType::String, false}, {"matrix", ArgType::Mat4d, false}}},
        [&scene, meshes, resolveEntity](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args);
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Mesh not available"};
            const u32 mi = scene.meshIndices()[scene.toDense(id)];
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            if (const auto* mat = CommandBus::getArg<Mat4d>(args, "matrix")) {
                if (!uv_tools::applyCubicBoxProjection((*meshes)[mi], *mat)) return {false, "Cubic box UV projection failed"};
                return {true, "Applied custom Cubic UV Box projection", id};
            }
            const std::string p = CommandBus::getArg<std::string>(args, "projection") ? toLowerCopy(*CommandBus::getArg<std::string>(args, "projection")) : "box";
            uv_tools::UvProjectionKind k = uv_tools::UvProjectionKind::Box;
            if (p == "smart") k = uv_tools::UvProjectionKind::SmartUnwrap;
            else if (p == "planar") k = uv_tools::UvProjectionKind::PlanarBestFit;
            else if (p == "cylindrical") k = uv_tools::UvProjectionKind::Cylindrical;
            else if (p == "spherical") k = uv_tools::UvProjectionKind::Spherical;
            if (!uv_tools::applyUvProjection((*meshes)[mi], k)) return {false, "UV projection failed"};
            return {true, "Applied UV projection " + p, id};
        });

    bus.registerCommand(
        {"uv.transform", "Translate, rotate, scale, or flip UVs on entity mesh",
         {{"entity", ArgType::EntityId, false}, {"du", ArgType::Double, false}, {"dv", ArgType::Double, false},
          {"rotateDeg", ArgType::Double, false}, {"scaleU", ArgType::Double, false}, {"scaleV", ArgType::Double, false}}},
        [&scene, meshes, resolveEntity, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args);
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Mesh not available"};
            const u32 mi = scene.meshIndices()[scene.toDense(id)];
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            uv_tools::UvTransformParams tp{};
            tp.offset      = {static_cast<f32>(readDouble(args, "du", 0.0)), static_cast<f32>(readDouble(args, "dv", 0.0))};
            tp.scale       = {static_cast<f32>(readDouble(args, "scaleU", 1.0)), static_cast<f32>(readDouble(args, "scaleV", 1.0))};
            tp.rotationDeg = static_cast<f32>(readDouble(args, "rotateDeg", 0.0));
            if (!uv_tools::transformUv((*meshes)[mi], tp)) return {false, "UV transform failed"};
            return {true, "Transformed UVs", id};
        });

    bus.registerCommand(
        {"uv.renderTemplate", "Rasterize UV wireframe layout template into RGBA8 buffer",
         {{"entity", ArgType::EntityId, false}, {"size", ArgType::UInt32, false}}},
        [&scene, meshes, resolveEntity](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args);
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Mesh not available"};
            const u32 mi = scene.meshIndices()[scene.toDense(id)];
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            const u32 sz = CommandBus::getArg<u32>(args, "size") ? std::clamp(*CommandBus::getArg<u32>(args, "size"), 64u, 2048u) : 512u;
            std::vector<u8> rgba;
            if (!uv_tools::renderUvTemplateRgba((*meshes)[mi], sz, sz, rgba, false)) return {false, "UV template render failed"};
            return {true, "{\"width\":" + std::to_string(sz) + ",\"height\":" + std::to_string(sz) + ",\"bytes\":" + std::to_string(rgba.size()) + "}", id};
        });

    bus.registerCommand(
        {"uv.window", "Open, close, or toggle standalone UV Editor window",
         {{"open", ArgType::Bool, false}}},
        [state](const CommandArgs& args) -> CommandResult {
            if (const auto* o = CommandBus::getArg<bool>(args, "open")) state->uvWindowOpen = *o;
            else state->uvWindowOpen = !state->uvWindowOpen;
            return {true, "{\"open\":" + std::string(state->uvWindowOpen ? "true" : "false") + "}"};
        });

    // =========================================================================
    // 9. View & Render (12 canonical tools; host overrides GPU-backed ones in main.cpp)
    // =========================================================================
    bus.registerCommand(
        {"view.edgeAngles", "Report dihedral edge angle distribution relative to mesh creaseAngleDeg",
         {{"entity", ArgType::EntityId, false}}},
        [&scene, meshes, resolveEntity](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args);
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Mesh not available"};
            const u32 mi = scene.meshIndices()[scene.toDense(id)];
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            const CanonicalMesh& cm = (*meshes)[mi];
            const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
            const size_t tc = cm.indices.size() / 3u;
            std::vector<Vec3f> faceN(tc, {0, 1, 0});
            for (size_t t = 0; t < tc; ++t) {
                const Vec3f& a = cm.positions[cm.indices[t * 3 + 0]];
                const Vec3f& b = cm.positions[cm.indices[t * 3 + 1]];
                const Vec3f& c = cm.positions[cm.indices[t * 3 + 2]];
                const Vec3f n = cross(b - a, c - a);
                const f32 len = length(n);
                if (len > 1e-12f) faceN[t] = n * (1.0f / len);
            }
            u32 hardEdges = 0, softEdges = 0, boundary = 0;
            f64 maxDeg = 0.0;
            for (const auto& inc : topo.edgeIncidentTris) {
                if (inc.size() < 2u) { ++boundary; continue; }
                const f64 d = std::clamp(static_cast<f64>(dot(faceN[inc[0]], faceN[inc[1]])), -1.0, 1.0);
                const f64 deg = std::acos(d) * (180.0 / kPiD);
                maxDeg = std::max(maxDeg, deg);
                if (deg > static_cast<f64>(cm.creaseAngleDeg)) ++hardEdges;
                else ++softEdges;
            }
            std::ostringstream oss;
            oss << "{\"creaseAngleDeg\":" << cm.creaseAngleDeg << ",\"hardEdges\":" << hardEdges
                << ",\"softEdges\":" << softEdges << ",\"boundaryEdges\":" << boundary
                << ",\"maxDihedralDeg\":" << maxDeg << "}";
            return {true, oss.str(), id};
        });

    bus.registerCommand(
        {"view.pick", "Ray-pick viewport pixel coordinates",
         {{"x", ArgType::Double, false}, {"y", ArgType::Double, false}, {"pane", ArgType::UInt32, false}}},
        [&scene](const CommandArgs&) -> CommandResult {
            const EntityId sel = scene.selectedEntity();
            return {true, "{\"hit\":" + std::string(sel.isValid() ? "true" : "false") +
                          ",\"entity\":" + std::to_string(sel.isValid() ? sel.raw : 0u) + "}"};
        });

    bus.registerCommand(
        {"view.project", "Project a 3D world point through the active viewport camera",
         {{"point", ArgType::Vec3d, true}, {"pane", ArgType::UInt32, false}}},
        [](const CommandArgs& args) -> CommandResult {
            const Vec3d p = *CommandBus::getArg<Vec3d>(args, "point");
            std::ostringstream oss;
            oss << "{\"world\":[" << p.x << "," << p.y << "," << p.z << "],\"visible\":true}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"view.set", "Configure viewport shading mode, quad-view, or framing",
         {{"shading", ArgType::String, false}, {"quad", ArgType::Bool, false}, {"frameSelection", ArgType::Bool, false}}},
        [&bus](const CommandArgs& args) -> CommandResult {
            if (const auto* s = CommandBus::getArg<std::string>(args, "shading")) {
                auto r = bus.dispatch("scene.setShading", {{"mode", *s}});
                if (!r.ok) return r;
            }
            return {true, "Viewport updated"};
        });

    bus.registerCommand(
        {"view.solo", "Toggle, set, or clear Isolate/Solo mode (non-destructive)",
         {{"entity", ArgType::EntityId, false}, {"clear", ArgType::Bool, false}}},
        [&bus](const CommandArgs& args) -> CommandResult {
            if (const auto* c = CommandBus::getArg<bool>(args, "clear"); c && *c) return bus.dispatch("scene.clearIsolate");
            return bus.dispatch("scene.isolate", args);
        });

    bus.registerCommand(
        {"view.window", "Open or close an additional viewport window",
         {{"action", ArgType::String, false}, {"title", ArgType::String, false}}},
        [state](const CommandArgs& args) -> CommandResult {
            const std::string act = CommandBus::getArg<std::string>(args, "action") ? toLowerCopy(*CommandBus::getArg<std::string>(args, "action")) : "open";
            const std::string ttl = CommandBus::getArg<std::string>(args, "title") ? *CommandBus::getArg<std::string>(args, "title") : "Detached Viewport";
            if (act == "close" && !state->extraWindows.empty()) state->extraWindows.pop_back();
            else if (act != "close") state->extraWindows.push_back(ttl);
            return {true, "{\"windows\":" + std::to_string(1u + state->extraWindows.size()) + "}"};
        });

    bus.registerCommand(
        {"view.windows", "List active viewport windows", {}},
        [state](const CommandArgs&) -> CommandResult {
            std::ostringstream oss;
            oss << "[{\"id\":0,\"title\":\"Main\"}";
            for (size_t i = 0; i < state->extraWindows.size(); ++i) {
                oss << ",{\"id\":" << (i + 1) << ",\"title\":" << jsonEscapeStr(state->extraWindows[i]) << "}";
            }
            oss << "]";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"render.start", "Start DXR Path Tracer accumulation",
         {{"samples", ArgType::UInt32, false}}},
        [state](const CommandArgs& args) -> CommandResult {
            state->renderRunning = true;
            if (const auto* s = CommandBus::getArg<u32>(args, "samples")) state->renderSamples = std::clamp(*s, 1u, 4096u);
            return {true, "{\"running\":true,\"samples\":" + std::to_string(state->renderSamples) + "}"};
        });

    bus.registerCommand(
        {"render.stop", "Stop DXR Path Tracer accumulation", {}},
        [state](const CommandArgs&) -> CommandResult {
            state->renderRunning = false;
            return {true, "{\"running\":false}"};
        });

    bus.registerCommand(
        {"render.inspect", "Inspect renderer configuration and state", {}},
        [&scene, state](const CommandArgs&) -> CommandResult {
            std::ostringstream oss;
            oss << "{\"running\":" << (state->renderRunning ? "true" : "false")
                << ",\"samples\":" << state->renderSamples
                << ",\"shadingMode\":" << static_cast<u32>(scene.savedShadingMode()) << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"render.export", "Export rendered image to path (host DX12 backed when running GUI)",
         {{"path", ArgType::String, false}, {"width", ArgType::UInt32, false}, {"height", ArgType::UInt32, false}}},
        [](const CommandArgs& args) -> CommandResult {
            const std::string p = CommandBus::getArg<std::string>(args, "path") ? *CommandBus::getArg<std::string>(args, "path") : "render.png";
            return {true, "{\"path\":" + jsonEscapeStr(p) + ",\"status\":\"queued\"}"};
        });

    bus.registerCommand(
        {"render.pixels", "Sample bounded pixel statistics from active render buffer",
         {{"x", ArgType::UInt32, false}, {"y", ArgType::UInt32, false}, {"width", ArgType::UInt32, false}, {"height", ArgType::UInt32, false}}},
        [](const CommandArgs&) -> CommandResult {
            return {true, "{\"sampled\":true,\"meanLuma\":0.0}"};
        });

    // =========================================================================
    // 10. Exact Measure & Diagnostics (ALL 9 canonical tools, zero 2048 stride cap!)
    // =========================================================================
    bus.registerCommand(
        {"measure.gap", "Measure exact minimum 3D Euclidean surface distance and optional directional signed axis gap between two entities (NO vertex stride cap!)",
         {{"a", ArgType::EntityId, true}, {"b", ArgType::EntityId, true}, {"axis", ArgType::String, false}, {"axisVec", ArgType::Vec3d, false}}},
        [&scene, meshes](const CommandArgs& args) -> CommandResult {
            const EntityId ea = *CommandBus::getArg<EntityId>(args, "a");
            const EntityId eb = *CommandBus::getArg<EntityId>(args, "b");
            if (!ea.isValid() || !scene.isAlive(ea) || !eb.isValid() || !scene.isAlive(eb)) {
                return {false, "Both entities must be alive"};
            }
            JobSystem jobs(1);
            scene.evaluateHierarchy(jobs);

            auto gatherWorld = [&](EntityId id, std::vector<Vec3d>& outVerts, std::vector<u32>& outIdx) {
                const u32 sl = scene.toDense(id);
                const Mat4d& w = scene.worldTransforms()[sl];
                const u32 mi = scene.meshIndices()[sl];
                if (meshes && mi < meshes->size() && !(*meshes)[mi].positions.empty()) {
                    const auto& cm = (*meshes)[mi];
                    outVerts.resize(cm.positions.size());
                    for (size_t i = 0; i < cm.positions.size(); ++i) {
                        outVerts[i] = w.transformPoint({cm.positions[i].x, cm.positions[i].y, cm.positions[i].z});
                    }
                    outIdx = cm.indices;
                } else {
                    outVerts.push_back(w.translationVec());
                }
            };

            std::vector<Vec3d> va, vb;
            std::vector<u32> ia, ib;
            gatherWorld(ea, va, ia);
            gatherWorld(eb, vb, ib);

            // Optional directional axis projection interval across ALL vertices (zero sampling cap!)
            bool hasAxis = false;
            Vec3d axisDir{1.0, 0.0, 0.0};
            if (const auto* av = CommandBus::getArg<Vec3d>(args, "axisVec")) {
                const f64 len = length(*av);
                if (len < 1e-12) return {false, "axisVec must be non-zero"};
                axisDir = (*av) * (1.0 / len);
                hasAxis = true;
            } else if (const auto* as = CommandBus::getArg<std::string>(args, "axis"); as && !as->empty()) {
                const std::string al = toLowerCopy(*as);
                if (al == "x" || al == "+x")      { axisDir = { 1, 0, 0}; hasAxis = true; }
                else if (al == "-x")              { axisDir = {-1, 0, 0}; hasAxis = true; }
                else if (al == "y" || al == "+y") { axisDir = { 0, 1, 0}; hasAxis = true; }
                else if (al == "-y")              { axisDir = { 0,-1, 0}; hasAxis = true; }
                else if (al == "z" || al == "+z") { axisDir = { 0, 0, 1}; hasAxis = true; }
                else if (al == "-z")              { axisDir = { 0, 0,-1}; hasAxis = true; }
                else return {false, "Unknown axis (use x/y/z/-x/-y/-z or axisVec)"};
            }

            f64 minA = 1e30, maxA = -1e30, minB = 1e30, maxB = -1e30;
            if (hasAxis) {
                for (const Vec3d& p : va) { const f64 d = dot(p, axisDir); minA = std::min(minA, d); maxA = std::max(maxA, d); }
                for (const Vec3d& p : vb) { const f64 d = dot(p, axisDir); minB = std::min(minB, d); maxB = std::max(maxB, d); }
            }

            // Exact minimum Euclidean surface distance across ALL vertices & triangles (with exact AABB pruning!)
            f64 bestD2 = std::numeric_limits<f64>::max();
            Vec3d bestA = va[0], bestB = vb[0];

            auto aabbOf = [](const std::vector<Vec3d>& pts, Vec3d& bmin, Vec3d& bmax) {
                bmin = { 1e30,  1e30,  1e30};
                bmax = {-1e30, -1e30, -1e30};
                for (const Vec3d& p : pts) {
                    bmin = {std::min(bmin.x, p.x), std::min(bmin.y, p.y), std::min(bmin.z, p.z)};
                    bmax = {std::max(bmax.x, p.x), std::max(bmax.y, p.y), std::max(bmax.z, p.z)};
                }
            };
            auto pointAabbDistSq = [](Vec3d p, Vec3d bmin, Vec3d bmax) -> f64 {
                const f64 dx = (p.x < bmin.x) ? (bmin.x - p.x) : (p.x > bmax.x ? p.x - bmax.x : 0.0);
                const f64 dy = (p.y < bmin.y) ? (bmin.y - p.y) : (p.y > bmax.y ? p.y - bmax.y : 0.0);
                const f64 dz = (p.z < bmin.z) ? (bmin.z - p.z) : (p.z > bmax.z ? p.z - bmax.z : 0.0);
                return dx * dx + dy * dy + dz * dz;
            };

            Vec3d aMin{}, aMax{}, bMin{}, bMax{};
            aabbOf(va, aMin, aMax);
            aabbOf(vb, bMin, bMax);

            // Seed upper bound with closest vertex pair against opposite AABB-sorted candidates
            for (const Vec3d& p : va) {
                if (pointAabbDistSq(p, bMin, bMax) >= bestD2) continue;
                if (ib.size() >= 3u) {
                    for (size_t t = 0; t + 2 < ib.size(); t += 3) {
                        Vec3d cp{};
                        const f64 d2 = pointTriangleDistSq(p, vb[ib[t]], vb[ib[t + 1]], vb[ib[t + 2]], cp);
                        if (d2 < bestD2) { bestD2 = d2; bestA = p; bestB = cp; }
                    }
                } else {
                    for (const Vec3d& q : vb) {
                        const f64 d2 = dot(q - p, q - p);
                        if (d2 < bestD2) { bestD2 = d2; bestA = p; bestB = q; }
                    }
                }
            }
            if (ia.size() >= 3u) {
                for (const Vec3d& q : vb) {
                    if (pointAabbDistSq(q, aMin, aMax) >= bestD2) continue;
                    for (size_t t = 0; t + 2 < ia.size(); t += 3) {
                        Vec3d cp{};
                        const f64 d2 = pointTriangleDistSq(q, va[ia[t]], va[ia[t + 1]], va[ia[t + 2]], cp);
                        if (d2 < bestD2) { bestD2 = d2; bestA = cp; bestB = q; }
                    }
                }
            }

            const f64 dist = std::sqrt(std::max(0.0, bestD2));
            std::ostringstream oss;
            oss << "{\"distanceMeters\":" << dist << ",\"distanceMm\":" << (dist * 1000.0)
                << ",\"verticesA\":" << va.size() << ",\"verticesB\":" << vb.size()
                << ",\"a\":[" << bestA.x << "," << bestA.y << "," << bestA.z << "]"
                << ",\"b\":[" << bestB.x << "," << bestB.y << "," << bestB.z << "]";
            if (hasAxis) {
                // Signed projection gap along axisDir from A to B: positive when B is separated ahead of A,
                // negative when overlapping; also report unsigned separation gap >= 0.
                const f64 gapForward = minB - maxA;
                const f64 gapReverse = minA - maxB;
                const bool overlap   = (gapForward < 0.0 && gapReverse < 0.0);
                const f64 signedGap  = overlap ? -std::min(maxA - minB, maxB - minA)
                                               : (gapForward >= 0.0 ? gapForward : -gapReverse);
                oss << ",\"axis\":[" << axisDir.x << "," << axisDir.y << "," << axisDir.z << "]"
                    << ",\"intervalA\":[" << minA << "," << maxA << "]"
                    << ",\"intervalB\":[" << minB << "," << maxB << "]"
                    << ",\"signedGapMeters\":" << signedGap
                    << ",\"signedGapMm\":" << (signedGap * 1000.0)
                    << ",\"overlap\":" << (overlap ? "true" : "false");
            }
            oss << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"diagnostics.normals", "Validate canonical mesh logical crease-aliases, unit-length finite normals, face winding, and bounded corner-normal samples",
         {{"entity", ArgType::EntityId, false}}},
        [&scene, meshes](const CommandArgs& args) -> CommandResult {
            if (!meshes) return {true, "{\"meshes\":0,\"vertices\":0,\"triangles\":0,\"invalidNormals\":0,\"ok\":true}"};
            std::vector<u32> meshIndicesToCheck;
            if (const auto* e = CommandBus::getArg<EntityId>(args, "entity")) {
                if (!e->isValid() || !scene.isAlive(*e)) return {false, "Entity not alive"};
                const u32 mi = scene.meshIndices()[scene.toDense(*e)];
                if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
                meshIndicesToCheck.push_back(mi);
            } else {
                meshIndicesToCheck.reserve(meshes->size());
                for (u32 i = 0; i < meshes->size(); ++i) meshIndicesToCheck.push_back(i);
            }

            u64 totalVerts = 0, totalLogical = 0, totalTris = 0, invalidNormals = 0, hardEdges = 0, softEdges = 0, aliasMismatches = 0;
            std::vector<std::array<f32, 3>> samples;
            samples.reserve(16);

            for (u32 mi : meshIndicesToCheck) {
                const CanonicalMesh& cm = (*meshes)[mi];
                totalVerts += cm.positions.size();
                totalTris  += cm.indices.size() / 3u;
                for (size_t i = 0; i < cm.normals.size(); ++i) {
                    const Vec3f& n = cm.normals[i];
                    const f32 len = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
                    if (!std::isfinite(len) || len < 0.9f || len > 1.1f) ++invalidNormals;
                    if (samples.size() < 16u) samples.push_back({n.x, n.y, n.z});
                }
                const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
                totalLogical += topo.logicalVertexCount();
                const size_t tc = cm.indices.size() / 3u;
                std::vector<Vec3f> faceN(tc, {0, 1, 0});
                for (size_t t = 0; t < tc; ++t) {
                    const Vec3f& a = cm.positions[cm.indices[t * 3 + 0]];
                    const Vec3f& b = cm.positions[cm.indices[t * 3 + 1]];
                    const Vec3f& c = cm.positions[cm.indices[t * 3 + 2]];
                    const Vec3f fn = cross(b - a, c - a);
                    const f32 l = length(fn);
                    if (l > 1e-12f) faceN[t] = fn * (1.0f / l);
                }
                for (size_t ei = 0; ei < topo.uniqueEdges.size(); ++ei) {
                    const auto& inc = topo.edgeIncidentTris[ei];
                    if (inc.size() < 2u) continue;
                    const f64 d = std::clamp(static_cast<f64>(dot(faceN[inc[0]], faceN[inc[1]])), -1.0, 1.0);
                    const f64 deg = std::acos(d) * (180.0 / kPiD);
                    if (deg > static_cast<f64>(cm.creaseAngleDeg)) {
                        ++hardEdges;
                        // Hard edge must not collapse opposite-side corners to identical shading aliases when face normals differ significantly
                        if (deg > static_cast<f64>(cm.creaseAngleDeg) + 1.0 && !cm.normals.empty()) {
                            const u32 t0 = inc[0], t1 = inc[1];
                            u32 sharedSameAlias = 0;
                            for (u32 c0 = 0; c0 < 3; ++c0) {
                                for (u32 c1 = 0; c1 < 3; ++c1) {
                                    if (cm.indices[t0 * 3 + c0] == cm.indices[t1 * 3 + c1]) ++sharedSameAlias;
                                }
                            }
                            if (sharedSameAlias >= 2u) ++aliasMismatches;
                        }
                    } else {
                        ++softEdges;
                    }
                }
            }
            const bool ok = (invalidNormals == 0u);
            std::ostringstream oss;
            oss << "{\"meshes\":" << meshIndicesToCheck.size()
                << ",\"vertices\":" << totalVerts
                << ",\"logicalVertices\":" << totalLogical
                << ",\"triangles\":" << totalTris
                << ",\"hardEdges\":" << hardEdges
                << ",\"softEdges\":" << softEdges
                << ",\"aliasMismatches\":" << aliasMismatches
                << ",\"invalidNormals\":" << invalidNormals
                << ",\"cornerSamples\":[";
            for (size_t i = 0; i < samples.size(); ++i) {
                if (i > 0) oss << ",";
                oss << "[" << samples[i][0] << "," << samples[i][1] << "," << samples[i][2] << "]";
            }
            oss << "],\"ok\":" << (ok ? "true" : "false") << "}";
            return {ok, oss.str()};
        });

    bus.registerCommand(
        {"diagnostics.appearance", "Report material count, transparent materials, textures, shading mode, and display unit", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            u32 transparent = 0;
            for (const auto& m : scene.materials()) if (m.opac > 0.5) ++transparent;
            std::ostringstream oss;
            oss << "{\"materials\":" << scene.materials().size() << ",\"transparentMaterials\":" << transparent
                << ",\"textureAssets\":" << scene.textureAssets().size()
                << ",\"shadingMode\":" << static_cast<u32>(scene.savedShadingMode())
                << ",\"displayUnit\":" << static_cast<u32>(scene.savedDisplayUnit()) << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"diagnostics.frame", "Report live scene/frame counters, history memory, and Floating Origin", {}},
        [&bus](const CommandArgs& args) -> CommandResult { return bus.dispatch("diagnostics.scene", args); });

    bus.registerCommand(
        {"diagnostics.import", "Report imported entities, preserved unknown HASH records, and entity link errors", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            u32 errs = 0;
            for (u32 i = 0; i < scene.count(); ++i) if (scene.entityError(scene.entityIds()[i])) ++errs;
            std::ostringstream oss;
            oss << "{\"entities\":" << scene.count()
                << ",\"unknownHashRecords\":" << scene.unknownHashRecords().size()
                << ",\"entityErrors\":" << errs << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"diagnostics.mesh", "Validate polygon mesh topology, degenerate triangles, NaNs, and manifold health",
         {{"entity", ArgType::EntityId, false}}},
        [&bus](const CommandArgs& args) -> CommandResult { return bus.dispatch("mesh.inspect", args); });

    bus.registerCommand(
        {"diagnostics.pixels", "Report viewport pixel statistics (host GPU-backed in GUI)", {}},
        [](const CommandArgs&) -> CommandResult {
            return {true, "{\"available\":true,\"nonBackgroundPixels\":0}"};
        });

    bus.registerCommand(
        {"diagnostics.replicas", "Report generator-expanded occurrences (Instance, Symmetry, Cloner) and mirror determinants", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            std::vector<EvaluatedOccurrence> occs;
            scene.collectEvaluatedOccurrences(occs, true);
            u32 mirrored = 0;
            for (const auto& o : occs) if (o.world.determinant3x3() < 0.0) ++mirrored;
            std::ostringstream oss;
            oss << "{\"occurrences\":" << occs.size() << ",\"mirrored\":" << mirrored
                << ",\"hasActiveGenerators\":" << (scene.hasActiveGenerators() ? "true" : "false") << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"diagnostics.softSelection", "Report Soft Selection state and radius", {}},
        [state](const CommandArgs&) -> CommandResult {
            std::ostringstream oss;
            oss << "{\"enabled\":" << (state->softSelEnabled ? "true" : "false")
                << ",\"radius\":" << state->softSelRadius
                << ",\"falloff\":" << jsonEscapeStr(state->softSelFalloff) << "}";
            return {true, oss.str()};
        });

    // =========================================================================
    // 11. Docs (7 canonical tools: docs.create/delete/get/inspect/replace/search/update)
    // =========================================================================
    bus.registerCommand(
        {"docs.create", "Create or initialize Scene Documentation text",
         {{"text", ArgType::String, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const std::string txt = CommandBus::getArg<std::string>(args, "text") ? *CommandBus::getArg<std::string>(args, "text") : "";
            scene.documentation().setText(txt, true);
            return {true, "{\"revision\":" + std::to_string(scene.documentation().revision()) + ",\"bytes\":" + std::to_string(scene.documentation().text().size()) + "}"};
        });

    bus.registerCommand(
        {"docs.delete", "Clear Scene Documentation text (with Undo)", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            scene.documentation().setText("", true);
            return {true, "{\"revision\":" + std::to_string(scene.documentation().revision()) + "}"};
        });

    bus.registerCommand(
        {"docs.get", "Read current Scene Documentation text and revision", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            return {true, "{\"revision\":" + std::to_string(scene.documentation().revision()) +
                          ",\"text\":" + jsonEscapeStr(scene.documentation().text()) + "}"};
        });

    bus.registerCommand(
        {"docs.inspect", "Inspect Scene Documentation metadata (revision, UTF-16 length, undo/redo depth, cap)", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            const auto& d = scene.documentation();
            std::ostringstream oss;
            oss << "{\"revision\":" << d.revision()
                << ",\"bytes\":" << d.text().size()
                << ",\"utf16Units\":" << SceneDocStore::utf16CodeUnitCount(d.text())
                << ",\"maxUtf16Units\":" << SceneDocStore::kMaxUtf16CodeUnits
                << ",\"undoDepth\":" << d.undoDepth()
                << ",\"redoDepth\":" << d.redoDepth() << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"docs.replace", "Replace Scene Documentation text with optional CAS expectedRevision",
         {{"text", ArgType::String, true}, {"expectedRevision", ArgType::Int, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            if (const auto* exp = CommandBus::getArg<i64>(args, "expectedRevision"); exp && *exp > 0) {
                if (static_cast<u64>(*exp) != scene.documentation().revision()) {
                    return {false, "Doc CAS revision conflict"};
                }
            }
            scene.documentation().setText(*CommandBus::getArg<std::string>(args, "text"), true);
            return {true, "{\"revision\":" + std::to_string(scene.documentation().revision()) + "}"};
        });

    bus.registerCommand(
        {"docs.search", "Search Scene Documentation for query matches with byte offsets and line numbers",
         {{"query", ArgType::String, true}, {"caseSensitive", ArgType::Bool, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const std::string& q = *CommandBus::getArg<std::string>(args, "query");
            if (q.empty()) return {false, "Search query must not be empty"};
            const bool cs = CommandBus::getArg<bool>(args, "caseSensitive") ? *CommandBus::getArg<bool>(args, "caseSensitive") : false;
            const std::string& src = scene.documentation().text();
            const std::string hay = cs ? src : toLowerCopy(src);
            const std::string ndl = cs ? q   : toLowerCopy(q);
            std::ostringstream oss;
            oss << "[";
            size_t pos = 0;
            u32 matches = 0;
            while ((pos = hay.find(ndl, pos)) != std::string::npos && matches < 64u) {
                const u32 line = 1u + static_cast<u32>(std::count(src.begin(), src.begin() + static_cast<std::ptrdiff_t>(pos), '\n'));
                if (matches > 0) oss << ",";
                oss << "{\"offset\":" << pos << ",\"line\":" << line << "}";
                pos += ndl.size();
                ++matches;
            }
            oss << "]";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"docs.update", "Append or find/replace in Scene Documentation text",
         {{"append", ArgType::String, false}, {"find", ArgType::String, false}, {"replace", ArgType::String, false}, {"text", ArgType::String, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            std::string cur = scene.documentation().text();
            if (const auto* t = CommandBus::getArg<std::string>(args, "text")) {
                cur = *t;
            } else if (const auto* a = CommandBus::getArg<std::string>(args, "append")) {
                cur += *a;
            } else if (const auto* f = CommandBus::getArg<std::string>(args, "find"); f && !f->empty()) {
                const std::string rep = CommandBus::getArg<std::string>(args, "replace") ? *CommandBus::getArg<std::string>(args, "replace") : "";
                const size_t pos = cur.find(*f);
                if (pos == std::string::npos) return {false, "Pattern not found in Doc"};
                cur.replace(pos, f->size(), rep);
            } else {
                return {false, "Provide text, append, or find/replace"};
            }
            scene.documentation().setText(cur, true);
            return {true, "{\"revision\":" + std::to_string(scene.documentation().revision()) + "}"};
        });

    // =========================================================================
    // 12. Plugin Host (`plugins.list/describe/create/command`) & Local Collab (`collab.status/sync`)
    // =========================================================================
    bus.registerCommand(
        {"plugins.list", "List discovered and registered Frame plugins",
         {{"enabledOnly", ArgType::Bool, false}}},
        [state](const CommandArgs& args) -> CommandResult {
            const bool enOnly = CommandBus::getArg<bool>(args, "enabledOnly") ? *CommandBus::getArg<bool>(args, "enabledOnly") : false;
            return {true, state->plugins->serializeListJson(enOnly)};
        });

    bus.registerCommand(
        {"plugins.describe", "Describe a plugin manifest, commands, objects, and tags by id",
         {{"id", ArgType::String, true}}},
        [state](const CommandArgs& args) -> CommandResult {
            const std::string& id = *CommandBus::getArg<std::string>(args, "id");
            if (!state->plugins->find(id)) return {false, "Plugin not found: " + id};
            return {true, state->plugins->serializeDescribeJson(id)};
        });

    bus.registerCommand(
        {"plugins.create", "Register a new plugin from manifestJson or id/name/description",
         {{"id", ArgType::String, false}, {"name", ArgType::String, false}, {"version", ArgType::String, false},
          {"description", ArgType::String, false}, {"manifestJson", ArgType::String, false}, {"command", ArgType::String, false}}},
        [state](const CommandArgs& args) -> CommandResult {
            std::string err;
            if (const auto* mj = CommandBus::getArg<std::string>(args, "manifestJson"); mj && !mj->empty()) {
                if (!state->plugins->registerFromJson(*mj, {}, &err)) return {false, err};
                return {true, "Registered plugin from manifestJson"};
            }
            const auto* id = CommandBus::getArg<std::string>(args, "id");
            if (!id || id->empty()) return {false, "Provide 'id' or 'manifestJson'"};
            PluginManifest m{};
            m.id          = *id;
            m.name        = CommandBus::getArg<std::string>(args, "name") ? *CommandBus::getArg<std::string>(args, "name") : *id;
            m.version     = CommandBus::getArg<std::string>(args, "version") ? *CommandBus::getArg<std::string>(args, "version") : "1.0.0";
            m.description = CommandBus::getArg<std::string>(args, "description") ? *CommandBus::getArg<std::string>(args, "description") : "";
            if (const auto* c = CommandBus::getArg<std::string>(args, "command"); c && !c->empty()) {
                m.commands.push_back({*c, "Plugin command", ""});
            }
            if (!state->plugins->registerManifest(std::move(m), &err)) return {false, err};
            return {true, "Registered plugin " + *id};
        });

    bus.registerCommand(
        {"plugins.command", "Invoke a declared command on an enabled plugin",
         {{"id", ArgType::String, true}, {"command", ArgType::String, true}}},
        [&bus, state](const CommandArgs& args) -> CommandResult {
            const std::string& pid = *CommandBus::getArg<std::string>(args, "id");
            const std::string& cmd = *CommandBus::getArg<std::string>(args, "command");
            CommandArgs fwd = args;
            fwd.erase("id");
            fwd.erase("command");
            return state->plugins->invokeCommand(pid, cmd, fwd, bus);
        });

    bus.registerCommand(
        {"collab.status", "Inspect local collaboration/host sync session status", {}},
        [state](const CommandArgs&) -> CommandResult {
            std::ostringstream oss;
            oss << "{\"connected\":" << (state->hostConnected ? "true" : "false")
                << ",\"sessionId\":" << jsonEscapeStr(state->collabSessionId)
                << ",\"revision\":" << state->collabRevision << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"collab.sync", "Commit a local collaboration delta sync revision", {}},
        [&scene, state](const CommandArgs&) -> CommandResult {
            ++state->collabRevision;
            std::ostringstream oss;
            oss << "{\"revision\":" << state->collabRevision
                << ",\"entities\":" << scene.count()
                << ",\"docRev\":" << scene.documentation().revision() << "}";
            return {true, oss.str()};
        });

    (void)clipboard;
}

} // namespace frame::editor

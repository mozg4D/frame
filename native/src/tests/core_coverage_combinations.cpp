#include "core_coverage_combinations.hpp"

#include "core/job_system.hpp"
#include "core/protocol_json.hpp"
#include "core/math.hpp"
#include "core/slot_map.hpp"
#include "editor/command_bus.hpp"
#include "editor/frame_ai_bridge.hpp"
#include "editor/scene_creation.hpp"
#include "geometry/primitives.hpp"
#include "io/hash_codec.hpp"
#include "scene/scene_store.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace {
using namespace frame;
unsigned lastCoverageAssertions = 0;

struct CoverageChecks {
    int failures = 0;
    unsigned checks = 0;
    bool expect(bool condition, const std::string& label) {
        ++checks;
        if (!condition) {
            ++failures;
            std::fprintf(stderr, "[FAIL coverage] %s\n", label.c_str());
        }
        return condition;
    }
};

bool finiteEqual(f64 a, f64 b, f64 tolerance = 1e-10) {
    return std::isfinite(a) && std::isfinite(b) &&
        std::abs(a - b) <= tolerance * std::max({1.0, std::abs(a), std::abs(b)});
}

bool matrixEqual(const Mat4d& a, const Mat4d& b, f64 tolerance = 1e-10) {
    for (size_t i = 0; i < 16; ++i) if (!finiteEqual(a.m[i], b.m[i], tolerance)) return false;
    return true;
}

editor::CommandArg validArg(editor::ArgType type, EntityId entity) {
    using editor::ArgType;
    switch (type) {
    case ArgType::Any: return std::string("{}");
    case ArgType::Bool: return true;
    case ArgType::Int: return i64{1};
    case ArgType::Double: return f64{1};
    case ArgType::UInt32: return u32{1};
    case ArgType::String: return std::string("coverage");
    case ArgType::Vec3d: return Vec3d{1, 2, 3};
    case ArgType::Mat4d: return Mat4d::identity();
    case ArgType::EntityId: return entity;
    case ArgType::EntityList: return std::vector<EntityId>{entity};
    case ArgType::TransformDelta: return TransformDeltaEntry{};
    case ArgType::Material: return MaterialRecord{};
    }
    return std::monostate{};
}

void commandSchemaCoverage(CoverageChecks& c, JobSystem& jobs) {
    std::printf("[Coverage] Every registered command: required/type/nonfinite/range rejection before mutation\n");
    SceneStore scene;
    SceneClipboard clipboard;
    std::vector<CanonicalMesh> meshes{primitives::makeCube(1, 2, 3)};
    EntityCreateDesc desc{};
    desc.name = "Schema witness";
    desc.guid = Guid128::fromSeed(0xc0fe);
    desc.meshIndex = 0;
    desc.localSphere = meshes[0].sphere;
    const EntityId witness = scene.createEntity(desc);
    scene.selectSingle(witness);
    scene.documentation().setText("Preserve this document", false);
    scene.evaluateHierarchy(jobs);
    editor::CommandBus bus;
    editor::registerCoreSceneCommands(bus, scene, &clipboard, &meshes);

    std::vector<u8> baseline;
    if (!c.expect(hash::exportSceneToHash(scene, meshes, baseline, 1000, false), "schema fixture serializes")) return;
    const u32 undoBefore = scene.undoDepth(), redoBefore = scene.redoDepth();
    const auto selectedBefore = scene.selectedEntities();
    const auto schemas = bus.schemas();
    c.expect(!schemas.empty(), "registered schema inventory is nonempty");
    std::set<std::string> commandNames;
    unsigned required = 0, typed = 0, finite = 0, unsignedRanges = 0;
    auto reject = [&](const std::string& name, const editor::CommandArgs& args, const std::string& why) {
        std::string error;
        const bool valid = bus.validate(name, args, error);
        if (!c.expect(!valid && !error.empty(), name + ": rejects " + why)) return;
        // Only invoke a known-invalid call. A broken validator must not dispatch a destructive command.
        c.expect(!bus.dispatch(name, args).ok, name + ": dispatch rejects " + why);
        std::vector<u8> after;
        c.expect(hash::exportSceneToHash(scene, meshes, after, 1000, false) && after == baseline &&
                     scene.undoDepth() == undoBefore && scene.redoDepth() == redoBefore &&
                     scene.selectedEntities() == selectedBefore && meshes.size() == 1,
                 name + ": rejected " + why + " preserves authoring, geometry, selection and history");
    };
    for (const auto* schema : schemas) {
        c.expect(commandNames.insert(schema->name).second, "unique command " + schema->name);
        std::set<std::string> params;
        editor::CommandArgs base;
        for (const auto& p : schema->params) {
            c.expect(params.insert(p.name).second, schema->name + ": unique parameter " + p.name);
            base[p.name] = validArg(p.type, witness);
        }
        auto extra = base;
        extra["__coverage_undeclared"] = true;
        reject(schema->name, extra, "undeclared field");
        for (const auto& p : schema->params) {
            if (p.required) {
                auto missing = base;
                missing.erase(p.name);
                reject(schema->name, missing, "missing required " + p.name);
                ++required;
            }
            if (p.type != editor::ArgType::Any) {
                auto wrong = base;
                wrong[p.name] = std::monostate{};
                reject(schema->name, wrong, "wrong type for " + p.name);
                ++typed;
            }
            if (p.type == editor::ArgType::Double || p.type == editor::ArgType::Any) {
                for (f64 bad : {std::numeric_limits<f64>::quiet_NaN(),
                                std::numeric_limits<f64>::infinity(), -std::numeric_limits<f64>::infinity()}) {
                    auto invalid = base;
                    invalid[p.name] = bad;
                    reject(schema->name, invalid, "nonfinite scalar " + p.name);
                    ++finite;
                }
            }
            if (p.type == editor::ArgType::Vec3d) {
                for (int axis = 0; axis < 3; ++axis) {
                    Vec3d v{1, 2, 3};
                    if (axis == 0) v.x = std::numeric_limits<f64>::quiet_NaN();
                    if (axis == 1) v.y = std::numeric_limits<f64>::infinity();
                    if (axis == 2) v.z = -std::numeric_limits<f64>::infinity();
                    auto invalid = base;
                    invalid[p.name] = v;
                    reject(schema->name, invalid, "nonfinite vector " + p.name + "/" + std::to_string(axis));
                    ++finite;
                }
            }
            if (p.type == editor::ArgType::Mat4d) {
                for (int element = 0; element < 16; ++element) {
                    Mat4d m = Mat4d::identity();
                    m.m[element] = std::numeric_limits<f64>::infinity();
                    auto invalid = base;
                    invalid[p.name] = m;
                    reject(schema->name, invalid, "nonfinite matrix " + p.name + "/" + std::to_string(element));
                    ++finite;
                }
            }
            if (p.type == editor::ArgType::UInt32) {
                for (i64 bad : {i64{-1}, i64{4294967296LL}, std::numeric_limits<i64>::max()}) {
                    auto invalid = base;
                    invalid[p.name] = bad;
                    reject(schema->name, invalid, "out-of-range uint32 " + p.name + "=" + std::to_string(bad));
                    ++unsignedRanges;
                }
            }
        }
    }
    reject("__coverage_unknown_command", {}, "unknown command");
    c.expect(bus.log().size() <= 256, "command rejection log stays bounded");
    for (size_t i = 1; i < bus.log().size(); ++i)
        c.expect(bus.log()[i].seq > bus.log()[i - 1].seq, "bounded log retains strictly increasing sequence IDs");
    bus.clearLog();
    c.expect(bus.log().empty(), "command log clear works after capacity rollover");

    // Independent handler witness proves rejection occurs before dispatch, including compound arguments.
    unsigned handled = 0;
    editor::CommandBus probe;
    probe.registerCommand({"coverage.compound", "test witness", {{"delta", editor::ArgType::TransformDelta, true}}},
        [&](const editor::CommandArgs&) { ++handled; return editor::CommandResult{true, "called"}; });
    for (int field = 0; field < 4; ++field) {
        TransformDeltaEntry delta;
        delta.items.push_back({witness});
        delta.items[0].affectsPivot = true;
        SceneFrame* matrices[] = {&delta.items[0].beforeLocal, &delta.items[0].afterLocal,
                            &delta.items[0].beforePivot, &delta.items[0].afterPivot};
        *matrices[field] = Mat4d::translation({std::numeric_limits<f64>::quiet_NaN(), 0., 0.});
        c.expect(!probe.dispatch("coverage.compound", {{"delta", delta}}).ok && handled == 0,
                 "compound transform rejects nonfinite matrix before invoking handler " + std::to_string(field));
    }
    probe.registerCommand({"coverage.material", "finite material witness", {{"material", editor::ArgType::Material, true}}},
        [&](const editor::CommandArgs&) { ++handled; return editor::CommandResult{true, "called"}; });
    const unsigned beforeMaterial = handled;
    for (auto field : {&MaterialRecord::h, &MaterialRecord::s, &MaterialRecord::l, &MaterialRecord::emm,
                       &MaterialRecord::rough, &MaterialRecord::metal, &MaterialRecord::opac, &MaterialRecord::bump,
                       &MaterialRecord::alphaCutoff, &MaterialRecord::aoStrength, &MaterialRecord::heightBump,
                       &MaterialRecord::normalY, &MaterialRecord::ior, &MaterialRecord::sss, &MaterialRecord::sssRadius}) {
        MaterialRecord badMaterial; badMaterial.*field = std::numeric_limits<f64>::quiet_NaN();
        c.expect(!probe.dispatch("coverage.material", {{"material", badMaterial}}).ok && handled == beforeMaterial,
                 "material rejects each nonfinite parameter before invoking handler");
    }
    probe.registerCommand({"coverage.numeric", "accepted numeric alternatives reach canonical typed handler",
        {{"integer", editor::ArgType::Int, true}, {"number", editor::ArgType::Double, true}, {"unsigned", editor::ArgType::UInt32, true}}},
        [](const editor::CommandArgs& args) {
            const auto* i = editor::CommandBus::getArg<i64>(args, "integer");
            const auto* d = editor::CommandBus::getArg<f64>(args, "number");
            const auto* u = editor::CommandBus::getArg<u32>(args, "unsigned");
            return editor::CommandResult{i && d && u && *i == 42 && *d == 42 && *u == 42, "canonical numeric arguments"};
        });
    for (const editor::CommandArg integerArg : {editor::CommandArg{i64{42}}, editor::CommandArg{u32{42}}})
    for (const editor::CommandArg doubleArg : {editor::CommandArg{f64{42}}, editor::CommandArg{i64{42}}, editor::CommandArg{u32{42}}})
    for (const editor::CommandArg unsignedArg : {editor::CommandArg{u32{42}}, editor::CommandArg{i64{42}}})
        c.expect(probe.dispatch("coverage.numeric", {{"integer", integerArg}, {"number", doubleArg}, {"unsigned", unsignedArg}}).ok,
                 "all 12 accepted numeric-type combinations reach a correctly typed handler");
    std::printf("[Coverage] Schemas=%zu required=%u typed=%u nonfinite=%u unsigned-boundaries=%u\n",
                schemas.size(), required, typed, finite, unsignedRanges);
}

void retainedParameterHandlerCoverage(CoverageChecks& c) {
    std::printf("[Coverage] Registered parameter callbacks: crease boundaries, repeated edits, and history\n");
    SceneStore scene;
    SceneClipboard clipboard;
    std::vector<CanonicalMesh> meshes{primitives::makeCube(1, 2, 3)};
    EntityCreateDesc desc{};
    desc.name = "Retained parameter callback";
    desc.meshIndex = 0;
    desc.localSphere = meshes[0].sphere;
    const EntityId id = scene.createEntity(desc);
    editor::CommandBus bus;
    editor::registerCoreSceneCommands(bus, scene, &clipboard, &meshes);
    const auto originalIndices = meshes[0].indices.size();
    const auto bounds = meshes[0].bounds;
    // These callbacks execute after command registration has returned. Their
    // captured mesh-vector pointer must retain its value for the scene lifetime.
    for (const f64 angle : {-10.0, 0.0, 44.0, 61.25, 180.0, 200.0}) {
        const f64 before = meshes[0].creaseAngleDeg;
        const u32 depth = scene.undoDepth();
        editor::CommandArgs args;
        args["id"] = id;
        args["params"] = std::string("{\"crease angle\":") + std::to_string(angle) + "}";
        const auto result = bus.dispatch("scene.update", args);
        const bool valid = angle >= 0.0 && angle <= 180.0;
        const f64 expected = valid ? angle : before;
        if (!c.expect(valid ? result.ok : (!result.ok && result.code && std::strcmp(result.code, "INVALID_ARGUMENT") == 0),
                      "retained parameter callback follows declared crease range " + std::to_string(angle))) continue;
        c.expect(meshes[0].creaseAngleDeg == expected, "crease parameter is exact or retained upon refusal");
        c.expect(meshes[0].indices.size() == originalIndices, "crease changes do not add or delete triangles");
        c.expect(meshes[0].bounds.min.x == bounds.min.x && meshes[0].bounds.max.x == bounds.max.x &&
                     meshes[0].bounds.min.y == bounds.min.y && meshes[0].bounds.max.y == bounds.max.y &&
                     meshes[0].bounds.min.z == bounds.min.z && meshes[0].bounds.max.z == bounds.max.z,
                 "crease changes preserve the geometric bounds");
        if (expected == before) {
            c.expect(scene.undoDepth() == depth, "an unchanged effective crease creates no history entry");
        } else {
            c.expect(scene.undoDepth() == depth + 1, "parameter edit creates one chronological history entry");
            c.expect(scene.undo() && meshes[0].creaseAngleDeg == before, "parameter Undo restores the previous crease");
            c.expect(scene.redo() && meshes[0].creaseAngleDeg == expected, "parameter Redo restores the requested crease");
        }
        c.expect(meshes[0].normals.size() == meshes[0].positions.size(), "crease normals cover the actual shading vertices");
        for (const auto& n : meshes[0].normals) c.expect(std::isfinite(n.x) && std::isfinite(n.y) && std::isfinite(n.z), "crease history leaves finite normals");
    }

    // The API must be able to consume its own parameter object unchanged.
    for (const char* type : {"cube", "square", "polyhedron", "cloner", "render"}) {
        const auto depth = scene.undoDepth();
        const auto request = std::string(R"({"op":"call","tool":"api.batch","args":{"commands":[)"
            R"({"name":"scene.create","as":"made","args":{"inputs":[],"type":")") + type +
            R"("}},{"name":"scene.update","args":{"id":{"$ref":"made.hash"},"params":{"$ref":"made.params"}}}]}})";
        const auto reply = editor::executeFrameAiJson(request, bus, scene);
        c.expect(reply.find(R"("ok":true,"completed":2)") != std::string::npos && scene.undoDepth() == depth + 1,
                 std::string("F27 replaying created parameters is a no-op for ") + type);
    }
}

void booleanInputCoverage(CoverageChecks& c) {
    for (const bool one : {false, true}) {
        SceneStore scene;
        editor::CommandBus bus;
        std::vector<CanonicalMesh> meshes{primitives::makeCube(1, 1, 1)};
        scene.setCanonicalMeshesRef(&meshes);
        editor::registerCoreSceneCommands(bus, scene, nullptr, &meshes);
        EntityCreateDesc d{};
        d.kind = EntityKind::Mesh;
        d.meshIndex = 0;
        d.localSphere = meshes[0].sphere;
        d.local = Mat4d::translation({0.25, 0., 0.});
        const auto source = scene.createEntity(d);
        const auto selected = scene.createEntity(d);
        scene.selectSingle(selected);
        const auto depth = scene.undoDepth();
        c.expect(!editor::createBoolean(scene).ok && scene.undoDepth() == depth && scene.count() == 2 &&
                 scene.selectedEntity() == selected, "Boolean menu still requires two operands");
        const auto before = scene.orderedGuids();
        std::vector<EntityId> inputs;
        if (one) inputs.push_back(source);
        const auto made = bus.dispatch("scene.create", {{"type", std::string("boolean")}, {"inputs", inputs}});
        if (!c.expect(made.ok && scene.isAlive(made.affectedEntity), "Boolean accepts an explicit incomplete input list")) continue;
        const auto guid = scene.guids()[scene.toDense(made.affectedEntity)];
        auto checkOwner = [&] {
            const auto id = scene.findByGuid(guid);
            return scene.isAlive(id) && scene.selectedEntity() == id && scene.selectedCount() == 1 &&
                scene.childrenOf(id) == inputs && !scene.parentOf(selected).isValid() &&
                scene.localFrames()[scene.toDense(id)].metres().m[12] == 0. &&
                scene.computeLiveWorldTransform(scene.toDense(source)).m[12] == 0.25 &&
                scene.meshIndices()[scene.toDense(id)] == kInvalidU32 && !scene.entityError(id);
        };
        c.expect(checkOwner() && scene.undoDepth() == depth + 1, "Boolean keeps explicit children and original placement");
        c.expect(scene.undo() && scene.orderedGuids() == before && !scene.parentOf(source).isValid() &&
                 scene.selectedEntity() == selected && scene.undoDepth() == depth,
                 "Incomplete Boolean Undo restores the original hierarchy and selection");
        c.expect(scene.redo() && checkOwner(), "Incomplete Boolean Redo restores the owner and its selection");
    }
}

void jsonBoundaryCoverage(CoverageChecks& c) {
    std::printf("[Coverage] JSON grammar, Unicode, numeric coercion and recovery\n");
    SceneStore scene;
    editor::CommandBus bus;
    unsigned called = 0;
    std::string text;
    i64 integer = 0;
    u32 unsignedValue = 0;
    f64 number = 0;
    bus.registerCommand({"coverage.text", "JSON text probe", {{"value", editor::ArgType::String, true}}},
        [&](const editor::CommandArgs& args) {
            ++called; text = *editor::CommandBus::getArg<std::string>(args, "value");
            return editor::CommandResult{true, text};
        });
    bus.registerCommand({"coverage.number", "JSON number probe", {{"value", editor::ArgType::Double, true}}},
        [&](const editor::CommandArgs& args) {
            ++called; number = *editor::CommandBus::getArg<f64>(args, "value");
            return editor::CommandResult{true, "number"};
        });
    bus.registerCommand({"coverage.int", "JSON integer probe", {{"value", editor::ArgType::Int, true}}},
        [&](const editor::CommandArgs& args) {
            ++called; integer = *editor::CommandBus::getArg<i64>(args, "value");
            return editor::CommandResult{true, "integer"};
        });
    bus.registerCommand({"coverage.uint", "JSON uint32 probe", {{"value", editor::ArgType::UInt32, true}}},
        [&](const editor::CommandArgs& args) {
            ++called; unsignedValue = *editor::CommandBus::getArg<u32>(args, "value");
            return editor::CommandResult{true, "unsigned"};
        });
    bus.registerCommand({"coverage.id", "JSON entity handle probe", {{"value", editor::ArgType::EntityId, true}}},
        [&](const editor::CommandArgs&) { ++called; return editor::CommandResult{true, "entity"}; });
    const auto request = [](const std::string& tool, const std::string& literal) {
        return "{\"op\":\"call\",\"tool\":\"coverage." + tool + "\",\"args\":{\"value\":" + literal + "}}";
    };
    const auto rejected = [&](const std::string& source, const std::string& label) {
        const unsigned before = called;
        const auto result = editor::executeFrameAiJson(source, bus, scene);
        c.expect(result.starts_with("{\"ok\":false"), "JSON rejects " + label);
        c.expect(called == before && scene.count() == 0 && scene.undoDepth() == 0,
                 "JSON rejection never invokes handler: " + label);
        const auto recovery = editor::executeFrameAiJson(request("number", "1.25e+2"), bus, scene);
        c.expect(recovery.starts_with("{\"ok\":true") && number == 125,
                 "valid request succeeds after " + label);
    };
    for (const auto& invalid : std::vector<std::string>{"", "{", "[]", "null", "{}x", "{\"op\":\"call\",}",
             "{\"op\":\"listTools\"}\n{}", "{\"op\":\"listTools\",\"x\":[1,]}",
             "{\"op\":\"listTools\"}\v"}) rejected(invalid, "malformed root " + invalid);
    for (const std::string literal : {"01", "-01", "1.", "-.1", "1e", "1e+", "1e-", "+1", "NaN", "Infinity", "1e9999"})
        rejected(request("number", literal), "number token " + literal);
    for (const std::string literal : {R"("\q")", R"("\u12")", R"("\uZZZZ")", R"("\uD800")", R"("\uDC00")",
                                      R"("\uD800x")", R"("\uD800\u0041")", R"("\uDC00\uD800")"})
        rejected(request("text", literal), "string token " + literal);
    for (const char control : {'\n', '\t', '\r', '\0', '\x1f'}) {
        const auto literal = std::string("\"before") + control + "after\"";
        rejected(request("text", literal), "unescaped control " + std::to_string(static_cast<unsigned char>(control)));
    }
    for (const auto& bytes : std::vector<std::string>{"\x80", "\xc0\xaf", "\xe0\x80\x80", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xf0\x9f"}) {
        rejected(request("text", "\"" + bytes + "\""), "invalid UTF-8 byte sequence");
    }
    for (const std::string literal : {"-1", "4294967296", "1.25", "1e30"})
        rejected(request("uint", literal), "uint32 coercion " + literal);
    for (const std::string literal : {"0.5", "1e30", "9223372036854775808", "-9223372036854777856"})
        rejected(request("int", literal), "int64 coercion " + literal);
    for (const std::string literal : {"-1", "4294967296", "1.5", "1e30"})
        rejected(request("id", literal), "entity handle coercion " + literal);
    const std::string deep = std::string(16384, '[') + R"({"x":1})" + std::string(16384, ']');
    const auto nested = R"({"op":"listTools","nested":)" + deep + "}";
    c.expect(editor::executeFrameAiJson(nested, bus, scene).starts_with("{\"ok\":true"),
             "nested request consumes no recursive call frames");
    rejected(nested.substr(0, nested.size() - 2), "truncated nested request");
    hash::FrameValue tree, roundtrip;
    std::vector<u8> bytes;
    std::string deepText;
    c.expect(protocol::JsonParser(deep).parse(tree) && hash::encodeFrameValue(hash::FrameValue(tree), bytes) &&
             hash::decodeFrameValue(bytes, roundtrip) && protocol::appendJson(roundtrip, deepText) && deepText == deep,
             "deep values copy, encode and decode exactly");
    for (const auto& [literal, expected] : std::vector<std::pair<std::string, std::string>>{
            {R"("\u041f\u0440\u0438\u0432\u0435\u0442")", "\xd0\x9f\xd1\x80\xd0\xb8\xd0\xb2\xd0\xb5\xd1\x82"},
            {R"("\uD83D\uDE80")", "\xf0\x9f\x9a\x80"},
            {R"("\u0000x")", std::string("\0x", 2)},
            {R"("\b\f\n\r\t\/\\\"")", "\b\f\n\r\t/\\\""},
            {"\"\xd0\xa2\xd0\xb5\xd1\x81\xd1\x82 \xf0\x9f\x9a\x80\"", "\xd0\xa2\xd0\xb5\xd1\x81\xd1\x82 \xf0\x9f\x9a\x80"}}) {
        const auto result = editor::executeFrameAiJson(request("text", literal), bus, scene);
        c.expect(result.starts_with("{\"ok\":true") && text == expected, "JSON decodes exact Unicode and escaped bytes: " + literal);
    }
    for (const std::string literal : {"0", "4294967295"}) {
        const auto response = editor::executeFrameAiJson(request("uint", literal), bus, scene);
        c.expect(response.starts_with("{\"ok\":true") && unsignedValue == (literal == "0" ? 0u : 0xffffffffu),
                 "JSON accepts uint32 boundary " + literal);
    }
    c.expect(editor::executeFrameAiJson(request("int", "-9223372036854775808"), bus, scene).starts_with("{\"ok\":true") &&
                 integer == std::numeric_limits<i64>::min(), "JSON accepts representable int64 lower boundary");
}

struct AuthoredState {
    std::vector<EntitySnapshot> entities;
    std::vector<MaterialRecord> materials;
};

AuthoredState captureAuthored(const SceneStore& scene) {
    AuthoredState state;
    for (EntityId id : scene.entityIds()) state.entities.push_back(scene.snapshotEntity(id));
    std::sort(state.entities.begin(), state.entities.end(), [](const auto& a, const auto& b) { return a.guid.toHex() < b.guid.toHex(); });
    state.materials = scene.materials();
    return state;
}

bool authoredEqual(const AuthoredState& a, const AuthoredState& b, std::string* reason = nullptr) {
    auto fail = [&](const std::string& why) { if (reason) *reason = why; return false; };
    if (a.entities.size() != b.entities.size()) return fail("entity count");
    if (a.materials.size() != b.materials.size()) return fail("material count");
    for (size_t i = 0; i < a.entities.size(); ++i) {
        const auto& x = a.entities[i]; const auto& y = b.entities[i];
        if (x.guid != y.guid || x.parentGuid != y.parentGuid || x.name != y.name || x.kind != y.kind)
            return fail("entity identity/hierarchy/name/kind " + x.name);
        if (x.local != y.local || x.pivot != y.pivot) return fail("affine/pivot " + x.name);
        if ((x.flags & (kEntityVisible | kEntityEnabled)) != (y.flags & (kEntityVisible | kEntityEnabled)))
            return fail("visible/enabled " + x.name);
        if (x.materialId != y.materialId) return fail("material assignment " + x.name);
    }
    for (size_t i = 0; i < a.materials.size(); ++i) {
        const auto& x = a.materials[i]; const auto& y = b.materials[i];
        if (x.uid != y.uid || x.name != y.name || x.mapAssets != y.mapAssets || x.mapGuids != y.mapGuids)
            return fail("material identity/maps");
        const auto xp = x.toParamsArray(), yp = y.toParamsArray();
        for (size_t k = 0; k < xp.size(); ++k) if (!finiteEqual(xp[k], yp[k])) return fail("material parameters");
    }
    return true;
}

void affineHistoryCombinations(CoverageChecks& c, JobSystem& jobs) {
    std::printf("[Coverage] 24 affine/history/HASH combinations; seed 0x5EED4123\n");
    std::mt19937 rng(0x5eed4123u);
    auto randomUnit = [&] { return static_cast<f64>(rng()) / static_cast<f64>(rng.max()); };
    for (int reflected = 0; reflected < 2; ++reflected) for (f64 shear : {0.0, -0.75, 1.25})
    for (f64 offset : {0.01, 10000.0}) for (bool compressed : {false, true}) {
        const std::string label = "affine/reflection=" + std::to_string(reflected) + "/shear=" +
            std::to_string(shear) + "/offset=" + std::to_string(offset) + "/zip=" + std::to_string(compressed);
        SceneStore scene;
        std::vector<CanonicalMesh> meshes{primitives::makeCube(1, 2, 3)};
        MaterialRecord original;
        original.uid = Guid128::fromSeed(0xaff001); original.name = "Default";
        const u32 originalMat = scene.addMaterial(original);
        auto makeFrame = [&](f64 scale) {
            Mat4d sh = Mat4d::identity(); sh.m[4] = shear; sh.m[9] = -shear * 0.3;
            return Mat4d::mulAffine(Mat4d::trs({offset + randomUnit(), -offset * 0.5, 3 + randomUnit()},
                {randomUnit(), -randomUnit(), randomUnit()},
                {(reflected ? -1 : 1) * scale, scale * 0.3, scale * 1.7}), sh);
        };
        auto add = [&](std::string name, EntityKind kind, EntityId parent, f64 scale, u64 seed) {
            EntityCreateDesc d;
            d.name = std::move(name); d.kind = kind; d.parent = parent; d.local = makeFrame(scale);
            d.guid = Guid128::fromSeed(seed); d.pivot = Mat4d::translation({0.125, -0.25, 0.5});
            if (kind == EntityKind::Mesh) { d.meshIndex = 0; d.localSphere = meshes[0].sphere; d.materialId = originalMat; }
            return scene.createEntity(d);
        };
        const auto parentA = add("Parent A", EntityKind::Group, {}, 2.0, 1);
        const auto parentB = add("Parent B", EntityKind::Group, {}, 0.5, 2);
        const auto child = add("Child", EntityKind::Mesh, parentA, 1.0, 3);
        const auto grandchild = add("Grandchild", EntityKind::Mesh, child, 0.75, 4);
        scene.evaluateHierarchy(jobs);
        const Mat4d childWorld = scene.worldTransforms()[scene.toDense(child)];
        const Mat4d grandchildWorld = scene.worldTransforms()[scene.toDense(grandchild)];
        const auto childGuid = scene.guids()[scene.toDense(child)];
        scene.clearHistory();
        std::vector<AuthoredState> states{captureAuthored(scene)};
        auto remember = [&](bool ok, const std::string& operation) {
            if (!c.expect(ok, label + ": " + operation)) return false;
            scene.evaluateHierarchy(jobs);
            states.push_back(captureAuthored(scene));
            return true;
        };
        if (!remember(scene.setNameWithUndo(child, "Renamed child"), "rename")) continue;
        if (!remember(scene.setVisibleWithUndo(grandchild, false), "hide descendant")) continue;
        if (!remember(scene.setEnabledWithUndo(child, false), "disable child")) continue;
        if (!remember(scene.reparentEntity(child, parentB, true, true), "reparent")) continue;
        c.expect(matrixEqual(scene.worldTransforms()[scene.toDense(child)], childWorld, 1e-8), label + ": reparent preserves full child world affine");
        c.expect(matrixEqual(scene.worldTransforms()[scene.toDense(grandchild)], grandchildWorld, 1e-8), label + ": reparent preserves descendant affine");
        const u32 depthBeforeCycle = scene.undoDepth();
        const auto beforeCycle = captureAuthored(scene);
        c.expect(!scene.reparentEntity(parentB, grandchild, true, true) && scene.undoDepth() == depthBeforeCycle &&
                     authoredEqual(beforeCycle, captureAuthored(scene)), label + ": cycle rejection preserves all authoring/history");
        MaterialRecord paint;
        paint.uid = Guid128::fromSeed(0xaff002); paint.name = "Copper"; paint.h = 24; paint.metal = 89; paint.rough = 18;
        const u32 paintIndex = scene.addMaterialWithUndo(paint);
        if (!remember(paintIndex < scene.materials().size(), "create material")) continue;
        const std::array<EntityId, 2> targets{child, grandchild};
        if (!remember(scene.setEntityMaterialWithUndo(targets, paintIndex), "assign material to hierarchy")) continue;
        const std::array<EntityId, 1> source{child};
        const auto duplicates = scene.duplicateEntities(source, true);
        if (!remember(duplicates.size() == 1, "duplicate subtree")) continue;
        const auto copy = duplicates[0];
        c.expect(scene.childrenOf(copy).size() == 1 && scene.guids()[scene.toDense(copy)] != childGuid,
                 label + ": duplicate retains child hierarchy and fresh identity");
        c.expect(matrixEqual(scene.worldTransforms()[scene.toDense(copy)], childWorld, 1e-8), label + ": duplicate retains full world affine");
        const std::array<EntityId, 1> toDelete{copy};
        if (!remember(scene.deleteEntitiesWithUndo(toDelete, true), "delete duplicate subtree")) continue;
        c.expect(scene.undoDepth() == states.size() - 1, label + ": one chronological history entry per operation");
        for (size_t i = states.size() - 1; i > 0; --i) {
            if (!c.expect(scene.undo(), label + ": undo step " + std::to_string(i))) break;
            scene.evaluateHierarchy(jobs);
            std::string reason;
            const bool same = authoredEqual(states[i - 1], captureAuthored(scene), &reason);
            c.expect(same, label + ": undo restores entire authored state step " + std::to_string(i) + " " + reason);
        }
        for (size_t i = 1; i < states.size(); ++i) {
            if (!c.expect(scene.redo(), label + ": redo step " + std::to_string(i))) break;
            scene.evaluateHierarchy(jobs);
            std::string reason;
            const bool same = authoredEqual(states[i], captureAuthored(scene), &reason);
            c.expect(same, label + ": redo restores entire authored state step " + std::to_string(i) + " " + reason);
        }
        const EntityId restoredChild = scene.findByGuid(childGuid);
        if (!c.expect(restoredChild.isValid(), label + ": history retains original child identity")) continue;
        const u32 noOpDepth = scene.undoDepth();
        c.expect(!scene.setNameWithUndo(restoredChild, "Renamed child") && scene.undoDepth() == noOpDepth,
                 label + ": no-op rename creates no history");
        std::vector<u8> bytes; hash::HashDocument document;
        if (!c.expect(hash::exportSceneToHash(scene, meshes, bytes, 1000, compressed) && hash::decodeHashBytes(bytes, document),
                      label + ": mixed scene encodes/decodes HASH")) continue;
        SceneStore loaded; std::vector<CanonicalMesh> loadedMeshes; hash::HashImportResult result;
        if (!c.expect(hash::importHashToScene(document, loaded, loadedMeshes, jobs, result), label + ": HASH reopens")) continue;
        const auto loadedChild = loaded.findByGuid(childGuid);
        if (c.expect(loadedChild.isValid(), label + ": HASH retains stable child identity")) {
            const auto src = scene.snapshotEntity(restoredChild), dst = loaded.snapshotEntity(loadedChild);
            c.expect(src.parentGuid == dst.parentGuid && src.name == dst.name && src.local.packedMm() == dst.local.packedMm() &&
                         src.pivot.packedMm() == dst.pivot.packedMm(), label + ": HASH preserves parent/name/shear/reflection/pivot");
            c.expect(dst.materialId < loaded.materials().size() && loaded.materials()[dst.materialId].uid == paint.uid,
                     label + ": HASH preserves assigned material identity");
            const auto meshId = loaded.meshIndices()[loaded.toDense(loadedChild)];
            if (c.expect(meshId < loadedMeshes.size(), label + ": HASH retains geometry")) {
                const auto& out = loadedMeshes[meshId];
                bool triCornersExact = (out.indices.size() == meshes[0].indices.size() &&
                                        out.positions.size() == meshes[0].positions.size());
                if (triCornersExact) {
                    for (size_t ci = 0; ci < out.indices.size(); ++ci) {
                        const u32 oi = out.indices[ci], si = meshes[0].indices[ci];
                        if (oi >= out.positions.size() || si >= meshes[0].positions.size() ||
                            std::memcmp(&out.positions[oi], &meshes[0].positions[si], sizeof(Vec3f)) != 0) {
                            triCornersExact = false;
                            break;
                        }
                    }
                }
                c.expect(triCornersExact,
                    label + ": HASH preserves canonical Float32 positions and triangle order");
            }
        }
        c.expect(loaded.undoDepth() == 0 && loaded.redoDepth() == 0, label + ": HASH does not serialize history");
        c.expect(scene.undo(), label + ": prepare redo branch");
        if (c.expect(scene.setNameWithUndo(scene.findByGuid(childGuid), "New branch"), label + ": divergent edit"))
            c.expect(scene.redoDepth() == 0 && !scene.redo(), label + ": new authoring invalidates redo branch");
    }
}

bool frameValueEqual(const hash::FrameValue& a, const hash::FrameValue& b) {
    if (a.kind != b.kind) return false;
    using Kind = hash::FrameValue::Kind;
    switch (a.kind) {
    case Kind::Null: case Kind::Undefined: return true;
    case Kind::Bool: return a.boolVal == b.boolVal;
    case Kind::Int: return a.intVal == b.intVal;
    case Kind::Double: return std::memcmp(&a.dblVal, &b.dblVal, sizeof(f64)) == 0;
    case Kind::String: return a.strVal == b.strVal;
    case Kind::TypedBytes: return a.typedVal.arrayKind == b.typedVal.arrayKind && a.typedVal.bytes == b.typedVal.bytes;
    case Kind::Array:
        if (a.arrayVal.size() != b.arrayVal.size()) return false;
        for (size_t i = 0; i < a.arrayVal.size(); ++i) if (!frameValueEqual(a.arrayVal[i], b.arrayVal[i])) return false;
        return true;
    case Kind::Object:
        if (a.objectVal.size() != b.objectVal.size()) return false;
        for (size_t i = 0; i < a.objectVal.size(); ++i)
            if (a.objectVal[i].first != b.objectVal[i].first || !frameValueEqual(a.objectVal[i].second, b.objectVal[i].second)) return false;
        return true;
    }
    return false;
}

void binaryAndStructureCoverage(CoverageChecks& c) {
    std::printf("[Coverage] Binary FrameValue/prediction boundaries and seeded handle-pool model\n");
    using Value = hash::FrameValue;
    std::vector<Value> atoms{Value{}};
    Value undefined; undefined.kind = Value::Kind::Undefined; atoms.push_back(undefined);
    for (bool b : {false, true}) { Value v; v.kind = Value::Kind::Bool; v.boolVal = b; atoms.push_back(v); }
    for (i64 n : {i64{0}, i64{127}, i64{128}, i64{-1}, i64{-128}, i64{-129}, i64{9007199254740991LL}, i64{-9007199254740991LL}}) {
        Value v; v.kind = Value::Kind::Int; v.intVal = n; atoms.push_back(v);
    }
    for (f64 n : {0.0, -0.0, 1.25, -2.75, std::numeric_limits<f64>::denorm_min(), std::numeric_limits<f64>::max()}) {
        Value v; v.kind = Value::Kind::Double; v.dblVal = n; atoms.push_back(v);
    }
    for (const auto& s : std::vector<std::string>{"", "repeated", "\xd0\xa2\xd0\xb5\xd1\x81\xd1\x82", "\xf0\x9f\x9a\x80", std::string("a\0b", 3)}) {
        Value v; v.kind = Value::Kind::String; v.strVal = s; atoms.push_back(v);
    }
    for (u8 type = 0; type <= 8; ++type) {
        Value v; v.kind = Value::Kind::TypedBytes; v.typedVal.arrayKind = type;
        for (u8 i = 0; i < 16; ++i) v.typedVal.bytes.push_back(static_cast<u8>(i * 13 + type));
        atoms.push_back(v);
    }
    Value all; all.kind = Value::Kind::Array; all.arrayVal = atoms;
    Value object; object.kind = Value::Kind::Object;
    object.objectVal = {{"all", all}, {"repeat-again", all}};
    atoms.push_back(all); atoms.push_back(object);
    for (size_t i = 0; i < atoms.size(); ++i) {
        std::vector<u8> encoded; Value decoded;
        const auto label = "FrameValue case " + std::to_string(i);
        if (!c.expect(hash::encodeFrameValue(atoms[i], encoded) && hash::decodeFrameValue(encoded, decoded), label + ": roundtrip")) continue;
        c.expect(frameValueEqual(atoms[i], decoded), label + ": exact type/value/Float64 bits/order");
        for (size_t n = 0; n < encoded.size(); ++n)
            c.expect(!hash::decodeFrameValue(std::span<const u8>(encoded.data(), n), decoded), label + ": rejects truncation at byte " + std::to_string(n));
        encoded.push_back(0);
        c.expect(!hash::decodeFrameValue(encoded, decoded), label + ": rejects trailing bytes");
    }
    for (const auto& bytes : std::vector<std::vector<u8>>{{15}, {255}, {8, 0}, {4, 0x80, 0}, {11, 9, 0}, {9, 2, 0}, {10, 1, 0, 0}}) {
        Value decoded;
        c.expect(!hash::decodeFrameValue(bytes, decoded), "FrameValue rejects invalid tag/reference/length/noncanonical varint");
    }
    std::mt19937 rng(0x41c0deu);
    for (const auto type : {hash::RecordType::Uint32, hash::RecordType::Float32}) {
        for (size_t length : {size_t{0}, size_t{1}, size_t{2}, size_t{3}, size_t{31}, size_t{32}, size_t{127}, size_t{128}, size_t{1024}}) {
            std::vector<u8> raw(length * 4);
            for (size_t i = 0; i < length; ++i) {
                u32 word = rng();
                if (type == hash::RecordType::Float32 && (word & 0x7f800000u) == 0x7f800000u) word ^= 0x00800000u;
                std::memcpy(raw.data() + i * 4, &word, 4);
            }
            std::vector<u8> predicted, restored;
            c.expect(hash::preparePredict(raw, type, predicted) && hash::restorePredict(predicted, type, restored) && restored == raw,
                     "predictor preserves every bit; type=" + std::to_string(static_cast<u16>(type)) + "/words=" + std::to_string(length));
        }
        const std::vector<u8> misaligned{0, 1, 2}; std::vector<u8> out;
        c.expect(!hash::preparePredict(misaligned, type, out), "predictor rejects incomplete 32-bit word");
    }
    for (u32 nonfinite : {0x7f800000u, 0xff800000u, 0x7fc00000u}) {
        std::vector<u8> raw(4), predicted, out;
        std::memcpy(raw.data(), &nonfinite, 4);
        c.expect(hash::preparePredict(raw, hash::RecordType::Float32, predicted) &&
                     !hash::restorePredict(predicted, hash::RecordType::Float32, out),
                 "geometry predictor rejects infinity and NaN after decoding");
    }
    HandlePool<EntityTag> pool; std::map<u32, u32> alive; std::vector<EntityId> dead;
    for (u32 step = 0; step < 2048; ++step) {
        if (alive.empty() || (rng() % 3) != 0) {
            const u32 dense = rng() % 100000u; const auto handle = pool.allocate(dense);
            c.expect(handle.isValid() && !alive.contains(handle.raw), "handle allocation gives unique live identity");
            alive[handle.raw] = dense;
        } else {
            auto it = alive.begin(); std::advance(it, rng() % alive.size());
            const EntityId h{it->first}; pool.free(h); pool.free(h); alive.erase(it); dead.push_back(h);
            c.expect(!pool.isAlive(h) && pool.toDense(h) == kInvalidU32, "freed handle and double-free stay invalid");
        }
        if (!alive.empty()) {
            auto it = alive.begin(); std::advance(it, rng() % alive.size()); it->second = rng() % 100000u;
            pool.updateDense(EntityId{it->first}, it->second);
            c.expect(pool.toDense(EntityId{it->first}) == it->second, "dense relocation agrees with independent handle model");
        }
        if ((step % 64u) == 0) {
            for (const auto& [raw, dense] : alive) c.expect(pool.isAlive(EntityId{raw}) && pool.toDense(EntityId{raw}) == dense, "live handle model snapshot");
            for (EntityId h : dead) c.expect(!pool.isAlive(h), "stale handle stays invalid during bounded recycling");
        }
    }
    pool.clear();
    for (const auto& [raw, dense] : alive) { (void)dense; c.expect(!pool.isAlive(EntityId{raw}), "clear invalidates every current handle"); }
    for (u64 seed = 0; seed < 256; ++seed) {
        const auto guid = Guid128::fromSeed(seed); u8 wire[16]; guid.toWireBytes(wire);
        c.expect(guid.isValid() && Guid128::fromWireBytes(wire) == guid && Guid128::fromHex(guid.toHex()) == guid,
                 "GUID seeded wire/hex roundtrip " + std::to_string(seed));
        c.expect(hash::address(hash::address(guid, hash::K::matrix), hash::K::matrix) == guid, "address XOR is reversible");
    }
    for (const auto& invalid : std::vector<std::string>{"", std::string(31, '0'), std::string(33, '0'), std::string(32, 'g')})
        c.expect(!Guid128::fromHex(invalid), "GUID rejects wrong length or nonhex digits");
}

} // namespace

int runCoreCoverageCombinations(frame::JobSystem& jobs, const std::filesystem::path& repoRoot) {
    (void)repoRoot;
    CoverageChecks checks;
    commandSchemaCoverage(checks, jobs);
    retainedParameterHandlerCoverage(checks);
    booleanInputCoverage(checks);
    jsonBoundaryCoverage(checks);
    affineHistoryCombinations(checks, jobs);
    binaryAndStructureCoverage(checks);
    lastCoverageAssertions = checks.checks;
    std::printf("[Coverage] %u assertions, %d failures\n", checks.checks, checks.failures);
    return checks.failures;
}

unsigned coreCoverageAssertionCount() { return lastCoverageAssertions; }

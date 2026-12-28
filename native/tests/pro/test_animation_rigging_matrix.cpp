// Frame animation/rigging conformance matrix, C++23, CPU only.
// Build frame_test_core with FRAME_CPU_TESTS_ONLY=ON, then link this TU against
// libframe_test_core + meshoptimizer + Threads. See work/pro-w4c-animation-rigging.md.
// No production replacements, assertion elision under NDEBUG, or expected failures.
// Exit: 0 = all selected cases passed, 1 = conformance failure, 2 = invalid CLI.
#include "core/job_system.hpp"
#include "editor/command_bus.hpp"
#include "geometry/canonical_mesh.hpp"
#include "geometry/primitives.hpp"
#include "geometry/spline_edit.hpp"
#include "io/hash_codec.hpp"
#include "scene/animation.hpp"
#include "scene/scene_store.hpp"
#include "scene/viewport_camera.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <numbers>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace w4c {
using namespace frame;

std::string number(double v) {
    std::ostringstream s;
    s << std::setprecision(17) << v;
    return s.str();
}
std::string jsonString(std::string_view s) {
    std::ostringstream o;
    o << '"';
    for (unsigned char ch : s) {
        switch (ch) {
        case '"': o << "\\\""; break;
        case '\\': o << "\\\\"; break;
        case '\n': o << "\\n"; break;
        case '\r': o << "\\r"; break;
        case '\t': o << "\\t"; break;
        default:
            if (ch < 32) o << "\\u" << std::hex << std::setw(4) << std::setfill('0') << unsigned(ch) << std::dec;
            else o << char(ch);
        }
    }
    o << '"';
    return o.str();
}
struct SetupFailure {};
struct Check {
    size_t assertions = 0;
    size_t failures = 0;
    std::vector<std::string> details;
    bool expect(bool ok, const std::string& message) {
        ++assertions;
        if (!ok) {
            ++failures;
            if (details.size() < 12) details.push_back(message);
        }
        return ok;
    }
    void require(bool ok, const std::string& message) {
        if (!expect(ok, "setup: " + message)) throw SetupFailure{};
    }
    bool near(double actual, double expected, double tolerance, const std::string& message) {
        return expect(std::isfinite(actual) && std::isfinite(expected) &&
                      std::abs(actual - expected) <= tolerance,
                      message + ": actual=" + number(actual) + ", expected=" + number(expected) +
                      ", absTolerance=" + number(tolerance));
    }
    void vec3(Vec3d a, Vec3d b, double tolerance, const std::string& message) {
        near(a.x, b.x, tolerance, message + ".x");
        near(a.y, b.y, tolerance, message + ".y");
        near(a.z, b.z, tolerance, message + ".z");
    }
    void mat(const Mat4d& a, const Mat4d& b, double tolerance, const std::string& message) {
        for (size_t i = 0; i < 16; ++i) near(a.m[i], b.m[i], tolerance, message + "[" + std::to_string(i) + "]");
    }
};
struct TestCase {
    std::string name;
    std::string priority;
    std::function<void(Check&)> fn;
};
struct Suite {
    std::vector<TestCase> cases;
    void add(std::string name, std::string priority, std::function<void(Check&)> fn) {
        if (std::any_of(cases.begin(), cases.end(), [&](const TestCase& t) { return t.name == name; }))
            throw std::runtime_error("duplicate test name: " + name);
        cases.push_back({std::move(name), std::move(priority), std::move(fn)});
    }
};

constexpr std::array<InterpMode, 3> modes{InterpMode::Step, InterpMode::Linear, InterpMode::CubicBezier};
std::string modeName(InterpMode mode) {
    switch (mode) {
    case InterpMode::Step: return "Step";
    case InterpMode::Linear: return "Linear";
    case InterpMode::CubicBezier: return "CubicBezier";
    }
    throw std::runtime_error("unrecognized interpolation mode");
}
Guid128 ownerGuid(const SceneStore& scene, EntityId id) { return scene.guids()[scene.toDense(id)]; }
EntityId channelEntity(SceneStore& scene, EntityKind kind = EntityKind::Group) {
    EntityCreateDesc d{};
    d.kind = kind;
    d.name = "animation fixture " + std::to_string(scene.count());
    d.guid = {0x40000000ull + scene.count(), 0x574334414e494dull};
    return scene.createEntity(d);
}
void twoKeys(AnimationSystem& anim, Guid128 target, AnimChannelKind channel, double a, double b,
             InterpMode mode, std::string_view path = {}) {
    if (channel <= AnimChannelKind::PosZ) { a *= 1000.0; b *= 1000.0; }
    anim.setKey(target, channel, -3.5, a, mode, path);
    anim.setKey(target, channel, 8.5, b, mode, path);
}
// Independent closed-form oracle: two automatic keys have zero endpoint slope.
double pairValue(InterpMode mode, double frame, double a, double b) {
    if (frame <= -3.5) return a;
    if (frame >= 8.5) return b;
    if (mode == InterpMode::Step) return a;
    const double t = (frame + 3.5) / 12.0;
    const double u = mode == InterpMode::Linear ? t : t * t * (3.0 - 2.0 * t);
    return a + (b - a) * u;
}
Vec3d doubleVec(Vec3f v) { return {v.x, v.y, v.z}; }

struct PropertySpec {
    const char* path;
    EntityKind kind;
    double a, b;
    double low, high;
    std::function<double(const SceneStore&, EntityId)> read;
};
std::vector<PropertySpec> propertySpecs() {
    const double inf = std::numeric_limits<double>::infinity();
    return {
        {"camera.fov", EntityKind::Camera, 20, 100, 5, 140,
         [](const SceneStore& s, EntityId e) { return s.cameraParams(e)->fovDeg; }},
        {"plant.growth", EntityKind::Plant, 10, 90, 0, 100,
         [](const SceneStore& s, EntityId e) { return s.plantParams(e)->growth; }},
        {"plant.day", EntityKind::Plant, 20, 300, 1, 365,
         [](const SceneStore& s, EntityId e) { return s.plantParams(e)->dayOfYear; }},
        {"plant.density", EntityKind::Plant, 15, 85, 0, 100,
         [](const SceneStore& s, EntityId e) { return s.plantParams(e)->density; }},
        {"lathe.angle", EntityKind::Lathe, 30, 270, 0, 360,
         [](const SceneStore& s, EntityId e) { return s.latheParams(e)->angleDeg; }},
        {"extrude.startBevel", EntityKind::Extrude, 0.25, 1.75, 0, inf,
         [](const SceneStore& s, EntityId e) { return s.extrudeParams(e)->startBevelSize; }},
        {"extrude.endBevel", EntityKind::Extrude, 0.125, 2, 0, inf,
         [](const SceneStore& s, EntityId e) { return s.extrudeParams(e)->endBevelSize; }},
        {"extrude.depth", EntityKind::Extrude, -2, 6, -inf, inf,
         [](const SceneStore& s, EntityId e) { return s.extrudeParams(e)->depth; }},
        {"extrude.bevel", EntityKind::Extrude, 0.125, 1.5, 0, inf,
         [](const SceneStore& s, EntityId e) { return s.extrudeParams(e)->bevelSize; }},
        {"unite.smoothing", EntityKind::Unite, 0.125, 2, 0, inf,
         [](const SceneStore& s, EntityId e) { return s.uniteParams(e)->smoothingMm / 1000.0; }},
        {"param:smoothing", EntityKind::Unite, 0.03, 2, 0, inf,
         [](const SceneStore& s, EntityId e) { return s.uniteParams(e)->smoothingMm; }},
        {"cloner.radius", EntityKind::Cloner, 0.25, 3, 0, inf,
         [](const SceneStore& s, EntityId e) { return s.clonerParams(e)->radius; }},
        {"cloner.angle", EntityKind::Cloner, -30, 390, -inf, inf,
         [](const SceneStore& s, EntityId e) { return s.clonerParams(e)->endAngleDeg; }},
        {"light.intensity", EntityKind::Light, 0.5, 8, 0, inf,
         [](const SceneStore& s, EntityId e) { return s.lightParams(e)->intensity; }},
        {"light.radius", EntityKind::Light, 0.25, 3, 0, inf,
         [](const SceneStore& s, EntityId e) { return s.lightParams(e)->radius; }},
        {"morph.0", EntityKind::Mesh, 10, 90, -200, 200,
         [](const SceneStore& s, EntityId e) { return s.morphTag(e)->poses.at(0).weight; }}
    };
}
void initPropertyOwner(SceneStore& s, EntityId e, std::string_view path) {
    if (path == "morph.0") {
        auto& tag = s.ensureMorphTag(e);
        tag.poses.push_back(MorphPose{});
        tag.poses[0].name = "Lift";
    }
}

void addChannelTests(Suite& suite) {
    // Exhaustive named enum ledger, kept explicit so a channel cannot hide in a
    // contiguous-integer loop without having a real observed destination.
    const std::array<AnimChannelKind, 16> channels{
        AnimChannelKind::PosX, AnimChannelKind::PosY, AnimChannelKind::PosZ,
        AnimChannelKind::RotX, AnimChannelKind::RotY, AnimChannelKind::RotZ,
        AnimChannelKind::SclX, AnimChannelKind::SclY, AnimChannelKind::SclZ,
        AnimChannelKind::LightIntensity, AnimChannelKind::ExtrudeDepth,
        AnimChannelKind::MatHue, AnimChannelKind::MatRough, AnimChannelKind::MatMetal,
        AnimChannelKind::MatOpac, AnimChannelKind::CustomProperty};
    for (auto channel : channels) for (auto mode : modes) {
        suite.add("channel/" + std::string(animChannelName(channel)) + "/" + modeName(mode), "P1", [=](Check& c) {
            SceneStore s;
            const EntityKind kind = channel == AnimChannelKind::LightIntensity ? EntityKind::Light :
                                    channel == AnimChannelKind::ExtrudeDepth ? EntityKind::Extrude :
                                    channel == AnimChannelKind::CustomProperty ? EntityKind::Camera : EntityKind::Group;
            const EntityId id = channelEntity(s, kind);
            const EntityId other = channelEntity(s);
            const Vec3d baseP{2, -3, 4}, baseR{10, -20, 30}, baseS{1.2, 0.9, 1.4};
            const Mat4d base = Mat4d::trs(baseP, baseR * (kPiD / 180.0), baseS);
            const Mat4d pivot = Mat4d::translation({0.7, -0.5, 1.1});
            s.setLocalTransform(id, base);
            s.setLocalPivot(id, pivot);
            s.setLocalTransform(other, Mat4d::translation({-7, 9, 2}));
            const Mat4d otherBefore = s.localTransforms()[s.toDense(other)];
            Guid128 target = ownerGuid(s, id);
            u32 material = kInvalidU32;
            const unsigned ch = unsigned(channel);
            if (channel >= AnimChannelKind::MatHue && channel <= AnimChannelKind::MatOpac) {
                MaterialRecord m{};
                m.uid = {0x4c000001, 0x4c000002};
                m.name = "Animated finish";
                material = s.addMaterial(m);
                target = s.materials()[material].uid;
                s.setEntityMaterial(id, material);
            }
            const double a = ch >= 3 && ch <= 5 ? -35.0 : ch >= 6 && ch <= 8 ? 0.4 : 12.0;
            const double b = ch >= 3 && ch <= 5 ? 65.0 : ch >= 6 && ch <= 8 ? 2.3 : 92.0;
            const std::string path = channel == AnimChannelKind::CustomProperty ? "camera.fov" : "";
            twoKeys(s.animation(), target, channel, a, b, mode, path);
            s.animation().timeline().currentFrame = 2.25;
            for (double frame : {-50.0, -3.5, -1.25, 2.5, 8.5, 23.0, -1.25}) {
                c.expect(s.animation().evaluateIntoScene(s, frame), "channel reaches its actual scene destination");
                const double expected = pairValue(mode, frame, a, b);
                const std::string at = " @ " + number(frame);
                if (ch <= 8) {
                    Vec3d p = baseP, r = baseR, scale = baseS;
                    if (ch == 0) p.x = expected;
                    if (ch == 1) p.y = expected;
                    if (ch == 2) p.z = expected;
                    if (ch == 3) r.x = expected;
                    if (ch == 4) r.y = expected;
                    if (ch == 5) r.z = expected;
                    if (ch == 6) scale.x = expected;
                    if (ch == 7) scale.y = expected;
                    if (ch == 8) scale.z = expected;
                    c.mat(s.localTransforms()[s.toDense(id)], Mat4d::trs(p, r * (kPiD / 180.0), scale), 2e-10,
                          "one axis changes; other local PSR components remain authored" + at);
                } else {
                    double actual = 0;
                    if (channel == AnimChannelKind::LightIntensity) actual = s.lightParams(id)->intensity;
                    if (channel == AnimChannelKind::ExtrudeDepth) actual = s.extrudeParams(id)->depth;
                    if (channel == AnimChannelKind::MatHue) actual = s.materials()[material].h;
                    if (channel == AnimChannelKind::MatRough) actual = s.materials()[material].rough;
                    if (channel == AnimChannelKind::MatMetal) actual = s.materials()[material].metal;
                    if (channel == AnimChannelKind::MatOpac) actual = s.materials()[material].opac;
                    if (channel == AnimChannelKind::CustomProperty) actual = s.cameraParams(id)->fovDeg;
                    c.near(actual, expected, channel == AnimChannelKind::LightIntensity ? 1e-5 : 1e-9, "observed parameter" + at);
                    c.mat(s.localTransforms()[s.toDense(id)], base, 0, "parameter animation leaves transform intact" + at);
                }
                c.mat(s.localTransforms()[s.toDense(other)], otherBefore, 0, "unrelated owner stays fixed" + at);
                c.mat(s.localPivots()[s.toDense(id)], pivot, 0, "pivot is separate authoring" + at);
                c.near(s.animation().timeline().currentFrame, 2.25, 0, "sampling does not move playhead");
                c.expect(s.undoDepth() == 0, "evaluation creates no authoring history");
            }
        });
    }
    for (const PropertySpec& spec : propertySpecs()) {
        for (auto mode : modes) {
            suite.add("property/" + std::string(spec.path) + "/" + modeName(mode), "P1", [=](Check& c) {
                SceneStore s;
                const EntityId id = channelEntity(s, spec.kind);
                initPropertyOwner(s, id, spec.path);
                twoKeys(s.animation(), ownerGuid(s, id), AnimChannelKind::CustomProperty, spec.a, spec.b, mode, spec.path);
                for (double frame : {-20.0, -3.5, -0.5, 2.5, 5.5, 8.5, 30.0}) {
                    c.expect(s.animation().evaluateIntoScene(s, frame), "supported path is applied");
                    const double sample = pairValue(mode, frame, spec.a, spec.b);
                    const double expected = std::string_view(spec.path) == "plant.day" ? std::round(sample) : sample;
                    c.near(spec.read(s, id), expected, 1e-5,
                           std::string(spec.path) + " @ " + number(frame));
                    if (std::string_view(spec.path) == "extrude.bevel") {
                        c.near(s.extrudeParams(id)->startBevelSize, spec.read(s, id), 0, "bevel front follows animated size");
                        c.near(s.extrudeParams(id)->endBevelSize, spec.read(s, id), 0, "bevel back follows animated size");
                    }
                }
                c.expect(s.animation().tracks().size() == 1, "property path is one track");
                c.expect(s.undoDepth() == 0, "property sampling does not create history");
            });
        }
        suite.add("property-clamp/" + std::string(spec.path), "P2", [=](Check& c) {
            SceneStore s;
            const EntityId id = channelEntity(s, spec.kind);
            initPropertyOwner(s, id, spec.path);
            for (double value : {-720.0, 0.0, 720.0}) {
                s.animation().setPropertyKey(ownerGuid(s, id), spec.path, 0, value, InterpMode::Step);
                s.animation().evaluateIntoScene(s, 0);
                c.near(spec.read(s, id), std::clamp(value, spec.low, spec.high), 1e-5,
                       "finite authored value respects destination domain");
            }
        });
    }
    suite.add("channel-clamp/material-light-scale", "P2", [](Check& c) {
        SceneStore s;
        const EntityId id = channelEntity(s, EntityKind::Light);
        MaterialRecord m{}; m.uid = {0x4c000003, 0x4c000004};
        const u32 mid = s.addMaterial(m);
        for (double value : {-400.0, 0.0, 800.0}) {
            for (auto ch : {AnimChannelKind::MatHue, AnimChannelKind::MatRough, AnimChannelKind::MatMetal, AnimChannelKind::MatOpac})
                s.animation().setKey(s.materials()[mid].uid, ch, 0, value);
            for (auto ch : {AnimChannelKind::SclX, AnimChannelKind::SclY, AnimChannelKind::SclZ, AnimChannelKind::LightIntensity})
                s.animation().setKey(ownerGuid(s, id), ch, 0, value);
            s.animation().evaluateIntoScene(s, 0);
            const auto& actual = s.materials()[mid];
            const double hue = value - 360 * std::floor(value / 360);
            c.near(actual.h, hue, 1e-10, "hue wraps into [0,360)");
            for (double v : {actual.rough, actual.metal, actual.opac})
                c.near(v, std::clamp(value, 0.0, 100.0), 0, "percentage stays in range");
            c.near(s.lightParams(id)->intensity, std::max(0.0, value), 0, "nonnegative intensity");
            const double scale = std::max(1e-4, value);
            c.vec3(s.localTransforms()[s.toDense(id)].columnLengths(), {scale,scale,scale}, 1e-9, "positive invertible scale");
        }
    });
    suite.add("channel/missing-target-and-property-isolation", "P2", [](Check& c) {
        SceneStore s;
        const EntityId id = channelEntity(s, EntityKind::Camera);
        const Mat4d before = s.localTransforms()[s.toDense(id)];
        s.animation().setKey({999,888}, AnimChannelKind::PosX, 0, 99);
        s.animation().setPropertyKey(ownerGuid(s,id), "unknown.value", 0, 99);
        c.expect(!s.animation().evaluateIntoScene(s,0), "dangling GUID and unknown property report no change");
        c.mat(s.localTransforms()[s.toDense(id)],before,0,"unrelated destination is unchanged");
        s.animation().setPropertyKey(ownerGuid(s,id), "camera.fov", 0, 70);
        c.expect(s.animation().evaluateIntoScene(s,0), "known path remains independently addressable");
        c.near(s.cameraParams(id)->fovDeg,70,0,"known property is not shadowed by unknown path");
        s.destroyEntity(id);
        c.expect(!s.animation().evaluateIntoScene(s,1), "destroyed targets are ignored safely");
    });
}

CanonicalMesh deformQuad() {
    CanonicalMesh mesh{};
    mesh.name = "Four logical vertices";
    mesh.positions = {{0,0,0},{1,0,0},{0,1,0},{1,1,0}};
    mesh.indices = {0,1,2,1,3,2};
    mesh.uvs = {{0,0},{1,0},{0,1},{1,1}};
    mesh.hasAuthoredUv = true;
    mesh.triMaterialIds = {1,2};
    mesh.materialPalette = {1,2};
    mesh.triCurvatureMask = {1,0};
    mesh.computeCreaseNormals();
    mesh.recomputeBounds();
    return mesh;
}
void addPointApplicationTests(Suite& suite) {
    for (bool spline : {false,true}) for (auto mode : modes) {
        suite.add(std::string("point-apply/") + (spline ? "spline/" : "polygon/") + modeName(mode), "P1", [=](Check& c) {
            SceneStore s;
            std::vector<CanonicalMesh> meshes{deformQuad()};
            EntityCreateDesc d{};
            d.kind = spline ? EntityKind::Spline : EntityKind::Mesh;
            d.name = "Point deformation owner";
            d.guid = {701,702};
            d.local = Mat4d::translation({8,-4,2});
            d.pivot = Mat4d::translation({0.5,0.5,0});
            d.meshIndex = spline ? kInvalidU32 : 0;
            d.localSphere = meshes[0].sphere;
            if (spline) d.splineData.cage = spline_edit::makeCircleSpline(1.0);
            const EntityId id = s.createEntity(d);
            std::vector<Vec3f> a;
            if (spline) for (const auto& v : d.splineData.cage.vertices)
                a.push_back({float(v.pos.x),float(v.pos.y),float(v.pos.z)});
            else a = meshes[0].positions;
            auto b = a;
            for (auto& p : b) p = p + Vec3f{2,-1,3};
            s.animation().setPointDeformKey(d.guid,spline,-3.5,a,mode);
            s.animation().setPointDeformKey(d.guid,spline,8.5,b,mode);
            for (double frame : {-20.0,-3.5,-0.5,2.5,8.5,20.0,-3.5}) {
                std::vector<u32> rebuilt;
                c.expect(s.animation().evaluatePointDeforms(s,meshes,frame,&rebuilt),"point data reaches native owner");
                // PointDeformKey has no tangent payload. Current native behavior
                // uses linear point blends for both Linear and CubicBezier.
                // This is a characterization, not proof of cubic point support.
                const double t = frame <= -3.5 ? 0 : frame >= 8.5 ? 1 : mode == InterpMode::Step ? 0 : (frame+3.5)/12;
                std::vector<Vec3d> actual;
                if (spline) for (const auto& v : s.splineData(id)->cage.vertices) actual.push_back(v.pos);
                else for (Vec3f p : meshes[0].positions) actual.push_back(doubleVec(p));
                c.require(actual.size()==a.size(),"translation retains logical vertex cardinality");
                for (size_t i=0;i<a.size();++i)
                    c.vec3(actual[i],doubleVec(a[i])+(doubleVec(b[i])-doubleVec(a[i]))*t,1e-6,"absolute local positions");
                c.mat(s.localTransforms()[s.toDense(id)],d.local.metres(),0,"deformation does not bake object transform");
                c.mat(s.localPivots()[s.toDense(id)],d.pivot.metres(),0,"deformation leaves custom pivot fixed");
                if (spline) {
                    c.expect(rebuilt.empty(),"spline marks CAD dirty without claiming polygon rebuild");
                    const auto& cage = s.splineData(id)->cage;
                    c.require(cage.segments.size()==d.splineData.cage.segments.size(),"cage edges survive");
                    for(size_t i=0;i<cage.segments.size();++i) {
                        c.vec3(cage.segments[i].ha,d.splineData.cage.segments[i].ha,0,"relative outgoing cage handle unchanged");
                        c.vec3(cage.segments[i].hb,d.splineData.cage.segments[i].hb,0,"relative incoming cage handle unchanged");
                    }
                } else {
                    c.expect(rebuilt==std::vector<u32>{0},"exact rebuilt polygon index reported");
                    c.expect(meshes[0].indices==std::vector<u32>({0,1,2,1,3,2}),"logical topology remains stable");
                    c.expect(meshes[0].triMaterialIds==std::vector<u16>({1,2}),"face material identities survive");
                    c.expect(meshes[0].triCurvatureMask==std::vector<u8>({1,0}),"face masks survive");
                    c.require(meshes[0].uvs.size()==a.size(),"one authored UV per unchanged vertex");
                    for(size_t i=0;i<meshes[0].uvs.size();++i) {
                        c.near(meshes[0].uvs[i].x,a[i].x,0,"authored U survives");
                        c.near(meshes[0].uvs[i].y,a[i].y,0,"authored V survives");
                    }
                    for(Vec3f n : meshes[0].normals) c.vec3(doubleVec(n),{0,0,1},1e-6,"normals rebuilt from geometry");
                    c.vec3(doubleVec(meshes[0].bounds.min),Vec3d{2,-1,3}*t,1e-6,"bounds follow point motion");
                    c.vec3(doubleVec(meshes[0].bounds.max),Vec3d{1,1,0}+Vec3d{2,-1,3}*t,1e-6,"bounds maximum follows point motion");
                }
            }
            c.expect(s.undoDepth() == 0,"point evaluation does not create history");
        });
    }
    suite.add("point-apply/crease-transition-return-to-first-frame", "P1", [](Check& c) {
        SceneStore s;
        std::vector<CanonicalMesh> meshes{deformQuad()};
        EntityCreateDesc d{}; d.kind=EntityKind::Mesh; d.meshIndex=0; d.localSphere=meshes[0].sphere;
        const EntityId id=s.createEntity(d);
        const auto a=meshes[0].positions;
        const auto originalIndices=meshes[0].indices;
        auto b=a; b[3].z=4;
        s.animation().setPointDeformKey(ownerGuid(s,id),false,0,a);
        s.animation().setPointDeformKey(ownerGuid(s,id),false,10,b);
        c.require(s.animation().evaluatePointDeforms(s,meshes,0),"evaluate smooth initial quad");
        c.require(s.animation().evaluatePointDeforms(s,meshes,10),"evaluate fold above 44 degree crease angle");
        c.expect(s.animation().evaluatePointDeforms(s,meshes,0),"return-to-first remains evaluable after shading aliases split");
        c.require(meshes[0].indices.size()==originalIndices.size(),"face corner count survives");
        for(size_t corner=0;corner<originalIndices.size();++corner) {
            const u32 idx=meshes[0].indices[corner];
            c.require(idx<meshes[0].positions.size(),"corner index remains valid");
            c.vec3(doubleVec(meshes[0].positions[idx]),doubleVec(a[originalIndices[corner]]),1e-6,"restored logical face corner");
        }
    });
    suite.add("point-apply/wrong-topology-and-missing-target", "P2", [](Check& c) {
        SceneStore s;
        std::vector<CanonicalMesh> meshes{deformQuad()};
        EntityCreateDesc d{}; d.kind=EntityKind::Mesh; d.meshIndex=0;
        const EntityId id=s.createEntity(d);
        const auto before=meshes[0].positions;
        s.animation().setPointDeformKey(ownerGuid(s,id),false,0,{{42,42,42}});
        s.animation().setPointDeformKey({888,999},true,0,{{42,42,42}});
        std::vector<u32> rebuilt;
        c.expect(!s.animation().evaluatePointDeforms(s,meshes,0,&rebuilt),"incompatible topology cannot silently partially write");
        c.expect(rebuilt.empty(),"no fake rebuilt index");
        for(size_t i=0;i<before.size();++i)c.vec3(doubleVec(meshes[0].positions[i]),doubleVec(before[i]),0,"mesh remains unchanged");
    });
}


static EntityId histEntity(SceneStore& scene, u64 n, EntityKind kind = EntityKind::Group) {
    EntityCreateDesc d{};
    d.guid = {n, 0x574443484953544full};
    d.name = "History fixture " + std::to_string(n);
    d.kind = kind;
    return scene.createEntity(d);
}

static void histSameKeys(Check& c, const AnimationTrack& got, const AnimationTrack& want,
                         const std::string& context) {
    c.expect(got.targetGuid == want.targetGuid, context + " target identity");
    c.expect(got.channel == want.channel, context + " channel identity");
    c.expect(got.propertyPath == want.propertyPath, context + " property identity");
    c.expect(got.keys.size() == want.keys.size(), context + " exact key count");
    for (size_t i = 0; i < std::min(got.keys.size(), want.keys.size()); ++i) {
        const auto& a = got.keys[i];
        const auto& b = want.keys[i];
        const auto p = context + " key " + std::to_string(i);
        c.near(a.frame, b.frame, 0.0, p + " exact fractional frame");
        c.near(a.value, b.value, 0.0, p + " exact value");
        c.expect(a.interp == b.interp, p + " interpolation");
        c.expect(a.autoTangent == b.autoTangent, p + " auto flag");
        c.expect(a.hasInTangent == b.hasInTangent, p + " authored in flag");
        c.expect(a.hasOutTangent == b.hasOutTangent, p + " authored out flag");
        c.near(a.inTangent.x, b.inTangent.x, 0.0, p + " in dt");
        c.near(a.inTangent.y, b.inTangent.y, 0.0, p + " in dv");
        c.near(a.outTangent.x, b.outTangent.x, 0.0, p + " out dt");
        c.near(a.outTangent.y, b.outTangent.y, 0.0, p + " out dv");
    }
    for (double frame : {-20.0, -4.5, -2.125, 0.0, 3.125, 8.375, 17.75, 30.0}) {
        c.near(got.evaluate(frame), want.evaluate(frame), 1e-10,
               context + " sampled curve at " + std::to_string(frame));
    }
}

static void histSameTracks(Check& c, const AnimationSystem& got, const std::vector<AnimationTrack>& want,
                          const std::string& context) {
    c.expect(got.tracks().size() == want.size(), context + " exact track count");
    for (const auto& t : want) {
        const auto* found = got.findTrack(t.targetGuid, t.channel, t.propertyPath);
        c.expect(found != nullptr, context + " original track exists: " + animChannelName(t.channel) + "/" + t.propertyPath);
        if (found) histSameKeys(c, *found, t, context + "/" + animChannelName(t.channel) + "/" + t.propertyPath);
    }
}

static void histRoundTrip(Check& c, SceneStore& source, std::vector<CanonicalMesh>& meshes,
                          SceneStore& restored, std::vector<CanonicalMesh>& restoredMeshes,
                          bool compressed, double scale = 1000.0) {
    JobSystem jobs(1);
    source.evaluateHierarchy(jobs);
    std::vector<u8> bytes;
    c.require(hash::exportSceneToHash(source, meshes, bytes, scale, compressed), "HASH export succeeds");
    hash::HashDocument document;
    std::string error;
    c.require(hash::decodeHashBytes(bytes, document, &error), "HASH decode succeeds: " + error);
    c.expect(document.schemaVersion == 1, "HASH v1 schema");
    hash::HashImportResult result;
    c.require(hash::importHashToScene(document, restored, restoredMeshes, jobs, result, 1.0 / scale), "HASH import succeeds");
}

static void addHistoryHashTests(Suite& suite) {
    suite.add("history/unrelated-undo-keeps-fractional-playhead", "P1", [](Check& c) {
        SceneStore scene;
        auto moving = histEntity(scene, 1);
        auto unrelated = histEntity(scene, 2);
        const auto g = scene.guids()[scene.toDense(moving)];
        auto& anim = scene.animation();
        anim.setKey(g, AnimChannelKind::PosX, -10.0, -5.0, InterpMode::Linear);
        anim.setKey(g, AnimChannelKind::PosX, 10.0, 5.0, InterpMode::Linear);
        const auto original = anim.tracks();
        c.require(scene.setNameWithUndo(unrelated, "Unrelated rename"), "unrelated rename committed");
        anim.timeline().currentFrame = -2.125;
        anim.timeline().playing = true;
        anim.evaluateIntoScene(scene, -2.125);
        const auto pose = scene.localTransforms()[scene.toDense(moving)];
        c.require(scene.undo(), "undo rename");
        c.near(anim.timeline().currentFrame, -2.125, 0.0, "undo preserves negative fractional currentFrame");
        c.expect(anim.timeline().playing, "undo preserves playback state");
        c.mat(scene.localTransforms()[scene.toDense(moving)], pose, 0.0, "undo preserves current evaluated animated pose");
        histSameTracks(c, anim, original, "unrelated undo");
        anim.timeline().currentFrame = 7.375;
        anim.evaluateIntoScene(scene, 7.375);
        const auto pose2 = scene.localTransforms()[scene.toDense(moving)];
        c.require(scene.redo(), "redo rename");
        c.near(anim.timeline().currentFrame, 7.375, 0.0, "redo preserves subsequently moved currentFrame");
        c.mat(scene.localTransforms()[scene.toDense(moving)], pose2, 0.0, "redo preserves current evaluated animated pose");
        histSameTracks(c, anim, original, "unrelated redo");
    });

    suite.add("history/key-edit-delete-exact-handles", "P1", [](Check& c) {
        SceneStore scene;
        const auto id = histEntity(scene, 3);
        const auto g = scene.guids()[scene.toDense(id)];
        auto& anim = scene.animation();
        for (auto [f, v] : std::array<std::pair<double,double>,3>{{{-4.5, 1.25}, {3.125, 5.5}, {17.75, 2.0}}})
            anim.setKey(g, AnimChannelKind::PosX, f, v);
        auto* track = anim.findTrack(g, AnimChannelKind::PosX);
        c.require(track && track->keys.size() == 3, "three authored history keys exist before editing handles");
        track->keys[1].autoTangent = false;
        track->keys[1].hasInTangent = true;
        track->keys[1].hasOutTangent = true;
        track->keys[1].inTangent = {-1.25, -2.5};
        track->keys[1].outTangent = {4.375, 0.125};
        const auto before = anim.tracks();
        c.require(anim.setSingleChannelKeyWithUndo(scene, g, AnimChannelKind::PosX, 3.125, 8.5), "replace key with Undo");
        const auto after = anim.tracks();
        anim.timeline().currentFrame = 7.375;
        c.require(scene.undo(), "undo replacement");
        histSameTracks(c, anim, before, "undo replacement exact keys");
        c.near(anim.timeline().currentFrame, 7.375, 0.0, "key undo retains playhead");
        c.near(scene.localFrames()[scene.toDense(id)].millimetres().m[12], before[0].evaluate(7.375), 1e-10, "key undo evaluates at current playhead");
        c.require(scene.redo(), "redo replacement");
        histSameTracks(c, anim, after, "redo replacement exact keys");
        c.require(anim.deleteSingleChannelKeyWithUndo(scene, g, AnimChannelKind::PosX, 3.125), "delete middle key");
        const auto deleted = anim.tracks();
        c.require(scene.undo(), "undo deletion");
        histSameTracks(c, anim, after, "undo deletion restores exact handles");
        c.require(scene.redo(), "redo deletion");
        histSameTracks(c, anim, deleted, "redo deletion recomputed handles");
        c.near(anim.timeline().currentFrame, 7.375, 0.0, "delete redo retains playhead");
    });

    suite.add("history/first-key-undo-restores-authored-value", "P1", [](Check& c) {
        SceneStore scene;
        const auto id = histEntity(scene, 4);
        scene.setLocalTransform(id, Mat4d::translation({7.25, 2.0, -1.0}));
        const auto initial = scene.localTransforms()[scene.toDense(id)];
        auto& anim = scene.animation();
        const auto guid = scene.guids()[scene.toDense(id)];
        c.require(anim.setSingleChannelKeyWithUndo(scene, guid, AnimChannelKind::PosX, 0.0, 15000.0), "first animated key created");
        anim.timeline().currentFrame = 3.5;
        anim.evaluateIntoScene(scene, 3.5);
        c.near(scene.localTransforms()[scene.toDense(id)].m[12], 15.0, 0.0, "new key is evaluated");
        c.require(scene.undo(), "undo first key");
        c.expect(!anim.hasTracks(), "first-key undo removes track");
        c.mat(scene.localTransforms()[scene.toDense(id)], initial, 0.0, "first-key undo restores unanimated authored transform");
        c.near(anim.timeline().currentFrame, 3.5, 0.0, "first-key undo retains playhead");
        c.require(scene.redo(), "redo first key");
        c.near(scene.localTransforms()[scene.toDense(id)].m[12], 15.0, 0.0, "redo reevaluates first key");
    });

    suite.add("history/key-no-op-keeps-redo", "P2", [](Check& c) {
        SceneStore scene;
        const auto id = histEntity(scene, 5);
        const auto guid = scene.guids()[scene.toDense(id)];
        auto& anim = scene.animation();
        anim.setKey(guid, AnimChannelKind::PosX, 0.0, 4.0);
        c.require(scene.setNameWithUndo(id, "Temporary name"), "prepare history");
        c.require(scene.undo(), "prepare redo branch");
        const auto ud = scene.undoDepth(), rd = scene.redoDepth();
        anim.setSingleChannelKeyWithUndo(scene, guid, AnimChannelKind::PosX, 0.0, 4.0);
        c.expect(scene.undoDepth() == ud, "identical key creates no Undo entry");
        c.expect(scene.redoDepth() == rd, "identical key preserves unrelated Redo branch");
    });

    suite.add("history/tangent-command-exact-undo-redo", "P1", [](Check& c) {
        SceneStore scene;
        const auto id = histEntity(scene, 6);
        const auto guid = scene.guids()[scene.toDense(id)];
        auto& anim = scene.animation();
        for (auto ch : {AnimChannelKind::PosX, AnimChannelKind::PosY, AnimChannelKind::PosZ}) {
            anim.setKey(guid, ch, 0.0, 0.0);
            anim.setKey(guid, ch, 9.0, 3.0);
            anim.setKey(guid, ch, 24.0, 8.0);
        }
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, scene);
        const auto before = anim.tracks();
        auto r = bus.dispatch("animation.tangent", {{"id", id}, {"frame", i64(9)},
            {"side", std::string("out")}, {"vector", Vec3d{1000.0, -2000.0, 3000.0}}, {"independent", false}});
        c.require(r.ok, "symmetric tangent command: " + r.message);
        const auto symmetric = anim.tracks();
        for (size_t i = 0; i < 3; ++i) {
            const auto& k = symmetric[i].keys[1];
            c.expect(!k.autoTangent && k.hasInTangent && k.hasOutTangent, "symmetric command authors both tangent flags");
            // Adjacent spans are 9 and 15 frames. Coupled spatial edits
            // preserve the incoming/outgoing length ratio across all axes.
            constexpr double outMm[]{1000.0, -2000.0, 3000.0};
            c.near(k.outTangent.y, outMm[i], 0.0, "outgoing spatial offset in mm");
            c.near(k.inTangent.y, -outMm[i] * (9.0 / 15.0), 1e-12, "coupled spatial offset in mm");
            c.near(k.inTangent.x, before[i].keys[1].inTangent.x, 0.0, "spatial edit preserves incoming time handle");
            c.near(k.outTangent.x, before[i].keys[1].outTangent.x, 0.0, "spatial edit preserves outgoing time handle");
        }
        anim.timeline().currentFrame = 4.25;
        c.require(scene.undo(), "undo tangent edit");
        histSameTracks(c, anim, before, "tangent undo restores auto controls");
        c.require(scene.redo(), "redo tangent edit");
        histSameTracks(c, anim, symmetric, "tangent redo exact snapshot");
        r = bus.dispatch("animation.tangent", {{"id", id}, {"frame", i64(9)},
            {"side", std::string("in")}, {"vector", Vec3d{-250.0, 500.0, 125.0}}, {"independent", true}});
        c.require(r.ok, "independent tangent command: " + r.message);
        const auto broken = anim.tracks();
        for (size_t i = 0; i < 3; ++i) {
            c.near(broken[i].keys[1].outTangent.x, symmetric[i].keys[1].outTangent.x, 0.0, "broken edit keeps other handle dt");
            c.near(broken[i].keys[1].outTangent.y, symmetric[i].keys[1].outTangent.y, 0.0, "broken edit keeps other handle dv");
        }
        c.require(scene.undo(), "undo independent tangent");
        histSameTracks(c, anim, symmetric, "independent undo");
        c.require(scene.redo(), "redo independent tangent");
        histSameTracks(c, anim, broken, "independent redo");
        c.near(anim.timeline().currentFrame, 4.25, 0.0, "tangent history preserves playhead");
    });

    for (const bool compressed : {false, true}) {
        suite.add(std::string("hash/all-tracks-point-deforms-handles/") + (compressed ? "compressed" : "plain"), "P1", [compressed](Check& c) {
            SceneStore source, restored;
            std::vector<CanonicalMesh> meshes(1), restoredMeshes;
            meshes[0].positions = {{0, 0, 0}, {2, 0, 0}, {0, 2, 0}};
            meshes[0].indices = {0, 1, 2};
            meshes[0].computeCreaseNormals(); meshes[0].recomputeBounds();
            EntityCreateDesc md{}; md.guid = {20, 0x574443484953544full}; md.kind = EntityKind::Mesh;
            md.name = "Point polygon"; md.meshIndex = 0; md.localSphere = meshes[0].sphere;
            const auto polygon = source.createEntity(md);
            EntityCreateDesc sd{}; sd.guid = {21, 0x574443484953544full}; sd.kind = EntityKind::Spline;
            sd.name = "Point spline"; sd.splineData.cage = spline_edit::makeSquareSpline(2.0, 3.0);
            const auto spline = source.createEntity(sd);
            const auto group = histEntity(source, 22);
            const auto light = histEntity(source, 23, EntityKind::Light);
            const auto extrude = histEntity(source, 24, EntityKind::Extrude);
            const auto camera = histEntity(source, 25, EntityKind::Camera);
            MaterialRecord m{}; m.uid = {26, 0x574443484953544full}; m.name = "Animated material";
            source.addMaterial(m);
            const auto guid = [&](EntityId e) { return source.guids()[source.toDense(e)]; };
            auto& anim = source.animation();
            for (u8 ci = 0; ci <= static_cast<u8>(AnimChannelKind::CustomProperty); ++ci) {
                const auto ch = static_cast<AnimChannelKind>(ci);
                Guid128 target = guid(group);
                if (ch == AnimChannelKind::LightIntensity) target = guid(light);
                if (ch == AnimChannelKind::ExtrudeDepth) target = guid(extrude);
                if (ci >= 11 && ci <= 14) target = m.uid;
                if (ch == AnimChannelKind::CustomProperty) target = guid(camera);
                const std::string path = ch == AnimChannelKind::CustomProperty ? "camera.fov" : "";
                for (auto [f,v] : std::array<std::pair<double,double>,3>{{{-4.5, 1.25+ci}, {3.125, 4.5+ci}, {17.75, 2.75+ci}}})
                    anim.setKey(target, ch, f, v, InterpMode::CubicBezier, path);
                auto* tr = anim.findTrack(target, ch, path);
                c.require(tr && tr->keys.size() == 3, "three HASH fixture keys exist before editing handles");
                tr->keys[0].interp = static_cast<InterpMode>(ci % 3);
                tr->keys[1].autoTangent = false;
                tr->keys[1].hasInTangent = true;
                tr->keys[1].hasOutTangent = (ci % 2 == 0);
                tr->keys[1].inTangent = {-1.25, -0.75-ci/8.0};
                tr->keys[1].outTangent = {4.375, 0.125+ci/16.0};
                tr->keys[2].interp = static_cast<InterpMode>((ci+1) % 3);
            }
            anim.setPropertyKey(guid(light), "light.radius", -4.5, 0.25, InterpMode::Step);
            anim.setPropertyKey(guid(light), "light.radius", 17.75, 2.5, InterpMode::Step);
            std::vector<Vec3f> a = meshes[0].positions, b = a;
            for (auto& p : b) { p.x += 0.25f; p.y -= 0.5f; p.z += 1.25f; }
            anim.setPointDeformKey(guid(polygon), false, -4.5, a, InterpMode::Linear);
            anim.setPointDeformKey(guid(polygon), false, 17.75, b, InterpMode::CubicBezier);
            std::vector<Vec3f> sa, sb;
            for (const auto& v : source.splineData(spline)->cage.vertices) {
                sa.push_back({float(v.pos.x), float(v.pos.y), float(v.pos.z)});
                sb.push_back({float(v.pos.x)+0.5f, float(v.pos.y)+0.75f, float(v.pos.z)-0.25f});
            }
            anim.setPointDeformKey(guid(spline), true, -4.5, sa, InterpMode::Step);
            anim.setPointDeformKey(guid(spline), true, 17.75, sb, InterpMode::Linear);
            auto& tl = anim.timeline(); tl.fps = 23.976; tl.startFrame = -12.5; tl.endFrame = 81.75;
            tl.currentFrame = 3.125; tl.loop = false;
            const auto expectedTracks = anim.tracks();
            const auto expectedPoints = anim.pointTracks();
            histRoundTrip(c, source, meshes, restored, restoredMeshes, compressed);
            histSameTracks(c, restored.animation(), expectedTracks, "HASH scalar track");
            const auto& rtl = restored.animation().timeline();
            c.near(rtl.fps, tl.fps, 0.0, "HASH fps");
            c.near(rtl.startFrame, tl.startFrame, 0.0, "HASH negative startFrame");
            c.near(rtl.endFrame, tl.endFrame, 0.0, "HASH fractional endFrame");
            c.near(rtl.currentFrame, tl.currentFrame, 0.0, "HASH fractional currentFrame");
            c.expect(rtl.loop == tl.loop, "HASH loop mode");
            const auto& actualPoints = restored.animation().pointTracks();
            c.expect(actualPoints.size() == expectedPoints.size(), "HASH point track count");
            for (const auto& want : expectedPoints) {
                const auto it = std::find_if(actualPoints.begin(), actualPoints.end(), [&](const PointDeformTrack& p) {
                    return p.targetGuid == want.targetGuid && p.isSpline == want.isSpline;
                });
                c.require(it != actualPoints.end(), "HASH polygon/spline track identity");
                c.expect(it->keys.size() == want.keys.size(), "HASH point key count");
                for (size_t ki = 0; ki < std::min(it->keys.size(), want.keys.size()); ++ki) {
                    const auto& a = it->keys[ki]; const auto& b = want.keys[ki];
                    c.near(a.frame, b.frame, 0.0, "HASH point fractional/negative frame");
                    c.expect(a.interp == b.interp, "HASH point interpolation");
                    c.expect(a.positions.size() == b.positions.size(), "HASH point position count");
                    for (size_t pi = 0; pi < std::min(a.positions.size(), b.positions.size()); ++pi) {
                        c.vec3({a.positions[pi].x, a.positions[pi].y, a.positions[pi].z},
                               {b.positions[pi].x, b.positions[pi].y, b.positions[pi].z}, 0.0, "HASH exact Float32 point");
                    }
                }
                for (const double f : {-10.0, -4.5, 0.0, 3.125, 17.75, 20.0}) {
                    std::vector<Vec3f> ap, bp;
                    c.require(it->evaluate(f, ap) && want.evaluate(f, bp), "HASH point curves sample");
                    c.expect(ap.size() == bp.size(), "HASH sampled point count");
                    for (size_t i = 0; i < std::min(ap.size(),bp.size()); ++i)
                        c.vec3({ap[i].x,ap[i].y,ap[i].z}, {bp[i].x,bp[i].y,bp[i].z}, 0.0, "HASH exact sampled points");
                }
            }
        });
    }

    for (const auto ch : {AnimChannelKind::PosX, AnimChannelKind::SclX}) {
        suite.add(std::string("hash/sparse-psr-keeps-unkeyed-axes/") + animChannelName(ch), "P1", [ch](Check& c) {
            SceneStore source, restored;
            std::vector<CanonicalMesh> meshes, restoredMeshes;
            const auto id = histEntity(source, 31);
            const auto guid = source.guids()[source.toDense(id)];
            source.setLocalTransform(id, Mat4d::trs({5.0, 7.0, -9.0}, {0.0,0.0,0.0}, {2.0, 3.0, 4.0}));
            source.animation().setKey(guid, ch, 0.0, 2.0, InterpMode::Linear);
            source.animation().setKey(guid, ch, 20.0, 6.0, InterpMode::Linear);
            source.animation().timeline().currentFrame = 7.5;
            source.animation().evaluateIntoScene(source, 7.5);
            const auto expected = source.localTransforms()[source.toDense(id)];
            const auto expectedTracks = source.animation().tracks();
            histRoundTrip(c, source, meshes, restored, restoredMeshes, true);
            histSameTracks(c, restored.animation(), expectedTracks, "sparse PSR round-trip");
            const auto rid = restored.findByGuid(guid);
            c.require(rid.isValid(), "sparse PSR entity restored");
            c.mat(restored.localTransforms()[restored.toDense(rid)], expected, 1e-12, "HASH preserves unkeyed axis values");
        });
    }

    suite.add("hash/trackless-timeline-preserves-fps-range-loop", "P2", [](Check& c) {
        SceneStore source, restored;
        std::vector<CanonicalMesh> meshes, restoredMeshes;
        histEntity(source, 40);
        auto& t = source.animation().timeline();
        t.fps = 23.976; t.startFrame = -10.25; t.endFrame = 95.75; t.currentFrame = -2.375; t.loop = false;
        histRoundTrip(c, source, meshes, restored, restoredMeshes, false);
        const auto& r = restored.animation().timeline();
        c.expect(!restored.animation().hasTracks(), "trackless HASH stays trackless");
        c.near(r.fps, t.fps, 0.0, "trackless timeline fps");
        c.near(r.startFrame, t.startFrame, 0.0, "trackless negative start");
        c.near(r.endFrame, t.endFrame, 0.0, "trackless fractional end");
        c.near(r.currentFrame, t.currentFrame, 0.0, "trackless negative fractional playhead");
        c.expect(r.loop == t.loop, "trackless loop=false");
    });
}

// CPU rig and camera invariants.
// This does not call or emulate app_frame/main.cpp's Look-Through host lambdas.
static Vec3d rigColumn(const Mat4d& m, int i) {
    return {m.m[4*i], m.m[4*i+1], m.m[4*i+2]};
}
static Vec3d rigDouble(Vec3f v) { return {v.x, v.y, v.z}; }
static Mat4d rigStretch() {
    // Symmetric positive definite stretch: polar rotation is the identity.
    Mat4d m = Mat4d::identity();
    m.m[0] = 1.4; m.m[5] = 1.8; m.m[10] = 0.9;
    m.m[1] = m.m[4] = 0.3;
    m.m[2] = m.m[8] = -0.15;
    m.m[6] = m.m[9] = 0.2;
    return m;
}
static void rigGram(Check& c, const Mat4d& actual, const Mat4d& expected,
                    const std::string& context) {
    for (int i = 0; i < 3; ++i) for (int j = i; j < 3; ++j)
        c.near(dot(rigColumn(actual,i),rigColumn(actual,j)),
               dot(rigColumn(expected,i),rigColumn(expected,j)), 1e-8,
               context + " metric " + std::to_string(i) + "," + std::to_string(j));
    c.near(actual.determinant3x3(), expected.determinant3x3(), 1e-8,
           context + " preserves signed volume");
}
static EntityId rigEntity(SceneStore& scene, const std::string& name,
                           EntityKind kind = EntityKind::Group,
                           EntityId parent = EntityId::invalid(),
                           Mat4d local = Mat4d::identity(),
                           Mat4d pivot = Mat4d::identity()) {
    EntityCreateDesc d{};
    d.guid={0x4c100000ull+scene.count(),0x524947574443ull};
    d.name=name; d.kind=kind; d.parent=parent; d.local=local; d.pivot=pivot;
    return scene.createEntity(d);
}
static EntityId rigTarget(SceneStore& scene, EntityId owner, Vec3d position) {
    EntityCreateDesc d{}; d.name="Rig target"; d.kind=EntityKind::Target;
    d.guid={0x4c100000ull+scene.count(),0x524947574443ull};
    d.local=Mat4d::translation(position);
    d.targetParams.targetGuid=scene.guids()[scene.toDense(owner)];
    return scene.createEntity(d);
}
static Mat4d rigWorld(const SceneStore& scene, EntityId id) {
    return scene.worldTransforms()[scene.toDense(id)];
}
static void rigLinearKeys(AnimationSystem& a, Guid128 g, AnimChannelKind channel,
                          double f0, double v0, double f1, double v1) {
    if (channel <= AnimChannelKind::PosZ) { v0 *= 1000.0; v1 *= 1000.0; }
    a.setKey(g,channel,f0,v0,InterpMode::Linear);
    a.setKey(g,channel,f1,v1,InterpMode::Linear);
}
void addRigCameraTests(Suite& suite) {
    suite.add("rig/animated_shear_custom_pivot_target_camera", "P1", [](Check& c) {
        SceneStore scene; JobSystem jobs(2);
        Mat4d stretch=rigStretch();
        Mat4d parentInitial=stretch;
        parentInitial.m[12]=2; parentInitial.m[13]=-1; parentInitial.m[14]=3;
        const EntityId parent=rigEntity(scene,"Sheared animated parent",EntityKind::Group,
                                         EntityId::invalid(),parentInitial);
        const Mat4d childLocal=Mat4d::trs({0.7,1.3,-0.4},{0.17,-0.31,0.22},{0.8,1.2,0.9});
        const Mat4d pivot=Mat4d::trs({0.25,-0.4,0.15},{0.1,0.2,-0.15},{1,1,1});
        const EntityId child=rigEntity(scene,"Custom pivot child",EntityKind::Group,parent,childLocal,pivot);
        const Mat4d cameraLocal=Mat4d::translation({1,0.5,-0.25});
        const EntityId camera=rigEntity(scene,"Animated Camera",EntityKind::Camera,child,cameraLocal);
        const Mat4d siblingLocal=Mat4d::translation({-2,0.2,1.5});
        const EntityId sibling=rigEntity(scene,"Unaffected sibling",EntityKind::Group,parent,siblingLocal);
        const EntityId target=rigTarget(scene,child,{7,4,5});
        const Guid128 pg=scene.guids()[scene.toDense(parent)];
        const Guid128 tg=scene.guids()[scene.toDense(target)];
        const Guid128 cg=scene.guids()[scene.toDense(camera)];
        auto& a=scene.animation();
        rigLinearKeys(a,pg,AnimChannelKind::PosX,-5,2,15,6);
        rigLinearKeys(a,pg,AnimChannelKind::RotZ,-5,-30,15,50);
        rigLinearKeys(a,tg,AnimChannelKind::PosY,-5,4,15,7);
        rigLinearKeys(a,cg,AnimChannelKind::RotY,-5,-20,15,40);
        for (double f : {-8.0,-5.0,-4.75,-1.25,0.0,3.125,7.5,14.75,15.0,19.5}) {
            c.require(a.evaluateIntoScene(scene,f),"evaluate coupled rig frame");
            scene.evaluateHierarchy(jobs);
            const double t=std::clamp((f+5.0)/20.0,0.0,1.0);
            Mat4d expectedParent=Mat4d::mulAffine(Mat4d::rotationZ((-30+80*t)*kPiD/180.0),stretch);
            expectedParent.m[12]=2+4*t; expectedParent.m[13]=-1; expectedParent.m[14]=3;
            const Mat4d authoredChild=Mat4d::mulAffine(expectedParent,childLocal);
            const Mat4d evaluatedChild=rigWorld(scene,child);
            const Vec3d expectedPivot=Mat4d::mulAffine(authoredChild,pivot).translationVec();
            const Mat4d evaluatedPivot=Mat4d::mulAffine(evaluatedChild,pivot);
            const std::string label="frame="+std::to_string(f);
            c.mat(rigWorld(scene,parent),expectedParent,1e-9,label+" exact sheared parent");
            c.mat(scene.localPivots()[scene.toDense(child)],pivot,1e-12,label+" local pivot unchanged");
            c.mat(scene.localTransforms()[scene.toDense(child)],childLocal,1e-12,label+" constraint does not bake authored local");
            c.vec3(evaluatedPivot.translationVec(),expectedPivot,1e-8,label+" pivot fixed by aim");
            const Vec3d toward=normalize(rigWorld(scene,target).translationVec()-expectedPivot);
            c.near(dot(normalize(rigColumn(evaluatedPivot,0)),toward),1.0,1e-9,label+" pivot +X points at Target");
            rigGram(c,evaluatedChild,authoredChild,label+" Target preserves stretch/shear");
            c.mat(rigWorld(scene,sibling),Mat4d::mulAffine(expectedParent,siblingLocal),1e-9,label+" sibling untouched");
            const Mat4d expectedCameraLocal=Mat4d::trs({1,0.5,-0.25},{0,(-20+60*t)*kPiD/180.0,0},{1,1,1});
            c.mat(scene.localTransforms()[scene.toDense(camera)],expectedCameraLocal,1e-8,
                  label+" authored camera keeps its roll");
            const Mat4d raw=Mat4d::mulAffine(evaluatedChild,expectedCameraLocal), world=rigWorld(scene,camera);
            c.vec3(world.translationVec(),raw.translationVec(),1e-8,label+" animated camera follows constrained ancestry");
            rigGram(c,world,raw,label+" leveling preserves shear");
            const auto optical=Mat4d::polarDecomposeBasis(world), original=Mat4d::polarDecomposeBasis(raw);
            c.vec3(rigColumn(optical,0),rigColumn(original,0),1e-8,label+" optical axis");
            c.near(rigColumn(optical,2).y,0,1e-8,label+" level horizon");
            c.expect(dot(rigColumn(optical,2),rigColumn(original,2))>=0,label+" up hemisphere");
            for (double v : evaluatedChild.m) c.expect(std::isfinite(v),label+" finite constrained matrix");
        }
    });
    suite.add("rig/target_coincident_antiparallel_disable", "P1", [](Check& c) {
        SceneStore scene; JobSystem jobs(2);
        const Mat4d parentLocal=Mat4d::mulAffine(Mat4d::translation({2,-1,3}),rigStretch());
        const EntityId parent=rigEntity(scene,"Parent",EntityKind::Group,EntityId::invalid(),parentLocal);
        const Mat4d local=Mat4d::trs({1,2,-0.5},{0.2,0.3,0.4},{1.1,0.8,1.2});
        const Mat4d pivot=Mat4d::translation({0.3,-0.7,0.2});
        const EntityId owner=rigEntity(scene,"Aim owner",EntityKind::Group,parent,local,pivot);
        const EntityId target=rigTarget(scene,owner,{9,2,7});
        const Mat4d authored=Mat4d::mulAffine(parentLocal,local);
        const Mat4d authoredPivot=Mat4d::mulAffine(authored,pivot);
        scene.evaluateHierarchy(jobs);
        const Mat4d aimed=rigWorld(scene,owner);
        scene.setEnabled(target,false); scene.evaluateHierarchy(jobs);
        c.mat(rigWorld(scene,owner),authored,1e-9,"disabling Target restores authored frame");
        scene.setEnabled(target,true); scene.evaluateHierarchy(jobs);
        c.mat(rigWorld(scene,owner),aimed,1e-9,"re-enabling Target deterministically restores aim");
        scene.setLocalTransform(target,Mat4d::translation(authoredPivot.translationVec()));
        scene.evaluateHierarchy(jobs);
        c.mat(rigWorld(scene,owner),authored,1e-9,"coincident Target keeps finite authored frame");
        for (double v : rigWorld(scene,owner).m) c.expect(std::isfinite(v),"coincident frame contains no NaN/Inf");
        const Vec3d opposite=authoredPivot.translationVec()-normalize(rigColumn(authoredPivot,0))*5.0;
        scene.setLocalTransform(target,Mat4d::translation(opposite)); scene.evaluateHierarchy(jobs);
        const Mat4d antiparallel=rigWorld(scene,owner);
        const Mat4d antiPivot=Mat4d::mulAffine(antiparallel,pivot);
        c.near(dot(normalize(rigColumn(antiPivot,0)),normalize(opposite-antiPivot.translationVec())),1,1e-9,
               "exact 180 degree aim has valid axis");
        c.vec3(antiPivot.translationVec(),authoredPivot.translationVec(),1e-9,"180 degree aim fixes pivot");
        rigGram(c,antiparallel,authored,"180 degree aim");
        scene.evaluateHierarchy(jobs);
        c.mat(rigWorld(scene,owner),antiparallel,1e-12,"idle evaluation does not accumulate rotations");
    });
    suite.add("rig/target_delete_freezes_pose_undo_redo", "P1", [](Check& c) {
        SceneStore scene; JobSystem jobs(2);
        const EntityId parent=rigEntity(scene,"Parent",EntityKind::Group,EntityId::invalid(),
                                          Mat4d::trs({2,1,-1},{0,0.3,0},{1,1,1}));
        const Mat4d local=Mat4d::translation({1,2,0});
        const Mat4d pivot=Mat4d::translation({0.2,-0.4,0.1});
        const EntityId owner=rigEntity(scene,"Owner",EntityKind::Group,parent,local,pivot);
        EntityId target=rigTarget(scene,owner,{2,5,7});
        const Guid128 tg=scene.guids()[scene.toDense(target)];
        scene.evaluateHierarchy(jobs);
        const Mat4d frozen=rigWorld(scene,owner);
        const std::array<EntityId,1> ids{target};
        c.require(scene.deleteEntitiesWithUndo(ids,false),"delete target through Undo-aware product API");
        scene.evaluateHierarchy(jobs);
        c.mat(rigWorld(scene,owner),frozen,1e-9,"Target deletion freezes evaluated owner pose (AGENTS.md)");
        c.require(scene.undo(),"Undo restores target"); scene.evaluateHierarchy(jobs);
        target=scene.findByGuid(tg);
        c.require(target.isValid(),"restored Target GUID resolves");
        c.mat(rigWorld(scene,owner),frozen,1e-9,"Undo retains constrained pose");
        c.mat(scene.localTransforms()[scene.toDense(owner)],local,1e-12,"Undo restores original authored local");
        c.require(scene.redo(),"Redo removes target"); scene.evaluateHierarchy(jobs);
        c.mat(rigWorld(scene,owner),frozen,1e-9,"Redo deletion also retains frozen evaluated pose");
    });
    suite.add("rig/motion_path_preserves_animated_parent_shear", "P2", [](Check& c) {
        SceneStore scene; JobSystem jobs(2);
        const Mat4d stretch=rigStretch();
        const EntityId parent=rigEntity(scene,"Path parent",EntityKind::Group,EntityId::invalid(),stretch);
        const Mat4d childLocal=Mat4d::translation({1.0,2.0,-0.7});
        const EntityId child=rigEntity(scene,"Path child",EntityKind::Group,parent,childLocal);
        const Guid128 pg=scene.guids()[scene.toDense(parent)];
        auto& a=scene.animation(); a.timeline().startFrame=-4; a.timeline().endFrame=4;
        rigLinearKeys(a,pg,AnimChannelKind::PosX,-4,-1,4,3);
        rigLinearKeys(a,pg,AnimChannelKind::RotZ,-4,-20,4,70);
        scene.evaluateHierarchy(jobs);
        std::vector<Vec3d> path,markers; std::vector<double> markerFrames;
        c.require(a.sampleEntityMotionPath(scene,child,8,path,markers,&markerFrames),"sample child path through animated ancestor");
        c.require(path.size()==9,"8 requested intervals yield 9 samples");
        for (size_t i=0;i<path.size();++i) {
            const double f=-4+static_cast<double>(i);
            const double t=static_cast<double>(i)/8;
            Mat4d p=Mat4d::mulAffine(Mat4d::rotationZ((-20+90*t)*kPiD/180),stretch); p.m[12]=-1+4*t;
            const Vec3d expected=Mat4d::mulAffine(p,childLocal).translationVec();
            a.evaluateIntoScene(scene,f); scene.evaluateHierarchy(jobs);
            c.vec3(rigWorld(scene,child).translationVec(),expected,1e-9,"independent affine oracle agrees with evaluated pose");
            c.vec3(path[i],expected,1e-9,"motion path retains sheared ancestor at frame="+std::to_string(f));
        }
    });
    suite.add("camera/pole_navigation_preserves_continuous_angles", "P1", [](Check& c) {
        for (double sign : {-1.0,1.0}) {
            const double yaw=4*kPiD+0.3;
            ViewportCamera setter;
            setter.setTargetAndAngles({1,2,3},yaw,sign*1.7,5);
            c.near(setter.yawRad(),yaw,1e-12,"setter retains unwrapped yaw");
            c.near(setter.pitchRad(),sign*1.7,1e-12,"setter accepts authored pitch through pole");
            ViewportCamera orbital;
            orbital.setTargetAndAngles({1,2,3},yaw,sign*1.5,5);
            orbital.orbit(0.1,sign*0.2);
            c.near(orbital.yawRad(),yaw+0.1,1e-12,"orbit accumulates continuous yaw");
            c.near(orbital.pitchRad(),sign*1.7,1e-12,"orbit crosses pole without pitch clamp");
            ViewportCamera drag;
            drag.setTargetAndAngles({1,2,3},yaw,sign*1.5,5);
            const auto anchor=drag.beginOrbitDrag({1,2,3});
            c.require(anchor.valid,"orbit drag has a valid anchor");
            drag.updateOrbitDrag(anchor,0.1,sign*0.2);
            c.near(drag.yawRad(),yaw+0.1,1e-12,"drag accumulates continuous yaw");
            c.near(drag.pitchRad(),sign*1.7,1e-12,"drag crosses pole without pitch clamp");
        }
    });
    suite.add("camera/pole_restore_up_hemisphere", "P1", [](Check& c) {
        for (double sign : {-1.0,1.0}) {
            ViewportCamera before,after;
            CameraPoseSnapshot p{}; p.target={0,0,0}; p.yaw=0.37; p.distance=5;
            p.pitch=sign*(kPiD/2-1e-5); before.restorePose(p);
            p.pitch=sign*(kPiD/2+1e-5); after.restorePose(p);
            c.near(after.pitchRad(),p.pitch,1e-12,"restore keeps authored pitch");
            c.expect(dot(before.forward(),after.forward())>0.99999f,"forward continuous across pole");
            c.expect(dot(before.up(),after.up())>0.99999f,"up hemisphere continuous across pole");
            c.expect(dot(before.right(),after.right())>0.99999f,"right hemisphere continuous across pole");
        }
    });
    suite.add("camera/animated_pose_look_through_cpu_invariants", "P1", [](Check& c) {
        // Tests actual AnimationSystem + ViewportCamera primitives needed by Look-Through.
        // The Windows host's two synchronization lambdas are not part of frame_test_core.
        SceneStore scene; JobSystem jobs(2);
        const Vec3d eye{2,1,-1}; const double distance=5;
        const EntityId id=rigEntity(scene,"Pole camera",EntityKind::Camera,EntityId::invalid(),Mat4d::translation(eye));
        const Guid128 g=scene.guids()[scene.toDense(id)];
        rigLinearKeys(scene.animation(),g,AnimChannelKind::RotZ,-2,-110,2,110);
        for (double degrees : {-110.0,-100.0,-90.001,-90.0,-89.999,-70.0,0.0,70.0,89.999,90.0,90.001,100.0,110.0}) {
            const double f=degrees/55;
            scene.animation().evaluateIntoScene(scene,f); scene.evaluateHierarchy(jobs);
            const double radians=degrees*kPiD/180;
            const Mat4d world=rigWorld(scene,id);
            const Vec3d forward{std::cos(radians),std::sin(radians),0};
            const Vec3d up{-std::sin(radians),std::cos(radians),0};
            c.vec3(rigColumn(world,0),forward,1e-9,"animated Camera +X follows continuous rotation");
            c.vec3(rigColumn(world,1),up,1e-9,"animated Camera +Y follows authored up");
            c.near(world.determinant3x3(),1,1e-9,"animated Camera remains a proper rigid frame");
            CameraPoseSnapshot pose{};
            pose.target=eye+forward*distance; pose.distance=distance;
            pose.yaw=-kPiD/2; pose.pitch=-radians; pose.roll=0;
            ViewportCamera view; view.restorePose(pose); view.updateMatrices(16.0f/9.0f,{0,0,0});
            c.near(view.yawRad(),-kPiD/2,1e-12,"continuous rig yaw is not recanonicalized");
            c.near(view.pitchRad(),-radians,1e-12,"continuous rig pitch is not recanonicalized");
            c.vec3(view.positionWorld(),eye,1e-9,"view eye equals Camera world origin");
            c.vec3(rigDouble(view.forward()),forward,1e-7,"view looks down Camera +X");
            c.near(length(view.forward()),1,1e-6,"view forward stays unit at exact poles");
            c.near(length(view.right()),1,1e-6,"view right stays unit at exact poles");
            c.near(length(view.up()),1,1e-6,"view up stays unit at exact poles");
            c.near(dot(view.forward(),view.up()),0,1e-6,"view forward and up stay perpendicular");
            c.vec3(rigDouble(view.up()),up,1e-7,"view preserves Camera +Y through poles");
            c.vec3(rigDouble(view.right()),-rigColumn(world,2),1e-7,"view right equals negative Camera +Z");
            Vec3d rayOrigin{},rayDirection{};
            view.screenToWorldRay(960,540,1920,1080,rayOrigin,rayDirection);
            c.vec3(rayOrigin,eye,1e-9,"center ray originates at Camera");
            c.vec3(rayDirection,forward,1e-7,"center ray aims along animated Camera");
            Vec2f pixel{};
            c.require(view.projectWorldToScreen(eye+forward*3,1920,1080,pixel),"front point projects");
            c.near(pixel.x,960,1e-3,"forward point projects to image center X");
            c.near(pixel.y,540,1e-3,"forward point projects to image center Y");
            c.require(view.projectWorldToScreen(eye+forward*3+up*0.25,1920,1080,pixel),"Camera-up point projects");
            c.expect(pixel.y<540,"positive authored Camera-up projects above center through poles");
        }
    });
    suite.add("camera/hash_view_pose_near_pole", "P1", [](Check& c) {
        for (double pitch : {-1.58,-1.56,-1.54,0.4,1.54,1.56,1.58}) {
            CameraPoseSnapshot pose{}; pose.target={1,2,-3}; pose.yaw=0.25;
            pose.pitch=pitch; pose.distance=7; pose.roll=0;
            ViewportCamera original; original.restorePose(pose);
            const auto stored=original.toWebHashCameraArray();
            ViewportCamera loaded;
            c.require(loaded.fromHashCameraArray(stored),"decode actual 27-Float64 HASH Camera record");
            const std::string label="pitch="+std::to_string(pitch);
            c.vec3(loaded.positionWorld(),original.positionWorld(),1e-9,label+" HASH preserves camera eye");
            c.vec3(loaded.targetWorld(),original.targetWorld(),1e-9,label+" HASH preserves pivot");
            c.vec3(rigDouble(loaded.forward()),rigDouble(original.forward()),1e-7,label+" HASH preserves view direction");
        }
    });
    suite.add("camera/target_custom_pivot_stays_fixed", "P1", [](Check& c) {
        SceneStore scene; JobSystem jobs(2);
        const Mat4d local=Mat4d::trs({2,-1,3},{0.4,0.3,0.7},{1,1,1});
        const Mat4d pivot=Mat4d::translation({0.2,1.3,-0.6});
        const EntityId camera=rigEntity(scene,"Pivot camera",EntityKind::Camera,EntityId::invalid(),local,pivot);
        const EntityId target=rigTarget(scene,camera,{7,5,-2});
        scene.evaluateHierarchy(jobs);
        const Mat4d actual=rigWorld(scene,camera);
        const Vec3d expectedPivot=Mat4d::mulAffine(local,pivot).translationVec();
        const Mat4d actualPivot=Mat4d::mulAffine(actual,pivot);
        c.vec3(actualPivot.translationVec(),expectedPivot,1e-9,"camera horizon leveling preserves constrained custom pivot");
        c.near(dot(normalize(rigColumn(actualPivot,0)),normalize(rigWorld(scene,target).translationVec()-actualPivot.translationVec())),
               1,1e-9,"leveled Camera still aims at Target from its pivot");
        rigGram(c,actual,local,"camera target leveling");
    });
}



// Test-only mathematical helpers. Controls are supplied explicitly by each
// case; this does not call/reimplement the production time-inversion routine.
static Keyframe interpKey(double frame, double value, InterpMode mode,
                          bool automatic = false) {
    Keyframe k{};
    k.frame = frame;
    k.value = value;
    k.interp = mode;
    k.autoTangent = automatic;
    return k;
}

static long double interpDeCasteljau(std::array<long double, 4> p, long double u) {
    for (std::size_t remaining = 3; remaining > 0; --remaining) {
        for (std::size_t i = 0; i < remaining; ++i) {
            p[i] = (1.0L - u) * p[i] + u * p[i + 1];
        }
    }
    return p[0];
}

static void interpParametricOracle(Check& c, const AnimationTrack& track,
                                  const std::array<long double, 4>& times,
                                  const std::array<long double, 4>& values,
                                  const std::string& context, double tolerance = 2e-8) {
    for (int i = 0; i <= 128; ++i) {
        const long double u = static_cast<long double>(i) / 128.0L;
        const double time = static_cast<double>(interpDeCasteljau(times, u));
        const double value = static_cast<double>(interpDeCasteljau(values, u));
        c.near(track.evaluate(time), value, tolerance,
               context + " at parameter " + std::to_string(i) + "/128");
    }
}

static bool interpKeyEqual(const Keyframe& a, const Keyframe& b) {
    return a.frame == b.frame && a.value == b.value && a.interp == b.interp &&
           a.inTangent.x == b.inTangent.x && a.inTangent.y == b.inTangent.y &&
           a.outTangent.x == b.outTangent.x && a.outTangent.y == b.outTangent.y &&
           a.autoTangent == b.autoTangent && a.hasInTangent == b.hasInTangent &&
           a.hasOutTangent == b.hasOutTangent;
}

static EntityId interpPlaybackEntity(SceneStore& scene) {
    EntityCreateDesc d{};
    d.kind = EntityKind::Group;
    d.name = "Playback fixture";
    d.guid = Guid128::fromSeed(0x4100);
    const EntityId id = scene.createEntity(d);
    const Guid128 guid = scene.guids()[scene.toDense(id)];
    scene.animation().setKey(guid, AnimChannelKind::PosX, -100.0, -100000.0, InterpMode::Linear);
    scene.animation().setKey(guid, AnimChannelKind::PosX, 1000.0, 1000000.0, InterpMode::Linear);
    return id;
}

void addInterpolationPlaybackTests(Suite& suite) {
    suite.add("interpolation/empty-single-and-domain-boundaries", "P2", [](Check& c) {
        AnimationTrack track{};
        c.near(track.evaluate(-17.125), 0.0, 0.0, "empty scalar track returns zero");
        c.expect(!track.hasKeyNear(0.0), "empty track has no key");
        for (const auto mode : {InterpMode::Step, InterpMode::Linear, InterpMode::CubicBezier}) {
            track.keys = {interpKey(-3.125, 17.75, mode, true)};
            track.recomputeAutoTangents();
            for (double f : {-100000.0, -3.125, -0.5, 0.0, 123456.75}) {
                c.near(track.evaluate(f), 17.75, 0.0, "one key clamps every time and interpolation mode");
            }
            c.near(track.keys[0].inTangent.x, 0.0, 0.0, "one automatic key has zero incoming time");
            c.near(track.keys[0].outTangent.y, 0.0, 0.0, "one automatic key has zero outgoing slope");
        }
        track.keys = {interpKey(-5.5, -12.0, InterpMode::Linear),
                      interpKey(2.25, 19.0, InterpMode::Linear)};
        c.near(track.evaluate(-6.0), -12.0, 0.0, "clamp before first key");
        c.near(track.evaluate(3.0), 19.0, 0.0, "clamp after final key");
        c.near(track.evaluate(-5.5), -12.0, 0.0, "exact first key");
        c.near(track.evaluate(2.25), 19.0, 0.0, "exact final key");
        c.near(track.evaluate(-1.625), 3.5, 1e-13, "negative fractional midpoint");
        c.near(track.evaluate(-3.5625), -4.25, 1e-13, "fractional quarter point");
        c.expect(track.hasKeyNear(-5.75), "hasKeyNear includes tolerance boundary");
        c.expect(!track.hasKeyNear(-5.7501), "hasKeyNear rejects outside tolerance");
    });

    suite.add("interpolation/step-is-right-continuous-at-keys", "P2", [](Check& c) {
        AnimationTrack track{};
        track.keys = {interpKey(-4.75, 2.0, InterpMode::Step),
                      interpKey(-0.25, -9.0, InterpMode::Step),
                      interpKey(6.125, 14.0, InterpMode::Step)};
        for (double f : {-100.0, -4.75, -4.5, -1.0, std::nextafter(-0.25, -1.0)}) {
            c.near(track.evaluate(f), 2.0, 0.0, "Step holds the left key until the next exact key");
        }
        c.near(track.evaluate(-0.25), -9.0, 0.0, "Step switches at interior exact key");
        c.near(track.evaluate(std::nextafter(6.125, 0.0)), -9.0, 0.0, "Step holds to final key from below");
        c.near(track.evaluate(6.125), 14.0, 0.0, "Step switches at final exact key");
        for (auto nextMode : {InterpMode::Linear, InterpMode::CubicBezier}) {
            track.keys[1].interp = nextMode;
            c.near(track.evaluate(-1.0), 2.0, 0.0, "outgoing Step wins over next key's interpolation");
        }
    });

    suite.add("interpolation/cubic-independent-parametric-oracle", "P2", [](Check& c) {
        AnimationTrack track{};
        auto a = interpKey(-3.75, 2.25, InterpMode::CubicBezier);
        auto b = interpKey(11.125, 5.75, InterpMode::CubicBezier);
        a.outTangent = {4.75, 7.25};
        b.inTangent = {-4.0, -12.75};
        a.hasOutTangent = b.hasInTangent = true;
        track.keys = {a, b};
        interpParametricOracle(c, track, {-3.75L, 1.0L, 7.125L, 11.125L},
                              {2.25L, 9.5L, -7.0L, 5.75L}, "asymmetric authored cubic");
        c.expect(interpKeyEqual(track.keys[0], a) && interpKeyEqual(track.keys[1], b),
                 "evaluation never rewrites authored keys or handles");
    });

    suite.add("interpolation/mixed-linear-and-cubic-endpoints", "P2", [](Check& c) {
        AnimationTrack track{};
        auto a = interpKey(-2.0, 1.0, InterpMode::Linear);
        auto b = interpKey(10.0, 9.0, InterpMode::CubicBezier);
        a.outTangent = {3.0, 100.0}; // Linear endpoint must ignore its retained handle.
        b.inTangent = {-4.0, -2.0};
        track.keys = {a, b};
        interpParametricOracle(c, track, {-2.0L, -2.0L, 6.0L, 10.0L},
                              {1.0L, 1.0L, 7.0L, 9.0L}, "linear outgoing/cubic incoming");
        a.interp = InterpMode::CubicBezier;
        a.outTangent = {3.0, 4.0};
        b.interp = InterpMode::Linear;
        b.inTangent = {-4.0, -100.0};
        track.keys = {a, b};
        interpParametricOracle(c, track, {-2.0L, 1.0L, 10.0L, 10.0L},
                              {1.0L, 5.0L, 9.0L, 9.0L}, "cubic outgoing/linear incoming");
        a.interp = InterpMode::Linear;
        track.keys = {a, b};
        for (int i = 0; i <= 128; ++i) {
            const double u = static_cast<double>(i) / 128.0;
            c.near(track.evaluate(-2.0 + 12.0 * u), 1.0 + 8.0 * u, 1e-12,
                   "two Linear endpoints ignore both retained handles");
        }
    });

    suite.add("interpolation/monotone-time-clamping", "P2", [](Check& c) {
        AnimationTrack track{};
        auto a = interpKey(-1.0, 2.0, InterpMode::CubicBezier);
        auto b = interpKey(5.0, 14.0, InterpMode::CubicBezier);
        a.outTangent = {12.0, 18.0};
        b.inTangent = {-6.0, -12.0};
        a.hasOutTangent = b.hasInTangent = true;
        track.keys = {a, b};
        // The two time extents sum to 18 on a six-frame interval. Both
        // two-dimensional handle vectors must shrink by 1/3, preserving slope.
        interpParametricOracle(c, track, {-1.0L, 3.0L, 3.0L, 5.0L},
                              {2.0L, 8.0L, 10.0L, 14.0L}, "overlapping time handles");
        c.expect(interpKeyEqual(track.keys[0], a) && interpKeyEqual(track.keys[1], b),
                 "monotone-time clamp is evaluated without destroying authored handles");
        a.outTangent = {-7.0, 3.0};
        b.inTangent = {8.0, -4.0};
        track.keys = {a, b};
        interpParametricOracle(c, track, {-1.0L, -1.0L, 5.0L, 5.0L},
                              {2.0L, 5.0L, 10.0L, 14.0L}, "wrong-sign time extents clamp to zero");
    });

    suite.add("interpolation/auto-tangents-sort-monotonicity-and-plateaus", "P2", [](Check& c) {
        for (int variant = 0; variant < 3; ++variant) {
            const std::array<double, 6> times{-12.25, -9.0, -0.75, 0.5, 7.5, 31.75};
            const std::array<double, 6> values = variant == 0
                ? std::array<double, 6>{-9.0, -3.0, -2.0, 11.0, 11.0, 12.0}
                : variant == 1 ? std::array<double, 6>{12.0, 11.0, 11.0, -2.0, -3.0, -9.0}
                               : std::array<double, 6>{0.0, 4.0, -3.0, -3.0, 8.0, 2.0};
            AnimationTrack track{};
            for (int index : {5, 2, 0, 4, 1, 3}) {
                track.keys.push_back(interpKey(times[index], values[index], InterpMode::CubicBezier, true));
            }
            track.recomputeAutoTangents();
            for (std::size_t i = 0; i < times.size(); ++i) {
                const auto& key = track.keys[i];
                c.near(key.frame, times[i], 0.0, "automatic recomputation sorts negative/fractional frames");
                c.expect(key.inTangent.x <= 0.0 && key.outTangent.x >= 0.0,
                         "automatic time handles point toward adjacent keys");
                if (i > 0 && i + 1 < times.size()) {
                    c.near(key.inTangent.y / key.inTangent.x,
                           key.outTangent.y / key.outTangent.x, 2e-13,
                           "automatic incoming/outgoing slopes agree at a shared key");
                    const double a = values[i] - values[i - 1];
                    const double b = values[i + 1] - values[i];
                    if (a * b <= 0.0) {
                        c.near(key.inTangent.y, 0.0, 0.0, "plateau/extremum incoming slope is zero");
                        c.near(key.outTangent.y, 0.0, 0.0, "plateau/extremum outgoing slope is zero");
                    }
                }
            }
            c.near(track.keys.front().outTangent.y, 0.0, 0.0, "automatic first endpoint is flat");
            c.near(track.keys.back().inTangent.y, 0.0, 0.0, "automatic last endpoint is flat");
            for (std::size_t segment = 0; segment + 1 < times.size(); ++segment) {
                double previous = values[segment];
                for (int i = 0; i <= 128; ++i) {
                    const double f = times[segment] + (times[segment + 1] - times[segment]) * i / 128.0;
                    const double value = track.evaluate(f);
                    const double low = std::min(values[segment], values[segment + 1]);
                    const double high = std::max(values[segment], values[segment + 1]);
                    c.expect(std::isfinite(value) && value >= low - 1e-10 && value <= high + 1e-10,
                             "automatic segment stays inside its endpoint range");
                    c.expect(values[segment + 1] >= values[segment] ? value >= previous - 1e-10
                                                                  : value <= previous + 1e-10,
                             "automatic segment is monotone between adjacent keys");
                    previous = value;
                }
            }
            const auto prior = track.keys;
            track.recomputeAutoTangents();
            for (std::size_t i = 0; i < prior.size(); ++i) {
                c.expect(interpKeyEqual(track.keys[i], prior[i]), "recomputeAutoTangents is idempotent");
            }
        }
    });

    suite.add("interpolation/manual-broken-and-symmetric-handles", "P2", [](Check& c) {
        AnimationTrack track{};
        auto left = interpKey(-6.0, 0.0, InterpMode::CubicBezier, true);
        auto middle = interpKey(0.0, 4.0, InterpMode::CubicBezier);
        auto right = interpKey(9.0, 20.0, InterpMode::CubicBezier, true);
        middle.inTangent = {-2.0, -3.0};
        middle.outTangent = {2.0, 3.0};
        middle.hasInTangent = middle.hasOutTangent = true;
        track.keys = {right, middle, left};
        track.recomputeAutoTangents();
        c.expect(interpKeyEqual(track.keys[1], middle), "automatic recomputation preserves manual symmetric handles and flags");
        constexpr double h = 1e-5;
        c.near((track.evaluate(0.0) - track.evaluate(-h)) / h, 1.5, 5e-5,
               "symmetric incoming derivative");
        c.near((track.evaluate(h) - track.evaluate(0.0)) / h, 1.5, 5e-5,
               "symmetric outgoing derivative");
        middle.inTangent = {-1.0, -8.0};
        middle.outTangent = {3.0, -4.0};
        track.keys[1] = middle;
        track.recomputeAutoTangents();
        c.expect(interpKeyEqual(track.keys[1], middle), "broken incoming/outgoing handles remain independent");
        c.near((track.evaluate(0.0) - track.evaluate(-h)) / h, 8.0, 5e-4,
               "broken incoming derivative uses its own vector");
        c.near((track.evaluate(h) - track.evaluate(0.0)) / h, -4.0 / 3.0, 5e-5,
               "broken outgoing derivative uses its own vector");
    });

    suite.add("interpolation/close-fractional-keyframes", "P2", [](Check& c) {
        AnimationTrack track{};
        const double first = -0.125;
        const double last = first + 1e-4;
        track.keys = {interpKey(first, -3.0, InterpMode::Linear),
                      interpKey(last, 4.0, InterpMode::Linear)};
        const double middle = first + (last - first) * 0.5;
        c.near(track.evaluate(middle), 0.5, 1e-10, "two close Linear keys interpolate their true interval");
        for (auto& key : track.keys) { key.interp = InterpMode::CubicBezier; key.autoTangent = true; }
        track.recomputeAutoTangents();
        const long double start = first;
        const long double end = last;
        interpParametricOracle(c, track, {start, start + (end - start) / 3.0L,
                                        start + (end - start) * 2.0L / 3.0L, end},
                              {-3.0L, -3.0L, 4.0L, 4.0L}, "close automatic cubic", 3e-6);
        track.keys[0].interp = InterpMode::Step;
        c.near(track.evaluate(middle), -3.0, 0.0, "two close Step keys hold left value");
        c.near(track.evaluate(last), 4.0, 0.0, "close Step final endpoint remains exact");
    });

    suite.add("interpolation/representable-subnanoframe-segment", "P2", [](Check& c) {
        // All three times are exactly representable in binary64. Serialized
        // native tracks can contain this interval even though setKey's editing
        // tolerance normally coalesces nearby keys.
        const double delta = std::ldexp(1.0, -34);
        for (const auto mode : {InterpMode::Linear, InterpMode::CubicBezier}) {
            AnimationTrack track{};
            auto a = interpKey(0.0, 0.0, mode);
            auto b = interpKey(delta, 1.0, mode);
            a.outTangent = {delta / 3.0, 1.0 / 3.0};
            b.inTangent = {-delta / 3.0, -1.0 / 3.0};
            track.keys = {a, b};
            c.near(track.evaluate(delta / 2.0), 0.5, 1e-10,
                   "finite positive segment duration must not be replaced by an absolute epsilon");
        }
    });

    suite.add("interpolation/point-track-mode-and-boundary-matrix", "P2", [](Check& c) {
        for (bool spline : {false, true}) {
            for (auto mode : {InterpMode::Step, InterpMode::Linear, InterpMode::CubicBezier}) {
                PointDeformTrack track{};
                track.isSpline = spline;
                std::vector<Vec3f> out;
                c.expect(!track.evaluate(-1.0, out), "empty point track is not evaluable");
                const std::vector<Vec3f> a{{-2.0f, 4.0f, -6.0f}, {8.0f, -10.0f, 12.0f}};
                const std::vector<Vec3f> b{{6.0f, -4.0f, 10.0f}, {-8.0f, 6.0f, -4.0f}};
                track.keys = {{-3.25, mode, a}};
                c.require(track.evaluate(100.0, out) && out.size() == a.size(), "single point key evaluated");
                c.vec3({out[1].x, out[1].y, out[1].z}, {8.0, -10.0, 12.0}, 0.0, "single point key clamps");
                track.keys.push_back({2.75, mode, b});
                c.require(track.evaluate(-4.0, out) && out.size() == 2, "point track before first key");
                c.vec3({out[0].x, out[0].y, out[0].z}, {-2.0, 4.0, -6.0}, 0.0, "point pre-range clamp");
                c.require(track.evaluate(3.0, out) && out.size() == 2, "point track after final key");
                c.vec3({out[0].x, out[0].y, out[0].z}, {6.0, -4.0, 10.0}, 0.0, "point post-range clamp");
                c.require(track.evaluate(-0.25, out) && out.size() == 2, "point track fractional midpoint");
                // PointDeformKey exposes no tangent fields. The current native
                // ABI interprets both non-Step modes as linear position blends.
                const Vec3d expected = mode == InterpMode::Step ? Vec3d{-2.0, 4.0, -6.0}
                                                               : Vec3d{2.0, 0.0, 2.0};
                c.vec3({out[0].x, out[0].y, out[0].z}, expected, 1e-6,
                       "point Step or tangent-free non-Step interpolation");
                track.keys.back().positions.pop_back();
                c.require(track.evaluate(-0.25, out) && out.size() == 2, "mismatched topology interval remains evaluable");
                c.vec3({out[1].x, out[1].y, out[1].z}, {8.0, -10.0, 12.0}, 0.0,
                       "point-count mismatch holds the complete earlier key");
            }
        }
    });

    suite.add("interpolation/scalar-mutators-identity-replacement-and-clear", "P2", [](Check& c) {
        AnimationSystem anim{};
        const Guid128 g = Guid128::fromSeed(0x4101), other = Guid128::fromSeed(0x4102);
        anim.setKey(g, AnimChannelKind::PosX, 10.5, 4.0, InterpMode::Linear);
        anim.setKey(g, AnimChannelKind::PosX, -2.25, -5.0, InterpMode::Step);
        anim.setKey(g, AnimChannelKind::PosX, 3.0, 2.0, InterpMode::CubicBezier);
        auto* track = anim.findTrack(g, AnimChannelKind::PosX);
        c.require(track && track->keys.size() == 3, "three sorted scalar keys authored");
        c.near(track->keys.front().frame, -2.25, 0.0, "setKey sorts out-of-order negative frames");
        c.near(track->keys.back().frame, 10.5, 0.0, "setKey sorts last frame");
        anim.setKey(g, AnimChannelKind::PosX, 3.125, 7.0, InterpMode::Linear);
        track = anim.findTrack(g, AnimChannelKind::PosX);
        c.require(track && track->keys.size() == 3, "editing within documented quarter-frame tolerance replaces key");
        c.near(track->keys[1].frame, 3.125, 0.0, "replacement updates exact authored frame");
        c.near(track->keys[1].value, 7.0, 0.0, "replacement updates value");
        c.expect(anim.setKeyInterpolation(g, AnimChannelKind::PosX, 3.125, InterpMode::Step),
                 "setKeyInterpolation locates existing key");
        c.expect(track->keys[1].interp == InterpMode::Step, "setKeyInterpolation changes intended key");
        const auto revision = anim.revision();
        c.expect(!anim.setKeyInterpolation(g, AnimChannelKind::PosX, 100.0, InterpMode::Linear),
                 "missing interpolation key is rejected");
        c.expect(!anim.removeKey(g, AnimChannelKind::PosX, 100.0), "removing missing key fails");
        c.expect(anim.revision() == revision, "failed low-level edits leave revision unchanged");
        anim.setPropertyKey(g, "camera.fov", 0.0, 65.0);
        anim.setPropertyKey(g, "light.radius", 0.0, 4.0);
        anim.setPropertyKey(other, "camera.fov", 0.0, 80.0);
        c.require(anim.findTrack(g, AnimChannelKind::CustomProperty, "camera.fov") != nullptr, "first custom path found");
        c.require(anim.findTrack(g, AnimChannelKind::CustomProperty, "light.radius") != nullptr, "second custom path found");
        c.require(anim.findTrack(other, AnimChannelKind::CustomProperty, "camera.fov") != nullptr,
                  "unrelated target property exists before sampling");
        c.near(anim.findTrack(other, AnimChannelKind::CustomProperty, "camera.fov")->evaluate(0.0),
               80.0, 0.0, "custom path lookup includes target identity");
        c.expect(anim.findTrack(g, AnimChannelKind::CustomProperty, "unrelated") == nullptr,
                 "different custom paths do not alias");
        c.expect(anim.removeKey(g, AnimChannelKind::CustomProperty, 0.0, 0.0, "light.radius"),
                 "removeKey can select one custom property");
        c.expect(anim.findTrack(g, AnimChannelKind::CustomProperty, "light.radius") == nullptr,
                 "last removed scalar key prunes empty track");
        anim.setPointDeformKey(g, false, 0.0, {{0.0f, 0.0f, 0.0f}});
        anim.setPointDeformKey(g, true, 0.0, {{1.0f, 0.0f, 0.0f}});
        anim.setPointDeformKey(other, false, 0.0, {{2.0f, 0.0f, 0.0f}});
        anim.removeAllTracksFor(g);
        c.expect(anim.tracks().size() == 1 && anim.tracks().front().targetGuid == other,
                 "removeAllTracksFor keeps unrelated scalar target");
        c.expect(anim.pointTracks().size() == 1 && anim.pointTracks().front().targetGuid == other,
                 "removeAllTracksFor removes polygon and spline tracks only for target");
        anim.timeline() = {24.0, -10.0, 20.0, -3.5, true, false, true};
        const auto beforeClear = anim.revision();
        anim.clear();
        c.expect(!anim.hasTracks() && anim.revision() > beforeClear, "clear removes every track and invalidates revision");
        const auto& tl = anim.timeline();
        c.expect(tl.fps == 60.0 && tl.startFrame == 0.0 && tl.endFrame == 240.0 && tl.currentFrame == 0.0 &&
                 !tl.playing && tl.loop && !tl.autoKey, "clear restores timeline defaults");
    });

    suite.add("interpolation/scalar-finite-input-admission", "P1", [](Check& c) {
        AnimationSystem anim{};
        const Guid128 g = Guid128::fromSeed(0x4103);
        const double nan = std::numeric_limits<double>::quiet_NaN();
        const double inf = std::numeric_limits<double>::infinity();
        const auto initialRevision = anim.revision();
        anim.setKey({}, AnimChannelKind::PosX, 0.0, 1.0);
        for (double invalid : {nan, inf, -inf}) {
            anim.setKey(g, AnimChannelKind::PosX, invalid, 1.0);
            anim.setKey(g, AnimChannelKind::PosX, 0.0, invalid);
        }
        c.expect(!anim.hasTracks() && anim.revision() == initialRevision,
                 "invalid GUID and nonfinite scalar key/time are rejected before mutation");
        anim.setKey(g, AnimChannelKind::PosX, -0.5, 2.0);
        const auto revision = anim.revision();
        const auto key = anim.tracks().front().keys.front();
        anim.setKey(g, AnimChannelKind::PosX, -0.5, nan);
        c.expect(anim.revision() == revision && interpKeyEqual(anim.tracks().front().keys.front(), key),
                 "nonfinite replacement preserves prior scalar authoring exactly");
    });

    suite.add("interpolation/point-finite-input-admission", "P1", [](Check& c) {
        const Guid128 g = Guid128::fromSeed(0x4104);
        for (bool spline : {false, true}) {
            for (double invalid : {std::numeric_limits<double>::quiet_NaN(),
                                   std::numeric_limits<double>::infinity(),
                                  -std::numeric_limits<double>::infinity()}) {
                AnimationSystem anim{};
                const auto revision = anim.revision();
                anim.setPointDeformKey(g, spline, invalid, {{1.0f, 2.0f, 3.0f}});
                c.expect(!anim.hasTracks() && anim.revision() == revision,
                         "nonfinite point-key frame must reject before authoring mutation");
            }
            for (float invalid : {std::numeric_limits<float>::quiet_NaN(),
                                  std::numeric_limits<float>::infinity(),
                                 -std::numeric_limits<float>::infinity()}) {
                AnimationSystem anim{};
                const auto revision = anim.revision();
                anim.setPointDeformKey(g, spline, -0.5, {{1.0f, invalid, 3.0f}});
                c.expect(!anim.hasTracks() && anim.revision() == revision,
                         "nonfinite point coordinate must reject before authoring mutation");
            }
        }
    });

    suite.add("playback/fps-negative-range-loop-and-stop", "P2", [](Check& c) {
        SceneStore scene;
        const EntityId id = interpPlaybackEntity(scene);
        auto& anim = scene.animation();
        auto& tl = anim.timeline();
        tl = {24.0, -10.5, 17.5, -5.5, false, true, false};
        c.expect(!anim.advancePlayback(scene, 0.125), "paused playback does not evaluate");
        c.near(tl.currentFrame, -5.5, 0.0, "paused playhead is unchanged");
        tl.playing = true;
        c.expect(anim.advancePlayback(scene, 0.125), "running playback evaluates animated entity");
        c.near(tl.currentFrame, -5.0, 0.0, "delayed tick advances one frame from nearest frame");
        c.near(scene.localTransforms()[scene.toDense(id)].m[12], -5.0, 1e-12, "one fixed step evaluated");
        tl.fps = 60.0;
        anim.resetPlaybackClock();
        c.expect(!anim.advancePlayback(scene, 0.01), "short tick waits for the new frame period");
        c.expect(anim.advancePlayback(scene, 0.01), "accumulated ticks advance one frame");
        c.near(tl.currentFrame, -4.0, 0.0, "fractional seconds do not skip simulation frames");
        c.expect(anim.tracks().front().keys[0].frame == -100.0 && anim.tracks().front().keys[1].frame == 1000.0,
                 "fps changes do not rewrite keyframe times");
        tl.fps = 1.0;
        anim.resetPlaybackClock();
        tl.currentFrame = 16.5;
        anim.advancePlayback(scene, 1.0);
        c.near(tl.currentFrame, 17.5, 0.0, "inclusive end frame is evaluated before loop wrapping");
        c.expect(tl.playing, "looped playback remains playing at exact end");
        c.expect(!anim.advancePlayback(scene, 0.25), "last frame stays for the full period");
        anim.advancePlayback(scene, 0.75);
        c.near(tl.currentFrame, -10.5, 0.0, "loop returns to the authored start frame");
        c.expect(anim.lastAdvanceWrappedLoop(), "loop transition reported");
        anim.advancePlayback(scene, 28.0 * 13.0 + 3.125);
        c.near(tl.currentFrame, -10.0, 0.0, "long stalls advance a single frame");
        tl.currentFrame = 17.0;
        tl.loop = false;
        anim.advancePlayback(scene, 3.0);
        c.near(tl.currentFrame, 17.5, 0.0, "nonloop playback clamps at end");
        c.near(scene.localTransforms()[scene.toDense(id)].m[12], 17.5, 1e-12,
               "nonloop playback evaluates final scene before stopping");
        anim.advancePlayback(scene, 1.0);
        c.expect(!tl.playing, "nonloop playback stops after displaying the final frame");
        c.expect(!anim.advancePlayback(scene, 100.0), "stopped playback remains idle");
        c.near(tl.currentFrame, 17.5, 0.0, "stopped playback preserves final frame");
    });

    suite.add("playback/authored-range-and-fps-updates", "P2", [](Check& c) {
        SceneStore scene;
        interpPlaybackEntity(scene);
        auto& tl = scene.animation().timeline();
        tl.currentFrame = -2.5;
        tl.startFrame = -8.5;
        tl.endFrame = 3.25;
        tl.fps = 48.0;
        c.near(tl.startFrame, -8.5, 0.0, "range start updated");
        c.near(tl.endFrame, 3.25, 0.0, "range end updated");
        c.near(tl.fps, 48.0, 0.0, "fps updated");
        c.near(tl.currentFrame, -2.5, 0.0, "in-range playhead survives range edit");
        tl.playing = true;
        tl.loop = true;
        scene.animation().advancePlayback(scene, 0.125);
        c.near(tl.currentFrame, -2.0, 0.0, "a late tick advances just one rounded frame");
        tl.currentFrame = 4.0;
        scene.animation().advancePlayback(scene, 1.0 / tl.fps);
        c.near(tl.currentFrame, tl.startFrame, 0.0, "a tick past the last frame wraps to the authored start");
        for (const f64 fps : {1.0, 240.0}) {
            tl.fps = fps;
            tl.currentFrame = 0;
            scene.animation().advancePlayback(scene, 1.0 / fps);
            c.near(tl.currentFrame, 1.0, 1e-12, "one frame at the authored playback rate");
        }
    });

    suite.add("playback/retired-setRange-cannot-mutate-timeline", "P2", [](Check& c) {
        SceneStore scene;
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, scene);
        auto& tl = scene.animation().timeline();
        tl.startFrame = -5.0;
        tl.endFrame = 5.0;
        tl.currentFrame = 0.0;
        const auto result = bus.dispatch("anim.setRange", {{"startFrame", 10.25}});
        c.expect(!result.ok && !bus.hasCommand("anim.setRange"), "removed range command cannot mutate the timeline");
        c.expect(tl.startFrame == -5.0 && tl.endFrame == 5.0 && tl.currentFrame == 0.0,
                 "a rejected range update must leave timeline unchanged");
    });

    suite.add("playback/scalar-key-navigation-wrap-and-filter", "P2", [](Check& c) {
        AnimationSystem anim;
        const Guid128 g = Guid128::fromSeed(0x4105), other = Guid128::fromSeed(0x4106);
        anim.timeline().startFrame = -20.0;
        anim.timeline().endFrame = 50.0;
        c.near(anim.findNextKeyFrame(0.0), 50.0, 0.0, "empty key navigation falls back to end");
        c.near(anim.findPrevKeyFrame(0.0), -20.0, 0.0, "empty key navigation falls back to start");
        anim.setKey(g, AnimChannelKind::PosX, -4.5, 1.0);
        anim.setKey(g, AnimChannelKind::PosX, 3.25, 2.0);
        anim.setKey(g, AnimChannelKind::RotY, 3.25, 20.0);
        anim.setKey(other, AnimChannelKind::PosX, 12.5, 3.0);
        const auto frames = anim.collectKeyFrames();
        c.expect(frames == std::vector<double>{-4.5, 3.25, 12.5}, "timeline navigation unifies identical scalar times");
        c.expect(anim.collectKeyFrames(g) == std::vector<double>{-4.5, 3.25}, "timeline filter isolates one target");
        c.near(anim.findNextKeyFrame(-4.5, g), 3.25, 0.0, "next key after negative key");
        c.near(anim.findPrevKeyFrame(3.25, g), -4.5, 0.0, "previous key before fractional key");
        c.near(anim.findNextKeyFrame(20.0), -4.5, 0.0, "next navigation wraps to earliest key");
        c.near(anim.findPrevKeyFrame(-20.0), 12.5, 0.0, "previous navigation wraps to latest key");
    });

    suite.add("playback/navigation-retains-distinct-quarter-frame-keys", "P2", [](Check& c) {
        AnimationSystem anim;
        const Guid128 g = Guid128::fromSeed(0x4107);
        anim.setKey(g, AnimChannelKind::PosX, -0.25, 1.0);
        anim.setKey(g, AnimChannelKind::PosX, 0.0, 2.0);
        c.require(anim.tracks().size() == 1 && anim.tracks().front().keys.size() == 2,
                  "setKey admits distinct keys separated by exactly 0.25 frame");
        c.expect(anim.collectKeyFrames(g) == std::vector<double>{-0.25, 0.0},
                 "every distinct admitted key remains represented in timeline navigation");
    });

    suite.add("playback/navigation-includes-point-deformation-keys", "P2", [](Check& c) {
        AnimationSystem anim;
        const Guid128 polygon = Guid128::fromSeed(0x4108), spline = Guid128::fromSeed(0x4109);
        anim.setPointDeformKey(polygon, false, -2.25, {{1.0f, 2.0f, 3.0f}});
        anim.setPointDeformKey(polygon, false, 1.5, {{2.0f, 3.0f, 4.0f}});
        anim.setPointDeformKey(spline, true, 4.75, {{3.0f, 4.0f, 5.0f}});
        c.expect(anim.collectKeyFrames() == std::vector<double>{-2.25, 1.5, 4.75},
                 "timeline navigation includes polygon and spline PointDeform keys");
        c.expect(anim.collectKeyFrames(polygon) == std::vector<double>{-2.25, 1.5},
                 "PointDeform timeline navigation honors target filter");
        c.near(anim.findNextKeyFrame(-2.25, polygon), 1.5, 0.0, "next PointDeform key is navigable");
        c.near(anim.findPrevKeyFrame(1.5, polygon), -2.25, 0.0, "previous PointDeform key is navigable");
    });
}

void addBulkHistoryTests(Suite& suite) {
    for (auto kind : {EntityKind::Group,EntityKind::Light,EntityKind::Extrude}) {
        suite.add("history/entity-psr-capture-delete/" + std::string(entityKindBadge(kind)), "P1", [=](Check& c) {
            SceneStore s;
            const EntityId id=channelEntity(s,kind);
            const Guid128 g=ownerGuid(s,id);
            auto& a=s.animation();
            const Vec3d p0{1.25,-2,3}, r0{0.1,-0.2,0.3}, z0{0.7,1.3,1.9};
            const Vec3d p1{5.75,4,-3}, r1{0.5,0.2,-0.1}, z1{1.7,2.3,0.9};
            const Mat4d pivot=Mat4d::trs({0.4,-0.3,0.2},{0.1,0.2,-0.1},{1,1,1});
            s.setLocalPivot(id,pivot);
            const Mat4d first=Mat4d::trs(p0,r0,z0), last=Mat4d::trs(p1,r1,z1);
            s.setLocalTransform(id,first);
            if (kind==EntityKind::Light) {auto p=*s.lightParams(id);p.intensity=2;s.setLightParams(id,p);}
            if (kind==EntityKind::Extrude) {auto p=*s.extrudeParams(id);p.depth=2;s.setExtrudeParams(id,p);}
            c.require(a.setEntityPsrKeysWithUndo(s,id,-7.25,InterpMode::Linear),"capture first entity key");
            const auto one=a.tracks();
            c.expect(one.size()==(kind==EntityKind::Group ? 9u : 10u),"bulk capture includes nine axes plus supported owner parameter");
            s.setLocalTransform(id,last);
            if (kind==EntityKind::Light) {auto p=*s.lightParams(id);p.intensity=8;s.setLightParams(id,p);}
            if (kind==EntityKind::Extrude) {auto p=*s.extrudeParams(id);p.depth=8;s.setExtrudeParams(id,p);}
            c.require(a.setEntityPsrKeysWithUndo(s,id,21.5,InterpMode::Linear),"capture second entity key");
            const auto two=a.tracks();
            const double mid=(-7.25+21.5)/2;
            a.timeline().currentFrame=mid;
            c.require(a.evaluateIntoScene(s,mid),"evaluate captured entity keys");
            const Mat4d expected=Mat4d::trs((p0+p1)*0.5,(r0+r1)*0.5,(z0+z1)*0.5);
            c.mat(s.localTransforms()[s.toDense(id)],expected,1e-10,"bulk PSR capture interpolates all local axes");
            if (kind==EntityKind::Light)c.near(s.lightParams(id)->intensity,5,0,"bulk capture includes LightIntensity");
            if (kind==EntityKind::Extrude)c.near(s.extrudeParams(id)->depth,5,0,"bulk capture includes ExtrudeDepth");
            c.mat(s.localPivots()[s.toDense(id)],pivot,0,"bulk capture keeps separate custom pivot");
            c.require(s.undo(),"undo second entity key in one action");
            histSameTracks(c,a,one,"bulk key undo");
            c.mat(s.localTransforms()[s.toDense(id)],first,1e-10,"remaining single key clamps at current playhead");
            c.near(a.timeline().currentFrame,mid,0,"bulk undo keeps playhead");
            c.require(s.redo(),"redo all entity channels in one action");
            histSameTracks(c,a,two,"bulk key redo");
            c.mat(s.localTransforms()[s.toDense(id)],expected,1e-10,"bulk redo evaluates current playhead");
            c.require(a.deleteEntityKeysAtFrameWithUndo(s,id,21.5),"delete all entity channels at one frame");
            const auto removed=a.tracks();
            for(const auto& track:removed) {
                c.require(track.targetGuid==g && track.keys.size()==1,"one original key remains per entity channel");
                c.near(track.keys.front().frame,-7.25,0,"correct negative frame retained");
            }
            c.require(s.undo(),"undo bulk key delete");
            histSameTracks(c,a,two,"bulk delete undo restores all handles");
            c.require(s.redo(),"redo bulk key delete");
            histSameTracks(c,a,removed,"bulk delete redo exact state");
            c.near(a.timeline().currentFrame,mid,0,"bulk delete undo/redo keeps playhead");
            const auto depth=s.undoDepth();
            c.expect(!a.deleteEntityKeysAtFrameWithUndo(s,id,100),"missing entity keys are not deleted");
            c.expect(s.undoDepth()==depth,"failed bulk delete creates no history");
        });
    }
    suite.add("history/unrelated-undo-keeps-animated-camera-rig", "P1", [](Check& c) {
        SceneStore s; JobSystem jobs(1);
        const EntityId parent=rigEntity(s,"Animated camera parent",EntityKind::Group,EntityId::invalid(),rigStretch());
        const EntityId camera=rigEntity(s,"Camera",EntityKind::Camera,parent,Mat4d::translation({1,2,-3}));
        const EntityId unrelated=rigEntity(s,"Unrelated owner");
        auto& a=s.animation();
        rigLinearKeys(a,ownerGuid(s,parent),AnimChannelKind::PosX,-10,-2,30,6);
        rigLinearKeys(a,ownerGuid(s,camera),AnimChannelKind::RotZ,-10,-20,30,60);
        c.require(s.setNameWithUndo(unrelated,"Renamed"),"unrelated history action");
        a.timeline().currentFrame=-3.125;
        a.evaluateIntoScene(s,a.timeline().currentFrame);s.evaluateHierarchy(jobs);
        const Mat4d beforeUndo=rigWorld(s,camera);
        c.require(s.undo(),"undo unrelated name change");s.evaluateHierarchy(jobs);
        c.near(a.timeline().currentFrame,-3.125,0,"camera history undo leaves fractional negative playhead");
        c.mat(rigWorld(s,camera),beforeUndo,1e-10,"animated Camera stays at current pose after unrelated undo");
        a.timeline().currentFrame=17.375;
        a.evaluateIntoScene(s,a.timeline().currentFrame);s.evaluateHierarchy(jobs);
        const Mat4d beforeRedo=rigWorld(s,camera);
        c.require(s.redo(),"redo unrelated name change");s.evaluateHierarchy(jobs);
        c.near(a.timeline().currentFrame,17.375,0,"camera history redo leaves subsequently moved playhead");
        c.mat(rigWorld(s,camera),beforeRedo,1e-10,"animated Camera stays at current pose after unrelated redo");
    });
}

} // namespace w4c

int main(int argc, char** argv) {
    using namespace w4c;
    try {
        Suite suite;
        addChannelTests(suite);
        addPointApplicationTests(suite);
        addHistoryHashTests(suite);
        addRigCameraTests(suite);
        addInterpolationPlaybackTests(suite);
        addBulkHistoryTests(suite);
        std::string caseFilter, groupFilter;
        bool json = false, list = false;
        for (int i = 1; i < argc; ++i) {
            const std::string arg = argv[i];
            if (arg == "--json") json = true;
            else if (arg == "--list") list = true;
            else if (arg.starts_with("--case=") && caseFilter.empty() && arg.size() > 7) caseFilter = arg.substr(7);
            else if (arg.starts_with("--group=") && groupFilter.empty() && arg.size() > 8) groupFilter = arg.substr(8);
            else if (arg == "--help") {
                std::cout << "Frame CPU animation/rigging matrix\n"
                             "  --list                 list stable case IDs/names without executing\n"
                             "  --case=<ID|exact-name>  select one 1-based numeric ID or exact name\n"
                             "  --group=<prefix>       select the name segment before '/'\n"
                             "  --json                 emit one structured JSON result\n"
                             "Exit codes: 0 pass, 1 active conformance failure, 2 invalid selection/arguments.\n";
                return 0;
            } else {
                std::cerr << "Invalid argument: " << arg << '\n';
                return 2;
            }
        }
        struct Result { size_t id; const TestCase* test; Check check; };
        std::vector<Result> results;
        for (size_t i = 0; i < suite.cases.size(); ++i) {
            const auto& test = suite.cases[i];
            if (!caseFilter.empty() && caseFilter != std::to_string(i + 1) && caseFilter != test.name) continue;
            if (!groupFilter.empty() && test.name.substr(0, test.name.find('/')) != groupFilter) continue;
            results.push_back({i+1, &test, {}});
        }
        if (results.empty()) {
            std::cerr << "No case matches the requested selection. Use --list.\n";
            return 2;
        }
        if (list) {
            if (json) std::cout << '[';
            for (size_t i = 0; i < results.size(); ++i) {
                const auto& r = results[i];
                if (json) {
                    if (i) std::cout << ',';
                    std::cout << "{\"id\":" << r.id << ",\"priority\":" << jsonString(r.test->priority)
                              << ",\"name\":" << jsonString(r.test->name) << '}';
                } else std::cout << r.id << '\t' << r.test->priority << '\t' << r.test->name << '\n';
            }
            if (json) std::cout << "]\n";
            return 0;
        }
        const auto started = std::chrono::steady_clock::now();
        size_t failedCases = 0, assertions = 0, failedAssertions = 0;
        for (auto& r : results) {
            try { r.test->fn(r.check); }
            catch (const SetupFailure&) {} // require() already recorded the failure.
            catch (const std::exception& e) { r.check.expect(false, std::string("unexpected exception: ") + e.what()); }
            catch (...) { r.check.expect(false, "unexpected non-standard exception"); }
            if (r.check.assertions == 0) r.check.expect(false, "empty case cannot pass");
            assertions += r.check.assertions;
            failedAssertions += r.check.failures;
            failedCases += r.check.failures != 0;
            if (!json) {
                std::cout << (r.check.failures ? "FAIL " : "PASS ") << r.id << ' ' << r.test->name
                          << " assertions=" << r.check.assertions << " failed=" << r.check.failures << '\n';
                for (const auto& detail : r.check.details) std::cout << "  " << r.test->priority << " " << detail << '\n';
                if (r.check.failures > r.check.details.size())
                    std::cout << "  ... " << r.check.failures-r.check.details.size() << " more failed comparisons counted\n";
                std::cout.flush();
            }
        }
        const double elapsedMs = std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count();
        if (json) {
            std::cout << "{\"suite\":\"pro-w4c-animation-rigging\",\"scope\":\"frame_test_core CPU\","
                      << "\"cases\":" << results.size() << ",\"passed\":" << results.size()-failedCases
                      << ",\"failed\":" << failedCases << ",\"assertions\":" << assertions
                      << ",\"failedAssertions\":" << failedAssertions << ",\"elapsedMs\":" << elapsedMs
                      << ",\"results\":[";
            for (size_t i = 0; i < results.size(); ++i) {
                const auto& r = results[i];
                if (i) std::cout << ',';
                std::cout << "{\"id\":" << r.id << ",\"name\":" << jsonString(r.test->name)
                          << ",\"priority\":" << jsonString(r.test->priority)
                          << ",\"status\":" << jsonString(r.check.failures ? "FAIL" : "PASS")
                          << ",\"assertions\":" << r.check.assertions << ",\"failures\":" << r.check.failures
                          << ",\"detailsTruncated\":" << (r.check.failures > r.check.details.size() ? "true" : "false")
                          << ",\"details\":[";
                for (size_t j = 0; j < r.check.details.size(); ++j) {
                    if (j) std::cout << ',';
                    std::cout << jsonString(r.check.details[j]);
                }
                std::cout << "]}";
            }
            std::cout << "]}\n";
        } else {
            std::cout << "TOTAL cases=" << results.size() << " passed=" << results.size()-failedCases
                      << " failed=" << failedCases << " assertions=" << assertions
                      << " failedAssertions=" << failedAssertions << " elapsedMs=" << elapsedMs << '\n';
        }
        return failedCases ? 1 : 0;
    } catch (const std::exception& e) {
        std::cerr << "Suite setup error: " << e.what() << '\n';
        return 2;
    }
}

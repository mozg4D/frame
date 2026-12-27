#include "editor/scene_creation.hpp"
#include "geometry/spline_edit.hpp"

#include <algorithm>
#include <utility>
#include <unordered_set>

namespace frame::editor {
namespace {

// Match index.html splineCreationFrame() / splineCreationPivot() for Native ViewKind:
// 0=Perspective (XZ + compensating pivot), 1=Top (XZ), 2=Front (YZ), 3=Right (XY).
void splineCreationFrameAndPivot(u32 viewKindRaw, SceneFrame& local, SceneFrame& pivot) {
    Mat4d outLocal{}, outPivot{};
    if (viewKindRaw == 2u) {
        // Front (+X view, YZ plane): col0=(0,0,-1), col1=(0,1,0), col2=(1,0,0)
        outLocal.m[0] = 0.0; outLocal.m[2] = -1.0;
        outLocal.m[8] = 1.0; outLocal.m[10] = 0.0;
    } else if (viewKindRaw != 3u) {
        // Perspective (0) & Top (1) -> XZ plane: col0=(1,0,0), col1=(0,0,1), col2=(0,-1,0)
        outLocal.m[5] = 0.0; outLocal.m[6]  = 1.0;
        outLocal.m[9] = -1.0; outLocal.m[10] = 0.0;
        if (viewKindRaw == 0u) {
            outPivot = Mat4d::inverseAffine(outLocal);
        }
    }
    local = outLocal;
    pivot = outPivot;
}

// Explicit sources determine generator order. They are never a temporary
// selection, since creation must journal the user's original focus and IDs.
// When auto-wrapping selected roots under an explicit parent, never steal
// that parent or any of its ancestors into the new child generator (C-141).
std::vector<EntityId> generatorInputs(const SceneStore& scene,
                                      std::span<const EntityId> inputs,
                                      bool explicitInputs = false,
                                      EntityId parent = EntityId::invalid()) {
    if (!explicitInputs && inputs.empty()) {
        std::vector<EntityId> roots = scene.selectedRoots();
        if (parent.isValid()) {
            std::erase_if(roots, [&](EntityId r) {
                return r == parent || scene.isAncestorOf(r, parent);
            });
        }
        return roots;
    }
    std::vector<EntityId> roots;
    std::unordered_set<u32> seen;
    roots.reserve(inputs.size());
    for (const auto id : inputs)
        if (scene.isAlive(id) && seen.insert(id.raw).second) roots.push_back(id);
    return roots;
}

CommandResult wrapChildren(SceneStore& scene, EntityCreateDesc& d, std::span<const EntityId> children,
                           const std::string& label, bool markCad = true, EntityId parent = EntityId::invalid()) {
    if (parent.isValid() && !scene.isAlive(parent)) return {false, "Parent entity not alive"};
    d.parent = parent;
    auto beforeSelection = scene.captureSelection();
    const EntityId owner = scene.createEntity(d, SceneStore::Insert::Front);
    const Guid128 parentGuid = scene.guids()[scene.toDense(owner)];
    HistoryEntry hist{};
    hist.label = "Create " + label;
    hist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(owner)});
    for (EntityId child : children) {
        if (!scene.isAlive(child) || child == owner || scene.isAncestorOf(child, owner)) continue;
        const u32 slot = scene.toDense(child);
        const auto oldParent = scene.parentSlots()[slot];
        const Guid128 oldGuid = oldParent != kInvalidU32 ? scene.guids()[oldParent] : Guid128{};
        const Guid128 guid = scene.guids()[slot];
        const auto local = scene.localFrames()[slot];
        if (scene.reparentEntity(child, owner, true, false)) {
            hist.ops.push_back(HistoryReparentOp{guid, oldGuid, parentGuid, local, scene.localFrames()[scene.toDense(child)]});
        }
    }
    if (markCad) scene.markCadDirty();
    commitCreationWithSelection(scene, std::move(hist), owner, std::move(beforeSelection));
    return {true, "Created " + d.name, owner};
}

} // namespace

CommandResult createSolid(SceneStore& scene, const std::string& t, EntityId parent) {
    if (parent.isValid() && !scene.isAlive(parent)) return {false, "Invalid solid parent"};
    EntityCreateDesc d{};
    d.kind = EntityKind::ParamSolid;
    d.parent = parent;
    auto& ps = d.paramSolidDesc;
    ps.unitScale = 0.001;
    ps.approxAngleDeg = 10.0;
    if (t == "cube") {
        ps.shape = SplineShapeType::Cube;
        ps.sizeX = 0.1;
        ps.sizeY = 0.1;
        ps.sizeZ = 0.1;
        d.name = "Cube";
    } else if (t == "cylinder") {
        ps.shape = SplineShapeType::Cylinder;
        ps.diameter = 0.1;
        ps.height   = 0.1;
        d.name = "Cylinder";
    } else if (t == "tube") {
        ps.shape = SplineShapeType::Tube;
        ps.outerDiameter = 0.1;
        ps.innerDiameter = 0.05;
        ps.height        = 0.1;
        d.name = "Tube";
    } else if (t == "sphere") {
        ps.shape = SplineShapeType::Sphere;
        ps.diameter = 0.1;
        d.name = "Sphere";
    } else if (t == "capsule") {
        ps.shape = SplineShapeType::Capsule;
        ps.diameter    = 0.1;
        ps.height      = 0.1;
        ps.totalHeight = ps.height + ps.diameter;
        d.name = "Capsule";
    } else if (t == "nut" || t == "washer" || t == "bolt") {
        ps.approxAngleDeg = 20.0;
        ps.hardwareSize = "M6";
        if (t == "nut") {
            ps.shape = SplineShapeType::Nut;
            ps.hardwareType = "regular";
        } else if (t == "washer") {
            ps.shape = SplineShapeType::Washer;
            ps.hardwareType = "DIN 125";
        } else {
            ps.shape = SplineShapeType::Bolt;
            ps.hardwareType = "DIN 912";
            ps.boltLength   = 0.02;
        }
        parametric::clampHardwareToCatalogue(ps);
        d.name = parametric::hardwareAutoName(ps);
    } else {
        return {false, "Unknown parametric solid type: " + t};
    }
    d.materialId = kInvalidU32;
    d.colorRgba8 = packRgba8(128, 128, 128, 255);
    const EntityId id = createSelectedEntityWithUndo(scene, d, "Create " + d.name);
    scene.markCadDirty();
    return {true, "Created " + d.name, id};
}

CommandResult createProfile(SceneStore& scene, const std::string& t, u32 viewKindRaw, const std::string& text) {
    EntityCreateDesc d{};
    d.kind = EntityKind::ParamSpline;
    auto& ps = d.paramSplineDesc;
    ps.unitScale = 0.001;
    ps.approxAngleDeg = 10.0;
    if (t == "square") {
        ps.shape = SplineShapeType::Square;
        ps.side1 = 0.1;
        ps.side2 = ps.side1;
        d.name = "Square";
    } else if (t == "circle") {
        ps.shape = SplineShapeType::Circle;
        ps.diameter = 0.1;
        d.name = "Circle";
    } else if (t == "polyhedron" || t == "ngon") {
        ps.shape = SplineShapeType::Polyhedron;
        ps.faces = 6u;
        ps.diameter = 0.1;
        d.name = "Polyhedron";
    } else if (t == "text") {
        ps.shape = SplineShapeType::Text;
        ps.text = text;
        ps.textHeight = 0.1;
        d.name = "Text";
    } else if (t == "helix") {
        ps.shape = SplineShapeType::Helix;
        ps.startDiameter = 0.02;
        ps.endDiameter   = ps.startDiameter;
        ps.pitch         = 0.01;
        ps.turns         = 5.0;
        d.name = "Helix";
    } else if (t == "gear") {
        ps.shape = SplineShapeType::Gear;
        ps.teeth        = 20u;
        ps.moduleMm     = 2.0;
        ps.boreDiameter = 0.005;
        d.name = "Gear";
    } else if (t == "pulley") {
        ps.shape = SplineShapeType::Pulley;
        ps.teeth         = 20u;
        ps.pulleyProfile = "GT2";
        ps.boreDiameter  = 0.005;
        d.name = "Pulley";
    } else {
        return {false, "Unknown parametric spline type: " + t};
    }
    splineCreationFrameAndPivot(viewKindRaw, d.local, d.pivot);
    d.materialId = kInvalidU32;
    d.colorRgba8 = packRgba8(128, 128, 128, 255);
    const EntityId id = createSelectedEntityWithUndo(scene, d, "Create " + d.name);
    scene.markCadDirty();
    return {true, "Created " + d.name, id};
}

CommandResult createEditableSpline(SceneStore& scene, std::string_view kind, u32 viewKindRaw) {
    EntityCreateDesc d{};
    d.kind = EntityKind::Spline;
    if (kind == "arc") {
        d.name = "ArcSpline";
        d.splineData.cage = spline_edit::makeArcSpline(1.0, 0.0, 180.0, 2);
    } else if (kind == "hole") {
        d.name = "HollowProfile";
        d.splineData.cage = spline_edit::makeSplineWithHole(1.1, 0.45, 2);
    } else {
        d.name = "CircleSpline";
        d.splineData.cage = spline_edit::makeCircleSpline(0.9, 2);
    }
    splineCreationFrameAndPivot(viewKindRaw, d.local, d.pivot);
    d.localSphere = spline_edit::computeCageSphere(d.splineData.cage);
    d.colorRgba8  = packRgba8(128, 128, 128, 255);
    const EntityId id = createSelectedEntityWithUndo(scene, d, "Create " + d.name);
    return {true, "Created " + d.name, id};
}

CommandResult createProfileGenerator(SceneStore& scene, EntityKind kind,
                                     std::optional<std::span<const EntityId>> inputs,
                                     f64 depth, f64 bevelSize, EntityId parent) {
    EntityCreateDesc d{};
    d.kind = kind;
    switch (kind) {
    case EntityKind::Extrude:
        d.name = "Extrude";
        d.extrudeParams.depth = depth;
        d.extrudeParams.bevelSize = bevelSize;
        break;
    case EntityKind::Lathe:
        d.name = "Lathe";
        d.latheParams.angleDeg = 360.0;
        break;
    case EntityKind::Sweep:
        d.name = "Sweep";
        break;
    default: return {false, "Invalid profile generator"};
    }
    d.colorRgba8 = packRgba8(128, 128, 128, 255);
    if (inputs) {
        for (EntityId child : *inputs) {
            if (!scene.isAlive(child)) return {false, "Input entity not alive"};
        }
        return wrapChildren(scene, d, *inputs, d.name, true, parent);
    }
    std::vector<EntityId> children;
    for (EntityId child : scene.selectedRoots()) {
        if (!scene.isAlive(child)) continue;
        if (parent.isValid() && (child == parent || scene.isAncestorOf(child, parent))) continue;
        const auto childKind = scene.kinds()[scene.toDense(child)];
        if (childKind != EntityKind::Spline && childKind != EntityKind::ParamSpline && childKind != EntityKind::Instance) continue;
        children.push_back(child);
        if (d.kind == EntityKind::Sweep && children.size() == 2) break;
    }
    return wrapChildren(scene, d, children, d.name, true, parent);
}

CommandResult createPatch(SceneStore& scene, const SplinePatchParams& params,
                          std::span<const EntityId> inputs, EntityId parent, bool explicitInputs) {
    const auto roots = generatorInputs(scene, inputs, explicitInputs, parent);
    std::vector<EntityId> splineKids;
    for (EntityId r : roots) {
        if (!scene.isAlive(r)) continue;
        const EntityKind rk = scene.kinds()[scene.toDense(r)];
        if (rk == EntityKind::Spline || rk == EntityKind::ParamSpline) splineKids.push_back(r);
    }
    EntityCreateDesc d{};
    d.name = "SplinePatch";
    d.kind = EntityKind::SplinePatch;
    d.splinePatchParams = params;
    if (splineKids.empty()) {
        d.splineData.cage = makeTestCurvedCubeCage(0.8f, 0.35f);
        d.splineData.isSurfacePatch = true;
        d.splineData.patchMode = d.splinePatchParams.mode;
        d.splineData.subdiv = d.splinePatchParams.subdiv;
        d.splineData.autoLod = d.splinePatchParams.autoLod;
    }
    d.colorRgba8 = packRgba8(128, 128, 128, 255);
    return wrapChildren(scene, d, (explicitInputs || !inputs.empty()) ? roots : std::span<const EntityId>(splineKids), d.name, true, parent);
}

CommandResult createBoolean(SceneStore& scene,
                            std::span<const EntityId> inputs, EntityId parent, bool explicitInputs) {
    const auto roots = generatorInputs(scene, inputs, explicitInputs, parent);
    std::vector<EntityId> solids;
    for (EntityId r : roots) {
        if (!scene.isAlive(r)) continue;
        const u32 s = scene.toDense(r);
        const EntityKind rk = scene.kinds()[s];
        const bool isBooleanOperand =
            scene.meshIndices()[s] != kInvalidU32 ||
            rk == EntityKind::Group || rk == EntityKind::ParamSolid || rk == EntityKind::SplinePatch ||
            rk == EntityKind::Spline || rk == EntityKind::ParamSpline ||
            rk == EntityKind::Extrude || rk == EntityKind::Lathe || rk == EntityKind::Sweep ||
            rk == EntityKind::Boolean || rk == EntityKind::Unite ||
            rk == EntityKind::Instance || rk == EntityKind::Symmetry || rk == EntityKind::Cloner;
        if (isBooleanOperand) solids.push_back(r);
    }
    // The menu wraps a selected pair. An API owner can be populated later.
    const bool incomplete = explicitInputs && inputs.size() < 2;
    if (!incomplete && solids.size() < 2) return {false, "Select 2 solid meshes or planar splines for Boolean"};

    EntityCreateDesc d{};
    d.name = std::string("Boolean_") + cad::booleanOpLabel(cad::BooleanOp::Subtract);
    d.kind = EntityKind::Boolean;
    d.booleanParams.op = cad::BooleanOp::Subtract;
    if (solids.size() >= 2) {
        const u32 first = scene.toDense(solids.front());
        d.local = scene.computeLiveWorldTransform(first);
        if (parent.isValid() && scene.isAlive(parent)) {
            const u32 pSl = scene.toDense(parent);
            if (scene.kinds()[pSl] != EntityKind::Cloner) {
                d.local = Mat4d::mulAffine(Mat4d::inverseAffine(scene.computeLiveWorldTransform(pSl)), d.local.metres());
            }
        }
        d.colorRgba8 = scene.colors()[first];
    }
    return wrapChildren(scene, d, (explicitInputs || !inputs.empty()) ? std::span<const EntityId>(roots) : std::span(solids).first(2), "Boolean", true, parent);
}

CommandResult createUnite(SceneStore& scene, const cad::UniteParams& params,
                          std::span<const EntityId> inputs, EntityId parent, bool explicitInputs) {
    const auto roots = generatorInputs(scene, inputs, explicitInputs, parent);
    EntityCreateDesc d{};
    d.name = "Unite";
    d.kind = EntityKind::Unite;
    d.uniteParams = params;
    d.colorRgba8 = packRgba8(128, 128, 128, 255);
    return wrapChildren(scene, d, roots, d.name, true, parent);
}

CommandResult createInstance(SceneStore& scene, EntityId src) {
    EntityCreateDesc d{};
    d.kind = EntityKind::Instance;
    if (src.isValid() && scene.isAlive(src)) {
        const u32 sSlot = scene.toDense(src);
        // Frame contract: new Instance inherits exact source name (including empty) and source pivot world pose!
        d.name = scene.names()[sSlot];
        const Mat4d srcPivotW = Mat4d::mulAffine(scene.computeLiveWorldTransform(sSlot), scene.localPivots()[sSlot]);
        d.local = srcPivotW;
        d.instanceParams.sourceGuid = scene.guids()[sSlot];
    } else {
        // Canonical HTML contract: unbound Instance retains default name "Instance".
        d.name = "Instance";
    }
    const EntityId id = createSelectedEntityWithUndo(scene, d, "Create Instance");
    return {true, "Created Instance", id};
}

CommandResult createFileInstance(SceneStore& scene, const std::string& path, const std::string& name) {
    if (path.empty()) return {false, "External file path must not be empty"};
    EntityCreateDesc d{};
    d.name = name;
    d.kind = EntityKind::Instance;
    d.instanceParams.externalFile = path;
    d.flags = kEntityVisible | kEntityEnabled;
    const EntityId id = createSelectedEntityWithUndo(scene, d, "Create File Instance");
    return {true, "Created External File Instance", id};
}

CommandResult createSymmetry(SceneStore& scene, u32 axis,
                             std::span<const EntityId> inputs, EntityId parent, bool explicitInputs) {
    if (axis > 2u) return {false, "Invalid symmetry axis"};
    const auto roots = generatorInputs(scene, inputs, explicitInputs, parent);
    EntityCreateDesc d{};
    d.name = "Symmetry";
    d.kind = EntityKind::Symmetry;
    d.symmetryParams.axis = static_cast<u8>(axis);
    d.symmetryParams.axisX = (axis == 0u);
    d.symmetryParams.axisY = (axis == 1u);
    d.symmetryParams.axisZ = (axis == 2u);
    d.symmetryParams.keepOriginal = true;
    return wrapChildren(scene, d, roots, d.name, false, parent);
}

CommandResult createCloner(SceneStore& scene, ClonerMode mode,
                           std::span<const EntityId> inputs, EntityId parent, bool explicitInputs) {
    const auto roots = generatorInputs(scene, inputs, explicitInputs, parent);
    EntityCreateDesc d{};
    d.name = "Cloner";
    d.kind = EntityKind::Cloner;
    d.clonerParams.radialOrObjectCount = 5u;
    d.clonerParams.mode = mode;
    return wrapChildren(scene, d, roots, d.name, false, parent);
}

CommandResult createLight(SceneStore& scene, bool isPoint) {
    EntityCreateDesc d{};
    d.name = isPoint ? "PointLight" : "SunLight";
    d.kind = EntityKind::Light;
    if (isPoint) {
        d.local = Mat4d::translation({3.0, 5.0, 3.0});
    } else {
        // Canonical Frame HTML infinitePlacement(): origin strictly (0, 0, 0), emits along local +X!
        u32 dirCount = 0u;
        for (u32 i = 0; i < scene.count(); ++i) {
            if (scene.kinds()[i] == EntityKind::Light) {
                const auto* lp = scene.lightParams(scene.entityIds()[i]);
                if (!lp || lp->kind == LightKind::Directional) ++dirCount;
            }
        }
        const Vec3d emitDir = normalize((dirCount & 1u) ? Vec3d{-0.7, -0.5, 0.4} : Vec3d{0.4, -0.65, -1.0});
        const Vec3d axZ     = normalize(cross(emitDir, Vec3d{0.0, 1.0, 0.0}));
        const Vec3d axY     = cross(axZ, emitDir);
        Mat4d sunMat        = Mat4d::identity();
        sunMat.m[0] = emitDir.x; sunMat.m[1] = emitDir.y; sunMat.m[2]  = emitDir.z;
        sunMat.m[4] = axY.x;     sunMat.m[5] = axY.y;     sunMat.m[6]  = axY.z;
        sunMat.m[8] = axZ.x;     sunMat.m[9] = axZ.y;     sunMat.m[10] = axZ.z;
        d.local = sunMat;
    }
    d.lightParams.kind      = isPoint ? LightKind::Point : LightKind::Directional;
    d.lightParams.color     = kelvinToLinearRgb(d.lightParams.temperatureK);
    d.lightParams.intensity = isPoint ? 28.0f : 1.0f;
    d.lightParams.radius    = isPoint ? 0.45f : 30.0f;
    const EntityId lid = createSelectedEntityWithUndo(scene, d, "Create Light");
    return {true, "Created " + d.name, lid};
}

CommandResult createCamera(SceneStore& scene, const Mat4d& pose, const CameraParams& params) {
    EntityCreateDesc d{};
    d.name = "Camera";
    d.kind = EntityKind::Camera;
    d.local = pose;
    d.cameraParams = params;
    // Disable all previously enabled Cameras atomically in the SAME Undo entry (OP-14.02 contract)!
    std::vector<std::pair<EntityId, bool>> disablePrevCams;
    for (u32 i = 0; i < scene.count(); ++i) {
        if (scene.kinds()[i] == EntityKind::Camera && (scene.flags()[i] & kEntityEnabled) != 0u) {
            disablePrevCams.emplace_back(scene.entityIds()[i], false);
        }
    }
    const SceneStore::UndoMark undoMark = scene.undoMark();
    if (!disablePrevCams.empty()) {
        scene.setEnabledBatchWithUndo(disablePrevCams);
    }
    const EntityId cid = createSelectedEntityWithUndo(scene, d, "Create Camera");
    scene.coalesceUndoEntriesSince(undoMark, "Create Camera");
    return {true, "Created Camera", cid};
}

CommandResult createTarget(SceneStore& scene, EntityId parent, std::string_view name, Guid128 reference) {
    const EntityId id = scene.createHierarchyOwner(EntityKind::Target, parent, name, reference);
    if (!id.isValid()) return {false, "Invalid Target parent or constraint", {}, "INVALID_ARGUMENT"};
    return {true, "Created Target constraint", id};
}

CommandResult createPlant(SceneStore& scene, const std::string& pStr) {
    plants::PlantPreset preset = plants::PlantPreset::Oak;
    if (!plants::tryParsePlantPreset(pStr, preset)) {
        return {false, "Unknown plant preset: " + pStr};
    }
    EntityCreateDesc d{};
    d.kind = EntityKind::Plant;
    d.plantParams = plants::defaultPlantParams(preset, 0.001);
    d.name = plants::plantPresetDisplayName(preset);
    d.colorRgba8 = packRgba8(128, 128, 128, 255);
    const EntityId id = createSelectedEntityWithUndo(scene, d, "Create " + d.name);
    scene.markCadDirty();
    return {true, "Created Plant (" + d.name + ")", id};
}

} // namespace frame::editor

#include "editor/scene_creation.hpp"
#include "editor/creation_edit.hpp"
#include "editor/position.hpp"
#include "geometry/spline_edit.hpp"

#include <algorithm>
#include <cctype>
#include <utility>

namespace frame::editor {
namespace {

void fillParentPlacement(const SceneStore& scene, EntityId parent, creation::PlacementInput& in) {
    if (!parent.isValid() || !scene.isAlive(parent)) return;
    const u32 pSlot = scene.toDense(parent);
    in.hasParent = true;
    in.parentIsCloner = (scene.kinds()[pSlot] == EntityKind::Cloner);
    in.parentWorldMm = scene.liveWorldFrame(pSlot).packedMm();
}

CommandResult commitShape(SceneStore& scene, EntityCreateDesc& d, u32 viewKindRaw = 0) {
    if (d.parent.isValid() && !scene.isAlive(d.parent)) return {false, "Parent entity not alive", {}, "NOT_FOUND"};
    if (d.kind != EntityKind::ParamSolid) {
        creation::PlacementInput pi{};
        pi.type = creation::ObjectType::Spline;
        pi.viewKind = static_cast<ViewKind>(viewKindRaw);
        creation::PlacementResult placed{};
        if (!creation::planCreationPlacement(pi, placed))
            return {false, "Invalid creation plane", {}, "INVALID_ARGUMENT"};
        d.local = SceneFrame::fromMm(placed.localMm);
        d.pivot = SceneFrame::fromMm(placed.pivotMm);
        d.hasExplicitPivot = placed.hasExplicitPivot;
    }
    d.materialId = kInvalidU32;
    const auto id = createSelectedEntityWithUndo(scene, d, "Create " + d.name);
    scene.markCadDirty();
    return {true, "Created " + d.name, id};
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
    return {inputs.begin(), inputs.end()};
}

CommandResult wrapChildren(SceneStore& scene, EntityCreateDesc& d, std::span<const EntityId> children,
                           const std::string& label, bool markCad = true, EntityId parent = EntityId::invalid()) {
    if (parent.isValid() && !scene.isAlive(parent)) return {false, "Parent entity not alive"};
    d.parent = parent;
    auto beforeSelection = scene.captureSelection();
    HistoryEntry hist{};
    hist.label = "Create " + label;
    const auto owner = scene.createGeneratorWithInputs(d, children, hist);
    if (!owner.isValid()) return {false, "Invalid generator inputs, dependency cycle or frame", {}, "INVALID_ARGUMENT"};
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
    using enum SplineShapeType;
    if (t == "cube") ps.shape = Cube;
    else if (t == "cylinder") ps.shape = Cylinder;
    else if (t == "tube") ps.shape = Tube;
    else if (t == "sphere") ps.shape = Sphere;
    else if (t == "capsule") ps.shape = Capsule;
    else if (t == "washer") { ps.shape = Washer; ps.hardwareType = "DIN 125"; }
    else if (t == "bolt") { ps.shape = Bolt; ps.hardwareType = "DIN 912"; }
    else if (t == "nut") ps.shape = Nut;
    else return {false, "Unknown parametric solid type: " + t};
    if (ps.shape == Nut || ps.shape == Washer || ps.shape == Bolt) {
        ps.approxAngleDeg = 20;
        parametric::clampHardwareToCatalogue(ps);
        d.name = parametric::hardwareAutoName(ps);
    } else {
        ps.approxAngleDeg = 10;
        d.name = t == "capsule" ? "Oil tank / Capsule" : t;
        d.name.front() = static_cast<char>(std::toupper(static_cast<unsigned char>(d.name.front())));
    }
    return commitShape(scene, d);
}

CommandResult createProfile(SceneStore& scene, const std::string& t, u32 viewKindRaw,
                            const std::string& text, EntityId parent) {
    if (parent.isValid() && !scene.isAlive(parent)) return {false, "Invalid profile parent"};
    EntityCreateDesc d{};
    d.kind = EntityKind::ParamSpline;
    d.parent = parent;
    auto& ps = d.paramSplineDesc;
    using enum SplineShapeType;
    ps.approxAngleDeg = 10;
    if (t == "square") ps.shape = Square;
    else if (t == "circle") ps.shape = Circle;
    else if (t == "polyhedron" || t == "ngon") ps.shape = Polyhedron;
    else if (t == "text") { ps.shape = Text; ps.text = text; }
    else if (t == "helix") ps.shape = Helix;
    else if (t == "gear") ps.shape = Gear;
    else if (t == "pulley") ps.shape = Pulley;
    else return {false, "Unknown parametric spline type: " + t};
    d.name = splineShapeTypeName(ps.shape);
    d.name.front() = static_cast<char>(std::toupper(static_cast<unsigned char>(d.name.front())));
    return commitShape(scene, d, viewKindRaw);
}

CommandResult createEditableSpline(SceneStore& scene, std::string_view kind, u32 viewKindRaw, EntityId parent) {
    if (parent.isValid() && !scene.isAlive(parent)) return {false, "Invalid spline parent"};
    EntityCreateDesc d{};
    d.kind = EntityKind::Spline;
    d.parent = parent;
    if (kind == "arc") {
        d.name = "ArcSpline";
        d.splineData.cage = spline_edit::makeArcSpline(1.0, 0.0, 180.0, 2);
    } else if (kind == "hole") {
        d.name = "HollowProfile";
        d.splineData.cage = spline_edit::makeSplineWithHole(1.1, 0.45, 2);
    } else {
        d.name = "Spline";
    }
    d.localSphere = spline_edit::computeCageSphere(d.splineData.cage);
    return commitShape(scene, d, viewKindRaw);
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
    if (params.mode == SplinePatchMode::Organic &&
        !scene.organicPatchFits(params.subdiv, EntityId::invalid(), params.hasPatchUV, roots))
        return {false, "Organic subdivision exceeds index or memory capacity", {}, "INVALID_ARGUMENT"};
    EntityCreateDesc d{};
    d.name = "Spline patch";
    d.kind = EntityKind::SplinePatch;
    d.splinePatchParams = params;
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
    d.name = "Boolean";
    d.kind = EntityKind::Boolean;
    d.booleanParams.op = cad::BooleanOp::Subtract;
    if (solids.size() >= 2) {
        const u32 first = scene.toDense(solids.front());
        d.colorRgba8 = scene.colors()[first];
    }
    return wrapChildren(scene, d, (explicitInputs || !inputs.empty()) ? std::span<const EntityId>(roots) : std::span(solids).first(2), "Boolean", true, parent);
}

CommandResult createUnite(SceneStore& scene, const cad::UniteParams& params,
                          std::span<const EntityId> inputs, EntityId parent, bool explicitInputs) {
    const auto roots = generatorInputs(scene, inputs, explicitInputs, parent);
    if (!scene.uniteResolutionFits(params.resolution, parent, roots))
        return {false, "Unite exceeds grid precision or memory capacity", {}, "INVALID_ARGUMENT"};
    EntityCreateDesc d{};
    d.name = "Unite";
    d.kind = EntityKind::Unite;
    d.uniteParams = params;
    return wrapChildren(scene, d, roots, d.name, true, parent);
}

CommandResult createInstance(SceneStore& scene, EntityId src, EntityId parent) {
    if (parent.isValid() && !scene.isAlive(parent)) return {false, "Parent entity not alive", {}, "NOT_FOUND"};
    EntityCreateDesc d{};
    d.kind = EntityKind::Instance;
    d.parent = parent;
    creation::PlacementInput pi{};
    pi.type = creation::ObjectType::Instance;
    fillParentPlacement(scene, parent, pi);
    if (src.isValid() && scene.isAlive(src)) {
        const u32 sSlot = scene.toDense(src);
        // Frame contract: new Instance inherits exact source name (including empty) and source pivot world pose!
        d.name = scene.names()[sSlot];
        pi.hasBoundSource = true;
        pi.sourceOrPlaneOrCamMm = scene.liveWorldFrame(sSlot).packedMm();
        pi.sourcePivotMm = scene.pivotFrames()[sSlot].packedMm();
        d.instanceParams.sourceGuid = scene.guids()[sSlot];
    } else {
        // Canonical HTML contract: unbound Instance retains default name "Instance".
        d.name = "Instance";
    }
    creation::PlacementResult placed{};
    if (!creation::planCreationPlacement(pi, placed)) {
        return {false, "Invalid parent or instance frame", {}, "INVALID_ARGUMENT"};
    }
    d.local = SceneFrame::fromMm(placed.localMm);
    d.pivot = SceneFrame::fromMm(placed.pivotMm);
    const EntityId id = createSelectedEntityWithUndo(scene, d, "Create Instance");
    return {true, "Created Instance", id};
}

CommandResult createFileInstance(SceneStore& scene, const std::string& path, const std::string& name, EntityId parent) {
    if (path.empty()) return {false, "External file path must not be empty"};
    if (parent.isValid() && !scene.isAlive(parent)) return {false, "Parent entity not alive", {}, "NOT_FOUND"};
    EntityCreateDesc d{};
    d.name = name;
    d.kind = EntityKind::Instance;
    d.parent = parent;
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
                           std::span<const EntityId> inputs, EntityId parent, bool explicitInputs, Guid128 target) {
    const auto roots = generatorInputs(scene, inputs, explicitInputs, parent);
    EntityCreateDesc d{};
    d.name = "Cloner";
    d.kind = EntityKind::Cloner;
    d.clonerParams.radialOrObjectCount = 5u;
    d.clonerParams.mode = mode;
    d.clonerParams.targetGuid = target;
    return wrapChildren(scene, d, roots, d.name, false, parent);
}

CommandResult createLight(SceneStore& scene, bool isPoint, EntityId parent) {
    if (parent.isValid() && !scene.isAlive(parent)) return {false, "Parent entity not alive", {}, "NOT_FOUND"};
    EntityCreateDesc d{};
    d.name = isPoint ? "PointLight" : "Infinite light";
    d.kind = EntityKind::Light;
    d.parent = parent;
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
        creation::PlacementInput pi{};
        pi.type = creation::ObjectType::Infinite;
        pi.existingDirLights = dirCount;
        fillParentPlacement(scene, parent, pi);
        creation::PlacementResult placed{};
        if (!creation::planCreationPlacement(pi, placed)) {
            return {false, "Invalid parent or light frame", {}, "INVALID_ARGUMENT"};
        }
        d.local = SceneFrame::fromMm(placed.localMm);
    }
    d.lightParams.kind      = isPoint ? LightKind::Point : LightKind::Directional;
    d.lightParams.color     = kelvinToLinearRgb(d.lightParams.temperatureK);
    d.lightParams.intensity = isPoint ? 28.0f : 1.0f;
    d.lightParams.radius    = isPoint ? 0.45f : 30.0f;
    const EntityId lid = createSelectedEntityWithUndo(scene, d, "Create Light");
    return {true, "Created " + d.name, lid};
}

CommandResult createCamera(SceneStore& scene, const Mat4d& pose, const CameraParams& params, EntityId parent) {
    if (parent.isValid() && !scene.isAlive(parent)) return {false, "Parent entity not alive", {}, "NOT_FOUND"};
    creation::PlacementInput pi{};
    pi.type = creation::ObjectType::Render;
    fillParentPlacement(scene, parent, pi);
    pi.sourceOrPlaneOrCamMm = SceneFrame(pose).packedMm();
    creation::PlacementResult placed{};
    if (!creation::planCreationPlacement(pi, placed)) {
        return {false, "Invalid parent or camera frame", {}, "INVALID_ARGUMENT"};
    }
    EntityCreateDesc d{};
    d.name = "Camera";
    d.kind = EntityKind::Camera;
    d.parent = parent;
    d.local = SceneFrame::fromMm(placed.localMm);
    d.cameraParams = params;
    // Disable all previously enabled Cameras atomically in the SAME Undo entry (OP-14.02 contract)!
    std::vector<std::pair<EntityId, bool>> disablePrevCams;
    for (u32 i : scene.enabledCameraSlots()) disablePrevCams.emplace_back(scene.entityIds()[i], false);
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

CommandResult createPlant(SceneStore& scene, const std::string& pStr, EntityId parent) {
    if (parent.isValid() && !scene.isAlive(parent)) return {false, "Parent entity not alive", {}, "NOT_FOUND"};
    plants::PlantPreset preset = plants::PlantPreset::Oak;
    if (!plants::tryParsePlantPreset(pStr, preset)) {
        return {false, "Unknown plant preset: " + pStr};
    }
    EntityCreateDesc d{};
    d.kind = EntityKind::Plant;
    d.parent = parent;
    d.plantParams = plants::defaultPlantParams(preset, 0.001);
    d.name = plants::plantPresetDisplayName(preset);
    const EntityId id = createSelectedEntityWithUndo(scene, d, "Create " + d.name);
    scene.markCadDirty();
    return {true, "Created Plant (" + d.name + ")", id};
}

} // namespace frame::editor

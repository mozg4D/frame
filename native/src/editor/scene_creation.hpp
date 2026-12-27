#pragma once

#include "editor/command_bus.hpp"

namespace frame::editor {

// Shared creation transactions for interactive tools and scene.create.
// An explicit empty profile list keeps API creation independent of selection.
CommandResult createSolid(SceneStore& scene, const std::string& t, EntityId parent = EntityId::invalid());
CommandResult createProfile(SceneStore& scene, const std::string& t, u32 viewKindRaw = 0, const std::string& text = "Text");
CommandResult createEditableSpline(SceneStore& scene, std::string_view kind, u32 viewKindRaw);
CommandResult createProfileGenerator(SceneStore& scene, EntityKind kind,
                                     std::optional<std::span<const EntityId>> inputs = std::nullopt,
                                     f64 depth = 0.01, f64 bevelSize = 0.0,
                                     EntityId parent = EntityId::invalid());
CommandResult createPatch(SceneStore& scene, const SplinePatchParams& params = {},
                          std::span<const EntityId> inputs = {},
                          EntityId parent = EntityId::invalid(),
                          bool explicitInputs = false);
CommandResult createBoolean(SceneStore& scene,
                            std::span<const EntityId> inputs = {},
                            EntityId parent = EntityId::invalid(),
                            bool explicitInputs = false);
CommandResult createUnite(SceneStore& scene, const cad::UniteParams& params = {},
                          std::span<const EntityId> inputs = {},
                          EntityId parent = EntityId::invalid(),
                          bool explicitInputs = false);
CommandResult createInstance(SceneStore& scene, EntityId src);
CommandResult createFileInstance(SceneStore& scene, const std::string& path, const std::string& name);
CommandResult createSymmetry(SceneStore& scene, u32 axis = 0,
                             std::span<const EntityId> inputs = {},
                             EntityId parent = EntityId::invalid(),
                             bool explicitInputs = false);
CommandResult createCloner(SceneStore& scene, ClonerMode mode = ClonerMode::Grid,
                           std::span<const EntityId> inputs = {},
                           EntityId parent = EntityId::invalid(),
                           bool explicitInputs = false, Guid128 target = {});
CommandResult createLight(SceneStore& scene, bool isPoint = false);
CommandResult createCamera(SceneStore& scene, const Mat4d& pose, const CameraParams& params = {});
CommandResult createTarget(SceneStore& scene, EntityId parent = EntityId::invalid(),
                           std::string_view name = {}, Guid128 reference = {});
CommandResult createPlant(SceneStore& scene, const std::string& pStr = "oak");

} // namespace frame::editor

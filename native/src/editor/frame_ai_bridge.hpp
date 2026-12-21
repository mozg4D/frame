#pragma once

#include "editor/command_bus.hpp"
#include "scene/scene_store.hpp"

#include <string>
#include <string_view>

namespace frame::editor {

// PWA object type for Scene Control and frameAI. Native kind badges are separate.
std::string canonicalObjectType(const SceneStore& scene, EntityId id);

// Canonical Web `window.frameAI` entity description JSON (mm/deg, sources, params, bounds, evaluation, mesh, spline, tags).
std::string formatCanonicalEntityJson(const SceneStore& scene,
                                      const std::vector<CanonicalMesh>* meshes,
                                      EntityId id,
                                      bool includeChildren = false,
                                      const std::string* storageHint = nullptr);

// Platform-agnostic (WASM-clean) JSON Automation Bridge matching web `window.frameAI`:
// Supports:
//   {"op":"listTools"}
//   {"op":"sceneSnapshot"}
//   {"op":"call","tool":"<name>","args":{...}}
//   {"op":"batch","calls":[{"tool":"...","args":{...}}, ...],"stopOnError":true}
//
// Preflights direct schemas and earlier-result references before batch admission.
// Batches are sequential and non-atomic: handler/result-dependent errors retain
// partial completion and each successful command's independent Undo entry.
std::string executeFrameAiJson(std::string_view requestJson, CommandBus& bus, SceneStore& scene);

} // namespace frame::editor

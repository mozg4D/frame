#pragma once

#include "editor/command_bus.hpp"
#include "scene/scene_store.hpp"

#include <string>
#include <string_view>

namespace frame::editor {

// Platform-agnostic (WASM-clean) JSON Automation Bridge matching web `window.frameAI`:
// Supports:
//   {"op":"listTools"}
//   {"op":"sceneSnapshot"}
//   {"op":"call","tool":"<name>","args":{...}}
//   {"op":"batch","calls":[{"tool":"...","args":{...}}, ...],"stopOnError":true}
//
// Validates every tool call against its registered CommandSchema before mutation!
std::string executeFrameAiJson(std::string_view requestJson, CommandBus& bus, SceneStore& scene);

} // namespace frame::editor

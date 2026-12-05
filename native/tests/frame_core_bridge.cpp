#include "editor/command_bus.hpp"
#include "editor/frame_ai_bridge.hpp"
#include "editor/plugin_host.hpp"
#include "core/job_system.hpp"
#include "scene/scene_store.hpp"
#include "scene/viewport_camera.hpp"

#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

// Test transport only: every request is handled by the actual production bridge,
// CommandBus and scene. There is deliberately no substitute GPU/UI implementation.
int main(int argc, char** argv) {
    std::filesystem::path repoRoot(FRAME_TEST_REPO_ROOT);
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg.starts_with("--repo-root=")) repoRoot = arg.substr(12);
        else if (arg != "--ai-pipe") {
            std::cerr << "Unknown argument: " << arg << '\n';
            return 2;
        }
    }
    std::error_code ec;
    std::filesystem::current_path(repoRoot, ec);
    if (ec) {
        std::cerr << "Cannot enter repository root: " << ec.message() << '\n';
        return 2;
    }
    frame::SceneStore scene;
    frame::JobSystem jobs(2);
    frame::SceneClipboard clipboard;
    std::vector<frame::CanonicalMesh> meshes;
    frame::editor::PluginHost plugins;
    plugins.discover(repoRoot / "plugins");
    frame::ViewportCamera camera;
    camera.updateMatrices(1280.0f / 720.0f, scene.gpuOrigin());
    frame::editor::HostViewportAccessor viewport;
    viewport.getActive = [&](frame::ViewportCamera& out, frame::u32& width, frame::u32& height) {
        out = camera;
        width = 1280;
        height = 720;
        return true;
    };
    viewport.setActive = [&](const frame::ViewportCamera& value) {
        camera = value;
        camera.updateMatrices(1280.0f / 720.0f, scene.gpuOrigin());
    };
    frame::editor::CommandBus bus;
    frame::editor::registerCoreSceneCommands(bus, scene, &clipboard, &meshes, &plugins, viewport);
    scene.setCloneMeshCallback([&](frame::u32 source) -> frame::u32 {
        if (source >= meshes.size()) return frame::kInvalidU32;
        frame::CanonicalMesh copy = meshes[source];
        const auto result = static_cast<frame::u32>(meshes.size());
        meshes.push_back(std::move(copy));
        return result;
    });
    scene.setSurfaceClonerMeshes(meshes);
    scene.evaluateHierarchy(jobs);
    std::cerr << "Frame native CPU bridge: real core; DX12, UI and hardware timing unavailable\n";
    std::string line;
    while (std::getline(std::cin, line)) {
        const std::string response = frame::editor::executeFrameAiJson(line, bus, scene);
        // Same completion barrier as app_frame's --ai-pipe: settle the real
        // scene and its CPU generators before admitting the next request.
        // GPU meshlet uploads and rendering remain outside this CPU scope.
        scene.setSurfaceClonerMeshes(meshes);
        scene.evaluateHierarchy(jobs);
        if (scene.hasCadGenerators()) {
            std::vector<frame::u32> rebuilt;
            if (scene.evaluateCadGenerators(meshes, rebuilt, {}, {}, &jobs))
                scene.evaluateHierarchy(jobs);
        }
        std::cout << response << '\n' << std::flush;
    }
    return std::cin.bad() ? 1 : 0;
}

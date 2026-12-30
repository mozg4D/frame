#include "editor/command_bus.hpp"
#include "editor/frame_ai_bridge.hpp"
#include "editor/plugin_host.hpp"

#include "core/job_system.hpp"
#include "core/utf8_path.hpp"
#include "io/extra_io.hpp"
#include "io/file_instance.hpp"
#include "io/hash_codec.hpp"
#include "io/player_overlay.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace frame::editor {

bool writeBytesToFile(const std::filesystem::path& outPath,
                      std::span<const u8> bytes,
                      bool createOnly,
                      std::string& outErr) {
    // Stage replacements beside the target. A short write, close or rename
    // failure must leave the previous project intact. An exclusive new file is
    // written directly so createOnly also works on volumes without hard links.
    const auto path = createOnly ? outPath : outPath.parent_path() /
        (".frame-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".tmp");
    std::ofstream out(path, std::ios::binary | std::ios::noreplace);
    if (!out.is_open()) {
        std::error_code ec;
        outErr = createOnly && std::filesystem::exists(outPath, ec)
            ? "FILE_EXISTS: File already exists and createOnly is true" : "Failed to create file";
        return false;
    }
    if (!bytes.empty()) out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    out.close();
    std::error_code ec;
    if (out.good()) {
        if (createOnly) return true;
        std::filesystem::rename(path, outPath, ec);
        if (!ec) return true;
        outErr = "Failed to replace file: " + ec.message();
    } else outErr = "Failed to write file";
    std::filesystem::remove(path, ec);
    return false;
}

u32 PluginHost::discover(const std::filesystem::path& pluginsRoot) {
    std::error_code ec;
    if (!std::filesystem::exists(pluginsRoot, ec) || !std::filesystem::is_directory(pluginsRoot, ec)) {
        return 0u;
    }
    std::vector<std::filesystem::path> directories;
    for (std::filesystem::directory_iterator it(pluginsRoot, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code entryError;
        if (it->is_directory(entryError) && !entryError) directories.push_back(it->path());
    }
    std::sort(directories.begin(), directories.end());
    u32 loaded = 0;
    for (const auto& directory : directories) {
        std::filesystem::path manifestPath = directory / "plugin.json";
        ec.clear();
        // Existing native packages can still declare explicit CommandBus targets.
        // A malformed canonical manifest never falls back to another declaration.
        bool isCanonical = true;
        if (!std::filesystem::exists(manifestPath, ec) && !ec) {
            manifestPath = directory / "manifest.json";
            isCanonical = false;
        }
        if (ec) continue;
        std::ifstream ifs(manifestPath, std::ios::binary);
        if (!ifs.is_open()) continue;
        std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        if (!ifs.bad() && registerFromJson(content, directory, nullptr, isCanonical)) ++loaded;
    }
    return loaded;
}

namespace {

class DesktopHostFileRuntime final : public HostFileRuntime {
public:
    DesktopHostFileRuntime(std::shared_ptr<io::FileInstanceManager> mgr,
                           std::function<io::FileUpdate(bool)> refreshCb,
                           std::vector<std::filesystem::path> stockSearchRoots)
        : mgr_(std::move(mgr)), refreshCb_(std::move(refreshCb)),
          stockSearchRoots_(std::move(stockSearchRoots)) {}

    void clear() override { mgr_->clear(); }

    std::string rootScenePathUtf8() const override {
        return pathToUtf8(mgr_->rootScenePath());
    }

    std::string rootBaseDirUtf8() const override {
        return pathToUtf8(mgr_->rootScenePath().parent_path());
    }

    void setRootScenePathUtf8(std::string_view pathUtf8) override {
        mgr_->setRootScenePath(pathUtf8.empty() ? std::filesystem::path{} : pathFromUtf8(pathUtf8));
    }

    void noteRootDocumentEvent(std::string_view pathUtf8, const char* eventKind, const SceneStore& scene) override {
        mgr_->noteRootDocumentEvent(pathUtf8.empty() ? std::filesystem::path{} : pathFromUtf8(pathUtf8), eventKind, scene);
    }

    bool makeInstancesEditable(SceneStore& scene, std::vector<CanonicalMesh>& meshes,
                               std::span<const EntityId> ids, std::string& outErr) override {
        JobSystem jobs(2);
        const auto dir = mgr_->rootScenePath().parent_path();
        return mgr_->makeInstancesEditable(scene, meshes, jobs, dir, ids, outErr);
    }

    void syncExternalInstances(SceneStore& scene, std::vector<CanonicalMesh>& meshes,
                               std::string_view baseDirUtf8) override {
        JobSystem jobs(2);
        std::vector<u32> changedMeshes;
        mgr_->syncExternalInstances(scene, meshes, jobs, pathFromUtf8(baseDirUtf8), false, changedMeshes);
        scene.evaluateHierarchy(jobs);
    }

    HostFileRefreshResult refreshLinkedParts(SceneStore& scene, std::vector<CanonicalMesh>* meshes, bool verify) override {
        io::FileUpdate upd{};
        if (refreshCb_) {
            upd = refreshCb_(verify);
        } else if (meshes) {
            JobSystem jobs(2);
            upd = mgr_->refresh(scene, *meshes, jobs, verify);
        }
        HostFileRefreshResult out{};
        out.message = std::move(upd.message);
        out.parts.reserve(upd.parts.size());
        for (auto& p : upd.parts) {
            out.parts.push_back({p.guid, std::move(p.name), std::move(p.file), p.revision, std::move(p.version)});
        }
        return out;
    }

    hash::FrameValue projectChanges(const SceneStore& scene, size_t offset, size_t limit,
                                    std::optional<u64> cursor) override {
        return mgr_->projectChanges(scene, mgr_->rootScenePath(), offset, limit, cursor);
    }

    hash::FrameValue waitForProjectChange(const SceneStore& scene, u64 afterCursor, u64 timeoutMs) override {
        return mgr_->waitForProjectChange(scene, mgr_->rootScenePath(), afterCursor, timeoutMs);
    }

    void pollProjectChanges(const SceneStore& scene) override {
        const auto& rp = mgr_->rootScenePath();
        if (!rp.empty()) mgr_->pollProjectChanges(scene, rp);
    }

    bool isLocalDirty(const SceneStore& scene) const override {
        return mgr_->isLocalDirty(scene);
    }

    bool isRootExternalDirty() const override {
        return mgr_->isRootExternalDirty();
    }

    std::string rootBaseSignature() const override {
        return mgr_->rootBaseSignature();
    }

    std::string rootDiskSignature() const override {
        return mgr_->rootDiskSignature();
    }

    u64 latestWatchCursor() const override {
        return mgr_->latestWatchCursor();
    }

    void clearModifiedPartsAfterSync(const SceneStore& scene) override {
        mgr_->clearModifiedPartsAfterSync(scene, mgr_->rootScenePath());
    }

    void refreshLocalSavedRev(const SceneStore& scene) override {
        mgr_->refreshLocalSavedRev(scene);
    }

    bool readFileBytes(std::string_view pathUtf8, std::vector<u8>& outBytes, std::string& outErr) override {
        std::ifstream file(pathFromUtf8(pathUtf8), std::ios::binary);
        if (!file) {
            outErr = "Failed to open file: " + std::string(pathUtf8);
            return false;
        }
        outBytes.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
        return true;
    }

    bool writeFileBytes(std::string_view pathUtf8, std::span<const u8> bytes, bool createOnly, std::string& outErr) override {
        return writeBytesToFile(pathFromUtf8(pathUtf8), bytes, createOnly, outErr);
    }

    bool fileExists(std::string_view pathUtf8) const override {
        std::error_code ec;
        return std::filesystem::exists(pathFromUtf8(pathUtf8), ec);
    }

    bool loadHashFile(std::string_view pathUtf8, SceneStore& scene, std::vector<CanonicalMesh>& meshes,
                      bool merge, hash::HashImportResult& outResult, std::string& outErr) override {
        JobSystem jobs(2);
        hash::HashDocument doc{};
        if (!hash::loadHashFile(pathFromUtf8(pathUtf8), doc, &outErr)) return false;
        return merge
            ? hash::mergeHashToScene(doc, scene, meshes, jobs, outResult, 0.001, true)
            : hash::importHashToScene(doc, scene, meshes, jobs, outResult);
    }

    bool loadExtraFile(std::string_view pathUtf8, SceneStore& scene, std::vector<CanonicalMesh>& meshes,
                       bool merge, std::span<const u8> memBytes, std::string& outErr) override {
        JobSystem jobs(2);
        io::MeshImportResult ir{};
        const auto fp = memBytes.empty() ? pathFromUtf8(pathUtf8) : pathFromUtf8(pathUtf8).filename();
        const std::optional<std::span<const u8>> payload = memBytes.empty()
            ? std::nullopt
            : std::optional<std::span<const u8>>(memBytes);
        return io::loadExtraFormatFile(fp, scene, meshes, jobs, ir, merge, 0.001, &outErr, payload);
    }

    bool exportHtmlPlayer(const SceneStore& scene, std::span<const CanonicalMesh> meshes,
                          std::vector<u8>& outBytes, const std::string& title,
                          const ViewportCamera* cam, std::string& outErr) override {
        const auto baseDir = mgr_->rootScenePath().parent_path();
        return io::exportSceneToHtmlPlayerBytes(scene, meshes, outBytes, title, cam, baseDir, &outErr);
    }

    bool exportExePlayer(const SceneStore& scene, std::span<const CanonicalMesh> meshes,
                         std::vector<u8>& outBytes, const std::string& title,
                         const ViewportCamera* cam, std::string& outErr) override {
        io::ExePlayerExportOptions exeOpts{};
        exeOpts.title             = title;
        exeOpts.perspectiveCamera = cam;
        exeOpts.sceneBaseDir      = mgr_->rootScenePath().parent_path();
        return io::exportSceneToExePlayerBytes(scene, meshes, outBytes, exeOpts, &outErr);
    }

    bool loadStockAsset(const StockAssetParams& sap, SceneStore& targetScene,
                        hash::LoadedStockAsset& outAsset, std::string& outErr,
                        f64 mmToSceneScale) override {
        const auto* extra = stockSearchRoots_.empty() ? nullptr : &stockSearchRoots_;
        return hash::loadStockAssetCombinedMesh(sap, targetScene, outAsset, &outErr, mmToSceneScale, extra);
    }

private:
    std::shared_ptr<io::FileInstanceManager> mgr_;
    std::function<io::FileUpdate(bool)>      refreshCb_;
    std::vector<std::filesystem::path>       stockSearchRoots_;
};

} // namespace

std::shared_ptr<HostFileRuntime> createDefaultHostFileRuntime(
    SceneStore& /*scene*/,
    std::vector<CanonicalMesh>* /*meshes*/,
    HostViewportAccessor& viewport) {
    auto mgr = viewport.projectFiles ? viewport.projectFiles : std::make_shared<io::FileInstanceManager>();
    viewport.projectFiles = mgr;
    return std::make_shared<DesktopHostFileRuntime>(
        std::move(mgr), viewport.refreshLinkedParts, viewport.stockSearchRoots);
}

} // namespace frame::editor

#pragma once

#include "core/job_system.hpp"
#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"
#include "io/mesh_io.hpp"
#include "io/gltf_channels.hpp"

#include <map>
#include "scene/scene_store.hpp"

#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace frame::io {

struct ParsedGltfScene;

// For morph.importSkeleton the selected clip, target and timing are explicit.
// An invalid target requests a new mesh in the same atomic glTF import.
struct GltfSkeletonImport {
    EntityId target = EntityId::invalid();
    size_t skinIndex = 0, animationIndex = 0;
    bool clearExisting = false;
    morph_math::SkeletonSampling timing;
    std::vector<f64> times;
    std::vector<f64> frames;
    size_t firstPose = 0;
};

bool importSkeleton(const ParsedGltfScene& data, const std::string& fallbackName,
                    SceneStore& scene, std::vector<CanonicalMesh>& meshes, JobSystem& jobs,
                    GltfSkeletonImport& request, std::string* error);

// Binary glTF 2.0 (.glb) Importer & Exporter (WASM-clean, zero external JSON/glTF dependencies).
// Frame contract: glTF coordinates are meters, right-handed Y-up, NO axis swap!
bool importGlbBytes(std::span<const u8> bytes,
                    const std::string& fallbackName,
                    SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes,
                    JobSystem& jobs,
                    MeshImportResult& outResult,
                    bool merge = false,
                    std::string* outError = nullptr,
                     const ImportFiles* files = nullptr);

// Both hosts emit the same binary glTF document. The host owns the BIN
// blocks (native bytes, or Blob parts built directly from GPU readbacks).
struct GlbWriter {
    struct View { u32 offset, length, target; };
    struct Accessor {
        u32 view, count, component;
        const char* type;
        Aabb3f bounds;
        u32 filled = 0;
    };
    struct Streams { u32 position, normal, uv = kInvalidU32; auto operator<=>(const Streams&) const = default; };
    struct Primitive {
        Streams attributes;
        u32 index, material;
        auto operator<=>(const Primitive&) const = default;
    };
    struct Node {
        std::string name;
        Mat4d matrix;
        u32 mesh = kInvalidU32;
        std::vector<u32> children;
    };
    struct Material {
        MaterialRecord fields;
        u32 color, emission, orm, normal, occlusion, alphaMode;
    };
    struct Texture {
        gltf_channels::Image recipe;
        std::string name, mime;
        u32 view = kInvalidU32;
    };

    std::vector<View> views;
    std::vector<Accessor> accessors;
    std::vector<Node> nodes;
    std::vector<u32> roots;
    std::vector<std::vector<Primitive>> meshes;
    std::vector<Material> materials;
    std::vector<Texture> textures;
    std::map<gltf_channels::Image, u32> textureIndices;
    u32 binBytes = 0;

    u32 view(u64 length, u32 target);
    bool attributes(Streams& ids, u32 count, bool uv);
    u32 indices(u32 count);
    bool vertices(const Streams& ids, std::span<const Vec3f> positions, std::span<const Vec3f> normals,
                  std::span<const u32> packed, std::span<const u32> corners, Vec3f* posOut, Vec3f* normalOut,
                  Vec2f* projected, u32* expanded, const gltf_channels::Projection* projection, u32 count);
    bool node(std::string name, Mat4d matrix, u32 parent, bool millimetres);
    u32 material(const MaterialRecord&, const gltf_channels::Plan&, u32 emission);
    // An empty prefix denotes an external image URI. The MIME probe requires
    // at most twelve bytes even when the encoded payload is large.
    bool image(u32 index, std::span<const u8> prefix, u32 length, std::string name);
    bool finish(std::vector<u8>& header) const;
};

struct GltfImageSource {
    std::function<bool(const TextureAssetRecord&, std::vector<u8>&, u32&, u32&)> decode;
    std::function<bool(const Guid128&)> hasAlpha;
};

bool exportSceneToGlbBytes(const SceneStore& scene,
                           std::span<const CanonicalMesh> meshes,
                           std::vector<u8>& outBytes, const GltfImageSource& source = {}, std::string* error = nullptr);

bool saveGlbFile(const std::filesystem::path& path,
                 const SceneStore& scene,
                 std::span<const CanonicalMesh> meshes,
                 std::string* outError = nullptr, const GltfImageSource& source = {});

} // namespace frame::io

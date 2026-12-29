#include "io/gltf_io.hpp"
#include "core/expansion_budget.hpp"
#include "geometry/normal_map_kernel.hpp"
#include "io/gltf_channels.hpp"
#include "io/gzip_codec.hpp"
#include "io/extra_io.hpp"
#include "io/web_io.hpp"
#include "core/utf8_path.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <new>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace frame::io {

namespace {

bool gltfError(std::string* error, std::string message) {
    if (error) *error = std::move(message);
    return false;
}

bool finiteFloat(f64 value) {
    return std::isfinite(value) && std::abs(value) <= std::numeric_limits<f32>::max();
}

Mat4d quatToMat4d(f64 qx, f64 qy, f64 qz, f64 qw) {
    const f64 len = std::hypot(std::hypot(qx, qy), std::hypot(qz, qw));
    if (len < 1e-12) return Mat4d::identity();
    qx /= len; qy /= len; qz /= len; qw /= len;
    Mat4d r{};
    r.m[0]  = 1.0 - 2.0 * (qy * qy + qz * qz);
    r.m[1]  = 2.0 * (qx * qy + qz * qw);
    r.m[2]  = 2.0 * (qx * qz - qy * qw);
    r.m[4]  = 2.0 * (qx * qy - qz * qw);
    r.m[5]  = 1.0 - 2.0 * (qx * qx + qz * qz);
    r.m[6]  = 2.0 * (qy * qz + qx * qw);
    r.m[8]  = 2.0 * (qx * qz + qy * qw);
    r.m[9]  = 2.0 * (qy * qz - qx * qw);
    r.m[10] = 1.0 - 2.0 * (qx * qx + qy * qy);
    return r;
}

std::string jsonEscape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 4);
    constexpr char hex[] = "0123456789abcdef";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { out.push_back('\\'); out.push_back(c); }
        else if (c < 32) {
            out += "\\u00";
            out.push_back(hex[c >> 4]); out.push_back(hex[c & 15]);
        } else out.push_back(static_cast<char>(c));
    }
    return out;
}

std::string imageMime(std::span<const u8> data) {
    if (data.size() >= 8 && data[0] == 137 && std::memcmp(data.data() + 1, "PNG\r\n\x1a\n", 7) == 0) return "image/png";
    if (data.size() >= 3 && data[0] == 0xff && data[1] == 0xd8 && data[2] == 0xff) return "image/jpeg";
    if (data.size() >= 12 && std::memcmp(data.data(), "RIFF", 4) == 0 && std::memcmp(data.data() + 8, "WEBP", 4) == 0) return "image/webp";
    if (data.size() >= 2 && data[0] == 'B' && data[1] == 'M') return "image/bmp";
    return {};
}

bool readGltfFileBytes(const std::filesystem::path& path, std::vector<u8>& bytes,
                       size_t limit, std::string* error) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) return gltfError(error, "Failed to open glTF resource: " + pathToUtf8(path));
    const auto size = file.tellg();
    if (size < 0 || static_cast<u64>(size) > limit || static_cast<u64>(size) > bytes.max_size() ||
        static_cast<u64>(size) > ExpansionBudget::available(UINT64_MAX))
        return gltfError(error, "glTF resource size is invalid or exceeds its format limit");
    bytes.resize(static_cast<size_t>(size));
    file.seekg(0, std::ios::beg);
    if (!bytes.empty() && !file.read(reinterpret_cast<char*>(bytes.data()), size))
        return gltfError(error, "Truncated glTF resource: " + pathToUtf8(path));
    return true;
}

bool readGltfRelativeUri(std::string_view uri, const std::filesystem::path& base,
                         std::vector<u8>& out, std::string* error) {
    if (uri.empty() || uri.find("://") != std::string_view::npos) {
        return gltfError(error, "Unsupported glTF resource URI");
    }
    std::string decoded;
    decoded.reserve(uri.size());
    auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < uri.size(); ++i) {
        char c = uri[i];
        if (c == '%') {
            if (i + 2 >= uri.size() || hex(uri[i + 1]) < 0 || hex(uri[i + 2]) < 0)
                return gltfError(error, "Malformed escaped glTF URI");
            c = static_cast<char>(hex(uri[i + 1]) * 16 + hex(uri[i + 2]));
            i += 2;
        }
        if (!c) return gltfError(error, "NUL in glTF resource URI");
        decoded.push_back(c);
    }
    std::filesystem::path safePath;
    if (!resolveSafeRelativePath(base, decoded, safePath)) {
        return gltfError(error, "Blocked out-of-directory glTF resource URI: " + std::string(uri));
    }
    return readGltfFileBytes(safePath, out, out.max_size(), error);
}

Mat4d unpackMat12(const std::array<f64, 12>& p) {
    Mat4d m = Mat4d::identity();
    m.m[0] = p[0]; m.m[1] = p[1]; m.m[2]  = p[2];
    m.m[4] = p[3]; m.m[5] = p[4]; m.m[6]  = p[5];
    m.m[8] = p[6]; m.m[9] = p[7]; m.m[10] = p[8];
    m.m[12] = p[9]; m.m[13] = p[10]; m.m[14] = p[11];
    return m;
}

} // namespace

// =============================================================================
// Unified Phase 5b-2 glTF 2.0 / GLB Importer (delegates to decodeGltfWeb)
// =============================================================================

// Adapt decoded glTF to the same evaluator used by the browser. Keep the
// candidate tag and its tracks local until the complete clip is representable.
static bool applySkeletonClip(const ParsedGltfScene& data, const GltfSkinnedMeshRef* source,
                              std::span<const u32> welded, SceneStore& scene, EntityId owner,
                              const CanonicalMesh* mesh, GltfSkeletonImport& req, std::string* error) {
    using namespace morph_math;
    const auto& sk = data.skeletonData;
    if (req.skinIndex >= sk.skins.size() ||
        (req.animationIndex > 0 && req.animationIndex >= sk.animations.size()))
        return gltfError(error, "Invalid skeleton skin or animation index");
    const auto* anim = sk.animations.empty() ? nullptr : &sk.animations[req.animationIndex];
    const auto& skin = sk.skins[req.skinIndex];
    SkeletonBakeInput input{};
    input.units = sk.units;
    input.skin = {skin.joints, skin.inverseBindMatrices};
    input.nodes.reserve(sk.nodes.size());
    for (const auto& n : sk.nodes)
        input.nodes.push_back({n.parent, {n.t[0], n.t[1], n.t[2]}, n.r, {n.s[0], n.s[1], n.s[2]}, n.hasMatrix, n.matrix});
    if (anim) {
        input.hasAnimation = true;
        for (const auto& s : anim->samplers) {
            const auto mode = s.interpolation == "STEP" ? GltfSamplerInterp::Step :
                s.interpolation == "CUBICSPLINE" ? GltfSamplerInterp::CubicSpline : GltfSamplerInterp::Linear;
            input.animation.samplers.push_back({mode, s.comps, s.times, s.values});
        }
        for (const auto& c : anim->channels) {
            if (c.path != "translation" && c.path != "rotation" && c.path != "scale") continue;
            const auto path = c.path == "rotation" ? GltfChannelPath::Rotation :
                              c.path == "scale" ? GltfChannelPath::Scale : GltfChannelPath::Translation;
            input.animation.channels.push_back({c.node, c.sampler, path});
        }
    }
    if (source && size_t(source->meshIndex) < data.meshes.size()) {
        input.meshNodeIndex = source->nodeIndex;
        const auto& src = data.meshes[source->meshIndex];
        if (src.hasSkin) {
            input.hasSourceSkin = true;
            auto& out = input.sourceSkin;
            if (welded.empty()) out = {src.positions, src.skinJoints, src.skinWeights};
            else {
                out.positions.reserve(welded.size()*3);
                out.joints.reserve(welded.size()*4);
                out.weights.reserve(welded.size()*4);
                for (size_t i : welded) {
                    if (i >= src.positions.size()/3 || i >= src.skinJoints.size()/4 || i >= src.skinWeights.size()/4)
                        return gltfError(error, "Missing skin vertex after welding");
                    out.positions.insert(out.positions.end(), &src.positions[i*3], &src.positions[i*3]+3);
                    out.joints.insert(out.joints.end(), &src.skinJoints[i*4], &src.skinJoints[i*4]+4);
                    out.weights.insert(out.weights.end(), &src.skinWeights[i*4], &src.skinWeights[i*4]+4);
                }
            }
        }
    }
    MorphTag tag;
    if (const auto* old = scene.morphTag(owner)) tag = *old;
    const EntityId spline = scene.resolveSplineSource(owner);
    if (spline.isValid()) {
        const auto* sd = scene.splineData(spline);
        if (!sd) return gltfError(error, "Missing skeleton target spline");
        if (!tag.isSplineDomain || tag.restCage.vertices.empty()) tag.captureSplineRest(sd->cage);
        input.isSpline = true;
        const auto& cage = tag.restCage;
        for (const auto& v : cage.vertices) input.targetPositions.push_back(v.pos);
        for (size_t i = 0; i < cage.segments.size(); ++i) {
            const auto& s = cage.segments[i];
            input.targetSegments.push_back({s.id.empty() ? "e" + std::to_string(i) : s.id, s.a, s.b, s.ha, s.hb});
        }
    } else {
        if (!mesh || scene.kinds()[scene.toDense(owner)] != EntityKind::Mesh)
            return gltfError(error, "Skeleton requires an editable spline or mesh");
        if (tag.isSplineDomain || tag.restPositions.empty()) tag.capturePolygonRest(*mesh);
        if (tag.restPositions.size() != mesh->positions.size())
            return gltfError(error, "Skeleton mesh topology does not match its rest pose");
        for (auto v : tag.restPositions) input.targetPositions.push_back({v.x,v.y,v.z});
    }
    input.sampleTimes = req.times;
    input.sampling = req.timing;
    auto baked = bakeSkeletonPoses(input);
    if (baked.error) return gltfError(error, baked.error);

    if (req.clearExisting) tag.poses.clear();
    req.firstPose = tag.poses.size();
    if (baked.poses.size() > UINT32_MAX - req.firstPose)
        return gltfError(error, "Morph pose index overflow");
    const Guid128 guid = scene.guids()[scene.toDense(owner)];
    if (tag.uid.empty()) tag.uid = scene.allocateFreshGuid().toHex();
    const std::string path = "tag:" + tag.uid + ":";
    std::string prefix = anim && !anim->name.empty() ? anim->name : "Anim";
    std::replace(prefix.begin(), prefix.end(), ':', '_');
    std::unordered_set<std::string> names;
    for (const auto& pose : tag.poses) names.insert(pose.name);
    std::vector<AnimationTrack> added;
    added.reserve(baked.frames.size());
    tag.poses.reserve(req.firstPose + baked.poses.size());
    for (size_t i = 0; i < baked.poses.size(); ++i) {
        auto& pose = tag.poses.emplace_back();
        pose.id = scene.allocateFreshGuid().toHex();
        const auto base = prefix + "_" + std::to_string(i);
        pose.name = base;
        for (size_t j = 1; !names.insert(pose.name).second; ++j) pose.name = base + "_" + std::to_string(j);
        auto& sourcePose = baked.poses[i];
        pose.deltas.reserve(sourcePose.points.size());
        pose.handleDeltas.reserve(sourcePose.handles.size());
        for (const auto& [index, delta] : sourcePose.points) pose.deltas.emplace_back(index, delta.toFloat());
        for (auto& [key, delta] : sourcePose.handles) pose.handleDeltas.emplace_back(std::move(key), delta.toFloat());
        if (baked.frames.empty()) continue;
        auto& track = added.emplace_back();
        track.targetGuid = guid;
        track.channel = AnimChannelKind::CustomProperty;
        track.propertyPath = path + pose.name;
        track.keys.reserve(std::min<size_t>(5, baked.frames.size()));
        baked.poseKeys(i, [&](size_t key) {
            auto& k = track.keys.emplace_back();
            k.frame = baked.frames[key]; k.value = key == i ? 100.0 : 0.0;
            k.interp = InterpMode::Linear; k.autoTangent = false;
        });
        pose.weight = track.evaluate(scene.animation().timeline().currentFrame);
    }
    tag.mode = MorphMode::Solve;
    tag.activePoseIndex = static_cast<u32>(req.firstPose);
    tag.activePoseId = tag.poses[req.firstPose].id;
    ++tag.evalRevision;
    auto& tracks = scene.animation().tracksMut();
    tracks.reserve(tracks.size()+added.size());
    scene.ensureMorphTag(owner) = std::move(tag);
    if (req.clearExisting) std::erase_if(tracks, [&](const AnimationTrack& t) {
        return t.targetGuid == guid && (t.propertyPath.starts_with(path) || t.propertyPath.starts_with("morph."));
    });
    for (auto& track : added) tracks.push_back(std::move(track));
    auto& end = scene.animation().timeline().endFrame;
    if (!baked.frames.empty()) end = std::max(end, baked.frames.back());
    req.frames = std::move(baked.frames);
    req.target = owner;
    scene.markCadDirty();
    return true;
}

static bool importGltfDecoded(const ParsedGltfScene& parsed, GltfSkeletonImport* request,
                                const std::string& fallbackName,
                                SceneStore& scene,
                                std::vector<CanonicalMesh>& meshes,
                                JobSystem& jobs,
                                MeshImportResult& outResult,
                                bool merge,
                                std::string* outError,
                                size_t meshBase) {
    outResult = MeshImportResult{};


    // Capture pre-merge state so Undo/Redo atomically reverts imported textures, materials,
    // MorphTags (incl. step 5 & step 7 skeleton baking), animation tracks, and timeline endFrame (C-28 / C25-01).
    const size_t mergeTexBefore = merge ? scene.textureAssets().size() : 0u;
    const size_t mergeMatsBefore = merge ? scene.materials().size() : 0u;
    const auto mergeAnimBefore = merge ? scene.animation().tracks() : std::vector<AnimationTrack>{};
    const auto mergePointBefore = merge ? scene.animation().pointTracks() : std::vector<PointDeformTrack>{};
    const TimelineState mergeTimelineBefore = merge ? scene.animation().timeline() : TimelineState{};

    // 1. Images -> SceneStore::textureAssets()
    std::vector<u32> imageToAssetIdx(parsed.images.size(), kInvalidU32);
    for (size_t i = 0; i < parsed.images.size(); ++i) {
        const auto& img = parsed.images[i];
        const auto bytes = img.payload();
        if (!img.valid || bytes.empty()) continue;
        TextureAssetRecord rec{};
        rec.uid = nextImportGuid();
        rec.path = img.name.empty() ? ("glb_image_" + std::to_string(i)) : img.name;
        rec.encodedBytes.assign(bytes.begin(), bytes.end());
        imageToAssetIdx[i] = scene.addTextureAsset(std::move(rec));
        ++outResult.importedAssets;
    }

    auto resolveAsset = [&](i32 idx) -> u32 {
        if (idx < 0 || static_cast<size_t>(idx) >= imageToAssetIdx.size()) return kInvalidU32;
        return imageToAssetIdx[static_cast<size_t>(idx)];
    };

    // 2. Materials -> SceneStore::materials()
    std::vector<u32> gltfMatToSceneMat(parsed.materials.size(), kInvalidU32);
    for (size_t i = 0; i < parsed.materials.size(); ++i) {
        const auto& gm = parsed.materials[i];
        MaterialRecord mr{};
        mr.uid = nextImportGuid();
        mr.name = gm.name.empty() ? ("Material " + std::to_string(i + 1u)) : gm.name;
        mr.h = gm.h;
        mr.s = gm.s;
        mr.l = gm.l;
        mr.rough = std::clamp(gm.rough, 0.0, 100.0);
        mr.metal = std::clamp(gm.metal, 0.0, 100.0);
        mr.emm = std::clamp(gm.emm, 0.0, 100.0);
        mr.opac = std::clamp(std::max(gm.opac, gm.transmission), 0.0, 100.0);
        mr.bump = std::clamp(gm.bump, 0.0, 500.0);
        mr.aoStrength = std::clamp(gm.aoStrength, 0.0, 100.0);
        mr.alphaMode = gm.alphaMode;
        mr.alphaCutoff = std::clamp(gm.alphaCutoff, 0.0, 100.0);
        mr.ior = std::clamp(gm.ior, 1.0, 4.0);
        auto bindMap = [&](u32 slot, i32 imgIdx) {
            if (const u32 a = resolveAsset(imgIdx); a != kInvalidU32) {
                mr.mapAssets[slot] = a;
                if (a < scene.textureAssets().size()) mr.mapGuids[slot] = scene.textureAssets()[a].uid;
            }
        };
        mr.opacityChannel = 3;
        mr.roughChannel = 1;
        mr.metalChannel = 2;
        bindMap(kMapColor, gm.image);
        if (gm.alphaMode == 2 || gm.alphaMode == 3) bindMap(kMapOpacity, gm.image);
        bindMap(kMapMetalRough, gm.metalRoughImage);
        bindMap(kMapRough, gm.metalRoughImage);
        bindMap(kMapMetal, gm.metalRoughImage);
        bindMap(kMapNormal, gm.normalImage);
        bindMap(kMapAo, gm.aoImage);
        bindMap(kMapEmission, gm.emissionImage);
        gltfMatToSceneMat[i] = scene.addMaterial(std::move(mr));
        ++outResult.importedMaterials;
    }

    // 3. Meshes -> CanonicalMesh (preserving welded positions, crease-split UVs, face material slots, skin & morph targets)
    struct ImportedMeshInfo {
        u32                               meshIndex = kInvalidU32;
        u32                               baseMatId = kInvalidU32;
        BoundingSphere4f                  sphere{};
        std::vector<u32>                  skinVerts;
        std::vector<GltfWebMorphTarget>   remappedMorphTargets;
    };

    std::vector<ImportedMeshInfo> meshInfos(parsed.meshes.size());
    for (size_t mi = 0; mi < parsed.meshes.size(); ++mi) {
        const auto& gm = parsed.meshes[mi];
        const size_t vc = gm.positions.size() / 3u;
        const size_t tc = gm.indices.size() / 3u;
        if (vc == 0u || tc == 0u) continue;

        CanonicalMesh cm{};
        cm.name = gm.name.empty() ? (fallbackName + "_" + std::to_string(mi)) : gm.name;
        cm.assignScaledPositions(gm.positions, 1.0);
        cm.indices = gm.indices;

        u32 baseMat = kInvalidU32;
        MaterialSlotMap matToSlot;
        const bool useTriMats = (gm.ranges.size() > 1u);
        if (useTriMats) cm.triMaterialIds.assign(tc, 0u);
        for (const auto& r : gm.ranges) {
            u32 sceneMat = kInvalidU32;
            if (r.material >= 0 && static_cast<size_t>(r.material) < gltfMatToSceneMat.size()) {
                sceneMat = gltfMatToSceneMat[static_cast<size_t>(r.material)];
            }
            if (baseMat == kInvalidU32 && sceneMat != kInvalidU32) baseMat = sceneMat;
            if (useTriMats && sceneMat != kInvalidU32) {
                const auto slot = cm.materialSlot(sceneMat, matToSlot);
                const size_t endT = std::min<size_t>(tc, static_cast<size_t>(r.start) + static_cast<size_t>(r.count));
                if (r.start < endT) cm.triMaterialIds.fill(r.start, endT - r.start, slot);
            }
        }

        std::vector<Vec2f> cornerUvs;
        if (gm.hasUV && gm.uv.size() == tc * 6u) {
            cornerUvs.resize(tc * 3u);
            for (size_t c = 0; c < tc * 3u; ++c) {
                cornerUvs[c] = {gm.uv[c * 2u], gm.uv[c * 2u + 1u]};
            }
        }

        cm.creaseAngleDeg = 44.0f;
        cm.computeCreaseNormals(cornerUvs.empty() ? std::span<const Vec2f>{} : std::span<const Vec2f>(cornerUvs));
        cm.recomputeBounds();
        if (!std::isfinite(cm.sphere.x) || !std::isfinite(cm.sphere.y) ||
            !std::isfinite(cm.sphere.z) || !std::isfinite(cm.sphere.r)) {
            return gltfError(outError, "glTF mesh bounds exceed finite geometry range");
        }

        const bool skin = gm.hasSkin && gm.skinJoints.size() == vc * 4u && gm.skinWeights.size() == vc * 4u;
        if (skin || !gm.morphTargets.empty()) {
            // Shading splits change rows, never corner order. The decoder already
            // welded the original vertices and assigned each its first input row.
            std::vector<u32> sources(cm.positions.size(), kInvalidU32);
            for (size_t c = 0; c < cm.indices.size(); ++c) {
                if (cm.indices[c] >= sources.size() || gm.indices[c] >= vc)
                    return gltfError(outError, "Invalid glTF shading row");
                sources[cm.indices[c]] = gm.indices[c];
            }
            if (!gm.morphTargets.empty()) {
                meshInfos[mi].remappedMorphTargets.resize(gm.morphTargets.size());
                for (size_t ti = 0; ti < gm.morphTargets.size(); ++ti) {
                    std::unordered_map<u32, Vec3f> deltaByOrig;
                    deltaByOrig.reserve(gm.morphTargets[ti].deltas.size());
                    for (const auto& [ov, dv] : gm.morphTargets[ti].deltas) deltaByOrig.emplace(ov, dv);
                    auto& dstMt = meshInfos[mi].remappedMorphTargets[ti];
                    for (size_t k = 0; k < sources.size(); ++k) {
                        if (auto it = deltaByOrig.find(sources[k]); it != deltaByOrig.end())
                            dstMt.deltas.push_back({static_cast<u32>(k), it->second});
                    }
                }
            }
            if (skin) meshInfos[mi].skinVerts = std::move(sources);
        }

        if (meshBase + meshes.size() >= kInvalidU32) return gltfError(outError, "Too many glTF meshes");
        meshInfos[mi].meshIndex = static_cast<u32>(meshBase + meshes.size());
        meshInfos[mi].baseMatId = baseMat;
        meshInfos[mi].sphere    = cm.sphere;
        meshes.push_back(std::move(cm));
        ++outResult.importedMeshes;
    }

    // 4. Objects -> SceneStore Hierarchy
    std::vector<EntityId> objEntities(parsed.objects.size(), EntityId::invalid());
    std::unordered_map<i32, EntityId> gltfNodeToEntity;

    for (size_t oi = 0; oi < parsed.objects.size(); ++oi) {
        const auto& obj = parsed.objects[oi];
        const EntityId parentEid = (obj.parentIndex >= 0 && static_cast<size_t>(obj.parentIndex) < oi)
            ? objEntities[static_cast<size_t>(obj.parentIndex)] : EntityId::invalid();
        const Mat4d local = unpackMat12(obj.matrix);
        for (f64 v : local.m) if (!std::isfinite(v)) return gltfError(outError, "Non-finite glTF node transform");

        EntityCreateDesc desc{};
        desc.guid   = nextImportGuid();
        desc.name   = obj.name.empty() ? ("Object " + std::to_string(oi + 1u)) : obj.name;
        desc.parent = parentEid;
        desc.local  = local;
        desc.kind   = EntityKind::Group;

        if (obj.meshIndex >= 0 && static_cast<size_t>(obj.meshIndex) < meshInfos.size() &&
            meshInfos[static_cast<size_t>(obj.meshIndex)].meshIndex != kInvalidU32) {
            const auto& info = meshInfos[static_cast<size_t>(obj.meshIndex)];
            desc.kind        = EntityKind::Mesh;
            desc.meshIndex   = info.meshIndex;
            desc.materialId  = info.baseMatId;
            desc.localSphere = info.sphere;
        }

        const EntityId eid = scene.createEntity(desc);
        objEntities[oi] = eid;
        if (obj.gltfNodeIndex >= 0) gltfNodeToEntity[obj.gltfNodeIndex] = eid;
        if (!parentEid.isValid()) outResult.rootEntities.push_back(eid);
        ++outResult.importedEntities;

        // 5. Optional glTF Morph Targets -> MorphTag
        if (obj.meshIndex >= 0 && static_cast<size_t>(obj.meshIndex) < meshInfos.size()) {
            const auto& info = meshInfos[static_cast<size_t>(obj.meshIndex)];
            if (!info.remappedMorphTargets.empty() && info.meshIndex >= meshBase &&
                info.meshIndex - meshBase < meshes.size()) {
                auto& mt = scene.ensureMorphTag(eid);
                mt.capturePolygonRest(meshes[info.meshIndex - meshBase]);
                for (size_t ti = 0; ti < info.remappedMorphTargets.size(); ++ti) {
                    MorphPose mp{};
                    mp.id   = "gltf_target_" + std::to_string(ti);
                    mp.name = "Target " + std::to_string(ti + 1u);
                    mp.deltas = info.remappedMorphTargets[ti].deltas;
                    mt.poses.push_back(std::move(mp));
                }
            }
        }
    }

    // 6. Optional glTF Animations -> 60fps AnimationSystem
    if (!request && parsed.hasSkeletonData && !parsed.skeletonData.animations.empty()) {
        const auto& anim0 = parsed.skeletonData.animations[0];
        f64 maxFrame = 60.0;
        for (const auto& ch : anim0.channels) {
            if (ch.sampler < 0 || static_cast<size_t>(ch.sampler) >= anim0.samplers.size()) continue;
            const auto& sp = anim0.samplers[static_cast<size_t>(ch.sampler)];
            if (!sp.valid || sp.times.empty()) continue;
            auto itE = gltfNodeToEntity.find(ch.node);
            if (itE == gltfNodeToEntity.end() || !itE->second.isValid()) continue;
            const EntityId teid = itE->second;
            const Guid128 tg = scene.guids()[scene.toDense(teid)];

            if ((ch.path == "translation" || ch.path == "scale") && sp.comps == 3u) {
                const size_t nk = std::min(sp.times.size(), sp.values.size() / 3u);
                const f64 scale = ch.path == "translation" ? 1000.0 : 1.0;
                const AnimChannelKind cx = (ch.path == "translation") ? AnimChannelKind::PosX : AnimChannelKind::SclX;
                const AnimChannelKind cy = (ch.path == "translation") ? AnimChannelKind::PosY : AnimChannelKind::SclY;
                const AnimChannelKind cz = (ch.path == "translation") ? AnimChannelKind::PosZ : AnimChannelKind::SclZ;
                for (size_t k = 0; k < nk; ++k) {
                    const f64 fr = sp.times[k] * 60.0;
                    maxFrame = std::max(maxFrame, fr);
                    scene.animation().setKey(tg, cx, fr, sp.values[k * 3u + 0u] * scale);
                    scene.animation().setKey(tg, cy, fr, sp.values[k * 3u + 1u] * scale);
                    scene.animation().setKey(tg, cz, fr, sp.values[k * 3u + 2u] * scale);
                }
            } else if (ch.path == "rotation" && sp.comps == 4u) {
                const size_t nk = std::min(sp.times.size(), sp.values.size() / 4u);
                for (size_t k = 0; k < nk; ++k) {
                    const f64 fr = sp.times[k] * 60.0;
                    maxFrame = std::max(maxFrame, fr);
                    const Mat4d rm = quatToMat4d(sp.values[k * 4u + 0u], sp.values[k * 4u + 1u],
                                                 sp.values[k * 4u + 2u], sp.values[k * 4u + 3u]);
                    const Vec3d deg = Mat4d::extractEulerXYZ(rm) * (180.0 / kPiD);
                    scene.animation().setKey(tg, AnimChannelKind::RotX, fr, deg.x);
                    scene.animation().setKey(tg, AnimChannelKind::RotY, fr, deg.y);
                    scene.animation().setKey(tg, AnimChannelKind::RotZ, fr, deg.z);
                }
            } else if (ch.path == "weights" && sp.comps == 1u) {
                const MorphTag* mt = scene.morphTag(teid);
                if (mt && !mt->poses.empty()) {
                    const size_t nTargets = mt->poses.size();
                    for (size_t k = 0; k < sp.times.size(); ++k) {
                        const f64 fr = sp.times[k] * 60.0;
                        maxFrame = std::max(maxFrame, fr);
                        for (size_t p = 0; p < nTargets && k * nTargets + p < sp.values.size(); ++p) {
                            scene.animation().setPropertyKey(tg, "morph." + std::to_string(p), fr, sp.values[k * nTargets + p] * 100.0);
                        }
                    }
                }
            }
        }
        scene.animation().timeline().endFrame = std::max(scene.animation().timeline().endFrame, std::ceil(maxFrame));
    }

    // 7. Standard GLB imports and explicit clip imports share the C++ skeleton evaluator.
    const auto& sk = parsed.skeletonData;
    for (const auto& sm : sk.skinnedMeshes) {
        if (size_t(sm.skinIndex) >= sk.skins.size() || size_t(sm.meshIndex) >= meshInfos.size()) continue;
        if (request && size_t(sm.skinIndex) != request->skinIndex) continue;
        const auto entity = gltfNodeToEntity.find(sm.nodeIndex);
        if (entity == gltfNodeToEntity.end() || !entity->second.isValid()) continue;
        const auto& info = meshInfos[sm.meshIndex];
        if (info.meshIndex < meshBase || info.meshIndex - meshBase >= meshes.size()) continue;
        const auto& rest = meshes[info.meshIndex - meshBase];
        if (!request && (info.skinVerts.empty() || sk.skins[sm.skinIndex].joints.empty())) continue;
        GltfSkeletonImport standard;
        standard.skinIndex = size_t(sm.skinIndex);
        standard.timing.duration = sk.animations.empty() ? 0.0 : sk.animations[0].duration;
        standard.timing.keyframes = standard.timing.duration > 0;
        standard.timing.samples = standard.timing.keyframes ? 0 : 1;
        if (!applySkeletonClip(parsed, &sm, info.skinVerts, scene, entity->second, &rest,
                               request ? *request : standard, outError)) return false;
        if (request) break;
        if (!standard.timing.keyframes) scene.morphTag(entity->second)->setPoseWeight(static_cast<u32>(standard.firstPose), 100);
    }
    if (request && !request->target.isValid()) return gltfError(outError, "No editable mesh for the selected skin");

    if (merge) {
        HistoryEntry mergeHist{};
        mergeHist.label = request ? "Import Skeleton Morph" : "Import GLB";
        std::vector<TextureAssetRecord> addedTexRecords;
        std::vector<Guid128> addedTexUids;
        for (size_t ti = mergeTexBefore; ti < scene.textureAssets().size(); ++ti) {
            addedTexRecords.push_back(scene.textureAssets()[ti]);
            addedTexUids.push_back(scene.textureAssets()[ti].uid);
        }
        const auto mergeAnimAfter = scene.animation().tracks();
        const auto mergePointAfter = scene.animation().pointTracks();
        const TimelineState mergeTimelineAfter = scene.animation().timeline();
        const bool animChanged = (mergeAnimAfter.size() != mergeAnimBefore.size()) ||
                                 (mergePointAfter.size() != mergePointBefore.size()) ||
                                 (mergeTimelineAfter.startFrame != mergeTimelineBefore.startFrame) ||
                                 (mergeTimelineAfter.endFrame != mergeTimelineBefore.endFrame);
        if (!addedTexRecords.empty() || animChanged) {
            HistoryCustomOp auxOp{};
            u64 approx = 256u + (mergeAnimBefore.size() + mergeAnimAfter.size()) * 256u +
                         (mergePointBefore.size() + mergePointAfter.size()) * 512u;
            for (const auto& tr : addedTexRecords) approx += sizeof(TextureAssetRecord) + tr.path.size() + tr.encodedBytes.size();
            auxOp.approxBytes = approx;
            auxOp.sceneUndoFn = [addedTexUids = std::move(addedTexUids), animChanged, mergeAnimBefore,
                                 mergePointBefore, mergeTimelineBefore](SceneStore& self) {
                for (auto it = addedTexUids.rbegin(); it != addedTexUids.rend(); ++it) {
                    self.removeTextureAssetByGuid(*it);
                }
                if (animChanged) {
                    const f64 liveFrame = self.animation().timeline().currentFrame;
                    self.animation().tracksMut()      = mergeAnimBefore;
                    self.animation().pointTracksMut() = mergePointBefore;
                    self.animation().timeline()       = mergeTimelineBefore;
                    self.animation().timeline().currentFrame = liveFrame;
                }
            };
            auxOp.sceneRedoFn = [addedTexRecords = std::move(addedTexRecords), animChanged, mergeAnimAfter,
                                 mergePointAfter, mergeTimelineAfter](SceneStore& self) {
                for (const auto& rec : addedTexRecords) {
                    if (self.findTextureAssetByGuid(rec.uid) == kInvalidU32) {
                        self.addTextureAsset(rec);
                    }
                }
                if (animChanged) {
                    const f64 liveFrame = self.animation().timeline().currentFrame;
                    self.animation().tracksMut()      = mergeAnimAfter;
                    self.animation().pointTracksMut() = mergePointAfter;
                    self.animation().timeline()       = mergeTimelineAfter;
                    self.animation().timeline().currentFrame = liveFrame;
                }
            };
            mergeHist.ops.push_back(std::move(auxOp));
        }
        // Record added materials BEFORE entities so Undo deletes entities first then prunes materials,
        // and Redo restores materials first then restores entities (with final MorphTags!).
        for (size_t mi = mergeMatsBefore; mi < scene.materials().size(); ++mi) {
            mergeHist.ops.push_back(HistoryMaterialOp{static_cast<u32>(mi), true, MaterialRecord{}, scene.materials()[mi]});
        }
        for (EntityId eid : objEntities) {
            if (eid.isValid() && scene.isAlive(eid)) {
                mergeHist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(eid)});
            }
        }
        if (!mergeHist.ops.empty()) scene.commitHistory(std::move(mergeHist));
    }

    scene.evaluateHierarchy(jobs);
    for (EntityId eid : objEntities) {
        if (!eid.isValid()) continue;
        const u32 i = scene.toDense(eid);
        const Mat4d& world = scene.worldTransforms()[i];
        for (f64 value : world.m) if (!std::isfinite(value)) return gltfError(outError, "Non-finite glTF world transform");
        const u32 meshIndex = scene.meshIndices()[i];
        if (meshIndex == kInvalidU32) continue;
        if (meshIndex < meshBase || meshIndex - meshBase >= meshes.size()) return gltfError(outError, "Invalid imported mesh index");
        for (const Vec3f p : meshes[meshIndex - meshBase].positions) {
            const Vec3d wp = world.transformPoint({p.x, p.y, p.z});
            if (!finiteFloat(wp.x) || !finiteFloat(wp.y) || !finiteFloat(wp.z)) {
                return gltfError(outError, "glTF world coordinates exceed finite Float32 geometry range");
            }
            outResult.worldBounds.expand(wp.toFloat());
        }
    }
    return outResult.importedEntities > 0;
}

static bool importGltfStaged(std::span<const u8> bytes,
                             const std::filesystem::path* folder,
                             const std::string& fallbackName,
                             SceneStore& scene,
                             std::vector<CanonicalMesh>& meshes,
                             JobSystem& jobs,
                             MeshImportResult& outResult,
                             bool merge,
                             std::string* outError,
                             const ParsedGltfScene* source = nullptr, GltfSkeletonImport* request = nullptr) {
    outResult = {};
    if (outError) outError->clear();
#if defined(__cpp_exceptions)
    try {
#endif
        ParsedGltfScene decoded;
        if (!source) {
            GltfDecodeOptions opts{};
            opts.units = 1.0;
            opts.borrowInputImages = !folder;
            std::unordered_map<std::string, std::optional<std::vector<u8>>> files;
            if (folder) opts.externalResource = [&](std::string_view uri, std::span<const u8>& view) {
                auto [it, fresh] = files.try_emplace(std::string(uri));
                auto& data = it->second;
                if (fresh && !readGltfRelativeUri(uri, *folder, data.emplace(), nullptr)) data.reset();
                if (!data) return false;
                view = *data;
                return true;
            };
            if (!decodeGltfWeb(bytes, {}, decoded, outError, opts)) return false;
            source = &decoded;
        }
        SceneStore staged = scene;
        if (!merge) staged.clear();
        staged.setCanonicalMeshesRef(nullptr);
        staged.setSurfaceClonerMeshes({});
        std::vector<CanonicalMesh> importedMeshes;
        MeshImportResult importedResult;
        const size_t meshBase = merge ? meshes.size() : 0;
        if (!importGltfDecoded(*source, request, fallbackName, staged, importedMeshes, jobs, importedResult, merge, outError, meshBase)) {
            return false;
        }
        for (const auto& mesh : importedMeshes) {
            if (!finiteImportMeshMetrics(mesh)) {
                return gltfError(outError, "glTF mesh normals or bounds exceed finite geometry range");
            }
        }
        if (merge) {
            if (importedMeshes.size() > meshes.max_size() - meshes.size()) return gltfError(outError, "glTF mesh array overflow");
            meshes.reserve(meshes.size() + importedMeshes.size());
            for (auto& mesh : importedMeshes) meshes.push_back(std::move(mesh));
        } else {
            meshes = std::move(importedMeshes);
        }
        scene = std::move(staged);
        scene.setCanonicalMeshesRef(&meshes);
        scene.setSurfaceClonerMeshes(meshes);
        outResult = std::move(importedResult);
        return true;
#if defined(__cpp_exceptions)
    } catch (const std::bad_alloc&) {
        return gltfError(outError, "Insufficient memory for glTF import");
    } catch (const std::length_error&) {
        return gltfError(outError, "glTF allocation exceeds the supported container size");
    }
#endif
}

bool importSkeleton(const ParsedGltfScene& data, const std::string& fallbackName,
                    SceneStore& scene, std::vector<CanonicalMesh>& meshes, JobSystem& jobs,
                    GltfSkeletonImport& request, std::string* error) {
    if (!request.target.isValid()) {
        MeshImportResult result{};
        return importGltfStaged({}, {}, fallbackName, scene, meshes, jobs, result, true, error, &data, &request);
    }
    if (!scene.isAlive(request.target)) return gltfError(error, "Missing skeleton target");
    const auto mi = scene.meshIndices()[scene.toDense(request.target)];
    const GltfSkinnedMeshRef* source = nullptr;
    for (const auto& sm : data.skeletonData.skinnedMeshes) {
        if (size_t(sm.skinIndex) == request.skinIndex) { source = &sm; break; }
    }
    return applySkeletonClip(data, source, {}, scene, request.target, mi < meshes.size() ? &meshes[mi] : nullptr,
                             request, error);
}

bool importGlbBytes(std::span<const u8> bytes, const std::string& fallbackName,
                    SceneStore& scene, std::vector<CanonicalMesh>& meshes,
                    JobSystem& jobs, MeshImportResult& outResult, bool merge, std::string* outError) {
    return importGltfStaged(bytes, {}, fallbackName, scene, meshes, jobs, outResult, merge, outError);
}

bool importGltfJsonFile(const std::filesystem::path& path, SceneStore& scene,
                        std::vector<CanonicalMesh>& meshes, JobSystem& jobs, MeshImportResult& outResult,
                        bool merge, std::string* outError) {
    outResult = {};
    if (outError) outError->clear();
#if defined(__cpp_exceptions)
    try {
#endif
        std::vector<u8> jsonBytes;
        if (!readGltfFileBytes(path, jsonBytes, jsonBytes.max_size(), outError)) return false;
        const auto folder = path.parent_path();
        return importGltfStaged(jsonBytes, &folder, pathToUtf8(path.stem()), scene, meshes, jobs, outResult, merge, outError);
#if defined(__cpp_exceptions)
    } catch (const std::bad_alloc&) { return gltfError(outError, "Insufficient memory for glTF resources"); }
      catch (const std::length_error&) { return gltfError(outError, "Oversized glTF resource allocation"); }
      catch (const std::filesystem::filesystem_error& e) { return gltfError(outError, e.what()); }
#endif
}

bool loadGlbFile(const std::filesystem::path& path,
                 SceneStore& scene,
                 std::vector<CanonicalMesh>& meshes,
                 JobSystem& jobs,
                 MeshImportResult& outResult,
                 bool merge,
                 std::string* outError) {
    outResult = {};
#if defined(__cpp_exceptions)
    try {
#endif
        std::vector<u8> bytes;
        if (!readGltfFileBytes(path, bytes, std::numeric_limits<u32>::max(), outError)) return false;
        return importGlbBytes(bytes, pathToUtf8(path.stem()), scene, meshes, jobs, outResult, merge, outError);
#if defined(__cpp_exceptions)
    } catch (const std::bad_alloc&) { return gltfError(outError, "Insufficient memory for GLB file"); }
      catch (const std::length_error&) { return gltfError(outError, "Oversized glTF file allocation"); }
#endif
}

// =============================================================================
// GLB Exporter (Spec-compliant binary glTF 2.0 with PBR materials & UVs)
// =============================================================================

// Decode only embedded bytes. A linked file remains a URI and is never
// opened during export. Decode each source once, even for repeated channels.
static std::vector<u8> bakeGltfImage(const SceneStore& scene, const gltf_channels::Image& image,
                                     const GltfImageSource& reader) {
    using namespace gltf_channels;
    struct Source {
        u32 w = 0, h = 0, lanes = 0;
        std::vector<u8> pixels;
    };
    std::array<Source, 3> sources;
    u32 w = 0, h = 0;
    for (u32 i = 0; i < 3; ++i) {
        const u32 id = image.src[i];
        if (id == kInvalidU32) continue;
        u32 owner = 0;
        while (image.src[owner] != id) ++owner;
        auto& source = sources[owner];
        source.lanes |= 1u << i;
        if (owner != i) continue;
        const auto& asset = scene.textureAssets()[id];
        if (asset.encodedBytes.empty() || !reader.decode(asset, source.pixels, source.w, source.h) ||
            !source.w || !source.h || source.pixels.size() % 4 || u64(source.w) * source.h != source.pixels.size() / 4) return {};
        w = std::max(w, source.w);
        h = std::max(h, source.h);
    }
    const u64 pixels = u64(w) * h;
    const u64 bytesPerPixel = image.kind() >= Derive ? 32 : 8;
    if (!pixels || pixels > std::min<u64>(SIZE_MAX, ExpansionBudget::available()) / bytesPerPixel) return {};
    std::vector<u8> result;
    if (image.kind() == Direct || image.kind() == FlipGreen) result = std::move(sources[0].pixels);
    else if (image.kind() == Derive || image.kind() == DeriveFlipped) {
        const auto& asset = scene.textureAssets()[image.src[0]];
        if (!normal_map::generateDerivedNormalMapRgba8(sources[0].pixels, w, h, result, 3.f, asset.path)) return {};
        sources[0] = {};
    } else {
        result.assign(static_cast<size_t>(pixels) * 4, 255);
        for (auto& source : sources) if (!source.pixels.empty()) {
            if (source.w == w && source.h == h) {
                for (size_t i = 0; i < result.size(); i += 4)
                    gltf_channels::write(result.data() + i, source.pixels.data() + i, image.op, source.lanes);
            } else {
                // Match drawImage at texel centres for mixed-size sources.
                for (u32 y = 0; y < h; ++y) {
                    const auto v = std::max(0., (y + .5) * source.h / h - .5);
                    const u32 y0 = static_cast<u32>(v), y1 = std::min(y0 + 1, source.h - 1);
                    const auto* a = source.pixels.data() + size_t(y0) * source.w * 4;
                    const auto* b = source.pixels.data() + size_t(y1) * source.w * 4;
                    for (u32 x = 0; x < w; ++x) {
                        const auto u = std::max(0., (x + .5) * source.w / w - .5);
                        const u32 x0 = static_cast<u32>(u), x1 = std::min(x0 + 1, source.w - 1);
                        u8 rgba[4];
                        for (u32 c = 0; c < 4; ++c) {
                            const auto i = size_t(x0) * 4 + c, j = size_t(x1) * 4 + c;
                            const auto top = std::lerp(double(a[i]), double(a[j]), u - x0);
                            const auto bottom = std::lerp(double(b[i]), double(b[j]), u - x0);
                            rgba[c] = static_cast<u8>(std::lerp(top, bottom, v - y0) + .5);
                        }
                        gltf_channels::write(result.data() + (size_t(y) * w + x) * 4, rgba, image.op, source.lanes);
                    }
                }
            }
            source = {};
        }
    }
    if (image.kind() == FlipGreen || image.kind() == DeriveFlipped)
        for (size_t i = 1; i < result.size(); i += 4) result[i] = 255 - result[i];
    return encodeRgbaPng(w, h, result, true);
}

static bool exportSceneToGlbBytesImpl(const SceneStore& scene,
                           std::span<const CanonicalMesh> meshes,
                           std::vector<u8>& outBytes, const GltfImageSource& source, std::string* error) {
    std::vector<EvaluatedOccurrence> occs;
    if (!scene.collectEvaluatedOccurrences(occs, false)) return false;
    if (occs.empty()) return false;

    std::vector<u8> bin;
    struct BvDesc { u32 offset, length, target; };
    struct AccDesc {
        u32 bv, count, compType;
        std::string type;
        bool hasMinMax = false;
        Vec3f mn{}, mx{};
    };
    struct MaterialRow {
        u32 source;
        bool cubic = false;
        auto operator<=>(const MaterialRow&) const = default;
    };
    struct PrimDesc { u32 posAcc, normAcc, uvAcc, idxAcc; MaterialRow material; bool hasUv; };
    struct MeshOutDesc { std::vector<PrimDesc> prims; };
    struct NodeDesc { std::string name; u32 meshIdx; bool hasTranslation = false; Vec3d translation{}; };

    std::vector<BvDesc>      bvs;
    std::vector<AccDesc>     accs;
    std::vector<MeshOutDesc> outMeshes;
    std::vector<NodeDesc>    nodes;
    // Keep shelf order but export only materials referenced by visible primitives.
    // An imported material at slot zero need not be Frame's implicit Default.
    std::map<MaterialRow, u32> materials;
    const u32 fallback = scene.isDefaultMaterial(0) ? 0 : kInvalidU32;
    MaterialRecord neutral;
    neutral.name = "Default";
    auto materialAt = [&](u32 id) -> const MaterialRecord& {
        return id < scene.materials().size() ? scene.materials()[id] : neutral;
    };

    bool formatOverflow = false;
    auto appendBin = [&](const void* data, size_t len, u32 target) -> u32 {
        if (bin.size() > std::numeric_limits<u32>::max() - 3u || len > std::numeric_limits<u32>::max() - ((bin.size() + 3u) & ~size_t(3))) {
            formatOverflow = true; return kInvalidU32;
        }
        while (bin.size() & 3u) bin.push_back(0u);
        const u32 off = static_cast<u32>(bin.size());
        bin.resize(off + len);
        if (len > 0) std::memcpy(bin.data() + off, data, len);
        const u32 bvIdx = static_cast<u32>(bvs.size());
        bvs.push_back({off, static_cast<u32>(len), target});
        return bvIdx;
    };

    for (size_t oi = 0; oi < occs.size(); ++oi) {
        const auto& occ = occs[oi];
        if (occ.meshIndex >= meshes.size()) continue;
        const CanonicalMesh& m = meshes[occ.meshIndex];
        const size_t vc = m.positions.size();
        const size_t tc = m.indices.size() / 3;
        if (vc == 0 || tc == 0) continue;
        if (vc >= kInvalidU32 || m.indices.size() >= kInvalidU32 || m.indices.size() % 3) return false;
        for (u32 index : m.indices) if (index >= vc) return false;

        const bool flipWinding = (occ.world.determinant3x3() < 0.0);
        const Mat4d invT = Mat4d::inverseAffine(occ.world);
        const Vec3d occTrans = occ.world.translationVec();
        const Vec3d occTransMm = occTrans * 1000.0;
        if (!std::isfinite(occTrans.x) || !std::isfinite(occTrans.y) || !std::isfinite(occTrans.z) ||
            !std::isfinite(static_cast<f32>(occTrans.x)) || !std::isfinite(static_cast<f32>(occTrans.y)) ||
            !std::isfinite(static_cast<f32>(occTrans.z)) ||
            !std::isfinite(occTransMm.x) || !std::isfinite(occTransMm.y) || !std::isfinite(occTransMm.z) ||
            !std::isfinite(static_cast<f32>(occTransMm.x)) || !std::isfinite(static_cast<f32>(occTransMm.y)) ||
            !std::isfinite(static_cast<f32>(occTransMm.z))) {
            return false;
        }
        const bool separateTrans = m.hasLocalOrigin() ||
            std::max({std::abs(occTrans.x), std::abs(occTrans.y), std::abs(occTrans.z)}) > 10.0;
        Mat4d posFrame = occ.world;
        if (separateTrans) {
            posFrame.m[12] = 0.0;
            posFrame.m[13] = 0.0;
            posFrame.m[14] = 0.0;
        }

        std::vector<Vec3f> wPos(vc);
        std::vector<Vec3f> wNorm(vc);
        Aabb3f box{};
        for (size_t v = 0; v < vc; ++v) {
            const Vec3d wp = posFrame.transformPoint({m.positions[v].x, m.positions[v].y, m.positions[v].z});
            const Vec3d wpMm = wp * 1000.0;
            if (!std::isfinite(wp.x) || !std::isfinite(wp.y) || !std::isfinite(wp.z) ||
                !std::isfinite(static_cast<f32>(wp.x)) || !std::isfinite(static_cast<f32>(wp.y)) ||
                !std::isfinite(static_cast<f32>(wp.z)) ||
                !std::isfinite(wpMm.x) || !std::isfinite(wpMm.y) || !std::isfinite(wpMm.z) ||
                !std::isfinite(static_cast<f32>(wpMm.x)) || !std::isfinite(static_cast<f32>(wpMm.y)) ||
                !std::isfinite(static_cast<f32>(wpMm.z))) {
                return false;
            }
            wPos[v] = wp.toFloat();
            box.expand(wPos[v]);
            const Vec3f ln = (v < m.normals.size()) ? m.normals[v] : Vec3f{0, 1, 0};
            Vec3d wn{
                invT.m[0] * ln.x + invT.m[1] * ln.y + invT.m[2]  * ln.z,
                invT.m[4] * ln.x + invT.m[5] * ln.y + invT.m[6]  * ln.z,
                invT.m[8] * ln.x + invT.m[9] * ln.y + invT.m[10] * ln.z
            };
            if (flipWinding) wn = -wn;
            wNorm[v] = normalize(wn).toFloat();
        }

        const bool hasFaceMasks = !occ.overrideMeshMaterialMasks && m.triMaterialIds.size() == tc && !m.materialPalette.empty();
        const u32 baseMatIdx = occ.materialId < scene.materials().size() ? occ.materialId : fallback;
        auto matHasTextures = [&](u32 mid) -> bool {
            const auto& mat = materialAt(mid);
            for (u32 s = 0; s < kMapSlotCount; ++s) {
                if (mat.mapAssets[s] != kInvalidU32 || mat.mapGuids[s].isValid()) return true;
            }
            return false;
        };
        bool needsCubicUv = (!m.hasAuthoredUv || m.uvs.size() != vc) &&
                            (m.hasCustomUvProjection || matHasTextures(baseMatIdx));
        if (hasFaceMasks && !needsCubicUv && (!m.hasAuthoredUv || m.uvs.size() != vc)) {
            for (u32 gMid : m.materialPalette) {
                if (matHasTextures(gMid)) { needsCubicUv = true; break; }
            }
        }

        u32 posAcc = 0, nrmAcc = 0, uvAcc = 0;
        bool hasUv = (m.hasAuthoredUv && m.uvs.size() == vc);
        bool flatCorners = false;
        if (needsCubicUv && tc * 3 < kInvalidU32) {
            // Bake exact GPU cubic projection UVs into split corners so box seams stay crisp!
            const Mat4d proj = m.hasCustomUvProjection
                                   ? m.uvProjectionMatrix
                                   : SceneStore::initialCubicProjectionForWorld(occ.world);
            const Mat4d invProj = Mat4d::inverseAffine(proj);
            const Vec3d colLen = proj.columnLengths();
            const f64 maxCol = std::max({colLen.x, colLen.y, colLen.z, 1e-12});
            const f64 invMaxCol = 1.0 / maxCol;
            auto xformProjNorm = [&](Vec3d n) -> Vec3d {
                return {
                    (proj.m[0] * n.x + proj.m[1] * n.y + proj.m[2]  * n.z) * invMaxCol,
                    (proj.m[4] * n.x + proj.m[5] * n.y + proj.m[6]  * n.z) * invMaxCol,
                    (proj.m[8] * n.x + proj.m[9] * n.y + proj.m[10] * n.z) * invMaxCol
                };
            };
            const size_t cc = tc * 3;
            std::vector<Vec3f> cPos(cc);
            std::vector<Vec3f> cNorm(cc);
            std::vector<Vec2f> cUv(cc);
            for (size_t t = 0; t < tc; ++t) {
                const u32 i0 = m.indices[t * 3 + 0];
                const u32 i1 = m.indices[t * 3 + (flipWinding ? 2 : 1)];
                const u32 i2 = m.indices[t * 3 + (flipWinding ? 1 : 2)];
                const Vec3d lp0{m.positions[i0].x, m.positions[i0].y, m.positions[i0].z};
                const Vec3d lp1{m.positions[i1].x, m.positions[i1].y, m.positions[i1].z};
                const Vec3d lp2{m.positions[i2].x, m.positions[i2].y, m.positions[i2].z};
                Vec3d fn = cross(lp1 - lp0, lp2 - lp0);
                if (flipWinding) fn = -fn;
                const Vec3d pn = xformProjNorm(fn);
                const f64 ax = std::abs(pn.x), ay = std::abs(pn.y), az = std::abs(pn.z);
                const u32 axis = (ax >= ay && ax >= az) ? 0u : ((ay >= ax && ay >= az) ? 1u : 2u);
                const u32 idx3[3] = {i0, i1, i2};
                const Vec3d lp3[3] = {lp0, lp1, lp2};
                for (int c = 0; c < 3; ++c) {
                    const size_t outV = t * 3 + static_cast<size_t>(c);
                    cPos[outV]  = wPos[idx3[c]];
                    cNorm[outV] = wNorm[idx3[c]];
                    const Vec3d pp = invProj.transformPoint(lp3[c]);
                    if (axis == 0u)      cUv[outV] = {static_cast<f32>((pn.x < 0.0 ? pp.z : -pp.z) + 0.5), static_cast<f32>(-pp.y + 0.5)};
                    else if (axis == 1u) cUv[outV] = {static_cast<f32>(pp.x + 0.5), static_cast<f32>((pn.y < 0.0 ? -pp.z : pp.z) + 0.5)};
                    else                 cUv[outV] = {static_cast<f32>((pn.z < 0.0 ? -pp.x : pp.x) + 0.5), static_cast<f32>(-pp.y + 0.5)};
                }
            }
            const u32 posBv = appendBin(cPos.data(),  cPos.size() * 12, 34962u);
            const u32 nrmBv = appendBin(cNorm.data(), cNorm.size() * 12, 34962u);
            const u32 uvBv  = appendBin(cUv.data(),   cUv.size() * 8, 34962u);
            posAcc = static_cast<u32>(accs.size());
            accs.push_back({posBv, static_cast<u32>(cc), 5126u, "VEC3", true, box.min, box.max});
            nrmAcc = static_cast<u32>(accs.size());
            accs.push_back({nrmBv, static_cast<u32>(cc), 5126u, "VEC3", false, {}, {}});
            uvAcc  = static_cast<u32>(accs.size());
            accs.push_back({uvBv,  static_cast<u32>(cc), 5126u, "VEC2", false, {}, {}});
            hasUv = true;
            flatCorners = true;
        } else {
            const u32 posBv = appendBin(wPos.data(),  wPos.size() * 12, 34962u);
            const u32 nrmBv = appendBin(wNorm.data(), wNorm.size() * 12, 34962u);
            posAcc = static_cast<u32>(accs.size());
            accs.push_back({posBv, static_cast<u32>(vc), 5126u, "VEC3", true, box.min, box.max});
            nrmAcc = static_cast<u32>(accs.size());
            accs.push_back({nrmBv, static_cast<u32>(vc), 5126u, "VEC3", false, {}, {}});
            if (hasUv) {
                const u32 uvBv = appendBin(m.uvs.data(), m.uvs.size() * 8, 34962u);
                uvAcc = static_cast<u32>(accs.size());
                accs.push_back({uvBv, static_cast<u32>(vc), 5126u, "VEC2", false, {}, {}});
            }
        }

        MeshOutDesc meshOut{};
        if (!hasFaceMasks) {
            std::vector<u32> idx(tc * 3);
            for (size_t t = 0; t < tc; ++t) {
                if (flatCorners) {
                    idx[t * 3 + 0] = static_cast<u32>(t * 3 + 0);
                    idx[t * 3 + 1] = static_cast<u32>(t * 3 + 1);
                    idx[t * 3 + 2] = static_cast<u32>(t * 3 + 2);
                } else {
                    idx[t * 3 + 0] = m.indices[t * 3 + 0];
                    idx[t * 3 + 1] = m.indices[t * 3 + (flipWinding ? 2 : 1)];
                    idx[t * 3 + 2] = m.indices[t * 3 + (flipWinding ? 1 : 2)];
                }
            }
            const u32 idxBv  = appendBin(idx.data(), idx.size() * 4, 34963u);
            const u32 idxAcc = static_cast<u32>(accs.size());
            accs.push_back({idxBv, static_cast<u32>(idx.size()), 5125u, "SCALAR", false, {}, {}});
            meshOut.prims.push_back({posAcc, nrmAcc, uvAcc, idxAcc, {baseMatIdx}, hasUv});
        } else {
            // Preserve per-face material masks as distinct glTF primitives (BUG-P025).
            std::vector<u32> matOrder;
            std::unordered_map<u32, std::vector<u32>> buckets;
            for (size_t t = 0; t < tc; ++t) {
                const u32 slot = m.triMaterialIds[t];
                u32 triMat = baseMatIdx;
                if (slot > 0u && static_cast<size_t>(slot - 1u) < m.materialPalette.size()) {
                    const u32 gMat = m.materialPalette[slot - 1u];
                    triMat = gMat < scene.materials().size() ? gMat : fallback;
                }
                auto [it, inserted] = buckets.try_emplace(triMat);
                if (inserted) matOrder.push_back(triMat);
                if (flatCorners) {
                    it->second.push_back(static_cast<u32>(t * 3 + 0));
                    it->second.push_back(static_cast<u32>(t * 3 + 1));
                    it->second.push_back(static_cast<u32>(t * 3 + 2));
                } else {
                    it->second.push_back(m.indices[t * 3 + 0]);
                    it->second.push_back(m.indices[t * 3 + (flipWinding ? 2 : 1)]);
                    it->second.push_back(m.indices[t * 3 + (flipWinding ? 1 : 2)]);
                }
            }
            for (u32 matIdx : matOrder) {
                const auto& bucket = buckets[matIdx];
                if (bucket.empty()) continue;
                const u32 idxBv  = appendBin(bucket.data(), bucket.size() * 4, 34963u);
                const u32 idxAcc = static_cast<u32>(accs.size());
                accs.push_back({idxBv, static_cast<u32>(bucket.size()), 5125u, "SCALAR", false, {}, {}});
                meshOut.prims.push_back({posAcc, nrmAcc, uvAcc, idxAcc, {matIdx}, hasUv});
            }
        }
        if (meshOut.prims.empty()) continue;
        // A shared material can be applied both through authored UVs and box
        // projection. Only a tangent-space normal requires two export records.
        for (auto& prim : meshOut.prims) {
            auto& row = prim.material;
            const auto& material = materialAt(row.source);
            row.cubic = flatCorners && (material.bump > 0 || material.mapAssets[kMapNormal] != kInvalidU32 ||
                                        material.mapGuids[kMapNormal].isValid());
            materials.try_emplace(row);
        }
        const u32 meshOutIdx = static_cast<u32>(outMeshes.size());
        outMeshes.push_back(std::move(meshOut));
        nodes.push_back({m.name.empty() ? ("Mesh_" + std::to_string(oi)) : m.name, meshOutIdx, separateTrans, occTrans});
    }

    if (outMeshes.empty() || formatOverflow) return false;
    struct ImageOut { u32 view = 0; std::string name, mime, uri; };
    std::vector<ImageOut> images;
    using gltf_channels::Image;
    const auto& assets = scene.textureAssets();
    std::map<Image, u32> textureIndices;
    auto mapsFor = [&](const MaterialRow& row) {
        auto material = materialAt(row.source);
        for (u32 slot = 0; slot < kMapSlotCount; ++slot) {
            if (material.mapAssets[slot] >= assets.size())
                material.mapAssets[slot] = material.mapGuids[slot].isValid()
                    ? scene.findTextureAssetByGuid(material.mapGuids[slot]) : kInvalidU32;
        }
        const auto base = material.mapAssets[kMapColor];
        const bool alpha = material.alphaMode == 0 && base < assets.size() && source.hasAlpha && source.hasAlpha(assets[base].uid);
        auto maps = gltf_channels::plan(material, row.cubic, alpha);
        if (maps.normal.kind() >= gltf_channels::Derive && assets[base].encodedBytes.empty())
            maps.normal = {};
        if (maps.normal.kind() == gltf_channels::FlipGreen && assets[maps.normal.src[0]].encodedBytes.empty())
            maps.normal.op = gltf_channels::Direct;
        return std::pair{maps, Image{0, {material.mapAssets[kMapEmission], kInvalidU32, kInvalidU32}}};
    };
    u32 materialCount = 0;
    for (auto& [row, index] : materials) {
        index = materialCount++;
        const auto [maps, emission] = mapsFor(row);
        for (const auto& image : {maps.color, maps.metalRough, maps.normal, maps.occlusion, emission})
            if (image.op || image.src[0] != kInvalidU32) textureIndices.try_emplace(image, kInvalidU32);
    }
    bool webp = false;
    for (auto& [recipe, id] : textureIndices) {
        const auto input = std::ranges::find_if(recipe.src, [&](u32 token) { return token < assets.size(); });
        if (input == recipe.src.end()) return false;
        const auto& asset = assets[*input];
        id = static_cast<u32>(images.size());
        std::span<const u8> data = asset.encodedBytes;
        if (data.empty() && !recipe.op) {
            if (asset.path.empty()) return false;
            images.push_back({0, asset.path, {}, asset.path});
            continue;
        }
        std::string mime = imageMime(data);
        std::vector<u8> baked;
        if (recipe.op || mime == "image/bmp") {
            if (!source.decode) return gltfError(error, "GLB texture channels require an image decoder");
            baked = bakeGltfImage(scene, recipe, source);
            if (baked.empty()) return gltfError(error, "Cannot bake GLB channels from the embedded texture data");
            data = baked;
            mime = "image/png";
        }
        if (mime.empty()) return false;
        webp |= mime == "image/webp";
        images.push_back({appendBin(data.data(), data.size(), 0), asset.path, mime, {}});
    }
    auto textureIndex = [&](const Image& image) {
        const auto it = textureIndices.find(image);
        return it == textureIndices.end() ? kInvalidU32 : it->second;
    };
    if (formatOverflow || bin.size() > std::numeric_limits<u32>::max() - 3u) return false;
    while (bin.size() & 3u) bin.push_back(0u);

    std::ostringstream js;
    js.imbue(std::locale::classic());
    js << std::setprecision(std::numeric_limits<f64>::max_digits10);
    js << "{\"asset\":{\"version\":\"2.0\",\"generator\":\"Frame Native\"},";
    js << "\"scene\":0,\"scenes\":[{\"nodes\":[";
    for (size_t i = 0; i < nodes.size(); ++i) js << (i ? "," : "") << i;
    js << "]}],";

    js << "\"nodes\":[";
    for (size_t i = 0; i < nodes.size(); ++i) {
        js << (i ? "," : "") << "{\"name\":\"" << jsonEscape(nodes[i].name) << "\",\"mesh\":" << nodes[i].meshIdx;
        if (nodes[i].hasTranslation) {
            js << ",\"translation\":[" << nodes[i].translation.x << "," << nodes[i].translation.y << "," << nodes[i].translation.z << "]";
        }
        js << "}";
    }
    js << "],";

    if (!images.empty()) {
        js << "\"images\":[";
        for (size_t i = 0; i < images.size(); ++i) {
            js << (i ? "," : "") << "{";
            if (images[i].uri.empty()) js << "\"bufferView\":" << images[i].view << ",\"mimeType\":\"" << images[i].mime << "\"";
            else js << "\"uri\":\"" << jsonEscape(images[i].uri) << "\"";
            js << ",\"name\":\"" << jsonEscape(images[i].name) << "\"}";
        }
        js << "],\"textures\":[";
        for (size_t i = 0; i < images.size(); ++i) {
            if (i) js << ",";
            if (images[i].mime == "image/webp") js << "{\"extensions\":{\"EXT_texture_webp\":{\"source\":" << i << "}}}";
            else js << "{\"source\":" << i << "}";
        }
        js << "],";
    }
    if (!materials.empty()) {
        bool usesIor = false;
        js << "\"materials\":[";
        for (const auto& [row, i] : materials) {
            const auto& m = materialAt(row.source);
            const auto [maps, emissive] = mapsFor(row);
            const Vec3f lin = MaterialRecord::hslToLinear(m.h, m.s, m.l);
            const f64 alpha = std::clamp(1.0 - m.opac * 0.01, 0.0, 1.0);
            js << (i ? "," : "") << "{\"name\":\"" << jsonEscape(m.name) << "\",\"pbrMetallicRoughness\":{"
               << "\"baseColorFactor\":[" << lin.x << "," << lin.y << "," << lin.z << "," << alpha << "],"
               << "\"metallicFactor\":" << std::clamp(m.metal * 0.01, 0.0, 1.0) << ","
               << "\"roughnessFactor\":" << std::clamp(m.rough * 0.01, 0.0, 1.0);
            const u32 color = textureIndex(maps.color), mr = textureIndex(maps.metalRough);
            if (color != kInvalidU32) js << ",\"baseColorTexture\":{\"index\":" << color << "}";
            if (mr != kInvalidU32) js << ",\"metallicRoughnessTexture\":{\"index\":" << mr << "}";
            js << "}";
            const u32 normal = textureIndex(maps.normal), ao = textureIndex(maps.occlusion), emission = textureIndex(emissive);
            if (normal != kInvalidU32) js << ",\"normalTexture\":{\"index\":" << normal << ",\"scale\":" << m.bump * .01 << "}";
            if (ao != kInvalidU32) js << ",\"occlusionTexture\":{\"index\":" << ao << ",\"strength\":" << std::clamp(m.aoStrength * .01, 0.0, 1.0) << "}";
            if (emission != kInvalidU32) js << ",\"emissiveTexture\":{\"index\":" << emission << "}";
            if (m.emm > 0 || emission != kInvalidU32) {
                const f64 ef = (m.emm > 0) ? (m.emm * 0.01) : 1.0;
                js << ",\"emissiveFactor\":[" << ef << "," << ef << "," << ef << "]";
            }
            const u32 alphaMode = maps.alphaMode;
            js << ",\"doubleSided\":true,\"alphaMode\":\"" << (alphaMode == 2 ? "MASK" : (alphaMode == 3 ? "BLEND" : "OPAQUE")) << "\"";
            if (alphaMode == 2) js << ",\"alphaCutoff\":" << std::clamp(m.alphaCutoff * .01, 0.0, 1.0);
            if (m.ior != 1.5) {
                usesIor = true;
                js << ",\"extensions\":{\"KHR_materials_ior\":{\"ior\":" << m.ior << "}}";
            }
            js << "}";
        }
        js << "],";
        if (usesIor || webp) {
            js << "\"extensionsUsed\":[";
            if (usesIor) js << "\"KHR_materials_ior\"";
            if (webp) js << (usesIor ? "," : "") << "\"EXT_texture_webp\"";
            js << "],";
            if (webp) js << "\"extensionsRequired\":[\"EXT_texture_webp\"],";
        }
    }

    js << "\"meshes\":[";
    for (size_t i = 0; i < outMeshes.size(); ++i) {
        js << (i ? "," : "") << "{\"primitives\":[";
        for (size_t pi = 0; pi < outMeshes[i].prims.size(); ++pi) {
            const auto& p = outMeshes[i].prims[pi];
            js << (pi ? "," : "") << "{\"attributes\":{\"POSITION\":" << p.posAcc
               << ",\"NORMAL\":" << p.normAcc;
            if (p.hasUv) js << ",\"TEXCOORD_0\":" << p.uvAcc;
            js << "},\"indices\":" << p.idxAcc;
            js << ",\"material\":" << materials.at(p.material);
            js << "}";
        }
        js << "]}";
    }
    js << "],";

    js << "\"accessors\":[";
    for (size_t i = 0; i < accs.size(); ++i) {
        const auto& a = accs[i];
        js << (i ? "," : "") << "{\"bufferView\":" << a.bv << ",\"componentType\":" << a.compType
           << ",\"count\":" << a.count << ",\"type\":\"" << a.type << "\"";
        if (a.hasMinMax) {
            js << ",\"min\":[" << a.mn.x << "," << a.mn.y << "," << a.mn.z << "]"
               << ",\"max\":[" << a.mx.x << "," << a.mx.y << "," << a.mx.z << "]";
        }
        js << "}";
    }
    js << "],";

    js << "\"bufferViews\":[";
    for (size_t i = 0; i < bvs.size(); ++i) {
        js << (i ? "," : "") << "{\"buffer\":0,\"byteOffset\":" << bvs[i].offset
           << ",\"byteLength\":" << bvs[i].length;
        if (bvs[i].target) js << ",\"target\":" << bvs[i].target;
        js << "}";
    }
    js << "],";

    js << "\"buffers\":[{\"byteLength\":" << bin.size() << "}]}";

    std::string jsonStr = std::move(js).str();
    while (jsonStr.size() & 3u) jsonStr.push_back(' ');

    if (bin.size() > std::numeric_limits<u32>::max() - 28u ||
        jsonStr.size() > std::numeric_limits<u32>::max() - 28u - bin.size()) return false;
    const u32 jsonLen  = static_cast<u32>(jsonStr.size());
    const u32 binLen   = static_cast<u32>(bin.size());
    const u32 totalLen = 12u + 8u + jsonLen + 8u + binLen;

    outBytes = std::move(bin);
    outBytes.resize(totalLen);
    if (binLen) std::memmove(outBytes.data() + 28 + jsonLen, outBytes.data(), binLen);
    auto writeU32 = [&](size_t off, u32 v) { std::memcpy(outBytes.data() + off, &v, 4); };
    writeU32(0, 0x46546C67u); // "glTF"
    writeU32(4, 2u);
    writeU32(8, totalLen);

    writeU32(12, jsonLen);
    writeU32(16, 0x4E4F534Au); // "JSON"
    std::memcpy(outBytes.data() + 20, jsonStr.data(), jsonLen);

    const size_t binOff = 20u + jsonLen;
    writeU32(binOff + 0, binLen);
    writeU32(binOff + 4, 0x004E4942u); // "BIN\0"
    return true;
}

bool exportSceneToGlbBytes(const SceneStore& scene, std::span<const CanonicalMesh> meshes, std::vector<u8>& outBytes,
                           const GltfImageSource& source, std::string* error) {
#if defined(__cpp_exceptions)
    try {
#endif
        std::vector<u8> output;
        if (!exportSceneToGlbBytesImpl(scene, meshes, output, source, error)) return false;
        outBytes = std::move(output);
        return true;
#if defined(__cpp_exceptions)
    } catch (const std::bad_alloc&) { return false; }
      catch (const std::length_error&) { return false; }
#endif
}

bool saveGlbFile(const std::filesystem::path& path,
                 const SceneStore& scene,
                 std::span<const CanonicalMesh> meshes,
                 std::string* outError, const GltfImageSource& source) {
    std::vector<u8> bytes;
    if (!exportSceneToGlbBytes(scene, meshes, bytes, source, outError)) {
        if (outError && outError->empty()) *outError = "No visible geometry to export as GLB";
        return false;
    }
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f.is_open()) {
        if (outError) *outError = "Failed to create GLB file: " + pathToUtf8(path);
        return false;
    }
    f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return f.good();
}

} // namespace frame::io

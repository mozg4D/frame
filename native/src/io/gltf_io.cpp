#include "io/gltf_io.hpp"
#include "core/text_encoding.hpp"
#include <charconv>
#include "core/expansion_budget.hpp"
#include "editor/morph_edit.hpp"
#include "geometry/normal_map_kernel.hpp"
#include "io/gltf_channels.hpp"
#include "io/gzip_codec.hpp"
#include "io/extra_io.hpp"
#include "io/web_io.hpp"
#include "io/uri.hpp"
#include "core/utf8_path.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#ifndef __EMSCRIPTEN__
#include "io/file_bytes.hpp"
#endif
#include <limits>
#include <map>
#include <new>
#include <optional>
#include <stdexcept>
#include <tuple>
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

std::string imageMime(std::span<const u8> data) {
    if (data.size() >= 8 && data[0] == 137 && std::memcmp(data.data() + 1, "PNG\r\n\x1a\n", 7) == 0) return "image/png";
    if (data.size() >= 3 && data[0] == 0xff && data[1] == 0xd8 && data[2] == 0xff) return "image/jpeg";
    if (data.size() >= 12 && std::memcmp(data.data(), "RIFF", 4) == 0 && std::memcmp(data.data() + 8, "WEBP", 4) == 0) return "image/webp";
    if (data.size() >= 2 && data[0] == 'B' && data[1] == 'M') return "image/bmp";
    return {};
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
    std::vector<std::string_view> existingNames;
    existingNames.reserve(tag.poses.size());
    for (const auto& pose : tag.poses) existingNames.push_back(pose.name);
    editor::morph_edit::SkeletonTrackPlan skPlan{};
    std::string planErr;
    const auto planSt = editor::morph_edit::planSkeletonImportTracks(
        static_cast<u32>(baked.poses.size()),
        baked.frames,
        prefix,
        existingNames,
        false,
        !baked.frames.empty(),
        scene.animation().timeline().endFrame,
        skPlan,
        &planErr);
    if (planSt != editor::morph_edit::Status::Ok) {
        return gltfError(error, planErr.empty() ? "Invalid skeleton pose plan" : planErr);
    }

    std::vector<std::vector<std::pair<f64, f64>>> keysByPose(baked.poses.size());
    for (const auto& tk : skPlan.tentKeys) {
        if (tk.poseIndex < keysByPose.size()) keysByPose[tk.poseIndex].emplace_back(tk.frame, tk.valuePct);
    }
    std::vector<AnimationTrack> added;
    added.reserve(baked.frames.size());
    tag.poses.reserve(req.firstPose + baked.poses.size());
    for (size_t i = 0; i < baked.poses.size(); ++i) {
        auto& pose = tag.poses.emplace_back();
        pose.id = scene.allocateFreshGuid().toHex();
        pose.name = skPlan.poseNames[i];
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
        track.keys.reserve(keysByPose[i].size());
        for (const auto& [kf, kv] : keysByPose[i]) {
            auto& k = track.keys.emplace_back();
            k.frame = kf; k.value = kv;
            k.interp = InterpMode::Linear; k.autoTangent = false;
        }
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
    scene.animation().timeline().endFrame = skPlan.nextTimelineTotal;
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
                             const ImportFiles* folder,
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
#ifndef __EMSCRIPTEN__
            std::unordered_map<std::string, std::optional<std::vector<u8>>> files;
            if (folder) opts.externalResource = [&](std::string_view uri, std::span<const u8>& view) {
                auto [it, fresh] = files.try_emplace(std::string(uri));
                auto& data = it->second;
                if (fresh) {
                    std::string relative;
                    std::filesystem::path path;
                    if (decodeUriComponent(uri, relative) && resolveSafeRelativePath(folder->directory, relative, path) &&
                        !readFileBytes(path, data.emplace(), nullptr, folder)) data.reset();
                }
                if (!data) return false;
                view = *data;
                return true;
            };
#else
            if (folder) return gltfError(outError, "External glTF file URIs require host loader in WASM");
#endif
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
                    JobSystem& jobs, MeshImportResult& outResult, bool merge, std::string* outError,
                    const ImportFiles* files) {
    return importGltfStaged(bytes, files, fallbackName, scene, meshes, jobs, outResult, merge, outError);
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

u32 GlbWriter::view(u64 length, u32 target) {
    const u64 end = (binBytes + length + 3) & ~u64{3};
    if (!length || end > kInvalidU32 - 28u) return kInvalidU32;
    views.push_back({binBytes, static_cast<u32>(length), target});
    binBytes = static_cast<u32>(end);
    return static_cast<u32>(views.size() - 1);
}

bool GlbWriter::attributes(Streams& ids, u32 count, bool uv) {
    const auto add = [&](u32 stride, const char* type) {
        const auto id = view(u64(count) * stride, 34962u);
        if (id == kInvalidU32) return id;
        accessors.push_back({id, count, 5126u, type, {}});
        return static_cast<u32>(accessors.size() - 1);
    };
    ids.position = add(12, "VEC3");
    ids.normal = add(12, "VEC3");
    if (uv) ids.uv = add(8, "VEC2");
    return ids.position != kInvalidU32 && ids.normal != kInvalidU32 && (!uv || ids.uv != kInvalidU32);
}

u32 GlbWriter::indices(u32 count) {
    const auto id = view(u64(count) * 4, 34963u);
    if (id == kInvalidU32) return id;
    accessors.push_back({id, count, 5125u, "SCALAR", {}});
    return static_cast<u32>(accessors.size() - 1);
}

bool GlbWriter::vertices(const Streams& ids, std::span<const Vec3f> positions, std::span<const Vec3f> normals,
                         std::span<const u32> packed, std::span<const u32> corners, Vec3f* posOut, Vec3f* normalOut,
                         Vec2f* projected, u32* expanded, const gltf_channels::Projection* projection, u32 count) {
    auto& attr = accessors[ids.position];
    const u32 start = attr.filled;
    if (count > attr.count - start || (!corners.empty() && corners.size() != count)) return false;
    const bool aliases = !packed.empty();
    if (!aliases && positions.size() != attr.count) return false;
    for (u32 i = 0; i < count; ++i) {
        const auto key = corners.empty() ? start + i : corners[i];
        Vec3f p, n;
        if (aliases) {
            // WebGPU shading vertices point into the canonical millimetre buffer.
            // Only explicit per-corner UVs expand aliases to independent vertices.
            if (key >= packed.size() / 2 || packed[key * 2] >= positions.size()) return false;
            p = positions[packed[key * 2]];
            const auto d = unpackOctVector<Vec3d>(packed[key * 2 + 1]);
            n = {f32(d.x), f32(d.y), f32(d.z)};
        } else {
            p = positions[key];
            n = key < normals.size() ? normalize(normals[key]) : Vec3f{0, 1, 0};
        }
        if (projection && !projection->uv(p, n, projected[i])) return false;
        if (aliases) p = {f32(p.x / 1000.), f32(p.y / 1000.), f32(p.z / 1000.)};
        if (!finiteFloat(p.x * 1000.) || !finiteFloat(p.y * 1000.) || !finiteFloat(p.z * 1000.) ||
            !std::isfinite(n.x) || !std::isfinite(n.y) || !std::isfinite(n.z)) return false;
        attr.bounds.expand(p);
        posOut[i] = p;
        normalOut[i] = n;
        if (expanded) expanded[i] = start + i;
    }
    attr.filled += count;
    return true;
}

bool GlbWriter::node(std::string name, Mat4d matrix, u32 parent, bool millimetres) {
    if (!std::ranges::all_of(matrix.m, finiteFloat)) return false;
    if (millimetres) for (int i = 12; i < 15; ++i) matrix.m[i] /= 1000.;
    const auto id = static_cast<u32>(nodes.size());
    if (parent == kInvalidU32) roots.push_back(id);
    else if (parent >= id) return false;
    else nodes[parent].children.push_back(id);
    nodes.push_back({std::move(name), matrix, kInvalidU32, {}});
    return true;
}

u32 GlbWriter::material(const MaterialRecord& m, const gltf_channels::Plan& plan, u32 emission) {
    auto texture = [&](const gltf_channels::Image& recipe) {
        if (recipe.op == 0 && recipe.src[0] == kInvalidU32) return kInvalidU32;
        const auto [it, added] = textureIndices.try_emplace(recipe, static_cast<u32>(textures.size()));
        if (added) textures.push_back({recipe, {}, {}});
        return it->second;
    };
    materials.push_back({m, texture(plan.color), texture({0, {emission, kInvalidU32, kInvalidU32}}),
                         texture(plan.metalRough), texture(plan.normal), texture(plan.occlusion), plan.alphaMode});
    return static_cast<u32>(materials.size() - 1);
}

bool GlbWriter::image(u32 index, std::span<const u8> prefix, u32 length, std::string name) {
    if (index >= textures.size()) return false;
    auto& texture = textures[index];
    if (texture.view != kInvalidU32 || !texture.name.empty()) return false;
    if (!length) {
        if (name.empty()) return false;
    } else {
        auto mime = imageMime(prefix);
        if (mime.empty() || mime == "image/bmp") return false;
        texture.view = view(length, 0);
        if (texture.view == kInvalidU32) return false;
        texture.mime = std::move(mime);
    }
    texture.name = std::move(name);
    return true;
}

namespace {
// Keep API and on-disk JSON at the glTF boundary, with locale-independent
// shortest round-trip numbers for the typed fields.
struct GlbJson {
    std::string text;
    bool valid = true;
    GlbJson& operator<<(std::string_view value) { text.append(value); return *this; }
    template<class Number> requires std::is_arithmetic_v<Number>
    GlbJson& operator<<(Number value) {
        if constexpr (std::is_floating_point_v<Number>) {
            if (!std::isfinite(value)) { valid = false; return *this; }
        }
        char buffer[32];
        const auto [end, error] = std::to_chars(buffer, buffer + sizeof(buffer), value);
        if (error == std::errc{}) text.append(buffer, end);
        else valid = false;
        return *this;
    }
    GlbJson& quoted(std::string_view value) { unicode::appendJsonEscaped(text, value); return *this; }
};
}

bool GlbWriter::finish(std::vector<u8>& header) const {
    if (meshes.empty() || !binBytes) return false;
    GlbJson js;
    js << "{\"asset\":{\"version\":\"2.0\",\"generator\":\"Frame\"},\"scene\":0,\"scenes\":[{\"nodes\":[";
    auto ids = [&](const std::vector<u32>& values) {
        for (size_t i = 0; i < values.size(); ++i) js << (i ? "," : "") << values[i];
    };
    ids(roots);
    js << "]}],\"nodes\":[";
    for (size_t i = 0; i < nodes.size(); ++i) {
        const auto& node = nodes[i];
        js << (i ? "," : "") << "{\"name\":";
        js.quoted(node.name) << ",\"matrix\":[";
        for (int k = 0; k < 16; ++k) js << (k ? "," : "") << node.matrix.m[k];
        js << "]";
        if (!node.children.empty()) { js << ",\"children\":["; ids(node.children); js << "]"; }
        if (node.mesh != kInvalidU32) js << ",\"mesh\":" << node.mesh;
        js << "}";
    }
    js << "],";
    bool webp = false, ior = false;
    if (!textures.empty()) {
        js << "\"images\":[";
        for (size_t i = 0; i < textures.size(); ++i) {
            const auto& t = textures[i];
            js << (i ? ",{" : "{");
            if (t.view == kInvalidU32) {
                if (t.name.empty()) return false;
                js << "\"uri\":";
                js.quoted(t.name);
            } else js << "\"bufferView\":" << t.view << ",\"mimeType\":\"" << t.mime << "\"";
            if (t.view != kInvalidU32 && !t.name.empty()) { js << ",\"name\":"; js.quoted(t.name); }
            js << "}";
        }
        js << "],\"textures\":[";
        for (size_t i = 0; i < textures.size(); ++i) {
            if (i) js << ",";
            if (textures[i].mime == "image/webp") {
                js << "{\"extensions\":{\"EXT_texture_webp\":{\"source\":" << i << "}}}";
                webp = true;
            } else js << "{\"source\":" << i << "}";
        }
        js << "],";
    }
    js << "\"materials\":[";
    for (size_t i = 0; i < materials.size(); ++i) {
        const auto& record = materials[i];
        const auto& m = record.fields;
        const auto color = MaterialRecord::hslLinearChannels(m.h, m.s, m.l);
        const auto pct = [](f64 x) { return std::clamp(x / 100, 0., 1.); };
        js << (i ? "," : "") << "{\"name\":";
        js.quoted(m.name) << ",\"pbrMetallicRoughness\":{\"baseColorFactor\":["
           << color.x << "," << color.y << "," << color.z << "," << 1 - pct(m.opac) << "],"
           << "\"metallicFactor\":" << pct(m.metal) << ",\"roughnessFactor\":" << pct(m.rough);
        if (record.color != kInvalidU32) js << ",\"baseColorTexture\":{\"index\":" << record.color << "}";
        if (record.orm != kInvalidU32) js << ",\"metallicRoughnessTexture\":{\"index\":" << record.orm << "}";
        js << "}";
        if (record.normal != kInvalidU32)
            js << ",\"normalTexture\":{\"index\":" << record.normal << ",\"scale\":" << m.bump / 100 << "}";
        if (record.occlusion != kInvalidU32)
            js << ",\"occlusionTexture\":{\"index\":" << record.occlusion << ",\"strength\":" << pct(m.aoStrength) << "}";
        if (record.emission != kInvalidU32)
            js << ",\"emissiveTexture\":{\"index\":" << record.emission << "},\"emissiveFactor\":[1,1,1]";
        else {
            const auto e = m.emm / 100;
            js << ",\"emissiveFactor\":[" << color.x * e << "," << color.y * e << "," << color.z * e << "]";
        }
        const auto mode = record.alphaMode;
        js << ",\"doubleSided\":true,\"alphaMode\":\"" << (mode == 2 ? "MASK" : mode == 3 ? "BLEND" : "OPAQUE") << "\"";
        if (mode == 2) js << ",\"alphaCutoff\":" << pct(m.alphaCutoff);
        if (m.ior != 1.5) {
            js << ",\"extensions\":{\"KHR_materials_ior\":{\"ior\":" << m.ior << "}}";
            ior = true;
        }
        js << "}";
    }
    js << "],";
    if (ior || webp) {
        js << "\"extensionsUsed\":[";
        if (ior) js << "\"KHR_materials_ior\"";
        if (webp) js << (ior ? "," : "") << "\"EXT_texture_webp\"";
        js << "],";
        if (webp) js << "\"extensionsRequired\":[\"EXT_texture_webp\"],";
    }
    js << "\"meshes\":[";
    for (size_t i = 0; i < meshes.size(); ++i) {
        js << (i ? "," : "") << "{\"primitives\":[";
        for (size_t pi = 0; pi < meshes[i].size(); ++pi) {
            const auto& p = meshes[i][pi];
            js << (pi ? "," : "") << "{\"attributes\":{\"POSITION\":" << p.attributes.position
               << ",\"NORMAL\":" << p.attributes.normal;
            if (p.attributes.uv != kInvalidU32) js << ",\"TEXCOORD_0\":" << p.attributes.uv;
            js << "},\"indices\":" << p.index << ",\"material\":" << p.material << "}";
        }
        js << "]}";
    }
    js << "],\"accessors\":[";
    for (size_t i = 0; i < accessors.size(); ++i) {
        const auto& a = accessors[i];
        js << (i ? "," : "") << "{\"bufferView\":" << a.view << ",\"componentType\":" << a.component
           << ",\"count\":" << a.count << ",\"type\":\"" << a.type << "\"";
        if (a.filled) {
            if (a.filled != a.count) return false;
            const auto mn = a.bounds.min, mx = a.bounds.max;
            js << ",\"min\":[" << f64(mn.x) << "," << f64(mn.y) << "," << f64(mn.z) << "]"
               << ",\"max\":[" << f64(mx.x) << "," << f64(mx.y) << "," << f64(mx.z) << "]";
        }
        js << "}";
    }
    js << "],\"bufferViews\":[";
    for (size_t i = 0; i < views.size(); ++i) {
        const auto& v = views[i];
        js << (i ? "," : "") << "{\"buffer\":0,\"byteOffset\":" << v.offset << ",\"byteLength\":" << v.length;
        if (v.target) js << ",\"target\":" << v.target;
        js << "}";
    }
    js << "],\"buffers\":[{\"byteLength\":" << binBytes << "}]}";

    while (js.text.size() & 3u) js.text.push_back(' ');
    if (!js.valid || js.text.size() > kInvalidU32 - 28u - binBytes) return false;
    const auto jsonLen = static_cast<u32>(js.text.size());
    header.resize(28 + jsonLen);
    const u32 head[]{0x46546c67u, 2, 28 + jsonLen + binBytes, jsonLen, 0x4e4f534au};
    const u32 tail[]{binBytes, 0x004e4942u};
    std::memcpy(header.data(), head, sizeof(head));
    std::memcpy(header.data() + sizeof(head), js.text.data(), jsonLen);
    std::memcpy(header.data() + sizeof(head) + jsonLen, tail, sizeof(tail));
    return true;
}

static bool exportSceneToGlbBytesImpl(const SceneStore& scene,
                           std::span<const CanonicalMesh> meshes,
                           std::vector<u8>& outBytes, const GltfImageSource& source, std::string* error) {
    std::vector<EvaluatedOccurrence> occs;
    if (!scene.collectEvaluatedOccurrences(occs, false)) return false;
    if (occs.empty()) return false;

    GlbWriter writer;
    std::vector<u8> bin;
    struct MaterialRow {
        u32 source;
        bool cubic = false;
        auto operator<=>(const MaterialRow&) const = default;
    };
    struct Streams { GlbWriter::Streams attributes; u32 index = kInvalidU32; };
    std::map<std::pair<u32, std::array<f64, 16>>, Streams> geometry;
    std::map<std::tuple<u32, u32, bool>, u32> bindings;
    auto appendIndices = [&](std::span<const u32> ids) {
        const auto index = writer.indices(static_cast<u32>(ids.size()));
        if (index != kInvalidU32) {
            const auto start = bin.size();
            bin.resize(writer.binBytes);
            std::memcpy(bin.data() + start, ids.data(), ids.size_bytes());
        }
        return index;
    };

    // Keep shelf order but export only materials referenced by visible primitives.
    // An imported material at slot zero need not be Frame's implicit Default.
    std::map<MaterialRow, u32> materials;
    const u32 fallback = scene.isDefaultMaterial(0) ? 0 : kInvalidU32;
    MaterialRecord neutral;
    neutral.name = "Default";
    auto materialAt = [&](u32 id) -> const MaterialRecord& {
        return id < scene.materials().size() ? scene.materials()[id] : neutral;
    };

    for (size_t oi = 0; oi < occs.size(); ++oi) {
        const auto& occ = occs[oi];
        if (occ.meshIndex >= meshes.size()) continue;
        const CanonicalMesh& m = meshes[occ.meshIndex];
        const size_t vc = m.positions.size();
        const size_t tc = m.indices.size() / 3;
        if (vc == 0 || tc == 0) continue;
        if (vc >= kInvalidU32 || m.indices.size() >= kInvalidU32 || m.indices.size() % 3) return false;
        const auto validPoint = [](Vec3d p) {
            return finiteFloat(p.x * 1000.0) && finiteFloat(p.y * 1000.0) && finiteFloat(p.z * 1000.0);
        };
        if (!validPoint(occ.world.translationVec())) return false;
        if (!std::ranges::all_of(occ.world.m, finiteFloat)) return false;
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

        Mat4d projection;
        if (needsCubicUv) {
            projection = m.hasCustomUvProjection ? m.uvProjectionMatrix : SceneStore::initialCubicProjectionForWorld(occ.world);
            for (f64 value : projection.m) if (!std::isfinite(value)) return false;
        }
        const auto layout = std::pair{occ.meshIndex, needsCubicUv ? std::to_array(projection.m) : std::array<f64, 16>{}};
        auto [stream, first] = geometry.try_emplace(layout);
        auto& [attributes, idxAcc] = stream->second;
        const bool hasUv = needsCubicUv || (m.hasAuthoredUv && m.uvs.size() == vc);
        if (first) {
            for (const auto index : m.indices) if (index >= vc) return false;
            gltf_channels::Projection map;
            if (needsCubicUv && !map.set(projection)) return false;
            const auto offset = bin.size();
            if (!writer.attributes(attributes, static_cast<u32>(vc), hasUv)) return false;
            bin.resize(writer.binBytes);
            auto* points = reinterpret_cast<Vec3f*>(bin.data() + offset);
            auto* uv = reinterpret_cast<Vec2f*>(points + 2 * vc);
            if (!writer.vertices(attributes, m.positions, m.normals, {}, {}, points, points + vc, uv, nullptr,
                                 needsCubicUv ? &map : nullptr, static_cast<u32>(vc))) return false;
            if (hasUv && !needsCubicUv) std::memcpy(uv, m.uvs.data(), vc * sizeof(Vec2f));
        }
        // Certify world-space Float32 millimetres without walking a large
        // instance again. A loose box at the representable edge needs the exact test.
        const auto& bounds = writer.accessors[attributes.position].bounds;
        const auto inRange = [&](Vec3f p) { return validPoint(occ.world.transformPoint({p.x, p.y, p.z})); };
        for (u32 i = 0; i < 8; ++i) {
            if (inRange({(i & 1 ? bounds.max : bounds.min).x, (i & 2 ? bounds.max : bounds.min).y,
                         (i & 4 ? bounds.max : bounds.min).z})) continue;
            if (!std::ranges::all_of(m.positions, inRange)) return false;
            break;
        }
        const auto [binding, newBinding] = bindings.try_emplace(std::tuple{attributes.position, baseMatIdx, hasFaceMasks},
                                                                static_cast<u32>(writer.meshes.size()));
        if (!writer.node(m.name.empty() ? "Mesh_" + std::to_string(oi) : m.name, occ.world, kInvalidU32, false)) return false;
        writer.nodes.back().mesh = binding->second;
        if (!newBinding) continue;
        auto& primitives = writer.meshes.emplace_back();
        if (!hasFaceMasks) {
            if (idxAcc == kInvalidU32) idxAcc = appendIndices(m.indices);
            if (idxAcc == kInvalidU32) return false;
            primitives.push_back({attributes, idxAcc, baseMatIdx});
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
                const auto firstIndex = m.indices.begin() + t * 3;
                it->second.insert(it->second.end(), firstIndex, firstIndex + 3);
            }
            for (u32 matIdx : matOrder) {
                const auto& bucket = buckets[matIdx];
                if (bucket.empty()) continue;
                const auto index = appendIndices(bucket);
                if (index == kInvalidU32) return false;
                primitives.push_back({attributes, index, matIdx});
            }
        }
        if (primitives.empty()) return false;
        // Only a tangent-space normal needs a second binding for box projection.
        for (auto& primitive : primitives) {
            const auto& material = materialAt(primitive.material);
            const bool cubic = needsCubicUv && (material.bump > 0 || material.mapAssets[kMapNormal] != kInvalidU32 ||
                                                material.mapGuids[kMapNormal].isValid());
            const auto entry = materials.try_emplace(MaterialRow{primitive.material, cubic}, static_cast<u32>(materials.size()));
            primitive.material = entry.first->second;
        }
    }

    const auto& assets = scene.textureAssets();
    using gltf_channels::Image;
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
    std::vector<u32> order(materials.size());
    for (const auto& [row, index] : materials) {
        const auto [maps, emission] = mapsFor(row);
        order[index] = writer.material(materialAt(row.source), maps, emission.src[0]);
    }
    for (auto& mesh : writer.meshes)
        for (auto& primitive : mesh) primitive.material = order[primitive.material];
    for (u32 index = 0; index < writer.textures.size(); ++index) {
        const auto& recipe = writer.textures[index].recipe;
        const auto input = std::ranges::find_if(recipe.src, [&](u32 token) { return token < assets.size(); });
        if (input == recipe.src.end()) return false;
        const auto& asset = assets[*input];
        std::span<const u8> data = asset.encodedBytes;
        if (data.empty() && !recipe.op) {
            if (!writer.image(index, {}, 0, asset.path)) return false;
            continue;
        }
        std::vector<u8> baked;
        if (recipe.op || imageMime(data) == "image/bmp") {
            if (!source.decode) return gltfError(error, "GLB texture channels require an image decoder");
            baked = bakeGltfImage(scene, recipe, source);
            if (baked.empty()) return gltfError(error, "Cannot bake GLB channels from the embedded texture data");
            data = baked;
        }
        if (data.size() > kInvalidU32 || !writer.image(index, data, static_cast<u32>(data.size()), asset.path)) return false;
        const auto offset = bin.size();
        bin.resize(writer.binBytes);
        std::memcpy(bin.data() + offset, data.data(), data.size());
    }
    std::vector<u8> header;
    if (!writer.finish(header)) return false;
    outBytes = std::move(bin);
    outBytes.insert(outBytes.begin(), header.begin(), header.end());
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
#ifdef __EMSCRIPTEN__
    (void)path; (void)scene; (void)meshes; (void)source;
    return gltfError(outError, "Filesystem glTF I/O unavailable in WASM");
#else
    std::vector<u8> bytes;
    if (!exportSceneToGlbBytes(scene, meshes, bytes, source, outError)) {
        if (outError && outError->empty()) *outError = "No visible geometry to export as GLB";
        return false;
    }
    return writeFileBytes(path, bytes, outError);
#endif
}

} // namespace frame::io

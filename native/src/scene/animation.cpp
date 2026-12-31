#include "core/pure_math.hpp"
#include "scene/animation.hpp"

#include "editor/animation_edit.hpp"
#include "scene/animation_eval.hpp"
#include "editor/ungroup.hpp"
#include "scene/scene_store.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <numeric>
#include <tuple>
#include <unordered_map>

namespace frame {

namespace {

anim::KeyMode toAnimMode(InterpMode m) {
    if (m == InterpMode::Step)   return anim::KeyMode::Step;
    if (m == InterpMode::Linear) return anim::KeyMode::Hard;
    return anim::KeyMode::Soft;
}

struct PsrEval {
    Vec3d pos{}, rotDeg{}, scl{1.0, 1.0, 1.0};
    u16 mask = 0;
};

struct PointAliasAttributes {
    u32 vertex, edgeFlags, softWeight, u, v;
    bool operator==(const PointAliasAttributes&) const = default;
};
struct PointAliasAttributesHash {
    size_t operator()(const PointAliasAttributes& a) const noexcept {
        u64 h = a.vertex;
        for (u32 value : {a.edgeFlags, a.softWeight, a.u, a.v})
            h ^= value + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
        return static_cast<size_t>(h);
    }
};

void setPsrValue(PsrEval& pe, const SceneFrame& local, AnimChannelKind channel, f64 value) {
    const u8 bit = static_cast<u8>(channel);
    if (bit > 8u) return;
    if (bit >= 3 && bit <= 5 && !(pe.mask & 0x38u))
        pe.rotDeg = Mat4d::extractEulerXYZ(local.millimetres()) * (180.0 / kPiD);
    pe.mask |= static_cast<u16>(1u << bit);
    switch (channel) {
    case AnimChannelKind::PosX: pe.pos.x = value; break;
    case AnimChannelKind::PosY: pe.pos.y = value; break;
    case AnimChannelKind::PosZ: pe.pos.z = value; break;
    case AnimChannelKind::RotX: pe.rotDeg.x = value; break;
    case AnimChannelKind::RotY: pe.rotDeg.y = value; break;
    case AnimChannelKind::RotZ: pe.rotDeg.z = value; break;
    case AnimChannelKind::SclX: pe.scl.x = std::max(value, 1e-9); break;
    case AnimChannelKind::SclY: pe.scl.y = std::max(value, 1e-9); break;
    case AnimChannelKind::SclZ: pe.scl.z = std::max(value, 1e-9); break;
    default: break;
    }
}

Mat4d applyPsrValues(const Mat4d& original, const PsrEval& pe) {
    Mat4d out{};
    const auto st = editor::anim_edit::applyPsrToLocalMm(original, pe.mask, pe.pos, pe.rotDeg, pe.scl, out);
    if (st != editor::anim_edit::Status::Ok) {
        Mat4d bad{};
        for (f64& v : bad.m) v = std::numeric_limits<f64>::quiet_NaN();
        return bad;
    }
    return out;
}

SceneFrame psrFrame(const SceneFrame& local, const PsrEval& pe) {
    const auto keyed = SceneFrame::fromMm(applyPsrValues(local.millimetres(), pe));
    return local.withComponents(keyed, pe.mask, (pe.mask & 0x1f8u) != 0);
}

using RestoreAuthoring = std::function<void(SceneStore&)>;
using AuthoringRestorers = std::vector<RestoreAuthoring>;

// Capture only the affected fields, never an entity/geometry/material snapshot.
// Re-resolve GUIDs when replayed so delete/restore history cannot leave stale IDs.
template<class Params, class... Values>
RestoreAuthoring captureParameterFields(SceneStore& scene, Guid128 target,
                                        const Params* (SceneStore::*get)(EntityId) const,
                                        void (SceneStore::*set)(EntityId, const Params&, bool),
                                        Values Params::*... members) {
    const EntityId id = scene.findByGuid(target);
    if (!id.isValid() || !scene.isAlive(id)) return {};
    const Params* params = (scene.*get)(id);
    if (!params) return {};
    const auto fields = std::make_tuple(std::pair{members, params->*members}...);
    return [target, get, set, fields](SceneStore& self) {
        const EntityId currentId = self.findByGuid(target);
        if (!currentId.isValid() || !self.isAlive(currentId)) return;
        const Params* current = (self.*get)(currentId);
        if (!current) return;
        Params next = *current;
        std::apply([&](const auto&... field) { ((next.*(field.first) = field.second), ...); }, fields);
        (self.*set)(currentId, next, false);
    };
}

RestoreAuthoring captureUnkeyedAuthoring(SceneStore& scene, Guid128 target,
                                         AnimChannelKind channel, std::string_view path = {}) {
    const auto* track = scene.animation().findTrack(target, channel, path);
    if (track && !track->keys.empty()) return {};
    const u8 bit = static_cast<u8>(channel);
    if (bit <= 8u) {
        const EntityId id = scene.findByGuid(target);
        if (!id.isValid() || !scene.isAlive(id)) return {};
        const auto before = scene.localFrames()[scene.toDense(id)];
        return [target, bit, before](SceneStore& self) {
            const EntityId currentId = self.findByGuid(target);
            if (!currentId.isValid() || !self.isAlive(currentId)) return;
            const auto& current = self.localFrames()[self.toDense(currentId)];
            // Restore the exact stretch and rotation together, or one translation.
            self.setLocalTransform(currentId, current.withComponents(before, 1u << bit, bit >= 3u));
        };
    }
    if ((channel >= AnimChannelKind::MatHue && channel <= AnimChannelKind::MatOpac) ||
        (channel == AnimChannelKind::CustomProperty && path.starts_with("mat."))) {
        const u32 material = scene.findMaterialByGuid(target);
        if (material >= scene.materials().size()) return {};
        f64 MaterialRecord::* member = &MaterialRecord::h;
        if (channel == AnimChannelKind::MatRough) member = &MaterialRecord::rough;
        if (channel == AnimChannelKind::MatMetal) member = &MaterialRecord::metal;
        if (channel == AnimChannelKind::MatOpac) member = &MaterialRecord::opac;
        if (channel == AnimChannelKind::CustomProperty) {
            member = MaterialRecord::scalar(path.substr(4)).member;
            if (!member) return {};
        }
        const f64 before = scene.materials()[material].*member;
        return [target, member, before](SceneStore& self) {
            const u32 current = self.findMaterialByGuid(target);
            if (current >= self.materials().size()) return;
            MaterialRecord next = self.materials()[current];
            next.*member = before;
            self.updateMaterial(current, next);
        };
    }
    if (channel == AnimChannelKind::LightIntensity ||
        (channel == AnimChannelKind::CustomProperty && (path == "light.intensity" || path == "param:intensity")))
        return captureParameterFields(scene, target, &SceneStore::lightParams, &SceneStore::setLightParams, &LightParams::intensity, &LightParams::authoredPercent);
    if (channel == AnimChannelKind::ExtrudeDepth ||
        (channel == AnimChannelKind::CustomProperty && (path == "extrude.depth" || path == "param:offset")))
        return captureParameterFields(scene, target, &SceneStore::extrudeParams, &SceneStore::setExtrudeParams, &cad::ExtrudeParams::depth);
    if (channel != AnimChannelKind::CustomProperty) return {};
    if (path == "camera.fov")
        return captureParameterFields(scene, target, &SceneStore::cameraParams, &SceneStore::setCameraParams, &CameraParams::fovDeg);
    if (path == "plant.growth")
        return captureParameterFields(scene, target, &SceneStore::plantParams, &SceneStore::setPlantParams, &plants::PlantParams::growth);
    if (path == "plant.day")
        return captureParameterFields(scene, target, &SceneStore::plantParams, &SceneStore::setPlantParams, &plants::PlantParams::dayOfYear);
    if (path == "plant.density")
        return captureParameterFields(scene, target, &SceneStore::plantParams, &SceneStore::setPlantParams, &plants::PlantParams::density);
    if (path == "lathe.angle")
        return captureParameterFields(scene, target, &SceneStore::latheParams, &SceneStore::setLatheParams, &cad::LatheParams::angleDeg);
    if (path == "extrude.startBevel")
        return captureParameterFields(scene, target, &SceneStore::extrudeParams, &SceneStore::setExtrudeParams, &cad::ExtrudeParams::startBevelSize);
    if (path == "extrude.bevel")
        return captureParameterFields(scene, target, &SceneStore::extrudeParams, &SceneStore::setExtrudeParams,
                                      &cad::ExtrudeParams::bevelSize, &cad::ExtrudeParams::startBevelSize, &cad::ExtrudeParams::endBevelSize);
    if (path == "unite.smoothing" || path == "param:smoothing")
        return captureParameterFields(scene, target, &SceneStore::uniteParams, &SceneStore::setUniteParams, &cad::UniteParams::smoothingMm);
    if (path == "cloner.radius")
        return captureParameterFields(scene, target, &SceneStore::clonerParams, &SceneStore::setClonerParams, &ClonerParams::radius);
    if (path == "cloner.angle")
        return captureParameterFields(scene, target, &SceneStore::clonerParams, &SceneStore::setClonerParams, &ClonerParams::endAngleDeg);
    if (path == "cloner.splineStep")
        return captureParameterFields(scene, target, &SceneStore::clonerParams, &SceneStore::setClonerParams, &ClonerParams::splineStep);
    if (path == "cloner.splineOffset")
        return captureParameterFields(scene, target, &SceneStore::clonerParams, &SceneStore::setClonerParams, &ClonerParams::splineOffset);
    if (path == "light.radius" || path == "param:angular size")
        return captureParameterFields(scene, target, &SceneStore::lightParams, &SceneStore::setLightParams, &LightParams::radius);
    if (path == "light.temperatureK" || path == "param:temperature K")
        return captureParameterFields(scene, target, &SceneStore::lightParams, &SceneStore::setLightParams,
                                      &LightParams::temperatureK, &LightParams::color);
    if (path == "extrude.endBevel")
        return captureParameterFields(scene, target, &SceneStore::extrudeParams, &SceneStore::setExtrudeParams, &cad::ExtrudeParams::endBevelSize);
    if (path == "camera.samples" || path == "param:samples")
        return captureParameterFields(scene, target, &SceneStore::cameraParams, &SceneStore::setCameraParams, &CameraParams::samples);
    if (path == "camera.resX" || path == "param:resolution x")
        return captureParameterFields(scene, target, &SceneStore::cameraParams, &SceneStore::setCameraParams, &CameraParams::resX);
    if (path == "camera.resY" || path == "param:resolution y")
        return captureParameterFields(scene, target, &SceneStore::cameraParams, &SceneStore::setCameraParams, &CameraParams::resY);
    if (path == "camera.environment" || path == "param:environment")
        return captureParameterFields(scene, target, &SceneStore::cameraParams, &SceneStore::setCameraParams, &CameraParams::environment);
    if (path == "symmetry.x" || path == "param:X")
        return captureParameterFields(scene, target, &SceneStore::symmetryParams, &SceneStore::setSymmetryParams, &SymmetryParams::axisX);
    if (path == "symmetry.y" || path == "param:Y")
        return captureParameterFields(scene, target, &SceneStore::symmetryParams, &SceneStore::setSymmetryParams, &SymmetryParams::axisY);
    if (path == "symmetry.z" || path == "param:Z")
        return captureParameterFields(scene, target, &SceneStore::symmetryParams, &SceneStore::setSymmetryParams, &SymmetryParams::axisZ);
    if (path == "param:size x")
        return captureParameterFields(scene, target, &SceneStore::paramSolidDesc, &SceneStore::setParamSolidDesc,
                                      &parametric::ParamSolidDesc::sizeX, &parametric::ParamSolidDesc::exactSizeX);
    if (path == "param:size y")
        return captureParameterFields(scene, target, &SceneStore::paramSolidDesc, &SceneStore::setParamSolidDesc,
                                      &parametric::ParamSolidDesc::sizeY, &parametric::ParamSolidDesc::exactSizeY);
    if (path == "param:size z")
        return captureParameterFields(scene, target, &SceneStore::paramSolidDesc, &SceneStore::setParamSolidDesc,
                                      &parametric::ParamSolidDesc::sizeZ, &parametric::ParamSolidDesc::exactSizeZ);
    if (path.starts_with("mat.")) {
        const u32 material = scene.findMaterialByGuid(target);
        if (material >= scene.materials().size()) return {};
        const MaterialRecord before = scene.materials()[material];
        return [target, before](SceneStore& self) {
            const u32 current = self.findMaterialByGuid(target);
            if (current < self.materials().size() && !self.isDefaultMaterial(current)) self.updateMaterial(current, before);
        };
    }
    if (path.starts_with("morph.") || path.starts_with("tag:")) {
        const EntityId id = scene.findByGuid(target);
        if (!id.isValid() || !scene.isAlive(id)) return {};
        const MorphTag* morph = scene.morphTag(id);
        if (!morph) return {};
        const u32 pose = morph->poseForTrack(path);
        if (pose >= morph->poses.size()) return {};
        const f64 before = morph->poses[pose].weight;
        return [target, pose, before](SceneStore& self) {
            const EntityId currentId = self.findByGuid(target);
            if (!currentId.isValid() || !self.isAlive(currentId)) return;
            if (MorphTag* current = self.morphTag(currentId); current && current->setPoseWeight(pose, before))
                self.markCadDirty();
        };
    }
    return {};
}

u64 pointTrackSnapshotBytes(const std::vector<PointDeformTrack>& tracks) {
    u64 bytes = sizeof(tracks) + tracks.capacity() * sizeof(PointDeformTrack);
    for (const auto& pt : tracks) {
        bytes += pt.keys.capacity() * sizeof(PointDeformKey);
        for (const auto& k : pt.keys) bytes += k.positions.capacity() * sizeof(Vec3f);
    }
    return bytes;
}

u64 pointBindingSnapshotBytes(const AnimationSystem::PointBindingMap& bindings) {
    u64 bytes = sizeof(bindings) + bindings.size() * (sizeof(Guid128) + sizeof(AnimationSystem::PointDeformBinding) + 32u);
    for (const auto& [_, b] : bindings) {
        bytes += (b.aliasToKey.capacity() + b.publishedIndices.capacity() +
                  b.restAliasToKey.capacity() + b.restIndices.capacity()) * sizeof(u32);
    }
    return bytes;
}

void commitTrackHistory(SceneStore& scene, std::string label, std::vector<AnimationTrack> before,
                        std::vector<AnimationTrack> after, AuthoringRestorers restoreBefore = {},
                        AuthoringRestorers restoreAfter = {},
                        bool includePoints = false,
                        std::vector<PointDeformTrack> beforePoints = {},
                        std::vector<PointDeformTrack> afterPoints = {},
                        AnimationSystem::PointBindingMap beforeBindings = {},
                        AnimationSystem::PointBindingMap afterBindings = {}) {
    HistoryCustomOp op{};
    // Include key/handle payloads and conservative bounds for the small field
    // captures, so animation history participates in the shared RAM budget.
    op.approxBytes = AnimationSystem::trackSnapshotBytes(before) + AnimationSystem::trackSnapshotBytes(after) + sizeof(op) +
                    (restoreBefore.capacity() + restoreAfter.capacity()) * (sizeof(RestoreAuthoring) + 256u) + 256u;
    if (includePoints) {
        op.approxBytes += pointTrackSnapshotBytes(beforePoints) + pointTrackSnapshotBytes(afterPoints) +
                          pointBindingSnapshotBytes(beforeBindings) + pointBindingSnapshotBytes(afterBindings);
    }
    op.sceneUndoFn = [tracks = std::move(before), restore = std::move(restoreBefore),
                      includePoints, pts = std::move(beforePoints),
                      binds = std::move(beforeBindings)](SceneStore& self) {
        self.animation().tracksMut() = tracks;
        if (includePoints) {
            self.animation().pointTracksMut() = pts;
            self.animation().pointBindingsMut() = binds;
        }
        for (const auto& apply : restore) apply(self);
        auto skips = self.activeManualAnimOverrideGuids();
        self.animation().evaluateIntoScene(self, self.animation().timeline().currentFrame, &skips);
    };
    op.sceneRedoFn = [tracks = std::move(after), restore = std::move(restoreAfter),
                      includePoints, pts = std::move(afterPoints),
                      binds = std::move(afterBindings)](SceneStore& self) {
        self.animation().tracksMut() = tracks;
        if (includePoints) {
            self.animation().pointTracksMut() = pts;
            self.animation().pointBindingsMut() = binds;
        }
        for (const auto& apply : restore) apply(self);
        auto skips = self.activeManualAnimOverrideGuids();
        self.animation().evaluateIntoScene(self, self.animation().timeline().currentFrame, &skips);
    };
    scene.commitHistory(HistoryEntry{std::move(label), {std::move(op)}});
}

} // namespace

void AnimationTrack::recomputeAutoTangents() {
    const size_t n = keys.size();
    if (n == 0) return;

    std::sort(keys.begin(), keys.end(), [](const Keyframe& a, const Keyframe& b) {
        return a.frame < b.frame;
    });

    for (size_t i = 0; i < n; ++i) {
        if (!keys[i].autoTangent) continue;
        const bool hasPrev = (i > 0);
        const bool hasNext = (i + 1 < n);
        anim::autoTangentsFritschButland(
            hasPrev ? keys[i - 1].frame : 0.0, hasPrev ? keys[i - 1].value : 0.0,
            keys[i].frame, keys[i].value,
            hasNext ? keys[i + 1].frame : 0.0, hasNext ? keys[i + 1].value : 0.0,
            hasPrev, hasNext,
            keys[i].inTangent.x, keys[i].inTangent.y,
            keys[i].outTangent.x, keys[i].outTangent.y);
    }
}

f64 AnimationTrack::evaluate(f64 frame) const {
    if (keys.empty() || std::isnan(frame)) return 0.0;
    if (keys.size() == 1 || frame <= keys.front().frame) return keys.front().value;
    if (frame >= keys.back().frame) return keys.back().value;

    auto it = std::upper_bound(keys.begin(), keys.end(), frame,
                               [](f64 f, const Keyframe& k) { return f < k.frame; });
    if (it == keys.begin()) return keys.front().value;
    const Keyframe& k1 = *it;
    const Keyframe& k0 = *(it - 1);

    return anim::evalCubicSegment(
        k0.frame, k0.value, toAnimMode(k0.interp), k0.outTangent.x, k0.outTangent.y,
        k1.frame, k1.value, toAnimMode(k1.interp), k1.inTangent.x,  k1.inTangent.y, frame);
}

// The native track stores the evaluated automatic handles alongside each key.
static anim::AxisKey packedKey(const Keyframe& k) {
    anim::AxisKey a{};
    a.frame = k.frame;
    a.value = k.value;
    a.mode = static_cast<u8>(toAnimMode(k.interp));
    a.tout = k.outTangent.x; a.hout = k.outTangent.y;
    a.tin = -k.inTangent.x; a.hin = k.inTangent.y;
    a.hasTout = a.hasHout = a.hasTin = a.hasHin = 1;
    return a;
}

bool AnimationTrack::curveHandles(size_t i, const anim::CurveChange& change, anim::CurveHandles& out) const {
    if (i >= keys.size()) return false;
    anim::AxisKey neighborhood[3];
    const size_t first = i ? i - 1 : i;
    const size_t last = std::min(i + 1, keys.size() - 1);
    for (size_t j = first; j <= last; ++j) neighborhood[j - first] = packedKey(keys[j]);
    return anim::curveHandles(neighborhood, static_cast<u32>(last - first + 1), static_cast<u32>(i - first), change, out);
}

bool AnimationTrack::setCurveHandles(size_t i, const anim::CurveHandles& h) {
    if (i >= keys.size()) return false;
    auto& k = keys[i];
    const auto mode = h.mode == anim::KeyMode::Hard ? InterpMode::Linear : InterpMode::CubicBezier;
    if (h.automatic && k.autoTangent && mode == k.interp) return false;
    const bool explicitSides = !h.automatic && mode == InterpMode::CubicBezier;
    if (mode == k.interp && h.automatic == k.autoTangent &&
        k.hasInTangent == explicitSides && k.hasOutTangent == explicitSides &&
        k.inTangent.x == h.in.time && k.inTangent.y == h.in.value &&
        k.outTangent.x == h.out.time && k.outTangent.y == h.out.value) return false;
    k.autoTangent = h.automatic;
    k.interp = mode;
    k.inTangent = {h.in.time, h.in.value};
    k.outTangent = {h.out.time, h.out.value};
    k.hasInTangent = k.hasOutTangent = explicitSides;
    if (h.automatic) recomputeAutoTangents();
    return true;
}

anim::SegmentHull AnimationTrack::dependencyHull(size_t index) const {
    if (keys.size() < 2 || index >= keys.size() - 1) return {};
    const anim::AxisKey pair[] = {packedKey(keys[index]), packedKey(keys[index + 1])};
    return anim::segmentHull(pair, 2, 0, anim::TrackKind::Number);
}

void AnimationTrack::extendValueBounds(f64& lo, f64& hi) const {
    if (keys.empty()) return;
    anim::AxisKey pair[2]{packedKey(keys.front()), {}};
    if (keys.size() == 1) anim::extendAxisValueBounds(pair, 1, true, lo, hi);
    for (size_t i = 1; i < keys.size(); ++i) {
        pair[1] = packedKey(keys[i]);
        anim::extendAxisValueBounds(pair, 2, false, lo, hi);
        pair[0] = pair[1];
    }
}

bool AnimationTrack::hasKeyNear(f64 frame, f64 tol) const {
    for (const auto& k : keys) {
        if (std::abs(k.frame - frame) <= tol) return true;
    }
    return false;
}

bool PointDeformTrack::evaluate(f64 frame, std::vector<Vec3f>& outPos) const {
    if (keys.empty() || std::isnan(frame)) return false;
    if (keys.size() == 1 || frame <= keys.front().frame) {
        outPos = keys.front().positions;
        return !outPos.empty();
    }
    if (frame >= keys.back().frame) {
        outPos = keys.back().positions;
        return !outPos.empty();
    }
    auto it = std::upper_bound(keys.begin(), keys.end(), frame,
                               [](f64 f, const PointDeformKey& k) { return f < k.frame; });
    if (it == keys.begin()) { outPos = keys.front().positions; return !outPos.empty(); }
    const auto& k1 = *it;
    const auto& k0 = *(it - 1);
    if (k0.interp == InterpMode::Step || k0.positions.size() != k1.positions.size()) {
        outPos = k0.positions;
        return !outPos.empty();
    }
    const f32 t = static_cast<f32>(anim::segmentFraction(k0.frame, k1.frame, frame));
    outPos.resize(k0.positions.size());
    for (size_t i = 0; i < k0.positions.size(); ++i) {
        outPos[i] = k0.positions[i] * (1.0f - t) + k1.positions[i] * t;
    }
    return !outPos.empty();
}

// =============================================================================
// AnimationSystem
// =============================================================================

void AnimationTrack::rebindTag(std::string_view from, std::string_view to) {
    if (from.empty() || !propertyPath.starts_with("tag:")) return;
    const auto ref = editor::channelReference(propertyPath);
    if (ref == from) propertyPath.replace(ref.data() - propertyPath.data(), ref.size(), to);
}

u64 HistoryMotionOp::heapBytes() const {
    return AnimationSystem::trackSnapshotBytes(tracks) - sizeof(tracks) +
           pointTrackSnapshotBytes(points) - sizeof(points) +
           pointBindingSnapshotBytes(bindings) - sizeof(bindings) +
           (trackSlots.capacity() + pointSlots.capacity()) * sizeof(size_t) +
           (owners.bucket_count() + bindings.bucket_count()) * sizeof(void*) +
           owners.size() * (sizeof(Guid128) + 2 * sizeof(void*));
}

void HistoryMotionOp::copyFrom(const AnimationSystem& source, const std::function<bool(Guid128)>& included) {
    for (const auto& tr : source.tracks())
        if (included(tr.targetGuid)) tracks.push_back(tr);
    for (const auto& pt : source.pointTracks()) {
        if (!included(pt.targetGuid)) continue;
        points.push_back(pt);
        if (const auto* b = source.findPointBinding(pt.targetGuid)) bindings.emplace(pt.targetGuid, *b);
    }
}

void HistoryMotionOp::publish(SceneStore& scene, const Remap& copied, const MorphNames& morphs) {
    for (auto& tr : tracks) {
        const auto source = tr.targetGuid;
        if (const auto tag = morphs.find(source); tag != morphs.end()) {
            const auto& [oldName, newName] = tag->second;
            tr.rebindTag(oldName, newName);
        }
        tr.targetGuid = copied.at(source);
        owners.insert(tr.targetGuid);
    }
    AnimationSystem::PointBindingMap remapped;
    for (auto& pt : points) {
        const auto source = pt.targetGuid;
        pt.targetGuid = copied.at(source);
        owners.insert(pt.targetGuid);
        if (auto node = bindings.extract(source)) {
            node.key() = pt.targetGuid;
            const auto slot = scene.toDense(scene.findByGuid(pt.targetGuid));
            if (slot < scene.count()) node.mapped().meshIndex = scene.meshIndices()[slot];
            remapped.insert(std::move(node));
        }
    }
    bindings = std::move(remapped);
    if (!owners.empty()) exchange(scene.animation(), true);
}

void HistoryMotionOp::withdraw(SceneStore& scene, const std::function<bool(Guid128)>& included) {
    create = false;
    auto& live = scene.animation();
    const auto collect = [&](const auto& rows) {
        for (const auto& tr : rows)
            if (included(tr.targetGuid)) owners.insert(tr.targetGuid);
    };
    collect(live.tracks());
    collect(live.pointTracks());
    if (!owners.empty()) exchange(live, false);
}

void HistoryMotionOp::exchange(AnimationSystem& live, bool install) {
    const auto move = [&](auto& rows, auto& saved, auto& slots) {
        if (!install) {
            size_t kept = 0;
            for (size_t i = 0; i < rows.size(); ++i) {
                if (owners.contains(rows[i].targetGuid)) {
                    slots.push_back(i);
                    saved.push_back(std::move(rows[i]));
                } else {
                    if (i != kept) rows[kept] = std::move(rows[i]);
                    ++kept;
                }
            }
            rows.resize(kept);
        } else if (!saved.empty()) {
            // A first copy appends its tracks. Undo and Redo restore their slots.
            const size_t liveCount = rows.size();
            rows.resize(liveCount + saved.size());
            editor::restoreSlots(liveCount, saved.size(), slots, [&](size_t out, size_t source) {
                rows[out] = std::move(source < liveCount ? rows[source] : saved[source - liveCount]);
            });
            saved.clear();
            slots.clear();
        }
    };
    move(live.tracksMut(), tracks, trackSlots);
    move(live.pointTracksMut(), points, pointSlots);
    auto& current = live.pointBindingsMut();
    if (install) current.merge(bindings);
    else for (const auto& pt : points)
        if (auto node = current.extract(pt.targetGuid)) bindings.insert(std::move(node));
}

u64 AnimationSystem::trackSnapshotBytes(const std::vector<AnimationTrack>& tracks) {
    u64 bytes = sizeof(tracks) + tracks.capacity() * sizeof(AnimationTrack);
    for (const auto& track : tracks)
        bytes += track.keys.capacity() * sizeof(Keyframe) + track.propertyPath.capacity();
    return bytes;
}

void AnimationSystem::clear() {
    tracks_.clear();
    pointTracks_.clear();
    pointBindings_.clear();
    timeline_ = TimelineState{};
    playbackAccumSec_ = 0.0;
    lastAdvanceWrappedLoop_ = false;
    lastAdvanceSteppedFrame_ = false;
    ++revision_;
}

AnimationTrack* AnimationSystem::findTrack(Guid128 target, AnimChannelKind ch, std::string_view propertyPath) {
    for (auto& tr : tracks_) {
        if (tr.targetGuid == target && tr.channel == ch &&
            (ch != AnimChannelKind::CustomProperty || tr.propertyPath == propertyPath)) {
            return &tr;
        }
    }
    return nullptr;
}

const AnimationTrack* AnimationSystem::findTrack(Guid128 target, AnimChannelKind ch, std::string_view propertyPath) const {
    for (const auto& tr : tracks_) {
        if (tr.targetGuid == target && tr.channel == ch &&
            (ch != AnimChannelKind::CustomProperty || tr.propertyPath == propertyPath)) {
            return &tr;
        }
    }
    return nullptr;
}

void AnimationSystem::setKey(Guid128 target, AnimChannelKind ch, f64 frame, f64 value, InterpMode interp, std::string_view propertyPath) {
    if (!target.isValid() || !std::isfinite(frame) || !std::isfinite(value)) return;
    AnimationTrack* tr = findTrack(target, ch, propertyPath);
    if (!tr) {
        AnimationTrack nt{};
        nt.targetGuid   = target;
        nt.channel      = ch;
        nt.propertyPath = std::string(propertyPath);
        tracks_.push_back(std::move(nt));
        tr = &tracks_.back();
    }
    for (auto& k : tr->keys) {
        if (std::abs(k.frame - frame) < 0.25) {
            if (k.frame == frame && k.value == value && k.interp == interp) return;
            k.frame  = frame;
            k.value  = value;
            k.interp = interp;
            tr->recomputeAutoTangents();
            ++revision_;
            return;
        }
    }
    Keyframe nk{};
    nk.frame       = frame;
    nk.value       = value;
    nk.interp      = interp;
    nk.autoTangent = true;
    tr->keys.push_back(nk);
    tr->recomputeAutoTangents();
    ++revision_;
}

bool AnimationSystem::removeKey(Guid128 target, AnimChannelKind ch, f64 frame, f64 tol, std::string_view propertyPath) {
    for (size_t ti = 0; ti < tracks_.size(); ++ti) {
        if (tracks_[ti].targetGuid == target && tracks_[ti].channel == ch &&
            (ch != AnimChannelKind::CustomProperty || tracks_[ti].propertyPath == propertyPath)) {
            auto& ks = tracks_[ti].keys;
            auto it = std::find_if(ks.begin(), ks.end(), [&](const Keyframe& k) {
                return std::abs(k.frame - frame) <= tol;
            });
            if (it == ks.end()) return false;
            ks.erase(it);
            if (ks.empty()) tracks_.erase(tracks_.begin() + static_cast<ptrdiff_t>(ti));
            else            tracks_[ti].recomputeAutoTangents();
            ++revision_;
            return true;
        }
    }
    return false;
}

bool AnimationSystem::setKeyInterpolation(Guid128 target, AnimChannelKind ch, f64 frame, InterpMode interp, f64 tol, std::string_view propertyPath) {
    AnimationTrack* tr = findTrack(target, ch, propertyPath);
    if (!tr) return false;
    for (auto& k : tr->keys) {
        if (std::abs(k.frame - frame) <= tol) {
            k.interp = interp;
            tr->recomputeAutoTangents();
            ++revision_;
            return true;
        }
    }
    return false;
}

void AnimationSystem::setPointDeformKey(Guid128 target, bool isSpline, f64 frame, std::vector<Vec3f> positions, InterpMode interp) {
    if (!target.isValid() || !std::isfinite(frame) || positions.empty() ||
        std::any_of(positions.begin(), positions.end(), [](const Vec3f& p) {
            return !std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z);
        })) return;
    PointDeformTrack* pt = nullptr;
    for (auto& t : pointTracks_) {
        if (t.targetGuid == target && t.isSpline == isSpline) { pt = &t; break; }
    }
    if (!pt) {
        pointTracks_.push_back(PointDeformTrack{target, isSpline, {}});
        pt = &pointTracks_.back();
    }
    for (auto& k : pt->keys) {
        if (std::abs(k.frame - frame) < 0.25) {
            k.frame     = frame;
            k.interp    = interp;
            k.positions = std::move(positions);
            std::sort(pt->keys.begin(), pt->keys.end(), [](const PointDeformKey& a, const PointDeformKey& b) {
                return a.frame < b.frame;
            });
            ++revision_;
            return;
        }
    }
    pt->keys.push_back(PointDeformKey{frame, interp, std::move(positions)});
    std::sort(pt->keys.begin(), pt->keys.end(), [](const PointDeformKey& a, const PointDeformKey& b) {
        return a.frame < b.frame;
    });
    ++revision_;
}

void AnimationSystem::removeAllTracksFor(Guid128 target) {
    pointBindings_.erase(target);
    auto it = std::remove_if(tracks_.begin(), tracks_.end(), [&](const AnimationTrack& tr) {
        return tr.targetGuid == target;
    });
    if (it != tracks_.end()) {
        tracks_.erase(it, tracks_.end());
        ++revision_;
    }
    auto itP = std::remove_if(pointTracks_.begin(), pointTracks_.end(), [&](const PointDeformTrack& pt) {
        return pt.targetGuid == target;
    });
    if (itP != pointTracks_.end()) {
        pointTracks_.erase(itP, pointTracks_.end());
        ++revision_;
    }
}

bool AnimationSystem::removeAllTracksForWithUndo(SceneStore& scene, Guid128 target) {
    if (!target.isValid()) return false;
    bool hasScalar = false;
    bool hasPoints = false;
    AuthoringRestorers restoreAfter;
    for (const auto& tr : tracks_) {
        if (tr.targetGuid == target && !tr.keys.empty()) { hasScalar = true; break; }
    }
    for (const auto& pt : pointTracks_) {
        if (pt.targetGuid == target && !pt.keys.empty()) { hasPoints = true; break; }
    }
    if (!hasScalar && !hasPoints) return false;
    std::vector<AnimationTrack> beforeTracks = tracks_;
    std::vector<PointDeformTrack> beforePoints = hasPoints ? pointTracks_ : std::vector<PointDeformTrack>{};
    PointBindingMap beforeBindings = hasPoints ? pointBindings_ : PointBindingMap{};
    std::vector<AnimationTrack> removedList;
    for (const auto& tr : tracks_) {
        if (tr.targetGuid == target) removedList.push_back(tr);
    }
    removeAllTracksFor(target);
    for (const auto& tr : removedList) {
        if (auto r = captureUnkeyedAuthoring(scene, tr.targetGuid, tr.channel, tr.propertyPath))
            restoreAfter.push_back(std::move(r));
    }
    commitTrackHistory(scene, "Remove Animation", std::move(beforeTracks), tracks_, {}, std::move(restoreAfter),
                       hasPoints, std::move(beforePoints), hasPoints ? pointTracks_ : std::vector<PointDeformTrack>{},
                       std::move(beforeBindings), hasPoints ? pointBindings_ : PointBindingMap{});
    return true;
}

void AnimationSystem::pruneEmptyTracks() {
    auto it = std::remove_if(tracks_.begin(), tracks_.end(), [](const AnimationTrack& t) { return t.keys.empty(); });
    if (it != tracks_.end()) {
        tracks_.erase(it, tracks_.end());
        ++revision_;
    }
}

void AnimationSystem::renameMorphPoseTracks(Guid128 target, std::string_view tagUid, std::string_view oldName, std::string_view newName) {
    if (!target.isValid() || oldName.empty() || newName.empty() || oldName == newName) return;
    const std::string oldPrefix = "tag:" + std::string(tagUid) + ":" + std::string(oldName);
    const std::string newPrefix = "tag:" + std::string(tagUid) + ":" + std::string(newName);
    bool changed = false;
    for (auto& tr : tracks_) {
        if (tr.targetGuid == target && tr.channel == AnimChannelKind::CustomProperty) {
            if (tr.propertyPath == oldPrefix ||
                (tagUid.empty() && tr.propertyPath.starts_with("tag:") && tr.propertyPath.ends_with(":" + std::string(oldName)))) {
                const size_t c = tr.propertyPath.rfind(':');
                tr.propertyPath = tagUid.empty() && c != std::string::npos
                                      ? (tr.propertyPath.substr(0, c + 1) + std::string(newName))
                                      : newPrefix;
                changed = true;
            }
        }
    }
    if (changed) ++revision_;
}

void AnimationSystem::removeMorphPoseTracks(Guid128 target, std::string_view tagUid, std::string_view poseName, u32 poseIdx) {
    if (!target.isValid()) return;
    const std::string tagPath = "tag:" + std::string(tagUid) + ":" + std::string(poseName);
    const std::string idxPath = "morph." + std::to_string(poseIdx);
    auto it = std::remove_if(tracks_.begin(), tracks_.end(), [&](const AnimationTrack& tr) {
        if (tr.targetGuid != target || tr.channel != AnimChannelKind::CustomProperty) return false;
        if (tr.propertyPath == idxPath) return true;
        if (!poseName.empty() && (tr.propertyPath == tagPath ||
            (tagUid.empty() && tr.propertyPath.starts_with("tag:") && tr.propertyPath.ends_with(":" + std::string(poseName))))) return true;
        return false;
    });
    bool changed = (it != tracks_.end());
    if (changed) tracks_.erase(it, tracks_.end());
    // Shift higher legacy morph.<k> indices down by 1
    for (auto& tr : tracks_) {
        if (tr.targetGuid == target && tr.channel == AnimChannelKind::CustomProperty && tr.propertyPath.starts_with("morph.")) {
            const int idx = std::atoi(tr.propertyPath.c_str() + 6);
            if (idx > static_cast<int>(poseIdx)) {
                tr.propertyPath = "morph." + std::to_string(idx - 1);
                changed = true;
            }
        }
    }
    if (changed) ++revision_;
}

std::vector<anim::AxisKey> AnimationSystem::toAxisKeys(std::span<const Keyframe> keys) {
    std::vector<anim::AxisKey> out;
    out.reserve(keys.size());
    for (const auto& k : keys) {
        anim::AxisKey a{};
        a.frame = k.frame;
        a.value = k.value;
        a.mode = static_cast<u8>(toAnimMode(k.interp));
        a.autoTangent = k.autoTangent ? 1u : 0u;
        const bool emitIn  = k.hasInTangent || (!k.autoTangent && k.interp == InterpMode::CubicBezier);
        const bool emitOut = k.hasOutTangent || (!k.autoTangent && k.interp == InterpMode::CubicBezier);
        a.hasTin  = emitIn ? 1u : 0u;
        a.hasHin  = emitIn ? 1u : 0u;
        a.tin     = emitIn ? std::abs(k.inTangent.x) : 0.0;
        a.hin     = emitIn ? k.inTangent.y : 0.0;
        a.hasTout = emitOut ? 1u : 0u;
        a.hasHout = emitOut ? 1u : 0u;
        a.tout    = emitOut ? std::abs(k.outTangent.x) : 0.0;
        a.hout    = emitOut ? k.outTangent.y : 0.0;
        out.push_back(a);
    }
    return out;
}

std::vector<Keyframe> AnimationSystem::fromAxisKeys(std::span<const anim::AxisKey> keys) {
    std::vector<Keyframe> out;
    out.reserve(keys.size());
    for (const auto& a : keys) {
        Keyframe k{};
        k.frame = a.frame;
        k.value = a.value;
        k.interp = (a.mode == static_cast<u8>(anim::KeyMode::Step)) ? InterpMode::Step
                 : (a.mode == static_cast<u8>(anim::KeyMode::Hard) ? InterpMode::Linear : InterpMode::CubicBezier);
        k.autoTangent = (a.autoTangent != 0u);
        k.hasInTangent = (a.hasTin != 0u || a.hasHin != 0u);
        k.hasOutTangent = (a.hasTout != 0u || a.hasHout != 0u);
        k.inTangent = {a.hasTin ? -std::abs(a.tin) : 0.0, a.hasHin ? a.hin : 0.0};
        k.outTangent = {a.hasTout ? std::abs(a.tout) : 0.0, a.hasHout ? a.hout : 0.0};
        out.push_back(k);
    }
    return out;
}

bool AnimationSystem::insertChannelKeyDeCasteljauWithUndo(SceneStore& scene, Guid128 target, AnimChannelKind ch, f64 frame,
                                                          std::optional<f64> overrideVal, std::string_view propertyPath) {
    if (!target.isValid() || !std::isfinite(frame)) return false;
    AnimationTrack* tr = findTrack(target, ch, propertyPath);
    if (!tr || tr->keys.empty()) {
        return overrideVal.has_value() && setSingleChannelKeyWithUndo(scene, target, ch, frame, *overrideVal, propertyPath);
    }
    auto axisKeys = toAxisKeys(tr->keys);
    const bool inserted = editor::anim_edit::insertKeyDeCasteljau(axisKeys, frame, overrideVal);
    if (!inserted && !overrideVal.has_value()) return false;
    std::vector<AnimationTrack> beforeTracks = tracks_;
    tr->keys = fromAxisKeys(axisKeys);
    tr->recomputeAutoTangents();
    ++revision_;
    commitTrackHistory(scene, "Insert Channel Key", std::move(beforeTracks), tracks_);
    return true;
}

bool AnimationSystem::setSingleChannelKeyWithUndo(SceneStore& scene, Guid128 target, AnimChannelKind ch, f64 frame, f64 value, std::string_view propertyPath) {
    if (!target.isValid() || !std::isfinite(frame) || !std::isfinite(value)) return false;
    AuthoringRestorers restoreBefore;
    if (auto restore = captureUnkeyedAuthoring(scene, target, ch, propertyPath)) restoreBefore.push_back(std::move(restore));
    std::vector<AnimationTrack> beforeTracks = tracks_;
    const u64 beforeRevision = revision_;
    // Canonical index.html:15130: PSR channels default to Soft (CubicBezier), non-PSR attributes default to Hard (Linear)
    InterpMode defaultInterp = (static_cast<u8>(ch) <= 8u) ? InterpMode::CubicBezier : InterpMode::Linear;
    if (const AnimationTrack* existing = findTrack(target, ch, propertyPath)) {
        for (const auto& k : existing->keys) {
            if (std::abs(k.frame - frame) <= 0.25) { defaultInterp = k.interp; break; }
        }
    }
    setKey(target, ch, frame, value, defaultInterp, propertyPath);
    if (revision_ == beforeRevision) return true;
    commitTrackHistory(scene, "Set Channel Key", std::move(beforeTracks), tracks_, std::move(restoreBefore));
    return true;
}

bool AnimationSystem::setEntitiesPsrKeysWithUndo(SceneStore& scene, std::span<const EntityId> ids, f64 frame, InterpMode interp) {
    if (ids.empty() || !std::isfinite(frame)) return false;
    std::vector<AnimationTrack> beforeTracks = tracks_;
    AuthoringRestorers restoreBefore;
    const u64 beforeRevision = revision_;
    for (EntityId id : ids) {
        if (!id.isValid() || !scene.isAlive(id)) continue;
        const u32 slot = scene.toDense(id);
        const Guid128 guid = scene.guids()[slot];
        const Mat4d loc = scene.localFrames()[slot].millimetres();
        const Vec3d pos = loc.translationVec();
        const Vec3d rotDeg = Mat4d::extractEulerXYZ(loc) * (180.0 / kPiD);
        const Vec3d scl = loc.columnLengths();
        for (u8 c = 0; c <= static_cast<u8>(AnimChannelKind::ExtrudeDepth); ++c) {
            if (auto restore = captureUnkeyedAuthoring(scene, guid, static_cast<AnimChannelKind>(c)))
                restoreBefore.push_back(std::move(restore));
        }
        setKey(guid, AnimChannelKind::PosX, frame, pos.x, interp);
        setKey(guid, AnimChannelKind::PosY, frame, pos.y, interp);
        setKey(guid, AnimChannelKind::PosZ, frame, pos.z, interp);
        setKey(guid, AnimChannelKind::RotX, frame, rotDeg.x, interp);
        setKey(guid, AnimChannelKind::RotY, frame, rotDeg.y, interp);
        setKey(guid, AnimChannelKind::RotZ, frame, rotDeg.z, interp);
        setKey(guid, AnimChannelKind::SclX, frame, scl.x, interp);
        setKey(guid, AnimChannelKind::SclY, frame, scl.y, interp);
        setKey(guid, AnimChannelKind::SclZ, frame, scl.z, interp);
        if (const LightParams* lp = scene.lightParams(id)) {
            setKey(guid, AnimChannelKind::LightIntensity, frame, lp->percent(), InterpMode::Linear);
        }
        if (const cad::ExtrudeParams* ep = scene.extrudeParams(id)) {
            setKey(guid, AnimChannelKind::ExtrudeDepth, frame, ep->depth, InterpMode::Linear);
        }
    }
    if (revision_ == beforeRevision) return true;
    commitTrackHistory(scene, "Set Keyframe", std::move(beforeTracks), tracks_, std::move(restoreBefore));
    return true;
}

bool AnimationSystem::deleteSingleChannelKeyWithUndo(SceneStore& scene, Guid128 target, AnimChannelKind ch, f64 frame, std::string_view propertyPath) {
    if (!target.isValid()) return false;
    std::vector<AnimationTrack> beforeTracks = tracks_;
    if (!removeKey(target, ch, frame, 0.25, propertyPath)) return false;
    AuthoringRestorers restoreAfter;
    if (auto restore = captureUnkeyedAuthoring(scene, target, ch, propertyPath)) restoreAfter.push_back(std::move(restore));
    commitTrackHistory(scene, "Delete Channel Key", std::move(beforeTracks), tracks_, {}, std::move(restoreAfter));
    return true;
}

bool AnimationSystem::setEntityPsrKeysWithUndo(SceneStore& scene, EntityId id, f64 frame, InterpMode interp) {
    if (!id.isValid() || !scene.isAlive(id) || !std::isfinite(frame)) return false;
    const u32 slot = scene.toDense(id);
    const Guid128 guid = scene.guids()[slot];
    const Mat4d loc = scene.localFrames()[slot].millimetres();
    const Vec3d pos = loc.translationVec();
    const Vec3d rotDeg = Mat4d::extractEulerXYZ(loc) * (180.0 / kPiD);
    const Vec3d scl = loc.columnLengths();

    std::vector<AnimationTrack> beforeTracks = tracks_;
    AuthoringRestorers restoreBefore;
    for (u8 c = 0; c <= static_cast<u8>(AnimChannelKind::ExtrudeDepth); ++c) {
        if (auto restore = captureUnkeyedAuthoring(scene, guid, static_cast<AnimChannelKind>(c)))
            restoreBefore.push_back(std::move(restore));
    }
    const u64 beforeRevision = revision_;

    setKey(guid, AnimChannelKind::PosX, frame, pos.x, interp);
    setKey(guid, AnimChannelKind::PosY, frame, pos.y, interp);
    setKey(guid, AnimChannelKind::PosZ, frame, pos.z, interp);
    setKey(guid, AnimChannelKind::RotX, frame, rotDeg.x, interp);
    setKey(guid, AnimChannelKind::RotY, frame, rotDeg.y, interp);
    setKey(guid, AnimChannelKind::RotZ, frame, rotDeg.z, interp);
    setKey(guid, AnimChannelKind::SclX, frame, scl.x, interp);
    setKey(guid, AnimChannelKind::SclY, frame, scl.y, interp);
    setKey(guid, AnimChannelKind::SclZ, frame, scl.z, interp);

    if (const LightParams* lp = scene.lightParams(id)) {
        setKey(guid, AnimChannelKind::LightIntensity, frame, lp->percent(), interp);
    }
    if (const cad::ExtrudeParams* ep = scene.extrudeParams(id)) {
        setKey(guid, AnimChannelKind::ExtrudeDepth, frame, ep->depth, interp);
    }

    if (revision_ == beforeRevision) return true;
    commitTrackHistory(scene, "Set Keyframe", std::move(beforeTracks), tracks_, std::move(restoreBefore));
    return true;
}

bool AnimationSystem::deleteEntityKeysAtFrameWithUndo(SceneStore& scene, EntityId id, f64 frame) {
    if (!id.isValid() || !scene.isAlive(id)) return false;
    const Guid128 guid = scene.guids()[scene.toDense(id)];
    std::vector<AnimationTrack> beforeTracks = tracks_;
    std::vector<PointDeformTrack> beforePoints = pointTracks_;
    PointBindingMap beforeBindings = pointBindings_;

    struct TargetChan {
        AnimChannelKind ch;
        std::string     path;
    };
    std::vector<TargetChan> targets;
    for (const auto& tr : tracks_) {
        if (tr.targetGuid == guid) targets.push_back({tr.channel, tr.propertyPath});
    }

    bool anyRemoved = false;
    AuthoringRestorers restoreAfter;
    for (const auto& tc : targets) {
        if (removeKey(guid, tc.ch, frame, 0.25, tc.path)) {
            anyRemoved = true;
            if (auto restore = captureUnkeyedAuthoring(scene, guid, tc.ch, tc.path))
                restoreAfter.push_back(std::move(restore));
        }
    }
    bool removedPoint = false;
    for (auto it = pointTracks_.begin(); it != pointTracks_.end();) {
        if (it->targetGuid != guid) { ++it; continue; }
        auto kit = std::remove_if(it->keys.begin(), it->keys.end(),
            [frame](const PointDeformKey& k) { return std::abs(k.frame - frame) <= 0.25; });
        if (kit != it->keys.end()) {
            it->keys.erase(kit, it->keys.end());
            removedPoint = true;
            anyRemoved = true;
            ++revision_;
        }
        if (it->keys.empty()) {
            pointBindings_.erase(guid);
            it = pointTracks_.erase(it);
        } else {
            ++it;
        }
    }
    if (!anyRemoved) return false;

    commitTrackHistory(scene, "Delete Keyframe", std::move(beforeTracks), tracks_, {}, std::move(restoreAfter),
                       removedPoint, removedPoint ? std::move(beforePoints) : std::vector<PointDeformTrack>{},
                       removedPoint ? pointTracks_ : std::vector<PointDeformTrack>{},
                       removedPoint ? std::move(beforeBindings) : PointBindingMap{},
                       removedPoint ? pointBindings_ : PointBindingMap{});
    return true;
}

bool AnimationSystem::evaluateIntoScene(SceneStore& scene, f64 frame,
                                        const std::unordered_set<Guid128, Guid128Hash>* skipGuids) {
    if (tracks_.empty() || !std::isfinite(frame)) return false;
    struct ScopedAnimEval {
        SceneStore& s;
        explicit ScopedAnimEval(SceneStore& ref) : s(ref) { s.setEvaluatingAnimation(true); }
        ~ScopedAnimEval() { s.setEvaluatingAnimation(false); }
    } evalGuard(scene);
    if (!skipGuids) scene.clearManualAnimOverrides();
    std::unordered_map<u32, PsrEval> psrByEntityRaw;
    // Imported clips have one tag track per pose. Index aliases once per
    // owner in this evaluation, preserving the first matching name or ID.
    std::unordered_map<const MorphTag*, MorphTag::PoseIndex> poseIndices;
    bool anyMutated = false;

    for (const auto& tr : tracks_) {
        if (tr.keys.empty()) continue;
        if (skipGuids && skipGuids->contains(tr.targetGuid)) continue;
        const f64 val = tr.evaluate(frame);

        if ((tr.channel >= AnimChannelKind::MatHue && tr.channel <= AnimChannelKind::MatOpac) ||
            (tr.channel == AnimChannelKind::CustomProperty && tr.propertyPath.starts_with("mat."))) {
            const u32 mid = scene.findMaterialByGuid(tr.targetGuid);
            if (mid < scene.materials().size() && !scene.isDefaultMaterial(mid)) {
                MaterialRecord m = scene.materials()[mid];
                if (tr.channel == AnimChannelKind::MatHue)          m.h         = std::fmod(std::fmod(val, 360.0) + 360.0, 360.0);
                else if (tr.channel == AnimChannelKind::MatRough)   m.rough     = std::clamp(val, 0.0, 100.0);
                else if (tr.channel == AnimChannelKind::MatMetal)   m.metal     = std::clamp(val, 0.0, 100.0);
                else if (tr.channel == AnimChannelKind::MatOpac)    m.opac      = std::clamp(val, 0.0, 100.0);
                else {
                    const auto field = MaterialRecord::scalar(std::string_view(tr.propertyPath).substr(4));
                    if (!field.member) continue;
                    m.*field.member = std::clamp(val, field.min, field.max);
                }
                scene.updateMaterial(mid, m);
                anyMutated = true;
            }
            continue;
        }

        const EntityId eid = scene.findByGuid(tr.targetGuid);
        if (!eid.isValid() || !scene.isAlive(eid)) continue;

        if (tr.channel == AnimChannelKind::LightIntensity) {
            if (const LightParams* lp = scene.lightParams(eid)) {
                LightParams next = *lp;
                if (!next.setPercent(std::clamp(val, 0.0, maxLightPercent))) continue;
                scene.setLightParams(eid, next, false);
                anyMutated = true;
            }
            continue;
        }
        if (tr.channel == AnimChannelKind::ExtrudeDepth) {
            if (const cad::ExtrudeParams* ep = scene.extrudeParams(eid)) {
                cad::ExtrudeParams next = *ep;
                next.depth = val;
                scene.setExtrudeParams(eid, next, false);
                anyMutated = true;
            }
            continue;
        }
        if (tr.channel == AnimChannelKind::CustomProperty && !tr.propertyPath.empty()) {
            const std::string_view p = tr.propertyPath;
            // Discrete Step-hold helper for boolean/enum tracks (canonical index.html:15224,15230)
            auto evalDiscrete = [&]() -> f64 {
                if (tr.keys.empty()) return val;
                if (frame <= tr.keys.front().frame) return tr.keys.front().value;
                for (size_t ki = tr.keys.size(); ki-- > 0;) {
                    if (tr.keys[ki].frame <= frame + 1e-9) return tr.keys[ki].value;
                }
                return tr.keys.front().value;
            };
            if (p.starts_with("morph.")) {
                if (MorphTag* mt = scene.morphTag(eid)) {
                    if (mt->setPoseWeight(mt->poseForTrack(p), val)) {
                        scene.markCadDirty();
                        anyMutated = true;
                    }
                }
            } else if (p.starts_with("tag:")) {
                const size_t c1 = p.find(':', 4);
                if (c1 != std::string_view::npos) {
                    const std::string_view tagUid = p.substr(4, c1 - 4);
                    const std::string_view poseName = p.substr(c1 + 1);
                    if (MorphTag* mt = scene.morphTag(eid)) {
                        if (tagUid.empty() || mt->uid.empty() || mt->uid == tagUid) {
                            auto [entry, first] = poseIndices.try_emplace(mt);
                            auto& index = entry->second;
                            if (first) index = mt->indexPoses();
                            const auto pose = index.find(poseName);
                            if (pose != index.end() && mt->setPoseWeight(pose->second, val)) {
                                scene.markCadDirty();
                                anyMutated = true;
                            }
                        }
                    }
                }
            } else if (p == "camera.fov") {
                if (const CameraParams* cp = scene.cameraParams(eid); cp && validFovDeg(val)) {
                    CameraParams next = *cp; next.fovDeg = val;
                    scene.setCameraParams(eid, next, false);
                    anyMutated = true;
                }
            } else if (p == "camera.samples" || p == "param:samples") {
                if (const CameraParams* cp = scene.cameraParams(eid)) {
                    CameraParams next = *cp; next.samples = CameraParams::clampSamples(val);
                    scene.setCameraParams(eid, next, false);
                    anyMutated = true;
                }
            } else if (p == "camera.resX" || p == "param:resolution x") {
                if (const CameraParams* cp = scene.cameraParams(eid)) {
                    CameraParams next = *cp; next.resX = CameraParams::clampSamples(val);
                    scene.setCameraParams(eid, next, false);
                    anyMutated = true;
                }
            } else if (p == "camera.resY" || p == "param:resolution y") {
                if (const CameraParams* cp = scene.cameraParams(eid)) {
                    CameraParams next = *cp; next.resY = CameraParams::clampSamples(val);
                    scene.setCameraParams(eid, next, false);
                    anyMutated = true;
                }
            } else if (p == "camera.environment" || p == "param:environment") {
                if (const CameraParams* cp = scene.cameraParams(eid)) {
                    static constexpr const char* kEnvs[3] = {"off", "default", "image"};
                    const int idx = std::clamp(static_cast<int>(std::round(evalDiscrete())), 0, 2);
                    CameraParams next = *cp; next.environment = kEnvs[idx];
                    scene.setCameraParams(eid, next, false);
                    anyMutated = true;
                }
            } else if (p == "symmetry.x" || p == "symmetry.y" || p == "symmetry.z" ||
                       p == "param:X" || p == "param:Y" || p == "param:Z") {
                if (const SymmetryParams* sp = scene.symmetryParams(eid)) {
                    SymmetryParams next = *sp;
                    const bool b = evalDiscrete() >= 0.5;
                    if (p == "symmetry.x" || p == "param:X") next.axisX = b;
                    else if (p == "symmetry.y" || p == "param:Y") next.axisY = b;
                    else next.axisZ = b;
                    scene.setSymmetryParams(eid, next, false);
                    anyMutated = true;
                }
            } else if (p == "plant.growth" || p == "plant.day" || p == "plant.density") {
                if (const plants::PlantParams* pp = scene.plantParams(eid)) {
                    plants::PlantParams next = *pp;
                    if (p == "plant.growth")       next.growth    = std::clamp(val, 0.0, 100.0);
                    else if (p == "plant.day")     next.dayOfYear = std::clamp(std::round(val), 1.0, 365.0);
                    else                           next.density   = std::clamp(val, 0.0, 100.0);
                    if (!plants::plantExpansionFits(next)) continue;
                    scene.setPlantParams(eid, next, false);
                    anyMutated = true;
                }
            } else if (p == "lathe.angle") {
                if (const cad::LatheParams* lp = scene.latheParams(eid)) {
                    cad::LatheParams next = *lp; next.angleDeg = std::clamp(val, 0.0, 360.0);
                    scene.setLatheParams(eid, next, false);
                    anyMutated = true;
                }
            } else if (p == "extrude.depth" || p == "extrude.bevel" || p == "extrude.startBevel" || p == "extrude.endBevel") {
                if (const cad::ExtrudeParams* ep = scene.extrudeParams(eid)) {
                    cad::ExtrudeParams next = *ep;
                    if (p == "extrude.depth") next.depth = val;
                    else if (p == "extrude.startBevel") next.startBevelSize = std::max(0.0, val);
                    else if (p == "extrude.endBevel") next.endBevelSize = std::max(0.0, val);
                    else { next.bevelSize = std::max(0.0, val); next.startBevelSize = next.endBevelSize = next.bevelSize; }
                    scene.setExtrudeParams(eid, next, false);
                    anyMutated = true;
                }
            } else if (p == "unite.smoothing" || p == "param:smoothing") {
                if (const cad::UniteParams* up = scene.uniteParams(eid)) {
                    const f64 mm = p == "unite.smoothing" ? val * 1000.0 : val;
                    if (!std::isfinite(mm)) continue;
                    cad::UniteParams next = *up; next.smoothingMm = std::max(0.0, mm);
                    scene.setUniteParams(eid, next, false);
                    anyMutated = true;
                }
            } else if (p == "cloner.radius" || p == "cloner.angle" || p == "cloner.splineStep" || p == "cloner.splineOffset") {
                if (const ClonerParams* cp = scene.clonerParams(eid)) {
                    ClonerParams next = *cp;
                    if (p == "cloner.radius")            next.radius = std::max(0.0, val);
                    else if (p == "cloner.angle")        next.endAngleDeg = val;
                    else if (p == "cloner.splineStep")   next.splineStep = std::max(kClonerMinStep, val);
                    else                                 next.splineOffset = val;
                    scene.setClonerParams(eid, next, false);
                    anyMutated = true;
                }
            } else if (p == "param:size x" || p == "param:size y" || p == "param:size z") {
                if (const parametric::ParamSolidDesc* ps = scene.paramSolidDesc(eid); ps && ps->shape == SplineShapeType::Cube) {
                    const f64 mm = std::max(0.0, val);
                    const f64 mVal = mm * 0.001;
                    parametric::ParamSolidDesc next = *ps;
                    if (p == "param:size x") { next.sizeX = mVal; next.exactSizeX.record(mm, mVal); }
                    else if (p == "param:size y") { next.sizeY = mVal; next.exactSizeY.record(mm, mVal); }
                    else { next.sizeZ = mVal; next.exactSizeZ.record(mm, mVal); }
                    scene.setParamSolidDesc(eid, next, false);
                    scene.markCadDirty();
                    anyMutated = true;
                }
            } else if (p == "light.intensity" || p == "light.radius" || p == "light.temperatureK" ||
                       p == "param:angular size" || p == "param:temperature K") {
                if (const LightParams* lp = scene.lightParams(eid)) {
                    LightParams next = *lp;
                    if (p == "light.intensity")      next.intensity = std::clamp(val, 0.0, maxLightIntensity);
                    else if (p == "light.radius" || p == "param:angular size") next.radius    = std::clamp(val, 0.0, LightParams::maxRadius(next.kind));
                    else {
                        next.temperatureK = static_cast<f32>(std::clamp(val, 1000.0, 40000.0));
                        next.color = kelvinToLinearRgb(next.temperatureK);
                    }
                    scene.setLightParams(eid, next, false);
                    anyMutated = true;
                }
            }
            continue;
        }

        const u8 bit = static_cast<u8>(tr.channel);
        if (bit <= 8u) {
            if (!std::isfinite(val)) continue;
            auto& pe = psrByEntityRaw[eid.raw];
            setPsrValue(pe, scene.localFrames()[scene.toDense(eid)], tr.channel, val);
        }
    }

    for (const auto& [raw, pe] : psrByEntityRaw) {
        const EntityId eid{raw};
        if (!scene.isAlive(eid)) continue;
        const auto& local = scene.localFrames()[scene.toDense(eid)];
        const SceneFrame nextLocal = psrFrame(local, pe);
        if (!nextLocal.finite()) continue;
        scene.setLocalTransform(eid, nextLocal);
        anyMutated = true;
    }

    return anyMutated;
}

bool AnimationSystem::evaluatePointDeforms(SceneStore& scene,
                                           std::vector<CanonicalMesh>& meshes,
                                           f64 frame,
                                           std::vector<u32>* outRebuiltMeshes) {
    if (!std::isfinite(frame)) return false;
    if (pointTracks_.empty()) { pointBindings_.clear(); return false; }
    for (auto& [target, binding] : pointBindings_) binding.visited = false;
    bool anyChanged = false;
    std::vector<Vec3f> evalPos;
    for (const auto& pt : pointTracks_) {
        const EntityId eid = scene.findByGuid(pt.targetGuid);
        if (!eid.isValid() || !scene.isAlive(eid)) continue;
        auto bindingIt = pointBindings_.find(pt.targetGuid);
        if (!pt.isSpline && bindingIt != pointBindings_.end()) bindingIt->second.visited = true;
        if (!pt.evaluate(frame, evalPos)) continue;
        if (pt.isSpline) {
            if (SplineNodeData* sd = scene.splineDataMut(eid); sd && sd->cage.vertices.size() == evalPos.size()) {
                for (size_t i = 0; i < evalPos.size(); ++i) {
                    sd->cage.vertices[i].pos = {evalPos[i].x, evalPos[i].y, evalPos[i].z};
                }
                scene.markCadDirty();
                anyChanged = true;
            }
        } else {
            const u32 slot = scene.toDense(eid);
            u32 mIdx = scene.meshIndices()[slot];
            if (mIdx >= meshes.size()) continue;
            {
                const CanonicalMesh& probe = meshes[mIdx];
                if (probe.indices.size() % 3 != 0 ||
                    std::any_of(probe.indices.begin(), probe.indices.end(), [&](u32 i) { return i >= probe.positions.size(); })) continue;
                if (bindingIt == pointBindings_.end()) {
                    // The public key API addresses the vertex order at first
                    // application. Never guess lost provenance by proximity welding.
                    if (probe.positions.size() != evalPos.size()) continue;
                    PointDeformBinding binding;
                    binding.meshIndex = mIdx;
                    binding.keyCount = evalPos.size();
                    binding.aliasToKey.resize(evalPos.size());
                    std::iota(binding.aliasToKey.begin(), binding.aliasToKey.end(), 0u);
                    binding.publishedIndices = probe.indices;
                    binding.geometryProvenanceId = probe.provenanceId;
                    binding.restAliasToKey = binding.aliasToKey;
                    binding.restIndices = binding.publishedIndices;
                    binding.visited = true;
                    bindingIt = pointBindings_.emplace(pt.targetGuid, std::move(binding)).first;
                }
            }
            auto& binding = bindingIt->second;
            // A topology edit must supply its own point remapping; equal vertex
            // counts alone cannot certify identity. Allow lineage-verified rebinding
            // when Undo restores an earlier COW ancestor slot sharing the same provenanceId.
            if (binding.keyCount != evalPos.size()) continue;
            if (binding.meshIndex != mIdx) {
                const CanonicalMesh& probe = meshes[mIdx];
                const bool sameLineage = (binding.geometryProvenanceId != 0u &&
                                          probe.provenanceId == binding.geometryProvenanceId);
                if (!sameLineage) continue;
                if (binding.aliasToKey.size() == probe.positions.size() &&
                    binding.publishedIndices == probe.indices) {
                    binding.meshIndex = mIdx;
                } else if (binding.restAliasToKey.size() == probe.positions.size() &&
                           binding.restIndices == probe.indices) {
                    binding.meshIndex = mIdx;
                    binding.aliasToKey = binding.restAliasToKey;
                    binding.publishedIndices = binding.restIndices;
                } else {
                    continue;
                }
            } else if (binding.aliasToKey.size() != meshes[mIdx].positions.size() ||
                       binding.publishedIndices != meshes[mIdx].indices) {
                continue;
            }

            // COW-allocate a private slot if shared by another entity or leased by Undo/Redo history.
            u32 slotUsers = 0u;
            for (u32 si = 0u; si < scene.count(); ++si) {
                if (scene.meshIndices()[si] == mIdx) ++slotUsers;
            }
            if (slotUsers > 1u || scene.isMeshSlotReferencedInHistory(mIdx, scene.guids()[slot])) {
                const u32 newIdx = static_cast<u32>(meshes.size());
                meshes.push_back(meshes[mIdx]);
                mIdx = newIdx;
                binding.meshIndex = newIdx;
            }
            CanonicalMesh& cm = meshes[mIdx];

            const bool hasUv = cm.uvs.size() == cm.positions.size();
            const bool hasFlags = cm.vertexEdgeFlags.size() == cm.positions.size();
            const bool hasWeights = cm.vertexSoftWeights.size() == cm.positions.size();
            std::vector<u32> logicalCorners(cm.indices.size());
            std::vector<Vec2f> cornerUvs(hasUv ? cm.indices.size() : 0);
            for (size_t i = 0; i < cm.indices.size(); ++i) {
                logicalCorners[i] = binding.aliasToKey[cm.indices[i]];
                if (hasUv) cornerUvs[i] = cm.uvs[cm.indices[i]];
            }
            CanonicalMesh posed;
            posed.creaseAngleDeg = cm.creaseAngleDeg;
            posed.positions = evalPos;
            posed.indices = logicalCorners;
            posed.computeCreaseNormals(cornerUvs);
            std::vector<u32> aliasToKey(posed.positions.size(), kInvalidU32);
            if (hasFlags) posed.vertexEdgeFlags.resize(posed.positions.size());
            if (hasWeights) posed.vertexSoftWeights.resize(posed.positions.size());
            if (hasUv) posed.uvs.resize(posed.positions.size());

            // Preserve exact corner metadata even if a smooth pose rejoins
            // aliases with different UVs, edge hints or soft-selection weights.
            const size_t baseCount = posed.positions.size();
            std::vector<bool> assigned(baseCount, false);
            std::unordered_map<PointAliasAttributes, u32, PointAliasAttributesHash> attributes;
            const bool hasAttributes = hasUv || hasFlags || hasWeights;
            if (hasAttributes) attributes.reserve(baseCount);
            for (size_t i = 0; i < posed.indices.size(); ++i) {
                const u32 oldAlias = cm.indices[i], base = posed.indices[i];
                u32 alias = base;
                const PointAliasAttributes key{base,
                    hasFlags ? cm.vertexEdgeFlags[oldAlias] : 0u,
                    hasWeights ? std::bit_cast<u32>(cm.vertexSoftWeights[oldAlias]) : 0u,
                    hasUv ? std::bit_cast<u32>(cornerUvs[i].x) : 0u,
                    hasUv ? std::bit_cast<u32>(cornerUvs[i].y) : 0u};
                if (hasAttributes) {
                    const auto found = attributes.find(key);
                    if (found != attributes.end()) alias = found->second;
                    else {
                        if (assigned[base]) {
                            alias = static_cast<u32>(posed.positions.size());
                            posed.positions.push_back(posed.positions[base]);
                            posed.normals.push_back(posed.normals[base]);
                            if (hasUv) posed.uvs.emplace_back();
                            if (hasFlags) posed.vertexEdgeFlags.push_back(0u);
                            if (hasWeights) posed.vertexSoftWeights.push_back(0.0f);
                            aliasToKey.push_back(kInvalidU32);
                        }
                        assigned[base] = true;
                        attributes.emplace(key, alias);
                    }
                }
                aliasToKey[alias] = logicalCorners[i];
                posed.indices[i] = alias;
                if (hasUv) posed.uvs[alias] = cornerUvs[i];
                if (hasFlags) posed.vertexEdgeFlags[alias] = cm.vertexEdgeFlags[oldAlias];
                if (hasWeights) posed.vertexSoftWeights[alias] = cm.vertexSoftWeights[oldAlias];
            }

            // Crease rebuilding visits faces only; retain authored isolated
            // points as well, including the point-only (no faces) case.
            std::vector<bool> represented(evalPos.size(), false);
            for (u32 key : aliasToKey) if (key != kInvalidU32) represented[key] = true;
            for (size_t oldAlias = 0; oldAlias < binding.aliasToKey.size(); ++oldAlias) {
                const u32 key = binding.aliasToKey[oldAlias];
                if (represented[key]) continue;
                u32 alias;
                if (posed.indices.empty()) {
                    alias = key;
                    aliasToKey[alias] = key;
                } else {
                    alias = static_cast<u32>(posed.positions.size());
                    posed.positions.push_back(evalPos[key]);
                    posed.normals.push_back({0.0f, 1.0f, 0.0f});
                    aliasToKey.push_back(key);
                    if (hasUv) posed.uvs.emplace_back();
                    if (hasFlags) posed.vertexEdgeFlags.push_back(0u);
                    if (hasWeights) posed.vertexSoftWeights.push_back(0.0f);
                }
                if (hasUv) posed.uvs[alias] = cm.uvs[oldAlias];
                if (hasFlags) posed.vertexEdgeFlags[alias] = cm.vertexEdgeFlags[oldAlias];
                if (hasWeights) posed.vertexSoftWeights[alias] = cm.vertexSoftWeights[oldAlias];
                represented[key] = true;
            }
            posed.recomputeBounds();
            binding.aliasToKey = std::move(aliasToKey);
            binding.publishedIndices = posed.indices;
            cm.positions = std::move(posed.positions);
            cm.normals = std::move(posed.normals);
            cm.indices = std::move(posed.indices);
            if (hasUv) cm.uvs = std::move(posed.uvs);
            if (hasFlags) cm.vertexEdgeFlags = std::move(posed.vertexEdgeFlags);
            if (hasWeights) cm.vertexSoftWeights = std::move(posed.vertexSoftWeights);
            cm.bounds = posed.bounds;
            cm.sphere = posed.sphere;
            scene.setMeshIndex(eid, mIdx, cm.sphere);
            if (outRebuiltMeshes) outRebuiltMeshes->push_back(mIdx);
            anyChanged = true;
        }
    }
    std::erase_if(pointBindings_, [](const auto& entry) { return !entry.second.visited; });
    return anyChanged;
}

void AnimationSystem::scrub(SceneStore& scene, f64 targetFrame, bool snapToInteger) {
    using namespace editor::anim_edit;
    auto clock = makeTimelineClock(timeline_, scene.hasActiveMorphEditSession());
    PhysicsClockAction action;
    if (planScrub(clock, targetFrame, snapToInteger, action) != Status::Ok) return;
    resetPlaybackClock();
    writeTimelineClock(timeline_, clock);
    if (action == PhysicsClockAction::ResetAtZero) scene.restoreAllSplinePhysicsToRest();
    evaluateIntoScene(scene, clock.currentFrame);
}

bool AnimationSystem::advancePlayback(SceneStore& scene, f64 dtSec) {
    lastAdvanceWrappedLoop_ = false;
    lastAdvanceSteppedFrame_ = false;
    lastAdvancePhysicsAction_ = 0u;
    if (!timeline_.playing || !std::isfinite(dtSec) || !std::isfinite(timeline_.fps) || timeline_.fps <= 0.0 ||
        !std::isfinite(timeline_.startFrame) || !std::isfinite(timeline_.endFrame) ||
        !std::isfinite(timeline_.currentFrame) || timeline_.endFrame < timeline_.startFrame) return false;
    auto clock = editor::anim_edit::makeTimelineClock(timeline_, scene.hasActiveMorphEditSession(), playbackAccumSec_);
    editor::anim_edit::PhysicsClockAction physAction = editor::anim_edit::PhysicsClockAction::None;
    const bool stepped = editor::anim_edit::advancePlaybackStep(clock, dtSec, physAction);
    playbackAccumSec_ = clock.accumSec;
    editor::anim_edit::writeTimelineClock(timeline_, clock);
    lastAdvanceWrappedLoop_ = (clock.flags & editor::anim_edit::kClockWrappedLoop) != 0u;
    lastAdvanceSteppedFrame_ = (clock.flags & editor::anim_edit::kClockSteppedFrame) != 0u;
    lastAdvancePhysicsAction_ = static_cast<u8>(physAction);
    if (!stepped) return false;
    return evaluateIntoScene(scene, timeline_.currentFrame);
}

u64 AnimationSystem::entityTrackFingerprint(Guid128 target, f64 frame) const {
    u64 h = 14695981039346656037ull;
    auto mix = [&](u64 v) {
        h ^= v;
        h *= 1099511628211ull;
    };
    auto mixF64 = [&](f64 d) {
        if (d == 0.0) d = 0.0;
        u64 bits = 0;
        std::memcpy(&bits, &d, sizeof(bits));
        mix(bits);
    };
    mixF64(frame);
    for (const auto& tr : tracks_) {
        if (tr.targetGuid != target) continue;
        mix(static_cast<u64>(tr.channel));
        for (unsigned char c : tr.propertyPath) mix(c);
        mix(0xFFu);
        mix(static_cast<u64>(tr.keys.size()));
        for (const auto& k : tr.keys) {
            mixF64(k.frame);
            mixF64(k.value);
            mix(static_cast<u64>(k.interp));
            mix(k.autoTangent ? 1u : 0u);
            mixF64(k.inTangent.x);
            mixF64(k.inTangent.y);
            mixF64(k.outTangent.x);
            mixF64(k.outTangent.y);
        }
    }
    return h;
}

namespace {

// Build the transform path once for all curve samples. The scene owns both
// frames and tracks for the duration of this synchronous read.
struct MotionPath {
    struct Node {
        const SceneFrame* local;
        const AnimationTrack* channels[9]{};
    };
    std::vector<Node> nodes;
    f64 first = std::numeric_limits<f64>::infinity();
    f64 last = -std::numeric_limits<f64>::infinity();

    MotionPath(const SceneStore& scene, EntityId id, std::span<const AnimationTrack> tracks) {
        if (!id.isValid() || !scene.isAlive(id)) return;
        const Guid128 owner = scene.guids()[scene.toDense(id)];
        std::unordered_map<Guid128, size_t, Guid128Hash> ancestors;
        for (auto cur = id; cur.isValid() && scene.isAlive(cur); cur = scene.transformParentOf(cur)) {
            if (nodes.size() == scene.count()) { nodes.clear(); return; }
            const u32 slot = scene.toDense(cur);
            if (cur != id) ancestors.emplace(scene.guids()[slot], nodes.size());
            nodes.push_back({&scene.localFrames()[slot]});
        }
        for (const auto& tr : tracks) {
            const u8 axis = static_cast<u8>(tr.channel);
            if (axis > 8 || tr.keys.empty()) continue;
            size_t index = 0;
            if (tr.targetGuid != owner) {
                if (ancestors.empty()) continue;
                const auto it = ancestors.find(tr.targetGuid);
                if (it == ancestors.end()) continue;
                index = it->second;
            }
            nodes[index].channels[axis] = &tr;
            first = std::min(first, tr.keys.front().frame);
            last = std::max(last, tr.keys.back().frame);
        }
    }

    Mat4d worldMm(f64 frame) const {
        Mat4d acc = Mat4d::identity();
        for (auto it = nodes.rbegin(); it != nodes.rend(); ++it) {
            PsrEval pe;
            for (const auto* tr : it->channels)
                if (tr) setPsrValue(pe, *it->local, tr->channel, tr->evaluate(frame));
            const auto local = it->local->millimetres();
            acc = Mat4d::mulAffine(acc, pe.mask ? applyPsrValues(local, pe) : local);
        }
        return acc;
    }
};

} // namespace

std::vector<SceneStore::TimedTransform> SceneStore::sampleWorldTransforms(
        std::span<const EntityId> owners, f64 frame) const {
    return queryWorldTransforms(owners, frame);
}

std::vector<SceneStore::TimedTransform> SceneStore::queryWorldTransforms(
        std::span<const EntityId> owners, std::optional<f64> frame) const {
    if (owners.empty() || owners.size() > count() || (frame && !std::isfinite(*frame))) return {};
    TargetGraph graph;
    graph.requested = owners;
    if (!readTargetGraph(graph, true)) return {};

    std::vector<editor::anim_edit::TimedGraphNode> nodes(graph.rows.size());
    std::unordered_map<Guid128, u32, Guid128Hash> guidToNode;
    guidToNode.reserve(graph.rows.size() * 2u + 1u);
    for (u32 i = 0; i < graph.rows.size(); ++i) {
        const u32 s = handles_.toDense(graph.owners[i]);
        auto& nd = nodes[i];
        nd.parent = graph.rows[i].parent;
        nd.targetSlot = graph.rows[i].object;
        nd.flags = (kinds_[s] == EntityKind::Camera) ? editor::anim_edit::kGraphNodeCamera : 0u;
        nd.localMm = localTransforms_[s].millimetres();
        nd.pivotMm = localPivots_[s].millimetres();
        guidToNode.emplace(guids_[s], i);
    }

    std::vector<std::vector<anim::AxisKey>> axisStorage;
    std::vector<editor::anim_edit::TimedGraphAxisTrack> trackRefs;
    if (frame.has_value()) {
        const auto& tracks = animation_.tracks();
        axisStorage.reserve(tracks.size());
        trackRefs.reserve(tracks.size());
        for (const auto& tr : tracks) {
            if (tr.channel > AnimChannelKind::SclZ || tr.keys.empty()) continue;
            const auto it = guidToNode.find(tr.targetGuid);
            if (it == guidToNode.end()) continue;
            axisStorage.push_back(AnimationSystem::toAxisKeys(tr.keys));
            editor::anim_edit::TimedGraphAxisTrack ref{};
            ref.nodeSlot = it->second;
            ref.psrAxis = static_cast<u8>(tr.channel);
            ref.kind = anim::TrackKind::Number;
            trackRefs.push_back(ref);
        }
        for (size_t i = 0; i < trackRefs.size(); ++i) {
            trackRefs[i].keys = axisStorage[i];
        }
    }

    editor::anim_edit::TimedGraphRequest req{};
    req.mode = editor::anim_edit::TimedGraphMode::SampleTransforms;
    req.morphEditActive = false;
    req.fps = 1.0;
    req.timeSecOrFrame = frame.value_or(0.0);
    req.startFrame = 0.0;
    req.endFrame = std::max(animation_.timeline().endFrame, req.timeSecOrFrame);
    req.nodes = nodes;
    req.requestedSlots = graph.requestedRows;
    req.tracks = trackRefs;

    editor::anim_edit::TimedGraphResult out{};
    if (editor::anim_edit::evaluateTimedGraph(req, out) != editor::anim_edit::Status::Ok ||
        out.worldsMm.size() != owners.size()) {
        return {};
    }

    std::vector<TimedTransform> samples;
    samples.reserve(owners.size());
    for (size_t i = 0; i < owners.size(); ++i) {
        const u32 s = handles_.toDense(owners[i]);
        const SceneFrame world = SceneFrame::fromMm(out.worldsMm[i]);
        if (!world.finite()) return {};
        samples.push_back({guids_[s], world});
    }
    return samples;
}

bool SceneStore::sampleTimedTrajectory(EntityId owner,
                                       std::optional<f64> queryFrame,
                                       u32 sampleCount,
                                       editor::anim_edit::TimedGraphResult& out,
                                       std::string* outError) const {
    out = {};
    if (!owner.isValid() || !isAlive(owner)) {
        if (outError) *outError = "Entity not alive";
        return false;
    }
    TargetGraph graph;
    EntityId reqList[1]{owner};
    graph.requested = reqList;
    if (!readTargetGraph(graph, true) || graph.requestedRows.size() != 1u) {
        if (outError) *outError = "Transform dependency cycle";
        return false;
    }
    std::vector<editor::anim_edit::TimedGraphNode> nodes(graph.rows.size());
    std::unordered_map<Guid128, u32, Guid128Hash> guidToNode;
    guidToNode.reserve(graph.rows.size() * 2u + 1u);
    for (u32 i = 0; i < graph.rows.size(); ++i) {
        const u32 s = handles_.toDense(graph.owners[i]);
        auto& nd = nodes[i];
        nd.parent = graph.rows[i].parent;
        nd.targetSlot = graph.rows[i].object;
        nd.flags = (kinds_[s] == EntityKind::Camera) ? editor::anim_edit::kGraphNodeCamera : 0u;
        nd.localMm = localTransforms_[s].millimetres();
        nd.pivotMm = localPivots_[s].millimetres();
        guidToNode.emplace(guids_[s], i);
    }
    const auto& tracks = animation_.tracks();
    std::vector<std::vector<anim::AxisKey>> axisStorage;
    std::vector<editor::anim_edit::TimedGraphAxisTrack> trackRefs;
    axisStorage.reserve(tracks.size());
    trackRefs.reserve(tracks.size());
    for (const auto& tr : tracks) {
        if (tr.channel > AnimChannelKind::SclZ || tr.keys.empty()) continue;
        const auto it = guidToNode.find(tr.targetGuid);
        if (it == guidToNode.end()) continue;
        axisStorage.push_back(AnimationSystem::toAxisKeys(tr.keys));
        editor::anim_edit::TimedGraphAxisTrack ref{};
        ref.nodeSlot = it->second;
        ref.psrAxis = static_cast<u8>(tr.channel);
        ref.kind = anim::TrackKind::Number;
        trackRefs.push_back(ref);
    }
    for (size_t i = 0; i < trackRefs.size(); ++i) trackRefs[i].keys = axisStorage[i];

    editor::anim_edit::TimedGraphRequest req{};
    req.mode = editor::anim_edit::TimedGraphMode::Trajectory;
    req.morphEditActive = hasActiveMorphEditSession();
    req.hasSampleFrame = queryFrame.has_value();
    req.timeSecOrFrame = queryFrame.value_or(animation_.timeline().currentFrame);
    req.fps = animation_.timeline().fps;
    req.startFrame = animation_.timeline().startFrame;
    req.endFrame = animation_.timeline().endFrame;
    req.sampleCount = sampleCount;
    req.nodes = nodes;
    req.requestedSlots = graph.requestedRows;
    req.tracks = trackRefs;
    return editor::anim_edit::evaluateTimedGraph(req, out, outError) == editor::anim_edit::Status::Ok;
}

Mat4d AnimationSystem::evaluateEntityWorldMm(const SceneStore& scene, EntityId id, f64 frame) const {
    return MotionPath(scene, id, tracks_).worldMm(frame);
}

std::function<void(SceneStore&)> AnimationSystem::captureUnkeyedAuthoringRestorer(
    SceneStore& scene, Guid128 target, AnimChannelKind channel, std::string_view propertyPath) const {
    return captureUnkeyedAuthoring(scene, target, channel, propertyPath);
}

Mat4d AnimationSystem::evaluateParentWorldMm(const SceneStore& scene, EntityId id, f64 frame) const {
    if (!id.isValid() || !scene.isAlive(id)) return Mat4d::identity();
    return evaluateEntityWorldMm(scene, scene.transformParentOf(id), frame);
}

bool AnimationSystem::sampleEntityMotionPath(const SceneStore& scene,
                                             EntityId id,
                                             u32 samples,
                                             std::vector<Vec3d>& outWorldPts,
                                             std::vector<Vec3d>& outKeyWorldPts,
                                             std::vector<f64>* outKeyFrames, f64 mmToOutput) const {
    outWorldPts.clear();
    outKeyWorldPts.clear();
    if (outKeyFrames) outKeyFrames->clear();
    if (!id.isValid() || !scene.isAlive(id) || tracks_.empty()) return false;

    const u32 slot = scene.toDense(id);
    const Guid128 guid = scene.guids()[slot];

    const MotionPath path(scene, id, tracks_);
    if (path.first > path.last) return false;
    const auto evalWorldAt = [&](f64 frame) {
        return path.worldMm(frame).translationVec() * mmToOutput;
    };

    const u32 n = std::clamp(samples, 8u, 256u);
    outWorldPts.reserve(n + 1);
    const f64 f0 = std::max(timeline_.startFrame, path.first);
    const f64 f1 = path.last;
    if (!std::isfinite(f0) || !std::isfinite(f1) || f1 < f0) return false;
    for (u32 i = 0; i <= n; ++i) {
        const f64 f = (f1 > f0) ? std::lerp(f0, f1, static_cast<f64>(i) / static_cast<f64>(n)) : f0;
        outWorldPts.push_back(evalWorldAt(f));
    }

    const auto kfList = collectKeyFrames(guid);
    outKeyWorldPts.reserve(kfList.size());
    for (f64 kf : kfList) outKeyWorldPts.push_back(evalWorldAt(kf));
    if (outKeyFrames) *outKeyFrames = kfList;
    return !outWorldPts.empty();
}

std::vector<f64> AnimationSystem::collectKeyFrames(Guid128 filterTarget) const {
    std::vector<f64> frames;
    for (const auto& tr : tracks_) {
        if (filterTarget.isValid() && tr.targetGuid != filterTarget) continue;
        for (const auto& k : tr.keys) if (std::isfinite(k.frame)) frames.push_back(k.frame);
    }
    for (const auto& tr : pointTracks_) {
        if (filterTarget.isValid() && tr.targetGuid != filterTarget) continue;
        for (const auto& k : tr.keys) if (std::isfinite(k.frame)) frames.push_back(k.frame);
    }
    std::sort(frames.begin(), frames.end());
    frames.erase(std::unique(frames.begin(), frames.end()), frames.end());
    return frames;
}

std::vector<f64> AnimationSystem::collectKeyFrames(std::span<const Guid128> filterTargets) const {
    if (filterTargets.empty()) return collectKeyFrames(Guid128{});
    std::vector<f64> frames;
    auto matches = [&](Guid128 g) {
        for (Guid128 t : filterTargets) if (t == g) return true;
        return false;
    };
    for (const auto& tr : tracks_) {
        if (!matches(tr.targetGuid)) continue;
        for (const auto& k : tr.keys) if (std::isfinite(k.frame)) frames.push_back(k.frame);
    }
    for (const auto& tr : pointTracks_) {
        if (!matches(tr.targetGuid)) continue;
        for (const auto& k : tr.keys) if (std::isfinite(k.frame)) frames.push_back(k.frame);
    }
    std::sort(frames.begin(), frames.end());
    frames.erase(std::unique(frames.begin(), frames.end()), frames.end());
    return frames;
}

f64 AnimationSystem::findNextKeyFrame(f64 fromFrame, Guid128 filterTarget) const {
    const auto kfs = collectKeyFrames(filterTarget);
    for (f64 f : kfs) {
        if (f > fromFrame + 1e-6) return f;
    }
    return fromFrame;
}

f64 AnimationSystem::findPrevKeyFrame(f64 fromFrame, Guid128 filterTarget) const {
    const auto kfs = collectKeyFrames(filterTarget);
    for (auto it = kfs.rbegin(); it != kfs.rend(); ++it) {
        if (*it < fromFrame - 1e-6) return *it;
    }
    return fromFrame;
}

f64 AnimationSystem::findNextKeyFrame(f64 fromFrame, std::span<const Guid128> filterTargets) const {
    const auto kfs = collectKeyFrames(filterTargets);
    for (f64 f : kfs) {
        if (f > fromFrame + 1e-6) return f;
    }
    return fromFrame;
}

f64 AnimationSystem::findPrevKeyFrame(f64 fromFrame, std::span<const Guid128> filterTargets) const {
    const auto kfs = collectKeyFrames(filterTargets);
    for (auto it = kfs.rbegin(); it != kfs.rend(); ++it) {
        if (*it < fromFrame - 1e-6) return *it;
    }
    return fromFrame;
}

} // namespace frame

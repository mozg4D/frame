#include "io/step_io.hpp"
#include "io/web_io.hpp"

#include "core/math.hpp"
#include "core/utf8_path.hpp"
#include "geometry/spline_patch.hpp"

#include <algorithm>
#include <array>
#include <new>
#include <stdexcept>
#include <cmath>
#ifndef __EMSCRIPTEN__
#include "io/file_bytes.hpp"
#endif
#include <iomanip>
#include <limits>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace frame::io {

namespace {

bool expandBoundsTransformed(Aabb3f& dst, const Aabb3f& localBounds, const Mat4d& world) {
    if (localBounds.min.x > localBounds.max.x) return false;
    const f64 xs[2] = {localBounds.min.x, localBounds.max.x};
    const f64 ys[2] = {localBounds.min.y, localBounds.max.y};
    const f64 zs[2] = {localBounds.min.z, localBounds.max.z};
    for (int ix = 0; ix < 2; ++ix) {
        for (int iy = 0; iy < 2; ++iy) {
            for (int iz = 0; iz < 2; ++iz) {
                const Vec3d wp = world.transformPoint({xs[ix], ys[iy], zs[iz]});
                constexpr f64 max = std::numeric_limits<f32>::max();
                if (!(std::abs(wp.x) <= max && std::abs(wp.y) <= max && std::abs(wp.z) <= max)) return false;
                dst.expand({static_cast<f32>(wp.x), static_cast<f32>(wp.y), static_cast<f32>(wp.z)});
            }
        }
    }
    return true;
}

bool installStep(ParsedStepScene& parsed, const std::string& name,
                 SceneStore& scene, std::vector<CanonicalMesh>& meshes,
                 JobSystem& jobs, MeshImportResult& result, bool merge,
                 std::string* outError, size_t meshBase) {
    auto fail = [&](const char* reason) {
        if (outError) *outError = reason;
        return false;
    };
    if (parsed.parts.size() > kInvalidU32 - meshBase) return fail("Too many imported STEP meshes");
    if (!merge) scene.clear();
    meshes.reserve(parsed.parts.size());
    for (auto& part : parsed.parts) {
        auto& mesh = meshes.emplace_back();
        mesh.name = std::move(part.name);
        mesh.positions.reserve(part.vertices.size() / 3);
        for (size_t v = 0; v < part.vertices.size(); v += 3) {
            mesh.positions.push_back({static_cast<f32>(part.vertices[v] * 0.001),
                                      static_cast<f32>(part.vertices[v + 1] * 0.001),
                                      static_cast<f32>(part.vertices[v + 2] * 0.001)});
        }
        std::vector<f32>().swap(part.vertices);
        mesh.indices = std::move(part.indices);
        mesh.creaseAngleDeg = 44.0f;
        mesh.computeCreaseNormals();
        mesh.recomputeBounds();
        if (!finiteImportMeshMetrics(mesh)) return fail("Invalid STEP mesh metrics");
    }
    result.importedMeshes = static_cast<u32>(meshes.size());
    HistoryEntry history{};
    history.label = "Import STEP";
    EntityId parent = EntityId::invalid();
    auto create = [&](EntityCreateDesc& desc) {
        desc.guid = nextImportGuid();
        const auto id = scene.createEntity(desc);
        if (!id.isValid()) return id;
        if (merge) history.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(id)});
        if (!parent.isValid()) result.rootEntities.push_back(id);
        ++result.importedEntities;
        return id;
    };
    if (parsed.instances.size() > 1) {
        EntityCreateDesc group{};
        group.name = name.empty() ? "STEP_Assembly" : name;
        group.kind = EntityKind::Group;
        parent = create(group);
        if (!parent.isValid()) return fail("Cannot create STEP assembly");
    }
    const bool assembly = !parsed.instances.empty();
    const size_t count = assembly ? parsed.instances.size() : meshes.size();
    for (size_t i = 0; i < count; ++i) {
        const auto* inst = assembly ? &parsed.instances[i] : nullptr;
        const size_t part = inst ? inst->part : i;
        const auto& mesh = meshes[part];
        EntityCreateDesc desc{};
        desc.kind = EntityKind::Mesh;
        desc.parent = parent;
        desc.meshIndex = static_cast<u32>(meshBase + part);
        desc.name = inst ? inst->name : mesh.name;
        desc.localSphere = mesh.sphere;
        if (inst) {
            Mat4d local = inst->local;
            for (size_t k = 12; k < 15; ++k) local.m[k] *= 0.001;
            desc.local = local;
            if (!expandBoundsTransformed(result.worldBounds, mesh.bounds, local))
                return fail("STEP placement exceeds Float32 bounds");
        } else {
            result.worldBounds.expand(mesh.bounds.min);
            result.worldBounds.expand(mesh.bounds.max);
        }
        if (!create(desc).isValid()) return fail("Cannot create STEP entity");
    }
    if (merge) scene.commitHistory(std::move(history));
    scene.evaluateHierarchy(jobs);
    return true;
}

} // namespace

bool importStepBytes(std::span<const u8> bytes,
                     const std::string& name,
                     SceneStore& scene,
                     std::vector<CanonicalMesh>& meshes,
                     JobSystem& jobs,
                     MeshImportResult& outResult,
                     bool merge,
                     std::string* outError) {
    outResult = {};
    if (outError) outError->clear();
#if defined(__cpp_exceptions)
    try {
#endif
        ParsedStepScene parsed{};
        if (!parseStepWeb(bytes, parsed, outError)) return false;
        // Stage authoring only; old canonical polygon buffers remain in place
        // until all source geometry, metrics and new entities are validated.
        SceneStore staged = scene;
        staged.setCanonicalMeshesRef(nullptr);
        staged.setSurfaceClonerMeshes({});
        std::vector<CanonicalMesh> importedMeshes;
        MeshImportResult importedResult{};
        const size_t meshBase = merge ? meshes.size() : 0;
        if (meshBase >= kInvalidU32) {
            if (outError) *outError = "Too many STEP destination meshes";
            return false;
        }
        if (!installStep(parsed, name, staged, importedMeshes, jobs, importedResult,
                                merge, outError, meshBase)) return false;
        if (merge) {
            if (importedMeshes.size() > meshes.max_size() - meshes.size()) {
                if (outError) *outError = "STEP mesh array exceeds addressable storage";
                return false;
            }
            meshes.reserve(meshes.size() + importedMeshes.size());
            for (auto& mesh : importedMeshes) meshes.push_back(std::move(mesh));
        } else meshes = std::move(importedMeshes);
        scene = std::move(staged);
        scene.setCanonicalMeshesRef(&meshes);
        scene.setSurfaceClonerMeshes(meshes);
        outResult = std::move(importedResult);
        return true;
#if defined(__cpp_exceptions)
    } catch (const std::bad_alloc&) {
        if (outError) *outError = "STEP allocation failed";
    } catch (const std::length_error&) {
        if (outError) *outError = "STEP size exceeds addressable storage";
    }
    return false;
#endif
}

bool exportSceneToStepBytes(const SceneStore& scene,
                            std::span<const CanonicalMesh> meshes,
                            std::vector<u8>& outBytes,
                            f64 sceneToMmScale) {
    outBytes.clear();
    if (!std::isfinite(sceneToMmScale) || sceneToMmScale <= 0.0) return false;
    std::vector<EvaluatedOccurrence> occs;
    if (!scene.collectEvaluatedOccurrences(occs, false)) return false;

    std::ostringstream data;
    data << std::setprecision(15);
    data << "ISO-10303-21;\n"
         << "HEADER;\n"
         << "FILE_DESCRIPTION(('Frame AP214 B-Rep'),'2;1');\n"
         << "FILE_NAME('scene.step','2026-01-01T00:00:00',('Frame'),('Frame'),'Frame Native','Frame Native','');\n"
         << "FILE_SCHEMA(('AUTOMOTIVE_DESIGN'));\n"
         << "ENDSEC;\n"
         << "DATA;\n";
    u64 nextId = 1;
    auto allocId = [&]() -> u64 { return nextId++; };
    bool hadNonFinite = false;
    auto fin3 = [](Vec3d v) -> bool { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
    auto safeUnit = [&](Vec3d v) -> Vec3d {
        if (!fin3(v)) { hadNonFinite = true; return {0.0, 0.0, 1.0}; }
        const f64 m = std::max({std::abs(v.x), std::abs(v.y), std::abs(v.z)});
        if (!(m > 0.0)) { hadNonFinite = true; return Vec3d{}; }
        const Vec3d s{v.x / m, v.y / m, v.z / m};
        return s * (1.0 / length(s));
    };

    // Unit context: SI MILLI METRE + RADIAN + STERADIAN
    const u64 idLenUnit  = allocId();
    const u64 idAngUnit  = allocId();
    const u64 idSolUnit  = allocId();
    const u64 idUnitCtx  = allocId();
    data << "#" << idLenUnit << "=(LENGTH_UNIT()NAMED_UNIT(*)SI_UNIT(.MILLI.,.METRE.));\n";
    data << "#" << idAngUnit << "=(NAMED_UNIT(*)PLANE_ANGLE_UNIT()SI_UNIT($,.RADIAN.));\n";
    data << "#" << idSolUnit << "=(NAMED_UNIT(*)SI_UNIT($,.STERADIAN.)SOLID_ANGLE_UNIT());\n";
    data << "#" << idUnitCtx << "=(GEOMETRIC_REPRESENTATION_CONTEXT(3)GLOBAL_UNIT_ASSIGNED_CONTEXT((#"
         << idLenUnit << ",#" << idAngUnit << ",#" << idSolUnit << "))REPRESENTATION_CONTEXT('Frame','3D'));\n";

    std::vector<u64> brepIds;
    auto emitRefs = [&](const std::vector<u64>& ids) {
        for (size_t i = 0; i < ids.size(); ++i) {
            if (i) data << ",";
            data << "#" << ids[i];
        }
    };
    auto emitShell = [&](const std::string& name, const std::vector<u64>& faces, bool closed) {
        const auto shell = allocId();
        data << "#" << shell << (closed ? "=CLOSED_SHELL('',(" : "=OPEN_SHELL('',(");
        emitRefs(faces);
        data << "));\n";
        const auto body = allocId();
        data << "#" << body;
        if (closed) data << "=MANIFOLD_SOLID_BREP('" << name << "',#" << shell << ");\n";
        else data << "=SHELL_BASED_SURFACE_MODEL('" << name << "',(#" << shell << "));\n";
        brepIds.push_back(body);
    };

    // Frame Y-up (x, y, z) -> STEP Z-up (x, -z, y), exact inverse of import (x, z, -y), det=+1.
    auto toStep = [](Vec3d p) -> Vec3d { return {p.x, -p.z, p.y}; };
    auto emitPoint = [&](Vec3d p) -> u64 {
        const Vec3d sp = toStep(p);
        if (!fin3(sp)) { hadNonFinite = true; return 0u; }
        const u64 id = allocId();
        data << "#" << id << "=CARTESIAN_POINT('',(" << sp.x << "," << sp.y << "," << sp.z << "));\n";
        return id;
    };
    auto emitDir = [&](Vec3d d) -> u64 {
        const Vec3d sd = toStep(d);
        if (!fin3(sd)) { hadNonFinite = true; return 0u; }
        const Vec3d u = safeUnit(sd);
        if (!fin3(u)) { hadNonFinite = true; return 0u; }
        const u64 id = allocId();
        data << "#" << id << "=DIRECTION('',(" << u.x << "," << u.y << "," << u.z << "));\n";
        return id;
    };
    auto emitAxis2 = [&](Vec3d orig, Vec3d zAxis, Vec3d xAxis) -> u64 {
        const u64 idO = emitPoint(orig);
        const u64 idZ = emitDir(zAxis);
        const u64 idX = emitDir(xAxis);
        const u64 idA = allocId();
        data << "#" << idA << "=AXIS2_PLACEMENT_3D('',#" << idO << ",#" << idZ << ",#" << idX << ");\n";
        return idA;
    };
    struct CachedEdge { u64 ecId; u32 startIdx; };
    auto emitLinearEdgeLoop = [&](const std::vector<Vec3d>& pts,
                                  const std::vector<u64>& cpIds,
                                  const std::vector<u64>& vpIds,
                                  std::unordered_map<u64, CachedEdge>& edgeCache,
                                  std::span<const u32> ring) -> u64 {
        std::vector<u64> oeIds;
        oeIds.reserve(ring.size());
        for (size_t k = 0; k < ring.size(); ++k) {
            const u32 a = ring[k];
            const u32 b = ring[(k + 1) % ring.size()];
            const u64 eKey = (static_cast<u64>(std::min(a, b)) << 32) | static_cast<u64>(std::max(a, b));
            u64 ecId = 0;
            bool sameSense = true;
            auto it = edgeCache.find(eKey);
            if (it != edgeCache.end()) {
                ecId = it->second.ecId;
                sameSense = (it->second.startIdx == a);
            } else {
                const Vec3d diff = pts[b] - pts[a];
                const f64 segLen = std::hypot(diff.x, diff.y, diff.z);
                if (!fin3(diff) || !std::isfinite(segLen) || !(segLen > 0.0)) { hadNonFinite = true; return 0u; }
                const u64 idDir  = emitDir(diff);
                const u64 idVec  = allocId();
                const u64 idLine = allocId();
                ecId             = allocId();
                data << "#" << idVec  << "=VECTOR('',#" << idDir << "," << segLen << ");\n";
                data << "#" << idLine << "=LINE('',#" << cpIds[a] << ",#" << idVec << ");\n";
                data << "#" << ecId   << "=EDGE_CURVE('',#" << vpIds[a] << ",#" << vpIds[b] << ",#" << idLine << ",.T.);\n";
                edgeCache.emplace(eKey, CachedEdge{ecId, a});
                sameSense = true;
            }
            const u64 idOe = allocId();
            data << "#" << idOe << "=ORIENTED_EDGE('',*,*,#" << ecId << "," << (sameSense ? ".T." : ".F.") << ");\n";
            oeIds.push_back(idOe);
        }
        const u64 idLoop = allocId();
        data << "#" << idLoop << "=EDGE_LOOP('',(";
        for (size_t k = 0; k < oeIds.size(); ++k) {
            if (k > 0) data << ",";
            data << "#" << oeIds[k];
        }
        data << "));\n";
        return idLoop;
    };
    auto emitCircleEdgeLoop = [&](Vec3d center, Vec3d axisZ, Vec3d axisX, f64 radius, bool sense) -> u64 {
        const Vec3d p0 = center + safeUnit(axisX) * radius;
        if (!std::isfinite(radius) || !fin3(p0)) { hadNonFinite = true; return 0u; }
        const u64 idPt = emitPoint(p0);
        const u64 idVp = allocId();
        data << "#" << idVp << "=VERTEX_POINT('',#" << idPt << ");\n";
        const u64 idAx = emitAxis2(center, axisZ, axisX);
        const u64 idCi = allocId();
        data << "#" << idCi << "=CIRCLE('',#" << idAx << "," << radius << ");\n";
        const u64 idEc = allocId();
        data << "#" << idEc << "=EDGE_CURVE('',#" << idVp << ",#" << idVp << ",#" << idCi << ",.T.);\n";
        const u64 idOe = allocId();
        data << "#" << idOe << "=ORIENTED_EDGE('',*,*,#" << idEc << "," << (sense ? ".T." : ".F.") << ");\n";
        const u64 idEl = allocId();
        data << "#" << idEl << "=EDGE_LOOP('',(#" << idOe << "));\n";
        return idEl;
    };

    for (const auto& occ : occs) {
        const EntityId owner = occ.ownerId;
        const bool alive = owner.isValid() && scene.isAlive(owner);
        const EntityKind kind = alive ? scene.kinds()[scene.toDense(owner)] : EntityKind::Mesh;
        std::string partName = (alive && !scene.names()[scene.toDense(owner)].empty())
                                   ? scene.names()[scene.toDense(owner)]
                                   : ("Part_" + std::to_string(brepIds.size() + 1));
        for (char& c : partName) if (c == '\'' || c == '\n' || c == '\r') c = '_';

        const Vec3d xCol = occ.world.transformVector({1.0, 0.0, 0.0});
        const Vec3d yCol = occ.world.transformVector({0.0, 1.0, 0.0});
        const Vec3d zCol = occ.world.transformVector({0.0, 0.0, 1.0});
        const f64 sx = length(xCol), sy = length(yCol), sz = length(zCol);
        const bool nonZeroCols = (sx > 0.0 && sy > 0.0 && sz > 0.0);
        const Vec3d nx = nonZeroCols ? (xCol * (1.0 / sx)) : Vec3d{};
        const Vec3d ny = nonZeroCols ? (yCol * (1.0 / sy)) : Vec3d{};
        const Vec3d nz = nonZeroCols ? (zCol * (1.0 / sz)) : Vec3d{};
        const bool orthogonal = nonZeroCols && std::abs(dot(nx, ny)) < 1e-4 &&
                                std::abs(dot(ny, nz)) < 1e-4 && std::abs(dot(nz, nx)) < 1e-4;
        const bool uniformRigid = (orthogonal && std::abs(sx - sy) <= sx * 1e-4 && std::abs(sx - sz) <= sx * 1e-4 &&
                                   occ.world.determinant3x3() > 0.0);

        // 1. Analytic ParamSolid B-Rep surfaces (SPHERICAL_SURFACE, CYLINDRICAL_SURFACE, exact 6-PLANE Cube)!
        if (alive && kind == EntityKind::ParamSolid && uniformRigid) {
            if (const auto* pd = scene.paramSolidDesc(owner)) {
                const f64 scaleMm = sx * sceneToMmScale;
                const Vec3d wOrig = occ.world.transformPoint({0.0, 0.0, 0.0}) * sceneToMmScale;
                if (!std::isfinite(scaleMm) || !fin3(wOrig)) return false;
                const Vec3d wX = safeUnit(xCol), wY = safeUnit(yCol), wZ = safeUnit(zCol);
                std::vector<u64> analyticFaces;

                if (pd->shape == SplineShapeType::Sphere) {
                    const f64 rMm = pd->diameter * 0.5 * scaleMm;
                    if (!std::isfinite(rMm)) return false;
                    const Vec3d cen = wOrig + wY * rMm;
                    const u64 idAx = emitAxis2(cen, wY, wX);
                    const u64 idSph = allocId();
                    data << "#" << idSph << "=SPHERICAL_SURFACE('',#" << idAx << "," << rMm << ");\n";
                    const u64 idFace = allocId();
                    data << "#" << idFace << "=ADVANCED_FACE('',(),#" << idSph << ",.T.);\n";
                    analyticFaces.push_back(idFace);
                } else if (pd->shape == SplineShapeType::Cylinder || pd->shape == SplineShapeType::Tube) {
                    const f64 rOut = ((pd->shape == SplineShapeType::Tube) ? pd->outerDiameter : pd->diameter) * 0.5 * scaleMm;
                    const f64 hMm  = pd->height * scaleMm;
                    if (!std::isfinite(rOut) || !std::isfinite(hMm)) return false;
                    const Vec3d botC = wOrig;
                    const Vec3d topC = wOrig + wY * hMm;
                    const u64 idAx = emitAxis2(botC, wY, wX);
                    const u64 idCyl = allocId();
                    data << "#" << idCyl << "=CYLINDRICAL_SURFACE('',#" << idAx << "," << rOut << ");\n";
                    const u64 loopBot = emitCircleEdgeLoop(botC, wY, wX, rOut, false);
                    const u64 loopTop = emitCircleEdgeLoop(topC, wY, wX, rOut, true);
                    const u64 fb1 = allocId(), fb2 = allocId(), fCyl = allocId();
                    data << "#" << fb1  << "=FACE_BOUND('',#" << loopBot << ",.T.);\n";
                    data << "#" << fb2  << "=FACE_BOUND('',#" << loopTop << ",.T.);\n";
                    data << "#" << fCyl << "=ADVANCED_FACE('',(#" << fb1 << ",#" << fb2 << "),#" << idCyl << ",.T.);\n";
                    analyticFaces.push_back(fCyl);

                    u64 inBot = 0u, inTop = 0u;
                    bool hasInner = false;
                    if (pd->shape == SplineShapeType::Tube && pd->innerDiameter > 0.0) {
                        const f64 rIn = pd->innerDiameter * 0.5 * scaleMm;
                        if (!std::isfinite(rIn)) return false;
                        const u64 idCylIn = allocId();
                        data << "#" << idCylIn << "=CYLINDRICAL_SURFACE('',#" << idAx << "," << rIn << ");\n";
                        inBot = emitCircleEdgeLoop(botC, wY, wX, rIn, true);
                        inTop = emitCircleEdgeLoop(topC, wY, wX, rIn, false);
                        hasInner = true;
                        const u64 ifb1 = allocId(), ifb2 = allocId(), fCylIn = allocId();
                        data << "#" << ifb1   << "=FACE_BOUND('',#" << inBot << ",.T.);\n";
                        data << "#" << ifb2   << "=FACE_BOUND('',#" << inTop << ",.T.);\n";
                        data << "#" << fCylIn << "=ADVANCED_FACE('',(#" << ifb1 << ",#" << ifb2 << "),#" << idCylIn << ",.F.);\n";
                        analyticFaces.push_back(fCylIn);
                    }
                    // Bottom & Top analytic planar caps (with inner bore FACE_BOUND on hollow Tubes)
                    const u64 axBot = emitAxis2(botC, wY * -1.0, wX);
                    const u64 plBot = allocId(), boBot = allocId(), fBot = allocId();
                    data << "#" << plBot << "=PLANE('',#" << axBot << ");\n";
                    data << "#" << boBot << "=FACE_OUTER_BOUND('',#" << loopBot << ",.T.);\n";
                    if (hasInner) {
                        const u64 ibBot = allocId();
                        data << "#" << ibBot << "=FACE_BOUND('',#" << inBot << ",.T.);\n";
                        data << "#" << fBot  << "=ADVANCED_FACE('',(#" << boBot << ",#" << ibBot << "),#" << plBot << ",.T.);\n";
                    } else {
                        data << "#" << fBot  << "=ADVANCED_FACE('',(#" << boBot << "),#" << plBot << ",.T.);\n";
                    }
                    analyticFaces.push_back(fBot);

                    const u64 axTop = emitAxis2(topC, wY, wX);
                    const u64 plTop = allocId(), boTop = allocId(), fTop = allocId();
                    data << "#" << plTop << "=PLANE('',#" << axTop << ");\n";
                    data << "#" << boTop << "=FACE_OUTER_BOUND('',#" << loopTop << ",.T.);\n";
                    if (hasInner) {
                        const u64 ibTop = allocId();
                        data << "#" << ibTop << "=FACE_BOUND('',#" << inTop << ",.T.);\n";
                        data << "#" << fTop  << "=ADVANCED_FACE('',(#" << boTop << ",#" << ibTop << "),#" << plTop << ",.T.);\n";
                    } else {
                        data << "#" << fTop  << "=ADVANCED_FACE('',(#" << boTop << "),#" << plTop << ",.T.);\n";
                    }
                    analyticFaces.push_back(fTop);
                } else if (pd->shape == SplineShapeType::Capsule) {
                    const f64 rMm = pd->diameter * 0.5 * scaleMm;
                    const f64 cylH = std::max(0.0, pd->totalHeight - pd->diameter) * scaleMm;
                    if (!std::isfinite(rMm) || !std::isfinite(cylH)) return false;
                    const Vec3d botC = wOrig + wY * rMm;
                    const Vec3d topC = botC + wY * cylH;
                    const u64 idAxB = emitAxis2(botC, wY, wX);
                    const u64 idAxT = emitAxis2(topC, wY, wX);
                    const u64 idCyl = allocId(), fCyl = allocId();
                    data << "#" << idCyl << "=CYLINDRICAL_SURFACE('',#" << idAxB << "," << rMm << ");\n";
                    const u64 lBot = emitCircleEdgeLoop(botC, wY, wX, rMm, false);
                    const u64 lTop = emitCircleEdgeLoop(topC, wY, wX, rMm, true);
                    const u64 fb1 = allocId(), fb2 = allocId();
                    data << "#" << fb1  << "=FACE_BOUND('',#" << lBot << ",.T.);\n";
                    data << "#" << fb2  << "=FACE_BOUND('',#" << lTop << ",.T.);\n";
                    data << "#" << fCyl << "=ADVANCED_FACE('',(#" << fb1 << ",#" << fb2 << "),#" << idCyl << ",.T.);\n";
                    analyticFaces.push_back(fCyl);
                    const u64 sBot = allocId(), fSBot = allocId();
                    data << "#" << sBot  << "=SPHERICAL_SURFACE('',#" << idAxB << "," << rMm << ");\n";
                    data << "#" << fSBot << "=ADVANCED_FACE('',(#" << fb1 << "),#" << sBot << ",.T.);\n";
                    analyticFaces.push_back(fSBot);
                    const u64 sTop = allocId(), fSTop = allocId();
                    data << "#" << sTop  << "=SPHERICAL_SURFACE('',#" << idAxT << "," << rMm << ");\n";
                    data << "#" << fSTop << "=ADVANCED_FACE('',(#" << fb2 << "),#" << sTop << ",.T.);\n";
                    analyticFaces.push_back(fSTop);
                } else if (pd->shape == SplineShapeType::Cube) {
                    const f64 dx = pd->sizeX * scaleMm, dy = pd->sizeY * scaleMm, dz = pd->sizeZ * scaleMm;
                    if (!std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(dz)) return false;
                    std::vector<Vec3d> c = {
                        wOrig, wOrig + wX * dx, wOrig + wX * dx + wY * dy, wOrig + wY * dy,
                        wOrig + wZ * dz, wOrig + wX * dx + wZ * dz, wOrig + wX * dx + wY * dy + wZ * dz, wOrig + wY * dy + wZ * dz
                    };
                    std::vector<u64> cpId(8), vpId(8);
                    for (int i = 0; i < 8; ++i) {
                        cpId[i] = emitPoint(c[i]);
                        vpId[i] = allocId();
                        data << "#" << vpId[i] << "=VERTEX_POINT('',#" << cpId[i] << ");\n";
                    }
                    std::unordered_map<u64, CachedEdge> cubeEdges;
                    constexpr u32 kQuads[6][4] = {{0,3,2,1},{4,5,6,7},{0,1,5,4},{2,3,7,6},{1,2,6,5},{0,4,7,3}};
                    for (const auto& q : kQuads) {
                        const Vec3d n = normalize(cross(c[q[1]] - c[q[0]], c[q[2]] - c[q[0]]));
                        const u64 idAx = emitAxis2(c[q[0]], n, c[q[1]] - c[q[0]]);
                        const u64 idPl = allocId();
                        data << "#" << idPl << "=PLANE('',#" << idAx << ");\n";
                        const u64 idLp = emitLinearEdgeLoop(c, cpId, vpId, cubeEdges, q);
                        const u64 idBd = allocId(), idFc = allocId();
                        data << "#" << idBd << "=FACE_OUTER_BOUND('',#" << idLp << ",.T.);\n";
                        data << "#" << idFc << "=ADVANCED_FACE('',(#" << idBd << "),#" << idPl << ",.T.);\n";
                        analyticFaces.push_back(idFc);
                    }
                }
                if (!analyticFaces.empty()) {
                    emitShell(partName, analyticFaces, true);
                    continue;
                }
            }
        }

        // 2. Analytic Bicubic B_SPLINE_SURFACE_WITH_KNOTS for SplinePatch / surface Spline quad cells!
        if (alive && (kind == EntityKind::SplinePatch || kind == EntityKind::Spline)) {
            std::vector<SplineCageData> cages;
            if (kind == EntityKind::Spline) {
                if (const auto* sd = scene.splineData(owner); sd && sd->isSurfacePatch && !sd->cage.vertices.empty()) {
                    cages.push_back(sd->cage);
                }
            } else {
                if (const auto* ownSd = scene.splineData(owner); ownSd && !ownSd->cage.vertices.empty()) {
                    cages.push_back(ownSd->cage);
                }
                const u32 ownerSlot = scene.toDense(owner);
                const Mat4d invOwnerW = Mat4d::inverseAffine(scene.worldTransforms()[ownerSlot]);
                auto appendChildCage = [&](const SplineCageData& src, const Mat4d& srcWorld) {
                    if (src.vertices.empty()) return;
                    SplineCageData c = src;
                    const Mat4d rel = Mat4d::mulAffine(invOwnerW, srcWorld);
                    for (auto& v : c.vertices) v.pos = rel.transformPoint(v.pos);
                    for (auto& s : c.segments) {
                        s.ha = rel.transformVector(s.ha);
                        s.hb = rel.transformVector(s.hb);
                    }
                    cages.push_back(std::move(c));
                };
                for (EntityId cur : scene.childrenOf(owner)) {
                    Mat4d prefix = Mat4d::identity();
                    std::unordered_set<u32> seen;
                    while (scene.isAlive(cur)) {
                        const u32 cs = scene.toDense(cur);
                        const auto childKind = scene.kinds()[cs];
                        if (childKind == EntityKind::Spline || childKind == EntityKind::ParamSpline) {
                            if (const auto* sd = scene.splineData(cur))
                                appendChildCage(sd->cage, Mat4d::mulAffine(prefix, scene.worldTransforms()[cs]));
                            break;
                        }
                        if (childKind != EntityKind::Instance || !(scene.flags()[cs] & kEntityEnabled)) break;
                        const auto* ip = scene.instanceParams(cur);
                        if (!ip || !ip->sourceGuid.isValid()) break;
                        const auto src = scene.findByGuid(ip->sourceGuid);
                        if (!scene.isAlive(src)) break;
                        if (!seen.insert(cur.raw).second || scene.isAncestorOf(src, cur)) return false;
                        const auto ss = scene.toDense(src);
                        Mat4d inv{};
                        if (!Mat4d::tryInverseAffine(Mat4d::mulAffine(scene.worldTransforms()[ss], scene.localPivots()[ss]), inv))
                            return false;
                        prefix = Mat4d::mulAffine(Mat4d::mulAffine(prefix, scene.worldTransforms()[cs]), inv);
                        cur = src;
                    }
                }
            }

            if (!cages.empty()) {
                std::vector<std::vector<SplineCell>> cageCells;
                cageCells.reserve(cages.size());
                bool allSimpleQuads = true;
                size_t totalQuadCells = 0;
                for (const auto& cage : cages) {
                    std::vector<SplineCell> cells = resolveSplineCells(cage);
                    if (cells.empty()) { allSimpleQuads = false; break; }
                    for (const auto& cell : cells) {
                        if (cell.loops.size() != 1u || cell.loops[0].size() != 4u) {
                            allSimpleQuads = false;
                            break;
                        }
                        ++totalQuadCells;
                    }
                    if (!allSimpleQuads) break;
                    cageCells.push_back(std::move(cells));
                }

                if (allSimpleQuads && totalQuadCells > 0) {
                    const bool faceSense = (occ.world.determinant3x3() >= 0.0);
                    std::vector<u64> nurbsFaces;
                    nurbsFaces.reserve(totalQuadCells);
                    for (size_t ci = 0; ci < cages.size(); ++ci) {
                        const auto& cage  = cages[ci];
                        const auto& cells = cageCells[ci];
                        auto evalEdgeRef = [&](const SplineCellEdgeRef& ref, bool flipDir, Vec3d outC[4]) -> bool {
                            if (ref.edge >= cage.segments.size()) return false;
                            const auto& s = cage.segments[ref.edge];
                            if (s.a >= cage.vertices.size() || s.b >= cage.vertices.size()) return false;
                            const Vec3d localA = cage.vertices[s.a].pos;
                            const Vec3d localB = cage.vertices[s.b].pos;
                            const Vec3d pa = occ.world.transformPoint(localA) * sceneToMmScale;
                            const Vec3d pb = occ.world.transformPoint(localB) * sceneToMmScale;
                            const bool straight = (length(s.ha) < 1e-12 && length(s.hb) < 1e-12);
                            const Vec3d ha = straight ? (pa + (pb - pa) * (1.0 / 3.0)) : (occ.world.transformPoint(localA + s.ha) * sceneToMmScale);
                            const Vec3d hb = straight ? (pa + (pb - pa) * (2.0 / 3.0)) : (occ.world.transformPoint(localB + s.hb) * sceneToMmScale);
                            if (!fin3(pa) || !fin3(pb) || !fin3(ha) || !fin3(hb)) { hadNonFinite = true; return false; }
                            const bool rev = (ref.reversed != flipDir);
                            if (!rev) { outC[0] = pa; outC[1] = ha; outC[2] = hb; outC[3] = pb; }
                            else      { outC[0] = pb; outC[1] = hb; outC[2] = ha; outC[3] = pa; }
                            return true;
                        };
                        for (const auto& cell : cells) {
                            const auto& lp = cell.loops[0];
                            // Loop edges: lp[0]=bottom (0->1), lp[1]=right (1->2), lp[2]=top (2->3 -> flip for 3->2), lp[3]=left (3->0 -> flip for 0->3)
                            Vec3d b0[4], b1[4], l0[4], r0[4];
                            if (!evalEdgeRef(lp[0], false, b0) || !evalEdgeRef(lp[1], false, r0) ||
                                !evalEdgeRef(lp[2], true,  b1) || !evalEdgeRef(lp[3], true,  l0)) continue;
                            Vec3d P[4][4]{};
                            for (int i = 0; i < 4; ++i) { P[i][0] = b0[i]; P[i][3] = b1[i]; }
                            for (int j = 0; j < 4; ++j) { P[0][j] = l0[j]; P[3][j] = r0[j]; }
                            for (int i = 1; i <= 2; ++i) {
                                const f64 u = static_cast<f64>(i) / 3.0;
                                for (int j = 1; j <= 2; ++j) {
                                    const f64 v = static_cast<f64>(j) / 3.0;
                                    const Vec3d linU = l0[j] * (1.0 - u) + r0[j] * u;
                                    const Vec3d linV = b0[i] * (1.0 - v) + b1[i] * v;
                                    const Vec3d bil  = b0[0] * ((1.0 - u) * (1.0 - v)) + b0[3] * (u * (1.0 - v)) +
                                                       b1[0] * ((1.0 - u) * v) + b1[3] * (u * v);
                                    P[i][j] = linU + linV - bil;
                                }
                            }
                            u64 pIds[4][4]{};
                            for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) pIds[i][j] = emitPoint(P[i][j]);
                            const u64 idSurf = allocId();
                            data << "#" << idSurf << "=B_SPLINE_SURFACE_WITH_KNOTS('',3,3,(";
                            for (int i = 0; i < 4; ++i) {
                                if (i > 0) data << ",";
                                data << "(";
                                for (int j = 0; j < 4; ++j) {
                                    if (j > 0) data << ",";
                                    data << "#" << pIds[i][j];
                                }
                                data << ")";
                            }
                            data << "),.UNSPECIFIED.,.F.,.F.,.F.,(4,4),(4,4),(0.0,1.0),(0.0,1.0),.PIECEWISE_BEZIER_KNOTS.);\n";
                            const u64 idFace = allocId();
                            data << "#" << idFace << "=ADVANCED_FACE('',(),#" << idSurf << "," << (faceSense ? ".T." : ".F.") << ");\n";
                            nurbsFaces.push_back(idFace);
                        }
                    }
                    if (!nurbsFaces.empty()) {
                        emitShell(partName, nurbsFaces, false);
                        continue;
                    }
                }
            }
        }

        // 3. General Polygon Mesh Faceted B-Rep fallback (PLANE ADVANCED_FACE CLOSED_SHELL)
        if (occ.meshIndex >= meshes.size()) continue;
        const CanonicalMesh& cm = meshes[occ.meshIndex];
        if (cm.positions.empty() || cm.indices.size() < 3) continue;

        const bool flip = (occ.world.determinant3x3() < 0.0);
        std::vector<Vec3d> wPts(cm.positions.size());
        std::vector<u64> ptIds(cm.positions.size());
        std::vector<u64> vpIds(cm.positions.size());
        for (size_t v = 0; v < cm.positions.size(); ++v) {
            const Vec3f& p = cm.positions[v];
            wPts[v]  = occ.world.transformPoint({p.x, p.y, p.z}) * sceneToMmScale;
            if (!fin3(wPts[v])) return false;
            ptIds[v] = emitPoint(wPts[v]);
            vpIds[v] = allocId();
            data << "#" << vpIds[v] << "=VERTEX_POINT('',#" << ptIds[v] << ");\n";
        }

        std::unordered_map<u64, CachedEdge> meshEdges;
        std::vector<u64> faceIds;
        const size_t tc = cm.indices.size() / 3;
        faceIds.reserve(tc);
        for (size_t t = 0; t < tc; ++t) {
            const u32 i0 = cm.indices[t * 3 + 0];
            const u32 i1 = cm.indices[t * 3 + (flip ? 2 : 1)];
            const u32 i2 = cm.indices[t * 3 + (flip ? 1 : 2)];
            if (i0 >= wPts.size() || i1 >= wPts.size() || i2 >= wPts.size()) continue;
            const Vec3d e1 = wPts[i1] - wPts[i0];
            const Vec3d e2 = wPts[i2] - wPts[i0];
            if (!fin3(e1) || !fin3(e2)) return false;
            Vec3d n = cross(e1, e2);
            const f64 nl = std::hypot(n.x, n.y, n.z);
            if (!std::isfinite(nl)) return false;
            if (nl == 0.0) continue;
            const u64 idDirN  = emitDir(n);
            const u64 idDirR  = emitDir(e1);
            const u64 idAx2   = allocId();
            const u64 idPlane = allocId();
            data << "#" << idAx2   << "=AXIS2_PLACEMENT_3D('',#" << ptIds[i0] << ",#" << idDirN << ",#" << idDirR << ");\n";
            data << "#" << idPlane << "=PLANE('',#" << idAx2 << ");\n";
            const u32 triRing[3] = {i0, i1, i2};
            const u64 idLoop  = emitLinearEdgeLoop(wPts, ptIds, vpIds, meshEdges, triRing);
            const u64 idBound = allocId();
            const u64 idFace  = allocId();
            data << "#" << idBound << "=FACE_OUTER_BOUND('',#" << idLoop << ",.T.);\n";
            data << "#" << idFace  << "=ADVANCED_FACE('',(#" << idBound << "),#" << idPlane << ",.T.);\n";
            faceIds.push_back(idFace);
        }
        if (!faceIds.empty()) emitShell(partName, faceIds, true);
    }

    if (hadNonFinite || brepIds.empty()) return false;
    const u64 idShape = allocId();
    data << "#" << idShape << "=ADVANCED_BREP_SHAPE_REPRESENTATION('FrameScene',(";
    emitRefs(brepIds);
    data << "),#" << idUnitCtx << ");\n";
    data << "ENDSEC;\nEND-ISO-10303-21;\n";
    if (!data) return false;
    const auto s = std::move(data).str();
    outBytes.assign(s.begin(), s.end());
    return true;
}

bool saveStepFile(const std::filesystem::path& path,
                  const SceneStore& scene,
                  std::span<const CanonicalMesh> meshes,
                  f64 sceneToMmScale,
                  std::string* outError) {
#ifdef __EMSCRIPTEN__
    (void)path; (void)scene; (void)meshes; (void)sceneToMmScale;
    if (outError) *outError = "Filesystem STEP I/O unavailable in WASM";
    return false;
#else
    std::vector<u8> bytes;
    if (!exportSceneToStepBytes(scene, meshes, bytes, sceneToMmScale)) {
        if (outError) *outError = "No mesh geometry available to export STEP";
        return false;
    }
    return writeFileBytes(path, bytes, outError);
#endif
}

} // namespace frame::io

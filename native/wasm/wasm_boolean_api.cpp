#include "frame_wasm_abi.hpp"
#include "geometry/boolean_kernel.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#include <emscripten/heap.h>
#define FRAME_WASM_EXPORT extern "C" EMSCRIPTEN_KEEPALIVE
#else
#define FRAME_WASM_EXPORT extern "C"
#endif

namespace frame::wasm_abi {

namespace {

using namespace frame::cad::boolean_kernel;

inline uint32_t ptrToU32(const void* p) {
    return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(p));
}



struct BooleanSessionSlot {
    EvaluateSession session;
    WasmBooleanSessionHeader header{};
};

struct BooleanResultSlot {
    BooleanResult result;
    std::string reportJson;
    WasmBooleanResultHeader header{};
};

uint32_t gNextBoolHandle = 1u;
std::unordered_map<uint32_t, std::unique_ptr<BooleanSessionSlot>> gSessions;
std::unordered_map<uint32_t, std::unique_ptr<BooleanResultSlot>> gResults;

bool decodeParts(const WasmBooleanPartDesc* descs, uint32_t count, std::vector<RawPart>& out) {
    out.clear();
    if (count == 0u) return true;
    if (!descs || !readableRange(descs, count, sizeof(WasmBooleanPartDesc), alignof(WasmBooleanPartDesc))) {
        setLastError("Boolean part descriptors are out of bounds");
        return false;
    }
    out.resize(count);
    for (uint32_t i = 0; i < count; ++i) {
        const auto& d = descs[i];
        const f32* pos = d.posPtr ? reinterpret_cast<const f32*>(static_cast<uintptr_t>(d.posPtr)) : nullptr;
        const u32* idx = d.idxPtr ? reinterpret_cast<const u32*>(static_cast<uintptr_t>(d.idxPtr)) : nullptr;
        const u32* mat = d.matPtr ? reinterpret_cast<const u32*>(static_cast<uintptr_t>(d.matPtr)) : nullptr;
        const f64* mx = d.matrixPtr ? reinterpret_cast<const f64*>(static_cast<uintptr_t>(d.matrixPtr)) : nullptr;
        if (!readableStrideRange(pos, static_cast<uint64_t>(d.vertexCount), 3u, sizeof(f32), alignof(f32)) ||
            !readableRange(idx, d.indexCount, sizeof(u32), alignof(u32))) {
            setLastError("Boolean part geometry buffers are out of bounds");
            return false;
        }
        if (mat && !readableRange(mat, d.indexCount / 3u, sizeof(u32), alignof(u32))) {
            setLastError("Boolean part material buffer is out of bounds");
            return false;
        }
        RawPart& rp = out[i];
        rp.positions = pos;
        rp.vertexCount = d.vertexCount;
        rp.indices = idx;
        rp.indexCount = d.indexCount;
        rp.faceMaterials = mat;
        if ((d.flags & 1u) && mx) {
            if (!readableRange(mx, 16u, sizeof(f64), alignof(f64))) {
                setLastError("Boolean part matrix is out of bounds");
                return false;
            }
            std::memcpy(rp.matrix.data(), mx, 16u * sizeof(f64));
            rp.hasMatrix = true;
        }
    }
    return true;
}

std::string fmtNum(f64 v) {
    if (!std::isfinite(v)) return "0";
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.17g", v);
    return std::string(buf);
}

std::string buildReportJson(const BooleanResult& res) {
    const auto& r = res.report;
    std::string s;
    s.reserve(1024);
    s += "{\"backend\":\"";
    s += r.usedGpuFilter ? "webgpu-grid-cpu" : "frame-wasm-r6";
    s += "\"";
    if (r.usedGpuFilter) {
        s += ",\"gpuFilter\":{\"inputTriangles\":" + std::to_string(r.gpuInputTriangles) +
             ",\"candidateTriangles\":" + std::to_string(r.gpuCandidateTriangles) +
             ",\"readbackBytes\":" + std::to_string(r.gpuReadbackBytes) +
             ",\"milliseconds\":" + fmtNum(r.gpuFilterMs) + "}";
    }
    s += ",\"crossingSeamVertices\":" + std::to_string(r.crossingSeamVertices);
    s += ",\"splitFailure\":null";
    s += ",\"topologyValid\":" + std::string(r.topologyValid ? "true" : "false");
    s += ",\"ambiguous\":" + std::string(r.ambiguous ? "true" : "false");
    s += ",\"grid\":" + std::to_string(r.grid);
    s += ",\"pairClass\":" + (r.pairClass >= 0 ? std::to_string(r.pairClass) : std::string("null"));
    s += ",\"rasterMode\":" + (r.rasterMode >= 0 ? std::to_string(r.rasterMode) : std::string("null"));
    s += ",\"p32\":" + std::string(r.p32 ? "true" : "false");
    s += ",\"uniquePairs\":" + std::to_string(r.uniquePairs);
    s += ",\"aabbPairs\":" + std::to_string(r.aabbPairs);
    s += ",\"facePairs\":" + std::to_string(r.facePairs);
    s += ",\"exactPairs\":" + std::to_string(r.exactPairs);
    s += ",\"segmentHits\":" + std::to_string(r.segmentHits);
    s += ",\"coplanarPairs\":" + std::to_string(r.coplanarPairs);
    s += ",\"coplanarSuppressed\":" + std::to_string(r.coplanarSuppressed);
    s += ",\"cutFaces\":" + std::to_string(r.cutFaces);
    s += ",\"bandPieces\":" + std::to_string(r.bandPieces);
    s += ",\"classifierQueries\":" + std::to_string(r.classifierQueries);
    s += ",\"twoSidedPieces\":" + std::to_string(r.twoSidedPieces);
    s += ",\"boundaryA\":" + std::to_string(r.preflightA.boundaryEdges);
    s += ",\"boundaryB\":" + std::to_string(r.preflightB.boundaryEdges);
    s += ",\"nonmanifoldA\":" + std::to_string(r.preflightA.nonManifoldEdges);
    s += ",\"nonmanifoldB\":" + std::to_string(r.preflightB.nonManifoldEdges);
    s += ",\"windingRepairsA\":" + std::to_string(r.preflightA.windingRepairs);
    s += ",\"windingRepairsB\":" + std::to_string(r.preflightB.windingRepairs);
    s += ",\"windingConflictsA\":" + std::to_string(r.preflightA.windingConflicts);
    s += ",\"windingConflictsB\":" + std::to_string(r.preflightB.windingConflicts);
    s += ",\"nestAmbA\":" + std::to_string(r.preflightA.shellNestingAmbiguous);
    s += ",\"nestAmbB\":" + std::to_string(r.preflightB.shellNestingAmbiguous);
    s += ",\"droppedDegenerateA\":" + std::to_string(r.preflightA.droppedDegenerate);
    s += ",\"droppedDegenerateB\":" + std::to_string(r.preflightB.droppedDegenerate);
    s += ",\"droppedDuplicateA\":" + std::to_string(r.preflightA.droppedDuplicate);
    s += ",\"droppedDuplicateB\":" + std::to_string(r.preflightB.droppedDuplicate);
    s += ",\"qualityA\":" + std::to_string(r.preflightA.quality);
    s += ",\"qualityB\":" + std::to_string(r.preflightB.quality);
    s += ",\"preflightMs\":" + fmtNum(r.preflightMs);
    s += ",\"preparationWorkers\":" + std::to_string(r.preparationWorkers);
    s += ",\"patchCacheMs\":" + fmtNum(r.patchCacheMs);
    s += ",\"discoveryMs\":" + fmtNum(r.discoveryMs);
    s += ",\"backendMs\":" + fmtNum(r.backendMs);
    s += ",\"compactMs\":0";
    s += ",\"totalMs\":" + fmtNum(r.totalMs);
    s += ",\"canonicalizeMs\":" + fmtNum(r.canonicalizeMs);
    s += ",\"classifyMs\":" + fmtNum(r.classifyMs);
    s += ",\"splitMs\":" + fmtNum(r.splitMs);
    s += ",\"bandGraphMs\":" + fmtNum(r.bandGraphMs);
    s += ",\"assemblyMs\":" + fmtNum(r.assemblyMs);
    s += ",\"orientationWarnings\":" + std::to_string(r.orientationWarnings);
    s += ",\"newDefectCount\":" + std::to_string(r.newDefectCount);
    s += ",\"inheritedDefects\":" + std::to_string(r.inheritedDefects);
    s += ",\"disjointBounds\":" + std::string(r.disjointBounds ? "true" : "false");
    s += ",\"postprocessMilliseconds\":" + fmtNum(r.postprocessMs);
    s += ",\"transferTrusted\":" + std::string(r.transferTrusted ? "true" : "false");
    s += ",\"trusted\":" + std::string(r.trusted ? "true" : "false");
    s += ",\"watertight\":" + std::string(r.watertight ? "true" : "false");
    s += ",\"empty\":" + std::string(r.empty ? "true" : "false");
    s += ",\"postTransfer\":{\"vertices\":" + std::to_string(res.positions.size() / 3) +
         ",\"triangles\":" + std::to_string(res.indices.size() / 3) +
         ",\"weldedVertices\":" + std::to_string(r.postTransfer.weldedVertices) +
         ",\"tolerance\":" + fmtNum(r.postTransfer.tolerance) +
         ",\"droppedDegenerate\":" + std::to_string(r.postTransfer.droppedDegenerate) +
         ",\"droppedDuplicate\":" + std::to_string(r.postTransfer.droppedDuplicate) +
         ",\"conformedEdges\":" + std::to_string(r.postTransfer.conformedEdges) +
         ",\"boundaryEdges\":" + std::to_string(r.postTransfer.boundaryEdges) +
         ",\"nonManifoldEdges\":" + std::to_string(r.postTransfer.nonManifoldEdges) +
         ",\"expectsClosed\":" + std::string(r.expectsClosed ? "true" : "false") +
         ",\"fastPath\":" + std::string(r.postTransfer.fastPath ? "true" : "false") + "}";
    if (r.trusted && !res.indices.empty()) {
        s += ",\"displayEdgeMilliseconds\":" + fmtNum(r.displayEdgeMs);
    }
    if (res.hasLocalOrigin) {
        s += ",\"localOrigin\":[" + fmtNum(res.localOrigin[0]) + "," +
             fmtNum(res.localOrigin[1]) + "," + fmtNum(res.localOrigin[2]) + "]";
    }
    s += "}";
    return s;
}

template <typename T>
void appendPod(std::vector<uint8_t>& out, const T& v) {
    const size_t off = out.size();
    out.resize(off + sizeof(T));
    std::memcpy(out.data() + off, &v, sizeof(T));
}

template <typename T>
bool readPod(const uint8_t* data, size_t len, size_t& pos, T& v) {
    if (pos + sizeof(T) > len) return false;
    std::memcpy(&v, data + pos, sizeof(T));
    pos += sizeof(T);
    return true;
}

} // namespace

// =============================================================================
// 3D CSG Boolean ABI
// =============================================================================

FRAME_WASM_EXPORT uint32_t frame_wasm_boolean_prepare_operand(
    const WasmBooleanPartDesc* partsDesc, uint32_t partCount) {
    setLastError("");
    std::vector<RawPart> parts;
    if (!decodeParts(partsDesc, partCount, parts)) return 0u;
    if (partsBoundsOverlap(parts)) return 0u;
    const FlatRawMesh flat = nativeOperandParts(parts);
    PreparedMesh prepared{};
    if (!prepareMeshFlat(flat.positions.data(), static_cast<u32>(flat.positions.size() / 3),
                         flat.indices.data(), static_cast<u32>(flat.indices.size()),
                         flat.faceMaterials.empty() ? nullptr : flat.faceMaterials.data(),
                         prepared, true)) {
        setLastError("Boolean operand preparation failed");
        return 0u;
    }
    return storeBytesResult(serializePreparedMesh(prepared));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_boolean_begin(
    uint32_t opCode,
    const WasmBooleanPartDesc* partsADesc, uint32_t countA,
    const WasmBooleanPartDesc* partsBDesc, uint32_t countB,
    const uint8_t* preAPtr, uint32_t preALen,
    const uint8_t* preBPtr, uint32_t preBLen,
    uint32_t remotePreparedUsed,
    uint32_t wantGpuFilter) {
    setLastError("");
    if (opCode > 2u) {
        setLastError("Unknown Boolean operation code: " + std::to_string(opCode));
        return 0u;
    }
    std::vector<RawPart> partsA, partsB;
    if (!decodeParts(partsADesc, countA, partsA) || !decodeParts(partsBDesc, countB, partsB)) {
        return 0u;
    }
    if (preALen > 0u && (!preAPtr || !readableRange(preAPtr, preALen, 1u))) {
        setLastError("Preprepared operand A buffer is out of bounds");
        return 0u;
    }
    if (preBLen > 0u && (!preBPtr || !readableRange(preBPtr, preBLen, 1u))) {
        setLastError("Preprepared operand B buffer is out of bounds");
        return 0u;
    }

    auto slot = std::make_unique<BooleanSessionSlot>();
    std::string err;
    std::span<const u8> spanA(preAPtr, preALen);
    std::span<const u8> spanB(preBPtr, preBLen);
    if (!beginBooleanSession(static_cast<Op>(opCode), partsA, partsB, spanA, spanB,
                             remotePreparedUsed != 0u, wantGpuFilter != 0u, slot->session, err, nullptr)) {
        setLastError(err.empty() ? "Boolean session start failed" : err);
        return 0u;
    }

    slot->header.needFilter = slot->session.hasGridBoxes ? 1u : 0u;
    if (slot->session.hasGridBoxes) {
        slot->header.boxesAPtr = slot->session.gridBoxes.boxesA.empty() ? 0u : ptrToU32(slot->session.gridBoxes.boxesA.data());
        slot->header.boxesALen = static_cast<u32>(slot->session.gridBoxes.boxesA.size());
        slot->header.boxesBPtr = slot->session.gridBoxes.boxesB.empty() ? 0u : ptrToU32(slot->session.gridBoxes.boxesB.data());
        slot->header.boxesBLen = static_cast<u32>(slot->session.gridBoxes.boxesB.size());
    }
    const uint32_t handle = gNextBoolHandle++;
    gSessions.emplace(handle, std::move(slot));
    return handle;
}

FRAME_WASM_EXPORT const WasmBooleanSessionHeader* frame_wasm_boolean_session_header(uint32_t handle) {
    auto it = gSessions.find(handle);
    return it != gSessions.end() ? &it->second->header : nullptr;
}

FRAME_WASM_EXPORT void frame_wasm_boolean_session_free(uint32_t handle) {
    gSessions.erase(handle);
}

uint32_t finishBooleanWasmImpl(
    uint32_t sessionHandle,
    const uint32_t* maskA, uint32_t maskAWords,
    const uint32_t* maskB, uint32_t maskBWords,
    uint32_t readbackBytes, double filterMs,
    const float* cagePointsF32, uint32_t cagePointFloats,
    const double* cagePointsF64, uint32_t cagePointDoubles,
    const uint32_t* cageLines, uint32_t cageLineUints) {
    setLastError("");
    auto it = gSessions.find(sessionHandle);
    if (it == gSessions.end()) {
        setLastError("Invalid Boolean session handle");
        return 0u;
    }
    std::unique_ptr<BooleanSessionSlot> sessionSlot = std::move(it->second);
    gSessions.erase(it);

    if (maskAWords > 0u && (!maskA || !readableRange(maskA, maskAWords, sizeof(u32), alignof(u32)))) {
        setLastError("GPU filter mask A out of bounds");
        return 0u;
    }
    if (maskBWords > 0u && (!maskB || !readableRange(maskB, maskBWords, sizeof(u32), alignof(u32)))) {
        setLastError("GPU filter mask B out of bounds");
        return 0u;
    }
    if (cagePointFloats > 0u && (!cagePointsF32 || !readableRange(cagePointsF32, cagePointFloats, sizeof(f32), alignof(f32)))) {
        setLastError("Cage points out of bounds");
        return 0u;
    }
    if (cagePointDoubles > 0u && (!cagePointsF64 || !readableRange(cagePointsF64, cagePointDoubles, sizeof(f64), alignof(f64)))) {
        setLastError("Cage points out of bounds");
        return 0u;
    }
    if (cageLineUints > 0u && (!cageLines || !readableRange(cageLines, cageLineUints, sizeof(u32), alignof(u32)))) {
        setLastError("Cage lines out of bounds");
        return 0u;
    }

    GpuFilterInput filter{};
    const GpuFilterInput* filterPtr = nullptr;
    if (sessionSlot->session.hasGridBoxes && maskA && maskB && maskAWords > 0u && maskBWords > 0u) {
        filter.frame = sessionSlot->session.gridBoxes.frame;
        filter.maskA = maskA;
        filter.maskAWords = maskAWords;
        filter.maskB = maskB;
        filter.maskBWords = maskBWords;
        filter.activeA = &sessionSlot->session.gridBoxes.activeA;
        filter.activeB = &sessionSlot->session.gridBoxes.activeB;
        filter.readbackBytes = readbackBytes;
        filter.filterMs = filterMs;
        filterPtr = &filter;
    }

    auto resSlot = std::make_unique<BooleanResultSlot>();
    resSlot->result = finishBooleanSession(
        sessionSlot->session,
        filterPtr,
        std::span<const f32>(cagePointsF32, cagePointFloats),
        std::span<const u32>(cageLines, cageLineUints),
        std::span<const f64>(cagePointsF64, cagePointDoubles));
    if (!resSlot->result.ok) {
        setLastError(resSlot->result.error.empty() ? "Boolean evaluation failed" : resSlot->result.error);
        return 0u;
    }

    resSlot->reportJson = buildReportJson(resSlot->result);
    auto& h = resSlot->header;
    const auto& r = resSlot->result;
    h.rc = r.rc;
    h.vertexCount = static_cast<u32>(r.positions.size() / 3);
    h.indexCount = static_cast<u32>(r.indices.size());
    h.seamVertexCount = static_cast<u32>(r.seamPositions.size() / 3);
    h.seamIndexCount = static_cast<u32>(r.seamIndices.size());
    h.displayEdgeCount = static_cast<u32>(r.displayEdges.size());
    h.posPtr = r.positions.empty() ? 0u : ptrToU32(r.positions.data());
    h.idxPtr = r.indices.empty() ? 0u : ptrToU32(r.indices.data());
    h.matPtr = r.faceMaterials.empty() ? 0u : ptrToU32(r.faceMaterials.data());
    h.srcPtr = r.triangleSources.empty() ? 0u : ptrToU32(r.triangleSources.data());
    h.seamPosPtr = r.seamPositions.empty() ? 0u : ptrToU32(r.seamPositions.data());
    h.seamIdxPtr = r.seamIndices.empty() ? 0u : ptrToU32(r.seamIndices.data());
    h.displayEdgesPtr = r.displayEdges.empty() ? 0u : ptrToU32(r.displayEdges.data());
    h.reportJsonPtr = resSlot->reportJson.empty() ? 0u : ptrToU32(resSlot->reportJson.data());
    h.reportJsonLen = static_cast<u32>(resSlot->reportJson.size());

    const uint32_t handle = gNextBoolHandle++;
    gResults.emplace(handle, std::move(resSlot));
    return handle;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_boolean_finish(
    uint32_t sessionHandle,
    const uint32_t* maskA, uint32_t maskAWords,
    const uint32_t* maskB, uint32_t maskBWords,
    uint32_t readbackBytes, double filterMs,
    const float* cagePoints, uint32_t cagePointFloats,
    const uint32_t* cageLines, uint32_t cageLineUints) {
    return finishBooleanWasmImpl(sessionHandle, maskA, maskAWords, maskB, maskBWords,
                                 readbackBytes, filterMs,
                                 cagePoints, cagePointFloats,
                                 nullptr, 0u,
                                 cageLines, cageLineUints);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_boolean_finish_f64(
    uint32_t sessionHandle,
    const uint32_t* maskA, uint32_t maskAWords,
    const uint32_t* maskB, uint32_t maskBWords,
    uint32_t readbackBytes, double filterMs,
    const double* cagePoints, uint32_t cagePointDoubles,
    const uint32_t* cageLines, uint32_t cageLineUints) {
    return finishBooleanWasmImpl(sessionHandle, maskA, maskAWords, maskB, maskBWords,
                                 readbackBytes, filterMs,
                                 nullptr, 0u,
                                 cagePoints, cagePointDoubles,
                                 cageLines, cageLineUints);
}

FRAME_WASM_EXPORT const WasmBooleanResultHeader* frame_wasm_boolean_result_header(uint32_t handle) {
    auto it = gResults.find(handle);
    return it != gResults.end() ? &it->second->header : nullptr;
}

FRAME_WASM_EXPORT void frame_wasm_boolean_result_free(uint32_t handle) {
    gResults.erase(handle);
}

// =============================================================================
// 2D Planar Spline Boolean ABI (tight binary request & response)
// =============================================================================

FRAME_WASM_EXPORT uint32_t frame_wasm_boolean_planar(const uint8_t* payload, uint32_t payloadLen) {
    setLastError("");
    if (!payload || !readableRange(payload, payloadLen, 1u)) {
        setLastError("Invalid planar Boolean payload");
        return 0u;
    }
    size_t pos = 0;
    u32 opCode = 0, hasCurve = 0, numA = 0, numB = 0;
    if (!readPod(payload, payloadLen, pos, opCode) ||
        !readPod(payload, payloadLen, pos, hasCurve) ||
        !readPod(payload, payloadLen, pos, numA) ||
        !readPod(payload, payloadLen, pos, numB)) {
        setLastError("Truncated planar Boolean header");
        return 0u;
    }
    if (opCode > 2u) {
        setLastError("Unknown planar Boolean operation");
        return 0u;
    }

    auto readContours = [&](u32 nLoops, std::vector<std::vector<std::array<f64, 2>>>& loops) -> bool {
        if (nLoops > (payloadLen - pos) / 4u) return false;
        loops.resize(nLoops);
        for (u32 i = 0; i < nLoops; ++i) {
            u32 len = 0;
            if (!readPod(payload, payloadLen, pos, len)) return false;
            if (len > 200001u || len > (payloadLen - pos) / (2u * sizeof(f64))) return false;
            loops[i].resize(len);
            if (len > 0u) {
                const size_t bytes = static_cast<size_t>(len) * 2u * sizeof(f64);
                std::memcpy(loops[i].data(), payload + pos, bytes);
                pos += bytes;
            }
        }
        return true;
    };

    std::vector<std::vector<std::array<f64, 2>>> contoursA, contoursB;
    if (!readContours(numA, contoursA) || !readContours(numB, contoursB)) {
        setLastError("Truncated planar Boolean contours");
        return 0u;
    }

    PlanarCurveSource src{};
    const PlanarCurveSource* srcPtr = nullptr;
    if (hasCurve) {
        u32 nCurves = 0;
        if (!readPod(payload, payloadLen, pos, nCurves) ||
            nCurves > (payloadLen - pos) / (8u * sizeof(f64) + 20u)) {
            setLastError("Truncated planar curve source");
            return 0u;
        }
        src.curves.resize(nCurves);
        for (u32 i = 0; i < nCurves; ++i) {
            auto& c = src.curves[i];
            if (pos + 8u * sizeof(f64) > payloadLen) { setLastError("Truncated curve cp"); return 0u; }
            std::memcpy(c.cp.data(), payload + pos, 8u * sizeof(f64));
            pos += 8u * sizeof(f64);
            u32 softFlag = 0;
            if (!readPod(payload, payloadLen, pos, c.path) ||
                !readPod(payload, payloadLen, pos, c.piece) ||
                !readPod(payload, payloadLen, pos, softFlag) ||
                !readPod(payload, payloadLen, pos, c.angle)) {
                setLastError("Truncated curve meta");
                return 0u;
            }
            c.soft = softFlag != 0u;
        }
        for (int opIdx = 0; opIdx < 2; ++opIdx) {
            u32 nLoops = 0;
            if (!readPod(payload, payloadLen, pos, nLoops) || nLoops > (payloadLen - pos) / 4u) { setLastError("Truncated curve edges"); return 0u; }
            src.edges[opIdx].resize(nLoops);
            for (u32 li = 0; li < nLoops; ++li) {
                u32 nSpans = 0;
                if (!readPod(payload, payloadLen, pos, nSpans) ||
                    nSpans > (payloadLen - pos) / (sizeof(u32) + 2u * sizeof(f64))) { setLastError("Truncated curve spans"); return 0u; }
                src.edges[opIdx][li].resize(nSpans);
                for (u32 si = 0; si < nSpans; ++si) {
                    auto& sp = src.edges[opIdx][li][si];
                    if (!readPod(payload, payloadLen, pos, sp.curve) ||
                        !readPod(payload, payloadLen, pos, sp.t0) ||
                        !readPod(payload, payloadLen, pos, sp.t1) ||
                        sp.curve >= src.curves.size()) {
                        setLastError("Truncated or invalid curve span");
                        return 0u;
                    }
                }
            }
        }
        srcPtr = &src;
    }

    const PlanarBooleanResult res = evaluatePlanarBoolean(contoursA, contoursB, static_cast<Op>(opCode), srcPtr);
    if (!res.ok) {
        setLastError(res.error.empty() ? "Planar Boolean failed" : res.error);
        return 0u;
    }

    // Encode binary output
    std::vector<uint8_t> out;
    out.reserve(4096);
    const u32 outContoursCount = static_cast<u32>(res.contours.size());
    const u32 outHasCurves = res.hasCurveSource ? 1u : 0u;
    const u32 outCurveContoursCount = static_cast<u32>(res.curveContours.size());
    appendPod(out, outContoursCount);
    appendPod(out, outHasCurves);
    appendPod(out, outCurveContoursCount);
    appendPod(out, res.coincidentPairs);
    appendPod(out, res.addedSamples);
    appendPod(out, res.inputEdges);
    appendPod(out, res.pairTests);
    appendPod(out, res.intersections);
    appendPod(out, res.testedSegments);
    appendPod(out, res.outputEdges);
    appendPod(out, res.outputContours);
    appendPod(out, res.editableSegments);
    appendPod(out, res.refinedJunctions);
    appendPod(out, u32{0}); // align to 8
    appendPod(out, res.alignMs);
    appendPod(out, res.tolerance);
    appendPod(out, res.wallMs);
    appendPod(out, res.maxJunctionResidual);

    for (const auto& loop : res.contours) {
        const u32 len = static_cast<u32>(loop.size());
        appendPod(out, len);
        if (len > 0u) {
            const size_t off = out.size();
            const size_t bytes = static_cast<size_t>(len) * 2u * sizeof(f64);
            out.resize(off + bytes);
            std::memcpy(out.data() + off, loop.data(), bytes);
        }
    }
    if (res.hasCurveSource) {
        for (const auto& loop : res.curveContours) {
            const u32 len = static_cast<u32>(loop.size());
            appendPod(out, len);
            for (const auto& frag : loop) {
                const size_t off = out.size();
                out.resize(off + 8u * sizeof(f64));
                std::memcpy(out.data() + off, frag.cp.data(), 8u * sizeof(f64));
                appendPod(out, frag.curve);
                appendPod(out, u32{frag.soft ? 1u : 0u});
                appendPod(out, frag.t0);
                appendPod(out, frag.t1);
                appendPod(out, frag.angle);
            }
        }
    }
    return storeBytesResult(std::move(out));
}

// =============================================================================
// Direct Kernel Exports for CPU/Browser Unit Tests
// =============================================================================

FRAME_WASM_EXPORT uint32_t frame_wasm_boolean_float_check(
    const float* pos, uint32_t posFloats,
    const uint32_t* idx, uint32_t idxCount,
    uint32_t expectsClosed) {
    setLastError("");
    if (!readableRange(pos, posFloats, sizeof(f32), alignof(f32)) ||
        !readableRange(idx, idxCount, sizeof(u32), alignof(u32))) {
        setLastError("Invalid buffers for boolean_float_check");
        return 0u;
    }
    FloatCheckResult chk{};
    const bool ok = booleanFloatMeshCheck(std::span<const f32>(pos, posFloats),
                                          std::span<const u32>(idx, idxCount),
                                          expectsClosed != 0u, chk);
    std::vector<uint8_t> out;
    out.reserve(32 + chk.repeatCorners.size() * 4);
    appendPod(out, u32{ok ? 1u : 0u});
    appendPod(out, chk.boundaryEdges);
    appendPod(out, chk.nonManifoldEdges);
    appendPod(out, u32{chk.fastPath ? 1u : 0u});
    appendPod(out, u32{chk.topologyValid ? 1u : 0u});
    const u32 repLen = static_cast<u32>(chk.repeatCorners.size());
    appendPod(out, repLen);
    if (repLen > 0u) {
        const size_t off = out.size();
        out.resize(off + repLen * sizeof(u32));
        std::memcpy(out.data() + off, chk.repeatCorners.data(), repLen * sizeof(u32));
    }
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_boolean_display_edges(
    const float* pos, uint32_t posFloats,
    const uint32_t* idx, uint32_t idxCount,
    const float* cagePts, uint32_t cagePtFloats,
    const uint32_t* cageLines, uint32_t cageLineUints,
    const float* seamPos, uint32_t seamPosFloats,
    const uint32_t* seamIdx, uint32_t seamIdxCount,
    const uint32_t* repeatCorners, uint32_t repeatWords) {
    setLastError("");
    if (!readableRange(pos, posFloats, sizeof(f32), alignof(f32)) ||
        !readableRange(idx, idxCount, sizeof(u32), alignof(u32)) ||
        !readableRange(cagePts, cagePtFloats, sizeof(f32), alignof(f32)) ||
        !readableRange(cageLines, cageLineUints, sizeof(u32), alignof(u32)) ||
        !readableRange(seamPos, seamPosFloats, sizeof(f32), alignof(f32)) ||
        !readableRange(seamIdx, seamIdxCount, sizeof(u32), alignof(u32)) ||
        !readableRange(repeatCorners, repeatWords, sizeof(u32), alignof(u32))) {
        setLastError("Invalid buffers for boolean_display_edges");
        return 0u;
    }
    std::vector<u32> repeatVec;
    if (repeatCorners && repeatWords > 0u) repeatVec.assign(repeatCorners, repeatCorners + repeatWords);
    const std::vector<u32> edges = booleanDisplayEdges(
        std::span<const f32>(pos, posFloats),
        std::span<const u32>(idx, idxCount),
        std::span<const f32>(cagePts, cagePtFloats),
        std::span<const u32>(cageLines, cageLineUints),
        std::span<const f32>(seamPos, seamPosFloats),
        std::span<const u32>(seamIdx, seamIdxCount),
        repeatVec.empty() ? nullptr : &repeatVec);
    std::vector<uint8_t> out(edges.size() * sizeof(u32));
    if (!edges.empty()) std::memcpy(out.data(), edges.data(), out.size());
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_boolean_triangulate_pslg(
    const double* xy, uint32_t pointCount,
    const uint32_t* outer, uint32_t outerLen,
    const uint32_t* segs, uint32_t segCount) {
    setLastError("");
    if (!readableStrideRange(xy, static_cast<uint64_t>(pointCount), 2u, sizeof(f64), alignof(f64)) ||
        !readableRange(outer, outerLen, sizeof(u32), alignof(u32)) ||
        !readableStrideRange(segs, static_cast<uint64_t>(segCount), 2u, sizeof(u32), alignof(u32))) {
        setLastError("Invalid buffers for triangulate_pslg");
        return 0u;
    }
    const PslgResult r = triangulatePSLGCore(
        std::span<const f64>(xy, static_cast<size_t>(pointCount) * 2u),
        std::span<const u32>(outer, outerLen),
        std::span<const u32>(segs, static_cast<size_t>(segCount) * 2u));
    std::vector<uint8_t> out;
    out.reserve(8 + r.tris.size() * 12);
    appendPod(out, u32{r.ok ? 1u : 0u});
    const u32 tc = static_cast<u32>(r.tris.size());
    appendPod(out, tc);
    for (const auto& t : r.tris) {
        appendPod(out, t[0]);
        appendPod(out, t[1]);
        appendPod(out, t[2]);
    }
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_boolean_ray_vote_batch(
    const double* pos, uint32_t vertexCount,
    const uint32_t* idx, uint32_t indexCount,
    const double* rays6, uint32_t rayCount) {
    setLastError("");
    if (!readableStrideRange(pos, static_cast<uint64_t>(vertexCount), 3u, sizeof(f64), alignof(f64)) ||
        !readableRange(idx, indexCount, sizeof(u32), alignof(u32)) ||
        !readableStrideRange(rays6, static_cast<uint64_t>(rayCount), 6u, sizeof(f64), alignof(f64))) {
        setLastError("Invalid buffers for ray_vote_batch");
        return 0u;
    }
    PreparedMesh m{};
    m.pos.assign(pos, pos + static_cast<size_t>(vertexCount) * 3u);
    m.triV.assign(idx, idx + indexCount);
    m.faceCount = indexCount / 3u;

    std::vector<i32> votes(rayCount, 0);
    for (u32 r = 0; r < rayCount; ++r) {
        const size_t o = static_cast<size_t>(r) * 6u;
        votes[r] = rayVote(m, rays6[o], rays6[o + 1], rays6[o + 2], rays6[o + 3], rays6[o + 4], rays6[o + 5]);
    }
    const u32 nodeCount = m.hasRayTree ? static_cast<u32>(m.rayTree.nodes.size()) : 0u;

    std::vector<std::pair<u32, u32>> sampleLeaves;
    if (m.hasRayTree) {
        sampleLeaves = queryRayLeaves(m, -1.0, 0.2, 0.2, 1.0, 0.001, 0.001);
    }

    std::vector<uint8_t> out;
    out.reserve(16 + votes.size() * 4 + sampleLeaves.size() * 8);
    appendPod(out, nodeCount);
    appendPod(out, m.faceCount);
    appendPod(out, rayCount);
    appendPod(out, static_cast<u32>(sampleLeaves.size()));
    if (!votes.empty()) {
        const size_t off = out.size();
        out.resize(off + votes.size() * sizeof(i32));
        std::memcpy(out.data() + off, votes.data(), votes.size() * sizeof(i32));
    }
    for (const auto& [s, e] : sampleLeaves) {
        appendPod(out, s);
        appendPod(out, e);
    }
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_boolean_ray_leaves_check(
    const double* pos, uint32_t vertexCount,
    const uint32_t* idx, uint32_t indexCount,
    const double* rays6, uint32_t rayCount) {
    setLastError("");
    if (!readableStrideRange(pos, static_cast<uint64_t>(vertexCount), 3u, sizeof(f64), alignof(f64)) ||
        !readableRange(idx, indexCount, sizeof(u32), alignof(u32)) ||
        !readableStrideRange(rays6, static_cast<uint64_t>(rayCount), 6u, sizeof(f64), alignof(f64))) {
        setLastError("Invalid buffers for ray_leaves_check");
        return 0u;
    }
    PreparedMesh m{};
    m.pos.assign(pos, pos + static_cast<size_t>(vertexCount) * 3u);
    m.triV.assign(idx, idx + indexCount);
    m.faceCount = indexCount / 3u;
    const RayTree& tree = ensureRayTree(m);

    std::vector<uint8_t> out;
    out.reserve(64 + rayCount * 32);
    appendPod(out, static_cast<u32>(tree.nodes.size()));
    appendPod(out, rayCount);
    for (u32 r = 0; r < rayCount; ++r) {
        const size_t o = static_cast<size_t>(r) * 6u;
        const auto leaves = queryRayLeaves(m, rays6[o], rays6[o + 1], rays6[o + 2],
                                           rays6[o + 3], rays6[o + 4], rays6[o + 5]);
        appendPod(out, static_cast<u32>(m.rayTree.nodes.size()));
        appendPod(out, static_cast<u32>(leaves.size()));
        for (const auto& [s, e] : leaves) {
            appendPod(out, s);
            appendPod(out, e);
        }
    }
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_boolean_topo_check(
    const float* pos, uint32_t vertexCount,
    const uint32_t* idx, uint32_t indexCount,
    uint32_t off,
    const uint32_t* queries3, uint32_t queryCount) {
    setLastError("");
    if (!readableStrideRange(pos, static_cast<uint64_t>(vertexCount), 3u, sizeof(f32), alignof(f32)) ||
        !readableRange(idx, indexCount, sizeof(u32), alignof(u32)) ||
        !readableStrideRange(queries3, static_cast<uint64_t>(queryCount), 3u, sizeof(u32), alignof(u32))) {
        setLastError("Invalid buffers for topo_check");
        return 0u;
    }
    PreparedMesh m{};
    if (!prepareMeshFlat(pos, vertexCount, idx, indexCount, nullptr, m, false)) {
        setLastError("prepareMeshFlat failed in topo_check");
        return 0u;
    }
    const FaceTopo T = buildFaceTopo(m, off);
    std::vector<i32> answers(queryCount, -1);
    for (u32 q = 0; q < queryCount; ++q) {
        const size_t o = static_cast<size_t>(q) * 3u;
        answers[q] = edgeNeighbor(T, queries3[o], queries3[o + 1], queries3[o + 2]);
    }
    std::vector<uint8_t> out;
    out.reserve(32 + m.triV.size() * 8 + T.adj.size() * 4 + answers.size() * 4);
    appendPod(out, m.faceCount);
    appendPod(out, m.edgeCount);
    appendPod(out, m.stats.windingRepairs);
    appendPod(out, m.stats.nonManifoldEdges);
    appendPod(out, static_cast<u32>(m.triV.size()));
    appendPod(out, static_cast<u32>(T.adj.size()));
    appendPod(out, queryCount);
    if (!m.triV.empty()) {
        const size_t base = out.size();
        out.resize(base + m.triV.size() * sizeof(u32));
        std::memcpy(out.data() + base, m.triV.data(), m.triV.size() * sizeof(u32));
    }
    if (!m.triE.empty()) {
        const size_t base = out.size();
        out.resize(base + m.triE.size() * sizeof(u32));
        std::memcpy(out.data() + base, m.triE.data(), m.triE.size() * sizeof(u32));
    }
    if (!T.adj.empty()) {
        const size_t base = out.size();
        out.resize(base + T.adj.size() * sizeof(i32));
        std::memcpy(out.data() + base, T.adj.data(), T.adj.size() * sizeof(i32));
    }
    if (!answers.empty()) {
        const size_t base = out.size();
        out.resize(base + answers.size() * sizeof(i32));
        std::memcpy(out.data() + base, answers.data(), answers.size() * sizeof(i32));
    }
    return storeBytesResult(std::move(out));
}

} // namespace frame::wasm_abi

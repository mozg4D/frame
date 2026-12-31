#include "frame_wasm_abi.hpp"
#include "geometry/boolean_kernel.hpp"
#include "core/expansion_budget.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstddef>
#include <type_traits>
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

// Byte offsets into the live report. No vectors or allocator state cross this interface.
// Keep the order in sync with readFrameBooleanResult in the module loader.
static_assert(std::is_standard_layout_v<BooleanReport> && sizeof(BooleanReport) < 65536);
static_assert(std::is_standard_layout_v<PreparedStats> && std::is_standard_layout_v<FloatCheckResult>);
constexpr size_t kInputA = offsetof(BooleanReport, preflightA);
constexpr size_t kInputB = offsetof(BooleanReport, preflightB);
constexpr size_t kTransfer = offsetof(BooleanReport, postTransfer);
constexpr uint16_t kReportOffsets[] = {
    /*  0 */ offsetof(BooleanReport, usedGpuFilter), offsetof(BooleanReport, gpuInputTriangles),
    /*  2 */ offsetof(BooleanReport, gpuCandidateTriangles), offsetof(BooleanReport, gpuReadbackBytes),
    /*  4 */ offsetof(BooleanReport, gpuFilterMs), offsetof(BooleanReport, crossingSeamVertices),
    /*  6 */ offsetof(BooleanReport, topologyValid), offsetof(BooleanReport, ambiguous),
    /*  8 */ offsetof(BooleanReport, grid), offsetof(BooleanReport, pairClass),
    /* 10 */ offsetof(BooleanReport, rasterMode), offsetof(BooleanReport, p32),
    /* 12 */ offsetof(BooleanReport, uniquePairs), offsetof(BooleanReport, aabbPairs),
    /* 14 */ offsetof(BooleanReport, facePairs), offsetof(BooleanReport, exactPairs),
    /* 16 */ offsetof(BooleanReport, segmentHits), offsetof(BooleanReport, coplanarPairs),
    /* 18 */ offsetof(BooleanReport, coplanarSuppressed), offsetof(BooleanReport, cutFaces),
    /* 20 */ offsetof(BooleanReport, bandPieces), offsetof(BooleanReport, classifierQueries),
    /* 22 */ offsetof(BooleanReport, twoSidedPieces), kInputA + offsetof(PreparedStats, boundaryEdges),
    /* 24 */ kInputB + offsetof(PreparedStats, boundaryEdges), kInputA + offsetof(PreparedStats, nonManifoldEdges),
    /* 26 */ kInputB + offsetof(PreparedStats, nonManifoldEdges), kInputA + offsetof(PreparedStats, windingRepairs),
    /* 28 */ kInputB + offsetof(PreparedStats, windingRepairs), kInputA + offsetof(PreparedStats, windingConflicts),
    /* 30 */ kInputB + offsetof(PreparedStats, windingConflicts), kInputA + offsetof(PreparedStats, shellNestingAmbiguous),
    /* 32 */ kInputB + offsetof(PreparedStats, shellNestingAmbiguous), kInputA + offsetof(PreparedStats, droppedDegenerate),
    /* 34 */ kInputB + offsetof(PreparedStats, droppedDegenerate), kInputA + offsetof(PreparedStats, droppedDuplicate),
    /* 36 */ kInputB + offsetof(PreparedStats, droppedDuplicate), kInputA + offsetof(PreparedStats, quality),
    /* 38 */ kInputB + offsetof(PreparedStats, quality), offsetof(BooleanReport, preflightMs),
    /* 40 */ offsetof(BooleanReport, preparationWorkers), offsetof(BooleanReport, patchCacheMs),
    /* 42 */ offsetof(BooleanReport, discoveryMs), offsetof(BooleanReport, backendMs),
    /* 44 */ offsetof(BooleanReport, totalMs), offsetof(BooleanReport, canonicalizeMs),
    /* 46 */ offsetof(BooleanReport, classifyMs), offsetof(BooleanReport, splitMs),
    /* 48 */ offsetof(BooleanReport, bandGraphMs), offsetof(BooleanReport, assemblyMs),
    /* 50 */ offsetof(BooleanReport, orientationWarnings), offsetof(BooleanReport, newDefectCount),
    /* 52 */ offsetof(BooleanReport, inheritedDefects), offsetof(BooleanReport, disjointBounds),
    /* 54 */ offsetof(BooleanReport, postprocessMs), offsetof(BooleanReport, transferTrusted),
    /* 56 */ offsetof(BooleanReport, trusted), offsetof(BooleanReport, watertight),
    /* 58 */ offsetof(BooleanReport, empty), kTransfer + offsetof(FloatCheckResult, weldedVertices),
    /* 60 */ kTransfer + offsetof(FloatCheckResult, tolerance), kTransfer + offsetof(FloatCheckResult, droppedDegenerate),
    /* 62 */ kTransfer + offsetof(FloatCheckResult, droppedDuplicate), kTransfer + offsetof(FloatCheckResult, conformedEdges),
    /* 64 */ kTransfer + offsetof(FloatCheckResult, boundaryEdges), kTransfer + offsetof(FloatCheckResult, nonManifoldEdges),
    /* 66 */ offsetof(BooleanReport, expectsClosed), kTransfer + offsetof(FloatCheckResult, fastPath),
    /* 68 */ offsetof(BooleanReport, displayEdgeMs),
};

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

FRAME_WASM_EXPORT uint32_t frame_wasm_boolean_finish_f64(
    uint32_t sessionHandle,
    const uint32_t* maskA, uint32_t maskAWords,
    const uint32_t* maskB, uint32_t maskBWords,
    uint32_t readbackBytes, double filterMs,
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
        {},
        std::span<const u32>(cageLines, cageLineUints),
        std::span<const f64>(cagePointsF64, cagePointDoubles));
    if (!resSlot->result.ok) {
        setLastError(resSlot->result.error.empty() ? "Boolean evaluation failed" : resSlot->result.error);
        return 0u;
    }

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
    h.reportPtr = ptrToU32(&r.report);
    h.reportOffsetsPtr = ptrToU32(kReportOffsets);
    h.localOriginPtr = r.hasLocalOrigin ? ptrToU32(r.localOrigin.data()) : 0u;

    const uint32_t handle = gNextBoolHandle++;
    gResults.emplace(handle, std::move(resSlot));
    return handle;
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

    ExpansionBudget heap{ExpansionBudget::remainingBytes()};
    auto readContours = [&](u32 nLoops, std::vector<std::vector<std::array<f64, 2>>>& loops) -> bool {
        if (nLoops > (payloadLen - pos) / 4u || !heap.reserve(loops, nLoops)) return false;
        loops.resize(nLoops);
        for (u32 i = 0; i < nLoops; ++i) {
            u32 len = 0;
            if (!readPod(payload, payloadLen, pos, len)) return false;
            if (len > (payloadLen - pos) / (2u * sizeof(f64)) || !heap.reserve(loops[i], len)) return false;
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
            nCurves > (payloadLen - pos) / (8u * sizeof(f64) + 20u) || !heap.reserve(src.curves, nCurves)) {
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
            if (!readPod(payload, payloadLen, pos, nLoops) || nLoops > (payloadLen - pos) / 4u ||
                !heap.reserve(src.edges[opIdx], nLoops)) { setLastError("Invalid curve edges"); return 0u; }
            src.edges[opIdx].resize(nLoops);
            for (u32 li = 0; li < nLoops; ++li) {
                u32 nSpans = 0;
                if (!readPod(payload, payloadLen, pos, nSpans) ||
                    nSpans > (payloadLen - pos) / (sizeof(u32) + 2u * sizeof(f64)) ||
                    !heap.reserve(src.edges[opIdx][li], nSpans)) { setLastError("Invalid curve spans"); return 0u; }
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
    u64 encodedBytes = 14 * sizeof(u32) + 4 * sizeof(f64);
    for (const auto& loop : res.contours) encodedBytes += sizeof(u32) + u64(loop.size()) * 2 * sizeof(f64);
    for (const auto& loop : res.curveContours) encodedBytes += sizeof(u32) + u64(loop.size()) * (11 * sizeof(f64) + 2 * sizeof(u32));
    if (!ExpansionBudget{ExpansionBudget::remainingBytes()}.reserve(out, encodedBytes)) {
        setLastError("Planar Boolean result does not fit in memory");
        return 0;
    }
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

} // namespace frame::wasm_abi

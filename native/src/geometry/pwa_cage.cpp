#include "geometry/cage_resolver.hpp"
#include "geometry/pwa_cage.hpp"
#include "geometry/spline_primitives.hpp"
#include "geometry/spline_sampling.hpp"

#include <quickjs.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_map>

namespace frame::cad {
namespace {

constexpr unsigned char source[] = {
#include "frame_cage.inc"
};

JSValue encodeUtf8(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc != 1) return JS_ThrowTypeError(ctx, "Expected a string");
    size_t length = 0;
    const char* text = JS_ToCStringLen(ctx, &length, argv[0]);
    if (!text) return JS_EXCEPTION;
    JSValue result = JS_NewArrayBufferCopy(ctx, reinterpret_cast<const u8*>(text), length);
    JS_FreeCString(ctx, text);
    return result;
}

JSValue decodeUtf8(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc != 1) return JS_ThrowTypeError(ctx, "Expected UTF-8 bytes");
    size_t offset = 0, length = 0, size = 0;
    JSValue buffer = JS_GetTypedArrayBuffer(ctx, argv[0], &offset, &length, nullptr);
    if (JS_IsException(buffer)) return JS_EXCEPTION;
    const auto* bytes = JS_GetArrayBuffer(ctx, &size, buffer);
    JSValue result = bytes && offset <= size && length <= size - offset
        ? JS_NewStringLen(ctx, reinterpret_cast<const char*>(bytes + offset), length)
        : JS_ThrowRangeError(ctx, "Invalid UTF-8 span");
    JS_FreeValue(ctx, buffer);
    return result;
}

bool readCp12(JSContext* ctx, JSValueConst arg, Vec3d cp[4]) {
    size_t offset = 0, length = 0, size = 0;
    const u8* bytes = nullptr;
    JSValue buffer = JS_UNDEFINED;
    if (JS_IsArrayBuffer(arg)) {
        bytes = JS_GetArrayBuffer(ctx, &size, arg);
        length = size;
    } else {
        buffer = JS_GetTypedArrayBuffer(ctx, arg, &offset, &length, nullptr);
        if (JS_IsException(buffer)) return false;
        bytes = JS_GetArrayBuffer(ctx, &size, buffer);
    }
    const bool ok = bytes && offset <= size && length <= size - offset && length == 12u * sizeof(f64);
    if (ok) {
        f64 raw[12];
        std::memcpy(raw, bytes + offset, sizeof(raw));
        for (i32 k = 0; k < 4; ++k) {
            cp[k] = {raw[3 * k], raw[3 * k + 1], raw[3 * k + 2]};
        }
    }
    if (!JS_IsUndefined(buffer)) JS_FreeValue(ctx, buffer);
    if (!ok && !JS_HasException(ctx)) JS_ThrowRangeError(ctx, "Expected 12 Float64 control coordinates");
    return ok;
}

JSValue nativeSplineAdaptiveBreaks(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc != 2) return JS_ThrowTypeError(ctx, "Expected (cpBuf, angle)");
    Vec3d cp[4];
    if (!readCp12(ctx, argv[0], cp)) return JS_EXCEPTION;
    f64 angle = 10.0;
    if (JS_ToFloat64(ctx, &angle, argv[1]) < 0) return JS_EXCEPTION;
    std::vector<spline_sampling::AdaptiveBreak> breaks;
    if (!spline_sampling::adaptiveCubicBreaks(cp, angle, breaks)) {
        return JS_ThrowRangeError(ctx, "Invalid cubic control points");
    }
    std::vector<f64> ts(breaks.size());
    std::vector<u8> flags(breaks.size());
    for (size_t i = 0; i < breaks.size(); ++i) {
        ts[i] = breaks[i].t;
        flags[i] = breaks[i].flags;
    }
    JSValue arr = JS_NewArray(ctx);
    if (JS_IsException(arr)) return JS_EXCEPTION;
    JSValue tBuf = JS_NewArrayBufferCopy(ctx, reinterpret_cast<const u8*>(ts.data()), ts.size() * sizeof(f64));
    if (JS_IsException(tBuf) || JS_SetPropertyUint32(ctx, arr, 0, tBuf) < 0) {
        JS_FreeValue(ctx, arr);
        return JS_EXCEPTION;
    }
    JSValue fBuf = JS_NewArrayBufferCopy(ctx, flags.data(), flags.size());
    if (JS_IsException(fBuf) || JS_SetPropertyUint32(ctx, arr, 1, fBuf) < 0) {
        JS_FreeValue(ctx, arr);
        return JS_EXCEPTION;
    }
    return arr;
}

JSValue nativeSplineStationaryParams(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc != 1) return JS_ThrowTypeError(ctx, "Expected (cpBuf)");
    Vec3d cp[4];
    if (!readCp12(ctx, argv[0], cp)) return JS_EXCEPTION;
    std::vector<f64> roots;
    spline_sampling::stationaryParameters(cp, roots);
    const u8 dummy = 0;
    return JS_NewArrayBufferCopy(
        ctx,
        roots.empty() ? &dummy : reinterpret_cast<const u8*>(roots.data()),
        roots.size() * sizeof(f64)
    );
}

JSValue nativeSplineTurnIntegral(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc != 4) return JS_ThrowTypeError(ctx, "Expected (cpBuf, lo, hi, tol)");
    Vec3d cp[4];
    if (!readCp12(ctx, argv[0], cp)) return JS_EXCEPTION;
    f64 lo = 0.0, hi = 1.0, tol = 1e-5;
    if (JS_ToFloat64(ctx, &lo, argv[1]) < 0 ||
        JS_ToFloat64(ctx, &hi, argv[2]) < 0 ||
        JS_ToFloat64(ctx, &tol, argv[3]) < 0) {
        return JS_EXCEPTION;
    }
    return JS_NewFloat64(ctx, spline_sampling::splineTurnIntegral(cp, lo, hi, tol));
}

JSValue readCageFromJs(JSContext* ctx, JSValueConst obj, SplineCageData& cage) {
    cage = SplineCageData{};
    const JSValue approxObj = JS_GetPropertyStr(ctx, obj, "approximation");
    if (JS_IsObject(approxObj)) {
        const JSValue angVal = JS_GetPropertyStr(ctx, approxObj, "angle");
        f64 ang = 10.0;
        if (JS_IsNumber(angVal) && JS_ToFloat64(ctx, &ang, angVal) == 0 && std::isfinite(ang) && ang != 0.0) {
            cage.approxAngle = std::max(1.0, std::floor(ang + 0.5));
        }
        JS_FreeValue(ctx, angVal);
    }
    JS_FreeValue(ctx, approxObj);

    const JSValue vertsObj = JS_GetPropertyStr(ctx, obj, "vertices");
    std::unordered_map<std::string, u32> vIdx;
    if (JS_IsObject(vertsObj)) {
        JSPropertyEnum* props = nullptr;
        uint32_t count = 0;
        if (JS_GetOwnPropertyNames(ctx, &props, &count, vertsObj, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) == 0) {
            cage.vertices.reserve(count);
            for (uint32_t i = 0; i < count; ++i) {
                const char* key = JS_AtomToCString(ctx, props[i].atom);
                if (!key) continue;
                const JSValue val = JS_GetProperty(ctx, vertsObj, props[i].atom);
                Vec3d p{std::numeric_limits<f64>::quiet_NaN(), std::numeric_limits<f64>::quiet_NaN(), std::numeric_limits<f64>::quiet_NaN()};
                if (JS_IsArray(val)) {
                    f64 coords[3]{p.x, p.y, p.z};
                    for (uint32_t k = 0; k < 3; ++k) {
                        const JSValue cv = JS_GetPropertyUint32(ctx, val, k);
                        if (JS_IsUndefined(cv)) { coords[k] = std::numeric_limits<f64>::quiet_NaN(); }
                        else { JS_ToFloat64(ctx, &coords[k], cv); }
                        JS_FreeValue(ctx, cv);
                    }
                    p = {coords[0], coords[1], coords[2]};
                }
                JS_FreeValue(ctx, val);
                vIdx.emplace(key, static_cast<u32>(cage.vertices.size()));
                cage.vertices.push_back({key, p});
                JS_FreeCString(ctx, key);
            }
            JS_FreePropertyEnum(ctx, props, count);
        }
    }
    JS_FreeValue(ctx, vertsObj);

    auto readVec = [&](JSValueConst parent, const char* name, Vec3d fallback) -> Vec3d {
        const JSValue v = JS_GetPropertyStr(ctx, parent, name);
        Vec3d out = fallback;
        if (JS_IsArray(v)) {
            f64 c[3]{0.0, 0.0, 0.0};
            for (uint32_t k = 0; k < 3; ++k) {
                const JSValue cv = JS_GetPropertyUint32(ctx, v, k);
                if (JS_ToFloat64(ctx, &c[k], cv) != 0) c[k] = std::numeric_limits<f64>::quiet_NaN();
                JS_FreeValue(ctx, cv);
            }
            out = {c[0], c[1], c[2]};
        }
        JS_FreeValue(ctx, v);
        return out;
    };

    const JSValue segsObj = JS_GetPropertyStr(ctx, obj, "segments");
    std::unordered_map<std::string, u32> sIdx;
    if (JS_IsObject(segsObj)) {
        JSPropertyEnum* props = nullptr;
        uint32_t count = 0;
        if (JS_GetOwnPropertyNames(ctx, &props, &count, segsObj, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) == 0) {
            cage.segments.reserve(count);
            for (uint32_t i = 0; i < count; ++i) {
                const char* key = JS_AtomToCString(ctx, props[i].atom);
                if (!key) continue;
                const JSValue sv = JS_GetProperty(ctx, segsObj, props[i].atom);
                SplineSegment seg{};
                seg.id = key;
                seg.a = kInvalidU32;
                seg.b = kInvalidU32;
                if (JS_IsObject(sv)) {
                    const JSValue aVal = JS_GetPropertyStr(ctx, sv, "a");
                    const JSValue bVal = JS_GetPropertyStr(ctx, sv, "b");
                    const char* aStr = JS_ToCString(ctx, aVal);
                    const char* bStr = JS_ToCString(ctx, bVal);
                    if (aStr) { if (auto it = vIdx.find(aStr); it != vIdx.end()) seg.a = it->second; JS_FreeCString(ctx, aStr); }
                    if (bStr) { if (auto it = vIdx.find(bStr); it != vIdx.end()) seg.b = it->second; JS_FreeCString(ctx, bStr); }
                    JS_FreeValue(ctx, aVal);
                    JS_FreeValue(ctx, bVal);
                    seg.ha = readVec(sv, "ha", {0.0, 0.0, 0.0});
                    seg.hb = readVec(sv, "hb", {0.0, 0.0, 0.0});
                    const JSValue bnd = JS_GetPropertyStr(ctx, sv, "boundary");
                    if (JS_ToBool(ctx, bnd) == 1) { seg.hasBoundary = true; seg.boundary = true; }
                    JS_FreeValue(ctx, bnd);
                    const JSValue sft = JS_GetPropertyStr(ctx, sv, "soft");
                    if (JS_ToBool(ctx, sft) == 1) { seg.hasSoft = true; seg.soft = true; }
                    JS_FreeValue(ctx, sft);
                    const JSValue apObj = JS_GetPropertyStr(ctx, sv, "approximation");
                    if (JS_IsObject(apObj)) {
                        const JSValue aa = JS_GetPropertyStr(ctx, apObj, "angle");
                        f64 av = 0.0;
                        if (JS_ToFloat64(ctx, &av, aa) == 0 && std::isfinite(av) && av != 0.0) seg.approxAngle = av;
                        JS_FreeValue(ctx, aa);
                    }
                    JS_FreeValue(ctx, apObj);
                }
                JS_FreeValue(ctx, sv);
                sIdx.emplace(key, static_cast<u32>(cage.segments.size()));
                cage.segments.push_back(std::move(seg));
                JS_FreeCString(ctx, key);
            }
            JS_FreePropertyEnum(ctx, props, count);
        }
    }
    JS_FreeValue(ctx, segsObj);

    const JSValue seqsVal = JS_GetPropertyStr(ctx, obj, "sequences");
    if (JS_IsArray(seqsVal)) {
        const JSValue lenVal = JS_GetPropertyStr(ctx, seqsVal, "length");
        uint32_t qCount = 0;
        JS_ToUint32(ctx, &qCount, lenVal);
        JS_FreeValue(ctx, lenVal);
        cage.sequences.reserve(qCount);
        for (uint32_t i = 0; i < qCount; ++i) {
            const JSValue qv = JS_GetPropertyUint32(ctx, seqsVal, i);
            SplineSequence seq{};
            seq.first = kInvalidU32;
            if (JS_IsObject(qv)) {
                const JSValue cl = JS_GetPropertyStr(ctx, qv, "closed");
                seq.closed = JS_ToBool(ctx, cl) == 1;
                JS_FreeValue(ctx, cl);
                const JSValue fv = JS_GetPropertyStr(ctx, qv, "first");
                if (JS_IsString(fv)) {
                    const char* fs = JS_ToCString(ctx, fv);
                    if (fs) { if (auto it = vIdx.find(fs); it != vIdx.end()) seq.first = it->second; JS_FreeCString(ctx, fs); }
                }
                JS_FreeValue(ctx, fv);
                const JSValue sv = JS_GetPropertyStr(ctx, qv, "segments");
                if (JS_IsArray(sv)) {
                    const JSValue slv = JS_GetPropertyStr(ctx, sv, "length");
                    uint32_t slen = 0;
                    JS_ToUint32(ctx, &slen, slv);
                    JS_FreeValue(ctx, slv);
                    seq.segments.reserve(slen);
                    for (uint32_t j = 0; j < slen; ++j) {
                        const JSValue item = JS_GetPropertyUint32(ctx, sv, j);
                        const char* ss = JS_ToCString(ctx, item);
                        u32 idx = kInvalidU32;
                        if (ss) { if (auto it = sIdx.find(ss); it != sIdx.end()) idx = it->second; JS_FreeCString(ctx, ss); }
                        seq.segments.push_back(idx);
                        JS_FreeValue(ctx, item);
                    }
                }
                JS_FreeValue(ctx, sv);
            }
            JS_FreeValue(ctx, qv);
            cage.sequences.push_back(std::move(seq));
        }
    }
    JS_FreeValue(ctx, seqsVal);
    return JS_UNDEFINED;
}

JSValue resolveResultToJs(JSContext* ctx, const SplineCageData& cage, const cage_resolver::ResolveResult& res, JSValueConst previous) {
    if (res.reusedPrevious && JS_IsObject(previous)) {
        JSValue out = JS_NewObject(ctx);
        JS_SetPropertyStr(ctx, out, "_reused", JS_NewBool(ctx, 1));
        return out;
    }

    auto makeCells = [&](const std::vector<cage_resolver::ResolvedCell>& list) -> JSValue {
        JSValue arr = JS_NewArray(ctx);
        for (size_t i = 0; i < list.size(); ++i) {
            const auto& c = list[i];
            JSValue obj = JS_NewObject(ctx);
            JS_SetPropertyStr(ctx, obj, "id", JS_NewUint32(ctx, c.id));
            JS_SetPropertyStr(ctx, obj, "planar", JS_NewBool(ctx, c.planar));
            JS_SetPropertyStr(ctx, obj, "sides", JS_NewUint32(ctx, c.sides));
            if (c.hasArea) JS_SetPropertyStr(ctx, obj, "area", JS_NewFloat64(ctx, c.area));
            else if (!res.diagnostics.translatedRings) JS_SetPropertyStr(ctx, obj, "area", JS_NULL);
            JSValue loops = JS_NewArray(ctx);
            for (size_t li = 0; li < c.loops.size(); ++li) {
                JSValue lp = JS_NewArray(ctx);
                for (size_t ri = 0; ri < c.loops[li].size(); ++ri) {
                    const auto& ref = c.loops[li][ri];
                    JSValue ro = JS_NewObject(ctx);
                    JS_SetPropertyStr(ctx, ro, "edge", JS_NewString(ctx, cage.segments[ref.edge].id.c_str()));
                    JS_SetPropertyStr(ctx, ro, "reversed", JS_NewBool(ctx, ref.reversed));
                    JS_SetPropertyUint32(ctx, lp, static_cast<uint32_t>(ri), ro);
                }
                JS_SetPropertyUint32(ctx, loops, static_cast<uint32_t>(li), lp);
            }
            JS_SetPropertyStr(ctx, obj, "loops", loops);
            JS_SetPropertyUint32(ctx, arr, static_cast<uint32_t>(i), obj);
        }
        return arr;
    };
    auto makeSegArr = [&](const std::vector<u32>& list) -> JSValue {
        JSValue arr = JS_NewArray(ctx);
        for (size_t i = 0; i < list.size(); ++i) {
            JS_SetPropertyUint32(ctx, arr, static_cast<uint32_t>(i), JS_NewString(ctx, cage.segments[list[i]].id.c_str()));
        }
        return arr;
    };

    JSValue out = JS_NewObject(ctx);
    const char* status = res.status == cage_resolver::ResolveStatus::ClosedCandidate ? "closed-candidate"
        : res.status == cage_resolver::ResolveStatus::SurfaceOpen ? "surface-open" : "unresolved";
    JS_SetPropertyStr(ctx, out, "sourceClosed", JS_NewBool(ctx, res.sourceClosed));
    JS_SetPropertyStr(ctx, out, "status", JS_NewString(ctx, status));
    JS_SetPropertyStr(ctx, out, "fills", makeCells(res.fills));
    JS_SetPropertyStr(ctx, out, "holes", JS_NewArray(ctx));
    JS_SetPropertyStr(ctx, out, "discarded", makeCells(res.discarded));
    JS_SetPropertyStr(ctx, out, "shell", makeCells(res.shell));
    JS_SetPropertyStr(ctx, out, "boundaryEdges", makeSegArr(res.boundaryEdges));
    JS_SetPropertyStr(ctx, out, "unusedEdges", makeSegArr(res.unusedEdges));
    if (!res.selectionKey.empty()) JS_SetPropertyStr(ctx, out, "_selectionKey", JS_NewString(ctx, res.selectionKey.c_str()));
    if (res.hasRingHardEdges) JS_SetPropertyStr(ctx, out, "ringHardEdges", makeSegArr(res.ringHardEdges));
    else if (res.diagnostics.translatedRings) JS_SetPropertyStr(ctx, out, "ringHardEdges", JS_NULL);

    const auto& d = res.diagnostics;
    JSValue diag = JS_NewObject(ctx);
    if (d.translatedRings) {
        JS_SetPropertyStr(ctx, diag, "translatedRings", JS_NewBool(ctx, 1));
        JS_SetPropertyStr(ctx, diag, "components", JS_NewUint32(ctx, d.components));
        JS_SetPropertyStr(ctx, diag, "genus", JS_NewFloat64(ctx, d.genus));
        JS_SetPropertyStr(ctx, diag, "eulerCharacteristic", JS_NewInt32(ctx, d.eulerCharacteristic));
        JS_SetPropertyStr(ctx, diag, "vertexManifold", JS_NewBool(ctx, 1));
        JS_SetPropertyStr(ctx, diag, "cycleSearchComplete", JS_NewBool(ctx, 1));
        JS_SetPropertyStr(ctx, diag, "selectionSearchComplete", JS_NewBool(ctx, 1));
        JS_SetPropertyStr(ctx, diag, "candidateCapReached", JS_NewBool(ctx, 0));
        JS_SetPropertyStr(ctx, diag, "ambiguousSelection", JS_NewBool(ctx, 0));
        JS_SetPropertyStr(ctx, diag, "unresolvedBoundary", JS_NewArray(ctx));
        JS_SetPropertyStr(ctx, diag, "pinchedVertices", JS_NewUint32(ctx, 0));
        JS_SetPropertyStr(ctx, diag, "planarRule", JS_NewString(ctx, "even-odd"));
        JS_SetPropertyStr(ctx, diag, "planarSideLimit", JS_NULL);
    } else {
        if (d.hasReason) JS_SetPropertyStr(ctx, diag, "reason", JS_NewString(ctx, d.reason.c_str()));
        JS_SetPropertyStr(ctx, diag, "geometricIntersectionCheck", JS_NewBool(ctx, d.geometricIntersectionCheck));
        JS_SetPropertyStr(ctx, diag, "externalShellValidator", JS_NewBool(ctx, d.externalShellValidator));
        JS_SetPropertyStr(ctx, diag, "guarantee", JS_NewString(ctx, d.guarantee.c_str()));
        JS_SetPropertyStr(ctx, diag, "maxCandidateSides", JS_NewUint32(ctx, d.maxCandidateSides));
        if (d.hasPlanes) JS_SetPropertyStr(ctx, diag, "planes", JS_NewUint32(ctx, d.planes));
        if (d.hasPlanarRegions) JS_SetPropertyStr(ctx, diag, "planarRegions", JS_NewUint32(ctx, d.planarRegions));
        if (d.hasPlanarHoles) JS_SetPropertyStr(ctx, diag, "planarHoles", JS_NewUint32(ctx, d.planarHoles));
        if (d.hasPlanarRule) JS_SetPropertyStr(ctx, diag, "planarRule", JS_NewString(ctx, d.planarRule.c_str()));
        if (d.hasCycleVisits) JS_SetPropertyStr(ctx, diag, "cycleVisits", JS_NewUint32(ctx, d.cycleVisits));
        if (d.hasCycleSearchComplete) JS_SetPropertyStr(ctx, diag, "cycleSearchComplete", JS_NewBool(ctx, d.cycleSearchComplete));
        if (d.planarCycleShortcut) JS_SetPropertyStr(ctx, diag, "planarCycleShortcut", JS_NewBool(ctx, 1));
        if (d.hasInternalPlanarPartitionsSkipped) JS_SetPropertyStr(ctx, diag, "internalPlanarPartitionsSkipped", JS_NewUint32(ctx, d.internalPlanarPartitionsSkipped));
        if (d.hasCandidates) JS_SetPropertyStr(ctx, diag, "candidates", JS_NewUint32(ctx, d.candidates));
        if (d.hasCandidateCapReached) JS_SetPropertyStr(ctx, diag, "candidateCapReached", JS_NewBool(ctx, d.candidateCapReached));
        if (d.hasSearchNodes) JS_SetPropertyStr(ctx, diag, "searchNodes", JS_NewUint32(ctx, d.searchNodes));
        if (d.hasSelectionSearchComplete) JS_SetPropertyStr(ctx, diag, "selectionSearchComplete", JS_NewBool(ctx, d.selectionSearchComplete));
        if (d.hasImprovingSolutions) JS_SetPropertyStr(ctx, diag, "improvingSolutions", JS_NewUint32(ctx, d.improvingSolutions));
        if (d.hasScore) JS_SetPropertyStr(ctx, diag, "score", JS_NewFloat64(ctx, d.score));
        else if (d.hasSelectionSearchComplete) JS_SetPropertyStr(ctx, diag, "score", JS_NULL);
        if (d.hasAmbiguousSelection) JS_SetPropertyStr(ctx, diag, "ambiguousSelection", JS_NewBool(ctx, d.ambiguousSelection));
        if (d.forcedSelection) JS_SetPropertyStr(ctx, diag, "forcedSelection", JS_NewBool(ctx, 1));
        if (d.searchLimited) JS_SetPropertyStr(ctx, diag, "searchLimited", JS_NewBool(ctx, 1));
        if (d.ignoredAmbiguousCells) JS_SetPropertyStr(ctx, diag, "ignoredAmbiguousCells", JS_NewUint32(ctx, d.ignoredAmbiguousCells));
        if (d.independentSearches) JS_SetPropertyStr(ctx, diag, "independentSearches", JS_NewUint32(ctx, d.independentSearches));
        if (d.partial) JS_SetPropertyStr(ctx, diag, "partial", JS_NewBool(ctx, 1));
        if (d.hasUnresolvedBoundary) JS_SetPropertyStr(ctx, diag, "unresolvedBoundary", makeSegArr(d.unresolvedBoundary));
        if (d.hasEulerCharacteristic) JS_SetPropertyStr(ctx, diag, "eulerCharacteristic", JS_NewInt32(ctx, d.eulerCharacteristic));
        else if (d.hasUnresolvedBoundary) JS_SetPropertyStr(ctx, diag, "eulerCharacteristic", JS_NULL);
        if (d.hasComponents) JS_SetPropertyStr(ctx, diag, "components", JS_NewUint32(ctx, d.components));
        if (d.hasPinchedVertices) JS_SetPropertyStr(ctx, diag, "pinchedVertices", JS_NewUint32(ctx, d.pinchedVertices));
        if (d.hasVertexManifold) JS_SetPropertyStr(ctx, diag, "vertexManifold", JS_NewBool(ctx, d.vertexManifold));
        if (d.hasGenus) JS_SetPropertyStr(ctx, diag, "genus", JS_NewFloat64(ctx, d.genus));
        else if (d.hasUnresolvedBoundary) JS_SetPropertyStr(ctx, diag, "genus", JS_NULL);
        if (d.coincidentSpans) JS_SetPropertyStr(ctx, diag, "coincidentSpans", JS_NewUint32(ctx, d.coincidentSpans));
        JS_SetPropertyStr(ctx, diag, "planarSideLimit", JS_NULL);
    }
    JSValue sup = JS_NewArray(ctx);
    for (uint32_t s = 2; s <= 5; ++s) JS_SetPropertyUint32(ctx, sup, s - 2, JS_NewUint32(ctx, s));
    JS_SetPropertyStr(ctx, diag, "supportedSides", sup);
    JS_SetPropertyStr(ctx, out, "diagnostics", diag);
    return out;
}

JSValue nativeCageResolve(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc < 1 || !JS_IsObject(argv[0])) return JS_ThrowTypeError(ctx, "Expected (cageData, previous?)");
    SplineCageData cage;
    std::string prevKey;
    readCageFromJs(ctx, argv[0], cage);
    cage_resolver::ResolveOptions opts{};
    if (argc >= 2 && JS_IsObject(argv[1])) {
        const JSValue kv = JS_GetPropertyStr(ctx, argv[1], "_selectionKey");
        if (JS_IsString(kv)) {
            const char* ks = JS_ToCString(ctx, kv);
            if (ks) { prevKey = ks; opts.previousSelectionKey = prevKey; JS_FreeCString(ctx, ks); }
        }
        JS_FreeValue(ctx, kv);
    }
    cage_resolver::ResolveResult res;
    std::string err;
    if (!cage_resolver::resolveCage(cage, opts, res, &err)) {
        return JS_ThrowInternalError(ctx, "%s", err.empty() ? "Cage resolve failed" : err.c_str());
    }
    return resolveResultToJs(ctx, cage, res, argc >= 2 ? argv[1] : JS_NULL);
}

JSValue nativeTranslatedRingCells(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc < 1 || !JS_IsObject(argv[0])) return JS_NULL;
    SplineCageData cage;
    readCageFromJs(ctx, argv[0], cage);
    cage_resolver::ResolveResult res;
    if (!cage_resolver::resolveTranslatedRingCells(cage, res)) return JS_NULL;
    return resolveResultToJs(ctx, cage, res, JS_NULL);
}

struct Kernel {
    JSRuntime* runtime = JS_NewRuntime();
    JSContext* ctx = nullptr;
    JSValue generate = JS_UNDEFINED;
    std::string failure;

    Kernel() {
        if (!runtime) return;
        JS_SetGCThreshold(runtime, 8u << 20);
        ctx = JS_NewContext(runtime);
        if (!ctx) return;
        const JSValue global = JS_GetGlobalObject(ctx);
        JS_SetPropertyStr(ctx, global, "encodeUtf8", JS_NewCFunction(ctx, encodeUtf8, "encodeUtf8", 1));
        JS_SetPropertyStr(ctx, global, "decodeUtf8", JS_NewCFunction(ctx, decodeUtf8, "decodeUtf8", 1));
        JS_SetPropertyStr(ctx, global, "nativeSplineAdaptiveBreaks",
                          JS_NewCFunction(ctx, nativeSplineAdaptiveBreaks, "nativeSplineAdaptiveBreaks", 2));
        JS_SetPropertyStr(ctx, global, "nativeSplineStationaryParams",
                          JS_NewCFunction(ctx, nativeSplineStationaryParams, "nativeSplineStationaryParams", 1));
        JS_SetPropertyStr(ctx, global, "nativeSplineTurnIntegral",
                          JS_NewCFunction(ctx, nativeSplineTurnIntegral, "nativeSplineTurnIntegral", 4));
        JS_SetPropertyStr(ctx, global, "nativeCageResolve",
                          JS_NewCFunction(ctx, nativeCageResolve, "nativeCageResolve", 2));
        JS_SetPropertyStr(ctx, global, "nativeTranslatedRingCells",
                          JS_NewCFunction(ctx, nativeTranslatedRingCells, "nativeTranslatedRingCells", 1));
        JS_FreeValue(ctx, global);
        generate = JS_Eval(ctx, reinterpret_cast<const char*>(source), sizeof(source) - 1,
                           "frame-spline-kernel.js", JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(generate)) failure = exception();
    }
    Kernel(const Kernel&) = delete;
    Kernel& operator=(const Kernel&) = delete;
    ~Kernel() {
        if (ctx) {
            JS_FreeValue(ctx, generate);
            JS_FreeContext(ctx);
        }
        if (runtime) JS_FreeRuntime(runtime);
    }
    std::string exception() const {
        const JSValue ex = JS_GetException(ctx);
        const char* msg = JS_ToCString(ctx, ex);
        std::string error = msg ? msg : "Spline construction failed";
        if (msg) JS_FreeCString(ctx, msg);
        JS_FreeValue(ctx, ex);
        return error;
    }
};

struct Arguments {
    JSContext* ctx;
    std::array<JSValue, 4> values{};
    int count = 0;
    bool add(JSValue value) {
        if (JS_IsException(value)) return false;
        values[count++] = value;
        return true;
    }
    bool buffer(const void* data, size_t size) {
        return add(JS_NewArrayBufferCopy(ctx, static_cast<const u8*>(data), size));
    }
    ~Arguments() {
        for (int i = 0; i < count; ++i) JS_FreeValue(ctx, values[i]);
    }
};

Kernel& threadKernel() {
    // All profiles and generators on this thread share a private JS heap.
    thread_local Kernel kernel;
    return kernel;
}

template<typename T>
bool readArray(JSContext* ctx, JSValueConst result, u32 index, std::vector<T>& dest) {
    const JSValue buffer = JS_GetPropertyUint32(ctx, result, index);
    if (JS_IsException(buffer)) return false;
    size_t size = 0;
    const auto* data = JS_GetArrayBuffer(ctx, &size, buffer);
    const bool valid = data && size && size % sizeof(dest.front()) == 0;
    if (valid) {
        dest.resize(size / sizeof(dest.front()));
        std::memcpy(dest.data(), data, size);
    }
    JS_FreeValue(ctx, buffer);
    return valid;
}

bool readPlanarMesh(JSContext* ctx, JSValueConst result, CanonicalMesh& output) {
    CanonicalMesh mesh;
    static_assert(sizeof(Vec3f) == 3 * sizeof(float));
    if (!readArray(ctx, result, 0, mesh.positions) || !readArray(ctx, result, 1, mesh.indices) || mesh.indices.size() % 3) return false;
    for (u32 index : mesh.indices) if (index >= mesh.positions.size()) return false;
    for (auto& p : mesh.positions) p = p * .001f;
    mesh.computeCreaseNormals();
    mesh.recomputeBounds();
    output = std::move(mesh);
    return true;
}

template<class Prepare>
bool construct(SplineCageData& output, std::string* error, Prepare prepare, CanonicalMesh* planar = nullptr) {
    auto& kernel = threadKernel();
    JSContext* ctx = kernel.ctx;
    if (!ctx || !JS_IsFunction(ctx, kernel.generate)) {
        if (error) *error = kernel.failure.empty() ? "Spline kernel unavailable" : kernel.failure;
        return false;
    }
    JS_UpdateStackTop(kernel.runtime);
    auto failed = [&]() {
        const auto detail = kernel.exception();
        if (error) *error = detail;
        return false;
    };
    Arguments args{ctx};
    if (!prepare(ctx, args)) {
        if (JS_HasException(ctx)) return failed();
        return false;
    }
    JSValue result = JS_Call(ctx, kernel.generate, JS_UNDEFINED, args.count, args.values.data());
    if (JS_IsException(result)) return failed();
    if (planar && JS_IsArray(result)) {
        const bool ok = readPlanarMesh(ctx, result, *planar);
        JS_FreeValue(ctx, result);
        if (!ok && JS_HasException(ctx)) return failed();
        return ok;
    }
    size_t size = 0;
    const u8* data = JS_GetArrayBuffer(ctx, &size, result);
    SplineAuthoringBlob shape;
    const bool ok = data && decodeSplineBlob({data, size}, shape, error) && shape.data.has_value();
    JS_FreeValue(ctx, result);
    if (!data) return failed();
    if (ok) output = std::move(*shape.data);
    return ok;
}

} // namespace

bool buildPwaCage(const CageGenerator& gen, std::span<const SplineCageData> inputs,
                  SplineCageData& output, std::string* error, CanonicalMesh* planar) {
    const bool sweep = gen.type == SplineShapeType::Sweep;
    const bool lathe = gen.type == SplineShapeType::Lathe;
    if (inputs.empty() || (sweep && inputs.size() != 2u) || (!sweep && !lathe && gen.type != SplineShapeType::Extrude)) {
        if (error) *error = "Invalid generator or spline input count";
        return false;
    }
    return construct(output, error, [&](JSContext* ctx, Arguments& args) {
        const auto& ep = gen.extrude;
        const auto fillet = [&](f64 value) { return (value < 0 ? ep.bevelSize : value) * 1000; };
        const f64 settings[] = {
            ep.depth * 1000, fillet(ep.startBevelSize), fillet(ep.endBevelSize),
            f64(ep.capStart), f64(ep.capEnd), f64(ep.startBevelRound), f64(ep.endBevelRound),
            gen.lathe.angleDeg, f64(gen.sweep.parallelMovement), f64(planar != nullptr)
        };
        if (!args.add(JS_NewString(ctx, sweep ? "sweep" : lathe ? "lathe" : "extrude")) ||
            !args.buffer(settings, sizeof(settings))) return false;
        Mat4d axis = gen.latheAxis;
        const Mat4d identity = Mat4d::identity();
        if (lathe && std::memcmp(axis.m, identity.m, sizeof(axis.m)) != 0) {
            for (int i = 12; i < 15; ++i) axis.m[i] *= 1000;
            if (!args.buffer(axis.m, sizeof(axis.m))) return false;
        } else args.add(JS_NULL);

        const JSValue buffers = JS_NewArray(ctx);
        if (!args.add(buffers)) return false;
        std::vector<u8> bytes;
        u32 index = 0;
        for (const auto& input : inputs) {
            SplineAuthoringBlob blob{};
            blob.data = input;
            if (!encodeSplineBlob(blob, bytes, error)) return false;
            JSValue buffer = JS_NewArrayBufferCopy(ctx, bytes.data(), bytes.size());
            if (JS_IsException(buffer) || JS_SetPropertyUint32(ctx, buffers, index++, buffer) < 0) return false;
        }
        return true;
    }, planar);
}

} // namespace frame::cad

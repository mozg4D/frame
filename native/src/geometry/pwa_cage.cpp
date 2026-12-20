#include "geometry/pwa_cage.hpp"
#include "geometry/spline_sampling.hpp"

#include <quickjs.h>
#include <algorithm>
#include <bit>
#include <unordered_set>
#include <array>
#include <cstring>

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

template<class Read>
bool readCageResult(const SplineCageData& cage, const char* type, double scale,
                    std::string* error, Read read) {
    auto& kernel = threadKernel();
    JSContext* ctx = kernel.ctx;
    if (!ctx || !JS_IsFunction(ctx, kernel.generate)) return false;
    JS_UpdateStackTop(kernel.runtime);
    auto failed = [&] {
        const auto detail = kernel.exception();
        if (error) *error = detail;
        return false;
    };
    SplineAuthoringBlob blob{};
    blob.data = cage;
    std::vector<u8> bytes;
    if (!encodeSplineBlob(blob, bytes, error)) return false;
    Arguments args{ctx};
    if (!args.add(JS_NewString(ctx, type)) || !args.buffer(bytes.data(), bytes.size()) ||
        !args.add(JS_NewFloat64(ctx, scale))) return failed();
    JSValue result = JS_Call(ctx, kernel.generate, JS_UNDEFINED, args.count, args.values.data());
    if (JS_IsException(result)) return failed();
    const bool valid = read(ctx, result);
    JS_FreeValue(ctx, result);
    if (!valid && JS_HasException(ctx)) return failed();
    return valid;
}

} // namespace

bool buildPwaCadPlan(const SplineCageData& cage, const SplinePatchOptions& options,
                     RmfRibbonPlan& plan, std::string* error) {
    std::vector<u32> ranges, pairs, counts;
    std::vector<Vec3f> boundary;
    const bool valid = readCageResult(cage, "cad-plan", options.lodScale, error, [&](JSContext* ctx, JSValueConst result) {
        return readArray(ctx, result, 0, plan.cageVerts) &&
            readArray(ctx, result, 1, plan.cageEdges) && readArray(ctx, result, 2, plan.cellDefs) &&
            readArray(ctx, result, 3, plan.aliasTasks) && readArray(ctx, result, 4, plan.indices) &&
            readArray(ctx, result, 5, ranges) && readArray(ctx, result, 6, pairs) &&
            readArray(ctx, result, 7, boundary) && readArray(ctx, result, 8, counts);
    });
    if (!valid || plan.cageEdges.size() % 2 || plan.cellDefs.size() % 8 ||
        plan.aliasTasks.size() % 4 || plan.indices.size() % 3 || ranges.size() % 2 || pairs.size() % 2) return false;
    plan.lodScale = options.lodScale;
    plan.mode = SplinePatchMode::Cad;
    plan.edgeCount = static_cast<u32>(plan.cageEdges.size() / 2);
    plan.cellCount = static_cast<u32>(plan.cellDefs.size() / 8);
    if (counts.size() != 1 || !counts[0] || counts[0] > plan.aliasTasks.size() / 4) return false;
    plan.aliasCount = counts[0];
    plan.triCount = static_cast<u32>(plan.indices.size() / 3);
    plan.aliasUvs.resize(plan.aliasCount);
    plan.aliasEdgeFlags.resize(plan.aliasCount);
    // The renderer splits shading vertices by cell. Preserve the original
    // logical vertex index in task.y so every occurrence of a seam shares the
    // exact same angular knot, including merged sides and flat caps.
    for (u32 i = 0; i < plan.aliasCount; ++i) {
        const auto* task = plan.aliasTasks.data() + 4ull * i;
        const auto cell = task[0] & 0x7fffffffu;
        if (cell >= plan.cellCount) return false;
        if (task[1] < boundary.size()) {
            plan.aliasEdgeFlags[i] = 1;
            plan.exactBoundaryPosOverrides.emplace_back(i, boundary[task[1]]);
        }
        if (plan.cellDefs[8ull * cell] != 6u)
            plan.aliasUvs[i] = {std::bit_cast<f32>(task[2]), std::bit_cast<f32>(task[3])};
    }
    plan.triCellIds.resize(plan.triCount);
    for (size_t k = 0; k < ranges.size(); k += 2) {
        if (u64(ranges[k]) + ranges[k+1] > plan.triCount) return false;
        std::fill_n(plan.triCellIds.begin() + ranges[k], ranges[k+1], static_cast<u32>(k / 2));
    }
    auto key = [](u32 a, u32 b) { return u64(std::min(a,b)) << 32u | std::max(a,b); };
    std::unordered_set<u64> rim;
    rim.reserve(pairs.size() / 2);
    for (size_t i = 0; i < pairs.size(); i += 2) rim.insert(key(pairs[i], pairs[i+1]));
    plan.triEdgeFlags.resize(plan.triCount);
    for (u32 i = 0; i < plan.triCount; ++i) {
        u32 v[3];
        for (u32 j = 0; j < 3; ++j) {
            const u32 alias = plan.indices[3ull*i+j];
            if (alias >= plan.aliasCount) return false;
            v[j] = plan.aliasTasks[4ull*alias+1];
        }
        for (u32 j = 0; j < 3; ++j) {
            if (rim.contains(key(v[(j+1)%3], v[(j+2)%3]))) plan.triEdgeFlags[i] |= static_cast<u8>(1u << j);
        }
    }
    return true;
}

bool buildPwaProfile(const SplineAuthoringBlob& profile, SplineCageData& output, std::string* error) {
    return construct(output, error, [&](JSContext* ctx, Arguments& args) {
        if (!args.add(JS_NewString(ctx, splineShapeTypeName(profile.type))) || !args.add(JS_NewObject(ctx))) return false;
        for (const auto& p : profile.params) {
            JSValue value;
            if (auto n = std::get_if<f64>(&p.value)) value = JS_NewFloat64(ctx, *n);
            else if (auto str = std::get_if<std::string>(&p.value)) value = JS_NewStringLen(ctx, str->data(), str->size());
            else value = JS_NewBool(ctx, std::get<bool>(p.value));
            if (JS_IsException(value) || JS_SetPropertyStr(ctx, args.values[1], p.key.c_str(), value) < 0) return false;
        }
        return true;
    });
}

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

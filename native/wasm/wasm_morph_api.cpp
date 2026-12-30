#include "frame_wasm_abi.hpp"
#include "editor/morph_edit.hpp"
#include "scene/morph_math.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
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

using namespace frame::morph_math;



struct WireReader {
    const uint8_t* data = nullptr;
    size_t         size = 0u;
    size_t         off  = 0u;
    bool           ok   = true;

    WireReader(const uint8_t* p, size_t n) : data(p), size(n) {}

    bool require(size_t n) {
        if (!ok || n > size - off) {
            ok = false;
            return false;
        }
        return true;
    }

    bool canReadCount(uint32_t count, size_t minRecordBytes) {
        if (!ok || minRecordBytes == 0u || count > (size - off) / minRecordBytes) {
            ok = false;
            return false;
        }
        return true;
    }

    bool expectTag(const char tag[4]) {
        if (!require(4u)) return false;
        if (std::memcmp(data + off, tag, 4u) != 0) {
            ok = false;
            return false;
        }
        off += 4u;
        return true;
    }

    uint8_t readU8() {
        if (!require(1u)) return 0u;
        return data[off++];
    }

    uint16_t readU16() {
        if (!require(2u)) return 0u;
        uint16_t v = 0u;
        std::memcpy(&v, data + off, 2u);
        off += 2u;
        return v;
    }

    uint32_t readU32() {
        if (!require(4u)) return 0u;
        uint32_t v = 0u;
        std::memcpy(&v, data + off, 4u);
        off += 4u;
        return v;
    }

    int32_t readI32() {
        if (!require(4u)) return 0;
        int32_t v = 0;
        std::memcpy(&v, data + off, 4u);
        off += 4u;
        return v;
    }

    float readF32() {
        if (!require(4u)) return 0.0f;
        float v = 0.0f;
        std::memcpy(&v, data + off, 4u);
        off += 4u;
        return v;
    }

    double readF64() {
        if (!require(8u)) return 0.0;
        double v = 0.0;
        std::memcpy(&v, data + off, 8u);
        off += 8u;
        return v;
    }

    Vec3d readVec3d() {
        const double x = readF64();
        const double y = readF64();
        const double z = readF64();
        return {x, y, z};
    }

    std::string readString() {
        const uint32_t len = readU32();
        if (!ok || !require(len)) return {};
        std::string s(reinterpret_cast<const char*>(data + off), len);
        off += len;
        return s;
    }

    std::vector<std::string> readStringList() {
        const uint32_t n = readU32();
        if (!canReadCount(n, 4u)) return {};
        std::vector<std::string> out;
        out.reserve(n);
        for (uint32_t i = 0u; i < n && ok; ++i) out.push_back(readString());
        return out;
    }
};

struct WireWriter {
    std::vector<uint8_t> buf;

    void writeTag(const char tag[4]) {
        const size_t pos = buf.size();
        buf.resize(pos + 4u);
        std::memcpy(buf.data() + pos, tag, 4u);
    }

    void writeU8(uint8_t v) { buf.push_back(v); }

    void writeU16(uint16_t v) {
        const size_t pos = buf.size();
        buf.resize(pos + 2u);
        std::memcpy(buf.data() + pos, &v, 2u);
    }

    void writeU32(uint32_t v) {
        const size_t pos = buf.size();
        buf.resize(pos + 4u);
        std::memcpy(buf.data() + pos, &v, 4u);
    }

    void writeI32(int32_t v) {
        const size_t pos = buf.size();
        buf.resize(pos + 4u);
        std::memcpy(buf.data() + pos, &v, 4u);
    }

    void writeF64(double v) {
        const size_t pos = buf.size();
        buf.resize(pos + 8u);
        std::memcpy(buf.data() + pos, &v, 8u);
    }

    void writeVec3d(const Vec3d& v) {
        writeF64(v.x);
        writeF64(v.y);
        writeF64(v.z);
    }

    void writeString(const std::string& s) {
        writeU32(static_cast<uint32_t>(s.size()));
        if (!s.empty()) {
            const size_t pos = buf.size();
            buf.resize(pos + s.size());
            std::memcpy(buf.data() + pos, s.data(), s.size());
        }
    }

    void writeStringList(const std::vector<std::string>& list) {
        writeU32(static_cast<uint32_t>(list.size()));
        for (const auto& s : list) writeString(s);
    }
};

// =============================================================================
// Binary Codecs for frame::morph_math Structures
// =============================================================================

PointMap readPointMap(WireReader& r) {
    PointMap pm;
    const uint32_t n = r.readU32();
    if (!r.canReadCount(n, 28u)) return pm;
    pm.reserve(n);
    for (uint32_t i = 0u; i < n && r.ok; ++i) {
        std::string id = r.readString();
        Vec3d p = r.readVec3d();
        if (r.ok) pm.set(id, p);
    }
    return pm;
}

void writePointMap(WireWriter& w, const PointMap& pm) {
    w.writeU32(static_cast<uint32_t>(pm.ids.size()));
    for (size_t i = 0u; i < pm.ids.size(); ++i) {
        w.writeString(pm.ids[i]);
        w.writeVec3d(pm.pts[i]);
    }
}

ReferenceData readReferenceData(WireReader& r) {
    ReferenceData ref{};
    const uint32_t vc = r.readU32();
    if (!r.canReadCount(vc, 28u)) return ref;
    ref.vertices.reserve(vc);
    for (uint32_t i = 0u; i < vc && r.ok; ++i) {
        std::string id = r.readString();
        Vec3d p = r.readVec3d();
        ref.vertices.emplace_back(std::move(id), p);
    }
    const uint32_t sc = r.readU32();
    if (!r.canReadCount(sc, 60u)) return ref;
    ref.segments.reserve(sc);
    for (uint32_t i = 0u; i < sc && r.ok; ++i) {
        SegmentDef s{};
        s.id = r.readString();
        s.a  = r.readString();
        s.b  = r.readString();
        s.ha = r.readVec3d();
        s.hb = r.readVec3d();
        ref.segments.push_back(std::move(s));
    }
    const uint32_t fc = r.readU32();
    if (!r.canReadCount(fc, 5u)) return ref;
    ref.freeHandles.reserve(fc);
    for (uint32_t i = 0u; i < fc && r.ok; ++i) {
        FreeHandleDef fh{};
        fh.vertexId = r.readString();
        const uint8_t fl = r.readU8();
        fh.hasIn  = (fl & 1u) != 0u;
        fh.hasOut = (fl & 2u) != 0u;
        if (fh.hasIn)  fh.in  = r.readVec3d();
        if (fh.hasOut) fh.out = r.readVec3d();
        ref.freeHandles.push_back(std::move(fh));
    }
    return ref;
}

void writeReferenceData(WireWriter& w, const ReferenceData& ref) {
    w.writeU32(static_cast<uint32_t>(ref.vertices.size()));
    for (const auto& [id, p] : ref.vertices) {
        w.writeString(id);
        w.writeVec3d(p);
    }
    w.writeU32(static_cast<uint32_t>(ref.segments.size()));
    for (const auto& s : ref.segments) {
        w.writeString(s.id);
        w.writeString(s.a);
        w.writeString(s.b);
        w.writeVec3d(s.ha);
        w.writeVec3d(s.hb);
    }
    w.writeU32(static_cast<uint32_t>(ref.freeHandles.size()));
    for (const auto& fh : ref.freeHandles) {
        w.writeString(fh.vertexId);
        const uint8_t fl = (fh.hasIn ? 1u : 0u) | (fh.hasOut ? 2u : 0u);
        w.writeU8(fl);
        if (fh.hasIn)  w.writeVec3d(fh.in);
        if (fh.hasOut) w.writeVec3d(fh.out);
    }
}

MorphAnchor readAnchor(WireReader& r) {
    MorphAnchor a{};
    const uint32_t n = r.readU32();
    if (!r.canReadCount(n, 12u)) return a;
    a.ids.reserve(n);
    a.w.reserve(n);
    for (uint32_t i = 0u; i < n && r.ok; ++i) a.ids.push_back(r.readString());
    for (uint32_t i = 0u; i < n && r.ok; ++i) a.w.push_back(r.readF64());
    a.hasOffset = r.readU8() != 0u;
    if (a.hasOffset) a.offset = r.readVec3d();
    return a;
}

void writeAnchor(WireWriter& w, const MorphAnchor& a) {
    const uint32_t n = static_cast<uint32_t>(a.ids.size());
    w.writeU32(n);
    for (uint32_t i = 0u; i < n; ++i) w.writeString(a.ids[i]);
    for (uint32_t i = 0u; i < n; ++i) w.writeF64(i < a.w.size() ? a.w[i] : 0.0);
    w.writeU8(a.hasOffset ? 1u : 0u);
    if (a.hasOffset) w.writeVec3d(a.offset);
}

MorphFrame readFrame(WireReader& r) {
    MorphFrame f{};
    f.anchor = readAnchor(r);
    f.axes[0] = r.readString();
    f.axes[1] = r.readString();
    f.axes[2] = r.readString();
    return f;
}

void writeFrame(WireWriter& w, const MorphFrame& f) {
    writeAnchor(w, f.anchor);
    w.writeString(f.axes[0]);
    w.writeString(f.axes[1]);
    w.writeString(f.axes[2]);
}

MorphRegion readRegion(WireReader& r) {
    MorphRegion rg{};
    rg.ids = r.readStringList();
    rg.supportKey = r.readString();
    rg.frame = readFrame(r);
    rg.referenceFrame = r.readU8() != 0u;
    for (int i = 0; i < 4; ++i) rg.r[i] = r.readF64();
    rg.t = r.readVec3d();
    rg.s = r.readVec3d();
    return rg;
}

void writeRegion(WireWriter& w, const MorphRegion& rg) {
    w.writeStringList(rg.ids);
    w.writeString(rg.supportKey);
    writeFrame(w, rg.frame);
    w.writeU8(rg.referenceFrame ? 1u : 0u);
    for (int i = 0; i < 4; ++i) w.writeF64(rg.r[i]);
    w.writeVec3d(rg.t);
    w.writeVec3d(rg.s);
}

MorphKey readKey(WireReader& r) {
    MorphKey k{};
    k.q = r.readF64();
    const uint8_t fl = r.readU8();
    k.hasSlopeIn  = (fl & 1u) != 0u;
    k.hasSlopeOut = (fl & 2u) != 0u;
    if (k.hasSlopeIn)  k.slopeIn  = r.readF64();
    if (k.hasSlopeOut) k.slopeOut = r.readF64();
    const uint32_t rc = r.readU32();
    if (!r.canReadCount(rc, 60u)) return k;
    k.regions.reserve(rc);
    for (uint32_t i = 0u; i < rc && r.ok; ++i) k.regions.push_back(readRegion(r));
    return k;
}

void writeKey(WireWriter& w, const MorphKey& k) {
    w.writeF64(k.q);
    const uint8_t fl = (k.hasSlopeIn ? 1u : 0u) | (k.hasSlopeOut ? 2u : 0u);
    w.writeU8(fl);
    if (k.hasSlopeIn)  w.writeF64(k.slopeIn);
    if (k.hasSlopeOut) w.writeF64(k.slopeOut);
    w.writeU32(static_cast<uint32_t>(k.regions.size()));
    for (const auto& rg : k.regions) writeRegion(w, rg);
}

MorphCurveKeyMeta readCurveKeyMeta(WireReader& r) {
    MorphCurveKeyMeta km{};
    km.frame = r.readI32();
    const uint16_t fl = r.readU16();
    km.hasAxes      = (fl & (1u << 0)) != 0u;
    km.hasInterp    = (fl & (1u << 1)) != 0u;
    km.interpSoft   = (fl & (1u << 2)) != 0u;
    km.hasModes     = (fl & (1u << 3)) != 0u;
    km.modesSoft[0] = (fl & (1u << 4)) != 0u;
    km.modesSoft[1] = (fl & (1u << 5)) != 0u;
    km.modesSoft[2] = (fl & (1u << 6)) != 0u;
    km.hasAuto      = (fl & (1u << 7)) != 0u;
    km.autoFlags[0] = (fl & (1u << 8)) != 0u;
    km.autoFlags[1] = (fl & (1u << 9)) != 0u;
    km.autoFlags[2] = (fl & (1u << 10)) != 0u;
    km.hasTin       = (fl & (1u << 11)) != 0u;
    km.hasTout      = (fl & (1u << 12)) != 0u;
    km.hasHin       = (fl & (1u << 13)) != 0u;
    km.hasHout      = (fl & (1u << 14)) != 0u;
    if (km.hasAxes) {
        const uint8_t ac = r.readU8();
        km.axes.reserve(ac);
        for (uint8_t i = 0u; i < ac && r.ok; ++i) km.axes.push_back(r.readU8());
    }
    auto readOpt3 = [&](bool present, uint8_t& mask, std::array<f64, 3>& arr) {
        if (!present) return;
        mask = r.readU8();
        for (int a = 0; a < 3; ++a) arr[a] = r.readF64();
    };
    readOpt3(km.hasTin,  km.tinMask,  km.tin);
    readOpt3(km.hasTout, km.toutMask, km.tout);
    readOpt3(km.hasHin,  km.hinMask,  km.hin);
    readOpt3(km.hasHout, km.houtMask, km.hout);
    return km;
}

MorphChannel readChannel(WireReader& r) {
    MorphChannel ch{};
    ch.id = r.readString();
    ch.name = r.readString();
    ch.minVal = r.readF64();
    ch.maxVal = r.readF64();
    ch.value  = r.readF64();
    const uint8_t interpByte = r.readU8();
    ch.interpolation = (interpByte == 0u) ? InterpKind::Linear
                     : (interpByte == 2u) ? InterpKind::Spline
                                          : InterpKind::Arc;
    const uint8_t fl = r.readU8();
    ch.nativeCurves = (fl & 1u) != 0u;
    ch.directDeltas = (fl & 2u) != 0u;
    ch.relativeHandles = (fl & 4u) != 0u;

    const uint32_t dc = r.readU32();
    if (!r.canReadCount(dc, 28u)) return ch;
    ch.deltas.reserve(dc);
    for (uint32_t i = 0u; i < dc && r.ok; ++i) {
        std::string k = r.readString();
        Vec3d d = r.readVec3d();
        ch.deltas.emplace_back(std::move(k), d);
    }

    const uint32_t kc = r.readU32();
    if (!r.canReadCount(kc, 13u)) return ch;
    ch.keys.reserve(kc);
    for (uint32_t i = 0u; i < kc && r.ok; ++i) ch.keys.push_back(readKey(r));

    const uint32_t cmc = r.readU32();
    if (!r.canReadCount(cmc, 8u)) return ch;
    ch.curveMeta.reserve(cmc);
    for (uint32_t i = 0u; i < cmc && r.ok; ++i) {
        MorphCurveMetaEntry e{};
        e.path = r.readString();
        const uint32_t ekc = r.readU32();
        if (!r.canReadCount(ekc, 6u)) return ch;
        e.keys.reserve(ekc);
        for (uint32_t j = 0u; j < ekc && r.ok; ++j) e.keys.push_back(readCurveKeyMeta(r));
        ch.curveMeta.push_back(std::move(e));
    }

    const uint32_t tgc = r.readU32();
    if (!r.canReadCount(tgc, 20u)) return ch;
    ch.transformGroups.reserve(tgc);
    for (uint32_t i = 0u; i < tgc && r.ok; ++i) {
        MorphTransformGroup tg{};
        tg.ids = r.readStringList();
        tg.frame = readFrame(r);
        ch.transformGroups.push_back(std::move(tg));
    }
    return ch;
}

MorphModel readModel(WireReader& r) {
    MorphModel m{};
    m.reference = readReferenceData(r);
    const uint32_t mc = r.readU32();
    if (!r.canReadCount(mc, 40u)) return m;
    m.morphs.reserve(mc);
    for (uint32_t i = 0u; i < mc && r.ok; ++i) m.morphs.push_back(readChannel(r));
    m.hasSubsetPoints = r.readU8() != 0u;
    if (m.hasSubsetPoints) m.subsetPoints = r.readStringList();
    return m;
}

} // namespace

// =============================================================================
// Exported C-ABI Morph Functions
// =============================================================================

FRAME_WASM_EXPORT uint32_t frame_wasm_morph_anchor(const uint8_t* ptr, uint32_t len) {
    if (!ptr || !readableRange(ptr, len, 1u)) {
        setLastError("morph_anchor input out of bounds");
        return 0u;
    }
    WireReader r(ptr, len);
    if (!r.expectTag("MRAN")) { setLastError("morph_anchor invalid header"); return 0u; }
    const PointMap pm = readPointMap(r);
    const Vec3d center = r.readVec3d();
    const std::vector<std::string> preferred = r.readStringList();
    if (!r.ok) { setLastError("morph_anchor truncated input"); return 0u; }

    MorphAnchor out{};
    std::string err;
    if (!computeAnchor(pm, center, preferred, out, &err)) {
        setLastError(err.empty() ? "Morph needs control points" : err);
        return 0u;
    }
    WireWriter w;
    w.writeTag("MRAO");
    writeAnchor(w, out);
    return storeBytesResult(std::move(w.buf));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_morph_frame(const uint8_t* ptr, uint32_t len) {
    if (!ptr || !readableRange(ptr, len, 1u)) {
        setLastError("morph_frame input out of bounds");
        return 0u;
    }
    WireReader r(ptr, len);
    if (!r.expectTag("MRFR")) { setLastError("morph_frame invalid header"); return 0u; }
    const PointMap pm = readPointMap(r);
    const Vec3d center = r.readVec3d();
    const std::vector<std::string> excluded = r.readStringList();
    const bool hasAllIds = r.readU8() != 0u;
    const std::vector<std::string> allIds = hasAllIds ? r.readStringList() : std::vector<std::string>{};
    if (!r.ok) { setLastError("morph_frame truncated input"); return 0u; }

    MorphFrame out{};
    std::string err;
    if (!computeFrame(pm, center, excluded, allIds, out, &err)) {
        setLastError(err.empty() ? "Morph needs control points" : err);
        return 0u;
    }
    WireWriter w;
    w.writeTag("MRFO");
    writeFrame(w, out);
    return storeBytesResult(std::move(w.buf));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_morph_region(const uint8_t* ptr, uint32_t len) {
    if (!ptr || !readableRange(ptr, len, 1u)) {
        setLastError("morph_region input out of bounds");
        return 0u;
    }
    WireReader r(ptr, len);
    if (!r.expectTag("MRRG")) { setLastError("morph_region invalid header"); return 0u; }
    const PointMap pm = readPointMap(r);
    const std::vector<std::string> ids = r.readStringList();
    RegionTransformInput tr{};
    const uint8_t tfl = r.readU8();
    tr.hasCenter      = (tfl & 1u) != 0u;
    tr.referenceFrame = (tfl & 2u) != 0u;
    tr.center   = r.readVec3d();
    tr.axis     = r.readVec3d();
    tr.angleDeg = r.readF64();
    tr.position = r.readVec3d();
    tr.scale    = r.readVec3d();
    const bool hasAllIds = r.readU8() != 0u;
    const std::vector<std::string> allIds = hasAllIds ? r.readStringList() : std::vector<std::string>{};
    if (!r.ok) { setLastError("morph_region truncated input"); return 0u; }

    MorphRegion out{};
    std::string err;
    if (!buildRegion(pm, ids, tr, allIds, out, &err)) {
        setLastError(err.empty() ? "Empty Morph selection" : err);
        return 0u;
    }
    WireWriter w;
    w.writeTag("MRRO");
    writeRegion(w, out);
    return storeBytesResult(std::move(w.buf));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_morph_fit(const uint8_t* ptr, uint32_t len) {
    if (!ptr || !readableRange(ptr, len, 1u)) {
        setLastError("morph_fit input out of bounds");
        return 0u;
    }
    WireReader r(ptr, len);
    if (!r.expectTag("MRFT")) { setLastError("morph_fit invalid header"); return 0u; }
    const PointMap p = readPointMap(r);
    const PointMap target = readPointMap(r);
    const std::vector<std::string> ids = r.readStringList();
    if (!r.ok) { setLastError("morph_fit truncated input"); return 0u; }

    const RigidFitResult res = fitRigid(p, target, ids);
    WireWriter w;
    w.writeTag("MRF1");
    w.writeVec3d(res.center);
    for (int i = 0; i < 4; ++i) w.writeF64(res.rotation[i]);
    w.writeVec3d(res.translation);
    w.writeF64(res.error);
    return storeBytesResult(std::move(w.buf));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_morph_capture(const uint8_t* ptr, uint32_t len) {
    if (!ptr || !readableRange(ptr, len, 1u)) {
        setLastError("morph_capture input out of bounds");
        return 0u;
    }
    WireReader r(ptr, len);
    if (!r.expectTag("MRCP")) { setLastError("morph_capture invalid header"); return 0u; }
    const ReferenceData ref = readReferenceData(r);
    const PointMap target = readPointMap(r);
    const double q = r.readF64();
    if (!r.ok) { setLastError("morph_capture truncated input"); return 0u; }

    MorphKey out{};
    std::string err;
    if (!capturePoseKey(ref, target, q, out, &err)) {
        setLastError(err.empty() ? "morph_capture failed" : err);
        return 0u;
    }
    WireWriter w;
    w.writeTag("MRCO");
    writeKey(w, out);
    return storeBytesResult(std::move(w.buf));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_morph_adapt(const uint8_t* ptr, uint32_t len) {
    if (!ptr || !readableRange(ptr, len, 1u)) {
        setLastError("morph_adapt input out of bounds");
        return 0u;
    }
    WireReader r(ptr, len);
    if (!r.expectTag("MRAD")) { setLastError("morph_adapt invalid header"); return 0u; }
    MorphModel model = readModel(r);
    const ReferenceData next = readReferenceData(r);
    if (!r.ok) { setLastError("morph_adapt truncated input"); return 0u; }

    adaptModel(model, next);

    WireWriter w;
    w.writeTag("MRDO");
    w.writeU32(static_cast<uint32_t>(model.morphs.size()));
    for (const auto& ch : model.morphs) {
        w.writeU32(static_cast<uint32_t>(ch.keys.size()));
        for (const auto& k : ch.keys) writeKey(w, k);
    }
    return storeBytesResult(std::move(w.buf));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_morph_adapt_polygon(
    const uint8_t* ptr, uint32_t len,
    const float* posPtr, uint32_t vertexCount,
    const uint32_t* idxPtr, uint32_t indexCount) {
    if (!ptr || !readableRange(ptr, len, 1u)) {
        setLastError("morph_adapt_polygon input out of bounds");
        return 0u;
    }
    if (!readableStrideRange(posPtr, static_cast<uint64_t>(vertexCount), 3u, sizeof(float), alignof(float)) ||
        !readableRange(idxPtr, indexCount, sizeof(uint32_t), alignof(uint32_t))) {
        setLastError("morph_adapt_polygon mesh buffers out of bounds");
        return 0u;
    }
    WireReader r(ptr, len);
    if (!r.expectTag("MRAP")) { setLastError("morph_adapt_polygon invalid header"); return 0u; }
    const MorphModel beforeModel = readModel(r);
    const std::vector<std::string> beforeIds = r.readStringList();
    if (!r.ok) { setLastError("morph_adapt_polygon truncated input"); return 0u; }

    const std::span<const float> posSpan(posPtr ? posPtr : reinterpret_cast<const float*>(1),
                                         posPtr ? static_cast<size_t>(vertexCount) * 3u : 0u);
    const std::span<const uint32_t> idxSpan(idxPtr ? idxPtr : reinterpret_cast<const uint32_t*>(1),
                                            idxPtr ? static_cast<size_t>(indexCount) : 0u);
    const AdaptPolygonResult res = adaptPolygonModel(beforeModel, beforeIds, posSpan, idxSpan);

    WireWriter w;
    w.writeTag("MRPO");
    w.writeStringList(res.vertexIds);
    writeReferenceData(w, res.nextReference);
    w.writeU32(static_cast<uint32_t>(res.morphs.size()));
    for (const auto& ch : res.morphs) {
        w.writeU8(ch.directDeltas ? 1u : 0u);
        w.writeU32(static_cast<uint32_t>(ch.deltas.size()));
        for (const auto& [k, d] : ch.deltas) {
            w.writeString(k);
            w.writeVec3d(d);
        }
        w.writeU32(static_cast<uint32_t>(ch.keys.size()));
        for (const auto& k : ch.keys) writeKey(w, k);
    }
    return storeBytesResult(std::move(w.buf));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_morph_evaluate(const uint8_t* ptr, uint32_t len) {
    if (!ptr || !readableRange(ptr, len, 1u)) {
        setLastError("morph_evaluate input out of bounds");
        return 0u;
    }
    WireReader r(ptr, len);
    if (!r.expectTag("MREV")) { setLastError("morph_evaluate invalid header"); return 0u; }
    const MorphModel model = readModel(r);
    const bool hasValues = r.readU8() != 0u;
    std::vector<f64> values;
    if (hasValues) {
        const uint32_t vc = r.readU32();
        if (!r.canReadCount(vc, 8u)) { setLastError("morph_evaluate truncated values"); return 0u; }
        values.resize(vc);
        for (uint32_t i = 0u; i < vc && r.ok; ++i) values[i] = r.readF64();
    }
    if (!r.ok) { setLastError("morph_evaluate truncated input"); return 0u; }

    PointMap out;
    if (!evaluateForDisplay(model, out, 1., values)) {
        setLastError("Morph exceeds Float32 display range");
        return 0u;
    }
    WireWriter w;
    w.writeTag("MREO");
    writePointMap(w, out);
    return storeBytesResult(std::move(w.buf));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_morph_inverse(const uint8_t* ptr, uint32_t len) {
    if (!ptr || !readableRange(ptr, len, 1u)) {
        setLastError("morph_inverse input out of bounds");
        return 0u;
    }
    WireReader r(ptr, len);
    if (!r.expectTag("MRIN")) { setLastError("morph_inverse invalid header"); return 0u; }
    const MorphModel model = readModel(r);
    const uint32_t tc = r.readU32();
    if (!r.canReadCount(tc, 36u)) { setLastError("morph_inverse truncated targets"); return 0u; }
    std::vector<InverseTarget> targets;
    targets.reserve(tc);
    for (uint32_t i = 0u; i < tc && r.ok; ++i) {
        InverseTarget t{};
        t.id = r.readString();
        t.position = r.readVec3d();
        t.weight = r.readF64();
        targets.push_back(std::move(t));
    }
    InverseOptions opts{};
    opts.tolerance  = r.readF64();
    opts.damping    = r.readF64();
    opts.iterations = r.readU32();
    opts.restart    = r.readU8() != 0u;
    if (!r.ok) { setLastError("morph_inverse truncated options"); return 0u; }

    const InverseResult res = solveInverse(model, targets, opts);
    if (res.failure) { setLastError(res.failure); return 0u; }
    WireWriter w;
    w.writeTag("MRIO");
    w.writeU32(static_cast<uint32_t>(res.values.size()));
    for (f64 v : res.values) w.writeF64(v);
    w.writeU32(res.iterations);
    w.writeF64(res.error);
    w.writeU8(res.converged ? 1u : 0u);
    w.writeU32(res.active);
    w.writeU8(res.hasRestarts ? 1u : 0u);
    w.writeU32(res.restarts);
    return storeBytesResult(std::move(w.buf));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_morph_pose_tracks(const uint8_t* ptr, uint32_t len) {
    if (!ptr || !readableRange(ptr, len, 1u)) {
        setLastError("morph_pose_tracks input out of bounds");
        return 0u;
    }
    WireReader r(ptr, len);
    if (!r.expectTag("MRPT")) { setLastError("morph_pose_tracks invalid header"); return 0u; }
    const ReferenceData ref = readReferenceData(r);
    const MorphChannel ch = readChannel(r);
    if (!r.ok) { setLastError("morph_pose_tracks truncated input"); return 0u; }

    const PoseTracksResult res = buildPoseTracks(ref, ch);
    WireWriter w;
    w.writeTag("MRTO");
    w.writeU32(static_cast<uint32_t>(res.tracks.size()));
    for (const auto& tr : res.tracks) {
        w.writeString(tr.path);
        w.writeVec3d(tr.base);
        w.writeU32(static_cast<uint32_t>(tr.keys.size()));
        for (const auto& k : tr.keys) {
            w.writeI32(k.frame);
            w.writeVec3d(k.v);
            w.writeU8(static_cast<uint8_t>(k.axes.size()));
            for (u8 ax : k.axes) w.writeU8(ax);
            const uint8_t fl = (k.interpSoft ? 1u : 0u)
                             | (k.modesSoft[0] ? 2u : 0u)
                             | (k.modesSoft[1] ? 4u : 0u)
                             | (k.modesSoft[2] ? 8u : 0u)
                             | (k.autoFlags[0] ? 16u : 0u)
                             | (k.autoFlags[1] ? 32u : 0u)
                             | (k.autoFlags[2] ? 64u : 0u);
            w.writeU8(fl);
            w.writeU8(k.tinMask);
            for (int a = 0; a < 3; ++a) w.writeF64(k.tin[a]);
            w.writeU8(k.toutMask);
            for (int a = 0; a < 3; ++a) w.writeF64(k.tout[a]);
            w.writeU8(k.hinMask);
            for (int a = 0; a < 3; ++a) w.writeF64(k.hin[a]);
            w.writeU8(k.houtMask);
            for (int a = 0; a < 3; ++a) w.writeF64(k.hout[a]);
        }
    }
    w.writeStringList(res.affected);
    return storeBytesResult(std::move(w.buf));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_morph_bake_skeleton(const uint8_t* ptr, uint32_t len) {
    if (!ptr || !readableRange(ptr, len, 1u)) {
        setLastError("morph_bake_skeleton input out of bounds");
        return 0u;
    }
    WireReader r(ptr, len);
    if (!r.expectTag("MRSK")) { setLastError("morph_bake_skeleton invalid header"); return 0u; }

    SkeletonBakeInput in{};
    in.units = r.readF64();
    const uint32_t nc = r.readU32();
    if (!r.canReadCount(nc, 85u)) { setLastError("morph_bake_skeleton truncated nodes"); return 0u; }
    in.nodes.reserve(nc);
    for (uint32_t i = 0u; i < nc && r.ok; ++i) {
        SkeletonNode nd{};
        nd.parent = r.readI32();
        nd.hasMatrix = r.readU8() != 0u;
        nd.t = r.readVec3d();
        for (int k = 0; k < 4; ++k) nd.r[k] = r.readF64();
        nd.s = r.readVec3d();
        if (nd.hasMatrix) {
            for (int k = 0; k < 16; ++k) nd.matrix[k] = r.readF64();
        }
        in.nodes.push_back(nd);
    }

    const uint32_t jc = r.readU32();
    if (!r.canReadCount(jc, 4u)) { setLastError("morph_bake_skeleton truncated skin"); return 0u; }
    in.skin.joints.resize(jc);
    for (uint32_t i = 0u; i < jc && r.ok; ++i) in.skin.joints[i] = r.readI32();
    const uint32_t ibmc = r.readU32();
    if (!r.canReadCount(ibmc, 128u)) { setLastError("morph_bake_skeleton truncated ibm"); return 0u; }
    in.skin.inverseBindMatrices.resize(ibmc);
    for (uint32_t i = 0u; i < ibmc && r.ok; ++i) {
        for (int k = 0; k < 16; ++k) in.skin.inverseBindMatrices[i][k] = r.readF64();
    }

    in.hasAnimation = r.readU8() != 0u;
    if (in.hasAnimation) {
        const uint32_t sc = r.readU32();
        if (!r.canReadCount(sc, 13u)) { setLastError("morph_bake_skeleton truncated samplers"); return 0u; }
        in.animation.samplers.reserve(sc);
        for (uint32_t i = 0u; i < sc && r.ok; ++i) {
            SkeletonSampler sp{};
            const uint8_t ib = r.readU8();
            sp.interpolation = (ib == 1u) ? GltfSamplerInterp::Step
                             : (ib == 2u) ? GltfSamplerInterp::CubicSpline
                                          : GltfSamplerInterp::Linear;
            sp.comps = r.readU32();
            const uint32_t tc = r.readU32();
            if (!r.canReadCount(tc, 8u)) { setLastError("morph_bake_skeleton truncated sampler times"); return 0u; }
            sp.times.resize(tc);
            for (uint32_t j = 0u; j < tc && r.ok; ++j) sp.times[j] = r.readF64();
            const uint32_t vc = r.readU32();
            if (!r.canReadCount(vc, 8u)) { setLastError("morph_bake_skeleton truncated sampler values"); return 0u; }
            sp.values.resize(vc);
            for (uint32_t j = 0u; j < vc && r.ok; ++j) sp.values[j] = r.readF64();
            in.animation.samplers.push_back(std::move(sp));
        }
        const uint32_t cc = r.readU32();
        if (!r.canReadCount(cc, 9u)) { setLastError("morph_bake_skeleton truncated channels"); return 0u; }
        in.animation.channels.reserve(cc);
        for (uint32_t i = 0u; i < cc && r.ok; ++i) {
            SkeletonChannel ch{};
            ch.node = r.readI32();
            ch.sampler = r.readI32();
            const uint8_t pb = r.readU8();
            ch.path = (pb == 1u) ? GltfChannelPath::Rotation
                    : (pb == 2u) ? GltfChannelPath::Scale
                                 : GltfChannelPath::Translation;
            in.animation.channels.push_back(ch);
        }
    }

    in.meshNodeIndex = r.readI32();
    in.hasSourceSkin = r.readU8() != 0u;
    if (in.hasSourceSkin) {
        const uint32_t svc = r.readU32();
        if (!r.canReadCount(svc, 36u)) { setLastError("morph_bake_skeleton truncated source skin"); return 0u; }
        in.sourceSkin.positions.resize(static_cast<size_t>(svc) * 3u);
        for (size_t i = 0u; i < in.sourceSkin.positions.size() && r.ok; ++i) in.sourceSkin.positions[i] = r.readF32();
        in.sourceSkin.joints.resize(static_cast<size_t>(svc) * 4u);
        for (size_t i = 0u; i < in.sourceSkin.joints.size() && r.ok; ++i) in.sourceSkin.joints[i] = r.readU16();
        in.sourceSkin.weights.resize(static_cast<size_t>(svc) * 4u);
        for (size_t i = 0u; i < in.sourceSkin.weights.size() && r.ok; ++i) in.sourceSkin.weights[i] = r.readF32();
    }

    in.isSpline = r.readU8() != 0u;
    const uint32_t tvc = r.readU32();
    if (!r.canReadCount(tvc, 28u)) { setLastError("morph_bake_skeleton truncated targets"); return 0u; }
    in.targetVertexIds.reserve(tvc);
    in.targetPositions.reserve(tvc);
    for (uint32_t i = 0u; i < tvc && r.ok; ++i) {
        in.targetVertexIds.push_back(r.readString());
        in.targetPositions.push_back(r.readVec3d());
    }

    const uint32_t tsc = r.readU32();
    if (!r.canReadCount(tsc, 60u)) { setLastError("morph_bake_skeleton truncated segments"); return 0u; }
    in.targetSegments.reserve(tsc);
    for (uint32_t i = 0u; i < tsc && r.ok; ++i) {
        SkeletonSegmentTarget seg{};
        seg.id   = r.readString();
        seg.aIdx = r.readU32();
        seg.bIdx = r.readU32();
        seg.ha   = r.readVec3d();
        seg.hb   = r.readVec3d();
        in.targetSegments.push_back(std::move(seg));
    }

    const uint32_t stc = r.readU32();
    if (!r.canReadCount(stc, 8u)) { setLastError("morph_bake_skeleton truncated sampleTimes"); return 0u; }
    in.sampleTimes.resize(stc);
    for (uint32_t i = 0u; i < stc && r.ok; ++i) in.sampleTimes[i] = r.readF64();
    if (r.off < r.size) {
        auto& s = in.sampling.emplace();
        s.duration = r.readF64(); s.fps = r.readF64(); s.samples = r.readF64();
        s.frameStart = r.readF64(); s.frameEnd = r.readF64();
        s.keyframes = r.readU8() != 0;
    }
    if (!r.ok || r.off != r.size) { setLastError("morph_bake_skeleton invalid input"); return 0u; }

    const SkeletonBakeResult res = bakeSkeletonPoses(in);
    if (res.error) { setLastError(res.error); return 0u; }
    WireWriter w;
    w.writeTag("MRSO");
    w.writeU32(static_cast<uint32_t>(res.poses.size()));
    for (const auto& pose : res.poses) {
        w.writeU32(static_cast<uint32_t>(pose.points.size()+pose.handles.size()));
        for (const auto& [i, d] : pose.points) {
            const auto& key = in.targetVertexIds[i];
            w.writeString(in.isSpline ? "v:" + key : key);
            w.writeVec3d(d);
        }
        for (const auto& [key, d] : pose.handles) {
            w.writeString(key);
            w.writeVec3d(d);
        }
    }
    if (in.sampling) {
        w.writeU32(static_cast<uint32_t>(res.frames.size()));
        for (f64 frame : res.frames) w.writeF64(frame);
        for (size_t i = 0; i < res.frames.size(); ++i) {
            const size_t count = w.buf.size();
            w.writeU8(0);
            res.poseKeys(i, [&](size_t key) {
                ++w.buf[count];
                w.writeU32(static_cast<u32>(key));
            });
        }
    }
    return storeBytesResult(std::move(w.buf));
}

// =============================================================================
// Stage U6a: Morph Plan, Pose Track Sync & Skeleton Import Track Plan Exports
// =============================================================================

namespace {

void writeCurveKeyMeta(WireWriter& w, const MorphCurveKeyMeta& km) {
    w.writeI32(km.frame);
    uint16_t fl = 0u;
    if (km.hasAxes)      fl |= (1u << 0);
    if (km.hasInterp)    fl |= (1u << 1);
    if (km.interpSoft)   fl |= (1u << 2);
    if (km.hasModes)     fl |= (1u << 3);
    if (km.modesSoft[0]) fl |= (1u << 4);
    if (km.modesSoft[1]) fl |= (1u << 5);
    if (km.modesSoft[2]) fl |= (1u << 6);
    if (km.hasAuto)      fl |= (1u << 7);
    if (km.autoFlags[0]) fl |= (1u << 8);
    if (km.autoFlags[1]) fl |= (1u << 9);
    if (km.autoFlags[2]) fl |= (1u << 10);
    if (km.hasTin)       fl |= (1u << 11);
    if (km.hasTout)      fl |= (1u << 12);
    if (km.hasHin)       fl |= (1u << 13);
    if (km.hasHout)      fl |= (1u << 14);
    w.writeU16(fl);
    if (km.hasAxes) {
        w.writeU8(static_cast<uint8_t>(km.axes.size()));
        for (uint8_t a : km.axes) w.writeU8(a);
    }
    auto writeOpt3 = [&](bool present, uint8_t mask, const std::array<f64, 3>& arr) {
        if (!present) return;
        w.writeU8(mask);
        for (int a = 0; a < 3; ++a) w.writeF64(arr[a]);
    };
    writeOpt3(km.hasTin,  km.tinMask,  km.tin);
    writeOpt3(km.hasTout, km.toutMask, km.tout);
    writeOpt3(km.hasHin,  km.hinMask,  km.hin);
    writeOpt3(km.hasHout, km.houtMask, km.hout);
}

} // namespace

FRAME_WASM_EXPORT uint32_t frame_wasm_morph_plan_v1(const uint8_t* ptr, uint32_t len) {
    using namespace frame::editor::morph_edit;
    if (!ptr || len < 8u || !readableRange(ptr, len, 1u)) {
        setLastError("morph_plan_v1 input out of bounds");
        return 0u;
    }
    WireReader r(ptr, len);
    if (!r.expectTag("MRPL")) { setLastError("morph_plan_v1 invalid header"); return 0u; }

    const uint32_t subOp = r.readU32(); // 0=PlanMorphEdit, 1=ValidateKeys, 2=ValidateRegionsOnly
    WireWriter w;
    w.writeTag("MRPX");
    std::string err;

    if (subOp == 1u) {
        const uint32_t kc = r.readU32();
        if (!r.canReadCount(kc, 13u)) { setLastError("morph_plan_v1 truncated keys"); return 0u; }
        std::vector<MorphKey> keys;
        keys.reserve(kc);
        for (uint32_t i = 0u; i < kc && r.ok; ++i) keys.push_back(readKey(r));
        if (!r.ok || r.off != r.size) { setLastError("morph_plan_v1 malformed keys"); return 0u; }
        const Status st = validateMorphKeys(keys, &err);
        w.writeU32(static_cast<uint32_t>(st));
        w.writeU32(0u);
        w.writeU32(kInvalidU32);
        w.writeString(err);
        return storeBytesResult(std::move(w.buf));
    }

    if (subOp == 2u) {
        const uint32_t rc = r.readU32();
        if (!r.canReadCount(rc, 61u)) { setLastError("morph_plan_v1 truncated regions"); return 0u; }
        std::vector<RawRegionInput> regs;
        regs.reserve(rc);
        for (uint32_t i = 0u; i < rc && r.ok; ++i) {
            RawRegionInput rg{};
            rg.controls = r.readStringList();
            rg.centerMm = r.readVec3d();
            rg.axis     = r.readVec3d();
            rg.angleDeg = r.readF64();
            const uint8_t rf = r.readU8();
            rg.hasPosition    = (rf & 1u) != 0u;
            rg.hasScale       = (rf & 2u) != 0u;
            rg.referenceFrame = (rf & 4u) != 0u;
            if (rg.hasPosition) rg.positionMm = r.readVec3d();
            if (rg.hasScale)    rg.scale      = r.readVec3d();
            regs.push_back(std::move(rg));
        }
        if (!r.ok || r.off != r.size) { setLastError("morph_plan_v1 malformed regions"); return 0u; }
        const Status st = validateMorphRegions(nullptr, regs, &err);
        w.writeU32(static_cast<uint32_t>(st));
        w.writeU32(0u);
        w.writeU32(kInvalidU32);
        w.writeString(err);
        return storeBytesResult(std::move(w.buf));
    }

    if (subOp != 0u) { setLastError("morph_plan_v1 invalid subOp"); return 0u; }

    MorphTagSnapshot snap{};
    const uint8_t snapFl = r.readU8();
    snap.exists   = (snapFl & 1u) != 0u;
    snap.isSpline = (snapFl & 2u) != 0u;
    snap.mode     = r.readU8();
    snap.activeId = r.readString();
    const uint32_t pc = r.readU32();
    if (!r.canReadCount(pc, 32u)) { setLastError("morph_plan_v1 truncated poses"); return 0u; }
    snap.poses.reserve(pc);
    for (uint32_t i = 0u; i < pc && r.ok; ++i) {
        MorphPoseSummary ps{};
        ps.id        = r.readString();
        ps.name      = r.readString();
        ps.minVal    = r.readF64();
        ps.maxVal    = r.readF64();
        ps.weightPct = r.readF64();
        snap.poses.push_back(std::move(ps));
    }

    MorphEditRequest req{};
    const uint32_t actCode = r.readU32();
    const uint32_t rfl = r.readU32();
    req.supportedOwner  = (rfl & (1u << 0)) != 0u;
    req.hasMode         = (rfl & (1u << 1)) != 0u;
    req.hasName         = (rfl & (1u << 2)) != 0u;
    req.hasPoseToken    = (rfl & (1u << 3)) != 0u;
    req.hasMin          = (rfl & (1u << 4)) != 0u;
    req.hasMax          = (rfl & (1u << 5)) != 0u;
    req.hasInterp       = (rfl & (1u << 6)) != 0u;
    req.hasNativeCurves = (rfl & (1u << 7)) != 0u;
    req.nativeCurves    = (rfl & (1u << 8)) != 0u;
    req.hasRegions      = (rfl & (1u << 9)) != 0u;
    req.hasDeltas       = (rfl & (1u << 10)) != 0u;
    req.hasGroups       = (rfl & (1u << 11)) != 0u;
    const bool hasKeySet = (rfl & (1u << 12)) != 0u;
    const bool hasPtsMap = (rfl & (1u << 13)) != 0u;
    req.reqMode = r.readU8();
    const uint8_t interpByte = r.readU8();
    if (actCode > 9u || (req.hasInterp && interpByte > 2u)) {
        const char* msg = (actCode > 9u) ? "Invalid Morph action" : "Invalid Morph interpolation";
        w.writeU32(static_cast<uint32_t>(Status::InvalidArgument));
        w.writeU32(0u);
        w.writeU32(kInvalidU32);
        w.writeString(msg);
        w.writeF64(0.0);
        w.writeF64(1.0);
        w.writeU32(0u);
        return storeBytesResult(std::move(w.buf));
    }
    req.action = static_cast<Action>(actCode);
    req.interp = (interpByte == 0u) ? InterpKind::Linear
               : (interpByte == 2u ? InterpKind::Spline : InterpKind::Arc);
    if (req.hasName)      req.name      = r.readString();
    if (req.hasPoseToken) req.poseToken = r.readString();
    if (req.hasMin)       req.minVal    = r.readF64();
    if (req.hasMax)       req.maxVal    = r.readF64();

    const uint32_t vc = r.readU32();
    if (!r.canReadCount(vc, 12u)) { setLastError("morph_plan_v1 truncated values"); return 0u; }
    req.valueUpdates.reserve(vc);
    for (uint32_t i = 0u; i < vc && r.ok; ++i) {
        std::string k = r.readString();
        const f64 v = r.readF64();
        req.valueUpdates.emplace_back(std::move(k), v);
    }

    if (req.hasDeltas) {
        const uint32_t dc = r.readU32();
        if (!r.canReadCount(dc, 28u)) { setLastError("morph_plan_v1 truncated deltas"); return 0u; }
        req.deltas.reserve(dc);
        for (uint32_t i = 0u; i < dc && r.ok; ++i) {
            RawDelta d{};
            d.key = r.readString();
            d.deltaMm = r.readVec3d();
            req.deltas.push_back(std::move(d));
        }
    }
    if (req.hasRegions) {
        const uint32_t rc = r.readU32();
        if (!r.canReadCount(rc, 61u)) { setLastError("morph_plan_v1 truncated regions"); return 0u; }
        req.regions.reserve(rc);
        for (uint32_t i = 0u; i < rc && r.ok; ++i) {
            RawRegionInput rg{};
            rg.controls = r.readStringList();
            rg.centerMm = r.readVec3d();
            rg.axis     = r.readVec3d();
            rg.angleDeg = r.readF64();
            const uint8_t rf = r.readU8();
            rg.hasPosition    = (rf & 1u) != 0u;
            rg.hasScale       = (rf & 2u) != 0u;
            rg.referenceFrame = (rf & 4u) != 0u;
            if (rg.hasPosition) rg.positionMm = r.readVec3d();
            if (rg.hasScale)    rg.scale      = r.readVec3d();
            req.regions.push_back(std::move(rg));
        }
    }
    if (req.hasGroups) {
        const uint32_t gc = r.readU32();
        if (!r.canReadCount(gc, 17u)) { setLastError("morph_plan_v1 truncated groups"); return 0u; }
        req.groups.reserve(gc);
        for (uint32_t i = 0u; i < gc && r.ok; ++i) {
            RawGroupInput g{};
            g.controls = r.readStringList();
            g.axes[0]  = r.readString();
            g.axes[1]  = r.readString();
            g.axes[2]  = r.readString();
            g.hasCenter = r.readU8() != 0u;
            if (g.hasCenter) g.centerMm = r.readVec3d();
            req.groups.push_back(std::move(g));
        }
    }

    std::vector<std::string> keyStrings;
    std::unordered_set<std::string_view> keySet;
    if (hasKeySet) {
        keyStrings = r.readStringList();
        keySet.reserve(keyStrings.size() * 2u + 1u);
        for (const auto& s : keyStrings) keySet.insert(s);
    }
    PointMap pts;
    if (hasPtsMap) pts = readPointMap(r);
    if (!r.ok || r.off != r.size) { setLastError("morph_plan_v1 malformed input"); return 0u; }

    MorphEditPlan plan{};
    const Status st = planMorphEdit(snap, req, hasKeySet ? &keySet : nullptr, hasPtsMap ? &pts : nullptr, plan, &err);
    w.writeU32(static_cast<uint32_t>(st));
    w.writeU32(static_cast<uint32_t>(plan.sessionOp));
    w.writeU32(plan.resolvedPoseIdx);
    w.writeString(err);
    w.writeF64(plan.resolvedMin);
    w.writeF64(plan.resolvedMax);
    w.writeU32(static_cast<uint32_t>(plan.resolvedWeights.size()));
    for (const auto& [pi, pct] : plan.resolvedWeights) {
        w.writeU32(pi);
        w.writeF64(pct);
    }
    return storeBytesResult(std::move(w.buf));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_morph_sync_tracks_v1(const uint8_t* ptr, uint32_t len) {
    using namespace frame::editor::morph_edit;
    if (!ptr || len < 12u || !readableRange(ptr, len, 1u)) {
        setLastError("morph_sync_tracks_v1 input out of bounds");
        return 0u;
    }
    WireReader r(ptr, len);
    if (!r.expectTag("MRST")) { setLastError("morph_sync_tracks_v1 invalid header"); return 0u; }
    const MorphModel model = readModel(r);
    const uint32_t poseIdx = r.readU32();
    const uint32_t tc = r.readU32();
    if (!r.canReadCount(tc, 32u)) { setLastError("morph_sync_tracks_v1 truncated tracks"); return 0u; }
    std::vector<PoseCurveTrack> edited;
    edited.reserve(tc);
    for (uint32_t i = 0u; i < tc && r.ok; ++i) {
        PoseCurveTrack tr{};
        tr.path = r.readString();
        tr.base = r.readVec3d();
        const uint32_t kc = r.readU32();
        if (!r.canReadCount(kc, 30u)) { setLastError("morph_sync_tracks_v1 truncated keys"); return 0u; }
        tr.keys.reserve(kc);
        for (uint32_t j = 0u; j < kc && r.ok; ++j) {
            PoseCurveKey k{};
            k.frame = r.readI32();
            k.v     = r.readVec3d();
            const uint8_t ac = r.readU8();
            if (ac > 3u) { r.ok = false; break; }
            k.axes.resize(ac);
            for (uint8_t a = 0u; a < ac && r.ok; ++a) k.axes[a] = r.readU8();
            const uint16_t fl = r.readU16();
            k.interpSoft   = (fl & (1u << 0)) != 0u;
            k.modesSoft[0] = (fl & (1u << 1)) != 0u;
            k.modesSoft[1] = (fl & (1u << 2)) != 0u;
            k.modesSoft[2] = (fl & (1u << 3)) != 0u;
            k.autoFlags[0] = (fl & (1u << 4)) != 0u;
            k.autoFlags[1] = (fl & (1u << 5)) != 0u;
            k.autoFlags[2] = (fl & (1u << 6)) != 0u;
            k.tinMask  = r.readU8();
            k.toutMask = r.readU8();
            k.hinMask  = r.readU8();
            k.houtMask = r.readU8();
            for (int a = 0; a < 3; ++a) if (k.tinMask  & (1u << a)) k.tin[a]  = r.readF64();
            for (int a = 0; a < 3; ++a) if (k.toutMask & (1u << a)) k.tout[a] = r.readF64();
            for (int a = 0; a < 3; ++a) if (k.hinMask  & (1u << a)) k.hin[a]  = r.readF64();
            for (int a = 0; a < 3; ++a) if (k.houtMask & (1u << a)) k.hout[a] = r.readF64();
            tr.keys.push_back(std::move(k));
        }
        edited.push_back(std::move(tr));
    }
    if (!r.ok || r.off != r.size) { setLastError("morph_sync_tracks_v1 malformed input"); return 0u; }

    std::vector<MorphKey> outKeys;
    std::vector<MorphCurveMetaEntry> outMeta;
    std::string err;
    if (!syncMorphPoseTracks(model.reference, model, poseIdx, edited, outKeys, outMeta, &err)) {
        setLastError(err.empty() ? "morph_sync_tracks_v1 failed" : err);
        return 0u;
    }

    WireWriter w;
    w.writeTag("MRSX");
    w.writeU32(static_cast<uint32_t>(outKeys.size()));
    for (const auto& k : outKeys) writeKey(w, k);
    w.writeU32(static_cast<uint32_t>(outMeta.size()));
    for (const auto& me : outMeta) {
        w.writeString(me.path);
        w.writeU32(static_cast<uint32_t>(me.keys.size()));
        for (const auto& km : me.keys) writeCurveKeyMeta(w, km);
    }
    return storeBytesResult(std::move(w.buf));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_morph_skeleton_plan_v1(const uint8_t* ptr, uint32_t len) {
    using namespace frame::editor::morph_edit;
    if (!ptr || len < 16u || !readableRange(ptr, len, 1u)) {
        setLastError("morph_skeleton_plan_v1 input out of bounds");
        return 0u;
    }
    WireReader r(ptr, len);
    if (!r.expectTag("MRKP")) { setLastError("morph_skeleton_plan_v1 invalid header"); return 0u; }
    const uint32_t poseCount = r.readU32();
    const uint32_t flags     = r.readU32();
    const double curTotal    = r.readF64();
    const std::string clipPrefix = r.readString();
    const uint32_t fc = r.readU32();
    if (!r.canReadCount(fc, 8u)) { setLastError("morph_skeleton_plan_v1 truncated frames"); return 0u; }
    std::vector<f64> frames(fc);
    for (uint32_t i = 0u; i < fc && r.ok; ++i) frames[i] = r.readF64();
    const std::vector<std::string> existing = r.readStringList();
    if (!r.ok || r.off != r.size) { setLastError("morph_skeleton_plan_v1 malformed input"); return 0u; }

    std::vector<std::string_view> existingViews;
    existingViews.reserve(existing.size());
    for (const auto& s : existing) existingViews.push_back(s);

    SkeletonTrackPlan plan{};
    std::string err;
    const Status st = planSkeletonImportTracks(
        poseCount, frames, clipPrefix, existingViews,
        (flags & 1u) != 0u, (flags & 2u) != 0u, curTotal, plan, &err);

    WireWriter w;
    w.writeTag("MRKX");
    w.writeU32(static_cast<uint32_t>(st));
    w.writeString(err);
    w.writeF64(plan.nextTimelineTotal);
    w.writeStringList(plan.poseNames);
    w.writeU32(static_cast<uint32_t>(plan.tentKeys.size()));
    for (const auto& tk : plan.tentKeys) {
        w.writeU32(tk.poseIndex);
        w.writeF64(tk.frame);
        w.writeF64(tk.valuePct);
    }
    return storeBytesResult(std::move(w.buf));
}

} // namespace frame::wasm_abi

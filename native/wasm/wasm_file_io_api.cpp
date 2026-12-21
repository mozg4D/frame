#include "frame_wasm_abi.hpp"
#include "io/web_io.hpp"

#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <string>
#include <string_view>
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

bool readableRange(const void* ptr, size_t count, size_t width) {
    if (!ptr) return count == 0u;
    if (count > std::numeric_limits<size_t>::max() / width) return false;
    const uintptr_t start = reinterpret_cast<uintptr_t>(ptr);
    const size_t bytes = count * width;
#ifdef __EMSCRIPTEN__
    const size_t heapSize = emscripten_get_heap_size();
    return start <= heapSize && bytes <= heapSize - start;
#else
    return bytes <= UINTPTR_MAX - start;
#endif
}

struct WireWriter {
    std::vector<uint8_t> buf;

    void writeTag(const char tag[4]) {
        buf.insert(buf.end(), reinterpret_cast<const uint8_t*>(tag),
                   reinterpret_cast<const uint8_t*>(tag) + 4);
    }
    void writeU8(uint8_t v) { buf.push_back(v); }
    void writeU32(uint32_t v) {
        const size_t o = buf.size();
        buf.resize(o + 4u);
        std::memcpy(buf.data() + o, &v, 4u);
    }
    void writeI32(int32_t v) {
        const size_t o = buf.size();
        buf.resize(o + 4u);
        std::memcpy(buf.data() + o, &v, 4u);
    }
    void writeF64(double v) {
        const size_t o = buf.size();
        buf.resize(o + 8u);
        std::memcpy(buf.data() + o, &v, 8u);
    }
    void writeStr(std::string_view s) {
        writeU32(static_cast<uint32_t>(s.size()));
        if (!s.empty()) {
            const size_t o = buf.size();
            buf.resize(o + s.size());
            std::memcpy(buf.data() + o, s.data(), s.size());
        }
    }
    void writeRaw(const void* p, size_t nBytes) {
        if (!nBytes) return;
        const size_t o = buf.size();
        buf.resize(o + nBytes);
        std::memcpy(buf.data() + o, p, nBytes);
    }
    void align4() {
        while ((buf.size() & 3u) != 0u) buf.push_back(0u);
    }
    void align8() {
        while ((buf.size() & 7u) != 0u) buf.push_back(0u);
    }
};

} // namespace

// =============================================================================
// 1. SVG Decoder: returns "SVGO" binary wire response
// =============================================================================

FRAME_WASM_EXPORT uint32_t frame_wasm_decode_svg(const uint8_t* dataPtr,
                                                 uint32_t byteLen,
                                                 const uint8_t* namePtr,
                                                 uint32_t nameLen) {
    setLastError("");
    if (!readableRange(dataPtr, byteLen, 1u) || !readableRange(namePtr, nameLen, 1u)) {
        setLastError("Invalid SVG input buffer");
        return 0u;
    }
    const std::span<const u8> bytes(dataPtr, byteLen);
    const std::string_view fileName =
        (namePtr && nameLen) ? std::string_view(reinterpret_cast<const char*>(namePtr), nameLen)
                             : std::string_view("scene.svg");
    io::ParsedSvgScene parsed{};
    std::string err;
    io::SvgDecodeOptions opts{};
    opts.strictNamespace = true;
    opts.preserveGroups  = true;
    if (!io::decodeSvgWeb(bytes, fileName, parsed, &err, opts)) {
        setLastError(err.empty() ? "SVG decode failed" : err);
        return 0u;
    }

    WireWriter w;
    w.buf.reserve(256u + parsed.objects.size() * 128u);
    w.writeTag("SVGO");
    w.writeU32(static_cast<uint32_t>(parsed.objects.size()));
    for (const auto& o : parsed.objects) {
        w.writeI32(o.parentIndex);
        w.writeU8(o.isSpline ? 1u : 0u);
        w.writeStr(o.name);
        for (int k = 0; k < 12; ++k) w.writeF64(o.matrix[static_cast<size_t>(k)]);
        if (o.isSpline) {
            const auto& c = o.cage;
            w.writeU32(c.nextId);
            w.writeF64(c.approxAngle);
            w.writeU32(static_cast<uint32_t>(c.vertices.size()));
            for (const auto& v : c.vertices) {
                w.writeStr(v.id);
                w.writeF64(v.pos.x);
                w.writeF64(v.pos.y);
                w.writeF64(v.pos.z);
            }
            w.writeU32(static_cast<uint32_t>(c.segments.size()));
            for (const auto& s : c.segments) {
                w.writeStr(s.id);
                w.writeU32(s.a);
                w.writeU32(s.b);
                w.writeF64(s.ha.x); w.writeF64(s.ha.y); w.writeF64(s.ha.z);
                w.writeF64(s.hb.x); w.writeF64(s.hb.y); w.writeF64(s.hb.z);
                w.writeStr(s.sequence);
            }
            w.writeU32(static_cast<uint32_t>(c.sequences.size()));
            for (const auto& q : c.sequences) {
                w.writeStr(q.id);
                w.writeU8(q.closed ? 1u : 0u);
                w.writeU32(q.first);
                w.writeU32(static_cast<uint32_t>(q.segments.size()));
                for (u32 si : q.segments) w.writeU32(si);
            }
        }
    }
    return storeBytesResult(std::move(w.buf));
}

// =============================================================================
// 2. 3MF Decoder: returns "3MFO" binary wire response
// =============================================================================

FRAME_WASM_EXPORT uint32_t frame_wasm_decode_3mf(const uint8_t* dataPtr,
                                                 uint32_t byteLen) {
    setLastError("");
    if (!readableRange(dataPtr, byteLen, 1u)) {
        setLastError("Invalid 3MF input buffer");
        return 0u;
    }
    io::Parsed3mfScene parsed{};
    std::string err;
    if (!io::decode3mfWeb(std::span<const u8>(dataPtr, byteLen), parsed, &err)) {
        setLastError(err.empty() ? "3MF decode failed" : err);
        return 0u;
    }

    WireWriter w;
    w.buf.reserve(512u + parsed.meshes.size() * 256u + parsed.objects.size() * 128u);
    w.writeTag("3MFO");
    w.writeU32(static_cast<uint32_t>(parsed.materials.size()));
    for (const auto& m : parsed.materials) {
        w.writeStr(m.name);
        w.writeF64(m.h);
        w.writeF64(m.s);
        w.writeF64(m.l);
        w.writeF64(m.rough);
        w.writeF64(m.metal);
        w.writeF64(m.opac);
        w.writeU8(m.alphaMode);
    }
    w.writeU32(static_cast<uint32_t>(parsed.meshes.size()));
    for (const auto& m : parsed.meshes) {
        const uint32_t vc = static_cast<uint32_t>(m.positions.size() / 3u);
        const uint32_t tc = static_cast<uint32_t>(m.indices.size() / 3u);
        w.writeU32(vc);
        w.writeU32(tc);
        w.align4();
        w.writeRaw(m.positions.data(), static_cast<size_t>(vc) * 12u);
        w.writeRaw(m.indices.data(), static_cast<size_t>(tc) * 12u);
        w.writeU32(static_cast<uint32_t>(m.ranges.size()));
        for (const auto& r : m.ranges) {
            w.writeU32(r.start);
            w.writeU32(r.count);
            w.writeI32(r.material);
        }
    }
    w.writeU32(static_cast<uint32_t>(parsed.objects.size()));
    for (const auto& o : parsed.objects) {
        w.writeI32(o.parentIndex);
        w.writeStr(o.name);
        for (int k = 0; k < 12; ++k) w.writeF64(o.matrix[static_cast<size_t>(k)]);
        w.writeI32(o.meshIndex);
    }
    return storeBytesResult(std::move(w.buf));
}

// =============================================================================
// 3. DXF Decoder: returns "DXFO" binary wire response
// =============================================================================

FRAME_WASM_EXPORT uint32_t frame_wasm_parse_dxf(const uint8_t* dataPtr,
                                                uint32_t byteLen) {
    setLastError("");
    if (!readableRange(dataPtr, byteLen, 1u)) {
        setLastError("Invalid DXF input buffer");
        return 0u;
    }
    io::ParsedDxfScene parsed{};
    std::string err;
    if (!io::parseDxfWeb(std::span<const u8>(dataPtr, byteLen), parsed, &err)) {
        setLastError(err.empty() ? "DXF parse failed" : err);
        return 0u;
    }

    WireWriter w;
    w.buf.reserve(1024u + parsed.items.size() * 256u);
    w.writeTag("DXFO");
    const auto& r = parsed.report;
    w.writeStr(r.version);
    w.writeStr(r.encoding);
    w.writeU8(r.hasUnits ? 1u : 0u);
    w.writeI32(r.units);
    w.writeF64(r.scale);
    w.writeF64(static_cast<double>(r.entities));
    w.writeF64(static_cast<double>(r.expanded));
    w.writeF64(static_cast<double>(r.curves));
    w.writeF64(static_cast<double>(r.triangles));
    w.writeU8(r.partial ? 1u : 0u);
    w.writeU32(static_cast<uint32_t>(r.skipped.size()));
    for (const auto& [k, v] : r.skipped) {
        w.writeStr(k);
        w.writeF64(static_cast<double>(v));
    }
    w.writeU32(static_cast<uint32_t>(r.features.size()));
    for (const auto& [k, v] : r.features) {
        w.writeStr(k);
        w.writeF64(static_cast<double>(v));
    }

    w.writeU32(static_cast<uint32_t>(parsed.items.size()));
    for (const auto& it : parsed.items) {
        w.writeStr(it.name);
        w.writeU8(it.visible ? 1u : 0u);
        w.writeU8(it.isMesh ? 1u : 0u);
        if (it.isMesh) {
            const uint32_t vc = static_cast<uint32_t>(it.vertices.size() / 3u);
            const uint32_t tc = static_cast<uint32_t>(it.indices.size() / 3u);
            w.writeU32(vc);
            w.writeU32(tc);
            w.align4();
            w.writeRaw(it.vertices.data(), static_cast<size_t>(vc) * 12u);
            w.writeRaw(it.indices.data(), static_cast<size_t>(tc) * 12u);
        } else {
            w.writeU32(static_cast<uint32_t>(it.paths.size()));
            for (const auto& path : it.paths) {
                w.writeU8(path.closed ? 1u : 0u);
                w.writeU32(static_cast<uint32_t>(path.curves.size()));
                w.align8();
                for (const auto& c : path.curves) {
                    for (int k = 0; k < 4; ++k) {
                        w.writeF64(c[static_cast<size_t>(k)].x);
                        w.writeF64(c[static_cast<size_t>(k)].y);
                        w.writeF64(c[static_cast<size_t>(k)].z);
                    }
                }
            }
        }
    }
    return storeBytesResult(std::move(w.buf));
}

} // namespace frame::wasm_abi

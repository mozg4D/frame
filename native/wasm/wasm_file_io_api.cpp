#include "frame_wasm_abi.hpp"
#include "io/web_io.hpp"
#include "io/polygon_import.hpp"
#include "io/mesh_io.hpp"
#include "core/expansion_budget.hpp"
#include <unordered_map>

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

// =============================================================================
// 4. STEP Decoder: returns "STPO" binary wire response
// =============================================================================

FRAME_WASM_EXPORT uint32_t frame_wasm_parse_step(const uint8_t* dataPtr,
                                                 uint32_t byteLen) {
    setLastError("");
    if (!readableRange(dataPtr, byteLen, 1u)) {
        setLastError("Invalid STEP input buffer");
        return 0u;
    }
    io::ParsedStepScene parsed{};
    std::string err;
    if (!io::parseStepWeb(std::span<const u8>(dataPtr, byteLen), parsed, &err)) {
        setLastError(err.empty() ? "STEP: parse failed" : err);
        return 0u;
    }

    // STPO carries placed meshes. Keep prototype sharing through decoding and
    // write transformed positions directly into the final payload.
    const bool assembly = !parsed.instances.empty();
    const size_t count = assembly ? parsed.instances.size() : parsed.parts.size();
    auto partAt = [&](size_t i) -> const io::StepPart& {
        return parsed.parts[assembly ? parsed.instances[i].part : i];
    };
    auto nameAt = [&](size_t i) -> std::string_view {
        return assembly ? parsed.instances[i].name : parsed.parts[i].name;
    };
    WireWriter w;
    u64 bytes = 8;
    for (size_t i = 0; i < count; ++i) {
        const auto& p = partAt(i);
        bytes = (bytes + 12 + nameAt(i).size() + 3) & ~u64{3};
        bytes += static_cast<u64>(p.vertices.size()) * sizeof(f32) + static_cast<u64>(p.indices.size()) * sizeof(u32);
        if (bytes > UINT32_MAX || bytes > w.buf.max_size()) {
            setLastError("STEP: result exceeds addressable storage");
            return 0u;
        }
    }
    if (bytes > ExpansionBudget::available()) {
        setLastError("STEP: insufficient memory for placed meshes");
        return 0u;
    }
    w.buf.reserve(static_cast<size_t>(bytes));
    w.writeTag("STPO");
    w.writeU32(static_cast<u32>(count));
    for (size_t i = 0; i < count; ++i) {
        const auto& p = partAt(i);
        w.writeStr(nameAt(i));
        w.writeU32(static_cast<u32>(p.vertices.size() / 3));
        w.writeU32(static_cast<u32>(p.indices.size() / 3));
        w.align4();
        const auto* local = assembly ? &parsed.instances[i].local : nullptr;
        if (!local) w.writeRaw(p.vertices.data(), p.vertices.size() * sizeof(f32));
        else {
            for (size_t j = 0; j < p.vertices.size(); j += 3) {
                const auto v = local->transformPoint({p.vertices[j], p.vertices[j + 1], p.vertices[j + 2]});
                constexpr auto max = std::numeric_limits<f32>::max();
                if (!(std::abs(v.x) <= max && std::abs(v.y) <= max && std::abs(v.z) <= max)) {
                    setLastError("STEP: placement exceeds Float32 range");
                    return 0u;
                }
                const f32 xyz[]{static_cast<f32>(v.x), static_cast<f32>(v.y), static_cast<f32>(v.z)};
                w.writeRaw(xyz, sizeof(xyz));
            }
        }
        if (local && local->determinant3x3() < 0) {
            for (size_t j = 0; j < p.indices.size(); j += 3) {
                w.writeU32(p.indices[j]);
                w.writeU32(p.indices[j + 2]);
                w.writeU32(p.indices[j + 1]);
            }
        } else w.writeRaw(p.indices.data(), p.indices.size() * sizeof(u32));
    }
    return storeBytesResult(std::move(w.buf));
}

// Both polygon and glTF workers borrow the companion packet until decode completes.
static bool readResources(const uint8_t* extPtr, uint32_t extLen, std::vector<io::ExternalResource>& externals) {
    if (!readableRange(extPtr, extLen, 1u)) {
        setLastError("Invalid external resource buffer");
        return false;
    }

    if (extLen) {
        if (!extPtr || extLen < 8u || std::memcmp(extPtr, "GLTE", 4) != 0) {
            setLastError("Invalid GLTE external resource packet");
            return false;
        }
        size_t o = 4u;
        auto rdU32 = [&](uint32_t& out) -> bool {
            if (extLen - o < 4u) return false;
            std::memcpy(&out, extPtr + o, 4u);
            o += 4u;
            return true;
        };
        uint32_t count = 0;
        if (!rdU32(count) || count > (extLen - o) / 9u) { setLastError("Truncated GLTE external resource count"); return false; }
        if (!ExpansionBudget::forRequest(u64(count) * sizeof(io::ExternalResource)).reserve(externals, count)) {
            setLastError("External resource table exceeds available storage");
            return false;
        }
        for (uint32_t i = 0; i < count; ++i) {
            if (o >= extLen) { setLastError("Truncated GLTE entry"); return false; }
            const uint8_t missing = extPtr[o++];
            uint32_t uLen = 0, dLen = 0;
            if (!rdU32(uLen) || uLen > extLen - o) { setLastError("Truncated GLTE URI"); return false; }
            const std::string_view uri(reinterpret_cast<const char*>(extPtr + o), uLen);
            o += uLen;
            if (!rdU32(dLen) || dLen > extLen - o) { setLastError("Truncated GLTE payload"); return false; }
            externals.push_back({uri, std::span<const uint8_t>(extPtr + o, dLen), missing != 0});
            o += dLen;
        }
        if (o != extLen) { setLastError("Unexpected GLTE bytes"); return false; }
    }

    return true;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_parse_mesh(const uint8_t* data, uint32_t size, uint32_t kind) {
    setLastError("");
    if (!data || !readableRange(data, size, 1u)) { setLastError("Invalid polygon file buffer"); return 0; }
    auto slot = std::make_unique<io::PolygonInput>();
    std::string error;
    using namespace frame::io;
    bool ok;
    switch (kind) {
    case 1: ok = parsePly({data, size}, 1.0, *slot, &error); break;
    case 2: ok = parseVtk({data, size}, 1.0, *slot, &error); break;
    case 3: ok = parseObj({data, size}, 1.0, *slot, &error); break;
    case 4: ok = decodeStlGeometry({data, size}, 1.0, slot->positions, slot->indices, &error); break;
    default: setLastError("Unsupported polygon format"); return 0;
    }
    if (!ok) { setLastError(error.c_str()); return 0; }
    // The byte handle owns geometry until the worker has copied its final
    // typed arrays. Only referenced OBJ libraries cross to the file host.
    WireWriter header;
    static_assert(sizeof(Vec3f) == 3 * sizeof(float) && sizeof(Vec2f) == 2 * sizeof(float));
    header.writeU32(static_cast<u32>(slot->positions.size()));
    header.writeU32(static_cast<u32>(slot->indices.size() / 3));
    header.writeU32(static_cast<u32>(reinterpret_cast<uintptr_t>(slot->positions.data())));
    header.writeU32(static_cast<u32>(reinterpret_cast<uintptr_t>(slot->indices.data())));
    header.writeU32(slot->uv.empty() ? 0 : static_cast<u32>(reinterpret_cast<uintptr_t>(slot->uv.data())));
    if (!slot->ranges.empty())
        for (auto path : slot->libraries) header.writeStr(slot->text(path));
    const auto h = storeBytesResult(std::move(header.buf));
    *polygonInputSlot(h) = std::move(slot);
    return h;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_obj_materials(uint32_t handle, const uint8_t* extPtr, uint32_t extLen) {
    setLastError("");
    const auto* slot = polygonInputSlot(handle);
    if (!slot || !*slot) { setLastError("Invalid OBJ handle"); return 0; }
    const auto& mesh = **slot;
    std::vector<io::ExternalResource> files;
    if (!readResources(extPtr, extLen, files)) return 0;
    if (files.size() != mesh.libraries.size()) { setLastError("Incomplete OBJ resource list"); return 0; }
    io::ObjMaterials catalog;
    for (size_t i = 0; i < files.size(); ++i) {
        const auto& file = files[i];
        if (file.uri != mesh.text(mesh.libraries[i])) { setLastError("Mismatched OBJ library"); return 0; }
        if (!file.missing && !file.bytes.empty())
            catalog.read({reinterpret_cast<const char*>(file.bytes.data()), file.bytes.size()}, file.uri);
    }
    size_t cursor = 0;
    const auto plan = catalog.bind(mesh, cursor, 0, mesh.indices.size() / 3u);
    WireWriter w;
    w.writeTag("OBM1");
    w.writeU32(static_cast<u32>(plan.used.size()));
    std::unordered_map<std::string_view, u32> indices;
    std::vector<std::string_view> paths;
    for (auto index : plan.used) {
        const auto& m = catalog[index];
        w.writeStr(m.name);
        w.writeF64(m.h); w.writeF64(m.s); w.writeF64(m.l);
        w.writeF64(m.rough); w.writeF64(m.metal); w.writeF64(m.emm);
        w.writeF64(m.opac); w.writeF64(m.ior);
        w.writeU8(m.alphaMode);
        for (const auto& path : m.mapPaths) {
            if (path.empty()) { w.writeU32(kInvalidU32); continue; }
            auto [it, added] = indices.try_emplace(path, static_cast<u32>(paths.size()));
            if (added) paths.push_back(path);
            w.writeU32(it->second);
        }
    }
    w.writeU32(static_cast<u32>(paths.size()));
    for (auto path : paths) w.writeStr(path);
    w.writeU32(plan.base);
    w.writeU32(static_cast<u32>(plan.ranges.size()));
    for (const auto& span : plan.ranges) {
        w.writeU32(span.start);
        w.writeU32(span.count);
        w.writeU32(span.material);
    }
    return storeBytesResult(std::move(w.buf));
}

// =============================================================================
// 5. glTF 2.0 / GLB Decoder: returns "GLTO" binary wire response
// =============================================================================

// The worker keeps the primary allocation alive until this handle is freed.
// Free before finish cancels the pending decode and releases its document.
FRAME_WASM_EXPORT uint32_t frame_wasm_prepare_gltf(const uint8_t* data, uint32_t len) {
    setLastError("");
    if (!readableRange(data, len, 1u)) { setLastError("Invalid glTF input buffer"); return 0; }
    auto doc = std::make_unique<io::GltfDocument>();
    std::string error;
    if (!doc->read({data, len}, &error)) { setLastError(std::move(error)); return 0; }
    WireWriter uris;
    for (auto uri : doc->externalUris()) uris.writeStr(uri);
    const auto h = storeBytesResult(std::move(uris.buf));
    *gltfDocumentSlot(h) = std::move(doc);
    return h;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_finish_gltf(uint32_t handle, const uint8_t* extPtr,
                                                  uint32_t extLen, double units, uint32_t allowSkeletonOnly) {
    setLastError("");
    auto* slot = gltfDocumentSlot(handle);
    if (!slot || !*slot) { setLastError("Invalid prepared glTF handle"); return 0; }
    auto doc = std::move(*slot);
    std::vector<io::ExternalResource> externals;
    if (!readResources(extPtr, extLen, externals)) return 0;

    io::ParsedGltfScene parsed{};
    std::string err;
    io::GltfDecodeOptions opts{};
    opts.units = (units > 0.0) ? units : 1000.0;
    opts.allowSkeletonOnly = (allowSkeletonOnly != 0u);
    opts.borrowInputImages = true;
    const bool ok = doc->decode(externals, parsed, &err, opts);
    doc.reset();
    if (!ok) {
        setLastError(err.empty() ? "glTF decode failed" : err);
        return 0u;
    }

    WireWriter w;
    w.buf.reserve(1024u + parsed.meshes.size() * 256u + parsed.images.size() * 256u);
    w.writeTag("GLTO");

    // 1. Images
    w.writeU32(static_cast<uint32_t>(parsed.images.size()));
    for (const auto& img : parsed.images) {
        w.writeU8(img.valid ? 1u : 0u);
        if (img.valid) {
            const auto bytes = img.payload();
            w.writeU32(static_cast<uint32_t>(bytes.size()));
            w.writeRaw(bytes.data(), bytes.size());
        }
    }

    // 2. Materials
    w.writeU32(static_cast<uint32_t>(parsed.materials.size()));
    for (const auto& m : parsed.materials) {
        w.writeStr(m.name);
        w.writeF64(m.h);
        w.writeF64(m.s);
        w.writeF64(m.l);
        w.writeF64(m.rough);
        w.writeF64(m.metal);
        w.writeF64(m.emm);
        w.writeF64(m.opac);
        w.writeF64(m.bump);
        w.writeF64(m.aoStrength);
        w.writeF64(m.alphaCutoff);
        w.writeF64(m.ior);
        w.writeU8(m.alphaMode);
        w.writeI32(m.normalImage);
        w.writeI32(m.aoImage);
        w.writeI32(m.image);
        w.writeI32(m.emissionImage);
        w.writeI32(m.metalRoughImage);
        w.writeI32(m.texcoord);
        w.writeU8(m.hasEmissionFactor ? 1u : 0u);
        if (m.hasEmissionFactor) {
            w.writeF64(m.emissionFactor[0]);
            w.writeF64(m.emissionFactor[1]);
            w.writeF64(m.emissionFactor[2]);
        }
        w.writeU8(m.hasTransform ? 1u : 0u);
        if (m.hasTransform) {
            uint8_t tf = 0;
            if (m.transform.hasOffset) tf |= 1u;
            if (m.transform.hasScale) tf |= 2u;
            if (m.transform.hasRotation) tf |= 4u;
            if (m.transform.hasTexCoord) tf |= 8u;
            w.writeU8(tf);
            w.writeF64(m.transform.offset[0]);
            w.writeF64(m.transform.offset[1]);
            w.writeF64(m.transform.scale[0]);
            w.writeF64(m.transform.scale[1]);
            w.writeF64(m.transform.rotation);
            w.writeI32(m.transform.texCoord);
        }
    }

    // 3. Meshes
    w.writeU32(static_cast<uint32_t>(parsed.meshes.size()));
    for (const auto& m : parsed.meshes) {
        const uint32_t vc = static_cast<uint32_t>(m.positions.size() / 3u);
        const uint32_t tc = static_cast<uint32_t>(m.indices.size() / 3u);
        w.writeU32(vc);
        w.writeU32(tc);
        w.writeU8(m.hasUV ? 1u : 0u);
        w.writeU8(m.hasSkin ? 1u : 0u);
        w.align4();
        w.writeRaw(m.positions.data(), static_cast<size_t>(vc) * 12u);
        w.writeRaw(m.indices.data(), static_cast<size_t>(tc) * 12u);
        if (m.hasUV) w.writeRaw(m.uv.data(), static_cast<size_t>(tc) * 24u);
        if (m.hasSkin) {
            w.writeRaw(m.skinJoints.data(), static_cast<size_t>(vc) * 8u);
            w.writeRaw(m.skinWeights.data(), static_cast<size_t>(vc) * 16u);
        }
        w.writeU32(static_cast<uint32_t>(m.ranges.size()));
        for (const auto& r : m.ranges) {
            w.writeU32(r.start);
            w.writeU32(r.count);
            w.writeI32(r.material);
        }
    }

    // 4. Objects
    w.writeU32(static_cast<uint32_t>(parsed.objects.size()));
    for (const auto& o : parsed.objects) {
        w.writeI32(o.parentIndex);
        w.writeI32(o.meshIndex);
        w.writeStr(o.name);
        for (int k = 0; k < 12; ++k) w.writeF64(o.matrix[static_cast<size_t>(k)]);
    }

    // 5. SkeletonData
    w.writeU8(parsed.hasSkeletonData ? 1u : 0u);
    if (parsed.hasSkeletonData) {
        const auto& sd = parsed.skeletonData;
        w.writeF64(sd.units);
        w.writeU32(static_cast<uint32_t>(sd.nodes.size()));
        for (const auto& n : sd.nodes) {
            w.writeI32(n.index);
            w.writeI32(n.parent);
            w.writeI32(n.skin);
            w.writeI32(n.mesh);
            w.writeStr(n.name);
            w.writeU32(static_cast<uint32_t>(n.children.size()));
            for (i32 c : n.children) w.writeI32(c);
            w.writeU8(n.hasMatrix ? 1u : 0u);
            if (n.hasMatrix) for (int k = 0; k < 16; ++k) w.writeF64(n.matrix[static_cast<size_t>(k)]);
            for (int k = 0; k < 3; ++k) w.writeF64(n.t[static_cast<size_t>(k)]);
            for (int k = 0; k < 4; ++k) w.writeF64(n.r[static_cast<size_t>(k)]);
            for (int k = 0; k < 3; ++k) w.writeF64(n.s[static_cast<size_t>(k)]);
        }
        w.writeU32(static_cast<uint32_t>(sd.skins.size()));
        for (const auto& sk : sd.skins) {
            w.writeI32(sk.index);
            w.writeI32(sk.skeleton);
            w.writeStr(sk.name);
            w.writeU32(static_cast<uint32_t>(sk.joints.size()));
            for (i32 j : sk.joints) w.writeI32(j);
            w.writeU32(static_cast<uint32_t>(sk.inverseBindMatrices.size()));
            for (const auto& m : sk.inverseBindMatrices) {
                for (int k = 0; k < 16; ++k) w.writeF64(m[static_cast<size_t>(k)]);
            }
        }
        w.writeU32(static_cast<uint32_t>(sd.animations.size()));
        for (const auto& anim : sd.animations) {
            w.writeI32(anim.index);
            w.writeStr(anim.name);
            w.writeF64(anim.duration);
            w.writeU32(static_cast<uint32_t>(anim.samplers.size()));
            for (const auto& sp : anim.samplers) {
                w.writeU8(sp.valid ? 1u : 0u);
                if (sp.valid) {
                    w.writeU32(sp.comps);
                    w.writeStr(sp.interpolation);
                    w.writeU32(static_cast<uint32_t>(sp.times.size()));
                    w.align8();
                    w.writeRaw(sp.times.data(), sp.times.size() * 8u);
                    w.writeU32(static_cast<uint32_t>(sp.values.size()));
                    w.align8();
                    w.writeRaw(sp.values.data(), sp.values.size() * 8u);
                }
            }
            w.writeU32(static_cast<uint32_t>(anim.channels.size()));
            for (const auto& ch : anim.channels) {
                w.writeI32(ch.node);
                w.writeI32(ch.sampler);
                w.writeStr(ch.path);
            }
        }
        w.writeU32(static_cast<uint32_t>(sd.skinnedMeshes.size()));
        for (const auto& sm : sd.skinnedMeshes) {
            w.writeI32(sm.nodeIndex);
            w.writeI32(sm.meshIndex);
            w.writeI32(sm.gltfMeshIndex);
            w.writeI32(sm.skinIndex);
            w.writeStr(sm.name);
        }
    }

    // 6. ImportReport
    auto writeStrVec = [&](const std::vector<std::string>& v) {
        w.writeU32(static_cast<uint32_t>(v.size()));
        for (const auto& s : v) w.writeStr(s);
    };
    const auto& r = parsed.report;
    writeStrVec(r.missingBuffers);
    writeStrVec(r.missingImages);
    writeStrVec(r.skippedImages);
    w.writeU32(static_cast<uint32_t>(r.skippedPrimitives.size()));
    for (const auto& sp : r.skippedPrimitives) {
        w.writeI32(sp.mesh);
        w.writeI32(sp.primitive);
        w.writeStr(sp.reason);
    }
    w.writeU32(static_cast<uint32_t>(r.skippedMeshes.size()));
    for (i32 mi : r.skippedMeshes) w.writeI32(mi);
    w.writeU32(static_cast<uint32_t>(r.skippedNodes.size()));
    for (const auto& sn : r.skippedNodes) {
        w.writeI32(sn.node);
        w.writeStr(sn.reason);
    }
    writeStrVec(r.unsupportedExtensions);
    writeStrVec(r.ignoredFeatures);

    return storeBytesResult(std::move(w.buf));
}

} // namespace frame::wasm_abi

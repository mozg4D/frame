#include "frame_wasm_abi.hpp"
#include "core/frame_value.hpp"
#include "core/expansion_budget.hpp"
#include "io/three_mf_writer.hpp"
#include "scene/material.hpp"
#include <unordered_map>
#include "editor/author_contract.hpp"
#include "io/file_policy.hpp"
#include "io/hash_plan.hpp"
#include "scene/scene_data.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#define FRAME_WASM_EXPORT extern "C" EMSCRIPTEN_KEEPALIVE
#else
#define FRAME_WASM_EXPORT extern "C"
#endif

namespace {

using frame::wasm_abi::readableRange;
using frame::wasm_abi::setLastError;
using frame::wasm_abi::storeBytesResult;

struct U7Reader {
    const uint8_t* p   = nullptr;
    size_t         len = 0u;
    size_t         pos = 0u;

    bool can(size_t n) const noexcept { return n <= (len - pos); }
    bool canCount(size_t count, size_t stride) const noexcept {
        return stride == 0u || count <= (len - pos) / stride;
    }
    bool tag(const char t[4]) noexcept {
        if (!can(4u) || std::memcmp(p + pos, t, 4u) != 0) return false;
        pos += 4u;
        return true;
    }
    bool u8v(uint8_t& out) noexcept {
        if (!can(1u)) return false;
        out = p[pos++];
        return true;
    }
    bool u16v(uint16_t& out) noexcept {
        if (!can(2u)) return false;
        std::memcpy(&out, p + pos, 2u);
        pos += 2u;
        return true;
    }
    bool u32v(uint32_t& out) noexcept {
        if (!can(4u)) return false;
        std::memcpy(&out, p + pos, 4u);
        pos += 4u;
        return true;
    }
    bool i64v(int64_t& out) noexcept {
        if (!can(8u)) return false;
        std::memcpy(&out, p + pos, 8u);
        pos += 8u;
        return true;
    }
    bool u64v(uint64_t& out) noexcept {
        if (!can(8u)) return false;
        std::memcpy(&out, p + pos, 8u);
        pos += 8u;
        return true;
    }
    bool f64v(double& out) noexcept {
        if (!can(8u)) return false;
        std::memcpy(&out, p + pos, 8u);
        pos += 8u;
        return true;
    }
    bool bytes(void* dst, size_t n) noexcept {
        if (!can(n)) return false;
        if (n) std::memcpy(dst, p + pos, n);
        pos += n;
        return true;
    }
    bool guid(frame::Guid128& out) noexcept {
        uint8_t b[16]{};
        if (!bytes(b, 16u)) return false;
        out = frame::Guid128::fromWireBytes(b);
        return true;
    }
    bool str(std::string& out) {
        std::string_view text;
        if (!str(text)) return false;
        out.assign(text);
        return true;
    }
    bool str(std::string_view& out) noexcept {
        uint32_t n = 0u;
        if (!u32v(n) || !can(n)) return false;
        out = {reinterpret_cast<const char*>(p + pos), n};
        pos += n;
        return true;
    }
    bool mat12(frame::Mat4d& out) noexcept {
        double v[12]{};
        if (!bytes(v, sizeof(v))) return false;
        out = frame::Mat4d::identity();
        out.m[0]  = v[0]; out.m[1]  = v[1]; out.m[2]  = v[2];
        out.m[4]  = v[3]; out.m[5]  = v[4]; out.m[6]  = v[5];
        out.m[8]  = v[6]; out.m[9]  = v[7]; out.m[10] = v[8];
        out.m[12] = v[9]; out.m[13] = v[10]; out.m[14] = v[11];
        return true;
    }
};

struct U7Writer {
    std::vector<uint8_t> buf;

    void raw(const void* src, size_t n) {
        if (!n) return;
        const size_t at = buf.size();
        buf.resize(at + n);
        std::memcpy(buf.data() + at, src, n);
    }
    void tag(const char t[4]) { raw(t, 4u); }
    void u8v(uint8_t v) { buf.push_back(v); }
    void u32v(uint32_t v) { raw(&v, 4u); }
    void u64v(uint64_t v) { raw(&v, 8u); }
    void guid(const frame::Guid128& g) {
        uint8_t b[16]{};
        g.toWireBytes(b);
        raw(b, 16u);
    }
    void str(std::string_view s) {
        u32v(static_cast<uint32_t>(s.size()));
        raw(s.data(), s.size());
    }
};

bool readAuthorEnvelopeCompact(U7Reader& r, frame::AuthorEnvelope& out) {
    out = {};
    uint32_t recCount = 0u;
    if (!r.u32v(recCount) || !r.canCount(recCount, 8u)) return false;
    for (uint32_t i = 0u; i < recCount; ++i) {
        frame::AuthorRecord rec{};
        rec.ordinal = i;
        uint32_t refCount = 0u;
        if (!r.str(rec.id) || !r.u32v(refCount) || !r.canCount(refCount, 5u)) return false;
        if (refCount > 0u) {
            frame::hash::FrameValue refsArr{};
            refsArr.kind = frame::hash::FrameValue::Kind::Array;
            refsArr.arrayVal.reserve(refCount);
            for (uint32_t j = 0u; j < refCount; ++j) {
                uint8_t fl = 0u;
                std::string owner, recId;
                if (!r.u8v(fl) || !r.str(owner)) return false;
                if (fl & 2u) {
                    if (!r.str(recId)) return false;
                }
                frame::hash::FrameValue obj{};
                obj.kind = frame::hash::FrameValue::Kind::Object;
                if ((fl & 1u) != 0u) {
                    frame::hash::FrameValue b{};
                    b.kind = frame::hash::FrameValue::Kind::Bool;
                    b.boolVal = true;
                    obj.objectVal.emplace_back("unresolved", std::move(b));
                }
                if (!owner.empty()) {
                    frame::hash::FrameValue s{};
                    s.kind = frame::hash::FrameValue::Kind::String;
                    s.strVal = std::move(owner);
                    obj.objectVal.emplace_back("owner", std::move(s));
                }
                if ((fl & 2u) != 0u) {
                    frame::hash::FrameValue k{};
                    k.kind = frame::hash::FrameValue::Kind::String;
                    k.strVal = "record";
                    obj.objectVal.emplace_back("kind", std::move(k));
                    frame::hash::FrameValue s{};
                    s.kind = frame::hash::FrameValue::Kind::String;
                    s.strVal = std::move(recId);
                    obj.objectVal.emplace_back("id", std::move(s));
                }
                refsArr.arrayVal.push_back(std::move(obj));
            }
            if (!frame::hash::encodeFrameValue(refsArr, rec.rawRefsValue)) return false;
        }
        std::string key = rec.id;
        out.records.emplace(std::move(key), std::move(rec));
    }
    return true;
}

} // namespace

// =============================================================================
FRAME_WASM_EXPORT uint32_t frame_wasm_hash_mesh_v1(uint64_t positions, uint64_t indices,
        int64_t uv, int64_t maximum, uint64_t requiredTriangles) {
    if (const char* reason = frame::hash::plan::meshLayoutError(positions, indices, uv, maximum, requiredTriangles)) {
        setLastError(reason);
        return 0;
    }
    return 1;
}

// 1. frame_wasm_hash_validate_plan_v2 ("HVP3" -> "HVPR")
// =============================================================================
FRAME_WASM_EXPORT uint32_t frame_wasm_hash_validate_plan_v2(const uint8_t* ptr, uint32_t bytes) {
    using namespace frame::hash::plan;
    if (!ptr || bytes < 60u || !readableRange(ptr, bytes, 1u, 1u)) {
        setLastError("Malformed HVP3 packet");
        return 0u;
    }
    U7Reader r{ptr, bytes, 0u};
    GlobalMeta gm{};
    uint32_t gFlags = 0u, objCount = 0u, plugCount = 0u, matCount = 0u, assetCount = 0u, tagCount = 0u;
    uint8_t uLen = 0u, u0 = 0u, u1 = 0u, pad0 = 0u;
    if (!r.tag("HVP3") || !r.u32v(gFlags) || !r.u32v(gm.schemaVersion) ||
        !r.i64v(gm.globalParamsVersion) || !r.f64v(gm.frame) || !r.f64v(gm.total) ||
        !r.u8v(uLen) || !r.u8v(u0) || !r.u8v(u1) || !r.u8v(pad0) ||
        !r.u32v(objCount) || !r.u32v(plugCount) ||
        !r.u32v(matCount) || !r.u32v(assetCount) || !r.u32v(tagCount)) {
        setLastError("Malformed HVP3 header");
        return 0u;
    }
    gm.hasSchemaVersion        = (gFlags & (1u << 0)) != 0u;
    gm.hasGlobalParams         = (gFlags & (1u << 1)) != 0u;
    gm.globalParamsUnsupported = (gFlags & (1u << 2)) != 0u;
    gm.materialsListValid      = (gFlags & (1u << 3)) != 0u;
    gm.docStringOrAbsent       = (gFlags & (1u << 4)) != 0u;
    gm.hasUnits                = (gFlags & (1u << 5)) != 0u;
    gm.unitsUnsupported        = (gFlags & (1u << 6)) != 0u;
    gm.unitLen = uLen;
    gm.unit0   = u0;
    gm.unit1   = u1;

    if (!r.canCount(objCount, 48u)) { setLastError("Truncated HVP3 objects"); return 0u; }
    std::vector<ObjectMetaRow> objs(objCount);
    for (uint32_t i = 0u; i < objCount; ++i) {
        auto& o = objs[i];
        uint16_t pad16 = 0u;
        if (!r.guid(o.id) || !r.guid(o.parent) ||
            !r.u8v(o.rawType) || !r.u8v(o.flags) || !r.u16v(o.bits) ||
            !r.u8v(o.badLengths) || !r.u8v(o.lightCount) || !r.u16v(pad16) ||
            !r.u32v(o.pluginRecStart) || !r.u32v(o.pluginRecCount)) {
            setLastError("Truncated HVP3 object row");
            return 0u;
        }
        if ((o.bits & kObjHasMatrix) != 0u && !r.mat12(o.matrixMm)) { setLastError("Truncated HVP3 matrix"); return 0u; }
        if ((o.bits & kObjHasPivot) != 0u && !r.mat12(o.pivotMm)) { setLastError("Truncated HVP3 pivot"); return 0u; }
        if ((o.bits & kObjHasProjection) != 0u && !r.mat12(o.projectionMm)) { setLastError("Truncated HVP3 projection"); return 0u; }
        if ((o.bits & kObjHasLight) != 0u) {
            if (!r.f64v(o.light[0]) || !r.f64v(o.light[1]) || !r.f64v(o.light[2])) {
                setLastError("Truncated HVP3 light");
                return 0u;
            }
        }
    }

    if (!r.canCount(plugCount, 18u)) { setLastError("Truncated HVP3 plugin records"); return 0u; }
    std::vector<PluginRecordDecl> precs(plugCount);
    for (uint32_t i = 0u; i < plugCount; ++i) {
        uint8_t fin = 0u;
        if (!r.guid(precs[i].key) || !r.u8v(precs[i].type) || !r.u8v(fin)) {
            setLastError("Truncated HVP3 plugin record row");
            return 0u;
        }
        precs[i].valuesFinite = fin != 0u;
    }

    const auto invalid = [] { setLastError("Malformed HVP3 appearance"); return 0u; };
    if (!r.canCount(matCount, 25)) return invalid();
    std::vector<MaterialMeta> mats(matCount);
    // Keep spans stable while reserving only what can fit after the row headers.
    std::vector<frame::Guid128> mapIds;
    mapIds.reserve(std::min<size_t>(size_t(matCount) * frame::kMapSlotCount, (r.len - r.pos - size_t(matCount) * 25) / 16));
    for (uint32_t i = 0; i < matCount; ++i) {
        auto& m = mats[i];
        uint8_t present = 0;
        uint32_t count = 0;
        if (!r.guid(m.id) || !r.str(m.name) || !r.u8v(present) || !r.u32v(count) ||
            present > 1 || (!present && count) || count > frame::kMapSlotCount || count > mapIds.capacity() - mapIds.size()) return invalid();
        m.hasMaps = present != 0;
        const auto start = mapIds.size();
        for (uint32_t j = 0; j < count; ++j) if (!r.guid(mapIds.emplace_back())) return invalid();
        m.maps = std::span(mapIds).subspan(start);
    }
    if (!r.canCount(assetCount, 17)) return invalid();
    std::vector<AssetMeta> assets(assetCount);
    for (auto& a : assets) {
        uint8_t fields = 0;
        if (!r.guid(a.id) || !r.u8v(fields) || fields > 3) return invalid();
        if ((fields & 1) && !r.str(a.path.emplace())) return invalid();
        if ((fields & 2) && !r.u64v(a.imageBytes.emplace())) return invalid();
    }
    if (!r.canCount(tagCount, 21)) return invalid();
    std::vector<TagMeta> tags(tagCount);
    for (auto& t : tags) {
        uint8_t fields = 0;
        if (!r.guid(t.id) || !r.u32v(t.owner) || !r.u8v(fields) || fields > 7) return invalid();
        if ((fields & 1) && (!r.u32v(t.references.emplace()) || !r.guid(t.material))) return invalid();
        if ((fields & 2) && (!r.u64v(t.maskBytes.emplace()) || !r.u8v(t.maskTail))) return invalid();
        if ((fields & 4) && !r.u8v(t.uvType.emplace())) return invalid();
    }
    if (r.pos != r.len) { setLastError("Trailing HVP3 bytes"); return 0u; }

    ValidationResult res{};
    std::string err;
    const Status st = validateHashDocumentPlan(gm, objs, precs, mats, assets, tags, res, &err);

    U7Writer w;
    w.tag("HVPR");
    w.u32v(static_cast<uint32_t>(st));
    w.u32v(res.failedObjectIndex);
    w.str(err);
    w.u32v(static_cast<uint32_t>(res.resolvedTypes.size()));
    if (!res.resolvedTypes.empty()) w.raw(res.resolvedTypes.data(), res.resolvedTypes.size());
    w.u32v(static_cast<uint32_t>(res.ignoredFeatures.size()));
    for (const auto& f : res.ignoredFeatures) {
        w.guid(f.owner);
        w.u8v(static_cast<uint8_t>(f.kind));
        w.u8v(f.code);
        w.u32v(f.extra);
    }
    w.u32v(static_cast<uint32_t>(res.tagRoles.size()));
    w.raw(res.tagRoles.data(), res.tagRoles.size());
    w.u32v(static_cast<uint32_t>(res.requiredTriangles.size()));
    w.raw(res.requiredTriangles.data(), res.requiredTriangles.size() * sizeof(uint64_t));
    return storeBytesResult(std::move(w.buf));
}

// =============================================================================
// 2. frame_wasm_hash_index_diff_v1 (op=0 "HID0"->"HIDV", op=1 "HID1"->"HIDR")
// =============================================================================
FRAME_WASM_EXPORT uint32_t frame_wasm_hash_index_diff_v1(uint32_t op, const uint8_t* ptr, uint32_t bytes) {
    using namespace frame::hash::plan;
    if (!ptr || bytes < 8u || !readableRange(ptr, bytes, 1u, 1u)) {
        setLastError("Malformed HID packet");
        return 0u;
    }
    U7Reader r{ptr, bytes, 0u};

    auto readSigRows = [&](uint32_t count, std::vector<RecordSignatureRow>& out) -> bool {
        if (!r.canCount(count, 20u)) return false;
        out.resize(count);
        for (uint32_t i = 0u; i < count; ++i) {
            if (!r.guid(out[i].id) || !r.str(out[i].signature)) return false;
        }
        return true;
    };

    if (op == 0u) {
        uint32_t count = 0u;
        if (!r.tag("HID0") || !r.u32v(count)) { setLastError("Malformed HID0 header"); return 0u; }
        std::vector<RecordSignatureRow> recs;
        if (!readSigRows(count, recs) || r.pos != r.len) { setLastError("Malformed HID0 payload"); return 0u; }
        const std::string ver = computeIndexVersion(recs);
        U7Writer w;
        w.tag("HIDV");
        w.str(ver);
        return storeBytesResult(std::move(w.buf));
    }

    if (op == 1u) {
        uint32_t bRecC = 0u, bOwnC = 0u, aRecC = 0u, aOwnC = 0u;
        if (!r.tag("HID1") || !r.u32v(bRecC) || !r.u32v(bOwnC) || !r.u32v(aRecC) || !r.u32v(aOwnC)) {
            setLastError("Malformed HID1 header");
            return 0u;
        }
        std::vector<RecordSignatureRow> bRecs, aRecs;
        if (!readSigRows(bRecC, bRecs)) { setLastError("Truncated HID1 before records"); return 0u; }
        if (!r.canCount(bOwnC, 16u)) { setLastError("Truncated HID1 before owners"); return 0u; }
        std::vector<frame::Guid128> bOwns(bOwnC);
        for (uint32_t i = 0u; i < bOwnC; ++i) if (!r.guid(bOwns[i])) { setLastError("Truncated HID1 before owner"); return 0u; }
        if (!readSigRows(aRecC, aRecs)) { setLastError("Truncated HID1 after records"); return 0u; }
        if (!r.canCount(aOwnC, 16u)) { setLastError("Truncated HID1 after owners"); return 0u; }
        std::vector<frame::Guid128> aOwns(aOwnC);
        for (uint32_t i = 0u; i < aOwnC; ++i) if (!r.guid(aOwns[i])) { setLastError("Truncated HID1 after owner"); return 0u; }
        if (r.pos != r.len) { setLastError("Trailing HID1 bytes"); return 0u; }

        std::vector<IndexDiffRow> diff;
        diffFileIndexes(bRecs, bOwns, aRecs, aOwns, diff);
        U7Writer w;
        w.tag("HIDR");
        w.u32v(static_cast<uint32_t>(diff.size()));
        for (const auto& row : diff) {
            w.guid(row.id);
            w.u8v(static_cast<uint8_t>(row.action));
            w.u8v(row.globalFieldIdx);
            w.u32v(row.fieldMask);
        }
        return storeBytesResult(std::move(w.buf));
    }

    setLastError("Invalid HID op");
    return 0u;
}

// =============================================================================
// 3. frame_wasm_export_subset_plan_v1 ("ESP1" -> "ESPR")
// =============================================================================
FRAME_WASM_EXPORT uint32_t frame_wasm_export_subset_plan_v1(const uint8_t* ptr, uint32_t bytes) {
    using namespace frame::hash::plan;
    if (!ptr || bytes < 24u || !readableRange(ptr, bytes, 1u, 1u)) {
        setLastError("Malformed ESP1 packet");
        return 0u;
    }
    U7Reader r{ptr, bytes, 0u};
    uint32_t nodeCount = 0u, extraRefCount = 0u, reqCount = 0u, hasRootAuthor = 0u, objAuthorCount = 0u;
    if (!r.tag("ESP1") || !r.u32v(nodeCount) || !r.u32v(extraRefCount) ||
        !r.u32v(reqCount) || !r.u32v(hasRootAuthor) || !r.u32v(objAuthorCount)) {
        setLastError("Malformed ESP1 header");
        return 0u;
    }
    if (!r.canCount(nodeCount, 44u)) { setLastError("Truncated ESP1 nodes"); return 0u; }
    std::vector<ExportNodeRow> nodes(nodeCount);
    for (uint32_t i = 0u; i < nodeCount; ++i) {
        auto& nd = nodes[i];
        if (!r.guid(nd.id) || !r.u32v(nd.parent) || !r.u32v(nd.instanceSource) ||
            !r.u32v(nd.targetRef) || !r.u32v(nd.clonerTarget) || !r.u32v(nd.flags) ||
            !r.u32v(nd.extraRefOffset) || !r.u32v(nd.extraRefCount)) {
            setLastError("Truncated ESP1 node row");
            return 0u;
        }
    }
    const uint64_t totalU32Count = static_cast<uint64_t>(extraRefCount) + reqCount;
    if (totalU32Count > (r.len - r.pos) / 4u) {
        setLastError("Truncated ESP1 ref/req arrays");
        return 0u;
    }
    std::vector<uint32_t> extraRefs(extraRefCount), reqSlots(reqCount);
    for (uint32_t i = 0u; i < extraRefCount; ++i) if (!r.u32v(extraRefs[i])) { setLastError("Truncated ESP1 extraRef"); return 0u; }
    for (uint32_t i = 0u; i < reqCount; ++i)      if (!r.u32v(reqSlots[i]))  { setLastError("Truncated ESP1 reqSlot"); return 0u; }

    frame::AuthorEnvelope rootEnv{};
    if (hasRootAuthor) {
        if (!readAuthorEnvelopeCompact(r, rootEnv)) { setLastError("Truncated ESP1 root author"); return 0u; }
        uint32_t retCount = 0u;
        if (!r.u32v(retCount) || !r.canCount(retCount, 4u)) { setLastError("Truncated ESP1 root retired"); return 0u; }
        for (uint32_t i = 0u; i < retCount; ++i) {
            std::string rid;
            if (!r.str(rid)) { setLastError("Truncated ESP1 root retired id"); return 0u; }
            rootEnv.retired.insert(std::move(rid));
        }
    }
    if (!r.canCount(objAuthorCount, 8u)) {
        setLastError("Truncated ESP1 object authors");
        return 0u;
    }
    std::vector<frame::AuthorEnvelope> objEnvStorage(objAuthorCount);
    std::vector<const frame::AuthorEnvelope*> objEnvPtrs(nodeCount, nullptr);
    for (uint32_t i = 0u; i < objAuthorCount; ++i) {
        uint32_t slot = 0u;
        if (!r.u32v(slot) || slot >= nodeCount || !readAuthorEnvelopeCompact(r, objEnvStorage[i])) {
            setLastError("Truncated ESP1 object author");
            return 0u;
        }
        objEnvPtrs[slot] = &objEnvStorage[i];
    }
    if (r.pos != r.len) { setLastError("Trailing ESP1 bytes"); return 0u; }

    ExportSubsetResult res{};
    std::string err;
    const Status st = planExportSubset(
        nodes, extraRefs, reqSlots, hasRootAuthor ? &rootEnv : nullptr, objEnvPtrs, res, &err);

    U7Writer w;
    w.tag("ESPR");
    w.u32v(static_cast<uint32_t>(st));
    w.str(err);
    w.u32v(static_cast<uint32_t>(res.keptSlots.size()));
    w.u32v(static_cast<uint32_t>(res.visitOrder.size()));
    w.u32v(static_cast<uint32_t>(res.promotedRoots.size()));
    w.u32v(static_cast<uint32_t>(res.inheritMatFor.size()));
    w.u32v(static_cast<uint32_t>(res.keptRootAuthorRecordIds.size()));
    w.u32v(static_cast<uint32_t>(res.keptRootRetiredIds.size()));
    for (uint32_t v : res.keptSlots)     w.u32v(v);
    for (uint32_t v : res.visitOrder)    w.u32v(v);
    for (uint32_t v : res.promotedRoots) w.u32v(v);
    for (uint32_t v : res.inheritMatFor) w.u32v(v);
    for (const auto& s : res.keptRootAuthorRecordIds) w.str(s);
    for (const auto& s : res.keptRootRetiredIds)      w.str(s);
    return storeBytesResult(std::move(w.buf));
}

// =============================================================================
// 4. frame_wasm_share_link_v1 (op=0 encode "SHRE"->"SHRO", op=1 decode "SHRD"->"SHRO")
// =============================================================================
FRAME_WASM_EXPORT uint32_t frame_wasm_share_link_v1(uint32_t op, const uint8_t* ptr, uint32_t bytes) {
    using namespace frame::hash::plan;
    if (!ptr || bytes < 8u || !readableRange(ptr, bytes, 1u, 1u)) {
        setLastError("Malformed SHR packet");
        return 0u;
    }
    U7Reader r{ptr, bytes, 0u};

    if (op == 0u) {
        std::string baseUrl;
        uint32_t rawLen = 0u;
        if (!r.tag("SHRE") || !r.str(baseUrl) || !r.u32v(rawLen) || !r.can(rawLen) || r.pos + rawLen != r.len) {
            setLastError("Malformed SHRE payload");
            return 0u;
        }
        std::string url, err;
        const Status st = encodeShareUrl({r.p + r.pos, rawLen}, baseUrl, url, &err);
        U7Writer w;
        w.tag("SHRO");
        w.u32v(static_cast<uint32_t>(st));
        w.str(err);
        w.str(url);
        return storeBytesResult(std::move(w.buf));
    }

    if (op == 1u) {
        uint8_t legacyFlag = 0u;
        std::string token;
        if (!r.tag("SHRD") || !r.u8v(legacyFlag) || !r.str(token) || r.pos != r.len) {
            setLastError("Malformed SHRD payload");
            return 0u;
        }
        std::vector<uint8_t> raw;
        std::string err;
        const Status st = decodeShareUrl(token, legacyFlag, raw, &err);
        U7Writer w;
        w.tag("SHRO");
        w.u32v(static_cast<uint32_t>(st));
        w.str(err);
        w.u32v(static_cast<uint32_t>(raw.size()));
        if (!raw.empty()) w.raw(raw.data(), raw.size());
        return storeBytesResult(std::move(w.buf));
    }

    setLastError("Invalid SHR op");
    return 0u;
}

// =============================================================================
// 5. frame_wasm_file_policy_v1 ("FPL1" -> "FPLR")
// op=0 normalizeRelativePath, op=1 isSupportedModelExtension, op=2 computeDependencyDigest,
// op=3 validateFileGraphCycles, op=4 validateExportRequest, op=5 validateExportReadRange,
// op=6 validateFileRequest, op=7 evaluateProjectSync, op=8 modelExtensions
// =============================================================================
FRAME_WASM_EXPORT uint32_t frame_wasm_file_policy_v1(uint32_t op, const uint8_t* ptr, uint32_t bytes) {
    using namespace frame::io::policy;
    if (!ptr || bytes < 4u || !readableRange(ptr, bytes, 1u, 1u)) {
        setLastError("Malformed FPL1 packet");
        return 0u;
    }
    U7Reader r{ptr, bytes, 0u};
    if (!r.tag("FPL1")) { setLastError("Malformed FPL1 tag"); return 0u; }

    U7Writer w;
    w.tag("FPLR");
    std::string err;

    if (op == 0u) {
        uint8_t allowUp = 0u;
        std::string rel;
        if (!r.u8v(allowUp) || !r.str(rel) || r.pos != r.len) { setLastError("Malformed FPL1 op=0"); return 0u; }
        std::string norm;
        const FileError st = normalizeContainedRelativePath(rel, allowUp != 0u, norm, &err);
        w.u32v(static_cast<uint32_t>(st));
        w.str(err);
        w.str(norm);
        return storeBytesResult(std::move(w.buf));
    }
    if (op == 1u) {
        std::string name;
        if (!r.str(name) || r.pos != r.len) { setLastError("Malformed FPL1 op=1"); return 0u; }
        const auto parser = modelParser(name);
        const bool ok = !parser.empty();
        w.u32v(ok ? 0u : static_cast<uint32_t>(FileError::UnsupportedExtension));
        w.str(ok ? "" : "Unsupported model file extension");
        w.str(parser);
        return storeBytesResult(std::move(w.buf));
    }
    if (op == 2u) {
        uint32_t count = 0u;
        if (!r.u32v(count) || !r.canCount(count, 8u)) { setLastError("Malformed FPL1 op=2"); return 0u; }
        std::vector<std::pair<std::string, std::string>> storage(count);
        std::vector<std::pair<std::string_view, std::string_view>> views;
        views.reserve(count);
        for (uint32_t i = 0u; i < count; ++i) {
            if (!r.str(storage[i].first) || !r.str(storage[i].second)) { setLastError("Truncated FPL1 op=2"); return 0u; }
            views.emplace_back(storage[i].first, storage[i].second);
        }
        if (r.pos != r.len) { setLastError("Trailing FPL1 op=2"); return 0u; }
        const std::string digest = computeDependencyDigest(views);
        w.u32v(0u);
        w.str("");
        w.str(digest);
        return storeBytesResult(std::move(w.buf));
    }
    if (op == 3u) {
        uint32_t nodeCount = 0u, edgeCount = 0u;
        if (!r.u32v(nodeCount) || !r.u32v(edgeCount) || !r.canCount(edgeCount, 8u)) {
            setLastError("Malformed FPL1 op=3");
            return 0u;
        }
        std::vector<std::pair<uint32_t, uint32_t>> edges(edgeCount);
        for (uint32_t i = 0u; i < edgeCount; ++i) {
            if (!r.u32v(edges[i].first) || !r.u32v(edges[i].second)) { setLastError("Truncated FPL1 op=3"); return 0u; }
        }
        if (r.pos != r.len) { setLastError("Trailing FPL1 op=3"); return 0u; }
        const FileError st = validateFileGraphCycles(nodeCount, edges, &err);
        w.u32v(static_cast<uint32_t>(st));
        w.str(err);
        return storeBytesResult(std::move(w.buf));
    }
    if (op == 4u) {
        std::string fmt, fname;
        uint32_t fl = 0u, matWarns = 0u;
        if (!r.str(fmt) || !r.str(fname) || !r.u32v(fl) || !r.u32v(matWarns) || r.pos != r.len) {
            setLastError("Malformed FPL1 op=4");
            return 0u;
        }
        const FileError st = validateExportRequest(
            fmt, fname, (fl & 1u) != 0u, (fl & 2u) != 0u, matWarns, (fl & 4u) != 0u, &err);
        w.u32v(static_cast<uint32_t>(st));
        w.str(err);
        return storeBytesResult(std::move(w.buf));
    }
    if (op == 5u) {
        uint64_t total = 0u;
        int64_t off = 0, len = 0;
        if (!r.u64v(total) || !r.i64v(off) || !r.i64v(len) || r.pos != r.len) {
            setLastError("Malformed FPL1 op=5");
            return 0u;
        }
        uint64_t end = 0u;
        const FileError st = validateExportReadRange(total, off, len, end, &err);
        w.u32v(static_cast<uint32_t>(st));
        w.str(err);
        w.u64v(end);
        return storeBytesResult(std::move(w.buf));
    }
    if (op == 6u) {
        std::string action;
        if (!r.str(action) || r.pos != r.len) { setLastError("Malformed FPL1 op=6"); return 0u; }
        const FileError st = validateFileRequest(action, &err);
        w.u32v(static_cast<uint32_t>(st));
        w.str(err);
        return storeBytesResult(std::move(w.buf));
    }
    if (op == 7u) {
        uint32_t fl = 0u;
        std::string_view openVer, diskVer, reqBase, reqDisk;
        if (!r.u32v(fl) || !r.str(openVer) || !r.str(diskVer) || !r.str(reqBase) || !r.str(reqDisk) || r.pos != r.len) {
            setLastError("Malformed FPL1 op=7");
            return 0u;
        }
        const SyncDecision d = evaluateProjectSync(
            (fl & 1u) != 0u, (fl & 2u) != 0u, (fl & 4u) != 0u, (fl & 8u) != 0u,
            openVer, diskVer, reqBase, reqDisk, &err);
        w.u32v(static_cast<uint32_t>(d.error));
        w.str(err);
        w.u8v(d.nextState);
        w.u8v((d.shouldReload ? 1u : 0u) | (d.isConflict ? 2u : 0u) | (d.diskChanged ? 4u : 0u));
        return storeBytesResult(std::move(w.buf));
    }

    if (op == 8u && r.pos == r.len) {
        w.u32v(0);
        w.str("");
        w.u32v(static_cast<uint32_t>(std::size(modelExtensions)));
        for (auto ext : modelExtensions) w.str(ext);
        return storeBytesResult(std::move(w.buf));
    }
    setLastError("Invalid FPL1 op");
    return 0u;
}

// =============================================================================
// 6. frame_wasm_player_assets_v1 ("PLAS" -> "PLAR")
// =============================================================================
FRAME_WASM_EXPORT uint32_t frame_wasm_player_assets_v1(const uint8_t* ptr, uint32_t bytes) {
    using namespace frame::io::policy;
    if (!ptr || bytes < 8u || !readableRange(ptr, bytes, 1u, 1u)) {
        setLastError("Malformed PLAS packet");
        return 0u;
    }
    U7Reader r{ptr, bytes, 0u};
    uint32_t recCount = 0u;
    if (!r.tag("PLAS") || !r.u32v(recCount) || !r.canCount(recCount, 16u)) {
        setLastError("Malformed PLAS header");
        return 0u;
    }
    std::vector<std::string> names(recCount);
    std::vector<double> versions(recCount);
    std::vector<frame::hash::FrameValue> vals(recCount);
    std::vector<bool> hasVal(recCount, false);
    for (uint32_t i = 0u; i < recCount; ++i) {
        uint32_t fvLen = 0u;
        if (!r.str(names[i]) || !r.f64v(versions[i]) || !r.u32v(fvLen) || !r.can(fvLen)) {
            setLastError("Truncated PLAS record");
            return 0u;
        }
        if (fvLen > 0u) {
            if (frame::hash::decodeFrameValue({r.p + r.pos, fvLen}, vals[i])) {
                hasVal[i] = true;
            }
            r.pos += fvLen;
        }
    }
    if (r.pos != r.len) { setLastError("Trailing PLAS bytes"); return 0u; }

    std::vector<PlayerAssetsRecordRef> refs(recCount);
    for (uint32_t i = 0u; i < recCount; ++i) {
        refs[i] = {names[i], versions[i], hasVal[i] ? &vals[i] : nullptr};
    }

    PlayerAssetsSpec spec{};
    std::string err;
    const FileError st = parsePlayerAssetsRecords(refs, spec, &err);

    U7Writer w;
    w.tag("PLAR");
    w.u32v(static_cast<uint32_t>(st));
    w.str(err);
    w.u8v((spec.needCar ? 1u : 0u) | (spec.needHuman ? 2u : 0u));
    w.u32v(static_cast<uint32_t>(spec.resources.size()));
    for (const auto& s : spec.resources) w.str(s);
    w.u32v(static_cast<uint32_t>(spec.plugins.size()));
    for (const auto& s : spec.plugins) w.str(s);
    w.u32v(static_cast<uint32_t>(spec.stock.size()));
    for (const auto& s : spec.stock) w.str(s);
    return storeBytesResult(std::move(w.buf));
}

// Shared streaming 3MF writer. Metadata is consumed once. Subsequent calls
// supply typed vertex or triangle slices and drain the generated archive bytes.
FRAME_WASM_EXPORT uint32_t frame_wasm_write_3mf_v1(uint32_t op, uint32_t handle, const uint8_t* data,
                                                  uint32_t bytes, const uint32_t* faceMaterials) {
    using namespace frame;
    struct Export {
        io::ThreeMfWriter writer;
        std::vector<u8> output;
    };
    static std::unordered_map<u32, Export> exports;
    static u32 serial = 0;
    setLastError("");
    if (op == 4) return exports.erase(handle) ? 1u : 0u;
    auto fail = [](const char* error) { setLastError(error); return 0u; };
    if (!readableRange(data, bytes, 1u, op == 0 ? 1u : 4u)) return fail("Invalid 3MF export buffer");
    if (op == 0) {
        U7Reader r{data, bytes};
        u32 colors = 0, owners = 0, count = 0;
        ExpansionBudget memory{ExpansionBudget::remainingBytes()};
        if (handle || !r.tag("3MF1") || !r.u32v(colors) || !r.u32v(owners) || !r.u32v(count) ||
            !colors || !owners || !count || u64(colors) * 36 + u64(owners) * 8 + u64(count) * 113 > bytes - r.pos ||
            !memory.take(u64(colors) * sizeof(io::ThreeMfMaterial) + u64(owners) * sizeof(io::ThreeMfNode) +
                         u64(count) * sizeof(io::ThreeMfPart))) return fail("Invalid 3MF export counts");
        std::vector<io::ThreeMfMaterial> palette(colors);
        for (auto& color : palette) {
            MaterialRecord m;
            if (!r.str(color.name) || !r.f64v(m.h) || !r.f64v(m.s) || !r.f64v(m.l) || !r.f64v(m.opac) ||
                !std::isfinite(m.h) || !std::isfinite(m.s) || !std::isfinite(m.l) || !std::isfinite(m.opac))
                return fail("Invalid 3MF material");
            color.rgba8 = m.previewRgba8();
        }
        std::vector<io::ThreeMfNode> nodes(owners);
        for (auto& node : nodes) {
            if (!r.str(node.name) || !r.u32v(node.parent)) return fail("Invalid 3MF node");
        }
        std::vector<io::ThreeMfPart> parts(count);
        for (auto& part : parts) {
            u8 surface = 0;
            if (!r.u32v(part.owner) || !r.u32v(part.vertices) || !r.u32v(part.triangles) || !r.u32v(part.material) ||
                !r.u8v(surface) || !r.mat12(part.world)) return fail("Invalid 3MF part");
            part.surface = surface != 0;
        }
        Export state;
        if (r.pos != bytes || !state.writer.begin(palette, nodes, std::move(parts), 1.0, state.output))
            return fail("Invalid 3MF geometry or cyclic hierarchy");
        do { ++serial; } while (!serial || exports.contains(serial));
        exports.emplace(serial, std::move(state));
        return serial;
    }
    const auto it = exports.find(handle);
    if (it == exports.end()) return fail("Invalid 3MF export handle");
    auto& [writer, out] = it->second;
    bool ok = false;
    if (op == 1 && bytes % sizeof(Vec3f) == 0) {
        ok = writer.vertices({reinterpret_cast<const Vec3f*>(data), bytes / sizeof(Vec3f)}, out);
    } else if (op == 2 && bytes % 12 == 0 && (!faceMaterials || readableRange(faceMaterials, bytes / 12, 4, 4))) {
        ok = writer.triangles({reinterpret_cast<const u32*>(data), bytes / 4}, {faceMaterials, faceMaterials ? bytes / 12 : 0u}, out);
    } else if (op == 3 && !bytes) {
        ok = writer.finish(out);
    }
    const u32 result = ok ? storeBytesResult(std::move(out)) : 0;
    if (!result || op == 3) exports.erase(it);
    if (!ok) return fail("Invalid or incomplete 3MF mesh payload");
    return result;
}

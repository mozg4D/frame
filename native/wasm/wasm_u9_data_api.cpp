#include "frame_wasm_abi.hpp"

#include "core/frame_value.hpp"
#include "core/frame_value_wire.hpp"
#include "editor/author_contract.hpp"
#include "editor/fields_contract.hpp"
#include "editor/plugin_contract.hpp"
#include "editor/scene_control_contract.hpp"
#include "scene/documentation.hpp"

#include <cmath>
#include <cstring>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#define FRAME_WASM_EXPORT extern "C" EMSCRIPTEN_KEEPALIVE
#else
#define FRAME_WASM_EXPORT extern "C"
#endif

namespace {

using namespace frame;
using frame::wasm_abi::readableRange;
using frame::wasm_abi::setLastError;
using frame::wasm_abi::storeBytesResult;
using FV = hash::FrameValue;
using K  = hash::FrameValue::Kind;

struct ByteReader {
    const uint8_t* ptr = nullptr;
    size_t         len = 0u;
    size_t         pos = 0u;

    bool rem(size_t n) const noexcept { return n <= len - pos; }
    bool readU8(u8& out) noexcept {
        if (!rem(1u)) return false;
        out = ptr[pos++];
        return true;
    }
    bool readU16(u16& out) noexcept {
        if (!rem(2u)) return false;
        std::memcpy(&out, ptr + pos, 2u);
        pos += 2u;
        return true;
    }
    bool readU32(u32& out) noexcept {
        if (!rem(4u)) return false;
        std::memcpy(&out, ptr + pos, 4u);
        pos += 4u;
        return true;
    }
    bool readU64(u64& out) noexcept {
        if (!rem(8u)) return false;
        std::memcpy(&out, ptr + pos, 8u);
        pos += 8u;
        return true;
    }
    bool readF64(f64& out) noexcept {
        if (!rem(8u)) return false;
        std::memcpy(&out, ptr + pos, 8u);
        pos += 8u;
        return true;
    }
    bool readTag(const char expected[4]) noexcept {
        if (!rem(4u)) return false;
        if (std::memcmp(ptr + pos, expected, 4u) != 0) return false;
        pos += 4u;
        return true;
    }
    bool readStr(std::string_view& out) noexcept {
        u32 n = 0u;
        if (!readU32(n) || !rem(n)) return false;
        out = std::string_view(reinterpret_cast<const char*>(ptr + pos), n);
        pos += n;
        return true;
    }
};

struct ByteWriter {
    std::vector<uint8_t> out;

    void tag(const char t[4]) {
        const size_t at = out.size();
        out.resize(at + 4u);
        std::memcpy(out.data() + at, t, 4u);
    }
    void u8v(u8 v) { out.push_back(v); }
    void u32v(u32 v) {
        const size_t at = out.size();
        out.resize(at + 4u);
        std::memcpy(out.data() + at, &v, 4u);
    }
    void i32v(i32 v) {
        const size_t at = out.size();
        out.resize(at + 4u);
        std::memcpy(out.data() + at, &v, 4u);
    }
    void u64v(u64 v) {
        const size_t at = out.size();
        out.resize(at + 8u);
        std::memcpy(out.data() + at, &v, 8u);
    }
    void bytes(const void* src, size_t n) {
        if (n == 0u) return;
        const size_t at = out.size();
        out.resize(at + n);
        std::memcpy(out.data() + at, src, n);
    }
    void str(std::string_view s) {
        u32v(static_cast<u32>(s.size()));
        bytes(s.data(), s.size());
    }
};

uint32_t storeFv(const FV& v) {
    std::vector<uint8_t> buf;
    if (!hash::encodeFrameValue(v, buf)) {
        setLastError("Failed to encode FrameValue response");
        return 0u;
    }
    return storeBytesResult(std::move(buf));
}

bool readStringMapFv(const FV* arrFv, editor::author::StringMap& out) {
    out.clear();
    if (!arrFv || arrFv->kind == K::Undefined || arrFv->kind == K::Null) return true;
    if (arrFv->kind != K::Array) return false;
    out.reserve(arrFv->arrayVal.size());
    for (const auto& pair : arrFv->arrayVal) {
        if (pair.kind != K::Array || pair.arrayVal.size() != 2u ||
            pair.arrayVal[0].kind != K::String || pair.arrayVal[1].kind != K::String) {
            return false;
        }
        out.emplace_back(pair.arrayVal[0].strVal, pair.arrayVal[1].strVal);
    }
    editor::author::sortStringMap(out);
    return true;
}

bool readStringListFv(const FV* arrFv, std::vector<std::string_view>& out) {
    out.clear();
    if (!arrFv || arrFv->kind == K::Undefined || arrFv->kind == K::Null) return true;
    if (arrFv->kind != K::Array) return false;
    out.reserve(arrFv->arrayVal.size());
    for (const auto& el : arrFv->arrayVal) {
        if (el.kind != K::String) return false;
        out.push_back(el.strVal);
    }
    return true;
}

} // namespace

// =============================================================================
// 1. Documentation session, CAS version tokens, seal barrier & local Undo OT
// =============================================================================
FRAME_WASM_EXPORT uint32_t frame_wasm_doc_session_v1(uint32_t op, const uint8_t* ptr, uint32_t bytes) {
    setLastError({});
    if (!ptr || bytes < 4u || !readableRange(ptr, bytes, 1u)) {
        setLastError("Invalid documentation session input");
        return 0u;
    }
    ByteReader r{ptr, bytes, 0u};
    ByteWriter w;

    if (op == 0u) {
        u32 u16Len = 0u;
        if (!r.readTag("DS00") || !r.readU32(u16Len) ||
            u16Len > (std::numeric_limits<uint32_t>::max() / 2u) ||
            !r.rem(static_cast<size_t>(u16Len) * 2u) || r.pos + static_cast<size_t>(u16Len) * 2u != r.len) {
            setLastError("Malformed DS00 packet");
            return 0u;
        }
        bool ws = true;
        const uint8_t* cur = r.ptr + r.pos;
        for (u32 i = 0u; i < u16Len; ++i) {
            u16 unit = 0u;
            std::memcpy(&unit, cur + static_cast<size_t>(i) * 2u, 2u);
            if (!doc::isWhitespaceCodePoint(unit)) { ws = false; break; }
        }
        w.tag("DSR0");
        w.u32v(ws ? 1u : 0u);
        return storeBytesResult(std::move(w.out));
    }

    if (op == 1u) {
        u32 subOp = 0u;
        std::string_view a, b;
        if (!r.readTag("DS01") || !r.readU32(subOp) || !r.readStr(a) || !r.readStr(b) || r.pos != r.len) {
            setLastError("Malformed DS01 packet");
            return 0u;
        }
        w.tag("DSR1");
        if (subOp == 0u) {
            std::string_view ep;
            u64 rev = 0u;
            const bool ok = doc::parseVersionToken(a, ep, rev);
            w.u32v(ok ? 1u : 0u);
            w.u64v(ok ? rev : 0u);
            w.str(ok ? ep : std::string_view{});
            return storeBytesResult(std::move(w.out));
        }
        if (subOp == 1u) {
            const bool newer = doc::isVersionTokenNewer(a, b);
            w.u32v(newer ? 1u : 0u);
            return storeBytesResult(std::move(w.out));
        }
        setLastError("Unsupported DS01 sub-operation");
        return 0u;
    }

    if (op == 2u) {
        u8 action = 0u, flags = 0u;
        u16 pad = 0u;
        u32 activeSealId = 0u, nextSealId = 0u, reqSealId = 0u;
        std::string_view expEpoch, ackVer, liveVer, liveEpochOrReason;
        if (!r.readTag("DS02") || !r.readU8(action) || !r.readU8(flags) || !r.readU16(pad) ||
            !r.readU32(activeSealId) || !r.readU32(nextSealId) || !r.readU32(reqSealId) ||
            !r.readStr(expEpoch) || !r.readStr(ackVer) || !r.readStr(liveVer) ||
            !r.readStr(liveEpochOrReason) || r.pos != r.len) {
            setLastError("Malformed DS02 packet");
            return 0u;
        }
        doc::DocBarrierState st{};
        st.childOpen     = (flags & 1u) != 0u;
        st.portReady     = (flags & 2u) != 0u;
        st.sealed        = (flags & 4u) != 0u;
        st.acknowledged  = (flags & 8u) != 0u;
        st.invalid       = (flags & 16u) != 0u;
        st.mode          = (flags & 32u) != 0u ? doc::SealMode::Replace : doc::SealMode::Save;
        st.activeSealId  = activeSealId;
        st.nextSealId    = nextSealId;
        st.expectedEpoch.assign(expEpoch);
        st.ackVersion.assign(ackVer);
        if (st.invalid && action != 1u && action != 3u) {
            st.invalidReason.assign(liveEpochOrReason);
        }

        doc::BarrierStatus status = doc::BarrierStatus::Ok;
        u32 outSealId = st.activeSealId;
        switch (action) {
        case 0u: status = st.beginSeal(st.mode, expEpoch, outSealId); break;
        case 1u: status = st.ackSeal(reqSealId, (flags & 64u) != 0u, ackVer, liveVer, liveEpochOrReason); break;
        case 2u: status = st.verifySeal(reqSealId, liveVer); break;
        case 3u: st.markInvalid(reqSealId, liveEpochOrReason); break;
        case 4u: st.onChildClosed(); outSealId = 0u; break;
        case 5u: st.onReconnect(); outSealId = st.activeSealId; break;
        case 6u: st.releaseSeal(reqSealId); outSealId = st.activeSealId; break;
        default:
            setLastError("Unsupported DS02 barrier action");
            return 0u;
        }
        const u8 outFlags =
            (st.childOpen ? 1u : 0u) |
            (st.portReady ? 2u : 0u) |
            (st.sealed ? 4u : 0u) |
            (st.acknowledged ? 8u : 0u) |
            (st.invalid ? 16u : 0u) |
            (st.mode == doc::SealMode::Replace ? 32u : 0u);
        w.tag("DSR2");
        w.u32v(static_cast<u32>(status));
        w.u8v(outFlags);
        w.u8v(0u); w.u8v(0u); w.u8v(0u);
        w.u32v(outSealId);
        w.u32v(st.activeSealId);
        w.u32v(st.nextSealId);
        w.str(st.expectedEpoch);
        w.str(st.ackVersion);
        w.str(st.invalidReason);
        return storeBytesResult(std::move(w.out));
    }

    if (op == 3u) {
        u32 rOff = 0u, rRem = 0u, rIns = 0u, count = 0u;
        if (!r.readTag("DS03") || !r.readU32(rOff) || !r.readU32(rRem) || !r.readU32(rIns) || !r.readU32(count) ||
            count > (std::numeric_limits<uint32_t>::max() / 12u) ||
            !r.rem(static_cast<size_t>(count) * 12u) || r.pos + static_cast<size_t>(count) * 12u != r.len) {
            setLastError("Malformed DS03 packet");
            return 0u;
        }
        std::vector<doc::DocPatchSpan> stack(count);
        for (u32 i = 0u; i < count; ++i) {
            r.readU32(stack[i].offset);
            r.readU32(stack[i].removedLen);
            r.readU32(stack[i].insertedLen);
        }
        doc::DocPatchSpan remote{rOff, rRem, rIns};
        std::vector<doc::DocPatchSpan> keptRev;
        keptRev.reserve(count);
        for (size_t i = count; i-- > 0u;) {
            doc::DocPatchSpan local = stack[i];
            if (!doc::transformDocPatchForRemoteEdit(local, remote)) break;
            keptRev.push_back(local);
        }
        w.tag("DSR3");
        w.u32v(static_cast<u32>(keptRev.size()));
        w.u32v(remote.offset);
        w.u32v(remote.removedLen);
        w.u32v(remote.insertedLen);
        for (size_t i = keptRev.size(); i-- > 0u;) {
            w.u32v(keptRev[i].offset);
            w.u32v(keptRev[i].removedLen);
            w.u32v(keptRev[i].insertedLen);
        }
        return storeBytesResult(std::move(w.out));
    }

    setLastError("Unsupported doc_session op");
    return 0u;
}

// =============================================================================
// 2. Plugin manifest, tag declaration/params/plan, record & authoring remap
// =============================================================================
FRAME_WASM_EXPORT uint32_t frame_wasm_plugin_contract_v1(uint32_t op, const uint8_t* ptr, uint32_t bytes) {
    setLastError({});
    if (!ptr || bytes == 0u || !readableRange(ptr, bytes, 1u)) {
        setLastError("Invalid plugin contract input");
        return 0u;
    }
    FV req{};
    if (!hash::decodeFrameValue(std::span<const uint8_t>(ptr, bytes), req)) {
        setLastError("Malformed FrameValue payload");
        return 0u;
    }

    auto replyStatus = [](editor::plugin::PluginStatus st, const std::string& err, FV extra = {}) -> uint32_t {
        FV out = FV::makeObject();
        out.objectVal.emplace_back("status", FV::makeInt(static_cast<i64>(st)));
        out.objectVal.emplace_back("error", FV::makeString(err));
        if (extra.kind == K::Object) {
            for (auto& kv : extra.objectVal) out.objectVal.push_back(std::move(kv));
        }
        return storeFv(out);
    };

    std::string err;
    if (op == 0u) {
        if (req.kind != K::Object) { setLastError("Expected object request"); return 0u; }
        const FV* mf = req.findKey("manifest");
        if (!mf) { setLastError("Missing manifest"); return 0u; }
        std::string_view expectedDirId;
        if (const FV* ed = req.findKey("expectedDirId"); ed && ed->kind == K::String) expectedDirId = ed->strVal;
        std::vector<std::string_view> exObjs, exTags;
        if (!readStringListFv(req.findKey("existingObjectTypes"), exObjs) ||
            !readStringListFv(req.findKey("existingTagKinds"), exTags)) {
            setLastError("Invalid existing type/tag list");
            return 0u;
        }
        const bool requireCanonical = req.getBool("canonical", false);
        const auto st = editor::plugin::validateManifest(*mf, expectedDirId, exObjs, exTags, err, requireCanonical);
        return replyStatus(st, err);
    }

    if (op == 1u) {
        const FV* tag = (req.kind == K::Object && req.findKey("tag")) ? req.findKey("tag") : &req;
        FV meta{};
        const auto st = editor::plugin::validatePluginTagDeclaration(*tag, meta, err);
        FV extra = FV::makeObject();
        if (st == editor::plugin::PluginStatus::Ok) extra.objectVal.emplace_back("meta", std::move(meta));
        return replyStatus(st, err, std::move(extra));
    }

    if (op == 2u) {
        if (req.kind != K::Object) { setLastError("Expected object request"); return 0u; }
        const FV* decl = req.findKey("decl");
        const FV* vals = req.findKey("values");
        if (!decl || !vals) { setLastError("Missing decl or values"); return 0u; }
        const bool bestEffort = req.getBool("bestEffort", false);
        FV norm{};
        const auto st = editor::plugin::validatePluginTagParams(*decl, *vals, bestEffort, norm, err);
        FV extra = FV::makeObject();
        if (st == editor::plugin::PluginStatus::Ok) extra.objectVal.emplace_back("params", std::move(norm));
        return replyStatus(st, err, std::move(extra));
    }

    if (op == 3u) {
        if (req.kind != K::Object) { setLastError("Expected object request"); return 0u; }
        const FV* key = req.findKey("key");
        const FV* tp  = req.findKey("type");
        const FV* val = req.findKey("value");
        if (!key || key->kind != K::String || !tp || !val) {
            return replyStatus(editor::plugin::PluginStatus::InvalidRecord, "Invalid plugin record");
        }
        const i64 rt = (tp->kind == K::Int) ? tp->intVal
            : (tp->kind == K::Double && std::isfinite(tp->dblVal) && std::trunc(tp->dblVal) == tp->dblVal &&
               tp->dblVal >= 0.0 && tp->dblVal <= 7.0
               ? static_cast<i64>(tp->dblVal) : -1);
        const auto st = editor::plugin::validatePluginRecordValue(
            key->strVal, rt, req.findKey("recordTypes"), *val, err);
        return replyStatus(st, err);
    }

    if (op == 4u) {
        if (req.kind != K::Object) { setLastError("Expected object request"); return 0u; }
        const FV* decl = req.findKey("decl");
        const FV* kind = req.findKey("kind");
        const FV* tcFv = req.findKey("targetCount");
        const FV* enFv = req.findKey("enabled");
        if (!decl || !kind || kind->kind != K::String || !tcFv || !enFv || enFv->kind != K::Bool) {
            return replyStatus(editor::plugin::PluginStatus::InvalidTagParams, "Invalid plugin tag targets");
        }
        const f64 tcNum = tcFv->asNumber(-1.0);
        if (!std::isfinite(tcNum) || std::trunc(tcNum) != tcNum || tcNum < 0.0 || tcNum > 1000000.0) {
            return replyStatus(editor::plugin::PluginStatus::InvalidTagParams, "Invalid plugin tag targets");
        }
        const u32 targetCount = static_cast<u32>(tcNum);
        const bool add = req.getBool("add", false);
        std::optional<std::string_view> uid;
        if (const FV* uv = req.findKey("uid"); uv && uv->kind != K::Undefined && uv->kind != K::Null) {
            if (uv->kind != K::String) {
                return replyStatus(editor::plugin::PluginStatus::InvalidTagParams, "Invalid plugin tag UID");
            }
            uid = uv->strVal;
        }
        const FV* changes = req.findKey("changes");
        if (changes && changes->kind == K::Undefined) changes = nullptr;
        std::vector<editor::plugin::ExistingTagSummary> existing;
        if (const FV* exArr = req.findKey("existing"); exArr && exArr->kind == K::Array) {
            existing.reserve(exArr->arrayVal.size());
            for (const auto& e : exArr->arrayVal) {
                if (e.kind != K::Object) continue;
                editor::plugin::ExistingTagSummary s{};
                const f64 tiNum = e.getNumber("targetIndex", -1.0);
                if (!std::isfinite(tiNum) || std::trunc(tiNum) != tiNum ||
                    tiNum < 0.0 || tiNum >= static_cast<f64>(targetCount)) {
                    return replyStatus(editor::plugin::PluginStatus::InvalidTagParams, "Invalid plugin tag targets");
                }
                s.targetIndex = static_cast<u32>(tiNum);
                if (const FV* ek = e.findKey("kind"); ek && ek->kind == K::String) s.kind = ek->strVal;
                if (const FV* eu = e.findKey("uid"); eu && eu->kind == K::String) s.uid = eu->strVal;
                s.params = e.findKey("params");
                existing.push_back(s);
            }
        }
        std::vector<editor::plugin::TagTargetPlan> plan;
        const auto st = editor::plugin::planPluginTagSet(
            *decl, kind->strVal, targetCount, enFv->boolVal, add, uid, changes, existing, plan, err);
        FV extra = FV::makeObject();
        if (st == editor::plugin::PluginStatus::Ok) {
            FV arr = FV::makeArray();
            arr.arrayVal.reserve(plan.size());
            for (auto& row : plan) {
                FV item = FV::makeObject();
                item.objectVal.emplace_back("targetIndex", FV::makeInt(row.targetIndex));
                item.objectVal.emplace_back("action", FV::makeInt(static_cast<i64>(row.action)));
                item.objectVal.emplace_back("matchedTag", row.matchedTag == kInvalidU32 ? FV::makeInt(-1) : FV::makeInt(row.matchedTag));
                item.objectVal.emplace_back("params", std::move(row.normalizedParams));
                arr.arrayVal.push_back(std::move(item));
            }
            extra.objectVal.emplace_back("plan", std::move(arr));
        }
        return replyStatus(st, err, std::move(extra));
    }

    if (op == 5u) {
        if (req.kind != K::Object) { setLastError("Expected object request"); return 0u; }
        FV* auth = req.findKeyMut("authoring");
        if (!auth) { setLastError("Missing authoring"); return 0u; }
        editor::author::StringMap idMap, authorOwnerMap, rootRecordMap, tagIdMap;
        std::vector<std::string_view> refFields, availTagKinds;
        if (!readStringMapFv(req.findKey("idMap"), idMap) ||
            !readStringMapFv(req.findKey("authorOwnerMap"), authorOwnerMap) ||
            !readStringMapFv(req.findKey("rootRecordMap"), rootRecordMap) ||
            !readStringMapFv(req.findKey("tagIdMap"), tagIdMap) ||
            !readStringListFv(req.findKey("availablePluginRefFields"), refFields) ||
            !readStringListFv(req.findKey("availableTagKinds"), availTagKinds)) {
            setLastError("Malformed remap request");
            return 0u;
        }
        const bool hasRootMap = req.getBool("hasRootMap", false);
        const bool pluginAvailable = req.getBool("pluginAvailable", false);
        const auto st = editor::plugin::remapPluginAuthoring(
            *auth, idMap, authorOwnerMap, rootRecordMap, hasRootMap, tagIdMap,
            refFields, pluginAvailable, availTagKinds, err);
        FV extra = FV::makeObject();
        if (st == editor::plugin::PluginStatus::Ok) extra.objectVal.emplace_back("authoring", std::move(*auth));
        return replyStatus(st, err, std::move(extra));
    }

    if (op == 6u) {
        const auto st = editor::plugin::validatePluginCatalogue(req, err);
        return replyStatus(st, err);
    }

    if (op == 7u) {
        const auto st = editor::plugin::validatePluginIconCatalogue(req, err);
        return replyStatus(st, err);
    }

    setLastError("Unsupported plugin_contract op");
    return 0u;
}

// =============================================================================
// 3. Scene Control commands, surface options, overlay rect, descriptors & 8 MiB job trim
// =============================================================================
FRAME_WASM_EXPORT uint32_t frame_wasm_scene_control_v1(uint32_t op, const uint8_t* ptr, uint32_t bytes) {
    setLastError({});
    if (!ptr || bytes == 0u || !readableRange(ptr, bytes, 1u)) {
        setLastError("Invalid scene control input");
        return 0u;
    }
    ByteReader r{ptr, bytes, 0u};
    ByteWriter w;

    if (op == 0u) {
        u8 hasId = 0u, pad1 = 0u;
        u16 pad2 = 0u;
        std::string_view cmdOp, action;
        if (!r.readTag("SC00") || !r.readU8(hasId) || !r.readU8(pad1) || !r.readU16(pad2) ||
            !r.readStr(cmdOp) || !r.readStr(action) || r.pos != r.len) {
            setLastError("Malformed SC00 packet");
            return 0u;
        }
        std::string err;
        const auto st = editor::scene_control::validateControlCommand(
            cmdOp, action, hasId != 0u, err);
        w.tag("SCR0");
        w.u32v(static_cast<u32>(st));
        w.str(err);
        return storeBytesResult(std::move(w.out));
    }

    if (op == 1u) {
        u8 isPatch = 0u, p1 = 0u, p2 = 0u, p3 = 0u;
        u32 fvLen = 0u;
        if (!r.readTag("SC01") || !r.readU8(isPatch) || !r.readU8(p1) || !r.readU8(p2) || !r.readU8(p3) ||
            !r.readU32(fvLen) || !r.rem(fvLen) || r.pos + fvLen != r.len) {
            setLastError("Malformed SC01 packet");
            return 0u;
        }
        FV opts{};
        if (!hash::decodeFrameValue(std::span<const uint8_t>(r.ptr + r.pos, fvLen), opts)) {
            setLastError("Malformed FrameValue in SC01");
            return 0u;
        }
        editor::scene_control::SurfaceConfig cfg{};
        FV norm{};
        std::string err;
        const auto st = editor::scene_control::validateSurfaceOptions(opts, isPatch != 0u, cfg, norm, err);
        FV out = FV::makeObject();
        out.objectVal.emplace_back("status", FV::makeInt(static_cast<i64>(st)));
        out.objectVal.emplace_back("error", FV::makeString(err));
        if (st == editor::scene_control::ControlStatus::Ok) {
            out.objectVal.emplace_back("normalized", std::move(norm));
        }
        return storeFv(out);
    }

    if (op == 2u) {
        u8 mode = 0u, anchor = 0u, flags = 0u, flags2 = 0u;
        editor::scene_control::SurfaceConfig cfg{};
        f64 vpW = 0.0, vpH = 0.0, autoW = 0.0, autoH = 0.0;
        if (!r.readTag("SC02") || !r.readU8(mode) || !r.readU8(anchor) || !r.readU8(flags) || !r.readU8(flags2) ||
            mode > 2u || anchor > 9u ||
            !r.readF64(cfg.x) || !r.readF64(cfg.y) || !r.readF64(cfg.right) || !r.readF64(cfg.bottom) ||
            !r.readF64(cfg.width) || !r.readF64(cfg.height) || !r.readF64(cfg.minW) || !r.readF64(cfg.minH) ||
            !r.readF64(cfg.maxW) || !r.readF64(cfg.maxH) ||
            !r.readF64(vpW) || !r.readF64(vpH) || !r.readF64(autoW) || !r.readF64(autoH) || r.pos != r.len) {
            setLastError("Malformed SC02 packet");
            return 0u;
        }
        cfg.mode   = static_cast<editor::scene_control::SurfaceMode>(mode);
        cfg.anchor = static_cast<editor::scene_control::SurfaceAnchor>(anchor);
        cfg.flags  = flags;
        cfg.flags2 = flags2;
        const auto rect = editor::scene_control::computeOverlayRect(cfg, vpW, vpH, autoW, autoH);
        w.tag("SCR2");
        w.i32v(rect.x);
        w.i32v(rect.y);
        w.i32v(rect.width);
        w.i32v(rect.height);
        return storeBytesResult(std::move(w.out));
    }

    if (op == 3u) {
        FV data{};
        if (!hash::decodeFrameValue(std::span<const uint8_t>(ptr, bytes), data)) {
            setLastError("Malformed FrameValue in SC03");
            return 0u;
        }
        std::string err;
        const auto st = editor::scene_control::validateSceneControlDescriptor(data, err);
        FV out = FV::makeObject();
        out.objectVal.emplace_back("status", FV::makeInt(static_cast<i64>(st)));
        out.objectVal.emplace_back("error", FV::makeString(err));
        return storeFv(out);
    }

    if (op == 4u) {
        u64 budget = 0u;
        u32 count = 0u, pad = 0u;
        if (!r.readTag("SC04") || !r.readU64(budget) || !r.readU32(count) || !r.readU32(pad) ||
            count > (std::numeric_limits<uint32_t>::max() / 8u) ||
            !r.rem(static_cast<size_t>(count) * 8u) || r.pos + static_cast<size_t>(count) * 8u != r.len) {
            setLastError("Malformed SC04 packet");
            return 0u;
        }
        std::vector<u64> jobBytes(count);
        if (count > 0u) std::memcpy(jobBytes.data(), r.ptr + r.pos, static_cast<size_t>(count) * 8u);
        const u32 evict = editor::scene_control::trimJobHistoryCount(jobBytes, budget);
        w.tag("SCR4");
        w.u32v(evict);
        return storeBytesResult(std::move(w.out));
    }

    setLastError("Unsupported scene_control op");
    return 0u;
}

// =============================================================================
// 4. Batched Field Descriptor Projection & AuthorData History Union
// =============================================================================
FRAME_WASM_EXPORT uint32_t frame_wasm_field_descriptor_batch_v1(uint32_t op, const uint8_t* ptr, uint32_t bytes) {
    setLastError({});
    if (!ptr || bytes == 0u || !readableRange(ptr, bytes, 1u)) {
        setLastError("Invalid field descriptor input");
        return 0u;
    }

    if (op == 0u) {
        ByteReader r{ptr, bytes, 0u};
        u32 count = 0u;
        if (!r.readTag("FD00") || !r.readU32(count) ||
            count > ((std::numeric_limits<uint32_t>::max() - 8u) / sizeof(editor::fields::FieldDescriptorOut)) ||
            !r.rem(static_cast<size_t>(count) * sizeof(editor::fields::FieldObserveInput)) ||
            r.pos + static_cast<size_t>(count) * sizeof(editor::fields::FieldObserveInput) != r.len) {
            setLastError("Malformed FD00 packet");
            return 0u;
        }
        std::vector<editor::fields::FieldObserveInput> inRows(count);
        if (count > 0u) {
            std::memcpy(inRows.data(), r.ptr + r.pos,
                        static_cast<size_t>(count) * sizeof(editor::fields::FieldObserveInput));
        }
        std::vector<editor::fields::FieldDescriptorOut> outRows(count);
        editor::fields::planFieldReadBatch(inRows, outRows);
        ByteWriter w;
        w.tag("FDR0");
        w.u32v(count);
        if (count > 0u) {
            w.bytes(outRows.data(), static_cast<size_t>(count) * sizeof(editor::fields::FieldDescriptorOut));
        }
        return storeBytesResult(std::move(w.out));
    }

    if (op == 1u) {
        FV req{};
        if (!hash::decodeFrameValue(std::span<const uint8_t>(ptr, bytes), req) || req.kind != K::Object) {
            setLastError("Malformed author history union request");
            return 0u;
        }
        std::vector<std::string_view> allocated;
        if (!readStringListFv(req.findKey("allocated"), allocated)) {
            setLastError("Invalid allocated list");
            return 0u;
        }
        bool hasEnv = false;
        FV env{};
        std::string err;
        const auto st = editor::author::unionHistoryEnvelope(
            req.findKey("target"), req.findKey("current"), allocated, hasEnv, env, err);
        FV out = FV::makeObject();
        out.objectVal.emplace_back("status", FV::makeInt(static_cast<i64>(st)));
        out.objectVal.emplace_back("error", FV::makeString(err));
        out.objectVal.emplace_back("hasEnvelope", FV::makeBool(hasEnv));
        if (hasEnv) out.objectVal.emplace_back("envelope", std::move(env));
        return storeFv(out);
    }

    setLastError("Unsupported field_descriptor_batch op");
    return 0u;
}

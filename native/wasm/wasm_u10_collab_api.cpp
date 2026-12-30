#include "frame_wasm_abi.hpp"
#include "editor/collab_contract.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#ifndef FRAME_WASM_EXPORT
#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#define FRAME_WASM_EXPORT extern "C" EMSCRIPTEN_KEEPALIVE
#else
#define FRAME_WASM_EXPORT extern "C"
#endif
#endif

using namespace frame;
using namespace frame::editor::collab;
using frame::wasm_abi::readableRange;
using frame::wasm_abi::setLastError;
using frame::wasm_abi::storeBytesResult;

namespace {

struct ByteReader {
    const u8* ptr = nullptr;
    size_t    len = 0u;
    size_t    pos = 0u;

    bool rem(size_t n) const noexcept { return n <= (len - pos); }
    bool readTag(const char tag[4]) noexcept {
        if (!rem(4u) || std::memcmp(ptr + pos, tag, 4u) != 0) return false;
        pos += 4u;
        return true;
    }
    bool readU8(u8& out) noexcept {
        if (!rem(1u)) return false;
        out = ptr[pos++];
        return true;
    }
    bool readU32(u32& out) noexcept {
        if (!rem(4u)) return false;
        std::memcpy(&out, ptr + pos, 4u);
        pos += 4u;
        return true;
    }
    bool readF64(f64& out) noexcept {
        if (!rem(8u)) return false;
        std::memcpy(&out, ptr + pos, 8u);
        pos += 8u;
        return true;
    }
    bool readSafeI64(i64& out) noexcept {
        f64 v = 0.0;
        if (!readF64(v)) return false;
        if (!std::isfinite(v) || std::trunc(v) != v || v < -9007199254740991.0 || v > 9007199254740991.0) {
            return false;
        }
        out = static_cast<i64>(v);
        return true;
    }
    bool readStr(std::string& out, size_t maxBytes = 8u * 1024u * 1024u) {
        u32 n = 0u;
        if (!readU32(n) || n > maxBytes || !rem(n)) return false;
        out.assign(reinterpret_cast<const char*>(ptr + pos), n);
        pos += n;
        return true;
    }
};

struct ByteWriter {
    std::vector<u8> out;

    void tag(const char t[4]) { out.insert(out.end(), t, t + 4u); }
    void u8v(u8 v) { out.push_back(v); }
    void u32v(u32 v) {
        const size_t at = out.size();
        out.resize(at + 4u);
        std::memcpy(out.data() + at, &v, 4u);
    }
    void f64v(f64 v) {
        const size_t at = out.size();
        out.resize(at + 8u);
        std::memcpy(out.data() + at, &v, 8u);
    }
    void str(std::string_view s) {
        const u32 n = static_cast<u32>(std::min<size_t>(s.size(), std::numeric_limits<u32>::max()));
        u32v(n);
        if (n > 0u) out.insert(out.end(), s.data(), s.data() + n);
    }
    void strVec(const std::vector<std::string>& items) {
        u32v(static_cast<u32>(items.size()));
        for (const auto& s : items) str(s);
    }
};

bool readDocStamp(ByteReader& r, DocumentStamp& dst) {
    i64 rev = 0;
    u8 ready = 0u;
    if (!r.readStr(dst.id, 1024u) || !r.readStr(dst.epoch, 1024u) || !r.readSafeI64(rev) || rev < 0 || !r.readU8(ready)) {
        return false;
    }
    dst.revision = static_cast<u64>(rev);
    dst.ready    = ready != 0u;
    return true;
}

void writeDocStamp(ByteWriter& w, const DocumentStamp& d) {
    w.str(d.id);
    w.str(d.epoch);
    w.f64v(static_cast<f64>(d.revision));
    w.u8v(d.ready ? 1u : 0u);
}

void writeParticipant(ByteWriter& w, const SessionRecord& s) {
    w.str(s.id);
    w.str(s.name);
    w.str(s.task);
    w.f64v(static_cast<f64>(s.lastSeenMs));
    w.f64v(static_cast<f64>(s.expiresAtMs));
    w.u32v(s.pending);
}

void writeClaimView(ByteWriter& w, const ClaimView& cv) {
    w.str(cv.claim.id);
    w.str(cv.claim.sessionId);
    w.strVec(cv.claim.roots);
    w.u8v(cv.claim.descendants ? 1u : 0u);
    w.str(cv.claim.task);
    w.f64v(static_cast<f64>(cv.claim.createdAtMs));
    w.strVec(cv.missing);
}

void writeFailure(ByteWriter& w, const std::optional<FailureInfo>& f) {
    if (!f) { w.u8v(0u); return; }
    w.u8v(1u);
    w.str(f->code);
    w.str(f->message);
    w.u8v(f->completed ? 1u : 0u);
}

void writeReceipt(ByteWriter& w, const RequestRecord& r) {
    w.str(r.name);
    w.str(r.documentId);
    w.str(r.finalDocumentId.empty() ? r.documentId : r.finalDocumentId);
    w.u8v(static_cast<u8>(r.state));
    w.f64v(static_cast<f64>(r.startedAtMs));
    w.f64v(static_cast<f64>(r.finishedAtMs));
    w.u8v(r.resultAvailable ? 1u : 0u);
    writeFailure(w, r.error);
}

void writeEvent(ByteWriter& w, const EventRecord& ev) {
    w.f64v(static_cast<f64>(ev.cursor));
    w.f64v(static_cast<f64>(ev.timeMs));
    w.str(ev.type);
    w.str(ev.documentId);
    w.str(ev.sessionId);
    w.str(ev.toSessionId);
    const u8 kind = static_cast<u8>(ev.detail.index());
    w.u8v(kind);
    std::visit([&](const auto& d) {
        using T = std::remove_cvref_t<decltype(d)>;
        if constexpr (std::is_same_v<T, EventRecord::Participant>) {
            w.str(d.name); w.str(d.task);
        } else if constexpr (std::is_same_v<T, EventRecord::Departure>) {
            w.str(d.reason);
        } else if constexpr (std::is_same_v<T, EventRecord::Replaced>) {
            w.u32v(static_cast<u32>(d.released));
        } else if constexpr (std::is_same_v<T, EventRecord::Observed>) {
            w.str(d.epoch); w.f64v(static_cast<f64>(d.revision));
        } else if constexpr (std::is_same_v<T, EventRecord::Command>) {
            w.str(d.name); w.str(d.request); w.str(d.code); w.strVec(d.targets);
        } else if constexpr (std::is_same_v<T, EventRecord::Claimed>) {
            w.str(d.id); w.str(d.task); w.u32v(static_cast<u32>(d.count)); w.strVec(d.roots);
        } else if constexpr (std::is_same_v<T, EventRecord::Released>) {
            w.u32v(static_cast<u32>(d.count)); w.strVec(d.claims);
        } else if constexpr (std::is_same_v<T, EventRecord::Message>) {
            w.str(d.text);
        } else {
            static_assert(std::is_same_v<T, EventRecord::Request>);
            w.str(d.id); w.str(d.name); writeFailure(w, d.error);
        }
    }, ev.detail);
}

bool readStrList(ByteReader& r, std::vector<std::string>& out, u32 maxCount = 65536u) {
    u32 n = 0u;
    if (!r.readU32(n) || n > maxCount) return false;
    out.clear();
    out.reserve(n);
    for (u32 i = 0u; i < n; ++i) {
        std::string s;
        if (!r.readStr(s, 65536u)) return false;
        out.push_back(std::move(s));
    }
    return true;
}

bool readOwnerRows(ByteReader& r, std::vector<OwnerRow>& out, u32 maxCount = 1000000u) {
    u32 n = 0u;
    if (!r.readU32(n) || n > maxCount) return false;
    out.clear();
    out.reserve(n);
    for (u32 i = 0u; i < n; ++i) {
        OwnerRow row{};
        if (!r.readStr(row.hash, 128u) || !r.readStr(row.parentHash, 128u)) return false;
        out.push_back(std::move(row));
    }
    return true;
}

constexpr size_t kMaxCollabStores = 4096u;
u32 gNextStoreHandle = 1u;
std::unordered_map<u32, std::unique_ptr<CollabStore>> gCollabStores;

bool trySafeI64(f64 v, i64& out) noexcept {
    if (!std::isfinite(v) || std::trunc(v) != v || v < -9007199254740991.0 || v > 9007199254740991.0) {
        return false;
    }
    out = static_cast<i64>(v);
    return true;
}

void writeHeader(ByteWriter& w, Status st, std::string_view err, u32 handle,
                 const CollabStore* store, const std::vector<RetainedKey>& evicted) {
    w.tag("COLO");
    w.u32v(static_cast<u32>(st));
    w.str(err);
    w.u32v(handle);
    if (store) {
        w.str(store->streamId());
        w.f64v(static_cast<f64>(store->cursor()));
        writeDocStamp(w, store->document());
    } else {
        w.str("");
        w.f64v(0.0);
        writeDocStamp(w, DocumentStamp{});
    }
    w.u32v(static_cast<u32>(evicted.size()));
    for (const auto& k : evicted) {
        w.str(k.sessionId);
        w.str(k.requestId);
    }
}

} // namespace

// =============================================================================
// 1. frame_wasm_collab_v1 — Unified binary CollabStore state machine (COL1/COLO)
// =============================================================================
FRAME_WASM_EXPORT uint32_t frame_wasm_collab_v1(const uint8_t* ptr, uint32_t bytes) {
    setLastError({});
    if (!ptr || bytes < 20u || !readableRange(ptr, bytes, 1u)) {
        setLastError("Invalid collab input");
        return 0u;
    }
    ByteReader r{ptr, bytes, 0u};
    u32 op = 0u, handle = 0u;
    i64 nowMs = 0;
    DocumentStamp doc{};
    if (!r.readTag("COL1") || !r.readU32(op) || !r.readU32(handle) || !r.readSafeI64(nowMs) || !readDocStamp(r, doc)) {
        setLastError("Malformed COL1 header");
        return 0u;
    }

    ByteWriter w;
    std::vector<RetainedKey> evicted;

    if (op == 0u) {
        // CreateStore
        std::string streamId;
        if (!r.readStr(streamId, 256u) || r.pos != r.len) {
            setLastError("Malformed CreateStore payload");
            return 0u;
        }
        if (gCollabStores.size() >= kMaxCollabStores) {
            setLastError("Too many active collaboration stores");
            return 0u;
        }
        u32 id = gNextStoreHandle++;
        if (id == 0u) id = gNextStoreHandle++;
        while (gCollabStores.contains(id)) {
            ++id;
            if (id == 0u) ++id;
        }
        auto store = std::make_unique<CollabStore>();
        store->reset(std::move(streamId), std::move(doc));
        const CollabStore* raw = store.get();
        gCollabStores.emplace(id, std::move(store));
        writeHeader(w, Status::Ok, "", id, raw, evicted);
        return storeBytesResult(std::move(w.out));
    }

    if (op == 1u) {
        // DestroyStore
        if (r.pos != r.len) { setLastError("Trailing bytes in DestroyStore"); return 0u; }
        gCollabStores.erase(handle);
        writeHeader(w, Status::Ok, "", 0u, nullptr, evicted);
        return storeBytesResult(std::move(w.out));
    }

    auto sit = gCollabStores.find(handle);
    if (sit == gCollabStores.end()) {
        setLastError("Unknown collaboration store handle");
        return 0u;
    }
    CollabStore& store = *sit->second;
    std::string err;

    switch (op) {
    case 2u: { // Sync
        if (r.pos != r.len) { setLastError("Trailing bytes in Sync"); return 0u; }
        store.sync(doc, nowMs, &evicted);
        writeHeader(w, Status::Ok, "", handle, &store, evicted);
        return storeBytesResult(std::move(w.out));
    }
    case 3u: { // Join
        std::string sid, name, task;
        f64 ttlRaw = static_cast<f64>(kDefaultTtlSeconds);
        if (!r.readStr(sid, 256u) || !r.readStr(name, 1024u * 1024u) ||
            !r.readStr(task, 1024u * 1024u) || !r.readF64(ttlRaw) || r.pos != r.len) {
            setLastError("Malformed Join payload");
            return 0u;
        }
        i64 ttl = 0;
        if (!trySafeI64(ttlRaw, ttl)) {
            writeHeader(w, Status::InvalidArgument, "Expected positive safe integer ttlSeconds", handle, &store, evicted);
            return storeBytesResult(std::move(w.out));
        }
        SessionRecord part{};
        const Status st = store.join(doc, std::move(sid), name, task, ttl, nowMs, part, err, &evicted);
        writeHeader(w, st, err, handle, &store, evicted);
        if (st == Status::Ok) writeParticipant(w, part);
        return storeBytesResult(std::move(w.out));
    }
    case 4u: { // Update
        std::string sid, name, task;
        u8 mask = 0u;
        f64 ttlRaw = static_cast<f64>(kDefaultTtlSeconds);
        if (!r.readStr(sid, 256u) || !r.readU8(mask) || !r.readStr(name, 1024u * 1024u) ||
            !r.readStr(task, 1024u * 1024u) || !r.readF64(ttlRaw) || r.pos != r.len) {
            setLastError("Malformed Update payload");
            return 0u;
        }
        i64 ttl = kDefaultTtlSeconds;
        if ((mask & 4u) && !trySafeI64(ttlRaw, ttl)) {
            writeHeader(w, Status::InvalidArgument, "Expected positive safe integer ttlSeconds", handle, &store, evicted);
            return storeBytesResult(std::move(w.out));
        }
        SessionRecord part{};
        const Status st = store.update(
            doc, sid,
            (mask & 1u) ? std::optional<std::string_view>(name) : std::nullopt,
            (mask & 2u) ? std::optional<std::string_view>(task) : std::nullopt,
            (mask & 4u) ? std::optional<i64>(ttl) : std::nullopt,
            nowMs, part, err, &evicted);
        writeHeader(w, st, err, handle, &store, evicted);
        if (st == Status::Ok) writeParticipant(w, part);
        return storeBytesResult(std::move(w.out));
    }
    case 5u: { // Leave
        std::string sid;
        if (!r.readStr(sid, 256u) || r.pos != r.len) {
            setLastError("Malformed Leave payload");
            return 0u;
        }
        const bool left = store.leave(doc, sid, nowMs, &evicted);
        writeHeader(w, Status::Ok, "", handle, &store, evicted);
        w.u8v(left ? 1u : 0u);
        return storeBytesResult(std::move(w.out));
    }
    case 6u: { // Participants
        f64 offRaw = 0.0, limRaw = 100.0;
        if (!r.readF64(offRaw) || !r.readF64(limRaw) || r.pos != r.len) {
            setLastError("Malformed Participants payload");
            return 0u;
        }
        i64 offset = 0, limit = 100;
        if (!trySafeI64(offRaw, offset) || !trySafeI64(limRaw, limit) || offset < 0 || limit < 1) {
            writeHeader(w, Status::InvalidArgument, "Invalid pagination bounds", handle, &store, evicted);
            return storeBytesResult(std::move(w.out));
        }
        const auto page = store.participants(doc, offset, limit, nowMs, &evicted);
        writeHeader(w, Status::Ok, "", handle, &store, evicted);
        w.u32v(static_cast<u32>(page.total));
        w.u8v(page.nextOffset.has_value() ? 1u : 0u);
        w.u32v(page.nextOffset ? static_cast<u32>(*page.nextOffset) : 0u);
        w.u32v(static_cast<u32>(page.items.size()));
        for (const auto& p : page.items) writeParticipant(w, p);
        return storeBytesResult(std::move(w.out));
    }
    case 7u: { // ListClaims
        std::string filterSess;
        u8 flags = 0u;
        std::vector<std::string> ids;
        std::vector<OwnerRow> owners;
        f64 offRaw = 0.0, limRaw = 100.0;
        if (!r.readStr(filterSess, 256u) || !r.readU8(flags) || !readStrList(r, ids) ||
            !readOwnerRows(r, owners) || !r.readF64(offRaw) || !r.readF64(limRaw) || r.pos != r.len) {
            setLastError("Malformed ListClaims payload");
            return 0u;
        }
        i64 offset = 0, limit = 100;
        if (!trySafeI64(offRaw, offset) || !trySafeI64(limRaw, limit) || offset < 0 || limit < 1) {
            writeHeader(w, Status::InvalidArgument, "Invalid pagination bounds", handle, &store, evicted);
            return storeBytesResult(std::move(w.out));
        }
        ClaimsPage page{};
        const Status st = store.listClaims(
            doc, filterSess, (flags & 1u) != 0u, ids, (flags & 2u) != 0u, owners,
            offset, limit, nowMs, page, err, &evicted);
        writeHeader(w, st, err, handle, &store, evicted);
        if (st == Status::Ok) {
            w.u32v(static_cast<u32>(page.total));
            w.u8v(page.nextOffset.has_value() ? 1u : 0u);
            w.u32v(page.nextOffset ? static_cast<u32>(*page.nextOffset) : 0u);
            w.u32v(static_cast<u32>(page.items.size()));
            for (const auto& cv : page.items) writeClaimView(w, cv);
        }
        return storeBytesResult(std::move(w.out));
    }
    case 8u: { // Claim
        std::string sid, claimId, task;
        u8 flags = 0u;
        std::vector<std::string> ids;
        std::vector<OwnerRow> owners;
        if (!r.readStr(sid, 256u) || !r.readStr(claimId, 256u) || !r.readU8(flags) ||
            !r.readStr(task, 1024u * 1024u) || !readStrList(r, ids) || !readOwnerRows(r, owners) || r.pos != r.len) {
            setLastError("Malformed Claim payload");
            return 0u;
        }
        ClaimResult res{};
        const Status st = store.claim(
            doc, sid, std::move(claimId), ids,
            (flags & 1u) ? std::optional<std::string_view>(task) : std::nullopt,
            (flags & 2u) != 0u, owners, nowMs, res, err, &evicted);
        writeHeader(w, st, err, handle, &store, evicted);
        if (st == Status::Ok) {
            writeClaimView(w, res.claim);
            w.u32v(static_cast<u32>(res.overlaps.size()));
            for (const auto& ov : res.overlaps) writeClaimView(w, ov);
        }
        return storeBytesResult(std::move(w.out));
    }
    case 9u: { // Release
        std::string sid, targetClaim;
        if (!r.readStr(sid, 256u) || !r.readStr(targetClaim, 256u) || r.pos != r.len) {
            setLastError("Malformed Release payload");
            return 0u;
        }
        std::vector<std::string> released;
        const Status st = store.release(doc, sid, targetClaim, nowMs, released, err, &evicted);
        writeHeader(w, st, err, handle, &store, evicted);
        if (st == Status::Ok) w.strVec(released);
        return storeBytesResult(std::move(w.out));
    }
    case 10u: { // Message
        std::string sid, toSid, text;
        if (!r.readStr(sid, 256u) || !r.readStr(toSid, 256u) || !r.readStr(text, 4u * 1024u * 1024u) || r.pos != r.len) {
            setLastError("Malformed Message payload");
            return 0u;
        }
        u64 msgCursor = 0u;
        const Status st = store.message(doc, sid, toSid, text, nowMs, msgCursor, err, &evicted);
        writeHeader(w, st, err, handle, &store, evicted);
        if (st == Status::Ok) w.f64v(static_cast<f64>(msgCursor));
        return storeBytesResult(std::move(w.out));
    }
    case 11u: { // ReadEvents
        std::string sid, reqStream;
        f64 afterRaw = 0.0, limRaw = 100.0;
        if (!r.readStr(sid, 256u) || !r.readStr(reqStream, 256u) ||
            !r.readF64(afterRaw) || !r.readF64(limRaw) || r.pos != r.len) {
            setLastError("Malformed ReadEvents payload");
            return 0u;
        }
        i64 after = 0, limit = 100;
        if (!trySafeI64(afterRaw, after) || !trySafeI64(limRaw, limit) || after < 0 || limit < 1) {
            writeHeader(w, Status::InvalidArgument, "Invalid events cursor or limit", handle, &store, evicted);
            return storeBytesResult(std::move(w.out));
        }
        EventsPage page{};
        const Status st = store.readEvents(doc, sid, reqStream, after, limit, nowMs, page, err, &evicted);
        writeHeader(w, st, err, handle, &store, evicted);
        if (st == Status::Ok) {
            w.f64v(static_cast<f64>(page.nextCursor));
            w.u8v((page.hasMore ? 1u : 0u) | (page.truncated ? 2u : 0u) | (page.reset ? 4u : 0u));
            w.u32v(static_cast<u32>(page.events.size()));
            for (const auto& ev : page.events) writeEvent(w, ev);
        }
        return storeBytesResult(std::move(w.out));
    }
    case 12u: { // BeginRun
        std::string sid, reqId, cmdName, docPin, expEpoch;
        u8 flags = 0u;
        f64 expRevRaw = 0.0;
        u32 keyLen = 0u;
        if (!r.readStr(sid, 256u) || !r.readStr(reqId, 65536u) || !r.readStr(cmdName, 256u) ||
            !r.readU8(flags) || !r.readStr(docPin, 256u) || !r.readStr(expEpoch, 256u) ||
            !r.readF64(expRevRaw) || !r.readU32(keyLen) || !r.rem(keyLen) || r.pos + keyLen != r.len) {
            setLastError("Malformed BeginRun payload");
            return 0u;
        }
        i64 expRev = 0;
        if ((flags & 2u) && (!trySafeI64(expRevRaw, expRev) || expRev < 0)) {
            writeHeader(w, Status::InvalidArgument, "expected requires string epoch and non-negative safe integer revision", handle, &store, evicted);
            return storeBytesResult(std::move(w.out));
        }
        std::span<const u8> keyBytes(r.ptr + r.pos, keyLen);
        BeginRunResult res{};
        const Status st = store.beginRun(
            doc, sid, reqId, cmdName, keyBytes,
            (flags & 1u) != 0u, docPin,
            (flags & 2u) != 0u, expEpoch, expRev,
            nowMs, res, err, &evicted);
        writeHeader(w, st, err, handle, &store, evicted);
        if (st == Status::Ok) {
            w.u8v(static_cast<u8>(res.kind));
            w.u8v(res.stale ? 1u : 0u);
            w.str(res.initialDocumentId);
            writeReceipt(w, res.receipt);
        }
        return storeBytesResult(std::move(w.out));
    }
    case 13u: { // CheckQueuedRun
        std::string sid, initDoc, expEpoch;
        u8 flags = 0u;
        f64 expRevRaw = 0.0;
        if (!r.readStr(sid, 256u) || !r.readStr(initDoc, 256u) || !r.readU8(flags) ||
            !r.readStr(expEpoch, 256u) || !r.readF64(expRevRaw) || r.pos != r.len) {
            setLastError("Malformed CheckQueuedRun payload");
            return 0u;
        }
        i64 expRev = 0;
        if ((flags & 1u) && (!trySafeI64(expRevRaw, expRev) || expRev < 0)) {
            writeHeader(w, Status::InvalidArgument, "expected requires string epoch and non-negative safe integer revision", handle, &store, evicted);
            return storeBytesResult(std::move(w.out));
        }
        const Status st = store.checkQueuedRun(
            doc, sid, initDoc, (flags & 1u) != 0u, expEpoch, expRev, (flags & 2u) != 0u,
            nowMs, err, &evicted);
        writeHeader(w, st, err, handle, &store, evicted);
        return storeBytesResult(std::move(w.out));
    }
    case 14u: { // FinishRun
        std::string sid, reqId, errCode, errMsg;
        u8 flags = 0u;
        u32 payloadBytes = 0u;
        if (!r.readStr(sid, 256u) || !r.readStr(reqId, 65536u) || !r.readU8(flags) ||
            !r.readStr(errCode, 256u) || !r.readStr(errMsg, 1024u * 1024u) ||
            !r.readU32(payloadBytes) || r.pos != r.len) {
            setLastError("Malformed FinishRun payload");
            return 0u;
        }
        bool retained = false;
        const RequestRecord rec = store.finishRun(
            doc, sid, reqId, (flags & 1u) != 0u, errCode, errMsg, (flags & 2u) != 0u,
            payloadBytes, nowMs, &evicted, &retained);
        writeHeader(w, Status::Ok, "", handle, &store, evicted);
        writeReceipt(w, rec);
        w.u8v(retained ? 1u : 0u);
        return storeBytesResult(std::move(w.out));
    }
    case 15u: { // InspectRequest
        std::string sid, reqId;
        if (!r.readStr(sid, 256u) || !r.readStr(reqId, 65536u) || r.pos != r.len) {
            setLastError("Malformed InspectRequest payload");
            return 0u;
        }
        RequestRecord rec{};
        const Status st = store.inspectRequest(doc, sid, reqId, nowMs, rec, err, &evicted);
        writeHeader(w, st, err, handle, &store, evicted);
        if (st == Status::Ok) writeReceipt(w, rec);
        return storeBytesResult(std::move(w.out));
    }
    case 16u: { // ObserveCommand
        u8 phase = 0u;
        std::string cmdName, sid, reqId, errCode;
        std::vector<std::string> targets;
        if (!r.readU8(phase) || phase > 2u || !r.readStr(cmdName, 256u) ||
            !r.readStr(sid, 256u) || !r.readStr(reqId, 65536u) ||
            !r.readStr(errCode, 256u) || !readStrList(r, targets, 1000000u) || r.pos != r.len) {
            setLastError("Malformed ObserveCommand payload");
            return 0u;
        }
        std::vector<std::string_view> views;
        views.reserve(targets.size());
        for (const auto& t : targets) views.push_back(t);
        store.observeCommand(doc, static_cast<CommandPhase>(phase), cmdName, sid, reqId, views, errCode, nowMs, &evicted);
        writeHeader(w, Status::Ok, "", handle, &store, evicted);
        return storeBytesResult(std::move(w.out));
    }
    default:
        setLastError("Unsupported collab op");
        return 0u;
    }
}

// =============================================================================
// 2. frame_wasm_app_describe_v1 — Unified canonical app.describe metadata (APPD/APPO)
// =============================================================================
FRAME_WASM_EXPORT uint32_t frame_wasm_app_describe_v1(const uint8_t* ptr, uint32_t bytes) {
    setLastError({});
    if (!ptr || bytes != 4u || !readableRange(ptr, bytes, 1u) || std::memcmp(ptr, "APPD", 4u) != 0) {
        setLastError("Malformed APPD input");
        return 0u;
    }
    const auto meta = appDescribeMeta();
    ByteWriter w;
    w.tag("APPO");
    w.str(meta.version);
    w.str(meta.units);
    w.u32v(static_cast<u32>(meta.notes.size()));
    for (std::string_view n : meta.notes) w.str(n);
    return storeBytesResult(std::move(w.out));
}

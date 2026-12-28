#pragma once

#include "editor/author_contract.hpp"
#include "editor/frame_ai_internal.hpp"

namespace frame::tests {

template<class Check>
void authorRecordOrder(Check check, const hash::FrameValue& sample) {
    using namespace editor::author;
    AuthorEnvelope stored;
    stored.revision = 1;
    hash::FrameValue rows;
    rows.kind = hash::FrameValue::Kind::Array;
    auto id = [](size_t n) {
        const auto digits = std::to_string(n);
        return std::string(32 - digits.size(), '0') + digits;
    };
    for (size_t i = 0; i < kMaxAuthorRecords; ++i) {
        const auto key = id(kMaxAuthorRecords - i);
        auto& item = stored.records[key];
        item.id = key;
        item.ordinal = static_cast<u16>(i);
        rows.arrayVal.emplace_back(sample).findKeyMut("id")->strVal = key;
    }
    const auto previous = authorEnvelopeFields(stored, rows);
    std::reverse(rows.arrayVal.begin(), rows.arrayVal.end());
    const auto plan = planAuthorReplace(previous, {}, "e", "e", 1, rows);
    const auto ordered = orderedAuthorRecords(stored);
    check(plan.status == AuthorStatus::Ok && !plan.changed && ordered.size() == kMaxAuthorRecords &&
          ordered.front()->id == id(kMaxAuthorRecords) && ordered.back()->id == id(1),
          "G11-06 reordering alone keeps all 512 records and their original order");
    auto incoming = previous;
    auto resident = previous;
    auto& first = resident.findKeyMut("records")->arrayVal;
    first.resize(1);
    first.front().findKeyMut("id")->strVal = id(kMaxAuthorRecords + 1);
    hash::FrameValue merged;
    bool has = false;
    std::string error;
    u32 limit = kMaxAuthorRecords;
    auto append = [&] { return mergeAuthorEnvelopes(&resident, &incoming, {}, {}, has, merged, error, limit); };
    check(append() == AuthorStatus::LimitExceeded && !has && first.size() == 1 &&
          incoming.findKey("records")->arrayVal.size() == kMaxAuthorRecords,
          "G11-06 refuse ordinal overflow before consuming either side");
    auto sparse = authorEnvelopeFromValue(incoming);
    sparse.records.erase(id(2));
    incoming = authorEnvelopeValue(sparse);
    check(sparse.ordinalForWrite(id(1)) == kMaxAuthorRecords - 1 && append() == AuthorStatus::Ok && has,
          "G11-06 append a sparse subset at exactly 512 records");
    const auto compact = authorEnvelopeFromValue(merged);
    check(compact.records.size() == kMaxAuthorRecords && compact.records.at(id(kMaxAuthorRecords)).ordinal == 1 &&
          compact.records.at(id(1)).ordinal == kMaxAuthorRecords - 1, "G11-06 compact sparse ordinals in saved order");
    AuthorEnvelope legacy;
    legacy.records[id(2)].id = id(2);
    legacy.records[id(1)].id = id(1);
    const auto sorted = orderedAuthorRecords(legacy);
    check(sorted.size() == 2 && sorted[0]->id == id(1) && sorted[1]->id == id(2),
          "G11-06 map-only records retain deterministic ID order");
}

template<class Check>
void authorJsonNumbers(Check check) {
    using namespace editor::ai_detail;
    auto wire = [](std::string_view json) {
        FrameValue value;
        std::vector<u8> bytes;
        if (decodeArgumentText(json, value)) hash::encodeFrameValue(authorValue(value), bytes);
        return bytes;
    };
    auto tag = [&](std::string_view json) {
        const auto bytes = wire(json);
        return bytes.empty() ? -1 : static_cast<int>(bytes[0]);
    };
    check(tag("9007199254740991") == 4 && tag("-9007199254740991") == 5 &&
          tag("9007199254740992") == 6 && tag("-9007199254740992") == 6,
          "G11-06 JSON scalar safe integers");
    const auto zeros = wire("[0,0,-0]");
    check(wire("0") == std::vector<u8>{4, 0} &&
          wire("-0") == std::vector<u8>{6, 0, 0, 0, 0, 0, 0, 0, 128} &&
          zeros.size() == 26 && zeros.front() == 13 && zeros.back() == 128, "G11-06 JSON negative zero");
    check(tag("-2147483649.0") == 5 && tag("2147483648.0") == 4 &&
          tag("2147483647.5") == 6 && tag("-2147483648.5") == 6, "G11-06 JSON scalars around int32");
    check(tag("[-2147483648,0,2147483647]") == 14 && tag("[0,1,2147483648]") == 13 &&
          tag("[-2147483649,0,1]") == 13 && tag("[1,0.25,3]") == 13,
          "G11-06 JSON packed number vectors");
    check(wire("[1,2]") == std::vector<u8>{9, 2, 4, 1, 4, 2} &&
          wire("[1,false,-3,[1,2,3]]") == std::vector<u8>{9, 4, 4, 1, 2, 5, 2, 14, 3, 2, 4, 6},
          "G11-06 short and mixed JSON arrays keep scalar tags");
    FrameValue plugin;
    std::vector<u8> bytes;
    check(decodeArgumentText(R"({"v":[1,2,3]})", plugin) && hash::encodeFrameValue(plugin, bytes) &&
          bytes.size() == 31 && bytes[5] == 13, "Plugin defaults retain Double elements");

    // Same request projection as aiCollaborationCPU. Exercise a supplementary
    // key, repeated string, a subnormal, a negative zero and an absent stamp.
    {
        FrameValue op, input, empty, absent;
        op.kind = FrameValue::Kind::String;
        op.strVal = "op";
        absent.kind = FrameValue::Kind::Undefined;
        std::vector<u8> key;
        const FrameValue* fields[]{&op, &input, &empty, &absent};
        check(decodeArgumentText(R"({"\ud800\udc00":-0,"\ue000":"op","a":[1,1.25,5e-324]})", input) &&
              hash::encodeFrameValueKey(fields, key) && key == std::vector<u8>{
                  9,4,7,2,111,112,10,3,7,1,97,13,3,0,0,0,0,0,0,240,63,0,0,0,0,0,0,244,
                  63,1,0,0,0,0,0,0,0,7,3,238,128,128,8,0,7,4,240,144,128,128,6,0,0,0,0,0,0,0,128,0,1} &&
              input.objectVal.back().first == "a", "Request key is ordered without changing document member order");
        std::string webView, authorText;
        FrameValue args;
        check(decodeArgumentText(R"([{"args":[-0,1.25,5e-324]}])", args) &&
              editor::author::appendFrameValueJson(args, webView, true) &&
              editor::author::appendFrameValueJson(args, authorText) &&
              webView.starts_with(R"([{"args":[-0,1.25,)") && authorText.starts_with(R"([{"args":[0,1.25,)"),
              "Live WebView2 arguments preserve signed zero, author projection keeps its wire format");
        FrameValue repeated;
        check(!decodeArgumentText(R"({"a":1,"b":2,"c":3,"d":4,"e":5,"f":6,"g":7,"h":8,"i":9,"b":-0})", repeated),
              "Wide inputs reject repeated keys across the small dictionary threshold");
    }

    // Input, an API reply and a HASH record must use the same first-seen
    // string indices. Keep the caller's opaque keys and signed zero verbatim.
    FrameValue raw;
    if (!decodeArgumentText(R"([{"refs":[],"revision":0,"id":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",)"
                            R"("name":"Test","kind":"opaque","payload":{"format":"x","version":1,)"
                            R"("data":{"z":-0,"a":1}}}])", raw)) {
        check(false, "G11-06 parse unordered record");
        return;
    }
    auto rows = authorValue(raw);
    const auto expected = wire(R"({"records":[{"id":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa","kind":"opaque",)"
                               R"("name":"Test","payload":{"data":{"z":-0,"a":1},"format":"x","version":1},)"
                               R"("refs":[],"revision":0}],"revision":1,"version":1})");
    const auto plan = editor::author::planAuthorReplace({}, {}, "e", "e", 0, rows);
    check(plan.changed && hash::encodeFrameValue(plan.nextEnvelope, bytes) && bytes == expected,
          "G11-06 native request matches Web schema order");
    AuthorEnvelope stored;
    stored.revision = 1;
    AuthorRecord item;
    item.id.assign(32, 'a');
    item.name = "Test";
    auto& row = rows.arrayVal.front();
    const auto* opaque = row.findKey("payload")->findKey("data");
    auto payload = editor::author::opaquePayloadFields("x", 1, *opaque);
    row = editor::author::authorRecordFields(item, item.id, item.kind, std::move(payload), *row.findKey("refs"));
    authorRecordOrder(check, row);
    check(hash::encodeFrameValue(editor::author::authorEnvelopeFields(stored, std::move(rows)), bytes) &&
          bytes == expected, "G11-06 stored author fields match Web request bytes");

    // Production Web codec size is exactly 4 MiB. Populate the text after
    // parsing so the test does not retain large raw JSON substrings at every level.
    std::string json = R"({"version":1,"revision":1,"records":[{"id":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",)"
                       R"("revision":0,"name":"CodecXXXX","kind":"opaque","refs":[],)"
                       R"("payload":{"format":"test.fmt","version":1,"data":{"a":"","b":"","v":[0)";
    for (size_t i = 1; i < 10000; ++i) json += ",0";
    json += "]}}}]}";
    FrameValue parsed;
    if (!decodeArgumentText(json, parsed)) {
        check(false, "G11-06 parse author JSON");
        return;
    }
    auto env = authorValue(parsed);
    auto& record = env.findKeyMut("records")->arrayVal.front();
    auto& data = *record.findKeyMut("payload")->findKeyMut("data");
    auto& a = data.findKeyMut("a")->strVal;
    auto& b = data.findKeyMut("b")->strVal;
    for (size_t i = 0; i < 697354; ++i) {
        a += "\xe4\xb8\x80";
        b += "\xe4\xb8\x81";
    }
    std::string error;
    check(hash::encodeFrameValue(env, bytes) && bytes.size() == editor::author::kMaxAuthorBytes &&
          editor::author::validateAuthorEnvelope(env, error), "G11-06 JSON vector at encoded limit");
    record.findKeyMut("name")->strVal += 'X';
    check(!editor::author::validateAuthorEnvelope(env, error), "G11-06 JSON vector one byte over limit");
}

} // namespace frame::tests

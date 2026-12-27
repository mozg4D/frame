#pragma once

#include "editor/author_contract.hpp"
#include "editor/frame_ai_internal.hpp"

namespace frame::tests {

template<class Check>
void authorJsonNumbers(Check check) {
    using namespace editor::ai_detail;
    auto wire = [](std::string_view json) {
        MiniJson value;
        std::vector<u8> bytes;
        if (parseMiniJsonValue(json, value)) hash::encodeFrameValue(jsonFrameValue(value, JsonNumbers::Author), bytes);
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
    MiniJson plugin;
    std::vector<u8> bytes;
    check(parseMiniJsonValue(R"({"v":[1,2,3]})", plugin) && hash::encodeFrameValue(jsonFrameValue(plugin), bytes) &&
          bytes.size() == 31 && bytes[5] == 13, "Plugin defaults retain Double elements");

    // Input, an API reply and a HASH record must use the same first-seen
    // string indices. Keep the caller's opaque keys and signed zero verbatim.
    MiniJson raw;
    if (!parseMiniJsonValue(R"([{"refs":[],"revision":0,"id":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",)"
                            R"("name":"Test","kind":"opaque","payload":{"format":"x","version":1,)"
                            R"("data":{"z":-0,"a":1}}}])", raw)) {
        check(false, "G11-06 parse unordered record");
        return;
    }
    auto rows = jsonFrameValue(raw, JsonNumbers::Author);
    editor::author::orderAuthorRecordFields(rows);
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
    check(hash::encodeFrameValue(editor::author::authorEnvelopeFields(stored, std::move(rows)), bytes) &&
          bytes == expected, "G11-06 stored author fields match Web request bytes");

    // Production Web codec size is exactly 4 MiB. Populate the text after
    // parsing so the test does not retain large raw JSON substrings at every level.
    std::string json = R"({"version":1,"revision":1,"records":[{"id":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",)"
                       R"("revision":0,"name":"CodecXXXX","kind":"opaque","refs":[],)"
                       R"("payload":{"format":"test.fmt","version":1,"data":{"a":"","b":"","v":[0)";
    for (size_t i = 1; i < 10000; ++i) json += ",0";
    json += "]}}}]}";
    MiniJson parsed;
    if (!parseMiniJsonValue(json, parsed)) {
        check(false, "G11-06 parse author JSON");
        return;
    }
    auto env = jsonFrameValue(parsed, JsonNumbers::Author);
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

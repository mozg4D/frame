#pragma once

#include "core/expansion_budget.hpp"

#include "core/frame_value.hpp"

namespace frame::tests {

template<class Check>
void frameValueRoundTrip(Check check) {
    using hash::FrameValue;
    using Kind = FrameValue::Kind;
    auto roundTrip = [](const FrameValue& source) {
        std::vector<u8> wire, again;
        FrameValue decoded;
        return hash::encodeFrameValue(source, wire) && hash::decodeFrameValue(wire, decoded) &&
               hash::encodeFrameValue(decoded, again) && again == wire && hash::decodeFrameValue(again, decoded);
    };

    FrameValue values;
    values.kind = Kind::Array;
    values.arrayVal.resize(256);
    for (auto& item : values.arrayVal) item.kind = Kind::String;
    check(roundTrip(values), "G11-01 repeated empty strings");
    for (auto& item : values.arrayVal) item.strVal.assign(4096, 'x');
    check(roundTrip(values), "G11-01 repeated ASCII via tag 8");
    // A repeated object key is needed for validation even when most of the
    // preceding text is still deferred. Values must survive growth of the table.
    FrameValue row;
    row.kind = Kind::Object;
    row.objectVal.emplace_back("label", values.arrayVal.front());
    FrameValue nested;
    nested.kind = Kind::Array;
    nested.arrayVal.assign(256, row);
    nested.arrayVal.back().objectVal.emplace_back("other", FrameValue{});
    check(roundTrip(nested), "G11-01 nested keys and repeated values");
    {
        auto source = FrameValue::makeArray();
        auto document = FrameValue::makeObject();
        document.objectVal.emplace_back("key", FrameValue::makeString("label"));
        document.objectVal.emplace_back("rows", FrameValue::makeArray());
        for (int i = 0; i < 96; ++i) {
            auto record = FrameValue::makeObject();
            if (i % 3) record.objectVal.emplace_back("label", FrameValue::makeString(
                i % 2 ? std::string("\xed\xa0\x80") : std::string(40, 'x') + std::to_string(i)));
            if (i % 4) record.objectVal.emplace_back("key", FrameValue::makeString(i % 2 ? "label" : ""));
            if (i % 5) record.objectVal.emplace_back("params", FrameValue::makeObject());
            record.objectVal.emplace_back("value", i % 2 ? FrameValue::makeInt(0) : FrameValue::makeNumber(-0.0));
            source.arrayVal.push_back(std::move(record));
        }
        auto materialized = document;
        materialized.objectVal.back().second = source;
        const hash::FrameValueRows borrowed{document.findKey("rows"), source.arrayVal.size(),
            [&](size_t i, FrameValue& slot) { slot = source.arrayVal[i]; }};
        std::vector<u8> complete, projected;
        check(hash::encodeFrameValue(materialized, complete) && hash::encodeFrameValueRows(document, borrowed, projected) &&
              projected == complete && document.findKey("rows")->arrayVal.empty(),
              "Projected FrameValue rows preserve order, aliases, empty and absent fields and exact wire tags");
    }
    std::vector<u8> corrupt;
    FrameValue invalid;
    nested.arrayVal.back().objectVal.emplace_back("label", FrameValue{});
    check(!hash::encodeFrameValue(nested, corrupt) || !hash::decodeFrameValue(corrupt, invalid),
          "G11-01 reject duplicate key after tag 8 expansion");
    // A tag 12 key and a tag 7 value become the next value and key.
    const std::vector<u8> sharedText{10, 2, 12, 1, 0, 0xd8, 7, 0, 8, 1, 8, 0};
    FrameValue swapped;
    check(hash::decodeFrameValue(sharedText, swapped) && swapped.objectVal.size() == 2 &&
          swapped.objectVal[0].first == "\xed\xa0\x80" && swapped.objectVal[1].first.empty() &&
          swapped.objectVal[1].second.strVal == swapped.objectVal[0].first &&
          hash::encodeFrameValue(swapped, corrupt) && corrupt == sharedText,
          "G11-01 interning crosses keys and values without changing string tags");
    for (size_t i = 0; i < values.arrayVal.size(); ++i) {
        const auto id = std::to_string(i);
        values.arrayVal[i].strVal.replace(0, id.size(), id);
    }
    check(roundTrip(values), "G11-01 distinct ASCII of the same length");

    // Two near-limit UTF-16 payloads can share one string table in a replace request.
    std::string cjk;
    for (size_t i = 0; i < 8180; ++i) cjk += "\xe4\xb8\x80";
    for (auto& item : values.arrayVal) item.strVal = cjk;
    check(roundTrip(values), "G11-06 repeated Unicode near 4 MiB of UTF-16");
    FrameValue request;
    request.kind = Kind::Object;
    request.objectVal.emplace_back("previous", values);
    request.objectVal.emplace_back("records", std::move(values));
    check(roundTrip(request), "G11-06 nested previous and next values share tag 8 references");

    // Interleaved values must share the same expansion budget.
    std::vector<u8> excess{9, 0x80, 0x20, 7, 0x80, 0x20};
    excess.insert(excess.end(), 4096, static_cast<u8>('A'));
    excess.insert(excess.end(), {7, 0x80, 0x20});
    excess.insert(excess.end(), 4096, static_cast<u8>('B'));
    for (size_t i = 2; i < 4096; ++i) excess.insert(excess.end(), {8, static_cast<u8>(i % 2)});
    ExpansionBudget combined{16u << 20};
    check(!hash::decodeFrameValue(excess, invalid, combined) && combined.remaining == (16u << 20),
          "G11-06 retain C-172 protection across distinct tag 8 indices");
    combined = ExpansionBudget{20u << 20};
    check(hash::decodeFrameValue(excess, invalid, combined) && invalid.arrayVal.size() == 4096 &&
          invalid.arrayVal.back().strVal == invalid.arrayVal[1].strVal && combined.remaining <= (4u << 20),
          "G11-06 account for every reference and admit the full record with enough space");

    // Unsigned magnitude is n for tag 4 and -n - 1 for tag 5.
    FrameValue integer;
    integer.kind = Kind::Int;
    constexpr i64 limit = 1ll << 53;
    for (const i64 value : {limit - 1, -limit}) {
        integer.intVal = value;
        check(roundTrip(integer), "C-290 retain the largest readable FrameValue magnitudes");
    }
    for (const i64 value : {limit, -limit - 1}) {
        integer.intVal = value;
        check(!hash::encodeFrameValue(integer, corrupt), "C-290 never emit an unreadable FrameValue varint");
    }

    // Re-encoding Web vectors as individually tagged items can push valid
    // envelopes over the encoded-byte limit. Check the precise Web payloads.
    auto sameWire = [](const std::vector<u8>& wire) {
        FrameValue decoded;
        std::vector<u8> encoded;
        return hash::decodeFrameValue(wire, decoded) && hash::encodeFrameValue(decoded, encoded) && encoded == wire;
    };
    check(sameWire({13, 3, 0, 0, 0, 0, 0, 0, 0, 128, 0, 0, 0, 0, 0, 0, 208, 63, 0, 0, 0, 0, 0, 0, 240, 63}),
          "FrameValue preserves packed Float64 [-0, 0.25, 1]");
    check(sameWire({14, 3, 255, 255, 255, 255, 15, 0, 254, 255, 255, 255, 15}),
          "FrameValue preserves packed zigzag [INT32_MIN, 0, INT32_MAX]");
    check(sameWire({9, 2, 4, 0, 4, 1}) && sameWire({9, 3, 4, 0, 5, 0, 4, 128, 128, 128, 128, 8}),
          "FrameValue keeps short and wide-integer arrays unpacked");
    check(sameWire({9, 3, 4, 0, 5, 0, 6, 0, 0, 0, 0, 0, 0, 0, 128}),
          "FrameValue preserves element kinds in mixed numeric arrays");

    std::vector<u8> impossible{10, 128, 1};
    impossible.resize(impossible.size() + 128);
    check(!hash::decodeFrameValue(impossible, invalid) && invalid.kind == Kind::Null,
          "FrameValue rejects impossible object counts without a partial tree");
    std::vector<u8> deep;
    for (int i = 0; i < 16384; ++i) deep.insert(deep.end(), {9, 1});
    deep.insert(deep.end(), {9, 0});
    check(sameWire(deep), "FrameValue preserves a deeply nested empty container");
    deep.back() = 1;
    check(!hash::decodeFrameValue(deep, invalid) && invalid.kind == Kind::Null,
          "FrameValue rejects a missing nested child without a partial tree");
    deep.push_back(0);
    check(sameWire(deep), "FrameValue preserves a deeply nested scalar");
    FrameValue bad;
    bad.kind = Kind::Array;
    integer.intVal = limit;
    bad.arrayVal = {FrameValue{}, integer};
    check(!hash::encodeFrameValue(bad, corrupt) && corrupt.empty(), "FrameValue discards incomplete output bytes");
}

} // namespace frame::tests

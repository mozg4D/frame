#include "scene/documentation.hpp"

#include <algorithm>
#include <array>

namespace frame::doc {

Edit replacement(Text current, u32 start, u32 end, Text expected, size_t insertedUnits) {
    if (end < start || end > current.size() || end - start != expected.size() ||
        !std::equal(expected.begin(), expected.end(), current.begin() + start))
        return Edit::Conflict;
    for (const auto i : {start, end})
        if (i && i < current.size() && (current[i - 1] & 0xfc00) == 0xd800 && (current[i] & 0xfc00) == 0xdc00)
            return Edit::Split;
    if (insertedUnits > limit || current.size() - expected.size() > limit - insertedUnits)
        return Edit::TooLong;
    return Edit::Ok;
}

Search search(Text current, Text query) {
    Search result;
    if (query.empty() || query.size() > current.size()) return result;
    // Linear even for a long run of identical characters followed by a mismatch.
    std::vector<u32> prefix(query.size());
    const auto advance = [&](u32 n, u16 c) {
        while (n && c != query[n]) n = prefix[n - 1];
        return n + u32(c == query[n]);
    };
    for (size_t i = 1; i < query.size(); ++i) prefix[i] = advance(prefix[i - 1], query[i]);
    u32 matched = 0;
    for (u32 i = 0; i < current.size(); ++i) {
        matched = advance(matched, current[i]);
        if (matched != query.size()) continue;
        if (result.starts.size() == 1000u) {
            result.truncated = true;
            break;
        }
        result.starts.push_back(i + 1 - matched);
        matched = 0;
    }
    return result;
}

template<class View>
static std::vector<Reference> referencesIn(View text) {
    std::vector<Reference> out;
    constexpr std::string_view label = "object:";
    const auto space = [](auto c) { return c == ' ' || c == '\t'; };
    u32 line = 0;
    for (u32 pos = 0; pos < text.size();) {
        ++line;
        u32 begin = pos;
        while (pos < text.size() && text[pos] != '\n') ++pos;
        u32 end = pos++;
        if (begin < end && text[end - 1] == '\r') --end;
        while (begin < end && space(text[begin])) ++begin;
        if (end - begin < label.size() ||
            !std::equal(label.begin(), label.end(), text.begin() + begin, [](char a, auto b) {
                return a == (b >= 'A' && b <= 'Z' ? b + 'a' - 'A' : b);
            })) continue;
        begin += static_cast<u32>(label.size());
        while (begin < end && space(text[begin])) ++begin;
        while (begin < end && space(text[end - 1])) --end;
        std::optional<Guid128> id;
        if (end - begin == 32u) {
            std::array<char, 32> hex;
            for (u32 i = 0; i < 32u; ++i) {
                const auto c = static_cast<u16>(text[begin + i]);
                hex[i] = c < 128u ? static_cast<char>(c) : '?';
            }
            id = Guid128::fromHex({hex.data(), hex.size()});
        }
        out.push_back({line, begin, end, id});
    }
    return out;
}

std::vector<Reference> references(Text text) { return referencesIn(text); }
std::vector<Reference> references(std::string_view text) { return referencesIn(text); }

const char* referenceStatus(bool valid, size_t owners) {
    if (!valid) return "invalid";
    if (!owners) return "missing";
    return owners == 1 ? "present" : "ambiguous";
}

Append admission(size_t currentUnits, size_t incomingUnits) {
    if (incomingUnits > limit || currentUnits > limit) return Append::Reject;
    if (!incomingUnits) return Append::Skip;
    if (!currentUnits) return Append::First;
    return currentUnits + divider.size() + incomingUnits <= limit ? Append::Join : Append::Reject;
}

} // namespace frame::doc

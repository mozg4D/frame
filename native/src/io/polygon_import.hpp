#pragma once

#include "core/math.hpp"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace frame::io {

// Line views live until next(). Ordinary lines borrow the input, only
// continued lines need a temporary joined string.
struct WavefrontReader {
    explicit WavefrontReader(std::string_view text) : remaining(text) {
        if (text.starts_with("\xef\xbb\xbf")) remaining.remove_prefix(3);
    }
    bool next();
    std::string_view library() const;
    std::string_view mapPath() const;
    std::string_view line, key, value;
private:
    std::string_view remaining;
    std::string joined;
};

// Resolve a companion relative to the OBJ root, including a texture
// relative to the MTL that declares it. Empty means no granted path.
std::string wavefrontAssetPath(std::string_view raw, std::string_view library = {});

struct PolygonInput {
    struct Name { size_t offset, length; };
    struct Range { u32 start, count; Name material; };
    struct Group { u32 first; std::string name; bool hasUv = false; };

    std::vector<Vec3f> positions;
    std::vector<u32> indices;
    std::vector<Vec2f> uv;
    std::string names;
    std::vector<Name> libraries;
    std::vector<Range> ranges;
    std::vector<Group> groups;

    std::string_view text(Name ref) const { return std::string_view(names).substr(ref.offset, ref.length); }
};

// Return corner indices in the polygon. A null index block means contiguous input.
bool triangulatePolygon3D(const Vec3f* vertices, const u32* polygon, size_t count, std::vector<u32>& triangles);

// Parse once, scaling source units before the final Float32 conversion.
// UVs are per corner. OBJ material ranges count triangles and groups start at a corner.
using PolygonReader = bool(std::span<const u8>, double, PolygonInput&, std::string*);
PolygonReader parsePly;
PolygonReader parseVtk;
PolygonReader parseObj;

} // namespace frame::io

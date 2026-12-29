#pragma once

#include "core/math.hpp"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace frame::io {

struct PolygonInput {
    struct Name { u32 offset, length; };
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

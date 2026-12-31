#pragma once

#include "core/math.hpp"
#include "io/gzip_codec.hpp"
#include "io/web_io.hpp"

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace frame::io {

struct ThreeMfNode {
    std::string name;
    u32 parent = UINT32_MAX;
};
struct ThreeMfPart {
    u32 owner = 0, vertices = 0, triangles = 0, material = 0;
    bool surface = false;
    Mat4d world{};
};

// One XML and ZIP writer for native occurrences and streamed GPU readbacks.
// The caller may drain the output after every call. No mesh is retained.
class ThreeMfWriter {
public:
    bool begin(std::span<const ThreeMfMaterial> materials, std::span<const ThreeMfNode> nodes,
               std::vector<ThreeMfPart> parts, f64 scaleToMm, std::vector<u8>& out);
    bool vertices(std::span<const Vec3f> positions, std::vector<u8>& out);
    bool triangles(std::span<const u32> indices, std::span<const u32> materials, std::vector<u8>& out);
    bool finish(std::vector<u8>& out);

private:
    struct Entry {
        std::string_view name;
        u64 offset = 0, packed = 0, raw = 0;
        u32 crc = 0;
        bool wide = false;
    };
    std::array<Entry, 3> entries_{{{"[Content_Types].xml"}, {"_rels/.rels"}, {"3D/3dmodel.model"}}};
    std::vector<ThreeMfPart> parts_;
    std::vector<std::string> names_;
    std::string xml_, suffix_;
    DeflateStream stream_;
    f64 scale_ = 1;
    u64 cursor_ = 0;
    size_t part_ = 0;
    u32 vertex_ = 0, face_ = 0, colors_ = 0;
    bool flip_ = false;

    bool hierarchy(std::span<const ThreeMfNode> nodes);
    void localHeader(Entry& entry, std::vector<u8>& out);
    bool block(Entry& entry, std::string_view text, bool last, std::vector<u8>& out);
    bool flush(std::vector<u8>& out);
};
} // namespace frame::io

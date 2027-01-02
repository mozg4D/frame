#include "io/three_mf_writer.hpp"
#include "core/expansion_budget.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>

namespace frame::io {
namespace {

constexpr std::string_view kTypes =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
    "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
    "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
    "<Default Extension=\"model\" ContentType=\"application/vnd.ms-package.3dmanufacturing-3dmodel+xml\"/>"
    "</Types>";
constexpr std::string_view kRelations =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
    "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
    "<Relationship Target=\"/3D/3dmodel.model\" Id=\"rel0\" Type=\"http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel\"/>"
    "</Relationships>";

void put16(std::vector<u8>& out, u16 n) {
    out.push_back(static_cast<u8>(n));
    out.push_back(static_cast<u8>(n >> 8));
}
void put32(std::vector<u8>& out, u32 n) {
    put16(out, static_cast<u16>(n));
    put16(out, static_cast<u16>(n >> 16));
}
void put64(std::vector<u8>& out, u64 n) {
    put32(out, static_cast<u32>(n));
    put32(out, static_cast<u32>(n >> 32));
}

void number(std::string& text, u32 n) {
    char buf[10];
    text.append(buf, std::to_chars(buf, buf + sizeof(buf), n).ptr);
}
void coordinate(std::string& text, f64 value) {
    char buf[32];
    text.append(buf, std::to_chars(buf, buf + sizeof(buf), value, std::chars_format::general).ptr);
}
bool isIdentityMat4(const Mat4d& m) noexcept {
    static constexpr f64 kI[16] = {
        1, 0, 0, 0,  0, 1, 0, 0,  0, 0, 1, 0,  0, 0, 0, 1
    };
    for (int i = 0; i < 16; ++i) if (m.m[i] != kI[i]) return false;
    return true;
}
void escape(std::string& text, std::string_view value) {
    for (char c : value) {
        switch (c) {
        case '&': text += "&amp;"; break;
        case '<': text += "&lt;"; break;
        case '>': text += "&gt;"; break;
        case '"': text += "&quot;"; break;
        case '\n': text += "&#10;"; break;
        case '\r': text += "&#13;"; break;
        case '\t': text += "&#9;"; break;
        default: text += static_cast<u8>(c) < 32 ? '_' : c; break;
        }
    }
}

} // namespace

// The local header precedes the input stream. Its sizes and CRC follow
// the last compressed block in a ZIP data descriptor.
void ThreeMfWriter::localHeader(Entry& entry, std::vector<u8>& out) {
    const size_t start = out.size();
    entry.offset = cursor_;
    put32(out, 0x04034b50);
    put16(out, entry.wide ? 45 : 20);
    put16(out, 0x0808); // UTF-8, data descriptor
    put16(out, 8);
    put16(out, 0);
    put16(out, 33); // 1980-01-01
    put32(out, 0);
    put32(out, entry.wide ? UINT32_MAX : 0);
    put32(out, entry.wide ? UINT32_MAX : 0);
    put16(out, static_cast<u16>(entry.name.size()));
    put16(out, entry.wide ? 20 : 0);
    out.insert(out.end(), entry.name.begin(), entry.name.end());
    if (entry.wide) {
        put16(out, 1);
        put16(out, 16);
        put64(out, 0);
        put64(out, 0);
    }
    cursor_ += out.size() - start;
    stream_ = {};
}

bool ThreeMfWriter::block(Entry& entry, std::string_view text, bool last, std::vector<u8>& out) {
    const size_t start = out.size();
    stream_.append({reinterpret_cast<const u8*>(text.data()), text.size()}, last, out);
    entry.raw += text.size();
    entry.packed += out.size() - start;
    if (last) {
        entry.crc = stream_.checksum();
        put32(out, 0x08074b50);
        put32(out, entry.crc);
        if (entry.wide) {
            put64(out, entry.packed);
            put64(out, entry.raw);
        } else {
            if (entry.packed >= UINT32_MAX || entry.raw >= UINT32_MAX) return false;
            put32(out, static_cast<u32>(entry.packed));
            put32(out, static_cast<u32>(entry.raw));
        }
    }
    cursor_ += out.size() - start;
    return true;
}

bool ThreeMfWriter::flush(std::vector<u8>& out) {
    // Keep XML staging independent of the number of model vertices.
    if (xml_.size() < 128u * 1024u) return true;
    if (!block(entries_[2], xml_, false, out)) return false;
    xml_.clear();
    return true;
}

bool ThreeMfWriter::hierarchy(std::span<const ThreeMfNode> nodes) {
    struct Group {
        std::vector<u32> meshes, children;
        u32 id = 0;
        u8 state = 0;
    };
    if (nodes.size() > UINT32_MAX || u64(nodes.size()) * sizeof(Group) > ExpansionBudget::remainingBytes()) return false;
    std::vector<Group> groups(nodes.size());
    std::vector<u32> roots, trail;
    names_.reserve(parts_.size());

    // Visit only ancestors of visible occurrences. Preserve the first
    // appearance of each child and reject parent cycles before publishing.
    for (size_t i = 0; i < parts_.size(); ++i) {
        const auto& part = parts_[i];
        if (!part.vertices || !part.triangles || part.material >= colors_ || part.owner >= nodes.size()) return false;
        u32 owner = part.owner;
        while (owner != UINT32_MAX) {
            if (owner >= nodes.size() || groups[owner].state == 1) return false;
            if (groups[owner].state == 2) break;
            groups[owner].state = 1;
            trail.push_back(owner);
            owner = nodes[owner].parent;
        }
        while (!trail.empty()) {
            const u32 child = trail.back();
            trail.pop_back();
            groups[child].state = 2;
            (owner == UINT32_MAX ? roots : groups[owner].children).push_back(child);
            owner = child;
        }
        groups[owner].meshes.push_back(static_cast<u32>(i + 2));
        const auto& name = nodes[owner].name;
        escape(names_.emplace_back(), name.empty() ? std::string_view("Mesh") : std::string_view(name));
    }

    u32 next = static_cast<u32>(parts_.size() + 2);
    trail.assign(roots.rbegin(), roots.rend());
    while (!trail.empty()) {
        const u32 key = trail.back();
        auto& group = groups[key];
        if (group.state == 2) {
            group.state = 3;
            trail.insert(trail.end(), group.children.rbegin(), group.children.rend());
            continue;
        }
        trail.pop_back();
        if (group.children.empty() && group.meshes.size() == 1) {
            group.id = group.meshes.front();
            continue;
        }
        if (next > INT32_MAX) return false; // 3MF resource IDs are positive xsd:int.
        group.id = next++;
        suffix_ += "<object id=\""; number(suffix_, group.id);
        suffix_ += "\" name=\"";
        const auto& name = nodes[key].name;
        escape(suffix_, name.empty() ? std::string_view("Group") : std::string_view(name));
        suffix_ += "\" type=\"model\"><components>";
        auto component = [&](u32 id) {
            suffix_ += "<component objectid=\""; number(suffix_, id); suffix_ += "\"/>";
        };
        for (u32 id : group.meshes) component(id);
        for (u32 child : group.children) component(groups[child].id);
        suffix_ += "</components></object>";
    }
    suffix_ += "</resources><build>";
    for (u32 key : roots) {
        suffix_ += "<item objectid=\""; number(suffix_, groups[key].id); suffix_ += "\"/>";
    }
    suffix_ += "</build></model>";
    return true;
}

bool ThreeMfWriter::begin(std::span<const ThreeMfMaterial> materials, std::span<const ThreeMfNode> nodes,
                          std::vector<ThreeMfPart> parts, f64 scaleToMm, std::vector<u8>& out) {
    if (cursor_ || parts.empty() || parts.size() > INT32_MAX - 1 || materials.empty() ||
        materials.size() > INT32_MAX || !(scaleToMm > 0) || !std::isfinite(scaleToMm)) return false;
    parts_ = std::move(parts);
    colors_ = static_cast<u32>(materials.size());
    scale_ = scaleToMm;
    if (!hierarchy(nodes)) return false;
    xml_ = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
           "<model unit=\"millimeter\" xml:lang=\"en-US\" xmlns=\"http://schemas.microsoft.com/3dmanufacturing/core/2015/02\">"
           "<resources><basematerials id=\"1\">";
    constexpr char hex[] = "0123456789ABCDEF";
    for (const auto& m : materials) {
        xml_ += "<base name=\"";
        escape(xml_, m.name);
        xml_ += "\" displaycolor=\"#";
        for (int shift = 0; shift < 32; shift += 8) {
            const u8 c = static_cast<u8>(m.rgba8 >> shift);
            xml_ += hex[c >> 4];
            xml_ += hex[c & 15];
        }
        xml_ += "\"/>";
    }
    xml_ += "</basematerials>";

    // Choose ZIP64 before the first local model header when even a
    // worst-case decimal serialization could outgrow its 32-bit fields.
    u64 upper = u64(xml_.size()) + suffix_.size();
    for (size_t i = 0; i < parts_.size() && upper < UINT32_MAX; ++i) {
        const auto& part = parts_[i];
        upper += 256 + names_[i].size() + 128 * (u64(part.vertices) + part.triangles);
    }
    entries_[2].wide = upper >= UINT32_MAX / 2;
    localHeader(entries_[0], out);
    if (!block(entries_[0], kTypes, true, out)) return false;
    localHeader(entries_[1], out);
    if (!block(entries_[1], kRelations, true, out)) return false;
    localHeader(entries_[2], out);
    return flush(out);
}

bool ThreeMfWriter::vertices(std::span<const Vec3f> positions, std::vector<u8>& out) {
    if (part_ >= parts_.size() || positions.empty()) return false;
    const auto& part = parts_[part_];
    if (positions.size() > part.vertices - vertex_) return false;
    if (!vertex_) {
        flip_ = part.world.determinant3x3() < 0;
        xml_ += "<object id=\""; number(xml_, static_cast<u32>(part_ + 2));
        xml_ += "\" name=\""; xml_ += names_[part_];
        xml_ += part.surface ? "\" type=\"surface\"" : "\" type=\"model\"";
        xml_ += " pid=\"1\" pindex=\""; number(xml_, part.material);
        xml_ += "\"><mesh><vertices>";
    }
    constexpr f64 max = std::numeric_limits<f32>::max();
    const bool identity = (scale_ == 1.0) && isIdentityMat4(part.world);
    for (const auto& p : positions) {
        const Vec3d q = identity ? Vec3d{p.x, p.y, p.z} : (part.world.transformPoint({p.x, p.y, p.z}) * scale_);
        if (!(std::abs(q.x) <= max && std::abs(q.y) <= max && std::abs(q.z) <= max)) return false;
        xml_ += "<vertex x=\""; coordinate(xml_, q.x);
        xml_ += "\" y=\""; coordinate(xml_, -q.z);
        xml_ += "\" z=\""; coordinate(xml_, q.y);
        xml_ += "\"/>";
        if (!flush(out)) return false;
    }
    vertex_ += static_cast<u32>(positions.size());
    if (vertex_ == part.vertices) xml_ += "</vertices><triangles>";
    return true;
}

bool ThreeMfWriter::triangles(std::span<const u32> indices, std::span<const u32> materials,
                              std::vector<u8>& out) {
    if (part_ >= parts_.size() || indices.empty() || indices.size() % 3) return false;
    const auto& part = parts_[part_];
    if (vertex_ != part.vertices || indices.size() / 3 > part.triangles - face_ ||
        (!materials.empty() && materials.size() != indices.size() / 3)) return false;
    for (size_t i = 0; i < indices.size(); i += 3) {
        const u32 a = indices[i], b = indices[i + (flip_ ? 2 : 1)], c = indices[i + (flip_ ? 1 : 2)];
        const u32 color = materials.empty() ? part.material : materials[i / 3];
        if (std::max({a, b, c}) >= vertex_ || color >= colors_) return false;
        xml_ += "<triangle v1=\""; number(xml_, a);
        xml_ += "\" v2=\""; number(xml_, b);
        xml_ += "\" v3=\""; number(xml_, c);
        xml_ += "\" p1=\""; number(xml_, color);
        xml_ += "\"/>";
        if (!flush(out)) return false;
    }
    face_ += static_cast<u32>(indices.size() / 3);
    if (face_ == part.triangles) {
        xml_ += "</triangles></mesh></object>";
        ++part_;
        vertex_ = face_ = 0;
    }
    return true;
}

bool ThreeMfWriter::finish(std::vector<u8>& out) {
    if (parts_.empty() || part_ != parts_.size()) return false;
    xml_ += suffix_;
    if (!block(entries_[2], xml_, true, out)) return false;
    const size_t start = out.size();
    for (const auto& entry : entries_) {
        put32(out, 0x02014b50);
        put16(out, entry.wide ? 45 : 20);
        put16(out, entry.wide ? 45 : 20);
        put16(out, 0x0808);
        put16(out, 8);
        put16(out, 0);
        put16(out, 33);
        put32(out, entry.crc);
        put32(out, entry.wide ? UINT32_MAX : static_cast<u32>(entry.packed));
        put32(out, entry.wide ? UINT32_MAX : static_cast<u32>(entry.raw));
        put16(out, static_cast<u16>(entry.name.size()));
        put16(out, entry.wide ? 20 : 0);
        put16(out, 0);
        put16(out, 0);
        put16(out, 0);
        put32(out, 0);
        put32(out, static_cast<u32>(entry.offset)); // All three headers precede the mesh payload.
        out.insert(out.end(), entry.name.begin(), entry.name.end());
        if (entry.wide) {
            put16(out, 1);
            put16(out, 16);
            put64(out, entry.raw);
            put64(out, entry.packed);
        }
    }
    const u64 directorySize = out.size() - start;
    const bool wide = entries_[2].wide || cursor_ >= UINT32_MAX;
    if (wide) {
        put32(out, 0x06064b50);
        put64(out, 44);
        put16(out, 45);
        put16(out, 45);
        put32(out, 0); put32(out, 0);
        put64(out, entries_.size()); put64(out, entries_.size());
        put64(out, directorySize); put64(out, cursor_);
        put32(out, 0x07064b50);
        put32(out, 0); put64(out, cursor_ + directorySize); put32(out, 1);
    }
    put32(out, 0x06054b50);
    put16(out, 0); put16(out, 0);
    put16(out, static_cast<u16>(entries_.size())); put16(out, static_cast<u16>(entries_.size()));
    put32(out, static_cast<u32>(directorySize));
    put32(out, wide ? UINT32_MAX : static_cast<u32>(cursor_));
    put16(out, 0);
    parts_.clear();
    return true;
}

} // namespace frame::io

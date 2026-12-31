#include "io/field_reader.hpp"
#include "io/polygon_import.hpp"
#include "io/file_policy.hpp"
#include "io/uri.hpp"
#include "geometry/planar_triangulation.hpp"
#include "core/expansion_budget.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <charconv>
#include <unordered_map>
#include <cstring>
#include <limits>
#include <numeric>
#include <utility>

namespace frame::io {

bool triangulatePolygon3D(const Vec3f* verts, const uint32_t* polyIds, size_t polyLen,
                          std::vector<uint32_t>& outLocalTris) {
    outLocalTris.clear();
    if (polyLen < 3u || polyLen > UINT32_MAX || polyLen - 2u > outLocalTris.max_size() / 3u) return false;
    if (polyLen == 3u) {
        outLocalTris.push_back(0u);
        outLocalTris.push_back(1u);
        outLocalTris.push_back(2u);
        return true;
    }

    auto point = [&](size_t i) {
        const auto& v = verts[polyIds ? polyIds[i] : i];
        return Vec3d{v.x, v.y, v.z};
    };
    // A warped polygon can fold across itself when a coordinate is simply
    // dropped. Project onto the mean turning plane first. Weight larger rings by
    // exterior angle so subdividing a straight side cannot bias the plane.
    Vec3d normal{};
    {
        Vec3d prev = point(0) - point(polyLen - 1);
        for (size_t i = 0; i < polyLen; ++i) {
            const Vec3d edge = point(i + 1 < polyLen ? i + 1 : 0) - point(i);
            const Vec3d turn = cross(prev, edge);
            const double len = std::sqrt(dot(turn, turn));
            if (len > 0) normal = normal + turn * ((polyLen == 4 ? 1.0 : std::atan2(len, dot(prev, edge))) / len);
            prev = edge;
        }
    }
    const double square = dot(normal, normal);
    if (!std::isfinite(square) || square == 0) return false;
    const Vec3d origin = point(0);
    auto flatten = [&](size_t i) {
        const Vec3d v = point(i) - origin;
        return v - normal * (dot(v, normal) / square);
    };
    const auto project = planar::projection(polyLen, flatten);
    if (!project) return false;
    std::vector<Vec2d> points;
    points.reserve(polyLen);
    std::vector<u32> corners, ends;
    // OBJ can encode holes in one face by walking a bridge twice, once
    // in each direction. Cut at repeated vertex IDs, discarding only
    // two-edge bridge walks, and retain each original UV corner index.
    if (polyIds && polyLen >= 8) {
        std::unordered_map<u32, size_t> active;
        std::vector<u32> stack;
        for (size_t i = 0; i <= polyLen; ++i) {
            const u32 id = polyIds[i == polyLen ? 0 : i];
            const auto [it, inserted] = active.emplace(id, stack.size());
            if (!inserted) {
                const size_t first = it->second;
                if (stack.size() - first >= 3) {
                    corners.insert(corners.end(), stack.begin() + first, stack.end());
                    ends.push_back(static_cast<u32>(corners.size()));
                }
                while (stack.size() > first + 1) {
                    active.erase(polyIds[stack.back()]);
                    stack.pop_back();
                }
                stack.pop_back();
            }
            if (i < polyLen) stack.push_back(static_cast<u32>(i));
        }
        if (corners.empty() || !stack.empty()) return false;
        for (u32 i : corners) points.push_back((*project)(flatten(i)));
    } else {
        for (size_t i = 0; i < polyLen; ++i) points.push_back((*project)(flatten(i)));
    }
    if (!planar::triangulate(points, ends, outLocalTris)) return false;
    if (!corners.empty()) for (u32& i : outLocalTris) i = corners[i];
    return true;
}

// =============================================================================
namespace {
// =============================================================================

inline bool parseStrictInt64(const char* ptr, size_t len, int64_t& out) {
    if (!len) return false;
    const char* end = ptr + len;
    if (*ptr == '+' && (++ptr == end || *ptr == '-')) return false;
    const auto result = std::from_chars(ptr, end, out);
    return result.ec == std::errc{} && result.ptr == end;
}

inline std::string_view trimWS(std::string_view s) {
    size_t a = 0, b = s.size();
    while (a < b && static_cast<unsigned char>(s[a]) <= 32u) ++a;
    while (b > a && static_cast<unsigned char>(s[b - 1u]) <= 32u) --b;
    return s.substr(a, b - a);
}

inline void splitWS(std::string_view s, std::vector<std::string_view>& out) {
    out.clear();
    size_t i = 0, n = s.size();
    while (i < n) {
        while (i < n && static_cast<unsigned char>(s[i]) <= 32u) ++i;
        if (i >= n) break;
        const size_t start = i;
        while (i < n && static_cast<unsigned char>(s[i]) > 32u) ++i;
        out.push_back(s.substr(start, i - start));
    }
}

enum class ScalarType : uint8_t {
    Invalid = 0,
    I8, U8, I16, U16, I32, U32, I64, U64, F32, F64
};

struct ScalarSpec {
    ScalarType type = ScalarType::Invalid;
    uint8_t bytes = 0;
    bool isFloat = false;
    bool isUnsigned = false;
    double minVal = 0.0;
    double maxVal = 0.0;
};

ScalarSpec parsePlyScalarType(std::string_view s) {
    if (s == "char" || s == "int8")      return {ScalarType::I8,  1, false, false, -128.0, 127.0};
    if (s == "uchar" || s == "uint8")    return {ScalarType::U8,  1, false, true,  0.0, 255.0};
    if (s == "short" || s == "int16")    return {ScalarType::I16, 2, false, false, -32768.0, 32767.0};
    if (s == "ushort" || s == "uint16")  return {ScalarType::U16, 2, false, true,  0.0, 65535.0};
    if (s == "int" || s == "int32")      return {ScalarType::I32, 4, false, false, -2147483648.0, 2147483647.0};
    if (s == "uint" || s == "uint32")    return {ScalarType::U32, 4, false, true,  0.0, 4294967295.0};
    if (s == "float" || s == "float32")  return {ScalarType::F32, 4, true,  false, 0.0, 0.0};
    if (s == "double" || s == "float64") return {ScalarType::F64, 8, true,  false, 0.0, 0.0};
    return {};
}

ScalarSpec parseVtkScalarType(std::string_view s) {
    if (s == "float")          return {ScalarType::F32, 4, true,  false, 0.0, 0.0};
    if (s == "double")         return {ScalarType::F64, 8, true,  false, 0.0, 0.0};
    if (s == "int" || s == "vtktypeint32") return {ScalarType::I32, 4, false, false, -2147483648.0, 2147483647.0};
    if (s == "unsigned_int")   return {ScalarType::U32, 4, false, true,  0.0, 4294967295.0};
    if (s == "short")          return {ScalarType::I16, 2, false, false, -32768.0, 32767.0};
    if (s == "unsigned_short") return {ScalarType::U16, 2, false, true,  0.0, 65535.0};
    if (s == "char")           return {ScalarType::I8,  1, false, false, -128.0, 127.0};
    if (s == "unsigned_char")  return {ScalarType::U8,  1, false, true,  0.0, 255.0};
    if (s == "vtktypeint64")   return {ScalarType::I64, 8, false, false, -9007199254740991.0, 9007199254740991.0};
    if (s == "vtktypeuint64")  return {ScalarType::U64, 8, false, true,  0.0, 9007199254740991.0};
    return {};
}

inline bool readBinaryScalar(const uint8_t* data, size_t len, size_t& offset, const ScalarSpec& spec, bool le, double& out) {
    if (spec.bytes > len - offset) return false;
    const uint8_t* p = data + offset;
    offset += spec.bytes;
    switch (spec.type) {
    case ScalarType::I8:  out = static_cast<double>(static_cast<int8_t>(p[0])); return true;
    case ScalarType::U8:  out = static_cast<double>(p[0]); return true;
    case ScalarType::I16: out = static_cast<double>(static_cast<int16_t>(loadField<u16>(p, le))); return true;
    case ScalarType::U16: out = static_cast<double>(loadField<u16>(p, le)); return true;
    case ScalarType::I32: out = static_cast<double>(static_cast<int32_t>(loadField<u32>(p, le))); return true;
    case ScalarType::U32: out = static_cast<double>(loadField<u32>(p, le)); return true;
    case ScalarType::I64: {
        const int64_t v = static_cast<int64_t>(loadField<u64>(p, le));
        out = static_cast<double>(v);
        return std::abs(out) <= 9007199254740991.0;
    }
    case ScalarType::U64: {
        const uint64_t v = loadField<u64>(p, le);
        out = static_cast<double>(v);
        return v <= 9007199254740991ull;
    }
    case ScalarType::F32: out = static_cast<double>(loadField<f32>(p, le)); return std::isfinite(out);
    case ScalarType::F64: out = loadField<f64>(p, le); return std::isfinite(out);
    default: return false;
    }
}

inline bool readAsciiToken(const uint8_t* data, size_t len, size_t& at, const char*& ptr, size_t& tlen) {
    while (at < len && data[at] <= 32u) ++at;
    const size_t start = at;
    while (at < len && data[at] > 32u) ++at;
    if (start == at) return false;
    ptr = reinterpret_cast<const char*>(data + start);
    tlen = at - start;
    return true;
}

} // namespace

static bool appendPolygon(PolygonInput& mesh, std::span<const u32> ids, std::vector<u32>& local) {
    if (ids.size() == 3) {
        if (ids[0] != ids[1] && ids[1] != ids[2] && ids[0] != ids[2])
            mesh.indices.insert(mesh.indices.end(), ids.begin(), ids.end());
        return true;
    }
    if (!triangulatePolygon3D(mesh.positions.data(), ids.data(), ids.size(), local)) return false;
    for (u32 corner : local) mesh.indices.push_back(ids[corner]);
    return true;
}

bool parsePly(std::span<const u8> bytes, double scale, PolygonInput& mesh, std::string* error) {
    auto fail = [&](const char* message) { if (error) *error = message; return false; };
    if (bytes.empty() || !std::isfinite(scale) || scale <= 0)
        return fail("Invalid PLY input or scale");
    const auto* dataPtr = bytes.data();
    const size_t byteLen = bytes.size();
    size_t offset = 0u;
    std::vector<std::string_view> headerLines;
    bool foundEnd = false;
    while (offset < byteLen) {
        const void* nl = std::memchr(dataPtr + offset, '\n', byteLen - offset);
        if (!nl) break;
        const size_t end = static_cast<size_t>(static_cast<const uint8_t*>(nl) - dataPtr);
        size_t lineLen = end - offset;
        if (lineLen > 0u && dataPtr[offset + lineLen - 1u] == '\r') --lineLen;
        std::string_view line(reinterpret_cast<const char*>(dataPtr + offset), lineLen);
        headerLines.push_back(line);
        offset = end + 1u;
        if (line == "end_header") { foundEnd = true; break; }
    }
    if (!foundEnd || headerLines.empty()) { return fail("Missing PLY header"); }
    if (headerLines[0] != "ply") { return fail("Invalid PLY signature"); }

    enum class PlyFmt { None, Ascii, BinLE, BinBE } fmt = PlyFmt::None;
    struct PlyProp {
        ScalarSpec type;
        ScalarSpec countType;
        bool isList = false;
        std::string_view name;
        int8_t xyzAxis = -1; // 0=x, 1=y, 2=z (when inside vertex element)
        bool isFaceIndices = false;
    };
    struct PlyElem {
        std::string_view name;
        size_t count = 0u;
        bool isVertex = false;
        bool isFace = false;
        std::vector<PlyProp> props;
    };

    std::vector<PlyElem> elements;
    std::vector<std::string_view> tok;
    for (size_t li = 1; li + 1u < headerLines.size(); ++li) {
        splitWS(trimWS(headerLines[li]), tok);
        if (tok.empty() || tok[0] == "comment" || tok[0] == "obj_info") continue;
        if (tok[0] == "format") {
            if (fmt != PlyFmt::None || tok.size() < 3u || tok[2] != "1.0") {
                return fail("Unsupported PLY format");
            }
            if (tok[1] == "ascii") fmt = PlyFmt::Ascii;
            else if (tok[1] == "binary_little_endian") fmt = PlyFmt::BinLE;
            else if (tok[1] == "binary_big_endian") fmt = PlyFmt::BinBE;
            else { return fail("Unsupported PLY format"); }
        } else if (tok[0] == "element") {
            if (tok.size() < 3u) { return fail("Invalid PLY element count"); }
            int64_t cnt = -1;
            if (!parseStrictInt64(tok[2].data(), tok[2].size(), cnt) || cnt < 0 || static_cast<uint64_t>(cnt) > byteLen) {
                return fail("Invalid PLY element count");
            }
            for (const auto& e : elements) {
                if (e.name == tok[1]) { return fail("Invalid PLY element count"); }
            }
            PlyElem el{};
            el.name = tok[1];
            el.count = static_cast<size_t>(cnt);
            el.isVertex = (el.name == "vertex");
            el.isFace = (el.name == "face");
            elements.push_back(std::move(el));
        } else if (tok[0] == "property") {
            if (elements.empty()) { return fail("PLY property has no element"); }
            auto& cur = elements.back();
            PlyProp pr{};
            if (tok.size() >= 2u && tok[1] == "list") {
                if (tok.size() < 5u) { return fail("Invalid PLY property"); }
                pr.isList = true;
                pr.countType = parsePlyScalarType(tok[2]);
                pr.type = parsePlyScalarType(tok[3]);
                pr.name = tok[4];
                if (pr.countType.type == ScalarType::Invalid || pr.countType.isFloat || pr.type.type == ScalarType::Invalid || pr.name.empty()) {
                    return fail("Invalid PLY property");
                }
            } else {
                if (tok.size() < 3u) { return fail("Invalid PLY property"); }
                pr.type = parsePlyScalarType(tok[1]);
                pr.name = tok[2];
                if (pr.type.type == ScalarType::Invalid || pr.name.empty()) {
                    return fail("Invalid PLY property");
                }
            }
            for (const auto& existing : cur.props) {
                if (existing.name == pr.name) { return fail("Invalid PLY property"); }
            }
            if (cur.isVertex && !pr.isList) {
                if (pr.name == "x") pr.xyzAxis = 0;
                else if (pr.name == "y") pr.xyzAxis = 1;
                else if (pr.name == "z") pr.xyzAxis = 2;
            }
            if (cur.isFace && pr.isList && (pr.name == "vertex_indices" || pr.name == "vertex_index")) {
                pr.isFaceIndices = true;
            }
            cur.props.push_back(pr);
        }
    }

    const PlyElem* ve = nullptr;
    const PlyElem* fe = nullptr;
    for (const auto& e : elements) {
        if (e.isVertex) ve = &e;
        if (e.isFace) fe = &e;
    }
    if (fmt == PlyFmt::None || !ve || !fe || fe->count == 0u) {
        return fail("PLY needs vertices and polygon faces");
    }
    bool hasX = false, hasY = false, hasZ = false;
    for (const auto& p : ve->props) {
        if (p.xyzAxis == 0) hasX = true;
        else if (p.xyzAxis == 1) hasY = true;
        else if (p.xyzAxis == 2) hasZ = true;
    }
    uint32_t faceIdxProps = 0u;
    for (const auto& p : fe->props) if (p.isFaceIndices) ++faceIdxProps;
    if (!hasX || !hasY || !hasZ || faceIdxProps != 1u) {
        return fail("PLY needs vertices and polygon faces");
    }

    const bool ascii = (fmt == PlyFmt::Ascii);
    const bool le = (fmt == PlyFmt::BinLE);
    uint64_t minBytes = 0u;
    for (const auto& e : elements) {
        uint64_t rowMin = 0u;
        for (const auto& p : e.props) {
            rowMin += ascii ? 1u : (p.isList ? p.countType.bytes : p.type.bytes);
        }
        if (rowMin && e.count > (byteLen - offset - minBytes) / rowMin) return fail("Truncated PLY elements");
        minBytes += static_cast<uint64_t>(e.count) * rowMin;
    }
    if (ve->count > UINT32_MAX || ve->count > mesh.positions.max_size() || fe->count > mesh.indices.max_size() / 3)
        return fail("PLY buffers exceed addressable storage");
    ExpansionBudget memory;
    if (!memory.reserve(mesh.positions, ve->count) || !memory.reserve(mesh.indices, fe->count * 3))
        return fail("Insufficient storage for PLY geometry");
    mesh.positions.resize(ve->count);

    // If vertices precede faces, triangulate each polygon immediately. Otherwise
    // retain only count-prefixed faces until their vertices have arrived.
    const bool deferred = fe < ve;
    std::vector<u32> faceData, localTris;
    size_t cursor = offset;
    auto readScalar = [&](const ScalarSpec& spec, double& val) -> bool {
        if (ascii) {
            const char* tp = nullptr; size_t tl = 0u;
            if (!readAsciiToken(dataPtr, byteLen, cursor, tp, tl)) {
                return fail("Truncated PLY");
            }
            if (!parseFieldDecimal({tp, tl}, val)) {
                return fail("Invalid PLY scalar");
            }
        } else {
            if (cursor + spec.bytes > byteLen) {
                return fail("Truncated PLY");
            }
            if (!readBinaryScalar(dataPtr, byteLen, cursor, spec, le, val)) {
                return fail("Invalid PLY scalar");
            }
        }
        if (!spec.isFloat) {
            if (std::trunc(val) != val || val < spec.minVal || val > spec.maxVal) {
                return fail("Invalid PLY scalar");
            }
        }
        return true;
    };

    for (const auto& e : elements) {
        if (e.props.empty()) continue;
        for (size_t i = 0; i < e.count; ++i) {
            for (const auto& p : e.props) {
                if (p.isList) {
                    double nVal = 0.0;
                    if (!readScalar(p.countType, nVal)) return false;
                    if (std::trunc(nVal) != nVal || nVal < 0.0 || nVal > (byteLen - cursor) / (ascii ? 1u : p.type.bytes)) { return fail("Invalid PLY list length"); }
                    const auto n = static_cast<size_t>(nVal);
                    if (p.isFaceIndices) {
                        if (n < 3 || n > UINT32_MAX || n + size_t(deferred) > faceData.max_size() - faceData.size() ||
                            !memory.grow(faceData, faceData.size() + n + size_t(deferred)))
                            return fail("Invalid PLY polygon size");
                        if (deferred) faceData.push_back(static_cast<u32>(n));
                    }
                    for (size_t j = 0; j < n; ++j) {
                        double vVal = 0;
                        if (!readScalar(p.type, vVal)) return false;
                        if (!p.isFaceIndices) continue;
                        if (std::trunc(vVal) != vVal || vVal < 0 || vVal >= static_cast<double>(ve->count))
                            return fail("Invalid PLY polygon or index");
                        faceData.push_back(static_cast<u32>(vVal));
                    }
                    if (p.isFaceIndices && !deferred) {
                        if (!appendPolygon(mesh, faceData, localTris)) return fail("Invalid PLY polygon");
                        faceData.clear();
                    }
                } else {
                    double vVal = 0.0;
                    if (!readScalar(p.type, vVal)) return false;
                    if (p.xyzAxis >= 0) {
                        const float f = static_cast<float>(vVal * scale);
                        if (!std::isfinite(f)) { return fail("PLY coordinate exceeds Float32 range"); }
                        auto& v = mesh.positions[i];
                        (p.xyzAxis == 0 ? v.x : p.xyzAxis == 1 ? v.y : v.z) = f;
                    }
                }
            }
        }
    }

    for (size_t at = 0; at < faceData.size();) {
        const size_t count = faceData[at++];
        if (!appendPolygon(mesh, std::span(faceData).subspan(at, count), localTris))
            return fail("Invalid PLY polygon");
        at += count;
    }
    if (mesh.indices.empty()) {
        return fail("PLY has no valid polygon faces");
    }
    return true;
}

bool parseVtk(std::span<const u8> bytes, double scale, PolygonInput& mesh, std::string* error) {
    auto fail = [&](const char* message) { if (error) *error = message; return false; };
    if (bytes.empty() || !std::isfinite(scale) || scale <= 0)
        return fail("Invalid VTK input or scale");
    const auto* dataPtr = bytes.data();
    const size_t byteLen = bytes.size();
    size_t at = 0u;
    auto readLine = [&](std::string_view& out) -> bool {
        if (at >= byteLen) { return fail("Truncated VTK"); }
        const void* nl = std::memchr(dataPtr + at, '\n', byteLen - at);
        const size_t end = nl ? static_cast<size_t>(static_cast<const uint8_t*>(nl) - dataPtr) : byteLen;
        out = trimWS(std::string_view(reinterpret_cast<const char*>(dataPtr + at), end - at));
        at = std::min<size_t>(end + 1u, byteLen);
        return true;
    };
    auto readNonEmpty = [&](std::string_view& out) -> bool {
        do { if (!readLine(out)) return false; } while (out.empty());
        return true;
    };

    std::string_view line0, line1, line2, line3;
    if (!readLine(line0)) return false;
    // Match /^# vtk DataFile Version (\d+(?:\.\d+)?)$/i
    double version = 0.0;
    {
        const std::string_view prefix = "# vtk datafile version ";
        if (line0.size() <= prefix.size()) { return fail("Invalid VTK signature"); }
        for (size_t i = 0; i < prefix.size(); ++i) {
            char c = line0[i];
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            if (c != prefix[i]) { return fail("Invalid VTK signature"); }
        }
        const std::string_view verStr = line0.substr(prefix.size());
        bool dotSeen = false;
        if (verStr.empty() || verStr[0] < '0' || verStr[0] > '9') { return fail("Invalid VTK signature"); }
        for (size_t i = 0; i < verStr.size(); ++i) {
            const char c = verStr[i];
            if (c == '.') {
                if (dotSeen || i + 1u >= verStr.size()) { return fail("Invalid VTK signature"); }
                dotSeen = true;
            } else if (c < '0' || c > '9') {
                return fail("Invalid VTK signature");
            }
        }
        if (!parseFieldDecimal(verStr, version)) { return fail("Invalid VTK signature"); }
    }
    if (!readLine(line1) || !readLine(line2)) return false;
    const bool binary = (line2 == "BINARY");
    if (!binary && line2 != "ASCII") { return fail("Invalid VTK encoding"); }
    if (!readNonEmpty(line3)) return false;
    if (line3 != "DATASET POLYDATA") { return fail("VTK requires POLYDATA"); }

    auto parseCount = [&](std::string_view s, uint32_t& out) -> bool {
        if (s.empty()) { return fail("Invalid VTK count"); }
        for (char c : s) if (c < '0' || c > '9') { return fail("Invalid VTK count"); }
        int64_t v = 0;
        if (!parseStrictInt64(s.data(), s.size(), v) || v < 0 || v > UINT32_MAX || static_cast<uint64_t>(v) > byteLen) {
            return fail("Invalid VTK count");
        }
        out = static_cast<uint32_t>(v);
        return true;
    };

    auto readScalar = [&](const ScalarSpec& spec, double& val) -> bool {
        if (spec.type == ScalarType::Invalid) { return fail("Unsupported VTK scalar type"); }
        if (binary) {
            if (spec.bytes > byteLen - at) { return fail("Truncated VTK array"); }
            if (!readBinaryScalar(dataPtr, byteLen, at, spec, false /* big-endian */, val)) {
                return fail("Invalid VTK scalar");
            }
        } else {
            const char* tp = nullptr; size_t tl = 0u;
            if (!readAsciiToken(dataPtr, byteLen, at, tp, tl)) { return fail("Truncated VTK array"); }
            if (!parseFieldDecimal({tp, tl}, val)) { return fail("Invalid VTK scalar"); }
        }
        if (!spec.isFloat && (std::trunc(val) != val || std::abs(val) > 9007199254740991.0)) {
            return fail("Invalid VTK scalar");
        }
        return true;
    };

    bool hasVertices = false;
    uint32_t vertCount = 0u;
    std::vector<std::string_view> tok;
    std::vector<uint32_t> cellIds;
    std::vector<uint32_t> localTris;

    auto readCell = [&](const ScalarSpec& type, u32 count, bool surface, bool polygon) {
        if (surface && count < 3) return fail("Invalid VTK cell or index");
        cellIds.clear();
        for (u32 i = 0; i < count; ++i) {
            double v;
            if (!readScalar(type, v)) return false;
            if (std::trunc(v) != v || v < 0 || v >= vertCount) return fail("Invalid VTK cell or index");
            if (surface) cellIds.push_back(static_cast<u32>(v));
        }
        if (!surface) return true;
        if (polygon) return appendPolygon(mesh, cellIds, localTris) || fail("Invalid VTK polygon");
        for (size_t j = 2; j < count; ++j) {
            const u32 a = cellIds[j - 2 + (j & 1)];
            const u32 b = cellIds[j - 1 - (j & 1)];
            const u32 c = cellIds[j];
            if (a != b && b != c && a != c) {
                mesh.indices.push_back(a);
                mesh.indices.push_back(b);
                mesh.indices.push_back(c);
            }
        }
        return true;
    };

    const ScalarSpec intSpec = parseVtkScalarType("int");
    while (at < byteLen) {
        std::string_view text;
        if (!readLine(text)) return false;
        if (text.empty()) continue;
        splitWS(text, tok);
        if (tok.empty()) continue;
        const std::string_view kind = tok[0];
        if (kind == "POINT_DATA" || kind == "CELL_DATA") break;
        if (kind == "POINTS") {
            if (tok.size() < 3u) { return fail("Invalid VTK points"); }
            uint32_t n = 0u;
            if (!parseCount(tok[1], n)) return false;
            const ScalarSpec sp = parseVtkScalarType(tok[2]);
            if (hasVertices || n == 0u || sp.type == ScalarType::Invalid ||
                static_cast<uint64_t>(n) * 3u * (binary ? sp.bytes : 1u) > byteLen - at) {
                return fail("Invalid VTK points");
            }
            hasVertices = true;
            vertCount = n;
            if (n > mesh.positions.max_size()) return fail("VTK points exceed addressable storage");
            mesh.positions.resize(n);
            for (auto& p : mesh.positions) {
                for (float* dst : {&p.x, &p.y, &p.z}) {
                    double val;
                    if (!readScalar(sp, val)) return false;
                    *dst = static_cast<float>(val * scale);
                    if (!std::isfinite(*dst)) return fail("VTK coordinate exceeds Float32 range");
                }
            }
        } else if (kind == "POLYGONS" || kind == "TRIANGLE_STRIPS" || kind == "LINES" || kind == "VERTICES") {
            if (!hasVertices) { return fail("VTK cells precede points"); }
            if (tok.size() < 3u) { return fail("Invalid VTK count"); }
            uint32_t n = 0u, size = 0u;
            if (!parseCount(tok[1], n) || !parseCount(tok[2], size)) return false;
            const bool isPolygons = (kind == "POLYGONS");
            const bool surface = isPolygons || (kind == "TRIANGLE_STRIPS");
            if (version >= 5.0) {
                std::string_view hline;
                if (!readNonEmpty(hline)) return false;
                std::vector<std::string_view> htok;
                splitWS(hline, htok);
                if (htok.size() < 2u || htok[0] != "OFFSETS" || n == 0u) { return fail("Invalid VTK offsets"); }
                const ScalarSpec offSpec = parseVtkScalarType(htok[1]);
                if (offSpec.type == ScalarType::Invalid) { return fail("Invalid VTK offsets"); }
                if (n > (byteLen - at) / (binary ? offSpec.bytes : 1u) || n > mesh.indices.max_size())
                    return fail("Truncated VTK offsets");
                std::vector<uint32_t> offsets(n);
                for (uint32_t i = 0; i < n; ++i) {
                    double v = 0.0;
                    if (!readScalar(offSpec, v)) return false;
                    if (std::trunc(v) != v || v < 0.0 || v > static_cast<double>(size) ||
                        (i > 0u && static_cast<uint32_t>(v) < offsets[i - 1u])) {
                        return fail("Invalid VTK offset");
                    }
                    offsets[i] = static_cast<uint32_t>(v);
                }
                if (offsets[0] != 0u || offsets[n - 1u] != size) { return fail("Invalid VTK offsets extent"); }
                std::string_view cline;
                if (!readNonEmpty(cline)) return false;
                std::vector<std::string_view> ctok;
                splitWS(cline, ctok);
                if (ctok.size() < 2u || ctok[0] != "CONNECTIVITY") { return fail("Invalid VTK connectivity"); }
                const ScalarSpec connSpec = parseVtkScalarType(ctok[1]);
                if (connSpec.type == ScalarType::Invalid) { return fail("Invalid VTK connectivity"); }
                for (uint32_t i = 1u; i < n; ++i) {
                    const uint32_t len = offsets[i] - offsets[i - 1u];
                    if (!readCell(connSpec, len, surface, isPolygons)) return false;
                }
            } else {
                uint64_t consumed = 0u;
                for (uint32_t i = 0; i < n; ++i) {
                    double lenVal = 0.0;
                    if (!readScalar(intSpec, lenVal)) return false;
                    if (std::trunc(lenVal) != lenVal || lenVal < 0.0 || lenVal > size ||
                        consumed + static_cast<uint64_t>(lenVal) + 1u > size) {
                        return fail("Invalid VTK cell size");
                    }
                    const uint32_t len = static_cast<uint32_t>(lenVal);
                    if (!readCell(intSpec, len, surface, isPolygons)) return false;
                    consumed += static_cast<u64>(len) + 1;
                }
                if (consumed != size) { return fail("Invalid VTK cell extent"); }
            }
        } else if (kind == "FIELD") {
            if (tok.size() < 3u) { return fail("Invalid VTK field"); }
            uint32_t n = 0u;
            if (!parseCount(tok[2], n)) return false;
            for (uint32_t i = 0; i < n; ++i) {
                std::string_view fline;
                if (!readNonEmpty(fline)) return false;
                std::vector<std::string_view> ftok;
                splitWS(fline, ftok);
                if (ftok.size() < 4u) { return fail("Invalid VTK field"); }
                uint32_t c0 = 0u, c1 = 0u;
                if (!parseCount(ftok[1], c0) || !parseCount(ftok[2], c1)) return false;
                const uint64_t total = static_cast<uint64_t>(c0) * static_cast<uint64_t>(c1);
                if (total > byteLen - at) { return fail("Invalid VTK field"); }
                const ScalarSpec fsp = parseVtkScalarType(ftok[3]);
                for (uint64_t j = 0; j < total; ++j) {
                    double tmp = 0.0;
                    if (!readScalar(fsp, tmp)) return false;
                }
            }
        } else if (kind == "METADATA") {
            std::string_view mline;
            while (at < byteLen) {
                if (!readLine(mline)) return false;
                if (mline.empty()) break;
            }
        } else if (hasVertices && !mesh.indices.empty()) {
            break;
        } else {
            if (error) *error = "Unsupported VTK geometry directive: " + std::string(kind);
            return false;
        }
    }

    if (!hasVertices || mesh.indices.empty()) {
        return fail("VTK has no surface cells");
    }
    return true;
}

bool WavefrontReader::next() {
    joined.clear();
    while (!remaining.empty()) {
        const size_t nl = remaining.find('\n');
        auto part = remaining.substr(0, nl);
        remaining.remove_prefix(nl == remaining.npos ? part.size() : nl + 1);
        if (part.ends_with('\r')) part.remove_suffix(1);
        if (nl != remaining.npos && part.ends_with('\\')) {
            joined.append(part.substr(0, part.size() - 1)).push_back(' ');
            if (!remaining.empty()) continue;
            part = {};
        }
        if (!joined.empty()) part = joined.append(part);
        line = trimWS(part.substr(0, part.find('#')));
        if (line.empty()) {
            joined.clear();
            continue;
        }
        const size_t end = line.find_first_of(" \t\r\f\v");
        key = line.substr(0, end);
        value = trimWS(line.substr(key.size()));
        return true;
    }
    return false;
}

static std::string_view wavefrontFilename(std::string_view s) {
    return s.size() >= 2 && s.front() == '"' && s.back() == '"' ? s.substr(1, s.size() - 2) : s;
}

std::string_view WavefrontReader::library() const {
    return key == "mtllib" ? wavefrontFilename(value) : std::string_view{};
}

std::string_view WavefrontReader::mapPath() const {
    auto rest = value;
    auto token = [&]() {
        const auto word = rest.substr(0, rest.find_first_of(" \t"));
        rest = trimWS(rest.substr(word.size()));
        return word;
    };
    while (rest.starts_with('-')) {
        const auto option = token();
        if (option == "-o" || option == "-s" || option == "-t") {
            // MTL texture offsets, scale and turbulence take one to three numbers.
            for (int axis = 0; axis < 3; ++axis) {
                const auto previous = rest;
                const auto word = token();
                double number;
                if (!parseFieldDecimal(word, number)) {
                    if (!axis) return {};
                    rest = previous;
                    break;
                }
            }
        } else if (option == "-mm") {
            token();
            token();
        } else if (option == "-bm" || option == "-boost" || option == "-texres" || option == "-clamp" ||
                   option == "-imfchan" || option == "-type" || option == "-blendu" || option == "-blendv" ||
                   option == "-cc" || option == "-colorspace") {
            token();
        } else return {};
    }
    return wavefrontFilename(rest);
}

std::string wavefrontAssetPath(std::string_view raw, std::string_view library) {
    std::string path;
    if (!decodeUriComponent(raw, path)) path.assign(raw); // Literal percent in a filename.
    if (path.empty() || path.front() == '/' || path.front() == '\\') return {};
    if (!library.empty()) path.insert(0, library.substr(0, library.rfind('/') + 1));
    std::string normalized;
    if (policy::normalizeContainedRelativePath(path, false, normalized) != policy::FileError::Ok) return {};
    return normalized;
}

bool parseObj(std::span<const u8> bytes, double scale, PolygonInput& mesh, std::string* error) {
    auto fail = [&](const char* message) { if (error) *error = message; return false; };
    if (bytes.empty() || !std::isfinite(scale) || scale <= 0)
        return fail("Invalid OBJ input or scale");
    WavefrontReader reader({reinterpret_cast<const char*>(bytes.data()), bytes.size()});
    std::vector<Vec3f> positions;
    std::vector<Vec2f> texcoords;
    std::vector<u32> vertRemap;
    mesh.groups.push_back({0, {}});
    std::string activeMtl;
    bool withUV = false;

    auto& ranges = mesh.ranges;
    auto keepName = [&](std::string_view name) {
        const PolygonInput::Name ref{mesh.names.size(), name.size()};
        mesh.names.append(name);
        return ref;
    };
    std::vector<std::string_view> tok;
    struct FaceCorner { uint32_t v; bool hasUv; float u, tv; };
    std::vector<FaceCorner> polygon;
    std::vector<uint32_t> polyVerts;
    std::vector<uint32_t> localTris;

    auto resolveIdx = [](std::string_view s, size_t len) -> int64_t {
        if (s.empty()) return -1;
        int64_t n = 0;
        if (!parseStrictInt64(s.data(), s.size(), n) || n == 0) return -1;
        const int64_t idx = n < 0 ? static_cast<int64_t>(len) + n : n - 1;
        if (idx < 0 || static_cast<uint64_t>(idx) >= len) return -1;
        return idx;
    };

    while (reader.next()) {
        const auto kind = reader.key;
        if (kind == "v" || kind == "vt" || kind == "f") splitWS(reader.line, tok);
        if (kind == "v") {
            Vec3f p;
            if (tok.size() < 4u) return fail("Invalid OBJ vertex");
            size_t k = 1;
            for (auto* component : {&p.x, &p.y, &p.z}) {
                double value;
                const auto token = tok[k++];
                if (!parseFieldDecimal(token, value)) return fail("Invalid OBJ vertex");
                *component = static_cast<float>(value * scale);
                if (!std::isfinite(*component)) return fail("OBJ coordinate exceeds Float32 range");
            }
            if (positions.size() == UINT32_MAX) return fail("OBJ vertex index exceeds 32 bits");
            positions.push_back(p);
        } else if (kind == "vt") {
            double u, v = 0;
            if (tok.size() < 2 || !parseFieldDecimal(tok[1], u) ||
                (tok.size() >= 3 && !parseFieldDecimal(tok[2], v)))
                return fail("Invalid OBJ texture coordinate");
            Vec2f uv{static_cast<float>(u), static_cast<float>(1.0 - v)};
            if (!std::isfinite(uv.x) || !std::isfinite(uv.y)) return fail("OBJ texture coordinate exceeds Float32 range");
            texcoords.push_back(uv);
        } else if (kind == "o" || kind == "g") {
            const auto name = reader.value;
            const auto first = static_cast<u32>(mesh.indices.size());
            if (first != mesh.groups.back().first) mesh.groups.push_back({first, {}});
            mesh.groups.back().name = name.empty() ? "Group_" + std::to_string(mesh.groups.size()) : std::string(name);
        } else if (kind == "mtllib") {
            if (const auto name = wavefrontAssetPath(reader.library()); !name.empty()) mesh.libraries.push_back(keepName(name));
        } else if (kind == "usemtl") {
            activeMtl = reader.value;
        } else if (kind == "f") {
            if (tok.size() < 4u) return fail("OBJ face has fewer than three corners");
            polygon.clear();
            for (size_t i = 1u; i < tok.size(); ++i) {
                const std::string_view part = tok[i];
                const size_t s1 = part.find('/');
                const std::string_view f0 = (s1 == std::string_view::npos) ? part : part.substr(0u, s1);
                const int64_t pi = resolveIdx(f0, positions.size());
                if (pi < 0) return fail("OBJ vertex index out of range");
                bool hasT = false;
                float tu = 0.0f, tv = 0.0f;
                if (s1 != std::string_view::npos) {
                    const size_t s2 = part.find('/', s1 + 1u);
                    const std::string_view f1 = (s2 == std::string_view::npos)
                        ? part.substr(s1 + 1u)
                        : part.substr(s1 + 1u, s2 - s1 - 1u);
                    if (!f1.empty()) {
                        const int64_t ti = resolveIdx(f1, texcoords.size());
                        if (ti < 0) return fail("OBJ texture coordinate index out of range");
                        hasT = true;
                        tu = texcoords[static_cast<size_t>(ti)].x;
                        tv = texcoords[static_cast<size_t>(ti)].y;
                    }
                }
                polygon.push_back({static_cast<uint32_t>(pi), hasT, tu, tv});
            }
            if (vertRemap.size() < positions.size()) vertRemap.resize(positions.size(), UINT32_MAX);
            polyVerts.resize(polygon.size());
            for (size_t i = 0; i < polygon.size(); ++i) {
                if (polygon[i].hasUv) {
                    mesh.groups.back().hasUv = true;
                    if (!withUV) {
                        withUV = true;
                        mesh.uv.resize(mesh.indices.size());
                    }
                }
                const u32 original = polygon[i].v;
                auto& mapped = vertRemap[original];
                if (mapped == UINT32_MAX) {
                    mapped = static_cast<u32>(mesh.positions.size());
                    mesh.positions.push_back(positions[original]);
                }
                polygon[i].v = polyVerts[i] = mapped;
            }

            const uint32_t triStart = static_cast<uint32_t>(mesh.indices.size() / 3u);
            if (!triangulatePolygon3D(mesh.positions.data(), polyVerts.data(), polyVerts.size(), localTris))
                return fail("Invalid OBJ polygon");
            for (uint32_t li : localTris) {
                mesh.indices.push_back(polygon[li].v);
                if (withUV) mesh.uv.push_back({polygon[li].u, polygon[li].tv});
            }
            if (mesh.indices.size() > UINT32_MAX) return fail("OBJ corner index exceeds 32 bits");
            const uint32_t added = static_cast<uint32_t>(mesh.indices.size() / 3u) - triStart;
            if (added > 0u && !activeMtl.empty()) {
                if (!ranges.empty() && mesh.text(ranges.back().material) == activeMtl &&
                    ranges.back().start + ranges.back().count == triStart) {
                    ranges.back().count += added;
                } else {
                    ranges.push_back({triStart, added, keepName(activeMtl)});
                }
            }
        }
    }

    if (mesh.indices.empty()) {
        return fail("OBJ has no polygon faces");
    }

    return true;
}

} // namespace frame::io

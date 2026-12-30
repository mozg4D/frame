#include "editor/mesh_ops_edit.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>

namespace frame::editor::mesh_ops {

namespace {

bool parseStrictU32(std::string_view s, u32& out) noexcept {
    if (s.empty()) return false;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
    }
    u32 v = 0u;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc{} || ptr != s.data() + s.size()) return false;
    out = v;
    return true;
}

} // namespace

bool parseMeshOp(std::string_view raw, MeshOp& out) noexcept {
    if (raw == "addPoint" || raw == "addpoint" || raw == "add_point") { out = MeshOp::AddPoint; return true; }
    if (raw == "lineCut" || raw == "linecut" || raw == "line_cut") { out = MeshOp::LineCut; return true; }
    if (raw == "bridge") { out = MeshOp::Bridge; return true; }
    if (raw == "closeHole" || raw == "closehole" || raw == "close_hole" || raw == "fillhole") { out = MeshOp::CloseHole; return true; }
    if (raw == "delete") { out = MeshOp::Delete; return true; }
    return false;
}

bool parseElemMode(std::string_view raw, ElemMode& out) noexcept {
    if (raw == "object") { out = ElemMode::Object; return true; }
    if (raw == "vertex") { out = ElemMode::Vertex; return true; }
    if (raw == "edge") { out = ElemMode::Edge; return true; }
    if (raw == "polygon" || raw == "face") { out = ElemMode::Polygon; return true; }
    return false;
}

bool parseEdgeKey(std::string_view token, u32 vertexCount, u32& outLo, u32& outHi) noexcept {
    const size_t colon = token.find(':');
    if (colon == std::string_view::npos || colon == 0u || colon + 1u >= token.size()) return false;
    if (token.find(':', colon + 1u) != std::string_view::npos) return false;
    u32 a = 0u, b = 0u;
    if (!parseStrictU32(token.substr(0u, colon), a) || !parseStrictU32(token.substr(colon + 1u), b)) return false;
    if (a == b || a >= vertexCount || b >= vertexCount) return false;
    outLo = std::min(a, b);
    outHi = std::max(a, b);
    return true;
}

Status planMeshEdit(const MeshEditPlanRequest& req,
                    MeshEditPlan& out,
                    std::string* outError) {
    out = {};
    out.op = req.op;
    if (!req.isMesh || req.hasQuadPatch) {
        if (outError) *outError = "Use an editable polygon object";
        return Status::Unsupported;
    }
    if (req.morphLocked) {
        if (outError) *outError = "Use Morph Modelling before changing topology";
        return Status::MorphLocked;
    }

    switch (req.op) {
    case MeshOp::AddPoint: {
        if (req.hasEdgeArg && req.hasFaceArg) {
            if (outError) *outError = "Choose either edge or face for addPoint";
            return Status::InvalidArgument;
        }
        if (req.hasEdgeArg) {
            u32 lo = 0u, hi = 0u;
            if (!parseEdgeKey(req.edgeArg, req.vertexCount, lo, hi)) {
                if (outError) *outError = "Invalid edge vertex indices";
                return Status::InvalidArgument;
            }
            const f64 t = req.hasTArg ? req.tArg : 0.5;
            if (!std::isfinite(t) || !(t > 0.0 && t < 1.0)) {
                if (outError) *outError = "Edge point must lie strictly inside the edge";
                return Status::InvalidArgument;
            }
            out.hasEdge = true;
            out.edge = {lo, hi};
            out.t = t;
        } else if (req.hasFaceArg) {
            if (req.faceArg < 0 || static_cast<u64>(req.faceArg) >= req.triangleCount) {
                if (outError) *outError = "Invalid face index";
                return Status::InvalidArgument;
            }
            if (req.hasBaryArg) {
                const auto& b = req.baryArg;
                const f64 sum = b[0] + b[1] + b[2];
                if (!std::isfinite(b[0]) || !std::isfinite(b[1]) || !std::isfinite(b[2]) ||
                    !(b[0] > 0.0 && b[1] > 0.0 && b[2] > 0.0) || std::abs(sum - 1.0) > 1e-8) {
                    if (outError) *outError = "Point must lie inside the triangle";
                    return Status::InvalidArgument;
                }
                out.bary = b;
            }
            out.hasFace = true;
            out.face = static_cast<u32>(req.faceArg);
        } else {
            if (outError) *outError = "addPoint requires edge or face";
            return Status::InvalidArgument;
        }
        out.selectCreatedVertex = (req.elemMode == ElemMode::Vertex && req.ownerSelected);
        return Status::Ok;
    }

    case MeshOp::LineCut: {
        if (req.hasExplicitFaces && req.hasExplicitEdges &&
            !req.explicitFaces.empty() && !req.explicitEdges.empty()) {
            if (outError) *outError = "Choose either faces or edges for Line Cut";
            return Status::InvalidArgument;
        }
        if (req.hasExplicitFaces) {
            out.faces.reserve(req.explicitFaces.size());
            for (i64 f : req.explicitFaces) {
                if (f < 0 || static_cast<u64>(f) >= req.triangleCount) {
                    if (outError) *outError = "Invalid Line Cut selection";
                    return Status::InvalidArgument;
                }
                out.faces.push_back(static_cast<u32>(f));
            }
        }
        if (req.hasExplicitEdges) {
            out.edges.reserve(req.explicitEdges.size());
            for (std::string_view tok : req.explicitEdges) {
                u32 lo = 0u, hi = 0u;
                if (!parseEdgeKey(tok, req.vertexCount, lo, hi)) {
                    if (outError) *outError = "Invalid Line Cut selection";
                    return Status::InvalidArgument;
                }
                out.edges.push_back({lo, hi});
            }
        }
        out.useActiveSelection = out.faces.empty() && out.edges.empty() && req.useSelection && req.ownerSelected;
        return Status::Ok;
    }

    case MeshOp::Bridge: {
        if (req.hasExplicitEdges) {
            out.edges.reserve(req.explicitEdges.size());
            for (std::string_view tok : req.explicitEdges) {
                u32 lo = 0u, hi = 0u;
                if (!parseEdgeKey(tok, req.vertexCount, lo, hi)) {
                    if (outError) *outError = "Invalid bridge edge token";
                    return Status::InvalidArgument;
                }
                out.edges.push_back({lo, hi});
            }
        }
        out.useActiveSelection = out.edges.empty() && req.useSelection && req.ownerSelected;
        return Status::Ok;
    }

    case MeshOp::CloseHole: {
        if (req.hasEdgeArg && req.hasVertexArg) {
            if (outError) *outError = "Choose either edge or vertex for closeHole";
            return Status::InvalidArgument;
        }
        if (req.hasEdgeArg) {
            u32 lo = 0u, hi = 0u;
            if (!parseEdgeKey(req.edgeArg, req.vertexCount, lo, hi)) {
                if (outError) *outError = "Invalid boundary edge token";
                return Status::InvalidArgument;
            }
            out.hasEdge = true;
            out.edge = {lo, hi};
        } else if (req.hasVertexArg) {
            if (req.vertexArg < 0 || static_cast<u64>(req.vertexArg) >= req.vertexCount) {
                if (outError) *outError = "Vertex index out of range";
                return Status::InvalidArgument;
            }
            out.hasVertex = true;
            out.vertex = static_cast<u32>(req.vertexArg);
        } else {
            out.useActiveSelection = req.useSelection && req.ownerSelected;
        }
        return Status::Ok;
    }

    case MeshOp::Delete: {
        ElemMode mode = ElemMode::Object;
        if (req.hasDeleteMode) {
            mode = req.deleteMode;
        } else if (req.hasExplicitVerts && !req.explicitVerts.empty()) {
            mode = ElemMode::Vertex;
        } else if (req.hasExplicitEdges && !req.explicitEdges.empty()) {
            mode = ElemMode::Edge;
        } else if (req.hasExplicitFaces && !req.explicitFaces.empty()) {
            mode = ElemMode::Polygon;
        } else {
            mode = req.elemMode;
        }
        if (mode != ElemMode::Vertex && mode != ElemMode::Edge && mode != ElemMode::Polygon) {
            if (outError) *outError = "Invalid polygon deletion selection";
            return Status::InvalidArgument;
        }
        out.effectiveDeleteMode = mode;

        if (req.hasExplicitVerts) {
            out.vertices.reserve(req.explicitVerts.size());
            for (i64 v : req.explicitVerts) {
                if (v < 0 || static_cast<u64>(v) >= req.vertexCount) {
                    if (outError) *outError = "Invalid polygon deletion selection";
                    return Status::InvalidArgument;
                }
                out.vertices.push_back(static_cast<u32>(v));
            }
        }
        if (req.hasExplicitFaces) {
            out.faces.reserve(req.explicitFaces.size());
            for (i64 f : req.explicitFaces) {
                if (f < 0 || static_cast<u64>(f) >= req.triangleCount) {
                    if (outError) *outError = "Invalid polygon deletion selection";
                    return Status::InvalidArgument;
                }
                out.faces.push_back(static_cast<u32>(f));
            }
        }
        if (req.hasExplicitEdges) {
            out.edges.reserve(req.explicitEdges.size());
            for (std::string_view tok : req.explicitEdges) {
                u32 lo = 0u, hi = 0u;
                if (!parseEdgeKey(tok, req.vertexCount, lo, hi)) {
                    if (outError) *outError = "Invalid polygon deletion selection";
                    return Status::InvalidArgument;
                }
                out.edges.push_back({lo, hi});
            }
        }

        const bool hasExplicitAny = !out.vertices.empty() || !out.edges.empty() || !out.faces.empty();
        out.useActiveSelection = !hasExplicitAny && req.useSelection && req.ownerSelected;
        return Status::Ok;
    }
    }

    if (outError) *outError = "Unsupported mesh.edit op";
    return Status::InvalidArgument;
}

Status validateMeshReplace(const MeshReplaceCheck& req, std::string* outError) {
    if (!req.isMesh || !req.hasSourceMesh || req.hasMorph) {
        if (outError) *outError = "Choose editable polygons without Morph";
        return Status::Unsupported;
    }
    if (req.newVertexFloatCount < 9u || (req.newVertexFloatCount % 3u) != 0u ||
        req.newIndexCount < 3u || (req.newIndexCount % 3u) != 0u ||
        !req.allPositionsFinite || !req.allIndicesInRange) {
        if (outError) *outError = "Invalid Float32 triangle geometry";
        return Status::InvalidArgument;
    }
    const u32 newTriCount = req.newIndexCount / 3u;
    if (req.hasSourceFaces) {
        if (req.sourceFaces.size() != newTriCount) {
            if (outError) *outError = "sourceFaces must map every triangle to an old face or -1";
            return Status::InvalidArgument;
        }
        for (i32 sf : req.sourceFaces) {
            if (sf < -1 || (sf >= 0 && static_cast<u32>(sf) >= req.oldTriangleCount)) {
                if (outError) *outError = "sourceFaces must map every triangle to an old face or -1";
                return Status::InvalidArgument;
            }
        }
    } else if (req.hasMaskedMaterialTag) {
        if (outError) *outError = "Material selections require sourceFaces";
        return Status::InvalidArgument;
    }

    if (req.hasUv) {
        const u64 expectedCornerUvs = static_cast<u64>(newTriCount) * 6ull;
        if (static_cast<u64>(req.uvFloatCount) != expectedCornerUvs || !req.allUvsFinite) {
            if (outError) *outError = "Provide finite UVs for every new triangle corner";
            return Status::InvalidArgument;
        }
    } else if (req.hasAuthoredUv) {
        if (outError) *outError = "Provide finite UVs for every new triangle corner";
        return Status::InvalidArgument;
    }
    return Status::Ok;
}

void remapFaceBitsetMask(std::span<const u32> oldWords,
                         std::span<const i32> sourceFaces,
                         std::span<u32> outWords) noexcept {
    std::fill(outWords.begin(), outWords.end(), 0u);
    const u64 n = static_cast<u64>(sourceFaces.size());
    const u64 maxOldBits = static_cast<u64>(oldWords.size()) * 32ull;
    const u64 maxOutBits = static_cast<u64>(outWords.size()) * 32ull;
    const size_t limit = static_cast<size_t>(std::min(n, maxOutBits));
    for (size_t f = 0; f < limit; ++f) {
        const i32 sf = sourceFaces[f];
        if (sf >= 0 && static_cast<u64>(sf) < maxOldBits) {
            const u32 u = static_cast<u32>(sf);
            if ((oldWords[u >> 5u] >> (u & 31u)) & 1u) {
                outWords[f >> 5u] |= (1u << (f & 31u));
            }
        }
    }
}

Status validateMeshCreate(const MeshCreateRequest& req,
                          MeshCreatePlan& out,
                          std::string* outError) noexcept {
    out = MeshCreatePlan{};
    if (!req.storage.empty()) {
        std::string lo;
        lo.reserve(req.storage.size());
        for (char c : req.storage) lo.push_back(static_cast<char>(c >= 'A' && c <= 'Z' ? (c + 32) : c));
        if (lo == "auto")         out.storage = MeshStorageKind::Auto;
        else if (lo == "buffer")  out.storage = MeshStorageKind::Buffer;
        else if (lo == "texture") out.storage = MeshStorageKind::Texture;
        else {
            if (outError) *outError = "storage must be auto, buffer, or texture";
            return Status::InvalidArgument;
        }
    } else {
        out.storage = MeshStorageKind::Buffer;
    }

    if (req.hasCreaseAngle) {
        if (!std::isfinite(req.creaseAngleDeg) || req.creaseAngleDeg < 0.0 || req.creaseAngleDeg > 180.0) {
            if (outError) *outError = "creaseAngle must be within [0, 180]";
            return Status::InvalidArgument;
        }
        out.creaseAngleDeg = req.creaseAngleDeg;
    } else {
        out.creaseAngleDeg = 44.0;
    }

    if (req.verticesMm.empty() || (req.verticesMm.size() % 3u) != 0u ||
        req.indices.empty() || (req.indices.size() % 3u) != 0u) {
        if (outError) *outError = "Nonempty xyz vertices and triangle index triples are required";
        return Status::InvalidArgument;
    }
    const size_t vc = req.verticesMm.size() / 3u;
    const size_t tc = req.indices.size() / 3u;
    if (vc > static_cast<size_t>(std::numeric_limits<u32>::max()) ||
        tc > static_cast<size_t>(std::numeric_limits<u32>::max())) {
        if (outError) *outError = "Mesh exceeds 32-bit element limits";
        return Status::InvalidArgument;
    }
    if (!std::isfinite(req.positionScale) || !(req.positionScale > 0.0)) {
        if (outError) *outError = "Invalid coordinate scale";
        return Status::InvalidArgument;
    }
    for (f64 v : req.verticesMm) {
        if (!std::isfinite(v) || !std::isfinite(static_cast<f32>(v)) ||
            !std::isfinite(static_cast<f32>(v * req.positionScale))) {
            if (outError) *outError = "Coordinates exceed Float32 range";
            return Status::InvalidArgument;
        }
    }
    const f64 maxVert = static_cast<f64>(vc);
    for (f64 idx : req.indices) {
        if (!std::isfinite(idx) || std::trunc(idx) != idx || idx < 0.0 || idx >= maxVert) {
            if (outError) *outError = "Index is outside vertex array";
            return Status::InvalidArgument;
        }
    }

    out.vertexCount   = static_cast<u32>(vc);
    out.triangleCount = static_cast<u32>(tc);
    return Status::Ok;
}

} // namespace frame::editor::mesh_ops

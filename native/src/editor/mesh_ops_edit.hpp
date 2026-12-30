#pragma once

#include "core/types.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace frame::editor::mesh_ops {

enum class Status : u32 {
    Ok              = 0,
    NoOp            = 1,
    InvalidArgument = 2,
    Unsupported     = 3,
    MorphLocked     = 4,
};

constexpr const char* statusErrorCode(Status st) noexcept {
    switch (st) {
    case Status::Ok:
    case Status::NoOp:            return "OK";
    case Status::Unsupported:
    case Status::MorphLocked:     return "UNSUPPORTED";
    case Status::InvalidArgument:
    default:                      return "INVALID_ARGUMENT";
    }
}

enum class MeshOp : u8 {
    AddPoint  = 0,
    LineCut   = 1,
    Bridge    = 2,
    CloseHole = 3,
    Delete    = 4,
};

enum class ElemMode : u8 {
    Object  = 0,
    Vertex  = 1,
    Edge    = 2,
    Polygon = 3,
};

bool parseMeshOp(std::string_view raw, MeshOp& out) noexcept;
bool parseElemMode(std::string_view raw, ElemMode& out) noexcept;

// Strict "u:v" unsigned-decimal edge key parser: u != v, both < vertexCount, canonical lo < hi.
bool parseEdgeKey(std::string_view token, u32 vertexCount, u32& outLo, u32& outHi) noexcept;

struct MeshEditPlanRequest {
    MeshOp                        op            = MeshOp::Delete;
    bool                          isMesh        = true;
    bool                          hasQuadPatch  = false;
    bool                          morphLocked   = false;
    bool                          ownerSelected = false;
    bool                          useSelection  = true;
    ElemMode                      elemMode      = ElemMode::Object;
    bool                          hasDeleteMode = false;
    ElemMode                      deleteMode    = ElemMode::Polygon;
    u32                           vertexCount   = 0;
    u32                           triangleCount = 0;

    bool                          hasEdgeArg     = false;
    std::string_view              edgeArg;
    bool                          hasFaceArg     = false;
    i64                           faceArg        = -1;
    bool                          hasVertexArg   = false;
    i64                           vertexArg      = -1;
    bool                          hasTArg        = false;
    f64                           tArg           = 0.5;
    bool                          hasBaryArg     = false;
    std::array<f64, 3>            baryArg{1.0 / 3.0, 1.0 / 3.0, 1.0 / 3.0};

    bool                          hasExplicitVerts = false;
    std::span<const i64>          explicitVerts;
    bool                          hasExplicitEdges = false;
    std::span<const std::string_view> explicitEdges;
    bool                          hasExplicitFaces = false;
    std::span<const i64>          explicitFaces;
};

struct MeshEditPlan {
    MeshOp                           op                  = MeshOp::Delete;
    ElemMode                         effectiveDeleteMode = ElemMode::Polygon;
    bool                             selectCreatedVertex = false;
    bool                             useActiveSelection  = false;
    bool                             hasEdge             = false;
    std::array<u32, 2>               edge{0u, 0u};
    bool                             hasFace             = false;
    u32                              face                = 0u;
    bool                             hasVertex           = false;
    u32                              vertex              = 0u;
    f64                              t                   = 0.5;
    std::array<f64, 3>               bary{1.0 / 3.0, 1.0 / 3.0, 1.0 / 3.0};
    std::vector<u32>                 vertices;
    std::vector<std::array<u32, 2>>  edges;
    std::vector<u32>                 faces;
};

Status planMeshEdit(const MeshEditPlanRequest& req,
                    MeshEditPlan& out,
                    std::string* outError = nullptr);

struct MeshReplaceCheck {
    bool                 isMesh               = false;
    bool                 hasMorph             = false;
    bool                 hasSourceMesh        = false;
    bool                 hasMaskedMaterialTag = false;
    bool                 hasAuthoredUv        = false;
    u32                  oldTriangleCount     = 0;
    u32                  newVertexFloatCount  = 0;
    u32                  newIndexCount        = 0;
    bool                 allPositionsFinite   = true;
    bool                 allIndicesInRange    = true;
    bool                 hasSourceFaces       = false;
    std::span<const i32> sourceFaces;
    bool                 hasUv                = false;
    u32                  uvFloatCount         = 0;
    bool                 allUvsFinite         = true;
};

Status validateMeshReplace(const MeshReplaceCheck& req,
                           std::string* outError = nullptr);

// Canonical face-mask bitset remapper (little-endian u32 words, zero-initialized outWords).
void remapFaceBitsetMask(std::span<const u32> oldWords,
                         std::span<const i32> sourceFaces,
                         std::span<u32> outWords) noexcept;

enum class MeshStorageKind : u8 {
    Auto    = 0,
    Buffer  = 1,
    Texture = 2,
};

struct MeshCreateRequest {
    std::string_view     storage;
    bool                 hasCreaseAngle = false;
    f64                  creaseAngleDeg = 44.0;
    std::span<const f64> verticesMm;
    std::span<const f64> indices;
    f64                  positionScale  = 1.0; // 1.0 for mm (PWA), 0.001 for m (Desktop CanonicalMesh)
};

struct MeshCreatePlan {
    u32             vertexCount    = 0u;
    u32             triangleCount  = 0u;
    MeshStorageKind storage        = MeshStorageKind::Buffer;
    f64             creaseAngleDeg = 44.0;
};

Status validateMeshCreate(const MeshCreateRequest& req,
                          MeshCreatePlan& out,
                          std::string* outError = nullptr) noexcept;

} // namespace frame::editor::mesh_ops

#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"

namespace frame {

// Pure-data handle describing GPU-resident geometry generated directly in VRAM without CPU readback.
// Platform-agnostic (zero Win32/DX12 headers -> WASM-clean). Concrete GPU backends (e.g. Dx12SplinePatchGenerator)
// populate `backendHandle` and `vertexSrvIndex`.
struct GpuGeneratedMeshRef {
    u64              backendHandle  = 0;
    u32              vertexSrvIndex = kInvalidU32;
    u32              vertexCount    = 0;
    u32              triangleCount  = 0;
    u32              cellCount      = 0;
    f32              lastGpuMs      = 0.0f;
    BoundingSphere4f localSphere{};
    bool             valid          = false;
};

// Pure-data GPU Compute Geometry Generator interface (SYNC-006).
// Enables SplinePatch RMF-Ribbon (and upcoming Extrude/Sweep/Unite/Skinning) to execute directly
// on the DX12 Compute Queue into VRAM without CPU readback.
class IGpuGeometryGenerator {
public:
    virtual ~IGpuGeometryGenerator() = default;
    virtual const char* name() const = 0;
    virtual bool dispatchGenerate(const GeneratorInputBlob& input, GpuGeneratedMeshRef& outRef) = 0;
};

} // namespace frame

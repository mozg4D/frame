# Frame Native (`native/`) — Architecture & Agent Contracts

Implementation context for coding agents working on the native Windows **Frame + Neira** C++23 / DirectX 12 engine. For cross-engine sync with web Frame (`index.html`), read `native/WEB_SYNC.md`. For current stage status and next-chat tasks, read `native/ROADMAP.md`.

## Stack & Toolchain

- **Target:** Windows 10/11 x64 only (no macOS, no RHI abstraction layer — direct **DirectX 12 Agility SDK 621** everywhere).
- **Portable toolchain (gitignored in `native/.toolchain/` and `native/third_party/`):**
  - Official Microsoft **MSVC 19.44 (`14.44.35207`)** (`C++23`), **Windows 11 SDK `10.0.26100.0`**, **CMake `4.5.1`**, **Ninja `1.13.2`**, **Slang `v2026.23.1`**.
  - SDKs: **Agility SDK `1.621.0`**, **D3D12MA `v3.3.0`**, **Meta Yoga `v3.2.1`**, **meshoptimizer `v1.3`**, **WinPixEventRuntime `1.0.240308001`**, **NVIDIA Streamline `v2.14.16`**, **DirectML `1.15.4`**, **JoltPhysics `v5.7.0`**.
- **Build & Verify:**
  - Build: `cmd /c "c:\Framge_gimini\native\build.cmd RelWithDebInfo"`
  - Unit + HASH + SplinePatch + DX12 500k hardware test: `c:\Framge_gimini\native\build\RelWithDebInfo\frame_tests.exe`
  - Web ↔ Native sync gate: `node c:\Framge_gimini\tests\web-sync-contract.mjs`
  - Live 500k benchmark: `frame_native.exe --benchmark [--overview] [--solid --lod] --count=500000 --frames=90`
  - Open real web `.hash` scene: `frame_native.exe --open=models\car.hash`
- **Every executable MUST invoke `FRAME_EXPORT_DX12_AGILITY_SDK()`** once in its main `.cpp` so Windows loads `.\D3D12\D3D12Core.dll` (version 621).

## Module Boundaries & WASM-Clean Core

- **Platform-agnostic libraries (`src/core/`, `src/scene/`, `src/geometry/`, `src/io/`):**
  - **ZERO `<windows.h>` or `<d3d12.h>` includes.** Keep strictly portable C++23 so core geometry, HASH, SplinePatch, and scene kernels can compile to WASM for web unification.
- **Direct DX12 / Windows libraries (`src/gpu/`, `src/render/`, `src/ui/`, future `src/sim/`, `src/ai/`):**
  - Talk directly to `ID3D12Device10`, `ID3D12GraphicsCommandList7`, Enhanced Barriers, `D3D12MA`, and SM 6.6 `ResourceDescriptorHeap`.
  - **Three hardware queues** on one device: `DirectQueue` (Graphics/VisBuf/DXR/DLSS/UI), `ComputeQueue` (Async Compute: DirectML pose, XPBD hair/cloth, BLAS refit), `CopyQueue` (DMA asset streaming, Media Foundation webcam frames).
- **Shared Slang Shaders (`shaders/`):**
  - Compiled with `-matrix-layout-column-major` to SM 6.6 DXIL.
  - Shared math modules under `shaders/shared/` (`frame_pbr.slang`, `frame_curvature.slang`) compile **simultaneously** to DXIL and WebGPU WGSL (`build/<cfg>/shaders/wgsl/*.wgsl`). Keep shared BRDF/AgX/SSS/Glass/Curvature math there instead of duplicating between native and `index.html`.

## Core Performance Invariants

1. **500k+ Object SoA Scene (`SceneStore`):**
   - Flat cache-aligned SoA arrays indexed by generational 32-bit `EntityId` + stable 128-bit `Guid128` (HASH compatible).
   - Hierarchy sorted by topological depth (`depth 0..N`) for lock-free parallel `JobSystem` evaluation; sparse dirty bitsets avoid touching static objects.
   - **Floating Origin Sector (`kRebaseRadius = 128 m`):** CPU maintains exact `Float64` (`Mat4d`) world transforms & pivots; GPU receives `Float3x4` relative to `gpuOrigin`. Normal orbit/pan/zoom uploads **0 bytes** of the instance buffer (only 576B `FrameConstants` CBV) while keeping `<0.015 mm` Float32 precision at 10+ km.
2. **Zero-AS Packed Compute Meshlet Cull + Direct `MS+PS` Visibility Buffer:**
   - One unified SM 6.6 bindless mega-heap (no dual buffer/paged-texture backends).
   - **2-Pass Hi-Z Occlusion Culling** (Reverse-Z `D32_FLOAT`, min-depth mip chain; Pass 1 culls against `prevViewCameraRel` + prev Hi-Z, Pass 2 retests occluded instances against fresh Hi-Z -> zero popping).
   - **No Amplification Shader:** small/medium CAD parts (`<= 8` meshlets) run inline normal-cone + frustum meshlet culling inside `csCullInstances`; large hero meshes (`> 8` meshlets) run full 64-lane waves in `csCullLargeMeshlets`. Both wave-compact into `DrawMeshlets[]` for one `ExecuteIndirect(DispatchMesh)` (`dimX <= 1024, dimY <= 65535`).
   - Direct `msMeshletEmit` uses `SV_CullPrimitive` for closed-solid backface culling (det-aware for reflected Symmetry!), frustum reject, and exact sub-pixel empty-coverage reject (`floor(sMin - 0.5) == floor(sMax - 0.5)`), while keeping open CAD sheets 100% two-sided in the same PSO.
   - **Source-owned Silhouette LOD1:** `buildMeshlets` optionally appends a compact 1–2 meshlet silhouette proxy reusing exact original vertices; active ONLY in Solid viewport below `10 px` diameter when `enableAutoLod` is on. Wireframe, Curvature, Picking, Path Tracer, and Export ALWAYS use exact `LOD0`.
   - **64-bit Visibility Buffer (`R32G32_UINT`):** `vis.x = 0` is background (hardware fast-clear); `vis.x = instanceIdx + 1`, `vis.y = (localMeshlet << 8) | localTri`. Feeds single-pass compute PBR/Wire/Curvature shading, exact `R16G16_FLOAT` Motion Vectors (DLSS-RR ready), and 1-thread `0.005 ms` GPU picking.
3. **Native HiDPI UI (`src/ui/`):**
   - Zero WebView2/Chromium. **Meta Yoga v3.2.1** CSS Flexbox layout + **DirectWrite** physical-pixel ClearType glyph atlas + single-draw-call batched analytic SDF shader (`~0.015 ms` GPU). Supports Per-Monitor DPI v2 + user UI zoom + detached multi-window Win32 SwapChains sharing one `ID3D12Device`.
4. **Living Web Frame Coordination:**
   - Do not modify `index.html` unless performing an explicit synchronized contract change; record all cross-engine sync items in `native/WEB_SYNC.md`.
   - Keep procedural/surface generators (`SplinePatch`, `Extrude`, `Unite`, `Boolean`, `Retopology`) strictly decoupled behind data-only generator interfaces (both CPU `IGeometryGenerator` and upcoming GPU-compute `IGpuGeometryGenerator` matching web's unified GPU RMF-Ribbon SplinePatch).

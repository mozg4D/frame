# Web (`index.html`) ↔ Native (`native/`) Sync Log

## Current automated qualification

The historical implementation status below is not a current all-features test
certificate. [JS/native testing](../tests/NATIVE_TESTING.md) describes the common
API scenarios, original JS suite reuse, real desktop `--ai-pipe` mode, portable
CTest suites, source-bound build receipts, and measured GCC execution coverage.
Schema rejection coverage is recorded separately from successful behavior.

The regression suite exposes remaining API mismatches and invalid empty Boolean
results in the shipped WASM artifact. Native callback lifetime, numeric/JSON
validation, effective-crease history, and `view.project.point` fixes are covered
by focused CPU regressions; the desktop projection override has the same world-mm
correction. Native source edits do not rebuild the shipped WASM or `Frame.exe`.
Actual Windows/DX12 and browser WebGPU qualification requires those dedicated
hardware lanes. `tests/web-sync-contract.mjs` checks shader source constants and
HASH interoperability; its source inspection is not shader compilation or a GPU
execution pass.

Журнал архитектурных, форматных и шейдерных контрактов, синхронизированных между нативным DX12-движком (`native/`) и веб-версией Frame (`index.html`).

> **Правило работы:** при изменении общего формата, геометрии, камеры или шейдерной математики обновлять оба движка и подтверждать паритет тестами `tests/web-sync-contract.mjs` и `native/build/<cfg>/frame_tests.exe`.

---

## Статус синхронизации

| ID | Область | Суть изменения | Направление | Статус |
| --- | --- | --- | --- | --- |
| SYNC-001 | `SplinePatch` | Зафиксирован data-only контракт (`SPL1 AuthoringBlob → CanonicalMesh`) в `native/src/geometry/spline_patch.{hpp,cpp}`: кодек `SPL1` (`0x31504C53`), все 27 `SplineShapeType`, Gregory 2..5-сторонние патчи + ear-clip плоские крышки, аналитические нормали, face-varying `PatchUvTable`, signed-volume ориентация замкнутых оболочек, `splinePatchLodChain`, биты рёбер клетки в `GpuVertex::edgeFlags`, генератор `SplinePatchGenerator : IGeometryGenerator`. | Web → Native | Реализовано и проверено |
| SYNC-002 | Precision / Camera | В `index.html` внедрена Float64 origin-relative упаковка матриц `ObjectFrame` (бит `flags.x & 2u`, хелпер `objectCenterOffset` в `POSE_WGSL`), сплайновых клеток (`writeSplineDisplayFrame`), GPU snap readback и `FramePathTracer` (точный Float64 `-(inv3x3 * (t - origin))` без катастрофического сокращения). Публичный 144-байтный `cameraUniform` и `CAMERA_RELATIVE_WGSL` для плагинов сохранены без изменений. | Native → Web | Реализовано и проверено |
| SYNC-003 | Шейдеры (`Slang`) | Созданы общие Slang-модули `native/shaders/shared/frame_pbr.slang` (multi-scatter GGX BRDF, Smart Glass, Smart SSS, точный AgX tonemap с матрицами inset/outset из `index.html`, Oct16 normal pack/unpack) и `native/shaders/shared/frame_curvature.slang` (`curvTriII`, `curvEigen2`, `curvTransformMetrics`, `curvHeatmap`), плюс `wgsl_exports.slang`. Сборка `CMake` компилирует их одновременно в DXIL SM 6.6 (`visbuf_shade.slang` + `ShadingMode::Curvature`) и WebGPU WGSL (`shaders/wgsl/frame_pbr_shared.wgsl`, `frame_curvature_shared.wgsl`). | Shared (`Slang → DXIL/WGSL`) | Реализовано и проверено |
| SYNC-004 | Формат `HASH` | Реализован полный бинарный кодек `HASH` v1 в `native/src/io/hash_codec.{hpp,cpp}` и беззависимостный RFC 1952/1951 `gzip_codec.{hpp,cpp}`: все 26 GUID `K.*`, типы `0/3/4/5/6/7/8`, флаги `ZIP(256)`/`PREDICT(512)`/`CHUNKED(1024)`, точные предикторы `Float32`/`Uint32`, дерево `FrameValue` (теги `0..14`), двусторонний `importHashToScene` / `exportSceneToHash` с материалами (`frameMaterialKeys[0..19]`), иерархией, `SPL1` и CLI `--open=<path.hash>` в `frame_native.exe`. | Bidirectional | Реализовано и проверено |
| SYNC-005 | Floating Origin Sector | Секторная схема `kRebaseRadius = 128 м` (`128000 мм`) синхронизирована в `native/` и `index.html` (Modeling Viewport `syncFloatingOriginSector` + `FramePathTracer.syncFloatingOrigin`): 0 ребейзов при обычном орбите внутри 128 м, бесшовный ребейз всех активных/пассивных видов на > 128 м, точность `Float32 < 0.015 мм` на 10+ км (`0.000013 мм` в Modeling Viewport и `0.000046 мм` в PathTracer на 10 км). Телеметрия доступна в `canvas.dataset.floatingOrigin` и `window.frameAI.call('diagnostics.frame')`. | Native → Web | Реализовано и проверено |
| SYNC-006 | GPU RMF-Ribbon `SplinePatch` | В `index.html` (коммит `47481f3`) внедрён единый GPU-движок поверхностей `SplinePatch` на RMF-Ribbon с per-edge сабдивижном. В `native/` реализованы платформо-независимые `IGpuGeometryGenerator` (`native/src/geometry/gpu_geometry_generator.hpp`) + `RmfRibbonPlan` (`rmf_ribbon_plan.{hpp,cpp}`: 2..5-сторонние кривые патчи, смешанный per-edge сабдивижн, 6+-угольные плоские крышки, замкнутая ориентация), Slang SM 6.6 compute-шейдеры `native/shaders/spline_rmf_ribbon.slang` (`csPrepEdges` / `csPrepCells` / `csEvalAliases`) и DX12 Async Compute Queue генератор `Dx12SplinePatchGenerator` (`native/src/render/gpu_spline_patch.{hpp,cpp}`), записывающий `GpuVertex[]` прямо в VRAM без CPU-readback (`unique-patches.hash`: 2 304 ячейки → 112 896 вершин, 165 888 треуг. за ~3.4 ms на RTX 3060). | Web → Native | Реализовано и проверено |
| SYNC-007 | Zero-AS Meshlet Cull + LOD1 | В `native/` убран Amplification Shader: переход на упакованный Compute Meshlet Cull + Direct `MS+PS` (`SV_CullPrimitive` для замкнутых тел и sub-pixel reject) + опциональный source-owned LOD1 (<10 px только в Solid вьюпорте, аналог 12 px preview для Plants в вебе). Ускорение худшего сценария на 382k видимых объектов: `13.1 ms → 4.44 ms` (198–225 FPS на RTX 3060). | Native only (DX12) | Реализовано и проверено |
| SYNC-008 | DXR 1.1 Path Tracer + DLSS-RR | В `native/` реализован аппаратный DXR 1.1 `RayQuery` Path Tracer (`shaders/dxr_pathtrace.slang`, `dxr_resolve.slang`, `src/render/dxr_{accel,pathtracer}.*`) поверх общего `shaders/shared/frame_pbr.slang` (Smart Glass thin/solid Snell+Beer-Lambert, Smart SSS local-BLAS thickness probe, AgX tonemap, `K.faces`, WIC bindless, Floating Origin TLAS) + NVIDIA Streamline `v2.14.16` (`src/gpu/streamline_bridge.*`: DLSS-RR / DLSS-SR / Reflex / авто-детект DLSS-G) + Progressive A-Trous fallback и композитинг `Render`/`Render+Wire` без сброса аккумуляции на hover/select. | Shared (`frame_pbr.slang`) + Native DX12 | Реализовано и проверено |
| SYNC-009 | Dual-Mode GPU `SplinePatch` (`CAD` + `Organic`) | Перенесены обновления `SplinePatch` из `index.html` (`cee94b8` + `cef0e61`): режимы `CAD` (3-pass RMF-Ribbon, 16-step интеграл поворота касательной, `applyNormalTwistSubdivs`, прогрессивные 2:1 концентрические переходы, сохранение узких 1-row полос, симметричная сшивка и плоские крышки с отверстиями через 2D ear-clipping) и `Organic` (`subdivision 1..256` с лимитом `kFastPatchMaxQuads = 2,000,000`, 1-pass compute-шейдер `csOrganicEval` в `spline_rmf_ribbon.slang` -> `rmf_organic_eval.dxil` для 16-pt Ferguson quad / 10-pt Farin tri / digon / Charrot-Gregory pent / flat cap), Auto LOD-цепочка `1..256` и живая интеграция `Dx12SplinePatchGenerator` в `frame_native.exe` на `ComputeQueue`. | Web → Native | Реализовано и проверено |
| SYNC-010 | Полное ядро Frame Core (`Full Parity`) | Реализован полный паритет ядра Frame в `native/`: все 27 канонических `SplineShapeType` (параметрические тела, DIN-крепеж `Bolt`/`Nut`/`Washer`, `Text`/`Gear`/`Pulley`/`Helix`/`Polyhedron`), 16 процедурных растений `FramePlants`, объёмный SDF/Dual-Contouring `Unite`, `Target` (+X кратчайший поворот), многоосевая `Symmetry` (X/Y/Z 2/4/8), `Surface Cloner` + детерминированный `Random PSR`, теги `MorphTag`/`SplinePhysicsTag`/`CurvatureTag`, расширенные полигональные и сплайновые инструменты, I/O (`PLY`/`VTK`/`3MF`/`SVG`/`DXF`/`.gltf`+morph+anim), `Solid`/`Render`/`Off` × `Isoparms`/`Wire`/`Off`, Viewport Smart Glass, `SceneDocStore`, `AuthorDataStore` (CAS + tombstones) и JSON-мост `frameAI`. Проверено на реальных сложных веб-фикстурах (`spline-surface-zoo.hash`, `engineering-zoo-1000.hash`, `boolean-meltus8.hash`, `forest-100m.hash`, `october25-render.hash`, `stock-sedan.hash`). | Bidirectional | Реализовано и проверено |
| SYNC-011 | Полный функциональный паритет ядра (`Stage 3.10`) | Доведены до полного паритета с `index.html`: 591-глифовый шрифт Droid Sans (`frame_font_data.hpp`), полные DIN `M1.6..M30`, Hermite QEF Dual Contouring `Unite`, все 9 режимов шейдинга в `HASH` v1 (`render`/`render-wire`/`render-isoparms` после 6 legacy), потоковая запись `kFlagChunked` (>1.5 MiB) и сохранение `unknownRecords`, экспорт/импорт 11 форматов (включая STEP AP214 + `POLY_LOOP`, многокомпонентный 3MF, SVG `A/S/T`, DXF `SPLINE`/`BULGE`, standalone `.gltf`, HTML 3D Player), `CustomProperty` + `PointDeformTrack` анимация и 1D/2D/3D Curves Editor, `MorphMode::Solve/Edit` + glTF skin baking, `FrameFields` (CAS), декларативный `frame.scene-control`, `frameAI` `$ref` batching + `measure.gap`/`diagnostics.normals` + CLI `--ai-pipe`. | Bidirectional | Реализовано и проверено |
| SYNC-012 | Core Fidelity, 500k Perf Recovery & True `index.html` Parity (`Stage 3.11`) | Восстановление 500k perf (`1.661 ms` Solid / `1.865 ms` Solid+Iso), WBOIT + GGX IBL, Native Line Pass, Quad-View DXR, Detached Viewports & Tool Windows, Win32 `WM_POINTER*` touch, Auto-Split/Rejoin неизменяемого `Default`, 32-пресетный `FrameNormalMaps`, Cubic UV Box `K::projection`, multi-`CurvatureTag` + бинарный `K::faces`, канонический веб `K::camera` (27-Float64 `validNativeCamera`), `K::light` (3-Float64 Kelvin/intensity/radius), полный конверт `FrameAuthorData` (`records`/`retired`), `parameters.animation` + `global.frame/total`, реальный WebGPU `index.html` HTML Player (`window.frameHTMLPlayer`), аналитический STEP AP214 (`SPHERICAL`/`CYLINDRICAL`/`B_SPLINE_SURFACE_WITH_KNOTS`), `SceneDocStore` diff-undo + 1s word-coalescing + 4M UTF-16 cap, рекурсивный `FileInstance` с детекцией циклов и `isRuntimeExternal`, все **120** канонических инструментов `window.frameAI` (`frame_ai_tools.cpp`), WASM-чистый `PluginHost` (`plugins/*/manifest.json`), декларативный рантайм формул `Scene Control` и веб-совместимый Share URL `#scene=v1.<base64url(gzip(hash))>`. | Bidirectional | Реализовано и проверено |
| SYNC-013 | Единое C++23 WASM-ядро в Web PWA (`Stage 5 Phase 1+2`) | Платформо-независимое C++23 ядро (`core`/`geometry`/`scene`/`io` + `meshoptimizer`, `-O3 -flto -msimd128 -fno-exceptions -fno-rtti`, Standalone WASM без Emscripten JS-glue) скомпилировано через портативный Emscripten 7.0.1 (`native/wasm/*`, `native/build-wasm.cmd`) в `wasm/frame-core.wasm` (`1.87 MiB` raw / `511 KiB` Brotli) и интегрировано в `index.html` (`FrameWasmCore` / `window.frameWasm`), `frame-sw.js` (offline cache `CORE`) и `tools/serve.py` (`application/wasm`). Гибридное ускорение `FrameHash` + параллельного пула `hashWorker` (передача скомпилированного `WebAssembly.Module` в воркеры: fused WASM `hashDecodeBlock`/`hashEncodeBlock` для блоков `<=128 KiB`/`<64 KiB` и native `DecompressionStream`/`CompressionStream` + WASM `hashPreparePredict`/`hashRestorePredict` для чанков >128 KiB → `car.hash` 7.1× быстрее), экспорт C++23 ядер (`boolean`, `unite`, `retopoQem`, `isotropicRemesh`, `subdivide`, `taubinSmooth`, `planeSlice`, `splinePatchEval`/`RmfPlan`, `paramSolidFromSpl1`, `uvProject`, `proceduralPlant`, 11-форматный `ioConvert`, `hashToShareUrl`), телеметрия `diagnostics.frame.wasm`, graceful-пропуск в standalone HTML Player, фикс `BUG-P032` (регистронезависимые физические единицы SVG в `decodeSVG`). | Native → Web (Shared C++23) | Реализовано и проверено |

---

## Реестр канонического формата `HASH` v1 (SYNC-004)

- **Заголовок записи (26 байт, little-endian):** `u16 encoding` (`baseType | flags`) + `u8[16] id` (128-bit GUID, XOR-адресация `owner ^ field`) + `u64 payloadByteLength`.
- **Базовые типы (`RecordType`):**
  - `0` (`Bytes`) — сырые байты (`type`, `flags`, `units`, `SPL1` spline blob, изображения).
  - `3` (`Uint32`) — 32-битные беззнаковые (`version`, `indices`, `faces`).
  - `4` (`Ids`) — массив 16-байтных GUID (`all`, `parent`, `materials`, `assets`, `tags`, `maps`, `material`).
  - `5` (`Float32`) — 32-битные float (`positions`, `uv`).
  - `6` (`Float64`) — 64-битные float (`camera`, `matrix[12]`, `pivot[12]`, `parameters[20]` материала, `projection`, `light`).
  - `7` (`Text`) — UTF-8 строка (`name`, `path`).
  - `8` (`Value`) — бинарное дерево `FrameValue` (теги `0..14`: null/undefined/false/true/int32/f64/string/array/object/typed arrays; используется для `creaseAngle`, `patchUV`, `physics`, `curvature`/`morph` тегов, таймлайна, `authorData`).
- **Флаги кодирования:** `ZIP = 256` (RFC 1952 gzip), `PREDICT = 512` (3-осевой XOR + 4 байтовые плоскости для `Float32`; фазовый zigzag-varint для `Uint32`), `CHUNKED = 1024` (блоки по `1.5 MiB` для крупных мешей).
- **26 канонических GUID-ключей (`FrameHash.K` / `frame::hash::K`):**
  `spline`, `version`, `all`, `type`, `name`, `parent`, `flags`, `positions`, `indices`, `camera`, `matrix`, `pivot`, `units`, `zero`, `materials`, `assets`, `tags`, `parameters`, `maps`, `path`, `image`, `material`, `faces`, `projection`, `uv`, `light`.
- **Материалы (`K.materials` → `address(uid, K.parameters)`):** 20 `Float64` значений по канонической схеме `frameMaterialKeys` (`index.html` и `native/src/scene/material.hpp`):
  `[h, s, l, emm, rough, metal, opac, bump, opacityChannel, roughChannel, metalChannel, aoChannel, alphaMode, alphaCutoff, aoStrength, heightBump, normalY, ior, sss, sssRadius]`, плюс 8 слотов карт `K.maps` (`frameMapFields`: `albedo, opacity, roughness, metallic, ao, bump, normal, emissive`), встроенные изображения `K.assets` (`K.image`/`K.path`, декодируемые через WIC в DX12 Bindless SRV с мипмапами) и per-triangle маски материалов `K.faces` (упакованные в 8-битный слот `meshletTriangles[24..31]`, с поддержкой authored UV и Frame Cubic Triplanar UV в `visbuf_shade.slang`).
- **Spline Authoring Blob (`K.spline`):** magic `SLP1` (`0x31504C53`), `u8 type (0..26)`, `u16 paramCount`, `bool hasData`, затем `SplineCageData` v2/v3/v4 (`vertices`, `segments`, `sequences`, `freeHandles`, `sourceCells`).

---

## Общие Slang-модули (`Slang → DXIL + WGSL`, SYNC-003)

| Исходник Slang | DXIL (SM 6.6) | WebGPU WGSL | Покрытие |
| --- | --- | --- | --- |
| `native/shaders/shared/frame_pbr.slang` | `visbuf_shade.dxil`, `shared_pbr_eval.dxil` | `wgsl/frame_pbr_shared.wgsl` | Multi-scatter GGX BRDF, Smart Glass (Fresnel + Beer-Lambert), Smart SSS slab, AgX tonemapping (inset/outset + punchy look), sRGB, Oct16 normals |
| `native/shaders/shared/frame_curvature.slang` | `visbuf_shade.dxil`, `shared_curv_eval.dxil` | `wgsl/frame_curvature_shared.wgsl` | Rusinkiewicz II-tensor (`curvTriII`), собственные значения (`curvEigen2`), трансформация метрик (`curvTransformMetrics`), тепловая карта (`curvHeatmap`), `ShadingMode::Curvature` (клавиша `5`) |

---

## Проверки и регрессия

- **Веб CPU-контракты и кросс-движковая синхронизация:**
  - `node tests/web-sync-contract.mjs` — Floating Origin Sector (Modeling Viewport + PathTracer, `< 0.015 мм` на 10 км), Slang DXIL/WGSL паритет, двусторонний бинарный round-trip `Web FrameHash ↔ Native C++ hash_codec`.
  - `node tests/camera-relative-depth.mjs`, `tests/camera-shader-order.mjs`, `tests/spline-depth.mjs`, `tests/spline-palette.mjs`, `tests/perspective-clipping.mjs`, `npm run test:hash:cpu`.
- **Веб GPU-проверки (Chrome WebGPU):** `tests/plain-polygon-lines-browser.mjs --headless`, `tests/surface-wire-pan-browser.mjs --headless`.
- **Нативные тесты и DX12 железо:** `native/build.cmd RelWithDebInfo && native/build/RelWithDebInfo/frame_tests.exe` (включая загрузку реальных веб-фикстур `models/car.hash`, `models/human-female-1-standing.hash`, `tests/scenes/spline-surface-zoo.hash` [WIC bindless PNG], `tests/scenes/october25-connected.hash`, `tests/scenes/october26-cube.hash`, `tests/scenes/component-square.hash`, `tests/scenes/unique-patches.hash` [165,888 tris из 2,304 ячеек: CPU Gregory + DX12 ComputeQueue GPU RMF-Ribbon], `tests/scenes/morph-hands.hash`, Editor Core [CommandBus/Gizmo/Polar/Click-Stack/Expr], DX12 MaterialSystem/`K.faces`, DX12 500k VisBuf + GPU Marquee + `ShadingMode::Curvature`).

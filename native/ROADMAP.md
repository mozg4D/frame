# Frame + Neira Native Engine — Multi-Stage Roadmap & Chat Handoff

> **Как запускать следующий этап в новом чате:** просто напиши **`продолжай с native`**.  
> Новый агент должен сначала прочитать `native/AGENTS.md`, `native/ROADMAP.md` и `native/WEB_SYNC.md`, проверить `git status` / `git log -n 5`, и сразу перейти к текущему активному этапу ниже.

---

## Выполненные этапы (проверено на RTX 3060 + Ryzen 7 3800X)

### ✅ Этап 0 — Портативный тулчейн и SDK (`native/.toolchain/`, `native/third_party/`)
- MSVC `19.44.35230` (C++23), Win11 SDK `10.0.26100.0`, CMake `4.5.1`, Ninja `1.13.2`, Slang `v2026.23.1`.
- Agility SDK `1.621.0`, D3D12MA `v3.3.0`, Yoga `v3.2.1`, meshoptimizer `v1.3`, WinPix `1.0.240308001`, Streamline `v2.14.16`, DirectML `1.15.4`, JoltPhysics `v5.7.0`.

### ✅ Этап 1 + Оптимизация худшего сценария — DX12 VisBuf Engine на 500 000 объектов + HiDPI Yoga/DirectWrite UI
- Реализованы: `frame_core`, `frame_scene` (500k SoA + Float64 Floating Origin Sector 128м + Delta Undo/Redo), `frame_geometry` (64-tri Meshletizer + авто-детектор замкнутых тел + source-owned LOD1), `frame_gpu` (прямой DX12 Agility 621, 3 очереди, Enhanced Barriers, SM 6.6 Bindless, GPU Profiler, Win32 Per-Monitor DPI v2 многооконность), `frame_render` (**Zero-AS Packed Compute Meshlet Cull + Direct `MS+PS` с `SV_CullPrimitive` + 2-Pass Hi-Z + 64-bit VisBuf + Motion Vectors + 1-thread GPU Pick**), `frame_ui` (Meta Yoga CSS Flexbox + DirectWrite ClearType + SDF батч).
- **Эталонные замеры на NVIDIA GeForce RTX 3060 (1440×860, 500 000 объектов):**
  - Рабочий ракурс (Hero + 500k город, `Solid+Wire`, exact `LOD0`): **1.87 ms GPU (535 FPS)**, `NativeUI = 0.016 ms`, `Pick = 0.005 ms`.
  - Худший случай (`--overview`, 375k видимых объектов, `1.73M` мешлетов ≈ 105M треуг., exact `LOD0`): **13.2 ms GPU (76 FPS)**.
  - Худший случай (`--overview --solid --lod`, 382k видимых объектов, source-owned LOD1 `<10 px`): **4.44 ms steady-state / 6.24 ms avg (160–225 FPS)** — ускорение VisBufPass1 в **3×** (`11.3 ms → 3.6–3.8 ms`).

### ✅ Web ↔ Native Sync (`SYNC-001..SYNC-007`)
- Бинарный кодек `HASH` v1 + RFC 1952 Gzip (`src/io/hash_codec.*`) с полной поддержкой `K.materials` (20 `frameMaterialKeys`), `K.assets` (`K.image`/`K.path`), `K.faces` per-triangle масок, `K.uv`, иерархии и `SPL1`; загрузка реальных веб-сцен (`models/car.hash`, `models/human-female-1-standing.hash`, `tests/scenes/*.hash`).
- `SplinePatch` SPL1 кодек и CPU Gregory-оценщик (`src/geometry/spline_patch.*`) + **SYNC-006 GPU RMF-Ribbon `SplinePatch`** (`IGpuGeometryGenerator`, `RmfRibbonPlan`, `shaders/spline_rmf_ribbon.slang`, `Dx12SplinePatchGenerator` на DX12 Async `ComputeQueue` без CPU-readback: `unique-patches.hash` — 2 304 ячейки → 112 896 вершин, 165 888 треуг. за **2.72 ms** на RTX 3060).
- Двойная компиляция общих шейдеров `Slang → DXIL + WGSL` (`shaders/shared/frame_pbr.slang`, `frame_curvature.slang`).
- Синхронизированный Floating Origin Sector 128 м в обоих движках (`node tests/web-sync-contract.mjs` — pass).

### ✅ Этап 2 — Редакторское ядро Frame + Материалы/Текстуры + Native UI + GPU RMF-Ribbon `SplinePatch`
- **Единая система материалов и Bindless-текстур (`src/scene/material.hpp`, `src/render/material_system.{hpp,cpp}`, `shaders/visbuf_shade.slang`):**
  - Подняты все 20 канонических параметров `frameMaterialKeys` из `HASH` + 8 слотов карт (`K.maps`), декодирование встроенных PNG/JPEG/BMP/WebP (`K.assets`) через WIC с генерацией мипмапов в DX12 `ResourceDescriptorHeap`.
  - Поддержка per-triangle масок материалов (`K.faces`, упакованных в свободные биты `[24..31]` `meshletTriangles` без оверхеда для 500k сцен), сглаживающих нормалей с `creaseAngleDeg = 44°` и сплитом UV-швов, authored UV и Frame Cubic Triplanar UV с аналитическими `SampleGrad`-производными.
  - Визуально и аппаратно проверено на `models/car.hash` (10 мат., 9 масок, **0.26 ms GPU**), `models/human-female-1-standing.hash` (10 мат., 10 масок, **0.25 ms GPU**) и `tests/scenes/spline-surface-zoo.hash` (11 мат., встроенный PNG-чекер через WIC).
- **Интерактивные инструменты редактора (`src/editor/` — 100% WASM-clean):**
  - Типизированный `CommandBus` (`command_bus.{hpp,cpp}`) с валидацией схемы аргументов и конечности `Float64` матриц до мутации сцены + журнал на 256 записей.
  - Комбинированный 3D **Transform Gizmo** (`transform_gizmo.{hpp,cpp}`: Move/Rotate/Scale + Pivot Edit, итеративная полярная декомпозиция Хайема без накопления shear, замороженное отражение к камере на весь жест, отмена по `Escape`, единый Undo-коммит).
  - **GPU Marquee Selection** (`shaders/marquee.slang`, `VisBufRenderer::marqueeSelectSync`: 128 KB атомарный битсет поверх 64-битного Visibility Buffer) + `ClickStackPicker` (циклическое переключение перекрытых/прозрачных объектов) + парсер конечных выражений `parseFiniteExpression`.
- **Нативный UI редактора на Meta Yoga + DirectWrite (`src/ui/editor_ui.{hpp,cpp}`, `shaders/ui_sdf.slang`, `src/app_frame/main.cpp`):**
  - Единый SDF-батч расширен до AA-капсул, AA-треугольников (для 3D Gizmo) и bindless-текстурных свотчей.
  - Верхний тулбар, виртуализированный **Objects Browser** (рендерит ~30 видимых строк даже при 500 000 объектов), **Attributes / Coordinate Manager** (Float64 Pos/Rot/Scl с текстовым вводом выражений и скрабом меток X/Y/Z), живой **Material Inspector**, нижняя **Materials Shelf**, нативные Win32 диалоги Open/Save `.hash`, `Ctrl+Z`/`Ctrl+Y`/`P`/`M`/`Z`/`Delete`.
- **Эталонные замеры Этапа 2 на RTX 3060 (1440×860, с полным редакторским UI + MaterialSystem):**
  - 500 000 объектов (рабочий ракурс, `Solid+Wire`, exact `LOD0`): **1.74 ms GPU (574 FPS)**, `NativeUI = 0.048 ms`.
  - 500 000 объектов (худший случай `--overview --solid --lod`, 383k видимых): **4.39 ms GPU (228 FPS)**, `NativeUI = 0.046 ms`.
  - `unique-patches.hash` (2 304 SplinePatch-ячейки → 165 888 треуг. на `ComputeQueue`): **2.72 ms** без CPU-readback.

### ✅ Этап 3 — Аппаратный DXR 1.1 Path Tracer + NVIDIA Streamline (DLSS-RR / DLSS-SR / Reflex)
- **Ускоряющие структуры DXR 1.1 (`src/render/dxr_accel.{hpp,cpp}`, `shaders/dxr_tlas_build.slang`):**
  - Компактифицируемые статические `BLAS` (`ALLOW_COMPACTION`, экономия **52–54% VRAM**) и обновляемые `BLAS` (`ALLOW_UPDATE` + in-place refit на `ComputeQueue` за **0.099 ms** — готово к деформациям Morph/Neira/SplinePatch) поверх общих `MegaVertices[]` из `VisBufRenderer` (0 дублирования вершин!).
  - GPU-сборщик `D3D12_RAYTRACING_INSTANCE_DESC[]` (`csBuildTlasInstances`) для двухуровневого `TLAS` с Floating Origin Sector 128 м (`Float3x4` инстансы до 500 000 объектов; TLAS обновляется только при изменении структуры/трансформов/видимости — 0.000 ms на орбите камеры).
- **Slang DXR 1.1 Inline `RayQuery` Path Tracer (`shaders/dxr_pathtrace.slang`, `shaders/dxr_resolve.slang`, `src/render/dxr_pathtracer.{hpp,cpp}`):**
  - Единый физический BRDF из `shaders/shared/frame_pbr.slang`: GGX VNDF + Multi-Scatter + мягкие студийные тени NEE + **Smart Glass** (тонкие стёкла и замкнутые диэлектрики Snell/TIR/Beer-Lambert) + **Smart SSS** (толщинный зонд по локальной геометрии) + Emissive + студийный HDR-купол и контактная тень на полу + per-triangle `K.faces` и WIC bindless-текстуры.
  - Вывод полного комплекта G-буферов для DLSS-RR (`NoisyHDR`, `DiffuseAlbedo`, `SpecularAlbedo` по `EnvBRDFApprox2`, упакованные `WorldNormal+Roughness`, Reverse-Z `Depth`, неджиттерные UV `MotionVectors`, `SpecHitDistance`) + встроенный **Progressive + 5×5 edge-stopping A-Trous fallback** при выключенном DLSS или на не-RTX GPU.
- **Интеграция NVIDIA Streamline `v2.14.16` (`src/gpu/streamline_bridge.{hpp,cpp}`):**
  - Динамическая загрузка подписанного `sl.interposer.dll` (Manual Hooking `eUseManualHooking` без прокси-оверхеда на `D3D12MA`/Agility 621/Enhanced Barriers) + безопасный runtime-fallback.
  - На RTX 3060 проверены и активны: **DLSS Ray Reconstruction (DLSS-RR)** (`DLAA` / `Quality` / `Balanced` / `Performance`), **DLSS Super Resolution (DLSS-SR)**, **NVIDIA Reflex + PCL маркеры**; автоматическая детекция и пропуск **DLSS-G** (включится автоматически на RTX 40/50).
- **Интеграция в редактор (`Render` / `R+Wire` в `main.cpp`, `editor_ui.{hpp,cpp}`):**
  - Кнопки тулбара `Render` (`6`), `R+Wire` (`7`), переключатель режимов `DLSS-RR` (`R`), живая телеметрия SPP / разрешения / DLSS-статуса и GPU-таймингов (`DxrPathTrace`, `DLSS-RR`, `PtResolve`, `NativeUI`).
  - Композитинг моделирующего оверлея (wireframe, выделение/hover-ободок, сетка, 3D Gizmo, Yoga UI, 1-thread GPU Pick и GPU Marquee) поверх Path Tracer **без сброса аккумуляции при движении курсора и кликах выделения**.
- **Эталонные замеры Этапа 3 на RTX 3060 (1440×860, с полным UI + живым GPU-пикингом):**
  - `models/car.hash`: **DLSS-RR Quality (`960×573 → 1440×860`) = 6.33 ms GPU (158 FPS)** (`DxrPathTrace = 0.183 ms`, `DLSS-RR = 5.71 ms`); **Progressive 1440×860 = 0.83 ms GPU (1 207 FPS)**.
  - `models/human-female-1-standing.hash`: **DLSS-RR Quality = 6.29 ms GPU (159 FPS)**; **Progressive = 0.82 ms GPU (1 213 FPS)**.
  - `tests/scenes/spline-surface-zoo.hash` (WIC PNG текстуры + 128k вершин SplinePatch): **DLSS-RR Quality = 6.22 ms GPU (155 FPS)** (`DxrPathTrace = 0.197 ms`).
  - **500 000 объектов (живой орбит камеры, полный multi-bounce DXR GI + DLSS-RR Quality):** **9.20 ms GPU (108.7 FPS)** (`DxrPathTrace = 1.73 ms`, `DLSS-RR = 6.04 ms`).
  - **Регрессия 500 000 объектов VisBuf `Solid+Wire`:** **1.75 ms GPU (572 FPS)** — без регрессии.

### ✅ Этап 3.5 — Полное ядро CAD-приложения Frame (Core Application — 100% WASM-clean ядро + DX12 Multi-View)
- **Единая хронологическая история Undo/Redo (256 MiB), сцена и генераторы (`src/scene/scene_store.{hpp,cpp}`, `src/editor/command_bus.{hpp,cpp}`):**
  - Единый хронологический стек Undo/Redo покрывает трансформы/пивоты, создание/удаление, безопасный Reparent (с проверкой циклов и сохранением Float64 world frame), Group/Ungroup (`Ctrl+G`/`Ctrl+Shift+G`), Duplicate (`Ctrl+D`), независимый `SceneClipboard` (`Ctrl+C`/`Ctrl+V`), Rescale `×10`/`÷10`, AutoPivot, редактирование/назначение материалов, `Make Editable`, `HASH` Merge и правки полигонов.
  - Типы узлов `EntityKind`: `Group`, `Mesh`, `Instance` (компенсация source pivot), `Symmetry` (X/Y/Z зеркалирование с `det < 0`), `Cloner` (Grid / Linear / Radial), `Light` (Directional / Point, до 16 динамических источников `GpuSceneLight` в VisBuf и DXR NEE), `Camera` + `Make Editable` запекание в группу мешей с Undo. Быстрый путь `0`-оверхеда при отсутствии генераторов.
- **Полигональное моделирование компонентов и примитивы (`src/geometry/mesh_edit.{hpp,cpp}`, `src/geometry/primitives.{hpp,cpp}`, `src/geometry/canonical_mesh.{hpp,cpp}`):**
  - 10 авторских примитивов (`Cube`, `BeveledBox`, `Plane`, `Sphere`, `Torus`, `Cylinder`, `Tube`, `Cone`, `Capsule`, `HeroTorusKnot`) + O(1) карта `meshletTriToCanonTri` (`resolveCanonicalTriangle`) для точного выбора треугольников из 64-битного Visibility Buffer.
  - Режимы `Object` / `Vertex` / `Edge` / `Polygon` (`Tab`), `LogicalMeshTopology` (44° фаски разделяют только shading-алиасы), трансформация компонентов, **Auto-Weld** при перетаскивании одной вершины (стационарная цель, удаление вырожденных граней и сирот, сохранение UV и `K.faces`), **Face Extrude (`E`)** со стенками строго по внешнему периметру (0 внутренних перегородок), **Edge Extrude**, **Component Delete** и **Connect (`C`)** с корректным `det < 0` winding и объединением палитр `K.faces`.
- **Индустриальный 3D I/O и HASH Merge (`src/io/mesh_io.{hpp,cpp}`, `src/io/gltf_io.{hpp,cpp}`, `src/io/hash_codec.{hpp,cpp}`):**
  - Без внешних зависимостей: Binary & ASCII `STL` (Z-up↔Y-up, точная сварка вершин, 44° нормали), `OBJ`+`MTL` (группы, UV, PBR-материалы с сохранением имён), бинарный glTF 2.0 `.glb` (иерархия, UV, PBR, встроенные текстуры), неразрушающий `HASH` Merge (ремаппинг GUID в 1 Undo), сохранение/загрузка `K::camera` и `K::light`, экспорт скриншотов WIC `.png`, Win32 Drag-and-Drop (`WM_DROPFILES`) и диалоги Open/Merge/Save/Export.
- **4-панельный Quad-View, Ортографические камеры, Wireframe-Only, Gizmo Q/S/Ctrl и обновлённый UI (`src/scene/viewport_camera.*`, `src/editor/transform_gizmo.*`, `src/ui/editor_ui.*`, `src/app_frame/main.cpp`):**
  - `Perspective` + 3 ортографические проекции (`Top` `-Y`, `Front` `-Z`, `Right` `-X`) с адаптивной CAD-сеткой, `zoomAtCursor` с привязкой к поверхности под курсором, переключение Quad-View (`Space` или короткий клик СКМ с восстановлением позы камеры) через `VisBufRenderer::copyColorRegion`, режим `Wireframe`-only (`8`), взаимоисключающие `Q` (Quantize) и `S` (Vertex/Grid Snap), удержание/переключение `P` (Pivot Edit), `Ctrl+Drag` дублирование в 1 Undo (отмена по `Escape` удаляет копии).
  - Иерархический виртуализированный **Objects Browser** (дерево с раскрытием, бейджи типов, переключатель Enable, O(1) плоский режим >50k), единицы отображения `m`/`cm`/`mm`, инспектор генераторов и источников света.
- **Эталонные замеры Этапа 3.5 на RTX 3060 (1440×860, с полным обновлённым UI):**
  - 500 000 объектов (`Solid+Wire`, exact `LOD0`): **1.758 ms GPU (568.7 FPS)**, `NativeUI = 0.051 ms` — без регрессии.
  - `models/car.hash` 4-панельный **Quad-View**: **0.385 ms GPU (2 600 GPU FPS)** (`NativeUI = 0.072 ms`).
  - `models/car.hash` **Wireframe-Only**: **0.262 ms GPU (3 820 GPU FPS)**.
  - `models/car.hash` **DXR 1.1 + DLSS-RR Quality**: **6.399 ms GPU (156.3 FPS)** (`DxrPathTrace = 0.186 ms`).

### ✅ Этап 3.6 — Расширенное CAD-моделирование Frame: Интерактивные сплайны, Extrude/Lathe/Sweep, Boolean, Retopology, UV и Таймлайн (100% WASM-clean ядро)
- **Интерактивное редактирование 3D-сплайнов (`src/geometry/spline_edit.{hpp,cpp}`, `TransformGizmo` Spline-drag, `EntityKind::Spline`):**
  - 7 процедурных кубических Bezier-примитивов (`Circle`, `Square`, `NGon`, `Helix`, `LatheProfile`, `Arc`, `HollowProfile`) поверх канонического `SplineCageData` v4 (без конфликта с отложенным `SYNC-009` решателем `SplinePatch`).
  - Точное разбиение де Кастельжо (`subdivideSegmentAt` по `Ctrl+Click` / кнопке `Split`, погрешность `< 1e-6`), симметричное C1/G1 редактирование ручек Bezier (`moveSplineHandle`), переключение hard↔smooth (`toggleVertexSmooth`), достройка точек (`Alt+Click` `appendSplinePoint`), экструзия сегментов в квад-клетки `sourceCells`, одиночный **Auto-Weld** вершин сплайна, удаление с очисткой последовательностей/клеток и оверлей кривых/ручек во вьюпорте с 3D Gizmo и Undo/Redo.
- **Параметрические CAD-генераторы, CSG Boolean и Retopology (`src/geometry/cad_generators.{hpp,cpp}`, `mesh_boolean.{hpp,cpp}`, `retopology.{hpp,cpp}`):**
  - Живые узлы `EntityKind::Extrude` (множественные контуры с автоматическими отверстиями через 2D ear-clipping + скруглённые/фасочные `bevelSize`/`bevelSegments`, живой скраб `Depth`/`Bevel`), `Lathe` (вращение по X/Y/Z с точной сваркой полюсов и крышками неполного угла), `Sweep` (Double-Reflection RMF без перекрутов Френе, скручивание `twistDeg` и сужение `scaleEnd`) и `Make Editable` (`C`) в 1 Undo.
  - Точный 3D **CSG Boolean** (`Union` / `Subtract` / `Intersect`): BVH-ускоренное пересечение треугольников с выпуклым разбиением подполигонов, интерполяцией UV и палитр `K.faces`, быстрое обобщённое число витков (Jacobson Fast Winding Number) и разрешение компланарных граней (проверено на диагональном пересечении `U=1.875 / S=0.875 / I=0.125` и компланарном тесте `S=0.500`), плюс живой неразрушающий `EntityKind::Boolean` с автоматическим скрытием операндов.
  - Кривизно-ориентированная **QEM Retopology** (Garland-Heckbert + дискретная средняя кривизна + сохранение 44° фасок и границ: `HeroTorusKnot 3072 → 1074 tris`), **Isotropic Remesh** с BVH-репроекцией на исходную поверхность, **Loop 1→4 Subdivision**, объёмосохраняющее сглаживание **Taubin** и сечение плоскостью **Plane Slice** с герметичной крышкой (`SliceVol = 0.500` / `0.250`).
- **UV-развёртка, проекции и нативный UV Viewer (`src/geometry/uv_tools.{hpp,cpp}`, `EditorUi` клавиша `U`):**
  - Угловая **Smart UV Unwrap** (сегментация островов по фаскам, оптимизация ориентации, упаковка полками в `[0,1]^2` без перекрытий и перевёрнутых треугольников: `26 islands, 68% cov, 0 flipped`), проекции `Box` (1000 мм), `Planar`, `Cylindrical` и `Spherical` (с починкой швов перехода `u = 0/1`), трансформация UV и диагностика.
  - Встроенный нативный DX12 **UV Viewer** (`U`) с сеткой `[0..1]^2`, текстурным свотчем из `MaterialSystem`, подсветкой выделенных граней и кнопками проекций в 1 Undo.
- **Ключевая 60 fps анимация, Таймлайн, Кривые и HASH-персистентность (`src/scene/animation.{hpp,cpp}`, `hash_codec.cpp`, `EditorUi` клавиша `T`):**
  - Каналы PSR + `LightIntensity` + `ExtrudeDepth` + материалы (`CubicBezier` с монотонными касательными Fritsch-Carlson / `Linear` / `Step`), 3D **Motion Path** оверлей траектории и ключевых кадров во вьюпорте, `Set Key (K)` / `Play (Shift+Space)` с сохранением playhead при Undo/Redo, интерактивный скраббер таймлайна и встроенный график X/Y/Z кривых (`Curves`), а также бинарный round-trip `SPL1` (сплайны/генераторы) и `FrameValue` треков анимации в `.hash` (0 JSON).
- **Эталонные замеры Этапа 3.6 на RTX 3060 (1440×860):**
  - 500 000 объектов (`Solid+Wire`, exact `LOD0`, полный обновлённый UI): **1.748 ms GPU (572.1 FPS)**, `NativeUI = 0.052 ms` — без регрессии.
  - `models/car.hash` 4-панельный **Quad-View**: **0.384 ms GPU (2 601.6 FPS)**, `NativeUI = 0.071 ms`.
  - Все тесты `frame_tests.exe` (0 ошибок) + `node tests/web-sync-contract.mjs` (pass) + 0 Win32/DX12 заголовков в WASM-clean ядрах.

### ✅ Этап 3.7 — Полный состав ядра Frame Core (`SYNC-009` + `SYNC-010`, 100% WASM-clean ядро + Live DX12 GPU)
- **SYNC-009 Dual-Mode GPU `SplinePatch` (`CAD` + `Organic`, `Subdivision 1..256`, `kFastPatchMaxQuads = 2,000,000`):**
  - Полный паритет с обновлениями `index.html` (`cee94b8` + `cef0e61`): 16-шаговый интеграл поворота касательной (`computeCadEdgeSubdiv`), `applyNormalTwistSubdivs`, прогрессивные 2:1 концентрические переходы, сохранение 1-row узких полос, симметричная midpoint-сшивка, плоские крышки с отверстиями через 2D ear-clipping (`shouldUseFlatCap`), Auto LOD цепочка `1..256`.
  - 1-проходный DX12 Compute-шейдер `csOrganicEval` (`rmf_organic_eval.dxil` в `shaders/spline_rmf_ribbon.slang` для 16-pt Ferguson quad, 10-pt Farin tri, ruled digon, Charrot-Gregory pent, flat cap + аналитические нормали Oct16): точное совпадение объёма GPU↔CPU (`7.839 == 7.839`), 3 072 треуг. (`N=16`) за **0.48–0.53 ms** на `ComputeQueue`; `Dx12SplinePatchGenerator` подключён вживую в `frame_native.exe`.
- **Все 27 канонических `SplineShapeType`, DIN-крепеж, 16 процедурных растений и Stock-библиотека (`src/geometry/frame_parametric.*`, `procedural_plants.*`, `mesh_unite.*`, `scene_store.*`, `hash_codec.cpp`):**
  - Параметрические тела (`Cube`, `Cylinder`, `Tube`, `Sphere`, `Capsule`) и метрический DIN-крепеж (`Bolt`, `Nut`, `Washer` M3..M20, монтажная плоскость `Y=0`), параметрические сплайны (`Square`, `Circle`, `Polyhedron`, 3D векторный `Text`, `Helix`, эвольвентный `Gear`, зубчатый `Pulley` GT2/GT3/GT5/H3M/H5M), все 16 пресетов `FramePlants` (с контрактом пустой геометрии при `Growth=0`/`Density=0` и слотами `K.faces` кора/листва) и Stock-ассеты (`Car`, `Human`).
  - Объёмный SDF + Dual Contouring **`Unite`** (`smoothMin` сглаживание швов + опциональная QEM-оптимизация), **`Target`** (кратчайший поворот оси +X к цели с защитой от циклов), многоосевая **`Symmetry`** (`X`/`Y`/`Z` → 2/4/8 инстансов), **`Surface Cloner`** (взвешенная по площади выборка треугольников + детерминированный `Random PSR` по `seed`), авторские **`Camera`** (**Look Through Camera** + оффскрин **Render Camera PNG** в `resX × resY`).
- **Теги `MorphTag`, `SplinePhysicsTag`, `CurvatureTag`, `SceneDocStore`, `AuthorDataStore` и `frameAI` (`src/scene/morph_physics.*`, `scene_data.hpp`, `src/editor/frame_ai_bridge.*`):**
  - `MorphTag` (Polygon Linear/Arc + Spline 3×3 полярное вращение ручек + обновляемые DXR BLAS), `SplinePhysicsTag` (XPBD stretch + 2-ring bend + follow-tether + `groundY`/sphere/capsule коллайдеры + полярные ручки), неразрушающий `CurvatureTag` (живая QEM-ретопология + точное восстановление исходника), `SceneDocStore` (локальный Undo/Redo + коллапсируемая панель `Doc` по `F2`), `AuthorDataStore` (512 записей/владелец, 4096 tombstones, CAS revision) и JSON-мост **`frameAI`** (`listTools`, `call`, `batch`, `sceneSnapshot`, CLI `--ai-script=<file.json>`).
- **Полный набор инструментов моделирования, 10-форматный I/O и независимый рендер `Surface × Lines` (`mesh_edit.*`, `spline_edit.*`, `io/extra_io.*`, `gltf_io.cpp`, `visbuf_shade.slang`, `dxr_resolve.slang`):**
  - Полигоны: `Close Hole`, `Bridge`, `Edge Loop`, `Connected Island`, `Soft Selection` (геодезическая Dijkstra), `Ctrl+Click` вставка вершины, `Mesh Line Cut`, покраска граней материалами `K.faces`, защита неизменяемого материала `Default`.
  - Сплайны: `Outline` (с соединением в `sourceCells`), `Bevel`, `Spline Line Cut`, `Toggle Border`, `Equal`/`Hard` ручки.
  - Беззависимостный I/O: `HASH` (полные 27 типов + `Doc`/`AuthorData`/теги), `STL`, `OBJ+MTL`, `GLB`, `.gltf` JSON (+ морф-таргеты и анимации), `PLY` (ASCII/Binary), `VTK`, `3MF` (ZIP+XML), `SVG` (→ редактируемый `Spline`), `DXF` (→ `Spline`/`Mesh`) + загрузка внешних текстур (`+Tex`) на слоты материалов.
  - Независимые режимы **Surface (`Solid`/`Render`/`Off`) × Lines (`Isoparms`/`Wire`/`Off`)** с истинными CAD-изопармами (`GpuVertex::edgeFlags` в VisBuf и DXR) и **Viewport Smart Glass / Alpha Transparency** в `visbuf_shade.slang`.
- **Эталонные замеры Этапа 3.7 на RTX 3060 (1440×860, полный состав ядра Frame Core):**
  - **500 000 объектов** (`Solid+Wire`, exact `LOD0`): **1.873 ms GPU (533.8 GPU FPS)**, `NativeUI = 0.051 ms`, `PickAndBlit = 0.005 ms` — без регрессии.
  - **`tests/scenes/engineering-zoo-1000.hash`** (`Solid+Isoparms`, 1 000 объектов, 310 мешей, 163 SplinePatches, 128 мат., 64 текстуры, 1.53M вершин, 25 960 мешлетов, 310 компактных DXR BLAS с экономией 60% VRAM): **0.85–0.90 ms GPU (1 107–1 174 GPU FPS)**.
  - **`tests/scenes/spline-surface-zoo.hash`** (`Solid+Isoparms`, 74 объекта, 36 мешей, 250 406 треуг., 11 SplinePatches): **0.276 ms GPU (3 618 GPU FPS)**.
  - **`tests/scenes/forest-100m.hash`** (60 026 процедурных инстансов леса): **0.705 ms GPU (1 418.8 GPU FPS)**.
  - Все автоматические тесты `frame_tests.exe` (**0 failures**, включая 6 реальных сложных веб-фикстур и DX12 аппаратные тесты), `node tests/web-sync-contract.mjs` (`pass: true`) и **0 Win32/DX12 заголовков** во всех WASM-clean библиотеках (`src/core/`, `src/scene/`, `src/geometry/`, `src/io/`, `src/editor/`).

### ✅ Этап 3.8 — Полная интерактивная комплектность ядра Frame (Core Interactive Completeness — 100% WASM-clean ядро + DX12/Win32 UI)
- **Неразрушающий Isolate Mode, 3D-хелперы и улучшенный Gizmo (`scene_store.*`, `mesh_edit.*`, `transform_gizmo.*`, `main.cpp`):**
  - **Isolate Mode (`I` / `Iso`):** неразрушающая изоляция выделенных узлов (не меняет `kEntityVisible` и стек Undo; автосброс при удалении изолированных объектов).
  - **3D-хелперы вьюпорта:** каркасные хелперы `Light` (солнце + лучи/стрелка для Directional, сфера + радиус мягких теней для Point, управляются `LightParams::showHelper`), `Camera` (корпус + FOV-пирамида + маркер верха), `Target` (алмаз + луч прицеливания).
  - **Полигональный/сплайновый Gizmo:** живой **Soft Selection** (геодезическая теплокарта + `applySoftLogicalVertexDelta`), **Ctrl+Drag** копирование полных треугольников (`duplicateSelectedFaces`), **Shift+Drag** экструзия периметра в 1 Undo с чистым откатом по `Escape`, радиальная квантизация поворота **10° / 5° / 1°** по расстоянию курсора от пивота, привязка `S` (Vertex Snap) также к вершинам видимых сплайнов/патчей, горячие клавиши `P`/`L` (Pivot Edit).
- **Полный 20-параметрический Material Editor, Derived Normal Maps и Equirectangular HDRI (`material_system.*`, `visbuf_shade.slang`, `dxr_pathtrace.slang`, `dxr_pathtracer.*`, `editor_ui.*`):**
  - В редакторе материалов доступны все **20 параметров** (`Hue/Sat/Light/Emm/Rough/Metal/Opac/Bump/IOR/SSS` + секция `More`: `SSSRad/AO%/Cut%/HtBmp/AlphaMode/NormalY/OpCh/RgCh/MtCh/AoCh`), все **8 слотов текстур** (`Col/Opa/Emm/MR/Rgh/Mtl/Nrm/AO` с `+Load`/`Clr`), `Duplicate` / `Delete` / inline `Rename` с Undo (защита неизменяемого `Default`).
  - Автоматическая генерация **Sobel Derived Normal Map** из карты цвета при `bump > 0 || heightBump > 0` и отсутствии отдельной карты нормалей.
  - Встроенный pure-C++ декодер **Radiance `.hdr` (RGBE + RLE)** + WIC (`R16G16B16A16_FLOAT` мипы) и режимы окружения **`Studio Default` / `Off` / `HDRI Image`** в `visbuf_shade.slang` и `dxr_pathtrace.slang` через `FrameConstants::bindless4.w` (размер `FrameConstants = 608` байт не изменён), с автоматическим сбросом аккумуляции DXR по `envRevision`.
- **Полный UI/UX редактора, Interactive UV Editor, Spline Draw/Cut и Manual `To Spline Patch` (`editor_ui.*`, `uv_tools.*`, `spline_edit.*`, `main.cpp`):**
  - Раскрывающаяся палитра **`+Add` (все 27 типов Frame)** + `Plant`/`Car`/`Human`/`FileInst`.
  - **Objects Browser:** живой поиск/фильтрация, inline **Rename** (`Ren` / `F2`) и **Drag-and-Drop переподчинение** (в узел или в корень с изумрудной подсветкой цели).
  - Полные инспекторы `Mesh` (`Crease Angle`, `Soft Selection`, кнопка `ToPat` → `convertMeshToSplinePatch`), `Spline` (интерактивное рисование `Draw` с пустого холста с замыканием контура + 2-кликовый `Spline Line Cut` с превью), `Cloner` (полные `Cnt`/`Spc`/`Random PSR`/`Seed`/`Surface Target`), `Light` (`Hlpr` + RGB), `Camera` (`FOV`/`ResX`/`ResY`/`Spp`/`PT|VP`/`RT`/`NavRT`/`Env`/`+HDRI`), `ParamSolid` (DIN-типы, `InD`/`SizeZ`) и `ParamSpline` (редактор `Text`, профили `Pulley`).
  - **Интерактивный UV Editor (`U`):** панорамирование СКМ/ПКМ, зум колесом (`0.25x..16x`), `Fit`, выбор UV-островов кликом и перетаскивание ЛКМ с Undo, `Pack` / `R90` / `FlpU` / `FlpV` / `S-` / `S+`.
- **Нативный STEP-импортёр, External File Instance Hot-Reload и Screen-Edge Pointer Lock (`io/step_io.*`, `io/file_instance.*`, `gpu/win32_window.*`, `command_bus.cpp`, `frame_ai_bridge.cpp`):**
  - Pure-C++ WASM-clean **ISO 10303-21 STEP AP203/AP214/AP242** парсер и B-Rep тесселятор (`LINE`/`CIRCLE`/`ELLIPSE`/`B_SPLINE_CURVE`, `PLANE` с отверстиями, `CYLINDRICAL`/`CONICAL`/`SPHERICAL`/`TOROIDAL`/`B_SPLINE_SURFACE`, `TRIANGULATED_FACE`, логическая сварка и 44° нормали).
  - **External File Instance** (`FileInstanceManager` с отслеживанием timestamp файла и горячей перезагрузкой раз в 0.5 с для `.hash/.glb/.obj/.stl/.ply/.vtk/.3mf/.step/.svg/.dxf` без конфликта `sourceGuid` в HASH).
  - **Screen-Edge Pointer Lock** (`WM_INPUT` Raw Input + `ClipCursor` + `ShowCursor`, без синтетического `SetCursorPos`, гарантированный сброс при отпускании/потере фокуса).
  - Команды `CommandBus`/`frameAI`: `scene.isolate`, `scene.clearIsolate`, `scene.createFileInstance`, `material.duplicate`, `material.delete`, `material.rename`, `light.configure`, `camera.configure`, `cloner.setSurfaceTarget`.
- **Верификация Этапа 3.8 на RTX 3060 (1440×860):**
  - `frame_tests.exe`: **0 failures** (включая `testStage38CoreCompleteness`, 6 реальных веб-фикстур, DXR + DLSS-RR Quality и 500k VisBuf за **0.772 ms**).
  - `node tests/web-sync-contract.mjs`: **`pass: true`** (4/4).
  - **WASM-clean аудит:** **0** включений Win32/DX12 в `native/src/{core,scene,geometry,io,editor}/`.
  - Живой 500k бенчмарк `frame_native.exe`: **2.373 ms GPU (421.3 GPU FPS)**, `NativeUI = 0.053 ms`; `spline-surface-zoo.hash`: **0.248 ms GPU**.

### ✅ Этап 3.9 — Полное визуальное и функциональное соответствие интерфейсу `index.html` (100% нативный DX12 + Direct2D SVG + Yoga)
- **GPU UI-шейдер и нативный Direct2D SVG-атлас (`shaders/ui_sdf.slang`, `src/ui/svg_icons.hpp`, `src/ui/svg_icon_atlas.*`, `src/ui/ui_renderer.*`, `src/ui/yoga_ui.*`, `src/ui/text_atlas.cpp`):**
  - Добавлены 4 новых примитива в единый батчевый DX12 UI-шейдер (`UiQuad` 80 Б): **RGBA SVG-атлас** (`kind 5`), аналитические **HSL-градиенты** (`kind 6`: `#gradH ±30°`, `#gradS ±50%`, `#gradL ±25%`), аналитическая **3D PBR сфера материала** (`kind 7`, с rough/metal/opac/Fresnel/emm/sss/ior и bindless albedo-текстурой) и **шахматный фон** (`kind 8`).
  - **Direct2D SVG-атлас (`ID2D1DeviceContext5::CreateSvgDocument` + WIC → bindless RGBA8 1024×1024):** все 82 канонических SVG-иконки из `index.html` (filebar, 7 вкладок, modelbar/modelbar2, toolbar, timeline, дерево объектов 16×16, слоты текстур 27×22 / 18×16, 19 иконок библиотеки объектов, Curvature, кнопки открытия новых окон 16×16, все 16 пресетов `FramePlants` 24×24) растеризуются в нативном физическом DPI без CSS/viewBox масштабирования.
  - Моноширинный шрифт **Consolas** с fallback на `Segoe UI` для Unicode-символов (`↕`, `µ`, `×`), клиппированный скролл `scrollOffsetYDip`, правый клик по узлам Yoga, индикатор активной вкладки `#8fb8ff` сверху и уголок-треугольник на кнопке Camera.
- **Нативный декодер WebP (`libwebp` `webpdecoder` в `material_system.cpp`):**
  - Встроен статический `libwebpdecoder` (SSE4.1/SSE2) для нативного декодирования `RIFF/WEBP` (VP8/VP8L/VP8X) на любой Windows без кодека Microsoft Store — мгновенная загрузка всех 32 встроенных текстур `textures/tex-01..32.*.webp` и WebP-ассетов внутри `.hash`.
- **Точный HTML-вьюпорт `#101010` и комбинированный 3D/2D Гизмо (`shaders/visbuf_shade.slang`, `src/editor/transform_gizmo.*`):**
  - Фон вьюпорта `#101010`, сетка и RGB-оси приведены к `index.html`, порядок квадрантов Quad-View соответствует HTML (TL=Perspective, TR=Top, BL=Right, BR=Front), добавлены кнопки `16×16` `.frame-view-open` открытия отдельного OS-окна из каждого квадранта.
  - Реализована точная геометрия `frameGizmoGeometry` + `frameGizmoSpecs` (84 треугольника: полосы Move, криволинейные секторы плоскостей, расширения Scale, дуги четверти окружности Rotate, белый центр Uniform Scale, экранные ручки `P`/`SR`, обратный порядок hit-testing и радиальные кольца квантования 205/410 px).
- **Полная перестройка `EditorUi` и интеграция в `main.cpp` (`src/ui/editor_ui.*`, `src/app_frame/main.cpp`, `src/gpu/win32_window.*`, `src/io/extra_io.*`):**
  - Точная правая панель `#panel` (`256 dip`, `#101010`): `#filebar` (8 иконок + меню форматов Save/Export `.hash/.stl/.glb/.obj/.ply/.vtk/.3mf`, Share в буфер обмена Win32, Scene Control, Doc, Fold/Unfold), виртуализированный Objects Browser с палитрой `frameObjectPalette`, тегами материалов/UV/Morph/Curvature/Physics, drag-paint Show/Enable, drag-reparent и drop на слоты ссылок; `#tabstrip` с изменяемым разделителем и 7 вкладками (`Attributes`, `Objects`, `MatEditor`, `Materials`, `Textures`, `Plugins`, `Shaders`); `#modelbar`, `#modelbar2`, `#toolbar`, `#timeline`, `#units` (все 7 единиц `nm..km`, по умолчанию `mm`), `#hud` Coordinate Manager и докируемый `#frame-curves` Curve Editor под вьюпортом.
  - Контекстные меню ПКМ во вьюпорте, браузере и на слотах текстур, drag-and-drop материалов/текстур/Curvature во вьюпорт и на слоты, экспорт ASCII `.vtk`, горячие клавиши `W` (World/Object) и `F1` (Help).
- **Верификация Этапа 3.9 на RTX 3060 (1440×860):**
  - `frame_tests.exe`: **0 failures** (включая `testStage39HtmlUiParity`: Direct2D SVG-растеризация 1×/2× DPI, нативный WebP-декодер `tex-01.*.webp`, 7 единиц `DisplayUnit`, `viewportRectPx`, HTML-гизмо, VTK export→import round-trip, 500k VisBuf за **0.771 ms**).
  - `node tests/web-sync-contract.mjs`: **`pass: true`** (4/4); **WASM-clean аудит:** **0** Win32/DX12 инклюдов в кроссплатформенном ядре.
  - Живой 500k бенчмарк `frame_native.exe`: **1.576 ms GPU (634.5 GPU FPS)**, `NativeUI = 0.056 ms` (визуальная сверка скриншотов всех вкладок, 32 текстур, 10 PBR-материалов, Quad-View + Curve Editor, UV Viewer, Scene Control и Help).

### ✅ Этап 3.10 — Полный функциональный паритет ядра Frame (Core Feature Parity: Steps 1–7, 100% WASM-clean ядро + Live DX12)
- **Вьюпорт, Гизмо, Symmetry и Objects Browser (`viewport_camera.*`, `transform_gizmo.*`, `selection_tools.cpp`, `scene_store.*`, `win32_window.*`, `main.cpp`):**
  - Канонические ортографические проекции (`Top -Y`, `Right -Z`, `Front +X`), зум ПКМ-драгом с якорем под курсором, `Alt+Drag` рамка выделения, двойной клик (Edge Loop / Polygon Island / Spline Chain), независимый Гизмо на отражённых экземплярах `Symmetry` с конъюгацией дельт, `sparse sibling reorder` перестановки в браузере и многооконные отцепляемые вьюпорты (`Multi-Window`).
- **Рендер, Изопармы, Прозрачность, CurvatureTag и Camera (`visbuf_mesh.slang`, `visbuf_shade.slang`, `dxr_pathtrace.slang`, `dxr_resolve.slang`, `visbuf_renderer.*`, `main.cpp`):**
  - Упаковка битов изопарм и кривизны в `meshletTriangles[]` (без оверхеда на 500k сценах), раздельный cutout Early-Z (`psVisBufCutout`) и 2-проходное наслоение прозрачных/стеклянных поверхностей, маскированный по граням `CurvatureTag`, DXR `normal`/`heightBump` и ортографическая сетка, `Camera` roll + рендер последовательностей PNG и 24-bit AVI видео.
- **Координаты, Числовой ввод, Doc, Материалы и UV (`editor_ui.*`, `material_system.*`, `uv_tools.*`, `scene_store.*`):**
  - Coordinate Manager с сохранением сдвига (shear-preserving World/Object), UTF-8 числовой редактор с кареткой, защитой от перезаписи нетронутого значения (`dirty-guard`), коммитом по blur и 1 Undo на шаг колеса, многострочный `Doc` редактор, `ensureEditableMaterial()` + очистка/дедупликация материалов + `Auto RGBA` alpha и экспорт `UV Template PNG`.
- **Векторный шрифт, DIN-крепеж, Генераторы, Unite, Растения и Stock Assets (`frame_font_data.hpp`, `frame_parametric.cpp`, `cad_generators.*`, `mesh_unite.cpp`, `procedural_plants.*`, `scene_store.cpp`):**
  - Встроенный кубический Bezier-шрифт Droid Sans (591 глиф, латиница + кириллица) для 3D `Text`, полные метрические семейства DIN `M1.6..M30` (`Bolt`/`Nut`/`Washer`), эвольвентный `Gear` и профильные шкивы `Pulley` (`GT2`/`GT3`/`GT5`/`H3M`/`H5M`), раздельные фаски передней/задней крышки `Extrude`, точный `Hermite QEF Dual Contouring` + обобщённое число витков в `Unite`, сезонные параметры `FramePlants` + процедурные PNG-текстуры коры/листвы, 10 цветовых пресетов `Car` и перезагрузка `Human`.
- **Интерактивное полигональное и сплайновое моделирование (`mesh_edit.*`, `spline_edit.*`, `retopology.*`, `spline_patch.*`, `main.cpp`):**
  - Восстановление `compSel` при Undo топологии, превью вставки вершины `Ctrl/Meta` в пассивных видах, многосегментный `meshLineCut` (`visibleOnly`), 2-кликовый `Bridge`, локальная QEM-ретопология выделенных граней, вытягивание ручек Безье в `Spline Draw`, интерактивный вьюпортный драг `Outline`/`Bevel`, выбор/экструзия/покраска ячеек `SplinePatch` в режиме `Polygon` (`cellIndices`) и растворение вершин степени 2 при `Delete`.
- **Анимация, Кривые 1D/2D/3D, Morph и Spline Physics (`animation.*`, `morph_physics.*`, `gltf_io.cpp`, `editor_ui.*`, `main.cpp`):**
  - Универсальные каналы `AnimChannelKind::CustomProperty` (`morph.*`, `camera.fov`, `plant.*`, `extrude.*`, `lathe.*`, `sweep.*`, `unite.*`, `cloner.*`, `light.*`) и покадровые деформации `PointDeformTrack`, интерактивный 1D/2D/3D **Curves Editor** с перетаскиванием ключей/ручек Безье (1 Undo + `Esc` откат), перетаскивание 3D Motion Path ключей и ПКМ по любому числовому полю (`Set/Delete key`, `Show in Curves`).
  - `MorphMode::Solve` (демпфированный МНК по целям), `MorphMode::Edit`, `MorphInterp::Spline`/дуга, многопозовый UI и запекание glTF skeletal skin + анимаций в `MorphTag`; `SplinePhysicsTag` с закреплением вершин (`Pin Verts`) и динамическими коллайдерами сцены (`Bind Col`).
- **HASH v1, 11-форматный I/O, FrameFields, Scene Control и `frameAI` (`hash_codec.*`, `step_io.*`, `extra_io.*`, `file_instance.cpp`, `scene_data.hpp`, `frame_ai_bridge.cpp`, `command_bus.cpp`):**
  - Полный `HASH` v1 round-trip: все 9 режимов шейдинга (`render`, `render-wire`, `render-isoparms` после 6 legacy), потоковая запись `kFlagChunked` для пейлоадов >1.5 MiB, дословное сохранение неизвестных записей (`unknownRecords`), `K::projection`, `patchUV`, `cellMasks`, `FrameFields` (CAS), `SceneControlProgram`, треки `CustomProperty`/`PointDeform`.
  - Экспорт и импорт всех 11 форматов + **HTML 3D Player**: добавлены нативный экспорт **STEP AP214** (+ поддержка `POLY_LOOP` при импорте), **SVG** (+ `S/T/A` эллиптические дуги и стек `<g transform>`), **DXF** (+ `ELLIPSE`/`SPLINE`/`BULGE`), многокомпонентный **3MF** с `<basematerials>`, standalone **`.gltf`**, многоматериальный `FileInstance` и список **Recent Files** (`%LOCALAPPDATA%/Frame/recent.txt`).
  - Декларативный UI **`frame.scene-control`** (`slider`/`toggle`/`button`) в модальном окне, `frameAI` цепочки `$ref:<idx>` в `batch`, `measure.gap`, `diagnostics.normals` и интерактивный JSON-RPC режим **`--ai-pipe`** через stdin/stdout.
- **Верификация Этапа 3.10 на RTX 3060 (1440×860):**
  - `frame_tests.exe`: **0 failures** (включая комплексный `testStage310FullCoreParity`, RTX 500k VisBuf за **0.812 ms**, GPU RMF-Ribbon `unique-patches.hash` за **4.575 ms**, DXR BLAS refit за **0.101 ms**).
  - `node tests/web-sync-contract.mjs`: **`pass: true`** (4/4); **WASM-clean аудит:** **0** Win32/DX12 инклюдов в `native/src/{core,scene,geometry,io,editor}/`.
  - Живой 500k бенчмарк `frame_native.exe`: **3.089 ms GPU (323.7 GPU FPS)**, `NativeUI = 0.053 ms`, `PickAndBlit = 0.005 ms`; живой smoke-тест `--ai-pipe` (`api.batch` + `$ref` + `measure.gap` + `diagnostics.normals`): **`ok: true`**, `distanceMeters = 2.0`, `invalidNormals = 0`.

### ✅ Этап 3.11 — Core Fidelity, Восстановление 500k Perf и Истинный Паритет с `index.html` (`SYNC-012`, 100% WASM-clean ядро + Live DX12)
- **Восстановление 500k GPU Perf, WBOIT, GGX IBL, Native Line Pass, Quad-View DXR и Multi-Window (`visbuf_*.slang`, `line_overlay.slang`, `dxr_pathtracer.*`, `gpu_spline_patch.*`, `win32_window.*`, `ui_renderer.*`, `main.cpp`):**
  - Восстановлена производительность 500 000 объектов (`3.089 ms → 1.661 ms GPU / 602.2 FPS` в `Solid`, `1.865 ms / 536.2 FPS` в `Solid+Isoparms`, аппаратный 500k VisBuf тест `0.811 ms`), добавлены **WBOIT** многослойная прозрачность стекла, **GGX IBL** префильтрация окружения, GPU RMF-Ribbon `triCellIds`/`triEdgeFlags`, частичное обновление инцидентных ячеек `SplinePatch`, Auto-LOD, унифицированный `line_overlay.slang` (`b0` push constants), независимый per-viewport `viewStates_` для **Quad-View DXR**, пассивное превью вставки вершины (`Ctrl/Meta`), стационарный кэш фона и многооконные отцепляемые вьюпорты + автономные OS-окна инструментов (`Doc`, `UV`, `Scene Control`, `Help`) через `UiRenderer::beginSubPass`.
- **Интерактивность, Камера, Тач, Pointer Lock, Материалы и Браузер (`viewport_camera.*`, `scene_store.*`, `material_system.*`, `editor_ui.*`, `main.cpp`):**
  - Writeback камеры при Look-Through, независимое клонирование мешей при Duplicate/Paste, Win32 `WM_POINTER*` 1/2-пальцевый тач, ускорение/фильтр скачка в центре для pointer-lock + сброс по потере фокуса, Unicode-цифры и минус в `parseFiniteExpression`, неограниченный broad-phase ray-pick и occlusion-aware vertex snap.
  - Строгая неизменяемость материала `Default`, живой **Auto-Split / Rejoin** (с чистым откатом по `Escape`), точная 32-пресетная таблица `FrameNormalMaps` (`tex-01`..`tex-32`), O(N) CSR-дерево >50k, рамка выделения в Objects Browser, DnD из любого занятого слота текстуры или встроенного HASH-ассета.
- **CAD-генераторы, UV Box, Morph, Physics, Spline Draw и Curves (`cad_generators.cpp`, `mesh_unite.cpp`, `mesh_boolean.cpp`, `retopology.*`, `mesh_edit.cpp`, `spline_edit.cpp`, `uv_tools.*`, `morph_physics.*`, `editor_ui.*`, `main.cpp`):**
  - `Lathe` крышки неполных углов на произвольных/YZ осях; `Sweep` multi-path + распределение голономии RMF на замкнутых путях; `Unite` до res 256 с O(1) AABB узкой полосой и параллельными z-слоями; параллельный `Boolean`; жёсткий лимит `maxDeviation` и `smoothRadius` в QEM `retopologizeQem`; точная проверка окклюзии в `meshLineCut` (`visibleOnly`); заморозка соседних ручек при mid-drag `breakHandle` и 3+ валентное вращение Родрига в `moveSplineHandle`; Cubic UV Box (`applyCubicBoxProjection` с 3D-хелпером и `K::projection`); несколько `CurvatureTag` на объект с бинарной битовой маской `K::faces`; `MorphTag::renamePose`/`reorderPose`, блокировка топологических правок вне `Modelling` и явный коммит `"Update Pose"`; `SplinePhysicsTag::vertexMass` + точный треугольный `PhysicsMeshCollider`; `SymmetryParams::weld`; `Cloner` Surface/Vertex/Edge/Poisson распределения; 1D marquee / 2D `Y(X)` / 3D `Z(X,Y)` Curves Editor и интерактивные 3D Bezier-ручки Motion Path; отложенный Undo на 1-й точке `Spline Draw`.
- **Веб-совместимый HASH v1, Реальный WebGPU HTML Player, Аналитический STEP AP214, SceneDoc и FileInstance (`hash_codec.*`, `extra_io.cpp`, `step_io.cpp`, `file_instance.*`, `scene_data.hpp`):**
  - `K::camera` 27-Float64 (каноническая схема `validNativeCamera` + 4 режима шейдинга квадрантов), `K::light` 3-Float64 (`[intensity*100, kelvin, radius]` + точный `temperatureRGB`), `K::projection` строго для Cubic UV-матрицы меша (без коллизии с Camera), полный конверт `FrameAuthorData` (`version`, `revision`, `records`, `retired` tombstones), веб-совместимые `parameters.animation` + `global.frame/total`, многообъектная загрузка `StockAsset` (`car`/`human`) + `library.slots`, исключение `isRuntimeExternal` материалов из сохранённого HASH.
  - `exportSceneToHtmlPlayerBytes` упаковывает реальный shell `index.html` + CSP + `frame-player-manifest` + 192 KiB base64 чанки binary HASH + `window.frameHTMLPlayer`; `exportSceneToStepBytes` генерирует аналитические `SPHERICAL_SURFACE`, `CYLINDRICAL_SURFACE` и бикубические `B_SPLINE_SURFACE_WITH_KNOTS` для `SplinePatch`; `SceneDocStore` с diff-undo, 1.0s word-coalescing и лимитом 4M UTF-16; рекурсивный `FileInstanceManager` с детектором циклов (`entityError` → красное имя в Objects Browser) и поллингом 1500 ms + `WM_SETFOCUS`.
- **Полный паритет 120 канонических инструментов `window.frameAI`, Plugin Host, Формулы Scene Control, Share URL и File Watcher (`frame_ai_tools.cpp`, `plugin_host.*`, `command_bus.*`, `frame_ai_bridge.cpp`, `scene_data.hpp`, `scene_store.cpp`, `main.cpp`):**
  - Зарегистрированы все **120** канонических веб-инструментов `window.frameAI` (всего 232 команды с нативными алиасами), все с явной схемой `CommandSchema` и валидацией до мутации; улучшен `measure.gap` (направленный знаковый интервал по оси + 0 ограничений по шагу вершин) и `diagnostics.normals` (валидация логических crease-алиасов и сэмплов угловых нормалей).
  - WASM-чистый `PluginHost` (`plugins/*/manifest.json`, `plugins.list/describe/create/command` + UI в вкладке Plugins); декларативный рантайм формул `Scene Control` (`formula <target> <prop> = <expr>` для сущностей, материалов и `FrameFields`); точный веб-совместимый Share URL `https://mozg4d.github.io/frame/#scene=v1.<base64url(gzip(hash))>` (`scene.share`); watcher корневого `.hash` (`scene.file.*`).
- **Верификация Этапа 3.11 на RTX 3060 (1440×860):**
  - `frame_tests.exe`: **0 failures** (включая `testStage311CoreFidelityAndPerf` на все 120 инструментов `frameAI`, формулы, плагины, Share URL, 27-Float64 камеру, HTML Player, аналитический STEP, FileInstance циклы, 6 реальных веб-фикстур, DXR + DLSS-RR и 500k VisBuf тест за **0.811 ms**).
  - `node tests/web-sync-contract.mjs`: **`pass: true`** (4/4); **WASM-clean аудит:** **0** Win32/DX12 инклюдов в `native/src/{core,scene,geometry,io,editor}/`.
  - Живой 500k бенчмарк `frame_native.exe`: **`1.661 ms GPU (602.2 GPU FPS)`** (`--solid`, `NativeUI = 0.055 ms`), **`1.865 ms GPU (536.2 GPU FPS)`** (`Solid+Isoparms`, `NativeUI = 0.056 ms`).
  - Живой smoke-тест `--ai-pipe`: `app.describe` (`toolCount: 232`), `scene.create`, направленный `measure.gap` (`signedGapMeters: 2`), `diagnostics.normals` (`hardEdges: 12, aliasMismatches: 0, ok: true`), `scene.share` (`#scene=v1.`), `api.batch` (`$ref:0`): **100% `ok: true`**.

---

## 🎯 СЛЕДУЮЩИЙ ЭТАП: Этап 4 — Движок Neira

### ⚠️ Отложенная задача окружения
- **Проверить DX12 Debug Layer после установки Windows Graphics Tools:** на текущем хосте `C:\Windows\System32\d3d12SDKLayers.dll` отсутствует (`HRESULT=0x887A002D`). После установки optional feature запустить `frame_tests.exe` и подтвердить 0 ошибок `ID3D12Debug6`.

### Этап 4 — Движок Neira (`src/sim/`, `src/ai/`, `src/app_neira/`)

**Цель этапа:** построить интерактивный runtime-движок аватара **Neira** поверх готовых DX12 VisBuf + DXR 1.1 Path Tracer + DLSS-RR + `ComputeQueue` BLAS Refit + `CommandBus`:
1. **Аватар и GPU-деформации (`ComputeQueue`, `src/sim/avatar_deformer.{hpp,cpp}`, `shaders/avatar_deform.slang`):**
   - GPU Dual-Quaternion / Linear Blend Skinning + 52+ FACS/ARKit Blendshapes + корректирующие позы прямо в `GpuVertex[]` в VRAM (без CPU-readback), с мгновенным **in-place GPU BLAS Refit** (`DxrAccelManager::refitBlasOnComputeQueue`, уже готов и проверен за `0.099 ms`!).
2. **Физика волос и тканей (`ComputeQueue` + JoltPhysics `v5.7.0`, `src/sim/hair_cloth_sim.{hpp,cpp}`):**
   - Подключить `native/third_party/jolt` для коллизий/жёстких тел и GPU Compute **XPBD / Cosserat rods** для прядей волос и одежды с коллизией против капсул/SDF тела; рендер лент волос в VisBuf и DXR + DLSS-RR.
3. **Zero-Copy Фитнес-тренер (`CopyQueue` + `ComputeQueue`, `src/ai/pose_tracker.{hpp,cpp}`):**
   - Подключить **DirectML `1.15.4`** (`native/third_party/directml`) + Windows Media Foundation захват NV12 кадра прямо в `ID3D12Resource` → оценка позы человека на GPU без копирования через CPU → IK/ретаргетинг на скелет и фитнес-аналитика.
4. **Неблокирующий AI-мост (`src/ai/realtime_agent.{hpp,cpp}`):**
   - Асинхронный C++ клиент (выделенный worker thread / HTTP/WebSocket) для управления эмоциями, жестами и речью Neira через `CommandBus` с нулевой блокировкой 60–150 FPS рендера.
5. **Верификация и коммит:** прогнать `frame_tests.exe` (0 ошибок DX12 Debug Layer + обновлённый `SplinePatch` + Neira GPU skinning/blendshapes/BLAS-refit/XPBD/DirectML тесты), `node tests/web-sync-contract.mjs`, обновить `ROADMAP.md`, закоммитить и запушить `origin/main`.

---

## Дальнейшие этапы (дорожная карта вперёд)

### Этап 5 — Унификация Web ↔ Native (Единая кодовая база ядер)
- Сборка `src/core/`, `src/scene/`, `src/geometry/`, `src/io/`, `src/editor/` через **Emscripten → WASM** для подключения в `index.html`, плюс единые Slang-шейдеры (`DXIL` + `WGSL`), чтобы правки геометрии, `HASH`, `SplinePatch`, `Retopology`, `Unite` и PBR вносились в одном месте для обеих версий.

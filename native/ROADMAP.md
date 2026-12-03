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

### ⚠️ Заметка по окружению
- Файл `C:\Windows\System32\d3d12SDKLayers.dll` пока отсутствует (`HRESULT=0x887A002D` — Windows ещё не перезагружалась после установки Graphics Tools). Agility SDK `.\D3D12\d3d12SDKLayers.dll` деплоится автоматически; после перезагрузки ОС `frame_tests.exe` автоматически активирует DX12 Debug Layer — проверить 0 ошибок/предупреждений в начале Этапа 3.

---

## 🎯 СЛЕДУЮЩИЙ ЭТАП (для нового чата по команде `продолжай с native`)

### Этап 3 — Аппаратный DXR 1.1/1.2 Path Tracer + NVIDIA Streamline (DLSS SR / DLSS-RR / Reflex)

**Цель этапа:** добавить аппаратно-ускоренный DXR 1.1 Path Tracer с единым PBR-шейдингом из `shaders/shared/frame_pbr.slang`, интеграцией NVIDIA Streamline (`third_party/streamline v2.14.16`: **DLSS Ray Reconstruction + DLSS Super Resolution + Reflex** поверх готовых VisBuf Depth и `R16G16_FLOAT` Motion Vectors) и режимами `Render` / `Render+Wire` / `Render+Isoparms` поверх моделирующего вьюпорта.

**Конкретный план работ для следующего чата:**
1. **Проверить DX12 Debug Layer** (если после ребута активен — добиться 0 ошибок/предупреждений в `frame_tests.exe`).
2. **Ускоряющие структуры DXR (`src/render/dxr_accel.{hpp,cpp}`):**
   - Построение `BLAS` (с `ALLOW_COMPACTION` для статики и `ALLOW_UPDATE` для деформируемых мешей/Morph/Neira in-place refit на `ComputeQueue`) и двухуровневого `TLAS` с Floating Origin Sector 128 м (`Float3x4` инстансы, `InstanceID` → слот в `SceneStore`).
   - Проверка на `models/car.hash`, `models/human-female-1-standing.hash` и многотысячной сцене.
3. **Slang DXR 1.1 Path Tracer (`shaders/dxr_pathtrace.slang`, `src/render/dxr_pathtracer.{hpp,cpp}`):**
   - Реализация через `RayQuery` (inline raytracing SM 6.6 в Compute Shader — максимальная совместимость с bindless mega-heap и нулевой оверхед Shader Binding Table) или `lib_6_6` DXR pipeline поверх общего `shaders/shared/frame_pbr.slang`:
     - Multi-bounce diffuse/specular GGX с MIS, Smart Glass (Fresnel + Beer-Lambert + IOR), Smart SSS, Emissive, процедурный студийный купол / IBL.
     - Per-triangle `K.faces` материалы и bindless-текстуры из `MaterialSystem` + Cubic Triplanar / authored UV.
     - Вывод G-buffer сигналов для DLSS-RR: `DiffuseAlbedo`, `SpecularAlbedo`, `WorldNormal + Roughness`, `LinearDepth`, `MotionVectors` (из VisBuf), `NoisyRadiance` + progressive accumulation fallback для не-RTX или выключенного DLSS.
4. **Интеграция NVIDIA Streamline `v2.14.16` (`src/gpu/streamline_bridge.{hpp,cpp}`):**
   - Подключить `native/third_party/streamline` (`sl.interposer.dll` + плагины DLSS/DLSS-RR/Reflex) с безопасным runtime-fallback при отсутствии поддерживаемого GPU/драйвера.
   - На RTX 3060: **DLSS Ray Reconstruction (DLSS-RR)** + **DLSS Super Resolution** (Quality / Balanced / Performance) + **NVIDIA Reflex**; авто-детекция и включение **DLSS Frame Generation** на RTX 40/50.
5. **Интеграция в редактор (`Render` / `Render+Wire` в `main.cpp` и `editor_ui.cpp`):**
   - Кнопки тулбара `Render` (клавиша `6`), переключатель `DLSS-RR`, отображение SPP / denoiser статуса и GPU-таймингов DXR + DLSS в телеметрии.
   - Композитинг моделирующего оверлея (3D Gizmo, сетка, wireframe поверх Render) без перезапуска аккумуляции при движении курсора.
6. **Верификация и коммит:** прогнать `frame_tests.exe` (включая аппаратный DXR Path Tracer тест), `node tests/web-sync-contract.mjs`, визуально проверить Path Traced скриншоты `models/car.hash` (стекло, краска, фары, отражения) и `models/human-female-1-standing.hash` (кожа SSS, ткань), обновить `ROADMAP.md` (пометить Этап 3 выполненным и расписать старт Этапа 4 Neira), закоммитить и запушить `origin/main`.

---

## Дальнейшие этапы (дорожная карта вперёд)

### Этап 4 — Движок Neira (`src/sim/`, `src/ai/`, `src/app_neira/`)
- **Аватар и деформации (`ComputeQueue`):** GPU Skinning + 52+ FACS/ARKit Blendshapes + корректирующие позы + GPU BLAS Refit.
- **Физика волос и тканей (`ComputeQueue` + Jolt `v5.7.0`):** GPU Compute **XPBD / Cosserat rods** для 50k–150k прядей волос, одежды и мягких тканей с коллизией против SDF тела; трёхуровневый рендер волос (ленты/призмы в DXR на RTX 20/30/40/AMD/Intel, аппаратный **RTX Hair LSS** на RTX 50) + DLSS-RR.
- **Zero-Copy Фитнес-тренер (`CopyQueue` + `ComputeQueue`):** Windows Media Foundation (веб-камера NV12 → `ID3D12Resource`) → **ONNX Runtime + DirectML `1.15.4`** (оценка позы человека на GPU без копирования через CPU) → IK/тренерская логика.
- **Неблокирующий AI-мост:** асинхронный C++ клиент **Gemini / OpenAI** (Realtime audio/vision/coaching), управляющий аватаром через `CommandBus` без блокировки 60–120 FPS рендера.

### Этап 5 — Унификация Web ↔ Native (Единая кодовая база ядер)
- Сборка `src/core/`, `src/scene/`, `src/geometry/`, `src/io/`, `src/editor/` через **Emscripten → WASM** для подключения в `index.html`, плюс единые Slang-шейдеры (`DXIL` + `WGSL`), чтобы правки геометрии, `HASH`, `SplinePatch`, `Retopology`, `Unite` и PBR вносились в одном месте для обеих версий.

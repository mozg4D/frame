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

### ✅ Web ↔ Native Sync (`SYNC-001..SYNC-005`)
- Бинарный кодек `HASH` v1 + RFC 1952 Gzip (`src/io/hash_codec.*`), загрузка реальных веб-сцен (`models/car.hash`, `models/human-female-1-standing.hash`, `tests/scenes/*.hash`).
- `SplinePatch` SPL1 кодек и Gregory-оценщик (`src/geometry/spline_patch.*`).
- Двойная компиляция общих шейдеров `Slang → DXIL + WGSL` (`shaders/shared/frame_pbr.slang`, `frame_curvature.slang`).
- Синхронизированный Floating Origin Sector 128 м в обоих движках (`node tests/web-sync-contract.mjs` — pass).

### ⚠️ Заметка по окружению
- После `DISM /Online /Add-Capability /CapabilityName:Tools.Graphics.DirectX~~~~0.0.1.0` файл `C:\Windows\System32\d3d12SDKLayers.dll` ещё не появился (вероятно, ожидает перезагрузку Windows). После перезагрузки `frame_tests.exe` автоматически активирует DX12 Debug Layer — в следующем чате стоит проверить, что он включился и выдаёт **0 ошибок / 0 предупреждений**.

---

## 🎯 СЛЕДУЮЩИЙ ЭТАП (для нового чата по команде `продолжай с native`)

### Этап 2 — Редакторское ядро Frame + Материалы/Текстуры + GPU SplinePatch Sync

**Цель этапа:** превратить нативный движок из высокопроизводительного вьюпорта в полноценный интерактивный 3D-редактор Frame, открывающий/сохраняющий `.hash` сцены с материалами, текстурами, гизмо, Marquee, панелями Objects/Attributes, единой шиной команд `CommandBus` и синхронизированным GPU-генератором поверхностей.

**Конкретный план работ для следующего чата:**
1. **Проверить DX12 Debug Layer** (если после ребута активен — добиться 0 ошибок/предупреждений в `frame_tests.exe`).
2. **Единая система материалов и Bindless-текстур (`src/render/material_system.*`):**
   - Поднять из `HASH` все 20 параметров `frameMaterialKeys` (`albedo/HSL, emissive, roughness, metallic, opacity/glass, ior, sss, sssRadius, alphaMode, maps`), декодировать встроенные PNG/JPEG (например, `stb_image` / WIC) в `ResourceDescriptorHeap`, поддержать per-triangle маски материалов (`K.faces`) и кубическую проекцию UV в `visbuf_shade.slang`.
   - Визуальная проверка на реальных `models/car.hash` и `models/human-female-1-standing.hash` (скриншот + проверка материалов/текстур).
3. **Интерактивные инструменты редактора (`src/editor/`):**
   - **Transform Gizmo** (Move/Rotate/Scale + Pivot Edit, отражение к камере как в Frame, без накопления shear, полярная декомпозиция базиса, запись в Delta Undo/Redo).
   - **GPU Marquee Selection** (прямоугольное выделение прямо по 64-битному Visibility Buffer / проекции) + клик-стекинг прозрачности.
   - **Engine `CommandBus`** (типизированная шина команд для UI, хоткеев, будущих плагинов и `frameAI` / Gemini).
4. **Нативный UI редактора Frame на Yoga + DirectWrite:**
   - Левая/правая прокручиваемые панели **Objects Browser** (виртуализированный список на 500 000 объектов — рендерятся только видимые ~30 строк!), **Attributes / Coordinate Manager** (Float64 Position/Rotation/Size с точным вводом и скрабом), **Materials Shelf**, **File Open/Save `.hash`** (нативные Win32 диалоги + Ctrl+Z / Ctrl+Y Undo/Redo).
5. **Синхронизация нового GPU RMF-Ribbon `SplinePatch` (`SYNC-006`):**
   - Проверить актуальный статус GPU `SplinePatch` в `index.html` (коммит `47481f3` и новее), спроектировать `IGpuGeometryGenerator` в `native/src/geometry/` для прямой генерации поверхностей сплайнов на DX12 Compute Queue без CPU-readback, и обновить `native/WEB_SYNC.md`.
6. **Верификация и коммит:** прогнать `frame_tests.exe`, `node tests/web-sync-contract.mjs`, визуально проверить рендер `models/car.hash` и 500k стресс-тест, обновить `ROADMAP.md` (пометить Этап 2 выполненным и расписать старт Этапа 3), закоммитить и запушить `origin/main`.

---

## Дальнейшие этапы (дорожная карта вперёд)

### Этап 3 — Аппаратный DXR 1.1/1.2 Path Tracer + NVIDIA Streamline (DLSS SR / DLSS-RR / Reflex)
- `src/render/dxr_pathtracer.*`: GPU BLAS/TLAS (с быстрым in-place BLAS refit для деформируемых мешей/Morph/Neira), Slang DXR Path Tracer поверх `shaders/shared/frame_pbr.slang` (Smart SSS, Smart Glass, Chiang/Marschner Hair BSDF, AgX).
- Интеграция `third_party/streamline` (`v2.14.16`): **DLSS Super Resolution + DLSS Ray Reconstruction (DLSS-RR) + Reflex** на базе уже готовых VisBuf Depth + `R16G16_FLOAT` Motion Vectors (авто-включение DLSS Frame Gen на RTX 40/50).
- Режим `Render` / `Render+Wire` / `Render+Isoparms` с кэшируемым моделирующим оверлеем поверх Path Tracer (паритет с Frame).

### Этап 4 — Движок Neira (`src/sim/`, `src/ai/`, `src/app_neira/`)
- **Аватар и деформации (`ComputeQueue`):** GPU Skinning + 52+ FACS/ARKit Blendshapes + корректирующие позы + GPU BLAS Refit.
- **Физика волос и тканей (`ComputeQueue` + Jolt `v5.7.0`):** GPU Compute **XPBD / Cosserat rods** для 50k–150k прядей волос, одежды и мягких тканей с коллизией против SDF тела; трёхуровневый рендер волос (ленты/призмы в DXR на RTX 20/30/40/AMD/Intel, аппаратный **RTX Hair LSS** на RTX 50) + DLSS-RR.
- **Zero-Copy Фитнес-тренер (`CopyQueue` + `ComputeQueue`):** Windows Media Foundation (веб-камера NV12 → `ID3D12Resource`) → **ONNX Runtime + DirectML `1.15.4`** (оценка позы человека на GPU без копирования через CPU) → IK/тренерская логика.
- **Неблокирующий AI-мост:** асинхронный C++ клиент **Gemini / OpenAI** (Realtime audio/vision/coaching), управляющий аватаром через `CommandBus` без блокировки 60–120 FPS рендера.

### Этап 5 — Унификация Web ↔ Native (Единая кодовая база ядер)
- Сборка `src/core/`, `src/scene/`, `src/geometry/`, `src/io/` через **Emscripten → WASM** для подключения в `index.html`, плюс единые Slang-шейдеры (`DXIL` + `WGSL`), чтобы правки геометрии, `HASH`, `SplinePatch`, `Retopology`, `Unite` и PBR вносились в одном месте для обеих версий.

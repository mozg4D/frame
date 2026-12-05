# Frame Wishlist (Deferred High-Complexity R&D)

This document captures ambitious geometry and AI features discussed for **Frame** that are intentionally deferred until:
1. The core application (`index.html` WebGPU + `Frame.exe` DX12) is rock-solid and bug-free, and
2. A stronger next-generation AI model is available to tackle genuinely hard topological reconstruction problems properly.

---

## 1. Core Goal: Optimal `SplinePatch` Reconstruction from Diverse Inputs

A single coherent surface/topology pipeline that turns messy, real-world inputs into **minimalist, artist/CAD-grade editable `SplinePatch` cages** — solving four tightly coupled pain points where classical heuristics break down on real production geometry:

1. **Dirty / broken high-poly 3D scans -> `SplinePatch`**
   - Focus is **not** clean STEP primitives (straight lines and circles are already easy), but complex real-world geometry: noisy 3D scans, ZBrush sculpts, non-manifold meshes, holes, self-intersections, and "kitbashed" scans where engineers bolted rough brackets/mounts directly onto a scan.
2. **Unstructured Point Clouds -> `SplinePatch`**
   - Direct reconstruction from noisy lidar/photogrammetry point clouds into watertight cubic Bezier patches.
3. **Multi-view Photos / Concept Images -> `SplinePatch`**
   - Reconstructing objects or characters (e.g. Neira's body/face from multi-view photos or Imagen/AI turnaround sheets) directly into clean editable `SplinePatch` cages — optionally leveraging depth/normal priors (such as Depth Anything) or commercially permissive image-to-3D foundations.
4. **Unifying `Unite`, `To Spline Patch`, and `Curvature Retopology`**
   - Replacing fragile, disconnected remeshing/unification tools with one dependable surface reconstruction + patch-layout engine.

### Target Domain Coverage
- Complex mechanical/industrial scans with added brackets/mounts.
- Sculpted organic forms (e.g. high-poly relief scans like `8, 9.stl`, ZBrush sculpts).
- **Human faces and bodies** (clean anatomical edge-loop flow).

### Quality Bar & Acceptance Litmus Tests
- **Minimalist, optimal cage (not just "any" quad mesh):** fewest patches required to represent the surface accurately, with clean edge loops following principal curvature, sharp creases, silhouettes, and functional/anatomical boundaries.
- **Litmus Test 1 — Sphere:** must produce a clean, symmetric, minimal quad-patch cage (e.g. 6 or 24 cells) with zero topological mess.
- **Litmus Test 2 — Real Messy Scan / Sculpt:** must preserve relief detail, sharp features, and clean patch flow on 600k+ triangle scans (e.g. `8, 9.stl`) and kitbashed scans.
- **Frame UX Standard:**
  - Same non-destructive Shaders-tab drag-and-drop workflow (`Q` tag), live preview, standard `C` bake to editable `SplinePatch`, full `.hash` persistence, and single-step Undo.
  - Strictly minimal editable numeric Attributes only (no debug readouts, no custom buttons, no clutter). Candidate user parameters to evaluate:
    - target cell budget (`cells`),
    - accumulated curvature angle limit (`max angle`),
    - geometric tolerance (`max deviation`),
    - input `noise tolerance`.

---

## 2. Lessons Learned & Promising Technical Directions

### What Was Tested & Why It Was Paused (Dec 2026)
- Prototyped a synthetic `SplinePatch` dataset generator + point-cloud U-Net (`FrameGeomUNet`, trained 100 epochs on Colab H100; archived in Google Drive folder `Frame_Neural3D` and local ignored `work/neural-spline/`).
- **Takeaway:** low point-wise field loss (`~10.3°` normal error, `~15.4°` 4-RoSy error) does **not** automatically yield an optimal `SplinePatch` cage. Feeding noisy per-point predictions into heuristic graph/dual extraction failed the Sphere litmus test.

### Directions to Explore Next Time
1. **Separate "Clean Surface Prediction" from "Deterministic Optimal Patch Layout":**
   - Use ML where ML excels: predicting a clean, denoised watertight surface (SDF / normals / sharp crease curves / clean principal-curvature field) from dirty scans, point clouds, or multi-view photos.
   - Explore **deterministic curvature-driven patch growth** on the clean surface: start from a seed and principal direction, grow each patch cell until an accumulated curvature-angle / max-deviation limit is reached, then run global relaxation + Bezier handle fitting.
2. **Train Topology Models Only on Genuinely Optimal Cages:**
   - Random synthetic cages teach arbitrary topology. Any learned topology generator (autoregressive / graph / B-rep patch-layout transformer) must be trained on curated or procedurally optimal minimalist quad-patch topologies (including CAD, organic forms, and human faces/bodies).
3. **Upgrade Stage 1 of the Existing GPU `Quad Patch` Shader:**
   - Frame already ships a fast, cross-platform GPU Stage 2/3 backend (WebGPU WGSL + DX12 Slang): cached full-res GPU BVH projection, tangential quad relaxation, Schneider 2x2 closed-form least-squares cubic Bezier fitting, and G1 handle alignment (`~10 ms` on Sphere, `~840–875 ms` on 649k-tri `8, 9.stl`).
   - Future upgrades should plug a far stronger **Stage 1 global quad-layout / seamless-parameterization / feature-aligned quad remesher** (or learned optimal layout) directly into this existing GPU Bezier fitter and native `SplinePatch` evaluator.
4. **Local "Mini-Tripo" / Multi-View 3D Generation (Commercial-Safe Only):**
   - Only adopt open-weight image-to-3D foundations if they carry clean commercial licenses (Apache-2.0 / MIT — verify licensing before integrating any Tripo/TRELLIS-family model) and output clean editable `SplinePatch` cages rather than dense triangle soup.

---

## 3. Explicitly Deprioritized / Settled Decisions

- **Offline Small LLM (`4B–9B`) for Controlling Frame (`window.frameAI`):**
  - **Decision:** skip. Engineering workflows require frontier reasoning quality; Neira / Frame AI control will stay powered by frontier cloud models (Gemini / OpenAI) driving the canonical `window.frameAI` / `--ai-pipe` toolset.
- **Dedicated PBR Texture Generation Sprint:**
  - **Decision:** low priority; AI material/texture generation is rapidly commoditizing and can be plugged in effortlessly later when needed.

---

## 4. Current Prerequisite Focus (Before Returning to This Wishlist)

- Harden Frame core stability and parity between Web (`index.html` / WebGPU) and Native (`Frame.exe` / DX12):
  - Zero rendering glitches (depth-occluded splines, crisp overlays at all scales from sub-mm STL to large scenes).
  - Reliable startup/hardware diagnostics across different user GPUs and drivers.
  - Rock-solid selection, deletion, hotkeys, gizmo interaction, Undo/Redo, and `.hash` round-trip reliability.

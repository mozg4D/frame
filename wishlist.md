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

- Follow the [unified core plan](UNIFIED_CORE_PLAN.md) before returning to these research goals. Preserve the following quality targets.
  - Zero rendering glitches (depth-occluded splines, crisp overlays at all scales from sub-mm STL to large scenes).
  - Reliable startup/hardware diagnostics across different user GPUs and drivers.
  - Rock-solid selection, deletion, hotkeys, gizmo interaction, Undo/Redo, and `.hash` round-trip reliability.

---

## Deferred Neira runtime work

Keep the proposed avatar engine separate from Frame acceptance. Preserve the [original design notes](https://github.com/mozg4D/frame/blob/f0c7990e0524c66ee19a23dc4753531830f1f9f4/native/ROADMAP.md#L249-L265) for GPU skinning and blendshapes with BLAS refit, hair and cloth dynamics, camera-based pose tracking and retargeting, and asynchronous AI control. Reassess dependencies, toolchain and hardware when this work resumes. Check DX12 debug-layer availability on the actual test machine.

## 5. Deferred Shaders Tab (`Curvature` / `Retopology` & `Quad Patch` / Quad Remesh)

Temporarily removed from the active UI (`#tabShaders` / `#shadersPanel`), WebGPU runtime (`native-surface-curvature`, `native-quad-patch-gpu`, `frame-retopo-kernel`, `frame-surface-wgsl`), and Native UI while core stability and Web/Native parity are hardened. Keep `icons.ICO_SHADERS` / `IconId::TabShaders` and `#frame-shader-progress` (`Compiling shaders...`) intact for re-activation.

### Known Broken Issues Recorded Before Removal
- **Curvature shader & Retopology (`Extrude` of `Square` with round end fillet):**
  - Repro scene: `#scene=v1.H4sIAAAAAAAACmNhSL-Ycvsi49dTvBvXXrR-9e67AgMExEa89r3m45K-bc6Jt7fii6rFlt8sNbSa7__hhn1V3IyzzewMf5yLoxWl3qSnJ5S0t4rydrFDdbqkpiWW5pSwMe5tOmtgcm_7mdVPDRd9_vB1jhlUgXw3B4TxP_kAl41sA4uQw_PFzIxMnwwYjNWFvA4fYK9WYGSxX2DCU7OBneHrLGeJBQwMDOwM2_c4Jh_LMfdXVGkWYLy0qYgFal5uYokhG-O32v8cl1fkPHm78JhpublXih2mbQ1NV1c3OJw-yHiChclfg5f5RU2JgoODHFvCMxenTIkfCfwqDQ_Yp7Q18n9juPaaexXIVhaGU7IFd08uzr58e-1x-7ub1TMFoOb-3WD3ul_Hd0_L38DE2nk7mVgYXNO_M_O9eL7kYrhT84rVE61hKtGDjpkhmTX48ro6dZv1mRtEtHY_nQbzCSPYxh1LSmODOa9OXGosWvj8TVE-LEp8asxjVzHJyGR7cM1bsKqUT8pz-q91u9rbzrw-JM7fwyLFwbhmmaCCx4T328sMP1_sZP30kpMRPQweJyWm63vrap07cz45MSXd-_SZk566D5PS00_7e2v76SY-THquo-epoxXo4aeTkJbuf9a7cUOFwiKBrzo8b5pO1LROOtUUUjZty5wjQmV6E8Q6DG7fNFY48PDAuX6BlhWpuqf0z3onpmt6-ug_S3mSlJZ-8hzLJ8vJ3t2nhLy9uoNuzvQ2Dr4hKiTM63PZR-dyUJAvLy-vztkzwry9Pg0nLp05dOLCJZuJc9cqbNQw3D6je-pcVXN71alzD9tu3LLDwtiwf-5aC3P7_SrML8LWLboy6U_Tnzl_vnillV07sufLnBAxu7JzU65sOnNk0pk_NmbJBjtyzp-bOWP6TG6xxykMDFtsP3_XAgeGTnOi0o6bwYtOl_z8rHirSRuWKIN9Agw5mRi4GFLzUhTSMnNyUksYzp4BAQ4HfiRBhZLKglRGVoai_NK8FAZ2hrfp671jQ7bI7Nqy7cv_B1z_YbnAtaKkqDQllYGxatvB1j2JJyxyrhtW9f35bM-HESfc3zgNUhJSBNI8znif9wz10NHQOLX-xBlfnZNnzic3MKiyu6mx6SkwM02RiWhQEXaeebGRPVQ45f1L2YaLDokGDKckvY98yLeqsT7G2D3H8-2SlcVn1dwsD1xhaD3IoJHOFdyvx75x8w0eD8a5pw8UmKf2lt7mtWbX4DWfr_5l661pf7ex8025__z2lztyeueOBGRo8CxpdDjJmDHB8oSAmkLYr_D10rUnry08ZuqZ-9m_ekergV2I3HJHMQXnGY0WC2ybaz9n3WbeuX13bHJ45GFeo7WWpXtS9_Yy97BxNTLucpym4OzA8ExVgleEiVlC3ivZnOPRWidnAV4-EwGGwoRzLIwM5tr_Wb8yMjCwMdx7dz1lZe2VMPbc6RM-Xwn7ncCADD7YMxAF0NV92E9IBxvDHdGXk_6wFsofimDusIvcHI_D5gYCNu9HVYfh4gZMOlV6doq0-sETDkFbg7YdY5nBCFPLzrA7iP9N5Bv9NlnxutqAY9Wv2aAywYWliUWpLAzXODs3CFhMZTxfUh-k1nljOaywQS8k2BgfGS1WEphiyvNo_ocbB5c_ypsEVYlIgK_L51759uZg6m_nWeu63345d5ubazaneMonyz9bRfSsIrJKH7x9be1pw35Ytsvv9hvuiqfvFVRzq6Y0Oh49uDjtE1OrZhr7sq8vslYUS1rP6TGcvsPg4lnHH88P6d6WfMx3ZfopnZgflrcaGUVNND7OnTR_jyZb7JxGk4_83xyYWBY8kpEwYWgsmux3A-gSAKV_fwWOBgAA`
  - Curvature visualization exhibits erratic angle/band artifacts across rounded extruded caps/fillets, and `Retopology` produces broken/nonsensical quad patch topology on this extruded solid.
- **Quad Remesh (`Quad Patch`):**
  - Stage 1 quad-layout extraction frequently fails or produces poor seam/pole placement on general meshes (including clean shapes like rounded extrusions) before Stage 2/3 Bezier fitting.

### UX Requirements When Re-Introducing the Shaders Tab
1. **Tab icon:** Re-use preserved `icons.ICO_SHADERS` / `IconId::TabShaders`.
2. **Drag-and-drop preview:** Dragging a shader chip from `#shadersPanel` must center the drag ghost directly under the pointer (`left`/`top` centered on `clientX`/`clientY`, zero offset drift away from the cursor).
3. **Click-to-apply:** Clicking a shader item while an object is selected in the scene must immediately attach that shader tag to the selected object (in addition to supporting drag-and-drop onto an Objects Browser row).
4. **Legacy `.hash` tolerance:** While the Shaders tab is removed, `.hash` import/restore must silently ignore any legacy `curvature` or `quad_patch` tags so existing shared scenes load cleanly without errors.

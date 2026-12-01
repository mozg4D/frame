# Frame AI modeller

An offline, CPU-only workspace for authoring editable Frame spline cages, checking their surfaces from several views, and exchanging native `.hash` files. It is designed for an agent to edit a small set of controls, render the result, inspect it, and repeat.

The spline evaluator, spline seam classifier, and HASH codecs are extracted from this checkout's `index.html`. The tool does not launch Frame, a browser, WebGPU, or a graphics driver. A CPU normal adapter builds shading fans using the native seam classification, and NumPy and Pillow rasterize the native evaluator's temporary triangle mesh. The saved authoring model remains a cubic spline cage.

Image references and optional relative-depth estimates support modelling decisions. Automatic multiview reconstruction, camera calibration, topology selection, and image-to-cage fitting are not implemented.

## Requirements

- Node.js 22 or newer. Exact JSON persistence uses `JSON.rawJSON` to preserve signed zero.
- Python 3.10 or newer, NumPy, and Pillow.
- This Frame checkout, including `index.html`.

Run the following commands from the repository root:

```bash
python3 -m pip install -r tools/ai-modeller/requirements.txt
node tools/ai-modeller/cli.mjs help
```

`npm run model:cpu -- ...` is an equivalent entry point for the Node CLI.

The CLI accepts `--frame-source /path/to/index.html` to use another local Frame source. Source extraction executes that file's embedded numeric code; use a trusted checkout. Reports include its SHA-256. Rendering uses `--python`, then `CODEX_PRIMARY_RUNTIME_PYTHON`, then `python3` to select Python.

## Low-heel Mary Jane example

```bash
node tools/ai-modeller/cli.mjs example shoe --out work/shoe.cage.json
node tools/ai-modeller/cli.mjs inspect work/shoe.cage.json
node tools/ai-modeller/cli.mjs render work/shoe.cage.json --out work/shoe-preview --mode cage --views front,right,left,back,top,bottom,three-quarter
node tools/ai-modeller/cli.mjs render work/shoe.cage.json --out work/shoe-studio --mode shaded --lighting studio --views right,three-quarter
node tools/ai-modeller/cli.mjs export work/shoe.cage.json --out work/shoe.hash
node tools/ai-modeller/cli.mjs import work/shoe.hash --out work/shoe-reopened.cage.json
```

The included example follows a low-heel Mary Jane reference: a rounded blunt toe, pale lilac upper, thin sole edge, broad low block heel, forward-arched instep strap, and silver heart buckle. The upper, sole, heel, heel rubber, strap, hollow heart ring, and buckle pin are separate editable components with their own materials. Use the current `inspect` report for anchor, curve, patch, and triangle counts.

The model contains the exterior and a small rolled edge around the opening. It has no lining, insole, stitches, or tread, and does not provide complete wall thickness. Dimensions are estimated from the reference; this is a modelling example, not a measured reconstruction or manufacturing model. Side-by-side reference views and overlays are part of the shape review.

`examples/shoe.mjs` exposes `createShoe(K, options)` with `length`, `width`, `height`, `approximation`, `upperApproximation`, and `buckle` options for JavaScript callers; the CLI's `example shoe` command uses its defaults. The upper uses one complete master cubic at each station, with no intermediate shoulder ring. Its default 2-degree approximation keeps native ribbon evaluation and seam normals useful for close inspection; other components default to 6 degrees. These angles control derived tessellation, not the number of authored controls. The strap uses exact cubic splits and a smoothly rotating width direction; the heel uses compatible ruled profiles. `examples/shoe-buckle.mjs` builds the heart ring and pin in a configurable local frame. Both examples persist ordinary native controls and handles, without stored surface cells.

`render` writes individual PNG views, surface masks, a montage, `scene.render.json`, a geometry report, and a camera/render report. Reference views also receive overlay and comparison images. `--save-depth` adds camera-relative depth arrays; uncovered pixels are negative infinity. Geometry reports expose incomplete surfaces and triangle-incidence issues; they do not certify absence of self-intersections or a watertight solid.

## Authoring and persistence

The companion `.cage.json` project uses schema `frame-ai-cage/1` and millimetres. Each component has a stable project ID, name, material, and native version-2 cage containing control positions, relative cubic handles, sequences, and approximation settings. Inspect the JSON for actual control/segment IDs and example landmarks; `inspect` prints counts and geometric diagnostics.

The project JSON is the working document. Render meshes and images are derived outputs. References, image paths, and modelling notes remain companion data and are not embedded into the exported HASH.

```bash
node tools/ai-modeller/cli.mjs init --out work/study.cage.json --name "Spline study"
node tools/ai-modeller/cli.mjs edit work/shoe.cage.json --ops work/changes.json
node tools/ai-modeller/cli.mjs undo work/shoe.cage.json
```

An edit file is an array of operations or an object with an `operations` array. The whole batch runs on a private candidate; validation must succeed before the project is replaced. In-place edits retain one `.previous` version. `undo` swaps the current and previous versions, so a second call redoes the swap; this is not a multilevel history. Use `--out another.cage.json` to save a separate edited candidate. Serialize writes to one project file.

Example edit file:

```json
{
  "operations": [
    {"op": "material.set", "component": "upper", "material": {"color": [0.30, 0.48, 0.56]}},
    {"op": "transform", "component": "strap", "translate": [0, -2, 0]},
    {"op": "project.rename", "name": "Shoe study B"}
  ]
}
```

### Operations

Component operations use `component` as their project ID. Numeric vectors are finite `[x,y,z]` arrays. Handles `ha` and `hb` are offsets from their respective endpoints, not world-space handle positions. Material `color` is sRGB in `[0,1]`; `roughness` and `metallic` also use `[0,1]`.

| Operation | Main fields and behavior |
| --- | --- |
| `component.add`, `component.remove` | Create an empty component or remove it. Creation accepts `name`, `material`, `angle`, and `surface`. |
| `primitive` | Create a component from native `type` and `params`; supported types are cube, cylinder, tube, sphere, capsule, square, circle, polyhedron, and helix. Defaults come from Frame. |
| `loft` | Create a sparse cage from equally sized `rings`/rows. Options: `closed`, `capStart`, `capEnd`, `tension`, `angle`. Returns the row control IDs. |
| `vertex.add`, `vertex.set` | Add a `position`, or set an existing `vertex` to `position`. Add returns its native vertex ID. |
| `vertices.move` | Move listed `vertices` by `delta`. |
| `curve.add` | Connect existing `a` and `b`; optional `ha`, `hb`, `sequence`, `border`, `soft`. Returns a segment ID. |
| `handle.set` | Set a `segment` handle using `side: "ha"` or `"hb"` and `vector`; optional `soft`. |
| `curve.split` | Split `segment` at `t`, strictly between zero and one; returns the new vertex and segment IDs. |
| `elements.delete` | Delete listed `vertices` and/or `segments` through the native kernel. |
| `vertices.weld` | Merge `source` into `target`, retaining the target position. |
| `tangents.soft`, `tangents.hard` | Apply the native tangent operation to listed `vertices`. |
| `sequence.join` | Join listed `segments` into a native sequence when their connectivity permits it. |
| `border.set` | Set the boundary flag on listed `segments` with `value`. |
| `surface.set` | Set `value: false` for an explicit wire-only component, or `true` for a surface component. |
| `material.set` | Merge supplied material fields into that component's material. |
| `approximation.set` | Set component and edge approximation `angle` in the native range `[1,180]` degrees. |
| `transform` | Apply `translate` and componentwise `scale` about `origin`; scales must be nonzero. Relative handles scale with the points. This operation does not accept a rotation matrix. |
| `boundary.match` | Copy endpoint positions and handles from `sourceComponent`; `segments` is an array of `{target, source, reverse?}` pairs. This matches the boundary geometry, not a certificate of smooth cross-boundary tangency. |
| `reference.add`, `reference.remove` | Add/replace a `reference` for one view, or remove by `view`. |
| `project.rename` | Set project `name`. |

The working project can retain isolated controls as draft warnings: add points in separate batches, then connect them. Use `--mode controls` to see points that have no curves yet. For larger constructions, use the exported JavaScript helpers and the native kernel methods, then validate the completed project. Do not invent IDs or reset the native `next` counter.

An unfinished surface may have valid curves but no resolvable cells. Preview reports the surface error and draws its curves; it does not invent a filling mesh. Explicit `surface: false` components skip surface building and export as ordinary editable Splines, including point-only cages with at least one control. Empty zero-control components cannot be exported. Surface components require connected, valid cages and a successful surface rebuild before HASH export. A wire has no surface silhouette.

## Views and image references

The modeller uses **X right, Y up, Z forward**. In the shoe example, +Z points toward the toe and +X toward the outside of the right shoe. Names below belong to this tool; Frame's historical editor view names use a different mapping.

| View | Viewer position direction from target | Image up |
| --- | --- | --- |
| `front` | +Z | +Y |
| `back` | -Z | +Y |
| `right` | +X | +Y |
| `left` | -X | +Y |
| `top` | +Y | -Z |
| `bottom` | -Y | +Z |
| `three-quarter` | `[1,0.65,1]`, normalized | Projected +Y |

All preview cameras are orthographic. Automatic framing is useful for inspection, but measured comparisons require a fixed `target` and vertical `span` in millimetres. `direction` points from the target toward the viewer, not along the camera's viewing ray. `up` must not be parallel to `direction`.

```bash
node tools/ai-modeller/cli.mjs reference work/shoe.cage.json --view right --image references/right.png --direction 1,0,0 --target 0,60,0 --span 300 --opacity 0.35
node tools/ai-modeller/cli.mjs render work/shoe.cage.json --out work/right-comparison --views right --mode cage
```

Alternatively, pass `--camera-json cameras.json`:

```json
{
  "views": {
    "right": {
      "direction": [1, 0, 0],
      "up": [0, 1, 0],
      "target": [0, 60, 0],
      "span": 300,
      "reference": {"path": "references/right.png", "opacity": 0.35}
    }
  }
}
```

Reference paths inside camera JSON are relative to that camera file. Project reference paths are relative to the project; the `reference` command records an absolute image path. A reference occupies the full output image rectangle. Aspect-ratio changes are rejected: crop deliberately or match `--width` and `--height`. Images with unknown perspective or inconsistent generated details still require modelling judgment; an overlay does not calibrate them.

For this shoe, a side image with the toe pointing left belongs to `right` (+X viewer). Register one image per view; deliberately crop a single view from a collage before attaching it. The target/span values above are an illustrative starting point for the low-heel example, not a measured camera fit. Adjust framing against the actual image, then keep the camera fixed while reviewing silhouette and proportions. The reference image remains companion data, while the `.hash` contains the editable model.

### Rendering controls

The CLI forwards `--views`, `--width`, `--height`, `--mode`, `--shading`, `--lighting`, `--depth-bias`, `--labels`, `--handles`, `--xray`, `--camera-json`, and `--save-depth`. `--angle` overrides tessellation quality for that build without editing the authoring project.

- `shaded`: two-sided material-colored surfaces under the selected lighting; explicit wires and unfinished surfaces retain their curves.
- `cage`: shaded surfaces plus real cubic curves, with hidden lines removed by depth testing.
- `controls`: cage plus visible control points; add `--labels` and `--handles` for editing diagnostics.
- `silhouette`: surface coverage only. Separate `*-mask.png` files use white for covered pixels.

`--shading auto` and `--shading smooth` use supplied `cornerNormals` when available. They fall back to area-weighted vertex normals only when those corner normals are absent; that fallback does not classify native spline seams. `flat` bypasses corner normals and exposes triangle orientation changes. `--depth-bias` is a world-unit visibility tolerance for curves; increase it cautiously around thin nearby surfaces. `--xray` explicitly shows occluded curves and controls.

`--lighting diagnostic` is the default, with simple color-based lighting for shape inspection. Optional `--lighting studio` adds broad highlights using the material's `roughness` and `metallic`, the same surface normals, and a neutral studio environment. It uses an approximate GGX-style response and fixed tone mapping; it is not a physically calibrated renderer or a match for Frame's native PBR materials. It has no inter-object shadow tracing or environment-map reflections. Lighting changes neither evaluated geometry nor depth, surface masks, or the cubic cage. Both modes shade the visible side of open surfaces, without changing the model's winding.

The Python renderer also runs independently on a built mesh JSON. Derived render JSON is compact to avoid inflating dense tessellations with indentation; the editable project and diagnostic reports remain formatted. It additionally accepts `--line-width`, `--reference` for one selected view, and `--reference-opacity`; these three options are not forwarded by the Node CLI.

```bash
node tools/ai-modeller/cli.mjs build work/shoe.cage.json --out work/shoe.render.json
python3 tools/ai-modeller/render.py --input work/shoe.render.json --output work/controls --mode controls --views three-quarter --labels --handles
```

### Native spline seams and CPU normals

Normal generation is part of the ordinary project build. `loadKernel()` installs `K.modellerBuildSplineSurface`, which keeps the native evaluator's positions, indices, and boundary samples. `normals.mjs` executes the selected Frame source's exact cross-tangent seam classifier, including its recognized analytic quad cases. Shared spline seams split shading where that classifier finds a discontinuity; the polygon mesh's 44-degree crease rule is not used.

The adapter then accumulates triangle area normals within connected CPU corner fans, stopping at classified hard seams and nonmanifold edges. This supplies per-corner normals to the preview while preserving shared logical geometry. It follows the native fan contract, but performs no GPU readback and does not claim bit-identical packed GPU normals. A source change that invalidates the extraction or shader contract is reported as an error.

Each built component's `normalReport` records `method: "native-cross-tangents-cpu-fans"`, whether the native seam classifier was used, sampled hard-edge counts, and fan/split-vertex diagnostics. Render reports identify supplied corner normals as `native-corner`; for this tool's own builds, that means the CPU adapter described here. The label alone is not evidence that GPU normals were read or that a scene was visually checked in Frame. Normal classification also does not prove outward winding, solid topology, or reference likeness.

## Optional CPU depth guidance

`depth.py` runs the external [Depth Anything V2 Small ONNX model](https://huggingface.co/onnx-community/depth-anything-v2-small) using **only ONNX Runtime's `CPUExecutionProvider`**. The default model revision is pinned in the script. Weights are not bundled. Downloading requires the explicit `--download` flag; otherwise the script uses already cached weights or a supplied local model.

```bash
python3 -m pip install -r tools/ai-modeller/requirements-depth.txt
python3 tools/ai-modeller/depth.py references/right.png --out work/depth/right --download --threads 3
```

For offline local weights:

```bash
python3 tools/ai-modeller/depth.py references/right.png --out work/depth/right --model /models/model.onnx --config /models/preprocessor_config.json
```

Outputs are `.npy` relative model values resized to the input image, a percentile-normalized grayscale `.png`, and a `.json` report recording model revision, weight hash, CPU provider, dimensions, and timings. The PNG is a visualization, not a metric depth measurement. Neither output supplies millimetres, calibrated cameras, confidence estimates, multiview fusion, or a fitted cage. Use depth as a secondary shape cue alongside contours and known dimensions.

## HASH interchange scope

The supported scene is one root Group containing surface components as **SplinePatch → editable Spline**, and explicit wire components as editable Splines. Export stores native authoring records and materials, not a baked polygon model. Native encoding, decoding, metadata validation, and CPU surface rebuilds run before the output is published.

Import is intentionally narrower than Frame's general scene loader. Ordinary saved viewport cameras, flags, pivots, display-unit metadata, timeline settings without animation, and supported shared materials can be retained; they do not become preview camera settings. Unchanged shared materials retain their native identity; editing one component's shared material detaches that component's material. Object matrices must remain identity. Textures, polygon material masks, UVs, lights, plugin/animation authoring, arbitrary extra hierarchy, baked polygon meshes, and unsupported material effects are rejected rather than silently discarded. The code and explicit rejection messages are authoritative for the subset.

Cage and material roundtrip checks verify the native codec and CPU geometry path. **They do not certify that the file has been opened and visually checked in a GPU-backed Frame browser.** Keep that claim separate when reporting validation. The project JSON and source checkout remain the reusable modelling workspace even when a scene exceeds this HASH import subset.

## Maintenance and verification

| File | Ownership |
| --- | --- |
| `kernel.mjs` | Native kernel/default extraction, normal-adapter installation, canonical cages, exact JSON and hashes. |
| `normals.mjs` | Native cross-tangent seam classification and connected CPU corner-fan normals. |
| `project.mjs` | Project validation, persistence, native surface builds, geometry reports. |
| `edit.mjs` | Transactional agent-facing edits and sparse loft authoring. |
| `hash.mjs` | Native codec extraction and the supported interchange hierarchy. |
| `cli.mjs` | Command routing, filesystem paths, renderer process execution. |
| `render.py` | CPU projection, z-buffer, diagnostic/studio lighting, supplied corner normals, curves and references. |
| `depth.py` | Optional pinned-model CPU depth inference. |
| `examples/shoe.mjs` | Editable low-heel Mary Jane exterior and material boundaries. |
| `examples/shoe-buckle.mjs` | Editable hollow heart ring and buckle pin. |

Use the focused checks for the contracts being changed:

```bash
npm run test:model:cpu
```

The underlying checks can also run separately:

```bash
node --test tools/ai-modeller/test_*.mjs
python3 tools/ai-modeller/test_render.py
```

Depth inference additionally needs real model weights and an image; a dependency import alone is not an inference test. Native-source extraction deliberately fails when an owning declaration moves or changes shape. Update the adapter against the current source, not a copied replacement kernel. Follow [AGENTS.md](AGENTS.md) for the scoped maintenance contracts.

# Native frameAI modeling behavioral conformance

- Run: 2026-12-05T13:25:13.733Z
- Commit: `5f223d20645d98a1b36889570af3db15f30cd564`
- Node: `v24.22.3`; suite SHA-256: `9e79f5869c72f1dc91ec7cac18e940565abbac364e623fc643e12a9adb6100d9`.
- Bridge SHA-256: `55ac2a5729d1f684b6c7d3a913376e8c638693240bb14f4b06cf9f209adde5aa`
- Build: `python3 native/tests/build_cpu.py` (portable C++23 CPU core, Release).
- This environment used `CMAKE=/tmp/frame_io_matrix_cmake/cmake/data/bin/cmake`; meshoptimizer v1.3.
- Run command: `node tests/pro-api-behavior-modeling.mjs --report`.
- Cases: **277 total; 208 passed; 69 failed**. Exit code: **1**.
- Behavioral cases: **167 total; 98 passed; 69 failed**. Schema-validation cases: **110 total; 110 passed; 0 failed**.
- Failures below are active assertions, never expected failures or skipped coverage.
- Each case starts a separate real native bridge process; process shutdown is checked.
- Invalid-input checks compare the native error envelope, SHA-256 of native HASH authoring serialization, scene/selection, history depths and labels, soft-selection settings, plus case-specific inspections. Schema tests also verify the specific rejected parameter and error category.
- Geometry checks use actual native vertices and indices. Independent JS oracles check coordinates, bounds, triangle areas, volume and edge incidence as applicable.
- This certifies CPU CommandBus behavior only. Window/view commands are checked through their native state API; no rendered pixels, desktop UI, DX12 or GPU behavior is claimed.
- Retopology quad counts mean independent disjoint coplanar triangle pairs: the registered QEM API exposes triangles, not authored quad faces. QuadPatch separately checks its real cage.
- Material tests compare object/geometry identities visible through the API, coordinates, topology, counts and bindings. The API does not expose CPU allocation identities, so hidden duplicate allocations cannot be certified absent.
- UV template checks cover reported dimensions and byte count; the API does not return raster pixels. Native translation-only animation samples are explicitly checked in metres; the separate affine-response assertion enforces the full public matrix and millimetre contract.
- Generator operations are real `scene.create` types. Native automatic spline tangents use `smooth`; unsupported `auto` is checked for clean rejection. Generic tag read/set covers morph/physics/curvature; material tags use the material APIs.
- Scope: only this report and `tests/pro-api-behavior-modeling.mjs` are changed. Production mismatches are preserved for follow-up fixes.

## Per-group results

| Group | Total | Passed | Failed |
| --- | ---: | ---: | ---: |
| Polygon modeling | 21 | 9 | 12 |
| Selection | 6 | 2 | 4 |
| Hierarchy and clipboard | 14 | 12 | 2 |
| Splines | 22 | 13 | 9 |
| CAD generators | 14 | 8 | 6 |
| Live propagation | 9 | 9 | 0 |
| Tags and morph | 20 | 10 | 10 |
| Physics | 7 | 3 | 4 |
| Materials | 9 | 7 | 2 |
| UV | 8 | 7 | 1 |
| Curves and animation | 18 | 7 | 11 |
| Diagnostics and measurement | 19 | 11 | 8 |
| Schema validation | 110 | 110 | 0 |

## Native source identity

These hashes identify the production command implementation tested, independently of unrelated test commits.

| Source | SHA-256 |
| --- | --- |
| `native/src/editor/frame_ai_tools.cpp` | `7ea3945949a26356c1b1caab9a7e16c3f05102d9e0dc55258837d5414ed62e50` |
| `native/src/editor/command_bus.cpp` | `c4183d55d17c3580c62151ad83e925ca45e7035685fe588156a8514082ebb526` |
| `native/src/editor/frame_ai_bridge.cpp` | `eb83ddb0033fdfb31b98a5c1cab9f1f6dc4578aad8dc71af3a57980b9c079337` |
| `tests/native-bridge.mjs` | `b55829415dc98ad21c5d5699903017d9e611cc8f04212b215d6c3d9cdac043b0` |

## Registered tools exercised

Observed calls cover **70** registered tools out of **217** discovered at runtime. Supporting setup/inspection tools are included; this is not a claim that every tool branch is covered.

| Registered tool | Schema/handler source |
| --- | --- |
| `animation.inspect` | `native/src/editor/frame_ai_tools.cpp:4012` |
| `animation.key` | `native/src/editor/frame_ai_tools.cpp:4026` |
| `animation.sampleTransforms` | `native/src/editor/frame_ai_tools.cpp:4135` |
| `animation.seek` | `native/src/editor/frame_ai_tools.cpp:4114` |
| `animation.tangent` | `native/src/editor/frame_ai_tools.cpp:4162` |
| `animation.trajectory` | `native/src/editor/frame_ai_tools.cpp:4194` |
| `curves.inspect` | `native/src/editor/frame_ai_tools.cpp:4207` |
| `curves.view` | `native/src/editor/frame_ai_tools.cpp:4218` |
| `diagnostics.appearance` | `native/src/editor/frame_ai_tools.cpp:4902` |
| `diagnostics.normals` | `native/src/editor/frame_ai_tools.cpp:4831` |
| `diagnostics.replicas` | `native/src/editor/frame_ai_tools.cpp:5009` |
| `diagnostics.softSelection` | `native/src/editor/frame_ai_tools.cpp:5025` |
| `edit.copy` | `native/src/editor/frame_ai_tools.cpp:2298` |
| `edit.history` | `native/src/editor/frame_ai_tools.cpp:2303` |
| `edit.paste` | `native/src/editor/frame_ai_tools.cpp:2300` |
| `geometry.bevel` | `native/src/editor/frame_ai_tools.cpp:2625` |
| `material.assign` | `native/src/editor/command_bus.cpp:565` |
| `material.create` | `native/src/editor/command_bus.cpp:1831` |
| `material.delete` | `native/src/editor/command_bus.cpp:1379` |
| `material.duplicate` | `native/src/editor/command_bus.cpp:1369` |
| `material.texture` | `native/src/editor/frame_ai_tools.cpp:3625` |
| `measure.gap` | `native/src/editor/frame_ai_tools.cpp:4719` |
| `mesh.create` | `native/src/editor/frame_ai_tools.cpp:2668` |
| `mesh.edit` | `native/src/editor/frame_ai_tools.cpp:2903` |
| `mesh.inspect` | `native/src/editor/frame_ai_tools.cpp:2735` |
| `mesh.replace` | `native/src/editor/frame_ai_tools.cpp:2852` |
| `mesh.retopologize` | `native/src/editor/frame_ai_tools.cpp:3077` |
| `mesh.toSplinePatch` | `native/src/editor/frame_ai_tools.cpp:3155` |
| `morph.edit` | `native/src/editor/frame_ai_tools.cpp:3762` |
| `physics.configure` | `native/src/editor/command_bus.cpp:1755` |
| `physics.inspect` | `native/src/editor/frame_ai_tools.cpp:3893` |
| `physics.reset` | `native/src/editor/frame_ai_tools.cpp:3916` |
| `physics.setMasses` | `native/src/editor/frame_ai_tools.cpp:3928` |
| `physics.step` | `native/src/editor/frame_ai_tools.cpp:3983` |
| `scene.connect` | `native/src/editor/frame_ai_tools.cpp:1744` |
| `scene.convert` | `native/src/editor/frame_ai_tools.cpp:1784` |
| `scene.create` | `native/src/editor/frame_ai_tools.cpp:1071` |
| `scene.export` | `native/src/editor/frame_ai_tools.cpp:2112` |
| `scene.group` | `native/src/editor/command_bus.cpp:286` |
| `scene.inspect` | `native/src/editor/frame_ai_tools.cpp:1587` |
| `scene.rescale` | `native/src/editor/command_bus.cpp:336` |
| `scene.select` | `native/src/editor/frame_ai_tools.cpp:1452`, `native/src/editor/command_bus.cpp:186` |
| `scene.share` | `native/src/editor/frame_ai_tools.cpp:2287` |
| `scene.ungroup` | `native/src/editor/command_bus.cpp:299` |
| `scene.update` | `native/src/editor/frame_ai_tools.cpp:1291` |
| `selection.invert` | `native/src/editor/frame_ai_tools.cpp:2353` |
| `selection.loop` | `native/src/editor/frame_ai_tools.cpp:2366` |
| `selection.soft` | `native/src/editor/frame_ai_tools.cpp:2404` |
| `shader.quadPatch` | `native/src/editor/frame_ai_tools.cpp:3247` |
| `spline.border` | `native/src/editor/frame_ai_tools.cpp:3359` |
| `spline.create` | `native/src/editor/command_bus.cpp:601` |
| `spline.delete` | `native/src/editor/frame_ai_tools.cpp:3393` |
| `spline.inspect` | `native/src/editor/frame_ai_tools.cpp:3288` |
| `spline.lineCut` | `native/src/editor/frame_ai_tools.cpp:3434` |
| `spline.outline` | `native/src/editor/frame_ai_tools.cpp:3459` |
| `spline.rebuild` | `native/src/editor/frame_ai_tools.cpp:3486` |
| `spline.replace` | `native/src/editor/frame_ai_tools.cpp:3507` |
| `spline.tangents` | `native/src/editor/frame_ai_tools.cpp:3532` |
| `tag.list` | `native/src/editor/frame_ai_tools.cpp:3675` |
| `tag.read` | `native/src/editor/frame_ai_tools.cpp:3693` |
| `tag.set` | `native/src/editor/frame_ai_tools.cpp:3728` |
| `transform.apply` | `native/src/editor/frame_ai_tools.cpp:2420` |
| `transform.setPivot` | `native/src/editor/command_bus.cpp:496` |
| `uv.inspect` | `native/src/editor/frame_ai_tools.cpp:4232` |
| `uv.renderTemplate` | `native/src/editor/frame_ai_tools.cpp:4412` |
| `uv.set` | `native/src/editor/frame_ai_tools.cpp:4329` |
| `uv.window` | `native/src/editor/frame_ai_tools.cpp:4429` |
| `view.edgeAngles` | `native/src/editor/frame_ai_tools.cpp:4444` |
| `view.project` | `native/src/editor/frame_ai_tools.cpp:4493` |
| `view.set` | `native/src/editor/frame_ai_tools.cpp:4522` |

## Behavioral discrepancies and reproducers

Each sequence below starts in a fresh bridge process. Execute entries sequentially as `{op:"call", tool, args}` and await each response. Captured GUIDs must be replaced with the identity fields returned in the new run; a per-case mapping identifies their producers (`hash`, `guid`, or inspection fields). Do not combine the sequence into api.batch, which has different completion barriers.

Snapshot-only and redundant intermediate reads are removed from the JSON sequences. Essential setup, edits and history workflows remain. Each filtered invocation executes the full case and its assertions with fresh runtime identities, providing an immediately runnable reproducer.

### 1. Polygon modeling: addPoint face: exact topology, analytic position and history

**Expected contract:** mesh.edit must insert one shared logical vertex, split each incident triangle, preserve the closed manifold and restore exact geometry in one Undo/Redo.

**Tools:** `mesh.edit`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:2903`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='addPoint face: exact topology, analytic position and history'
```

**Observed assertion/response:**

```text
Explicit edge/barycentric position[0]: expected 50 +/- 0.0001, actual 60
```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Oracle mesh","vertices":[0,0,0,100,0,0,0,100,0,0,0,100],"indices":[0,2,1,0,1,3,0,3,2,1,2,3],"creaseAngle":180}},
  {"tool":"edit.history","args":{"action":"clear"}},
  {"tool":"mesh.edit","args":{"id":"23dd33d3026bb43c4669299f77ee4af2","op":"addPoint","face":0,"barycentric":[0.2,0.3,0.5]}},
  {"tool":"edit.history","args":{"action":"undo"}},
  {"tool":"edit.history","args":{"action":"redo"}},
  {"tool":"mesh.inspect","args":{"id":"23dd33d3026bb43c4669299f77ee4af2","topology":true}},
  {"tool":"edit.history","args":{"action":"status"}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `23dd33d3026bb43c4669299f77ee4af2` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":3,"tool":"mesh.edit","response":{"ok":true,"result":{"message":"Executed mesh.edit (addpoint)","entity":16777217,"guid":"23dd33d3026bb43c4669299f77ee4af2"}}},
  {"call":7,"tool":"edit.history","response":{"ok":true,"result":{"undoDepth":1,"redoDepth":0,"historyBytes":632,"lastUndo":"Mesh Edit (addpoint)","lastRedo":""}}}
]
```

### 2. Polygon modeling: lineCut: projected top-view cut preserves sheet area and exact history

**Expected contract:** Screen Line Cut subdivides only intersected triangles, shares diagonal intersections, preserves sheet area, and is one reversible edit.

**Tools:** `mesh.edit`, `view.set`, `view.project`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:2903`, `native/src/editor/frame_ai_tools.cpp:4522`, `native/src/editor/frame_ai_tools.cpp:4493`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='lineCut: projected top-view cut preserves sheet area and exact history'
```

**Observed assertion/response:**

```text
Expected cut intersection [0,0,50], actual positions [[100,0,100],[100,0,23.085743],[23.085743,0,23.085743],[100,0,0],[0,0,0],[0,0,23.0857487],[0,0,100]]
```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Oracle mesh","vertices":[0,0,0,100,0,0,100,0,100,0,0,100],"indices":[0,2,1,0,3,2],"creaseAngle":180}},
  {"tool":"view.set","args":{"index":1,"focus":"8a82997900edb3f1b8010a75f85bf7c2"}},
  {"tool":"view.project","args":{"id":"8a82997900edb3f1b8010a75f85bf7c2","point":[150,0,50]}},
  {"tool":"edit.history","args":{"action":"clear"}},
  {"tool":"mesh.edit","args":{"id":"8a82997900edb3f1b8010a75f85bf7c2","op":"lineCut","line":[[409.3426208496094,430],[1030.6573486328125,430]],"visibleOnly":false,"useSelection":false}},
  {"tool":"edit.history","args":{"action":"undo"}},
  {"tool":"edit.history","args":{"action":"redo"}},
  {"tool":"mesh.inspect","args":{"id":"8a82997900edb3f1b8010a75f85bf7c2","topology":true}},
  {"tool":"edit.history","args":{"action":"status"}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `8a82997900edb3f1b8010a75f85bf7c2` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":2,"tool":"view.set","response":{"ok":true,"result":{"index":1,"single":true,"shading":"solid-isoparms","mode":"object","camera":[-2.49159265,0.42,1,0,0,50.0000007,0,50.0000007,50.0000007,1000000,50.0000007,296.230663,50.0000007,50.0000007,138.416159,50.0000007,0,138.416159,50.0000007,0,138.416159,1,1,2,3,3,3]}}},
  {"call":3,"tool":"view.project","response":{"ok":true,"result":{"point":[150,0,50],"screen":[1030.6573486328125,430],"visible":true,"viewport":[1440,860]}}},
  {"call":5,"tool":"mesh.edit","response":{"ok":true,"result":{"message":"Executed mesh.edit (linecut)","entity":16777217,"guid":"8a82997900edb3f1b8010a75f85bf7c2"}}},
  {"call":9,"tool":"edit.history","response":{"ok":true,"result":{"undoDepth":1,"redoDepth":0,"historyBytes":631,"lastUndo":"Mesh Edit (linecut)","lastRedo":""}}}
]
```

### 3. Polygon modeling: bridge: joins two boundary edges with one quad and history

**Expected contract:** Bridge is a required polygon operation: two disjoint oriented boundary edges produce two joining triangles with one Undo/Redo.

**Tools:** `mesh.edit`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:2903`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='bridge: joins two boundary edges with one quad and history'
```

**Observed assertion/response:**

```text
Unsupported mesh.edit op: bridge
```

```json
{
  "ok": false,
  "message": "Unsupported mesh.edit op: bridge"
}
```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Oracle mesh","vertices":[0,0,0,40,0,0,40,0,40,60,0,0,100,0,40,60,0,40],"indices":[0,1,2,3,4,5],"creaseAngle":180}},
  {"tool":"edit.history","args":{"action":"clear"}},
  {"tool":"mesh.inspect","args":{"id":"e3544e722b8e9cb3c8a7751880b2d67e","topology":true}},
  {"tool":"mesh.edit","args":{"id":"e3544e722b8e9cb3c8a7751880b2d67e","op":"bridge","mode":"edge","edges":["1:2","3:5"]}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `e3544e722b8e9cb3c8a7751880b2d67e` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":4,"tool":"mesh.edit","response":{"ok":false,"message":"Unsupported mesh.edit op: bridge"}}
]
```

### 4. Polygon modeling: delete vertex: removes incident components and restores geometry

**Expected contract:** Vertex/edge/face Delete dispatches the requested component mode, removes incident faces, compacts orphan vertices, and records one reversible edit.

**Tools:** `mesh.edit`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:2903`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='delete vertex: removes incident components and restores geometry'
```

**Observed assertion/response:**

```text
vertex Delete must remove the addressed incident triangles

4 !== 1

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Oracle mesh","vertices":[0,0,0,100,0,0,0,100,0,0,0,100],"indices":[0,2,1,0,1,3,0,3,2,1,2,3],"creaseAngle":180}},
  {"tool":"edit.history","args":{"action":"clear"}},
  {"tool":"mesh.edit","args":{"id":"be1361878bcf26275fce6d0467a5cb11","op":"delete","mode":"vertex","vertices":[0],"useSelection":false}},
  {"tool":"edit.history","args":{"action":"undo"}},
  {"tool":"edit.history","args":{"action":"redo"}},
  {"tool":"mesh.inspect","args":{"id":"be1361878bcf26275fce6d0467a5cb11","topology":true}},
  {"tool":"edit.history","args":{"action":"status"}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `be1361878bcf26275fce6d0467a5cb11` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":3,"tool":"mesh.edit","response":{"ok":true,"result":{"message":"Executed mesh.edit (delete)","entity":16777217,"guid":"be1361878bcf26275fce6d0467a5cb11"}}},
  {"call":7,"tool":"edit.history","response":{"ok":true,"result":{"undoDepth":1,"redoDepth":0,"historyBytes":594,"lastUndo":"Mesh Edit (delete)","lastRedo":""}}}
]
```

### 5. Polygon modeling: delete edge: removes incident components and restores geometry

**Expected contract:** Vertex/edge/face Delete dispatches the requested component mode, removes incident faces, compacts orphan vertices, and records one reversible edit.

**Tools:** `mesh.edit`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:2903`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='delete edge: removes incident components and restores geometry'
```

**Observed assertion/response:**

```text
edge Delete must remove the addressed incident triangles

4 !== 2

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Oracle mesh","vertices":[0,0,0,100,0,0,0,100,0,0,0,100],"indices":[0,2,1,0,1,3,0,3,2,1,2,3],"creaseAngle":180}},
  {"tool":"edit.history","args":{"action":"clear"}},
  {"tool":"mesh.edit","args":{"id":"88a567c2e9faacdaea9cefc33bfffc93","op":"delete","mode":"edge","edges":["0:1"],"useSelection":false}},
  {"tool":"edit.history","args":{"action":"undo"}},
  {"tool":"edit.history","args":{"action":"redo"}},
  {"tool":"mesh.inspect","args":{"id":"88a567c2e9faacdaea9cefc33bfffc93","topology":true}},
  {"tool":"edit.history","args":{"action":"status"}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `88a567c2e9faacdaea9cefc33bfffc93` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":3,"tool":"mesh.edit","response":{"ok":true,"result":{"message":"Executed mesh.edit (delete)","entity":16777217,"guid":"88a567c2e9faacdaea9cefc33bfffc93"}}},
  {"call":7,"tool":"edit.history","response":{"ok":true,"result":{"undoDepth":1,"redoDepth":0,"historyBytes":594,"lastUndo":"Mesh Edit (delete)","lastRedo":""}}}
]
```

### 6. Polygon modeling: delete: uses the active polygon selection

**Expected contract:** mesh.edit useSelection:true must apply the selected polygon components rather than silently do nothing.

**Tools:** `mesh.edit`, `scene.select`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:2903`, `native/src/editor/frame_ai_tools.cpp:1452`, `native/src/editor/command_bus.cpp:186`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='delete: uses the active polygon selection'
```

**Observed assertion/response:**

```text
The two selected faces must be deleted

4 !== 2

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Oracle mesh","vertices":[0,0,0,100,0,0,0,100,0,0,0,100],"indices":[0,2,1,0,1,3,0,3,2,1,2,3],"creaseAngle":180}},
  {"tool":"scene.select","args":{"ids":["52fc5738980545fb9b80bb0355478add"],"mode":"polygon","components":[0,1]}},
  {"tool":"edit.history","args":{"action":"clear"}},
  {"tool":"mesh.edit","args":{"id":"52fc5738980545fb9b80bb0355478add","op":"delete","mode":"polygon","useSelection":true}},
  {"tool":"edit.history","args":{"action":"undo"}},
  {"tool":"edit.history","args":{"action":"redo"}},
  {"tool":"mesh.inspect","args":{"id":"52fc5738980545fb9b80bb0355478add","topology":true}},
  {"tool":"edit.history","args":{"action":"status"}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `52fc5738980545fb9b80bb0355478add` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":2,"tool":"scene.select","response":{"ok":true,"result":{"mode":"polygon","count":1,"ids":["52fc5738980545fb9b80bb0355478add"],"components":[0,1]}}},
  {"call":4,"tool":"mesh.edit","response":{"ok":true,"result":{"message":"Executed mesh.edit (delete)","entity":16777217,"guid":"52fc5738980545fb9b80bb0355478add"}}},
  {"call":8,"tool":"edit.history","response":{"ok":true,"result":{"undoDepth":1,"redoDepth":0,"historyBytes":594,"lastUndo":"Mesh Edit (delete)","lastRedo":""}}}
]
```

### 7. Polygon modeling: retopologize: finite planar topology, boundary, quad pairs and history

**Expected contract:** Retopology reduces the planar grid while keeping its outer boundary locked, preserving finite manifold coordinates and area, and supporting exact Undo/Redo. Quad count is measured as disjoint coplanar triangle pairs, not an invented native quad field.

**Tools:** `mesh.retopologize`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:3077`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='retopologize: finite planar topology, boundary, quad pairs and history'
```

**Observed assertion/response:**

```text
Outer boundary segments stay locked

12 !== 16

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Oracle mesh","vertices":[0,0,0,25,0,0,50,0,0,75,0,0,100,0,0,0,0,25,25,0,25,50,0,25,75,0,25,100,0,25,0,0,50,25,0,50,50,0,50,75,0,50,100,0,50,0,0,75,25,0,75,50,0,75,75,0,75,100,0,75,0,0,100,25,0,100,50,0,100,75,0,100,100,0,100],"indices":[0,6,1,0,5,6,1,7,2,1,6,7,2,8,3,2,7,8,3,9,4,3,8,9,5,11,6,5,10,11,6,12,7,6,11,12,7,13,8,7,12,13,8,14,9,8,13,14,10,16,11,10,15,16,11,17,12,11,16,17,12,18,13,12,17,18,13,19,14,13,18,19,15,21,16,15,20,21,16,22,17,16,21,22,17,23,18,17,22,23,18,24,19,18,23,24],"creaseAngle":180}},
  {"tool":"edit.history","args":{"action":"clear"}},
  {"tool":"mesh.retopologize","args":{"id":"cdaa1008c31b5ee5824ccf4a3391749a","angle":45,"deviation":0.1,"smooth":0,"creaseAngle":44}},
  {"tool":"edit.history","args":{"action":"undo"}},
  {"tool":"edit.history","args":{"action":"redo"}},
  {"tool":"mesh.inspect","args":{"id":"cdaa1008c31b5ee5824ccf4a3391749a","topology":true}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `cdaa1008c31b5ee5824ccf4a3391749a` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":3,"tool":"mesh.retopologize","response":{"ok":true,"result":{"triangles":20}}},
  {"call":6,"tool":"mesh.inspect","response":{"ok":true,"result":{"id":"cdaa1008c31b5ee5824ccf4a3391749a","name":"Oracle mesh_Retopo","vertexCount":17,"triangleCount":20,"triangles":20,"logicalVertices":17,"edges":36,"creaseAngleDeg":44,"hasAuthoredUv":false,"boundaryEdges":12,"nonManifoldEdges":0,"closed":false,"vertices":[{"id":0,"position":[0,0,0]},{"id":1,"position":[75,0,25]},{"id":2,"position":[75,0,0]},{"id":3,"position":[100,0,0]},{"id":4,"position":[0,0,37.5]},{"id":5,"position":[50,0,50]},{"id":6,"position":[75,0,50]},{"id":7,"position":[100,0,50]},{"id":8,"position":[50,0,75]},{"id":9,"position":[75,0,75]},{"id":10,"position":[100,0,75]},{"id":11,"position":[0,0,75]},{"id":12,"position":[25,0,100]},{"id":13,"position":[0,0,100]},{"id":14,"position":[50,0,100]},{"id":15,"position":[75,0,100]},{"id":16,"position":[100,0,100]}],"faces":[{"id":0,"vertices":[0,1,2]},{"id":1,"vertices":[2,1,3]},{"id":2,"vertices":[0,4,5]},{"id":3,"vertices":[0,6,1]},{"id":4,"vertices":[0,5,6]},{"id":5,"vertices":[1,7,3]},{"id":6,"vertices":[1,6,7]},{"id":7,"vertices":[4,8,5]},{"id":8,"vertices":[5,9,6]},{"id":9,"vertices":[5,8,9]},{"id":10,"vertices":[6,10,7]},{"id":11,"vertices":[6,9,10]},{"id":12,"vertices":[11,12,4]},{"id":13,"vertices":[11,13,12]},{"id":14,"vertices":[4,14,8]},{"id":15,"vertices":[4,12,14]},{"id":16,"vertices":[8,15,9]},{"id":17,"vertices":[8,14,15]},{"id":18,"vertices":[9,16,10]},{"id":19,"vertices":[9,15,16]}],"topology":{"uniqueVertices":17,"edges":36,"boundary":[[0,2],[2,3],[0,4],[3,7],[7,10],[4,11],[11,13],[12,13],[12,14],[14,15],[10,16],[15,16]],"nonmanifold":[],"degenerate":[],"orientationWarnings":0,"signedVolume":0,"angle":44,"creaseMethod":"dihedral"}}}}
]
```

### 8. Polygon modeling: toSplinePatch: conversion preserves a nested source world frame

**Expected contract:** AGENTS.md Make Editable/Connect contracts retain affine placement. Converting a mesh below a translated parent must preserve the world frame.

**Tools:** `mesh.toSplinePatch`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:3155`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='toSplinePatch: conversion preserves a nested source world frame'
```

**Observed assertion/response:**

```text
Conversion retains world affine placement[0]: expected 200 +/- 0.0001, actual 0
```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"scene.create","args":{"type":"group","name":"Translated parent"}},
  {"tool":"mesh.create","args":{"name":"Oracle mesh","vertices":[0,0,0,100,0,0,100,100,0,0,100,0,0,0,100,100,0,100,100,100,100,0,100,100],"indices":[0,2,1,0,3,2,4,5,6,4,6,7,0,1,5,0,5,4,3,7,6,3,6,2,0,4,7,0,7,3,1,2,6,1,6,5],"creaseAngle":180}},
  {"tool":"scene.update","args":{"id":"06e3dbc796ff66fb9df07f19b19c54f5","parent":"37bbc5729522f52611e73e70ab5318a5","params":{"creaseAngle":44}}},
  {"tool":"transform.apply","args":{"ids":["37bbc5729522f52611e73e70ab5318a5"],"position":[200,30,-40],"coordinates":"world"}},
  {"tool":"view.project","args":{"id":"06e3dbc796ff66fb9df07f19b19c54f5","point":[0,0,100]}},
  {"tool":"mesh.toSplinePatch","args":{"id":"06e3dbc796ff66fb9df07f19b19c54f5"}},
  {"tool":"view.project","args":{"id":"4aee8f3f45f261e3d0b324a79217106f","point":[0,0,100]}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `37bbc5729522f52611e73e70ab5318a5` | 1 | `response.result.hash` |
| `06e3dbc796ff66fb9df07f19b19c54f5` | 2 | `response.result.hash` |
| `4aee8f3f45f261e3d0b324a79217106f` | 6 | `response.result.guid` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":6,"tool":"mesh.toSplinePatch","response":{"ok":true,"result":{"message":"Converted mesh to SplinePatch","entity":16777219,"guid":"4aee8f3f45f261e3d0b324a79217106f"}}},
  {"call":7,"tool":"view.project","response":{"ok":true,"result":{"point":[0,0,100],"screen":[720.6618041992188,430.35498046875],"visible":true,"viewport":[1440,860]}}}
]
```

### 9. Polygon modeling: validation: negative barycentric coordinate

**Expected contract:** Invalid geometry arguments return ok:false with an explanatory error and preserve exact scene, geometry and Undo/Redo state.

**Tools:** `mesh.edit`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:2903`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='validation: negative barycentric coordinate'
```

**Observed assertion/response:**

```text
mesh.edit must reject invalid arguments

true !== false

mesh.edit: invalid arguments mutated scene/history/settings
+ actual - expected
... Skipped lines

  {
    hash: {
+     length: 835,
+     sha256: '2de18455f505619f105049e1ce92e6e6183c3c4d26343989aee4e02b82aad746'
-     length: 800,
-     sha256: '7f815776fbb80eada2fae1a7c09163ba967acdef281377f9b3f993bfaf471e58'
    },
    history: {
+     historyBytes: 2566,
-     historyBytes: 1934,
      lastRedo: '',
+     lastUndo: 'Mesh Edit (addpoint)',
-     lastUndo: 'Create Mesh',
      redoDepth: 0,
+     undoDepth: 2
-     undoDepth: 1
    },
    scene: {
      count: 1,
      entities: [
        {
...
          name: 'Oracle mesh',
+         triangles: 6,
+         vertices: 5
-         triangles: 4,
-         vertices: 4
        }
      ],
      isolated: false,
      lights: [],
      materialCount: 0,
...
            storage: 'buffer',
+           triangles: 6,
+           vertices: 5
-           triangles: 4,
-           vertices: 4
          },
          name: 'Oracle mesh',
          parent: null,
          pos: [
            0,
...
          tags: [],
+         triangles: 6,
-         triangles: 4,
          type: 'M',
+         vertices: 5,
-         vertices: 4,
          visible: true
        }
      ],
      selected: 1,
      selection: {
...
        meshes: 1,
+       triangles: 6,
+       vertices: 5
-       triangles: 4,
-       vertices: 4
      },
      view: {
        index: 0,
        mode: 'object',
        shading: 'solid-isoparms',


2 !== 0

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Oracle mesh","vertices":[0,0,0,100,0,0,0,100,0,0,0,100],"indices":[0,2,1,0,1,3,0,3,2,1,2,3],"creaseAngle":180}},
  {"tool":"mesh.edit","args":{"id":"47becfdd4d5c55a5f14a85698970166e","op":"addPoint","face":0,"barycentric":[-0.1,0.5,0.6]}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `47becfdd4d5c55a5f14a85698970166e` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":2,"tool":"mesh.edit","response":{"ok":true,"result":{"message":"Executed mesh.edit (addpoint)","entity":16777217,"guid":"47becfdd4d5c55a5f14a85698970166e"}}}
]
```

### 10. Polygon modeling: validation: non-normalized barycentrics

**Expected contract:** Invalid geometry arguments return ok:false with an explanatory error and preserve exact scene, geometry and Undo/Redo state.

**Tools:** `mesh.edit`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:2903`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='validation: non-normalized barycentrics'
```

**Observed assertion/response:**

```text
mesh.edit must reject invalid arguments

true !== false

mesh.edit: invalid arguments mutated scene/history/settings
+ actual - expected
... Skipped lines

  {
    hash: {
+     length: 822,
+     sha256: '8a4ce7a9bf88d820f4fa3f5433a5dc7a95d929b25f59b3aa74899575f222cd2b'
-     length: 802,
-     sha256: '93e9fff3de3fba097e96a860f503a5a98b87d52b6b97392483443f4728ed1b33'
    },
    history: {
+     historyBytes: 2566,
-     historyBytes: 1934,
      lastRedo: '',
+     lastUndo: 'Mesh Edit (addpoint)',
-     lastUndo: 'Create Mesh',
      redoDepth: 0,
+     undoDepth: 2
-     undoDepth: 1
    },
    scene: {
      count: 1,
      entities: [
        {
...
          name: 'Oracle mesh',
+         triangles: 6,
+         vertices: 5
-         triangles: 4,
-         vertices: 4
        }
      ],
      isolated: false,
      lights: [],
      materialCount: 0,
...
            storage: 'buffer',
+           triangles: 6,
+           vertices: 5
-           triangles: 4,
-           vertices: 4
          },
          name: 'Oracle mesh',
          parent: null,
          pos: [
            0,
...
          tags: [],
+         triangles: 6,
-         triangles: 4,
          type: 'M',
+         vertices: 5,
-         vertices: 4,
          visible: true
        }
      ],
      selected: 1,
      selection: {
...
        meshes: 1,
+       triangles: 6,
+       vertices: 5
-       triangles: 4,
-       vertices: 4
      },
      view: {
        index: 0,
        mode: 'object',
        shading: 'solid-isoparms',


2 !== 0

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Oracle mesh","vertices":[0,0,0,100,0,0,0,100,0,0,0,100],"indices":[0,2,1,0,1,3,0,3,2,1,2,3],"creaseAngle":180}},
  {"tool":"mesh.edit","args":{"id":"aa45e8dfd0738be6e1c516ef07791de7","op":"addPoint","face":0,"barycentric":[1,1,1]}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `aa45e8dfd0738be6e1c516ef07791de7` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":2,"tool":"mesh.edit","response":{"ok":true,"result":{"message":"Executed mesh.edit (addpoint)","entity":16777217,"guid":"aa45e8dfd0738be6e1c516ef07791de7"}}}
]
```

### 11. Polygon modeling: validation: out-of-range delete face

**Expected contract:** Invalid geometry arguments return ok:false with an explanatory error and preserve exact scene, geometry and Undo/Redo state.

**Tools:** `mesh.edit`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:2903`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='validation: out-of-range delete face'
```

**Observed assertion/response:**

```text
mesh.edit must reject invalid arguments

true !== false

mesh.edit: invalid arguments mutated scene/history/settings
+ actual - expected

  {
    hash: {
      length: 799,
      sha256: 'd2a39aabd6078ced8bfc128ec71cee8f217effb5e92e769703027261ab49031e'
    },
    history: {
+     historyBytes: 2528,
-     historyBytes: 1934,
      lastRedo: '',
+     lastUndo: 'Mesh Edit (delete)',
-     lastUndo: 'Create Mesh',
      redoDepth: 0,
+     undoDepth: 2
-     undoDepth: 1
    },
    scene: {
      count: 1,
      entities: [
        {


2 !== 0

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Oracle mesh","vertices":[0,0,0,100,0,0,0,100,0,0,0,100],"indices":[0,2,1,0,1,3,0,3,2,1,2,3],"creaseAngle":180}},
  {"tool":"mesh.edit","args":{"id":"6f43130b80ce722ebbf70770683c193f","op":"delete","mode":"polygon","faces":[99]}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `6f43130b80ce722ebbf70770683c193f` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":2,"tool":"mesh.edit","response":{"ok":true,"result":{"message":"Executed mesh.edit (delete)","entity":16777217,"guid":"6f43130b80ce722ebbf70770683c193f"}}}
]
```

### 12. Polygon modeling: validation: fractional delete face

**Expected contract:** Invalid geometry arguments return ok:false with an explanatory error and preserve exact scene, geometry and Undo/Redo state.

**Tools:** `mesh.edit`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:2903`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='validation: fractional delete face'
```

**Observed assertion/response:**

```text
mesh.edit must reject invalid arguments

true !== false

mesh.edit: invalid arguments mutated scene/history/settings
+ actual - expected
... Skipped lines

  {
    hash: {
+     length: 798,
+     sha256: 'abd32fda61b6a0c7c0a1bc8cfc18908423caa5b9327915ed71941bfc2517ce4c'
-     length: 802,
-     sha256: 'be048c8fd1556546c9f062df1095580c2f355e897c0cc889b7de4e4f728a3a94'
    },
    history: {
+     historyBytes: 2516,
-     historyBytes: 1934,
      lastRedo: '',
+     lastUndo: 'Mesh Edit (delete)',
-     lastUndo: 'Create Mesh',
      redoDepth: 0,
+     undoDepth: 2
-     undoDepth: 1
    },
    scene: {
      count: 1,
      entities: [
        {
...
          name: 'Oracle mesh',
+         triangles: 3,
-         triangles: 4,
          vertices: 4
        }
      ],
      isolated: false,
      lights: [],
...
            storage: 'buffer',
+           triangles: 3,
-           triangles: 4,
            vertices: 4
          },
          name: 'Oracle mesh',
          parent: null,
          pos: [
...
          tags: [],
+         triangles: 3,
-         triangles: 4,
          type: 'M',
          vertices: 4,
          visible: true
        }
      ],
...
        meshes: 1,
+       triangles: 3,
-       triangles: 4,
        vertices: 4
      },
      view: {
        index: 0,
        mode: 'object',


2 !== 0

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Oracle mesh","vertices":[0,0,0,100,0,0,0,100,0,0,0,100],"indices":[0,2,1,0,1,3,0,3,2,1,2,3],"creaseAngle":180}},
  {"tool":"mesh.edit","args":{"id":"f504ad89a26bbc2560e875c799000599","op":"delete","mode":"polygon","faces":[0.5]}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `f504ad89a26bbc2560e875c799000599` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":2,"tool":"mesh.edit","response":{"ok":true,"result":{"message":"Executed mesh.edit (delete)","entity":16777217,"guid":"f504ad89a26bbc2560e875c799000599"}}}
]
```

### 13. Selection: loop: selects the returned continuous edge chain on its owner

**Expected contract:** selection.loop is a selection command: the computed chain must be published to component selection, not only reported as a count.

**Tools:** `selection.loop`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:2366`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='loop: selects the returned continuous edge chain on its owner'
```

**Observed assertion/response:**

```text
Loop must select its editable owner
+ actual - expected

+ []
- [
-   '9e04f19f96b7aed2ebc65375337894cf'
- ]

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Oracle mesh","vertices":[0,0,0,25,0,0,50,0,0,75,0,0,100,0,0,0,0,25,25,0,25,50,0,25,75,0,25,100,0,25,0,0,50,25,0,50,50,0,50,75,0,50,100,0,50,0,0,75,25,0,75,50,0,75,75,0,75,100,0,75,0,0,100,25,0,100,50,0,100,75,0,100,100,0,100],"indices":[0,6,1,0,5,6,1,7,2,1,6,7,2,8,3,2,7,8,3,9,4,3,8,9,5,11,6,5,10,11,6,12,7,6,11,12,7,13,8,7,12,13,8,14,9,8,13,14,10,16,11,10,15,16,11,17,12,11,16,17,12,18,13,12,17,18,13,19,14,13,18,19,15,21,16,15,20,21,16,22,17,16,21,22,17,23,18,17,22,23,18,24,19,18,23,24],"creaseAngle":180}},
  {"tool":"scene.select","args":{"ids":[],"mode":"edge"}},
  {"tool":"selection.loop","args":{"id":"9e04f19f96b7aed2ebc65375337894cf","edge":"0:1"}},
  {"tool":"scene.inspect","args":{}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `9e04f19f96b7aed2ebc65375337894cf` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":3,"tool":"selection.loop","response":{"ok":true,"result":{"loopEdges":4}}},
  {"call":4,"tool":"scene.inspect","response":{"ok":true,"result":{"count":1,"selected":0,"materialCount":0,"isolated":false,"shadingMode":2,"view":{"index":0,"single":true,"shading":"solid-isoparms","shadings":["solid-isoparms","isoparms","isoparms","isoparms"],"mode":"edge"},"materials":[],"lights":[],"selection":{"scope":"components","mode":"edge","objects":[],"components":[]},"objects":[{"id":16777217,"hash":"9e04f19f96b7aed2ebc65375337894cf","guid":"9e04f19f96b7aed2ebc65375337894cf","name":"Oracle mesh","kind":"M","type":"M","parent":null,"visible":true,"enabled":true,"selected":false,"pos":[0,0,0],"tags":[],"vertices":25,"triangles":32,"mesh":{"vertices":25,"triangles":32,"storage":"buffer","generated":false}}],"entities":[{"id":16777217,"guid":"9e04f19f96b7aed2ebc65375337894cf","name":"Oracle mesh","kind":"M","vertices":25,"triangles":32}],"stats":{"meshes":1,"vertices":25,"triangles":32}}}}
]
```

### 14. Selection: loop: rejects a nonexistent edge without mutation

**Expected contract:** Loop selection must reject an edge whose endpoint does not exist in the mesh and preserve selection/history.

**Tools:** `selection.loop`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:2366`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='loop: rejects a nonexistent edge without mutation'
```

**Observed assertion/response:**

```text
selection.loop must reject invalid arguments

true !== false


1 !== 0

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Oracle mesh","vertices":[0,0,0,100,0,0,0,100,0,0,0,100],"indices":[0,2,1,0,1,3,0,3,2,1,2,3],"creaseAngle":180}},
  {"tool":"selection.loop","args":{"id":"458e5b395a6a5956cbe5943bfe198f6e","edge":"0:999"}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `458e5b395a6a5956cbe5943bfe198f6e` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":2,"tool":"selection.loop","response":{"ok":true,"result":{"loopEdges":1}}}
]
```

### 15. Selection: soft: invalid radius must not change enabled state

**Expected contract:** CommandBus validation-before-mutation: an invalid radius cannot change the Soft Selection enabled flag.

**Tools:** `selection.soft`, `diagnostics.softSelection`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:2404`, `native/src/editor/frame_ai_tools.cpp:5025`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='soft: invalid radius must not change enabled state'
```

**Observed assertion/response:**

```text
selection.soft: invalid arguments mutated scene/history/settings
+ actual - expected
... Skipped lines

  {
    hash: {
      length: 802,
      sha256: '06baab29bf1edfa7dd3260b80695125898d7c459e2e183b7f2f7096d9c5f9ade'
    },
...
    softSelection: {
+     enabled: true,
-     enabled: false,
      falloff: 'smooth',
      id: 16777217,
      radius: 50
    }
  }

selection.soft: invalid arguments mutated inspected state
+ actual - expected

  {
+   enabled: true,
-   enabled: false,
    falloff: 'smooth',
    id: 16777217,
    radius: 50
  }


2 !== 0

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Oracle mesh","vertices":[0,0,0,100,0,0,0,100,0,0,0,100],"indices":[0,2,1,0,1,3,0,3,2,1,2,3],"creaseAngle":180}},
  {"tool":"selection.soft","args":{"enabled":false,"radius":50}},
  {"tool":"selection.soft","args":{"enabled":true,"radius":-1}},
  {"tool":"diagnostics.softSelection","args":{"id":"11cf8909e895f39ab5c12eab87a14830","vertices":[0,1]}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `11cf8909e895f39ab5c12eab87a14830` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":2,"tool":"selection.soft","response":{"ok":true,"result":{"enabled":false,"radius":50}}},
  {"call":3,"tool":"selection.soft","response":{"ok":false,"message":"radius must be non-negative"}},
  {"call":4,"tool":"diagnostics.softSelection","response":{"ok":true,"result":{"id":16777217,"enabled":true,"radius":50,"falloff":"smooth"}}}
]
```

### 16. Selection: topology Undo restores component IDs after selection changed

**Expected contract:** AGENTS.md requires topology Undo to restore component IDs and owner selection before returning; Redo must restore the post-delete component state.

**Tools:** `mesh.edit`, `scene.select`, `edit.history`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:2903`, `native/src/editor/frame_ai_tools.cpp:1452`, `native/src/editor/command_bus.cpp:186`, `native/src/editor/frame_ai_tools.cpp:2303`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='topology Undo restores component IDs after selection changed'
```

**Observed assertion/response:**

```text
Topology Undo must restore the pre-edit selected face
+ actual - expected

+ []
- [
-   '3'
- ]

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Oracle mesh","vertices":[0,0,0,100,0,0,0,100,0,0,0,100],"indices":[0,2,1,0,1,3,0,3,2,1,2,3],"creaseAngle":180}},
  {"tool":"scene.select","args":{"ids":["79f56f5c1cada34701337f8852605a38"],"mode":"polygon","components":[3]}},
  {"tool":"edit.history","args":{"action":"clear"}},
  {"tool":"mesh.edit","args":{"id":"79f56f5c1cada34701337f8852605a38","op":"delete","mode":"polygon","faces":[3]}},
  {"tool":"scene.select","args":{"ids":["79f56f5c1cada34701337f8852605a38"],"mode":"polygon","components":[]}},
  {"tool":"edit.history","args":{"action":"undo"}},
  {"tool":"edit.history","args":{"action":"redo"}},
  {"tool":"mesh.inspect","args":{"id":"79f56f5c1cada34701337f8852605a38","topology":true}},
  {"tool":"scene.inspect","args":{}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `79f56f5c1cada34701337f8852605a38` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":2,"tool":"scene.select","response":{"ok":true,"result":{"mode":"polygon","count":1,"ids":["79f56f5c1cada34701337f8852605a38"],"components":[3]}}},
  {"call":3,"tool":"edit.history","response":{"ok":true,"result":{"message":"Cleared history"}}},
  {"call":4,"tool":"mesh.edit","response":{"ok":true,"result":{"message":"Executed mesh.edit (delete)","entity":16777217,"guid":"79f56f5c1cada34701337f8852605a38"}}},
  {"call":5,"tool":"scene.select","response":{"ok":true,"result":{"mode":"polygon","count":1,"ids":["79f56f5c1cada34701337f8852605a38"],"components":[]}}},
  {"call":6,"tool":"edit.history","response":{"ok":true,"result":{"message":"Undid 1 step"}}},
  {"call":7,"tool":"edit.history","response":{"ok":true,"result":{"message":"Redid 1 step"}}},
  {"call":9,"tool":"scene.inspect","response":{"ok":true,"result":{"count":1,"selected":1,"materialCount":0,"isolated":false,"shadingMode":2,"view":{"index":0,"single":true,"shading":"solid-isoparms","shadings":["solid-isoparms","isoparms","isoparms","isoparms"],"mode":"polygon"},"materials":[],"lights":[],"selection":{"scope":"components","mode":"polygon","objects":["79f56f5c1cada34701337f8852605a38"],"components":[]},"objects":[{"id":16777217,"hash":"79f56f5c1cada34701337f8852605a38","guid":"79f56f5c1cada34701337f8852605a38","name":"Oracle mesh","kind":"M","type":"M","parent":null,"visible":true,"enabled":true,"selected":true,"pos":[0,0,0],"tags":[],"vertices":4,"triangles":3,"mesh":{"vertices":4,"triangles":3,"storage":"buffer","generated":false}}],"entities":[{"id":16777217,"guid":"79f56f5c1cada34701337f8852605a38","name":"Oracle mesh","kind":"M","vertices":4,"triangles":3}],"stats":{"meshes":1,"vertices":4,"triangles":3}}}}
]
```

### 17. Hierarchy and clipboard: connect: ordinary source meshes are consumed

**Expected contract:** AGENTS.md Connect consumes ordinary inputs into one result; preserving consumed sources is reserved for external dependants that need them.

**Tools:** `scene.connect`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:1744`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='connect: ordinary source meshes are consumed'
```

**Observed assertion/response:**

```text
Connect replaces its two ordinary independent source meshes

3 !== 1

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"First","vertices":[0,0,0,100,0,0,0,100,0,0,0,100],"indices":[0,2,1,0,1,3,0,3,2,1,2,3],"creaseAngle":180}},
  {"tool":"mesh.create","args":{"name":"Second","vertices":[0,0,0,100,0,0,0,100,0,0,0,100],"indices":[0,2,1,0,1,3,0,3,2,1,2,3],"creaseAngle":180}},
  {"tool":"scene.connect","args":{"ids":["0219ffc024ffa1867b3a4c7517a3988d","7b29d6bd688e717113732d3db780c263"]}},
  {"tool":"scene.inspect","args":{}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `0219ffc024ffa1867b3a4c7517a3988d` | 1 | `response.result.hash` |
| `7b29d6bd688e717113732d3db780c263` | 2 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":3,"tool":"scene.connect","response":{"ok":true,"result":{"message":"Connected 2 meshes","entity":16777219,"guid":"2af261bc0d043bef4921f30a2d19d549"}}},
  {"call":4,"tool":"scene.inspect","response":{"ok":true,"result":{"count":3,"selected":1,"materialCount":0,"isolated":false,"shadingMode":2,"view":{"index":0,"single":true,"shading":"solid-isoparms","shadings":["solid-isoparms","isoparms","isoparms","isoparms"],"mode":"object"},"materials":[],"lights":[],"selection":{"scope":"objects","mode":"object","objects":["2af261bc0d043bef4921f30a2d19d549"],"components":[]},"objects":[{"id":16777217,"hash":"0219ffc024ffa1867b3a4c7517a3988d","guid":"0219ffc024ffa1867b3a4c7517a3988d","name":"First","kind":"M","type":"M","parent":null,"visible":true,"enabled":true,"selected":false,"pos":[0,0,0],"tags":[],"vertices":4,"triangles":4,"mesh":{"vertices":4,"triangles":4,"storage":"buffer","generated":false}},{"id":16777218,"hash":"7b29d6bd688e717113732d3db780c263","guid":"7b29d6bd688e717113732d3db780c263","name":"Second","kind":"M","type":"M","parent":null,"visible":true,"enabled":true,"selected":false,"pos":[0,0,0],"tags":[],"vertices":4,"triangles":4,"mesh":{"vertices":4,"triangles":4,"storage":"buffer","generated":false}},{"id":16777219,"hash":"2af261bc0d043bef4921f30a2d19d549","guid":"2af261bc0d043bef4921f30a2d19d549","name":"First_Connected","kind":"M","type":"M","parent":null,"visible":true,"enabled":true,"selected":true,"pos":[0,0,0],"tags":[],"vertices":24,"triangles":8,"mesh":{"vertices":24,"triangles":8,"storage":"buffer","generated":false}}],"entities":[{"id":16777217,"guid":"0219ffc024ffa1867b3a4c7517a3988d","name":"First","kind":"M","vertices":4,"triangles":4},{"id":16777218,"guid":"7b29d6bd688e717113732d3db780c263","name":"Second","kind":"M","vertices":4,"triangles":4},{"id":16777219,"guid":"2af261bc0d043bef4921f30a2d19d549","name":"First_Connected","kind":"M","vertices":24,"triangles":8}],"stats":{"meshes":3,"vertices":32,"triangles":16}}}}
]
```

### 18. Hierarchy and clipboard: copy/paste: captures geometry at Copy time

**Expected contract:** Copy is a snapshot of the selected hierarchy and geometry; later source edits must not change what Paste produces.

**Tools:** `edit.copy`, `edit.paste`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:2298`, `native/src/editor/frame_ai_tools.cpp:2300`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='copy/paste: captures geometry at Copy time'
```

**Observed assertion/response:**

```text
Clipboard preserves Copy-time geometry rather than future source edits: expected 166666.66666666666 +/- 0.1, actual 1333333.3333333333
```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Oracle mesh","vertices":[0,0,0,100,0,0,0,100,0,0,0,100],"indices":[0,2,1,0,1,3,0,3,2,1,2,3],"creaseAngle":180}},
  {"tool":"scene.select","args":{"ids":["4175055411dce77ae5330e06864ff2a5"]}},
  {"tool":"edit.copy","args":{}},
  {"tool":"mesh.replace","args":{"id":"4175055411dce77ae5330e06864ff2a5","vertices":[0,0,0,200,0,0,0,200,0,0,0,200],"indices":[0,2,1,0,1,3,0,3,2,1,2,3]}},
  {"tool":"edit.paste","args":{}},
  {"tool":"mesh.inspect","args":{"id":"2e8542c8c8504ad9c59066b867e3135f","topology":true}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `4175055411dce77ae5330e06864ff2a5` | 1 | `response.result.hash` |
| `2e8542c8c8504ad9c59066b867e3135f` | 5 | `response.result.guid` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":3,"tool":"edit.copy","response":{"ok":true,"result":{"message":"Copied 1 node(s)"}}},
  {"call":5,"tool":"edit.paste","response":{"ok":true,"result":{"message":"Pasted 1 root(s)","entity":16777218,"guid":"2e8542c8c8504ad9c59066b867e3135f"}}},
  {"call":6,"tool":"mesh.inspect","response":{"ok":true,"result":{"id":"2e8542c8c8504ad9c59066b867e3135f","name":"Oracle mesh","vertexCount":4,"triangleCount":4,"triangles":4,"logicalVertices":4,"edges":6,"creaseAngleDeg":180,"hasAuthoredUv":false,"boundaryEdges":0,"nonManifoldEdges":0,"closed":true,"vertices":[{"id":0,"position":[0,0,0]},{"id":1,"position":[0,200,0]},{"id":2,"position":[200,0,0]},{"id":3,"position":[0,0,200]}],"faces":[{"id":0,"vertices":[0,1,2]},{"id":1,"vertices":[0,2,3]},{"id":2,"vertices":[0,3,1]},{"id":3,"vertices":[2,1,3]}],"topology":{"uniqueVertices":4,"edges":6,"boundary":[],"nonmanifold":[],"degenerate":[],"orientationWarnings":0,"signedVolume":1333333.39,"angle":180,"creaseMethod":"dihedral"}}}}
]
```

### 19. Splines: replace structured cage preserves IDs handles and closed sequence

**Expected contract:** frame_ai_tools.cpp advertises replacement from a structured data object; authored vertices, segments, handles and sequence order must survive, rather than flattening every numeric token.

**Tools:** `spline.replace`, `spline.inspect`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:3507`, `native/src/editor/frame_ai_tools.cpp:3288`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='replace structured cage preserves IDs handles and closed sequence'
```

**Observed assertion/response:**

```text
Structured replacement must preserve supplied graph, handles and sequence closure
+ actual - expected

  {
    segments: {
+     s10: {
+       a: 'v7',
+       b: 'v9',
-     s6: {
-       a: 'v1',
-       b: 'v2',
        ha: [
          0,
-         27.6142374915,
          0,
+         0
        ],
        hb: [
+         0,
+         0,
+         0
-         27.6142374915,
-         -0,
-         -0
        ]
      },
+     s12: {
+       a: 'v9',
+       b: 'v11',
-     s7: {
-       a: 'v2',
-       b: 'v3',
        ha: [
-         -27.6142374915,
          0,
          0,
+         0
        ],
        hb: [
+         0,
+         0,
+         0
-         -0,
-         27.6142374915,
-         -0
        ]
      },
+     s14: {
+       a: 'v11',
+       b: 'v13',
-     s8: {
-       a: 'v3',
-       b: 'v4',
        ha: [
          0,
-         -27.6142374915,
          0,
+         0
        ],
        hb: [
+         0,
+         0,
+         0
-         -27.6142374915,
-         -0,
-         -0
        ]
      },
+     s16: {
+       a: 'v13',
+       b: 'v15',
-     s9: {
-       a: 'v4',
-       b: 'v1',
        ha: [
-         27.6142374915,
          0,
          0,
+         0
        ],
        hb: [
+         0,
+         0,
+         0
-         -0,
-         -27.6142374915,
-         -0
        ]
      },
+     s18: {
+       a: 'v15',
+       b: 'v17',
+       ha: [
+         0,
+         0,
+         0
+       ],
+       hb: [
+         0,
+         0,
+         0
+       ]
+     },
+     s20: {
+       a: 'v17',
+       b: 'v19',
+       ha: [
+         0,
+         0,
+         0
+       ],
+       hb: [
+         0,
+         0,
+         0
+       ]
+     },
+     s22: {
+       a: 'v19',
+       b: 'v21',
+       ha: [
+         0,
+         0,
+         0
+       ],
+       hb: [
+         0,
+         0,
+         0
+       ]
+     },
+     s24: {
+       a: 'v21',
+       b: 'v23',
+       ha: [
+         0,
+         0,
+         0
+       ],
+       hb: [
+         0,
+         0,
+         0
+       ]
+     },
+     s26: {
+       a: 'v23',
+       b: 'v25',
+       ha: [
+         0,
+         0,
+         0
+       ],
+       hb: [
+         0,
+         0,
+         0
+       ]
+     },
+     s28: {
+       a: 'v25',
+       b: 'v27',
+       ha: [
+         0,
+         0,
+         0
+       ],
+       hb: [
+         0,
+         0,
+         0
+       ]
+     },
+     s30: {
+       a: 'v27',
+       b: 'v29',
+       ha: [
+         0,
+         0,
+         0
+       ],
+       hb: [
+         0,
+         0,
+         0
+       ]
+     },
+     s32: {
+       a: 'v29',
+       b: 'v31',
+       ha: [
+         0,
+         0,
+         0
+       ],
+       hb: [
+         0,
+         0,
+         0
+       ]
+     },
+     s34: {
+       a: 'v31',
+       b: 'v33',
+       ha: [
+         0,
+         0,
+         0
+       ],
+       hb: [
+         0,
+         0,
+         0
+       ]
+     },
+     s36: {
+       a: 'v33',
+       b: 'v35',
+       ha: [
+         0,
+         0,
+         0
+       ],
+       hb: [
+         0,
+         0,
+         0
+       ]
+     },
+     s38: {
+       a: 'v35',
+       b: 'v37',
+       ha: [
+         0,
+         0,
+         0
+       ],
+       hb: [
+         0,
+         0,
+         0
+       ]
+     },
+     s3: {
+       a: 'v1',
+       b: 'v2',
+       ha: [
+         0,
+         0,
+         0
+       ],
+       hb: [
+         0,
+         0,
+         0
+       ]
+     },
+     s6: {
+       a: 'v2',
+       b: 'v5',
+       ha: [
+         0,
+         0,
+         0
+       ],
+       hb: [
+         0,
+         0,
+         0
+       ]
+     },
+     s8: {
+       a: 'v5',
+       b: 'v7',
+       ha: [
+         0,
+         0,
+         0
+       ],
+       hb: [
+         0,
+         0,
+         0
+       ]
+     }
    },
    sequences: [
      {
+       closed: false,
-       closed: true,
        first: 'v1',
+       id: 'q4',
-       id: 'q5',
        segments: [
+         's3',
          's6',
-         's7',
          's8',
+         's10',
+         's12',
+         's14',
+         's16',
+         's18',
+         's20',
+         's22',
+         's24',
+         's26',
+         's28',
+         's30',
+         's32',
+         's34',
+         's36',
+         's38'
-         's9'
        ]
      }
    ],
    vertices: {
+     v11: [
+       0,
+       6,
+       1
+     ],
+     v13: [
+       2,
+       0,
+       27.6142
+     ],
+     v15: [
+       0,
+       27.6142,
+       0
+     ],
+     v17: [
+       0,
+       7,
+       2
+     ],
+     v19: [
+       3,
+       -27.6142,
+       0
+     ],
      v1: [
+       1,
        57,
        0,
+     ],
+     v21: [
        0,
+       0,
+       27.6142
      ],
+     v23: [
+       0,
+       8,
+       3
+     ],
+     v25: [
+       4,
+       0,
+       -27.6142
+     ],
+     v27: [
+       0,
+       -27.6142,
+       0
+     ],
+     v29: [
+       0,
+       9,
+       4
+     ],
      v2: [
        0,
+       2,
+       0
+     ],
+     v31: [
+       1,
+       27.6142,
+       0
+     ],
+     v33: [
+       0,
+       0,
+       -27.6142
+     ],
+     v35: [
+       0,
+       5,
+       1
+     ],
+     v37: [
+       6,
+       7,
+       8
+     ],
+     v5: [
        50,
        0,
+       3
      ],
+     v7: [
-     v3: [
        -50,
        0,
        0
      ],
+     v9: [
+       4,
-     v4: [
        0,
        -50,
-       0
      ]
    }
  }

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"scene.create","args":{"type":"circle","name":"Editable circle","params":{"diameter":100}}},
  {"tool":"scene.convert","args":{"id":"3fa08b8f58ef0f9317cf8ac313021792"}},
  {"tool":"edit.history","args":{"action":"clear"}},
  {"tool":"spline.replace","args":{"id":"b5c07ca57fb34c7561aaaf13bbc756c7","data":{"vertices":{"v1":[57,0,0],"v2":[0,50,0],"v3":[-50,0,0],"v4":[0,-50,0]},"segments":{"s6":{"a":"v1","b":"v2","ha":[0,27.6142374915,0],"hb":[27.6142374915,0,0]},"s7":{"a":"v2","b":"v3","ha":[-27.6142374915,0,0],"hb":[0,27.6142374915,0]},"s8":{"a":"v3","b":"v4","ha":[0,-27.6142374915,0],"hb":[-27.6142374915,0,0]},"s9":{"a":"v4","b":"v1","ha":[27.6142374915,0,0],"hb":[0,-27.6142374915,0]}},"sequences":[{"id":"q5","closed":true,"first":"v1","segments":["s6","s7","s8","s9"]}]}}},
  {"tool":"edit.history","args":{"action":"undo"}},
  {"tool":"edit.history","args":{"action":"redo"}},
  {"tool":"spline.inspect","args":{"id":"b5c07ca57fb34c7561aaaf13bbc756c7"}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `3fa08b8f58ef0f9317cf8ac313021792` | 1 | `response.result.hash` |
| `b5c07ca57fb34c7561aaaf13bbc756c7` | 2 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":4,"tool":"spline.replace","response":{"ok":true,"result":{"message":"Replaced spline cage (19 pts)","entity":16777218,"guid":"b5c07ca57fb34c7561aaaf13bbc756c7"}}},
  {"call":7,"tool":"spline.inspect","response":{"ok":true,"result":{"owner":"b5c07ca57fb34c7561aaaf13bbc756c7","id":"b5c07ca57fb34c7561aaaf13bbc756c7","editable":true,"vertices":19,"segments":18,"cells":0,"isSurfacePatch":false,"subdiv":6,"data":{"vertices":{"v1":[1,57,0],"v2":[0,2,0],"v5":[50,0,3],"v7":[-50,0,0],"v9":[4,0,-50],"v11":[0,6,1],"v13":[2,0,27.6142],"v15":[0,27.6142,0],"v17":[0,7,2],"v19":[3,-27.6142,0],"v21":[0,0,27.6142],"v23":[0,8,3],"v25":[4,0,-27.6142],"v27":[0,-27.6142,0],"v29":[0,9,4],"v31":[1,27.6142,0],"v33":[0,0,-27.6142],"v35":[0,5,1],"v37":[6,7,8]},"segments":{"s3":{"a":"v1","b":"v2","ha":[0,0,0],"hb":[0,0,0]},"s6":{"a":"v2","b":"v5","ha":[0,0,0],"hb":[0,0,0]},"s8":{"a":"v5","b":"v7","ha":[0,0,0],"hb":[0,0,0]},"s10":{"a":"v7","b":"v9","ha":[0,0,0],"hb":[0,0,0]},"s12":{"a":"v9","b":"v11","ha":[0,0,0],"hb":[0,0,0]},"s14":{"a":"v11","b":"v13","ha":[0,0,0],"hb":[0,0,0]},"s16":{"a":"v13","b":"v15","ha":[0,0,0],"hb":[0,0,0]},"s18":{"a":"v15","b":"v17","ha":[0,0,0],"hb":[0,0,0]},"s20":{"a":"v17","b":"v19","ha":[0,0,0],"hb":[0,0,0]},"s22":{"a":"v19","b":"v21","ha":[0,0,0],"hb":[0,0,0]},"s24":{"a":"v21","b":"v23","ha":[0,0,0],"hb":[0,0,0]},"s26":{"a":"v23","b":"v25","ha":[0,0,0],"hb":[0,0,0]},"s28":{"a":"v25","b":"v27","ha":[0,0,0],"hb":[0,0,0]},"s30":{"a":"v27","b":"v29","ha":[0,0,0],"hb":[0,0,0]},"s32":{"a":"v29","b":"v31","ha":[0,0,0],"hb":[0,0,0]},"s34":{"a":"v31","b":"v33","ha":[0,0,0],"hb":[0,0,0]},"s36":{"a":"v33","b":"v35","ha":[0,0,0],"hb":[0,0,0]},"s38":{"a":"v35","b":"v37","ha":[0,0,0],"hb":[0,0,0]}},"sequences":[{"id":"q4","closed":false,"first":"v1","segments":["s3","s6","s8","s10","s12","s14","s16","s18","s20","s22","s24","s26","s28","s30","s32","s34","s36","s38"]}]}}}}
]
```

### 20. Splines: replace rejects incomplete point tuples without mutation

**Expected contract:** Malformed structured/point data must reject before authoring or history changes.

**Tools:** `spline.replace`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:3507`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='replace rejects incomplete point tuples without mutation'
```

**Observed assertion/response:**

```text
spline.replace must reject invalid arguments

true !== false

spline.replace: invalid arguments mutated scene/history/settings
+ actual - expected
... Skipped lines

  {
    hash: {
+     length: 678,
+     sha256: '77f7f30fa24c4d851f7f5213b5283b6279b119b7ecf4f4252114649133eefb4a'
-     length: 747,
-     sha256: '0039a6c9686b61cfac11a4cdc48b32983a62ec62131ae243bf8ad1ea606362b3'
    },
    history: {
+     historyBytes: 11765,
-     historyBytes: 7642,
      lastRedo: '',
+     lastUndo: 'Edit Spline',
-     lastUndo: 'Make Editable',
      redoDepth: 0,
+     undoDepth: 3
-     undoDepth: 2
    },
    scene: {
      count: 2,
      entities: [
        {
...
            cells: 0,
+           segments: 1,
+           vertices: 2
-           segments: 4,
-           vertices: 4
          },
          tags: [],
          type: 'P',
          visible: true
        }

spline.replace: invalid arguments mutated inspected state
+ actual - expected
... Skipped lines

  {
    segments: {
+     s3: {
+       a: 'v1',
-     s6: {
-       a: 'v2',
-       b: 'v3',
-       ha: [
-         0,
-         0,
-         0
-       ],
-       hb: [
-         0,
-         0,
-         0
-       ]
-     },
-     s7: {
-       a: 'v3',
-       b: 'v4',
-       ha: [
-         0,
-         0,
-         0
-       ],
-       hb: [
-         0,
-         0,
-         0
-       ]
-     },
-     s8: {
-       a: 'v4',
-       b: 'v5',
-       ha: [
-         0,
-         0,
-         0
-       ],
-       hb: [
-         0,
-         0,
-         0
-       ]
-     },
-     s9: {
-       a: 'v5',
        b: 'v2',
        ha: [
          0,
          0,
          0
...
      {
+       closed: false,
+       first: 'v1',
+       id: 'q4',
-       closed: true,
-       first: 'v2',
-       id: 'q1',
        segments: [
+         's3'
-         's6',
-         's7',
-         's8',
-         's9'
        ]
      }
    ],
    vertices: {
+     v1: [
-     v2: [
        0,
        0,
        0
      ],
+     v2: [
-     v3: [
        100,
        0,
        0
      ],
-     v4: [
-       100,
-       100,
-       0
-     ],
-     v5: [
-       0,
-       100,
-       0
-     ]
    }
  }


3 !== 0

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"scene.create","args":{"type":"square","name":"Editable square","params":{"side 1":100,"side 2":100}}},
  {"tool":"scene.convert","args":{"id":"a1351f12745885d2b9d83c22fea7acdb"}},
  {"tool":"spline.replace","args":{"id":"1346d0eaa7ba7a9ae5a4212c6d4e8b69","data":[[0,0,0],[100,0,0],[9]]}},
  {"tool":"spline.inspect","args":{"id":"1346d0eaa7ba7a9ae5a4212c6d4e8b69"}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `a1351f12745885d2b9d83c22fea7acdb` | 1 | `response.result.hash` |
| `1346d0eaa7ba7a9ae5a4212c6d4e8b69` | 2 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":3,"tool":"spline.replace","response":{"ok":true,"result":{"message":"Replaced spline cage (2 pts)","entity":16777218,"guid":"1346d0eaa7ba7a9ae5a4212c6d4e8b69"}}},
  {"call":4,"tool":"spline.inspect","response":{"ok":true,"result":{"owner":"1346d0eaa7ba7a9ae5a4212c6d4e8b69","id":"1346d0eaa7ba7a9ae5a4212c6d4e8b69","editable":true,"vertices":2,"segments":1,"cells":0,"isSurfacePatch":false,"subdiv":6,"data":{"vertices":{"v1":[0,0,0],"v2":[100,0,0]},"segments":{"s3":{"a":"v1","b":"v2","ha":[0,0,0],"hb":[0,0,0]}},"sequences":[{"id":"q4","closed":false,"first":"v1","segments":["s3"]}]}}}}
]
```

### 21. Splines: delete degree-two vertex dissolves closed sequence

**Expected contract:** AGENTS.md Component Delete: degree-two spline vertices dissolve between surviving endpoints and preserve closed sequence order.

**Tools:** `spline.delete`, `spline.inspect`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:3393`, `native/src/editor/frame_ai_tools.cpp:3288`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='delete degree-two vertex dissolves closed sequence'
```

**Observed assertion/response:**

```text
The expression evaluated to a falsy value:

  assert.ok(after.sequences.some(s=>s.closed))

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"scene.create","args":{"type":"square","name":"Editable square","params":{"side 1":100,"side 2":100}}},
  {"tool":"scene.convert","args":{"id":"2eef93d41e64dc5737d6e8d582d55f05"}},
  {"tool":"edit.history","args":{"action":"clear"}},
  {"tool":"spline.delete","args":{"id":"1ad27072c97ca139dbb6b946fe295eb9","vertices":[1]}},
  {"tool":"edit.history","args":{"action":"undo"}},
  {"tool":"edit.history","args":{"action":"redo"}},
  {"tool":"spline.inspect","args":{"id":"1ad27072c97ca139dbb6b946fe295eb9"}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `2eef93d41e64dc5737d6e8d582d55f05` | 1 | `response.result.hash` |
| `1ad27072c97ca139dbb6b946fe295eb9` | 2 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":4,"tool":"spline.delete","response":{"ok":true,"result":{"message":"Deleted 3 spline element(s)","entity":16777218,"guid":"1ad27072c97ca139dbb6b946fe295eb9"}}},
  {"call":7,"tool":"spline.inspect","response":{"ok":true,"result":{"owner":"1ad27072c97ca139dbb6b946fe295eb9","id":"1ad27072c97ca139dbb6b946fe295eb9","editable":true,"vertices":3,"segments":3,"cells":0,"isSurfacePatch":false,"subdiv":6,"data":{"vertices":{"v2":[0,0,0],"v4":[100,100,0],"v5":[0,100,0]},"segments":{"s8":{"a":"v4","b":"v5","ha":[0,0,0],"hb":[0,0,0]},"s9":{"a":"v5","b":"v2","ha":[0,0,0],"hb":[0,0,0]},"s10":{"a":"v2","b":"v4","ha":[0,0,0],"hb":[0,0,0]}},"sequences":[{"id":"q1","closed":false,"first":"v2","segments":["s10","s8","s9"]}]}}}}
]
```

### 22. Splines: delete last segment removes owner in the same transaction

**Expected contract:** AGENTS.md Component Delete explicitly requires deleting the last spline segment to remove its source in the same transaction.

**Tools:** `spline.delete`, `spline.replace`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:3393`, `native/src/editor/frame_ai_tools.cpp:3507`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='delete last segment removes owner in the same transaction'
```

**Observed assertion/response:**

```text
Last-segment deletion must remove the spline source
```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"scene.create","args":{"type":"square","name":"Editable square","params":{"side 1":100,"side 2":100}}},
  {"tool":"scene.convert","args":{"id":"fa3c40bee217e6368eb11a65886754ca"}},
  {"tool":"spline.inspect","args":{"id":"b6807a151b2908909cfa927006b81bf7"}},
  {"tool":"spline.replace","args":{"id":"b6807a151b2908909cfa927006b81bf7","data":[[0,0,0],[100,0,0]]}},
  {"tool":"edit.history","args":{"action":"clear"}},
  {"tool":"spline.delete","args":{"id":"b6807a151b2908909cfa927006b81bf7","segments":[0]}},
  {"tool":"scene.inspect","args":{}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `fa3c40bee217e6368eb11a65886754ca` | 1 | `response.result.hash` |
| `b6807a151b2908909cfa927006b81bf7` | 2 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":4,"tool":"spline.replace","response":{"ok":true,"result":{"message":"Replaced spline cage (2 pts)","entity":16777218,"guid":"b6807a151b2908909cfa927006b81bf7"}}},
  {"call":6,"tool":"spline.delete","response":{"ok":true,"result":{"message":"Deleted 1 spline element(s)","entity":16777218,"guid":"b6807a151b2908909cfa927006b81bf7"}}},
  {"call":7,"tool":"scene.inspect","response":{"ok":true,"result":{"count":2,"selected":1,"materialCount":0,"isolated":false,"shadingMode":2,"view":{"index":0,"single":true,"shading":"solid-isoparms","shadings":["solid-isoparms","isoparms","isoparms","isoparms"],"mode":"object"},"materials":[],"lights":[],"selection":{"scope":"objects","mode":"object","objects":["b6807a151b2908909cfa927006b81bf7"],"components":[]},"objects":[{"id":16777217,"hash":"fa3c40bee217e6368eb11a65886754ca","guid":"fa3c40bee217e6368eb11a65886754ca","name":"Editable square","kind":"Q","type":"Q","parent":null,"visible":true,"enabled":false,"selected":false,"pos":[0,0,0],"tags":[],"spline":{"vertices":4,"segments":4,"cells":0}},{"id":16777218,"hash":"b6807a151b2908909cfa927006b81bf7","guid":"b6807a151b2908909cfa927006b81bf7","name":"Editable square_Editable","kind":"P","type":"P","parent":null,"visible":true,"enabled":true,"selected":true,"pos":[0,0,0],"tags":[],"spline":{"vertices":2,"segments":0,"cells":0}}],"entities":[{"id":16777217,"guid":"fa3c40bee217e6368eb11a65886754ca","name":"Editable square","kind":"Q"},{"id":16777218,"guid":"b6807a151b2908909cfa927006b81bf7","name":"Editable square_Editable","kind":"P"}],"stats":{"meshes":0,"vertices":0,"triangles":0}}}}
]
```

### 23. Splines: border rejects unknown segment rather than modifying every edge

**Expected contract:** Unknown component references must be rejected before mutation; they cannot mean all components.

**Tools:** `spline.border`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:3359`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='border rejects unknown segment rather than modifying every edge'
```

**Observed assertion/response:**

```text
spline.border must reject invalid arguments

true !== false

spline.border: invalid arguments mutated scene/history/settings
+ actual - expected

  {
    hash: {
+     length: 750,
+     sha256: '8c0fd16f3eb29ee93d7e55dc55e4ed6932e6e7a2f32f859694d0b1ebf2759db6'
-     length: 748,
-     sha256: 'd02fbe0f2991a9836593bd5568a83855bc16e2389ae47e9779162ddbaf87296a'
    },
    history: {
+     historyBytes: 12389,
-     historyBytes: 7642,
      lastRedo: '',
+     lastUndo: 'Edit Spline',
-     lastUndo: 'Make Editable',
      redoDepth: 0,
+     undoDepth: 3
-     undoDepth: 2
    },
    scene: {
      count: 2,
      entities: [
        {

spline.border: invalid arguments mutated inspected state
+ actual - expected
... Skipped lines

  {
    segments: {
      s6: {
        a: 'v2',
        b: 'v3',
+       boundary: true,
        ha: [
          0,
          0,
          0
        ],
...
        b: 'v4',
+       boundary: true,
        ha: [
          0,
          0,
          0
        ],
...
        b: 'v5',
+       boundary: true,
        ha: [
          0,
          0,
          0
        ],
...
        b: 'v2',
+       boundary: true,
        ha: [
          0,
          0,
          0
        ],


3 !== 0

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"scene.create","args":{"type":"square","name":"Editable square","params":{"side 1":100,"side 2":100}}},
  {"tool":"scene.convert","args":{"id":"45f991718f8fca75ae7c0273a4ef83f0"}},
  {"tool":"spline.border","args":{"id":"3e009458bb83519d7b8bf0e6c5c5d8b4","segments":["missing-edge"],"enabled":true}},
  {"tool":"spline.inspect","args":{"id":"3e009458bb83519d7b8bf0e6c5c5d8b4"}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `45f991718f8fca75ae7c0273a4ef83f0` | 1 | `response.result.hash` |
| `3e009458bb83519d7b8bf0e6c5c5d8b4` | 2 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":3,"tool":"spline.border","response":{"ok":true,"result":{"message":"Border enabled","entity":16777218,"guid":"3e009458bb83519d7b8bf0e6c5c5d8b4"}}},
  {"call":4,"tool":"spline.inspect","response":{"ok":true,"result":{"owner":"3e009458bb83519d7b8bf0e6c5c5d8b4","id":"3e009458bb83519d7b8bf0e6c5c5d8b4","editable":true,"vertices":4,"segments":4,"cells":0,"isSurfacePatch":false,"subdiv":6,"data":{"vertices":{"v2":[0,0,0],"v3":[100,0,0],"v4":[100,100,0],"v5":[0,100,0]},"segments":{"s6":{"a":"v2","b":"v3","ha":[0,0,0],"hb":[0,0,0],"boundary":true},"s7":{"a":"v3","b":"v4","ha":[0,0,0],"hb":[0,0,0],"boundary":true},"s8":{"a":"v4","b":"v5","ha":[0,0,0],"hb":[0,0,0],"boundary":true},"s9":{"a":"v5","b":"v2","ha":[0,0,0],"hb":[0,0,0],"boundary":true}},"sequences":[{"id":"q1","closed":true,"first":"v2","segments":["s6","s7","s8","s9"]}]}}}}
]
```

### 24. Splines: lineCut obeys explicit segment restriction

**Expected contract:** AGENTS.md Spline Line Cut: an edge restriction subdivides those edges only.

**Tools:** `spline.lineCut`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:3434`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='lineCut obeys explicit segment restriction'
```

**Observed assertion/response:**

```text
Only explicitly restricted edge may be split

2 !== 1

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"scene.create","args":{"type":"square","name":"Editable square","params":{"side 1":100,"side 2":100}}},
  {"tool":"scene.convert","args":{"id":"d2276c1dd0f59203c2cd66eed6024b45"}},
  {"tool":"spline.inspect","args":{"id":"be21c0aef349e245c9f3c3e6715155de"}},
  {"tool":"edit.history","args":{"action":"clear"}},
  {"tool":"spline.lineCut","args":{"id":"be21c0aef349e245c9f3c3e6715155de","line":[[50,-10,0],[50,110,0]],"segments":[0],"useSelection":false}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `d2276c1dd0f59203c2cd66eed6024b45` | 1 | `response.result.hash` |
| `be21c0aef349e245c9f3c3e6715155de` | 2 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":5,"tool":"spline.lineCut","response":{"ok":true,"result":{"cuts":2}}}
]
```

### 25. Splines: missed lineCut creates no history

**Expected contract:** AGENTS.md Spline Line Cut: missed cuts create no history.

**Tools:** `spline.lineCut`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:3434`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='missed lineCut creates no history'
```

**Observed assertion/response:**

```text
Missed cut is a no-op

1 !== 0

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"scene.create","args":{"type":"square","name":"Editable square","params":{"side 1":100,"side 2":100}}},
  {"tool":"scene.convert","args":{"id":"9bc0be01a0934204feefcbe66a37bace"}},
  {"tool":"edit.history","args":{"action":"clear"}},
  {"tool":"spline.lineCut","args":{"id":"3a2da706dc72b54a3e763a3982353ab7","line":[[150,-10,0],[150,110,0]],"useSelection":false}},
  {"tool":"spline.inspect","args":{"id":"3a2da706dc72b54a3e763a3982353ab7"}},
  {"tool":"edit.history","args":{"action":"status"}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `9bc0be01a0934204feefcbe66a37bace` | 1 | `response.result.hash` |
| `3a2da706dc72b54a3e763a3982353ab7` | 2 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":4,"tool":"spline.lineCut","response":{"ok":true,"result":{"cuts":0}}},
  {"call":6,"tool":"edit.history","response":{"ok":true,"result":{"undoDepth":1,"redoDepth":0,"historyBytes":4747,"lastUndo":"Edit Spline","lastRedo":""}}}
]
```

### 26. Splines: inner outline connects original and offset loops into quad ring

**Expected contract:** AGENTS.md Outline: Shift/inner adds connecting rings; the native tool description also promises an inner/connect quad ring.

**Tools:** `spline.outline`, `spline.inspect`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:3459`, `native/src/editor/frame_ai_tools.cpp:3288`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='inner outline connects original and offset loops into quad ring'
```

**Observed assertion/response:**

```text
Two loops plus four connecting edges

8 !== 12

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"scene.create","args":{"type":"square","name":"Editable square","params":{"side 1":100,"side 2":100}}},
  {"tool":"scene.convert","args":{"id":"da68acd7fded95d0b5503e6860ce4bac"}},
  {"tool":"spline.outline","args":{"id":"aefad0db23776b3ad5339194722b878d","distance":10,"segments":[0,1,2,3],"inner":true}},
  {"tool":"spline.inspect","args":{"id":"aefad0db23776b3ad5339194722b878d"}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `da68acd7fded95d0b5503e6860ce4bac` | 1 | `response.result.hash` |
| `aefad0db23776b3ad5339194722b878d` | 2 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":3,"tool":"spline.outline","response":{"ok":true,"result":{"addedSegments":4}}},
  {"call":4,"tool":"spline.inspect","response":{"ok":true,"result":{"owner":"aefad0db23776b3ad5339194722b878d","id":"aefad0db23776b3ad5339194722b878d","editable":true,"vertices":8,"segments":8,"cells":0,"isSurfacePatch":false,"subdiv":6,"data":{"vertices":{"v2":[0,0,0],"v3":[100,0,0],"v4":[100,100,0],"v5":[0,100,0],"v10":[7.07106781187,7.07106781187,0],"v11":[92.9289321881,7.07106781187,0],"v12":[92.9289321881,92.9289321881,0],"v13":[7.07106781187,92.9289321881,0]},"segments":{"s6":{"a":"v2","b":"v3","ha":[0,0,0],"hb":[0,0,0]},"s7":{"a":"v3","b":"v4","ha":[0,0,0],"hb":[0,0,0]},"s8":{"a":"v4","b":"v5","ha":[0,0,0],"hb":[0,0,0]},"s9":{"a":"v5","b":"v2","ha":[0,0,0],"hb":[0,0,0]},"e14":{"a":"v10","b":"v11","ha":[0,0,0],"hb":[0,0,0]},"e15":{"a":"v11","b":"v12","ha":[0,0,0],"hb":[0,0,0]},"e16":{"a":"v12","b":"v13","ha":[0,0,0],"hb":[0,0,0]},"e17":{"a":"v13","b":"v10","ha":[0,0,0],"hb":[0,0,0]}},"sequences":[{"id":"q1","closed":true,"first":"v2","segments":["s6","s7","s8","s9"]}]}}}}
]
```

### 27. Splines: out-of-range tangent index rejects before changing all stars

**Expected contract:** Invalid numeric component references must reject; an empty filtered list cannot silently select every vertex.

**Tools:** `spline.tangents`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:3532`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='out-of-range tangent index rejects before changing all stars'
```

**Observed assertion/response:**

```text
spline.tangents must reject invalid arguments

true !== false

spline.tangents: invalid arguments mutated scene/history/settings
+ actual - expected

  {
    hash: {
+     length: 815,
+     sha256: '594d203108a742e0bb21d511d85a95c53681b31472e12dcb6ef2489f01625d2b'
-     length: 748,
-     sha256: '14519d2c8db383c336864d3ecf751a3cee9e4aaedee8afefdb4191b77f8e970e'
    },
    history: {
+     historyBytes: 12389,
-     historyBytes: 7642,
      lastRedo: '',
+     lastUndo: 'Edit Spline',
-     lastUndo: 'Make Editable',
      redoDepth: 0,
+     undoDepth: 3
-     undoDepth: 2
    },
    scene: {
      count: 2,
      entities: [
        {

spline.tangents: invalid arguments mutated inspected state
+ actual - expected

  {
    segments: {
      s6: {
        a: 'v2',
        b: 'v3',
        ha: [
+         23.5702260396,
+         -23.5702260396,
+         -0
-         0,
-         0,
-         0
        ],
        hb: [
+         -23.5702260396,
+         -23.5702260396,
+         -0
-         0,
-         0,
-         0
        ]
      },
      s7: {
        a: 'v3',
        b: 'v4',
        ha: [
+         23.5702260396,
+         23.5702260396,
          0,
-         0,
-         0
        ],
        hb: [
+         23.5702260396,
+         -23.5702260396,
+         -0
-         0,
-         0,
-         0
        ]
      },
      s8: {
        a: 'v4',
        b: 'v5',
        ha: [
+         -23.5702260396,
+         23.5702260396,
          0,
-         0,
-         0
        ],
        hb: [
+         23.5702260396,
+         23.5702260396,
+         -0
-         0,
-         0,
-         0
        ]
      },
      s9: {
        a: 'v5',
        b: 'v2',
        ha: [
+         -23.5702260396,
+         -23.5702260396,
          0,
-         0,
-         0
        ],
        hb: [
+         -23.5702260396,
+         23.5702260396,
          0,
-         0,
-         0
        ]
      }
    },
    sequences: [
      {


3 !== 0

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"scene.create","args":{"type":"square","name":"Editable square","params":{"side 1":100,"side 2":100}}},
  {"tool":"scene.convert","args":{"id":"1ebe8cb4f9ce3673e9461462dc2aa5d7"}},
  {"tool":"spline.tangents","args":{"id":"3611fb39f0bbc6895b67f98a124acee8","vertices":[999],"action":"soft"}},
  {"tool":"spline.inspect","args":{"id":"3611fb39f0bbc6895b67f98a124acee8"}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `1ebe8cb4f9ce3673e9461462dc2aa5d7` | 1 | `response.result.hash` |
| `3611fb39f0bbc6895b67f98a124acee8` | 2 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":3,"tool":"spline.tangents","response":{"ok":true,"result":{"message":"Updated spline tangents (soft)","entity":16777218,"guid":"3611fb39f0bbc6895b67f98a124acee8"}}},
  {"call":4,"tool":"spline.inspect","response":{"ok":true,"result":{"owner":"3611fb39f0bbc6895b67f98a124acee8","id":"3611fb39f0bbc6895b67f98a124acee8","editable":true,"vertices":4,"segments":4,"cells":0,"isSurfacePatch":false,"subdiv":6,"data":{"vertices":{"v2":[0,0,0],"v3":[100,0,0],"v4":[100,100,0],"v5":[0,100,0]},"segments":{"s6":{"a":"v2","b":"v3","ha":[23.5702260396,-23.5702260396,0],"hb":[-23.5702260396,-23.5702260396,0]},"s7":{"a":"v3","b":"v4","ha":[23.5702260396,23.5702260396,0],"hb":[23.5702260396,-23.5702260396,0]},"s8":{"a":"v4","b":"v5","ha":[-23.5702260396,23.5702260396,0],"hb":[23.5702260396,23.5702260396,0]},"s9":{"a":"v5","b":"v2","ha":[-23.5702260396,-23.5702260396,0],"hb":[-23.5702260396,23.5702260396,0]}},"sequences":[{"id":"q1","closed":true,"first":"v2","segments":["s6","s7","s8","s9"]}]}}}}
]
```

### 28. CAD generators: polygon bevel is unavailable and cannot substitute subdivision

**Expected contract:** AGENTS.md Bevel explicitly says Polygon Bevel is currently unavailable. A polygon request must reject without replacing the mesh by subdivision.

**Tools:** `geometry.bevel`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:2625`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='polygon bevel is unavailable and cannot substitute subdivision'
```

**Observed assertion/response:**

```text
geometry.bevel must reject invalid arguments

true !== false

geometry.bevel: invalid arguments mutated scene/history/settings
+ actual - expected
... Skipped lines

  {
    hash: {
+     length: 984,
+     sha256: '03df698d4ababc34e8d2bfc9d00438c0c28f3d6d8e9f0a3f016aa5c46d87ccee'
-     length: 810,
-     sha256: '7936a12ef87c37eb7c118ee7d022b912914778c29158eaacd2bb7ad99dbf4d16'
    },
    history: {
+     historyBytes: 3980,
-     historyBytes: 1930,
      lastRedo: '',
+     lastUndo: 'Bevel Mesh',
-     lastUndo: 'Create Mesh',
      redoDepth: 0,
+     undoDepth: 2
-     undoDepth: 1
    },
    scene: {
      count: 1,
      entities: [
        {
...
          name: 'Polygon',
+         triangles: 48,
+         vertices: 54
-         triangles: 12,
-         vertices: 24
        }
      ],
      isolated: false,
      lights: [],
      materialCount: 0,
...
            storage: 'buffer',
+           triangles: 48,
+           vertices: 54
-           triangles: 12,
-           vertices: 24
          },
          name: 'Polygon',
          parent: null,
          pos: [
            0,
...
          tags: [],
+         triangles: 48,
-         triangles: 12,
          type: 'M',
+         vertices: 54,
-         vertices: 24,
          visible: true
        }
      ],
      selected: 1,
      selection: {
...
        meshes: 1,
+       triangles: 48,
+       vertices: 54
-       triangles: 12,
-       vertices: 24
      },
      view: {
        index: 0,
        mode: 'object',
        shading: 'solid-isoparms',

geometry.bevel: invalid arguments mutated inspected state
+ actual - expected
... Skipped lines

  {
    boundaryEdges: 0,
    closed: true,
    creaseAngleDeg: 44,
+   edges: 72,
-   edges: 18,
    faces: [
      {
        id: 0,
        vertices: [
          0,
...
        vertices: [
+         1,
-         0,
          3,
+         4
-         1
        ]
      },
      {
        id: 2,
        vertices: [
+         2,
          4,
          5,
-         6
        ]
      },
      {
        id: 3,
        vertices: [
+         1,
          4,
+         2
+       ]
+     },
+     {
+       id: 4,
+       vertices: [
+         0,
          6,
+         1
+       ]
+     },
+     {
+       id: 5,
+       vertices: [
+         6,
          7,
+         8
        ]
      },
      {
+       id: 6,
-       id: 4,
        vertices: [
+         1,
          8,
+         3
-         9,
-         10
        ]
      },
      {
+       id: 7,
-       id: 5,
        vertices: [
+         6,
          8,
+         1
+       ]
+     },
+     {
+       id: 8,
+       vertices: [
+         9,
          10,
          11
        ]
      },
      {
+       id: 9,
-       id: 6,
        vertices: [
+         10,
          12,
          13,
+       ]
+     },
+     {
+       id: 10,
+       vertices: [
+         11,
+         13,
          14
        ]
      },
      {
+       id: 11,
-       id: 7,
        vertices: [
+         10,
+         13,
+         11
+       ]
+     },
+     {
+       id: 12,
+       vertices: [
+         9,
+         11,
-         12,
-         14,
          15
        ]
      },
      {
+       id: 13,
-       id: 8,
        vertices: [
+         11,
+         14,
          16,
+       ]
+     },
+     {
+       id: 14,
+       vertices: [
+         15,
+         16,
          17,
-         18
        ]
      },
      {
+       id: 15,
-       id: 9,
        vertices: [
+         11,
          16,
+         15
+       ]
+     },
+     {
+       id: 16,
+       vertices: [
          18,
          19,
+         20
        ]
      },
      {
+       id: 17,
-       id: 10,
        vertices: [
+         19,
-         20,
          21,
          22
        ]
      },
      {
+       id: 18,
-       id: 11,
        vertices: [
          20,
          22,
          23
        ]
      },
+     {
+       id: 19,
+       vertices: [
+         19,
+         22,
+         20
+       ]
+     },
+     {
+       id: 20,
+       vertices: [
+         18,
+         20,
+         24
+       ]
+     },
+     {
+       id: 21,
+       vertices: [
+         20,
+         23,
+         25
+       ]
+     },
+     {
+       id: 22,
+       vertices: [
+         24,
+         25,
+         26
+       ]
+     },
+     {
+       id: 23,
+       vertices: [
+         20,
+         25,
+         24
+       ]
+     },
+     {
+       id: 24,
+       vertices: [
+         27,
+         28,
+         29
+       ]
+     },
+     {
+       id: 25,
+       vertices: [
+         28,
+         30,
+         31
+       ]
+     },
+     {
+       id: 26,
+       vertices: [
+         29,
+         31,
+         32
+       ]
+     },
+     {
+       id: 27,
+       vertices: [
+         28,
+         31,
+         29
+       ]
+     },
+     {
+       id: 28,
+       vertices: [
+         27,
+         29,
+         33
+       ]
+     },
+     {
+       id: 29,
+       vertices: [
+         29,
+         32,
+         34
+       ]
+     },
+     {
+       id: 30,
+       vertices: [
+         33,
+         34,
+         35
+       ]
+     },
+     {
+       id: 31,
+       vertices: [
+         29,
+         34,
+         33
+       ]
+     },
+     {
+       id: 32,
+       vertices: [
+         36,
+         37,
+         38
+       ]
+     },
+     {
+       id: 33,
+       vertices: [
+         37,
+         39,
+         40
+       ]
+     },
+     {
+       id: 34,
+       vertices: [
+         38,
+         40,
+         41
+       ]
+     },
+     {
+       id: 35,
+       vertices: [
+         37,
+         40,
+         38
+       ]
+     },
+     {
+       id: 36,
+       vertices: [
+         36,
+         38,
+         42
+       ]
+     },
+     {
+       id: 37,
+       vertices: [
+         38,
+         41,
+         43
+       ]
+     },
+     {
+       id: 38,
+       vertices: [
+         42,
+         43,
+         44
+       ]
+     },
+     {
+       id: 39,
+       vertices: [
+         38,
+         43,
+         42
+       ]
+     },
+     {
+       id: 40,
+       vertices: [
+         45,
+         46,
+         47
+       ]
+     },
+     {
+       id: 41,
+       vertices: [
+         46,
+         48,
+         49
+       ]
+     },
+     {
+       id: 42,
+       vertices: [
+         47,
+         49,
+         50
+       ]
+     },
+     {
+       id: 43,
+       vertices: [
+         46,
+         49,
+         47
+       ]
+     },
+     {
+       id: 44,
+       vertices: [
+         45,
+         47,
+         51
+       ]
+     },
+     {
+       id: 45,
+       vertices: [
+         47,
+         50,
+         52
+       ]
+     },
+     {
+       id: 46,
+       vertices: [
+         51,
+         52,
+         53
+       ]
+     },
+     {
+       id: 47,
+       vertices: [
+         47,
+         52,
+         51
+       ]
+     }
    ],
    hasAuthoredUv: false,
    id: '498719c43e67bf5a4c5aa6bd95f70ee5',
+   logicalVertices: 26,
-   logicalVertices: 8,
    name: 'Polygon',
    nonManifoldEdges: 0,
    topology: {
      angle: 44,
      boundary: [],
      creaseMethod: 'dihedral',
      degenerate: [],
+     edges: 72,
-     edges: 18,
      nonmanifold: [],
      orientationWarnings: 0,
      signedVolume: 1000000.04,
+     uniqueVertices: 26
-     uniqueVertices: 8
    },
+   triangleCount: 48,
+   triangles: 48,
+   vertexCount: 54,
-   triangleCount: 12,
-   triangles: 12,
-   vertexCount: 24,
    vertices: [
      {
        id: 0,
        position: [
          0,
...
        position: [
+         50,
+         50,
+         0
+       ]
+     },
+     {
+       id: 2,
+       position: [
+         50,
+         0,
+         0
+       ]
+     },
+     {
+       id: 3,
+       position: [
          100,
          100,
          0
        ]
      },
      {
+       id: 4,
-       id: 2,
        position: [
          100,
+         50,
          0,
+       ]
+     },
+     {
+       id: 5,
+       position: [
+         100,
          0,
+         0
        ]
      },
      {
+       id: 6,
-       id: 3,
        position: [
          0,
+         50,
+         0
+       ]
+     },
+     {
+       id: 7,
+       position: [
+         0,
          100,
          0
        ]
      },
      {
+       id: 8,
-       id: 4,
        position: [
+         50,
+         100,
          0,
+       ]
+     },
+     {
+       id: 9,
+       position: [
          0,
+         0,
          100
        ]
      },
      {
+       id: 10,
-       id: 5,
        position: [
+         50,
+         0,
          100,
+       ]
+     },
+     {
+       id: 11,
+       position: [
+         50,
+         50,
+         100
+       ]
+     },
+     {
+       id: 12,
+       position: [
+         100,
          0,
          100
        ]
      },
      {
+       id: 13,
-       id: 6,
        position: [
          100,
+         50,
          100,
+       ]
+     },
+     {
+       id: 14,
+       position: [
          100,
+         100,
+         100
        ]
      },
      {
+       id: 15,
-       id: 7,
        position: [
          0,
+         50,
          100,
+       ]
+     },
+     {
+       id: 16,
+       position: [
+         50,
          100,
+         100
        ]
      },
      {
+       id: 17,
-       id: 8,
        position: [
          0,
+         100,
+         100
+       ]
+     },
+     {
+       id: 18,
+       position: [
          0,
          0,
+         0
        ]
      },
      {
+       id: 19,
-       id: 9,
        position: [
+         50,
+         0,
+         0
+       ]
+     },
+     {
+       id: 20,
+       position: [
+         50,
+         0,
+         50
+       ]
+     },
+     {
+       id: 21,
+       position: [
          100,
          0,
          0
        ]
      },
      {
+       id: 22,
-       id: 10,
        position: [
          100,
          0,
+         50
+       ]
+     },
+     {
+       id: 23,
+       position: [
          100,
+         0,
+         100
        ]
      },
      {
+       id: 24,
-       id: 11,
        position: [
          0,
          0,
+         50
+       ]
+     },
+     {
+       id: 25,
+       position: [
+         50,
+         0,
          100
        ]
      },
      {
+       id: 26,
-       id: 12,
        position: [
          0,
+         0,
          100,
+       ]
+     },
+     {
+       id: 27,
+       position: [
          0,
+         100,
+         0
        ]
      },
      {
+       id: 28,
-       id: 13,
        position: [
          0,
          100,
+         50
+       ]
+     },
+     {
+       id: 29,
+       position: [
+         50,
          100,
+         50
        ]
      },
      {
+       id: 30,
-       id: 14,
        position: [
+         0,
          100,
          100,
+       ]
+     },
+     {
+       id: 31,
+       position: [
+         50,
          100,
+         100
        ]
      },
      {
+       id: 32,
-       id: 15,
        position: [
          100,
          100,
+         100
+       ]
+     },
+     {
+       id: 33,
+       position: [
+         50,
+         100,
          0
        ]
      },
      {
+       id: 34,
-       id: 16,
        position: [
+         100,
+         100,
+         50
+       ]
+     },
+     {
+       id: 35,
+       position: [
+         100,
+         100,
          0,
+       ]
+     },
+     {
+       id: 36,
+       position: [
          0,
          0,
+         0
        ]
      },
      {
+       id: 37,
-       id: 17,
        position: [
          0,
          0,
+         50
+       ]
+     },
+     {
+       id: 38,
+       position: [
+         0,
+         50,
+         50
+       ]
+     },
+     {
+       id: 39,
+       position: [
+         0,
+         0,
          100
        ]
      },
      {
+       id: 40,
-       id: 18,
        position: [
          0,
+         50,
          100,
+       ]
+     },
+     {
+       id: 41,
+       position: [
+         0,
          100,
+         100
        ]
      },
      {
+       id: 42,
-       id: 19,
        position: [
          0,
+         50,
+         0
+       ]
+     },
+     {
+       id: 43,
+       position: [
+         0,
          100,
+         50
+       ]
+     },
+     {
+       id: 44,
+       position: [
          0,
+         100,
+         0
        ]
      },
      {
+       id: 45,
-       id: 20,
        position: [
          100,
          0,
          0
        ]
      },
      {
+       id: 46,
-       id: 21,
        position: [
          100,
+         50,
+         0
+       ]
+     },
+     {
+       id: 47,
+       position: [
          100,
+         50,
+         50
+       ]
+     },
+     {
+       id: 48,
+       position: [
+         100,
+         100,
          0
        ]
      },
      {
+       id: 49,
-       id: 22,
        position: [
          100,
          100,
+         50
+       ]
+     },
+     {
+       id: 50,
+       position: [
          100,
+         100,
+         100
        ]
      },
      {
+       id: 51,
-       id: 23,
        position: [
          100,
          0,
+         50
+       ]
+     },
+     {
+       id: 52,
+       position: [
          100,
+         50,
+         100
        ]
      },
+     {
+       id: 53,
+       position: [
+         100,
+         0,
+         100
+       ]
+     }
    ]
  }


3 !== 0

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Polygon","vertices":[0,0,0,100,0,0,100,100,0,0,100,0,0,0,100,100,0,100,100,100,100,0,100,100],"indices":[0,2,1,0,3,2,4,5,6,4,6,7,0,1,5,0,5,4,3,7,6,3,6,2,0,4,7,0,7,3,1,2,6,1,6,5]}},
  {"tool":"geometry.bevel","args":{"id":"498719c43e67bf5a4c5aa6bd95f70ee5","size":10,"edges":[[0,1]],"round":true}},
  {"tool":"mesh.inspect","args":{"id":"498719c43e67bf5a4c5aa6bd95f70ee5","topology":true}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `498719c43e67bf5a4c5aa6bd95f70ee5` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":2,"tool":"geometry.bevel","response":{"ok":true,"result":{"message":"Applied bevel subdivision to mesh","entity":16777217,"guid":"498719c43e67bf5a4c5aa6bd95f70ee5"}}},
  {"call":3,"tool":"mesh.inspect","response":{"ok":true,"result":{"id":"498719c43e67bf5a4c5aa6bd95f70ee5","name":"Polygon","vertexCount":54,"triangleCount":48,"triangles":48,"logicalVertices":26,"edges":72,"creaseAngleDeg":44,"hasAuthoredUv":false,"boundaryEdges":0,"nonManifoldEdges":0,"closed":true,"vertices":[{"id":0,"position":[0,0,0]},{"id":1,"position":[50,50,0]},{"id":2,"position":[50,0,0]},{"id":3,"position":[100,100,0]},{"id":4,"position":[100,50,0]},{"id":5,"position":[100,0,0]},{"id":6,"position":[0,50,0]},{"id":7,"position":[0,100,0]},{"id":8,"position":[50,100,0]},{"id":9,"position":[0,0,100]},{"id":10,"position":[50,0,100]},{"id":11,"position":[50,50,100]},{"id":12,"position":[100,0,100]},{"id":13,"position":[100,50,100]},{"id":14,"position":[100,100,100]},{"id":15,"position":[0,50,100]},{"id":16,"position":[50,100,100]},{"id":17,"position":[0,100,100]},{"id":18,"position":[0,0,0]},{"id":19,"position":[50,0,0]},{"id":20,"position":[50,0,50]},{"id":21,"position":[100,0,0]},{"id":22,"position":[100,0,50]},{"id":23,"position":[100,0,100]},{"id":24,"position":[0,0,50]},{"id":25,"position":[50,0,100]},{"id":26,"position":[0,0,100]},{"id":27,"position":[0,100,0]},{"id":28,"position":[0,100,50]},{"id":29,"position":[50,100,50]},{"id":30,"position":[0,100,100]},{"id":31,"position":[50,100,100]},{"id":32,"position":[100,100,100]},{"id":33,"position":[50,100,0]},{"id":34,"position":[100,100,50]},{"id":35,"position":[100,100,0]},{"id":36,"position":[0,0,0]},{"id":37,"position":[0,0,50]},{"id":38,"position":[0,50,50]},{"id":39,"position":[0,0,100]},{"id":40,"position":[0,50,100]},{"id":41,"position":[0,100,100]},{"id":42,"position":[0,50,0]},{"id":43,"position":[0,100,50]},{"id":44,"position":[0,100,0]},{"id":45,"position":[100,0,0]},{"id":46,"position":[100,50,0]},{"id":47,"position":[100,50,50]},{"id":48,"position":[100,100,0]},{"id":49,"position":[100,100,50]},{"id":50,"position":[100,100,100]},{"id":51,"position":[100,0,50]},{"id":52,"position":[100,50,100]},{"id":53,"position":[100,0,100]}],"faces":[{"id":0,"vertices":[0,1,2]},{"id":1,"vertices":[1,3,4]},{"id":2,"vertices":[2,4,5]},{"id":3,"vertices":[1,4,2]},{"id":4,"vertices":[0,6,1]},{"id":5,"vertices":[6,7,8]},{"id":6,"vertices":[1,8,3]},{"id":7,"vertices":[6,8,1]},{"id":8,"vertices":[9,10,11]},{"id":9,"vertices":[10,12,13]},{"id":10,"vertices":[11,13,14]},{"id":11,"vertices":[10,13,11]},{"id":12,"vertices":[9,11,15]},{"id":13,"vertices":[11,14,16]},{"id":14,"vertices":[15,16,17]},{"id":15,"vertices":[11,16,15]},{"id":16,"vertices":[18,19,20]},{"id":17,"vertices":[19,21,22]},{"id":18,"vertices":[20,22,23]},{"id":19,"vertices":[19,22,20]},{"id":20,"vertices":[18,20,24]},{"id":21,"vertices":[20,23,25]},{"id":22,"vertices":[24,25,26]},{"id":23,"vertices":[20,25,24]},{"id":24,"vertices":[27,28,29]},{"id":25,"vertices":[28,30,31]},{"id":26,"vertices":[29,31,32]},{"id":27,"vertices":[28,31,29]},{"id":28,"vertices":[27,29,33]},{"id":29,"vertices":[29,32,34]},{"id":30,"vertices":[33,34,35]},{"id":31,"vertices":[29,34,33]},{"id":32,"vertices":[36,37,38]},{"id":33,"vertices":[37,39,40]},{"id":34,"vertices":[38,40,41]},{"id":35,"vertices":[37,40,38]},{"id":36,"vertices":[36,38,42]},{"id":37,"vertices":[38,41,43]},{"id":38,"vertices":[42,43,44]},{"id":39,"vertices":[38,43,42]},{"id":40,"vertices":[45,46,47]},{"id":41,"vertices":[46,48,49]},{"id":42,"vertices":[47,49,50]},{"id":43,"vertices":[46,49,47]},{"id":44,"vertices":[45,47,51]},{"id":45,"vertices":[47,50,52]},{"id":46,"vertices":[51,52,53]},{"id":47,"vertices":[47,52,51]}],"topology":{"uniqueVertices":26,"edges":72,"boundary":[],"nonmanifold":[],"degenerate":[],"orientationWarnings":0,"signedVolume":1000000.04,"angle":44,"creaseMethod":"dihedral"}}}}
]
```

### 29. CAD generators: invalid boolean operation rejects before hierarchy mutation

**Expected contract:** Only union/subtract/intersect are supported; unknown API enum values must reject before creating or reparenting nodes.

**Tools:** `scene.create`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:1071`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='invalid boolean operation rejects before hierarchy mutation'
```

**Observed assertion/response:**

```text
scene.create must reject invalid arguments

true !== false

scene.create: invalid arguments mutated scene/history/settings
+ actual - expected
... Skipped lines

  {
    hash: {
+     length: 1395,
+     sha256: '8949ca102cf372bdf449ebfa94593f71c8b9163af5b2f2dec8c6fc0c99920c78'
-     length: 1130,
-     sha256: 'd835e9ac39449ea310dfac43a3cce019a3bebcf51281adbdd1e8097252baf577'
    },
    history: {
+     historyBytes: 6414,
-     historyBytes: 3864,
      lastRedo: '',
+     lastUndo: 'Create Boolean',
-     lastUndo: 'Create Mesh',
      redoDepth: 0,
+     undoDepth: 3
-     undoDepth: 2
    },
    scene: {
+     count: 3,
-     count: 2,
      entities: [
        {
          guid: '6640b574cd23068a61838b2c559dfb59',
          id: 16777217,
          kind: 'M',
...
        },
+       {
+         guid: 'd6dedb8d3e473245263402013636de0d',
+         id: 16777219,
+         kind: 'B',
+         name: 'Boolean_Subtract',
+         triangles: 44,
+         vertices: 60
+       }
      ],
      isolated: false,
      lights: [],
      materialCount: 0,
      materials: [],
...
          name: 'Operand A',
+         parent: 'd6dedb8d3e473245263402013636de0d',
-         parent: null,
          pos: [
            0,
            0,
            0
          ],
...
          name: 'Operand B',
+         parent: 'd6dedb8d3e473245263402013636de0d',
-         parent: null,
          pos: [
            0,
            0,
            0
          ],
+         selected: false,
-         selected: true,
          tags: [],
          triangles: 12,
          type: 'M',
          vertices: 24,
          visible: true
        },
+       {
+         enabled: true,
+         guid: 'd6dedb8d3e473245263402013636de0d',
+         hash: 'd6dedb8d3e473245263402013636de0d',
+         id: 16777219,
+         kind: 'B',
+         mesh: {
+           generated: true,
+           storage: 'buffer',
+           triangles: 44,
+           vertices: 60
+         },
+         name: 'Boolean_Subtract',
+         parent: null,
+         pos: [
+           0,
+           0,
+           0
+         ],
+         selected: true,
+         tags: [
+           {
+             kind: 'uv'
+           }
+         ],
+         triangles: 44,
+         type: 'B',
+         vertices: 60,
+         visible: true
+       }
      ],
      selected: 1,
      selection: {
        components: [],
        mode: 'object',
        objects: [
+         'd6dedb8d3e473245263402013636de0d'
-         '2f4d092c046f929d52b9629e94c55167'
        ],
        scope: 'objects'
      },
      shadingMode: 2,
      stats: {
+       meshes: 3,
+       triangles: 68,
+       vertices: 108
-       meshes: 2,
-       triangles: 24,
-       vertices: 48
      },
      view: {
        index: 0,
        mode: 'object',
        shading: 'solid-isoparms',


2 !== 0

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Operand A","vertices":[0,0,0,100,0,0,100,100,0,0,100,0,0,0,100,100,0,100,100,100,100,0,100,100],"indices":[0,2,1,0,3,2,4,5,6,4,6,7,0,1,5,0,5,4,3,7,6,3,6,2,0,4,7,0,7,3,1,2,6,1,6,5]}},
  {"tool":"mesh.create","args":{"name":"Operand B","vertices":[50,25,25,150,25,25,150,125,25,50,125,25,50,25,125,150,25,125,150,125,125,50,125,125],"indices":[0,2,1,0,3,2,4,5,6,4,6,7,0,1,5,0,5,4,3,7,6,3,6,2,0,4,7,0,7,3,1,2,6,1,6,5]}},
  {"tool":"scene.create","args":{"type":"boolean","inputs":["6640b574cd23068a61838b2c559dfb59","2f4d092c046f929d52b9629e94c55167"],"params":{"op":"xor"}}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `6640b574cd23068a61838b2c559dfb59` | 1 | `response.result.hash` |
| `2f4d092c046f929d52b9629e94c55167` | 2 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":3,"tool":"scene.create","response":{"ok":true,"result":{"id":16777219,"hash":"d6dedb8d3e473245263402013636de0d","guid":"d6dedb8d3e473245263402013636de0d","name":"Boolean_Subtract","type":"B","mesh":{"vertices":60,"triangles":44,"generated":true}}}}
]
```

### 30. CAD generators: target aims constrained positive X and disable restores authored orientation

**Expected contract:** AGENTS.md Target aligns the constrained object pivot +X by shortest rotation; disabling restores authored orientation. Marker child positions independently expose the evaluated orientation.

**Tools:** `scene.create`, `scene.update`, `transform.apply`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:1071`, `native/src/editor/frame_ai_tools.cpp:1291`, `native/src/editor/frame_ai_tools.cpp:2420`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='target aims constrained positive X and disable restores authored orientation'
```

**Observed assertion/response:**

```text
Disable immediately restores authored frame[0]: expected 0.1 +/- 1e-7, actual 6.12323e-18
```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"scene.create","args":{"type":"group","name":"Constrained owner"}},
  {"tool":"scene.create","args":{"type":"group","name":"Positive X marker","parent":"f51e12770989f4a61cda6de3dff99463"}},
  {"tool":"transform.apply","args":{"ids":["5b0bc0cd7f5445eb064d64d8cc2eadc5"],"position":[100,0,0]}},
  {"tool":"scene.select","args":{"ids":[],"mode":"object"}},
  {"tool":"scene.create","args":{"type":"target","name":"Aim locator","params":{"object":"f51e12770989f4a61cda6de3dff99463"}}},
  {"tool":"transform.apply","args":{"ids":["d11445b32f56fc53ebaf2af399bf76f5"],"position":[0,100,0]}},
  {"tool":"edit.history","args":{"action":"clear"}},
  {"tool":"scene.update","args":{"id":"d11445b32f56fc53ebaf2af399bf76f5","enabled":false}},
  {"tool":"scene.inspect","args":{}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `f51e12770989f4a61cda6de3dff99463` | 1 | `response.result.hash` |
| `5b0bc0cd7f5445eb064d64d8cc2eadc5` | 2 | `response.result.hash` |
| `d11445b32f56fc53ebaf2af399bf76f5` | 5 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":1,"tool":"scene.create","response":{"ok":true,"result":{"id":16777217,"hash":"f51e12770989f4a61cda6de3dff99463","guid":"f51e12770989f4a61cda6de3dff99463","name":"Constrained owner","type":"G"}}},
  {"call":2,"tool":"scene.create","response":{"ok":true,"result":{"id":16777218,"hash":"5b0bc0cd7f5445eb064d64d8cc2eadc5","guid":"5b0bc0cd7f5445eb064d64d8cc2eadc5","name":"Positive X marker","type":"G"}}},
  {"call":3,"tool":"transform.apply","response":{"ok":true,"result":{"position":[100,0,0],"rotation":[0,0,0],"size":[1000,1000,1000]}}},
  {"call":5,"tool":"scene.create","response":{"ok":true,"result":{"id":16777219,"hash":"d11445b32f56fc53ebaf2af399bf76f5","guid":"d11445b32f56fc53ebaf2af399bf76f5","name":"Aim locator","type":"T"}}},
  {"call":6,"tool":"transform.apply","response":{"ok":true,"result":{"position":[0,100,0],"rotation":[0,0,0],"size":[1000,1000,1000]}}},
  {"call":8,"tool":"scene.update","response":{"ok":true,"result":{"message":"Updated entity","entity":16777219,"guid":"d11445b32f56fc53ebaf2af399bf76f5"}}},
  {"call":9,"tool":"scene.inspect","response":{"ok":true,"result":{"count":3,"selected":1,"materialCount":0,"isolated":false,"shadingMode":2,"view":{"index":0,"single":true,"shading":"solid-isoparms","shadings":["solid-isoparms","isoparms","isoparms","isoparms"],"mode":"object"},"materials":[],"lights":[],"selection":{"scope":"objects","mode":"object","objects":["d11445b32f56fc53ebaf2af399bf76f5"],"components":[]},"objects":[{"id":16777217,"hash":"f51e12770989f4a61cda6de3dff99463","guid":"f51e12770989f4a61cda6de3dff99463","name":"Constrained owner","kind":"G","type":"G","parent":null,"visible":true,"enabled":true,"selected":false,"pos":[0,0,0],"tags":[]},{"id":16777218,"hash":"5b0bc0cd7f5445eb064d64d8cc2eadc5","guid":"5b0bc0cd7f5445eb064d64d8cc2eadc5","name":"Positive X marker","kind":"G","type":"G","parent":"f51e12770989f4a61cda6de3dff99463","visible":true,"enabled":true,"selected":false,"pos":[6.12323e-18,0.1,0],"tags":[]},{"id":16777219,"hash":"d11445b32f56fc53ebaf2af399bf76f5","guid":"d11445b32f56fc53ebaf2af399bf76f5","name":"Aim locator","kind":"T","type":"T","parent":null,"visible":true,"enabled":false,"selected":true,"pos":[0,0.1,0],"tags":[]}],"entities":[{"id":16777217,"guid":"f51e12770989f4a61cda6de3dff99463","name":"Constrained owner","kind":"G"},{"id":16777218,"guid":"5b0bc0cd7f5445eb064d64d8cc2eadc5","name":"Positive X marker","kind":"G"},{"id":16777219,"guid":"d11445b32f56fc53ebaf2af399bf76f5","name":"Aim locator","kind":"T"}],"stats":{"meshes":0,"vertices":0,"triangles":0}}}}
]
```

### 31. CAD generators: target self-cycle rejects before changing reference

**Expected contract:** AGENTS.md Views/selection: reject target and hierarchy cycles before mutation.

**Tools:** `scene.create`, `scene.update`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:1071`, `native/src/editor/frame_ai_tools.cpp:1291`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='target self-cycle rejects before changing reference'
```

**Observed assertion/response:**

```text
scene.update must reject invalid arguments

true !== false

scene.update: invalid arguments mutated scene/history/settings
+ actual - expected

  {
    hash: {
+     length: 439,
+     sha256: '59b2c74925b5fb0fd57b4da8e12574ac3a745d16cc778d5ce3db26c745e9bba6'
-     length: 394,
-     sha256: '937946d7fc956b9ef5b9e1bcfad3d7325017b15a9330a1c24fac1420944baa46'
    },
    history: {
+     historyBytes: 2584,
-     historyBytes: 1931,
      lastRedo: '',
+     lastUndo: 'Update Entity',
-     lastUndo: 'Create Target',
      redoDepth: 0,
+     undoDepth: 2
-     undoDepth: 1
    },
    scene: {
      count: 1,
      entities: [
        {


2 !== 0

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"scene.select","args":{"ids":[]}},
  {"tool":"scene.create","args":{"type":"target","name":"Target"}},
  {"tool":"scene.update","args":{"id":"c978e774dd3fcb78b48bb569ec1b9c06","params":{"object":"c978e774dd3fcb78b48bb569ec1b9c06"}}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `c978e774dd3fcb78b48bb569ec1b9c06` | 2 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":2,"tool":"scene.create","response":{"ok":true,"result":{"id":16777217,"hash":"c978e774dd3fcb78b48bb569ec1b9c06","guid":"c978e774dd3fcb78b48bb569ec1b9c06","name":"Target","type":"T"}}},
  {"call":3,"tool":"scene.update","response":{"ok":true,"result":{"message":"Updated entity","entity":16777217,"guid":"c978e774dd3fcb78b48bb569ec1b9c06"}}}
]
```

### 32. CAD generators: quadPatch tag authoring participates in unified Undo Redo

**Expected contract:** Unified chronological history covers authoring/tag edits. Enabling Quad Patch is one undoable edit and restores the original geometry on Undo.

**Tools:** `shader.quadPatch`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:3247`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='quadPatch tag authoring participates in unified Undo Redo'
```

**Observed assertion/response:**

```text
One accepted edit must create exactly one Undo entry

0 !== 1

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Quad history","vertices":[0,0,0,100,0,0,100,100,0,0,100,0,0,0,100,100,0,100,100,100,100,0,100,100],"indices":[0,2,1,0,3,2,4,5,6,4,6,7,0,1,5,0,5,4,3,7,6,3,6,2,0,4,7,0,7,3,1,2,6,1,6,5]}},
  {"tool":"edit.history","args":{"action":"clear"}},
  {"tool":"shader.quadPatch","args":{"id":"befc77295eaff5028fcee6897168e48c","enabled":true,"cells":24}},
  {"tool":"shader.quadPatch","args":{"id":"befc77295eaff5028fcee6897168e48c"}},
  {"tool":"mesh.inspect","args":{"id":"befc77295eaff5028fcee6897168e48c","topology":true}},
  {"tool":"edit.history","args":{"action":"status"}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `befc77295eaff5028fcee6897168e48c` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":3,"tool":"shader.quadPatch","response":{"ok":true,"result":{"enabled":true,"cells":24,"outCells":0,"outVerts":0}}},
  {"call":4,"tool":"shader.quadPatch","response":{"ok":true,"result":{"enabled":true,"cells":24,"outCells":24,"outVerts":26}}},
  {"call":6,"tool":"edit.history","response":{"ok":true,"result":{"undoDepth":0,"redoDepth":0,"historyBytes":0,"lastUndo":"","lastRedo":""}}}
]
```

### 33. CAD generators: quadPatch rejects negative cell count before tag creation

**Expected contract:** Invalid API numeric domains must reject before mutation; negative cells cannot silently clamp into an authored tag.

**Tools:** `shader.quadPatch`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:3247`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='quadPatch rejects negative cell count before tag creation'
```

**Observed assertion/response:**

```text
shader.quadPatch must reject invalid arguments

true !== false

shader.quadPatch: invalid arguments mutated scene/history/settings
+ actual - expected
... Skipped lines

  {
    hash: {
+     length: 3402,
+     sha256: 'a56632c07efdcce4b79f8ceedf5ca7d9f8b83a0e4cbbab68fd93ae04660dad3e'
-     length: 826,
-     sha256: 'fda60a66638bf6b679a1edf19e00944db5ff1bcade21f99bf80bd92e3d467033'
    },
    history: {
      historyBytes: 1938,
      lastRedo: '',
      lastUndo: 'Create Mesh',
...
          name: 'Quad validation',
+         triangles: 432,
+         vertices: 294
-         triangles: 12,
-         vertices: 24
        }
      ],
      isolated: false,
      lights: [],
      materialCount: 0,
...
            storage: 'buffer',
+           triangles: 432,
+           vertices: 294
-           triangles: 12,
-           vertices: 24
          },
          name: 'Quad validation',
          parent: null,
          pos: [
            0,
...
          tags: [],
+         triangles: 432,
-         triangles: 12,
          type: 'M',
+         vertices: 294,
-         vertices: 24,
          visible: true
        }
      ],
      selected: 1,
      selection: {
...
        meshes: 1,
+       triangles: 432,
+       vertices: 294
-       triangles: 12,
-       vertices: 24
      },
      view: {
        index: 0,
        mode: 'object',
        shading: 'solid-isoparms',


2 !== 0

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Quad validation","vertices":[0,0,0,100,0,0,100,100,0,0,100,0,0,0,100,100,0,100,100,100,100,0,100,100],"indices":[0,2,1,0,3,2,4,5,6,4,6,7,0,1,5,0,5,4,3,7,6,3,6,2,0,4,7,0,7,3,1,2,6,1,6,5]}},
  {"tool":"shader.quadPatch","args":{"id":"13c44f5d36a7c4e5508698deeb3dd835","enabled":true,"cells":-1}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `13c44f5d36a7c4e5508698deeb3dd835` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":2,"tool":"shader.quadPatch","response":{"ok":true,"result":{"enabled":true,"cells":6,"outCells":0,"outVerts":0}}}
]
```

### 34. Tags and morph: tag.set morph participates in unified Undo/Redo

**Expected contract:** AGENTS.md unified history covers UI authoring and tags; one tag creation must be exactly reversible.

**Tools:** `tag.set`, `tag.read`, `edit.history`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:3728`, `native/src/editor/frame_ai_tools.cpp:3693`, `native/src/editor/frame_ai_tools.cpp:2303`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='tag.set morph participates in unified Undo/Redo'
```

**Observed assertion/response:**

```text
one authored tag edit must create one history entry

0 !== 1

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Material and tag fixture","vertices":[0,0,0,100,0,0,0,100,0],"indices":[0,1,2]}},
  {"tool":"edit.history","args":{"action":"clear"}},
  {"tool":"tag.set","args":{"ids":[16777217],"kind":"morph","enabled":true}},
  {"tool":"tag.read","args":{"ids":[16777217],"kind":"morph"}},
  {"tool":"edit.history","args":{"action":"status"}}
]
```

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":2,"tool":"edit.history","response":{"ok":true,"result":{"message":"Cleared history"}}},
  {"call":3,"tool":"tag.set","response":{"ok":true,"result":{"message":"Updated morph tag","entity":16777217,"guid":"7d8f50e3352f1396a61c8d2311d8d79f"}}},
  {"call":4,"tool":"tag.read","response":{"ok":true,"result":{"kind":"morph","items":[{"id":16777217,"present":true,"enabled":true,"poses":0}]}}},
  {"call":5,"tool":"edit.history","response":{"ok":true,"result":{"undoDepth":0,"redoDepth":0,"historyBytes":0,"lastUndo":"","lastRedo":""}}}
]
```

### 35. Tags and morph: tag.set physics participates in unified Undo/Redo

**Expected contract:** AGENTS.md unified history covers UI authoring and tags; one tag creation must be exactly reversible.

**Tools:** `tag.set`, `tag.read`, `edit.history`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:3728`, `native/src/editor/frame_ai_tools.cpp:3693`, `native/src/editor/frame_ai_tools.cpp:2303`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='tag.set physics participates in unified Undo/Redo'
```

**Observed assertion/response:**

```text
one authored tag edit must create one history entry

0 !== 1

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"spline.create","args":{"kind":"arc"}},
  {"tool":"spline.replace","args":{"id":16777217,"data":[[0,1000,0],[1000,1000,0],[2000,1000,0]]}},
  {"tool":"edit.history","args":{"action":"clear"}},
  {"tool":"tag.set","args":{"ids":[16777217],"kind":"physics","enabled":true}},
  {"tool":"tag.read","args":{"ids":[16777217],"kind":"physics"}},
  {"tool":"edit.history","args":{"action":"status"}}
]
```

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":3,"tool":"edit.history","response":{"ok":true,"result":{"message":"Cleared history"}}},
  {"call":4,"tool":"tag.set","response":{"ok":true,"result":{"message":"Updated physics tag","entity":16777217,"guid":"c4664dda11ff604ff6e0283955de79b4"}}},
  {"call":5,"tool":"tag.read","response":{"ok":true,"result":{"kind":"physics","items":[{"id":16777217,"present":true,"enabled":true,"damping":0.985}]}}},
  {"call":6,"tool":"edit.history","response":{"ok":true,"result":{"undoDepth":0,"redoDepth":0,"historyBytes":0,"lastUndo":"","lastRedo":""}}}
]
```

### 36. Tags and morph: tag.set curvature participates in unified Undo/Redo

**Expected contract:** AGENTS.md unified history covers UI authoring and tags; one tag creation must be exactly reversible.

**Tools:** `tag.set`, `tag.read`, `edit.history`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:3728`, `native/src/editor/frame_ai_tools.cpp:3693`, `native/src/editor/frame_ai_tools.cpp:2303`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='tag.set curvature participates in unified Undo/Redo'
```

**Observed assertion/response:**

```text
one authored tag edit must create one history entry

0 !== 1

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Material and tag fixture","vertices":[0,0,0,100,0,0,0,100,0],"indices":[0,1,2]}},
  {"tool":"edit.history","args":{"action":"clear"}},
  {"tool":"tag.set","args":{"ids":[16777217],"kind":"curvature","enabled":true}},
  {"tool":"tag.read","args":{"ids":[16777217],"kind":"curvature"}},
  {"tool":"edit.history","args":{"action":"status"}}
]
```

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":2,"tool":"edit.history","response":{"ok":true,"result":{"message":"Cleared history"}}},
  {"call":3,"tool":"tag.set","response":{"ok":true,"result":{"message":"Updated curvature tag","entity":16777217,"guid":"469992b610c53e7e9c9598d62c167681"}}},
  {"call":4,"tool":"tag.read","response":{"ok":true,"result":{"kind":"curvature","items":[{"id":16777217,"present":true,"angleDeg":10,"retopology":true}]}}},
  {"call":5,"tool":"edit.history","response":{"ok":true,"result":{"undoDepth":0,"redoDepth":0,"historyBytes":0,"lastUndo":"","lastRedo":""}}}
]
```

### 37. Tags and morph: tag.set validates every owner before creating the first tag

**Expected contract:** Invalid arguments must return ok:false without mutating earlier valid owners in the same list.

**Tools:** `tag.set`, `tag.read`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:3728`, `native/src/editor/frame_ai_tools.cpp:3693`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='tag.set validates every owner before creating the first tag'
```

**Observed assertion/response:**

```text
tag.set: invalid arguments mutated scene/history/settings
+ actual - expected
... Skipped lines

  {
    hash: {
+     length: 910,
+     sha256: 'afeb3502b80ef3911cd2687c4ecfea6619b19f3aaa0cc8853fdddd67db7adde1'
-     length: 710,
-     sha256: 'b1f342359dc1eb2592b57db00708f1b3b01ab87a238b941f2c54a7079642d451'
    },
    history: {
      historyBytes: 1947,
      lastRedo: '',
      lastUndo: 'Create Mesh',
...
          selected: true,
+         tags: [
+           {
+             enabled: true,
+             kind: 'morph'
+           }
+         ],
-         tags: [],
          triangles: 1,
          type: 'M',
          vertices: 3,
          visible: true
        }

tag.set: invalid arguments mutated inspected state
+ actual - expected

  {
    items: [
      {
+       enabled: true,
        id: 16777217,
+       poses: 0,
+       present: true
-       present: false
      }
    ],
    kind: 'morph'
  }


2 !== 0

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Material and tag fixture","vertices":[0,0,0,100,0,0,0,100,0],"indices":[0,1,2]}},
  {"tool":"tag.set","args":{"ids":[16777217,999999],"kind":"morph","enabled":true}},
  {"tool":"tag.read","args":{"ids":[16777217],"kind":"morph"}}
]
```

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":2,"tool":"tag.set","response":{"ok":false,"message":"Entity not alive"}},
  {"call":3,"tool":"tag.read","response":{"ok":true,"result":{"kind":"morph","items":[{"id":16777217,"present":true,"enabled":true,"poses":0}]}}}
]
```

### 38. Tags and morph: tag.set physics configuration is observable through tag.read and physics.inspect

**Expected contract:** tag.set registers a params object and promises to configure physics tags; an accepted damping edit must take effect.

**Tools:** `tag.set`, `tag.read`, `physics.inspect`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:3728`, `native/src/editor/frame_ai_tools.cpp:3693`, `native/src/editor/frame_ai_tools.cpp:3893`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='tag.set physics configuration is observable through tag.read and physics.inspect'
```

**Observed assertion/response:**

```text
tag.set params.damping: expected 0.9 +/- 1e-8, actual 0.985
```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"spline.create","args":{"kind":"arc"}},
  {"tool":"spline.replace","args":{"id":16777217,"data":[[0,1000,0],[1000,1000,0],[2000,1000,0]]}},
  {"tool":"tag.set","args":{"ids":[16777217],"kind":"physics","enabled":true,"params":{"damping":0.9}}},
  {"tool":"tag.read","args":{"ids":[16777217],"kind":"physics"}}
]
```

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":3,"tool":"tag.set","response":{"ok":true,"result":{"message":"Updated physics tag","entity":16777217,"guid":"3ed962794811089ceb91940354b19f65"}}},
  {"call":4,"tool":"tag.read","response":{"ok":true,"result":{"kind":"physics","items":[{"id":16777217,"present":true,"enabled":true,"damping":0.985}]}}}
]
```

### 39. Tags and morph: morph.edit addPose restores poses and geometry through Undo/Redo

**Expected contract:** Morph authoring, weight values and evaluated geometry must be restored together by one unified Undo/Redo step.

**Tools:** `morph.edit`, `edit.history`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:3762`, `native/src/editor/frame_ai_tools.cpp:2303`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='morph.edit addPose restores poses and geometry through Undo/Redo'
```

**Observed assertion/response:**

```text
addPose must be a chronological history operation

0 !== 1

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Material and tag fixture","vertices":[0,0,0,100,0,0,0,100,0],"indices":[0,1,2]}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"create"}},
  {"tool":"tag.set","args":{"ids":[16777217],"kind":"morph","enabled":false}},
  {"tool":"mesh.replace","args":{"id":16777217,"vertices":[0,0,100,100,0,100,0,100,100],"indices":[0,1,2]}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"addPose","name":"Lift"}},
  {"tool":"mesh.replace","args":{"id":16777217,"vertices":[200,0,0,300,0,0,200,100,0],"indices":[0,1,2]}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"addPose","name":"Slide"}},
  {"tool":"tag.set","args":{"ids":[16777217],"kind":"morph","enabled":true}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"weights","values":{"Lift":0,"Slide":0}}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"inspect"}},
  {"tool":"edit.history","args":{"action":"clear"}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"addPose","name":"Third"}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"inspect"}},
  {"tool":"mesh.inspect","args":{"id":16777217,"topology":true}},
  {"tool":"edit.history","args":{"action":"status"}}
]
```

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":2,"tool":"morph.edit","response":{"ok":true,"result":{"message":"Attached MorphTag","entity":16777217,"guid":"876f2c86897b9fa5ff77ae372e2f6748"}}},
  {"call":5,"tool":"morph.edit","response":{"ok":true,"result":{"message":"Captured pose Lift","entity":16777217,"guid":"876f2c86897b9fa5ff77ae372e2f6748"}}},
  {"call":7,"tool":"morph.edit","response":{"ok":true,"result":{"message":"Captured pose Slide","entity":16777217,"guid":"876f2c86897b9fa5ff77ae372e2f6748"}}},
  {"call":9,"tool":"morph.edit","response":{"ok":true,"result":{"message":"Updated pose weights","entity":16777217,"guid":"876f2c86897b9fa5ff77ae372e2f6748"}}},
  {"call":10,"tool":"morph.edit","response":{"ok":true,"result":{"present":true,"enabled":true,"domain":"polygon","mode":"Modelling","hasReference":true,"poses":[{"id":"pose_1","name":"Lift","weight":0},{"id":"pose_2","name":"Slide","weight":0}]}}},
  {"call":11,"tool":"edit.history","response":{"ok":true,"result":{"message":"Cleared history"}}},
  {"call":12,"tool":"morph.edit","response":{"ok":true,"result":{"message":"Captured pose Third","entity":16777217,"guid":"876f2c86897b9fa5ff77ae372e2f6748"}}},
  {"call":13,"tool":"morph.edit","response":{"ok":true,"result":{"present":true,"enabled":true,"domain":"polygon","mode":"Modelling","hasReference":true,"poses":[{"id":"pose_1","name":"Lift","weight":0},{"id":"pose_2","name":"Slide","weight":0},{"id":"pose_3","name":"Third","weight":0}]}}},
  {"call":15,"tool":"edit.history","response":{"ok":true,"result":{"undoDepth":0,"redoDepth":0,"historyBytes":0,"lastUndo":"","lastRedo":""}}}
]
```

### 40. Tags and morph: morph.edit rename restores poses and geometry through Undo/Redo

**Expected contract:** Morph authoring, weight values and evaluated geometry must be restored together by one unified Undo/Redo step.

**Tools:** `morph.edit`, `edit.history`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:3762`, `native/src/editor/frame_ai_tools.cpp:2303`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='morph.edit rename restores poses and geometry through Undo/Redo'
```

**Observed assertion/response:**

```text
rename must be a chronological history operation

0 !== 1

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Material and tag fixture","vertices":[0,0,0,100,0,0,0,100,0],"indices":[0,1,2]}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"create"}},
  {"tool":"tag.set","args":{"ids":[16777217],"kind":"morph","enabled":false}},
  {"tool":"mesh.replace","args":{"id":16777217,"vertices":[0,0,100,100,0,100,0,100,100],"indices":[0,1,2]}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"addPose","name":"Lift"}},
  {"tool":"mesh.replace","args":{"id":16777217,"vertices":[200,0,0,300,0,0,200,100,0],"indices":[0,1,2]}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"addPose","name":"Slide"}},
  {"tool":"tag.set","args":{"ids":[16777217],"kind":"morph","enabled":true}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"weights","values":{"Lift":0,"Slide":0}}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"inspect"}},
  {"tool":"edit.history","args":{"action":"clear"}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"rename","pose":"Lift","name":"Raised"}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"inspect"}},
  {"tool":"mesh.inspect","args":{"id":16777217,"topology":true}},
  {"tool":"edit.history","args":{"action":"status"}}
]
```

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":2,"tool":"morph.edit","response":{"ok":true,"result":{"message":"Attached MorphTag","entity":16777217,"guid":"fde1a727a700f98b67fd4d01e3171e3f"}}},
  {"call":5,"tool":"morph.edit","response":{"ok":true,"result":{"message":"Captured pose Lift","entity":16777217,"guid":"fde1a727a700f98b67fd4d01e3171e3f"}}},
  {"call":7,"tool":"morph.edit","response":{"ok":true,"result":{"message":"Captured pose Slide","entity":16777217,"guid":"fde1a727a700f98b67fd4d01e3171e3f"}}},
  {"call":9,"tool":"morph.edit","response":{"ok":true,"result":{"message":"Updated pose weights","entity":16777217,"guid":"fde1a727a700f98b67fd4d01e3171e3f"}}},
  {"call":10,"tool":"morph.edit","response":{"ok":true,"result":{"present":true,"enabled":true,"domain":"polygon","mode":"Modelling","hasReference":true,"poses":[{"id":"pose_1","name":"Lift","weight":0},{"id":"pose_2","name":"Slide","weight":0}]}}},
  {"call":11,"tool":"edit.history","response":{"ok":true,"result":{"message":"Cleared history"}}},
  {"call":12,"tool":"morph.edit","response":{"ok":true,"result":{"message":"Renamed pose","entity":16777217,"guid":"fde1a727a700f98b67fd4d01e3171e3f"}}},
  {"call":13,"tool":"morph.edit","response":{"ok":true,"result":{"present":true,"enabled":true,"domain":"polygon","mode":"Modelling","hasReference":true,"poses":[{"id":"pose_1","name":"Raised","weight":0},{"id":"pose_2","name":"Slide","weight":0}]}}},
  {"call":15,"tool":"edit.history","response":{"ok":true,"result":{"undoDepth":0,"redoDepth":0,"historyBytes":0,"lastUndo":"","lastRedo":""}}}
]
```

### 41. Tags and morph: morph.edit weights restores poses and geometry through Undo/Redo

**Expected contract:** Morph authoring, weight values and evaluated geometry must be restored together by one unified Undo/Redo step.

**Tools:** `morph.edit`, `edit.history`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:3762`, `native/src/editor/frame_ai_tools.cpp:2303`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='morph.edit weights restores poses and geometry through Undo/Redo'
```

**Observed assertion/response:**

```text
weights must be a chronological history operation

0 !== 1

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Material and tag fixture","vertices":[0,0,0,100,0,0,0,100,0],"indices":[0,1,2]}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"create"}},
  {"tool":"tag.set","args":{"ids":[16777217],"kind":"morph","enabled":false}},
  {"tool":"mesh.replace","args":{"id":16777217,"vertices":[0,0,100,100,0,100,0,100,100],"indices":[0,1,2]}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"addPose","name":"Lift"}},
  {"tool":"mesh.replace","args":{"id":16777217,"vertices":[200,0,0,300,0,0,200,100,0],"indices":[0,1,2]}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"addPose","name":"Slide"}},
  {"tool":"tag.set","args":{"ids":[16777217],"kind":"morph","enabled":true}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"weights","values":{"Lift":0,"Slide":0}}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"inspect"}},
  {"tool":"edit.history","args":{"action":"clear"}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"weights","values":{"Lift":50,"Slide":25}}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"inspect"}},
  {"tool":"mesh.inspect","args":{"id":16777217,"topology":true}},
  {"tool":"edit.history","args":{"action":"status"}}
]
```

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":2,"tool":"morph.edit","response":{"ok":true,"result":{"message":"Attached MorphTag","entity":16777217,"guid":"6a28ad5e95de61390ceb41eb64b3eede"}}},
  {"call":5,"tool":"morph.edit","response":{"ok":true,"result":{"message":"Captured pose Lift","entity":16777217,"guid":"6a28ad5e95de61390ceb41eb64b3eede"}}},
  {"call":7,"tool":"morph.edit","response":{"ok":true,"result":{"message":"Captured pose Slide","entity":16777217,"guid":"6a28ad5e95de61390ceb41eb64b3eede"}}},
  {"call":9,"tool":"morph.edit","response":{"ok":true,"result":{"message":"Updated pose weights","entity":16777217,"guid":"6a28ad5e95de61390ceb41eb64b3eede"}}},
  {"call":10,"tool":"morph.edit","response":{"ok":true,"result":{"present":true,"enabled":true,"domain":"polygon","mode":"Modelling","hasReference":true,"poses":[{"id":"pose_1","name":"Lift","weight":0},{"id":"pose_2","name":"Slide","weight":0}]}}},
  {"call":11,"tool":"edit.history","response":{"ok":true,"result":{"message":"Cleared history"}}},
  {"call":12,"tool":"morph.edit","response":{"ok":true,"result":{"message":"Updated pose weights","entity":16777217,"guid":"6a28ad5e95de61390ceb41eb64b3eede"}}},
  {"call":13,"tool":"morph.edit","response":{"ok":true,"result":{"present":true,"enabled":true,"domain":"polygon","mode":"Modelling","hasReference":true,"poses":[{"id":"pose_1","name":"Lift","weight":50},{"id":"pose_2","name":"Slide","weight":25}]}}},
  {"call":15,"tool":"edit.history","response":{"ok":true,"result":{"undoDepth":0,"redoDepth":0,"historyBytes":0,"lastUndo":"","lastRedo":""}}}
]
```

### 42. Tags and morph: morph.edit rejects an unknown mode atomically

**Expected contract:** The documented Morph modes are Solve, Edit and Modelling; unknown enum values must not silently select Solve.

**Tools:** `morph.edit`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:3762`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='morph.edit rejects an unknown mode atomically'
```

**Observed assertion/response:**

```text
morph.edit must reject invalid arguments

true !== false

morph.edit: invalid arguments mutated scene/history/settings
+ actual - expected

  {
    hash: {
+     length: 1220,
+     sha256: '580eceef2eb372a9d80444c3d37760aaa9bddfe257f3c30d326da964178d25fc'
-     length: 1226,
-     sha256: '39926cdcb5441d098c2b6879b1fcd6d1379e15ed1bdcede84f7f856426bb599f'
    },
    history: {
      historyBytes: 2931,
      lastRedo: '',
      lastUndo: 'Replace Mesh',

morph.edit: invalid arguments mutated inspected state
+ actual - expected

  {
    domain: 'polygon',
    enabled: true,
    hasReference: true,
+   mode: 'Solve',
-   mode: 'Modelling',
    poses: [
      {
        id: 'pose_1',
        name: 'Lift',
        weight: 0


3 !== 0

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Material and tag fixture","vertices":[0,0,0,100,0,0,0,100,0],"indices":[0,1,2]}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"create"}},
  {"tool":"tag.set","args":{"ids":[16777217],"kind":"morph","enabled":false}},
  {"tool":"mesh.replace","args":{"id":16777217,"vertices":[0,0,100,100,0,100,0,100,100],"indices":[0,1,2]}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"addPose","name":"Lift"}},
  {"tool":"mesh.replace","args":{"id":16777217,"vertices":[200,0,0,300,0,0,200,100,0],"indices":[0,1,2]}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"addPose","name":"Slide"}},
  {"tool":"tag.set","args":{"ids":[16777217],"kind":"morph","enabled":true}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"weights","values":{"Lift":0,"Slide":0}}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"inspect"}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"mode","mode":"invalid-mode"}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"inspect"}}
]
```

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":2,"tool":"morph.edit","response":{"ok":true,"result":{"message":"Attached MorphTag","entity":16777217,"guid":"5a9119c9d41e6597a2bb380c000fd09f"}}},
  {"call":5,"tool":"morph.edit","response":{"ok":true,"result":{"message":"Captured pose Lift","entity":16777217,"guid":"5a9119c9d41e6597a2bb380c000fd09f"}}},
  {"call":7,"tool":"morph.edit","response":{"ok":true,"result":{"message":"Captured pose Slide","entity":16777217,"guid":"5a9119c9d41e6597a2bb380c000fd09f"}}},
  {"call":9,"tool":"morph.edit","response":{"ok":true,"result":{"message":"Updated pose weights","entity":16777217,"guid":"5a9119c9d41e6597a2bb380c000fd09f"}}},
  {"call":10,"tool":"morph.edit","response":{"ok":true,"result":{"present":true,"enabled":true,"domain":"polygon","mode":"Modelling","hasReference":true,"poses":[{"id":"pose_1","name":"Lift","weight":0},{"id":"pose_2","name":"Slide","weight":0}]}}},
  {"call":11,"tool":"morph.edit","response":{"ok":true,"result":{"message":"Updated Morph mode","entity":16777217,"guid":"5a9119c9d41e6597a2bb380c000fd09f"}}},
  {"call":12,"tool":"morph.edit","response":{"ok":true,"result":{"present":true,"enabled":true,"domain":"polygon","mode":"Solve","hasReference":true,"poses":[{"id":"pose_1","name":"Lift","weight":0},{"id":"pose_2","name":"Slide","weight":0}]}}}
]
```

### 43. Tags and morph: morph.edit rejects nonnumeric pose weights atomically

**Expected contract:** The values object represents finite numeric pose weights; malformed values must be rejected before evaluation.

**Tools:** `morph.edit`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:3762`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='morph.edit rejects nonnumeric pose weights atomically'
```

**Observed assertion/response:**

```text
morph.edit must reject invalid arguments

true !== false


1 !== 0

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Material and tag fixture","vertices":[0,0,0,100,0,0,0,100,0],"indices":[0,1,2]}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"create"}},
  {"tool":"tag.set","args":{"ids":[16777217],"kind":"morph","enabled":false}},
  {"tool":"mesh.replace","args":{"id":16777217,"vertices":[0,0,100,100,0,100,0,100,100],"indices":[0,1,2]}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"addPose","name":"Lift"}},
  {"tool":"mesh.replace","args":{"id":16777217,"vertices":[200,0,0,300,0,0,200,100,0],"indices":[0,1,2]}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"addPose","name":"Slide"}},
  {"tool":"tag.set","args":{"ids":[16777217],"kind":"morph","enabled":true}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"weights","values":{"Lift":0,"Slide":0}}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"inspect"}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"weights","values":{"Lift":"invalid-weight"}}},
  {"tool":"morph.edit","args":{"id":16777217,"action":"inspect"}}
]
```

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":2,"tool":"morph.edit","response":{"ok":true,"result":{"message":"Attached MorphTag","entity":16777217,"guid":"19d5f996677ba8dac5aad418024e97aa"}}},
  {"call":5,"tool":"morph.edit","response":{"ok":true,"result":{"message":"Captured pose Lift","entity":16777217,"guid":"19d5f996677ba8dac5aad418024e97aa"}}},
  {"call":7,"tool":"morph.edit","response":{"ok":true,"result":{"message":"Captured pose Slide","entity":16777217,"guid":"19d5f996677ba8dac5aad418024e97aa"}}},
  {"call":9,"tool":"morph.edit","response":{"ok":true,"result":{"message":"Updated pose weights","entity":16777217,"guid":"19d5f996677ba8dac5aad418024e97aa"}}},
  {"call":10,"tool":"morph.edit","response":{"ok":true,"result":{"present":true,"enabled":true,"domain":"polygon","mode":"Modelling","hasReference":true,"poses":[{"id":"pose_1","name":"Lift","weight":0},{"id":"pose_2","name":"Slide","weight":0}]}}},
  {"call":11,"tool":"morph.edit","response":{"ok":true,"result":{"message":"Updated pose weights","entity":16777217,"guid":"19d5f996677ba8dac5aad418024e97aa"}}},
  {"call":12,"tool":"morph.edit","response":{"ok":true,"result":{"present":true,"enabled":true,"domain":"polygon","mode":"Modelling","hasReference":true,"poses":[{"id":"pose_1","name":"Lift","weight":0},{"id":"pose_2","name":"Slide","weight":0}]}}}
]
```

### 44. Physics: physics.reset restores the rest cage after actual dynamics

**Expected contract:** physics.reset is registered as resetting XPBD particles back to the rest spline cage, rather than adopting the deformed cage as a new rest state.

**Tools:** `physics.reset`, `physics.setMasses`, `physics.step`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:3916`, `native/src/editor/frame_ai_tools.cpp:3928`, `native/src/editor/frame_ai_tools.cpp:3983`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='physics.reset restores the rest cage after actual dynamics'
```

**Observed assertion/response:**

```text
reset must return particles to their original rest cage
+ actual - expected
... Skipped lines

  {
    v1: [
      0,
      1000,
      0
...
      1000,
+     996.076,
-     1000,
      0
    ],
    v5: [
      2000,
+     996.076,
-     1000,
      0
    ]
  }

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"spline.create","args":{"kind":"arc"}},
  {"tool":"spline.replace","args":{"id":16777217,"data":[[0,1000,0],[1000,1000,0],[2000,1000,0]]}},
  {"tool":"physics.configure","args":{"id":16777217,"enabled":true,"gravity":[0,-9.81,0],"stiffness":0,"bendStiffness":0,"followStiffness":0}},
  {"tool":"physics.setMasses","args":{"id":16777217,"replace":true,"masses":{"0":0,"1":1,"2":1}}},
  {"tool":"physics.step","args":{"id":16777217,"steps":1,"dt":0.02}},
  {"tool":"physics.reset","args":{"id":16777217}},
  {"tool":"spline.inspect","args":{"id":16777217}}
]
```

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":4,"tool":"physics.setMasses","response":{"ok":true,"result":{"message":"Updated physics masses","entity":16777217,"guid":"13698d21b165e8d95cb7a9c1dc72224e"}}},
  {"call":5,"tool":"physics.step","response":{"ok":true,"result":{"steps":0}}},
  {"call":6,"tool":"physics.reset","response":{"ok":true,"result":{"message":"Physics reset to rest cage","entity":16777217,"guid":"13698d21b165e8d95cb7a9c1dc72224e"}}},
  {"call":7,"tool":"spline.inspect","response":{"ok":true,"result":{"owner":"13698d21b165e8d95cb7a9c1dc72224e","id":"13698d21b165e8d95cb7a9c1dc72224e","editable":true,"vertices":3,"segments":2,"cells":0,"isSurfacePatch":false,"subdiv":6,"data":{"vertices":{"v1":[0,1000,0],"v2":[1000,996.076,0],"v5":[2000,996.076,0]},"segments":{"s3":{"a":"v1","b":"v2","ha":[0,0,0],"hb":[0,0,0]},"s6":{"a":"v2","b":"v5","ha":[0,0,0],"hb":[0,0,0]}},"sequences":[{"id":"q4","closed":false,"first":"v1","segments":["s3","s6"]}]}}}}
]
```

### 45. Physics: physics.step reports the number of steps that actually moved a spline

**Expected contract:** A completed physics step that changes the cage is a successful step even when no polygon surface was rebuilt.

**Tools:** `physics.step`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:3983`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='physics.step reports the number of steps that actually moved a spline'
```

**Observed assertion/response:**

```text
one successful dynamic step must be reported

0 !== 1

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"spline.create","args":{"kind":"arc"}},
  {"tool":"spline.replace","args":{"id":16777217,"data":[[0,1000,0],[1000,1000,0],[2000,1000,0]]}},
  {"tool":"physics.configure","args":{"id":16777217,"enabled":true,"gravity":[0,-9.81,0],"stiffness":0,"bendStiffness":0,"followStiffness":0}},
  {"tool":"physics.step","args":{"id":16777217,"steps":1,"dt":0.02}},
  {"tool":"spline.inspect","args":{"id":16777217}}
]
```

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":4,"tool":"physics.step","response":{"ok":true,"result":{"steps":0}}},
  {"call":5,"tool":"spline.inspect","response":{"ok":true,"result":{"owner":"238038af9351fe9bc39033838e2d7496","id":"238038af9351fe9bc39033838e2d7496","editable":true,"vertices":3,"segments":2,"cells":0,"isSurfacePatch":false,"subdiv":6,"data":{"vertices":{"v1":[0,1000,0],"v2":[1000,996.076,0],"v5":[2000,996.076,0]},"segments":{"s3":{"a":"v1","b":"v2","ha":[0,0,0],"hb":[0,0,0]},"s6":{"a":"v2","b":"v5","ha":[0,0,0],"hb":[0,0,0]}},"sequences":[{"id":"q4","closed":false,"first":"v1","segments":["s3","s6"]}]}}}}
]
```

### 46. Physics: invalid default mass cannot create a physics tag as a side effect

**Expected contract:** CommandBus validation must precede every mutation, including implicit tag creation.

**Tools:** `physics.setMasses`, `tag.read`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:3928`, `native/src/editor/frame_ai_tools.cpp:3693`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='invalid default mass cannot create a physics tag as a side effect'
```

**Observed assertion/response:**

```text
physics.setMasses: invalid arguments mutated scene/history/settings
+ actual - expected
... Skipped lines

  {
    hash: {
+     length: 852,
+     sha256: '01cf8907bc5d9e4979e6bc57a22c73cf661cd4362234f1f2c7dd71b56ba5b97f'
-     length: 522,
-     sha256: '66fcc74d2321fd53495db4fb82439f68a2cb5d977e70a4893ea6544c0f370d6a'
    },
    history: {
      historyBytes: 6436,
      lastRedo: '',
      lastUndo: 'Edit Spline',
...
          },
+         tags: [
+           {
+             enabled: false,
+             kind: 'physics'
+           }
+         ],
-         tags: [],
          type: 'P',
          visible: true
        }
      ],
      selected: 1,

physics.setMasses: invalid arguments mutated inspected state
+ actual - expected

  {
    items: [
      {
+       damping: 0.985,
+       enabled: false,
        id: 16777217,
+       present: true
-       present: false
      }
    ],
    kind: 'physics'
  }


2 !== 0

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"spline.create","args":{"kind":"arc"}},
  {"tool":"spline.replace","args":{"id":16777217,"data":[[0,1000,0],[1000,1000,0],[2000,1000,0]]}},
  {"tool":"physics.setMasses","args":{"id":16777217,"defaultMass":-1}},
  {"tool":"tag.read","args":{"ids":[16777217],"kind":"physics"}}
]
```

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":3,"tool":"physics.setMasses","response":{"ok":false,"message":"defaultMass must be > 0"}},
  {"call":4,"tool":"tag.read","response":{"ok":true,"result":{"kind":"physics","items":[{"id":16777217,"present":true,"enabled":false,"damping":0.985}]}}}
]
```

### 47. Physics: negative per-vertex mass is rejected without clearing the pin map

**Expected contract:** Per-vertex masses must be finite and nonnegative; validating replacement data must occur before clearing existing masses.

**Tools:** `physics.setMasses`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:3928`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='negative per-vertex mass is rejected without clearing the pin map'
```

**Observed assertion/response:**

```text
physics.setMasses must reject invalid arguments

true !== false

physics.setMasses: invalid arguments mutated scene/history/settings
+ actual - expected

  {
    hash: {
+     length: 832,
+     sha256: '76dab515ff23998b1347b6b7ab79a55d5aeb11db6e96f121cdfb126380d88d34'
-     length: 847,
-     sha256: 'dbe0fd7b66d00432a619644df65fdf4be654be5a883357fafe161b33ae8ff932'
    },
    history: {
      historyBytes: 6436,
      lastRedo: '',
      lastUndo: 'Edit Spline',


2 !== 0

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"spline.create","args":{"kind":"arc"}},
  {"tool":"spline.replace","args":{"id":16777217,"data":[[0,1000,0],[1000,1000,0],[2000,1000,0]]}},
  {"tool":"physics.configure","args":{"id":16777217,"enabled":true,"gravity":[0,-9.81,0],"stiffness":0,"bendStiffness":0,"followStiffness":0}},
  {"tool":"physics.setMasses","args":{"id":16777217,"replace":true,"masses":{"0":0,"1":1,"2":1}}},
  {"tool":"physics.setMasses","args":{"id":16777217,"replace":true,"masses":{"0":-1}}}
]
```

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":4,"tool":"physics.setMasses","response":{"ok":true,"result":{"message":"Updated physics masses","entity":16777217,"guid":"99be2dfc5b4dab7ea1ac4d37e6c3d296"}}},
  {"call":5,"tool":"physics.setMasses","response":{"ok":true,"result":{"message":"Updated physics masses","entity":16777217,"guid":"99be2dfc5b4dab7ea1ac4d37e6c3d296"}}}
]
```

### 48. Materials: material.texture identical asset assignment creates no Undo entry

**Expected contract:** AGENTS.md explicitly states self/identical texture drops are no-ops; unchanged authoring creates no history.

**Tools:** `material.texture`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:3625`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='material.texture identical asset assignment creates no Undo entry'
```

**Observed assertion/response:**

```text
identical binding is a no-op

1 !== 0

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"scene.inspect","args":{}},
  {"tool":"material.create","args":{"name":"Default"}},
  {"tool":"material.create","args":{"name":"Paint","params":{"h":190,"s":75,"l":45,"rough":30,"metal":20}}},
  {"tool":"material.texture","args":{"material":"25fa23d2127a1531bc005463962ae304","slot":"baseColor","base64":"iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAAC0lEQVR4nGP4DwQACfsD/fteaysAAAAASUVORK5CYII=","name":"same.png"}},
  {"tool":"material.texture","args":{"material":"25fa23d2127a1531bc005463962ae304","slot":"baseColor"}},
  {"tool":"edit.history","args":{"action":"clear"}},
  {"tool":"material.texture","args":{"material":"25fa23d2127a1531bc005463962ae304","slot":"baseColor","asset":"0"}},
  {"tool":"material.texture","args":{"material":"25fa23d2127a1531bc005463962ae304","slot":"baseColor"}},
  {"tool":"edit.history","args":{"action":"status"}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `25fa23d2127a1531bc005463962ae304` | 3 | `response.result.uid` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":4,"tool":"material.texture","response":{"ok":true,"result":{"message":"Assigned texture to slot basecolor"}}},
  {"call":5,"tool":"material.texture","response":{"ok":true,"result":{"materialId":1,"slot":"basecolor","assetId":0}}},
  {"call":7,"tool":"material.texture","response":{"ok":true,"result":{"message":"Assigned texture asset"}}},
  {"call":8,"tool":"material.texture","response":{"ok":true,"result":{"materialId":1,"slot":"basecolor","assetId":0}}},
  {"call":9,"tool":"edit.history","response":{"ok":true,"result":{"undoDepth":1,"redoDepth":0,"historyBytes":797,"lastUndo":"Edit Material","lastRedo":""}}}
]
```

### 49. Materials: material.texture retains the original embedded image bytes in scene authoring

**Expected contract:** AGENTS.md texture persistence keeps original encoded bytes. material.texture base64 must retain its payload in authored HASH data.

**Tools:** `material.texture`, `scene.share`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:3625`, `native/src/editor/frame_ai_tools.cpp:2287`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='material.texture retains the original embedded image bytes in scene authoring'
```

**Observed assertion/response:**

```text
embedded image payload must be retained, not just its filename
```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Material and tag fixture","vertices":[0,0,0,100,0,0,0,100,0],"indices":[0,1,2]}},
  {"tool":"scene.inspect","args":{}},
  {"tool":"material.create","args":{"name":"Default"}},
  {"tool":"material.create","args":{"name":"Paint","params":{"h":190,"s":75,"l":45,"rough":30,"metal":20}}},
  {"tool":"material.assign","args":{"id":16777217,"material":"5c8cd5a857e15135babae9daa485e94b"}},
  {"tool":"material.texture","args":{"material":"5c8cd5a857e15135babae9daa485e94b","slot":"baseColor","base64":"iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAAC0lEQVR4nGP4DwQACfsD/fteaysAAAAASUVORK5CYII=","name":"pixel.png"}},
  {"tool":"scene.share","args":{}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `5c8cd5a857e15135babae9daa485e94b` | 4 | `response.result.uid` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":6,"tool":"material.texture","response":{"ok":true,"result":{"message":"Assigned texture to slot basecolor"}}},
  {"call":7,"tool":"scene.share","response":{"ok":true,"result":{"url":"https://frame.app/#scene=v1.H4sIAAAAAAAA_2NmSGYNvryuTt1mfeYGEa3dT6exMEAAIxCzMOxYUhobzHl14lJj0cLnb4ryBYCiIHCyapPcl1UF18xDf20LYb63jIFhzYd1Lw7cMI49MItFMUn9_kYmoCoQYGLiYHhwS6320aTPq2Urf_prrm9_7ggUBwEuFnb2stSi4sz8PDYgFwg-2LOzphUl5qZC-QwM7Kwl-SWJOVB-ngM7Z25iSWpRZmJOMScDO4Ph2ezdtu8sbf7-2x4kkx8hyAlUBAIFmRWpOXoFeeksDCVTVP-pylhNnNbdFvC35pw_zA8FweEHdLPF_u6Z8Mg75W5wDjvDz_nrrrJGid-vu5GedSBq6TZ2oCoQcElNSyzNKWFj3BEnsE9gnk_Jplgl_237YxeYASVBQL6bA0gCwf_kA1w2sg0sQg7PFzMzMn0yYDBWF_I6fIC9WoGRxX6BCU_NBnaGr7OcJRYAFbMz_J3uu2_B9p-m2W6hG36fn7aLFSgKAgGJmXlA6_aEfb66tXjRvOWHBab2auWtcQZKgQCSdQyNzC_5HIQ82B1fsJlz8LKXBezjnOLGzmRx5GKjekisypS2Rv5vDkwcdQ6ZEj8S-BkWJvDvB9nNwti08bhv86faJym-3euf9zEcUAeKggDCcG0OPvsFs3W_lZ9vcb-nWd5cLPGCh4HXg9W2ASjLwpB-MeX2Rcavp3g3rr1o_erddwWgKAhEtJgd_sSz__56ldsM8wVuucf0XF0R_jDQdNeul7eWtL70ZmfISNTiYP5z49qzlW53uD0XhksAdYGALzRmFRLzUhRKEtMV0jIrSkqLUlkY7h5Pl5_RYPpqFtvFj2V1nLdgcYhuNguDv_TXedO52SXbN5iLa0r1HISpTBVY913SZf6n82sOCS_2VnzMyiC02fnpDO-cN2zRv2fJXJLTUAGqwgQnnIAEEoDwmRl2vE5Zlv4s9-a9pkPP_ORzfXiAojAAyjug9A8A2EYQS14DAAA","length":1023}}}
]
```

### 50. UV: uv.inspect recognizes one continuous island across a shared geometric and UV edge

**Expected contract:** UV islands are connected regions with continuous corner coordinates; shading/UV aliases must not split a continuous island.

**Tools:** `uv.set`, `uv.inspect`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:4329`, `native/src/editor/frame_ai_tools.cpp:4232`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='uv.inspect recognizes one continuous island across a shared geometric and UV edge'
```

**Observed assertion/response:**

```text
continuous UV edge joins both triangles into one UV island

2 !== 1

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Material and tag fixture","vertices":[0,0,0,100,0,0,100,100,0,0,100,0],"indices":[0,1,2,0,2,3]}},
  {"tool":"uv.set","args":{"id":16777217,"triangles":[[[0,0],[1,0],[1,1]],[[0,0],[1,1],[0,1]]]}},
  {"tool":"uv.inspect","args":{"id":16777217,"includeTriangles":true}}
]
```

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":2,"tool":"uv.set","response":{"ok":true,"result":{"hasUV":true,"domain":"mesh","triangleCount":2}}},
  {"call":3,"tool":"uv.inspect","response":{"ok":true,"result":{"id":"52c0f5a964c94cef7d366c1c1b7f81a7","hasUV":true,"hasAuthoredUv":true,"uvArea":1,"coverage":1,"islandCount":2,"islands":2,"flippedCount":0,"flippedTris":0,"triangleCount":2,"hasCustomUvProjection":false,"triangles":[{"face":0,"uv":[[0,0],[1,0],[1,1]]},{"face":1,"uv":[[0,0],[1,1],[0,1]]}]}}}
]
```

### 51. Curves and animation: Curves axis assignment is inspectable

**Expected contract:** curves.view declares axes, and AGENTS.md Animation and Morph requires inspectable dependency views with selectable axes.

**Tools:** `curves.view`, `curves.inspect`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:4218`, `native/src/editor/frame_ai_tools.cpp:4207`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='Curves axis assignment is inspectable'
```

**Observed assertion/response:**

```text
Curves must retain and report the requested dependency axes
+ actual - expected

+ undefined
- [
-   2,
-   0,
-   1
- ]

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Diagnostic triangle","vertices":[0,0,0,100,0,0,0,100,0],"indices":[0,1,2]}},
  {"tool":"animation.key","args":{"id":"ea7209050bb386155231e2cbbc51344f","path":"position","frame":0,"value":[0,0,0],"interpolation":"linear"}},
  {"tool":"animation.key","args":{"id":"ea7209050bb386155231e2cbbc51344f","path":"position","frame":60,"value":[1000,2000,3000],"interpolation":"linear"}},
  {"tool":"curves.view","args":{"open":true,"mode":"3d","axes":[2,0,1],"fit":true}},
  {"tool":"curves.inspect","args":{}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `ea7209050bb386155231e2cbbc51344f` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":4,"tool":"curves.view","response":{"ok":true,"result":{"open":true,"mode":"3d"}}},
  {"call":5,"tool":"curves.inspect","response":{"ok":true,"result":{"open":true,"visible":true,"mode":"3d","tracks":3}}}
]
```

### 52. Curves and animation: Curves reject invalid dependency mode atomically

**Expected contract:** Dependency modes are time/2d/3d and axes are distinct valid channel indices; validation precedes view-state mutation.

**Tools:** `curves.view`, `curves.inspect`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:4218`, `native/src/editor/frame_ai_tools.cpp:4207`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='Curves reject invalid dependency mode atomically'
```

**Observed assertion/response:**

```text
curves.view must reject invalid arguments

true !== false

curves.view: invalid arguments mutated inspected state
+ actual - expected

  {
+   mode: 'four-dimensional',
+   open: true,
-   mode: '1d',
-   open: false,
    tracks: 3,
+   visible: true
-   visible: false
  }


2 !== 0

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Diagnostic triangle","vertices":[0,0,0,100,0,0,0,100,0],"indices":[0,1,2]}},
  {"tool":"animation.key","args":{"id":"2bb87ada0d11507bee1e26a8472de02c","path":"position","frame":0,"value":[0,0,0],"interpolation":"linear"}},
  {"tool":"animation.key","args":{"id":"2bb87ada0d11507bee1e26a8472de02c","path":"position","frame":60,"value":[1000,2000,3000],"interpolation":"linear"}},
  {"tool":"curves.view","args":{"open":true,"mode":"four-dimensional"}},
  {"tool":"curves.inspect","args":{}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `2bb87ada0d11507bee1e26a8472de02c` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":4,"tool":"curves.view","response":{"ok":true,"result":{"open":true,"mode":"four-dimensional"}}},
  {"call":5,"tool":"curves.inspect","response":{"ok":true,"result":{"open":true,"visible":true,"mode":"four-dimensional","tracks":3}}}
]
```

### 53. Curves and animation: Curves reject duplicate dependency axes atomically

**Expected contract:** Dependency modes are time/2d/3d and axes are distinct valid channel indices; validation precedes view-state mutation.

**Tools:** `curves.view`, `curves.inspect`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:4218`, `native/src/editor/frame_ai_tools.cpp:4207`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='Curves reject duplicate dependency axes atomically'
```

**Observed assertion/response:**

```text
curves.view must reject invalid arguments

true !== false

curves.view: invalid arguments mutated inspected state
+ actual - expected

  {
+   mode: '3d',
+   open: true,
-   mode: '1d',
-   open: false,
    tracks: 3,
+   visible: true
-   visible: false
  }


2 !== 0

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Diagnostic triangle","vertices":[0,0,0,100,0,0,0,100,0],"indices":[0,1,2]}},
  {"tool":"animation.key","args":{"id":"7eaf30fe3a87efc8f6217657797df5cc","path":"position","frame":0,"value":[0,0,0],"interpolation":"linear"}},
  {"tool":"animation.key","args":{"id":"7eaf30fe3a87efc8f6217657797df5cc","path":"position","frame":60,"value":[1000,2000,3000],"interpolation":"linear"}},
  {"tool":"curves.view","args":{"open":true,"mode":"3d","axes":[0,0,1]}},
  {"tool":"curves.inspect","args":{}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `7eaf30fe3a87efc8f6217657797df5cc` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":4,"tool":"curves.view","response":{"ok":true,"result":{"open":true,"mode":"3d"}}},
  {"call":5,"tool":"curves.inspect","response":{"ok":true,"result":{"open":true,"visible":true,"mode":"3d","tracks":3}}}
]
```

### 54. Curves and animation: Curves reject out-of-range dependency axes atomically

**Expected contract:** Dependency modes are time/2d/3d and axes are distinct valid channel indices; validation precedes view-state mutation.

**Tools:** `curves.view`, `curves.inspect`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:4218`, `native/src/editor/frame_ai_tools.cpp:4207`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='Curves reject out-of-range dependency axes atomically'
```

**Observed assertion/response:**

```text
curves.view must reject invalid arguments

true !== false

curves.view: invalid arguments mutated inspected state
+ actual - expected

  {
+   mode: '3d',
+   open: true,
-   mode: '1d',
-   open: false,
    tracks: 3,
+   visible: true
-   visible: false
  }


2 !== 0

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Diagnostic triangle","vertices":[0,0,0,100,0,0,0,100,0],"indices":[0,1,2]}},
  {"tool":"animation.key","args":{"id":"7df1efdf07aebd9ea4bf1efa3bd92e68","path":"position","frame":0,"value":[0,0,0],"interpolation":"linear"}},
  {"tool":"animation.key","args":{"id":"7df1efdf07aebd9ea4bf1efa3bd92e68","path":"position","frame":60,"value":[1000,2000,3000],"interpolation":"linear"}},
  {"tool":"curves.view","args":{"open":true,"mode":"3d","axes":[0,1,99]}},
  {"tool":"curves.inspect","args":{}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `7df1efdf07aebd9ea4bf1efa3bd92e68` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":4,"tool":"curves.view","response":{"ok":true,"result":{"open":true,"mode":"3d"}}},
  {"call":5,"tool":"curves.inspect","response":{"ok":true,"result":{"open":true,"visible":true,"mode":"3d","tracks":3}}}
]
```

### 55. Curves and animation: 2d dependency mode rejects an empty channel set

**Expected contract:** A 2d dependency plot requires at least two channels; opening an invalid plot must not mutate native view state.

**Tools:** `curves.view`, `curves.inspect`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:4218`, `native/src/editor/frame_ai_tools.cpp:4207`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='2d dependency mode rejects an empty channel set'
```

**Observed assertion/response:**

```text
curves.view must reject invalid arguments

true !== false

curves.view: invalid arguments mutated inspected state
+ actual - expected

  {
+   mode: '2d',
+   open: true,
-   mode: '1d',
-   open: false,
    tracks: 0,
+   visible: true
-   visible: false
  }


2 !== 0

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Diagnostic triangle","vertices":[0,0,0,100,0,0,0,100,0],"indices":[0,1,2]}},
  {"tool":"curves.view","args":{"open":true,"mode":"2d"}},
  {"tool":"curves.inspect","args":{}}
]
```

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":2,"tool":"curves.view","response":{"ok":true,"result":{"open":true,"mode":"2d"}}},
  {"call":3,"tool":"curves.inspect","response":{"ok":true,"result":{"open":true,"visible":true,"mode":"2d","tracks":0}}}
]
```

### 56. Curves and animation: Sampling exposes full affine transforms, including rotation and scale

**Expected contract:** The registered tool samples world transforms; the Frame contract is full affine data, not translation alone (AGENTS.md Affine frames; native frame_ai_tools.cpp sampleTransforms handler).

**Tools:** `animation.sampleTransforms`, `animation.key`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:4135`, `native/src/editor/frame_ai_tools.cpp:4026`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='Sampling exposes full affine transforms, including rotation and scale'
```

**Observed assertion/response:**

```text
World-transform sampling must expose an affine matrix; a translation-only result loses rotation, scale and shear
```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Diagnostic triangle","vertices":[0,0,0,100,0,0,0,100,0],"indices":[0,1,2]}},
  {"tool":"animation.key","args":{"id":"8ae149b0e974d7eec7ccf7da8cfc1527","path":"position","frame":0,"value":[0,0,0],"interpolation":"linear"}},
  {"tool":"animation.key","args":{"id":"8ae149b0e974d7eec7ccf7da8cfc1527","path":"position","frame":60,"value":[1000,2000,3000],"interpolation":"linear"}},
  {"tool":"animation.key","args":{"id":"8ae149b0e974d7eec7ccf7da8cfc1527","path":"rotation","frame":0,"value":[0,0,90],"interpolation":"linear"}},
  {"tool":"animation.key","args":{"id":"8ae149b0e974d7eec7ccf7da8cfc1527","path":"scale","frame":0,"value":[2,3,4],"interpolation":"linear"}},
  {"tool":"animation.sampleTransforms","args":{"ids":["8ae149b0e974d7eec7ccf7da8cfc1527"],"timeSec":0.5}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `8ae149b0e974d7eec7ccf7da8cfc1527` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":2,"tool":"animation.key","response":{"ok":true,"result":{"id":"8ae149b0e974d7eec7ccf7da8cfc1527","path":"position","frame":0}}},
  {"call":3,"tool":"animation.key","response":{"ok":true,"result":{"id":"8ae149b0e974d7eec7ccf7da8cfc1527","path":"position","frame":60}}},
  {"call":4,"tool":"animation.key","response":{"ok":true,"result":{"id":"8ae149b0e974d7eec7ccf7da8cfc1527","path":"rotation","frame":0}}},
  {"call":5,"tool":"animation.key","response":{"ok":true,"result":{"id":"8ae149b0e974d7eec7ccf7da8cfc1527","path":"scale","frame":0}}},
  {"call":6,"tool":"animation.sampleTransforms","response":{"ok":true,"result":{"timeSec":0.5,"items":[{"id":16777217,"pos":[0.5,1,1.5]}]}}}
]
```

### 57. Curves and animation: Invalid sampling owner preserves the current evaluated pose

**Expected contract:** Validate every entity before temporarily evaluating another frame; failures restore the original pose and playhead.

**Tools:** `animation.sampleTransforms`, `animation.seek`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:4135`, `native/src/editor/frame_ai_tools.cpp:4114`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='Invalid sampling owner preserves the current evaluated pose'
```

**Observed assertion/response:**

```text
animation.sampleTransforms: invalid arguments mutated scene/history/settings
+ actual - expected
... Skipped lines

  {
    hash: {
+     length: 1392,
+     sha256: '5fb16c51a0896794998bb80a44b0d15bcb0019bb3aa65ee446d714fa09495a18'
-     length: 1394,
-     sha256: 'd8c98eb5dedc5b6b0cc0187d299550b7fcc6e415649f4078b294eeb9e8d1137b'
    },
    history: {
      historyBytes: 3896,
      lastRedo: '',
      lastUndo: 'Set Animation Key',
...
          pos: [
+           0.75,
+           1.5,
+           2.25
-           0.2,
-           0.4,
-           0.6
          ],
          selected: true,
          tags: [],
          triangles: 1,
          type: 'M',


1 !== 0

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Diagnostic triangle","vertices":[0,0,0,100,0,0,0,100,0],"indices":[0,1,2]}},
  {"tool":"animation.key","args":{"id":"2e1dac525e6be564fd55c90a99028a75","path":"position","frame":0,"value":[0,0,0],"interpolation":"linear"}},
  {"tool":"animation.key","args":{"id":"2e1dac525e6be564fd55c90a99028a75","path":"position","frame":60,"value":[1000,2000,3000],"interpolation":"linear"}},
  {"tool":"animation.seek","args":{"frame":12}},
  {"tool":"animation.sampleTransforms","args":{"ids":["2e1dac525e6be564fd55c90a99028a75",4294967294],"timeSec":0.75}},
  {"tool":"animation.inspect","args":{}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `2e1dac525e6be564fd55c90a99028a75` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":4,"tool":"animation.seek","response":{"ok":true,"result":{"frame":12}}},
  {"call":5,"tool":"animation.sampleTransforms","response":{"ok":false,"message":"Entity not alive"}},
  {"call":6,"tool":"animation.inspect","response":{"ok":true,"result":{"currentFrame":12,"startFrame":0,"endFrame":240,"fps":60,"playing":false,"loop":true,"tracks":3}}}
]
```

### 58. Curves and animation: Spatial tangent Z changes the Z path without cross-axis motion

**Expected contract:** AGENTS.md spatial path handles are XYZ vectors and preserve time handles; all three vector components affect the matching spatial axes.

**Tools:** `animation.tangent`, `animation.sampleTransforms`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:4162`, `native/src/editor/frame_ai_tools.cpp:4135`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='Spatial tangent Z changes the Z path without cross-axis motion'
```

**Observed assertion/response:**

```text
A nonzero outgoing Z tangent must bend the trajectory in Z
```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Diagnostic triangle","vertices":[0,0,0,100,0,0,0,100,0],"indices":[0,1,2]}},
  {"tool":"animation.key","args":{"id":"42ec8e6ade153fd84a357464a9eebfeb","path":"position","frame":0,"value":[0,0,0],"interpolation":"soft"}},
  {"tool":"animation.key","args":{"id":"42ec8e6ade153fd84a357464a9eebfeb","path":"position","frame":60,"value":[1000,0,0],"interpolation":"soft"}},
  {"tool":"animation.tangent","args":{"id":"42ec8e6ade153fd84a357464a9eebfeb","frame":0,"side":"out","vector":[0,0,200],"independent":true}},
  {"tool":"animation.sampleTransforms","args":{"ids":["42ec8e6ade153fd84a357464a9eebfeb"],"timeSec":0.5}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `42ec8e6ade153fd84a357464a9eebfeb` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":4,"tool":"animation.tangent","response":{"ok":true,"result":{"updatedKeys":3}}},
  {"call":5,"tool":"animation.sampleTransforms","response":{"ok":true,"result":{"timeSec":0.5,"items":[{"id":16777217,"pos":[0.643629,0,0]}]}}}
]
```

### 59. Curves and animation: Tangent edit has one Undo and exact Redo restoration

**Expected contract:** Animation/Morph/Curves share keys, tangents and Undo; tangent authoring must be reversible in one history entry.

**Tools:** `animation.tangent`, `animation.sampleTransforms`, `edit.history`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:4162`, `native/src/editor/frame_ai_tools.cpp:4135`, `native/src/editor/frame_ai_tools.cpp:2303`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='Tangent edit has one Undo and exact Redo restoration'
```

**Observed assertion/response:**

```text
Spatial tangent authoring belongs to unified history

0 !== 1

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Diagnostic triangle","vertices":[0,0,0,100,0,0,0,100,0],"indices":[0,1,2]}},
  {"tool":"animation.key","args":{"id":"71137ab79518f2fcb0fdc438f6358feb","path":"position","frame":0,"value":[0,0,0],"interpolation":"soft"}},
  {"tool":"animation.key","args":{"id":"71137ab79518f2fcb0fdc438f6358feb","path":"position","frame":60,"value":[1000,0,0],"interpolation":"soft"}},
  {"tool":"edit.history","args":{"action":"clear"}},
  {"tool":"animation.tangent","args":{"id":"71137ab79518f2fcb0fdc438f6358feb","frame":0,"side":"out","vector":[20,1,0],"independent":true}},
  {"tool":"animation.sampleTransforms","args":{"ids":["71137ab79518f2fcb0fdc438f6358feb"],"timeSec":0.5}},
  {"tool":"edit.history","args":{"action":"status"}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `71137ab79518f2fcb0fdc438f6358feb` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":4,"tool":"edit.history","response":{"ok":true,"result":{"message":"Cleared history"}}},
  {"call":5,"tool":"animation.tangent","response":{"ok":true,"result":{"updatedKeys":3}}},
  {"call":6,"tool":"animation.sampleTransforms","response":{"ok":true,"result":{"timeSec":0.5,"items":[{"id":16777217,"pos":[0.875,0.375,0.375]}]}}},
  {"call":7,"tool":"edit.history","response":{"ok":true,"result":{"undoDepth":0,"redoDepth":0,"historyBytes":0,"lastUndo":"","lastRedo":""}}}
]
```

### 60. Curves and animation: Animation rejects invalid tangent side atomically

**Expected contract:** Tangent edits must address an existing position key and an in/out side; rejection may not alter keys or history.

**Tools:** `animation.tangent`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:4162`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='Animation rejects invalid tangent side atomically'
```

**Observed assertion/response:**

```text
animation.tangent must reject invalid arguments

true !== false

animation.tangent: invalid arguments mutated scene/history/settings
+ actual - expected

  {
    hash: {
+     length: 1367,
+     sha256: '8914185dd53214ea4983b6b20936d93e5648261599c0c5553804d48a067daef8'
-     length: 1330,
-     sha256: 'd0ac650f135d63948a722806f800ad1652caf06f2a5c999b09a5822bf8f684e3'
    },
    history: {
      historyBytes: 3896,
      lastRedo: '',
      lastUndo: 'Set Animation Key',


2 !== 0

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Diagnostic triangle","vertices":[0,0,0,100,0,0,0,100,0],"indices":[0,1,2]}},
  {"tool":"animation.key","args":{"id":"f708ce11506a617e9ab33503685dc5ea","path":"position","frame":0,"value":[0,0,0],"interpolation":"linear"}},
  {"tool":"animation.key","args":{"id":"f708ce11506a617e9ab33503685dc5ea","path":"position","frame":60,"value":[1000,2000,3000],"interpolation":"linear"}},
  {"tool":"animation.tangent","args":{"id":"f708ce11506a617e9ab33503685dc5ea","frame":0,"side":"sideways","vector":[20,1,0]}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `f708ce11506a617e9ab33503685dc5ea` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":4,"tool":"animation.tangent","response":{"ok":true,"result":{"updatedKeys":3}}}
]
```

### 61. Curves and animation: Trajectory exposes keyframe and sampled point coordinates

**Expected contract:** The registered trajectory command promises a 3D motion path and keyframe points; AGENTS.md path handles need evaluated spatial positions.

**Tools:** `animation.trajectory`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:4194`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='Trajectory exposes keyframe and sampled point coordinates'
```

**Observed assertion/response:**

```text
Trajectory must return keyframe points, not only a key count
```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Diagnostic triangle","vertices":[0,0,0,100,0,0,0,100,0],"indices":[0,1,2]}},
  {"tool":"animation.key","args":{"id":"a6754f47de090ac9548bef4801c83e6b","path":"position","frame":0,"value":[0,0,0],"interpolation":"linear"}},
  {"tool":"animation.key","args":{"id":"a6754f47de090ac9548bef4801c83e6b","path":"position","frame":60,"value":[1000,0,0],"interpolation":"linear"}},
  {"tool":"animation.trajectory","args":{"id":"a6754f47de090ac9548bef4801c83e6b","frame":30}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `a6754f47de090ac9548bef4801c83e6b` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":4,"tool":"animation.trajectory","response":{"ok":true,"result":{"samples":33,"keys":2}}}
]
```

### 62. Diagnostics and measurement: Normal diagnostics obey the requested corner subset

**Expected contract:** diagnostics.normals exposes bounded corner samples; the declared corners filter must address the requested corners.

**Tools:** `diagnostics.normals`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:4831`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='Normal diagnostics obey the requested corner subset'
```

**Observed assertion/response:**

```text
Return exactly the one requested corner, not an unrelated prefix

3 !== 1

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Diagnostic triangle","vertices":[0,0,0,100,0,0,0,100,0],"indices":[0,1,2]}},
  {"tool":"diagnostics.normals","args":{"id":"b7d0fccd53673020319ef0b21ce2ed33","corners":[2]}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `b7d0fccd53673020319ef0b21ce2ed33` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":2,"tool":"diagnostics.normals","response":{"ok":true,"result":{"meshes":1,"vertices":3,"logicalVertices":3,"triangles":1,"hardEdges":0,"softEdges":0,"aliasMismatches":0,"invalidNormals":0,"cornerSamples":[[0,0,1],[0,0,1],[0,0,1]],"ok":true}}}
]
```

### 63. Diagnostics and measurement: Normal diagnostics reject out-of-range corners

**Expected contract:** Invalid component indices must be rejected before mutation; the triangle has only three corners.

**Tools:** `diagnostics.normals`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:4831`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='Normal diagnostics reject out-of-range corners'
```

**Observed assertion/response:**

```text
diagnostics.normals must reject invalid arguments

true !== false


1 !== 0

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Diagnostic triangle","vertices":[0,0,0,100,0,0,0,100,0],"indices":[0,1,2]}},
  {"tool":"diagnostics.normals","args":{"id":"a055e92990545d45d77c6de9448ede2d","corners":[999]}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `a055e92990545d45d77c6de9448ede2d` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":2,"tool":"diagnostics.normals","response":{"ok":true,"result":{"meshes":1,"vertices":3,"logicalVertices":3,"triangles":1,"hardEdges":0,"softEdges":0,"aliasMismatches":0,"invalidNormals":0,"cornerSamples":[[0,0,1],[0,0,1],[0,0,1]],"ok":true}}}
]
```

### 64. Diagnostics and measurement: Edge-angle configuration creates the requested curvature tag

**Expected contract:** view.edgeAngles declares configuration as well as diagnostics; enabled/add/smooth must author the native tag with Undo.

**Tools:** `view.edgeAngles`, `tag.read`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:4444`, `native/src/editor/frame_ai_tools.cpp:3693`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='Edge-angle configuration creates the requested curvature tag'
```

**Observed assertion/response:**

```text
Configuration must create a visible native curvature tag
```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Analytic 100 mm cube","vertices":[0,0,0,100,0,0,100,100,0,0,100,0,0,0,100,100,0,100,100,100,100,0,100,100],"indices":[0,2,1,0,3,2,4,5,6,4,6,7,0,1,5,0,5,4,3,7,6,3,6,2,0,4,7,0,7,3,1,2,6,1,6,5],"creaseAngle":44}},
  {"tool":"edit.history","args":{"action":"clear"}},
  {"tool":"view.edgeAngles","args":{"id":"a7a439c1b41e7e9c1e017ee46e5af4b7","enabled":true,"mode":"Bend","smooth":2,"retopology":false,"add":true}},
  {"tool":"scene.inspect","args":{}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `a7a439c1b41e7e9c1e017ee46e5af4b7` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":3,"tool":"view.edgeAngles","response":{"ok":true,"result":{"creaseAngleDeg":44,"hardEdges":12,"softEdges":6,"boundaryEdges":0,"maxDihedralDeg":90}}},
  {"call":4,"tool":"scene.inspect","response":{"ok":true,"result":{"count":1,"selected":1,"materialCount":0,"isolated":false,"shadingMode":2,"view":{"index":0,"single":true,"shading":"solid-isoparms","shadings":["solid-isoparms","isoparms","isoparms","isoparms"],"mode":"object"},"materials":[],"lights":[],"selection":{"scope":"objects","mode":"object","objects":["a7a439c1b41e7e9c1e017ee46e5af4b7"],"components":[]},"objects":[{"id":16777217,"hash":"a7a439c1b41e7e9c1e017ee46e5af4b7","guid":"a7a439c1b41e7e9c1e017ee46e5af4b7","name":"Analytic 100 mm cube","kind":"M","type":"M","parent":null,"visible":true,"enabled":true,"selected":true,"pos":[0,0,0],"tags":[],"vertices":24,"triangles":12,"mesh":{"vertices":24,"triangles":12,"storage":"buffer","generated":false}}],"entities":[{"id":16777217,"guid":"a7a439c1b41e7e9c1e017ee46e5af4b7","name":"Analytic 100 mm cube","kind":"M","vertices":24,"triangles":12}],"stats":{"meshes":1,"vertices":24,"triangles":12}}}}
]
```

### 65. Diagnostics and measurement: Edge-angle configuration rejects a negative smoothing radius

**Expected contract:** A physical smoothing support radius cannot be negative; API writes reject invalid values before mutation.

**Tools:** `view.edgeAngles`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:4444`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='Edge-angle configuration rejects a negative smoothing radius'
```

**Observed assertion/response:**

```text
view.edgeAngles must reject invalid arguments

true !== false


1 !== 0

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Analytic 100 mm cube","vertices":[0,0,0,100,0,0,100,100,0,0,100,0,0,0,100,100,0,100,100,100,100,0,100,100],"indices":[0,2,1,0,3,2,4,5,6,4,6,7,0,1,5,0,5,4,3,7,6,3,6,2,0,4,7,0,7,3,1,2,6,1,6,5],"creaseAngle":44}},
  {"tool":"view.edgeAngles","args":{"id":"3d83b9e4483aad3aac1bf459291c9b6d","enabled":true,"smooth":-1}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `3d83b9e4483aad3aac1bf459291c9b6d` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":2,"tool":"view.edgeAngles","response":{"ok":true,"result":{"creaseAngleDeg":44,"hardEdges":12,"softEdges":6,"boundaryEdges":0,"maxDihedralDeg":90}}}
]
```

### 66. Diagnostics and measurement: Replica diagnostics are scoped to their requested owner

**Expected contract:** diagnostics.replicas requires an id, and requested-owner diagnostics must exclude unrelated occurrence families.

**Tools:** `diagnostics.replicas`, `scene.create`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:5009`, `native/src/editor/frame_ai_tools.cpp:1071`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='Replica diagnostics are scoped to their requested owner'
```

**Observed assertion/response:**

```text
Unrelated roots must not enter diagnostics for a specific instance

4 !== 2

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Diagnostic triangle","vertices":[0,0,0,100,0,0,0,100,0],"indices":[0,1,2]}},
  {"tool":"scene.create","args":{"type":"instance","params":{"object":"18b77697f613c7fdedd03215d677454b"}}},
  {"tool":"mesh.create","args":{"name":"Unrelated source","vertices":[0,0,0,100,0,0,0,100,0],"indices":[0,1,2]}},
  {"tool":"scene.create","args":{"type":"instance","params":{"object":"63275ef2ebfa596779ca124eec5d5b1a"}}},
  {"tool":"diagnostics.replicas","args":{"id":"d1927f3a87432431d94ddae6caf097a1"}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `18b77697f613c7fdedd03215d677454b` | 1 | `response.result.hash` |
| `d1927f3a87432431d94ddae6caf097a1` | 2 | `response.result.hash` |
| `63275ef2ebfa596779ca124eec5d5b1a` | 3 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":2,"tool":"scene.create","response":{"ok":true,"result":{"id":16777218,"hash":"d1927f3a87432431d94ddae6caf097a1","guid":"d1927f3a87432431d94ddae6caf097a1","name":"Diagnostic triangle","type":"I"}}},
  {"call":4,"tool":"scene.create","response":{"ok":true,"result":{"id":16777220,"hash":"f93918027703dd5ed813a1f1065ac3cb","guid":"f93918027703dd5ed813a1f1065ac3cb","name":"Unrelated source","type":"I"}}},
  {"call":5,"tool":"diagnostics.replicas","response":{"ok":true,"result":{"id":16777218,"occurrences":4,"mirrored":0,"hasActiveGenerators":true}}}
]
```

### 67. Diagnostics and measurement: Soft-selection diagnostics return actual geodesic weights

**Expected contract:** Soft Selection diagnostics expose true geodesic weights (AGENTS.md spline/mesh tools; existing polygon-tool-gestures.mjs analytic fixture).

**Tools:** `diagnostics.softSelection`, `selection.soft`, `scene.select`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:5025`, `native/src/editor/frame_ai_tools.cpp:2404`, `native/src/editor/frame_ai_tools.cpp:1452`, `native/src/editor/command_bus.cpp:186`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='Soft-selection diagnostics return actual geodesic weights'
```

**Observed assertion/response:**

```text
Return the requested actual geodesic weights
```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"vertices":[-60,-30,0,-20,-30,0,-60,10,0,40,0,0,60,0,0,40,20,0],"indices":[0,1,2,3,4,5]}},
  {"tool":"scene.select","args":{"ids":["a49ec11098d0bb716effb0581f22fe11"],"mode":"vertex","components":[0]}},
  {"tool":"selection.soft","args":{"enabled":true,"radius":80}},
  {"tool":"diagnostics.softSelection","args":{"id":"a49ec11098d0bb716effb0581f22fe11","vertices":[0,1,2,3]}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `a49ec11098d0bb716effb0581f22fe11` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":2,"tool":"scene.select","response":{"ok":true,"result":{"mode":"vertex","count":1,"ids":["a49ec11098d0bb716effb0581f22fe11"],"components":[0]}}},
  {"call":3,"tool":"selection.soft","response":{"ok":true,"result":{"enabled":true,"radius":80}}},
  {"call":4,"tool":"diagnostics.softSelection","response":{"ok":true,"result":{"id":16777217,"enabled":true,"radius":80,"falloff":"smooth"}}}
]
```

### 68. Diagnostics and measurement: Soft-selection diagnostics reject an invalid vertex index

**Expected contract:** The actual logical vertex range is checked before reporting weights; this triangle has IDs 0 through 2.

**Tools:** `diagnostics.softSelection`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:5025`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='Soft-selection diagnostics reject an invalid vertex index'
```

**Observed assertion/response:**

```text
diagnostics.softSelection must reject invalid arguments

true !== false


1 !== 0

```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Diagnostic triangle","vertices":[0,0,0,100,0,0,0,100,0],"indices":[0,1,2]}},
  {"tool":"diagnostics.softSelection","args":{"id":"876e4f620a0a1400c592082eb6ba2c6d","vertices":[3]}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `876e4f620a0a1400c592082eb6ba2c6d` | 1 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":2,"tool":"diagnostics.softSelection","response":{"ok":true,"result":{"id":16777217,"enabled":false,"radius":0.65,"falloff":"smooth"}}}
]
```

### 69. Diagnostics and measurement: Gap on a group is conservative for its child geometry

**Expected contract:** Non-mesh measurement uses conservative part bounds (AGENTS.md AI); using the group origin alone overstates clearance.

**Tools:** `measure.gap`, `scene.create`, `scene.update`

**Relevant source:** `native/src/editor/frame_ai_tools.cpp:4719`, `native/src/editor/frame_ai_tools.cpp:1071`, `native/src/editor/frame_ai_tools.cpp:1291`

**Run this reproducer:**

```bash
node tests/pro-api-behavior-modeling.mjs --filter='Gap on a group is conservative for its child geometry'
```

**Observed assertion/response:**

```text
A conservative group bound cannot overstate the actual 50 mm clearance: got 150
```

**Minimal isolated JSON call sequence (setup, edits, final observations):**

```json
[
  {"tool":"mesh.create","args":{"name":"Analytic 100 mm cube","vertices":[0,0,0,100,0,0,100,100,0,0,100,0,0,0,100,100,0,100,100,100,100,0,100,100],"indices":[0,2,1,0,3,2,4,5,6,4,6,7,0,1,5,0,5,4,3,7,6,3,6,2,0,4,7,0,7,3,1,2,6,1,6,5],"creaseAngle":44}},
  {"tool":"mesh.create","args":{"name":"Analytic 100 mm cube","vertices":[150,0,0,250,0,0,250,100,0,150,100,0,150,0,100,250,0,100,250,100,100,150,100,100],"indices":[0,2,1,0,3,2,4,5,6,4,6,7,0,1,5,0,5,4,3,7,6,3,6,2,0,4,7,0,7,3,1,2,6,1,6,5],"creaseAngle":44}},
  {"tool":"scene.create","args":{"type":"group"}},
  {"tool":"scene.update","args":{"id":"05e8390456a88c8de06f829cd80f7a07","parent":"5fd9ceb06cbfb2d085fd9b48a02af184"}},
  {"tool":"measure.gap","args":{"from":"5fd9ceb06cbfb2d085fd9b48a02af184","to":"d089b8aea7ed403984dc26511662f81f","direction":[1,0,0]}}
]
```

**Identity substitution map (1-based call numbers; decoded responses):**

| Captured identity | Producing call | Response field |
| --- | ---: | --- |
| `05e8390456a88c8de06f829cd80f7a07` | 1 | `response.result.hash` |
| `d089b8aea7ed403984dc26511662f81f` | 2 | `response.result.hash` |
| `5fd9ceb06cbfb2d085fd9b48a02af184` | 3 | `response.result.hash` |

**Actual relevant native responses (JSON messages decoded):**

```json
[
  {"call":3,"tool":"scene.create","response":{"ok":true,"result":{"id":16777219,"hash":"5fd9ceb06cbfb2d085fd9b48a02af184","guid":"5fd9ceb06cbfb2d085fd9b48a02af184","name":"Group","type":"G"}}},
  {"call":4,"tool":"scene.update","response":{"ok":true,"result":{"message":"Updated entity","entity":16777217,"guid":"05e8390456a88c8de06f829cd80f7a07"}}},
  {"call":5,"tool":"measure.gap","response":{"ok":true,"result":{"gap":150,"signedGapMm":150,"signedGapMeters":0.15,"distanceMeters":0.15,"distanceMm":150,"overlap":false,"direction":[1,0,0],"intervalA":[0,0],"intervalB":[150,250],"verticesA":1,"verticesB":24,"a":[0,0,0],"b":[0.15,0,0]}}}
]
```

## Case inventory

| Group | Case | Result |
| --- | --- | --- |
| Polygon modeling | addPoint edge: exact topology, analytic position and history | PASS |
| Polygon modeling | addPoint face: exact topology, analytic position and history | FAIL |
| Polygon modeling | addPoint face centroid: one face becomes three without altering other faces | PASS |
| Polygon modeling | lineCut: projected top-view cut preserves sheet area and exact history | FAIL |
| Polygon modeling | bridge: joins two boundary edges with one quad and history | FAIL |
| Polygon modeling | closeHole: closes only the missing tetrahedron face | PASS |
| Polygon modeling | delete vertex: removes incident components and restores geometry | FAIL |
| Polygon modeling | delete edge: removes incident components and restores geometry | FAIL |
| Polygon modeling | delete polygon: removes incident components and restores geometry | PASS |
| Polygon modeling | delete: uses the active polygon selection | FAIL |
| Polygon modeling | retopologize: finite planar topology, boundary, quad pairs and history | FAIL |
| Polygon modeling | toSplinePatch: editable six-cell cube and one-step history | PASS |
| Polygon modeling | toSplinePatch: conversion preserves a nested source world frame | FAIL |
| Polygon modeling | validation: missing addPoint target | PASS |
| Polygon modeling | validation: edge endpoint t=0 | PASS |
| Polygon modeling | validation: negative barycentric coordinate | FAIL |
| Polygon modeling | validation: non-normalized barycentrics | FAIL |
| Polygon modeling | validation: out-of-range delete face | FAIL |
| Polygon modeling | validation: fractional delete face | FAIL |
| Polygon modeling | validation: malformed lineCut | PASS |
| Polygon modeling | validation: retopology faces and selection scopes are exclusive | PASS |
| Selection | loop: selects the returned continuous edge chain on its owner | FAIL |
| Selection | loop: rejects a nonexistent edge without mutation | FAIL |
| Selection | soft: valid state round-trip does not edit geometry or history | PASS |
| Selection | soft: invalid radius must not change enabled state | FAIL |
| Selection | invert: excludes hidden objects and reverses the visible selection | PASS |
| Selection | topology Undo restores component IDs after selection changed | FAIL |
| Hierarchy and clipboard | connect: combines independent mesh geometry in one world frame | PASS |
| Hierarchy and clipboard | connect: ordinary source meshes are consumed | FAIL |
| Hierarchy and clipboard | group and ungroup: nested membership, world frames and individual history | PASS |
| Hierarchy and clipboard | rescale selected roots by 10: individual pivots and one Undo | PASS |
| Hierarchy and clipboard | rescale selected roots by 0.1: individual pivots and one Undo | PASS |
| Hierarchy and clipboard | rescale empty selection: all roots about world zero and no double child scaling | PASS |
| Hierarchy and clipboard | rescale ancestor and child selection: transforms the selected root once | PASS |
| Hierarchy and clipboard | copy/paste: independent descendant geometry, hierarchy and exact history | PASS |
| Hierarchy and clipboard | copy/paste: captures geometry at Copy time | FAIL |
| Hierarchy and clipboard | validation: scene.group {"ids":[]} | PASS |
| Hierarchy and clipboard | validation: scene.connect {"ids":[]} | PASS |
| Hierarchy and clipboard | validation: scene.rescale {"factor":0} | PASS |
| Hierarchy and clipboard | validation: scene.rescale {"factor":-2} | PASS |
| Hierarchy and clipboard | validation: scene.rescale {"factor":1000001} | PASS |
| Splines | replace point chain and restore cage history | PASS |
| Splines | replace structured cage preserves IDs handles and closed sequence | FAIL |
| Splines | replace rejects incomplete point tuples without mutation | FAIL |
| Splines | delete degree-two vertex dissolves closed sequence | FAIL |
| Splines | delete one segment opens loop and preserves remaining control positions | PASS |
| Splines | delete last segment removes owner in the same transaction | FAIL |
| Splines | border toggles only requested numeric segment with history | PASS |
| Splines | border toggles only requested named segment with history | PASS |
| Splines | border rejects unknown segment rather than modifying every edge | FAIL |
| Splines | lineCut splits two crossing edges and exact Undo Redo | PASS |
| Splines | lineCut obeys explicit segment restriction | FAIL |
| Splines | missed lineCut creates no history | FAIL |
| Splines | outline one edge adds only its offset copy | PASS |
| Splines | inner outline connects original and offset loops into quad ring | FAIL |
| Splines | rebuild refreshes real patch surface without authoring or history changes | PASS |
| Splines | tangents hard changes only requested star and exact history | PASS |
| Splines | tangents soft changes only requested star and exact history | PASS |
| Splines | tangents smooth changes only requested star and exact history | PASS |
| Splines | repeated hard tangent action creates no Undo | PASS |
| Splines | repeated soft tangent action creates no Undo | PASS |
| Splines | unsupported auto action rejects and leaves cage unchanged | PASS |
| Splines | out-of-range tangent index rejects before changing all stars | FAIL |
| CAD generators | bevel one spline corner keeps unrelated corners and exact history | PASS |
| CAD generators | polygon bevel is unavailable and cannot substitute subdivision | FAIL |
| CAD generators | negative bevel size rejects without changing cage | PASS |
| CAD generators | boolean union has analytic volume and closed manifold topology | PASS |
| CAD generators | boolean subtract has analytic volume and closed manifold topology | PASS |
| CAD generators | boolean intersect has analytic volume and closed manifold topology | PASS |
| CAD generators | disjoint boolean intersection publishes empty output | PASS |
| CAD generators | invalid boolean operation rejects before hierarchy mutation | FAIL |
| Live propagation | unite source edit updates volume bounds and exact Undo Redo | PASS |
| Live propagation | instance republishes source topology and bounds with exact Undo Redo | PASS |
| Live propagation | cloner republishes source topology and bounds with exact Undo Redo | PASS |
| Live propagation | symmetry republishes source topology and bounds with exact Undo Redo | PASS |
| Live propagation | extrude reevaluates edited profile and restores geometry through history | PASS |
| Live propagation | lathe reevaluates edited profile and restores geometry through history | PASS |
| Live propagation | sweep reevaluates edited profile and restores geometry through history | PASS |
| Live propagation | spline_patch reevaluates edited profile and restores geometry through history | PASS |
| Live propagation | boolean operand edit refreshes output and exact topology history | PASS |
| CAD generators | target aims constrained positive X and disable restores authored orientation | FAIL |
| CAD generators | target self-cycle rejects before changing reference | FAIL |
| CAD generators | quadPatch enable publishes real cage and disabling restores source | PASS |
| CAD generators | quadPatch tag authoring participates in unified Undo Redo | FAIL |
| CAD generators | quadPatch inspection creates no history | PASS |
| CAD generators | quadPatch rejects negative cell count before tag creation | FAIL |
| Tags and morph | tag inventory reports the supported kinds and zero initial counts | PASS |
| Tags and morph | tag.set/read round-trip morph creation, configuration and disabling | PASS |
| Tags and morph | tag.set morph participates in unified Undo/Redo | FAIL |
| Tags and morph | tag.set/read round-trip physics creation, configuration and disabling | PASS |
| Tags and morph | tag.set physics participates in unified Undo/Redo | FAIL |
| Tags and morph | tag.set/read round-trip curvature creation, configuration and disabling | PASS |
| Tags and morph | tag.set curvature participates in unified Undo/Redo | FAIL |
| Tags and morph | tag.set rejects an unknown tag kind atomically | PASS |
| Tags and morph | tag.set rejects an empty owner list atomically | PASS |
| Tags and morph | tag.set validates every owner before creating the first tag | FAIL |
| Tags and morph | tag.read rejects unsupported kinds without mutation | PASS |
| Tags and morph | tag.set physics configuration is observable through tag.read and physics.inspect | FAIL |
| Tags and morph | morph.edit adds and renames independent poses with stable pose identity | PASS |
| Tags and morph | morph.edit blends two captured poses against independent analytic coordinates | PASS |
| Tags and morph | morph.edit addPose restores poses and geometry through Undo/Redo | FAIL |
| Tags and morph | morph.edit rename restores poses and geometry through Undo/Redo | FAIL |
| Tags and morph | morph.edit weights restores poses and geometry through Undo/Redo | FAIL |
| Tags and morph | morph.edit rejects an absent pose atomically | PASS |
| Tags and morph | morph.edit rejects an unknown mode atomically | FAIL |
| Tags and morph | morph.edit rejects nonnumeric pose weights atomically | FAIL |
| Physics | physics.inspect and setMasses expose configured defaults and initialized particles | PASS |
| Physics | physics.setMasses pins by stable vertex name and releases pins with replace | PASS |
| Physics | physics.reset restores the rest cage after actual dynamics | FAIL |
| Physics | physics.step reports the number of steps that actually moved a spline | FAIL |
| Physics | invalid default mass cannot create a physics tag as a side effect | FAIL |
| Physics | negative per-vertex mass is rejected without clearing the pin map | FAIL |
| Physics | physics.inspect rejects entities without a physics tag | PASS |
| Materials | material.texture assigns all eight slots with shared geometry and exact Undo/Redo | PASS |
| Materials | material.texture instances an asset and removing one slot preserves the other binding | PASS |
| Materials | material.texture identical asset assignment creates no Undo entry | FAIL |
| Materials | material.texture retains the original embedded image bytes in scene authoring | FAIL |
| Materials | material.duplicate copies appearance only and preserves object references through Undo/Redo | PASS |
| Materials | material.delete rebases remaining references and restores palette and bindings atomically | PASS |
| Materials | material.delete rejects immutable Default atomically | PASS |
| Materials | material.texture rejects immutable Default atomically | PASS |
| Materials | material.texture rejects unsupported slots and absent assets atomically | PASS |
| UV | uv.set and inspect preserve exact per-corner values and geometry through Undo/Redo | PASS |
| UV | uv.set remove restores authored UVs with Undo/Redo | PASS |
| UV | uv.inspect recognizes one continuous island across a shared geometric and UV edge | FAIL |
| UV | uv.renderTemplate returns requested CPU raster dimensions without mutating authoring | PASS |
| UV | uv.window open/focus/toggle/close expose actual native state without modeling history | PASS |
| UV | uv.window rejects unknown actions without changing open state | PASS |
| UV | uv.set rejects incomplete triangle UV data atomically | PASS |
| UV | uv.set rejects Float32-overflow UV coordinates atomically | PASS |
| Curves and animation | Curves open, time/2d/3d modes and close preserve scene geometry | PASS |
| Curves and animation | Curves axis assignment is inspectable | FAIL |
| Curves and animation | Curves reject invalid dependency mode atomically | FAIL |
| Curves and animation | Curves reject duplicate dependency axes atomically | FAIL |
| Curves and animation | Curves reject out-of-range dependency axes atomically | FAIL |
| Curves and animation | 2d dependency mode rejects an empty channel set | FAIL |
| Curves and animation | Physical-second sampling evaluates linear keys and restores the playhead | PASS |
| Curves and animation | Sampling composes animated parent and local child positions | PASS |
| Curves and animation | Sampling exposes full affine transforms, including rotation and scale | FAIL |
| Curves and animation | Invalid sampling owner preserves the current evaluated pose | FAIL |
| Curves and animation | Sampling rejects an empty entity list | PASS |
| Curves and animation | Animation key Undo/Redo restores sampled values while preserving current time | PASS |
| Curves and animation | Spatial tangent Z changes the Z path without cross-axis motion | FAIL |
| Curves and animation | Tangent edit has one Undo and exact Redo restoration | FAIL |
| Curves and animation | Animation rejects invalid tangent side atomically | FAIL |
| Curves and animation | Animation rejects missing tangent key atomically | PASS |
| Curves and animation | Trajectory sampling is read-only and has no saved helper object | PASS |
| Curves and animation | Trajectory exposes keyframe and sampled point coordinates | FAIL |
| Diagnostics and measurement | Cube normals retain 8 logical vertices and twelve hard edges | PASS |
| Diagnostics and measurement | Normal diagnostics obey the requested corner subset | FAIL |
| Diagnostics and measurement | Normal diagnostics reject out-of-range corners | FAIL |
| Diagnostics and measurement | Edge-angle diagnostics respect strict crease threshold 44 | PASS |
| Diagnostics and measurement | Edge-angle diagnostics respect strict crease threshold 90 | PASS |
| Diagnostics and measurement | Edge-angle diagnostics respect strict crease threshold 180 | PASS |
| Diagnostics and measurement | Edge-angle configuration creates the requested curvature tag | FAIL |
| Diagnostics and measurement | Edge-angle configuration rejects a negative smoothing radius | FAIL |
| Diagnostics and measurement | Replica diagnostics are scoped to their requested owner | FAIL |
| Diagnostics and measurement | Replica diagnostics count the reflected determinant | PASS |
| Diagnostics and measurement | Soft-selection diagnostics return actual geodesic weights | FAIL |
| Diagnostics and measurement | Soft-selection diagnostics reject an invalid vertex index | FAIL |
| Diagnostics and measurement | Directional gap: separated 100 mm cubes | PASS |
| Diagnostics and measurement | Directional gap: touching 100 mm cubes | PASS |
| Diagnostics and measurement | Directional gap: overlapping 100 mm cubes | PASS |
| Diagnostics and measurement | Diagonal interval overlap is distinct from Euclidean clearance | PASS |
| Diagnostics and measurement | Gap evaluates late vertices without a sampling stride | PASS |
| Diagnostics and measurement | Gap on a group is conservative for its child geometry | FAIL |
| Diagnostics and measurement | Gap rejects a zero direction without changing scene or history | PASS |
| Schema validation | mesh.edit: undeclared arguments reject before mutation | PASS |
| Schema validation | mesh.edit: required fields reject when missing | PASS |
| Schema validation | mesh.edit: scalar and vector types reject malformed values | PASS |
| Schema validation | mesh.retopologize: undeclared arguments reject before mutation | PASS |
| Schema validation | mesh.retopologize: required fields reject when missing | PASS |
| Schema validation | mesh.retopologize: scalar and vector types reject malformed values | PASS |
| Schema validation | mesh.toSplinePatch: undeclared arguments reject before mutation | PASS |
| Schema validation | mesh.toSplinePatch: required fields reject when missing | PASS |
| Schema validation | selection.loop: undeclared arguments reject before mutation | PASS |
| Schema validation | selection.loop: required fields reject when missing | PASS |
| Schema validation | selection.soft: undeclared arguments reject before mutation | PASS |
| Schema validation | selection.soft: required fields reject when missing | PASS |
| Schema validation | selection.soft: scalar and vector types reject malformed values | PASS |
| Schema validation | selection.invert: undeclared arguments reject before mutation | PASS |
| Schema validation | scene.connect: undeclared arguments reject before mutation | PASS |
| Schema validation | scene.connect: required fields reject when missing | PASS |
| Schema validation | scene.group: undeclared arguments reject before mutation | PASS |
| Schema validation | scene.group: required fields reject when missing | PASS |
| Schema validation | scene.ungroup: undeclared arguments reject before mutation | PASS |
| Schema validation | scene.rescale: undeclared arguments reject before mutation | PASS |
| Schema validation | scene.rescale: required fields reject when missing | PASS |
| Schema validation | scene.rescale: scalar and vector types reject malformed values | PASS |
| Schema validation | edit.copy: undeclared arguments reject before mutation | PASS |
| Schema validation | edit.paste: undeclared arguments reject before mutation | PASS |
| Schema validation | spline.replace: undeclared arguments reject before mutation | PASS |
| Schema validation | spline.replace: required fields reject when missing | PASS |
| Schema validation | spline.delete: undeclared arguments reject before mutation | PASS |
| Schema validation | spline.delete: required fields reject when missing | PASS |
| Schema validation | spline.border: undeclared arguments reject before mutation | PASS |
| Schema validation | spline.border: required fields reject when missing | PASS |
| Schema validation | spline.border: scalar and vector types reject malformed values | PASS |
| Schema validation | spline.outline: undeclared arguments reject before mutation | PASS |
| Schema validation | spline.outline: required fields reject when missing | PASS |
| Schema validation | spline.outline: scalar and vector types reject malformed values | PASS |
| Schema validation | spline.lineCut: undeclared arguments reject before mutation | PASS |
| Schema validation | spline.lineCut: required fields reject when missing | PASS |
| Schema validation | spline.lineCut: scalar and vector types reject malformed values | PASS |
| Schema validation | spline.rebuild: undeclared arguments reject before mutation | PASS |
| Schema validation | spline.rebuild: required fields reject when missing | PASS |
| Schema validation | spline.tangents: undeclared arguments reject before mutation | PASS |
| Schema validation | spline.tangents: required fields reject when missing | PASS |
| Schema validation | geometry.bevel: undeclared arguments reject before mutation | PASS |
| Schema validation | geometry.bevel: required fields reject when missing | PASS |
| Schema validation | geometry.bevel: scalar and vector types reject malformed values | PASS |
| Schema validation | scene.create: undeclared arguments reject before mutation | PASS |
| Schema validation | scene.create: required fields reject when missing | PASS |
| Schema validation | scene.update: undeclared arguments reject before mutation | PASS |
| Schema validation | scene.update: required fields reject when missing | PASS |
| Schema validation | scene.update: scalar and vector types reject malformed values | PASS |
| Schema validation | shader.quadPatch: undeclared arguments reject before mutation | PASS |
| Schema validation | shader.quadPatch: scalar and vector types reject malformed values | PASS |
| Schema validation | tag.list: undeclared arguments reject before mutation | PASS |
| Schema validation | tag.read: undeclared arguments reject before mutation | PASS |
| Schema validation | tag.read: required fields reject when missing | PASS |
| Schema validation | tag.set: undeclared arguments reject before mutation | PASS |
| Schema validation | tag.set: required fields reject when missing | PASS |
| Schema validation | tag.set: scalar and vector types reject malformed values | PASS |
| Schema validation | morph.edit: undeclared arguments reject before mutation | PASS |
| Schema validation | morph.edit: required fields reject when missing | PASS |
| Schema validation | morph.edit: scalar and vector types reject malformed values | PASS |
| Schema validation | physics.inspect: undeclared arguments reject before mutation | PASS |
| Schema validation | physics.inspect: required fields reject when missing | PASS |
| Schema validation | physics.setMasses: undeclared arguments reject before mutation | PASS |
| Schema validation | physics.setMasses: required fields reject when missing | PASS |
| Schema validation | physics.setMasses: scalar and vector types reject malformed values | PASS |
| Schema validation | physics.reset: undeclared arguments reject before mutation | PASS |
| Schema validation | material.texture: undeclared arguments reject before mutation | PASS |
| Schema validation | material.texture: required fields reject when missing | PASS |
| Schema validation | material.texture: scalar and vector types reject malformed values | PASS |
| Schema validation | material.duplicate: undeclared arguments reject before mutation | PASS |
| Schema validation | material.duplicate: required fields reject when missing | PASS |
| Schema validation | material.duplicate: scalar and vector types reject malformed values | PASS |
| Schema validation | material.delete: undeclared arguments reject before mutation | PASS |
| Schema validation | material.delete: required fields reject when missing | PASS |
| Schema validation | material.delete: scalar and vector types reject malformed values | PASS |
| Schema validation | uv.renderTemplate: undeclared arguments reject before mutation | PASS |
| Schema validation | uv.renderTemplate: required fields reject when missing | PASS |
| Schema validation | uv.renderTemplate: scalar and vector types reject malformed values | PASS |
| Schema validation | uv.window: undeclared arguments reject before mutation | PASS |
| Schema validation | uv.window: required fields reject when missing | PASS |
| Schema validation | uv.set: undeclared arguments reject before mutation | PASS |
| Schema validation | uv.set: required fields reject when missing | PASS |
| Schema validation | uv.set: scalar and vector types reject malformed values | PASS |
| Schema validation | uv.inspect: undeclared arguments reject before mutation | PASS |
| Schema validation | uv.inspect: required fields reject when missing | PASS |
| Schema validation | uv.inspect: scalar and vector types reject malformed values | PASS |
| Schema validation | curves.inspect: undeclared arguments reject before mutation | PASS |
| Schema validation | curves.view: undeclared arguments reject before mutation | PASS |
| Schema validation | curves.view: scalar and vector types reject malformed values | PASS |
| Schema validation | animation.sampleTransforms: undeclared arguments reject before mutation | PASS |
| Schema validation | animation.sampleTransforms: required fields reject when missing | PASS |
| Schema validation | animation.sampleTransforms: scalar and vector types reject malformed values | PASS |
| Schema validation | animation.tangent: undeclared arguments reject before mutation | PASS |
| Schema validation | animation.tangent: required fields reject when missing | PASS |
| Schema validation | animation.tangent: scalar and vector types reject malformed values | PASS |
| Schema validation | animation.trajectory: undeclared arguments reject before mutation | PASS |
| Schema validation | animation.trajectory: required fields reject when missing | PASS |
| Schema validation | animation.trajectory: scalar and vector types reject malformed values | PASS |
| Schema validation | view.edgeAngles: undeclared arguments reject before mutation | PASS |
| Schema validation | view.edgeAngles: scalar and vector types reject malformed values | PASS |
| Schema validation | diagnostics.normals: undeclared arguments reject before mutation | PASS |
| Schema validation | diagnostics.normals: required fields reject when missing | PASS |
| Schema validation | diagnostics.replicas: undeclared arguments reject before mutation | PASS |
| Schema validation | diagnostics.replicas: required fields reject when missing | PASS |
| Schema validation | diagnostics.replicas: scalar and vector types reject malformed values | PASS |
| Schema validation | diagnostics.softSelection: undeclared arguments reject before mutation | PASS |
| Schema validation | diagnostics.softSelection: required fields reject when missing | PASS |
| Schema validation | measure.gap: undeclared arguments reject before mutation | PASS |
| Schema validation | measure.gap: required fields reject when missing | PASS |
| Schema validation | measure.gap: scalar and vector types reject malformed values | PASS |

## Re-running and fixing

Run the suite from the repository root after rebuilding the CPU bridge. `--filter=<text>` isolates a case/group; filtered runs do not overwrite this complete report. A failing assertion always makes the process exit nonzero. `--report` refreshes this file with observed totals, source locations and JSON reproducers.

Correct production code in a separate task, then re-run these unchanged assertions. Do not mark the reported failures as expected or relax geometry/history/validation requirements to make this suite green.

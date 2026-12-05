# Native and JS test results — 2026-12-05

This observed snapshot is not an all-features acceptance certificate. Active failures remain enabled. See [NATIVE_TESTING.md](NATIVE_TESTING.md) for reproduction commands and scope.

## Final qualification

Command: `node tests/comprehensive.mjs --scope=all`, without a filter. All 173 stages were selected: **161 PASS / 4 FAIL / 8 BLOCKED**. The result is **FAIL** while the defects below remain.

Both source/test/configuration identities and native build/executable identities stayed unchanged. Build provenance was verified immediately before native tests and again at completion.

- Base commit: `987439c5474e3f06d5c80257eeb5a7a6116943b1`.
- Tested source/test/configuration manifest SHA-256: `3db05a688ee48d097ee372a23b8bcf005009d41d0a17dc41e463d30c30f8844e`.

| Scope | Observed result |
| --- | --- |
| Existing JS CPU suites and source contracts | 133/133 stages PASS |
| Existing shipped WASM suite | PASS |
| New shipped WASM matrix | 212 PASS / 18 FAIL; 230 cases |
| Portable C++ CTest | 24 PASS / 1 FAIL; 25 suites including runner infrastructure |
| Native CPU behavioral checks | 1,976,161 CHECK executions; 4 failed assertions |
| CoreCoverageCombinations | 35,147 assertions PASS |
| SurfaceCoverage | 94,410 assertions; 4 FAIL |
| Common API on real native core | 388 PASS / 104 FAIL; 2580 assertions |
| Original JS API suite through native | 2 PASS / 35 FAIL result entries |
| Node test-runner regressions | 23/23 PASS |
| JS/native HASH interoperability | PASS |
| Windows/DX12, desktop API, browser WebGPU/input/visual lanes | BLOCKED; not executed on this Linux host |

CHECK executions include per-vertex loops, not just independent scenarios. The common API total contains **278 behavioral/native-specific cases** and **214 schema rejection cases**. Its 388 passing cases comprise 174 behavioral cases and 214 schema checks. A successful rejection does not establish a successful command implementation.

No committed native fixtures were missing. Four Windows-specific blocks inside mixed CPU suites were explicitly excluded. Hardware-only native suites remain listed separately. Chromium was absent and its attempted download returned HTTP 403. No software GPU result was substituted.

## Actual native execution coverage

GCC/gcov cumulative execution data covers the clean instrumented CTest, common API and original API runs. This is separate from the final Release-binary orchestration.

| Metric | Observed coverage |
| --- | --- |
| Executable lines | **71.15%**, 25,666/36,072 |
| Compiler-emitted functions | **77.19%**, 1,384/1,793 |
| Production translation units with execution data | 32/32 |
| RMF ribbon plan | 94.53% lines / 87.50% functions |
| Quad spline patch | 99.15% lines / 100% functions |

The denominator excludes test code, third-party libraries, the standard library, Windows UI and GPU rendering. Compiler template/lambda instantiations count as separate emitted functions. This is not a browser JavaScript function-coverage measurement. **All-functions/all-input-combinations coverage has not been achieved.**

## Shared API inventory

The live core registry has 214 commands. In the **common API report**, 33 participate in passing behavioral cases; 181 have rejection evidence without a passing behavioral case. Native C++ unit tests have additional execution coverage. Neither registration nor line hits establish all command semantics. The inventory retains unresolved imports and unqualified operations as unknowns.

`authorData.get` and `fields.readBatch` were invoked but absent from native discovery. Browser and desktop execution remain unqualified until those real environments run the identical suite.

## Fixes exercised by these tests

- Retained native mesh creation and parameter callbacks now keep helper/pointer values alive after registration returns; both previous crash paths have real regression coverage.
- Finite numeric validation, UInt32 bounds and accepted numeric-variant normalization happen before handlers mutate state.
- The JSON bridge validates number grammar, UTF-8, escapes and surrogate pairs and preserves valid Unicode authoring strings.
- `view.project.point` reports the transformed world point in millimetres with Float64 round-trip precision. The desktop override received the same source correction; Windows execution was not available here.
- Reapplying an unchanged effective crease angle creates no Undo entry.
- Existing JS extraction adapters use the actual current dependencies and retain their original assertions and negative controls. Historical source bindings were refreshed only for documented committed drift and current test changes.

`index.html`, the shipped WASM artifact and `Frame.exe` were unchanged. Native production fixes require a Windows rebuild before they affect the shipped desktop executable.

## Remaining native surface failures

`buildQuadPatchGpuTopo` advertises pure-quad output. At `targetCells=6`, both a plane and a torus contain triangular cells, in CAD and Organic modes. These four assertions remain active. Other tested surface invariants pass.

## Remaining common API cases

The following failures include absolute PSR versus incremental behavior, descendant deletion, ignored generator inputs, missing canonical observations, persistence/transfer response differences, scene data, view/material contracts and position animation. Some are missing API observations or unsupported host functionality, not necessarily incorrect geometry. Error summaries below preserve each failing case; full values and stacks are in the generated JSON.

| Case | Failed assertion or observed error |
| --- | --- |
| transforms/absolute-apply/position-rotation-size | absolute position is idempotent |
| transforms/absolute-apply/position-size-rotation | absolute position is idempotent |
| transforms/absolute-apply/rotation-position-size | absolute rotation is idempotent |
| transforms/absolute-apply/rotation-size-position | absolute rotation is idempotent |
| transforms/absolute-apply/size-position-rotation | absolute size is idempotent |
| transforms/absolute-apply/size-rotation-position | absolute size is idempotent |
| hierarchy/delete-subtree/group | ancestor+descendant Delete keeps only unrelated object |
| hierarchy/delete-subtree/cube | ancestor+descendant Delete keeps only unrelated object |
| hierarchy/delete-subtree/circle | ancestor+descendant Delete keeps only unrelated object |
| web-api/mesh-inspection/auto | inspection returns actual vertex coordinates and triangle indices: {"name":"Exact vertices","vertices":4,"logicalVertices":4,"edges":6,"triangles":4,"creaseAngleDeg":180,"hasAuthoredUv":false,"boundaryEdges":0,"nonManifoldEdges":0,"closed":true} |
| web-api/mesh-inspection/texture | inspection returns actual vertex coordinates and triangle indices: {"name":"Exact vertices","vertices":4,"logicalVertices":4,"edges":6,"triangles":4,"creaseAngleDeg":180,"hasAuthoredUv":false,"boundaryEdges":0,"nonManifoldEdges":0,"closed":true} |
| uv/exact-explicit-corners | explicit UV inspection returns every corner: {"hasAuthoredUv":true,"islands":4,"coverage":0.0002,"flippedTris":0,"hasCustomUvProjection":false} |
| formats/transfer-chunks-release | transfer chunk offset and byte count advance exactly: {"id":"8","offset":0,"bytes":31,"total":647,"eof":false,"data":"AwBjBVPTrn4nPK9psBQqu-WWBAAAAAAAAAABAAAABA"} |
| generator/extrude/square/nested=false | generator owns every input |
| generator/extrude/square/nested=true | generator owns every input |
| generator/extrude/circle/nested=false | generator owns every input |
| generator/extrude/circle/nested=true | generator owns every input |
| generator/lathe/square/nested=false | generator owns every input |
| generator/lathe/square/nested=true | generator owns every input |
| generator/lathe/circle/nested=false | generator owns every input |
| generator/lathe/circle/nested=true | generator owns every input |
| generator/sweep/square/nested=false | generator owns every input |
| generator/sweep/square/nested=true | generator owns every input |
| generator/sweep/circle/nested=false | generator owns every input |
| generator/sweep/circle/nested=true | generator owns every input |
| spline/tangents/circle/hard | spline inspection exposes authored vertices and segments: {"vertices":4,"segments":4,"cells":0,"isSurfacePatch":false,"subdiv":6} |
| spline/tangents/circle/soft | spline inspection exposes authored vertices and segments: {"vertices":4,"segments":4,"cells":0,"isSurfacePatch":false,"subdiv":6} |
| spline/tangents/circle/equal | spline inspection exposes authored vertices and segments: {"vertices":4,"segments":4,"cells":0,"isSurfacePatch":false,"subdiv":6} |
| spline/tangents/square/hard | spline inspection exposes authored vertices and segments: {"vertices":4,"segments":4,"cells":0,"isSurfacePatch":false,"subdiv":6} |
| spline/tangents/square/soft | spline inspection exposes authored vertices and segments: {"vertices":4,"segments":4,"cells":0,"isSurfacePatch":false,"subdiv":6} |
| spline/tangents/square/equal | spline inspection exposes authored vertices and segments: {"vertices":4,"segments":4,"cells":0,"isSurfacePatch":false,"subdiv":6} |
| persistence/base64/group | Provide path, url, or base64 |
| persistence/base64/cube | Provide path, url, or base64 |
| persistence/base64/circle | Provide path, url, or base64 |
| persistence/base64/extrude | Provide path, url, or base64 |
| docs/persistence/base64/"ASCII text" | Provide path, url, or base64 |
| docs/persistence/base64/"Модель 🔩\nSecond line" | Provide path, url, or base64 |
| docs/persistence/base64/"Quote \" slash \\" | Provide path, url, or base64 |
| docs/persistence/base64/"é\n\tΩ" | Provide path, url, or base64 |
| docs/persistence/base64/"" | Provide path, url, or base64 |
| docs/persistence/base64/"𝄞😀" | Provide path, url, or base64 |
| fields/CAS/name | Unknown parameter 'owner' for tool 'fields.read' |
| fields/CAS/visible | Unknown parameter 'owner' for tool 'fields.read' |
| fields/CAS/param:size x | Unknown parameter 'owner' for tool 'fields.read' |
| fields/atomic-batch-and-late-invalid-item | Unknown tool: fields.readBatch |
| author-data/CAS-history/scene | Unknown tool: authorData.get |
| author-data/CAS-history/object | Unknown tool: authorData.get |
| materials/rough=0/metal=0 | material create exposes a stable UID: {"id":0,"material":"b467d5a48d1444bb6fdfdcdfef91454e","name":"Shared material"} |
| materials/rough=0/metal=100 | material create exposes a stable UID: {"id":0,"material":"826f0d71fe83ab36a1c90b6c7effcb65","name":"Shared material"} |
| materials/rough=50/metal=0 | material create exposes a stable UID: {"id":0,"material":"98b0dc288e3e0ca720e87ee39455c279","name":"Shared material"} |
| materials/rough=50/metal=100 | material create exposes a stable UID: {"id":0,"material":"9e7b2671525ae9602fae9d16bc1a0673","name":"Shared material"} |
| materials/rough=100/metal=0 | material create exposes a stable UID: {"id":0,"material":"7db4dd7f26ef929d8a697ce5ecaac317","name":"Shared material"} |
| materials/rough=100/metal=100 | material create exposes a stable UID: {"id":0,"material":"329b4572f5feeda3633ce3963de88a54","name":"Shared material"} |
| views/index=0/shading=solid | view response confirms requested projection and shading: {"message":"Viewport updated"} |
| views/index=0/shading=wireframe | Unknown shading mode: wireframe |
| views/index=0/shading=solid-wire | view response confirms requested projection and shading: {"message":"Viewport updated"} |
| views/index=0/shading=isoparms | view response confirms requested projection and shading: {"message":"Viewport updated"} |
| views/index=0/shading=solid-isoparms | view response confirms requested projection and shading: {"message":"Viewport updated"} |
| views/index=0/shading=off | view response confirms requested projection and shading: {"message":"Viewport updated"} |
| views/index=0/shading=render | view response confirms requested projection and shading: {"message":"Viewport updated"} |
| views/index=0/shading=render-wire | view response confirms requested projection and shading: {"message":"Viewport updated"} |
| views/index=0/shading=render-isoparms | view response confirms requested projection and shading: {"message":"Viewport updated"} |
| views/index=1/shading=solid | view response confirms requested projection and shading: {"message":"Viewport updated"} |
| views/index=1/shading=wireframe | Unknown shading mode: wireframe |
| views/index=1/shading=solid-wire | view response confirms requested projection and shading: {"message":"Viewport updated"} |
| views/index=1/shading=isoparms | view response confirms requested projection and shading: {"message":"Viewport updated"} |
| views/index=1/shading=solid-isoparms | view response confirms requested projection and shading: {"message":"Viewport updated"} |
| views/index=1/shading=off | view response confirms requested projection and shading: {"message":"Viewport updated"} |
| views/index=1/shading=render | view response confirms requested projection and shading: {"message":"Viewport updated"} |
| views/index=1/shading=render-wire | view response confirms requested projection and shading: {"message":"Viewport updated"} |
| views/index=1/shading=render-isoparms | view response confirms requested projection and shading: {"message":"Viewport updated"} |
| views/index=2/shading=solid | view response confirms requested projection and shading: {"message":"Viewport updated"} |
| views/index=2/shading=wireframe | Unknown shading mode: wireframe |
| views/index=2/shading=solid-wire | view response confirms requested projection and shading: {"message":"Viewport updated"} |
| views/index=2/shading=isoparms | view response confirms requested projection and shading: {"message":"Viewport updated"} |
| views/index=2/shading=solid-isoparms | view response confirms requested projection and shading: {"message":"Viewport updated"} |
| views/index=2/shading=off | view response confirms requested projection and shading: {"message":"Viewport updated"} |
| views/index=2/shading=render | view response confirms requested projection and shading: {"message":"Viewport updated"} |
| views/index=2/shading=render-wire | view response confirms requested projection and shading: {"message":"Viewport updated"} |
| views/index=2/shading=render-isoparms | view response confirms requested projection and shading: {"message":"Viewport updated"} |
| views/index=3/shading=solid | view response confirms requested projection and shading: {"message":"Viewport updated"} |
| views/index=3/shading=wireframe | Unknown shading mode: wireframe |
| views/index=3/shading=solid-wire | view response confirms requested projection and shading: {"message":"Viewport updated"} |
| views/index=3/shading=isoparms | view response confirms requested projection and shading: {"message":"Viewport updated"} |
| views/index=3/shading=solid-isoparms | view response confirms requested projection and shading: {"message":"Viewport updated"} |
| views/index=3/shading=off | view response confirms requested projection and shading: {"message":"Viewport updated"} |
| views/index=3/shading=render | view response confirms requested projection and shading: {"message":"Viewport updated"} |
| views/index=3/shading=render-wire | view response confirms requested projection and shading: {"message":"Viewport updated"} |
| views/index=3/shading=render-isoparms | view response confirms requested projection and shading: {"message":"Viewport updated"} |
| animation/position/hard/axis=0 | symmetric position keys interpolate at frame 15: {"actual":[0,0,0],"expected":[25,0,0]} |
| animation/position/hard/axis=1 | symmetric position keys interpolate at frame 15: {"actual":[0,0,0],"expected":[0,25,0]} |
| animation/position/hard/axis=2 | symmetric position keys interpolate at frame 15: {"actual":[0,0,0],"expected":[0,0,25]} |
| animation/position/soft/axis=0 | symmetric position keys interpolate at frame 30: {"actual":[0,0,0],"expected":[50,0,0]} |
| animation/position/soft/axis=1 | symmetric position keys interpolate at frame 30: {"actual":[0,0,0],"expected":[0,50,0]} |
| animation/position/soft/axis=2 | symmetric position keys interpolate at frame 30: {"actual":[0,0,0],"expected":[0,0,50]} |
| validation/scene.create/{"type":"cube","params":{"unknownParameter":42}} | scene.create rejects invalid input |
| validation/mesh.create/{"vertices":[0,0,0,1,0,0,0,1,0],"indices":[0,1,1.5]} | mesh.create rejects invalid input |
| validation/mesh.create/{"vertices":[0,0,0,1,0,0,0,1,0],"indices":[0,1,2],"creaseAngle":181} | mesh.create rejects invalid input |
| validation/view.set/{"mode":"invalid"} | view.set rejects invalid input |
| validation/view.set/{"index":999999} | view.set rejects invalid input |
| validation/material.create/{"params":{"rough":-1}} | material.create rejects invalid input |
| validation/material.create/{"params":{"metal":101}} | material.create rejects invalid input |
| validation/material.create/{"params":{"ior":0}} | material.create rejects invalid input |
| validation/material.create/{"params":{"bogus":42}} | material.create rejects invalid input |

## Remaining shipped WASM cases

Valid empty solids are reported as `Boolean evaluation failed` instead of a valid empty mesh. The matrix requires zero output triangles and independently calculated zero volume. These are direct WASM API observations, not a claim that the browser UI cannot recover through another path.

| Case | Observed error |
| --- | --- |
| Boolean SUBTRACT scale=0.001 shift=0 reversed=false | Error: Boolean evaluation failed |
| Boolean SUBTRACT scale=0.001 shift=0 reversed=true | Error: Boolean evaluation failed |
| Boolean INTERSECT scale=0.001 shift=1 reversed=false | Error: Boolean evaluation failed |
| Boolean INTERSECT scale=0.001 shift=1 reversed=true | Error: Boolean evaluation failed |
| Boolean INTERSECT scale=0.001 shift=2 reversed=false | Error: Boolean evaluation failed |
| Boolean INTERSECT scale=0.001 shift=2 reversed=true | Error: Boolean evaluation failed |
| Boolean SUBTRACT scale=1 shift=0 reversed=false | Error: Boolean evaluation failed |
| Boolean SUBTRACT scale=1 shift=0 reversed=true | Error: Boolean evaluation failed |
| Boolean INTERSECT scale=1 shift=1 reversed=false | Error: Boolean evaluation failed |
| Boolean INTERSECT scale=1 shift=1 reversed=true | Error: Boolean evaluation failed |
| Boolean INTERSECT scale=1 shift=2 reversed=false | Error: Boolean evaluation failed |
| Boolean INTERSECT scale=1 shift=2 reversed=true | Error: Boolean evaluation failed |
| Boolean SUBTRACT scale=1000 shift=0 reversed=false | Error: Boolean evaluation failed |
| Boolean SUBTRACT scale=1000 shift=0 reversed=true | Error: Boolean evaluation failed |
| Boolean INTERSECT scale=1000 shift=1 reversed=false | Error: Boolean evaluation failed |
| Boolean INTERSECT scale=1000 shift=1 reversed=true | Error: Boolean evaluation failed |
| Boolean INTERSECT scale=1000 shift=2 reversed=false | Error: Boolean evaluation failed |
| Boolean INTERSECT scale=1000 shift=2 reversed=true | Error: Boolean evaluation failed |

## Original JS suite through native

Original assertions remain in their owning suite. Bootstrap failures are recorded without preventing later groups from being attempted. Browser DOM and hardware assertions are not replaced with CPU results.

| Failed result entry | Observed error |
| --- | --- |
| startup API contract | TypeError: Cannot read properties of undefined (reading 'shadings') |
| versioned discoverable API | Assertion returned false |
| API contract | Error: versioned discoverable API |
| square builds without error | Assertion returned false |
| Library primitives | Error: square builds without error |
| Transactions and hierarchy | Error: Missing required parameter 'id' for command 'diagnostics.mesh' |
| Parametric conversion | Error: Invalid JSON argument type for 'ids' in tool 'scene.select' |
| Generators reuse spline cages | Error: Invalid JSON argument type for 'inputs' in tool 'scene.create' |
| Spline editing and connected selection | Error: Missing required parameter 'id' for command 'scene.convert' |
| Patch source aliases | Error: Missing required parameter 'id' for command 'scene.convert' |
| Authored cage replacement | Error: Missing required parameter 'id' for command 'scene.convert' |
| Mesh GPU auto | TypeError: Cannot read properties of undefined (reading 'storage') |
| Mesh GPU texture | TypeError: Cannot read properties of undefined (reading 'storage') |
| Lights, views and HASH round trip | TypeError: Cannot read properties of undefined (reading '0') |
| OBJ import | Error: Provide path, url, or base64 |
| Binary STL import and errors | Error: Provide path, url, or base64 |
| Unique spline patch load | TypeError: Cannot read properties of undefined (reading 'cells') |
| view regression suite | Error: Unknown shading mode: wireframe |
| Polygon Boolean union | Error: Invalid JSON argument type for 'ids' in tool 'scene.select' |
| Polygon Boolean subtract | Error: Invalid JSON argument type for 'ids' in tool 'scene.select' |
| Polygon Boolean intersect | Error: Invalid JSON argument type for 'ids' in tool 'scene.select' |
| Boolean material provenance | Error: Invalid JSON argument type for 'ids' in tool 'scene.select' |
| GPU disjoint Boolean | Error: Invalid JSON argument type for 'ids' in tool 'scene.select' |
| Spline Boolean union | Error: Invalid JSON argument type for 'ids' in tool 'scene.select' |
| Spline Boolean subtract | Error: Invalid JSON argument type for 'ids' in tool 'scene.select' |
| Spline Boolean intersect | Error: Invalid JSON argument type for 'ids' in tool 'scene.select' |
| Nested empty Boolean | Error: Invalid JSON argument type for 'ids' in tool 'scene.select' |
| Outline undo and downstream Extrude | Error: Missing required parameter 'id' for command 'scene.convert' |
| Spatial Outline | Error: Missing required parameter 'id' for command 'scene.convert' |
| Imported surface recognition with exact Undo | Error: Missing required parameter 'id' for command 'scene.convert' |
| Independent Solid and lines UI, views and HASH | TypeError: Cannot read properties of null (reading 'getElementById') |
| Solid modes retain native instances, picking and camera navigation | Error: Invalid JSON argument type for 'ids' in tool 'scene.select' |
| Independent helper and light switches | TypeError: Cannot read properties of null (reading 'querySelectorAll') |
| Camera exports on the viewport GPUDevice | Assertion returned false |
| Shared-device Camera image and pixels | Error: Camera exports on the viewport GPUDevice |

## Evidence snapshot identities

These JSON/XML files are generated under ignored `tests/results/` and uploaded by CI. Hashes identify this run; they are not golden expected results for later runs.

| Report | SHA-256 |
| --- | --- |
| comprehensive-all.json | `3ef98666330b5f9e7937fc0cf68b1f48ba5c9cb497ef5621b3717748961f0828` |
| native-coverage.json | `cb1c16200e4af3508c67fca5f305ec534a84b201d7792fd6f600e2a522dc7792` |
| native-cpu-coverage.xml | `bcaa7efb169eac52255366be5360a52076aad6b18630dbd668d35c486528c977` |
| native-shared.json | `808b8599afd7df5aff5476032d4a850eb171e52110e2b11dc638c195da73641f` |
| native-legacy.json | `c022f309de505a9cd381ce207170cf3a5e33b31a717dcdbc758930fbceb11be5` |
| wasm-contract-matrix.json | `524fbe3ae122a9bd8063dc766d7e83595110da3171add7782bf57919b620b151` |
| coverage-inventory.json | `4c9fa853fc3acf657ecebebe21d61e8d7ecc8f4d9003649db73dbafa5ff39bf0` |
| native-cpu-build-receipt.json | `54c3954bf0b390d82ff73dc5c78e7ba71187d8ee9683fede80a235e81b5723d9` |
| native-coverage-build-receipt.json | `6e446c32bb9d8fb4f4ca187b03b5ef3daa0790d6838771e5349def75f8b5325e` |

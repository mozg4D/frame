# Frame unified core plan

## Baseline

The Windows editor and the PWA build the same C++23 libraries from [core_sources.cmake](native/src/core_sources.cmake). The native host uses DX12. The browser loads the optimized WebAssembly module embedded in [index.html](index.html) and uses WebGPU.

Measure the live pair with [runtime-pair](tests/runtime-pair.mjs). The source ID covers portable sources, WASM adapters, shared shaders and build inputs. Verify the web shell bytes in the native exporter separately. A matching ID establishes the build inputs. Operation-level tests establish whether both hosts actually use a common implementation.

## Architecture

| Layer | Responsibility |
| --- | --- |
| [Command catalogue](native/src/editor/command_catalog.cpp) | Stable operation IDs, schemas, defaults, validation and generated discovery data |
| [Editor](native/src/editor) and [scene](native/src/scene) | Document state, transforms, authored units, command service, transactions, replay and history accounting |
| [Geometry](native/src/geometry) and [I/O](native/src/io) | Geometry kernels, tessellation, planar triangulation, file codecs and interchange |
| [WASM session](native/wasm/wasm_document_api.cpp) | One document per module instance, binary requests, host suspensions, replies, revisions and leased GPU resources |
| Browser and Windows | Input capture, IME, window and popup lifecycles, clipboard, grants and streams, GPU allocation, command submission and presentation |
| [Shared shaders](native/shaders/shared) | Portable GPU math and kernels. Verify generated WGSL and compiled DXIL against hardware output. |
| [Hub](MCP_HUB_SPEC.md) | Session discovery and transport, client permissions, request identity and external schemas |

### Data and call boundaries

- Prefer borrowed typed data, spans, existing GPU buffers and batched calls. Use FrameValue for necessary dynamic values and binary HASH for documents, snapshots and transfers.
- Parse JSON once on entry to external protocols and formats. Encode once on exit. Preserve ordering, absent and empty values, identifiers, typed arrays and Float64. Internal equality, history, cache keys and sizing use typed data.
- Keep diagnostic collection on demand. Use `frameAI.call("diagnostics.frame")` for live timings. Scope legacy dataset probes to the test that needs them.
- Model each browser suspension explicitly. The active command owns its pending replies. An independent collaboration or documentation request must leave its ticket, dirty slots and evictions intact. On cancel or rejection release the pending resources once.
- Preserve the single GPU device and canonical buffers. Transfer only the ranges required by an operation. Avoid retaining host polygon mirrors after upload.
- Base allocation checks on actual byte counts, available storage and representable offsets. Keep format, numerical, GPU and history invariants. Never truncate a document or silently drop work to meet a fixed object count.

## Execution order

For each change, trace input, command, mutation, publication, Undo and replay on both hosts. Move the decision into its portable owner, remove superseded writers and test the exact live call path. A wrapper that forwards an entire edit back to JavaScript leaves that edit open.

1. Check atomic history under pressure, cancellation and Redo before extending mutation paths. Test the next edit after rollback.
2. Reconcile the live command and shader inventory. Review UI-only actions, workers, programs and file watchers alongside the public API.
3. Eliminate remaining host-owned decisions in authoring, selection, transform publication, geometry, materials and animation. Keep resource bindings and presentation in the adapters. Check both polygon storage backends.
4. Verify equivalent file output, platform effects and recovery after failures. Exercise both directions of HASH exchange and reopen the resulting files.
5. Compare final link maps, actual input, hardware pixels, selection, exports, startup and gesture latency on the built pair. Record untested paths explicitly.

## Command coverage

[Inventory tooling](tools/inventory/contracts.py) reads this table. Add each public name exactly once. The family assignment is a review index. Check the catalogue and live owner when changing an operation.

| Work | Family | Count | Canonical names |
| --- | --- | ---: | --- |
| U0–U2 | Transactions | 2 | `api.batch` `edit.history` |
| U2–U3 | Object lifecycle and placement | 14 | `edit.copy` `edit.paste` `scene.catalogue` `scene.create` `scene.delete` `scene.duplicate` `scene.group` `scene.inspect` `scene.select` `scene.ungroup` `scene.update` `transform.apply` `transform.set` `transform.setLiveBatch` |
| U3 | Component selection | 5 | `selection.invert` `selection.loop` `selection.pick` `selection.rectangle` `selection.soft` |
| U4 | Modeling | 20 | `diagnostics.mesh` `diagnostics.normals` `diagnostics.replicas` `diagnostics.softSelection` `geometry.bevel` `mesh.create` `mesh.edit` `mesh.inspect` `mesh.replace` `mesh.toSplinePatch` `scene.connect` `scene.convert` `spline.border` `spline.delete` `spline.inspect` `spline.lineCut` `spline.outline` `spline.rebuild` `spline.replace` `spline.tangents` |
| U4 | Engineering | 3 | `belt.route` `measure.gap` `stock.audit` |
| U5 | Appearance | 14 | `diagnostics.appearance` `diagnostics.materials` `material.assign` `material.create` `material.remove` `material.rename` `material.surfaces` `material.texture` `uv.inspect` `uv.renderTemplate` `uv.set` `uv.transform` `uv.unwrap` `uv.window` |
| U6 | Timeline and simulation | 19 | `animation.capture` `animation.inspect` `animation.key` `animation.loop` `animation.pause` `animation.play` `animation.sampleTransforms` `animation.seek` `animation.tangent` `animation.trajectory` `curves.inspect` `curves.view` `morph.edit` `morph.importSkeleton` `physics.configure` `physics.inspect` `physics.reset` `physics.setMasses` `physics.step` |
| U7 | Files and instances | 20 | `diagnostics.import` `instance.files` `scene.export` `scene.export.read` `scene.export.release` `scene.file` `scene.file.cancel` `scene.file.changes` `scene.file.reload` `scene.file.request` `scene.file.sync` `scene.file.wait` `scene.host.connect` `scene.host.disconnect` `scene.merge` `scene.new` `scene.open` `scene.save` `scene.saveAs` `scene.share` |
| U8 | Views and output | 13 | `diagnostics.frame` `diagnostics.pixels` `render.export` `render.inspect` `render.pixels` `render.start` `render.stop` `view.pick` `view.project` `view.set` `view.solo` `view.window` `view.windows` |
| U9 | Records and Doc | 17 | `authorData.get` `authorData.inspect` `authorData.replace` `docs.create` `docs.delete` `docs.get` `docs.inspect` `docs.replace` `docs.search` `docs.update` `fields.list` `fields.read` `fields.readBatch` `fields.write` `tag.list` `tag.read` `tag.set` |
| U9 | Extensions | 14 | `plugins.command` `plugins.create` `plugins.describe` `plugins.list` `programs.describe` `programs.invoke` `programs.job` `programs.panel` `programs.restart` `programs.start` `programs.status` `programs.stop` `programs.surfaces` `programs.terminateContext` |
| U10 | Discovery and collaboration | 12 | `app.describe` `collab.claim` `collab.claims` `collab.events` `collab.join` `collab.leave` `collab.message` `collab.participants` `collab.release` `collab.request` `collab.run` `collab.update` |

## Delivery and verification

- Install development dependencies with `npm ci`. CPU fixtures read the embedded module from the working shell.
- Run `native\build-wasm.cmd speed --deploy` for the browser core. It uses LTO, section garbage collection and Binaryen optimization. Keep optional linker maps outside the shipped module. Run `node tests/runtime-pair.mjs --web-only` to verify source identity and module integrity.
- Run `npm run build:pair` on Windows for the paired release. Keep builds in a given Ninja directory sequential. The generated editor files are release assets. Keep them out of Git.
- The PWA shell embeds the compressed module. Its service worker, manifest and optional assets use the hosted application scope. Update `frame-version` and the service worker version together. For a portable offline editor, run `node tools/standalone-editor.mjs`. This explicitly packages the editor, plugins, stock assets and optional font pack into `native/build/offline/index.html`. The regular build only creates a temporary offline copy during verification. Save as HTML exports a scene Player. Use HASH for editable documents.
- Verify with `node tests/standalone-editor.mjs --binary=Frame.exe`. Compare release hashes and hosted bytes with the published commit.
- Follow the [test policy](tests/README.md), [test environments](tests/NATIVE_TESTING.md) and [host contracts](native/WEB_SYNC.md). Record failures and skipped hardware tests separately. Verify UI actions on release, Escape, capture loss and focus loss. Include negative input, replacement and Undo tests.
- For speed or size changes record build mode, input identity, cumulative peak allocations, native file and overlay bytes, raw and compressed module sizes, export count, first frame and interaction times. Use matched fixtures and separate CPU, GPU and presentation latency. Keep rendering quality unchanged.

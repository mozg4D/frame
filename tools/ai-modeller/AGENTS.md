# Offline AI modeller contracts

This directory is an explicitly authorized CPU authoring tool. Its temporary CPU mesh and software renderer are separate from Frame's interactive runtime. The repository's native WebGPU ownership rules still apply to the application; do not introduce these CPU previews into the editor or alter editor behavior to support this tool.

## Native source and authoring

- `kernel.mjs` extracts the numeric spline factory and primitive defaults from the selected local `index.html`. `hash.mjs` extracts native codecs, metadata validation, affine helpers, and material definitions. Keep those algorithms authoritative; do not copy, approximate, or replace the surface evaluator or invent a parallel HASH format.
- Fail explicitly when source boundaries or required native declarations change. Record the selected Frame source hash in build/export reports. No DOM, browser, GPU, worker, or network initialization belongs in ordinary project edits, builds, renders, or HASH operations.
- The persisted source is a millimetre project with native cubic controls, relative handles, sequences, flags, and approximation data. Temporary cells and meshes are derived; `canonicalCage` removes cached surface-cell plans so CPU preview follows the resolver used after native reopening.
- Preserve IDs, signed zero, finite numeric values, materials, and supported native metadata. Validate the ID counter before mutation; adding a control must never overwrite an existing ID. Native free handles have `in`/`out` vectors, not a single vector.
- `edit.mjs` edits a private candidate and validates the whole batch before persistence. A failed operation must not change the original project or replace its file. `writeJSON` publishes through a temporary file; the `.previous` mechanism is one reversible version swap, not an unlimited Undo stack.
- Surface failure is a diagnostic during authoring. `buildProject` retains the real cage and reports an incomplete component without fabricating a mesh. Draft projects may contain isolated controls; report actual orphan controls as draft warnings while continuing to reject other invalid topology. Explicit `surface: false` is a wire component and permits point-only HASH exchange with at least one control. Surface components must pass strict native validation and rebuilding before export. Keep wire-only and invalid-surface results distinguishable.

## Preview and reference semantics

- Tool coordinates are X right, Y up, Z forward; `front` views from +Z. This is deliberately distinct from the editor's historical named-view mapping. Cameras are orthographic; `direction` is target-to-viewer, `span` is vertical world extent, and explicit target/span are required for calibrated comparisons.
- Render the native evaluated positions and actual cubic controls. Do not retouch the rendered geometry or use a generated image as evidence of the model's shape. Temporary tessellation is acceptable for CPU rasterization.
- All surface/curve visibility uses the CPU z-buffer. Hidden curves and controls stay hidden unless `xray` is explicit. Wire curves create no surface-mask coverage. Free handles are visible only for native in/out sides not owned by an incident segment.
- Native corner normals take precedence. Area-weighted fallback normals and simple two-sided lighting are preview approximations, not evidence of exact native seam shading, outward winding, or solid topology. Reports must retain that distinction.
- Reference paths are resolved relative to their owning project/camera file, not a later output directory. Preserve the image rectangle/aspect ratio; do not silently stretch a reference or claim automatic calibration. An error in surface building must remain visible in reports even when the cage can still be rendered.

## HASH boundary

- Use native Group / SplinePatch / editable Spline hierarchy for surfaces, and native editable Splines for explicit wire parts. Export no baked replacement mesh.
- The adapter supports a declared subset, not arbitrary Frame scenes. Preserve supported identities, pivots, saved viewport/unit settings, material parameters, and material sharing. Reject unsupported object transforms, authoring, appearance, or hierarchy before publication; do not silently drop records.
- Recoloring a component that shares a native material must not alter unrelated components. Preserve unchanged shared identities; separate the edited material when required by the adapter's contract.
- Native codec/metadata validation and matching CPU surface fingerprints are distinct from opening the result in Frame's GPU browser. Never report the former as the latter. Keep source-byte identity with test evidence.

## Optional depth

- `depth.py` is optional and must use `CPUExecutionProvider` exclusively. Keep the upstream revision pinned, downloads opt-in, local-model support available, and weight hashes/provider/timings in reports. Download no executable model Python code.
- Relative monocular depth is guidance only. Do not label its values millimetres or imply camera calibration, confidence estimation, multiview fusion, or automatic spline fitting. Weights and caches do not belong in the repository.

## Verification

- Keep code, comments, CLI text, fixtures, and documentation in English. Keep README examples aligned with actual option forwarding and operation fields; the code owns exact schemas.
- Use focused project/edit, HASH, and CPU-renderer tests for the changed contracts. Protect failed-edit rollback, native identity and numeric persistence, unsupported-HASH rejection, depth ordering, cubic shape, wire/draft rendering, and calibrated reference paths.
- Inspect actual native-kernel renders for geometry changes. Test an optional depth change with real inference when weights are available; an import check does not prove execution. Do not add browser/GPU or application-wide test requirements for changes confined to this CPU tool.
- Do not add historical test counts or timing claims to these contracts. Report measured performance with the scene, dimensions, mode, hardware context, and source identity. Do not treat triangle incidence checks as a self-intersection or manufacturing certificate.

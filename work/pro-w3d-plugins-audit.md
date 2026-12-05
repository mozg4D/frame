# W3D plugin contract audit

## Result and scope

The Linux audit executed **241 checks: 167 PASS, 64 FAIL, 10 SKIP**, with process exit code **1**. The failures are retained as failing assertions; there is no expected-failure allowlist. The 64 assertions represent the grouped findings below, not 64 independent defects. In particular, 49 failures repeat shared Native host incompatibilities across the eleven packages. Two failures are explicitly identified as visual colour-review heuristics.

The tested production revision is **`a6b365c1505aebabcc9f8ff6a05c0c6791ab2a0a`** (`origin/main` when the work branch was created). The requested `git fetch origin && git checkout -B pro/w3d origin/main` was completed. Repository changes are restricted to:

- `tests/pro-w3d-plugins-contract.mjs`
- `work/pro-w3d-plugins-audit.md`

No production code, manifest, icon, native source, existing test, or baseline was changed. The suite hashes 54 source/instruction inputs before and after execution and fails if any of them changes. Build outputs, diagnostic package copies, and machine-readable execution output were kept outside the repository.

The audit read `AGENTS.md`, `plugins/AGENTS.md`, all eleven `plugins/<id>/AGENTS.md`, and `native/AGENTS.md`. Requirements are interpreted from their owning symbols and call sites. References below name both symbols and source locations at the audited revision; line numbers are navigation aids, not architectural contracts.

**Native result:** the actual compiled `frame_core_bridge`, using production `PluginHost` and the command bus, discovers **0/11** canonical packages. A separate disposable fixture proves that the native parser can register all eleven exact manifest payloads when additionally named `manifest.json`; it then exposes further metadata and runtime incompatibilities. This diagnostic fixture does not establish successful production loading.

## Execution and reproduction

| Item | Observed value |
| --- | --- |
| Execution date | 2026-12-05 |
| Full run start / finish, UTC | 16:26:27.544 / 16:26:28.926 |
| Platform | Linux x64 |
| Node | v24.22.3 |
| Compiler | GCC 14.2.0 |
| CMake / Ninja | 4.5.1 / 1.13.2 |
| Native configuration | `FRAME_CPU_TESTS_ONLY=ON`, Debug, `-O0 -g1` |
| Native binary | `/tmp/frame-w3d-build/frame_core_bridge` |
| Native binary SHA-256 | `a41cb3cacdc0147f1f9eb08e20db7702bbf67386404936e161e6ef3bbe57004f` |
| meshoptimizer | v1.3, commit `9e1f07b159d3cb777f1c67ed31fc11fd117986f4` |
| Test result | `167 PASS / 64 FAIL / 10 SKIP`, exit 1 |
| Worker setup, transport, cleanup failures | None |
| Browser / WebGPU / DX12 / Windows execution | Not performed |

The elapsed interval is an execution record, not a performance qualification or latency guarantee.

The bridge was built from the unchanged repository, with the toolchain and meshoptimizer installed outside the checkout:

```bash
/tmp/frame-w3d-toolchain/cmake/data/bin/cmake \
  -S native -B /tmp/frame-w3d-build -G Ninja \
  -DCMAKE_MAKE_PROGRAM=/tmp/frame-w3d-toolchain/bin/ninja \
  -DFRAME_CPU_TESTS_ONLY=ON \
  -DFRAME_MESHOPT_DIR=/tmp/frame-w3d-meshoptimizer \
  -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_FLAGS_DEBUG='-O0 -g1'

/tmp/frame-w3d-toolchain/cmake/data/bin/cmake \
  --build /tmp/frame-w3d-build --target frame_core_bridge -j 3

node --check tests/pro-w3d-plugins-contract.mjs

FRAME_NATIVE_CORE_BRIDGE=/tmp/frame-w3d-build/frame_core_bridge \
  node tests/pro-w3d-plugins-contract.mjs \
  --json=/tmp/frame-w3d-final.json
```

With an existing bridge, use either `FRAME_NATIVE_CORE_BRIDGE` or `--bridge=/absolute/path/frame_core_bridge`. The suite also searches common build directories and `PATH`. It uses Node builtins and the existing `tests/native-bridge.mjs` transport; no npm installation is required. Run it with Node 22 or later. Paths are resolved relative to the test file, so the invocation does not depend on the current working directory.

The default includes all five sections. Missing native binaries are **FAIL**, not SKIP. A deliberate CPU/Web-only subset is available as `--section=web,cam,simulation,fields`; such a run cannot support a Native loading claim. `--json=<path>` is optional and records individual outcomes, diagnostics, qualification scope, and source hashes. The suite does not write `tests/results` or change the project's baseline files. The explicit `--json` destination should be outside the checkout when preserving this task's two-file restriction.

## Coverage matrix

All eleven packages pass manifest shape, local asset resolution, lazy Web discovery, native **32 x 32** SVG dimensions, non-scaled `viewBox`, actual `objectColor()` selection from `frameObjectPalette`/plugin colours, and real module activation under the CPU host adapter. The colour appearance exceptions are separate from geometric icon sizing. Activation is idempotent and creates no scene owners, commits, GPU buffers, or GPU submissions in this fixture.

`P/F/S` counts below include each plugin's Web, CPU, and Native assertions. Every plugin has four Native failures: canonical discovery, metadata preservation, usable owner/runtime identity, and rejection of an undeclared object type. Shared checks are counted in their own row.

| Plugin | Operations / object types / tags | P/F/S | Actual CPU execution on valid minimal input | Additional failures beyond the four shared Native failures |
| --- | --- | --- | --- | --- |
| `3d-printer` | 5 / 1 / 0 | 13 / 7 / 1 | Production layer arithmetic, build-bound capture/signature, invalid-slice preflight, owned-result retirement | Physical authoring bounds W01; shared field schema W06; shader-error activation W05 |
| `atomic` | 18 / 6 / 0 | 13 / 6 / 1 | Production atom records, nonempty water coordinates, stable IDs, detached reads, two-world isolation, zero-time step | Generic Force speed limit W02; shared field schema W06 |
| `cfd` | 15 / 1 / 0 | 15 / 4 / 1 | Production pressure-axis solve, graded grids, affine physical metric, nonempty cube capture, detached status | None in the exercised CPU/Web scope |
| `circuit` | 27 / 12 / 0 | 12 / 6 / 1 | Production binary authoring/connectivity, Ground/disconnection, all eleven symbol meshes, explicit authoring-only solver rejection | Schema admission and concrete empty-name mutation, both W03 |
| `cut` | 7 / 1 / 2 | 15 / 5 / 0 | Real CPU contour planner, rectangle/hole/obstacle/kerf cases, actual embedded Outline kernel, G-code/time | Second icon hue W09, visual-review heuristic |
| `magneto` | 22 / 3 / 1 | 16 / 5 / 1 | Nonlinear magnetostatic CPU solve, current continuity and Biot-Savart, SI materials/fields, owner relations | Finite material value overflows Float32, W04 |
| `mill` | 9 / 1 / 2 | 14 / 6 / 1 | Flat/Ball/V cutter geometry, continuous swept distance, real motion/G-code stream, physical pass spacing | Shared field schema W06; icon family accent W08 |
| `optics` | 22 / 4 / 3 | 15 / 6 / 1 | Spectral/Fresnel/Snell/absorption helpers, actual SDF mesh and BVH, masks, production power accounting | Negative and NaN power ledger certification, both W07 |
| `rf` | 25 / 3 / 4 | 16 / 5 / 1 | Actual Yee model/coefficient assembly, CFL/CPML, port DFT and wave network, extracted mesh | Finite material value overflows Float32, W04 |
| `structural` | 14 / 1 / 5 | 17 / 4 / 1 | Actual Hex8 CPU PCG, force/torque integration, invalid/unconstrained cases, extracted topology | None in the exercised CPU/Web scope |
| `thermal` | 18 / 3 / 3 | 14 / 5 / 1 | Actual thermal model assembly, signed heater watts, Fourier-flux/probe helpers, fan relations | Finite material value overflows Float32, W04 |
| Shared / Native infrastructure | — | 7 / 5 / 0 | Real bridge positive control and malformed calls; lazy catalogue/activation checks | Core-command fallback N04; false execution N05; unknown IDs N03; two JSON parser failures N06 |
| **Total** | **182 / 36 / 20** | **167 / 64 / 10** | | |

### Section totals

| Section | PASS | FAIL | SKIP |
| --- | ---: | ---: | ---: |
| Web contracts | 89 | 8 | 0 |
| CAM CPU paths | 17 | 1 | 2 |
| Atomic / CFD / Circuit CPU paths | 14 | 1 | 3 |
| Field/physics CPU paths | 33 | 5 | 5 |
| Actual Native bridge | 14 | 49 | 0 |
| **Total** | **167** | **64** | **10** |

### Validation coverage

The operation-schema matrix runs the actual HTML `frameAI.validate()` and `plugins.command` pre-dispatch path. Each registered operation has a valid schema witness that reaches a temporary handler spy. Invalid arguments must raise `INVALID_ARGUMENT`, must not reach that spy, and must leave the fixture scene and commit counter unchanged. The production handler is restored in `finally`. This establishes schema admission behavior; it is not execution of every numerical handler. Real selected handlers and kernels are exercised separately.

Numeric negative values are tested where a schema or documented physical domain forbids them. Signed quantities such as force, current, or heating are not incorrectly treated as universally positive. NaN and infinities are passed directly in memory on the Web side. The Native JSON transport cannot carry NaN: `JSON.stringify(NaN)` produces `null`, so the native malformed-call tests do not claim a native NaN test.

| Plugin | Operation-schema negative probes | Generic parameter negative probes | Tag negative probes |
| --- | ---: | ---: | ---: |
| `3d-printer` | 74 | 46 | 0 |
| `atomic` | 446 | 69 | 0 |
| `cfd` | 236 | 20 | 0 |
| `circuit` | 193, six schema admissions fail | 144 | 0 |
| `cut` | 45 | 42 | 2 |
| `magneto` | 186 | 23 | 33 |
| `mill` | 258 | 66 | 2 |
| `optics` | 208 | 106 | 55 |
| `rf` | 254 | 62 | 31 |
| `structural` | 171 | 17 | 36 |
| `thermal` | 166 | 56 | 40 |
| **Total** | **2,237** | **651** | **199** |

There are also eight malformed Native tool calls, explicit physical-bound regressions, CPU-specific negative tests, and native scene/history isolation checks. Probe counts are not additional top-level test counts and do not imply exhaustive input-space coverage. Cases titled “native tag schemas” in the Web section refer to scene-owned plugin tag declarations processed by the actual HTML `FramePluginTags`; C++ tag metadata preservation is tested separately in the Native section.

## Execution fidelity, physical oracles, and isolation

### Actual production paths

The harness extracts unchanged owning bodies from `index.html`: the complete `FramePlugins` IIFE, `FrameParameters`, `FramePluginTags`, `frameAI` validation and parameter preflight, the actual `plugins.command` registration, `frameObjectPalette`, and `objectColor`. Each `plugin.js` is imported from its real path. Private CPU functions that are not exported are extracted from that same production file with asserted source boundaries. A missing or changed extraction boundary fails setup. The suite does not implement substitute solvers to make GPU functionality pass.

The DOM and GPU interfaces are narrow registration adapters. They permit catalogue/activation contracts to run in Node but reject GPU buffer allocation, command encoding, submission, and destruction of the borrowed device. Printer activation registers six pipeline objects through recording stubs. These stubs do not compile WGSL. The separate compilation-error regression injects an error into the real `getCompilationInfo()` handling path; it tests asynchronous error propagation, not a hardware compiler.

The idle icon test observes exactly the icon catalogue and eleven SVG requests, with no manifest/module load. Manifest discovery remains lazy. Actual exported metadata is compared where present, including Cut defaults, RF object defaults, and Circuit models. All registered object types and tag identities are checked for uniqueness and consistency with their manifests.

### Independent physical checks

- **Cut:** a 10 x 20 mm rectangle, two passes, and 600 mm/min feed produce 120 mm active length and 12 s active cutting time. Tests also cover clockwise contours, holes before outer release, Avoid/No-cut routing, scaled work frames, X/Z to G-code X/Y conversion, cancellation, and the actual Outline kerf kernel. A 2 mm kerf expands a 20 mm outer boundary to 22 mm and contracts a 6 mm hole to 4 mm.
- **Mill:** analytic Flat, Ball, and V profiles use millimetres. More than one thousand swept-distance comparisons use an independent convex-distance oracle. Stream checks distinguish feed/plunge units, absolute metric G-code, spindle direction, dwell/time, and bounded step spacing. Outside-cutter infinity is an intentional sentinel and is not misreported as a bad finite surface sample.
- **Printer:** the actual layer arithmetic uses the initial and subsequent layer heights in millimetres (0.6/0.3 mm yields centres 0.3, 0.75, and subsequent 0.3 mm increments). Invalid slice settings cannot replace a completed job. Captures and signatures use the same local build bounds and hidden-source policy. Retirement releases five owned resources and leaves a borrowed sentinel untouched.
- **Atomic:** a nonempty water fixture preserves 0.9572 angstrom O-H distances, stable identities, finite bounds, and detached record reads. Two owner worlds do not share authoring state. A zero-time step is checked as a lazy gate; it is not evidence about NEP4/ZBL energy or force integration.
- **CFD:** the actual pressure-axis CPU eigensolver is checked against an independently assembled finite-volume residual and manufactured solutions on eight grid/boundary combinations, including a sealed pressure gauge and graded spacing. Physical transforms convert mm to metres; 120 rpm becomes 4 pi rad/s. A nonempty cube capture checks borrowed geometry, SI bounds, and stale-source rejection. This does not substitute for the full flow/SST solve.
- **Circuit:** real authoring uses the existing binary HASH codec. Resistor/capacitor connectivity, Ground and disconnect behavior, detached topology, eleven finite symbol meshes, decimal MB, and seconds-per-second units are checked. All eight numerical endpoints reject with `CIRCUIT_AUTHORING_ONLY` before mutation. The absence of an electrical solver is an explicit product capability, not a numerical pass or an audit-discovered defect.
- **Magneto:** the actual nonlinear CPU solve is finite, deterministic, and input-preserving on ordinary materials. Reversed magnetization reverses the appropriate field. A nonzero conductor checks 2.5 A/mm² through 400 mm² = 1000 A; positive Z current produces positive Y magnetic field at positive X, matching the right-hand rule. T/mT and mm/SI conversions are tested separately.
- **Structural:** the actual Hex8 CPU PCG solution is compared with axial displacement `F L / (E A)`, stress `F / A`, and mass in SI. Integrated region loads preserve force and torque. Invalid materials and an unconstrained body reject. Extracted topology is deterministic, finite, has positive volume, and passes edge-manifold checks. Deformation state remains owned by the activation rather than becoming authoring data.
- **Thermal:** actual assembly conserves signed heater watts and rebuilds deterministic fresh models; gradient/flux and probe checks use Fourier's law and physical units. Fans and helper relations validate before writes. No steady/transient coupled solve is claimed.
- **RF:** actual Yee-grid coefficients, CFL constraints, GHz-to-Hz conversion, and CPML are checked. Port DFT, impedance, S-parameters, and received power use independent simple signals and ohm/watt expectations. Real extracted geometry passes finite, volume, and manifold checks. There is no full FDTD time evolution in this Node run.
- **Optics:** spectral helpers use nm, geometry/absorption use mm and SI consistently, and Fresnel, Snell, total internal reflection, and a valid power ledger have explicit physical expectations. Actual SDF extraction and BVH bounds are deterministic and input-preserving; packed integer metadata is not interpreted as floating-point geometry. Mask writes validate before a single authoring transaction.

### Isolation and cleanup boundaries

Each section runs in its own Node process with a 180 s deadline. Timeout cleanup terminates the owned process tree. The parent owns and removes Native fixture directories even if a worker fails. Both native transports must close with exit code zero and no protocol error. The fixture copies real `plugin.json`, `plugin.js`, and `icon.svg` files plus catalogues; only the additional `manifest.json` filename adapts discovery for diagnosis. Canonical-root tests remain separate and failing.

Web adapters restore temporary global property descriptors. Module import checks detect new global property keys. Tests compare caller inputs, detached output data, owner worlds, scene snapshots, authoring transaction counters, native scene state, and unified history where applicable. These are bounded mutation and resource-ownership checks. They do not prove absence of all heap leaks, overwritten globals/prototypes, browser listener leaks, GPU lifetime defects, or untested concurrency races.

## Findings and severity

**P0:** none established by this scope. This is not a proof that no P0 exists. P1 denotes a reproducible contract/correctness failure that blocks interoperability, admits invalid authoring, corrupts fields, or misreports execution. P2 denotes narrower robustness, metadata completeness, or visual consistency issues. Suggested remediation describes acceptance criteria only; no production fix was made.

| ID | Priority | Affected scope | Failing assertions | Finding |
| --- | --- | --- | ---: | --- |
| N01 | P1 | All eleven, Native | 11 | Canonical package discovery uses the wrong manifest filename |
| N02 | P1 | All eleven, Native | 11 | Native loses module, object-type, and tag identities |
| N03 | P1 | All eleven, Native | 23 | Bare owners, unusable owner-hash dispatch, and permissive creation |
| N04 | P1 | Shared Native dispatch | 1 | Undeclared plugin operation dispatches a core scene mutation |
| N05 | P1 | Shared Native dispatch | 1 | Command without a handler is reported as executed |
| W01 | P1 | Printer | 1 | Generic parameter preflight admits invalid physical settings |
| W02 | P1 | Atomic Force | 1 | Generic speed-limit path disagrees with operation/UI bounds |
| W03 | P1 | Shared validator / Circuit | 2 | Ignored schema keywords admit invalid arguments; empty name mutates |
| W04 | P1 | Magneto / Thermal / RF | 3 | Finite custom materials overflow CPU Float32 fields |
| W05 | P1 | Printer activation | 1 | Shader compilation failure escapes as an unhandled rejection |
| N06 | P2 | Native manifest parser | 2 | Trailing JSON garbage accepted; Unicode escapes corrupted |
| W06 | P2 | Printer / Mill / Atomic Force | 3 | Shared physical field schemas are absent |
| W07 | P2 | Optics | 2 | Production ledger certifies malformed power channels |
| W08 | P2, visual review | Mill | 1 | Creation icon lacks the manifest's chromatic family accent |
| W09 | P2, heuristic visual review | Cut | 1 | Creation icon contains a second hue |
| **Total** | | | **64** | |

### N01 — Canonical discovery finds none of the eleven packages

`PluginHost::discover` in `native/src/editor/plugin_host.cpp` (around line 224) searches each package for `manifest.json`. Every shipped package and the HTML discovery path use `plugin.json`. `native/AGENTS.md` also describes `manifest.json`, exposing a documentation/implementation disagreement with `plugins/AGENTS.md` and the actual package layout.

Reproduction: start the real bridge with the unmodified repository root and call `plugins.list`. Actual result is `[]`; expected is all eleven declared IDs. The bridge's positive control creates a cube with at least twelve triangles and then clears it, proving that the empty plugin list is not caused by a fake or nonfunctional transport. Align discovery with the canonical package format and retain this direct-root test.

### N02 — Filename adaptation is insufficient: metadata is lost

`PluginHost::registerFromJson` in `native/src/editor/plugin_host.cpp` (around lines 167-211) reads `entry`, object `kind`/`name`, and string tags. The packages declare `module`, canonical object `type`, and structured tag declarations.

Reproduction: copy a real package to a temporary root and add its unchanged `plugin.json` bytes as `manifest.json`; call `plugins.describe`. For Cut, actual metadata includes `entry: ""`, `objects: ["Cut"]`, and `tags: []`. Expected metadata includes `module/entry: "plugin.js"`, object type `cut`, and tag kinds `cut_avoid`, `cut_no_cut`. All eleven registration probes pass in this diagnostic fixture, while all eleven metadata-preservation probes fail. Registration of a name alone does not demonstrate module loading or operational parity.

### N03 — Native creation and owner-based operation contracts diverge

`plugins.create` in `native/src/editor/frame_ai_tools.cpp` (around lines 6694-6715) registers a synthetic manifest for an unknown plugin and creates a bare Group. The public scene does not preserve the canonical plugin type or equivalent explicit plugin authoring identity. Dispatch in `plugins.command` (around lines 6718-6758) treats `id` as a plugin identifier, while the Web contract uses the created owner's hash.

Reproduction: in the diagnostic fixture, create each plugin's declared primary type and call `status` using the returned owner GUID. Creation returns success, public inspection shows bare type `G`, and status fails with `Plugin not found: <owner hash>`. A Group storage implementation would be acceptable if it exposed the required plugin identity and working owner dispatch; the assertion permits that representation.

For each plugin, creating `type: "w3d_not_a_declared_type"` is accepted, changes scene count from 0 to 1, and adds an undo entry. Unknown `w3d-not-installed` and Web-invalid IDs `..` and `invalid_id` are also admitted. `validPluginId` in `plugin_host.cpp` (around lines 29-35) accepts dots/underscores beyond the Web grammar. Expected behavior is validation before registration, scene mutation, or history mutation. These are demonstrated interoperability/preflight failures; this audit does not claim that a native JavaScript/GPU plugin execution backend already exists.

### N04 — Undeclared plugin operations can mutate the core scene

The `plugins.command` handler in `native/src/editor/frame_ai_tools.cpp` (around lines 6731-6754) falls back to the general command bus when `bus.hasCommand(operation)` is true. The demonstrated call takes this branch before reaching `PluginHost::invokeCommand`. That method in `native/src/editor/plugin_host.cpp` (around lines 262-287) also contains an equivalent unqualified command fallback.

Reproduction: create a sentinel cube, then issue `plugins.command({id: "cut", operation: "scene.new", args: {}})` in the diagnostic fixture. The command succeeds and scene count changes from 1 to 0, although Cut does not declare `scene.new`. Expected behavior is rejection without changing the scene or unified history. Restrict dispatch to the declared plugin operation and its actual handler. This is a demonstrated namespace/contract bypass; no external privilege escalation or P0 exploit is inferred.

### N05 — A declared command without an implementation reports success

The final branch of `PluginHost::invokeCommand` (`native/src/editor/plugin_host.cpp`, around lines 284-285) returns an executed status when the declared command has no handler.

Reproduction: register a disposable manifest `{ "id": "w3d-unimplemented", "commands": ["calculate"] }`, then call `calculate`. The bridge returns success with `status: "executed"`; no calculation implementation exists. The test verifies that the scene remains unchanged, so successful mutation is not being confused with this result. Expected behavior is an explicit unavailable/unimplemented failure, unless a real registered handler executes.

### W01 — Printer authoring bypasses documented physical bounds

The Printer manifest has no `fieldOptions`, and activation in `plugins/3d-printer/plugin.js` (around line 623) installs no `editor.parameters` validation hook. `FrameParameters.validate` in `index.html` (around line 19934) skips undeclared options; `frameAI.parameters` (around lines 48178-48183) performs generic type/finiteness checks before an optional plugin hook.

The actual generic preflight accepts layer height `-1`, `0.099`, and `100.001`; initial layer height `0`; line width `0`; perimeters `0` and `1.5`; and maximum deviation `0`. A valid 0.3 mm layer-height control passes. The later Slice preflight does reject bad layer settings, but that does not make the earlier authoring domain consistent. The failure demonstrated here is **admission by the real preflight**; the harness does not claim that each tested patch was committed by the complete browser UI. Enforce the physical domain before an authoring caller can commit it.

### W02 — Atomic Force speed bounds differ between entry points

The `atomic_force` declaration in `plugins/atomic/plugin.json` (around lines 72-80) lacks shared field options. Generic `parameters("atomic_force", ...)` admits `Speed limit: -1` and `0`, whereas the operation schema in `plugins/atomic/plugin.js` (around line 1343) uses `exclusiveMinimum: 0`, and the UI around line 1374 uses a positive minimum of `1e-9` angstrom/fs. NaN and infinities are already rejected by generic type/finiteness checks.

The valid positive control passes and the test leaves the scene untouched. Align shared authoring validation with the positive-only physical contract; this finding does not allege that signed force components should be positive.

### W03 — Shared validation ignores declared JSON-schema constraints

`frameAI.validate` in `index.html` (around lines 48144-48151) handles types, enums, numeric bounds, `maxLength`, arrays, and objects but ignores `minLength`, `pattern`, and `anyOf`. The actual Circuit operation registry produces six admissions that violate its own schema:

- `create-component.name`: `minLength`.
- `create-component.pins[0].label`: `minLength`.
- `assign-net.pin`: `pattern`.
- `rename-net.net`: `pattern`.
- `set-ground.net`: `anyOf`.
- `move-component.circuit`: `pattern`.

These are six invalid probes within one failing schema-matrix assertion. Some real handlers perform additional checks, so admission alone is not reported as six scene mutations.

The separate real-handler regression demonstrates one concrete mutation: `create-component` with an empty `name` succeeds and creates a resistor. Its schema declares a nonempty name in `plugins/circuit/plugin.js` (around line 185), while the handler around line 161 replaces an empty value with a default. Expected behavior is `INVALID_ARGUMENT` before the authoring transaction. Implement the supported schema keywords consistently or reject unsupported declarations during registration, then retain both schema-admission and real-handler regressions.

### W04 — Finite doubles become infinite physical fields

The actual tag authoring validators accept custom material values of `1e40`. That is a finite JavaScript number, but conversion into a Float32 field overflows. Tiny valid grids reproduce the problem without large allocations:

| Plugin | Accepted property | Actual nonfinite result | Owning source |
| --- | --- | --- | --- |
| Magneto | `Permeability: 1e40` | `cellMuR0[0] === Infinity` | `plugins/magneto/plugin.js` material validation around 98-120, model assembly around 805/857; manifest around 101 |
| Thermal | `Conductivity: 1e40` | `cellK[0] === Infinity` | `plugins/thermal/plugin.js` validation around 114-122, assembly around 741/774-779; manifest around 126 |
| RF | `Permittivity: 1e40` | `cellEpsR[333] === Infinity` | `plugins/rf/plugin.js` validation around 112-124, assembly around 801/837; manifest around 126 |

Normal valid materials produce deterministic finite arrays. The failing tests permit a future explicit early validation rejection; they do not require the solver to support physically unreasonable magnitudes. Validation must cover the stored representation and derived coefficients before nonfinite fields can be published or consumed.

### W05 — Printer activation loses asynchronous compilation errors

`activate` in `plugins/3d-printer/plugin.js` (around lines 620-627) calls `slicer.preparePreview().then(() => context.requestDraw())` without awaiting or catching it. The actual `checkedModule`/preview preparation path around lines 422-425 rejects when compilation information contains an error.

With a deterministic injected compilation diagnostic, activation resolves and installs registrations; the failure later becomes an unhandled rejection. Observed result is `{rejected: false, unhandled: ["test shader compilation failure"]}`. `plugins/AGENTS.md` requires compilation failure to reject activation so the host can report/retry it. Propagate the promise rejection through activation or provide an equivalent explicit failure lifecycle. This is error-injection coverage, not a real WGSL compiler run.

### N06 — Native JSON parsing accepts garbage and corrupts escaped text

`PluginHost::registerFromJson` (around lines 167-174) does not require end-of-input after the parsed JSON object. `MiniJsonParser::parseStr` in `native/src/editor/plugin_host.cpp` (around lines 58-82) does not decode JSON `\u` escapes.

Two fixtures reproduce the behavior:

```json
{"id":"w3d-trailing","name":"Bad trailing"} NOT_JSON
```

The above invalid document is registered. A valid document containing `"name":"\u0410"` is described as `u0410`, not Cyrillic `А`. The positive parser control confirms that an incomplete object is rejected. Require complete JSON consumption and standards-compliant string decoding; this is a parser robustness/metadata issue rather than evidence of code execution.

### W06 — Shared physical field metadata is incomplete

`FrameParameters.schema("printer")`, `schema("cnc")`, and `schema("atomic_force")` return empty mappings despite declared numeric physical authoring fields. Missing schema entries include Printer layer/width/deviation settings, Mill cutter/pass/feed/spindle settings, and Atomic force/speed fields. This prevents a uniform shared description of units, bounds, and access semantics.

The test excludes Mill's derived `Progress` field. It does not demand that every numeric field become writable, and absent access metadata is not evidence that `fields.write` can bypass restrictions. Mill's private parameter hook rejects the exercised bad inputs, so its metadata gap is distinct from Printer's authoring-admission defect. Add explicit shared declarations consistent with the existing runtime/UI contracts.

### W07 — Optics power certification tolerates malformed channels

The production `summarizePowerLedger` in `plugins/optics/plugin.js` (around lines 388-435, used around line 3113) uses falsy-to-zero defaults and nonnegative clamping during aggregation. For a source with 10 W emitted, 10 W useful, and absorbed power `-1` or `NaN`, it reports `balanced: true`; malformed per-source channel data is not rejected.

The valid five-channel ledger is tested as a positive control. A stricter helper under plugin tests is not the runtime function and does not protect this path. Expected behavior is a validation failure or an explicitly unbalanced/invalid result for a negative or nonfinite channel. This is a demonstrated accounting robustness defect; the audit does not establish that ordinary GPU tracing currently emits such malformed data.

### W08 / W09 — Icon colour review, separate from native sizing

All eleven SVGs have native 32 x 32 dimensions and matching coordinate extents; no CSS/viewBox scaling violation was found. All eleven object colours select their manifest family through the actual palette path.

- **W08, Mill:** manifest family `#92aaa4` is chromatic teal, but the creation icon uses near-neutral `#a8aaa5`. The automated accent check finds no chromatic family colour. Review the intended family accent against `plugins/AGENTS.md`.
- **W09, Cut:** gold `#c6a377` (hue about 33.42 degrees) coexists with red `#eb6a54` (about 8.74 degrees). This crosses the suite's **15-degree hue heuristic** for a single-family icon. AGENTS specifies one family colour but no numeric hue tolerance; this item requires visual/design judgment and is not presented as an objective 15-degree product requirement.

Tonal variants are allowed: Magneto's `#a57dbe` has the same hue as manifest `#bd95d6` and passes. The tests do not demand byte-identical RGB for every highlight or shade.

## Explicit omissions and acceptance boundaries

The ten SKIPs are: Printer's WGSL LDI/section/perimeter solver; Mill's full stock capture/subtraction/CAM GPU path; Atomic's nonempty NEP4/ZBL integration; CFD's full finite-volume/SST solve; Circuit electrical solving, which is intentionally unavailable; and one full GPU path for each of Magneto, Optics, RF, Structural, and Thermal. Cut's exercised contour planner is CPU-based, so it has no corresponding solver SKIP. Its viewport is still outside this audit.

No browser screenshots, real shader compilation, WebGPU execution, native renderer, DX12, pixel correctness, physical hardware performance, or Windows execution is certified. Windows executable discovery and process cleanup are implemented but were not executed here. CPU kernel/assembly passes do not certify every plugin operation, every geometry, full optimization, or full solve convergence. Native parser registration in the diagnostic fixture does not certify canonical loading or JavaScript module execution.

The suite is useful as a strict regression gate now: correcting production behavior should turn the corresponding assertions green. The production restrictions in this task deliberately leave every finding unfixed. No release, merge, or deployment is part of this audit.

## Source identity

The following SHA-256 manifest is taken from the completed Linux run. The same bytes were checked again at the end of that run. It identifies the complete production/instruction input set used by this suite; the Git base commit additionally identifies existing test helpers and build inputs.

```text
f4821394007ada89c5f0b6d381ae7bcf915a13ac79bfd5ed67856d3c66bd342e  AGENTS.md
89bb427ac60c6bcddede1a1cc746bbba79f1372232609ffc7af262c8fa5acdfa  index.html
58c5bf9e8ee5b2e9a20eadcdd732564e05394c8687dd9909809a2c2660f9ef9a  native/AGENTS.md
7fa6c1cb5fad580f15d03b48d9c4c111aae8c8614ce8802cfca142a70538f583  native/src/editor/frame_ai_tools.cpp
9f0c8075a861c6481a2f3683c213b77e1229005ec67450089b3f07cea9437965  native/src/editor/plugin_host.cpp
0fa4a64678729885a24a5fe8d337391ce7a23098a099229d8d77702bc4a218ed  native/src/editor/plugin_host.hpp
3a250d2b63e8aee609226741df3bd0dea4fef25ca5e19a558944fdb106a35fe2  native/tests/frame_core_bridge.cpp
cdea7fcd4653da108f0f4e247dfab31b12994fefe14ae3af37c2e7c2fdc4c7b1  plugins/3d-printer/AGENTS.md
c121f48500e9d72c594a746eb00f5292c64f867cd36762e9ac888e16e580610a  plugins/3d-printer/icon.svg
a3b7884a630516c07a24104f2b4e21221229cfe07ebd96eed576164ad69ca5cb  plugins/3d-printer/plugin.js
30c6e8eed056bc56eb6210e19d0db2ba43b8facf22abeb0c4abdac8393b9af27  plugins/3d-printer/plugin.json
ec755a73f073570f08b0fdd48d07ab3028f98dd83637c1d01665e5e7333b22e4  plugins/AGENTS.md
c1d5c91639f997258c785cc648885d9da9432c4a68337aa156582bf58e7bc8fc  plugins/atomic/AGENTS.md
e89116b7736f5360ab45612635b38049626334c0925965ef1ac79907f5e43fd4  plugins/atomic/icon.svg
6e7079a4c24be7d2b909f9ab9b37b3733538a65a0cfffc82622e50ba2d472170  plugins/atomic/plugin.js
229ecfe70b41cacafbe99062c47c372cac8394c6b94fc6b448e68cffcc796c4a  plugins/atomic/plugin.json
8b196dcbf5b7b44716566f956ba6da61401c3f649b93271a9a19962acacbddab  plugins/cfd/AGENTS.md
c5886d466485e92ecec0cb86a1974ec61f969e9414abf91cdfe897e735aa929f  plugins/cfd/icon.svg
7f2c9e8325124ea064aebd512925d32ad75f53543ca79b74058bcdcb5634481a  plugins/cfd/plugin.js
26474daad81980054cff82753a28a3a3e7b0dfe9b82bd432f492b2ccc10593a0  plugins/cfd/plugin.json
bd0e9b47be390a6850210841bc95bf2e26874a7103a714781a4f2e9dab289be4  plugins/circuit/AGENTS.md
32abc1ed9aca7f37dacbf8acd17132ab363d9c3a1a4b9503c8f59839d8eeea88  plugins/circuit/icon.svg
b0d9ee0cff92aad45611316dd63eefbb5764a7af4d6adc6fb0fdf05aa62cf5c1  plugins/circuit/plugin.js
4b88ef62a5d53a898e2a447be62dcbd90134e9945b25265ff80f0cf27ab1542a  plugins/circuit/plugin.json
44dd64ea4eba0b3a0d5966ec38984f4470966673548879642e2d118917cb4aa0  plugins/cut/AGENTS.md
c6af478ba10693b934d7604033fd7727611e2c3295bafe251e9085935fbed746  plugins/cut/icon.svg
5167a92603889f4c465591bbd97fc7da61fb492e5c37501735c6b6e4cf5a00ef  plugins/cut/plugin.js
c8a5534b2dce041edd297f4e77d39b29e0d154b69b19db1db8abc693091e1868  plugins/cut/plugin.json
86abe41f5437232bda7e84f3798d2f944b381e05094e81b470a23a9c4d7f4bb5  plugins/icons.json
5f699acc28d7deaeaf177bbfd24e5617a372182478b35c42369bf25113c88331  plugins/index.json
1d3ed0b1ab4ad75df57c050299574b304660793aa34b65b43b39ac12d9e614a1  plugins/magneto/AGENTS.md
54c1c1eebdfeaf231b77f8e5e3c34a28304d2512e9739e14a41de1160b4768be  plugins/magneto/icon.svg
ef58a8333f615216ba00701f92f7e3a719065c49c112dba51b95214772ffdbd1  plugins/magneto/plugin.js
d9e5516d53277b9a9adbfcbf61f6d41b5f4a4e9dec87d956998a5fd7a4434b6b  plugins/magneto/plugin.json
185a0e4ccd801a5836b51cdb9bfcb7e282d02bbf4151e3fe101f9095ac7b73d8  plugins/mill/AGENTS.md
a4f9d74953c0562ea2b8b90931b5aa3ad8b2789603752c662579d5876c6d0a24  plugins/mill/icon.svg
b2a57e6100f22f7afe67d77236886dd6a91a97841fd0ab504371985c2b6ae1f6  plugins/mill/plugin.js
28fdda3faf1d0b0ab866263b95628e60e417026827b638e88c9c4de61fc0f448  plugins/mill/plugin.json
dd8a9ed85f7551e313a17c3f54a89f789e0226c82f9a672b5686c93f9e9a748e  plugins/optics/AGENTS.md
710dac98c44eed093b4c00c42600718dd286ec75ae5bc790c6bd7174ed117c8c  plugins/optics/icon.svg
0275409ab6d98a15773ccfd06b77a29371b6fe61a88e329afbf92ad8f769d01f  plugins/optics/plugin.js
bb99948359de091fe0abef73aada3026d8e91854488c437b91f35dbfdd38fde3  plugins/optics/plugin.json
960d1cd5f5efb56e4ff5681c2d28884f13eb282fcfb42b364372e348d55b3552  plugins/rf/AGENTS.md
99487fff4ba021911ab203bfa4b05bef08f045971d533f0fe0a25d0f14e0e5e3  plugins/rf/icon.svg
531ba0d9add879e68084ff608acce56dcce702dc13d9118ce15503be611ae7d8  plugins/rf/plugin.js
38358fd97c22c768b132f58632d7527d2e0823cd4135521be4665587564a532d  plugins/rf/plugin.json
42bd8656dce678b0dba4305b756ce964adc5434adcb9cb73ae46a686dc7aeb68  plugins/structural/AGENTS.md
c12aedd9e3aefef5ceedbe390e47372efdf049ee7300dc8c623ca64d6d368069  plugins/structural/icon.svg
22826d9a7d89211ef090dd48596a72386c09ca7191665d57adf1797672ad6627  plugins/structural/plugin.js
6c5765151c658e7a6b366de7aa61de4cd7fb4b35a24bfd73e0a76c2fe1fcc484  plugins/structural/plugin.json
a094dcfd9802fa12058d98048fc9e89d4e525b3036cfb6e32fd59be3890ef0d9  plugins/thermal/AGENTS.md
302586b82c3a97755bcf6a1e4ba8891eb35f112f13af240d80470d4152a6f74f  plugins/thermal/icon.svg
4b71743af25196ea052abc20350dbdcec88cbfb809457b08814b84591b0ef6e9  plugins/thermal/plugin.js
84afa8e02f3aa52365eec5a5034b30f5fd304a603e7091f63938ca3884bf2ce5  plugins/thermal/plugin.json
```

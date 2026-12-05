# PluginHost and Frame AI contract repairs

## Scope and baseline

Branch: `pro/fix-plugins-api`, based on `origin/main` at
`258bdf796db74f36435e2bad33ae18a847b524d0`.

The requested `git fetch --all` and
`git checkout -B pro/fix-plugins-api origin/main` completed before production
edits. This change is restricted to the permitted editor sources, confirmed W3D
plugin defects, and this report. It does not change `index.html`, scene/geometry
or HASH codec implementation, build configuration, AGENTS files, or test sources.

Inputs read:

| Input | Audited revision |
| --- | --- |
| Root, native and plugins `AGENTS.md` | Baseline above |
| `origin/pro/w3d:work/pro-w3d-plugins-audit.md` and its contract test | `d5d8e0edaca5d4638593b75aad8f621b066b07d6` |
| `origin/pro/w4f:work/pro-w4f-scene-control-ai.md` and its E2E test | `5661e5212739e3b88030e9bc19c3af844f90b5dd` |
| `origin/pro/w3b:work/pro-w3b-web-native-wasm-parity.md` | `62582c5572cd2dbe6511c4b2231b30de31ec95d7` |

The two audit test files were extracted unchanged with `git show` into
`/tmp/frame-fix-plugins-api/`. A temporary harness under that directory links to
this checkout's production files and existing test helpers, allowing the original
relative-path tests to run without copying them into the repository. Additional
focused regression sources and all machine-readable results also stay in `/tmp`.

## Contract decisions

### Batch and Doc history

The root `AGENTS.md` explicitly defines `api.batch` as **non-atomic**. It
preflights direct schemas and earlier-result dependencies, then executes commands
sequentially and retains per-command Undo. A handler-level or result-dependent
failure can leave completed commands and report partial completion. W4F-01 tests
a stronger atomic-rollback requirement and states this conflict in its own
report. This change preserves the repository contract; it does not discard the
existing Redo branch and attempt a synthetic rollback after an error.

`doc.undo` and `doc.redo` remain the independent, bounded text history prescribed
by AGENTS. W4F already verifies that separation correctly. SceneDoc's long text,
Unicode, UTF-16 ranges, stale-version rejection and HASH/ShareURL cases were not
changed to use scene Undo.

Two additional W4F expectations conflict with the field CAS contract:
`fields.hash-root-and-owner-values` and
`fields.share-root-and-owner-values` compare the entire legacy read response,
including `rev`, before and after document replacement. AGENTS defines field
revision as a conservative runtime generation, not persisted per-field data,
and requires replacement/history to invalidate observations. The tests' names,
kinds and values roundtrip exactly; equality of the old runtime token is not a
valid persistence requirement. These assertions are kept visibly failing.

### Native runtime availability

The portable Native core has a declarative SceneControl evaluator. It does not
contain the Web host's arbitrary ESM, DOM or Worker runtime. Likewise, discovering
a plugin's JavaScript module does not execute its `activate(context)` and does
not register its dynamic numerical/GPU operations.

The new capability responses are explicit about this boundary. They do not
simulate activation, interpret a particular test program as a substitute DSL,
or return a successful calculation for an unimplemented handler. Full managed
SceneControl execution and the plugins' dynamic JavaScript operations remain
unimplemented host capabilities. The registry improvements below are not a claim
of complete Web/Native execution parity.

## Production changes

### PluginHost and plugin authoring identity

`plugin_host.cpp/.hpp` now discover canonical `plugins/*/plugin.json`, with the
existing native `manifest.json` package form retained for compatibility. A
malformed canonical manifest is rejected rather than silently replaced by the
fallback file. All eleven repository packages are discovered without duplicates.

Registration preserves module/entry, icon, colour, object type IDs, tag kind IDs,
full object/tag definitions, the validated manifest and explicitly declared
command metadata/schema. Package IDs, directory identity and duplicate
declarations are validated. The JSON reader consumes the full document, handles
Unicode escapes and surrogate pairs, validates UTF-8 and numeric grammar, and
rejects duplicate keys, trailing garbage and nonfinite numbers.

Canonical packages have no static command declarations: their operations are
registered by JavaScript activation. Native exposes a separately labelled host
availability `status` diagnostic with `runtime:"unavailable"` and
`available:false`. This is a real read-only host handler, not a fabricated plugin
solver status. An explicit native command must have its declared handler or
target command. Undeclared operations cannot fall through to arbitrary core
commands; declared but unimplemented operations fail.

`plugins.create` requires a known plugin and one of its declared object types.
It stores plugin ID/type/default parameter identity in the existing binary HASH
object parameters; inspection and owner-GUID dispatch use that identity.
Creation's own Undo/Redo preserves the parameters and selection, and HASH reload
retains owner identity. It creates inert Native authoring owners, not a running
JavaScript solver. General copy/delete snapshot preservation of opaque object
parameters still belongs to `scene_store.cpp`, which is outside this change.

### Confirmed plugin defects from W3D

| Finding | Repair |
| --- | --- |
| W01, W06: Printer fields | Shared units, read/write access and physical bounds for layer heights, line width, perimeters, maximum deviation and overhang; dynamic preview position fields remain read-only. |
| W02, W06: Atomic Force fields | Force and speed units, explicit access, strictly positive speed limit. The minimum is the smallest positive representable JS number, preserving all valid positive values. |
| W03: Circuit empty name | Reject an explicitly invalid/empty name before the authoring transaction; use a default only when absent. |
| W04: Magneto, Thermal, RF | Reject material values and derived coefficients that cannot be represented in the actual Float32 storage. Preserve RF's intentional PEC/conductor sentinel. |
| W05: Printer activation | Await preview compilation before registrations; compilation failure rejects activation and can be reported/retried by the host. |
| W06: Mill metadata | Add shared units/access and existing inclusive limits while retaining exclusive validation in the existing handler. Progress remains read-only. |
| W07: Optics ledger | Reject malformed, missing, negative, nonfinite or overflowing power channels and mismatched source identities. Valid unbalanced accounting remains a finite result with `balanced:false`. |
| W08/W09: Icons | Keep each creation icon in its manifest's chromatic family; no geometry or sizing changes. |

The protected `plugins/mill/plugin.js` remains byte-identical to commit
`258bdf7`, blob `2958c8a545b8686ea3b066d2af55b796e0ac3b8d`.

W03's separate shared-validator defect is not repaired: `index.html` ignores
`minLength`, `pattern` and `anyOf`. The six Circuit admission probes remain one
visible failing assertion. Changing plugin schemas to conceal unsupported
keywords would not repair the shared validation contract.

### SceneControl and Frame AI transport

Native declarative program execution first copies the candidate widget state
and preflights every enabled scalar expression/binding without mutation. The
bounded admission parser matches the existing evaluator's grammar/nesting and
requires complete finite numeric results. Invalid syntax, unknown variables,
division/domain errors, overflow, trailing garbage and missing explicit owners
reject before widget, field, scene or history changes. A missing named target
cannot fall back to the currently selected object.

Only after admission does the existing scene evaluator apply the plan with its
ordinary one-entry scalar history. Button commands retain their existing command
history/lifecycle; they execute after the scalar pass and propagate failure.
This is not an atomic transaction for arbitrary button commands. List responses
escape titles and identifiers correctly.

The nine Web managed-program API names are discoverable with their canonical
argument names. `programs.describe`, `programs.status` and panel inspection report
actual availability; lifecycle/invocation calls fail explicitly with
`UNAVAILABLE` until a real JavaScript/Worker host is attached. W4F's managed
selector case therefore remains a failure, rather than a false execution claim.

Batch fixes include direct sibling/array-shape preflight even when a value
contains `$ref`, unambiguous aliases matching `[A-Za-z][A-Za-z0-9_]*`, strict
boolean continuation flags, safe reference array-index parsing, duplicate JSON
key rejection and escaped unsupported-operation errors. Both `tool:"api.batch"`
and `name:"api.batch"` execute the same implementation. Direct C++ CommandBus
dispatch also performs a real batch instead of returning an empty success.

Creation commands now append a compact GUID-based selection operation to the
same history entry as `HistoryEntityCreateOp` and any generator reparenting.
Redo restores the actual single created-object selection instead of accumulating
selected flags from every restored snapshot; Undo restores the lower command's
prior selection and primary object. Simple objects, compound generators, stock
objects and the API's inline mesh paths share this helper. The canonical wrapper's
existing explicit-input selection routing is retained; no private history
mutation or separate selection-history entry was introduced.

### FrameFields

Canonical multi-field writes preflight all 1..128 distinct targets, combine
same-owner parameter changes into one descriptor, omit effective no-ops and
commit one history entry. Large/invalid revision values and explicitly invalid
owners reject before mutation.

Canonical field CAS now observes a conservative global runtime generation over
scene and authoring-store revision counters. Edits through other APIs invalidate
old observations. Legacy typed fields also use a session-global monotonic runtime
counter, so delete/Undo/recreate and New/Open cannot restore the validity of an
earlier CAS token. The counter is not written into HASH and does not require a
growing per-field ledger.
Typed create/update/delete use chronological Undo/Redo with exact prior values.

`fields.list` accepts the Web `owner` argument, including the empty root alias,
and exposes available metadata/parameter descriptors. The legacy native typed
list form remains supported when `owner` is omitted. Special names are JSON
escaped. These fixes retain existing native argument extensions instead of
removing them merely to make schema text match Web.

### AuthorData and export responses

Canonical writes validate the structured source/schema/binding/opaque payloads,
typed references, identities, well-formed Unicode, finite JSON values, safe
revision/version numbers and declared capacity limits before mutation. In
particular, opaque payloads require exactly `{format, version, data}` with a
nonempty format, positive safe integer version and present data.

Typed references populate the binary representation consumed by HASH. Source
language and text use the codec's native representation; they no longer reload
as an encoded JSON string. Opaque data stays a binary FrameValue, not JSON embedded
in HASH. Canonical replacement and removal use one chronological history entry;
no-op replacement creates none. Removed identities leave tombstones, and the
bounded runtime reservation ledger survives Undo and owner disappearance until
explicit document replacement. Proposed IDs are not reserved during preflight.

Native's existing server-assigned per-record revisions are retained, including
the previously supported omitted record revision (default zero). Supplied
revision values are validated. This is an explicit native extension; envelope
epoch/revision CAS remains mandatory for the canonical replace form.

The binary-to-JSON adapter rejects unsupported binary-only values, nonfinite
numbers and integers outside JavaScript Number's safe integer range through
explicit errors.
It uses no C++ exceptions, including when malformed stored data is inspected.
The legacy string form also rejects malformed explicit `application/json`
before mutation and checks stored raw JSON before emission; ordinary strings
under other formats retain their existing behavior.

`scene.export` returns both `transfer:{id}` and its existing flat `id`, referring
to the same session-owned transfer. Existing chunk reads and release calls remain
compatible. `app.describe` now exposes the public millimetres/degrees/CSS-pixels
unit convention.

## W4F and W3B disposition

| Finding | Disposition |
| --- | --- |
| W4F-01: atomic rollback | Intentionally retains AGENTS' non-atomic semantics; direct-schema failures still preflight without mutation. |
| W4F-02/03: expressions and missing binding | Fixed at command admission before the existing evaluator. |
| W4F-04: discovery JSON | Fixed escaping for program and field names. |
| W4F-05: managed selector | Registry/diagnostics added; actual ESM/Worker execution remains unavailable. |
| W4F-06/07/08: field history, merged dimensions, no-op | Fixed, with additional monotonic/global CAS coverage. |
| W4F-09/10: retired IDs and remove history | Fixed at the API boundary with bounded reservations and shared history. |
| W4F-11/12: references and source payload transport | Fixed writer representation; HASH and ShareURL preserve the tested data. |
| W4F-13: selection after creation Redo | Fixed; the full 25-command workflow restores exact final selection. |
| W4F-14: spline parameter Float64 drift | Remains in `geometry/frame_parametric.cpp` mm/metre serialization, outside the permitted files. No API-side rounding workaround. |
| W3B: `fields.list({owner:""})` | Supported. |
| W3B: missing managed API names | Names and truthful host capabilities added; full runtime parity remains open. |
| W3B: export transfer shape and units | Nested plus flat ID and public units supplied. |
| W3B: 132 type/316 constraint metadata differences | The audit explicitly does not identify each as a runtime bug. Existing native transport extensions are retained; this change does not invent full JSON-schema support for the C++ schema type. |
| W3B HASH-P2-01 and schema/binding HASH representation | Additional managed-program hydration and generic non-source payload serialization remain codec-owned work. Original typed source/opaque/reference fixes do not claim to resolve those distinct codec paths. |

## Linux verification

All five requested suites ran against the final source and rebuilt executable.
Audit test files are unchanged; failing cases remain ordinary failures and the
corresponding processes exit with status 1.

| Required suite | Final result | Exit |
| --- | --- | ---: |
| W3D `pro-w3d-plugins-contract.mjs` | **230 PASS / 1 FAIL / 10 SKIP** | 1 |
| W4F `pro-w4f-scene-control-ai-e2e.mjs` | **77 PASS / 22 FAIL / 0 SKIP**, 99 cases | 1 |
| `tests/pro-api-behavior-modeling.mjs` | **277/277 PASS** | 0 |
| `tests/pro-api-behavior-platform.mjs` | **106 PASS / 5 FAIL**, 111 cases; 1,042 assertions, 1,153 calls, zero cleanup failures | 1 |
| `frame_core_tests` | **24 CPU suites, 1,978,594 assertions, zero failures or blocked suites** | 0 |

The core runner separately reports eleven Windows/hardware exclusions. W3D's
ten skips cover unavailable WebGPU work and Circuit's intentionally absent
electrical solver. Neither category is counted as a pass.

### Remaining failing assertions

**W3D:** the sole failure is
`circuit / every registered operation schema rejects bad arguments before handler admission`.
Its six failing keyword probes are in the prohibited shared `index.html`
validator. All Native W3D checks pass, including 11/11 canonical discovery,
metadata, owner dispatch, invalid creation and strict manifest/command behavior.

**W4F:** eighteen `batch.rollback.*` cases require atomic rollback of a
handler-range error, a resolved-reference type error or a missing result field.
They conflict with AGENTS; all eighteen direct-schema rejection cases and the
three positive batch/history controls pass. One managed selector case requires
an unavailable ESM runtime. One Float64 spline reload case belongs to prohibited
geometry serialization. The remaining two cases compare runtime CAS tokens
across HASH/ShareURL replacement: in both, all six fields retain exactly the same
name, kind and value, while `rev` correctly advances from **7 to 8**. Those two
assertions are not evidence of authored field-value loss.

| W4F area | PASS | FAIL |
| --- | ---: | ---: |
| Transport/discovery | 1 | 0 |
| Batch | 21 | 18 |
| Programs | 15 | 1 |
| Fields | 16 | 2 |
| SceneDoc | 4 | 0 |
| AuthorData | 13 | 0 |
| Complete CAD workflow/export/history | 7 | 1 |

**Platform:** the five retained failures are:

- `programs/invalid-formulas-are-inert-and-disabled-formula`: expects success for
  invalid formulas; repaired whole-pass admission rejects them before effects.
- `plugins/registration-list-describe-and-history`.
- `plugins/invalid-registration-and-unknown-operation`.
- `plugins/native-no-argument-invocation`.
- `plugins/native-argument-forwarding`.

The four plugin cases depend on automatic registration of an unknown
`platform_probe` package and/or dispatch to arbitrary undeclared core commands.
Those expectations contradict the confirmed W3D repairs. Producing 111/111 with
this unchanged test would require restoring behavior that this task asks to
remove. The production implementation and test expectations were not weakened
to obtain that number.

### Focused regressions and integrity

Additional sources under `/tmp/frame-fix-plugins-api` verify the actual linked
core without changing repository tests:

- PluginHost: 11/11 discovery, no duplicates, 21 rejected malformed manifest
  cases, Unicode, metadata, declared dispatch and zero mutations on rejection.
- Bridge: **15/15 PASS** for alias/flag/reference/duplicate-key preflight and
  real `name:"api.batch"` execution. Direct C++ batch dispatch also passes.
- API: **15/15 PASS**, including strict payloads, binary typed references,
  reservation survival, merged/no-op fields, global CAS, delete/Undo/recreate,
  HASH reopen and repeated New/recreate stale-token rejection, nested/flat
  transfers and legacy JSON validation.
- Creation history: **25/25 PASS** for lower commands, compound generators,
  inline primitive/mesh paths, original multi-selection/primary, refreshed
  snapshots and two full Undo/Redo cycles with unchanged entry counts. A
  separate stock creation probe preserves selection and geometry.
- Binary response boundary: seven unsupported/non-JSON values reject without
  mutation, both safe integer boundaries serialize, and malformed stored legacy
  JSON returns an explicit error. Built with exceptions and RTTI disabled.
- Focused plugin physics/ledger checks: **49/49 PASS**; Circuit authoring:
  **31/31 PASS**; modified JS syntax and JSON parsing pass.

W4F's final `inputIntegrity` is `{unchanged:true, changedInputs:[]}`. The two audit
test copies match `git show` byte for byte. `git diff --check` passes, and the
final scope check contains only 21 permitted production files plus this report.

| Final input | SHA-256 |
| --- | --- |
| `frame_core_bridge` | `0e566ac1f0475f69deca4c11fcd38c6377b10757903ef17034bf1511cb003482` |
| `frame_core_tests` | `0871e7cb1ef2ff9a863875dc6b36cae1b53fdad6b8254d9a4b50c0f41ce2c891` |
| W3D test | `281bdd177974945f532e1c1cc829cd9a7e33393fa0ed54fe4531f10e829cc67c` |
| W4F test | `801c8cb478bd56ffdbba681a9e285c5cb7c35352f103609c7da4a377c7409987` |
| `plugin_host.cpp` | `bf770fec761377b9d0dbab1d75349687e6335ad9a9f9b535d4b079bede42ae86` |
| `command_bus.cpp` | `2497b6223f63307d182d05ce2807eaf4028afbd0b6d2904073c69dcabdfbb686` |
| `frame_ai_bridge.cpp` | `395417ddbe11e44e66a5ce0ac85d0af4f6bb6e8a33e022c373d8806c1e8fa316` |
| `frame_ai_tools.cpp` | `8d7a49b6a5c7a16dc777c10c2f30cdd99c00e4b2579ad7a1c115a31d60f9b490` |

Build configuration:

```bash
cmake -S native -B /tmp/frame-fix-plugins-api/build -G Ninja \
  -DFRAME_CPU_TESTS_ONLY=ON \
  -DFRAME_MESHOPT_DIR=/tmp/frame-fix-plugins-api/meshoptimizer \
  -DCMAKE_CXX_COMPILER=/usr/bin/g++-14 \
  -DCMAKE_BUILD_TYPE=Debug '-DCMAKE_CXX_FLAGS_DEBUG=-O0 -g1'
cmake --build /tmp/frame-fix-plugins-api/build \
  --target frame_core_bridge frame_core_tests -j2
```

The environment uses GCC 14.2, C++23, Node v24.22.3 and meshoptimizer v1.3
(`9e1f07b159d3cb777f1c67ed31fc11fd117986f4`). CMake/Ninja executables were reused
read-only from an existing tool installation; this task has its own build and
dependency copy. After the shared `/tmp` tmpfs filled during archive relinking,
only this task's build directory moved to
`/workspace/scratch/2ece1f13bfbb/frame-build-plugins-api`; its original `/tmp` path
remains a symlink. The final relink and all requested runs then completed.

```bash
export FRAME_NATIVE_CORE_BRIDGE=/tmp/frame-fix-plugins-api/build/frame_core_bridge
node /tmp/frame-fix-plugins-api/harness/tests/pro-w3d-plugins-contract.mjs \
  --json=/tmp/frame-fix-plugins-api/w3d-final.json
node /tmp/frame-fix-plugins-api/harness/tests/pro-w4f-scene-control-ai-e2e.mjs \
  --json=/tmp/frame-fix-plugins-api/w4f-final.json
node tests/pro-api-behavior-modeling.mjs
node tests/pro-api-behavior-platform.mjs --json
/tmp/frame-fix-plugins-api/build/frame_core_tests
```

## Portability and acceptance limits

All production C++ edits stay in the existing portable editor layer. No Win32,
DX12, browser embedding, external JS engine, GPU device, second scene model or
persistent geometry mirror was introduced. The existing WASM sources/build and
committed WASM artifacts are unchanged. Linux compiles and executes the real
core implementation; this is not GPU, native-window, browser-DOM or hardware
qualification.

All four modified C++ translation units additionally pass GCC C++23 syntax
compilation with `-fno-exceptions -fno-rtti -ffp-contract=off -D__EMSCRIPTEN__` and
the repository's native include paths. No prohibited platform headers or explicit
throw expressions remain in the edited portable sources. This checks portable
source/flags; GCC's host target is still Linux, not a WASM cross-compiler.

An Emscripten toolchain is not installed in this environment. This report does
not claim a freshly cross-compiled WASM artifact. Source portability evidence
and the concrete Linux qualification are recorded separately from an actual
WASM build.

Acceptance is not reported as universally green: the unmodified audit suites
retain genuine out-of-scope failures and explicit contract conflicts. No test
expectation, allowlist or production behavior is changed to conceal them.

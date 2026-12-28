# JS and native regression testing

Frame has three execution environments: the browser application, the portable
C++ core, and the Windows/DX12 application. The test entry points keep their
results separate. A portable CPU pass does not qualify desktop input, GPU shaders,
rendered pixels, DXR/DLSS, or browser performance.

The suites enumerate finite combinations and report measured execution coverage.
They do not claim every possible parameter value, operation sequence, race, or
platform combination is covered. Registered commands and rejected inputs are
listed separately from commands exercised successfully by behavioral tests.

## Entry points

Run commands from the repository root with Node 22+ and `npm ci` installed.

| Command | Scope |
| --- | --- |
| `npm run test:complete` | All portable and hardware lanes; continues after failed stages and records unavailable environments |
| `npm run test:cpu` | Existing JS CPU suites, shipped WASM, native CPU suites, original JS API suite through native, and new shared contracts |
| `npm run test:js:cpu` | Existing JS CPU checks, shipped WASM checks, and runner regressions |
| `npm run test:native` | Source-bound native CPU build, native suites, HASH interoperability, shared and original API suites |
| `npm run test:native:shared` | New common API scenarios on the real portable C++ CommandBus |
| `npm run test:native:legacy` | Existing `suite.js`, `features-suite.js`, and `view-suite.js` through native |
| `npm run test:web:shared` | Identical common API scenarios in an actual hardware WebGPU browser |
| `npm run test:complete:hardware` | Existing Windows/DX12 tests, shared and original API suites through the desktop, browser standard/stress, and polygon gestures |
| `npm run test:wasm` | Existing C++/WASM regression suite on the shipped artifact |
| `npm run test:wasm:matrix` | Additional cross-codec, corruption, Boolean, UV, slicing, and subdivision matrices |
| `npm run test:coverage:inventory` | Command/test inventory with explicit behavioral coverage gaps |

Existing `npm test`, `test:stress`, and focused scripts retain their purposes.
`test:complete` opts into all plugin checks. Use `-- --fixtures` to include the
existing heavy browser fixtures. It does not silently download or rewrite private
user scenes. `--scope=all|cpu|js-cpu|native|hardware` and `--only=<id,prefix,...>` are
available on `tests/comprehensive.mjs`. Selecting a dependent stage includes its
environment prerequisites.

The comprehensive runner exits 0 for PASS, 1 for FAIL, and 2 for BLOCKED. Missing
dependencies, fixtures, and hardware cannot become passing checks. Native
standalone suites use exit 77 for an unavailable requested scope; the outer runner
records that as BLOCKED. A crash, timeout, malformed receipt, or failed assertion
remains a failure even when another report says PASS.

## Build the actual C++ core

Requirements are CMake 3.28+, a C++23 compiler, threads, and meshoptimizer v1.3.
CI pins meshoptimizer commit `9e1f07b159d3cb777f1c67ed31fc11fd117986f4`.

```sh
npm ci
git clone --depth=1 --branch v1.3 https://github.com/zeux/meshoptimizer.git native/third_party/meshoptimizer
python3 native/tests/build_cpu.py
npm run test:native
```

On Windows, `py -3 native/tests/build_cpu.py` can be used if Python is exposed by
the Python launcher. A multi-configuration generator may place executables in
`native/build/cpu/Release`; set the executable and receipt paths accordingly.

The wrapper clean-builds `frame_core_tests` and `frame_core_bridge`, checks source
and dependency identities before and after the build, and writes
`native/build/cpu/build-receipt.json`. The comprehensive runner verifies executable
hashes and current source hashes against the receipt. This establishes build
provenance; it does not assert that tests passed.

```sh
FRAME_NATIVE_TESTS=/absolute/build/frame_core_tests \
FRAME_NATIVE_CORE_BRIDGE=/absolute/build/frame_core_bridge \
FRAME_NATIVE_BUILD_RECEIPT=/absolute/build/build-receipt.json \
node tests/comprehensive.mjs --scope=native
```

`frame_core_tests --list` reports every native suite and its CPU/mixed/hardware
scope. `--suite=CoreCoverageCombinations` runs a single suite. CTest runs suites
in separate processes and keeps them serial because some existing fixtures use
fixed temporary names. Missing fixture paths and excluded Windows blocks appear
in structured receipts. The runner requires every CPU suite declared by CMake.

## Same API scenarios in both applications

`shared-contract-suite.mjs` contains one browser-safe set of scenarios, without
implementation imports. `web-shared.mjs` uses `window.frameAI` in Chromium;
`native-shared.mjs` uses the real production C++ JSON bridge. The transport decodes
the wire envelope and preserves native data. It does not invent web fields,
emulate native geometry, or claim rendering results from CPU geometry.

The Windows desktop can run exactly the same scenarios:

```powershell
native\build.cmd RelWithDebInfo
node tests/native-shared.mjs --desktop --binary=native/build/RelWithDebInfo/frame_native.exe
node tests/native-shared.mjs --desktop --binary=native/build/RelWithDebInfo/frame_native.exe --legacy-only
npm run test:complete:hardware -- --fixtures
```

Desktop mode starts the real `--ai-pipe` host, preserves startup/GPU diagnostics,
exercises host command overrides, and sends the actual quit request.
`FRAME_NATIVE_DESKTOP`, `FRAME_NATIVE_HARDWARE_TESTS`, and `FRAME_BROWSER` select
desktop, native test, and browser executables. Desktop execution is BLOCKED on
non-Windows systems. Playwright Chromium must be installed locally or selected
with `FRAME_BROWSER`; software adapters do not qualify hardware tests.

The original JS suite is also executed through native. Missing API data or host
features remain failed assertions. A failed startup contract no longer prevents
the remaining groups from being attempted. Browser-only DOM assertions remain
visible as incompatibilities when that original suite runs on the portable core.

## Added coverage

| Area | Finite matrix or independent oracle |
| --- | --- |
| Lifecycle | All 15 canonical library primitives × visibility × enabled state, rename, delete, Undo/Redo |
| History/hierarchy | All orders of three metadata edits; branch invalidation; nested world transforms, reparent, duplicate and delete |
| Modifiers/generators | Instance/Symmetry/Cloner orderings, Extrude/Lathe/Sweep inputs, sizes and crease angles |
| Geometry | Explicit tetrahedron topology, replacement, face deletion, empty Boolean outputs, analytic signed volumes and clipping |
| UV | Six common projections × five affine changes; independent area determinants, exact corners and history; all eight WASM modes |
| Persistence/formats | Seven HASH value types × four encoding routes, compressed lengths/levels, seven canonical API export headers, existing full I/O tests |
| Precision | Reflections, shear, world-axis changes, 10 km offsets, complete affine/history/HASH snapshots |
| Schemas/JSON | Every discovered native schema; required/type/range/finite rejection before mutation; JSON numbers, Unicode and surrogate pairs |
| Scene data | Documentation, fields, author records, material, view, animation, transfer assembly and release |
| RMF surfaces | CAD/Organic 2–6-sided boundaries, exact planar area and cube volume, holes, warped/narrow curves, subdivision 256 and LOD |
| Quad Patch | Quad-only public contract, BVH inclusion, fit error, boundaries/corners, serial/parallel identity, staged solve and callback rejection |
| Runtime lifecycle | Repeated New/create/inspect/history, retained parameter callbacks, readiness/resource retirement, actual current Quad Patch admission logic |
| Infrastructure | Process crashes/timeouts and resistant descendants, missing fixtures, mixed scope, malformed catalogs, changed source/executable provenance |

Original native assertions are retained. The light test checks unordered records
by kind and value instead of relying on map iteration order. Existing JS
extraction fixtures receive their real current helper dependencies while retaining
the original checks and negative controls.

## Execution coverage and inventory

```sh
python3 native/tests/build_cpu.py --build-dir=native/build/coverage --coverage
FRAME_NATIVE_TESTS="$PWD/native/build/coverage/frame_core_tests" \
FRAME_NATIVE_CORE_BRIDGE="$PWD/native/build/coverage/frame_core_bridge" \
node tests/comprehensive.mjs --scope=cpu
python3 native/tests/collect_coverage.py
npm run test:coverage:inventory
```

GCC/gcov measures executable lines and compiler-emitted functions in the real
portable production sources. The denominator includes instrumented but unexecuted
translation units. Test code, dependencies, the standard library, Windows UI and
GPU code are excluded and named in the report. Templates and lambdas can produce
multiple compiler functions. Coverage is execution evidence, not proof of correct
behavior for all inputs. The collector requires matching build/source/executable
and coverage-note identities. Clean builds clear stale execution counters.

The inventory reports successful behavioral cases, rejection-only/schema checks,
missing invoked APIs, native suite availability, and statically discovered test
entry points. Static imports are an inventory rather than proof of execution;
runtime test receipts remain authoritative. Setup calls and expected-error checks
are distinguished from passing behavioral oracles.

## Unified core route inventory (U1.1)

Run from the root with Node, Python 3.11+ and the native toolchain. Use a clean
checkout and the shipping pair under review. Keep the full reports under
`tests/results/unified-core/`. The two source checks need only Node, Python
and the pinned parsers. They do not launch either host.

```powershell
python -m venv native/build/inventory-env
$py = "native/build/inventory-env/Scripts/python.exe"
& $py -m pip install -r tools/inventory/requirements.txt
& $py tools/inventory/test_inventory.py
& $py tools/inventory/report.py --source-only
```

For the live comparison, use hardware WebGPU at DPR 1 and desktop DX12.
`--inventory-only` and `--ungroup-only` capture the two registries and require
the U1.2 ungroup checks on both hosts in fresh documents. The same checks run
in the release pair. The [U1.1 receipt](https://github.com/mozg4D/frame/blob/38b61e421742d13dc57330692f6a157432fa7efe/native/evidence/U1.1.json) records the original desktop failure.

Compare releases with `python tools/inventory/architecture.py U3w U3bh U3bh-cleanup`.
The checkout includes the first architecture review, the U3bg and U3bh
controls, the cleanup receipt and the U2.2e performance control. Older receipts are read from
[the archived tree](https://github.com/mozg4D/frame/tree/38b61e421742d13dc57330692f6a157432fa7efe/native/evidence) using local Git objects. In a shallow checkout,
fetch the pinned commit before comparing archived stages. Live checks always
require the current receipt in the working tree.

Use the release maps from the same `npm run build:pair` run as the delivery.
Omit `--check` to measure a fresh candidate before reviewing its receipt.
A new MSVC link can change the PE digest even with unchanged sources.

```powershell
node tests/runtime-pair.mjs --inventory-only
& $py tools/inventory/report.py --desktop native/build/ReleaseStandalone --wasm native/out/wasm-speed --check
```

For a diagnostic rebuild, `native\build-inventory.cmd` uses private Ninja trees, MSVC `/MAP` and Emscripten
`--emit-symbol-map` on the speed profile. It does not deploy artifacts.
Use `--desktop <directory>` and `--wasm <directory>` for release builds that
already emitted the maps. Each directory must contain the CMake-generated
source identity, Ninja graph, image and map from that build. Check `links.sameCode` before attributing
the map to shipping machine code. A fresh MSVC build can differ in layout.
WASM must match byte for byte. Linked names can be folded, overloaded or
inlined. Keep actual entry and commit traces separate.

| Report | How to read it |
| --- | --- |
| `registries.json`, `differences.json` | Live descriptions, schema and annotation differences. Only object key order and required-field order are ignored. |
| `public.json` | One command and entry route per row, including the Hub, Scene Control, WebMCP filter, explicit UI and automatic paths. Each row gives owners, intended outcome, proof still needed, assigned work and disposition. |
| `routes.jsonl` | Full editor register including source owners, switch and shortcut conditions, callbacks, writes and shader entries. Each site stores line, UTF-8 byte column, kind, target and a short expression digest. Coordinates start at 1 within the source fragment, with lines mapped back to the enclosing file. |
| `plugins.jsonl` | Plugin-owned operations, code and shaders. Keep these outside the editor migration count. The Frame plugin interface stays in the editor register. |
| `blocks.json`, `shaders.json`, `parse-review.json` | HTML boundaries, shader declarations and reviewed grammar recoveries. An unreviewed recovery stops generation. |
| `links.json`, `dormant.json` | Final symbol indices, object and library evidence, exports, shadowed handlers and external loader. An absent literal reference alone cannot establish dead code. |
| `summary.json` | Source fingerprints, host and link identity, counts, checks and route digests. Keep the reviewed receipt in `native/evidence/`. |

### Portable ungroup targets (U1.2)

The portable CPU suite is `frame_core_tests --suite=PortableUngroup`. It covers
invalid projections, multiple groups sharing a parent, reversed and duplicate
requests, shear before evaluation, empty selection, primary selection and
atomic rollback. Run `npm run test:wasm:matrix` for the actual browser adapter
and malformed ABI spans. Run `node tests/runtime-pair.mjs --ungroup-only` for
the release pair. The browser assertions compare both `selection.objects`
and `selection.nativeObjects` after each replay. In the speed build, LTO may
inline the handler into the sole exported caller. The report checks the
versioned export, its host reference, the planner's symbol evidence and the
desktop object. U1.3 adds the execution and commit evidence.

During migration, omit `--check` to generate a candidate. Compare the reports
before updating the receipt. A command new to either registry or the static
registrations enters the union even if missing from the plan. Update the command
map and resolve missing owners before accepting it. The source check detects
same-count substitutions, including changed assignments and calls. The register
intentionally retains scratch writes and unresolved dynamic calls as pending for
review. Lexical routes can overlap. Counts measure inventory scope, never
executed features or percentages of shared code.

### Ungroup transaction traces (U1.3)

Use the same portable Windows toolchain, installed Playwright and hardware
requirements as the release pair. Run from the repository root.

```powershell
node tests/runtime-pair.mjs --ungroup-only
native\build-inventory.cmd --trace
node tests/ungroup-trace.mjs
```

The first command exercises the shipping pair. The next two create and run
private builds under `native/build/trace/`. Never distribute them. CMake
substitutes generated translation units at configuration time. Each insertion
must match a single source site. The isolated browser intercepts the shell
and module requests and checks the private WASM digest with service workers
blocked. The production core ID identifies the underlying sources only.
Use the separate image, module, shell and map hashes in `ungroup.json` for
the instrumented run.

Both hosts run [the same replay](ungroup-replay.mjs). Compare the real
planner entry, child removal and promotion counts, selection, history and
publication sequence with independently inspected document state. Transactions
use the live C++ service ticket for a dispatch or an atomic batch. Zero denotes
a direct write. Web reports the author generation and physical UI snapshots.
Desktop reports structure and selection revisions and the undo stack depth.
One Undo must restore the complete batch on both hosts. The rollback case
must keep the previous Redo usable.

The test requires successful edits that bypass dispatch and edits that skip
the shared planner to fail trace validation on both hosts. It also exercises
a Windows edit with history disabled and corrupts recorded events to check
for missing or duplicate phases, transaction mismatches and stalled revisions.
These controls run only on fresh test scenes. Menu and Hub routes stay open.

### Ungroup release baseline (U1.4)

Run `node tests/ungroup-baseline.mjs` on an idle Windows machine with
the portable CMake, Git history, tar, Chromium, Windows GPU performance
counters and NVIDIA driver tools. Keep hardware, driver, browser, DPR 1,
build profile and power settings fixed. Use `--quick` only to check setup.
Commit the candidate first. The harness rejects local changes to the
measured release files and a different live core source ID. Run the separate
release and trace checks above before accepting a comparison.

The harness runs original `f0c7990`, accepted `b0dea80` and the current
pair, then reverses the order. Byte-identical accepted and current packages
share a run. Each launch uses a fresh browser profile and isolated server
or a fresh `--ai-pipe` process. Startup ends at browser readiness or the
first desktop tool list. These measure different boundaries. OS file and
driver caches remain live. The first group creation and first replay of
each scenario are separate from two warmups and ten timed repetitions.

The common scenario moves a group with one child to X = 42.25 mm and
ungroups the current selection. The original desktop rejects explicit IDs.
Time the expanded explicit, nested and repeated selection cases plus the
atomic success and rollback replays on supported builds only. Use fixture
names to resolve fresh GUIDs. Verify ordered snapshots within each build
and compare named hierarchy, world transforms and selection membership
across hosts. Retain each older build's order. Current hosts must match on
every ordered row, local and world matrix and ordered selection. Only the
browser exposes the duplicate selection from the viewport. Its agreement
with the Browser tree is checked separately.

Read `tests/results/unified-core/ungroup-baseline.json` for per-call wall
times, sample counts, median, nearest-rank p95 and maximum. Compare each
operation **within the same backend**. Include Playwright or pipe overhead.
Keep each launch's raw values for noise review before changing budgets.
The first response to a regression is to repeat on the same hardware.
Never mix `ungroup-quick.json` or a private trace build into the reference.

After the run, use `node tests/ungroup-budget.mjs` to compare the current
pair against [U2.2e](../native/evidence/U2.2e.json) and the alternating control. The check rejects changed
hardware, software, inputs, state, sample counts and missing operations.
It requests review when **both** new launches exceed both reference launches
for the median, p95 or worst time of the same operation. Two launches
provide a descriptive range only. Check isolated spikes in the raw data too.
Run with `--self-test` to test a single spike, sustained slowdown, state
corruption and a different adapter without launching the editors.

CPU time and summed GPU engine time cover the warm replay block for the
isolated processes. Concurrent engines can overlap. Desktop pipe execution
can issue no GPU work. Small values can fall below the Windows clock
resolution. Check the independent process cycle count in those cases.
Do not convert cycles to milliseconds using the advertised clock speed.
Working set, private bytes, dedicated and shared GPU memory are
endpoint samples. Working sets can double-count shared pages. Resource Timing
reports same-origin web payloads. Request and reply sizes are serialized
logical values, excluding error envelopes and transport framing. These
measurements do not certify frame presentation, per-call GPU time, peak
allocation, or interactive latency.

### Command contract (U2.1)

The release build runs `node tests/command-contract.mjs` before copying the candidate EXE. Repeat it with the shipping pair from the repository root. The test opens a fresh isolated WebGPU editor at DPR 1 and a hardware DX12 process. It compares the public descriptions and schemas and checks the raw Windows pipe before any JSON decoder can obscure an old result shape. It also exercises the Browser menu, a held pointer, coordination reads, FIFO, negative preflight cases, chained results, ordinary and atomic failures, Undo, Redo and attributed retries. See `tests/results/unified-core/command-contract.json` for the adapter, binary and core ID.

Run the Windows CPU suite `PortableUngroup` for menu-command admission with a gesture hook and the service state machine. Use `npm run test:wasm:matrix` for caller-owned spans, bounds and stale tickets. Repeat the U1.3 traces and U1.4 release measurements above. The comparison pins the archived control and the additional ordered document digest. It checks both the historical samples and a simultaneous rerun of the accepted pair. Menu dispatch tests on CPU do not establish physical Windows input or Hub routing.

### Small document hierarchy (U2.2)

The [shared replay](document-hierarchy.mjs) runs from the paired contract and the
Hub test. Create A and then B under P. The flat authoring rows are B, A, P,
while a tree traversal visits P first. Preserve those two orders independently.
Move P to world X = 42.25 mm, reparent an unrelated row, group duplicate and
reversed targets, dissolve explicit parents, add a child to the moved group
and create a solid above the group rows. Each history cycle checks GUIDs,
the selected list and flags, and all local and world matrix elements.
The same replay checks 12 more states for direct parent changes. Select Gap
then B, assign A to B with X = 42.25 mm and keep B, Gap, A in flat order.
Choose A before Undo. Check both selection snapshots, the no-op assignment,
and detaching with an empty string and renaming in one edit. Reject cycles,
missing objects, non-string parents and a malformed ordinary batch before
the first write. Roll back a renamed object and its temporary parent when
a later atomic step fails. With a shared ancestor at X = 2^54, retain the difference
between 0.25 and 42.25 mm in the new local transform through Undo and Redo.
For `scene.select` in Object mode compare `objects` and `ids` with the
same ordered hash list, `count` with its length and `primary` with the
first requested hash (null after clear). Check `scene.inspect` after
switching primary without changing membership, reparenting and replay.
Check `$ref` for all three result paths. An atomic batch still rejects
transient selection. The browser keeps its extra viewport diagnostics.

For `scene.inspect`, assign A to B with Gap between them, then select Gap
and B. Require B to list A in `sources`, clear that link on Undo and
restore it on Redo. Reading twice or inside an atomic batch must preserve
history. Compare the full group flags, names, parents, local and world frames,
local pivots, direct input order, selection and focus. Project small steps
along three world axes using `view.project`. The smaller singular value of
the screen derivative gives the local scale independent of camera pose.
Allow 0.02 px for projection rounding when checking the 12 px helper radius.
An empty group follows the active camera and contributes no geometry to its
parent. Insert a 100 mm cube under A and verify both ancestor boxes within
0.000003 mm (desktop Float32 metre storage). Remove and restore the cube
through history. A direct Target is excluded from the source list. The
Hub runs ten states per editor. Direct calls also cover a rejected batch
before mutation and a read-only atomic batch.

Run `groupReplies` to compare 20 fields on every returned group with
the immediate inspection. Include creation under a translated parent,
reparenting, flags, renaming, wrapping and promoting two branches,
geometry under a nested group, a Target and a world offset of 2^54 mm.
Require structured JSON in the direct pipe. On both Hub targets and
both direct hosts use `owner.sources.0` from the update result as the
next selection in a batch. Check all 16 states per host.

Run `groupLifetime` through the direct contract and both Hub targets.
Group A and B under P at 42.25 mm. Create Added inside the temporary
wrapper. Remove the wrapper and an existing empty sibling together.
Check six states including two Undo and Redo cycles and a failed batch
with a pending Redo. Verify that Added keeps its GUID and that the
intermediate wrapper disappears from each final state.

The private PWA test `lifetimeAdmission` injects 28 conflicts across
creation, wrapping, empty and nonempty promotions, a multi-group
promotion and mixed history with and without a rename. For removal,
substitute a different GUID or reparent the group. For restoration,
occupy the GUID or remove its parent. Reject twice before changing
either stack, names, selection, links or poses. Repair and transfer
once. The native `AtomicHistory` suite changes the live group's parent
and creates a colliding entity outside history. Check repeated rejection,
repair, child membership, exact matrices, revisions and history bytes.
The paired contract also records `groupBytes` for the edit and both
history directions with zero and 32 unrelated groups.

For creation, wrapping and promotion, require equal retained charges
after accounting for the local handle's byte length in the record
that restores the group. Exercise the
Browser fold handler on an unrelated live row in `groupCreationScope`.
Check its object identity and folded state, the group's exact local frame
and pivot, two attempts with a recycled handle and a repaired Redo after
changing the parent's UI handle. The parent GUID must stay unchanged.

Run `groupBranchScope` in the isolated browser. Place an unrelated
branch between children of the selected group. Fold or unfold it after
each edit. Verify the exact row and its current folded state, flat order,
sources, local and world matrices, focus, selection and depths on two
Undo/Redo pairs. Cover wrap, promotion, empty removal and three groups
promoted together. For promotion also replace the GUID of the row that
followed B. Require two rejections before transfer and restore the
original GUID for the retry.

Run `nestedCreation` directly and on both Hub targets. Create A under P,
B under A and C under B using result references in one atomic batch.
Move A to 42.25 mm with P at 0.25 mm. Check the complete flat order,
parent links, world X, primary selection and both stack depths across
two Undo/Redo pairs and an intervening failed batch. Trace the projected
row insertions and removals and the actual selection publications.

Run `node tests/document-timings.mjs --creation` for warm round trips on
34 existing groups. Each trial creates one child and measures Undo and
Redo. Read status, check the world position and remove the child outside
the timed calls. Retain request and reply sizes, history charge and the
process counters for both launches of each build.
The historical EXE at `f0c7990` compensates the parent's 42.25 mm offset
with a -42.25 mm child translation. Record this result separately. Both
paired builds require exactly zero local X and 42.25 mm world X on
creation and Redo. The parent's world X must survive all three calls.

Run `node tests/document-timings.mjs --target` to repeat the creation
measurement with a Target under the same parent. The original desktop
and `10a9e98` place this child at world zero. Require 42.25 mm on
the current pair. Check `targetCreation` for 20 states including a
failed atomic batch. The HASH tests compare the entire file before
and after cross-save with empty and bound object references.

Use `node tests/document-timings.mjs --target-inspect` for a 96-row
chain of alternating groups and Targets. Move the root to 42.25 mm after
construction. Verify every world transform and direct source list in the
current builds. Record the number of projected Targets in all builds.
Earlier desktop releases produced a smaller reply with null Target bounds.

Use `node tests/document-timings.mjs --origin` to turn an object at
2^54 mm by 90 degrees, Undo and Redo. Check all three position values
and both forward components after the measured calls.

Use `node tests/document-timings.mjs --horizon` to release a rolled
camera from its Target in a 35-row scene. Measure the update, Undo and
Redo. Check the authored roll and the level world basis after each call.

Use `node tests/document-timings.mjs --freeze` to delete an active
Target from a 35-row scene, Undo and Redo. Check the owner's local
and world axes and the presence of the Target outside the timer.

Use `node tests/document-timings.mjs --aim` to enable the parent's
Target above an independently constrained child. Measure the update,
Undo and Redo among 31 unrelated rows. Inspect the child's origin and
X axis after every operation outside the timer. Require all three axes
to match in the current pair. Record the earlier results separately.

Use `node tests/document-timings.mjs --link` to replace one Target
reference and measure Update, Undo and Redo on the same 35 owners.
Check the actual binding, parent and history after each measured call.
Run `targetLinks` for direct and indirect cycles, an absent owner,
combined moves, canonical name resolution and failed atomic batches.
The CPU oracle compares all 810,000 four-row graphs with independent
transitive closure. The CPU and WASM contracts include a chain of
100,003 rows both with and without a cycle.

Run `hierarchyPrecision` for 31 states in each editor and each Hub target.
Set A and B to 0.25 and 42.25 mm under P while P is at zero. Repeat with
P at 2^54 mm. Wrap the two rows, then in a separate scene assign A under
B and ungroup B. After each operation, Undo and Redo, compare every
local and world matrix, row, ID and focus. Bring the distant P back to
zero and cross both edits again. Check -42 mm and 0.25 mm exactly. In
five more states wrap A at 1 mm and B at 1 + 2^-42 mm. Require the exact
-2^-42 mm local X of A and both world positions on both hosts through
Undo, Redo and ungroup. The CPU and WASM tests also reject
invalid spans, singular inverses and nonfinite results before publication.
A rejected desktop command must retain a pending Redo.

Run `positionRedo` on both APIs and both Hub targets. Its 227 states cover
assignment or wrapping followed by promotion at (0.25, 42.25), (-13.5, 42.25)
and (-2.39, -0.43) mm. Move A to 12, undo and skip the next input, repeat
it or add 2^-42. The first two keep Redo and the last clears it. On a
single A, change -1.9600000000000002 to -1.9600000000000004 and reverse
the inputs. These coordinates collapse to one metre double. Each change
must block Redo. Check the reply, row order, focus, both depths and both
matrices. A final depth alone cannot distinguish these cases.

Run the native CPU `PortableUngroup` suite to vary common parent rotation,
shear, distance and independent Y translations for 288 combinations.
It also saves and reopens an affine with a nonzero pivot, adjacent X and Y
and a child with only a 2^-42 mm offset. `SoaScene500k` checks the packed
frames through sparse evaluation, GPU instance preparation and compact
delete history.

Run `hierarchyReplay` for creation, group, ungroup, direct parent change and
a position control. Change selection before Undo and again before Redo.
Check the ordered rows, owner IDs, frames, membership and primary focus
through a second exchange and a clear. The position control leaves the
current selection alone. The other four cases exchange it with the selection
saved at the last edit or replay. Both Hub targets run 50 states. The direct
command contract also checks five states around atomic creation and parent
assignment. Check a failed batch between Undo and Redo for retained focus
and a usable Redo branch. On the same browser page enqueue Create B,
window Undo, Inspect, window Redo and Inspect without waiting between
requests. The first read sees only A. The second sees B with its original ID
and focus, followed by A. Hold the Browser pointer over a parent and check
that a window Undo rejects with `BUSY`. Press Ctrl+Z during the same
gesture. Keep the child and leave the error display unchanged.

Run `groupAnchorReplay` on a fresh PWA document and the matching six
`PortableUngroup` cases on desktop. Remove a neighbor before wrap Redo,
empty group Undo and each direction of single and multi-group promotion.
Repeat the refusal and compare history, focus, poses and authored order.
Restore the same GUID with a different handle at the other end of the
document. Check the new order and two more transfers in each case.
Desktop also combines promotion with a position change in both directions
to verify admission before the first pose write. In the private Hub run,
`hierarchyReplay` must enter the order writer once for promotion capture
and 18 times for create, wrap and promotion replay on each host.

Run `groupPayloadReplay` and the matching desktop `PortableUngroup`
fixture. Modify a live group's name, visibility, enable flag, 2^-42 shear,
local position and pivot without recording an edit. Check two complete
exchanges after creation, wrap and single, empty and multi-group promotion.
Desktop should charge the current name and release it for an empty name.
The `hierarchyReplay` probe counts 17 initial payloads, ten captures and
nine restorations per host. In `groupKindConflict`, put a mesh under the
group GUID before a compound Undo or Redo. Both attempts must reject
before the position write. Restore the group and retry. Repeat with a
parent change before the removal in replay order. Resolve the kind of
the projected row even when its parent link has already been checked.

Run the history order fixture in `wasm-contract-matrix.mjs` and the
matching `AtomicHistory` cases. Compare dense desktop replay and all
three browser journals. Check 4,374 combinations against a flat ordered
timeline, including serials above 32 bits. Reject an invalid span, an
ambiguous sequence, a split transaction and reversed serials within a
journal. In `historyOrderConflict`, inject a duplicate UI and position
serial in both command orders and directions. Reject twice without
moving either stack, repair the serial and retry. Trace the shared order
function on the temporary owner, nested rollback, API and keyboard paths.

Run `positionAdmission` and the corresponding `AtomicHistory` cases.
Remove the position owner outside history. The current selection and the
parent edge must be independent of that GUID. Reject two transfers in
each direction for a single position, two positions and both orders of
a position and a parent change. Keep both stacks intact and retry after
repair. In `positionLiveReplay`, edit the owner's basis and pivot, the
parent and child frames and the selection independently. Exchange four
times and check exact local frames, focus and charges with zero and 32
unrelated rows. Run `transientPosition` on both APIs and both Hub targets.
Wrap two groups, place the wrapper at X = 42.25 mm and promote its children
in one batch. Verify two cycles, even though the moving GUID exists only
between other steps of the entry. Trace one edit, three forward writes
and two inverse writes in each editor.

Use `historyBoundary` at the browser's normal limit and in the one-step
interruption fixture. Rename A or place Other at 7 mm. Attach A to B and
place Other at X = 42.25 mm in one atomic entry. Fill the opposite
journal with newer edits. Undo the complete
suffix and check that an extra Undo cannot detach A or move Other.
Replay every retained action. In `mixedRetirement`, include a mesh edit,
a creation and a position in a two-slot fixture. Repeat under position,
creation and mesh pressure and verify the live vertex count as well.

Run `multiRowDrop` through both private windows. In the flat B, Gap, A
order, move B to X = 42.25 mm. Select Gap and Ctrl-click A. Move A before
B or onto B. Both roots move and Gap becomes primary. Undo restores A as
primary. Dropping after B in the original order must keep A and the Redo
branch. Redo must recover Gap. Also select B and A and drop after Gap.
Check 17 states including exact local and world frames and both depths.
The private counters must see five moves, three primary writes and nine
published selection exchanges. The existing single-row input window
remains independent.

Run `branchDrop` through both private windows. In B, C, Gap, A order, C
belongs to A. Drag A before B and then in a fresh document onto B at
X = 42.25 mm. Select Gap after each drop. Check the full branch order,
exact local and world positions, focus and history depths across two
Undo / Redo cycles. Add 32 unrelated groups and require the same charges
for each operation. Check 24 states per target. In the PWA, also keep a
live reference to Keep and toggle its fold before all 16 exchanges.
Run `dropAdmission` to reverse a destination expansion. For an order-only
drop, change the GUID of the next unchanged row. Require two refusals
with `HISTORY_CONFLICT` and unmodified history, links, poses and focus.
Restore the GUID and verify both directions.

Run `dropAnchorReplay` in the browser and `PortableUngroup` on desktop.
Where the original order is B, C, Gap, A, remove Gap before Undo in
each drop, B before Redo of the reorder and Gap before Redo of the
reparent. Require two refusals before any change, including the
parent frame. Restore the same GUID with a different handle at the
end of the list. Require B, C, Gap, A on Undo, Gap, C, A, B on Redo
before B and B, C, A, Gap on Redo onto B. Go back and forth once more
to verify that the reverse record captured the repaired order.

The instrumented Hub run must count four captures and 16 exchanges
inside `editor::writeRowOrder` on each host during `branchDrop`.
The WASM contract compares its sparse writes with an independent list
splice for all 536 assignments of five rows to a moving set and valid
neighbors in reverse request order. Include duplicate rows, moved or
absent anchors, truncated spans, overflow and alignment checks.

Run `selectionAdmission` in the browser command contract. Change Gap's UI
handle outside the journal, keeping its stable GUID. Undo and Redo must
still select Gap. Repeat with the handle intact and a different GUID.
Require two refusals with `HISTORY_CONFLICT` and no change in the recorded
poses, links, focus, membership or history charges. Restore the original
GUID, replay and consume the opposite entry. In the atomic cases place
a valid X = 42.25 mm operation before the conflict in replay order. The
position and parent use separate journals. Check both replay directions.

For one ordinary root the position command and the numeric field share the
same C++ translation and replay calls. Check the edited and unedited axes,
a separate pivot under a sheared parent, 2^54 to 42.25 mm, Object versus
World, retained selection on Undo and Redo, unchanged edits and an atomic
rollback. Run `node tests/pro-w3c-html-core-contracts.mjs --section=affine`
and repeat with `--section=history` and `--section=numeric`. The WASM matrix
checks both the placement and replay spans.

The command contract also makes a Cloner with three explicit inputs in the
order Two, Three, One. Restore Three, Two, One on Undo and repeat with only One selected. Preserve input order independently of the front
insertion policy across Undo and Redo. The nested Cloner release replay
must still emit seven occurrences.

The `AtomicHistory` CPU suite removes B outside the journal before Undo of
a detach, Redo of an attach and Redo of a wrap. Check two refusals and a
raw `HISTORY_CONFLICT`, the original stack labels and depths, matrix bytes,
selection, revisions and leases. Restore B by GUID and repeat the same
request. Also check an ID created and consumed within a single batch, a
missing row key, a missing selection and a cycle through a live parent.

Run `emptySelectionScope` after the history checks on each host. Compare a
new document and an explicit empty object selection. Both must return
`objects` for inspection and empty history. Select vertex 0 of a quad and
check `components` on both routes and weights [1, 0, 0, 0]. The public
mesh component arrays still differ between hosts.

The command contract also runs `parentReplayAdmission` on a private browser
document. Change the source link outside the UI journal, leaving the old
destination present. Require `HISTORY_CONFLICT` and compare both branches,
authoring links, focus and poses before repairing the link and trying again.
The 12 cases include Undo and Redo for assignment, wrap, promotion, rename
with assignment and two atomic sequences with a stale second edge.
Use native `AtomicHistory` for the same source-link invariant, a damaged
affine, a missing destination and a destination below its own child.

Use `parentHistoryBytes` with an empty selection. Read the charged bytes for
an assignment, Undo and Redo at two and 34 groups. Only the number of
unrelated groups changes. Require the three charges to match across the two
sizes on each host. The journal formats have different overheads.

Run `parentTransaction` through the API and both Hub targets. In one atomic
batch move A under B, move B under Gap, promote B's children and return A
to the document root. B starts at X = 42.25 mm. Undo restores B by GUID.
Repeat with a failing fifth operation while Redo is available. Require four
successful steps followed by rollback, then consume the retained Redo.
Compare the six states, both depths, row order, selection and matrices.

Run `historyReplies` in the command and Hub tests below. A successful Undo
or Redo returns selection fields with `changed:true`. An empty stack returns
the current selection with `changed:false`. Read both depths with `status`
and its `inspect` alias. Labels and RAM charges describe the host journal.
Use a temporary document to check `clear`, which releases both branches
while preserving the document. The entire tool is excluded from atomic
batches. In an ordinary batch, reference the primary returned by Undo.

Run from the repository root on Windows after a successful paired build.

```sh
node tests/command-contract.mjs
node tests/document-input.mjs
node tests/document-hub.mjs
```

The input test uses a fresh hardware browser at DPR 1 and Playwright keyboard
and pointer events. The Hub test repeats the same 32 input states in the
browser and a private Windows editor alongside the 31 hierarchy, 12 parent
assignment, 19 absolute position, 12 selection, 10 group inspection, 50
history, 31 placement precision and 227 position Redo states. A further
20 states use the numeric field and keyboard Undo and Redo to repeat
0.25 and -2.39 mm after promotion and edit adjacent inputs in both directions.
The isolated Windows driver dispatches Win32 messages at 96 DPI. Type
X = 42.25 mm for B. Select Gap before Undo, type 99 for Gap, press Escape
and redo the B edit without selecting B again. Ctrl-click B to add it
ahead of Gap, then remove each row. Reverse the click order, select a
range across Gap using Shift and check the primary object after each
operation. Drag A across Gap into B,
attempt Group through the API before
release and require `BUSY`. Check the resulting B, A, Gap order, selection
in the Browser and engine, and A at local X = -42.25 mm and world X = 0.
Select B after the drop, then Gap after Undo. Redo must recover B and
the next Undo must recover Gap. Replay Alt+G, the Group and Ungroup
context menu entries and Ctrl+Z / Ctrl+Y. Change focus after Ungroup and
check it after Redo.
The desktop context menu has no Redo entry.

Use Python 3 on Windows with a 1440 x 860 client at 96 DPI. The helper
creates a private inactive desktop, checks window ownership before each
message and sends Win32 mouse, character and key messages. Modifier state
is confined to the attached test threads. No desktop switch, system cursor
movement or existing editor window is involved. These tests do not exercise
physical device routing, focus transfer or interactive WebView2.

The Hub test uses `native/build/ReleaseStandalone/frame-hub.exe` and
loopback port 38450. A second stdio client must join the same Hub as a proxy.
The editor gets a temporary profile and the browser a random document name.
Each `frame_call` targets a unique new ID. Check the packaged Hub digest
and both core IDs in `tests/results/unified-core/document-hub.json`.

With a resident Hub, add `--isolated` to both document-hub runs to exercise
the newly packaged server. This also avoids routing any test client through
a different editor version. `frame-hub.exe --port=0` asks Windows to assign
a loopback port in the temporary profile. The native client reads its normal
discovery file. Chromium maps only the default loopback endpoint to that
port. A second stdio process joins with `--port=<assigned port>`. Check the
leader PID, the empty target list, proxy election and both new targets.
The release browser uses the actual shell and WASM without interception.
Keep existing user processes running. Older Hub versions can round numbers
near integers, including the 2^-42 mm case, even with a new editor.

After `native\\build-inventory.cmd --trace` run
`node tests/document-hub.mjs --trace-input`. The private build counts
`moveRows` entries inside and outside Update and successful Update and
Transform steps during the UI replay. Expect one shared parent write on
drop. Count three changed parent frames under Update and two explicit
selections under Select during the 12 assignment states. The private browser uses the
intercepted shell and direct API reads. The private EXE uses the Hub.
Each host must have one owned
move, zero unowned moves, one Update and one Transform. Check one position
change and one Undo and Redo pair for the field. The 19 position states
exercise eight API commands, including two no-ops. Expect six changed
placements under Transform, twelve forward writes and six inverses. The object fixture requires
eight Select entries and eight successful Select steps. The UI fixture
requires 20 Select steps including seven Ctrl-clicks. All must have a ticket.
In the history fixture check 15 Undo and 15 Redo entries per host. In the
keyboard fixture check seven Undo and five Redo entries. Each needs one
successful History step. Reject any replay outside a ticket. Inspect
`native/build/trace/input.json` separately from the release replay.

For the precision fixture count three wraps and three promotions per editor
in `placeHierarchy`. Direct input must give two wraps and one promotion.
Check these against successful Group and Ungroup steps. Reject any
placement without an owning command.

Count actual `editor::writeParent` publications in the private builds.
The assignment fixture must reach six forward and three inverse writes.
The alternating history fixture requires 17 and 12. Pointer, menu and
keyboard input require 14 and 10. The atomic fixture including rollback
requires 16 and 12. Check zero unowned writes in each of these four
windows. Planning and preflight alone must not increment the counters.

In the ten inspection states require ten `inspectGroups` calls under
Inspect, ten successful Inspect steps and zero projections without a ticket.
The read-only command may run during a gesture but cannot preempt a live
batch. Check that the desktop command log retains status without copying
the scene response or the projected groups. In the reply fixture count
14 projections under direct edits (including Target creation), one under
Batch and 16 under Inspect. For the separate Target fixture require 11
projections under direct edits, one under Batch and 11 under Inspect.
Check helper radii with public projection in perspective and orthographic
views. A nested Target contributes real geometry through its descendants.
It never enters a direct input list. Test a promoted Target, a Batch
reference into the input list and a world translation of 2^54 mm.
The direct contract also creates all eight parametric solid types under
a Target with a translated parent. Require local zero and X 42.25 mm in
world space across Undo and Redo. Reparenting an existing cube there
preserves world zero and gives local X −42.25 mm.
Both promoted groups share one projection per command. Reject any call
without an owning ticket in either window.

Run `targetDependencies` over both adapters and through the Hub. Reverse
the order of creation for two constrained generations, a locator under
a constrained parent and two active goals for one owner. Compare world
matrices and public projections of the origin and unit X after binding,
disable, Undo, Redo and enable. Include a goal 1e-8 mm away and one at a
world X of 2^54 mm. Require 33 states on each side and a positive count
of calls to `targetOrder` during the private trace.

Run `targetOrigin` through the direct and Hub adapters. Use positive
and negative world positions at 2^54 mm, a submicron offset, a free
camera and an aimed camera. Require the evaluated and projected origins
to equal the stored translation exactly, including across Undo and Redo.
Also check the aimed direction and the local pivot correction in WASM
and C++ when the pivot offset is below the spacing of world coordinates.

Run `cameraHorizon` through the direct and Hub adapters. Inspect a
camera and its child before binding, after binding, after disabling
the Target, after Undo and after Redo. Include direct and inherited
roll, shear, a vertical axis and a level control. Check authored roll,
stretch, forward direction and the world coordinates of projected
points. Count calls to `orientTargetWorldFrame` with and without a
goal in private builds.

Run `targetDeletion` through the direct and Hub adapters. Compare both
frames, the surviving goals and history depth over 42 states per host.
Deleting the active goal freezes the current orientation. If an enabled
goal loses to another binding, deleting the loser leaves the authored
frame untouched. Check this again by disabling the survivor after Redo.
Keep the child's local X at 42.25 mm under a parent at 2^54 mm. Require
a call to `freezeTargetLocal` for each active removal in the private builds.

Run `cameraHorizon` over the direct and Hub adapters. Require the local
camera matrix to preserve roll and the evaluated basis to keep a level
horizon except at the vertical pole. Check inherited roll, shear and a
level control. Compare four public point projections on the camera and a
child before binding, after binding, on disabling the Target and across
Undo and Redo. Require all 25 states and calls to `orientTargetWorldFrame`
with and without an active Target in both private builds.

Count successful `writeOwnerLink` transitions in the private builds.
The temporary wrapper fixture requires 18 inserts and 14 removals.
The atomic parent fixture requires six and four, group replies seven
and two, and the alternating replay 26 and ten. Require zero transitions
outside the owning command. These counts measure projected links.
The hosts still manage object allocation and snapshot payloads.

Use `node tests/document-timings.mjs --replies` to measure group creation,
update, wrap and promotion through each public API. Record returned bytes
and descriptor completeness with the 40 warm samples per launch in
`document-replies.json`. Verify the scene outside the measured calls.

Use `node tests/document-timings.mjs --parent` to time assignment, Undo
and Redo on a stable 34-group scene. Each iteration restores A to the
root before the next measurement. Keep state and history reads outside
the timed calls. The original web release predates status. The two newer
builds report retained history bytes in `document-parent.json`.

Use `node tests/document-timings.mjs --precision` to measure a wrap and
immediate ungroup at 2^54 mm. The original desktop requires selection.
Use that form on every build. Compare authoring coordinates outside
the timed calls. Keep the old coordinates in `document-precision.json`.
Check the new pair for -42 and 0 mm inside the group, then 0.25 and
42.25 mm under P. Each launch uses five warmups and 40 measured pairs.

Use `node tests/document-timings.mjs --history` for repeated Undo and
Redo with unrelated selections. Each sample groups A and B in a fresh
document. This keeps the 42.25 mm control meaningful on `f0c7990`. That
browser reports 84.5 mm for B on a second Redo of the same group edit.
The separate correctness test repeats replay on a single edit. Select A
then Gap before Undo and Gap then B before Redo. Verify stable IDs,
parents, world positions and the two focus states outside the timed calls.
Record earlier builds' differing selections in `document-history.json`.
The current pair must restore Gap and then A with the right membership.

Run `node tests/document-timings.mjs` after the ungroup baseline on the same
idle machine. This adds separate API round trips for reparenting B under P and
grouping A with B. Also time the two following `scene.inspect` calls and
record the bytes of their results. The test alternates original, accepted and current pairs
in both orders, keeps the cold call separate and records ten samples per
launch after two warmups. It checks stable per-build results, camera and
hardware and compares current flat rows to the PWA contract. Review the
`review` entries in `tests/results/unified-core/document-timings.json` using
the same rule as the ungroup baseline. Resource counters cover the whole
warm block including document setup and state checks.

Run `node tests/document-timings.mjs --nested` to measure repeated
`scene.inspect` calls after moving a chain of 96 groups to X 42.25 mm.
Check all identities, parent links and world positions on every call. The
PWA and current desktop must also return all direct inputs and all helper
centers. Save the first read separately, warm up five times, then measure
40 reads per launch. `tests/results/unified-core/document-nested.json`
records request and reply sizes, process counters and samples. The counters
include the assertions and serialization of the results during the 40 reads.
The latency samples cover the public API round trip alone.

### Small document HASH interchange (U2.3)

Run `node tests/runtime-pair.mjs --history-only` on the release pair. It
runs the U0 controls and [file exchange](document-hash.mjs). Use an isolated
hardware browser at DPR 1 and the desktop bridge. The test streams to a
temporary file in 131-byte reads, checks offsets, length and EOF, releases
the handle twice and decodes the owner record outside the running editors.
The desktop opens the file by path and Chromium opens a same-origin URL.
The file is removed after the two directions finish. Inspect
`tests/results/unified-core/document-interchange.json` for the core ID,
adapters, part counts and expected continuation after every comparison.

Place P at X = 42.25 mm. Assign Z while preserving its world position.
Wrap A and B with A requested twice. K.all must contain Z, Group, B, A, P
in that order. The tree displays P first. Opening clears history and
selection. Select B and Z on both hosts. Promoting P gives B, A, Z, Group.
Promoting the wrapper gives Z, B, A. Check identity, parent, pivot, local
and world matrices, selection, focus and both depths through Undo and Redo.
On the continued document, move A 100 times. Verify rollback after failure, one
Undo of a successful batch, another rollback with Redo pending and Redo.
Repeat the transfer with seven disabled, hidden groups. Check each name's
UTF-8 bytes including empty text, leading U+FEFF, whitespace, non-BMP text
and a compressed value. Compare both readers and the omitted default.
Save the reopened document immediately. Require byte-identical files in
both directions. Check the version, ordered owner IDs, optional units and
optional camera first. For each owner in K.all order, expect its present
type, name, parent, flags, local matrix and pivot records in that order.
Read the physical header offsets and reject gaps, duplicates and trailing
data. Compare headers, raw or compressed payloads and full files. Require
the owners, version, non-default names, types, parents, non-identity local
frames, explicit origins and hidden flags from the fixtures.
Check six transfers in each direction for a parent with two children and
an unrelated group. Creation has no pivot records. Moving the parent to
X = 42.25 mm freezes three identity pivots. Undo releases all three and
Redo restores them. Returning to zero removes only the matrix. Wrapping
the two children preserves their pivots. The default pair of units takes
no record. Check Enter, Undo, Escape and Redo in both numeric fields via
the isolated Hub test below. Compare saved pivots after each action.

The native PortableUngroup cases also cover dense, reverse, tied and
interleaved keys and all four combinations of units and camera. Check that
monotone keys use no ordering table when ties can keep their physical
order. The WASM matrix verifies all four headers, all 64 combinations
of owner fields and memory bounds for the fixed layout buffer. Also
reverse the input record order, prepend the units record and have both
editors reopen and save all four combinations of default and explicit
display and rescale units. Check exact output length and file bytes.

Exercise the exact export ID in both directions. Read the empty slice
at EOF and reject an offset beyond EOF. Try a suffix, a space, a leading
zero and a plus sign on the ID. Failed reads and releases must leave
the valid handle readable. Release once and confirm the next read fails.
The native PortableUngroup suite also checks a name crossing two complete
chunk boundaries, collisions with unknown records, a truncated Float32
and a late authoring error followed by a successful retry.

Compare all records, including exact wire bytes, after the group file
has passed through the opposite host. Both hosts must write a compact
perspective for a fresh document. An unused runtime material must add
no records. Seed five libraries, including a material identical to the
fallback and two with the same name. Open and save on desktop, PWA and
desktop again. Check material order, GUIDs, names and all 20 values.
The CPU test also exercises base bindings, explicit tags, changed values,
an external map and reuse of the generated UID in another document.

Check the live view with a new document, a path and Base64 import,
pan, a pole, a reversed up vector and a change to the angles alone.
Project two points on the viewing axis and points to the right and above.
Use the web canvas rectangle and the desktop viewport reported by the API.
Compare offsets in units of viewport height. The allowed error is 1e-6.
Compare the inspected perspective with the exact saved values even while
an orthographic pane is active. Reject bad camera values before changing
the selected pane or layout. The native CPU case also checks both poles
and restores the entire camera after a cancelled pan.

Run `node tests/camera-lines-cpu.mjs --only=cameraHashCoordinates,cameraViewState`,
`node tests/camera-lines-browser.mjs --only=cameraHashBrowser`,
`node tests/pro-w3c-html-core-contracts.mjs --section=gesture-render` and
`node tests/wasm-contract-matrix.mjs` alongside the interchange test.
The ungroup timings keep the recorded camera digest. Check the previous
desktop default only on the archived builds that produced it. The current
desktop digest must equal the PWA value. Check inputs, ordered state,
hardware, counters and timing signals as before.

Exercise all eight combinations of visible, enabled and folded. Toggle
visibility in the Browser and check the staged byte record before Copy.
Default flags must remove it. Open on desktop, ungroup, undo and save.
On web Open, check the fold button and the presence of the child row.
Run `node tests/document-hub.mjs --isolated` to exercise Left and Right
on a private desktop. Neighbor occupies the second row after collapsing
the first branch, including on Open. Expanding puts Leaf in that row.
Folding alone must leave history empty.

Export each of the 12, 23 and 27 value web cameras, open on desktop and
move Axis to X = 42.25 mm. Check exact Float64 values in the desktop API
export, the reopened browser pose within 1e-9 and the retained coordinates
after layout and shading edits. Reopen with Top active and repeat the save
before changing shading. This checks persistence. Desktop viewport
navigation and the camera reported by live inspection need separate tests.

Run `PortableUngroup` for compressed and uncompressed native saves including
the second save and `HashCodecAndRealFiles` for nine repository fixtures.
Run `node tests/hash-cpu.mjs` for Blob and writable sinks,
`node tests/wasm-contract-matrix.mjs` for ID windows and malformed input and
`node tests/hash-browser.mjs --only=wasmPwaBrowser` for live encoder use.
Compare type, name, parent, flags, matrix and pivot decisions on 8,193
owners across three windows. Check all 49 unit pairs, sparse locals,
subnormal offsets, signed zero and truncated payloads. Include non-ASCII
characters with low bytes matching the ASCII
defaults. Run `node tests/scene-control-ai-cpu.mjs --only=sceneControlData,sceneReservations,sceneAuthoringStartup`
for authoring and reservation fixtures that install HASH records.
Verify header order and stored lengths around 127 and 128 bytes. Include
all seven types, incompressible data, predicted words, images, empty text
and the transition from 65,535 to 65,536 bytes. After an invalid suffix,
retry the original input. The browser must encode multiple records per
WASM call, stop at GPU and large payloads and retain an identical file
index through asynchronous writes, batch rollover and a fresh read.

Run `node tests/document-timings.mjs --hash` on a committed pair. It builds
the custom order anew each time and measures export, a single transfer read
and opening the same small bytes by Base64. The separate file exchange
exercises multiple reads. The timing report in
`tests/results/unified-core/document-hash.json` includes a cold call,
five warmups and 40 measured round trips per launch in both build orders.
Resource counters include the setup and assertions. The timing intervals
cover individual API calls.

## Reports, known failures, and CI

Each comprehensive run replaces its stage logs in `tests/results/comprehensive/<scope>/`
and writes one summary to `tests/results/comprehensive-<scope>.json`.
Shared API reports retain individual failures, timings, source/binary identity,
command evidence, and process restarts. WASM reports identify the shipped artifact
and explicitly state that native source changes do not rebuild it.

The newly exposed contract failures are active. They include native absolute-PSR,
descendant deletion, generator parameters, animation and canonical API response
mismatches; valid empty CSG results rejected by the shipped WASM wrapper; and
low-budget Quad Patch outputs violating the advertised quad-only contract. A
successful narrow suite does not override these failures. Generated reports give
the exact case IDs and observed values.

The GitHub workflow runs JS, shipped WASM, native CPU, source-bound builds, actual
execution coverage, and the inventory on pushes/PRs. It uploads reports even when
tests fail. Detected application defects leave CI red until corrected; there is no
success override or failure allowlist.

The Windows/DX12 and hardware WebGPU job is an explicit workflow-dispatch option
for a provisioned self-hosted runner labelled `frame-hardware`. Its desktop SDKs,
compiler, shaders, browser and physical GPU must already be available. The job
builds current Windows source before running the hardware profile. Declaring this
workflow does not claim that such a runner is connected or has run.

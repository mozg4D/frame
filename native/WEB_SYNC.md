# Web (`index.html`) ↔ Native (`native/`) Sync Log

Use the [unified core plan](../UNIFIED_CORE_PLAN.md) for open work and acceptance criteria. Treat older milestones, sizes, test counts and proposed next steps as historical evidence for their own builds.

## U3bh Typed command input and document replies

[Paired delivery](https://github.com/mozg4D/frame/tree/1a997a825361f956163e033f379ed053b910ee0b) · [Evidence](evidence/U3bh.json) · Source `33676a34` · Version `2026 28 dec 21:01` · Core `a5f59db744dd092fa42d75c632e92ad42e59640ae9369b8426c2a65de5661e10`

The desktop decodes external requests into FrameValue once. Plugins and nested commands borrow input. Seven Scene Doc handlers bind typed results, including isolated UTF-16 units in batch references. Material parameters and analytic collider coordinates survive edits, history and HASH. Convert authored millimetres only in solver scratch. Other handlers still parse replies. Both hosts retain document writers.

The release includes Windows idle and hover changes through `c61f2d63`. Both EXEs passed 15 idle intervals with zero measured GPU time. Check positive feedback within 500 ms by polling GPU counters after one input. The old test sampled once near 140 ms and failed on both builds. Hardware checks used a private Windows desktop and headless WebGPU on RTX 2080 Ti, DPR 1. Physical input and DPR 2 remain unverified.

Against U3bg, median desktop time for an attributed 4,096-number edit fell from 23.55 to 4.41 ms, retries from 12.92 to 1.84 ms. Initial browser medians were 4.65 and 4.95 ms. Four more launches per build gave 4.80 and 4.70 ms. Eight browser calls removed eight JSON encodes and reduced sampled allocations from about 18.8 to 13.5 MB. Sampled private memory ranged from 550 to 619 MiB in the initial browser comparison and 439 to 455 MiB on desktop.

Byte changes since U3bg were +1,693 application JS, +541 common C++, −2,638 desktop C++, +4,864 headers, unchanged WASM adapter and WASM size, +880 standalone HTML and +6,782 EXE. The Windows fixes account for 3,584 of those EXE bytes. See [the plan](../UNIFIED_CORE_PLAN.md) for remaining ownership work.

## 2026-12-28 · Windows pointer motion

The desktop now separates passive mouse movement and window entry or exit from edits and captured gestures. The last clipped Yoga rectangles can reject ordinary movement over an empty viewport. For other hovers, the host compares the emitted UI and overlay quads with the last presentation of that window. Unchanged pixels need no DX12 submission. Changed highlights reuse the pane colors and skip scene evaluation, geometry rendering and path tracing. Menus, shader progress, notices and selection flashes also use this path. No shared core, browser or file format changes.

The first wheel tick after passive motion can pick its own pixel from the settled scene. Component editing can read the last visible IDs and depth after the submission fence completes. One readback covers the main panes, with a 96 MiB limit and a single-pixel fallback. Ordinary object mode needs no such image. The NavigationHoverAndDeterminism suite compares cached samples against shader picks and checks invalidation.

On an RTX 2080 Ti, the previous EXE (`0172bdb1`) used 58.28 ms of GPU engine time over 90 moves on the empty grid, 35.18 ms over the blank panel, and 98.39 ms crossing a cube. The same paths measured 0 ms after the change. `python tests/native-idle.py` also checks real highlight changes and restoration, movement within one control, quad view, component editing, selection, zoom and converged Render. The private desktop receives Win32 messages at DPR 1. Timings refer to the tested process and exclude screenshot readbacks.

The hardware suite passed 60 assertions. In a single 90-frame moving Solid run with 500,000 objects, GPU time averaged 1.085 ms before and 0.858 ms after. CPU submission averaged 1.135 and 0.910 ms respectively.

## 2026-12-28 · Windows editor idle GPU use

The Win32 loop previously submitted and presented a full DX12 frame on every iteration with a non-minimized window. It now waits for messages between edits. The Hub and Scene Control wake the GUI thread when they queue work. Unchanged file polls and ordinary inspection calls do not submit frames. The editor finishes delayed picking, timed notices, playback and each visible pane's sample budget before sleeping. Benchmarks and explicit captures keep their frame counts. The shared core, PWA and file format are unchanged.

Run `python tests/native-idle.py` after building the release Hub. The test opens a visible 1440 × 860 editor at DPR 1 on a private inactive desktop. After 18 seconds for shader warmup, it reads the process's cumulative Windows GPU Engine counters. A Browser click must change selection and produce GPU work. It also checks Hub inspection, playback, pause and Render. Input uses Win32 messages.

The HASH writer closes and checks the output stream before recording the file size, timestamp and version. Previously a buffered 637-byte save registered a zero-byte baseline. The next poll reported a conflict and woke the viewport for a spurious external change. The test now checks both versions immediately after Save and measures idle time across three file polls.

On an RTX 2080 Ti, five seconds idle on the previous release (`535bd278`) used 1,737.7 ms of 3D engine time with zero objects and 1,084.9 ms with one cube. Both intervals measured 0 ms after the fix. The 90-frame moving 500k Solid benchmark averaged 0.977 → 0.973 ms GPU and 1.030 → 1.033 ms CPU submission. These are single-run observations.

## U3bg Hardware selection and typed WASM outputs

[Paired delivery](https://github.com/mozg4D/frame/tree/535bd278453d040510905d8e306aa2290a1573af) · [Evidence](evidence/U3bg.json) · Source `d6718554` · Version `2026 28 dec 20:05` · Core `4adc60f478a54b1334574eae61bf731a5ff50538e65fd8bc2204d10289d4a29e`

The portable hardware tables now own each family, dimension row, length series, fallback and nearest-value tie. Native creation, building, parameter checks and the web catalogue call the same chooser. The browser resolves known labels to static WASM addresses and reads only the selected indices and length on a lookup. Validation, object installation, redraw and history payloads remain host work.

JS reads immutable field and normal settings, live Boolean report offsets and UTF-8 OBJ name ranges directly from WASM. Read and detach the necessary values before releasing the handle. The loader supplies the same readers to embedded and worker paths. There are 24 JSON calls left in index.html, down from 30 at U3bf and 93 at U3be. None of those six WASM result readers need JSON. Compare 3,594 choices, 81 cages, all 32 normal presets and their pixels, 12 OBJ reads and 21 Boolean results with U3bf. Check both packaged hosts, offline Players, Atomic and a synchronous test with JSON disabled.

U3bf CI exposed stale source fixtures and one desktop dispatch regression. A declared plugin command re-entered admission and returned BUSY. Resolve its manifest once, validate the borrowed target arguments and use the existing ticket. A fresh command remains excluded. The desktop repro changed from one failure in 58 assertions to 63 passes including target execution, failure, Undo and Redo. Keep the legacy input text adapter at the protocol boundary.

ABBA on the paired releases, RTX 2080 Ti. Median of twenty 300-call catalogue batches went from 16.75 to 16.60 ms in the PWA and 22.21 to 22.11 ms through the desktop pipe. Direct web selection took 16.2 then 5.8 ms per 15,000 choices. Sampled allocations under that loop fell from 16.33–16.41 to 4.80–5.02 MB. Ten reader cycles eliminated 30 parses of 38,610 characters. Sampled private memory stayed within 565–612 MiB web and 440–454 MiB desktop. Two launches each suggest no clear startup trend.

Bytes against U3bf, JS +5,911 including the generated readers in the bridge (+6,468). Portable C++ −12,849, desktop +136, WASM adapter −155, headers +1,869. WASM −296,287, EXE −17,301, standalone −41,398. The combined Brotli web payload shrank by 18,024 bytes. Count 9,090 JS functions (+13) and 280 Frame exports (+1). The review covers 60 shared decisions, 36 partial operations, one separate codec and seven platform boundaries. Keep live rows and command effects open.

## U3bf Public command validation and viewport probes

[Paired delivery](https://github.com/mozg4D/frame/tree/9f86bf3e996c5c8a20a14418dcabae9c4040a6d4) · [Evidence](evidence/U3bf.json) · Source `72b9418f` · Version `2026 28 dec 18:40` · Core `cf2febd803dc82f0977911101b840adc3c83ac3f369b8d3c6926cfe9ff3973ee`

One static C++ catalogue owns names, IDs, rules, access and policy. Both hosts use the same validator before effects, including resolved batch arguments. The web sends only typed facts and bounded witnesses for large scalar arrays. The generated synchronous discovery projection and the desktop schema writer consume the same definitions. Keep four native extensions to listTools for old clients. The 153 public schemas match, with 141 ticketed commands and 12 coordination entries. Runtime failures still retain valid ordinary prefixes. Legacy dynamic arguments, nested native dispatch, response parsing and document effects remain open.

An invalid axis, overflowing ID array, string material or nonnumeric vertex in a batch used to let EXE rename an object and discard Redo. Both hosts reject the batch without changing either branch. Check Redo and the original value. Against web U3be the final validator matched 3,140 acceptances and 13,631 errors. An intermediate build failed 72 decisions on arbitrary arrays and scalar bounds. The paired release also exercised held input, both offline Players, Atomic transfers and both graphics backends at DPR 1.

| U3be index.html JSON calls | Count | Disposition |
| --- | ---: | --- |
| Dataset writes and selection rereads | 62 + 2 | Keep live records. One opt-in output via `frameDatasetDiagnostics` for DOM probes. frameAI remains available with probes off. |
| WASM results | 6 | Replace Boolean, both OBJ readers, hardware, normal presets and field options with typed views. |
| Signatures and comparison | 5 + 2 | Replace file and Player keys and mesh appearance comparisons at their owners. |
| Size and error details | 2 + 2 | Count protocol bytes at the boundary and keep public message spelling. |
| External formats | 12 | Player manifests, plugins, file host, glTF and Hub. |

ABBA against U3be, RTX 2080 Ti. Orbit, wheel and flush submitted 46 geometry frames per run. JSON calls fell from 537/541 to 0/0 and observed data attribute writes from 996/1,004 to 2/2. Dense PWA CPU median stayed at 3.90 ms, GPU 4.08 to 4.07. Six follow-up allocation samples per build found 1.382 to 1.384 MB per actual submission under renderFrameNow. The first 32-frame probe included unrelated repaints in some runs. Startup medians were 1,967 to 1,954 ms PWA and 753 to 746 EXE. A thousand linked scene reads took 13.35 to 15.15 ms in-page and 15.76 to 15.15 over the desktop pipe. Last-owner reads among 10,000 groups still cost 97.65 ms in-page. Sampled private maxima were 1,325 to 1,284 MiB and 453 to 454 MiB.

Bytes versus U3be, JS +1,381 including bridge +4,456, portable C++ +96,542, headers +8,282, desktop −11,072, WASM adapter +4,824. Static schema data accounts for most of the WASM growth of 35,948 bytes. EXE +87,068, standalone +19,234. Keep the C++ codec as the target owner for FrameValue. Synchronous popup and early loading consumers, typed vectors, numeric tags and JS callbacks require a direct adapter before retiring the web codec.

## U3be Scene history journal

[Paired delivery](https://github.com/mozg4D/frame/tree/f90305dce602ded4ed5faeb049457808e9e276e7) · [Evidence](evidence/U3be.json) · Source `1ea81032` · Version `2026 28 dec 18:00` · Core `e19a974b967c72e3e3e5b11f2c46927be7aa31648f048249e13a2a2ced22cefe`

Both editors use `HistoryJournal` to assign transaction IDs, stage edits, order the two branches, publish a batch, select an inverse and retire prefixes. Desktop keeps the actual edits in the journal. WASM keeps the order and storage keys of leased web records. JS no longer merges three stacks, tracks a second group map or scans groups to report depth. A failed exchange visits only its applied prefix in reverse. Hosts still construct and apply payloads, charge resources and publish derived state. The browser still carries sequence tags to check the leases. Local text history stays separate.

An invalid five-byte STL used to erase web Undo and Redo even though the scene survived. Both editors now retain the position, depths and byte charges on rejection. Checks include 4,374 journal layouts, mixed geometry and selection, a prior Redo, exact and one-byte-short budgets, Atomic water, both GPU storage paths and directed HASH exchange. Parser review records the anonymous enum in the compiled WASM entry point.

Among 10,000 groups, median mixed Undo / Redo in ms went from 165.78 / 163.38 to 160.51 / 161.64 on web and 0.315 / 0.327 to 0.313 / 0.320 on desktop. Web p95 rose to 180.07 / 190.63. A batch of 250 status queries at depth 500 took 43.22 and 3.24 ms. Six samples per host and build show private memory maxima of 975 → 951 MiB and 463 → 462 MiB, dedicated GPU 113 and 167 MiB unchanged. No speedup or peak claim. Large web hierarchy refresh remains open.

Source deltas in bytes were application JS −2,420 including bridge +918, shared C++ −3,026, headers +5,110, WASM adapter +4,901 and desktop adapter unchanged. Delivery changed by +5,590 WASM, +210 EXE and +2,655 standalone. Next, consolidate the public command catalogue and admission before moving document writers.

## U3bd Protect complete inverse transactions

[Paired delivery](https://github.com/mozg4D/frame/tree/a47eb2f153b482213492c8d499c62e6480e4cb2f) · [Evidence](evidence/U3bd.json) · Source `83bb0a5e` · Version `2026 28 dec 17:05` · Core `8f8f592bd13ea4f091f5bfda715c431c6a182fcb00151383155ee1fddd597167`

One C++ decision now protects the complete inverse and selects any older prefixes that can be released under step and byte limits. Each host charges its own storage. Desktop projects growth from author data, selection and mesh material snapshots before replay. Protection follows the destination branch across vector compaction. Web keeps the original records and GPU buffers until a group fits. On refusal it restores any transferred prefix before reporting `HISTORY_BUDGET`. The separate stack dispatchers remain open.

Previously, a grouped web exchange one byte short could report success with both histories gone. The regression covers 25 rejections and 12 exact transfers, including mixed position and copy records, a cold mesh readback, file revisions, notifications and original buffer identity. Loaded Atomic retained its water state. At the 256 MiB desktop boundary two failures now reject before callbacks. Exact transfers retain the inverse. Tests simulate pressure through the byte counters and use real payloads. The paired run covers prior Redo, partial failures, both HASH directions and 500 steps in each web journal.

Among 10,000 groups, one parent change and a separate position update took median 162.35 ms to undo and 160.31 ms to redo on web, down from 174.14 and 171.56 ms. Desktop measured 0.330 and 0.329 ms, previously 0.341 and 0.351 ms. The web Redo maximum rose from 209.81 to 220.55 ms. These are 24 API round trips per operation and build, including local transport. Recorded history sizes stayed at 1,169 and 1,153 bytes on web and 7,952 and 7,936 bytes on desktop. Web script grew by 3,559 bytes. EXE shrank by 1,141 bytes. WASM and standalone HTML grew by 250 and 1,887 bytes.

The inventory tracks 57 shared decisions, 36 partial routes, two separate implementations, seven adapters and 167 retired paths. Hardware coverage used headless WebGPU at DPR 1 and offscreen DX12. Physical Windows input remains open.

## U3bc Lossless Scene Doc editing

[Paired delivery](https://github.com/mozg4D/frame/tree/cddb72537e1e7d851c7824d769e4723bc3f5bfde) · [Evidence](evidence/U3bc.json) · Source `a18ff143` · Version `2026 28 dec 16:42` · Core `13d9684d3ae4b9d49727cec7eafb612cd79d087470db5a562c55308daf2c14e2`

Desktop and the embedded Hub now quote isolated UTF-16 units individually. Previously a read-edit-write through `docs.get` and `docs.update` could replace each unit with three replacement characters. The Hub could also consume the next Unicode escape. Direct HASH saves preserved the source. Restore earlier damaged text from an original or backup. Only the text, expected and query arguments of the corresponding Doc commands accept these units. Non-text fields and malformed UTF-8 stay strict, including result bindings.

Web and desktop classify reference tokens in C++ using live host counts. The scanner uses native bytes or web UTF-16 offsets. Desktop inspects and merges in the original storage, avoiding a full UTF-16 conversion and per-link transcoding. Web collects only requested owners. Both hosts passed 18 document cases each plus eight HASH exchanges, including CRLF, unusual UTF-16, remapping, cancellation by a stale writer, Undo and Redo.

For 1,024 links, median inspection fell from 2.748 to 1.625 ms on desktop. Web moved from 32.14 to 31.77 ms including browser automation. With three mentions among 10,000 groups, web fell from 4.76 to 3.88 ms. These are 24 command samples per build and host. Physical input, live Hub routing and DPR 2 remain open.

Inventory tracks 56 shared decisions, 36 partial routes, two separate implementations, seven adapters and 160 removals. MSVC kept the byte scanner template and folded the status check into its caller. Raw application JS grew by 603 bytes and EXE by 5,529. WASM shrank by 870 and standalone HTML by 88.

## U3bb Reference decisions and desktop replies

[Paired delivery](https://github.com/mozg4D/frame/tree/9d7de604488072b96d8c8f650b41a7484b26aa76) · [Evidence](evidence/U3bb.json) · Source `5db8e22d` · Version `2026 28 dec 16:15` · Core `43130096c763b36323e54c03eabdd74ec50fddec97acf8d86c209c4c7ea2bc66`

C++ resolves detached, missing and ambiguous author references for both editors. Web caches only the finite decision table. Each host supplies live owner counts, record membership and field availability. Desktop emits scene replies into their final buffer and reuses decoded references during inspection. The field byte limit and rejection with Redo pending passed on both hosts.

With 10,000 groups, median desktop `scene.inspect` including bridge transport fell from 231.23 to 86.04 ms. Duplicate of 384 branches fell from 14.73 to 9.32 ms with the same 246,565 parsed response bytes and journal charge. For 512 references to one owner, median inspection moved from 6.92 to 4.48 ms on desktop and from 1.5 to 1.6 ms on web. These measurements cover commands only.

Inventory now tracks 55 shared decisions, 36 partial routes including live reference lookup, 2 separate implementations, 7 adapters and 154 removals. Application JS grew by 538 bytes, WASM by 396, EXE by 20,509 and standalone HTML by 732. A separate probe on U3ba and U3bb found that desktop `docs.get` loses isolated UTF-16 surrogate units. Direct HASH saves preserve them. Use web for these documents until the bridge fix.

## U3ba Projected navigation hits

[Paired delivery](https://github.com/mozg4D/frame/tree/0483917539c936f2313ffe514f398d710156423f) · [Evidence](evidence/U3ba.json) · Source `878d0d8a` · Version `2026 28 dec 15:46` · Core `93cba82a8697d6ce7c9df54d38206e8dd015886d7618d52baf9646a345f15cbf`

A curve 6 px from the cursor and 0.5 mm in front of a second curve lost in both editors. Desktop `view.pick` also took a rear triangle 101.58 mm from the intended hit. The two panes and the desktop command now use the same picker. C++ tests the projected aperture and compares camera depths. Web passes contiguous sample runs through existing WASM scratch. Host sampling, mesh readback and plugin delivery stay separate. Object clicks keep their 12 px radius. Navigation uses 8 px.

The paired tests cover occlusion, visibility, Undo, Redo, HASH reopen and both directions of a sloped chord. Browser wheel input keeps the screen anchor. Desktop covers 10 km offsets and both sides of the orthographic target. Two U3az VM fixtures now follow the shared projection and document write boundaries.

With 10,000 groups and 256 spans, median command round trips fell from 0.364 to 0.188 ms on desktop and from 4.00 to 3.76 ms on web. Empty 120 Hz wheel p95 stayed near 15.4 ms to submission. Surface p95 varied from 10.1 to 18.8 ms with median Chromium presentation feedback around 33 ms. Timed surface runs ended 0.00247 mm apart after different event coalescing. Identical initial and reset poses matched color and triangle IDs. No timer experiments shipped.

Inventory covers 54 shared decisions, 35 partial routes, 2 separate implementations, 7 adapters and 149 removals. MSVC folded both new functions into their linked camera callers. Application JS grew by 229 bytes, WASM by 1,023, EXE by 1,218 and standalone HTML by 860. Physical input and DPR 2 remain open.

## U3az Animated hierarchy replay

[Paired delivery](https://github.com/mozg4D/frame/tree/17fadb0a55ed7e6f8d2ef43e9fdc9691ddf26d86) · [Evidence](evidence/U3az.json) · Source `a2f78da5` · Version `2026 28 dec 15:05` · Core `84973ce284041617ca0364132e76b1a48c079201fbbeaba7449e0ce3dc980301`

Browser Ungroup and Redo left a removed group's track visible until reopen. Both journals now insert withdrawn records at their saved slots with `editor::restoreSlots`. The desktop exchanges scalar rows and point aliases. The PWA stores owner tracks by UI ID and passes only indices to WASM. The three-owner browser example now costs 957 bytes after Ungroup, up from 740.

Plain Duplicate can retain a validated suffix of identical live owners. Changed order, replacement data and clipboard installation still use the full path. Plain group branches keep mesh topology. Motion paths reuse the pane rectangle and project each sample once with the same eye clipping. Two isolated U3ay test fixtures now load the required functions.

ABBA medians on RTX 2080 Ti, DPR 1, in full API milliseconds for Duplicate / Undo / Redo. With 64 selected groups among 512 animated owners the PWA moved from 160.6 / 65.8 / 80.0 to 89.8 / 6.2 / 16.9. The EXE measured 2.12 / 0.39 / 0.40. Journal charges and live track counts were stable. One browser copy among 10,000 groups moved from 113 / 123 / 133 to 47 / 22 / 35. For 384 branches Duplicate took 221 ms in PWA and 14.33 ms in EXE, previously 228 and 14.16 ms.

52 shared decisions, 35 partial operations, 2 independent implementations, 7 adapters and 145 retired paths. JS +5,060 B, WASM +386 B, EXE +1,247 B, standalone HTML +2,308 B. The two browser resources together grew 1,022 B under Brotli. Physical input, DPR 2 and the full suite remain outside these checks.

## U3ay Animation ownership on transfer

[Paired delivery](https://github.com/mozg4D/frame/tree/c8256c774f9d9d43dde758893513c051433aa6a2) · [Evidence](evidence/U3ay.json) · Source `fa49dacb` · Version `2026 28 dec 14:42` · Core `e49bf4e178defc5c8177c253e480399c87a211d03f78acd370c376260a114794`

The previous EXE dropped keys when duplicating or pasting a camera. Existing copies saved without keys need the original animation. Both builds now use `editor::CameraTransfer` and `channelReference` to retain the resident camera and find referenced IDs. Desktop moves scalar tracks, point keys and alias bindings between live owners and history. The browser retires channels with their UI owners. Track storage and history publication remain separate.

The pair passed 64 states including edited copies, a frozen clipboard, empty Paste and reciprocal HASH. Both browser meshes reached 20 mm at frame 15 after Paste, Duplicate, replay and reopen. Native checks included Ctrl cancellation, interleaved removal and group dissolution.

For 64 copies among 512 animated groups, the old PWA accumulated 1,280 channels after six cycles. The new PWA held the expected 576. Desktop retained 1,728 axes, previously 1,536. Median API Duplicate, Undo and Redo took 159.19, 70.06 and 81.21 ms in PWA, 2.11, 0.40 and 0.41 ms in EXE. Browser history charged 531,132 bytes and desktop charged 292,792 live or 369,400 after Undo. Ten samples per build and host. The old results omit work or retain dead rows.

Inventory now records 51 shared, 35 partial, two separate and seven adapter entries. Five more paths retired. JavaScript grew by 1,408 B, WASM by 268 B, standalone HTML by 692 B and EXE by 24,121 B. DPR 1, headless WebGPU and DX12 on RTX 2080 Ti. Physical input and broad acceptance remain open.

## U3ax Camera dependencies and navigation

[Paired delivery](https://github.com/mozg4D/frame/tree/a66d7ca3e5a90bf40c8ef4eb19c03cdbd2ad1747) · [Evidence](evidence/U3ax.json) · Source `2d4bea26` · Version `2026 28 dec 14:10` · Core `30840fb2a5bb4256673fde8a6afaa791c0451641bad33ebd7a6b55ecede2fc96`

The EXE allowed camera moves through an animated parent Target or nested locator and blocked moves on an overridden binding. Both hosts now follow the winning paths in the C++ evaluation graph. Verified 100,003 rows, ten shared files, manual moves and binding history.

Surface completion order affected up to 43 pixels and 20 triangle IDs on a 7,144-triangle file. The PWA now restores file order before assigning IDs. Ten forced orders and five regular opens matched the reference, including raw IDs.

On 12,055 rows, camera scans fell from 486 to 24 and empty overlay scans from 61 to zero. Median drag delivery to submission fell from 7.3–7.9 to 1.5–2.1 ms. For wheel input at 120 Hz before coalescing, median delivery to applied frame fell from 9.1–12.5 to 2.4–4.4 ms. Its p95 reached 15.4 ms and GPU p95 rose from 0.48–0.51 to 0.84–0.90 ms. At 55 rows, surface p95 rose from 8.9–9.3 to 9.5–15.1 ms.

At 100M triangles, both poses matched U3aw and 40 wheel events reached frames without geometry revisions. Fitted medians were 0.7–0.8 ms CPU and 17.67–17.97 ms GPU. The restart after a Windows counter interruption showed 7.378 GB tracked, within 160 B of the control. DX12 preserved projection, color samples and the pick through 500 m round trips. No physical input, display latency, DPR 2 or full suite.

## U3aw Duplicate command and replay

[Paired delivery](https://github.com/mozg4D/frame/tree/a31667cfbb0fdfed8d9a9068c8d6135d9fde4697) · [Evidence](evidence/U3aw.json) · Source `635abdfc` · Version `2026 28 dec 13:22` · Core `49d65c1a5e116376537c77397de844ca977f85d9ebbfd694b8454db030acafd9`

Duplicate now uses the portable command registry and group inspection. Both editors expose ordered roots through `objects`. The desktop pipe retains primary identity and status. Browser replay projects new GUIDs before dependent position, parent and selection writes. It resolves UI handles after publication. Copy payload installation still belongs to each host.

Both prior releases failed six browser Redo cases. Desktop could not bind `copy.objects.0.hash`. Eight transactions now replay twice on both hosts and failure on step three preserves the old Redo. An eight-command chain survived three cycles and reciprocal HASH opens. All 37 browser lifetime conflicts remained retryable. Hardware tests used RTX 2080 Ti at DPR 1. No physical input.

ABBA medians for one leaf among 10,000 groups changed from 116 to 118 ms on web and 0.24 to 0.28 ms on desktop. History stayed at 2,472 and 8,128 bytes respectively. For 384 two-row branches desktop API latency rose from 5.63 to 14.40 ms with full descriptors. Menu actions skip projection. JS grew 1,837 B, WASM 342 B, EXE 2,143 B and standalone 864 B. The inventory retains 49 shared algorithms and 35 partial routes, with two more redundant definitions removed.

## U3av Duplicate history

[Paired delivery](https://github.com/mozg4D/frame/tree/86f40f2d7d8c7236b83e7f71e480b51aed830244) · [Evidence](evidence/U3av.json) · Source `2cb2ae69` · Version `2026 28 dec 12:54` · Core `9f9a3455140356081fbbc15bd5eb729a708e240d1f93647c2d0b9191c14e7290`

A single C++ owner and parent check now covers desktop replay, web group edits and ordinary web Duplicate. A displaced non-group copy used to pass desktop admission. Refusal keeps the original entry available after repair. Web retains the new rows, exact selection and focus when the root and old rows are unchanged. Merge, placement, paste, batches and nonlocal edits still use full snapshots. Cancellation keeps a temporary rollback state.

Passed 3,764 native assertions, 232 WASM cases and 32 web lifetime conflict and retry cases. The first gesture run caught an invalid optional lookup on removal. All 15 final buffer and paged gesture checks passed, including Escape with prior Redo. With 2 or 1,024 other groups, an instrumented mesh, Target and Instance copy retained 5,680 B, then 5,824 B after archiving. GPU digests and references survived replay and HASH reopen.

In 12 release samples per build one leaf among 10,000 groups retained 29,554,406 → 2,472 B on web. Median Duplicate fell from 201.8 to 123.8 ms. Undo and Redo still cost 125.3 and 129.1 ms with full record and UI publication. Desktop medians were 0.23–0.32 ms. With 384 branches, web Undo and Redo rose from 11.5 and 34.3 to 12.1 and 35.9 ms. Maximum desktop Redo rose from 1.03 to 3.09 ms. In a separate browser run, six leaf copies raised post-GC heap by 33.43 → 0.49 MB and backing storage by 16.56 MB → 792 B. Chromium reported these counters after collection.

Inventory counts 49 shared decisions, 35 partial operations, 2 separate implementations, 7 host adapters and 133 retired paths. JS grew by 3,444 B. Common C++ fell by 217 B. WASM grew by 1 B, EXE by 1,033 B and standalone by 1,364 B.

## U3au Author snapshot reuse

[Paired delivery](https://github.com/mozg4D/frame/tree/c4a834f8f3d99f47b0313818e621251f4f3a068b) · [Evidence](evidence/U3au.json) · Source `c1535c5d` · Version `2026 28 dec 12:36` · Core `01aded0013dd7e8e3243ed8e078f8d799b9dedd0690b4f7b3c40c67663ea176d`

Both runtimes check retired identities through sorted string views. Web keeps a private weak set of validated, recursively frozen envelopes. Public reads return independent, editable copies. Merge reuses one portable root plan after checking the live document, root identity and inverse budget. The two hosts still store reservations and schedule replay separately.

On a 65,535-ID document web median Open fell from 2,660 to 301 ms, Duplicate from 1,890 to 33 ms, Undo from 3,711 to 24 ms and Redo from 3,766 to 25 ms. Desktop Open was 81.7 → 74.1 ms and Undo 0.40 → 0.42 ms. Four command samples per build include transport. A separate browser trace found zero repeated envelope validations on Undo, down from 274 calls and 35.7 MB of input. Post-GC heap after Redo was 10.20 → 8.69 MB. For two 128-record roots, web Merge fell from 35.4 to 21.6 ms and desktop took 2.85 → 2.89 ms across eight runs.

Passed 446 native assertions, 882 browser checks, 232 portable cases, both HASH ledger hosts and 195 author routes. U3at CI failed a static search for the old three-argument replay call. Its replacement executes both replay paths and verifies live camera preservation, primary selection and poses. All 34 focused history contracts passed. Inventory remains 48 shared, 35 partial, 2 separate and 7 host adapters, with 131 retired paths. JS grew by 1,571 B, WASM by 4,568 B, EXE by 5,146 B and standalone by 3,056 B.

## U3at Duplicate branch planning

[Paired delivery](https://github.com/mozg4D/frame/tree/a25727883ec0746edb23159a09b3fd5ea53751aa) · [Evidence](evidence/U3at.json) · Source `d303bbac` · Version `2026 28 dec 12:11` · Core `26e01571385c29063b0077ca4d6e0037796258d9698e699dc7d5c2f9ec50a804`

The previous EXE appended copies in traversal order. Web replay could change the selected row order. Both hosts now use the same nonrecursive C++ walk to resolve overlapping requests, detect cycles and issue parent-first installation indices. New branches appear first in document order. The first surviving requested root retains focus. Web clipboard capture and paste use the same walk, including partial clipboard references. Desktop Ctrl drag transfers its creation snapshots into history, with the displaced row keys and prior selection available on cancel.

Eight two-host cases verified parent links, repeated IDs, unrelated focus changes, Undo and Redo, direct HASH row decoding and reopening in the other editor. Native checks passed 2,779 assertions. The portable matrix passed 232 checks. Web buffer and paged copies passed 13. An initial clipboard shortcut remapped an unselected owner and failed the reference fixture. The fix passed all 53 checks. The inventory has 48 shared decisions, 35 partial operations, 2 separate implementations and 7 host exceptions. Both hosts still install geometry and payloads separately.

For 384 branches, desktop median Duplicate fell from 13.37 to 5.41 ms and retained history from 4.32 to 3.16 MB. Web took 242.61 → 246.64 ms. A single copied leaf among 10,000 groups still retained 29.55 MB on web. Desktop Undo after a full inspection rose from 0.72 to 3.20 ms over six samples. In 64 immediate Undo cycles per build, medians were 0.315 → 0.300 ms and p95 stayed at 0.348 ms. No cause is assigned to the first difference. JS grew 1,250 B, WASM 340 B, EXE 8,729 B and standalone 784 B.

## U3as Document identity admission

[Paired delivery](https://github.com/mozg4D/frame/tree/fb361be22661d7d7949e774bcdee283a9d439cdf) · [Evidence](evidence/U3as.json) · Source `d5f8375e` · Version `2026 28 dec 11:45` · Core `323ac8d331aaba848e45542555a4a73e3743153c2de3a3169dbb1c2c6c78706d`

Replacement, transfer and HASH import use the portable reservation ledger. Each change charges the difference between the prior and proposed ID counts for that owner. The browser keeps membership and publication local, sending up to 128 count pairs in 1,032 B of reusable WASM scratch. Both link maps confirm the same admission routine. The inventory has 47 shared decisions, 34 partial operations, 3 separate implementations and 7 host exceptions.

Both hosts accepted 65,536 IDs and refused overflow without replacing the scene. The bridge checks include competing plans at 4,095 owners, cancellation and a stale document. Undo kept the copied ID reserved and the rejected repeat preserved Redo. Native authoring passed 442 assertions, browser data 882 checks and the matrix 232.

In ABBA runs, median writes of 128 records took 30.76 → 31.06 ms on web and 3.43 → 3.35 ms on desktop. In the 65,535-ID fixture web Undo and Redo still took about 3.7 s each, desktop below 0.5 ms. Full scene snapshots and replay remain separate work. JS grew 1,163 B, WASM 1,015 B, EXE 1,214 B and standalone 948 B.

## U3ar Authored spline boundaries

[Paired delivery](https://github.com/mozg4D/frame/tree/d9d4be8ec96ea1d9ede1b65034a31c13a4668ea0) · [Evidence](evidence/U3ar.json) · Source `eacdc331` · Version `2026 28 dec 11:15` · Core `c184ff99a6d55c7a6aae9a1b19b72c59f347ddbb2b700026bbd382de1cb91aa0`

Both hosts lost authored rims from SPL1 v3. The PWA dropped both cells on an unedited save. EXE kept them until an inspect and replace cycle. The portable reader now turns vertex rims into oriented references at import. Numeric endpoint pairs preserve distinct names containing delimiters and retain the existing last-edge choice for parallel spans in v3. Existing v4 edge references remain explicit. Files already saved without rims need the original authored data.

Native HASH, the browser codec and WASM topology packets share the reader. Typed replacements and exports use the same directed-path check. The browser stages endpoint indices and the cell section once per cage. Both release maps contain the reader. Four local checks were retired. The inventory has 46 shared decisions, 34 partially shared operations, 4 separate implementations and 7 host exceptions.

The four host routes passed 392 checks each, including a rejected replacement between Undo and Redo. With the wire fixture the total was 1,622. The prior decoder confirmed both edited and untouched exports. On 16,384 cells, median vertex-list encoding fell from 123.28 to 65.13 ms with identical bytes and 16 MiB WASM capacity. On 2,304 cells the application open/export medians changed from 83.13/28.41 to 81.10/27.39 ms on web and 10.38/10.84 to 10.30/11.01 ms on desktop. Maximum export latency rose on both hosts. JS grew 1,231 B, WASM 2,400 B, EXE 2,180 B and standalone 2,490 B.

## U3aq Wheel depth across origin changes

[Paired delivery](https://github.com/mozg4D/frame/tree/2ae8f2c33ef7143ca2dbc6bcdbf3e6e25794410d) · [Evidence](evidence/U3aq.json) · Source `0fe7ae2a` · Version `2026 28 dec 10:51` · Core `62eb9ec001d17a4976b97bda8e7a92a59cb93474c37189e42164bef2c93ccf44`

The WebGPU host now resolves picks against the origin and scale captured at submission. A deterministic 500 m origin shift during readback previously moved X from 11 to 500011 mm. Trusted wheel reversal across the rebase radius returned within 0.00242 mm. The hit differed by 0.00219 mm across sectors. Reloading the same pose and sector restored every color and triangle ID.

Empty rays skip GPU allocation and readback. Repeated stationary wheel input on a retained assembly can issue one bounded pick from the newly submitted camera. Reuse requires the exact ray, clip, origin, view, gesture and geometry revisions. Busy streams keep coalescing. Plugins and splines still compete for the nearest hit. Shared cursor math and DX12 depth acquisition are unchanged.

Two DPR 1 runs on RTX 2080 Ti measured trusted input to geometry submission. Surface medians fell from 7.5–7.7 to 2.4–2.5 ms and from 8.3–8.9 to 2.8–3.0 ms on 258,864 triangles. Surface p95 reached 11.5 ms. At 120 Hz injection the empty-ray median improved to 2.6–2.8 ms while p95 rose from 8.7–9.6 to 15.3–15.4 ms. Frame GPU times also increased in some runs. Display traces had sparse swap feedback.

ABBA on 64 meshes and 100M triangles preserved both rasters and the 7,377,791,556 tracked buffer bytes. Candidate CPU/GPU frame medians were 0.9/18.02 ms fitted and 0.8/17.25 ms rotated. Surface wheel latency was comparable. DX12 preserved projections, sampled pixels and world hits after 500 m camera round trips. JS grew 2,424 B, EXE 805 B and standalone 1,068 B. WASM and ownership counts are unchanged. Physical input remains open.

## U3ap Instance source history

[Paired delivery](https://github.com/mozg4D/frame/tree/94387b59b0dc49134a1510c4065d5ed159c044ac) · [Evidence](evidence/U3ap.json) · Source `5f4409ef` · Version `2026 28 dec 10:08` · Core `62eb9ec001d17a4976b97bda8e7a92a59cb93474c37189e42164bef2c93ccf44`

The portable editor checks the live Object GUID and chooses the opposite endpoint. Desktop projects repeated writes in transaction order. The web journal keeps a 48-byte edit and editor context. With no dependent generators or plugin hooks it updates one HASH payload and publishes replicas. File transitions and compound web edits retain their resource snapshots. Rejected UI history used to reset the field epoch and file revision. Eighteen stale browser cases now preserve both on repeated refusal and replay after repair.

In ABBA runs on 10,000 groups with two cubes and two nested Instances, the PWA median for a source change fell from 603.050 to 30.484 ms, Undo from 807.515 to 53.338 and Redo from 807.249 to 48.059. The new p95 values were 32.080, 55.054 and 56.806 ms over 24 calls each. Desktop medians moved from 0.326/0.368/0.367 to 0.308/0.356/0.359 ms. Compare each host to itself because their transports differ. Twelve retained edits fell from 19,180,548 to 2,592 bytes on web and from 125,928 to 48,192 on desktop. Steady GPU frame medians were 0.070 to 0.071 ms on web and 0.149 to 0.148 on desktop.

Three native suites passed 3,326 assertions. Real browser input covered drop, Escape, clear, history and shared GPU buffers. The U3ao portable CI failure came from an isolated plugin test always accepting references. The fixture now uses shipped WASM and checks rejected writes. A stale draw expectation reproduced on U3ao. One draw packs 1,000 exact copies and a separate 255-copy case checks the bundle fallback.

Application JS grew by 4,963 bytes, common C++ by 2,979, desktop C++ by 1,246, headers by 334 and the WASM adapter by 537. WASM, EXE and standalone HTML grew by 227, 7,545 and 1,872 bytes. The register has 46 shared, 34 partial, 5 separate and 7 adapter entries, with 114 retired paths.

## U3ao shared replica dependencies

[Paired delivery](https://github.com/mozg4D/frame/tree/3896bb925761326e3237e192907212391975a150) · [Evidence](evidence/U3ao.json) · Source `f30aa486` · Version `2026 28 dec 09:43` · Core `2b218f6f1216bd3c94ade34290f011e932139544b652e67ee2831e2a9ea50099`

A single iterative C++ check now considers parent, Instance and Object Cloner edges together. Children under an Instance still participate. The desktop adapter gathers the affected branches, ancestors and sources. WASM accepts a flat table. The solver reuses its 24 bytes per row for ordering and reachability. The final maps retain the desktop graph caller and WASM export, with no separate solver symbol in either build.

Six of eight invalid source moves and adoptions on the old web build changed the scene and erased Redo. Both hosts now reject all eight with intact history. The pair also accepts valid simultaneous moves in either sibling order. Tests covered dormant bindings, nested aliases, native row drops and a 100,003-row WASM graph. Two native suites passed 2,356 assertions, WebGPU passed 206 instance checks at DPR 1, and all 33 inventory tests passed. A parser recovery for the unnamed flag enum is recorded explicitly.

On 10,000 groups a valid source switch still costs 526.621 ms median in the PWA and 0.229 ms on desktop including different command transports. Six profiled web edits spent about 1.42 s in snapshots. Application JS grew by 429 bytes, common C++ by 2,498, headers by 576 and the WASM adapter by 413. Desktop C++ fell by 392. WASM, EXE and standalone HTML grew by 1,757, 2,270 and 1,120 bytes. The register has 45 shared, 34 partial, 5 separate and 7 adapter entries, with 113 retired paths.

## U3an resident spline gestures and shared patch controls

[Paired delivery](https://github.com/mozg4D/frame/tree/f2853903bff2fb4739bc17968ee10485671ab4f2) · [Evidence](evidence/U3an.json) · Source `efd13bd0` · Version `2026 28 dec 08:46` · Core `6ea8d8dd61fc0182c45b061eaf27d70cef3de9eb1d00ea6b397af740e243a4a1`

Both hosts use the same C++ incident ranges, edge resampling and local origin rule. A prior desktop splice on two compatible cages dropped half the triangles. That splice is gone. Multiple inputs, changing dependencies and unsupported layouts use a canonical solve. Eligible held edits keep the original boundaries, update incident aliases in the live vertex buffer and suspend culling for affected bounds. The hosts own GPU dispatch and settlement. Release restores the canonical plan. Cancellation restores the exact previous bytes.

On WebGPU a coalesced pointer move can now submit within the same animation frame. In ABBA runs with 96 trusted pointer events per version on 2,304 cells, the median from input to geometry submission fell from 18.5 to 3.3 ms and p95 from 18.8 to 4.3 ms. CPU medians were 1.8 and 1.7 ms, GPU medians 0.266 ms each. A further 48 events on the final WASM confirmed 3.3/4.3 ms. Each event touched four edges and four cells. Only the dragged point changed. Keyboard Undo, Redo and HASH reopen restored the expected coordinates.

Offscreen DX12 at 640 × 360 exercised the gizmo on 64 cubes at 10 km. CAD updated 108 of 13,824 aliases and Organic 243 of 31,104. Readback found no error in tested positions or changes outside the chosen rows or to metadata. First submissions took 1.004/0.479 ms. The following 24 moves per mode measured 0.234/0.209 ms median and 0.285/0.439 ms p95 including ring waits. A separate 2,304-cell CPU setup probe measured 194.937 ms cold and 0.294 ms with a retained 2,365,600-byte layout. Eviction from the 8 MiB cache can still incur the cold cost.

On the 500k instance orbit, 40 warmed frames measured 1.700/1.690 ms CPU/GPU medians and 6.482/6.396 ms p95. The second depth pyramid pass took 4.848 ms in an earlier isolated frame and at most 0.127 ms in the series. The cause of the remaining latency spikes is open. Measurements exclude physical input and presentation.

Application JS fell by 1,002 bytes and desktop C++ by 1,562. Shared C++ grew by 5,411, headers by 6,941 and the WASM adapter by 3,775. WASM, EXE and standalone HTML grew by 4,376, 17,421 and 2,360 bytes respectively. Eight Windows suites passed 69,364 assertions. All 32 inventory tests passed. Coverage is 44 single implementations, 34 partial, 6 separate, 7 adapters and 109 retired paths. The desktop link map retains the gesture entry, range preparation and command recorder. The preview wrapper and incident tiler have no standalone desktop symbols. No DPR 2 or full suite.

## U3am detached wheel anchors and assembly navigation

[Paired delivery](https://github.com/mozg4D/frame/tree/4c2191eb61be5642fc60db14a02e4a4cd97e9a1c) · [Evidence](evidence/U3am.json) · Source `8a454eec` · Version `2026 28 dec 08:22` · Core `69ba5a8a69bc20fdcc879c4b827ac09b8d67e64eb11fd9207fbc29e1a8c0d5a6`

Detached DX12 views previously discarded a center pick. The hovered pane now places the requested pixel in the existing readback slot, adding 32 bytes per frame slot. Navigation reuses a completed hit only for the same pane, exact pixel, camera, projection, shading mode, dimensions and scene revisions. A miss or pending slot keeps the existing fallback. Input, rendering, overlays and detail selection agree on the extra pixel in odd splits.

A real off-center hit matched a synchronous DX12 reference. Two offscreen panes at 1184 × 860 measured median CPU submission of 0.500/0.493 ms and GPU time of 1.356/1.375 ms for idle/hover over 12 frames each. The 500k fixture took 0.929 ms CPU including waits and 0.971 ms GPU. These are independent measurements.

WebGPU retains eligible navigation batches from 64 rows. Consecutive untagged nested occurrences can share their source's affine block across classified surfaces and lines. On 191 rows including 144 occurrences, entries to the mesh iterator fell from 265 to 4 for orbit, 258 to 2 for pan and 257 to 2 for drag zoom over 28 events each. These counts include short visits. At 60 Hz all 60 wheel inputs were accounted for, with 620 to 31 iterator entries and 8.4 to 8.2 ms median input to submission (p95 rose from 9.8 to 10.8 ms) in one instrumented session per build.

Without counters, ABBA runs gave four passes per build. Median of per-pass input-to-submit medians in ms fell from 2.50 to 2.00 for orbit, 2.25 to 1.80 for pan, 2.20 to 1.80 for drag zoom and 7.80 to 7.55 for wheel. Wheel CPU p95 rose from 2.35 to 2.70 ms while input-to-submit p95 went from 9.40 to 9.15 ms. Presentation and OS event delay remain open.

An earlier build switched to a cached coarse tier during a wheel gesture because rebasing invalidated the draw plan. The motion deadline now survives that invalidation. The 264-occurrence regression holds level 8 through a rebase, then settles without another input. The 191-row trace stayed at level 16 through all four passes with zero topology changes. On 100 million triangles, before the wheel correction, both fixed poses matched color and raw IDs. Fitted CPU/GPU medians were 0.8/22.018 and 0.7/21.638 ms. Rotated GPU time was 21.223 and 21.170 ms. The sampled private process peak rose by 37 MB and dedicated memory fell by 8 MB.

The shipped core and WASM bytes are unchanged from U3al. Application JS grew by 1,917 bytes, desktop C++ by 2,386 and headers by 2,179. EXE grew by 2,639 bytes and standalone HTML by 780. The two targeted native suites passed 300 assertions. Hardware checks included selection, visibility, Undo, Redo, HASH reopen and ordered wheel anchors. All 31 inventory tests passed. Coverage remains 41 single implementations, 33 partial, 6 separate, 7 adapters and 102 retired paths. No physical input, DPR 2 or full suite.

## U3al motion paths and relative time

[Paired delivery](https://github.com/mozg4D/frame/tree/a9e265b032a2873a986003bda9a06e63ecd752f3) · [Evidence](evidence/U3al.json) · Source `0b7c2dff` · Version `2026 28 dec 07:19` · Core `69ba5a8a69bc20fdcc879c4b827ac09b8d67e64eb11fd9207fbc29e1a8c0d5a6`

EXE and WASM now use `anim::evalCubicSegment` for Step, linear and cubic scalar intervals. Handle times stay relative through the solve. The packed track resolves optional and automatic handles, and the desktop uses its evaluated handles. Moving the four-frame probe to 2⁵² previously changed all three WASM samples. The translated results now match exactly. This numerical probe lies outside the UI timeline.

Position tracks and their handle offsets stay in millimetres through import, editing and export. The renderer and native charts still consume metres. A 9 mm key used to become 9.000000000000002 mm on save. Live key and tangent edits, seek, Undo, Redo, two saves, mixed Step exchanges and a subsequent edit passed on both hosts. Playback respects a fractional last frame and advances at most one frame per tick.

The desktop previously stopped at 65 transforms, returning 65 mm for a 96-object chain whose end should lie at 104 mm. Both queries now report 104 mm. A path collects its ancestor frames and channel pointers once, with temporary storage proportional to depth. On 512 groups and 1,536 tracks, median desktop `animation.trajectory` time in ms went from 0.225 to 0.174 at depth 1, 1.575 to 0.272 at depth 32 and 3.033 to 0.476 at depth 96. The last p95 went from 3.651 to 0.599 ms. Four ABBA sessions measured 40 calls per depth per build through the command bridge. The old depth-96 result omitted 31 owners.

Against U3ak, the portable sources shrank by 1,842 bytes. Desktop sources grew by 1,475 bytes and headers by 244. Application JS was unchanged. EXE shrank by 771 bytes, WASM grew by 618 and standalone HTML grew by 268. Five focused native suites covered the sampling changes before the playback fix. The two CPU matrices verified 31 animation and three HASH cases, including the corrected playback, Camera leveling and handle-length witnesses. All 31 inventory tests passed. The verified counts are 41 single implementations, 33 partial, 6 separate, 7 adapters and 102 retired paths. Timed Target and Camera constraints, reply formats and motion editing remain open. No physical input, DPR 2 or full suite.

## U3ak shared Radiance cameras

[Paired delivery](https://github.com/mozg4D/frame/tree/169b3597c46cc451921b7ccb17d13e0fe15e146b) · [Evidence](evidence/U3ak.json) · Source `973e0eb0` · Version `2026 28 dec 06:22` · Core `9d7756e7df6ea6d1181eb5d407085b0cbf6f1ad9b46918c9cb453a5e537e7cda`

Both hosts validate all RGBE scanlines before allocating the output. [Radiance scanline order](https://radsite.lbl.gov/radiance/refer/filefmts.pdf) and the [RLE marker](https://github.com/LBNL-ETA/Radiance/blob/master/src/common/color.c#L570-L606) apply even to short rows. The desktop now uses the same mantissas as WebGPU, removing its previous half-unit offset. Desktop GGX receives full-resolution values. The WebGPU camera requests at most 512 × 256 samples and keeps its 60,000 ceiling.

U3aj lost embedded Camera images on desktop save and rendered a neutral background for both test colors. The desktop now resolves the asset ID first and retains it through history, clipboard and Merge. DXR uses the selected render Camera's environment. WebGPU invalidates a cached texture when new bytes arrive under the same ID. Two documents shared Camera and image IDs. Four DXR renders, both WebGPU returns and the embedded bytes matched after save and reopen. The offline Player also passed.

A 2048 × 1024 RLE Camera change reached the return from WebGPU `writeTexture` in 20.45 ms median, down from 56.40 ms. Four fresh browser sessions ran in ABBA order with one warmup and six changes each. The decoded array fell from 32 to 2 MiB. The WASM heap stayed at 16 MiB instead of growing to 34.44 MiB. The timer excludes GPU completion and presentation.

The shipping builds now emit both maps for inventory. Both link the same scanline loop. Compared with U3aj, JavaScript shrank by 363 bytes, WASM by 1,577, EXE by 11,703 and standalone HTML by 636. The three Brotli files together grew by 1,636 bytes. The inventory records 40 single implementations, 30 partial, six separate, seven adapters and 96 removals. Tests covered 246 native assertions, both hardware hosts at DPR 1 and 30 inventory checks. Physical input, DPR 2 and the full suite remain outside this run.

## U3aj structured scene identifiers

[Paired delivery](https://github.com/mozg4D/frame/tree/0e294fac087ceba195169d63034c79ad1c6b38bb) · [Evidence](evidence/U3aj.json) · Source `15cdf96c` · Version `2026 28 dec 05:50` · Core `c1f6b589d7e5344ed75245129fdd077e21ee67fba7989242da2e53b0ad70988c`

The C++ index now mixes both halves of a GUID before bucket selection. Previously all 10,000 padded hexadecimal IDs landed in one of 16,384 buckets. The longest chain in the same distribution probe is now five. Generated and stored IDs are unchanged. The browser uses JavaScript maps. The WASM binaries differed only in their 64 source ID bytes.

| Counter layout | Previous EXE | Current EXE |
| --- | ---: | ---: |
| Last wire bytes | 2,344.77 ms | 40.22 ms |
| First wire bytes | 35.15 ms | 38.31 ms |
| Mixed identifiers | 43.47 ms | 43.87 ms |

These are median `scene.open` times including the command pipe for eight warm opens of 10,000 synthetic owners per case. The first-byte regression is 3.16 ms. Two saves and a reopen preserved every ID in order and 128 Unicode names. With the counter last, inspecting 512 references fell from 28.72 to 7.08 ms. Process private memory sampled after opening ranged from 446.9–449.7 to 447.5–452.9 MiB. Dedicated GPU memory was 166.6 MiB on both builds.

The previous CI failure came from an isolated HDR test without its WASM module. The corrected harness runs the shipped module. The editor and offline Player submitted identical half-float camera texels on an RTX 2080 Ti at DPR 1. Checks included 1,033 native assertions, 93 Player CPU checks, both paired editors and offline exports. The EXE grew by 20,475 bytes, standalone HTML shrank by eight. The inventory identifies a seventh independent implementation in the two Radiance decoders. No physical input, DPR 2 or full suite.

## U3ai mesh readback and camera geometry

[Paired delivery](https://github.com/mozg4D/frame/tree/bd5bfdd6b3c03683967531ed4fbdfcc79528bad5) · [Evidence](evidence/U3ai.json) · Source `e77cfc46` · Version `2026 28 dec 05:16` · Core `1d978a80fc961b00d161790dcb7de0b931cc4f220f50706c6d3ac944bf2c66b4`

WebGPU now retains the paged texture owner during camera reads. U3ah produced a blank image for a 4,096-triangle paged mesh. The PWA and offline editor now match the buffer mesh at all seven sampled pixels. Both worker and editor use the same WASM BLAS builder. TLAS packing uses a single allocation. The old JavaScript BVH and HDR algorithms remain only as test references. DXR uses driver acceleration structures.

On an RTX 2080 Ti at DPR 1, median WebGPU readback of 405,000 triangles fell from 1,235.9 to 13.9 ms over 14 samples per build. Three copies replaced 446 with at most 4 MiB per staging buffer. All vertex and index values survived HASH reopen. On a separate 73,728-triangle grid, the full in-page `measure.gap` call fell from 236.9 to 29.85 ms over ten samples per build. Both queries reuse one packed input. These timings exclude presentation.

The inventory now verifies the existing C++ mesh clearance kernel on both hosts. Collection and projection still differ. Both editors passed the bidirectional clearance, exclusion, replay and save checks, 153 live tools, 187 authoring routes and offline Player checks. The 29 inventory tests cover 39 shared decisions, 28 partial routes, six independent implementations, seven platform exceptions and 88 retired paths. JavaScript shrank by 34,259 bytes, standalone HTML by 8,075 and EXE by 6,017. WASM and executable code matched U3ah. The native package embeds the updated exporter. No physical input, DPR 2 or full suite.

## U3ah field responses and author references

[Paired delivery](https://github.com/mozg4D/frame/tree/482542f4651f36055a8580f8a9548246c122d7ab) · [Evidence](evidence/U3ah.json) · Source `a88e17d4` · Version `2026 28 dec 04:43` · Core `1d978a80fc961b00d161790dcb7de0b931cc4f220f50706c6d3ac944bf2c66b4`

The shared C++ contract admits responses for `fields.read`, `fields.list` and `fields.readBatch`. The browser counts escaped UTF-8 bytes and crosses WASM with three counters. The desktop observes live fields during validation and reference inspection, then writes requested descriptors directly to the reply. Both hosts still build and measure their own results.

Both packaged editors accepted 262,144 bytes and refused one extra byte with unchanged history. Undo and Redo restored the exact Unicode names. The adapter and native tests covered 8,192 values and depth 64 on both sides of each limit. On the RTX 2080 Ti at DPR 1, WebGPU and offscreen DX12 exposed 153 tools and passed 187 authoring routes, including four ordered reference round trips. Both offline exports passed. The focused checks included 613 native assertions, 230 WASM checks and 28 inventory tests.

On 10,000 groups, the median for reading 128 long names fell from 1.9 to 1.2 ms in the PWA and from 6.63 to 5.81 ms in the EXE including the pipe. Two runs per build in ABBA order gave 40 samples per operation. The browser took 17.5 ms to edit 128 ordinary fields against 17.7 ms before. In a separate trace, canvas or tree measurements forced 6.4–6.9 ms of layout. These timings exclude presentation.

Desktop inspection of 512 references to one owner took 30.42 ms on suffix counters and 7.34 ms with the same ID bytes reversed. The GUID table needs better distribution for structured IDs. The inventory records 38 shared decisions, 27 partial operations, six separate implementations, six adapters and 78 retired paths. Scripts grew 1,119 bytes, WASM 67 and standalone HTML 664. The EXE shrank 1,622 bytes. Whole-process RAM, physical input, DPR 2 and the full local suite were outside this check.

## U3ag polygon identity and spline editing

[Paired delivery](https://github.com/mozg4D/frame/tree/adaed589edb94e670e5a5e0eda66ad08d8e9b644) · [Evidence](evidence/U3ag.json) · Source `de065d49` · Version `2026 28 dec 04:05` · Core `2f569a15428c677c10e4af957314a5e1f5f13326719c75d7701b01a290547c91`

**Ownership.** Portable C++ computes the parameter on a perspective chord, the connectivity plan for spline copies and the extrema of Curves segments. Both editors use these decisions. The hosts still choose navigation candidates, assign spline IDs and publish edits. Navigation uses an 8 px hit radius. The desktop object picker keeps 12 scaled px. Native main and detached views share anchor selection. The detached wheel still needs an asynchronous mesh hit.

**Document safety.** A coincident edge with different indices collapsed in the desktop importer and a narrow UV seam disappeared. The desktop mesh now keeps the original row prefix and only stores IDs for added shading rows. Edits, Morph, history and export use the same mapping. An 11-vertex fixture preserved all 12 corners, unused and coincident rows, UVs and tag identity in both transfer directions. Mixed Step keys survived re-edit, Undo, Redo and reopen. Two successive EXE writes still move a 9 mm position key to 9.000000000000002 and 9.000000000000004 mm. The regression records that drift explicitly.

**Checks.** RTX 2080 Ti, WebGPU at DPR 1 and offscreen DX12. Both shipped editors exposed 153 tools. The pair passed 183 authoring routes, command checks and both offline exports. Focused tests covered 230 WASM checks, 7,226 native assertions including three reused suites, 36 spline deletion checks per host and 512 spline copy comparisons. The 64 disjoint edge case used one WASM call instead of 64. Median preparation fell from 44.79 to 1.05 ms against U3ad. This measures the copy adapter only.

**Navigation.** On the 191-slot assembly all eight Wire gestures matched the U3af inputs and final eyes without changing authored revisions. At 60 Hz, both Solid + Isoparms runs accounted for 60 events. Median time from the handler to a submission with updated zoom was 4.7 and 18.9 ms. The second run spent 14 ms between observing the new anchor and observing a submission. In a separate 24-event run, changed pixels arrived in 43.4 ms median including PNG capture and CDP transport. Physical display latency, detached Windows gestures and live Hub routing remain open.

**Scope and cost.** The review counts 37 shared decisions, 24 partial operations, six independent implementations and six adapters. Nine old paths were removed. The script bodies grew 5,114 bytes. Common and desktop C++ sources shrank 13,689 and 5,736 bytes. Headers and WASM glue grew 7,186 and 1,047 bytes. WASM, EXE and standalone HTML shrank 20,931, 24,997 and 6,027 bytes. Isolated folded-grid processing fell from 8.04 to 4.48 ms median and from 4,263,161 to 2,832,996 peak allocated bytes. With 1,000 chained reads EXE median increased from 19.26 to 19.52 ms and p95 fell from 23.47 to 21.86 ms. PWA median went from 181.41 to 177.55 ms. These samples do not establish a general speedup.

## U3af batch and geometry history

[Paired delivery](https://github.com/mozg4D/frame/tree/921eb785f8f81234745b90b8afab2274fa4b5a69) · [Evidence](evidence/U3af.json) · Source `c8380b2c` · Version `2026 28 dec 02:50` · Core `84796b525658f50a48db5408c4b86549814d177e3e96a4a2d9b38e785de13e07`

**Ownership.** C++ binds each batch reference once to an earlier result and preserves literal schema data. The two adapters still traverse the result, dispatch operations and replay journals. Numeric parameter validation, polygon crease cosine and Curves dependency sampling and triangulation now share C++ implementations. Host code still decides field availability, generator dependencies and plot axes. Crease history retains Float64 values and original rows. Unite smoothing retains millimetres. Camera samples round-trip through the unsigned 32-bit range.

**Two regressions caught before release.** After a sibling's history expired, changing a crease angle could reorder polygon rows during an in-place edit. Preserving the original rows fixed B3-COW-01. In G25-02 a new Symmetry could record a root destination before it acquired a GUID. Undo then refused the real parent. Assigning the GUID before capturing the moves reduced 12 conflicts in 24 controls to zero. The [paired regression](../tests/f27-parameter-admission.mjs) checks both input orders, Undo and Redo. The rejected package is excluded from the release history.

**Checks.** RTX 2080 Ti, hardware WebGPU at DPR 1 and offscreen DX12. The corrected pair passed 183 authoring routes, both offline Player exports, command and source identity, batch, collaboration, field, generator and Curves checks. Four-way saves covered authored numbers, batch data and Doc references. The unchanged core passed 38,530 assertions across ten native suites and 230 WASM checks. See the evidence for reused results. Physical input, detached desktop gestures, live Hub traffic and independent LAB qualification remain open.

**Measurements.** ABBA, two warm-ups and ten timed requests per leg. Median / p95 wall ms include transport and decoding. Each request reads the same owner throughout. Links alternate named and ordinal references. The 1,000-link desktop median increased 2.5% and its worst sample rose from 20.61 to 25.29 ms. Keep this case for the next batch change.

| Read batch | Web U3ae | Web U3af | EXE U3ae | EXE U3af |
| --- | ---: | ---: | ---: | ---: |
| 128 literals | 21.16 / 22.26 | 19.79 / 20.66 | 2.55 / 3.24 | 2.10 / 2.84 |
| 128 links | 20.40 / 22.81 | 20.09 / 22.62 | 2.63 / 2.98 | 2.69 / 3.16 |
| 1,000 links | 177.82 / 191.41 | 170.70 / 186.74 | 17.84 / 20.42 | 18.28 / 21.05 |

In a 191-slot Wire scene at 1024 × 900, two orbit passes used median GPU times of 0.846 and 0.871 ms in U3ae, 0.293 and 0.299 ms in U3af. CPU medians went from 2.3 and 2.1 to 1.9 and 1.6 ms. The first orbit's event-to-submit p95 rose from 13.2 to 16.2 ms. All 64 wheel updates reached submission in each build. The two median wheel delays went from 5.5 and 5.3 to 4.4 and 5.1 ms. Final poses matched exactly with no topology revision or author change. Sampled GPU buffers reached 35,967,140 bytes in each session. These observations cover one session per release. They cannot establish display latency, a repeatable speedup or total peak memory.

**Inventory.** 34 shared decisions, 23 partial operations, 6 independent implementations, 6 adapters and 62 retired paths. Both live registries expose 153 tools. Schema differences fell from 120 to 107. Four field and authoring signatures still differ. The link audit checks typed callers and triangulation code where MSVC inlined the functions. The mapped PE code section and WASM match the release.

Inline JS grew 6,274 bytes, common C++ 10,410 and WASM adapter C++ 4,118. Desktop C++ fell 4,972 bytes. WASM grew 8,632 bytes (3,058 Brotli), including a 7,195-byte Curves export. The new batch planner replaced the eligibility export. EXE grew 25,453 bytes and standalone HTML 6,983 bytes. The evidence lists all raw and compressed sizes against U3ae and the original baseline.

## U3ae cursor zoom

[Paired delivery](https://github.com/mozg4D/frame/tree/fd2ff48bb25ba8b6ecdca1028147b8dcaebc018a) · [Evidence](evidence/U3ae.json) · Source `426d09e4` · Version `2026 28 dec 01:58` · Core `9dceb969bd702993c9b03bbbf16ac541485143edc3e2696e6f7b8ec7b02b354d`

**Accuracy.** The two hosts use the same C++ step for cursor zoom and the same camera-normal and finite XZ planes. Only depth comes from a nearby spline. Before this change the desktop could steer toward the sample, intersect a kilometre-wide half-grid and cast a ray with Float32 axes. It now keeps Float64 axes until GPU packing and uses a 1,000 mm half-grid. In the MSVC control the cursor error fell from 2.253 to 0.000031 pixels and the error on a 10 km centre ray fell from 0.167 mm to zero at measured precision.

**Wheel grouping.** [NAV-14](../tests/wheel-anchor-order-browser.mjs) changed the cursor between ticks while a pick was outstanding. The first candidate, `646ebaae`, moved up to 54.92 px relative to sequential input. Grouping only adjacent ticks on the same ray brought this below 0.000002 px in eight cases at the origin and 10 km away. Pending jobs are invalidated by view and gesture generation. Wire now records stable short rows in a render bundle after two matching frames. The draw and shader paths stay the same.

**Checks.** The three original desktop failures now pass within 66 camera and I/O assertions. NavigationHoverAndDeterminism passed 42 DX12 checks with an offscreen renderer. The [WebGPU gesture fixture](../tests/navigation-input-browser.mjs) passed 34 checks. Two spline anchor checks, 66 CPU navigation checks, 230 WASM assertions and four [coalescing controls](../tests/wheel-coalescing-browser.mjs) cover wheel ownership, limits, stale work and repeated zoom. The paired build verified 183 author routes, both Player exports and command and source identity. Physical input and detached desktop gestures remain open.

**What changed in navigation.** The web host requests an animation frame while the GPU samples depth, then uses the first eligible frame after the pick. A pending frame stays coalesced. Session, camera ownership, view generation, busy pick and cancellation guards remain in place. Per-input zoom limits still apply before merging wheel packets.

Headless hardware WebGPU on RTX 2080 Ti, Chromium 156.0.8078.4, DPR 1. U3ad controls came from the original ABBA run. Two fresh U3ae sessions repeated the same generated scene and inputs, with two passes per session. Each row reports four median times in ms, from a trusted wheel event to the first observed geometry submission with an updated zoom anchor. For overlapping events this is an estimate. The [evidence](evidence/U3ae.json) includes p95, number of frames, GPU time and display intervals.

| Scene and input | U3ad | U3ae |
| --- | --- | --- |
| Wire, 191 slots, 32 ticks | 18.6, 18.4, 18.4, 18.3 | 5.5, 5.3, 5.4, 5.4 |
| Solid + Isoparms, 258,864 triangles, 32 ticks | 18.6, 18.6, 18.9, 18.8 | 7, 7.1, 7.1, 6.6 |
| Wire, 60 Hz input | 19.1, 18.9, 19.5, 19 | 6, 4.4, 4.6, 3.8 |
| Wire, two opposite bursts | 19.5, 19.2, 19.7, 19.2 | 15, 13.2, 9.2, 5.8 |

For the first Wire row the event interval was about 33 ms. In U3ad and U3ae the numbers of events matched to a pose submission were 128/128 and 128/128. The median intervals between changed frames were 33.3–33.4 and 33–33.4 ms. Compositor gaps over 25 ms reached 16/232 and 124/124. This counter also includes frames without a camera change. Both releases produced 239 zoom updates for 240 input events at 60 Hz. The compositor counts at that cadence were 2/240 and 5/236. The corresponding drag counts were 3/317 and 3/320 across 336 events per build. Sparse swap feedback cannot establish physical display latency. The dense Solid + Isoparms wheel runs used 1.8–2.2 and 1.8–2 ms of CPU time and 0.363–0.367 and 0.365–0.367 ms of GPU time per frame, as ranges of per-pass medians.

All matched paths left authoring and topology unchanged. End camera coordinates agreed within 0.000001 mm. Reversing extreme zoom can select a new depth in both builds. In the [C0 measurements](https://github.com/mozg4D/frame/commit/1e7a34b6955d3ae2de8b2866b58b44dca550cc02) on RTX 3060 the earlier fixed-cursor candidate reduced median assembly submission time from 17.6 to 4.9 ms. Receipt of changed pixels including capture went from 37.26 to 33.57 ms. That test preceded the ordered wheel correction.

**Local costs.** The native camera grew by 40 bytes. In two warmed MSVC runs a point projection went from 32.9–34.4 to 15.3–15.5 ns. Plane intersections and individual wheel calculations cost more. Node compared all 8,192 camera poses exactly. The perspective adapter took about 2.07 µs on both versions. Orthographic calculation rose from 45–109 to 126–172 ns. The export list moved to a CMake-generated file per target after the linker command exceeded the Windows shell limit.

**Inventory and size.** The [review](../tools/inventory/architecture.py) now tracks 30 shared decisions, 21 partial commands, 6 independent implementations, 6 platform adapters and 48 checked removals. Both releases retain host depth sampling and camera publication.

| Bytes | U3ae | Change from U3ad |
| --- | ---: | ---: |
| Inline JS | 3,974,989 | +1,600 |
| Shared C++ | 5,383,657 | −449 |
| Desktop C++ | 3,977,345 | 0 |
| WASM adapter C++ | 519,095 | +1,433 |
| C++ headers | 1,451,120 | +711 |
| `index.html` | 4,213,350 | +1,600 |
| `wasm/frame-core.wasm` | 5,562,222 | +1,533 |
| `Frame.exe` | 24,608,559 | +2,625 |
| `Frame.html` | 8,993,553 | +1,460 |

## U3ad projected spline editing

[Paired delivery](https://github.com/mozg4D/frame/tree/0fd777f8c8ba66791ee8e31ecb26d6086f2f73df) · [Evidence](evidence/U3ad.json) · Source `a961eed1` · Version `2026 28 dec 00:14` · Core `953ca22050c559f7c071233db624a7ce4dd3d64939f6d4a0c7de2d0863cffe30`

**Screen-space cuts.** The desktop command treated screen coordinates as local millimetres. On the [original case](../tests/spline-line-cut-interchange.mjs) a line over a 12 mm segment missed, while a line near the screen corner cut it. The new desktop command and its two-click tool use the active pane, camera and Float64 owner transform. The [portable kernel](src/geometry/spline_line_cut.cpp) projects the cubic, finds ordered hits and splits the cage for both hosts. Two cuts on a hard span keep zero handles. A connected bent path splits an explicit cell in two and retains the oriented rim. A miss or malformed request leaves the document and pending Redo intact.

**Creation plane.** Desktop creation could use a cached Perspective camera after a view switch. In Right, local [7, 2, 3] became world [7, −3, 2] and a projected edge could collapse. Creation, projection, picking and cutting now read the same active pane. Tested editable splines and Square in all four views on each host.

**Split and persistence.** [One C++ implementation](src/geometry/spline_authoring.cpp) handles the clamp, de Casteljau points and handle rules. The browser transfers one fixed span for a direct Split and keeps sequence insertion, cell references and ID allocation local. Desktop Split and both Line Cut paths share insertion in C++. When a browser opens a desktop HASH it now preserves an omitted per-edge angle. Merging different cage defaults records a local override only where needed.

**Scope.** WebGPU supplies depth samples to the cut plan. Windows uses the current evaluated opaque geometry. Clipping, transparent materials and edge coverage need further comparisons. The hosts publish the edited cage, selection and history. The physical Windows input path and detached tools still need testing.

**Cost.** The [Split probe](../tests/spline-split.mjs) exercises both WASM adapters and compares 8,192 editor splits with the previous JavaScript algorithm. Times include the host edits and show the median of nine runs per case in milliseconds.

| Edges | Selected | Prior JS | Shared Split |
| ---: | ---: | ---: | ---: |
| 2 | 1 | 0.0017 | 0.0013 |
| 64 | 1 | 0.0028 | 0.0024 |
| 4096 | 1 | 0.0749 | 0.0794 |
| 128 | 128 | 0.3177 | 0.2715 |
| 512 | 512 | 3.07 | 2.88 |

On 8,192 edges the complete Line Cut adapter took 42.58 → 19.82 ms on a miss, 55.31 → 29.93 ms for one through hit and 54.50 → 50.41 ms with a visible mask. Through cuts now cross WASM once. Depth filtering still needs the plan and apply calls. The masked path was slower for 16 edges (0.1249 → 0.1303 ms) and 2,048 edges (12.80 → 14.23 ms). The Node probe compares identical results and unchanged input against U3ac. It excludes worker transport, GPU depth reads and presentation.

**Checks.** Release pair, offline editor and both isolated Players, 183 author routes including ordered 4 MiB inverse transfers, 113 native modeling checks, 114 Split contract checks, 36 exact wire checks, 243 WebGPU surface checks and 22 polygon gesture checks. PWA and EXE each produced [3, 2] vertices for the screen and local probes. Both saved versions returned through HASH. Four host combinations passed 1,552 cage checks including controls, with 32 separately reported signed-zero observations. Six isolated Windows two-click cases exercised the event handler on synthetic input. HOME used DPR 1, RTX 2080 Ti and Atomic where applicable.

**Inventory and size.** The [review](../tools/inventory/architecture.py) now tracks 28 shared decisions, 20 partial commands, 7 independent implementations, 6 platform adapters and 42 checked removals. One shared decision covers span subdivision and one covers projected topology edits. Two partial routes retain host state and depth adapters. The old local-XY cutter and five other duplicate paths are gone. The new module adds one export for Split. Raw WASM fell by 432 B and Brotli 11 grew by 1,579 B. The MSVC map exposes the desktop caller and its caller, with no separate splitSpan entry. The WASM map exposes splitSpan. The inventory also requires the actual calls in the source.

| Bytes | U3ad | Change from U3ac |
| --- | ---: | ---: |
| Inline JS | 3,973,389 | +1,192 |
| Shared C++ | 5,384,106 | −6,900 |
| Desktop C++ | 3,977,345 | +7,373 |
| WASM adapter C++ | 517,662 | +933 |
| C++ headers | 1,450,409 | +1,282 |
| `index.html` | 4,211,750 | +1,192 |
| `wasm/frame-core.wasm` | 5,560,689 | −432 |
| `Frame.exe` | 24,605,934 | +6,283 |
| `Frame.html` | 8,992,093 | +2,859 |

## U3ac Wire navigation

[Paired delivery](https://github.com/mozg4D/frame/tree/72a9b17a8f8890e52a19570020d61f816cd748fd) · [Evidence](evidence/U3ac.json) · Source `25cbb18b` · `2026 27 dec 23:49` · Core `37bbce3e2eb3bc005b56e372b7d1e937900f9bfa09152ba83d7ce28a0036ba14`

**WebGPU.** Serial dispatches dominated camera motion in Wire on assemblies. For meshes with at most 4,096 edges in a scene with multiple mesh records, a 4 × 4 attachment distributes short jobs across fragments and permits batching in one pass. It costs 64 bytes. Long rows, single meshes and ordered instance batches keep compute. Both paths call the same WGSL clip and one-pixel diamond test and update the same mask. [Regression tests](../tests/navigation-input-browser.mjs) compare full color against forced compute on buffer and paged storage and check connected edges, creases and border orientation.

**Topology.** A reciprocal corner index and reserved values encode paired, border, duplicate and nonmanifold cases in one 32-bit word per corner. Normal construction borrows scratch for the second incident corner and crease flags. The old ordering of interior pairs could change after a rebuild. Reversing that direction alone changed the leftmost pixel at two tested headings. Emit internal pairs in ascending vertex order and keep authored border direction on both stores.

**Navigation.** Chromium 156.0.8078.4, RTX 2080 Ti, DPR 1, headless. Each build opened the same generated assembly twice in ABBA order. Each run used two sets of 28 moves per drag and 32 wheel inputs per set. Input digests, end cameras, near and distant geometry and the return from the shifted origin agreed. No extra geometry frames after release or changes to the authored scene. Values below are ranges of per-gesture medians in milliseconds.

| Input on the 191-slot assembly | U3ab GPU | U3ac GPU | U3ab CPU | U3ac CPU |
| --- | ---: | ---: | ---: | ---: |
| Orbit | 10.294–11.359 | 0.797–0.901 | 1.7–2.0 | 1.6–2.3 |
| Pan | 8.142–8.672 | 0.648–0.663 | 1.6–2.0 | 1.6–2.0 |
| Right drag | 10.937–12.540 | 0.758–0.810 | 1.6–1.9 | 1.6–1.9 |
| Wheel | 2.287–2.345 | 0.131–0.140 | 1.7–1.9 | 1.6–2.1 |

On 336 moves per build, Chromium reported 61 of 261 display intervals over 25 ms in U3ab and 2 of 320 in U3ac. For the wheel both had 16 of 232. Wheel input to submit still took 18.3–18.8 ms at the median. Physical input, detached windows and the desktop renderer need separate measurements.

**Camera replay.** In each of four runs, repeat 14 camera positions three times and measure one frame per change. Hash full color separately on the first cycle. Both U3ac passes matched all 98 controls. For two assemblies the controls use unchanged U3ab output. For five synthetic grids the controls direct shared U3ab edges low to high outside timing. The evidence also records differences with unmodified U3ab frames. The 191-slot case replaced 189 compute dispatches with 189 draws. It went from 10.319 to 0.645 ms GPU and 1.3 to 1.5 ms CPU. The 1,418-slot case went from 73.176 to 4.786 ms GPU and 2.9 to 3.0 ms CPU.

**Slower case.** For a 512 × 512 panel with seven additional instances, both versions used eight compute dispatches and three draws. Camera replay rose from 0.909 to 1.726 ms GPU p50 and from 1.834 to 2.009 ms p95. CPU p50 stayed at 0.8 ms. A reverse-order run with 14 orbit frames per launch measured 1.294 and 1.331 ms GPU p50. At the last pose, 24 warm-ups and 84 repeated draws per launch gave 1.753–1.755 ms p50 in U3ab and 1.749–2.035 ms in U3ac. Changing only U3ab interior edge directions left both medians within 0.006 ms of the original. The first run shows a slowdown. Its magnitude varied across launches and the cause remains open.

**100 million triangles.** The same 64 grids and 150,120,000 edges produced identical fitted and rotated color across eight launches. Tracked buffers fell from 9,781,478,852 to 7,381,478,852 bytes. The two retired buffers each used 1,200,000,000 bytes. Peak dedicated memory sampled for the Chromium processes fell from 9.73 to 7.62 GB. Opening took 3.66–4.38 s in U3ab and 2.08–2.32 s in U3ac.

| Pose and order | U3ab CPU p50 | U3ac CPU p50 | U3ab GPU p50 / p95 | U3ac GPU p50 / p95 |
| --- | ---: | ---: | ---: | ---: |
| Fitted ABBA | 0.7 | 0.6 | 23.14 / 46.30 | 12.03 / 12.68 |
| Rotated ABBA | 0.7 | 0.8 | 22.26 / 132.83 | 11.11 / 11.82 |
| Fitted BAAB | 0.8 | 0.6 | 24.27 / 35.21 | 11.79 / 12.84 |
| Rotated BAAB | 0.7 | 0.8 | 21.48 / 31.66 | 11.21 / 12.20 |

Times are milliseconds for 90 measured frames per entry. The old configuration was close to device capacity and timing varied across launches. The same change can have a different effect with more free VRAM. The [sync checks](../tests/web-sync-contract.mjs), matching EXE and WASM build, both offline Player exports, archive round trips, Wire on both stores, component selection, polygon edits, replicas, Fast Patch and camera lines passed. The desktop Line Cut warning from U3ab still applies.

**Inventory and size.** The [review](../tools/inventory/architecture.py) now tracks 26 shared decisions, 18 partial commands, 7 independent implementations, 6 platform adapters and 36 checked removals. The WebGPU host owns the rendering changes. There is no new shared command in this release.

| Bytes | U3ac | Change from U3ab |
| --- | ---: | ---: |
| Inline JS | 3,972,197 | +2,230 |
| Shared C++ | 5,391,006 | 0 |
| Desktop C++ | 3,969,972 | 0 |
| WASM adapter C++ | 516,729 | 0 |
| C++ headers | 1,449,127 | 0 |
| `index.html` | 4,210,558 | +2,230 |
| `wasm/frame-core.wasm` | 5,561,121 | 0 |
| `Frame.exe` | 24,599,651 | +839 |
| `Frame.html` | 8,989,234 | +1,104 |

## U3ab spline authoring

[Paired delivery](https://github.com/mozg4D/frame/tree/c63270a1a168eabffead238dd7c0dd0316d5c15b) · [Evidence](evidence/U3ab.json) · Source `ec72414e` · `2026 27 dec 22:43` · Core `37bbce3e2eb3bc005b56e372b7d1e937900f9bfa09152ba83d7ce28a0036ba14`

**Data safety.** Use this build for authored free handles and oriented boundaries. The prior desktop import mixed millimetres and metres, which could greatly extend a handle on Equal. Replacement could discard sequence metadata and loops. The new [spline codec](src/geometry/spline_patch.cpp) converts all points and handle vectors together and inverts the import factor on inspection and save. Native HASH writes borrow the cage unless IDs need repair. An encoding error stops the save. A file already saved without its original fields needs a known good copy.

[Portable C++](src/geometry/spline_authoring.cpp) computes Soft, Hard and Equal over selected tangent stars. Coupled movement rotates and scales attached and free handles from the latched edit. The Web adapter batches selected ends. Windows restores the original free ends before each absolute gizmo update. Hosts still own selection, history, validation of command inputs and display updates. Directed loops and holes now survive inspection, replacement and return to the other editor. Both WASM adapters pass oriented loops for Delete and Set Sequence. The shared check rejects disconnected edges on native import, export and replacement, and on both WASM edits. The standalone Web decoder also checks its own byte stream.

**Verification.** [Four host routes](../tests/spline-cage-cycle.mjs) passed 383 comparisons each plus 20 fixture checks. Six successive saves retained the tested coordinates, sequence and free handles. Undo and Redo survived the rejected commands. A reversed edge in a damaged file was rejected with the loaded cage intact. The prior package produced 261 failures in the earlier 1,327 checks. The expanded 1,552 checks recorded 32 signed zero differences and no errors. Arbitrary millimetres can still round on the first conversion to metres.

**Cost in milliseconds.** Node timings include the browser adapter. The [Equal test](../tests/spline-tangents.mjs) takes the median of nine edits on fresh inputs. The [drag test](../tests/spline-tangent-carry.mjs) compares 8,192 rotation samples and measures eleven updates after warm-up. The two-edge case averages 1,000 calls per sample. The last two rows measure a real HASH export from the previous and new packages. Each editor loaded the same chain of 8,192 straight segments on a 125 mm grid. Two sessions per build, two warm-ups and twelve timed calls per session. The timed calls omitted inline bytes. Separate inline exports before and after verified all vertices, the sequence and the same 907,177 spline bytes.

| Operation | Previous p50 | U3ab p50 |
| --- | ---: | ---: |
| Equal, 1 of 1,024 vertices | 0.195 | 0.224 |
| Equal, 1,024 vertices | 181.895 | 0.583 |
| Drag, one driver among 4,096 edges | 3.110 | 0.004 |
| Drag, 256 drivers among 512 edges | 17.793 | 0.469 |
| Windows export, 8,192 segments | 14.658 | 12.593 |
| Browser export, 8,192 segments | 29.427 | 28.638 |

The first four controls use the JS from U3z. The single-vertex Equal case grew by 0.029 ms at 1,024 vertices. Native export p95 fell from 17.762 to 15.726 ms. Browser export p95 moved from 34.373 to 33.246 ms. These measurements exclude disk access and pointer-to-display latency.

**Coverage and open issues.** The previous CI fixtures missed a corner on reversed patch edges and bypassed replica pose allocation. Test both endpoints with the existing tolerance and a reversed 3-4-5 triangle. Check eager pose storage, first-use face ranges, reuse and cleanup on failure. The desktop Line Cut command can still edit the wrong edge given screen coordinates. Avoid scripted cuts on the desktop pending the projection fix. Wire navigation on assemblies remains GPU-bound.

**Inventory and size.** The [review](../tools/inventory/architecture.py) now tracks 26 shared decisions, 18 partial commands, 7 independent implementations, 6 platform adapters and 36 checked removals. The three new checks cover tangent edits, drag transport and oriented boundary validation. Seven former handlers and helpers are absent. The counts refer to reviewed decisions. They do not quantify completion of a host or command.

| Bytes | U3ab | Change from U3aa |
| --- | ---: | ---: |
| Inline JS | 3,969,967 | +1,240 |
| Shared C++ | 5,391,006 | +255 |
| Desktop C++ | 3,969,972 | +6,570 |
| WASM adapter C++ | 516,729 | +3,271 |
| C++ headers | 1,449,127 | +2,142 |
| `index.html` | 4,208,328 | +1,240 |
| `wasm/frame-core.wasm` | 5,561,121 | +10,921 |
| `Frame.exe` | 24,598,812 | +11,520 |
| `Frame.html` | 8,988,130 | +5,251 |

## U3aa viewport

[Paired delivery](https://github.com/mozg4D/frame/tree/13e41e5dd266d92f15b98fb027e7865f3e8b3065) · [Evidence](evidence/U3aa.json) · Source `fa2928db` · `2026 27 dec 21:33` · Core `74a78874ae69e5f80ea115983d53f7ddcb1ab162a0d6a83f0659441abd99ea44`

[Patch detail](src/geometry/patch_lod.hpp) now uses the same C++ for cell measurement, the organic quad budget and projected tier selection. The camera with the finest requirement wins across visible panes and copies. The Web host reuses spline scratch for up to 256 occurrences per call. Windows keeps the requested and published levels outside author snapshots. Entering component editing pins the active surface without promoting unrelated ones. The hosts own visibility, projection inputs, edit locks and GPU resource publication.

A stationary pointer no longer extends the input deadline. Reusing a cached tier preserves ordered occurrence bindings. Translation-only origin changes update a three-float subrange and reuse the matched authored eye. A delayed pick used to truncate 1,300 pixels of coalesced wheel input to 1,260. Limit each tick after unit conversion and keep the sum. [Wheel tests](../tests/wheel-coalescing-browser.mjs) replay both directions. Windows wheel detents and browser units have different adapters. Zoom gain and anchor placement still have separate implementations.

**Geometry safety.** For six curved cells at subdivision 8 plus one scaled instance, a distant native STL had 24 triangles instead of 1,536. File and command exports now resolve full detail before borrowing mesh spans. Repeated and distant exports matched all 76,884 bytes. Filtering to the source or using Make Editable on it preserved 768 triangles. DX12 also checked the middle tier, mask promotion, mesh inspection, diagnostics and a single Undo step.

**Verification.** The [nested exchange](../tests/nested-occurrence-interchange.mjs) compared 48 initial and 54 edited matrices across four host routes including Undo, Redo and reopen. Native checks covered 99 CPU and 128 DX12 assertions. The WASM contract passed 229 checks, camera CPU code 62 and targeted hardware browser suites 206. The largest eye error in the wheel fixture was 0.000051 mm after rounding up. Both hosts passed the paired contract and 183 author exchanges. The standalone editor and exported Player worked offline. An independent RTX 3060 run on the same delivery reproduced the four wheel returns, idle hold, 1/3/8 detail switching and four exchange routes. Its DX12 full and distant STL digests both matched the reference. Physical input, WebView2, DPR 2 and broad manual acceptance are still open.

**Time per settled frame in milliseconds.** Each cell gives the median and p95 on an RTX 2080 Ti at DPR 1. The dense assembly used 258,864 triangles and 40 samples per build. The grid used 100 million triangles and 64 samples per build. Raw pixels and triangle identifiers matched. A frame timestamp omits the wait for input, compilation and presentation.

| Camera | U3z CPU | U3aa CPU | U3z GPU | U3aa GPU |
| --- | ---: | ---: | ---: | ---: |
| Distant | 18.0 / 25.1 | 13.4 / 20.7 | 0.088 / 0.092 | 0.088 / 0.090 |
| Origin translation | 39.1 / 47.3 | 10.4 / 14.2 | 0.016 / 0.016 | 0.016 / 0.017 |
| Restore detail | 41.4 / 48.1 | 12.0 / 18.3 | 5.067 / 6.650 | 5.077 / 7.120 |
| Fitted grid | 0.7 / 1.1 | 0.8 / 1.2 | 62.503 / 80.073 | 15.358 / 82.581 |
| Rotated grid | 0.8 / 1.2 | 0.7 / 1.1 | 24.575 / 54.809 | 14.029 / 24.432 |

GPU p95 increased on restoration and the fitted grid. The fitted maximum rose from 91.0 to 108.3 ms. The wide spread warrants separate interactive profiling. Sampled peak browser private and dedicated GPU memory for the dense assembly fell from 1,616 / 667 MB to 1,417 / 517 MB. Grid samples moved from 11,171 / 9,815 MB to 11,199 / 9,758 MB. Sampling can miss transient allocations.

The projection step alone, including Web packing and the WASM call, took 11.832 ms at the median for 131,072 copies against 23.313 ms in JS. Four views over 1,000 sources took 0.084 ms against 0.236 ms. One source in one view rose from 0.3 to 0.5 microseconds.

**Open data risk.** U3z desktop spline imports and replacements can change free handles, precision and authored metadata. Combining mixed units with Equal can magnify a handle by several orders of magnitude. Avoid this edit and inspect/replace round trips in this build. A separate test also found that both hosts can lose authored cell boundaries through inspection, replacement and export. The viewport changes leave those paths open.

**Inventory and size.** The [review](../tools/inventory/architecture.py) now tracks 23 shared decisions, 16 partial commands, 6 independent implementations, 6 platform adapters and 29 checked removals. Five removed paths include the JS projection and tier chain, the independent desktop thresholds and chain, and the duplicate organic cap. The maps match the delivered module and executable code. Camera installation and resource publication remain host decisions.

| Bytes | U3aa | Change from U3z |
| --- | ---: | ---: |
| Inline JS | 3,968,727 | +4,242 |
| Shared C++ | 5,390,751 | −541 |
| Desktop C++ | 3,963,402 | −184 |
| WASM adapter C++ | 513,458 | +1,388 |
| C++ headers | 1,446,985 | +3,273 |
| `index.html` | 4,207,088 | +4,242 |
| `wasm/frame-core.wasm` | 5,550,200 | −141 |
| `Frame.exe` | 24,587,292 | +10,867 |
| `Frame.html` | 8,982,879 | +3,160 |

## U3z Scene Doc

[Paired delivery](https://github.com/mozg4D/frame/tree/e72984a354bc40f839501a460c16dd19cd471b4d) · [Evidence](evidence/U3z.json) · Source `905e0332` · `2026 27 dec 20:35` · Core `af093f8e9067b68c85e70948cc52cd1021866cdda2dd5528ce4176bf958e6001`

**Shared operations.** [Scene Doc](src/scene/documentation.cpp) searches literal, non-overlapping UTF-16 ranges, checks the original text and both edit boundaries, recognizes exact Object lines and accounts for the Merge divider. Both hosts cap search results at 1,000 and flag truncation only when another match exists. Desktop reuses the HASH tag 12 conversion for lone UTF-16 units. One call to `frame_wasm_doc_v1` supplies offsets without transferring object records. The browser counts each live ID once per inspection. Merge reuses the object table in each importer.

**Data safety.** A new empty document invalidates earlier version tokens. Both hosts reject stale writes, invalid types and text beyond 1,048,576 UTF-16 units before replacing a scene. Only incoming reference tokens are remapped. Surrounding prose, whitespace and CRLF survive. A newer independent edit detaches document text from the Merge action for all subsequent Undo and Redo. Desktop history shares one pair of strings and charges no text for unrelated imports. Epochs, text storage, live lookups, local Undo and the actual history journals still belong to the hosts.

**Verification.** With U3y runtime code the earlier probe reproduced five Web and nine desktop failures. The expanded [interchange test](../tests/documentation-interchange.mjs) passed 17 cases per shipping host and four return paths with independent decoding of edited saves. The real [popup](../tests/documentation-popup-replay.mjs) passed five history and draft cases. Native CPU suites passed 616 assertions, the WASM matrix 228, editor CPU tests 174, document API tests 10, HASH tests 22 and popup packaging 55. The U3y CI failure came from matching the spelling of a Merge initializer. Its replacement executes the real merge and checks the Undo action for retained appearance or rollback state. The paired build passed 183 author interchange cases, command contracts, standalone HTML and offline Player checks using WebGPU at DPR 1 and DX12. Physical Windows input, WebView2 and DPR 2 remain untested.

**Request latency in milliseconds.** The [cost fixture](../tests/documentation-interchange.mjs) uses 1,024 groups and 1,024 valid Object lines. It searches a run of 262,144 characters for a 1,024-character sequence differing in the last character. Each cell gives the median and p95 for 24 calls across two isolated sessions, including automation transport. The run order was U3y, U3z, U3z, U3y. The old EXE returned an array. The new EXE matches the Web reply with a version, match ranges and a truncation flag.

| Operation | U3y Web | U3z Web | U3y EXE | U3z EXE |
| --- | ---: | ---: | ---: | ---: |
| Inspect references | 192.573 / 217.688 | 33.127 / 35.639 | 3.509 / 4.006 | 3.870 / 3.978 |
| Literal search | 4.560 / 5.884 | 3.562 / 5.027 | 9.857 / 10.980 | 1.421 / 1.495 |

Desktop inspection took an extra 0.361 ms at the median. Check duplicate length and UTF-16 conversion passes before considering caching. These results describe this document workload.

**Inventory and size.** The 22 reviewed shared decisions include four new ones. The inventory still records 15 partial commands, five independent algorithms and four required adapters. Nine removed paths bring the checked removal count to 24. Both link maps retain the reference parser. The desktop also retains the search function. For the inlined edit and Merge guards, the report records the original calls, contributing object, linked consumers, supporting symbols and the WASM export. The mapped desktop code and WASM bytes match the shipped pair.

| Bytes | U3z | Change from U3y |
| --- | ---: | ---: |
| Inline JS | 3,964,485 | +1,592 |
| Shared C++ | 5,391,292 | +4,484 |
| Desktop C++ | 3,963,586 | −4,649 |
| WASM adapter C++ | 512,070 | +2,072 |
| C++ headers | 1,443,712 | −1,099 |
| `index.html` | 4,202,846 | +1,592 |
| `wasm/frame-core.wasm` | 5,550,341 | +4,912 |
| `Frame.exe` | 24,576,425 | −701 |
| `Frame.html` | 8,979,719 | +3,440 |

## U3y Instance localization

[Paired delivery](https://github.com/mozg4D/frame/tree/4827709a93c92868d3072529601971fc7efc674d) · [Evidence](evidence/U3y.json) · Source `ddedb34d` · `2026 27 dec 20:03` · Core `b0455d9103a2061fdc1756a7225fbac05359f7910ffe0b13a13ef745f3adc415`

**Portable C++23.** Both editors now use [InstanceParams](src/scene/scene_instances.cpp) to select the source fields and cancel the source pivot in the local frame. A new Object or File clears the old source. Setting both fails before the name, placement or history changes. [Author references](src/editor/author_contract.cpp) retain their scope when an external scene becomes a local root. Ordinary Duplicate keeps links to the current scene. Making an Object Instance editable copies the reachable root records and remaps their IDs. `scene.convert` and `scene.connect` use the shared admission policy. The native API projects the live placement and children after conversion.

**Failures reproduced.** A failed Connect could leave provisional IDs and a new primary selection. A successful conversion on desktop could omit a shared root record and return the first child. Desktop now keeps the original owner and records a typed inverse for the conversion. The original placement, its local children and their frames survive. Both hosts retain pending Redo on refusal and replay a successful Connect in one step. File grants, watchers, hierarchy installation, geometry ownership and history journals remain platform work.

**Checks.** The pair passed 183 author cases, including record ID order and nested key order at 4,194,303 and 4,194,304 bytes, plus command, standalone and offline Player checks. WebGPU at DPR 1 and DX12 each passed 67 shared checks and 76 grouped localization checks. Each extra round trip passed 143 checks, including an edit after Redo. The localized and returned HASH were decoded independently on both routes. An extra 13 checks per host verify the reflected and sheared pivot under a parent at 2^50 mm, including a 0.125 mm fraction across replay and reopen. Both linkers inlined the wrapper. The maps retain the checked inverse, the desktop consumer and the dedicated WASM adapter. Browser file interaction passed 70 checks. Native CPU suites passed 814 assertions and isolated desktop suites passed 276. Physical input, WebView2, DPR 2 and broad acceptance remain open.

**Retained memory.** The desktop history entry for Duplicate with 512 records and 32 references each fell from 1,978,768 to 393,616 bytes (−80.1%). With zero references the same test fell from 218,000 to 204,688 bytes. Both values stayed constant on Undo and Redo. These are history charges. Process memory and GPU snapshots are separate in the evidence.

**Latency in ms.** Two sessions per release on the same RTX 2080 Ti, Chromium 156, DPR 1. Test order was U3x, U3y, U3y, U3x. The table shows median / p95 and includes command transport. Transfers use a 128-record cycle.

| Operation | Calls per version | U3x PWA | U3y PWA | U3x EXE | U3y EXE |
|---|---:|---:|---:|---:|---:|
| Write 128 records | 20 | 30.817 / 36.572 | 30.054 / 32.987 | 3.791 / 4.33 | 3.682 / 4.291 |
| Read 128 records | 20 | 11.321 / 15.411 | 11.049 / 12.076 | 0.809 / 0.967 | 0.733 / 0.877 |
| Copy | 24 | 9.63 / 11.629 | 9.327 / 10.498 | 0.426 / 0.67 | 0.365 / 0.568 |
| Paste | 24 | 33.37 / 38.516 | 30.435 / 36.118 | 2.964 / 3.339 | 2.568 / 3.029 |
| Undo | 24 | 41.486 / 49.714 | 38.273 / 43.288 | 0.497 / 0.621 | 0.464 / 0.572 |
| Redo | 24 | 43.133 / 51.3 | 43.748 / 47.473 | 0.415 / 0.633 | 0.333 / 0.49 |
| Subset export | 24 | 21.955 / 26.952 | 19.481 / 22.743 | 1.863 / 2.223 | 1.746 / 2.179 |

**Timing variation.** The 512-record in-page edit had a higher p95 on the short run (42.0 to 52.9 ms, 40 calls per build). A separate run of the same fixture reversed the build order and increased the warmup to five. Over 200 edits per build, median / p95 went from 39.1 / 43.2 to 38.3 / 41.9 ms. The short-run increase did not recur. PWA Paste had a single 53.1 ms call versus the prior 45.4 ms maximum. Desktop Paste is still slower than the historical U3w measurement. Process peak working set on desktop moved from 347,258,880 to 348,393,472 bytes.

**Reviewed code.** 18 algorithms have one implementation. The [inventory](../tools/inventory/architecture.py) tracks 12 partial commands, 5 independent algorithms, 4 platform adapters and 15 retired handlers. The eight new removals include a second author decoder, JSON reference parsing, the desktop copy planner and the placement destruction path. Byte changes from U3x include script bodies +2,584, common C++ -4,071, desktop C++ -4,985, headers +1,303, WASM adapters +631.

| Artifact | Bytes | Change | Brotli 11 change |
|---|---:|---:|---:|
| index.html | 4,201,254 | +2,584 | +518 |
| frame-core.wasm | 5,545,429 | -6,244 | -1,402 |
| Frame.exe | 24,577,126 | -10,162 | — |
| Frame.html | 8,976,279 | -1,708 | — |

## U3x Reversible author transfers

[Paired delivery](https://github.com/mozg4D/frame/tree/7937545f9008f2179aba9e038f865a4b0c3e88a7) · [Evidence](evidence/U3x.json) · Source `8f0505ed` · `2026 27 dec 18:36` · Core `3101d01d50540346865569a1ae641bda05ff3e7b167b9b68720339e31a3a5079`

**Shared decisions.** [Copy placement](src/editor/ungroup.cpp) determines the selected roots, branch order, parent and insertion point before either host changes selection. [Author traversal and merge](src/editor/author_contract.cpp) follow outgoing references, including cycles and referenced tombstones. Paste and Merge append rows in the saved order and admit the inverse before publication. Each history entry owns its capacity constraint. Evicting that entry releases the constraint. Cancellation discards provisional identities. The native clipboard now uses the same traversal as partial HASH export. The separate Browser branch clone, native drop order callbacks, reference parser and API envelope decoder have also been removed.

**Failures reproduced.** A Ctrl-drag of an unselected Browser row could replace the prior focus even after refusal or Undo. Both input adapters now defer this selection through the drag threshold. Native disk and packed Player loads stop on failed HASH admission. Mutable Open rejects repeated owners, malformed data, oversized ledgers and legacy maps whose canonical form cannot reopen.

**Checks.** The delivered PWA and EXE passed 179 author routes including return saves, plus a 500-entry history check per host. The isolated hardware runs used WebGPU at DPR 1 and DX12. They covered actual browser pointer events and injected desktop editor events, including Ctrl at press or release. Physical mouse input remains unverified. Each host passed 67 shared checks. Four focused native suites passed 894 assertions and the desktop gesture suite passed 42. Scene Control passed 882 browser checks. The paired release also passed standalone HTML, offline Player and EXE export checks. The [inventory](../tools/inventory/architecture.py) checks both consuming paths and the final binaries for the three new common decisions. Separate identity ledgers, resource installation, hierarchy creation, JS binary encoding and history dispatch remain open.

**Measured latency in ms.** Same machine, Chromium 156, RTX 2080 Ti, DPR 1. Two sessions per version in U3w, U3x, U3x, U3w order. Each cell shows median / p95. The 512-record edit ran inside the page. Other timings include command transport. Copy through export use a 128-record cycle.

| Operation | Calls per version | U3w PWA | U3x PWA | U3w EXE | U3x EXE |
|---|---:|---:|---:|---:|---:|
| Edit 512 object records | 40 | 109.1 / 119.0 | 38.3 / 40.9 | — | — |
| Write 128 records | 20 | 46.745 / 53.573 | 29.975 / 32.122 | 3.629 / 3.848 | 3.343 / 3.421 |
| Copy | 24 | 14.377 / 17.953 | 9.024 / 9.842 | 0.294 / 0.330 | 0.346 / 0.409 |
| Paste | 24 | 58.366 / 76.525 | 29.935 / 36.901 | 1.464 / 1.608 | 2.639 / 3.019 |
| Undo | 24 | 73.189 / 87.755 | 38.305 / 40.658 | 0.336 / 0.473 | 0.296 / 0.473 |
| Redo | 24 | 81.173 / 94.287 | 43.409 / 46.709 | 0.326 / 0.449 | 0.218 / 0.345 |
| Export subset | 24 | 41.325 / 53.433 | 19.116 / 22.310 | 1.351 / 1.514 | 1.439 / 1.758 |

**Remaining costs.** Desktop Paste gained 1.175 ms at the median. Check reference conversion and admission costs before changing the validation path. A separate DX12 Duplicate with 512 records and 32 self-references per record retained 1,978,768 bytes in history compared with 218,000 bytes for the same records without references. These figures measure the history owner's byte accounting. The next block covers file localization and stored references.

**Bytes versus U3w.** Script bodies grew by 9,702 bytes to 3,960,309. Common C++ translation units shrank by 8,772 and desktop C++ by 12,860. Headers grew by 9,065 and the WASM adapter by 1,690. Of the reviewed decisions, 15 now have a common implementation. Eight commands still split work across hosts. The report also lists four separate algorithms, three required adapters and seven retired handlers. These counts cover reviewed paths only.

| Artifact | Bytes | Change | Brotli 11 change |
|---|---:|---:|---:|
| index.html | 4,198,670 | +9,702 | +2,439 |
| frame-core.wasm | 5,551,673 | +10,949 | +2,951 |
| Frame.exe | 24,587,288 | +9,982 | — |
| Frame.html | 8,977,987 | +9,503 | — |

## U3w Author record interchange

[Paired delivery](https://github.com/mozg4D/frame/tree/ec812c74524a48519b208be7463d8bcb1e5ea0e1) · [Evidence](evidence/U3w.json) · Source `d6c8ff69` · `2026 27 dec 16:49` · Core `1a3e3815eb780d2fad0673783804349cdc985c458c6195f64a8bdedb7fe60932`

**G11-01 and G11-06.** The portable [FrameValue codec](src/core/frame_value.cpp) now accounts for decoded literals and dictionary references separately, bounds container admission before allocation and writes homogeneous integer and double vectors with their compact tags. Native author JSON distinguishes safe integers, fractional values and signed zero. Other JSON callers retain their numeric contract. The [author planner](src/editor/author_contract.cpp) orders fixed schema fields before admission and moves the request into the accepted envelope. The WASM entry and desktop handler use this same decision. The browser snapshots JS descriptors without sorting opaque keys by locale. Native getters, validation and HASH export walk stored array ordinals. Map-only input uses a deterministic ID tie-break. The ordinal stays out of the wire format. Empty envelopes retain nonzero revisions.

**Failure and recovery.** At 4,194,304 bytes a sort by record ID moved a repeated string across dictionary index 128. The saved document gained a byte and could no longer reopen. The previous Web snapshot could do the same to opaque keys. Both editors now round-trip the admitted order. They accept an edit reaching the limit and reject an edit exceeding it by one byte before publication, preserving pending Redo. Permutation alone preserves the current order and history. The direct author operation still has two host journals. The JS binary codec, desktop file adapter and live history owners remain in the inventory.

**Checks.** The delivered pair ran 24 string and 16 vector routes, six tag checks, three reference-count cases (110, 111, 256), 16 dictionary routes and four mixed-number edits. These cover a return save and reopened edits on hardware WebGPU and DX12. The previous candidate failed the exact ID-order route on two machines. The additional HOME test with 10,000 repeated strings returned 4,190,208 bytes on both hosts at every reference count. The packaged EXE and offline HTML passed the command, export and isolated Player checks. Four focused native suites passed 542 assertions, the WASM matrix passed 227, the shared author checks passed 27 per host and the browser passed 882 Scene Control checks. Both link maps correspond to the actual delivery (identical PE code and WASM). The report covers reviewed decisions with their consumers, remaining independent writers and adapters. Registry counts do not establish shared behavior.

**Independent check.** [LAB](https://github.com/mozg4D/frame/commit/e52ba22e89532ab8426570b52aa6799b7e841989) rebuilt the exact source with the same core ID. Its 16 dictionary routes, three reference-count checks and four mixed edits passed, including every 4,194,305-byte refusal with `INVALID_ARGUMENT` and pending Redo.

**Measured API times in milliseconds.** The same headless Chromium 156, RTX 2080 Ti and DPR 1 compared three pairs in alternating runs. The workload edits the first of 128 source records, repeats the write and reads the owner. Each entry below shows median / p95 / maximum for 20 warmed edits including transport. The receipt includes cold, no-op, read and process samples. GPU frame time was outside the scope of this operation.

| Host | Original f0c7990 | U3v | U3w |
|---|---:|---:|---:|
| PWA | 49.657 / 56.438 / 63.216 | 50.377 / 55.416 / 57.971 | 45.204 / 50.879 / 53.184 |
| EXE | 3.549 / 3.792 / 3.861 | 4.032 / 4.893 / 5.201 | 3.761 / 3.864 / 3.926 |

The first 20 single-record samples had slower tails. A separate 200-sample comparison found the same in-page write median of 1.0 ms and p95 of 1.3 ms on U3v vs 1.4 ms on U3w. Web transport-inclusive p95 rose from 2.693 to 2.879 ms. EXE p95 changed from 0.164 to 0.159 ms. Keep the small edit as a regression probe. The 128-record improvement does not extend to every size.

**Physical cost against U3v.** The shell grew 106 bytes (+45 gzip9, −113 Brotli 11). WASM grew 3,336 bytes (+1,413 gzip9, +1,047 Brotli 11) with unchanged exports. Its largest direct export change was +301 bytes in `frame_wasm_author_plan_replace_v1`. EXE grew 14,361 bytes, including 12,288 code, 512 read-only data and 1,561 overlay bytes. Standalone HTML grew 1,947 bytes. The new bounds checks, packed encodings and ordered projections increased shared C++ source by 3,936 bytes. Desktop-only C++ fell 759 bytes. The receipt also compares the original baseline and separates headers from implementation.

**Next.** G21-01 still needs reversible capacity planning, including prior Undo entries, cancelled copies and reserved identities. G15-03 and G15-04 still need atomic transfer of the complete remapped author graph. No broad manual acceptance, physical desktop input, live Hub routing, DPR 2 or other plugin verification in this slice.

## U3v Unified portable C++23/WASM `AuthorData` contract, outgoing closure, root merge & `FrameFields` perf

[Measured pair](https://github.com/mozg4D/frame/tree/c0c7e8bf49777f1bb7a03894c29cfb3ecf93fd14) · [Evidence](evidence/U3v.json)

On top of `U3u` (`4be5fe92` / `b8d1b82d`) and linearly rebased onto upstream Codex commit `7992b9cc` (camera/Fast Patch LOD, all Codex hunks in `index.html` lines `41331..69583` preserved untouched), `U3v` moved the full canonical `FrameAuthorData` validator, reference remapper, envelope merger, outgoing transitive closure builder, and CAS replacement planner into portable C++23 compiled into both Desktop DX12 and WASM PWA, removing duplicate JS/C++ handlers (**net `-1,554 B` raw in `index.html` before `7992b9cc`**), fixing `rawRefsValue` loss and root-merge bugs across all copy/paste/duplicate/bake/merge paths, and closing C4 Group 1 (`G1-01..06`, `G1-10`) plus pre-commit/deep catches (`G5-03`, `G5-04`, `G6-02`, `G8-01`, `G9-01`, `ownersFor` 5× perf cliff) with **0 compiler warnings** across all 4 builds:

- **Portable C++23 `FrameValue` & `AuthorData` contract (`native/src/core/frame_value.{hpp,cpp}`, `native/src/editor/author_contract.{hpp,cpp}`):** Extracted `FrameValue` encode/decode out of `hash_codec.{hpp,cpp}` into `FRAME_CORE_SOURCES` and added `author_contract.{hpp,cpp}` to `FRAME_PORTABLE_EDITOR_SOURCES` (`tools/inventory` linked shared routes **`54 -> 55`**). Replaced `std::unordered_map`/`unordered_set` and `std::stable_sort`/`std::sort` with compact sorted vectors + a shared `heapSort` (preserving last-wins map stability). Implemented `validateAuthorJsonValue`, `validateAuthorReference`/`validateAuthorRecord` (both calling `validateAuthorJsonValue` — **`G5-03`**), `validateAuthorEnvelope`, `remapAuthorRefsArray`, `remapAuthorEnvelope`, `remapAuthorRecordRefsInPlace` (preserving legacy bare-hex strings for `C-79/C-81` without weakening canonical validation), `mergeAuthorEnvelopes`, `computeAuthorClosure`, `computeAuthorClosureIds`, `planAuthorReplace`, and `classifyReferenceStatus`.
- **WASM ABI & Web adapter (`wasm_core_io_api.cpp`, `native/wasm/CMakeLists.txt`, `frame_wasm_loader.mjs`, `index.html`):** Added 3 exports (`frame_wasm_author_{validate,transform,plan_replace}_v1`; total exports **`248 -> 251`**, function exports **`246 -> 249`**) with `32 MiB` buffer guards, `kMaxAuthorBytes` early rejection in `mode=0..3`, strict safe non-negative integer `expectedRevision` validation (**`G5-04`**), cross-realm `ArrayBuffer.isView` inputs/outputs, and `lastError()` fix in `frame_wasm_loader.mjs`. Delegated `FrameAuthorData.{reference,record,envelope,remap,merge,closure,replace}` to C++23 WASM, split `copyJson`/`json` to eliminate double encoding in `envelope`, skipped redundant per-ref re-validation inside `availability(ref, context)` when called from `inspect()`, wrapped `FrameValue.encode` errors with `code:'INVALID_ARGUMENT'`, and removed the `if (requested.size > 16)` full-`Map` cliff in `FrameFields.ownersFor`.
- **Desktop `AuthorData`, closure, merge, error codes & `FrameFields` perf (`scene_store.cpp`, `scene_hierarchy.cpp`, `hash_codec.cpp`, `frame_ai_{values,tools,collaboration}.cpp`, `fields_contract.cpp`):**
  - Replaced `remapGuidHexInText` + `rawRefsValue.clear()` across `duplicateEntities`, `bakeGeneratorToEntities` (**`G8-01`**), `SceneClipboard::paste`, and `mergeHashToScene` with `editor::author::remapAuthorRecordRefsInPlace` (**`G1-01/02/06`**).
  - Replaced ad-hoc incoming-ref cloning in `SceneClipboard::copySelected` with outgoing-only `computeAuthorClosureIds`, merged cloned root records atomically in `paste` (`+1` root revision, preserving cloned `record.revision`, capped at `512` records), and retired fresh cloned root IDs on Undo both in-session and across HASH reopen (**`G1-03`**).
  - Fixed `mergeHashToScene` root `authorData` merge (moved out of `if (!merge && ...)` into its own `doc.globalParameters` block) with colliding-ID remapping, `512`-record cap, preserved destination records/`retired`, and Undo retirement; sorted `exportAuthorDataEnvelope` records by `id` for deterministic HASH bytes.
  - **`G1-04` parity note:** `scene.duplicate` intentionally uses `hasRootMap = false` (matching Web `rootMapping = g.clipboard ? new Map(...) : null`), leaving dangling `owner:"scene"` refs untouched, whereas `edit.paste` and `mergeHashToScene` unconditionally pass `hasRootMap = true`, marking dangling `owner:"scene"` refs `unresolved: true` even when 0 incoming root records exist.
  - Added `"runtime":"managed"` and structured `CommandResult::code` (`INVALID_ARGUMENT`/`NOT_FOUND`/`CONFLICT`/`LIMIT_EXCEEDED`) across `authorData.{get,inspect,replace}` (**`G1-10`**), hoisted `fieldAvail` out of inner scope in `authorData.inspect` (fixing a dangling `std::string_view` that turned `"available"` into `"\u0000vailable"`), reset `authorAllocations` & `fieldObservedReplayRev` on `scene.open`, wired `liveDocRev()` in `collab.run` to `fields`/`authorData`/`programs`/`animation`/`fieldCasGeneration` (**`G6-02`**), capped `render.param:samples` at `4294967295` (**`G9-01`**), and replaced per-field `std::ostringstream` in `fields.{list,read,readBatch,write}` with direct `std::string` appends (`appendF64`/`appendU64`/`appendJsonEscaped`).

### Verification & Live Benchmarks

The rebased shipping pair (`c0c7e8bf49777f1bb7a03894c29cfb3ecf93fd14`, version `2026 26 dec 16:13`, core `04810721fb84cadbaf68bcc6a3f7e6dd1d206692a31b5c71bdaf745f7294fe0d`, WASM `sha256-G+uo5Clpj4nzjsGyaeXb9Zwgp0DqbLPr2FZnE5hp2rs=`) passed all 4 builds with **0 compiler warnings**, `frame_core_tests.exe` (**46 suites, `509,534` assertions, `0` failures**, adding `noinline` `testU3vUnifiedAuthorContractAndMerge` and updating `C-147`/`C-151` to canonical outgoing-only fixtures), **`comprehensive.mjs --scope=cpu` (`70/70` stages, `516,380` checks)**, `codex-u3t-check/fields.mjs` (**10/10 exact Web/EXE parity**), `scene-control-ai-cpu.mjs` (`720`), `scene-control-ai-browser.mjs --headless` (`2,095`), `plugins-core-cpu.mjs` (`194`), `plugins-core-browser.mjs --headless` (`287`), `web-shared.mjs --headless` (`2,857`, +2 new `author-data` tests), `native-shared.mjs` (`2,925`), `replicas-instances-cpu.mjs` (`115`), `replicas-instances-browser.mjs --headless --only=navigationLod` (`6`, verifying `7992b9cc`), `performance-cpu.mjs` (`344`), `runtime-pair.mjs`, `runtime-pair.mjs --inventory-only`, `command-contract.mjs`, `standalone-editor.mjs --binary=Frame.exe`, `ungroup-trace.mjs`, `document-hub.mjs --trace-input --isolated`, `document-hub.mjs --isolated`, `document-hash.mjs`, `web-sync-contract.mjs`, `syntax.mjs` (`16`), `wasm-contract-matrix.mjs` (`227`, incl. `G5-03`/`G5-04`), `wasm-web-accel.mjs` (`33`), `test_inventory.py` (**18/18**), and `tools/inventory/report.py --check` (`shared: 55`, `shadowed: 31`, `readOnlyHint: 0`, `problems: []`).
*(Known pre-existing unrelated failure noted: `replicas-instances-browser` stage `instanceFiles` line 164 `Choose either Object or File`, introduced in `fe22ac17`.)*

Live `bench_fields.mjs` (15 samples, 3 warmup, NVIDIA WebGPU DPR 1 / RTX 2080 Ti DX12; `pureAnimOps` unchanged at `53,659`):

| Op | Web `U3u` → `U3v` median (p95) ms | EXE `U3u` → `U3v` median (p95) ms |
| --- | ---: | ---: |
| `list_1` | `1.428 → 1.144` (`1.998 → 1.585`) | `0.118 → 0.076` (`0.176 → 0.081`) |
| `read_1` | `0.778 → 0.746` (`0.972 → 1.921`) | `0.057 → 0.053` (`0.086 → 0.072`) |
| `readBatch_1` | `0.859 → 0.798` (`0.978 → 0.910`) | `0.086 → 0.057` (`0.118 → 0.073`) |
| `readBatch_128` | `24.499 → 22.624` (`26.591 → 27.248`) | `1.937 → 1.399` (`2.043 → 1.445`) |
| `write_1` | `66.322 → 66.588` (`71.100 → 72.015`) | `0.601 → 0.592` (`0.794 → 0.677`) |
| `write_128` | `651.031 → 648.745` (`710.403 → 688.918`) | `64.997 → 58.047` (`72.502 → 59.354`) |

Live `bench_u3v.mjs` `authorData` baseline (15 samples, 3 warmup, `128` records with `128` live field refs):

| Op | Web median (p95) ms | EXE median (p95) ms |
| --- | ---: | ---: |
| `get_1` | `0.752` (`0.942`) | `0.059` (`0.091`) |
| `inspect_128` | `21.281` (`23.713`) | `2.209` (`2.303`) |
| `replace_1` | `36.451` (`44.837`) | `0.232` (`0.315`) |
| `replace_128` | `107.765` (`112.711`) | `7.079` (`8.142`) |

| Artifact | Change from `4be5fe92` (`U3u`, incl. `7992b9cc`) in bytes | Change in gzip 9 | Change in Brotli 11 |
| --- | ---: | ---: | ---: |
| Hosted HTML | +1,776 | +330 | +521 |
| Service worker | 0 | -1 | 0 |
| WASM | +63,427 | +23,725 | +17,299 |
| Packaged EXE | +73,114 | +48,363 | — |
| Standalone editor HTML | +32,085 | +24,518 | — |

WASM exports: `248 → 251` total (`246 → 249` function exports, `+3` for `frame_wasm_author_{validate,transform,plan_replace}_v1`; newly links `frame_value.cpp` + `author_contract.cpp` binary codec/validator). Native PE deltas: `.text +45,056 B`, `.rdata +2,560 B`, `.data 0`, `.pdata +1,536 B`, `.fptable 0`, `.rsrc 0`, `.reloc 0`, `overlay +23,962 B`.

## U3u Unified portable C++23/WASM `FrameFields` & `AuthorData` parity, cross-host HASH & Undo epoch fencing

[Measured pair](https://github.com/mozg4D/frame/tree/4be5fe924114f3c7da104c1dc6b934154c5bad3a) · [Evidence](evidence/U3u.json)

On top of `U3t` (`c5cc63cc` / `45ce94fc`), `U3u` moved the authoritative `FrameFields` / `FrameParameters` validation rules, 33-type native parameter catalog, write-batch preflight, and UTF-16 boundary checks into a single portable C++23 unit compiled into both Desktop DX12 and WASM PWA, removing duplicate validation branches on both hosts and closing all Codex `fields.mjs` matrix/name divergences plus all `C4-DELTA` findings (`W-05`, `F-05/07/08/13/15/16/18`, `AD-01/02/04/05/06`, `XH-02/03/04`, `HS-01`, `PERF-02`) with **0 compiler warnings** across all 4 builds:

- **Portable C++23 contract (`native/src/editor/fields_contract.{hpp,cpp}`):** Shared by `Frame.exe`, `frame_core_tests.exe`, and `wasm/frame-core.wasm` via `FRAME_PORTABLE_EDITOR_SOURCES` (`tools/inventory` linked shared routes **`53 -> 54`**). Implements strict UTF-8/UTF-16 validation (`<= 4096` UTF-16 code units for `name`, `<= 128` for `field`, `<= 16384` for param strings; rejects NUL and unpaired surrogates/malformed UTF-8 without normalization or trimming), full 33-type parameter catalog (with static hardware `size` list matching `index.html:12484`), `classifyField`, `validateNumericValue`, `32 B` `FieldWriteCheckRow` batch preflight (`validateWriteBatch`), and `nativeFieldOptionsJson()` (keys restricted to `unit`/`minimum`/`maximum`/`integer`/`access` per `FrameParameters.validateOptions`). Fixed `W-05` in `author_rules::isValidFieldName` (`native/src/core/pure_math.cpp`) to count UTF-16 code units rather than UTF-8 bytes.
- **WASM ABI & Web adapter (`wasm_core_io_api.cpp`, `native/wasm/CMakeLists.txt`, `frame_wasm_loader.mjs`, `index.html`):** Added 3 exports (`frame_wasm_field_{validate_text,write_preflight,native_options}_v1`; total exports **`245 -> 248`**, function exports **`243 -> 246`**). Wired `FrameFields.{validate,scalar,descriptor,readBatch,write}` and built-in `definitions[type][3]` to C++23 WASM, removed duplicate JS validation branches, fixed `frame_wasm_loader.mjs` (`takeBytes` -> `takeBytesHandle` and `?? 0` for `NaN` safety in `preflightFieldWrites`), preserved per-field error messages (`"Invalid native visible"`, `"Unsupported native field"`, `"Field is read-only"`, `"Invalid native name"`), and added `PERF-02` targeted owner lookup (`FrameAuthorData.resolveOwner` zero-allocation single pass; `FrameFields.ownersFor` for `<= 16` requested owners).
- **Desktop `fields.*`, animation & `authorData.*` parity (`frame_ai_collaboration.cpp`, `frame_ai_values.cpp`, `frame_ai_tools.cpp`, `animation.cpp`, `hash_codec.cpp`):**
  - Replaced legacy ad-hoc `fields.{list,read,readBatch,write}` with `fields_contract`, exposing only `name`/`visible` + declared params (hiding `enabled` and `param:object`), marking read-only & animated params `access:"read-only"`, `phase:"current"`, `revision:null`, rejecting invalid/read-only/extra-key/duplicate/missing/raw-invalid-UTF-8 writes atomically without mutating state or wiping Redo, accepting Cube `param:size x/y/z` `>= 0` (rejecting `< 0`), returning post-write observation arrays, returning per-item `missing-owner`/`unsupported-field` rows in `fields.readBatch`, and evaluating/locking animated Cube `param:size x/y/z` (`F-05`).
  - Rotated `collabDocEpoch` and reset `fieldCasGeneration` on `scene.historyReplayRevision()` change inside `syncCollab()` BEFORE any epoch comparison, fencing pre-Undo and pre-delete `authorData.replace` and `fields.readBatch` tokens (`F-18`, `HS-01`).
  - Fixed tree `param:type` batch ordering (preset defaults applied before sibling params), added `op.meshLeases` for COW mesh crease splits, and guarded the manual mesh-crease revision increment with `observeFieldRevisions() == state->fieldObservedRevisions` so both pure and mixed crease edits advance revision by exactly `+1`.
  - Fixed `AD-01` (require `revision` in `parseAuthorRecord` and enforce `author_rules::validateCasRecordStep`), `AD-02` (reject extra keys in `expected`), `AD-04` (persist `authorAllocations` tombstones into `retired` on Undo restore across HASH save/reopen), `AD-05`/`XH-02`/`XH-03` (preserve exact empty `source.name` and emit/import canonical `schema`/`binding` payloads without `{format,version,data}` wrapper), `AD-06` (`authorData.inspect` returns typed `"references"` availability array), and `XH-04` (semantic `FrameValue` equality bridging Web `Kind::Int` wire tags and JSON `Kind::Double` on `authorData.replace`).

### Compatibility Map for Remaining 4 Public Schema Differences (`properties: 4`, `required: 4`)

All 4 remaining schema diffs in `tools/inventory/report.py` are intentional backward-compatibility envelopes preserving 6 active legacy native tests (`main_tests.cpp` `C44-05/06` L2871/2874, `C-93` L3112, Stage 3.9 L5561, `C-70` L6717-6718, Stage 3.10 `$ref` L7325-7326; `shared-contract-suite.mjs:646-656` `native-specific/field-CAS/*`):

| Tool | Canonical Web schema (`required`) | Native superset args (legacy callers) |
| --- | --- | --- |
| `fields.list` | `{owner}` (`["owner"]`) | `+ entity` (`[]`) — legacy `FrameFieldsStore` listing |
| `fields.read` | `{owner, field}` (`["owner", "field"]`) | `+ name, entity` (`[]`) — legacy typed `FrameField` read |
| `fields.write` | `{writes}` (`["writes"]`) | `+ name, kind, numValue, boolValue, value, entity, expectedRevision` (`[]`) — legacy `FrameField` CAS |
| `authorData.replace` | `{owner, expected, records}` (`["owner", "expected", "records"]`) | `+ id, payload, kind, format, entity, expectedRevision` (`[]`) — legacy single-record replace |

### Verification & Live Benchmarks

The measured build (`4be5fe924114f3c7da104c1dc6b934154c5bad3a`, version `2026 26 dec 13:42`, core `f24d471f96259c97521d7328f1734741ac5e12cc7a43750c3d3484b96416271a`, WASM `sha256-Ma2dER7+q/8S3KRDxf1EMIpgqESVA5lx6HzAw8WuunE=`) passed all 4 builds (`build:pair`, `build-inventory`, `build-inventory --trace`, clean `build_cpu.py`) with **0 compiler warnings**, `frame_core_tests.exe` (**45 suites, `509,502` assertions, `0` failures**, adding `testU3uSharedFieldsContract` incl. `AD-01/02/04/05/06`, `XH-04`, `HS-01`, tree order, single rename/crease rev bumps), **`comprehensive.mjs --scope=cpu` (`70/70` stages, `516,333` checks)**, `codex-u3t-check/fields.mjs` (**10/10 cases, exact Web/EXE parity**), `scene-control-ai-cpu.mjs` (`720`), `scene-control-ai-browser.mjs --headless` (**`2,095`**), `plugins-core-cpu.mjs` (`194`), `plugins-core-browser.mjs --headless` (**`287`**), `web-shared.mjs --headless` (**`2,843`**), `native-shared.mjs` (**`2,911` checks, `442/442`**), `runtime-pair.mjs`, `runtime-pair.mjs --inventory-only`, `command-contract.mjs`, `standalone-editor.mjs --binary=Frame.exe`, `ungroup-trace.mjs`, `document-hub.mjs --trace-input --isolated`, `document-hub.mjs --isolated`, `document-hash.mjs`, `web-sync-contract.mjs`, `syntax.mjs` (`16`), `wasm-contract-matrix.mjs` (`226`), `wasm-web-accel.mjs` (`33`), `test_inventory.py` (**17/17**), and `tools/inventory/report.py --check` (`shared: 54`, `shadowed: 31`, `readOnlyHint: 0`, `problems: []`).

Live `bench_fields.mjs` (15 samples, 3 warmup, NVIDIA WebGPU DPR 1 / RTX 2080 Ti DX12; WASM `pureAnimOps` crossings `44,262 -> 53,659`, `+9,397` unified contract checks):

| Op | Web `U3t` → `U3u` median (p95) ms | EXE `U3t` → `U3u` median (p95) ms |
| --- | ---: | ---: |
| `list_1` | `1.312 → 1.428` (`1.832 → 1.998`) | `0.147 → 0.118` (`0.250 → 0.176`) |
| `read_1` | `0.792 → 0.778` (`0.943 → 0.972`) | `0.105 → 0.057` (`0.123 → 0.086`) |
| `readBatch_1` | `0.805 → 0.859` (`1.158 → 0.978`) | `0.106 → 0.086` (`0.127 → 0.118`) |
| `readBatch_128` | `24.815 → 24.499` (`26.971 → 26.591`) | `1.290 → 1.937` (`1.365 → 2.043`) |
| `write_1` | `66.629 → 66.322` (`73.849 → 71.100`) | `0.823 → 0.601` (`1.177 → 0.794`) |
| `write_128` | `699.995 → 651.031` (`783.222 → 710.403`) | `72.393 → 64.997` (`75.174 → 72.502`) |

*(C4 isolated `PERF-02` 50k-owner Web check also confirmed `list` `10.16 → 2.22 ms`, `rb1` `8.65 → 0.65 ms`, `wr1` `9.11 → 2.14 ms`, `wr128` `16.73 → 9.54 ms`.)*

| Artifact | Change from `c5cc63cc` (`45ce94fc` receipt) in bytes | Change in gzip 9 | Change in Brotli 11 |
| --- | ---: | ---: | ---: |
| Hosted HTML | +7,348 | +1,696 | +1,217 |
| Service worker | 0 | +1 | +1 |
| WASM | +18,748 | +5,383 | +3,852 |
| Packaged EXE | +66,683 | +33,149 | — |
| Standalone editor HTML | +9,439 | +7,144 | — |

WASM exports: `245 → 248` total (`243 → 246` function exports, `+3` for `frame_wasm_field_{validate_text,write_preflight,native_options}_v1`). Native PE deltas: `.text +44,032 B`, `.rdata +13,312 B`, `.data +1,024 B`, `.pdata +512 B`, `.fptable 0`, `.rsrc 0`, `.reloc +512 B`, `overlay +7,291 B`.

## U3t Complete desktop COW, subdivide UV seams & `localOrigin`, distant viewport framing/component parity & portable `createOnly`

[Measured pair](https://github.com/mozg4D/frame/tree/c5cc63cc79ebd63ca97ef1be75bcf4a692d03b12) · [Evidence](evidence/U3t.json)

On top of `U3s` (`a8b63dcc` / `65754021`), `U3t` closed the remaining desktop COW gaps across all 17 interactive polygon/UV/drag/crease sites in `main.cpp`, preserved UV seam splits and `localOrigin` across retopology (`RT-02`), restored Float64 precision for distant `+10 km` viewport framing and `placedFrame`/`placedEntityWorld` component overlays/gizmo drags, switched Windows atomic `createOnly` to portable `_wsopen_s` + `_fdopen` (`TR-01`), kept **`0 B` raw WASM growth** (`5,455,213 B`), and passed all 4 builds with **0 compiler warnings**:

- **Complete desktop COW (`native/src/app_frame/main.cpp`):** Moved `ensureUniqueMeshSlotForEdit` earlier, added `commitUvMeshEditWithCow` and `beginComponentDragWithCow`, and guarded all remaining `commitMeshMutationWithUndo` and `beginComponentDragEx` sites (`Extrude`, `Delete`, `LineCut`, `InsertVertex`, `CloseHole` ×3, `Bridge` ×5, `RemoveUV`, HUD `ApplyComponentCoordDelta`, `ApplyMeshCreaseAngle` external-share map preserving internal shared slots, 4 component gizmo drags, 2 UV editor commits) so sibling entities sharing a mesh slot are never mutated in place.
- **Retopology UV seam & `localOrigin` preservation (`native/src/geometry/retopology.cpp`):** Removed the logical-vertex UV collapse in `subdivideMesh` (`RT-02`), emitting per-triangle corner/midpoint UVs into `cornerUvs` so `computeCreaseNormals(cornerUvs)` preserves UV chart splits cleanly across Flat lv=1/2 and Loop lv=1; preserved `localOrigin` across `retopologizeQem`, `retopologizeSelectedFaces`, `isotropicRemesh`, `subdivideMesh`, and `sliceMeshWithPlane`.
- **Distant `+10 km` viewport framing & component parity (`viewport_tools.hpp`, `viewport_bounds.cpp`, `viewport_picking.cpp`, `transform_gizmo.cpp`, `main.cpp`):** Added Float64 `computeSelectionOrSceneBoundsD` (avoiding `Aabb3f` sub-mm collapse at 10 km), wired `frameSelectionOrScene` and `frameAllPanes` directly through it, and applied `placedFrame`/`placedEntityWorld` in `pickMeshComponentScreen`, `buildComponentOverlay`, `appendSplineAndMotionOverlays`, `beginComponentDrag`/`beginComponentDragEx`, `executeMeshLineCutSegment`, `ApplyComponentCoordDelta`, and all 4 `computeComponentFrame` calls.
- **Portable Windows atomic `createOnly` (`native/src/editor/frame_ai_tools.cpp`):** Switched `#ifdef _WIN32` in `writeBytesToFile` from `_wfopen_s(..., L"wbx")` to `_wsopen_s(..., _O_WRONLY|_O_CREAT|_O_EXCL|_O_BINARY, _SH_DENYNO, _S_IREAD|_S_IWRITE)` + `_fdopen(fd, "wb")` with `_close(fd)` error cleanup (`TR-01`).

### Verification

The measured build (`c5cc63cc79ebd63ca97ef1be75bcf4a692d03b12`, version `2026 26 dec 08:05`, core `8d08132d8b61c350bee17820e42641ab1427406bc0e46308f1075695e407557d`, WASM `sha256-mytLCUsTNnqiT0qHVb7r1U48x0QHcMXcWar071nsozs=`) passed all 4 builds (`build-pair`, `build-inventory`, `build-inventory --trace`, `build_cpu.py`) with **0 compiler warnings**, `frame_core_tests.exe` (**44 suites, `509,424` assertions, `0` failures**, adding `noinline` `testU3tRetopoViewportAndTools`), **`comprehensive.mjs --scope=cpu` (`69/69` stages, `516,165` checks)**, `syntax.mjs` (16), `wasm-contract-matrix.mjs` (226), `wasm-web-accel.mjs` (33), `web-sync-contract.mjs`, `hash-cpu.mjs` (174), `hash-browser.mjs --only=wasmPwaBrowser` (7), `pro-w3c-html-core-contracts.mjs` (107), `performance-cpu.mjs` (344), `viewport-gizmo-cpu.mjs` (276), `replicas-instances-cpu.mjs` (115), `replicas-instances-browser.mjs --only=rescaleCloner` (41), `boolean-unite-browser.mjs --only=distantUnite,uniteGenerator,distantSplineGen` (**169 checks**), `ungroup-trace.mjs`, `document-hub.mjs --trace-input --isolated`, `document-hub.mjs --isolated`, `document-hash.mjs`, `runtime-pair.mjs --inventory-only`, `test_inventory.py` (**16/16**), `tools/inventory/report.py --check` (`shared: 53`, `shadowed: 31`, `readOnlyHint: 0`, `problems: []`), all 7 C3 WASM/PWA suites (**56/56 PASS**), all 7 C3 C++ audit suites (**57/57 PASS**), and scratch `RT-02`/`TR-01`/`TR-03` (`inUvArea=2.4000 outUvArea=2.4000 verts=54 uvs=54`, `createOnly1=1 createOnly2=0 preserved=1`, `minX=10000000.0000 maxX=10000000.4000`).

| Artifact | Change from `65754021` (`a8b63dcc` receipt) in bytes | Change in gzip 9 | Change in Brotli 11 |
| --- | ---: | ---: | ---: |
| Hosted HTML | 0 | -2 | +245 |
| Service worker | 0 | -1 | 0 |
| WASM | 0 | +1 | +329 |
| Packaged EXE | +8,190 | +4,954 | — |
| Standalone editor HTML | -4 | +15 | — |

WASM exports unchanged: `245` total (`243` function exports). Native PE deltas: `.text +7,680 B`, `.rdata +512 B`, `.data -512 B`, `.pdata +512 B`, `.fptable 0`, `.rsrc 0`, `.reloc 0`, `overlay -2 B`.

## U3s Distant `+10 km` spline generators Float64 rebase, Linux GCC 14 CI fix & `numeric_scrub` perf

[Measured pair](https://github.com/mozg4D/frame/tree/65754021fa8644dba0ca6c209dc81766a7756b30) · [Evidence](evidence/U3s.json)

On top of `U3r` (`31a9005f` / `a9eb6ced`), `U3s` fixed the `U3r` Linux GCC 14 CI compile error, restored full Float64 precision for all distant `+10 km` spline generators on both hosts (`DSG-00..08` + `PWA-DSG-00..05` + `TR-03`), incorporated all C3 Sections 10e/10f/10g catches, optimized `numeric_scrub` `NS-08` from `51.45 ms` to **`2.25 ms`** (with exact negative midpoint parity `NS-09` and zero WASM Ryu bloat), and kept strictly **0 compiler warnings** across all 4 builds (`build-pair`, `build-inventory`, `build-inventory --trace`, `build_cpu.py`):

- **Linux GCC 14 CI fix (`native/src/scene/scene_evaluation.cpp`):** Added missing `#include <cstring>` for `std::memcpy` at line 771.
- **Both-hosts distant `+10 km` spline generators (`DSG-00..08`, `PWA-DSG-00..05`):** Applied the exact IEEE-754 Floating Origin rebase (`maxAbsMm * 1.1920928955078125e-7 > max(extMm, 1e-3) * 1e-4`) across:
  - Native planar `Extrude` (`spline_generators.{hpp,cpp}` `DirectExtrusionSurface::hasLocalOrigin`/`localOriginMm`, `buildExtrusionSurfaceFromPlan`, multi-source merge, `buildGeneratorCageMeters`).
  - WASM/PWA wire protocol (`wasm_web_accel_api.cpp` `writeDirectSurface` flag bit `2` + 3 little-endian `f64`s only when rebased; `index.html` `unpackSpr1` decode).
  - Native FastPatch DX12/CPU (`scene_evaluation.cpp` `evalPatch`, `applyExtrudeDefaultPivot` adding `m.localOrigin`, `updateSplinePatchAutoLodViews` using `placedEntityWorld(id, worldTransforms_[slot].metres())`).
  - Native `bakeGeneratorToEntities` (`scene_hierarchy.cpp` pre-mutation finiteness validation, surviving direct child `T(-bakeOrigMm)` compensation in the same Undo entry, `after.meshIndex` lease).
  - Native public API/tools `placedFrame` parity (`frame_ai_tools.cpp` `formatCanonicalEntityJson` / `scene.inspect`, `frame_ai_views.cpp` `belt.route`, `frame_ai_editing.cpp` `mesh.edit` `lineCut`).
  - PWA FastPatch (`index.html` `fastPatchComputeOrigin`, `packFastPatchControls`, `packIncidentControls`, `fastPatchPackFlat`, `relocatePatchCells` origin-mismatch guard, `fastPatchSourceAccuracy` global bounds, `writeFastPatchBounds`/`applyFastPatchExactBounds`/`updateFastPatchInPlace` `meshWorldMatrix` + `syncReplicas()`/`syncPoseWorld()` on `originChanged`, `objectPivot` for `extrude` adding `mesh.localOrigin`).
- **`numeric_scrub` `NS-08`/`NS-09` (`native/src/editor/numeric_scrub.cpp`):** Kept `std::snprintf("%.12g")` under `#if defined(__EMSCRIPTEN__)` (preserving the `-103 KiB` WASM Ryu saving) and used `std::to_chars(..., std::chars_format::general, 12)` on native (`#else`, exact symmetric JS `toPrecision(12)` rounding, no UCRT lock), plus `10000LL` single-event step cap and `if (state.value == prevVal) break;` saturation early exit (`dosMs: 51.45 ms -> 2.25 ms`).

### Verification

The measured build (`65754021fa8644dba0ca6c209dc81766a7756b30`, version `2026 26 dec 07:15`, core `9d707aaaa2c3e5ab1474d7bb2b325e172526604fc1abdd7eaa3970814a3a74d3`, WASM `sha256-9xU8kVx/CXru3VZVE01EifhVUUjkF+SXefT32/n4s3s=`) passed all 4 builds with **0 compiler warnings**, `frame_core_tests.exe` (**44 suites, `509,416` assertions, `0` failures**, moving the new `U3s` test block into a `noinline` helper), **`comprehensive.mjs --scope=cpu` (`69/69` stages, `516,157` checks)**, `syntax.mjs` (16), `wasm-contract-matrix.mjs` (226), `wasm-web-accel.mjs` (33), `web-sync-contract.mjs`, `hash-cpu.mjs` (174), `hash-browser.mjs --only=wasmPwaBrowser` (7), `pro-w3c-html-core-contracts.mjs` (107), `performance-cpu.mjs` (344), `viewport-gizmo-cpu.mjs` (276), `replicas-instances-cpu.mjs` (115), `replicas-instances-browser.mjs --only=rescaleCloner` (41), `boolean-unite-browser.mjs --only=distantUnite,uniteGenerator,distantSplineGen` (**169 checks**), `ungroup-trace.mjs`, `document-hub.mjs --trace-input --isolated`, `document-hub.mjs --isolated`, `document-hash.mjs`, `runtime-pair.mjs --inventory-only`, `test_inventory.py` (**16/16**), `tools/inventory/report.py --check` (`shared: 53`, `shadowed: 31`, `readOnlyHint: 0`, `problems: []`), and C3/scratch probes: `c3_distant_spline_generators_audit` copy (**9/9**, `DSG-00..08`, `sibDrift=0.0000mm`, `runtimeLodScale=1.0000`), `c3_distant_spline_wasm_audit.mjs` (**6/6**, `PWA-DSG-00..05`), `c3_u3_numeric_scrub_audit.cpp` (**9/9**, `NS-08 dosMs=2.25ms`, `NS-09` PASS), `tr03_check` (`formatCanonicalEntityJson` `minX=10000000.0000 spanX=0.4000`), `c3_unite_consumers_extended_audit.cpp` (**16/16**), `c3_u3_component_and_anim_audit.cpp` (**5/5**), `c3_u4_dirty_prop_audit.cpp` (**13/13**), `c3_u3_transform_roots_audit.cpp` (**5/5**), `c3_mesh_spline_hash_invariants_audit.cpp` (**8/8**), `c3_boolean_distant_wasm_audit.mjs` (**3/3**), `c3_u3_numeric_scrub_wasm_audit.mjs` (**6/6**), `c3_u3_numeric_scrub_pwa.mjs` (**8/8**), `c3_rescale_pwa_wasm_audit.mjs` (**28/28**), `c3_pwa_scene_create_cloner_audit.mjs` (**4/4**), `c3_pwa_unite_symmetry_audit.mjs` (**1/1**).

| Artifact | Change from `31a9005f` (`a9eb6ced` pair) in bytes | Change in gzip 9 | Change in Brotli 11 |
| --- | ---: | ---: | ---: |
| Hosted HTML | +2,795 | +761 | +467 |
| Service worker | 0 | 0 | +1 |
| WASM | +3,078 | +1,107 | +218 |
| Packaged EXE | +133,780 | +59,429 | — |
| Standalone editor HTML | +2,495 | +1,914 | — |

WASM exports unchanged: `245` total (`243` function exports). Native PE deltas: `.text +12,288 B`, `.rdata +119,808 B` (native-only `std::to_chars` Ryu table), `.data 0`, `.pdata 0`, `overlay +1,684 B`.

## U3r Desktop handler parity, COW, U4 dirty scoping, `CA-01..05` and distant `Boolean` Float64 rebase

[Measured pair](https://github.com/mozg4D/frame/tree/a9eb6ced8614c0dca3f114e68b07089a1b0686bc) · [Evidence](evidence/U3r.json)

On top of `U3q` (`e0eaf793` / `6c3e09e9`), `U3r` closed all five C3 Section 7 & 8 clusters plus all Section 9d/9e pre-ship catches, kept strictly **0 compiler warnings** across all 4 builds (`build-pair`, `build-inventory`, `build-inventory --trace`, `build_cpu.py`), and shipped the full 28-key `native/evidence/U3r.json`:

- **Shadowed desktop handler parity (`main.cpp`, `frame_ai_bridge.hpp`, `frame_ai_tools.cpp`, `frame_ai_views.cpp`):** Fixed `C-144` in `scene.open` with an isolated RAII temp subdirectory and sanitized extension; extracted shared `frame::editor::buildSubsetSceneForIds` / `writeBytesToFile` so desktop `scene.saveAs` honors `ids` subset export and atomic `createOnly`; fixed `C-142` in `scene.convert` by evaluating hierarchy + CAD generators prior to bake; added `baseVersion`/`version` CAS checks in `scene.file.reload` and local-dirty `CONFLICT` guard in `scene.file.sync`; hardened `view.set` validation (`coordinates`, `focus` vs `focusSelection`, animation camera lock, `snap`/`quantize` mutual exclusion, `placedEntityWorld`, `mi != kInvalidU32` on `localSpheres`); and validated `uv.window` `action` before selection.
- **Desktop COW (`main.cpp`):** Added `ensureUniqueMeshSlotForEdit` (cloning shared slots with fresh `nextCanonicalMeshProvenanceId()` only after candidate mesh generation succeeds) across all 5 interactive ops (`Retopo`, `Subdivide`, `TaubinSmooth`, `SlicePlane`, `UvProjection`).
- **Component transform & animation parity (`CA-01..05`):** `frame_ai_editing.cpp` now runs `recomputeCreaseNormalsPreservingUvs` + `recomputeBounds()` after component `transform.set`, and uses shear-free `Mat4d::polarDecomposeBasis(worldM)` for Object-space component bounds, rotation, and size (fixing non-uniform scale distortion); `animation.cpp` rejects non-finite values/frames and aligns scale floor `1e-4 -> 1e-9` with PWA.
- **U4 dirty propagation scoping (`scene_store.{hpp,cpp}`, `scene_evaluation.cpp`, `scene_hierarchy.cpp`, `scene_history.cpp`, `scene_properties.cpp`):** Separated `cadStructureRevision_` from `structureRevision_` (rename no longer invalidates CAD/CSG); added `meshSlotRev_` (looked up via `find(curMi)`) + fresh provenance on `assignGeneratedMesh`; replaced 1-hop checks in `setLocalTransform`/`setLocalPivot` with visited-set BFS across ancestors and multi-hop `Instance` / `Group`-in-`Instance` chains; kept `lastCsgEvalCache_` persistent across `genOrStructDirty`; and added `lastParamSolidCache_` keyed on desc, `hadMesh`, material ID/validity, `materialTags`, `meshSlotRev_`, `hasAuthoredUv`, and `uvProjectionMatrix`.
- **Shared both-hosts distant `+10 km` `Boolean` Float64 rebase (`boolean_kernel.hpp`, `boolean_csg.cpp`, `wasm_boolean_api.cpp`, `mesh_boolean.cpp`, `scene_evaluation.cpp`, `scene_hierarchy.cpp`, `index.html`):** Added IEEE-754 Floating Origin rebase (`maxAbs * 1.1920928955078125e-7 > ext * 1e-4`) stamping `localOrigin` across both Native and WASM (`buildReportJson` emits `localOrigin`), added `_frame_wasm_boolean_finish_f64` (`244 -> 245` total WASM exports; `242 -> 243` function exports) so PWA sends `Float64Array` `cagePoints` and subtracts `localOrigin` in Float64 before casting to Float32, wired `installSplineSurface` / `displayEdges` / multi-branch Boolean / bake, and fixed `SceneStore::applyConvertedSnapInPlace` to write `localTransforms_`/`localPivots_` + dirty flags.

### Verification

The measured build (`a9eb6ced8614c0dca3f114e68b07089a1b0686bc`, version `2026 26 dec 05:45`, core `722357f66db500cff797c5dcb269891562ffad2b425770a2c960a3d178559a84`, WASM `sha256-h+QHHdJ6VCw+ec8GTJMZbmo9v71ohDdFK74ABqeZQiE=`) passed all 4 builds with **0 compiler warnings**, `frame_core_tests.exe` (**44 suites, `509,410` assertions, `0` failures**), **`comprehensive.mjs --scope=cpu` (`69/69` stages, `516,151` checks)**, `syntax.mjs` (16), `wasm-contract-matrix.mjs` (226), `wasm-web-accel.mjs` (33), `web-sync-contract.mjs`, `hash-cpu.mjs` (174), `hash-browser.mjs --only=wasmPwaBrowser` (7), `pro-w3c-html-core-contracts.mjs` (107), `performance-cpu.mjs` (344), `viewport-gizmo-cpu.mjs` (276), `replicas-instances-cpu.mjs` (115), `replicas-instances-browser.mjs --only=rescaleCloner` (41), `boolean-unite-browser.mjs --only=distantUnite,uniteGenerator` (165), `ungroup-trace.mjs`, `document-hub.mjs --trace-input --isolated`, `document-hub.mjs --isolated`, `document-hash.mjs`, `runtime-pair.mjs --inventory-only`, `test_inventory.py` (**16/16**), `tools/inventory/report.py --check` (`shared: 53`, `shadowed: 31`, `readOnlyHint: 0`, `problems: []`), and C3 probes: `c3_unite_consumers_extended_audit.cpp` (**16/16**, `U1X-01b` FIXED), `c3_u3_component_and_anim_audit.cpp` (**5/5**), `c3_u4_dirty_prop_audit.cpp` (**13/13**), `c3_u3_transform_roots_audit.cpp` (**5/5**), `c3_boolean_distant_wasm_audit.mjs` (**3/3**, `useF64=true distDispEdges=36`), `c3_u3_numeric_scrub_wasm_audit.mjs` (**6/6**), `c3_u3_numeric_scrub_pwa.mjs` (**8/8**), `c3_rescale_pwa_wasm_audit.mjs` (**28/28**), `c3_pwa_scene_create_cloner_audit.mjs` (**4/4**), `c3_pwa_unite_symmetry_audit.mjs` (**1/1**). Note: `c3_u3_numeric_scrub_audit.cpp` scored `7/8` (`NS-08` `dosMs=51.45ms` vs `<50.0ms` on untouched `numeric_scrub`; queued for `U3s`).

| Artifact | Change from `e0eaf793` (`6c3e09e9` pair) in bytes | Change in gzip 9 | Change in Brotli 11 |
| --- | ---: | ---: | ---: |
| Hosted HTML | +599 | +150 | +252 |
| Service worker | 0 | 0 | -3 |
| WASM | +7,578 | +3,493 | +1,987 |
| Packaged EXE | +24,085 | +13,221 | — |
| Standalone editor HTML | +4,860 | +3,278 | — |

WASM exports: `244 -> 245` total (`242 -> 243` function exports, `+1` for `frame_wasm_boolean_finish_f64`). Native PE deltas: `.text +19,456 B`, `.rdata +1,024 B`, `.data +512 B`, `.pdata +512 B`, `overlay +2,581 B`.

## U3q Cloner transform-root parity, portable C++23/WASM numeric scrub, default-sphere & bake `localOrigin` fixes

[Measured pair](https://github.com/mozg4D/frame/tree/6c3e09e908f4ccdfad58eadb08c987925f0a4819) · [Evidence](evidence/U3q.json)

On top of `U3p` (`607f75fe` / `20325eb6`), both editors moved numeric scrub step math into shared portable C++23/WASM (eliminating `+103.6 KiB` of Ryu `.rodata` before shipping), aligned native transform roots across `Cloner` boundaries (including default-sphere guards), closed C3 Section 8b (`bakeGeneratorToEntities` `localOrigin` double-application), increased linked shared routes from `52` to `53`, kept strictly **0 compiler warnings** across all 4 builds (`build-pair`, `build-inventory`, `build-inventory --trace`, clean `build_cpu.py`), and restored the full 28-key receipt envelope in `native/evidence/U3q.json`:

- **Cloner transform-root parity & empty-entity sphere guards:** Added `SceneStore::selectedTransformRoots()` and `selectedTransformRootsCached()` (ancestor walk stops at `EntityKind::Cloner`, while structural `selectedRoots()` stays intact for delete/duplicate/group/reparent/clipboard/Solo/Browser drag) across all 10 transform/coord/gizmo/bounds/nudge sites (`frame_ai_editing.cpp`, `transform_gizmo.cpp`, `editor_ui_helpers.cpp`, `editor_ui_frame.cpp`, `scene_hierarchy.cpp`, `viewport_bounds.cpp`, `main.cpp`). Guarded default `EntityCreateDesc::localSphere.r == 1.0f` behind `mi != kInvalidU32` in `TransformGizmo::computeFrame` (also stopping descent at `EntityKind::Cloner` so unselected Cloner children cannot pollute ancestor bounds), `appendSelectionBoundsFlashForPane`, `SceneStore::autoPivotSelected` (plus empty-group origin fallback and `nid != root`), and `measureSelectionWorldBounds` fast path.
- **Portable C++23/WASM numeric scrub (`numeric_scrub.{hpp,cpp}`):** Added `NumericScrubSpec`/`NumericScrubState`, `niceNumericStep`, `numericStepFor`, `numericClamp`, `numericRound` (Sterbenz-exact `jsRound`), `numericPrecision12` (`-0.0 -> +0.0`), and `advanceNumericScrub` (`crossing > 0` ABI guard, `100,000`-step DoS cap, post-round clamp with fractional-int `[ceil(min), floor(max)]`), exported as `_frame_wasm_numeric_scrub_step_v1` (`243 -> 244` total WASM exports; `241 -> 242` function exports). Wired Desktop `EditorUi` (`scrubQuantizePrec = false` on `kPosX..kSclZ` matching PWA `1e-6` step floor and activating `numericPrecision12`, single-root Position scrub via `setObjectPositionMm`/`HistoryPositionOp`, `anyChanged` no-op guard, coordinate scrub commit wrapped in `bus.finishGesture(Operation::Transform, ...)` with refusal revert) and PWA `bindNumber` (single WASM crossing + `lostpointercapture` calls `cancelNumericDrag`). **C3 Section 6d size catch:** replaced `std::to_chars(double)` (sole caller in repo, `+99,343 B` Ryu `.rodata`) with already-linked `std::snprintf("%.12g")` + `std::from_chars`, cutting `wasm/frame-core.wasm` from `5,548,203 B` down to **`5,444,557 B`** (`-103,646 B`, only `+3,076 B` vs `U3p`).
- **Distant `Unite` bake fix (C3 Section 8b):** Cleared `localOrigin` on a distinct cloned mesh slot (preserving the original slot for Undo) and shifted `md.pivot` by `-origMm` in both occurrence bake loops (`StockAsset` and `Symmetry`/`Cloner`/`Instance`) of `SceneStore::bakeGeneratorToEntities`, eliminating the `+20 km` / `-20 km` double-origin teleport.
- **Link inventory hardening:** Added `has_lto_position_helper` in `tools/inventory/links.py` (analogous to `has_lto_parent_helper` for MSVC LTO inlining of `placePosition`) with positive/negative unit tests (`test_inventory.py` **16/16**), plus `require_numeric_scrub_links` linking `advanceNumericScrub` and `frame_wasm_numeric_scrub_step_v1`.

### Verification

The measured build (`6c3e09e908f4ccdfad58eadb08c987925f0a4819`, version `2026 26 dec 04:40`, core `ac34282d6e4e4d13ad34f5635209939031521d3c5bf81585e253c6966261e697`, WASM `sha256-pVyqajkPSfUksbqfIBngSrueuUyqK9MS122A8gH9hiU=`) passed all 4 builds with **0 compiler warnings** (`build-pair.cmd`, `build-inventory.cmd`, `build-inventory.cmd --trace`, clean `build_cpu.py`), `frame_core_tests.exe` (**44 suites, `509,404` assertions, `0` failures**), **`comprehensive.mjs --scope=cpu` (`69/69` stages, `516,145` checks; `native-shared` `439/439`, `2,821` assertions)**, `syntax.mjs` (16), `wasm-contract-matrix.mjs` (226), `wasm-web-accel.mjs` (33), `web-sync-contract.mjs`, `hash-cpu.mjs` (174), `hash-browser.mjs --only=wasmPwaBrowser` (7), `pro-w3c-html-core-contracts.mjs` (107), `performance-cpu.mjs` (344), `viewport-gizmo-cpu.mjs` (276), `replicas-instances-cpu.mjs` (115), `replicas-instances-browser.mjs --only=rescaleCloner` (41), `boolean-unite-browser.mjs --only=distantUnite,uniteGenerator` (165), `ungroup-trace.mjs`, `document-hub.mjs --trace-input --isolated`, `document-hub.mjs --isolated`, `document-hash.mjs`, `runtime-pair.mjs --inventory-only`, `test_inventory.py` (**16/16**), `tools/inventory/report.py --check` (`shared: 53`, `shadowed: 31`, `readOnlyHint: 0`, `sameCode: true`, `sameWasm: true`, `positionHelper: true`, `rescale` + `numericScrub` linked, `problems: []`), and C3 read-only probes: `c3_u3_numeric_scrub_wasm_audit.mjs` (**6/6**), `c3_u3_numeric_scrub_pwa.mjs` (**8/8**), `c3_rescale_pwa_wasm_audit.mjs` (**28/28**), `c3_pwa_scene_create_cloner_audit.mjs` (**4/4**), `c3_pwa_unite_symmetry_audit.mjs` (**1/1**), `c3_unite_consumers_extended_audit.cpp` (**15/16**, `U1X-14`/`U1X-15` **0.00 mm**; only U3r `U1X-01b` distant `Boolean` remains), and `c3_u3_transform_roots_audit.cpp` (`U3-TR-01..04` PASS; `U3-TR-05` reports **`-150.00 mm`**, which is exact for a default `3×3×3` `100 mm`-spacing `Cloner` over a `100 mm` cube spanning `Z ∈ [-150, +150] mm`, matching PWA `autoPivot`; `main_tests.cpp` asserts both `3×3×3 -> -150.0 mm` and `1×1×1 -> -50.0 mm`).

| Artifact | Change from `607f75fe` (`20325eb6` pair) in bytes | Change in gzip 9 | Change in Brotli 11 |
| --- | ---: | ---: | ---: |
| Hosted HTML | +1,018 | +231 | +111 |
| Service worker | 0 | 0 | +1 |
| WASM | +3,076 | +1,093 | +1,362 |
| Packaged EXE | +10,451 | +5,471 | — |
| Standalone editor HTML | +1,764 | +1,290 | — |

WASM exports: `243 -> 244` total (`241 -> 242` function exports, `+1` for `frame_wasm_numeric_scrub_step_v1`). Native PE deltas: `.text +8,704 B`, `.rdata +512 B`, `.data 0`, `.pdata 0`, `overlay +1,235 B`.

## U3p Distant Unite Float64 `localOrigin`, portable C++23 Rescale and C3-DELTA fixes

[Measured pair](https://github.com/mozg4D/frame/tree/20325eb66bd555bc3bc5da850a273424be0e0f78) · [Evidence](evidence/U3p.json)

On top of `U3o` (`d0dc54a1` / `b2d3a82d`), both editors resolved the two independently reproduced `U3o` issues (`C-260`/`C90-03` distant Unite and portable C++23 Rescale), closed live `W32-02`/`W31-04` and all independent `C3-DELTA.md` Section 4/4b findings (incl. shared `R15c`), increased linked shared routes from `51` to `52`, and kept strictly **0 compiler warnings** across all 4 builds (`build-pair`, `build-inventory`, `build-trace`, clean `build_cpu.py`):

- **Distant Unite (`C-260` / `C90-03`):** Eliminated the `worldVertsMm` heap allocation in `mesh_unite.cpp` in favor of a 2-pass Float64 mm bounding scan + exact IEEE-754 threshold (`maxAbsMm * 1.1920928955078125e-7 > approxCellMm * 1e-3`, keeping near-origin slanted-plate grid phase bit-exact). Kept centered Float32 vertices paired with a Float64 `localOrigin` across both Native (`CanonicalMesh::localOrigin` / sparse `entityMeshLocalOrigin_` / `placedEntityWorld`) and PWA (`mesh.localOrigin` / `meshLocalMatrix` / `meshWorldMatrix`), applied exactly once across render, bounds, occurrences, picking, `Instance`, `Symmetry` (`objectOccurrenceTransform`), nested `Unite`, Bake/Undo/Redo, Undo Delete (`createEntity`, `restoreCompactMeshBatch`), `TransformGizmo` (`computeFrame`, `findVertexSnapTarget`, `beginDrag`), `measureSelectionWorldBounds`, `scene.connect` / `connectMeshes` / `connectObjectsNow`, `performConvertToSplinePatch`, `viewport_picking`, `viewport_bounds`, GLB (Float64 node `"translation"` preserving `C-242` `f32` range checks), HASH, STL/3MF, `measure.gap`, and `diagnostics.mesh`. Genuine sub-cell debris remains cleanly empty without error.
- **Portable C++23 Rescale (`R01..R15c`, `W32-02`/`W31-04`):** Added `native/src/editor/rescale.{hpp,cpp}` (`RescaleRow` 128 B, `planRescale`, iterative `O(n)` downward-first BFS topological ordering stopping at `EntityKind::Cloner`, full staged local + descendant/ancestor world finiteness validation) and `_frame_wasm_plan_rescale_v1` (`242 -> 243` total WASM exports; `+1` function export `237 -> 238`). Replaced both `SceneStore::rescaleSelectedOrScene` (sparse subgraph when selected) and PWA `rescaleScene` (single WASM crossing; skipping `objectPivot` calls when `all || !chosen.has(h)`) with zero duplicate host math; stopped `SceneStore::freezeGroupPivots` at `Cloner` boundaries; fixed `R15a`, `R15b`, and `R15c` (unselected sibling `Y` beneath unselected intermediate `X` between selected `A` and `B`, running downward BFS before upward ancestor walk in both hosts); and fixed `W32-02`/`W31-04` (`prepareParentChange(child, a.type === 'cloner' ? null : parent)` and `FrameHash.T.ids` with `[parentHash]` array in `scene.create` and `setLocalFrame`).
- **Historical Notes Reconciled:** `C76-03` (`5/5`) and `C86-05` (`6/6`) are verified closed/passing on `b2d3a82d` and their stale notes are retired; `W29-02` is confirmed as a test-side mock defect (`applyNativeCamera` writes main Persp `viewStates[0]`); `C-15.4` remains deferred to `U10`.

### Verification

The measured build (`20325eb66bd555bc3bc5da850a273424be0e0f78`, version `2026 26 dec 03:42`, core `b52f5cb85080a8e1a9f49c5955ed9bc5e1869adea58bbb0814604314ab8c3d12`, WASM `sha256-5W9K+nhp98IjcmJphRXPHMGa8/PYoy8wCUaBLnPxuk8=`) passed `build-pair.cmd` (live DX12 + WebGPU `runtime-pair.mjs`, `command-contract.mjs`, `standalone-editor.mjs`, Web & EXE Players, **0 compiler warnings**), `build-inventory.cmd` (**0 warnings**), `build-inventory.cmd --trace` (**0 warnings**), clean `build_cpu.py` (**0 warnings**), **`comprehensive.mjs --scope=cpu` (`69/69` stages, `516,115` checks)**, `ungroup-trace.mjs`, `document-hub.mjs --trace-input --isolated`, `document-hub.mjs --isolated` (note: first concurrent run hit a single 1-ULP `-1.9600000000000002` vs `-1.9600000000000004` assertion in `document-input.mjs:446` while the clean rerun passed `RC=0` across all `227`/`20`/`35`/`40`/`25` checks — flagged to inspect under Reserve #1 numeric input), `document-hash.mjs`, `runtime-pair.mjs --inventory-only`, `syntax.mjs` (16), `wasm-contract-matrix.mjs` (226), `wasm-web-accel.mjs` (33), `web-sync-contract.mjs`, `hash-cpu.mjs` (174), `hash-browser.mjs --headless --only=wasmPwaBrowser` (7), `pro-w3c-html-core-contracts.mjs` (107, incl. `R15c` + `objectPivot` call counts), `performance-cpu.mjs` (344), `replicas-instances-cpu.mjs` (115), `replicas-instances-browser.mjs --headless --only=rescaleCloner` (41, incl. `R01..R08`, `W32-02`, `R12`, `R15a..R15c`), `boolean-unite-browser.mjs --headless --only=distantUnite,uniteGenerator` (165, incl. Symmetry `-10km..+10km` and `scene.connect` `1.4mm` span + Undo), `test_inventory.py` (14/14), `tools/inventory/report.py --check` (`shared: 52`, `shadowed: 31`, `readOnlyHint: 0`, `sameCode: true`, `sameWasm: true`, `rescale` linked, `problems: []`), Codex probes (`run.cmd`, `web-unite.mjs`, `web.mjs`), and C3 probes (`c3_rescale_pwa_wasm_audit.mjs` **28/28**, `c3_pwa_unite_symmetry_audit.mjs` **PASS `M00=-1 M12=0`**).

`planRescale` WASM micro-benchmark (`a3-bench-u3p-20261226.log`): `small_3` (`384 B`) **`0.0035 ms`**, `deep_200` (`25.6 KiB`) **`0.0205 ms`**, `sparse_5000` (`640 KiB`, 1 selected) **`0.3726 ms`**, `whole_scene_5000` (`640 KiB`, 5000 roots) **`2.8191 ms`** (all `status=2`).

| Artifact | Change from `b2d3a82d` (`d0dc54a1` pair) in bytes | Change in gzip 9 | Change in Brotli 11 |
| --- | ---: | ---: | ---: |
| Hosted HTML | +7,584 | +1,963 | +1,402 |
| Service worker | 0 | 0 | +2 |
| WASM | +4,421 | +1,786 | +209 |
| Packaged EXE | +20,855 | +11,646 | +9,330 |
| Standalone editor HTML | +5,002 | +3,895 | +5,151 |

WASM exports: `242 -> 243` (`237 -> 238` function exports, `+1` for `frame_wasm_plan_rescale_v1`). LOC delta (Commit #1): prod `+826/-200` (incl. `rescale.{hpp,cpp}` `176` LOC), tests `+967/-30`, tools `+41/-2`.

## U3o Wave 89–96 security, crash-safety, Floating Origin Unite and `readOnlyHint` parity

[Measured pair](https://github.com/mozg4D/frame/tree/d0dc54a15030282913df81cb25f6e9d21d78a126) · [Evidence](evidence/U3o.json)

Across 5 commits on top of `U3n` (`3cac0ce2 -> d0dc54a1`), both editors closed all 43 Role C2 Wave 89–96 and PWA Wave 31–33 findings (`C-258..C-300`), fixed the U3n Linux GCC CI `view.set` `camera-lines-cpu` bug, reduced public `readOnlyHint` parity discrepancies from **12 to 0**, and achieved strictly **0 compiler warnings** across both the shipping pair and `frame_core_tests`:

- **Collaboration, Security, Codecs & Exporters (`C-271`, `C-273`, `C-279`, `C-288..C-291`, `C-296`):** Exposed canonical `isReadOnlyToolName` (+12 read-only tools -> **`readOnlyHint: 0`**), guarded `collab.run` `pending` across `syncCollab()` (preventing TTL-expiry UAF) with strict JSON CAS (`parseSimpleJson`, duplicate-key & exact integer revision checks), capped `player_overlay` `rawSize` at `512 MiB` with `u64` wraparound elimination, bounded all `decodeHashBytes` records (gzip-bomb & fail-closed checks; `kMaxZipNameBytes = 4 MiB` preserving `PortableUngroup`), enforced JS safe-int & duplicate-key checks in `decodeFrameValue`, hardened `decodeSplineBlob`/`encodeSplineBlob`, and added OOB/NaN guards to STL/OBJ exporters.
- **Unite, Floating Origin & Spline/Geometry Safety (`C-258..C-263`, `C-268..C-270`, `C-272`, `C-274..C-278`, `C-284..C-286`, `C-295`):** Hardened Unite surface/MDC/kernel/field OOB/null/NaN paths; added Float64 mm `rebaseOriginMm` subtraction/restoration in `mesh_unite.cpp` (`10km_0.4mm` restored `0 -> 1056/1056` tris, `2mm` span `1.953 mm`, `centerErr 0.000 mm`); fixed `scene.connect` spline IDs (`"s"` prefix + `syncSplineNextId`); hardened spline primitives, `quad_spline_patch`, `boolean_planar`, outline/lineCut/bevel, `procedural_plants` (full `PlantParams`/f32 validation), and `tag.set(physics, substeps)` (`3e9 -> 32`); guarded shared `animation_eval` (`+Inf`/`NaN` tangents) and `mesh_edit` (`applyLogicalVertexDelta`/`connectMeshes`/`extrude*`); added OOB/NaN guards to `retopology`, `uv_tools` (shared `validUvInputMesh` + Float64 `±inf` planar bounds), `canonical_mesh`, and `rayPickAllEntities` (plus scale-relative micro-triangle picking).
- **Editing, Animation Budget, Gizmos & PWA Fixes (`C-208`, `C-287`, `C-292..C-294`, `C-297`, `C-264..C-267`, `C-280..C-283`, `C-298..C-300`, `view.set` CI fix):** Always depth-sorted `transform.setLiveBatch` with `stagedWorld.clear()` descendant overflow verification (+ component preflight preserving `C-208`); bounded `animation.key` to `[0, 10000000]`, rejected negative/overflow scale and non-finite worlds, reused `AnimationSystem::trackSnapshotBytes` (`undercount 78.1× -> 1.0×`); aligned `uv.set` strict explicit payload parity; synced `TransformGizmo::endSplineDrag` `tempCompPivotWorld_`; fixed all 11 PWA bugs (`animation.key`, `api.batch` `finish(true)` trim + `tests/ungroup-trace-web.mjs:64` anchor, deterministic `FrameSplinePhysics.onTimelineFrame` & strict collider schema, `connectObjectsNow` reparent compensation, `collab.events` DM leak filter, `scene.create(inputs)` dup-reject & reparent compensation, `transform.setLiveBatch` reflection/shear & descendant finiteness, `scene.update(instance)` mutual exclusion & canonical hash, `uv.unwrap` finiteness, `uv.set` non-empty `cells`); and split `view.set` pre-mutation guard to `a.camera && cameraNavigationOwned(0)` (`tests/camera-lines-cpu.mjs:159`).

### Verification

The measured build (`d0dc54a15030282913df81cb25f6e9d21d78a126`, version `2026 26 dec 01:47`, core `d2e77a658518badd3a212c4124a432d5645918f21dbf9dea1c06aa04120efc19`) passed `build-pair.cmd` (**0 compiler warnings**, full live DX12 + WebGPU `runtime-pair.mjs`, `command-contract.mjs`, `standalone-editor.mjs`, Web & EXE Players), all **44 native CPU suites (`509,226` assertions, `0` failures, `0` compiler warnings)**, **`npm run test:cpu` (`69/69` stages, `515,966` checks, `EXIT=0`)**, `ungroup-trace.mjs`, both isolated `document-hub.mjs` runs (`--trace-input --isolated` and `--isolated`), `runtime-pair.mjs --inventory-only`, `document-hash.mjs`, `native-shared.mjs` (**2,821 checks**), `syntax.mjs` (16), `wasm-contract-matrix.mjs` (226), `wasm-web-accel.mjs` (33), `web-sync-contract.mjs`, `hash-cpu.mjs` (174), `hash-browser.mjs --headless --only=wasmPwaBrowser` (7), `pro-w3c-html-core-contracts.mjs` (106), `performance-cpu.mjs` (344), `camera-lines-cpu.mjs` (233), `spline-surfaces-browser.mjs --headless` (**3,749 checks**), `test_inventory.py` (13/13), `tools/inventory/report.py --check` (`shared: 51`, `shadowed: 31`, `readOnlyHint: 0`, `sameCode: true`, `sameWasm: true`, `parentHelper: true`, `problems: []`), and Role C2 standalone audits (`c90` 5/6, `c91` 6/6, `c92` 6/6, `c93` 4/4, `c94` 4/4, `c95` 3/3, `c96` 3/3, `c54` 7/7, `wave30` 3/3, `wave31` 4/4, `wave32` 3/4 + full-wired `scene.create(inputs)`, `wave33` 3/3). Test-side notes: `C90-03` (`Vec3f` IEEE-754 1 ULP = `0.9765625 mm > 0.4 mm` at `10,000 m`), `PWA-W32-02` (isolated VM harness omits `prepareParentChange`/`putFrame`/`FM`; verified with full wiring `wx=10 mm, lx=-490 mm, parentEdits=1`), `PWA-W29-02` (isolated VM harness mocks `applyNativeCamera` writing `cams[activeView]`, whereas real `applyNativeCamera` always writes main Persp `viewStates[0]`).

| Artifact | Change from `3cac0ce2` in bytes | Change in gzip 9 |
| --- | ---: | ---: |
| Hosted HTML | +7,031 | +1,874 |
| Service worker | 0 | 0 |
| WASM | +1,988 | +1,403 |
| Packaged EXE | +18,970 | +14,004 |
| Standalone editor HTML | +4,372 | +3,296 |

WASM exports remain at 237 (`0` delta; Brotli-11 `+1,780` bytes).

## U3n Security, crash-safety, `O(N)` Poisson Disk and Wave 63–88 parity

[Measured pair](https://github.com/mozg4D/frame/tree/12bdb8aaf50a3c2b892d83fd77102ff6dffad9de) · [Evidence](evidence/U3n.json)

Across 22 commits rebased cleanly onto `120f3af5` (`120f3af5 -> 12bdb8aa`, preserving Confirmat 59 sizes and DIN 125 M7), both editors closed Role C Waves 63–88 & PWA Waves 21–30 findings (`C-148..C-257`, `C-230`, `C-244`), eliminated MSVC `C4244`/`C4189` warnings (`0` compiler warnings in the shipping pair), and achieved `O(N)` Cloner Poisson Disk sampling plus bit-exact spline break scale invariance:

- **Security, Overflow & Range Consolidation:** Unified overflow-safe `readableRange`/`readableStrideRange` (deleting 5 duplicates, rewriting 76 sites), blocked ADS/DOS device paths, GLB/glTF local reads, `FrameValue` bombs, SVG/DXF/ZIP64/3MF DoS, `1e306 m` STEP/SVG/DXF non-finite coords (`C-254`), and unbounded CPU Unite grids via `kMaxCpuUniteCells = 160M` (preventing `2048^3` 8.64B-cell CPU DoS while keeping DX12 GPU and `512^3` CPU intact).
- **Geometry, PLA, Generators & Parity:** Added `CanonicalMesh::provenanceId` lineage-verified PLA Undo (`C-247`), validated piecewise knots and `f32` outputs in `SurfaceBuilder` (`C-248`), replaced 32-bit `std::lround` wraps with `clampRoundU32` (`C-249`), fixed `bevelSplineVertices` rounding and strict ID rejection (`C-250`), scaled Boolean prep by local bbox extent with overflow-safe deserialization (`C-251`), added non-finite HASH import preflight (`C-252`), hardened SplineGen/Extrude/Lathe/Sweep/`mesh.create`/`spline.replace`/`extrude`/`source_accuracy` (`C-253`, `C-255..C-257`), unified `syncSplineNextId`, fixed `C-230` rollback helper name in `index.html`, fixed `SceneControlHost` `auto&` loop, preserved non-atomic `api.batch` `state:"complete"` receipt parity (`C-244`), and replaced `O(N^2)` Cloner Poisson Disk scanning with an `O(N)` spatial hash grid (`4.03×` speedup, `4xScaleRatio 13.4× -> 3.7×` in `32954deb`).
- **Release Gate Hardening:** Verified bit-exact `adaptiveCubicBreaks` scale invariance across 16 orders of magnitude (`tiny-1e-10 == unit == large-1e6`) in `tests/wasm-web-accel.mjs` (comparing `tiny-1e-10` against the unit-scaled frozen JS oracle), accepted MSVC LTO-inlined `changeParent` lambda helper evidence (`UParentChange@23@@` / `UParentChange@editor@frame@@` in `ungroup.cpp.obj`) in `tools/inventory/links.py` (`test_inventory.py` **13/13**), and eliminated `cage_resolver.cpp:1410` (`C4244` -> `u8{1}`) and `editor_ui_frame.cpp:1841` (`C4189` unused `matIds`).

### Verification

The measured build (`12bdb8aaf50a3c2b892d83fd77102ff6dffad9de`, version `2026 26 dec 00:27`, core `1a6b54349c15aec569805abcf0b618c627f064d39172be26f234544143b73dcc`) passed `build-pair.cmd` (**0 compiler warnings**, full live DX12 + WebGPU `runtime-pair.mjs`, `command-contract.mjs`, `standalone-editor.mjs`, Web & EXE Players), all **44 native CPU suites (`509,206` assertions, `0` failures; 5 pre-existing MSVC warnings solely in `main_tests.cpp`)**, `native-shared.mjs` (**2,821 checks**), `syntax.mjs` (16), `wasm-contract-matrix.mjs` (226), `wasm-web-accel.mjs` (33), `web-sync-contract.mjs`, `hash-cpu.mjs` (174), `hash-browser.mjs --headless --only=wasmPwaBrowser` (7), `pro-w3c-html-core-contracts.mjs` (106), `performance-cpu.mjs` (344), `ungroup-trace.mjs`, both isolated `document-hub.mjs` runs, `runtime-pair.mjs --inventory-only`, `document-hash.mjs`, `test_inventory.py` (13/13), `tools/inventory/report.py --check` (`shared: 51`, `shadowed: 31`, `sameCode: true`, `sameWasm: true`, `parentHelper: true`, `problems: []`), and `spline-surfaces-browser.mjs --headless` (**3,749 checks**). Prior to the `120f3af5` rebase, Role C standalone audits (`c46` 6/6, `c72` 8/8, `c75` 8/8, `c78` 5/5, `c85` 6/6, `c87` 6/6, `c88` 6/6, `c89` 6/6) and PWA `wave21..wave30` (**39/39 PASS**) were verified. Test-side notes: `C76-03` (`Float64Array = arrKind 7`, `Uint8ClampedArray = arrKind 8` per `index.html:8045`), `C86-05` (`coord1e13` `snprintf("%.6e")` edge truncation in test STEP text; full-precision `1e13 mm` quad verified in `main_tests.cpp`), `C-15.4` deferred to `U10`.

| Artifact | Change from `120f3af5` in bytes | Change in gzip 9 |
| --- | ---: | ---: |
| Hosted HTML | +3,079 | +786 |
| Service worker | 0 | +1 |
| WASM | +10,869 | +4,988 |
| Packaged EXE | +106,793 | +50,624 |
| Standalone editor HTML | +7,703 | +6,032 |

WASM exports remain at 237 (`0` delta; Brotli-11 `+4,219` bytes).

## 2026-12-25 | Confirmat and DIN 125 M7

Web and desktop share the Confirmat generator, diameter and length controls, catalogue validation and HASH parameters. The [length fixture](../tests/hardware-length-reference.json) lists 59 internal-hex combinations over seven nominal diameters from D4.8 to D7. This includes the nine [ART 7541 sizes](https://1001krep.ru/vint-konfirmat-potay-oc-7x40-artikul-242778), the [FF43 drilled and undrilled lengths](https://www.fastenright.com/general-fixings/socket-confirmat-screw/ff43), industrial order sizes and additional retail options. The catalogue records listed combinations without implying local stock. The [dimension fixture](../tests/hardware-reference.json) also adds DIN 125 M7 at 7.4 × 14 × 1.6 mm.

For [D7 × 40](https://krepcom.ru/catalog/samorezy/vint-konfirmat-vnutr-sh-gr-7-kh-40-ots.htm) the hex key is 4 mm, the head envelope is 10 mm and the blunt pilot is 4.5 mm. Overall length is measured from the head face. The nominal shank envelope omits helical threads. The short pilot land uses the minimum [listed guide length](https://www.metiz.net/main/konfirmat). A 90° cone, 0.1 mm rim and 45° lead are modelling assumptions. The smaller D4.8 series shares D5 head data and D6 variants share D6.3 details where the listing provides only diameter and length. Check actual supplied parts for precision seats.

The paired build passed with core source ID f402cc41ff6b619eb2a021786c266d8501e00e518ddc6be6030173d32d6b0ad5. Syntax and WASM acceleration passed. The two browser hardware stages passed 2,304 checks in isolation. The catalogue timing exceeded 1.5 s during concurrent work. A separate native check generated all 59 variants and verified length, head diameter and mesh closure.

## U3m Security, CSG Boolean, `O(1)` mesh-slot ownership and parity

[Measured pair](https://github.com/mozg4D/frame/tree/cf62b4503da8538b02dbfd8d60e4965bea47c0a3) · [Evidence](evidence/U3m.json)

Across 6 commits on top of `U3l` (`713c9ab -> cf62b45`), both editors closed all post-U3l Role C Waves 56–62 & PWA Wave 21 findings (`C-135..C-147`, `C-62`, plus Hypotheses #1–#3), eliminated 2 new `-Wunused-lambda-capture` warnings, and replaced 8 duplicated `O(N)+O(H)` mesh-slot ownership scans with `O(1)` incremental `SceneStore` indexes:

- **History Budget, Transform Preflight, AuthorData, Slice Caps & Plant/Car COW (`C-143`, `C-135`, `C-136`, `C-147`, `C-145`, `C-62`, Hypotheses #1–#2):** Fixed `coalesceUndoEntriesSince` to sum `absorbedBytes` before moving `e.ops` (eliminating the `historyBytes_` budget leak); added staged post-inverse `SceneFrame::finite()` + descendant world finiteness preflight to `transform.apply`/`set`/`setLiveBatch`; cleared/restored orphaned polygon `MorphTag` across `mesh.toSplinePatch`; closed fixed-point root `AuthorData` `refs` with canonical 32-hex GUID remapping in `SceneClipboard` and `buildSubsetSceneForIds`; preserved incident `(srcFace, mSlot)` on `sliceMeshWithPlane` cap triangles; restored `materialTags_`/`plantMatBindings_` on Plant species switch Undo; COW-cloned shared paint/seams materials in `applyStockCarColorPreset` (and dropped 2 unused lambda captures in `7cdb395`).
- **Path-Traversal & Temp Isolation Security (`C-138`, `C-137`, `S6.2`, `C-144`):** Hardened `ExePackState::resolveDiskFile`, `collectObjCompanions`, `collectGltfCompanions` (`player_overlay.cpp`), and `FileInstance` companion/texture/nested-instance paths (`file_instance.cpp`) via `frame::resolveSafeRelativePath` and `computeContainmentRoot` (allowing packed `links/g1/nested.hash -> ../../links/g2/part.stl` inside `sceneBaseDir` while blocking escape outside root); isolated `scene.open({base64})` non-HASH imports in a unique RAII temp subdirectory.
- **CSG Conforming Edge Splits, Generators & PWA Parity (`C-142`, `C-141`, `C-146`, `C-139`, `C-140`):** Replaced destructive `pointOnSeg3`/`best=1e-12` edge snapping in `boolean_csg.cpp` with symmetric CSR `EdgeFaces` + `edgeSplitsA`/`B` and scale-invariant cross-product barycentrics with exact source edge provenance, passing **8/8** `Unite(Cube, Sphere) - Cylinder` combos (`res=12..32` × `fast=true/false`, `trusted=1, topo=1, ambig=0, wt=1, bnd=0, nonMan=0`). Excluded explicit generator parent/ancestors (`C-141`), evaluated dirty CAD generators before `scene.convert` bake (`C-142`), emitted canonical 32-hex GUID strings in `animation.sampleTransforms` (`C-146`), and fixed `FrameSceneControl` idempotent `syncSlotNav` and `makeDefaultConfig()` reset (`C-139`, `C-140`).
- **`O(1)` Mesh-Slot Ownership & History Lease Indexes (`2b181aa`):** Added canonical `SceneStore::isMeshSlotShared` and `isMeshSlotReferencedAnywhere` backed by exact incremental `liveMeshRefCounts_` and copy-safe `historyMeshRefs_` (inline single-GUID fast path), deleting **8 duplicated inline `O(N)+O(H)` scans** across `scene_evaluation.cpp`, `scene_hierarchy.cpp`, `scene_properties.cpp`, and `frame_ai_internal.hpp`. Isolated benchmark at 50k owners / 45k history ops (`dba8a89 -> 2b181aa`): `isMeshSlotReferencedInHistory` `481.2 -> 0.0 us` (`p95 1757.0 -> 0.1 us`), `assignMaskedMaterialWithUndo` `770.7 -> 4.3 us` (**179×** med / **108×** p95), `scene.update` crease `1456.0 -> 543.7 us` (**2.7×**), `evaluateCadGenerators(1)` `1166.0 -> 479.1 us` (**2.4×**), `evaluateCadGenerators(20)` `11189.0 -> 3606.8 us` (**3.1×**); `undo`/`redo`/`rollback` `0.6->0.5` / `0.6->0.6` / `1.0->0.8 us`; peak RSS `+0.0` / `+0.4` / `+3.2 MB` at 1k / 10k / 50k owners.

### Verification

The measured build (`cf62b4503da8538b02dbfd8d60e4965bea47c0a3`, version `2026 25 dec 20:45`, core `c95c719c22619489bb435f3f90efd852140c12c9ba1ef7f80eca9f99904b46ea`) passed all **44 native CPU suites (`509,111` assertions, `0` failures, `0` new compiler warnings)**, `native-shared.mjs` (**2,821 checks**), `syntax.mjs` (16), `wasm-contract-matrix.mjs` (226), `wasm-web-accel.mjs` (33), `web-sync-contract.mjs`, `hash-cpu.mjs` (174), `hash-browser.mjs --headless --only=wasmPwaBrowser` (7), `pro-w3c-html-core-contracts.mjs` (106), `performance-cpu.mjs` (344), `runtime-pair.mjs`, `command-contract.mjs`, `standalone-editor.mjs` (Web + EXE Players), `ungroup-trace.mjs`, both isolated `document-hub.mjs` runs, `runtime-pair.mjs --inventory-only`, `document-hash.mjs`, `test_inventory.py` (12/12), `tools/inventory/report.py --check` (`shared: 51`, `shadowed: 31`, `sameCode: true`, `sameWasm: true`, `problems: []`), `pwa_state_audit_wave21.mjs` (4/4), and Role C C++ audit suites (`c34`, `c51`, `c60`, `c61`, `c63`, `c65`, `c70`, `c71` on `2b181aa`; `c17`, `c28`, `c62`, `c64`, `c66`, `c69` + `c67` C67-01/02/04 & 7/7 C67-03 behavioral flags on `dba8a89`).

| Artifact | Change from U3l in bytes | Change in gzip 9 |
| --- | ---: | ---: |
| Hosted HTML | +475 | +81 |
| Service worker | 0 | 0 |
| WASM | +5,700 | +1,258 |
| Packaged EXE | +89,272 | +42,947 |
| Standalone editor HTML | +1,784 | +1,253 |

WASM exports remain at 237 (`0` delta; Brotli-11 `+1,670` bytes).

## U3l Security, overflow, Morph/UV, Cloner cycle and Linux CI `shared.native` parity

[Measured pair](https://github.com/mozg4D/frame/tree/a57d370c4b39f3456e0af8e971142e1642fa4180) · [Evidence](evidence/U3l.json)

Across 4 commits on top of `U3k` (`cdb43c9 -> a57d370`), both editors closed the sole U3k Linux GCC CI `shared.native` failure and all 10 post-U3k independent audit findings across Waves 52–55 and PWA Wave 15 (`C-124..C-133`):

- **Companion Asset Path-Traversal Security (`C-129`, `C62-04`, `C63-05`):** Added shared `frame::resolveSafeRelativePath` in `native/src/core/utf8_path.hpp` rejecting NUL bytes, absolute Unix/UNC paths, Windows drive-prefixed paths, `..` components, and symlinks resolving outside the companion base directory; enforced across `.gltf` `readGltfRelativeUri` (`gltf_io.cpp`), `.obj` `mtllib`, and `.mtl` `map_*` (`mesh_io.cpp`).
- **Overflow Preflight & Finiteness Parity (`C-126`, `C-127`, `C-131`):** Extended `SceneFrame::finite()` to validate `packedMm()` when `metreAxes_` is non-zero and guarded `SceneControlProgram` transform writes (`scene_programs.cpp`) so `1e306` metre inputs leave transforms, HASH export, and Redo intact; added full finiteness preflight to PWA `index.html::rescaleScene` before mutating pivots, frames, or Undo (`PWA-W15-01`, bringing all 20/20 PWA suites green); and validated finite Float32-range coordinates across `morph.edit` `deltas`, `regions`, `groups`, and weights before mutating `MorphTag` or committing Undo.
- **Canonical `uv.unwrap`, Polygon Morph/UV Remap & `mesh.edit` Modelling Adaptation (`shared.native`, `C-124`, `C-132`, `C-133`):** Restored canonical `'atlas'` and `'grid'` methods (plus explicit `axis` routing) in `uv.unwrap`, making `native-shared.mjs` 2,821/2,821 (439/439 cases) and Linux GCC CI 69/69 stages green. Remapped polygon `MorphTag` (`restPositions`, `restIndices`, pose deltas, `polygonLogicalAliases`) with atomic Undo/Redo across vertex-splitting `uv.set({triangles})` and `uv.unwrap` edits (`C-132`). Guarded `mesh.edit` against non-`Mesh` owners and `MorphMode::Solve`/`Edit` while preserving canonical `MorphMode::Modelling` adaptation via `adaptPolygonReference` with atomic Undo (`C-124`, verified against live PWA/EXE `runtime-pair.mjs` Phase 5a). Hardened `morph.importSkeleton` to reject missing/empty URLs and non-editable targets and guarded `tag.set` target kinds and curvature modes (`C-133`).
- **Cloner Cycle Graph, Direct Palette Undo & Canonical 32-Hex GUIDs (`C-125`, `C-128`, `C-130`):** Extended `SceneStore::isInstanceLinkValid` and `wouldReparentCreateInstanceCycle` to follow both `Instance::sourceGuid` and `Cloner::targetGuid` edges and preflighted Cloner Surface `object` targets in `scene.update` (rejecting self, child, ancestor, and 2-hop cycles); preserved direct multi-material palettes on Undo/Redo and bumped `meshPaletteRevision` in `material.surfaces`; and emitted canonical 32-hex GUID strings in `plugins.create`, `instance.files`, and `diagnostics.softSelection`.

### Verification

The measured build (`a57d370c4b39f3456e0af8e971142e1642fa4180`, version `2026 25 dec 18:45`, core `1f474686c7cf18317c20d7c8cc81b71408faa56ba181695eb9aacda776e502bb`) passed all **44 native CPU suites (`509,068` assertions, `0` failures)**, `native-shared.mjs` (**2,821 checks**, 439/439 cases), `syntax.mjs` (16), `wasm-contract-matrix.mjs` (226), `wasm-web-accel.mjs` (33), `web-sync-contract.mjs`, `hash-cpu.mjs` (174), `hash-browser.mjs --headless --only=wasmPwaBrowser` (7), `pro-w3c-html-core-contracts.mjs` (106), `performance-cpu.mjs` (344), `runtime-pair.mjs`, `command-contract.mjs`, `standalone-editor.mjs` (Web + EXE Players), `ungroup-trace.mjs`, both isolated `document-hub.mjs` runs, `document-hash.mjs`, `test_inventory.py` (12/12), `tools/inventory/report.py --check` (`shared: 51`, `shadowed: 31`, `sameCode: true`, `sameWasm: true`, `problems: []`), `pwa_state_audit_wave15.mjs` (4/4), and Role C Waves 52–55 (`c61` 6/6, `c62` 5/5, `c63` 6/6, `c60` C60-02..07 + canonical Modelling-mode `C60-01`).

| Artifact | Change from U3k in bytes | Change in gzip 9 |
| --- | ---: | ---: |
| Hosted HTML | +181 | +38 |
| Service worker | 0 | 0 |
| WASM | +335 | +80 |
| Packaged EXE | +15,508 | +8,488 |
| Standalone editor HTML | +160 | +290 |

WASM exports remain at 237 (`0` delta; Brotli-11 `-119` bytes).

## U3k Plant Paste Undo, deep-hierarchy, HASH interop, COW and Linux CI hardening

[Measured pair](https://github.com/mozg4D/frame/tree/63b62bf7193a771a3db8bf2c26c186a2cbc4384f) · [Evidence](evidence/U3k.json)

Across 5 commits on top of `U3j` (`d44a252 -> 63b62bf`), both editors closed all 15 post-U3j independent audit findings across Waves 45–50 (`C-108..C-122`), Wave 51 Fuzzer V7 (`C59-01`, `C59-03`, `seed-28`), and both Linux GCC CI failures observed on `d44a252`:

- **Plant Paste Undo & Material Palette Remapping (`C-114`, `C-119`, `C-120`, `C59-01`, `C59-03`):** Prevented `applyHistoryEntry` from auto-pruning Plant materials already owned by a `HistoryMaterialOp{isAdd=true}` in the same `HistoryEntry`, and attached shared lazily-pruned Plant materials to the earliest forward `HistoryEntityCreateOp` so multi-Plant Paste -> Undo -> Redo restores both Oaks cleanly without deadlocking. Preserved direct `materialPalette`/`triMaterialIds` on Undo and bumped `meshPaletteRevision_`/`materialRevision_`/`fullGpuUploadPending_` in `material.assign`/`material.remove`. Remapped all COW/rebuilt mesh palettes by material UID across Undo/Redo in `deleteMaterialsBatchWithUndo`, `cleanupAndDeduplicateMaterialsWithUndo`, and `deleteEntitiesWithUndo`.
- **Deep Hierarchy Stack Safety (`C-116`):** Replaced recursive DFS/chain traversals with explicit O(1)-stack iterative loops in `duplicateEntities`, `subtreeOf`, `deleteEntitiesWithUndo`, `SceneClipboard::copySelected`, `hash_codec::importHashToSceneImpl` (`calcDepth`), and `morph_math::computeWorld` — eliminating `0xC00000FD` stack overflow at 1,200+ nested levels.
- **HASH Interop, Security & Tag/Ref Integrity (`C-108`, `C-109`, `C-110`, `C-115`, `C-117`, `C55-04`):** Replaced nondeterministic HASH Target/Instance cycle breaking with a deterministic incremental detach-and-reattach pass preserving all unrelated valid Targets (`40/40`); unified `retainedTagUid` onto `claimTag`/`makeUniqueTagUid` across all exported tag kinds; matched PWA `FrameHash.index` chunking rules (disabling `kFlagChunked` on `RecordType::Text`/`Value` >1.5 MiB so PWA opens large native `.hash` files cleanly), validated chunk `bFlags` & table bounds BEFORE allocating `rawLen`, and bounded `K::all` decoding to `rows.size * 3 * 16`; preserved parent-inherited materials on promoted roots in `scene.saveAs({ids})`; and properly JSON-escaped/unescaped `AuthorRecord::refsJson` across `HASH -> Duplicate -> HASH`.
- **COW Leases, Bake Precedence & Validation (`C-111`, `C-112`, `C-113`, `C-118`, `C-121`, `C-122`):** Checked `isMeshSlotReferencedInHistory` in `ensureUniqueMeshSlot`, `enterMorphEditSession`, `isMeshSlotSharedInStore`, and (excluding custom self-leases) `isMeshSlotShared`; isolated shared `meshIndex` slots across `convertMeshEntityToSplinePatchInPlace` and `bakeQuadPatchTagToSplinePatchWithUndo` Undo/Redo; enforced owner material override precedence and masked face-tag clearing on `Instance`/`Cloner`/`Symmetry` `bakeGeneratorToEntities`; preflighted finite frames and froze group pivots in `rescaleSelectedOrScene`; rejected inverted Tube `innerDiameter >= outerDiameter` in `scene.create`/`scene.update`, unknown `uv.unwrap` methods, and empty `MorphTag::uid` in `ensureMorphTag`.
- **Linux GCC CI Cross-Platform Parity (`B-13`, `B-19`):** Added 1-step double-double iterative refinement of the inverse column in `editor::placePosition` so rotated `2^54` cancellation stays exact (`0.0 mm` error) across both MSVC UCRT and glibc/V8 `cos`/`sin`; guarded `objectLocal` in `index.html::rescaleScene` for isolated JS contract harnesses (`pro-w3c-html-core-contracts` 106/106, `performance-cpu` 344/344).

### Verification

The measured build (`63b62bf7193a771a3db8bf2c26c186a2cbc4384f`, version `2026 25 dec 17:45`, core `c45c70da87a375f70720b7625af85319238624dc57cc6d7ab63a7f829cd31fe2`) passed all **44 native CPU suites (`509,061` assertions, `0` failures)**, `syntax.mjs` (16), `wasm-contract-matrix.mjs` (226), `wasm-web-accel.mjs` (33), `web-sync-contract.mjs`, `hash-cpu.mjs` (174), `hash-browser.mjs --headless --only=wasmPwaBrowser` (7), `pro-w3c-html-core-contracts.mjs` (106), `performance-cpu.mjs` (344), `runtime-pair.mjs`, `command-contract.mjs`, `standalone-editor.mjs` (Web + EXE Players), `ungroup-trace.mjs`, both isolated `document-hub.mjs` runs, `test_inventory.py` (12/12), `tools/inventory/report.py --check` (`shared: 51`, `shadowed: 31`, `sameCode: true`, `sameWasm: true`, `problems: []`), and all Role C Waves 45–51 suites (`c53` 6/6, `c54` 7/7, `pwa_c54_07_interop_check` PASS, `c55` C55-01..04/06/07 + C-116 1200-level full pass, `c56` 7/7, `c57` 6/6, `c58` 6/6, `c59 --strict-all` 4/4 incl. 30/30 Fuzzer V7 = 4,500 rich-subsystem ops + periodic HASH round-trip).

| Artifact | Change from U3j in bytes | Change in gzip 9 |
| --- | ---: | ---: |
| Hosted HTML | +185 | +45 |
| Service worker | 0 | 0 |
| WASM | +1,939 | +636 |
| Packaged EXE | +21,395 | +8,886 |
| Standalone editor HTML | +908 | +437 |

WASM exports remain at 237 (`0` delta; Brotli-11 `+772` bytes).

## U3j CI, shared-mesh COW, WASM Morph, ParamSpline and HASH hardening

[Measured pair](https://github.com/mozg4D/frame/tree/ef4b083a81158b090877c18ac63fdb64f3ad4421) · [Evidence](evidence/U3j.json)

Across 4 commits on top of `U3i` (`4a8107b -> ef4b083`), both editors closed all 14 post-U3i independent audit findings across Waves 37–43 (`C-88`, `C-93..C-103`, `C50-02`, `C51-01`, `C51-06`) and restored clean Linux GCC CI:

- **Linux GCC CI & portable headers (`C-88`):** Added explicit `#include <cstring>` to `animation.cpp`, `frame_ai_values.cpp`, `viewport_bounds.cpp`, and `main.cpp`.
- **Shared-mesh COW & Tag/Asset isolation (`C-94`, `C-95`, `C-96`, `C-99`, `C51-06`):** Added `ensureUniqueMeshSlot` COW isolation before in-place mutations in `scene_evaluation.cpp` (`MorphTag` Pass 0, `enterMorphEditSession`, `pendingMeshSourceRestores_`, `CurvatureTag` Pass 3, `QuadPatchTag` Pass 4) and `StockAsset` Human `scene.update` + safe Undo/Redo rebind (`frame_ai_tools.cpp`). Preserved authored UVs across `ParamSolid` `evaluateCadGenerators` rebuilds.
- **Shared WASM+EXE Morph accuracy & session integrity (`C-97`, `C-98`):** Fixed `morph_math::capturePoseKey` so multi-component rigid keys anchor frames strictly on stationary controls (eliminating the `12.22 mm` cross-component drift in both `wasm/frame-core.wasm` and `Frame.exe` -> `0.000 mm` error across Linear, Arc, and Spline). Fixed `morph.edit` so `working.editSession` preserves the exited session after `exitMorphEditSession`.
- **HASH security, localization & tag UIDs (`C-100`, `C50-02`, `C51-01`):** Guarded `FrameValue::asNumber` with `std::isfinite`, sanitized imported `MorphPose` ranges/weights without clamping valid finite weights, skipped non-finite animation keyframes, broke cyclic `Instance`/`Target` links on `.hash` open and merge, deduplicated exported `retainedTagUid` values so duplicate `K::faces` records cannot be emitted, and copied `QuadPatchTag` during `FileInstanceManager::localizeFileInstance`.
- **Gizmo `ParamSpline` preservation, strict parsers & copy-safe Undo (`C-93`, `C-101`, `C-102`, `C-103`):** Added `SceneStore::restoreSplineDataNoUndo` and preserved `EntityKind::ParamSpline` + `ParamSplineDesc` across `TransformGizmo` and `main.cpp` spline drag Escape/cancel and Undo/Redo. Made `parseFlatNumbers` strictly reject non-JSON garbage strings, validated `uv.transform` translate/scale and `mesh.replace` editable-polygon-without-Morph preconditions, and converted the last 5 raw `[&scene]` editor undo closures (`command_bus.cpp`, `frame_ai_collaboration.cpp`, `frame_ai_editing.cpp`, `frame_ai_views.cpp`, `transform_gizmo.cpp`, plus `makeRestoreCompSel`) to `SceneStore& self`.

### Verification

The measured build (`ef4b083a81158b090877c18ac63fdb64f3ad4421`, version `2026 25 dec 16:37`, core `2a260e0a61be58ae7c0be036e526b27d7e95fcccd1e09c7e98835b72adfa542f`) passed all **44 native CPU suites (`509,042` assertions, `0` failures)**, `syntax.mjs` (16), `wasm-contract-matrix.mjs` (226), `wasm-web-accel.mjs` (33), `web-sync-contract.mjs`, `hash-cpu.mjs` (174), `hash-browser.mjs --headless --only=wasmPwaBrowser` (7), `runtime-pair.mjs`, `command-contract.mjs`, `standalone-editor.mjs` (Web + EXE Players), `ungroup-trace.mjs`, both isolated `document-hub.mjs` runs, `test_inventory.py` (12/12), `tools/inventory/report.py --check` (`shared: 51`, `shadowed: 31`, `sameCode: true`, `sameWasm: true`, `problems: []`), and all Role C Waves 37–43 suites (`c41`, `c45`–`c51` -> 49/49 PASS, including 25/25 Fuzzer V6 = 3,000 ops + periodic HASH round-trip, and PWA Waves 11–12 8/8 PASS + Wave 10 real WASM `endpoints=true`).

| Artifact | Change from U3i in bytes | Change in gzip 9 |
| --- | ---: | ---: |
| Hosted HTML | 0 | -1 |
| Service worker | 0 | 0 |
| WASM | +2,195 | +594 |
| Packaged EXE | +14,998 | +9,541 |
| Standalone editor HTML | +788 | +998 |

## U3i State, history, math, HASH, Cloner/LCA and kernel hardening

[Measured pair](https://github.com/mozg4D/frame/tree/28ccc491797f9ed9e1335dc718f13d15a5ccb709) · [Evidence](evidence/U3i.json)

Across 23 commits on top of `U3h` (`f67f29c -> 28ccc49`), both editors were hardened against all 8 Critical crash, Undo-deadlock, and data-loss defects plus 80+ High/Medium independent geometry and state audit findings across memory safety, history atomicity, material/UV/morph COW isolation, bidirectional binary HASH interchange, Euler/coordinate/Rescale parity, Cloner/LCA relative frames, engineering kernels, SceneControl, and EXE Player overlays.

### Summary of hardened areas

- **History, memory safety & transactions:** Replaced raw `[this]`/`[&scene]` `HistoryCustomOp` lambdas with `SceneStore& self` (`sceneUndoFn`/`sceneRedoFn`) across scene, I/O, and editor paths (eliminating stack UAF crashes on PLY/VTK/SVG merge Undo). Added eviction-proof monotonic `UndoMark` coalescing across all 19 callers, protected the most-recent undone Redo entry on both Native (`transferHistory`) and PWA (`frameTrimUIUndo`), hardened `HistoryMaterialOp` GUID lookup (no fallback clobber on vanished external materials), prevented non-Undo SceneControl from wiping Redo, preserved `ParamSpline` kind/desc across `spline.replace` Undo/Redo, and preserved per-entity manual animation overrides across unrelated keys and Redo.
- **Materials, UVs, Morph, Plants, Clipboard & Localize:** Keyed material deduplication/deletion/UI tag Undo and `frame_ai_materials` Undo/Redo by stable `Guid128`, added COW `meshIndex` cloning + `meshLeases` across all shared-mesh mutators (`material.assign`/`remove`/`surfaces`, direct UI material tag mutators, `uv.*`, `transform.set`, `scene.update` crease angle), fixed `SceneClipboard::paste` Plant material remapping / texture Undo cleanup / root `AuthorData` restoration, enforced unique `MaterialFaceTag::tagUid` & `MorphTag::uid` across duplicate/paste/localize/make-editable/self-merge, preserved `NamedSurfaceDef`s & `opaqueObjectParams` on `FileInstance` localization, enforced Camera mutual-exclusivity everywhere, staged `morph.edit` atomically with no-op Redo preservation, and added Undo for `morph.importSkeleton`.
- **HASH, File I/O, Collaboration & Overlay:** Fixed bidirectional 3-tuple `"mat:<guid>"` material animations, empty polygon meshes, non-default generator `creaseAngle`, Extrude `"fillet"` persistence, `SceneControlProgram` formulas, UTF-16 tag-12 surrogates, chunked/duplicate-`K::all` validation, `AuthorData::refsJson` export/import & GUID remapping, non-HASH open/save protection (preventing `.stl`/CAD overwrite with binary HASH), bounded `exportHandles` (`kMaxExportHandles=16`), strict `expectedRevision: 0` CAS on legacy `authorData.replace`/`fields.write`, strict JSON validation in `material.create`/`spline.lineCut`/`spline.replace`, and content-hash validation in `extractOverlayEntries`.
- **Geometry, Coordinates, Cloner/LCA & Engineering Kernels:** Aligned `Mat4d::trs`/`extractEulerXYZ` to `Rx*Ry*Rz` (`B-12`), hardened `placePosition`/`FM.inv`/`applyStretchAbout`/`polarDecomposeBasis`, decoupled `minimumScaleSize`/`TransformGizmo` floor from world-origin distance (`B-18`), implemented exact parent-canceling local `rescaleScene`/`rescaleSelectedOrScene` (`B-19`), aligned sheared Camera viewport parity (`B-15`) and Cloner parent policy across `AnimationSystem` & `scene.connect`, added exact Cloner pivot cancellation (`B-10`) & LCA `objectRelativeFrame` across Instance/Nested Instance/Cloner/SplinePatch/Boolean/Unite (`B-11`), fixed `clearance_kernel.cpp` scale-invariant swept-prism BVH CCD (`<= 3.2e-7 mm` at `0.1°`, `B-20`), fixed 3D skew/vertical/quarter-twist/Möbius routing in `belt_routing.cpp` (`B-21`), unified `morph_math.cpp::bezierTime` with `anim::solveBezierTime` (`B-22`), and allowed simultaneous Target reparent + reference swap in `updateTargetPlacement`.

### Verification

The measured build (`28ccc491797f9ed9e1335dc718f13d15a5ccb709`, version `2026 25 dec 15:35`, core `7a29052ea3e5b30115d57ad60e19b507602270dae7f06525231fc0253400b4e9`) passed all **44 native CPU suites (`509,015` assertions, `0` failures)**, `syntax.mjs` (16 checks), `wasm-contract-matrix.mjs` (226 checks), `wasm-web-accel.mjs` (33 checks), `web-sync-contract.mjs`, `hash-cpu.mjs` (174 checks), `hash-browser.mjs --headless --only=wasmPwaBrowser` (7 checks), `runtime-pair.mjs`, `command-contract.mjs`, `standalone-editor.mjs` (both Web & EXE isolated Players), `ungroup-trace.mjs`, both isolated `document-hub.mjs` runs (release + `--trace-input`), `test_inventory.py` (12/12), and `tools/inventory/report.py --check` (`shared: 51`, `shadowed: 31`, `sameCode: true`, `sameWasm: true`, `problems: []`). Independent audits verified 44/46 Role C C++ suites (the only 2 non-zero cases are intentional `sliceMeshWithPlane` cap `srcFace = -1` in `C28-08` and a `"worldPos"` vs `"pos"` parser key mismatch in `C36-01`), 3/3 UAF vectors, 10/10 PWA JS suites (51/51), 5/5 valid PWA `FrameHash` interop fixtures (+ 2/2 corrupt rejections), Fuzzers V2–V5 (22,960+ stateful ops, 0 violations), and Role B geometry harnesses. Hardware checks ran on RTX 2080 Ti at DPR 1 with DX12 and WebGPU; full browser suite, DPR 2, other plugins, physical Windows input, interactive WebView2, dedicated U3i timing rounds, and broad manual acceptance remain skipped.

| Artifact | Change from U3h in bytes | Change in gzip 9 |
| --- | ---: | ---: |
| Hosted HTML | +1,191 | +399 |
| Service worker | 0 | 0 |
| WASM | +10,594 | +5,173 |
| EXE | +251,095 | +115,311 |
| Standalone editor | +7,431 | +5,138 |

WASM exports remain at 237 (`0` delta; Brotli-11 `+5,240` bytes). EXE size reflects the hardened C++23 core, GUID-safe history snapshots, COW/lease isolation, and new regression coverage compiled across desktop subsystems.

## U3h Point projection and handler consolidation

[Measured pair](https://github.com/mozg4D/frame/tree/147eb43bd66c5acac0913ac622e5b0f7adf965f7) · [Test parse fix](https://github.com/mozg4D/frame/tree/79e9d93deb5077777a0221a30c1ea80577e349b8) · [Evidence](evidence/U3h.json) · [Point projection contract](../tests/document-hierarchy.mjs) · [Previous 40 captured projections](evidence/U3g.json#nextCase)

Desktop `view.project` previously had two registrations (`native/src/editor/frame_ai_views.cpp` shadowed by `native/src/app_frame/main.cpp`), both converting millimetre points to metres before multiplying by the world transform and back by `1000` for the JSON response (corrupting 13 of 20 EXE points, e.g., `36 -> 36.00000000000001` and `2⁵⁴ − 2 -> 2⁵⁴ − 4`). In addition, `ViewportCamera::projectWorldToScreen` used Float32 basis/FOV and clipped orthographic depths past 1–3 km, `World - Eye` in metres lost `0.1433 px` at `2⁵⁰` mm, `ViewportCamera::extractFrustumPlanes` emitted `{0, 1, 0, 1e9}` for the Infinite Reverse-Z far plane, CPU bridge `view.set({camera})` dropped the three orthographic views' centers/half-heights, and PWA `view.project` returned inverted negative-depth screen points behind the eye and lost `authoredPerspective` on floating-origin rebase.

### Single Float64 millimetre projection core and handler

[`frame::projectPointMm`](src/core/pure_math.cpp) transforms optional packed 12-double local-to-world frames and subtracts `worldMm − eyeOrOriginMm` directly in Float64 millimetres across Perspective and all three Orthographic views, rejecting at-eye/behind-eye perspective points with a scale-aware eye-plane guard (`max(1e−9, 64ε·|rel|)`) while leaving `+0.005` mm in front visible and keeping orthographic points unclipped when `clipOrthoDepth=false`.

- **Desktop:** Removed the shadowed `view.project` registration in [`main.cpp`](src/app_frame/main.cpp) (`shadowed: 32 -> 31`). The sole handler in [`frame_ai_views.cpp`](src/editor/frame_ai_views.cpp) validates finite `point` and alive `id`, reuses the host `JobSystem` when transforms are dirty (no per-call thread spawn), reads `scene.worldFrames()[slot].packedMm()`, and calls [`ViewportCamera::projectWorldMmToScreen`](src/scene/viewport_camera.cpp). `ViewportCamera` now keeps Float64 `fovYRad_`, exact millimetre orthographic parameters (`applyHashOrthoView`), and `{0, 0, 0, 1}` for the Infinite Reverse-Z far plane. Desktop `activeViewportForApi` unifies active pane/Quad View/detached window state across `hostViewport.getActive` and `diagnostics.pixels`; CPU bridge `FrameAiSessionState` retains all four `viewCams[4]`.
- **Browser:** `view.project` routes through `FrameWasmCore.projectPoint` -> `frame_wasm_project_point_v1` -> `frame::projectPointMm`, passing exact `authoredPerspective` eye in Perspective and canonical orthographic axes in Top/Right/Front, returning `{ point, screen, visible }` (`screen: null, visible: false` at/behind eye; keeping page-CSS `rect.left/top` offsets for Playwright/UI callers while Desktop returns viewport-local `[0..vw, 0..vh]` matching `viewport: [vw, vh]`). `rebaseFloatingOrigin` now preserves `authoredPerspective` relative to the new sector center.

### Verification

The measured build (`147eb43bd66c5acac0913ac622e5b0f7adf965f7`, version `2026 25 dec 06:45`, core `0dcbc25a2bf493ade7234d55668254beadf6325918f70a45d6e8b547c0788733`; follow-up test commit `79e9d93deb5077777a0221a30c1ea80577e349b8` parsing exact Float64 coordinates in `QaParityAndRegressions` with zero binary delta) passed all seven native CPU suites (3,613 assertions incl. `QaParityAndRegressions` 69/69), syntax (16 checks), WASM contract matrix (226 checks incl. `frame_wasm_project_point_v1` pointer/alignment/OOB/NaN bounds), `wasm-web-accel.mjs`, `web-sync-contract.mjs`, HASH CPU/browser and bidirectional cross-save, standalone editor/Player checks, 12/12 inventory unit tests (`shared: 51`, `shadowed: 31`, `sameCode: true`, `sameWasm: true`, `problems: []`), and isolated release and traced Hub runs (`pointProjection: 40`, `targetOrigin: 35`, `cameraHorizon: 25`, `targetDeletion: 42` per host; private traces `projectCalls: {pwa: 55, native: 55}`). Re-capturing `u3h-project.mjs current` reduced drifted points from **13/20 EXE to 0/40**. An independent 100-digit Decimal oracle (`run_u3h_b5.py`, 43 cases covering Stage 1 exact mm, all 4 views, eye boundaries `0.005/0/−10` mm, ortho `±3001` km, `2⁵⁰` mm floating origin, 1000 km Float64 basis, and B-17 far plane) passed with `max_4view_rel_err = 3.152 × 10⁻¹⁶`, `max_2p50_err = 1.137 × 10⁻¹³ px` (down from `0.1433 px`), `max_1000km_err = 1.608 × 10⁻¹³ px`, and `far_plane = [0, 0, 0, 1]`. Hardware checks ran on RTX 2080 Ti at DPR 1 with DX12 and WebGPU; physical Windows input, interactive WebView2, DPR 2, full suites and broad manual acceptance remain skipped.

### Projection and control timings

Pooled elapsed milliseconds (`tests/document-timings.mjs --project` and `--origin`, 80 warm samples per host across both build orders):

| Host | Call | f0c7990 median | U3g median | U3h median | U3g p95 | U3h p95 |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Browser | World point (`project`) | 0.7455 | 0.6536 | 0.6911 | 0.8856 | 0.9725 |
| Browser | Distant local (`distant`) | 0.7601 | 0.6576 | 0.6661 | 0.8639 | 0.8872 |
| Browser | Sheared local (`sheared`) | 0.7453 | 0.6666 | 0.6956 | 0.7804 | 0.9339 |
| EXE | World point (`project`) | 0.0649 | 0.0500 | 0.0536 | 0.0736 | 0.0950 |
| EXE | Distant local (`distant`) | 0.0637 | 0.0499 | 0.0528 | 0.0722 | 0.0841 |
| EXE | Sheared local (`sheared`) | 0.0639 | 0.0509 | 0.0572 | 0.0661 | 0.0809 |
| Browser | Aim distant Target (`origin`) | 15.949 | 15.827 | 14.878 | 20.014 | 19.994 |
| Browser | Undo `origin` | 9.764 | 10.478 | 10.611 | 14.381 | 14.504 |
| Browser | Redo `origin` | 10.447 | 10.749 | 11.131 | 19.773 | 20.273 |
| EXE | Aim distant Target (`origin`) | 0.0861 | 0.1085 | 0.1145 | 0.1769 | 0.1683 |
| EXE | Undo `origin` | 0.2321 | 0.2073 | 0.2228 | 0.3474 | 0.3792 |
| EXE | Redo `origin` | 0.2266 | 0.2075 | 0.2286 | 0.3058 | 0.3716 |

`project` raised 7 small review signals retained in [`U3h.json`](evidence/U3h.json): adding the shared WASM crossing and Float64 full-precision formatting shifted medians by `+0.01–0.04 ms` on Browser (`0.654 -> 0.691 ms`, still faster than `f0c7990`'s `0.745 ms`) and `+0.003–0.006 ms` on EXE (`0.050 -> 0.054 ms`, still faster than `f0c7990`'s `0.065 ms`; `std::ostringstream` with 17-digit `max_digits10` replaced `snprintf` `%.6f`). `origin` raised 2 small review signals (`web.undo.median` `+0.11 ms` while `web.origin.median` improved `15.83 -> 14.88 ms`; `desktop.origin.median` `0.1139 -> 0.1141 ms` while `desktop.origin.p95` improved `0.1769 -> 0.1683 ms`).

| Artifact | Change from U3g in bytes | Change in gzip 9 |
| --- | ---: | ---: |
| Hosted HTML | +3,567 | +1,026 |
| Service worker | 0 | +1 |
| WASM | +2,600 | +1,139 |
| EXE | +10,463 | +3,850 |
| Standalone editor | +2,888 | +2,831 |

WASM exports increased by `+1` (`236 -> 237`, adding `frame_wasm_project_point_v1`; Brotli-11 shrank `−112` bytes). Desktop `.text` grew by 8,704 bytes, `.data` shrank by 512 bytes, `.pdata` grew by 512 bytes, and the overlay grew by 1,759 bytes.

## U3g Fixed pivots under rotation

[Measured pair](https://github.com/mozg4D/frame/tree/bef3cdb21079c03de447c4791efc1a3ee4629bde) · [Test tolerance fix](https://github.com/mozg4D/frame/tree/fe363c527551cf3ef01a92cd5ebbb6fb0eeb07bb) · [Evidence](evidence/U3g.json) · [Fixed-pivot contract](../tests/document-hierarchy.mjs) · [Previous 70 captured origins](evidence/U3f.json#nextCase)

Aiming a Target or leveling a camera used to wrap the world rotation in `T(pivotPos) * R * T(-pivotPos) * world`. At `X = 2⁵⁴`, `Y = 42.25`, `Z = 35.125`, subtracting and re-adding the large world origin shifted the evaluated translation by `[−2, −0.25, 0]` mm on both hosts even with a zero pivot (30 of 70 captured origins drifted). In addition, computing the aiming vector as `goal − ownerPivotW.translationVec()` lost off-center pivots smaller than the local ULP at `2⁵⁴`, and raw `length()`/`normalize()` overflowed or underflowed on extreme magnitudes (`1e±200`, `1e−160`) or spun a degenerate zero-X column.

### Preserving pivots directly in local offset form

[`frame::preservePivotTranslation`](src/core/pure_math.cpp) sets the translation directly to `t + (A − B) p` from the original affine frame `(A, t)` and rotated linear basis `B`, copying `t` bit-exact when `p == 0`. Both [`frame::orientTargetWorldFrame`](src/core/pure_math.cpp) and [`frame::editor::freezeTargetLocal`](src/editor/parent_edit.cpp) now share `preservePivotTranslation`. `orientTargetWorldFrame` zeroes translation before applying the linear aiming and camera-leveling rotations, forms the aiming vector without world-origin cancellation as `(goal − world.translationVec()) − world.transformVector(pivot)`, and normalizes `toAim`, `curX`, and fallback axes through scale-normalized `safeUnit` so `1e200`, `1e−160`, and zero-X inputs remain exact and finite.

### Verification

The measured build (`bef3cdb21079c03de447c4791efc1a3ee4629bde`, version `2026 25 dec 06:00`, core `865fbd83708bd92848e3bc62936fe5485e8f59fdc24b2c92f791b95ba98dacbd`; follow-up test commit `fe363c527551cf3ef01a92cd5ebbb6fb0eeb07bb` fixing the relative `1e188` tolerance on the `1e200` X-column check in `SharedPwaCore` and adding the same check to `tests/wasm-web-accel.mjs` with zero shipping binary delta) passed all six native CPU suites (3,544 assertions), syntax (16 checks), WASM contract matrix (225 checks), `wasm-web-accel.mjs`, HASH CPU/browser and bidirectional cross-save, standalone editor/Player checks, 11 inventory unit tests (`shared: 50`, `sameCode: true`, `sameWasm: true`, `problems: []`), and isolated release and traced Hub sessions (`targetOrigin: 35`, `cameraHorizon: 25`, `targetDeletion: 42`, `targetDependencies: 33` per host; private traces `originCalls: {pwa: 93, native: 28}`). Re-capturing the 70 origin states reduced drifted origins from **30/70 to 0/70** (`world[12..14] === local[9..11] === projection` on all 70 rows). An independent 100-digit decimal oracle and randomized fuzzer (Role B: 1,296 grid cases + 600 `orient` + 200 `freeze` trials covering `2⁵⁴`, sub-ULP pivots, `1e200`, `1e−160`, zero-X, shear, mirrors, antiparallel/coincident goals, and camera leveling) passed with **0** failures. Hardware checks ran on RTX 2080 Ti at DPR 1 with DX12 and WebGPU; physical Windows input, interactive WebView2, DPR 2, full suites and broad manual acceptance remain skipped.

### Evaluation and replay time

Direct WASM export microbenchmarks (`24` rounds × `30,000` calls, `6` warmup rounds, `0 B` linear memory growth at `16,777,216 B`) are 11.8–20.9% faster than U3f across all three paths:

| Export path | f0c7990 median (ns) | U3f median (ns) | U3g median (ns) | U3f p95 (ns) | U3g p95 (ns) |
| --- | ---: | ---: | ---: | ---: | ---: |
| `freeCamera` | 210.465 | 228.472 | 200.343 | 263.833 | 211.740 |
| `target` | 135.488 | 141.909 | 112.283 | 151.147 | 131.873 |
| `offsetCamera` | 313.555 | 327.042 | 288.607 | 346.213 | 309.943 |

End-to-end pooled timings (`tests/document-timings.mjs --origin`, `--horizon`, `--freeze`, 80 warm samples per host across both build orders, elapsed ms including host bridge):

| Host | Call | f0c7990 median | U3f median | U3g median | U3f p95 | U3g p95 |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Browser | Aim distant Target (`origin`) | 15.815 | 16.525 | 16.725 | 20.162 | 20.656 |
| Browser | Undo `origin` | 10.216 | 10.380 | 10.142 | 14.490 | 12.489 |
| Browser | Redo `origin` | 10.305 | 10.728 | 10.939 | 19.835 | 19.593 |
| EXE | Aim distant Target (`origin`) | 0.0839 | 0.1076 | 0.1062 | 0.2591 | 0.1387 |
| EXE | Undo `origin` | 0.2257 | 0.2087 | 0.2079 | 0.3566 | 0.2425 |
| EXE | Redo `origin` | 0.2220 | 0.2056 | 0.2083 | 0.2744 | 0.2384 |
| Browser | Release camera Target (`horizon`) | 15.243 | 14.689 | 16.521 | 19.460 | 20.063 |
| Browser | Undo `horizon` | 10.616 | 11.266 | 11.432 | 14.718 | 14.421 |
| Browser | Redo `horizon` | 10.995 | 11.256 | 11.603 | 15.573 | 19.353 |
| EXE | Release camera Target (`horizon`) | 0.0775 | 0.0957 | 0.0979 | 0.1911 | 0.1194 |
| EXE | Undo `horizon` | 0.2199 | 0.2050 | 0.2094 | 0.2663 | 0.3670 |
| EXE | Redo `horizon` | 0.2190 | 0.2052 | 0.2038 | 0.2354 | 0.2411 |
| Browser | Freeze Target (`freeze`) | 9.969 | 16.068 | 16.353 | 17.553 | 17.612 |
| Browser | Undo `freeze` | 9.494 | 11.255 | 11.356 | 12.460 | 12.847 |
| Browser | Redo `freeze` | 7.061 | 7.325 | 7.312 | 8.012 | 8.117 |
| EXE | Freeze Target (`freeze`) | 0.0851 | 0.0694 | 0.0683 | 0.0989 | 0.0901 |
| EXE | Undo `freeze` | 0.2145 | 0.1997 | 0.1948 | 0.2609 | 0.2405 |
| EXE | Redo `freeze` | 0.2132 | 0.1950 | 0.1893 | 0.2146 | 0.2274 |

Desktop improved across all `origin` and `freeze` metrics and `horizon` p95 (`0.1911 -> 0.1194 ms`). Review warnings retained in [`U3g.json`](evidence/U3g.json): `origin` raised 2 small web signals (`web.origin.p95` `+0.38 ms`, `web.redo.median` `+0.02 ms`), `freeze` raised 1 (`web.freeze.worst` `+0.37 ms`), and `horizon` raised 6 (`web.horizon` accepted run #2 dipped to `13.68 ms` while current held `16.52 ms`, matching U3f's `16.514 ms`; desktop `undo.median` `+0.0026 ms` and `redo.worst` `0.2463 -> 0.3470 ms`).

| Artifact | Change from U3f in bytes | Change in gzip 9 |
| --- | ---: | ---: |
| Hosted HTML | 0 | −6 |
| Service worker | 0 | 0 |
| WASM | −438 | −503 |
| EXE | −731 | −585 |
| Standalone editor | −680 | −1,044 |

WASM exports remain at 236 (`0` delta; Brotli-11 `−137` bytes). Desktop `.text` shrank by 512 bytes and the overlay shrank by 219 bytes.

### Point projection and handler consolidation (next: U3h)

In [40 captured `view.project` checks](evidence/U3g.json#nextCase), 13 of 20 EXE projections drift from exact millimetre coordinates while all 20 PWA checks match (`0` error): e.g., `[36, 12.3456, -3.91]` returns `[36.00000000000001, 12.3456, -3.91]` (`+7.11 × 10⁻¹⁵`) and `[2⁵⁴ − 2, 0.25, −0.125]` returns `[2⁵⁴ − 4, 0.25, −0.125]` (`−2 mm`). Desktop `main.cpp` also registers a shadowed `view.project` handler on top of `frame_ai_views.cpp`, both convert `mm -> m -> mm`, `ViewportCamera::projectWorldToScreen` computes screen projection in Float32 and ignores active Quad View pane rectangles/detached windows, and creating a Camera diverges active viewport ownership between hosts. Resolve these in U3h.

## U3f Camera horizon without an active Target

[Measured pair](https://github.com/mozg4D/frame/tree/631ecd9678b767c665ac365755fc176e59936696) · [Inventory audit](https://github.com/mozg4D/frame/tree/b40d6fdfef550d622ab4b6ae37927b6988441b39) · [Evidence](evidence/U3f.json) · [Camera horizon contract](../tests/document-hierarchy.mjs) · [Previous 25 states per host](evidence/U3e.json#nextCase)

A free camera kept its authored roll in the Windows evaluated world frame while the browser leveled the evaluated basis and retained roll only in the authored local frame. Nine of the 25 prior camera states diverged between hosts, moving a child point 10 mm along local +Y by up to 8.6993 mm in world coordinates.

### Leveling free and bound cameras together

[`SceneStore::evaluatedFrame`](src/scene/scene_evaluation.cpp) now calls [`frame::orientTargetWorldFrame`](src/core/pure_math.cpp) for cameras with or without an active Target across dense level-0/descendant evaluation, sparse dirty propagation, constrained-parent propagation, and pending Target deletion in [`SceneStore::freezeDeletedTargets`](src/scene/scene_hierarchy.cpp). Direct Cloner inputs continue to skip inherited transforms, authored local roll stays untouched, and the browser continues to route `objectWorld` through `frame_wasm_target_orient`.

### Verification and inventory audit

The measured build (`631ecd9678b767c665ac365755fc176e59936696`, version `2026 25 dec 05:12`, core `8a87d6c78aebd9751f31820ba2155fce53e2000f73f4a9adafb053e7e3952c6a`) passed all six native CPU suites (3,533 assertions), syntax (16 checks), WASM contract matrix (225 checks), HASH CPU/browser and bidirectional cross-save, standalone editor/Player paths, and the isolated release and traced Hub runs (25 camera horizon, 42 Target deletion, 33 dependency, 12 Target reply, and 20 Target creation states per host). Maximum absolute difference across all 25 camera and child marker pairs was `0` for local frames, `3.33 × 10⁻¹⁶` for world frames, and `7.11 × 10⁻¹⁵` for projected world points. On the sheared camera, the child marker's authored local frame on Windows shifted by `5.33 × 10⁻¹⁵` to match the PWA bit-for-bit (`0.0`) because `transform.set(..., coordinates:"object")` now resolves against the leveled camera world frame. Private Hub traces recorded `horizonCalls` on both real paths (`pwa: {bound: 55, free: 66}`, `native: {bound: 10, free: 46}`).

Under MSVC Release LTO, `frame::orientTargetWorldFrame` folded into its sole desktop caller `frame::SceneStore::evaluatedFrame`. The separate audit commit (`b40d6fdfef550d622ab4b6ae37927b6988441b39`) updated [`tools/inventory/links.py`](../tools/inventory/links.py) and [`tools/inventory/report.py`](../tools/inventory/report.py) without modifying any runtime or shipping artifact: it verifies `frame::SceneStore::evaluatedFrame` in the desktop map, both `pure_math.cpp.obj` and `scene_evaluation.cpp.obj` in the link, identical `.text` bytes (`sameCode: true`), `coreSourceId` inside the PE bodies, the shipping `Frame.exe` `FRMP0001` web-exporter overlay against `index.html` and `wasm/frame-core.wasm`, binary WASM export-index binding against `.wasm.symbols`, and `stage`/`links` parity in `report.py --check`. Eleven inventory unit tests pass (`tools/inventory/test_inventory.py`), with 49 shared routes and 0 unresolved inventory problems. Hardware checks ran on RTX 2080 Ti at DPR 1 with DX12 and WebGPU; physical Windows input, interactive WebView2, DPR 2, full suites and broad manual acceptance remain skipped.

### Evaluation and replay time

The figures are pooled elapsed milliseconds per call, including the host bridge. `horizon` and `target-inspect` pool 80 warmed samples per host across both build orders; `aim` pools 160 samples across two rounds (`reviews: [4, 2]`).

| Host | Call | f0c7990 median | U3e-cat median | U3f median | U3e-cat p95 | U3f p95 |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Browser | Release camera Target | 15.460 | 16.338 | 16.514 | 21.139 | 19.917 |
| Browser | Undo release | 10.262 | 11.047 | 10.989 | 15.483 | 14.922 |
| Browser | Redo release | 10.457 | 11.532 | 11.691 | 18.953 | 19.650 |
| EXE | Release camera Target | 0.0804 | 0.1029 | 0.1068 | 0.2043 | 0.1689 |
| EXE | Undo release | 0.2239 | 0.2265 | 0.2189 | 0.3996 | 0.3305 |
| EXE | Redo release | 0.2203 | 0.2219 | 0.2159 | 0.4516 | 0.3481 |
| Browser | Enable parent Target (`aim`) | 15.790 | 16.764 | 16.386 | 20.592 | 20.697 |
| Browser | Undo enable (`aim`) | 11.911 | 11.498 | 12.896 | 21.508 | 21.169 |
| Browser | Redo enable (`aim`) | 12.952 | 12.441 | 14.584 | 20.900 | 21.465 |
| EXE | Enable parent Target (`aim`) | 0.1045 | 0.1113 | 0.1445 | 0.2453 | 0.2803 |
| EXE | Undo enable (`aim`) | 0.3634 | 0.2204 | 0.3516 | 0.6258 | 0.7197 |
| EXE | Redo enable (`aim`) | 0.3552 | 0.2261 | 0.3363 | 0.6345 | 0.6812 |
| Browser | Inspect 96 rows | 49.231 | 45.196 | 46.347 | 57.179 | 53.944 |
| EXE | Inspect 96 rows | 4.2443 | 2.4996 | 2.7824 | 3.1474 | 3.0471 |

`horizon` raised one review signal (`web.redo.p95`: `18.953 -> 19.650 ms`, while worst improved `21.842 -> 20.968 ms` and desktop p95 improved across all three calls). `target-inspect` raised one review signal (`desktop.inspect.nested.median`: `2.511 -> 2.782 ms`, while p95 improved `3.147 -> 3.047 ms` and worst improved `3.893 -> 3.217 ms`). The camera-free `aim` control raised four signals in round 1 (with `gpuEngineMs = 260.93` on the second current desktop launch) and two tail signals in round 2 (`desktop.aim.p95` and `desktop.undo.worst`, while all three desktop median signals cleared amid elevated background load across all three builds). History charges remained unchanged (`9,966` bytes desktop; `6,599` web `horizon`; `6,338` web `aim`). All raw samples and review warnings are retained in [`U3f.json`](evidence/U3f.json).

| Artifact | Change from U3e-catalogue in bytes | Change in gzip 9 |
| --- | ---: | ---: |
| Hosted HTML | 0 | +4 |
| Service worker | 0 | 0 |
| WASM | 0 | +2 |
| EXE | −1,023 | −436 |
| Standalone editor | +12 | +5 |

WASM exports remain at 236 (`0` delta). Desktop `.text` decreased by 1,024 bytes and the overlay grew by 1 byte.

### Fixed pivots under rotation (next: U3g)

In [70 captured origins](evidence/U3f.json#nextCase), 30 evaluated origins differ from the authored translation on both hosts. At `X = 2⁵⁴`, `Y = 42.25`, `Z = 35.125`, aiming a group at a goal 100 mm above shifts the evaluated world origin by `[−2, −0.25, 0]` mm on both PWA and EXE even with a zero pivot, because `orientTargetWorldFrame` builds `T(pivotPos) * R * T(-pivotPos) * world`. Independent review (Role B) also confirmed sub-ULP pivot-offset loss in `goal - ownerPivotW.translationVec()` and overflow/underflow/degenerate zero-X spin in `orientTargetWorldFrame`. Resolve these in U3g.

## U3e Deleting a Target

[Measured pair](https://github.com/mozg4D/frame/tree/20ce27ea544ca46ae823c81edc21a76b02d36f19) · [Evidence](evidence/U3e.json) · [Deletion contract](../tests/document-hierarchy.mjs) · [Previous 42 states per host](evidence/U3d.json#nextCase)

An owner may have two enabled Targets. Deleting the losing Target used to write the active rotation into the local matrix on Windows. The winning Target kept the object visually aligned. Disabling it later left the wrong axis. The original test expected +X and observed +Y. The two EXE deletion paths also repeated the same inverse-transform calculation in metres.

A second case failed on both hosts. The parent sits at 2⁵⁴ mm. Its child has local X 42.25 mm and turns about its origin. After deletion the PWA wrote X 44 mm. The EXE wrote 42.96875 mm. Both values lead to the same rounded world coordinate in this scene. The test checks the local frame after deletion, Undo and Redo, even when the viewport cannot show a difference.

### Keeping the pivot in place

Use the [shared active binding](src/editor/parent_edit.cpp) before removing any objects. A deleted owner needs no transform. A surviving owner keeps its authored local frame unless its winning Target disappears. The new local basis is the evaluated world basis expressed in the parent's axes. For old basis A, new basis B, local pivot position p and translation t, the new translation is

```text
t + (A − B) p
```

This keeps the pivot at t + A p in the parent frame. At a zero pivot all three translation components remain exact, including values too small to resolve at the parent's world origin. The inverse uses only the parent's linear part. The same rule handles shear, reflection and an offset pivot.

The [Windows deletion path](src/scene/scene_hierarchy.cpp) stages the transform deltas before deleting the subtree. If a batch edited transforms before evaluation, it computes the pending poses along the affected dependency paths. The undoable path reuses the same plan as the oversized path. The browser sends the surviving owners in one batch through `frame_wasm_freeze_targets_v1`. Each row uses 39 doubles for three frames and a pivot position. Publication waits for the entire batch to succeed.

### Verification

The command and Hub tests compare the local X axis, world X axis, remaining Targets, local origin and Undo/Redo depth. Ten fixtures cover a single Target, a disabled one, either competing link, simultaneous removal, deletion of a parent group, two translated parents, a constrained parent and the exact 42.25 mm offset under the distant parent.

The native test removes a Target before the first hierarchy evaluation. One Undo restores its binding and the exact authored pose. The C++ and WASM tests include an offset pivot under a mirrored, sheared parent. The WASM test checks a singular second frame, non-finite input, alignment, overflow and an end-of-memory span. The first frame stays unpublished if the second fails.

The Windows CPU tests passed 3,468 assertions. The WASM matrix passed 225 checks. The private Hub trace counted 16 local-frame calculations in WebGPU and eight in DX12. The eight qualifying deletions are repeated with Redo. Windows replays a stored transform delta. Both the instrumented and release sessions completed all 42 states per editor. An independent capture of local matrices, world matrices and projected unit vectors found a maximum difference of zero.

The first Windows CPU build hit the standard COFF section limit in `main_tests.cpp` (MSVC C1128). The hardware test executable already uses large object files. The CPU test target now also requests `/bigobj` on MSVC. This change affects only tests. The first WASM link map build reported two missing standard headers in the shared Emscripten cache. Both were present on inspection. The retry used the same source and toolchain.

The release passed the direct contracts, HASH cross-save, standalone editor and isolated Player exports. The RTX 2080 Ti ran at DPR 1. Win32 input checks used messages on a private desktop. Physical input, interactive WebView2 and broad manual acceptance remain open.

### Deletion and replay time

The figures are elapsed milliseconds per call, including the host bridge. Each column pools 160 warm operations per host for deletion and each replay, 80 for the two controls. Every run includes both orders. Only the checks outside the timed interval inspect the resulting matrices.

| Host | Call | f0c7990 median | U3d median | U3e median | U3d p95 | U3e p95 |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Browser | Delete Target | 12.607 | 8.785 | 9.918 | 19.853 | 19.283 |
| Browser | Undo deletion | 10.988 | 14.659 | 13.162 | 21.321 | 20.826 |
| Browser | Redo deletion | 7.984 | 9.479 | 8.536 | 13.658 | 11.211 |
| EXE | Delete Target | 0.1100 | 0.0872 | 0.1106 | 0.2564 | 0.2888 |
| EXE | Undo deletion | 0.2757 | 0.2501 | 0.3512 | 0.6122 | 0.8572 |
| EXE | Redo deletion | 0.2675 | 0.2359 | 0.3277 | 0.6793 | 0.8200 |
| Browser | Enable parent Target | 15.326 | 14.515 | 13.908 | 19.148 | 19.156 |
| Browser | Undo enable | 13.316 | 13.714 | 13.276 | 22.858 | 17.372 |
| Browser | Redo enable | 13.760 | 14.966 | 13.816 | 23.219 | 22.698 |
| EXE | Enable parent Target | 0.1004 | 0.1148 | 0.1169 | 0.4000 | 0.4304 |
| EXE | Undo enable | 0.3281 | 0.2527 | 0.2766 | 0.7477 | 0.9037 |
| EXE | Redo enable | 0.2853 | 0.2387 | 0.2361 | 0.7665 | 0.9224 |
| Browser | Bind | 15.429 | 14.761 | 15.536 | 21.702 | 22.696 |
| Browser | Undo binding | 12.063 | 12.539 | 12.383 | 16.247 | 15.719 |
| Browser | Redo binding | 11.906 | 12.504 | 12.368 | 17.320 | 15.935 |
| EXE | Bind | 0.1079 | 0.1062 | 0.1097 | 0.3380 | 0.2711 |
| EXE | Undo binding | 0.2750 | 0.2066 | 0.2157 | 0.7881 | 0.8418 |
| EXE | Redo binding | 0.2601 | 0.2092 | 0.2168 | 0.7003 | 0.8826 |

The first deletion round produced nine review signals during a concurrent Frame build. The second had four. The browser deletion median increased from 9.140 to 11.059 ms in the first round and from 8.323 to 8.858 ms in the second. The new path checks the active binding and sends a batch through WASM. In the second round p95 rose by 0.845 ms. The pooled p95 fell by 0.570 ms.

On Windows the corresponding medians were 0.1004 to 0.1518 ms and 0.0727 to 0.0804 ms. The second round also reduced the Undo gap from 0.1553 to 0.0110 ms. The slower Windows Undo tail persisted. The active binding now requires a graph lookup during deletion. Windows Undo and Redo apply stored deltas without repeating this calculation. The history charges stayed at 19,440 bytes on Windows and 6,287 / 6,182 / 6,287 bytes on the web. Replies stayed the same size. The measurements cannot isolate scheduling, bridge time and the extra work in the deletion command.

Enabling the parent's Target raised no review signal. Binding raised two, the browser median and the worst desktop Undo. This control does not delete any Target. The median increase on the web was 0.775 ms, and the maximum desktop Undo rose from 1.326 to 1.618 ms. Retain both controls and all deletion samples as performance warnings. No threshold changed.

| Artifact | Change from U3d in bytes | Change in gzip 9 |
| --- | ---: | ---: |
| Hosted HTML | +1,284 | +258 |
| Service worker | 0 | 0 |
| WASM | +1,326 | +762 |
| EXE | +3,476 | +2,273 |
| Standalone editor | +1,360 | +1,032 |

The release exports 236 Frame functions in WASM. The new entry processes a span of surviving owners with a single call.

### Camera horizon without an active Target

In [25 states per host](evidence/U3e.json#nextCase) the local camera and child matrices agreed. The evaluated frames differed in nine cases. Roll, inherited roll and shear each differed on the initial read, on disabling the Target and on Redo. With a 0.45 radian roll, a point 10 mm along the child Y axis differed by up to 8.6993 mm between hosts in the world coordinates returned by `view.project`. Active bindings, the level camera and the vertical camera agreed. The browser levels evaluated camera frames even when no Target is active. Windows currently applies the shared leveling function only inside the Target pass.

### Catalogue integration

The [published screw catalogue](https://github.com/mozg4D/frame/commit/eff4b9eb45895e98476955287f74d1f44d01fce2) arrived during the U3e measurements. The [integrated release](evidence/U3e-catalogue.json) rebuilds the WASM module, EXE and standalone editor with both changes. The timing and size table above describes the measured pair at `20ce27e`. The integration receipt gives the shipping digests and sizes separately. It also checks the four catalogue source and test files against `eff4b9e`, all 275 browser catalogue assertions, both Target adapters, both HASH directions and the same 50 camera captures.

The [catalogue CI run](https://github.com/mozg4D/frame/actions/runs/51705750712) failed because the WASM test counted the new family among eight DIN/ISO families. The test now checks every family label, retains the eight standards with 71 sizes and 1,422 lengths, and compares the Wood TX diameters and every length with the catalogue fixture. All 33 WASM acceleration checks passed locally.

## 2026-12-25 | Wood TX flange

The shared hardware catalogue adds 136 washer-head wood screw sizes across D3, D4, D4.5, D5, D6, D8 and D10. Web and desktop use the same cage generator and length lists. Length is measured from the bearing face to the point. The smooth nominal shank represents the thread envelope.

[Length sources](../tests/hardware-length-reference.json) combine [Art. 9250](https://www.schrauben-seimatec.de/media/pdf/55/a0/e9/9250-Tellerkopfschrauben-schrauben-seimatec.pdf#page=1), [KREP-KOMP](https://krep-komp.ru/catalog/krepezh/samorezy/konstruktsionnye/s-pressshayboy-sam/) and [Rusconnect](https://rusconnect.ru/vars/files/PDF/Rusconnect_Wooden_Building_Construction.pdf#page=20). [Dimensions](../tests/hardware-reference.json) use the 9250 head envelopes and [hexalobular drive geometry](https://www.nedcad.eu/en/docs/ys-tables/iso-10664/). D4.5 takes TX25 and D6 takes TX30 for the selected commercial series, including [6 × 30](https://krepgrad.ru/catalog/konstruktsionnye_s_pressshayboy/samorezy_s_pressshayboy_torx_po_derevu_zheltyy_tsink_6_0kh_30_mm_krep_komp_200_sht_/). Point length, shoulder shape and socket depth are modelling conventions. Check the purchased part before tooling.

## U3d Target evaluation order

[Measured pair](https://github.com/mozg4D/frame/tree/f56ad5e79884658172be3d4b4d17d77ab93f9b1a) · [Evidence](evidence/U3d.json) · [Command tests](../tests/document-hierarchy.mjs) · [Previous 33 states per host](evidence/U3c.json#nextCase)

The previous EXE solved the active Targets by storage slot. A later rotation could replace the result of a child's own Target. In the failing case the parent turns toward +Y. Its child starts 100 mm along +X, so its origin reaches (0, 100, 0). The child's goal is at (100, 100, 0). Its X axis must point along +X. The [original public test](evidence/U3d.json#baseline) observed an X component of 6.12 × 10⁻¹⁷ instead of 1. Reversing creation order changed the result.

### From authoring to evaluated poses

Both builds use [one graph solver](src/editor/parent_edit.cpp) to validate a proposed edit and schedule the active poses. Validation includes disabled links. Evaluation includes only active links and stops inheritance at a Cloner. A row consumes 16 bytes. Its two temporary words hold a list of Targets and an incoming count. The last enabled Target in authored order heads the list. The order of reference assignment has no effect.

Each row points to the parent or locator it needs. On removing a row with no more users, the solver reuses its count as a link to the previous completed row. Reading back the list puts the dependencies first. This costs linear time and constant extra space over the input array. Each host gathers only the affected paths. Windows sorts the active Targets by authoring rank before the call.

The [desktop evaluator](src/scene/scene_evaluation.cpp) starts each aimed pose from its authored local frame. It applies the shared rotation in millimetres and propagates through the remaining children once. The browser calls `frame_wasm_target_order_v1` and fills the existing pose cache in that order. Neither host writes evaluated rotations to the scene's local frames. At a distance of 10⁻⁸ mm both now turn. Previously the EXE passed 10⁻¹¹ metres to the same threshold.

### Verification

The [browser and desktop tests](../tests/document-hierarchy.mjs) check six orderings through binding, disabling, Undo, Redo and reenabling. The remaining three cases cover a short distance, an ordinary distance and a parentless owner at 2⁵⁴ mm. Every public world axis and the projected unit offset agreed. The independent capture also compared all authored and evaluated matrices in each scene. The private Hub run counted 200 calls to `targetOrder` in the PWA and 39 in the EXE during these states. Each host decides when to refresh its poses. The count difference warrants profiling.

A first private run missed a numeric input before the Target tests. The inspected X remained 0.25 mm after typing 12. A separate deletion probe was running at the time. The cause remains open. Repeating the same private run alone and testing the release through the Hub passed 20 numeric and keyboard history states on each editor without a timeout change.

The native CPU sections passed 3,463 assertions. The checks include a 100,003-row chain, a cyclic variant and a sparse update under two constrained generations among 100 unrelated objects. The WASM matrix passed 224 checks including invalid spans and the deep chain. [U3c CI](https://github.com/mozg4D/frame/actions/runs/51699190110) exposed a missing `describesBranch` dependency in the extracted `scene.create` fixture. The failure reproduced locally. Loading the real helper made all 55 naming checks pass.

The pair ran with DX12 and WebGPU on an RTX 2080 Ti at DPR 1. The packaged editor, isolated Players, cross-save and HASH fixtures passed. The Win32 driver sends messages on a private desktop. Physical input, interactive WebView2 and broad manual acceptance remain open.

### Time to order the bindings

An [isolated CPU measurement](evidence/U3d.json#scheduleCost) used a chain with one Target for the root and another for the last child. It restored the 16-byte rows from a template before each call. The native harness compiled the same C++ source with MSVC /O2. Node loaded the release WASM. Each median uses 21 measured batches after four warmups. The measurement includes copying the rows and invoking the solver. It excludes looking up objects, calculating rotations and dispatching commands.

| Rows | C++ median per call | WASM median per call |
| ---: | ---: | ---: |
| 4 | 25.7 ns | 49.5 ns |
| 96 | 0.501 µs | 0.710 µs |
| 100,003 | 0.639 ms | 0.871 ms |

### End-to-end commands

The [timing fixture](../tests/document-timings.mjs) starts with 31 unrelated groups, a parent, a child and two Targets. Enabling the parent's Target changes the child's position and the direction it must face. Each call includes dispatch and reply serialization. We measured two opposite orders and pooled 40 warmed samples per order in milliseconds. The original and U3c desktop builds passed one of the three orientation checks in each repeat. Both current builds passed all three. The binding and 96-row inspection controls use the same scenes as U3c.

| Host | Call | f0c7990 median | U3c median | U3d median | U3c p95 | U3d p95 |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Browser | Enable parent Target | 16.856 | 15.806 | 16.452 | 20.063 | 20.403 |
| Browser | Undo enable | 10.093 | 10.986 | 10.700 | 18.872 | 12.816 |
| Browser | Redo enable | 10.489 | 11.122 | 11.256 | 17.760 | 19.654 |
| EXE | Enable parent Target | 0.0874 | 0.1163 | 0.1038 | 0.2435 | 0.1313 |
| EXE | Undo enable | 0.2386 | 0.2344 | 0.2156 | 0.3815 | 0.3200 |
| EXE | Redo enable | 0.2282 | 0.2233 | 0.2157 | 0.3626 | 0.3587 |
| Browser | Bind | 14.561 | 16.915 | 15.989 | 20.747 | 20.700 |
| Browser | Undo binding | 10.499 | 11.163 | 11.103 | 18.110 | 19.936 |
| Browser | Redo binding | 10.255 | 11.044 | 11.195 | 18.997 | 19.068 |
| EXE | Bind | 0.1080 | 0.1049 | 0.1002 | 0.1785 | 0.1392 |
| EXE | Undo binding | 0.2525 | 0.2214 | 0.2076 | 0.3356 | 0.3052 |
| EXE | Redo binding | 0.2483 | 0.2223 | 0.2067 | 0.3322 | 0.2698 |
| Browser | Inspect | 49.837 | 44.629 | 44.075 | 53.424 | 49.905 |
| EXE | Inspect | 4.0743 | 2.5991 | 2.9072 | 3.2617 | 3.4677 |

In the browser the median for enabling the parent Target moved from 15.81 to 16.45 ms. Redo p95 moved from 17.76 to 19.65 ms and its worst sample rose from 19.48 to 20.43 ms. The desktop median for the update went from 0.116 to 0.104 ms. The command and replay history charges stayed at 6,338 bytes in the browser and 9,966 on Windows. The browser's binding Redo median rose from 11.04 to 11.19 ms. The Windows inspection median and p95 also triggered review. The inspection scene has no bound Targets. We have no timing evidence attributing the difference to the ordering pass. All six signals remain in the [command timing data](evidence/U3d.json#aimTimings).

| Artifact | Change from U3c in bytes | Change in gzip 9 |
| --- | ---: | ---: |
| Hosted HTML | +1,025 | +320 |
| Service worker | 0 | 0 |
| WASM | +236 | +167 |
| EXE | +1,009 | +562 |
| Standalone editor | +652 | +251 |

The WASM module exposes 235 Frame functions. The new export uses the same scratch layout as validation. Windows executable code occupied the same aligned section size. Read-only data grew by 512 bytes and the overlay by 497.

### Deleting a Target

[The next 42 states on each editor](evidence/U3d.json#nextCase) expose five disagreements. The Windows delete path freezes the owner's current rotation even when a different Target wins. The local frame changes immediately and again at Redo. Disabling the remaining Target later exposes the change in world orientation. Both editors lose local precision on a remote parent. Given 2⁵⁴ mm of parent translation and an authored X of 42.25 mm, removing the active Target writes 44 mm in the browser and 42.96875 mm on Windows. Undo recovers the original value and Redo repeats the error. Track the winning binding and preserve the pivot in parent space in U3e.

## U3c Target descriptions and bounds

[Measured pair](https://github.com/mozg4D/frame/tree/f0e7c29a2030254da7777b280dc652fade2908fa) · [Evidence](evidence/U3c.json) · [Command tests](../tests/document-hierarchy.mjs) · [Previous nine states per host](evidence/U3b.json#nextCase)

The desktop used to return a Target with null bounds and no direct sources, even for a cube and an empty child group. A rename returned a status message. The browser reported the cube bounds, both inputs and the renamed object. The 12-case test passed on the PWA and stopped on the first solitary Target on the previous desktop.

### Projection rules

[The shared inspection pass](src/editor/inspection.cpp) accepts a Target in the same 72-byte scratch row as a group. It keeps direct input membership separate from geometry. A group, supported shape or Instance can appear in the ordered list of inputs. A Target can have its own list, but it never becomes a generator source. A real box propagates through all ancestors. Empty helpers contribute no geometry, even when a child is far from its parent.

Once every descendant has contributed its box, an empty branch receives a 12 pixel radius in the active view. Its center retains the exact world origin, including 2⁵⁴ mm. Geometry uses the midpoint of the world bounds. An independent test projected offsets along three world axes with `view.project` to check the 12 pixel radius in perspective and orthographic views with a 0.02 pixel tolerance.

The browser and desktop use the same pass for `scene.inspect`, new objects, updates and the children promoted by `scene.ungroup`. A single reply reads only the requested branches. Each host retains its own live ID. Use `hash` as the stable identifier. For Target updates the EXE now returns the object in the structured result. It exposes the same 20 public fields as inspection, including `buildError`, and retains the usual desktop fields `guid`, `kind` and `pos`. An `api.batch` fixture uses `goal.sources.0` from that update to select the cube.

The [native test](src/tests/main_tests.cpp) propagates a box through 16,384 alternating rows. Both API fixtures check a child moved to X 200 mm, a cube at X 42.25 mm, Undo, Redo, a nested Target, promotion and a distant origin. The tolerance on the 100 mm cube is 0.000003 mm because the desktop stores the original box in Float32 metres.

### Primitive placement

The first Windows build with projected Target bounds failed at the lower X bound of the cube. The [U3b comparison](evidence/U3b.json#nextCase) had also put the desktop cube at world zero under the translated Target. We reproduced the same −42.25 mm local offset with all eight parametric solids. Undo removed the child and Redo restored the incorrect position.

[`createSolid`](src/editor/scene_creation.cpp) now passes the requested parent in the initial entity descriptor. The desktop API skips the subsequent world-preserving move for that constructor. Menu creation without a parent keeps its existing defaults. The test covers Cube, Sphere, Cylinder, Tube, Capsule, Nut, Washer and Bolt. Every new child starts at local zero and X 42.25 mm in world space. A previously created cube moved under the same Target keeps world zero and takes local X −42.25 mm. Both behaviors must survive Undo and Redo. The largest absolute difference in any component of the eight world bounds was 0.00000149 mm.

### Cost of the additional fields

Each host ran two orders of the three builds with 40 measured calls per order. The table reports pooled milliseconds for a single command and its serialized reply. The deep scene alternates 48 groups and 48 Targets. Creation and binding use the smaller fixtures from U3a and U3b.

| Host | Call | f0c7990 median | U3b median | U3c median | U3b p95 | U3c p95 |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Browser | Inspect | 46.738 | 45.459 | 44.102 | 54.123 | 52.499 |
| EXE | Inspect | 4.0553 | 2.0379 | 2.8459 | 2.4356 | 3.3434 |
| Browser | Bind | 16.506 | 16.721 | 16.668 | 20.266 | 20.895 |
| Browser | Undo binding | 10.210 | 10.757 | 10.570 | 13.411 | 12.023 |
| Browser | Redo binding | 10.132 | 10.681 | 10.794 | 19.512 | 19.381 |
| EXE | Bind | 0.0909 | 0.0688 | 0.1013 | 0.1142 | 0.1427 |
| EXE | Undo binding | 0.2366 | 0.2094 | 0.1993 | 0.3211 | 0.3288 |
| EXE | Redo binding | 0.2319 | 0.2043 | 0.1996 | 0.2518 | 0.2768 |
| Browser | Create | 25.889 | 34.200 | 33.629 | 37.983 | 37.678 |
| Browser | Undo creation | 7.345 | 7.319 | 7.458 | 9.262 | 9.391 |
| Browser | Redo creation | 8.969 | 10.903 | 11.128 | 17.831 | 18.644 |
| EXE | Create | 0.2995 | 0.2429 | 0.2457 | 0.3799 | 0.4453 |
| EXE | Undo creation | 0.2304 | 0.2036 | 0.1999 | 0.3017 | 0.3443 |
| EXE | Redo creation | 0.2242 | 0.2088 | 0.2056 | 0.2997 | 0.3923 |

The Windows inspection reply gained 9,182 bytes for 48 previously missing boxes. Its median rose by 0.81 ms. The binding reply grew from 88 to 666 bytes and took another 0.033 ms at the median. The PWA replies already included these fields. Its binding p95 and several replay samples in both hosts also triggered review. The journal charges were unchanged for both fixtures. [Raw values, run order and signals](evidence/U3c.json#target-inspectTimings) remain available with the original thresholds.

### Verification

The direct contract checked 12 Target states and 27 solid placement states per host. The private and release Hub sessions ran the Target fixture again on an isolated desktop at 96 dpi. The traces counted the following entries in the inspection pass on each host.

| Fixture | Direct edits | Batch | Inspect | Outside command |
| --- | ---: | ---: | ---: | ---: |
| Groups including one Target | 14 | 1 | 16 | 0 |
| Target branches | 11 | 1 | 11 | 0 |

Five native CPU sections passed 3,455 assertions. The WASM matrix passed 223 checks. The RTX 2080 Ti ran DX12 and WebGPU at DPR 1. HASH passed 174 CPU and seven browser checks. The release tests included the offline editor, Player exports, cross-save and the command registry. Physical input, interactive WebView2 and broad manual acceptance remain open.

| Artifact | Change from U3b in bytes | Change in gzip 9 |
| --- | ---: | ---: |
| Hosted HTML | +180 | +69 |
| Service worker | 0 | 0 |
| WASM | +40 | +14 |
| EXE | +3,633 | +2,766 |
| Standalone editor | +108 | +122 |

The application keeps all 234 WASM exports. Windows code grew 3,584 bytes. The overlay accounts for another 49. Both editors still pass the existing inspection row layout to the same C++ code.

### Remaining constraints

The [next 33 states per editor](evidence/U3c.json#nextCase) produced 13 differences in both the diagnostic comparison and the released pair. Three occurred when a child had its own Target created before its parent's Target. Three involved a locator under a constrained parent. Six involved two enabled Targets acting on the same owner. One occurred with a goal only 0.00000001 mm away. The desktop applies rotations in dense slot order and passes metres to the common math. The PWA uses transform dependencies, the last enabled binding in authored order and millimetre inputs. Address those differences separately from the description of a Target.

## U3b Target references and parent edits

[Measured pair](https://github.com/mozg4D/frame/tree/12e01b705461c62079e4466330d46e285e904441) · [Evidence](evidence/U3b.json) · [Link test](../tests/document-hierarchy.mjs) · [Prior cases](evidence/U3a.json#nextCase)

Changing both edges in one command can remove a cycle. For example, a Target aimed at D cannot move under D while it is still aimed at D. It can move there and switch its aim to E together. Validating one edit at a time rejected this case on both previous builds. Both also accepted a different combined edit that made a Target depend on its own parent.

### One graph per edit

The [desktop](src/scene/scene_hierarchy.cpp) and [browser](../index.html) collect the participating Targets, constrained objects and their parent paths. They substitute the proposed parent and reference before sending dense indices to [`editor::validTargetLinks`](src/editor/parent_edit.cpp). Each object depends on its parent and each constrained object also depends on its Target. A Target cannot be a constrained object. Removing sources in topological order must visit every row. The solver reuses the 16-byte rows for adjacency and the ready list. It allocates no second graph and uses no recursion.

Both `scene.create` and `scene.update` resolve the object reference to a stable HASH. Callers can supply the object's name or HASH. Use an empty string to clear it. A missing object, another Target, the owner itself, an ancestor or an indirect cycle fails before the first write. The native creation snapshot already contains the validated reference. For a simultaneous move and replacement the desktop journal detaches the previous edge before replaying the parent and attaching the new edge. This order also works in reverse. The browser still uses the full authoring snapshot for this operation.

### Checks

The [native test](src/tests/main_tests.cpp) compared 810,000 four-row inputs with an independent reachability matrix. A 100,003-row chain accepted the safe direction and rejected the reverse. The WASM matrix covered both orientations and invalid pointers. The shared entry point `frame_wasm_target_links_v1` adds one export.

In the direct and isolated Hub tests each editor rejected 14 edits, accepted eight changes, kept an empty link unchanged and rolled back two failed atomic batches. Each rejection preserved the prior object order, transforms, selection and pending Redo. The one-command batch receipt showed zero completions. The Hub driver checks this receipt even when the transport marks the response as an error. Both versions also ran the 40 cases recorded at U3a.

| Instrumented editor | Create | Update | Batch | History | Outside command |
| --- | ---: | ---: | ---: | ---: | ---: |
| Browser | 3 | 8 | 14 | 0 | 0 |
| Windows | 3 | 7 | 14 | 11 | 0 |

The counters measure entries to the graph check. The browser validates one more update and restores its authoring snapshots without a graph call. Windows validates individual replay operations. No checks ran outside a command.

### Cost of changing a link

Each run switches the constrained object, undoes the change, redoes it and leaves a pending Redo for the next trial. The scene has 35 objects. The [timing test](../tests/document-timings.mjs) interleaved three release versions in opposite orders with five warmups and 40 measured sequences per launch. The tables show milliseconds for 80 warm samples per version and host, including API transport.

| Host | Call | f0c7990 median | U3a median | U3b median | U3a p95 | U3b p95 |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Browser | Link | 16.781 | 16.422 | 16.141 | 21.025 | 20.186 |
| Browser | Undo | 10.509 | 10.768 | 10.693 | 13.546 | 12.964 |
| Browser | Redo | 10.637 | 10.916 | 11.146 | 19.442 | 18.171 |
| EXE | Link | 0.0927 | 0.0783 | 0.0632 | 0.1735 | 0.0965 |
| EXE | Undo | 0.2418 | 0.2197 | 0.1980 | 0.4179 | 0.3369 |
| EXE | Redo | 0.2385 | 0.2141 | 0.1937 | 0.4094 | 0.2819 |

The Windows history charge fell from 10,014 to 3,808 bytes on all three operations. The update now journals the changed GUID directly and skips the generic parameter snapshot. The browser still charged 6,254 bytes. Browser Redo median triggered the only review signal in this fixture. Its median increased by 0.23 ms and its p95 fell by 1.27 ms. The slowest Redo rose from 20.59 to 21.17 ms.

### Creating an unbound Target

The placement fixture uses a parent at 42.25 mm. The original EXE created a child at world zero. U3a and U3b both place the child at the parent's origin. Results combine two rounds with 160 warm samples per version and host.

| Host | Call | f0c7990 median | U3a median | U3b median | U3a p95 | U3b p95 |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Browser | Create | 25.447 | 32.387 | 32.478 | 37.711 | 37.999 |
| Browser | Undo | 7.304 | 7.480 | 7.386 | 9.336 | 8.881 |
| Browser | Redo | 9.202 | 11.675 | 11.377 | 18.904 | 18.087 |
| EXE | Create | 0.2882 | 0.2532 | 0.2497 | 0.5060 | 0.5340 |
| EXE | Undo | 0.2172 | 0.2061 | 0.2046 | 0.3593 | 0.5114 |
| EXE | Redo | 0.2174 | 0.2064 | 0.2096 | 0.3614 | 0.4986 |

The first round flagged the worst browser Redo, the desktop Undo p95 and its worst sample. The second flagged none. The pooled desktop Undo and Redo p95 remain higher than U3a. Worst desktop Redo reached 2.81 ms, up from 0.51 ms. Treat desktop tail latency and the cost of browser snapshots as open issues.

### Verification and remaining work

The release pair passed on an RTX 2080 Ti with WebGPU at DPR 1 and DX12. Five native CPU sections passed 3,450 assertions and the WASM contract passed 222 checks. The 16 transfers with and without an object reference matched byte for byte after opening on the other host. HASH passed 174 CPU and seven browser checks. The history source test, reference helpers, standalone editor and two exported Players passed. The inventory found 153 commands per host and 46 shared routes.

| Artifact | Change from U3a in bytes | Change in gzip 9 |
| --- | ---: | ---: |
| Hosted HTML | +789 | +276 |
| Service worker | 0 | 0 |
| WASM | +709 | +452 |
| EXE | +7,399 | +5,094 |
| Standalone editor | +972 | +683 |

The Windows code section grew 5,632 bytes. The map shows the desktop graph builder and placement update. Neither optimizer emitted a standalone validator symbol. The [link check](../tools/inventory/links.py) now records that distinction and verifies the desktop consumers, matching code section and the published WASM export. Private counters provide the separate call evidence.

The [next nine states per host](evidence/U3b.json#nextCase) cover the Target description. The EXE returned null bounds even for a Target with a child cube. A direct rename returned a status message. The PWA returned the updated object, a list of its direct inputs and the geometry bounds or a projected helper. Reuse the common inspection calculation for both editors. Physical input, interactive WebView2 and broad acceptance remain open.

## U3a Target placement and reference records

[Measured pair](https://github.com/mozg4D/frame/tree/68c1f2d1c75de78d1ab23faa1f71ef98f85c088c) · [Evidence](evidence/U3a.json) · [Placement test](../tests/document-hierarchy.mjs) · [HASH exchange](../tests/document-hash.mjs)

Creating a Target under a group places it at the group's origin. Moving an existing Target to that group preserves its world frame. On [U2.3i](evidence/U2.3i.json) the desktop created a Target in the root and then applied the second rule. The child started at world zero and local X −42.25 mm under a parent at X 42.25 mm. We repeated the failure on the released pair before changing the writer.

### Shared insertion

The [native editor](src/editor/scene_creation.cpp) and [browser](../index.html) submit the parent to `editor::editHierarchy`. They validate the owner GUID and parent with `editor::writeGroupRow` before inserting at the front of the authored order. [The property writer](src/editor/parent_edit.cpp) now serves both groups and Targets. It rejects a wrapping transform on a new Target and gives it the name Target only when the name is omitted. Host code owns the constraint and the full Target history. Group capture and restore reject the Target bit.

Both editors returned the identity local frame and 42.25 mm world X on the original case. The 20 states per host also included a blank label, a leading byte order mark with non-ASCII text, a nested parent, a root and a translation of 2⁵⁴ mm. Undo restored the prior selection, a failed atomic edit preserved Redo and Redo restored the same GUID. Moving the root Target under the group preserved world zero. Attempts to pass inputs or a missing parent left the scene and pending Redo intact.

The isolated Hub ran this sequence against both released hosts and both private builds. Each trace counted 20 insertions and 20 property writes, including 13 groups and seven Targets. The failed batch created one of the seven before rollback. All writes were inside their commands. The other checks included actual browser events and Win32 messages on a private desktop at 96 dpi. Physical input and interactive WebView2 remain unverified.

### Compact Target records

The [SLP1 writer](src/geometry/spline_patch.cpp) emits an eight-byte record for an unbound Target and a 51-byte record for one object GUID. The browser copies both templates once with the HASH layout. It binds the 32 lowercase ASCII characters of the GUID in a private copy of the second record. The complete table grew from 570 to 629 bytes. A shape with additional fields or a noncanonical name still uses the general shape codec.

The [desktop writer](src/io/hash_codec.cpp) emits that record before the common owner fields. A document with just groups and Targets can omit the generated Default material when it is unused. Explicit assignments, material tags and authored library records still take precedence. A CPU test assigned the generated default to a Target and checked the library UID and the material tag after decoding.

| Target | Parent | Object | Complete file bytes | SLP1 bytes |
| --- | --- | --- | ---: | ---: |
| Goal | B | Empty | 715 | 8 |
| Empty name | Root level | Empty | 669 | 8 |
| Aim | B | Other | 757 | 51 |
| Root | Root level | Other | 716 | 51 |

After creation, Undo and Redo each file crossed to the other editor and returned byte-identical. Both directions checked order, record adjacency, binding and placement. The additional probes compared all bytes across 12 unbound and four bound transfers. The original desktop Goal case fell from 1,003 to 715 bytes. The savings were a redundant 122-byte matrix, 155 bytes for the unused material and 11 bytes for an empty reference.

### Timing and history

[Creation timings](../tests/document-timings.mjs) use 34 groups and one new Target. Each trial creates it under a parent at world X 42.25 mm, undoes, redoes and then undoes outside the timed interval. The first two desktop revisions produced an incorrect position. Both current editors had to preserve the corrected local and world coordinates. The table pools 80 warm calls per operation, after five warmups per launch in opposite version orders. All values include host transport and are in milliseconds.

| Host | Call | f0c7990 median | U2.3i median | U3a median | U2.3i p95 | U3a p95 |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Browser | Create | 25.529 | 34.625 | 34.782 | 38.095 | 37.869 |
| Browser | Undo | 7.362 | 7.434 | 7.385 | 8.676 | 8.470 |
| Browser | Redo | 8.963 | 11.115 | 10.921 | 18.237 | 18.384 |
| EXE | Create | 0.2866 | 0.2519 | 0.2307 | 0.3649 | 0.3727 |
| EXE | Undo | 0.2233 | 0.2011 | 0.1905 | 0.2918 | 0.2169 |
| EXE | Redo | 0.2194 | 0.2046 | 0.1913 | 0.3251 | 0.3182 |

No median, p95 or worst in the Target trial was higher on both current launches than on both U2.3i launches. The slowest browser Redo still rose from 20.13 to 24.00 ms. Browser history charged 6,402 bytes after Create and Redo and 6,579 after Undo, unchanged. Desktop charges went from 7,760 bytes to 7,776 on creation and 7,792 on replay. The browser time since the original revision and the full snapshots are outstanding costs.

We also repeated the small group HASH test twice. Each round produced 80 warm samples per build, host and operation. Seven review signals appeared in the first round and one in the second. None repeated. Browser export medians rose from 2.51–2.73 to 3.00–3.13 ms on the first run and fell from 2.34–2.46 to 2.31–2.32 ms on the second. Median open times clustered near 43–44 ms on both versions in the first run and 30–31 ms in the second. The pooled open medians were 31.38 and 40.17 ms. The two clusters make that comparison sensitive to a few samples. Browser read peaked at 216.15 ms on U2.3i and 11.01 ms on U3a.

Desktop export medians went from 0.095 to 0.103 ms across both rounds and median open times from 0.293 to 0.301 ms. The second round flagged the desktop read median at 0.079 ms against 0.075–0.078 ms. Continue to track small-file latency on both editors.

### Verification and remaining work

The release pair passed on WebGPU at DPR 1 and DX12 on an RTX 2080 Ti. Five native CPU sections passed 3,445 assertions, including a reflected and sheared parent. The WASM contract passed 221 checks. HASH passed 174 CPU and seven browser checks. The history source checks, offline editor and both exported Players passed. The inventory reconciled both linked binaries with 153 commands per host and 44 shared routes.

| Artifact | Change from U2.3i in bytes | Change in gzip 9 |
| --- | ---: | ---: |
| Hosted HTML | +1,048 | +390 |
| Service worker | 0 | 0 |
| WASM | +1,623 | +813 |
| EXE | −2,456 | +199 |
| Standalone editor | +1,610 | +1,401 |

The internal WASM binding changed from `frame_wasm_write_group_payload_v1` to `frame_wasm_write_owner_payload_v1`. Both packaged hosts use the matching ABI. The export count stayed at 233.

The [next 40 cases](evidence/U3a.json#nextCase) exposed separate errors in the constraint graph. The browser let a new Target bind to a parent or another Target. The desktop reported success while dropping the invalid reference. Moving a Target and changing its reference in one call could produce the same discrepancy. Both hosts also rejected a valid edit when the old reference would have cycled with the new parent. Check the final pair together before any write. Keep a rejected command out of Undo and preserve pending Redo.

## U2.3 Export cost and cleanup

[Measured pair](https://github.com/mozg4D/frame/tree/5160c10b291b5dc7b4f51b7764ab7d0930a71098) · [Evidence and samples](evidence/U2.3i.json) · [Interchange](../tests/document-hash.mjs) · [Timings](../tests/document-timings.mjs)

[U2.3h](#u23-ordered-group-files) saved groups in the same order on both hosts. It took an additional 8.62 ms to save a compressed document with 100,003 interleaved groups. This follow-up keeps that order and removes the extra cost on the same fixture.

### Native writer

The [HASH writer](src/io/hash_codec.cpp) now grows its output span once for a 26-byte record header. It writes the type, GUID and length directly into that span. The default path supplies all twelve authored frame components in millimetres without constructing an intermediate 4×4 matrix. A custom scale changes the three translations after packing. A non-identity pivot always needs a record, so the writer can skip checking mesh bounds in that case. An explicit identity pivot on a group or an off-center mesh still survives.

Three isolated alternatives informed the choice. Packing frames alone improved the large permuted case. Caching field presence during reservation also helped but increased live allocations by 100,042 bytes in the mixed case. Combining packed frames with one header resize gave the best compressed median in both halves of the last trial. It needed no new array.

Windows CPU export used the same fixtures and MSVC x64 release settings as the previous build. Four launches per version alternated in two rounds, with opposite starting order. Each launch checked the raw and compressed digests for all three orders at 4,096 and 100,003 groups plus the increasing five-group case. The 112 file comparisons all matched. Both allocation passes also agreed for each case.

| Order of 100,003 groups | Encoding | U2.3h median ms | U2.3i median ms | U2.3h worst ms | U2.3i worst ms | Peak bytes in both |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Mixed | Compressed | 91.86 | 79.74 | 105.67 | 80.88 | 14,668,176 |
| Mixed | Raw | 79.89 | 67.55 | 82.32 | 68.90 | 16,949,080 |
| Increasing | Compressed | 77.60 | 67.38 | 80.83 | 78.72 | 14,079,353 |
| Increasing | Raw | 67.26 | 56.65 | 71.51 | 69.94 | 16,549,029 |
| Decreasing | Compressed | 77.26 | 68.08 | 79.14 | 78.49 | 14,077,886 |
| Decreasing | Raw | 66.03 | 56.72 | 72.54 | 58.18 | 16,549,029 |

Medians fell for all 14 cases. The table pools 28 individual exports for each increasing case and 12 for each other case, per version. The mixed compressed file stayed at 13,719,681 bytes. Requested allocations fell from 23 to 22. The sum of requests rose by 103 bytes due to the early output growth steps. The live peak stayed fixed. Peaks cover the exporting thread's ordinary C++ requests, excluding the existing scene, allocator bookkeeping and validation reads.

### Browser binding

The [browser writer](../index.html) now visits the immutable field descriptors by index. The first trial compared that change with a variant that also duplicated the individual field cases in JavaScript. Indexing alone lowered the 8,193-group median in both orders and kept field decisions with the C++ writer.

The shipping comparison alternated 101 samples per size and version, then reversed both the size sequence and the starting version. Installing metadata for 8,193 groups took 38.24 and 31.99 ms median before, 32.06 and 31.27 ms after. The 512-group medians also fell. At five and 4,096 groups the medians moved in opposite directions in the two runs. The 8,193-group p95 fell from 55.97 to 49.08 ms in one run and rose from 49.81 to 53.19 ms in the other. All 36,528 values and their key order matched. The field calls stayed at three per large fixture.

In three hardware exports of 4,096 groups, V8 heap samples rose by 7.88 to 8.82 MB and returned to within 5,796 to 67,540 bytes of the previous readings after release and collection. WASM memory stayed at 16 MiB. These are sampled JS readings and exclude external Blob storage and GPU memory. A forced late failure revoked the only URL and the retry succeeded.

### API latency

Two [HASH timing runs](../tests/document-timings.mjs) alternated archived and current pairs on the same machine. Times below pool 160 warm samples per operation and build in milliseconds. The fixture creates a hierarchy, edits X, groups it, exports the file, reads the transfer and opens the file again.

| Operation | f0c7990 median | U2.3h median | U2.3i median | U2.3h p95 | U2.3i p95 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Browser export | 6.014 | 2.401 | 2.519 | 3.471 | 3.459 |
| Browser transfer read | 1.090 | 1.055 | 1.107 | 1.619 | 1.651 |
| Browser open | 42.607 | 30.054 | 30.164 | 44.995 | 45.210 |
| EXE export | 0.1191 | 0.0774 | 0.0850 | 0.1214 | 0.1686 |
| EXE transfer read | 0.1041 | 0.0725 | 0.0769 | 0.1197 | 0.1288 |
| EXE open | 0.2582 | 0.2246 | 0.2569 | 0.3571 | 0.4001 |

The runs raised six and three signals. Only EXE export p95 and worst repeated. The slowest EXE export rose from 0.216 to 0.693 ms. We repeated each operation separately with 15 warmups and 200 measured samples per launch, reversing the version order.

In the fixed scene the EXE export p95 ranges overlapped at 0.086–0.139 ms before and 0.078–0.097 ms after. The maxima were 0.205 and 0.223 ms. Separate EXE open medians rose from 0.185–0.186 to 0.209–0.286 ms. Browser open stayed between 33.28 and 33.38 ms by median. The longest reopen increased from 36.69 to 53.98 ms in the browser and from 0.474 to 0.893 ms on desktop. Keep these small-file timings under review. The large-document result covers export only.

In the first four isolated browser runs the median for reading 1,310 bytes rose from 0.92–1.00 to 1.26–1.39 ms. Eight more launches with both starting orders gave overlapping ranges. Across 800 round trips per version the median went from 1.173 to 1.114 ms and p95 from 2.119 to 2.002 ms. We also timed 160 batches of ten calls per version inside the page. The median batch mean rose from 0.29 to 0.31 ms per read and p95 from 0.41 to 0.50 ms. One launch reached 2.37 ms per read in its slowest batch. These results do not establish a consistent round-trip penalty or a faster reader. All repeated reads returned identical bytes within each launch.

### Release checks

The [command contract](../tests/command-contract.mjs), hardware WebGPU at DPR 1 and DX12 on a GeForce RTX 2080 Ti passed with the same source ID. Both editors and the two offline Player exports passed their packaging checks. All 14 complete group transfers matched in both directions. The additional comparisons included pivots, units, names, all eight combinations of flags, 13 post-open states per direction and five material libraries. All four altered transfer IDs failed safely on both hosts.

The three CPU suites passed 2,452 assertions. [New checks](src/tests/main_tests.cpp) exercise reflection, shear, a tiny authored position and a retained metre component with compression off and on at two scales. The released WASM passed 220 checks. HASH passed 174 CPU and seven browser checks. The linked inventory matched both binaries with 153 commands on each host and 43 shared routes.

The [previous CI run](https://github.com/mozg4D/frame/actions/runs/51686246561) found an outdated camera source check. Reproducing the failure also exposed a missing normalization function in its extracted runtime. The corrected [test](../tests/camera-lines-cpu.mjs) checks the live pose and cached authoring pose on animated and ordinary restores. The three camera sections passed 129 checks.

| Artifact | Change since U2.3h in bytes | Change in gzip 9 | Change since f0c7990 in bytes | Change in gzip 9 since f0c7990 |
| --- | ---: | ---: | ---: | ---: |
| Hosted HTML | +71 | +20 | +74,355 | +21,595 |
| Service worker | 0 | 0 | 0 | +1 |
| WASM | −355 | −191 | +118,946 | +21,019 |
| EXE | −632 | −437 | +367,103 | +195,298 |
| Standalone editor | −232 | −193 | — | — |

WASM retained 233 exports. Its Brotli 11 size grew 396 bytes to 1,349,305. The EXE code section shrank 1,024 bytes and the resource overlay shrank 120 bytes. The aligned function table grew 512 bytes. The x64 range for the export routine shrank 192 bytes.

This closes U2 for the plain group document. Follow [the U3 plan](../UNIFIED_CORE_PLAN.md#u3-document-editing-and-input) for other owners, starting with [Target placement](evidence/U2.3h.json#targetBaseline). Physical input, interactive WebView2 and broad manual acceptance remain open.

## U2.3 Ordered group files

[Measured pair](https://github.com/mozg4D/frame/tree/5cf71fccc26fd7ba776f441cb3424af25af8675c) · [Evidence](evidence/U2.3h.json) · [Reproduction](../tests/NATIVE_TESTING.md#small-document-hash-interchange-u23) · [Interchange](../tests/document-hash.mjs)

### One order for the group document

All 14 files in the [previous comparison](evidence/U2.3g.json) changed when saved in the other editor. The addresses and values matched. On the wrapped document the first different byte was at offset 138. Changing the release test to inspect the physical order caught this difference on the previous build.

[The C++ writer](src/io/hash_codec.hpp) emits the version, the authored owner IDs, optional display and rescale units, then the camera if present. For each owner it emits the present fields in the order type, name, parent, flags, local matrix and pivot. The [Windows encoder](src/io/hash_codec.cpp) binds payloads immediately. Both passes use the same [authored order](src/scene/scene_hierarchy.cpp). Increasing keys, including ties, and strictly decreasing keys use direct indices. A mixed order keeps one permutation of 32-bit indices. Ties keep their physical order.

[WASM](wasm/wasm_core_io_api.cpp) runs the same functions at compile time for four header layouts and all 64 field masks. At first use the browser reads ten descriptors and the sequences in a single 570-byte call. The immutable descriptors have no reference to WASM memory. The browser binds existing data and the live camera, accepting the final owner list after file references are resolved. Filtering and separating metadata, images and GPU geometry now share one pass. No extra scene is retained.

A CPU streaming fixture had replaced visibility synchronization with an empty function and supplied no version. It now provides both mandatory records out of order. Missing owners or a mistyped version abort before the first GPU read or output write. Blob and streamed output match across the 4 MiB write boundary. The [Player CPU fixture](../tests/html-player-cpu.mjs) also loads the normalization helper missed by [the previous CI run](https://github.com/mozg4D/frame/actions/runs/51679875136). It checks the world eye and pivot in a scene with nonzero center, pan and scale 0.5.

### Complete file comparison

Both hosts now write identical files for every step of the [order probe](evidence/U2.3h.json). Each host took the first turn once. Each destination reopened the source and saved it again. This comparison holds the document's object IDs fixed. Two independently created scenes have different IDs.

| Source state | File bytes in either direction |
| --- | ---: |
| Four groups | 542 |
| Move parent to 42.25 mm | 1,030 |
| Reparent and wrap | 1,310 |
| Promote children | 912 |
| Undo | 1,310 |
| Redo | 912 |
| Long name and flag changes | 965 |

The [release comparison](../tests/document-hash.mjs) reads the physical offsets to detect duplicate records, gaps or trailing bytes. It checks full file bytes on each cross-save of the wrapped scene, the seven-name fixture, six matrix and pivot states per host and all eight flag combinations after Ungroup and Undo. Four more inputs reverse the record sequence and put the units first. The three non-default pairs each saved 281 bytes on both editors. An explicit default pair returned to the original 253-byte file. The 131-byte transfer chunks, 13 subsequent states in each direction, exact transfer IDs and release checks remain in place.

### Memory during Windows export

Keeping the permutation through the last owner raised the first build's peak by 400,051 bytes on a mixed 100,003-group document. This is 4 bytes per slot and 39 bytes requested for large-vector alignment by this MSVC build. An isolated trial showed that reserving space for the known fields removed a much larger cost, the overlap between the old and new output buffers during growth.

The shipped encoder counts the fixed group fields in physical order with the same field masks and writer. It reserves space after the variable-length header. It leaves incremental growth in place for other object families and when a name reaches the 128-byte compression threshold with compression enabled. The count uses no record list.

These are peak live requested bytes during one export of 100,003 groups, excluding the scene and the allocator's own bookkeeping. The measurement covers ordinary C++ allocations on the exporting thread. The first build used the ordered writer without reserving output. Each pair of allocation runs agreed exactly.

| Order | Encoding | U2.3g | First ordered build | U2.3h | Allocations in U2.3h | File bytes |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Increasing | Compressed | 27,892,281 | 27,892,281 | 14,079,353 | 22 | 13,643,344 |
| Decreasing | Compressed | 27,806,531 | 27,806,531 | 14,077,886 | 22 | 13,643,215 |
| Mixed | Compressed | 23,397,726 | 23,797,777 | 14,668,176 | 23 | 13,719,681 |
| Increasing | Raw | 30,377,666 | 30,377,666 | 16,549,029 | 15 | 14,948,231 |
| Decreasing | Raw | 30,377,666 | 30,377,666 | 16,549,029 | 15 | 14,948,231 |
| Mixed | Raw | 30,377,666 | 30,777,717 | 16,949,080 | 16 | 14,948,231 |

The six increasing-order files with 5, 4,096 or 100,003 groups retained their exact SHA-256 digests, including when an unused runtime default was present. For the eight decreasing and mixed cases an independent reader matched all encoded records at their new positions, checked the owner list and found no file growth. Each large file had 295,380 records. In all 14 cases the final capacity equaled the file length on this toolchain.

### Large document costs

Median CPU export time for 100,003 groups in milliseconds. Increasing order used 14 samples per build. The other orders used 12 each in two rounds with opposite launch order. Each launch also repeated the allocation check and verified the file digest.

| Order | U2.3g raw | U2.3h raw | U2.3g compressed | U2.3h compressed |
| --- | ---: | ---: | ---: | ---: |
| Increasing | 70.70 | 66.47 | 80.04 | 76.33 |
| Decreasing | 66.30 | 64.46 | 77.76 | 76.27 |
| Mixed | 71.70 | 78.29 | 82.73 | 91.35 |

The mixed case sets each key to the physical slot multiplied by 37 modulo the group count. U2.3g sorted the list of IDs but visited payloads in storage order. With the new order, the writer checks frame presence in physical order to reserve the file, then reads frames again in authored order. The mixed regression persisted on large files, including raw output. The 4,096-group mixed control improved from 3.67 to 3.39 ms compressed. Investigate reuse of the fields already determined for reservation and the cost of scattered reads before extending the writer.

On the browser side, two extended trials each alternated the same 8,193 groups between versions 101 times. Installing the 36,528 metadata records took 27.06 and 28.39 ms median before, 28.59 and 29.07 ms after. Five groups took 6.04 and 5.61 microseconds before, 6.37 and 6.50 after. The larger case crossed the field interface three times, including the final single owner. An isolated 31-sample trial traversed the same frozen column descriptors by index. Its 8,193-group median fell from 29.54 to 27.73 ms. The five-group case rose from 7.07 to 7.29 microseconds. Repeat this experiment on the longer series before choosing an iteration method.

### Browser export and cleanup

Three browser exports of 4,096 groups each produced 550,182 bytes and 12,100 records with one field batch per export. WASM memory stayed at 16 MiB. Sampled V8 heap use rose by 6,450,740 to 8,233,672 bytes. After release and forced collection the differences were 7,200 to 67,840 bytes. The samples cover JS allocations at observed points. The actual peak between samples, GPU memory and the native Blob store are outside this measurement.

All six successful exports including the five-group controls released the transfer and revoked the URL. A forced late failure also revoked its only URL. The four altered IDs in each host failed both read and release. In every case the original handle kept working until released.

### Latency review

Two rounds of [document timings](../tests/document-timings.mjs) alternated the original, accepted and new builds on the same machine. The table pools 160 warm samples per operation and build. Times are in milliseconds. The [report](evidence/U2.3h.json) retains the separate launches, raw samples, process counters, memory observations, response sizes, checks on camera and owner order, and all review signals.

| Operation | f0c7990 median | U2.3g median | U2.3h median | U2.3g p95 | U2.3h p95 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Browser export | 6.266 | 2.367 | 2.346 | 4.008 | 3.318 |
| Browser transfer read | 1.144 | 1.052 | 1.056 | 2.060 | 1.460 |
| Browser open | 42.505 | 30.171 | 30.075 | 46.271 | 45.859 |
| Browser Undo | 4.011 | 4.083 | 4.098 | 4.711 | 4.841 |
| Browser Redo | 4.165 | 4.209 | 4.251 | 4.664 | 4.891 |
| EXE export | 0.1104 | 0.0770 | 0.0761 | 0.1093 | 0.1384 |
| EXE transfer read | 0.1019 | 0.0723 | 0.0714 | 0.0987 | 0.1125 |
| EXE open | 0.2404 | 0.2151 | 0.2238 | 0.3105 | 0.3668 |
| EXE Undo | 0.2157 | 0.1915 | 0.2008 | 0.2331 | 0.3099 |
| EXE Redo | 0.2097 | 0.1884 | 0.1944 | 0.2260 | 0.2870 |

The HASH comparisons requested review on five and nine metrics. Five repeated. Both history runs also requested review, with seven and six signals. Four repeated. Additional trials reversed the launch order and then isolated the operations.

- With 200 exports of an unchanged scene per launch, EXE p95 fell from 0.125–0.141 to 0.104–0.116 ms. Browser p95 fell from 2.68–3.14 to 2.47–2.52 ms. Every saved file equaled the first file of its launch.
- Repeated reads of the retained file gave overlapping median and p95 ranges on each host. A separate 768-byte EXE read also produced overlapping medians. All 1,310 bytes and the seven response keys were checked on the complete reads.
- The reverse-order browser open medians separated by at least 1.58 ms. Reopening a fixed file 200 times per launch gave 33.30–33.32 ms across both builds. The same EXE test gave overlapping medians and a p95 increase from 0.205–0.211 to 0.224–0.239 ms. A second EXE-only series reversed launch order. The new p95 was 0.234–0.244 ms against 0.262–0.345 ms previously.
- The EXE history test with 200 newly prepared edits per launch still signaled on Undo p95. In a separate control, 400 Undo and Redo cycles on the same document produced overlapping ranges. The corresponding 120-cycle browser control also passed without signals. Keep the separate warm histories and the scene replacement measurements for future comparison.

For Ungroup, the two [budget comparisons](../tests/ungroup-budget.mjs) flagged 26 and 39 metrics against U2.3g. Seven repeated, covering selection, New, group creation and Undo. None separated both pairs of launches in the follow-up with 30 trials per scenario. In the first comparison of common selection, the browser medians differed by 0.047 ms. With 30 trials the new medians were 31.75 and 31.76 ms against 31.80 and 31.85 ms. The separate desktop atomic inspection control used 150 trials per launch and gave overlapping medians. Against f0c7990, 21 of the 34 and 41 signals repeated, including cube creation, history and validation delays. Keep the historical warnings. Both budget runs requested review and no limits changed.

### Verification and linked size

[Release pair](../tests/runtime-pair.mjs) on an RTX 2080 Ti at DPR 1 with hardware WebGPU and DX12. Checks included both standalone Player exports, editor packaging, the command contract and rejection of mismatched WASM. Both traced and release [Hub tests](../tests/document-hub.mjs) covered 558 states per host with Win32 messages on a private desktop at 96 DPI. Four CPU suites passed 3,128 assertions, including all four combinations of unit and camera presence with increasing, reversed, tied and interleaved owner keys. The [WASM tests](../tests/wasm-contract-matrix.mjs) passed 220 checks including all 68 layout rows and buffer bounds. Further checks covered 174 CPU and seven browser HASH cases, 93 Player CPU cases, 68 CPU and 47 browser camera cases, 28 view, 33 history, 36 authoring and seven inventory checks. The inventory matched the linked code and WASM with 153 commands per host and 43 shared routes.

| Shipped artifact | Bytes | Change since U2.3g | Change in gzip 9 | Change since f0c7990 | Change in gzip 9 since f0c7990 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Hosted HTML | 4,147,528 | +1,807 | +627 | +74,284 | +21,575 |
| Service worker | 6,106 | 0 | 0 | 0 | +1 |
| WASM | 5,407,340 | +944 | +731 | +119,301 | +21,210 |
| EXE | 23,678,239 | +4,371 | +2,612 | +367,735 | +195,735 |
| Standalone editor | 8,878,824 | +1,812 | +1,258 | — | — |

WASM has 233 exports, one more than U2.3g. With Brotli 11 it grew by 942 bytes to 1,348,909. The change covers the layout table and its checked copy. On Windows the aligned code section grew by 3,072 bytes. The first ordered build had used half that increase. The rest of the shipped delta came from the embedded resources. The x64 function table bounds the new authored order routine at 333 bytes. The export routine's own range shrank by 835 bytes, the slot wrapper shrank by 74 and the Browser move routine grew by 29. These ranges exclude the code emitted separately for their helpers and the padding between routines.

### Scope of U2

The plain group document now has a shared route from editing and replay to the ordered HASH records. The mixed-order performance follow-up remains open before U3. The adapters retain storage for the two histories, GPU resources, file destinations and platform input. Other owners, their extra records and broader view behavior remain in [the plan](../UNIFIED_CORE_PLAN.md#u3-document-editing-and-input). Physical Windows input, interactive WebView2 and broad manual acceptance remain open.

The first [Target control for U3](evidence/U2.3h.json#targetBaseline) tested six cases per host. With a parent at 42.25 mm the PWA created its Target at local X 0 and world X 42.25. The EXE created it at local X −42.25 and world X 0. Redo and cross-open preserved those different choices. Both root cases agreed on the position. The EXE also emitted 155 bytes for an unused generated material and 11 extra bytes for the empty reference. Its Target payload followed the ordinary row fields, while the PWA put it first. Start U3 with creation under the requested parent and the Target record.

## U2.3 Live perspective and saved camera

[Measured pair](https://github.com/mozg4D/frame/tree/61684fcd5a6c4ba04abeb7ef88a3d2d2a7cbc6fa) · [Evidence](evidence/U2.3g.json) · [Reproduction](../tests/NATIVE_TESTING.md#small-document-hash-interchange-u23) · [Interchange](../tests/document-hash.mjs)

### Which view was active

On [U2.3f](evidence/U2.3f.json) a fresh Windows API export had no camera. When opening the browser file, Windows preserved the original bytes but aimed the eye at the orbit pivot. A forward point appeared 72.397 pixels to the right and 119.880 below center. With pan, the orbit pivot can lie anywhere in the picture. The authored yaw and pitch set the viewing direction.

Both hosts now start from one [world-space camera](src/scene/viewport_camera.hpp). A preliminary native conversion through trigonometry differed by one Float64 step at the eye's X coordinate. The shared record specifies the exact PWA result for the empty 100 mm box. [Windows](src/scene/viewport_camera.cpp) keeps the world eye, independent pivot, angles, pan, zoom and depth until navigation changes them. Restoring a cancelled pan also restores the original record. The browser retains the original values while the normalized pose, roll, scene center and scale are unchanged.

The desktop [command handler](src/editor/frame_ai_views.cpp) and browser now validate the same 12, 23 and 27 number layouts before applying view changes. Desktop `view.set` requires a numeric array of one of those lengths. The existing short legacy file reader is separate. [Inspection and export](src/io/hash_codec.cpp) take the main perspective even when another pane is active. Desktop inspection and `view.set` return the compact record with web shading indices and enough digits to preserve each Float64.

Six cases cover New, path and Base64 import, pan, a pole, a reversed up vector and a change of angles alone. Each compared 12 exact numbers from inspection and save. Two forward probes at different depths and two offset probes measured the projected coordinates independently. The maximum difference across the 24 points was 4.72 × 10⁻⁸ of viewport height against a limit of 10⁻⁶. Both forward probes of the initial imported camera landed at the desktop viewport center. Each host rejected seven invalid records without changing the pane, layout or camera. The test sets single view explicitly because the previous case can leave the PWA in quad view after New.

Both directions now transfer 22 matching encoded records in 1,310 bytes and 23 in 877 bytes after the name and flag edits. The desktop adds 122 bytes for its previously missing camera. The 12, 23 and 27 value camera cases retain their exact records through the Windows position edit and save. Native CPU checks also cover both poles, inverted pitches and a cancelled pan.

### Timing controls

Two rounds alternated [U2.3f](evidence/U2.3f.json), the candidate and the original build. Each entry below gives median and p95 milliseconds across 160 warm calls. Cold results, maxima, payload sizes, Windows counters and the original measurements are in the evidence. The previous desktop camera digest is valid only for the two archived executables that produced it. The current editors both have to match the browser digest. Inputs, effects, document order, process membership checks and regression thresholds remain in force.

| Operation | U2.3f PWA | U2.3g PWA | U2.3f EXE | U2.3g EXE |
| --- | ---: | ---: | ---: | ---: |
| Export | 2.307 / 3.490 | 2.397 / 3.368 | 0.076 / 0.113 | 0.074 / 0.099 |
| Read | 1.011 / 1.373 | 1.033 / 1.443 | 0.070 / 0.092 | 0.070 / 0.091 |
| Open | 30.310 / 44.450 | 29.945 / 44.861 | 0.210 / 0.311 | 0.211 / 0.285 |
| Undo | 4.037 / 4.642 | 4.018 / 4.569 | 0.202 / 0.351 | 0.204 / 0.281 |
| Redo | 4.100 / 4.823 | 4.111 / 4.496 | 0.197 / 0.363 | 0.197 / 0.264 |

The desktop read reply grew from 1,678 to 1,842 median bytes with the extra camera. Web export median rose 3.9%, its p95 fell and its worst call grew from 8.92 to 9.98 ms. The first HASH comparison raised three signals and the second four. None repeated for the same operation and metric. The history comparisons raised zero and five respectively.

The 60-sample reverse comparison raised 11 HASH signals including both export medians and the browser Open p95. With the same scene retained for 200 exports per launch, the web medians moved from 2.012 and 2.075 ms before to 1.779 and 1.879 ms after. Desktop export medians were between 0.065 and 0.075 ms across those launches. Reusing the same transfer for 200 reads gave web medians of 0.965 and 1.041 ms before and 0.909 and 0.910 ms after. Desktop read medians were 0.079 and 0.091 ms before and 0.067 and 0.075 ms after. With equal 768-byte slices the new desktop p95 values were 0.104 and 0.072 ms against 0.132 and 0.182 ms previously.

The two [ungroup replays](../tests/ungroup-baseline.mjs) raised 43 and 22 signals against U2.3f and 23 and 21 against U2.2e. Eight paired signals recurred, all in the atomic scenario. Six historical signals recurred separately. With 30 trials per launch the paired signals for desktop group creation and selection and web Undo did not repeat. Desktop inspection medians also overlapped in the 150-trial control. The 60-trial reverse history comparison and 200-trial desktop history comparison found no signals.

Web New still had higher p95 values in that 30-trial test, at 14.10 and 16.92 ms against 11.82 and 12.11 ms. The maxima were 17.29 and 17.98 ms against 11.82 and 12.35 ms. With the launch order reversed and 100 trials per launch, the new p95 values were 12.34 and 12.31 ms against 12.36 and 12.65 ms. The maxima were 17.75 and 12.49 ms against 14.29 and 16.85 ms. Replaying a single web document for 120 calls per operation per launch raised no history signal.

Opening an identical file 200 times per launch exposed a run of four web calls over 60 ms on the new build, reaching 185.36 ms. The second new launch had one such call at 111.06 ms. The previous build had no such calls but its second launch had a 48.89 ms median against 33.34 ms in the first. When we reversed the launch order, all four medians were between 33.25 and 33.36 ms. The highest call was 46.30 ms across those 800 Opens. The reason for the earlier stalls remains open. The 60 ms count describes the distribution. All samples and the original regression thresholds are retained.

### Export memory and scale

The camera-free C++ fixtures with 5, 4,096 and 100,003 groups retained identical SHA-256 digests, capacities, allocation counts and peaks with compression on and off. The compressed 100,003-group export made 31 ordinary C++ allocations and peaked at 27,892,281 live requested bytes. With the unassigned runtime material present it made one extra allocation of 48 bytes and wrote the same file. The counts exclude the source scene, allocator internals and process memory.

With counting off, median compressed export times on 100,003 groups were 81.15 and 79.14 ms before and 78.81 and 82.15 ms after. One new run had a worst time of 90.43 ms. Without compression the medians were 69.46 and 69.14 ms before and 68.23 and 70.22 ms after. Each large launch used seven timed exports.

For 8,193 groups, installing browser metadata took 27.65 and 29.66 ms median before and 27.50 and 29.36 ms after. A separate hardware test of 4,096 groups sampled V8 heap increases of 7.77–7.96 MB. After releasing the transfer and collecting garbage, 9,968–63,576 bytes remained above the initial readings. WASM stayed at 16 MiB. The sampling excludes unsampled peaks and external Blob storage. The browser revoked the object URL after release and after a forced download failure. Retry succeeded.

### Verification and size

[Release checks](../tests/runtime-pair.mjs) passed on an RTX 2080 Ti with hardware WebGPU at DPR 1 and DX12. These include the standalone editor, offline Players from both hosts and startup rejection of a mismatched WASM. The traced and release [Hub runs](../tests/document-hub.mjs) each covered 558 states per host. Windows used Win32 messages on a private desktop at 96 DPI. The four native CPU suites passed 3,124 assertions. Checks covered 219 WASM, 68 CPU and 47 browser camera, 171 CPU and seven browser HASH, 28 view, 33 history, 36 authoring and seven inventory cases. The inventory matched both linked code and WASM, with 153 live commands per host and 42 shared routes.

| Artifact | Raw delta in bytes | gzip delta in bytes |
| --- | ---: | ---: |
| Frame.exe | +19,037 | +2,600 |
| Frame.html | +984 | +746 |
| index.html | +1,224 | +234 |
| frame-sw.js | 0 | +1 |
| wasm/frame-core.wasm | +669 | +505 |

The two new WASM calls read the default and validate a supplied record. The linked desktop export function shrank 755 bytes. The new `cameraRecord` range occupies 868 bytes. Of the executable growth, 16,896 bytes are in the aligned data section. The 239 MSVC type names referring to the command variant grew by 16,252 bytes in aggregate. The added Float64 vector appears in all 239. The remaining class and struct names had no net change. The code, read-only data and relocations grew by 512 bytes each and the packaged resources by 605. Review using a named command argument container when expanding typed dispatch.

### Remaining order difference

The [assembly probe](evidence/U2.3g.json) found different record orders in all 14 pairs despite matching file lengths and field addresses. The PWA camera follows the owner records. The EXE writes the camera before those records, then visits physical storage slots. On the 1,310-byte fixture the first difference is at byte offset 138. The PWA writes Z’s matrix there and the EXE writes the camera. Use the authored owner list and a single ordered writer for the header and group fields. Check the complete file after each edit.

This stage covers API and HASH perspective exchange. Other navigation, live orthographic editing, detached views and animated cameras remain in later view work. Physical input, interactive WebView2, File menu saves and broad acceptance remain open.

## U2.3 Material identity and sparse authoring

[Measured pair](https://github.com/mozg4D/frame/tree/988d5f01bb32f2c22717e2343fdce8c4ca95e851) · [Evidence](evidence/U2.3f.json) · [Reproduction](../tests/NATIVE_TESTING.md#small-document-hash-interchange-u23) · [Interchange](../tests/document-hash.mjs)

### Which materials belong to the file

The strengthened test failed on [U2.3e](evidence/U2.3e.json) with 25 records where the browser had written 22. Windows added three records for a generated material. The [scene store](src/scene/scene_store.cpp) now identifies that entry by the UID it allocated. A new document clears the identity. Replacing the entry through an authored write cancels the exemption even if the name, ID and all values match. The [writer](src/io/hash_codec.cpp) can omit the generated entry for plain groups only while it has its original name and values, no map references and no material users. The editor keeps the entry available on the shelf. This preserves existing runtime indices and leaves mixed documents and procedural bindings alone.

Five library cases passed through desktop, browser and desktop again. They cover the empty list, an authored Default identical to the generated entry, Lake, Lake followed by Default and two materials named Default. Every ID, name, position and all 20 Float64 fields survived. The [CPU cases](src/tests/main_tests.cpp) also cover explicit assignment, tags, modified roughness, a map, UID replacement and reuse after New.

All 22 PWA records (1,310 bytes) and all 23 records after the payload edit (877 bytes) matched after a desktop save. In the other direction the PWA preserved every desktop record and added its 122-byte perspective record. This still leaves the initial camera and live orientation open.

### Allocation controls

The desktop writer used to create an authoring envelope for every owner. It now creates one only for existing author data or a native parameter extension. The MSVC test counts ordinary C++ allocations during export. It excludes the source scene, process overhead and allocator internals. Both variants wrote identical SHA-256 digests for all six files.

| Groups | Compression | File bytes | U2.3e calls | U2.3f calls | Peak live bytes in both |
| ---: | --- | ---: | ---: | ---: | ---: |
| 5 | Off or on | 800 | 40 | 20 | 2,336 |
| 4,096 | Off | 608,323 | 16,405 | 21 | 1,245,914 |
| 4,096 | On | 555,713 | 16,412 | 28 | 1,248,319 |
| 100,003 | Off | 14,948,231 | 400,033 | 21 | 30,377,666 |
| 100,003 | On | 13,643,344 | 400,043 | 31 | 27,892,281 |

At 100,003 groups the change eliminated 60,001,800 cumulative allocated bytes per export. The output vector still dominates the peak. Adding the generated material to the shelf added one 48-byte allocation and kept each file byte-identical.

Chromium on the 4,096-group fixture showed a 7.58–8.40 MB increase in sampled V8 heap use. After transfer release and forced collection, 6,604–64,876 bytes remained above the initial reading. WASM memory stayed at 16 MiB. The sampling excludes missed peaks and Blob data outside V8. The browser revoked the object URL on release and after a forced late download failure. Retry succeeded.

With allocation counting disabled, two launches per version reduced the median 100,003-group export time from 100.92 and 104.65 ms to 70.05 and 70.46 ms without compression. With compression the medians fell from 114.34 and 112.15 ms to 80.87 and 81.26 ms. The 4,096-group compressed case fell from 4.96 and 4.93 ms to 3.66 and 3.58 ms. Each large run used seven timed saves. Each smaller run used fifteen. The test retained the output hashes.

### Timing comparisons

Two rounds alternated both shipping revisions. Values are median and p95 milliseconds for 160 warm API calls per cell. The thresholds did not change.

| Operation | U2.3e PWA | U2.3f PWA | U2.3e EXE | U2.3f EXE |
| --- | ---: | ---: | ---: | ---: |
| Export | 2.337 / 3.418 | 2.337 / 3.346 | 0.096 / 0.170 | 0.084 / 0.149 |
| Read | 1.026 / 1.389 | 1.036 / 1.626 | 0.080 / 0.129 | 0.073 / 0.140 |
| Open | 30.388 / 45.826 | 30.251 / 45.667 | 0.236 / 0.380 | 0.231 / 0.469 |
| Undo | 4.181 / 4.988 | 4.150 / 4.810 | 0.200 / 0.332 | 0.198 / 0.354 |
| Redo | 4.296 / 5.192 | 4.240 / 5.234 | 0.195 / 0.371 | 0.194 / 0.315 |

The desktop file shrank from 1,343 to 1,188 bytes and the median read reply from 1,886 to 1,678 bytes. Export median fell 12.2%. Neither the HASH nor the history timing review found a signal in the same operation and metric in both rounds. Higher p95 values include web Read, desktop Read, desktop Open, desktop Undo and web Redo.

The reverse-order 60-call control flagged browser Read median, Open p95 and Undo maximum. In two launches with 200 reads of one retained transfer, web medians were 0.992 and 0.967 ms before, 0.935 and 0.927 ms after. With identical input bytes, browser Open medians were between 33.30 and 33.40 ms in all launches and desktop Open between 0.177 and 0.192 ms. On an unchanged scene the two desktop export medians moved from 0.084 and 0.074 ms to 0.062 and 0.067 ms. The 200-call desktop history test found no repeated shift.

The two [ungroup replay](../tests/ungroup-baseline.mjs) rounds raised 32 and 30 paired warnings and 65 and 60 against the older U2.2e benchmark. Five paired signals occurred in both rounds. They involved web New in two scenarios, implicit Ungroup, group creation in the atomic scenario and the longest desktop inspection. None repeated across both launches of the 30-sample control. A separate desktop inspection comparison used 150 repetitions per launch and found overlapping ranges. Keep the 39 recurring historical signals separate from this pair.

The browser code was unchanged. Replacing the cache version, integrity digest and embedded source ID made both checked-in web shells and the WASM module byte-identical to U2.3e. For 8,193 groups, median metadata installation shifted from 29.30 to 29.57 ms in the ascending count test and from 30.80 to 30.78 ms in the descending test.

A 120-call history control with one browser document per launch found no repeating signal. Desktop reads of an equal 768-byte prefix had a slow first launch at 0.142 ms median and a second at 0.057 ms. Increasing warmup to 100 calls and measuring 1,000 reads per launch gave overlapping medians of 0.062–0.070 ms before and 0.061–0.071 ms after. The new p95 values of 0.126 and 0.139 ms exceeded the prior 0.123 and 0.112 ms. This path has the same reader and payload size. Keep the tail difference visible. The first summary used the 200-sample indices. The evidence recomputes the statistics from all 1,000 observations and verifies them independently. Six runs with missing Windows counters or process changes were excluded and repeated in full.

### Verification and remaining work

The [shipping pair](../tests/runtime-pair.mjs) passed on RTX 2080 Ti with hardware Chromium WebGPU at DPR 1 and DX12. The standalone editor, two offline Player exports and the mixed-version startup rejection passed. Instrumented and release Hub runs each exercised 558 states per host. Windows input used Win32 messages at 96 DPI on a private desktop. Four native CPU suites passed 3,091 assertions. Checks covered 218 WASM cases, 171 HASH CPU, seven HASH browser, 36 authoring, 33 history and seven inventory tests. The inventory matched private and release code and WASM and found 153 live commands per host and 40 shared routes.

Frame.exe grew by 1,539 bytes raw and 665 gzip. The aligned code section accounts for 1,536 bytes of growth and the resource overlay for three. The linked range for `exportSceneToHash` grew by 16 bytes. Frame.html grew by four raw bytes and shrank by 27 gzip. The index and SW kept their raw size. Gzip grew by three bytes for the index and shrank by two for the worker. WASM kept its raw and gzip sizes.

The [next failing case](evidence/U2.3e.json) is the live perspective. The desktop can reproduce the camera bytes while projecting a forward point 72.4 pixels right and 119.9 pixels below center. Verify the view before and after import and after a camera edit. Shared record assembly, mixed material libraries, physical input, interactive WebView2, File menu saves and broad acceptance remain open.

## U2.3 Export memory and transfer ownership

[Measured pair](https://github.com/mozg4D/frame/tree/220182230104a2555201a954b09982a7b41a9e43) · [Evidence](evidence/U2.3e.json) · [Reproduction](../tests/NATIVE_TESTING.md#small-document-hash-interchange-u23) · [Interchange](../tests/document-hash.mjs)

### Which transfer owns a file

On [U2.3d](evidence/U2.3d.json) the desktop parsed the numeric prefix of a transfer ID. A suffix, leading space, leading zero and plus sign all let a caller read and release an existing file. Both hosts now require the exact ID. The [desktop command](src/editor/frame_ai_tools.cpp) prepares the reply before inserting a new handle. A collision leaves the existing file in place. The [regression](../tests/document-hash.mjs) checks each rejected read and release, verifies that the original bytes are still available, reads the empty slice at EOF, rejects a read beyond EOF and checks a second release.

Desktop `scene.export.read` now returns the same seven fields as the PWA. Use `base64` for the payload and `totalBytes` for the file length. The desktop aliases `data` and `total` were removed. All repository clients use the retained names. External clients using the aliases need to update.

### Temporary storage

The [desktop writer](src/io/hash_codec.cpp) formerly accumulated every raw record before encoding. Now it borrows the current text, numeric fields or image bytes and releases a generated payload before preparing the next one. Large records reserve their size and flag table, then encode each block and fill its entry by offset. Compression and framing use the same functions as browser metadata. Temporary ID sets cover resource and tag GUIDs and unknown records. Object IDs already have a live index. Real material assignments resolve from the store. Only synthesized mesh materials need a separate per-owner mapping.

A completed vector replaces the prior result only after validation. The [native tests](src/tests/main_tests.cpp) use a name crossing two full block boundaries plus a raw tail, duplicate and conflicting unknown addresses, a misaligned Float32 payload, a late authoring failure and a successful retry. Unknown records preserve their original encoding and first occurrence unless an authored field already occupies that address. Encoded files remain in memory until release. Generated geometry still needs temporary space for the current record.

The CPU fixture from [U2.3d](evidence/U2.3d.json) uses deterministic GUIDs, parents, names, flags, local frames and pivots. The SHA-256 digests matched across releases for all six files. The allocator counted ordinary C++ new and new[] on the exporting thread, including the retained output. It excludes existing scene storage, allocator overhead, over-aligned and C allocations, GPU resources, file I/O and other threads.

| Groups | Compression | File bytes | U2.3d peak bytes | U2.3e peak bytes | U2.3d allocations | U2.3e allocations |
| ---: | --- | ---: | ---: | ---: | ---: | ---: |
| 5 | Off or on | 800 | 5,078 | 2,336 | 62 | 40 |
| 4,096 | Off | 608,323 | 3,178,385 | 1,245,914 | 32,601 | 16,405 |
| 4,096 | On | 555,713 | 3,180,790 | 1,248,319 | 32,608 | 16,412 |
| 100,003 | Off | 14,948,231 | 79,635,981 | 30,377,666 | 795,416 | 400,033 |
| 100,003 | On | 13,643,344 | 77,150,596 | 27,892,281 | 795,428 | 400,043 |

The largest compressed case reduced the peak by 63.8%. Live storage at return matched in all cases. At 100,003 groups the compressed result retained 16,734,952 bytes of vector capacity. The extra peak occurs as the vector grows. Empty authoring tables still allocate on Windows.

For 4,096 groups on Chromium, the sampled V8 heap increase ranged from 7.35 to 8.33 MB. After release and forced collection the observed difference was 7,140–64,360 bytes. The WASM heap stayed at 16 MiB. V8 sampling excludes external Blob storage and unsampled peaks. The browser revoked the object URL on release and after a simulated late download failure. A retry succeeded.

Four launches alternated previous, current, current and previous on the same CPU. Each measured export used a new output vector. Allocation tracking was off during timing. At 100,003 groups, median compressed export fell from 156.57–157.68 to 105.44–107.73 ms. The uncompressed medians fell from 143.49–144.64 to 93.12–96.29 ms. At 4,096 groups compressed medians fell from 5.92–6.25 to 4.68–4.82 ms. At five groups they fell from 10.19–11.07 to 5.88–5.89 microseconds. These times exclude IPC, GPU reads, disk writes and document construction.

### Timings

The [document tests](../tests/document-timings.mjs) ran two rounds on the same hardware with unchanged thresholds. Each cell gives median and p95 in milliseconds over 160 warm calls.

| Operation | U2.3d PWA | U2.3e PWA | U2.3d EXE | U2.3e EXE |
| --- | ---: | ---: | ---: | ---: |
| Export | 2.367 / 3.200 | 2.326 / 3.548 | 0.092 / 0.144 | 0.091 / 0.137 |
| Read | 1.025 / 1.399 | 1.038 / 1.424 | 0.106 / 0.139 | 0.080 / 0.113 |
| Open | 29.909 / 45.418 | 30.126 / 45.582 | 0.220 / 0.325 | 0.228 / 0.329 |
| Undo | 4.186 / 5.033 | 4.099 / 4.694 | 0.212 / 0.352 | 0.206 / 0.330 |
| Redo | 4.254 / 4.894 | 4.197 / 4.734 | 0.203 / 0.377 | 0.198 / 0.321 |

The compressed five-owner files still had 1,310 bytes on the PWA and 1,343 on the EXE. All 22 and 24 source records respectively matched byte for byte after cross-save. The median desktop read reply shrank from 3,701 to 1,886 bytes. In the separate retained-file fixture a shorter ID gave 3,700 and 1,885 bytes. Reading this file 200 times per launch reduced the desktop median from 0.105–0.115 to 0.077–0.084 ms and p95 from 0.148–0.171 to 0.118–0.130 ms. Browser medians overlapped and the reply stayed at 1,876 bytes. With 768-byte slices and reversed launch order, replies shrank from 2,163 to 1,116 bytes. Desktop medians fell from 0.093–0.095 to 0.062–0.084 ms and p95 from 0.146–0.154 to 0.093–0.125 ms. One attempt at the full-file read was excluded because Chromium changed its process set. The replacement passed the membership check.

Of seven HASH timing signals, only worst web export repeated in the second round. The maximum there was 11.571 ms compared with 7.368 ms. The two reverse-order launches instead flagged worst desktop export and the desktop Open median. Faster full reads persisted, at 0.080–0.083 ms versus 0.108–0.109 ms. With one unchanged scene, 200 exports per launch gave overlapping median and p95 ranges for both hosts. Each launch produced identical bytes on every export. The longest PWA calls were 3.722 and 3.723 ms across the two builds. Desktop maxima were 0.273 and 0.354 ms. The worst case did not increase on both launches in either host. Reopening one retained 1,310-byte file 200 times per launch gave overlapping median ranges in both hosts. On the PWA they were 33.304–33.318 and 33.297–33.330 ms. On desktop they were 0.171–0.181 and 0.178–0.180 ms.

In the first history round the desktop Undo p95 and Redo p95 and worst were higher. None repeated in round two. With reverse launch order only the desktop Redo median was higher, starting at 0.201 ms versus a previous high of 0.198 ms. The 200-call desktop control produced no warnings. Redo medians were 0.216–0.263 ms on U2.3d and 0.205–0.209 ms on U2.3e. For the PWA, 120 operations on a fixed group in each launch gave overlapping medians for both Undo and Redo. The small Undo median shift seen in U2.3d did not persist in this comparison.

The [paired replay](../tests/ungroup-baseline.mjs) measured 138 series. Relative to U2.3d the two rounds flagged 79 and 19 comparisons, with ten in common. Against the original baseline the counts were 41 and 53, with 30 in common. With 30 repetitions, only the worst desktop inspection in the atomic scenario repeated. The maximum rose from 0.359–0.385 to 0.439–0.571 ms while the median fell from 0.227–0.247 to 0.218–0.220 ms. The reverse-order control used 150 repetitions and 900 inspections per launch. Median ranges overlapped at 0.222–0.223 and 0.217–0.225 ms. The corresponding worst ranges were 0.727–0.814 and 0.448–0.678 ms. One current launch had higher p95 at 0.415 ms and the other had lower p95 at 0.257 ms. There was no consistent increase across runs.

A separate CPU control ran the shipping WASM and browser record installer in two orders with 31 alternating blocks per size. At 8,193 groups the median changed from 29.486 to 30.892 ms and from 28.216 to 28.274 ms. P95 changed from 46.599 to 50.987 ms and from 49.474 to 47.545 ms. The larger increase did not persist when the order changed. At 4,096 groups the corresponding medians were 12.387 to 12.433 ms and 13.557 to 12.514 ms. At five and 512 groups the medians fell in both rounds. The fixture checks every ordered entry, with author publication and pose hooks stubbed.

### Coverage and open work

The [release test](../tests/runtime-pair.mjs) passed on RTX 2080 Ti with hardware WebGPU in Chromium at DPR 1 and desktop DX12. The standalone editor and both offline Player exports passed. Private and shipped code and WASM matched. The release and instrumented Hub tests each checked 558 states per host, with Win32 messages at 96 DPI on a private desktop. Four CPU suites passed 3,082 assertions, including nine real files. Other checks included 218 WASM, 171 HASH CPU, seven HASH browser, 36 authoring, 33 history and seven inventory tests. The inventory reports 153 live tools per host and 40 shared routes.

Compared with [U2.3d](evidence/U2.3d.json), Frame.exe gained 3,170 raw and 1,634 gzip bytes. Its aligned code section grew by 3,072 bytes. Frame.html gained 212 raw and 249 gzip bytes. The index kept its raw size and shrank by three gzip bytes. WASM kept its export count and shrank by eight raw bytes. Its gzip and Brotli sizes rose by 162 and 510 bytes.

Of five material catalogues, the desktop added a generated Default to the three that were empty or began with Lake. All authored GUIDs, names and values survived, including two entries named Default and a first entry identical to the runtime material. Preserve these records when removing unused generated entries. In the [projection control](evidence/U2.3e.json), a point on the PWA forward axis landed 72.4 pixels right and 119.9 pixels below center in a 1,440 × 860 desktop viewport after import. The PWA residual was below 1e-8 pixels. The EXE preserved all 12 camera values in the file. Separate orientation from the direction to the orbit pivot during import. Physical Windows input, interactive WebView2, File menu saves and broad manual acceptance remain open.

## U2.3 Frozen group origins

[Measured pair](https://github.com/mozg4D/frame/tree/adea0c0f211a3049e9f792df0f23775ddf5b76ca) · [Evidence](evidence/U2.3d.json) · [Reproduction](../tests/NATIVE_TESTING.md#small-document-hash-interchange-u23) · [Interchange](../tests/document-hash.mjs)

### Preserving a zero pivot

A group with no pivot record and a group with an explicit pivot at the origin have identical coordinates. On [U2.3c](evidence/U2.3c.json), comparing the actual records revealed that the desktop dropped all three explicit origins after moving Parent and its children. The new cross-save check failed on that release. Both hosts now retain the three records. The PWA produced 22 records and 1,310 bytes in the five-owner case. All 22 matched byte for byte in the desktop save. All 24 desktop records and 1,343 bytes appeared unchanged on the reverse trip. Each reader still adds document defaults.

The [shared HASH writer](src/io/hash_codec.cpp) omits a local matrix only when it equals the exact identity. An explicit pivot keeps its record even at the origin. Both hosts skip the unit record only for a pair of default millimetre labels. The [WASM adapter](wasm/wasm_core_io_api.cpp) packs 12-byte headers for at most 4,096 owners, followed by the present local matrices. It uses one bit for pivot presence. Values remain on the browser records. The [WASM matrix](../tests/wasm-contract-matrix.mjs) checked 8,193 rows, signed zero, subnormal offsets, invalid buffers, all 49 unit pairs and a successful retry after rejection.

The [native store](src/scene/scene_store.hpp) retains one bit per dense slot for group origins. A [committed move](src/scene/scene_history.cpp) fixes the origins of the moved group and its descendants. Typing a value and completing a preview reach the same freeze operation. Repeated moves can skip traversal of the same frozen branch until the hierarchy changes, a pivot changes or Undo releases a frozen record. The history budget includes only the newly frozen GUIDs in addition to the move. Replay resolves them after dense slot changes and leaves separately moved pivots intact. The browser still holds its own journal.

The [release and private Hub runs](../tests/document-hub.mjs) each covered 558 states per host. Typing 42.25 mm on a parent with one child saved two origins. Undo released both and Escape preserved the Redo branch. Redo restored both. In each direction, the separate two-child transfer checked creation, a move, Undo, Redo, a return to zero and wrapping. The pivot counts were 0, 3, 0, 3, 3 and 3. The return to zero removed the matrix. Other coverage included an authored origin, a later pivot edit, Ungroup and restoration by GUID, a new child, a failed transaction and history accounting across 129 frozen origins.

### Performance

An isolated CPU test ran the two shipping WASM modules and the corresponding installNativeRecords functions with sparse matrices and identity pivots. The author publication and pose hooks were stubbed. It checked ordered records before and after 31 alternating blocks per size. At 8,193 groups all 36,528 entries matched. Medians fell from 34.565 to 30.051 ms and from 33.122 to 29.353 ms when reversing the size and first-build order. P95 changed from 51.396 to 51.996 ms and from 51.329 to 47.209 ms. At 4,096 groups the median went from 15.289 to 13.233 ms and from 14.721 to 13.455 ms. The five- and 512-group medians fell in both controls. This fixture includes fields absent from the U2.3c CPU comparison.

The [paired replay](../tests/ungroup-baseline.mjs) measured 138 series. One launch lost a Windows process counter and was discarded. The two complete rounds flagged 37 and 30 comparisons against U2.3c with eight in common. Against the original baseline the counts were 63 and 73 with 49 in common. With 30 repetitions, only the desktop inspection median in the atomic scenario repeated, from 0.199–0.206 to 0.210–0.229 ms. At 150 samples per launch the medians were 0.210–0.212 and 0.218–0.223 ms. The inspection function sizes did not change. The extra 6–13 microseconds remain unexplained. The thresholds are unchanged.

The [document tests](../tests/document-timings.mjs) measured 160 warm samples per operation and build across two rounds. Each cell shows median and p95 in milliseconds.

| Operation | U2.3c PWA | U2.3d PWA | U2.3c EXE | U2.3d EXE |
| --- | ---: | ---: | ---: | ---: |
| Export | 2.289 / 3.302 | 2.339 / 3.292 | 0.092 / 0.143 | 0.098 / 0.151 |
| Read | 1.005 / 1.373 | 1.035 / 1.678 | 0.086 / 0.116 | 0.110 / 0.148 |
| Open | 30.240 / 44.597 | 30.012 / 44.765 | 0.219 / 0.335 | 0.231 / 0.359 |
| Undo | 4.188 / 4.797 | 4.155 / 4.990 | 0.199 / 0.277 | 0.200 / 0.295 |
| Redo | 4.257 / 4.929 | 4.290 / 4.862 | 0.194 / 0.265 | 0.193 / 0.258 |

Three of eleven initial HASH signals repeated. They concerned desktop export median and read median and p95. Only the two read signals remained in reverse launch order. The move added three 122-byte pivot records and omitting default units saved 28 bytes. The desktop file grew from 1,005 to 1,343 bytes. The read reply grew from 2,797 to 3,701 bytes because both base64 and data hold the same encoded text. Reading the full retained handle 200 times per launch reproduced the higher desktop median. For 768-byte slices at the same offset, desktop medians overlapped at 0.088–0.101 and 0.082–0.102 ms and p95 fell. The larger reply appears to account for much of the difference. The browser read median and p95 also rose in this control at a constant 1,310 bytes. Reopening one fixed 1,310-byte file yielded overlapping median ranges in both hosts. Exporting a fixed scene 200 times per launch produced identical bytes within each launch. The browser median ranges overlapped and desktop medians fell from 0.077–0.084 to 0.073–0.076 ms.

The first history round flagged the browser Redo median, p95 and worst. Only worst desktop Undo was flagged in the second. In reverse launch order the PWA Undo and Redo medians and p95 rose. The desktop Redo median also rose. With 200 samples per launch the desktop history ranges overlapped. With 120 samples on one fixed group, the PWA Undo median rose from 4.064–4.163 to 4.208–4.306 ms. The Redo medians and both p95 ranges overlapped. The small Undo increase needs follow-up.

### Storage and remaining defaults

The evidence includes a CPU allocation baseline for the [desktop writer](src/io/hash_codec.cpp). It tracks requested sizes from ordinary C++ new and new[] on the exporting thread, including the output buffer. It excludes prior scene storage, C allocation, over-aligned allocations, allocator overhead, GPU resources and file I/O. Two measured calls for each size and compression setting gave identical counts and bytes. With 100,003 groups and compression, 795,428 allocations reached a combined live peak of 77,150,596 bytes. The file was 13,643,344 bytes with 16,734,952 bytes of vector capacity. With compression off the peak was 79,635,981 bytes for a 14,948,231-byte result. These counts are separate from process working sets. The next step is to release decoded records during encoding and verify output bytes, retention and failure handling.

On all six saves from the PWA, desktop Open and Save added three records and 155 bytes for the material named Default. The reverse trip added a 12-number camera and 122 bytes. Distinguish runtime material creation from authored names before changing these records. Imported view records and the live desktop camera inspection also need separate checks.

The release pair, standalone editor and both Player exports passed on RTX 2080 Ti with Chromium WebGPU at DPR 1 and desktop DX12. The Windows input tests used Win32 messages on a private desktop at 96 DPI. Four native suites passed 3,072 assertions including nine real files. Other checks included 218 WASM, 171 HASH CPU, seven HASH browser, 36 authoring and 33 history checks. The inventory counted 153 live tools per host and 40 shared routes. The private link and release builds matched in code and WASM.

Relative to [U2.3c](evidence/U2.3c.json), WASM gained one export, 283 raw bytes and 160 gzip bytes. Brotli shrank by 505 bytes. The raw and gzip increases were 1,346 and 397 bytes for index.html, 748 and 571 bytes for Frame.html and 7,661 and 4,612 bytes for Frame.exe. Native section sizes include alignment. Physical Windows input, interactive WebView2, File menu saves and broad manual acceptance remain open.

### Export ownership

On 4,096 groups, sampled V8 heap use rose by 8.09–12.06 MB during PWA export. After release and forced collection, the observed increase was 7,204–76,456 bytes. The WASM heap stayed at 16 MiB. The samples exclude external Blob storage, other processes and unsampled peaks. Object URLs were revoked on success and after a simulated late failure. A retry succeeded.

The desktop accepted a suffix, leading space, extra zero or plus sign on a live transfer ID for both read and release. All four cases released the original file. On the PWA the original remained readable in every case. The next change should require the exact ID for both operations and keep a single copy of the encoded bytes in the reply.

## U2.3 Owner fields and folding

[Measured pair](https://github.com/mozg4D/frame/tree/b9e08c0d5a9ee4e21503f99bf5cdabab2a32f1e9) · [Evidence](evidence/U2.3c.json) · [Reproduction](../tests/NATIVE_TESTING.md#small-document-hash-interchange-u23) · [Test](../tests/document-hash.mjs)

### Branch visibility

On [U2.3b](evidence/U2.3b.json) a folded branch saved 7. The desktop wrote 3 after Open, Ungroup and Undo. The web reader expanded the branch. Both hosts now use [ownerFields](src/io/hash_codec.cpp) to choose the type, name, parent and flags records. The [WASM adapter](wasm/wasm_core_io_api.cpp) reads up to 4,096 rows of 12 bytes per call. Only exact, short ASCII defaults can omit a name. Longer or non-ASCII names keep their full original text. The browser makes no second copy of the name to perform this comparison. It copies the result masks out of scratch before installing the records.

The [native store](src/scene/scene_store.hpp) now retains a single folded bit per dense slot. In the render flags, the same bit number means hover. Relocation, bulk deletion, snapshot restoration and removal of a group carry the document bit separately. The Browser uses it for drawing and input. Fold All keeps the previous state of branches by GUID. A non-copy drop exchanges the fold of its destination with history when the edit expands a folded row. Neighbor folds stay live.

The browser fast visibility path now writes a typed byte and evicts the default record while updating the pose cache. Previously Copy and Save hid the missing type by rebuilding the owner records. The [eight combinations](../tests/document-hash.mjs) passed on the hardware pair after desktop Ungroup and Undo, transfer back and web Open. The [isolated Windows test](../tests/document-hub.mjs) pressed Left over the parent. Neighbor became the second visible row and stayed there after reopening the file. Right restored Leaf to that row. The saved flags changed from 7 to 3 without an Undo step. These tests send Win32 messages to a private desktop at 96 DPI.

### Cost and validation

The two [budget comparisons](../tests/ungroup-budget.mjs) across 138 series raised 33 and 37 signals against U2.3b. Twelve recurred, including browser Redo and desktop rollback. None met the recurrence test again with 30 repetitions and reversed launch order within the four-launch control. Against the original baseline there were 89 and 57 flags with 45 in common. Those longer-term differences remain visible. No threshold changed.

The [five-owner fixture](../tests/document-timings.mjs) produced the following warm times in milliseconds across the two rounds, 160 samples per build and host. The value after the slash is p95.

| Operation | U2.3b PWA | U2.3c PWA | U2.3b EXE | U2.3c EXE |
| --- | ---: | ---: | ---: | ---: |
| Export | 2.321 / 3.867 | 2.405 / 3.526 | 0.110 / 0.185 | 0.099 / 0.170 |
| Read | 1.018 / 1.947 | 1.041 / 1.399 | 0.094 / 0.151 | 0.090 / 0.141 |
| Open | 30.109 / 45.111 | 29.794 / 45.009 | 0.259 / 0.440 | 0.230 / 0.348 |
| Undo | 4.215 / 5.513 | 4.170 / 4.956 | 0.206 / 0.307 | 0.206 / 0.296 |
| Redo | 4.300 / 5.370 | 4.216 / 4.753 | 0.201 / 0.305 | 0.199 / 0.295 |

The first HASH round flagged the browser read median and worst Open. Only the browser export median was flagged on the repeat. It also rose when running U2.3c first and last, from 2.300–2.313 to 2.371–2.487 ms. That control also flagged browser export and read p95 and worst desktop Open. Reading one retained handle 200 times per launch produced overlapping median and p95 ranges. One read trial changed process membership and was discarded. Reopening the same 1,310 bytes 200 times gave overlapping median ranges on both hosts. In a separate run of 200 exports per launch from an unchanged scene, every read returned exactly the original bytes for that launch. The PWA export median rose from 1.637–1.671 to 1.683–1.731 ms. Its p95 ranges overlap. The EXE median ranges overlap, with a worst single export of 0.645 ms. Keep the browser export median under review.

Both history rounds and the reverse control passed with zero flags against U2.3b. A longer desktop run with 200 calls per operation per launch showed small increases for both medians, Undo from 0.1825–0.1842 to 0.1848–0.1869 ms and Redo from 0.1794–0.1814 to 0.1825–0.1833 ms. Worst Redo also rose. Both p95 ranges overlap. Continue checking the desktop history differences from U2.3b when changing the journal.

A separate CPU check ran both shipping WASM modules and their own installNativeRecords functions. It compared ordered entries before and after 31 alternating blocks per size. Author publication and pose work were stubbed. The five-row median rose by 0.00056 ms and by 0.00038 ms in the reverse control. The 512-row results changed sign. At 4,096 groups the medians were 12.518 to 12.521 ms and 12.224 to 12.549 ms. At 8,193 groups they were 27.153 to 28.648 ms and 26.458 to 27.617 ms. The latter run also showed a p95 rise from 42.147 to 46.625 ms. The added cost for large owner lists merits further measurement with the remaining fields.

The pair passed the offline editor checks, both Player exports, the private traces, 553 existing Hub states on each host and the folded branch test. Hardware was an RTX 2080 Ti running WebGPU and DX12 at DPR 1. Other checks passed with 3,061 assertions across four native suites including nine real files, 217 WASM cases, 171 HASH CPU cases, 36 authoring cases and seven HASH browser checks. The inventory found 153 live tools per host and 39 shared routes. Release and private link builds matched in code and WASM.

Compared with [U2.3b](evidence/U2.3b.json), WASM grew by one export, 316 raw, 170 gzip and 572 Brotli bytes. The raw and gzip increases were 1,487 and 409 bytes for index.html, 768 and 568 bytes for Frame.html and 3,546 and 2,096 bytes for Frame.exe. PE sections include alignment.

### Next discrepancy

After a 42.25 mm move the PWA writes identity pivots for Parent, A and B. Undo clears all three. Redo, moving back to zero and wrapping the children preserve them. The desktop drops them even when reopening the web file. All twelve inspection results agree numerically. The [record comparison](evidence/U2.3c.json) also found that only the EXE stores default millimetre units. Compare actual record presence on the next change. Desktop export storage, the live camera inspection and document defaults remain open. Physical Windows input, interactive WebView2, File menu saves and broad manual acceptance are on hold.

## U2.3 Metadata encoding

[Measured pair](https://github.com/mozg4D/frame/tree/68f0c33c015d38f061bf688c64f7c4ac1d6aad1e) · [Evidence](evidence/U2.3b.json) · [Reproduction](../tests/NATIVE_TESTING.md#small-document-hash-interchange-u23) · [Test](../tests/document-hash.mjs)

### One record encoder

The desktop and WASM use [appendHashRecord](src/io/hash_codec.cpp) for the 26-byte header and the encoded data. Both also use `encodeHashBlock` to decide whether to apply prediction and gzip. This includes the separate block bridge and chunks of large native records. The [browser adapter](../index.html) packs contiguous CPU metadata in windows of up to 512 entries or 256 KiB of input. A GPU readback or a value of at least 65,536 bytes ends the window. Clipboard and both output paths take a copy before yielding. The existing 4 MiB write limit still applies.

The shared export was absent in U2.3a. The previous and current pairs both passed byte comparisons for all common addresses in [the two documents](../tests/document-hash.mjs). After saving in the PWA, opening and saving on desktop preserved 19 records (944 bytes) for the hierarchy and 23 (877 bytes) for the names. In the other direction, the corresponding counts were 21 (977 bytes) and 25 (910 bytes). Both hosts passed all 13 subsequent editing states each way. We still need to reconcile which fields get omitted.

[CPU checks](../tests/hash-cpu.mjs) covered lengths 127, 128, 65,535 and 65,536, offsets and short inlined records against a fresh index, failed writes and the sink limit. The 4,002 small records took eight calls per path. The browser exercised the batch and large block paths together on a real model.

### Timing and size

The [Node comparison](evidence/U2.3b.json) loaded the shipping WASM and JS of each revision. It verified identical bytes and alternated 31 measured blocks after seven warmups. The 4,096-group fixture contains 16,385 records and 935,488 bytes. These medians in milliseconds cover metadata packing, excluding GPU readback and disk writes.

| Groups | Blob, previous → current | Writable, previous → current |
| ---: | ---: | ---: |
| 5 | 0.172 → 0.037 | 0.239 → 0.057 |
| 512 | 14.338 → 2.561 | 4.718 → 2.592 |
| 4,096 | 149.868 → 19.476 | 38.166 → 21.388 |

Warm API timings in milliseconds for a five-group document, with 160 calls per host and build over two rounds.

| Host and call | Median | p95 |
| --- | ---: | ---: |
| PWA export | 10.446 → 3.149 | 13.200 → 6.410 |
| PWA read | 1.935 → 1.614 | 3.011 → 4.588 |
| PWA open | 39.444 → 40.010 | 48.954 → 45.845 |
| EXE export | 0.1365 → 0.1295 | 0.254 → 0.206 |
| EXE read | 0.1140 → 0.1075 | 0.212 → 0.189 |
| EXE open | 0.3631 → 0.3543 | 0.559 → 0.586 |

The two rounds ran at different speeds. The PWA export median fell from 5.99–7.20 to 2.37–2.61 ms in the first and from 11.90–12.01 to 3.73–3.77 ms in the second. The slower rounds have a large influence on the pooled figures. The worst desktop Open was the only HASH metric flagged in both comparisons. The slowest web read increased from 4.139 to 21.879 ms.

With 60 calls and launch order reversed, the browser export medians were 2.812–3.426 vs 7.280–7.616 ms. The browser's worst read and all three Open metrics rose. Desktop export p95 and maximum, read p95 and Open median and maximum rose. One attempt lost a process and an earlier command selected a different fixture. Both are excluded. A control then read a retained export 200 times per launch, verifying every response. The previous and current p95 ranges overlapped on each host.

A second control reopened precisely the same 1,310 bytes in all eight launches, 15 warmups and 200 calls per launch without intervening saves. Web medians overlapped at 33.348–33.476 vs 33.398–33.442 ms. The slowest current p95 reached 47.380 ms vs 39.574 ms previously. Desktop Open medians increased from 0.187–0.204 to 0.229–0.230 ms, with maxima of 0.785–0.858 ms vs 0.592–0.604 ms. The desktop reader did the same work on the same bytes. Keep this small increase under review along with history and the web read stalls.

The two 138-series comparisons flagged 86 and 14 metrics relative to U2.3a, with five in common. A control with 30 repetitions per launch found overlap in the browser median for implicit ungroup, p95 and maximum for group creation within an atomic call, and the worst desktop rejection of an empty target list. Desktop p95 for the rejection was lower in both control launches. One browser creation still reached 47.450 ms. No metric stayed above both prior launches. Relative to f0c7990 there were 106 and 142 flags with 105 in common. Keep this historical difference visible. No threshold changed.

The separate history comparisons both flagged the four Undo and Redo medians and desktop Redo p95. Combined web Undo and Redo medians rose from 5.631 and 5.753 ms to 6.245 and 6.217 ms. The desktop medians rose from 0.285 and 0.256 ms to 0.381 and 0.304 ms. With 60 repetitions and launch order reversed, only desktop Redo median remained higher, at 0.2584–0.2728 vs 0.2504–0.2507 ms. A further desktop-only run with 200 calls per action per launch again showed higher medians for Undo (0.2504–0.2563 vs 0.2392–0.2436 ms) and Redo (0.2262–0.2303 vs 0.2213–0.2214 ms). The intervals for Redo p95 overlap. These are real increases in observed round trips. This release changed no native history source and the 29 measured native function lengths from U2.3a were unchanged, including replay and dispatch. Neither observation isolates the cause. Recheck this difference at the next history change. Only complete runs with stable process membership are included. Two initial history runs were discarded when the Windows counters lost a process.

The release and private input traces covered 553 states per host, with isolated Chromium, DX12 and Win32 messages on a private desktop at DPR 1 on RTX 2080 Ti. The release pair, offline editor and both Player exports passed. Four native suites covered 2,972 assertions and nine real files. Additional checks included 216 WASM, 171 HASH CPU and seven HASH browser checks. The inventory identified 153 live tools per host and 38 shared routes. The measured code and WASM matched the private link build.

Compared with [U2.3a](evidence/U2.3a.json), WASM gained one export, 1,928 raw and 753 gzip bytes. Brotli shrank by 290 bytes. index.html grew by 3,351 raw and 908 gzip bytes. Frame.html grew by 2,216 raw and 1,675 gzip bytes. Frame.exe shrank by nine raw bytes and grew by 1,412 gzip bytes. Its section sizes include alignment. No exception was adopted.

### Remaining work

The [visibility and folding check](evidence/U2.3b.json) clicked visibility in Chromium. The fast path staged a record with no type. Copy rebuilt the byte record and saving retained the hidden value 2. Folding a branch saved 7 on the web. The desktop reopened and wrote 3, expanding the branch on the next Open. Opening the original directly preserved the fold. Move this document state out of the desktop UI and test the full set of flags. Keep the renderer hover bit separate.

The API still retains a full desktop export. Group fields, explicit identity pivots, default omissions and temporary memory remain open. The desktop live camera inspection differs from the saved pose. Physical Windows input, interactive WebView2, native File menu saves and broad manual acceptance remain on hold.

## U2.3 HASH interchange

[Measured pair](https://github.com/mozg4D/frame/tree/389551098c900198904e13d39076d40c2c914f4e) · [Evidence](evidence/U2.3a.json) · [Reproduction](../tests/NATIVE_TESTING.md#small-document-hash-interchange-u23) · [Test](../tests/document-hash.mjs)

### Order and continuation

The [previous pair](#cross-save-baseline) changed the object order on desktop export. Eight direct checks failed with compression on and off. The EXE now reads `SceneStore::authoredSlots` without sorting another list of handles or walking the tree. Both hosts use [writeOwnerIds](src/io/hash_codec.hpp) to write each ordered 16-byte ID. The browser uses one scratch allocation capped at 128 KiB for 4,096 IDs per call. The output is the existing ID record. The save and clipboard paths share the adapter.

The test transfers a five-group HASH in 131-byte reads. It checks offsets, final length, EOF and release. A separate reader verifies Z, Group, B, A, P before either host opens the file. The EXE opens a path and the PWA opens a same-origin URL. The PWA wrote 1,310 bytes in ten reads and the EXE wrote 1,005 in eight. Both hosts clear selection and history on Open.

Both directions passed the same 13 subsequent comparisons. Selecting B and Z aligns the editing sessions. Removing P gives B, A, Z, Group and removing the wrapper gives Z, B, A. Undo and Redo retain IDs, parents, local and world frames, pivots, order, focus and selection. After 100 edits, a failed atomic batch preserves X = 100 mm. A successful pair of moves ends at 202 mm. One Undo and a second failure leave Redo available. Redo restores 202 mm at depth 101. The parent started at 42.25 mm.

### Names and views

An empty name used to become Scene. The [desktop writer](src/io/hash_codec.cpp) now distinguishes an empty text record from an omitted default. The [web decoder](../index.html) retains a leading U+FEFF. Both readers preserve the seven hidden and disabled groups, including whitespace, Cyrillic, non-BMP and compressed text.

An intermediate desktop build replaced the 12 and 23 value cameras with a default 27 value array. Orbit depth jumped from 987.269 to 95,000 mm. API export now preserves every saved Float64 after a position edit. Layout and shading changes extend the record as needed. A second desktop save after activating Top previously changed the perspective mode in four CPU checks. Restore the active pane before applying its mode and omit redundant defaults. Reopening on the web preserves the pose within 1e-9 and layout and modes exactly.

### Timing and size

The [ID list comparison](evidence/U2.3a.json) ran the previous JS conversion and the new release WASM bridge under Node. It compared output bytes, alternated order and measured 51 blocks per list size after ten warmups. Median milliseconds fell from 0.00132 to 0.00113 for five owners, 0.948 to 0.249 for 4,096 and 24.675 to 6.104 for 100,003. This isolates the CPU cost of one record.

Warm API round trips on the five-group document in milliseconds, previous to current. The two rounds give 160 values per host and build. Each saves a freshly created document.

| Host and call | Median | p95 |
| --- | ---: | ---: |
| PWA export | 6.081 → 6.073 | 8.646 → 8.672 |
| PWA read | 1.067 → 1.077 | 2.853 → 2.654 |
| PWA open | 42.720 → 42.878 | 44.317 → 44.424 |
| EXE export | 0.0887 → 0.0899 | 0.131 → 0.145 |
| EXE read | 0.0865 → 0.0875 | 0.110 → 0.133 |
| EXE open | 0.2117 → 0.2187 | 0.344 → 0.385 |

The earlier EXE saved a different owner order. These timings include the transport and do not establish faster end-to-end saves. Reversing launch order with 60 calls per launch flagged the worst browser export, the median and worst browser read and the worst desktop read. The two export median ranges overlapped. A further control kept one file open per launch and repeated the same read 200 times. The previous and current p95 ranges overlapped on both hosts. Each of the 1,600 timed responses matched the initial read of its handle. Keep the variable read times under review.

The two 138-series comparisons flagged 11 and 88 values against U2.2v. Four appeared twice. The browser p95 and maximum for a position change and rejection of mixed targets matched at ten repetitions. None repeated in the control with 30 repetitions per launch. The range of p95 for position went from 17.695–18.170 ms to 17.441–17.653 ms. Relative to f0c7990 there were 39 and 147 flags with 38 recurring. The historical comparison spans substantial changes in work and results. Retain these review signals. No budget was relaxed.

Neither the HASH nor the Undo and Redo fixture flagged the same measure in both 40-call rounds. Combined desktop Undo median fell from 0.227 to 0.213 ms while p95 increased from 0.347 to 0.388 ms. The second round lost process counters during one history launch and was rerun in full. Only stable process sets are included.

The release and private input runs covered 553 states per host on RTX 2080 Ti at DPR 1 with isolated Chromium, DX12 and a private Windows desktop. The release pair, standalone editor and both Player exports passed. Additional checks included 2,950 native assertions in four selected suites with nine real HASH files, 215 WASM checks, 169 HASH CPU checks and seven browser checks. The inventory counted 153 live tools per host and 37 shared routes. The private link build matched the release code and WASM.

Compared with [U2.2v](evidence/U2.2v.json), WASM grew by one export, 1,149 raw bytes and 301 gzip bytes. Brotli shrank by 25 bytes. The EXE grew by 1,082 bytes, index.html by 1,300 and Frame.html by 844. Individual EXE section sizes include alignment. No exception was adopted.

### Remaining work

The desktop API still builds the full HASH buffer before sending parts. The PWA and EXE still have separate group record and encoding decisions. An immediate save after cross-open retained every common record byte in the five-group fixture. The desktop added default units and material records and omitted three identity pivots. The PWA dropped default units and added a camera on the reverse path. Share the writer and measure the temporary storage before closing U2.3.

Live desktop `scene.inspect.view.camera` still differs from the saved perspective. These checks cover API persistence. Interactive navigation, native File menu saves, physical Windows input and interactive WebView2 remain unverified. Hold broad manual acceptance.

## U2.2 Replay order

[Measured pair 4d00048](https://github.com/mozg4D/frame/commit/4d000482e95c28a42bf22f2eadadeb31d276bf8f) · [Receipt and samples](evidence/U2.2v.json) · [Reproduction](../tests/NATIVE_TESTING.md#small-document-hierarchy-u22)

The [previous browser](evidence/U2.2u.json) compared UI, metadata and geometry sequence numbers separately when preparing and applying an entry. A private test replaced the UI serial with the position serial in a two-command batch. Both orders advanced in both directions. This is a synthetic fault. No ordinary producer of duplicate serials is known.

[The command service](src/editor/command_service.cpp) now selects the transaction and returns the traversal order. The desktop supplies one dense operation vector. Validation and replay consume the same range and direction. Rollback schedules the private entries and their operations. No index allocation is required for a dense entry.

The PWA passes the top run of each stack as pairs of Float64 serials and transaction IDs. The core merges them in linear time using one caller-owned 32-bit index per record. A nonempty transfer makes one WASM call and retains the resulting indices for admission and publication. Each write checks the expected serial. The host still owns the UI, metadata and geometry records. No scene payload enters the scheduler.

The browser rejected eight attempts with an ambiguous serial and completed all four repaired transfers. The [WASM tests](../tests/wasm-contract-matrix.mjs) compared 4,374 arrangements with a flat timeline and checked invalid input lengths, serials and split transactions. The release packaging script now reads command numbers only from the `Operation` enum. The earlier scan also read numeric parameter defaults. Seven isolated deployment cases verified that the command table stayed intact and invalid definitions failed.

The isolated [CPU fixture](evidence/U2.2v.json) used the actual browser adapter and release WASM under Node. It includes allocation, packing, one crossing, the merge and retrieval of the ordered references. Median Undo / Redo times were 0.67 / 0.66 µs for one record, 0.79 / 0.79 µs for three, 1.75 / 1.73 µs for 30 and 37.41 / 37.54 µs for 1,000. Each size and direction used 30 warmups and 101 timed blocks. The caller span takes 20 bytes per candidate record. This measurement excludes taking snapshots, applying edits and rendering.

### Replay after a parent change

A second private test put a mesh under a group's GUID between edits. The original kind check covered a direct group removal. A preceding reparent supplied a projected link and bypassed the check. In a batch with an unrelated position, both Undo and Redo removed the mesh and changed X on the other object. Replay now verifies the kind of the projected row before publishing the first change, including when a preceding step has restored the group.

Both failed requests kept the mesh, its parent, the other object's position, both depths and the memory charge. Undo kept 1,399 bytes and X = 42.25 mm. Redo kept 1,396 bytes and X = 0. Direct and projected tests rejected eight transfers and succeeded after repair. The desktop test used an actual replacement mesh and checked revisions and selection.

### Private trace

The isolated Hub trace counted calls inside `editor::replayOrder`. The API sequence produced 15 Undo and 15 Redo plans per host. The keyboard sequence produced seven and five. A group created, moved and removed within one batch produced two of each. A failed nested batch used one merged rollback plan in the PWA. The desktop scheduled the list of four entries and one operation range per entry, five plans in all. No observed plan lacked a command owner.

### Timing review

Each of two rounds passed 12 isolated launches and 138 series. Compared with U2.2u, the budget check flagged 16 metrics and then 13. Five repeated on the web. These were the worst group creation, p95 and worst rejection of an unknown command, and p95 and worst scene reset. Compared with the original build, the check flagged 11 and 36 metrics, with seven repeats. The longer control ran both web scenarios 30 times per launch. Only the worst creation time remained separated, at 19.5103 and 19.4738 ms before and 20.1201 and 23.5299 ms after. Each launch included 210 creations. With the current version first and last, maxima overlapped at 22.5661 and 20.2805 ms before and 21.7726 and 22.1977 ms after. The first control's medians were 16.441 and 16.429 ms before and 16.4302 and 16.4682 ms after.

The group reply fixture flagged six metrics and then two, with no repeat. Across 160 calls per operation per build, browser group and ungroup medians moved from 13.2442 and 17.2762 to 13.282 and 17.2674 ms. Desktop medians moved from 0.0955 and 0.1081 to 0.0932 and 0.1079 ms. Median reply sizes were unchanged.

The history fixture flagged three metrics and then none. Across 160 measurements per build, browser Undo and Redo medians moved from 4.1291 and 4.2098 to 3.963 and 4.1064 ms. Desktop medians moved from 0.1959 and 0.1935 to 0.1984 and 0.1936 ms. One launch of both the original and the previous web build had much higher latency in the second round. Browser Redo p95 moved from 7.3407 to 4.7148 ms in the combined sample. With the current version first and last and 60 samples per launch, the previous Redo p95 values were 5.183 and 5.9052 ms and the new ones were 5.5237 and 5.1162 ms. Worst times moved from 5.5682 and 6.788 ms to 6.3594 and 5.7997 ms. This control did not separate the two builds. It does not establish a speedup over U2.2t. The timing limits are unchanged.

### Verification and size

The release and trace Hub runs each checked 553 states per host on RTX 2080 Ti at DPR 1. The release pair passed U0, standalone and both Player checks. Three native CPU suites passed 2,834 assertions. The 214 WASM checks, polygon gestures on hardware, syntax, web sync, CPU Scene Control, history, affine, transform notifications, HASH, focused animation and texture checks, inventory tests and budget self-test passed. The inventory covered 153 commands and 36 shared routes. The private link maps agreed with release code and WASM.

Relative to U2.2u the page added 781 raw / 371 gzip-9 bytes, the standalone editor 1,584 / 1,358, the EXE 2,477 / 2,146 and WASM 1,712 / 816. WASM added one export and 1,365 Brotli-11 bytes. Native code grew by 1,536 bytes and the overlay by 941. The service worker retained its size. Relative to `f0c7990` the increases were 63,769 / 18,668 for the page, 327,338 / 178,493 for the EXE and 114,020 / 18,428 for WASM, with 19 more exports and 15,389 extra Brotli-11 bytes.

### Cross-save baseline

Both releases created the same flat order Z, Group, B, A, P. The PWA wrote this sequence into the binary HASH owner list. The EXE wrote P, Z, Group, B, A. The [desktop exporter](src/io/hash_codec.cpp) switches to a tree traversal when the scene has a custom sibling order. This is visible on the very first promotion after opening the file. Removing P gives Z, Group, B, A instead of B, A, Z, Group.

The [probe](evidence/U2.2v.json) found the changed order in six comparisons from EXE to PWA. For each GUID, the parent, local frame and world frame agreed. Opening cleared selection and history on both hosts. Selecting B and Z aligned both sessions for subsequent edits. The PWA-to-EXE sequence preserved all rows through two promotions and their Undo and Redo cycles. The small transfer used `includeData`. U2.3 still needs streamed transfers and a common writer. Broad manual acceptance remains on hold.

## U2.2 Position replay and history limits

[Measured pair 78a675d](https://github.com/mozg4D/frame/commit/78a675dd0ef1a009ea593768078c77a8898b5847) · [Receipt and samples](evidence/U2.2u.json) · [Reproduction](../tests/NATIVE_TESTING.md#small-document-hierarchy-u22)

The [previous browser](evidence/U2.2t.json) advanced the journal in eight attempts to restore a position whose owner had disappeared. Replaying one move also overwrote independent edits to the owner, its parent and a child. A selection that referred to the missing owner could mask the first defect.

The PWA now checks position owners alongside hierarchy changes in replay order before making the first write. It rejects all 16 attempts, including repeated requests, and completes eight retries after repair. The [desktop tests](src/tests/main_tests.cpp) exercise the corresponding projection. Both hosts can undo and redo a batch that creates a group, moves it and removes it again. In the private Hub trace each host entered the position writer once in the batch and four times in history. Three writes were forward and two were inverse. All five had a command owner.

The PWA retains the owner GUID, the two translation endpoints and only those pivots that the move froze. [The portable writer](src/editor/position.cpp) applies the endpoints to the live local frame. An independently edited pivot survives both directions. Active gestures keep the temporary state required to cancel. Eight browser exchanges check the live basis, pivot, parent and child frames, including a shear term of 2^-42.

### Browser history charges

The first edit sets world X to 42.25 mm and freezes missing pivot defaults. The test then clears history and sets X to −13.5 mm. It checks both endpoints and the raw frame records on Undo and Redo. The values are bytes charged to edit history.

| Scene | First edit, U2.2t | First edit, U2.2u | Second edit, U2.2t | Second edit, U2.2u |
| --- | ---: | ---: | ---: | ---: |
| One object | 2,806 | 748 | 3,190 | 336 |
| Parent, owner, one child | 6,434 | 860 | 7,010 | 336 |
| Parent, owner, 33 children | 67,604 | 4,444 | 74,324 | 336 |

### Oldest retained action

A parent change and a position in the same batch could previously split at the history limit. Evicting only the other half still let an older snapshot undo changes across the missing step. The PWA now retires every earlier action on the affected branch through the complete evicted transaction. It defers trimming the opposite branch until the exchange ends.

Both 500-step runs exhausted Undo exactly at the retained boundary. The parent link and X = 42.25 mm survived an extra Undo, then all 500 steps replayed. Private one-step and two-step cases cover both journal orders, an older unrelated edit, ordinary and atomic changes, and pressure from a mesh edit. The CPU cases also cover UI byte limits, archived geometry, Redo and release of the active GPU record.

### Group name storage

The [Linux job for U2.2t](https://github.com/mozg4D/frame/actions/runs/51626875150/job/159576236376) found five failures on clearing a long group name. We reproduced all five with GCC 15.2 and libstdc++ on Windows. Assigning an empty string could retain the old capacity on both the live and archived rows. Swapping the strings when setting the name and capturing the removed group releases that storage. All 1,834 assertions in the same portable suite then passed with both GCC and MSVC.

### Timing review

Each of two rounds passed 12 isolated launches and 138 series. One launch with unavailable Windows counters was discarded and repeated. Relative to U2.2t the budget check flagged 47 metrics in the first round and 17 in the second. Three repeated, covering the worst browser atomic Undo time and desktop p95 and worst time for explicit promotion. The historical comparison against the original build flagged 47 and 22 metrics, with 14 repeats. Two more launches per build ran 30 repetitions of the affected scenarios, with U2.2t first and last. None of the three remained separated. The worst browser atomic Undo was 16.1789 and 15.1191 ms on the previous pair and 14.2872 and 14.6374 ms on the new one. Desktop explicit promotion p95 was 0.1776 and 0.1866 ms before and 0.1936 and 0.153 ms after.

The group reply fixture flagged four metrics and then two. Only the browser median for `scene.update` repeated. Pooling 160 samples per build, its median went from 3.3298 to 3.4553 ms and p95 from 4.2596 to 4.4363 ms. The browser median for explicit promotion moved from 17.258 to 17.3084 ms. With the current web build first and last and 60 samples per launch, the previous update medians were 3.2073 and 3.1816 ms and the new ones 3.0508 and 3.2877 ms. The median separation did not persist. This control flagged p95 for update and explicit promotion.

The history fixture flagged six metrics and then four. Browser Redo p95 and worst time repeated. Across 160 measurements per build, browser Undo and Redo medians moved from 3.9995 and 4.0838 to 4.0609 and 4.1782 ms. Desktop medians moved from 0.1956 and 0.1922 to 0.2006 and 0.1954 ms. Browser Redo p95 went from 4.5265 to 5.0774 ms. A reversed browser control with 60 samples per launch measured Redo p95 at 4.3055 and 4.5162 ms before and 4.7459 and 4.6019 ms after. The worst times were 4.6573 and 4.6845 ms before and 5.3787 and 7.3159 ms after. Both increases persisted. The control also flagged Undo median, p95 and worst time. These figures include the browser and API round trip. Keep this regression visible through the replay work. The timing limits are unchanged.

### Verification and size

Both the private and release Hub runs covered 553 states per host on RTX 2080 Ti at DPR 1. The release pair passed U0, standalone and both Player checks. Three MSVC suites passed 2,805 assertions. The browser polygon gesture tests passed on buffer and paged storage with no WebGPU validation errors. The 213 WASM checks, syntax, web sync, CPU Scene Control, history, affine, transform notification, HASH, focused animation and texture checks, inventory tests and budget self-test passed. The inventory covered 153 commands and 35 shared routes. Private link maps agreed with release code and WASM.

Relative to U2.2t the page added 2,354 raw / 1,243 gzip-9 bytes, the standalone editor 1,656 / 1,226 and the EXE 1,247 / 1,249. Only the overlay changed size in the EXE. WASM retained its raw and gzip-9 size and export count and shrank by 327 Brotli-11 bytes. The worker retained its size. Relative to `f0c7990`, raw / gzip-9 increases were 62,988 / 18,297 bytes for the page, 324,861 / 176,347 for the EXE and 112,308 / 17,612 for WASM, with 18 more exports and 14,024 extra Brotli-11 bytes.

**U2.2 remains open.** The two hosts still decide replay order independently. The desktop walks one entry in forward or reverse order. The PWA compares UI, metadata and geometry sequences, then merges the projected dependencies again. A private browser fixture assigned the same serial to a UI record and a position. Both orders advanced in each direction. This test injects a fault directly into the journal. No public path that produces duplicate serials is known. Move that decision into portable code and use one order for admission and execution. Keep separate host storage visible until the remaining writes have been demonstrated. Broad manual acceptance remains on hold.

## U2.2 Live group properties

[Measured pair e9e9ef5](https://github.com/mozg4D/frame/commit/e9e9ef521a9cb30830244767ab1ee7ee590cf2d5) · [Receipt and samples](evidence/U2.2t.json) · [Reproduction](../tests/NATIVE_TESTING.md#small-document-hierarchy-u22)

The [previous pair](evidence/U2.2s.json) disagreed when a group acquired new properties without another history entry. Both restored its parent. The desktop restored the earlier name, flags, local frame and pivot on every exchange. It also removed an unrelated mesh that occupied the original GUID. The PWA already kept all 12 sets of live properties and refused four attempts to remove the wrong object kind.

Both editors now call [`editor::writeGroupPayload`](src/editor/parent_edit.cpp) to create, capture and restore group properties. The writer distinguishes an explicit empty name from the creation default. It keeps storage units and optional frames intact. The [desktop journal](src/scene/scene_hierarchy.cpp) prepares the final slots before changing the document, moves live names into the entry on removal and adjusts retained heap bytes. The browser packs the affected rows into one WASM span. Each eight-byte header precedes optional sets of 12 Float64 values for the local frame and pivot and a UTF-8 name padded to eight bytes. The UI keeps ownership of fold state and host resources.

The desktop now preserves all 12 property sets across two cycles of creation, wrapping and promotion of single, empty and multiple groups. The projected kind check blocks both compound transfers before the unrelated position entry can change the scene. The [browser checks](../tests/document-hierarchy.mjs) also retry after repair. Both hosts recorded 17 creations, ten captures and nine restores in the private Hub replay. Every call had a command owner. Trace and release runs each covered 548 states per host on RTX 2080 Ti at DPR 1.

### Promotion and history size

A [native CPU benchmark](evidence/U2.2t.json) measured promotion of two interleaved children at three sizes. Each build ran twice, in opposite order, with five warmups and 80 samples per launch. The test excludes input, rendering and command transport.

| Version and rows | Forward median / p95, ms | Undo median, µs | Redo median, µs |
| --- | ---: | ---: | ---: |
| U2.2s, 5 | 0.0071 / 0.0102 | 2.4 | 2.0 |
| U2.2t, 5 | 0.0063 / 0.0068 | 2.4 | 2.0 |
| U2.2s, 1,029 | 0.0377 / 0.058 | 2.4 | 2.5 |
| U2.2t, 1,029 | 0.0432 / 0.0534 | 3.3 | 3.5 |
| U2.2s, 100,005 | 3.40145 / 5.4814 | 4.75 | 51.8 |
| U2.2t, 100,005 | 3.04875 / 4.8246 | 4.85 | 52.05 |

Both CPU builds charged 15,408 bytes at every size. Desktop replay at 1,029 rows took about one extra microsecond in each direction. The browser charged 214 / 424 / 214 bytes for creation, 738 / 948 / 738 for wrapping and 1014 / 820 / 1014 for promotion, measured at commit, Undo and Redo. Adding 32 unrelated rows left each charge unchanged.

### Timing review

Two rounds each passed 12 isolated launches and 138 series. The budget check requested review for 31 and 36 metrics relative to U2.2s. Nine repeated, covering browser promotion of an empty group, the desktop position command and six desktop medians in the atomic scenario. The historical comparison against the original build flagged 31 and 36 metrics, with 20 repeats. Two more launches per build used 30 samples per scenario, with U2.2s first and last. Only desktop atomic Redo remained separated. The previous medians were 0.5943 and 0.5519 ms, the new ones 0.5978 and 0.6189 ms. This remains a performance observation.

The group reply fixture flagged five metrics and then three. Only browser creation p95 and worst time repeated. Pooling 160 samples per build, the median went from 18.7847 to 18.8727 ms and p95 from 19.5397 to 19.9496 ms. The median for explicit browser promotion went from 17.3608 to 17.2672 ms. A reversed web control with 60 samples per launch put U2.2t first and last. Creation p95 remained higher, at 21.1778 and 20.5536 ms against the previous 20.0911 and 20.308 ms. The worst time also stayed higher. This is a repeatable increase in that fixture. The measurement includes API and UI work and does not isolate the payload writer.

The first history run had no signals and the second had three. Across 160 samples per build, browser Undo and Redo medians moved from 4.2278 and 4.3371 to 4.1782 and 4.2361 ms. The corresponding desktop medians moved from 0.1969 and 0.1935 to 0.1972 and 0.1922 ms. The timing limits are unchanged.

### Verification and size

The release pair passed U0, standalone and both Player checks. Three native CPU suites passed 2746 assertions. The 213 WASM checks, syntax, web sync, CPU Scene Control, history, HASH, focused animation and texture checks, inventory tests and budget self-test passed. The inventory covered 153 commands and 35 shared routes. Private link maps agreed with release code and WASM.

Relative to U2.2s the page added 2929 raw / 695 gzip-9 bytes, the standalone editor 1560 / 1038, the EXE 5192 / 3114 and WASM 950 / 476. WASM added one export and 798 Brotli-11 bytes. The worker retained its size. Native code grew by 3584 bytes, read-only data by 512 and the overlay by 1096. Observed ranges included 252 bytes for `writeGroupPayload` and 715 for `saveGroupPayload`. Relative to `f0c7990` raw / gzip-9 increases were 60,634 / 17,054 bytes for the page, 323,614 / 175,098 for the EXE and 112,308 / 17,612 for WASM, with 18 more exports and 14,351 extra Brotli-11 bytes.

**U2.2 remains open.** The [next regression](evidence/U2.2t.json) uses a private PWA scene. Changing the owner GUID outside history allowed a position record to transfer in both directions. One atomic Undo with a parent edit also went through. When the selection had no reason to reference the owner, all eight single and compound transfers went through, including both orders of a parent edit and two position writes. In a separate experiment, Undo and Redo of position restored an old linear basis and pivot on the owner and overwrote newly authored parent and child frames. Check the owner in replay order and apply the position endpoints to the live frame. Keep the two journal owners visible and hold broad manual acceptance.

A second case uses ordinary calls at the default 500-step browser budget. Attach A to B and place Other at 42.25 mm in one atomic batch. Make 500 more position edits and undo all 500. One more Undo detached A but left Other at 42.25 mm. After 500 parent edits instead, the extra Undo moved Other to zero while A remained attached. The same two partial transfers occur with a private one-step budget. Evict the complete transaction whenever a journal retires one of its parts.

## U2.2 Group order replay

[Measured pair 242c7d4](https://github.com/mozg4D/frame/commit/242c7d4bf73d495347bda18678cf12085c7872ea) · [Receipt and samples](evidence/U2.2s.json) · [Reproduction](../tests/NATIVE_TESTING.md#small-document-hierarchy-u22)

A group can disappear on either side of a history entry. Wrapping creates one row before a child. Promotion removes one or more groups and moves their children into the deleted rows' positions. Anchoring the inverse to the old numeric keys fails when a neighbor returns at a different position. The [prior desktop test](evidence/U2.2r.json) admitted five of six transfers with missing neighbors and misplaced all six repairs.

Both editors now enter [`editor::writeRowOrder`](src/editor/ungroup.cpp) to replay creation, wrapping and promotion. Restoration uses the current position of the next unchanged row. A new group with no anchor goes first. A disappearing group is placed in a trailing run and omitted when publishing the survivor list. This keeps it out of the opposite direction's neighbors. The desktop checks each live GUID before transfer, including before a position step in the same atomic entry. It limits ordinary replay to the affected rows, their neighbors and shifted keys when the structure revision and length of the original entry still match. Intermediate states of a batch and changed documents use the current full order.

The [six cases](../tests/document-hierarchy.mjs) now reject two attempts each without transferring history. Moving the same GUID to the opposite end of the list with a new handle gives 18 correct exchanges per host. A separate native CPU test compared all 5040 orders of two groups, three children and two unrelated rows at key spacings of one and 16. Each of the 10,080 cases checked promotion and three complete Undo and Redo cycles against an independent splice.

The private Hub probes counted one promotion capture and 18 group order exchanges per host. Four non-copy drops still caused four captures and 16 exchanges. All calls in both scenarios belonged to the expected command. Release and trace runs each checked 548 states per Hub target on RTX 2080 Ti at DPR 1.

### Promotion scale

A [CPU benchmark](evidence/U2.2s.json) timed promotion of two interleaved children and both history directions. It used two launches in opposite order with five warmups and 80 measurements per launch. The previous implementation used U2.2r hierarchy and history sources in the U2.2s CPU harness. Counts include the group, its children and two neighbors. Timings exclude rendering, input and command transport.

| Variant and rows | Forward median / p95, ms | Undo median, µs | Redo median, µs |
| --- | ---: | ---: | ---: |
| Previous algorithm, 100,005 | 3.14385 / 3.3205 | 2.0 | 50.1 |
| Search per row, 100,005 | 3.79705 / 5.4134 | 3.6 | 51.2 |
| Reuse the last interval, 100,005 | 3.4803 / 4.368 | 3.5 | 51.1 |
| Fixed limits, 100,005 | 3.35635 / 3.8055 | 3.2 | 51.0 |
| Final, 5 | 0.007 / 0.0075 | 2.3 | 1.9 |
| Final, 1,029 | 0.03685 / 0.039 | 2.4 | 2.5 |
| Final, 100,005 | 3.3516 / 3.8338 | 3.2 | 50.9 |

The first approach searched the displaced rows for every key. The final version skips keys below the first displaced row and narrows the upper bound whenever it finds a closer successor for the last run. It retains the dense slot tie break. The median difference from the previous implementation at 100,005 rows was +0.208 ms. The two bounded variants were close. The forward pass still reads the key array and uses scratch proportional to affected rows. The benchmark charged 15,408 bytes at all three sizes, up from 15,248 with the old algorithm. The isolated Hub fixtures added 32 unrelated rows without changing the measured charges in either editor.

### Timing review

Both rounds passed 12 isolated launches and 138 timing series. The timing gate requested review in both. Against U2.2r it flagged 34 and 26 metrics. Only the worst desktop `scene.inspect` in the common fixture repeated. Its highest previous and lowest current values were 0.2381 / 0.3176 ms and 0.3178 / 0.3495 ms. Two more launches per build with 30 samples each yielded worst times of 0.257 and 0.971 ms for U2.2r and 0.4664 and 0.2574 ms for U2.2s. The separation did not persist. The historical comparison flagged 86 then 101 metrics, including 70 repeats against the original build.

Each group reply run flagged four metrics. Only web creation p95 repeated, at 19.4728 / 19.5274 ms and 19.7451 / 19.8315 ms. Pooled over 160 samples per build, creation p95 rose from 19.6425 to 20.2752 ms. The reversed web control put U2.2s first and last, with 60 samples per launch. Previous p95 values were 19.1549 and 19.1217 ms, current values 19.5737 and 19.3291 ms. Worst time also flagged in this control. This remains a performance observation. The new web insertion helper runs only on replay. The forward create fixture does not call it, so the samples do not isolate a cause.

One web Redo worst time requested review in the first history run. No history metric flagged in the second. A lost process invalidated one collection attempt. The replacement passed the stable membership checks. Across 160 samples per build, the web Undo and Redo medians moved from 4.3718 and 4.442 to 4.2729 and 4.41 ms. Desktop medians moved from 0.2018 and 0.2001 to 0.2084 and 0.2021 ms. Thresholds are unchanged.

### Verification and size

The release pair passed including U0, standalone and both Player checks. Three native CPU suites passed 2695 assertions. The 212 WASM checks, syntax, web sync, CPU Scene Control, history, HASH, focused animation and texture checks, inventory tests and budget self-test passed. The inventory covered all 153 commands and 31 shared routes. Private link maps agreed with release code and WASM.

Relative to U2.2r the page grew by 599 raw / 157 gzip-9 bytes, the standalone editor by 212 / 162 and the EXE by 8853 / 4349. The native change includes 7680 bytes of code, 512 each in read-only data and exception tables and 149 in the overlay. The observed function ranges include 9462 bytes for `applyHierarchy` and 5740 for `exchangeRows`. Worker size was unchanged. WASM kept the same raw size and exports, added one gzip-9 byte and shrank by 953 Brotli-11 bytes. Relative to `f0c7990`, raw / gzip-9 increases were 57,705 / 16,359 bytes for the page, 318,422 / 171,984 for the EXE and 111,358 / 17,136 for WASM, with 17 more exports and 13,553 extra Brotli-11 bytes.

**U2.2 remains open.** A separate [property exchange](evidence/U2.2s.json) changed a live group's name, visibility, enabled state, local frame and pivot without adding a history step. Both hosts restored the parent. The PWA retained all 12 live payloads over two cycles each for creation, wrap, empty, single and two-group promotion. The desktop used the original payload in all 12 cases. This is an injected state change in a private scene. A normal rename has its own history entry. In a second private fixture a mesh replaced a group under the same GUID. The desktop accepted both compound transfers and removed the mesh after changing another position. The PWA refused four attempts and completed each transfer after repair. Check the kind before the first write, share group properties and integrate the two journals before U2.3. Hold broad manual acceptance.

## U2.2 Browser order replay

[Measured pair 8c1dc9d](https://github.com/mozg4D/frame/commit/8c1dc9dd85107e43ddbf03ca3da5a1321992d22f) · [Receipt and samples](evidence/U2.2r.json) · [Reproduction](../tests/NATIVE_TESTING.md#small-document-hierarchy-u22)

The U2.2q desktop accepted four transfers with an absent neighbor. Three of four repairs by stable GUID at a different sort key gave the wrong order. In the new fixture both directions refuse a missing neighbor twice before changing the selection, the parent frame or either stack. Returning that GUID with a new handle at the end of the list gives B, C, Gap, A on Undo. Redo gives Gap, C, A, B for a reorder before the relocated B and B, C, A, Gap for a drop onto B. Reversing again returns the order with the repaired neighbor.

[`editor::writeRowOrder`](src/editor/ungroup.cpp) receives live positions and a following neighbor for each displaced row. It rejects duplicate sources, missing or moving anchors and short output spans. Each consecutive run shares the following untouched neighbor in the inverse. The forward pass subtracts all removed rows before the anchor and adds the number of placements already emitted. Ties preserve journal order. The adapters consume the resulting sparse destination slots and save stable GUIDs in the opposite direction. An independent [list splice](../tests/wasm-contract-matrix.mjs) covered 536 assignments for five rows and malformed calls.

The PWA uses 20 bytes of caller-owned WASM scratch per affected row. It also uses these writes for promotion, exposing the groups to restore as transient trailing slots. The UI streams live references into one replacement array. The desktop projects changed keys and both sets of neighbors when the structure revision of a single drop still matches. It checks the revision before the parent operations and updates it only after successful replay. Otherwise it resolves the current authored order. The complete lookup can still scale with scene size after intervening structural edits.

### Unchanged document scale

The first implementation sorted all authored rows on every desktop transfer. A diagnostic under compilation load showed roughly 4 ms at 100,004 rows. The following [CPU comparison](evidence/U2.2r.json) ran separately after the builds finished. It used the U2.2q hierarchy and history translation units in the first U2.2r test harness, the first implementation and the final optimized CPU library. Each variant performed the same two-row reorder and checked the actual order. The two launches in opposite order supplied 160 warm transfers per direction.

| Variant and rows | Undo median / p95, µs | Redo median / p95, µs | History bytes |
| --- | ---: | ---: | ---: |
| Previous algorithm, 100,004 | 0.4 / 0.5 | 0.3 / 0.4 | 7600 |
| First implementation, 100,004 | 2523.45 / 2931.8 | 2548.6 / 3004.9 | 7664 |
| Final, 4 | 1.2 / 1.3 | 1.1 / 1.6 | 7696 |
| Final, 1,028 | 1.2 / 1.4 | 1.1 / 1.5 | 7696 |
| Final, 100,004 | 1.2 / 1.3 | 1.1 / 1.2 | 7696 |

The final version pays about 0.8 µs extra at the median for these checks. The timer excludes the GUI, GPU, pointer travel and command transport. For the isolated Hub fixtures with six and 38 rows the PWA retained 241 bytes per reorder and 498 per reparent. The EXE retained 7696 in either case. All five charges in each series matched. Both private probes counted four captures and 16 exchanges with zero unowned calls.

### Timing review

Both replay runs passed state checks for 12 launches and 138 timing series. The unchanged timing gate requested review in both runs. Comparisons with U2.2q flagged 35 then nine metrics with no overlap. Comparisons with the original build flagged 46 then 37, including 19 repeats. The group reply check flagged five then six with no overlap. Group history flagged two then one. The repeated PWA Undo median bands were 4.0091 to 4.0274 ms and 4.095 to 4.1097 ms from the highest previous to the lowest current launch. Pooled over 160 samples per build, browser Undo moved from 4.0471 to 4.0857 ms and Redo from 4.141 to 4.1479 ms. Desktop Undo moved from 0.1971 to 0.1965 ms and Redo from 0.1941 to 0.1915 ms.

The extra 60-sample web control put U2.2r first and last. Its Undo medians of 4.1591 and 3.8529 ms bracketed U2.2q at 4.0057 and 4.0167 ms. Undo worst, Redo p95 and Redo worst still requested review. This fixture reverses a wrap. It exercises the existing single-group insertion path. The timings retain all flagged metrics and do not establish a general speedup.

The paired build passed on RTX 2080 Ti at DPR 1, including the U0 controls, standalone editor and both Player exports. Both release and trace tests passed 548 states per Hub target. Three native CPU suites passed 2647 assertions. The 212 WASM checks, syntax, sync, CPU Scene Control, history and HASH checks, focused animation and texture controls, inventory and timing self-test passed. The inventory covers 153 commands and 31 shared routes. The release and private map builds agreed on code and WASM bytes. The public ABI adds `frame_wasm_write_row_order_v1`. The WASM link map exposes that entry. Private probes count calls in the C++ source.

Relative to U2.2q the page grew by 2249 raw / 524 gzip-9 bytes. The service worker held its size and shrank by one compressed byte. WASM grew by 12,200 / 4250 bytes and 3850 Brotli-11 bytes. The EXE grew by 16,331 / 11,061 bytes with 11,776 in the code section and 4555 in the overlay. The standalone editor grew by 6370 / 4844 bytes. Since `f0c7990` the raw / gzip-9 increases are 57,106 / 16,202 bytes in the page, 309,569 / 167,635 in the EXE and 111,358 / 17,135 in WASM with 17 additional exports and 14,506 extra Brotli-11 bytes.

**U2.2 remains open.** A separate [group order test](evidence/U2.2r.json) removed and restored a neighbor outside the journal before wrap Redo, empty group Undo and both directions of single and multi-group promotion. The desktop still accepted five of six transfers with a missing neighbor and produced the wrong order in all six repaired cases. The PWA passed 18 repaired exchanges. Group payloads and the two journals also remain under review. Hold U2.3 and broad manual acceptance.

## U2.2 Browser drop history

[Measured pair 9577611](https://github.com/mozg4D/frame/commit/9577611e0cfe6e5dd3ca8a679b3f2377004f0f6c) · [Receipt and samples](evidence/U2.2q.json) · [Reproduction](../tests/NATIVE_TESTING.md#small-document-hierarchy-u22)

In authored order B, C, Gap, A, the row C belongs to A. Dragging A before B produces C, A, B, Gap. Dragging it onto B produces B, C, A, Gap, with A at local X = -42.25 mm and world X = 0. Both Undo and Redo must keep an unrelated row and any fold change made on that row since the last command.

U2.2p replaced the neighboring row and lost the fold on all 16 browser exchanges. With the GUID of Gap changed outside the journal, an order-only Undo also went through. The [new controls](../tests/document-input.mjs) require two rejections, a repaired retry and Redo. They also check that opening a folded destination remains reversible.

The PWA uses the complete moving set from `editor::moveRows`. It records a displaced GUID and its following unchanged neighbor, the selection, the parent edits and a fold only if it opened the destination. A pure reorder has its own history entry. The same placement helpers handle promotion. This avoids rebuilding untouched Browser rows during replay. It still takes a walk over the flat list and a temporary list of row references. The shared core, command schema and desktop journal did not change.

The table gives retained bytes after the drop, Undo and Redo. A second cycle repeated the same charges. Each document has Keep and Leaf in addition to the four test rows.

| Drop | U2.2p PWA, 6 rows | U2.2p PWA, 38 rows | U2.2q PWA, either size | EXE, either size |
| --- | ---: | ---: | ---: | ---: |
| Before B | 1578 / 1578 / 1578 | 6822 / 6822 / 6822 | 241 / 241 / 241 | 7600 / 7600 / 7600 |
| Onto B | 1838 / 1936 / 1838 | 7079 / 7177 / 7079 | 498 / 498 / 498 | 7600 / 7600 / 7600 |

Both targets passed the new 24 states through the isolated Hub, including changing the live selection to Gap. Each private trace recorded four moves, six forward and four inverse parent writes and 16 selection exchanges, all within their commands. The 17 multi-row controls also covered a no-op with pending Redo.

### Browser drop control timings

The adjacent [timing fixtures](../tests/document-timings.mjs) exercise the group API and Undo / Redo of a wrap with interleaved rows. Each entry shows median / p95 in milliseconds, pooled over 160 warm calls per operation and target. These samples exclude pointer travel and frame presentation.

| Operation | PWA U2.2p | PWA U2.2q | EXE U2.2p | EXE U2.2q |
| --- | ---: | ---: | ---: | ---: |
| First group | 18.791 / 19.610 | 18.690 / 19.514 | 0.251 / 0.389 | 0.265 / 0.489 |
| Update | 3.425 / 4.015 | 3.313 / 3.953 | 0.082 / 0.110 | 0.086 / 0.153 |
| Wrap | 13.350 / 14.130 | 13.388 / 14.383 | 0.089 / 0.131 | 0.096 / 0.201 |
| Promote | 17.315 / 17.870 | 17.279 / 18.215 | 0.102 / 0.143 | 0.105 / 0.170 |
| Undo wrap | 4.223 / 5.570 | 4.047 / 4.551 | 0.199 / 0.324 | 0.202 / 0.308 |
| Redo wrap | 4.264 / 5.557 | 4.182 / 4.775 | 0.193 / 0.316 | 0.199 / 0.312 |

The two response tests flagged three and eleven metrics. Two recurred, the desktop wrap median and the browser wrap maximum (16.336 → 17.829 ms pooled). The desktop code bytes were identical. The browser first group maximum also grew from 20.066 to 25.657 ms. No history signal recurred. Desktop Redo reached 0.597 ms against 0.462 ms.

The wider timing comparisons returned review status with 12 and 16 paired observations against U2.2p and 32 and 43 historical observations against U2.2e. Three paired and 23 historical observations recurred. A 34.001 ms common ungroup in the browser did not recur in the second run. A 30-trial follow-up in previous / current / current / previous order did not reproduce increases in transform.set p95 or scene.select p95 in both pairs. The transform.set maximum remained higher in both launches (27.383 and 19.558 ms against 19.465 and 18.189 ms). A 60-trial control in reverse order gave median / p95 / maximum of 16.915 / 18.575 / 19.234 ms on U2.2p and 16.950 / 18.313 / 18.798 ms on U2.2q across 120 samples per revision. The higher maximum did not repeat. No threshold changed.

The paired build passed the U0 pressure and rollback controls, standalone editor and both Player exports. The release and private Hub runs each covered 548 states per target. The link map and existing native test probes were reused with identical code and WASM. The updated web shell ran in all browser checks. PortableUngroup and AtomicHistory passed 2540 assertions. Checks include 212 WASM contracts with the exact moving subset, 720 CPU Scene Control checks, 168 HASH checks, syntax, sync, focused history, animation and texture controls, inventory and the budget self-test. Hardware was an RTX 2080 Ti at DPR 1 with WebGPU and DX12. The private desktop used Win32 messages.

Relative to U2.2p, the raw / gzip-9 increases are 1227 / 322 bytes in the page, 0 / 1 in the service worker, 314 / 350 in the EXE and 428 / 337 in the standalone editor. Only the web exporter overlay grew in the EXE. WASM is identical. Since `f0c7990`, the raw / gzip-9 increases are 54,857 / 15,678 bytes in the page, 293,238 / 156,574 in the EXE and 99,158 / 12,885 in WASM with 16 additional exports and 10,656 extra Brotli-11 bytes.

**U2.2 remains open.** This change covers plain group branches in object mode. A separate desktop fault test deleted the next untouched neighbor outside the journal before Undo or Redo of either drop. All four transfers went through. Restoring the same GUID at a new key also left the wrong order in three of four variants. Share those decisions before U2.3 and keep broad manual acceptance pending.

## U2.2 Group wrapping and promotion history

[Measured pair 80809b7](https://github.com/mozg4D/frame/commit/80809b7e6c66a9a48a26483735b52bc84f1cdfe1) · [Receipt and samples](evidence/U2.2p.json) · [Reproduction](../tests/NATIVE_TESTING.md#small-document-hierarchy-u22)

The U2.2o browser replaced a neighboring row and reverted a fold change when undoing a wrap. Diagnostic replay found the same problem on all 16 exchanges covering a wrap, a promotion, an empty group and three groups promoted together. The prior flat order, matrices and selection checks alone passed.

The PWA now keeps the shared hierarchy writer's anchor for a wrap. For promotion it records the GUID of each displaced row and of the following untouched neighbor, using zero for the end. Consecutive rows share a destination. A record carries the removed payloads only in the direction that restores those groups. The shared parent edits carry both local frames. Preflight resolves rows and anchors against earlier operations in the same transaction before either journal transfers an entry. The browser still walks the full flat list for promotion, with one temporary array of live row references. The desktop store retains its sparse order keys.

The [neighbor test](../tests/document-hierarchy.mjs) changes the fold state before every Undo and Redo. All 16 exchanges kept the same neighbor object, its new folded state, exact flat order, direct sources, local and world matrices, selection and both depths. With a different GUID on the row following B, Undo was rejected twice before any transfer. Restoring its GUID allowed the retry. Other browser controls covered 28 row conflicts, 12 stale links and eight selection cases with changed or reused handles. The transient wrapper and nested batch controls cover rollback with pending Redo.

The table shows retained bytes after the edit, Undo and Redo in one release run. U2.2p had the same charge at two and 34 initial rows. The test accounts for the local handle length in the direction that restores the group.

| Operation | U2.2o PWA, 2 rows | U2.2o PWA, 34 rows | U2.2p PWA, either size | EXE, either size |
| --- | ---: | ---: | ---: | ---: |
| Create | 214 / 420 / 214 | 214 / 420 / 214 | 214 / 423 / 214 | 7728 / 7744 / 7728 |
| Wrap | 1415 / 1578 / 1415 | 6685 / 6848 / 6685 | 738 / 948 / 738 | 15184 / 15200 / 15184 |
| Promote | 1575 / 1420 / 1575 | 6845 / 6690 / 6845 | 1016 / 822 / 1016 | 15232 / 15264 / 15232 |

The creation Redo payload now takes three more bytes because the same array holds single and multi-group restores. This sample used four-byte local handles. The test accounts for actual handle length.

### Group wrapping and promotion timings

The [group response fixture](../tests/document-timings.mjs) starts a fresh document for each sample and measures the first group, an update, a wrap and a promotion. The history fixture places Gap between the two selected children. Times are median / p95 milliseconds from 160 warm round trips per operation and host across two runs.

| Operation | PWA U2.2o | PWA U2.2p | EXE U2.2o | EXE U2.2p |
| --- | ---: | ---: | ---: | ---: |
| First group | 18.705 / 19.221 | 18.698 / 19.294 | 0.244 / 0.311 | 0.246 / 0.344 |
| Update | 3.287 / 3.722 | 3.196 / 3.830 | 0.081 / 0.114 | 0.081 / 0.104 |
| Wrap | 13.360 / 14.146 | 13.415 / 14.182 | 0.090 / 0.125 | 0.089 / 0.110 |
| Promote | 17.330 / 17.793 | 17.360 / 17.813 | 0.101 / 0.128 | 0.100 / 0.129 |
| Undo wrap | 4.721 / 5.292 | 3.965 / 4.366 | 0.193 / 0.239 | 0.193 / 0.227 |
| Redo wrap | 5.101 / 5.795 | 4.057 / 4.401 | 0.188 / 0.228 | 0.190 / 0.219 |

The two group response runs flagged five and three metrics with no recurrence. Neither wrap-history run flagged a metric. Both browser history calls improved at the median and p95 over the two launches in each run.

The two wider timing checks returned review status with 36 and 37 paired observations against U2.2o, including 13 in common. Historical checks flagged 31 and 22 against U2.2e with 19 in common. A 30-trial follow-up in previous / current / current / previous order repeated six browser increases including scene.new p95 at 15.35–19.00 ms against 10.67–11.22 ms. The EXE Undo maximum did not recur. A second control used 60 trials per launch in reverse order. Only scene.new p95 and unknown-GUID rejection median were higher in both pairs. Pooling the 120 samples per revision gave 10.921 → 10.994 ms and 1.143 → 1.259 ms respectively. The larger scene.new spike did not recur. Rejection latency remains under review. The thresholds are unchanged.

The paired build passed on RTX 2080 Ti hardware at DPR 1 with U0 controls, the standalone editor and both Player exports. The release and trace Hub runs each covered 524 states per target. The existing private native probes and link map were reused with the same core ID and matching release code and WASM bytes. Browser traces used the new shell. PortableUngroup and AtomicHistory passed 2540 assertions. Syntax, sync, 212 WASM checks, CPU history and HASH, focused animation and texture tests, inventory and the budget self-test passed. The inventory covers 153 commands and 30 shared routes.

The browser changes are concentrated in `groupSnapshot`, `groupPlacements` and `publishGroupRows`. Relative to U2.2o, the raw and gzip-9 increases are 3711 / 917 bytes in the page, 0 / 1 in the service worker, 904 / 817 in the EXE and 1224 / 860 in the standalone editor. The EXE growth is in the web exporter overlay. WASM is unchanged. Since `f0c7990`, raw and gzip-9 increases are 53,630 / 15,356 bytes in the page, 292,924 / 156,224 in the EXE and 99,158 / 12,885 in WASM with 16 additional exports and 10,656 extra Brotli-11 bytes.

**U2.2 remains open.** This record covers object-mode edits of plain groups. Other row families, animated or tagged rows, file sources and independent focus still use a full UI record. The non-copy Browser drop still replaced neighboring rows in a separate diagnostic with interleaved children. Keep U2.3 and broad manual acceptance pending.

## U2.2 Group creation history

[Measured pair 496cd17](https://github.com/mozg4D/frame/commit/496cd1782af4f6c608b3341180e404ff2bf16312) · [Receipt and samples](evidence/U2.2o.json) · [Reproduction](../tests/NATIVE_TESTING.md#small-document-hierarchy-u22)

After creating a group in U2.2n, folding another branch and undoing the creation reopened that branch. The browser restored all UI rows to remove one group. The [new test](../tests/document-hierarchy.mjs) failed both the live row identity check and the history size comparison. The desktop already stored a fixed amount for this edit.

Both the Browser command and `scene.create` now use a binary group record in object mode. It holds the stable owner and parent, ordered selection, primary, tags and material focus. Only the reverse of removal also captures the group's own payload, including its local frame and pivot. Redo resolves the current parent handle and restores the group at the document front. Admission assigns temporary slots to rows added by earlier steps, sharing the base list. A non-object focus outside membership still requires the full UI fallback. Rendering and native record synchronization still traverse the scene.

The retained bytes below are for a new group with empty prior selection. The Redo record in this paired run contains a four-byte UI handle. A separate test run with a three-byte handle took 419 bytes. The test accounts for that byte length only.

| Existing groups | PWA U2.2n edit / Undo / Redo | PWA U2.2o | EXE both versions |
| ---: | ---: | ---: | ---: |
| 2 | 918 / 1078 / 918 | 214 / 420 / 214 | 7728 / 7744 / 7728 |
| 34 | 6188 / 6348 / 6188 | 214 / 420 / 214 | 7728 / 7744 / 7728 |

The browser kept the unrelated row and its folded state across four exchanges. Redo twice rejected an occupied UI handle before either history depth changed. After repair and a change of parent handle, the child retained the exact 0.25 mm local offset, 2^-42 shear and -13.5 mm pivot. A separate atomic batch created three descendants under P at 0.25 mm and moved their common root to 42.25 mm. Two Undo/Redo pairs and rollback of a failed batch with pending Redo preserved all links, IDs, selection and transforms. Traces on each host counted 13 insertions and nine removals including checks, and 15 actual selection publications. All belonged to their commands.

### Group creation timings

The [creation fixture](../tests/document-timings.mjs) times a child under a translated parent in a document with 34 existing groups. It checks the child and parent outside each timed call. The original desktop at `f0c7990` inserted a child with local X -42.25 mm and world X zero. Both paired builds require local zero and world X 42.25 mm after creation and Redo. The history control measures the earlier three-group wrap. Each cell shows median / p95 milliseconds for 160 warm round trips over two runs.

| Operation | PWA U2.2n | PWA U2.2o | EXE U2.2n | EXE U2.2o |
| --- | ---: | ---: | ---: | ---: |
| Create child | 18.823 / 20.832 | 9.068 / 20.473 | 0.239 / 0.329 | 0.234 / 0.294 |
| Undo creation | 7.547 / 8.851 | 5.883 / 7.031 | 0.194 / 0.251 | 0.191 / 0.224 |
| Redo creation | 9.392 / 10.320 | 7.574 / 8.553 | 0.197 / 0.231 | 0.193 / 0.234 |
| Undo wrap | 4.693 / 5.163 | 4.750 / 5.215 | 0.194 / 0.220 | 0.196 / 0.229 |
| Redo wrap | 5.075 / 5.459 | 5.091 / 5.629 | 0.192 / 0.228 | 0.193 / 0.221 |

Browser creation improved most at the median. Its worst call rose from 21.925 to 26.380 ms. The first run flagged two worst values, neither of which recurred. The timed fixture uses longer names than the scaling fixture, with 6469 / 6630 / 6469 retained bytes before this change and 214 / 420 / 214 after. The wrap control flagged three and two metrics, with none recurring.

Both wider timing checks returned review status, with 38 and 33 paired observations against U2.2n. Thirteen repeated. The historical comparison against U2.2e flagged 32 and 22, with 15 in common. The control used two warmups and 30 repetitions per launch in previous, current, current, previous order. Three browser observations held across the two launches of each version. Implicit ungroup p95 moved from 15.087–15.097 to 15.100–15.283 ms. Atomic rollback p95 moved from 80.614–80.849 to 81.069–81.244 ms, with the worst call at 85.315 ms versus 81.075 ms. Median rollback times overlapped. Keep these tails under review. The thresholds are unchanged.

The RTX 2080 Ti at DPR 1 passed the paired build, U0 controls, standalone editor and both Player exports. The release and trace Hub tests each covered 524 states per target. PortableUngroup and AtomicHistory passed 2540 native assertions. The CPU history and HASH checks, scene control, animation transaction, texture drag, WASM matrix, syntax, sync, budget self-test and inventory checks passed. The inventory maps 153 commands and 30 shared routes.

The web change is in `historyRows`, `prepareHistoryWrite`, `groupSnapshot` and `exchangeHierarchyEdit`. Relative to U2.2n the raw and gzip-9 increases are 3023 / 814 bytes in the page, 782 / 814 in the EXE and 1084 / 822 in the standalone editor. Only the module overlay grew in the EXE. WASM is byte-identical. Since `f0c7990` the raw and gzip-9 increases are 49,919 / 14,439 bytes in the page, 292,020 / 155,407 in the EXE and 99,158 / 12,885 in WASM, which added 16 exports and 10,656 Brotli-11 bytes.

**U2.2 remains open.** Wrapping two objects and promoting the children still retained 6685 and 6845 bytes respectively with 32 extra rows in this browser run. Test both row order and unchanged neighboring branches before replacing those records. Keep U2.3 and broad manual acceptance pending.

## U2.2 Group row lifetime

[Measured pair 86d60b6](https://github.com/mozg4D/frame/commit/86d60b66340d831c1da712d116d294c1dc7f5775) · [Receipt and samples](evidence/U2.2n.json) · [Reproduction](../tests/NATIVE_TESTING.md#small-document-hierarchy-u22)

The U2.2m PWA transferred history in 18 of the first 24 injected conflicts. An older parent check caught six. The new native test failed six assertions after moving a group outside its journal. During development a rename snapshot could also supply a missing row before replay reached its creation. The final 28 browser cases cover both directions, compound edits across both stacks, repeat rejection and retry after repair.

[writeGroupRow](src/editor/parent_edit.cpp) distinguishes an absent row from a live root. The record contains the owner GUID and its expected parent GUID. The shared writer rejects an occupied identity, missing parent, self link or stale row before publishing a change. Both editors project the sequence against prior writes before transferring a compound entry. The desktop also checks the links during private rollback. A browser metadata snapshot with unchanged rows cannot manufacture an intermediate owner. The browser ABI uses 32 bytes of records and 24 bytes of scratch per affected group.

The [transient group test](../tests/document-hierarchy.mjs) creates a wrapper, adds a child, then promotes the children and removes an empty group in one transaction. It checks stable identity, the 42.25 mm transform, two exchanges and rollback with pending Redo. Both private traces recorded the same insert and remove checks per command sequence, including preflight. The transient group took 18 and 14, mixed parent edits 6 and 4, edit replies 6 and 2, and replay 26 and 10. All ran under the corresponding command.

The retained history charge still grew with unrelated rows in the PWA. The table gives bytes after the command, Undo and Redo in the same release run. The initial scene has two groups. Native storage stayed constant at both sizes.

| Edit | PWA | PWA with 32 more rows | EXE at either size |
| --- | ---: | ---: | ---: |
| Create | 918 / 1078 / 918 | 6188 / 6348 / 6188 | 7728 / 7744 / 7728 |
| Wrap | 1415 / 1578 / 1415 | 6685 / 6848 / 6685 | 15184 / 15200 / 15184 |
| Promote | 1575 / 1420 / 1575 | 6845 / 6690 / 6845 | 15232 / 15264 / 15232 |

### Group lifetime timings

Two runs gave 160 warm API round trips per operation and host in each version. Values are median / p95 in milliseconds, including transport and UI work. The complete per-launch samples and response sizes are in the receipt.

| Operation | PWA U2.2m | PWA U2.2n | EXE U2.2m | EXE U2.2n |
| --- | ---: | ---: | ---: | ---: |
| Create | 18.683 / 19.556 | 18.711 / 19.279 | 0.246 / 0.341 | 0.246 / 0.314 |
| Update | 3.242 / 3.815 | 3.211 / 3.569 | 0.081 / 0.116 | 0.081 / 0.100 |
| Wrap | 13.373 / 14.413 | 13.432 / 14.200 | 0.088 / 0.129 | 0.088 / 0.116 |
| Promote | 17.344 / 18.094 | 17.370 / 17.847 | 0.101 / 0.139 | 0.100 / 0.119 |
| Undo | 4.713 / 5.409 | 4.674 / 5.438 | 0.194 / 0.222 | 0.195 / 0.268 |
| Redo | 5.125 / 5.860 | 5.072 / 5.614 | 0.190 / 0.224 | 0.189 / 0.270 |

Group reply runs flagged two and five metrics with no recurrence. History runs flagged zero and two. Keep the higher desktop Undo and Redo p95 visible. Both broader timing checks returned review status. The paired reports flagged 32 and 31 metrics against U2.2m with eight in common. The historical reports flagged 34 and 26 against U2.2e with 17 in common. An additional run used the same scenarios, counters, two warmups and 30 repetitions per launch in previous, current, current, previous order. None of the eight paired differences held across both launches per version. The thresholds are unchanged.

On the RTX 2080 Ti at DPR 1, the paired build, isolated Win32 and headless WebGPU checks, U0 controls, standalone editor and both Player exports passed. The release and trace runs each covered 518 states per Hub target. Six portable suites passed 2782 assertions. The 212 WASM checks, binary HASH, CPU history, scene control, focused animation and material checks, syntax, sync and inventory passed. The inventory mapped 153 commands and 30 shared routes. The private map matched release code and WASM.

Compared with U2.2m, the raw and gzip-9 byte changes were +4949 / +1441 in the page, 0 / -1 in the worker, +397 / +135 in WASM, +2084 / +1430 in the EXE and +2104 / +1689 in the standalone editor. WASM added one span export and 158 Brotli-11 bytes. The EXE added 1024 bytes of code and 1572 bytes of overlay, with 512 fewer bytes in read-only data. The private map places `applyHierarchy` in 9121 bytes and `replayHistory` in 4405. These aligned sections and symbol ranges include compiler and packaging effects. Since `f0c7990`, the page grew by 46,896 raw bytes, WASM by 99,158 with 16 more exports and the EXE by 291,238.

**U2.2 remains open.** Next, keep the creation history for a group independent of unrelated UI rows. Group payloads, ordering and storage in the two journals still belong to the hosts. Keep U2.3 and broad manual acceptance pending.

## U2.2 Group edit replies

[Measured pair 2219da9](https://github.com/mozg4D/frame/commit/2219da94920acefbc24129b9a5d36361f987f28e) · [Receipt and samples](evidence/U2.2m.json) · [Reproduction](../tests/NATIVE_TESTING.md#small-document-hierarchy-u22)

The previous desktop returned a null box for a new group, omitted direct inputs when wrapping and promoting branches, and returned a status for an updated group. A batch could not use the updated group's first source. The first direct comparison failed on the empty group. The browser passed the initial 14 states.

Both editors now run [the group projection](src/editor/inspection.cpp) on the branches returned by `scene.create`, `scene.update`, `scene.group` and `scene.ungroup`. The [desktop adapter](src/editor/frame_ai_tools.cpp) encodes the API result before releasing the command. The menu and log retain the small handler status. A fresh group takes one row. Other replies use the existing child indices and one traversal of each returned branch. Rebuilding a stale index and scanning active generator occurrences can still cost work proportional to the scene. The browser uses one WASM call with 72 bytes of temporary storage per projected row. Neither projection requests a geometry readback.

The [16-state test](../tests/document-hierarchy.mjs) compares 20 fields with an immediate inspection on the same host. The cameras can differ, so the independent projection test checks the 12 px helper radius. The direct pipe must return structured group results. Both Hub targets also selected the exact child referenced by `owner.sources.0` after updating its parent in a batch. The private probes recorded 13 edit projections, one batch projection and 16 inspection projections under 16 successful Inspect steps per host. No projection ran outside a ticket. Promoting two groups took one call.

The release pair passed on WebGPU and DX12 on an RTX 2080 Ti at DPR 1. The Hub and private input runs covered 512 states per editor. Six native CPU suites passed 2,710 assertions. A naming fixture needed its isolated result adapter updated. Two CPU timing checks missed their budgets during concurrent linking. The subsequent run after linking passed all 720 Scene Control checks with unchanged limits. The live inventory saw 153 commands per editor and 27 shared routes. The independent desktop code sections and WASM matched the release.

### Group response timings

The table pools 160 warm round trips per build and host from two runs of `document-timings.mjs --replies`. Times are milliseconds. Bytes are median sizes of the decoded result encoded as JSON. The previous EXE results include incomplete descriptors or a status. The PWA returned complete descriptors in both releases.

| Host and operation | U2.2l median / p95 | U2.2m median / p95 | U2.2m worst | Bytes before → after |
| --- | ---: | ---: | ---: | ---: |
| PWA create | 18.6346 / 19.4156 | 18.6531 / 19.3351 | 19.6854 | 520 → 520 |
| PWA update | 3.1938 / 3.6465 | 3.2014 / 3.7633 | 5.6083 | 527 → 527 |
| PWA group | 13.4011 / 14.1383 | 13.4278 / 14.1157 | 17.3415 | 593 → 593 |
| PWA ungroup | 17.3291 / 17.7521 | 17.3615 / 17.8826 | 18.5199 | 1061 → 1061 |
| EXE create | 0.2422 / 0.3902 | 0.2555 / 0.3630 | 0.7062 | 437 → 602 |
| EXE update | 0.0577 / 0.0749 | 0.0813 / 0.1110 | 0.4510 | 88 → 609 |
| EXE group | 0.0748 / 0.1056 | 0.0886 / 0.1176 | 0.4150 | 441 → 675 |
| EXE ungroup | 0.0806 / 0.1150 | 0.0993 / 0.1302 | 0.1581 | 895 → 1225 |

The PWA ungroup p95 and EXE update, group and ungroup medians triggered review twice. The 34-row assignment control also flagged the EXE median and p95 twice. Its pooled median rose from 0.0595 to 0.1018 ms with an 88 to 638 byte reply. The PWA assignment median went from 6.2543 to 6.1537 ms. Retained history after assignment, Undo and Redo stayed at 405 bytes in the PWA and 3,808 bytes in the EXE. The larger reply and branch projection are part of the measured cost. The measurement does not isolate their individual contributions.

Both general timing comparisons requested review. Against U2.2l, 31 and 41 observations triggered review with ten in common. Against U2.2e, 31 and 33 triggered review with 20 in common. The 30-repetition control reproduced five paired EXE median signals. They covered group creation, three ungroup variants and atomic commit. The expanded explicit case went from 0.0880–0.0972 to 0.1127–0.1177 ms. The PWA worst times and transform p95 did not recur. The receipt retains both original runs, the longer checks and the counters. No threshold changed.

| File | Raw bytes | Raw Δ vs U2.2l | gzip Δ | Raw Δ vs f0c7990 | gzip Δ |
| --- | ---: | ---: | ---: | ---: | ---: |
| index.html | 4,115,191 | +613 | +250 | +41,947 | +12,184 |
| frame-sw.js | 6,106 | 0 | +1 | 0 | +1 |
| wasm/frame-core.wasm | 5,386,800 | 0 | +1 | +98,761 | +12,750 |
| Frame.exe | 23,599,658 | +2,300 | +2,262 | +289,154 | +153,163 |
| Frame.html | 8,855,014 | +336 | +228 | — | — |

The existing 222 `frame_wasm_*` exports cover this change. Brotli quality 11 is 1,343,105 bytes, down 525 from U2.2l and up 10,498 from f0c7990. The EXE gained 512 bytes each in code and read-only data, 1,024 in data and 252 in the module overlay. Sections include linker alignment. The map gives 873 bytes for `inspectGroups` and 5,748 for the entire dispatch routine. The new host work comprises the reply callback, typed result handling and branch indexing.

Continue with group row lifetime and journal replay. Other object families, two-way HASH acceptance and physical input remain open.

## U2.2 Selection replay and multi-row drops

[Measured pair 5be12bb](https://github.com/mozg4D/frame/commit/5be12bb0ceddb8b23e0544d475d6302112549b57) · [Receipt and samples](evidence/U2.2l.json) · [Reproduction](../tests/NATIVE_TESTING.md#small-document-hierarchy-u22)

Select Gap and Ctrl-click A in the B, Gap, A document. The previous EXE kept A primary after moving both rows before B or into B. The PWA focused Gap. The [shared move](src/editor/ungroup.cpp) marks the first selected root on a changed drop. The desktop supplies the selection order independently of the dense slot order. A drop after B that already has the requested order preserves A and a pending Redo. Both editors passed all 17 states across the three drop zones, checking identities, parents, exact local and world frames, selection and both depths.

The previous compact browser journal rejected an object when its UI handle changed, and accepted the same handle reassigned to a different GUID. The [selection writer](src/editor/selection.hpp) resolves the saved membership and primary against the document at the point of replay. A compact assignment stores the primary GUID and ordered GUIDs. Full UI records derive them from their target rows. The [WASM call](wasm/wasm_core_io_api.cpp) uses a 16-byte header and 20 bytes per selected object including scratch. Desktop history resolves the same record against the current entity handles. The two hosts still retain their own opposite journal entries.

The first fix checked compound operations with at least two UI records. An atomic batch containing one UI assignment and a position step from the other journal exposed a partial Undo. X changed from 42.25 to zero before the invalid selection blocked the assignment. Both Undo and Redo now validate the UI record before either step. The [eight browser controls](../tests/document-hierarchy.mjs) inject changed and recycled handles in isolated scenes, check two refusals on a stale identity and verify recovery after repair.

| Private window | Selection publications per host | Browser focus changes from moves | Outside an owning command |
| --- | ---: | ---: | ---: |
| API replay including clear and restored rows | 24 | 0 | 0 |
| Successful and failed atomic batches | 20 | 0 | 0 |
| Single drag, menus and keyboard | 10 | 1 | 0 |
| Five multi-row gestures with two no-ops | 9 | 3 | 0 |

The private counters measure focus resolution and host publication separately. The EXE checks the projected selection and resolves the live handles on replay. The PWA consumes prepared results. Each release Hub target and each instrumented target passed 496 states. Hardware was an RTX 2080 Ti, WebGPU and DX12 at DPR 1. Native input used a private desktop at 96 DPI. Six portable CPU suites passed 2,707 assertions. Physical Windows input, interactive WebView2, DPR 2, unrelated plugins and the full local gates remain unverified.

### Selection replay cost

For an ordinary group assignment with an empty selection, each journal charge for assignment, Undo and Redo was 405 bytes in the PWA, up from 392, and 3,808 bytes in the EXE, unchanged. Increasing the scene from two to 34 groups did not change either charge. The following API times include transport. Values are median / p95 / worst in ms across 80 warm calls per build and operation, with two launches in opposite order. The wrap fixture changes the live selection before Undo and again before Redo.

| Operation | Original f0c7990 | Previous 12c99c4 | Candidate 5be12bb |
| --- | ---: | ---: | ---: |
| PWA wrap Undo | 3.9414 / 4.5733 / 4.9486 | 4.7174 / 5.7655 / 5.9368 | 4.7326 / 5.4060 / 5.9134 |
| PWA wrap Redo | 4.0869 / 4.7791 / 7.2784 | 5.1328 / 5.8190 / 6.7609 | 5.1380 / 5.5557 / 6.0062 |
| EXE wrap Undo | 0.2020 / 0.2461 / 0.3495 | 0.1949 / 0.2430 / 0.2901 | 0.1958 / 0.2600 / 0.3926 |
| EXE wrap Redo | 0.1986 / 0.2361 / 0.3435 | 0.1893 / 0.2593 / 0.2901 | 0.1911 / 0.2298 / 0.5794 |
| PWA assign Undo | 7.9176 / 9.0431 / 10.1995 | 6.7331 / 7.3776 / 8.2498 | 6.4878 / 7.3372 / 11.3469 |
| PWA assign Redo | 7.9802 / 9.2985 / 10.7695 | 6.6596 / 7.8626 / 8.8630 | 6.4760 / 7.3819 / 9.7700 |
| EXE assign Undo | 0.2215 / 0.2742 / 0.3952 | 0.2042 / 0.2752 / 0.5118 | 0.2147 / 0.2814 / 0.3849 |
| EXE assign Redo | 0.2185 / 0.2776 / 0.3545 | 0.1970 / 0.2353 / 0.3206 | 0.2134 / 0.2409 / 0.2910 |

Two rounds of assignment and wrap measurements had no recurring signals against 12c99c4. The first round flagged the PWA assignment Undo maximum, both desktop assignment replay medians and the desktop wrap Undo maximum. The second flagged PWA assignment and Redo medians and the desktop assignment Undo maximum. Runs with a disappearing Chromium process during Windows counter collection were discarded and repeated.

The broader timing check requested review in both runs. Of 30 and 29 paired signals, three recurred in the atomic fixture. A separate check increased that fixture to 30 repetitions per launch in previous, candidate, candidate, previous order. No signal for those three operations cleared the review threshold in both candidate launches. The PWA inspection maximum over 360 calls per version fell from 8.7221 to 6.2316 ms. The PWA Undo maximum over 120 calls rose from 17.7724 to 17.9981 ms. The desktop selection median over 60 calls rose from 0.0593 to 0.0620 ms. The older U2.2e comparison still flagged 19 recurring metrics including atomic replay. All original signals and thresholds are retained.

The WASM module grew by 465 bytes and now exposes 222 Frame exports. The selection record and admission changes added 4,425 bytes to the hosted shell and 1,864 bytes to the standalone editor. Desktop added 512 bytes in the code section and 1,416 bytes in the overlay. The matched desktop map keeps the exchange function and inlines the focus check.

**U2.2 remains open.** Direct object descriptions, row lifetime, the two journal owners and non-object editor state still need separate coverage. Keep U2.3 and broad manual acceptance pending.

## U2.2 Reversible parent edits

[Measured pair 2bcf3ae](https://github.com/mozg4D/frame/commit/2bcf3ae99a65b85e040311fb7ec8cab44a02dbef) · [Receipt and samples](evidence/U2.2k.json) · [Reproduction](../tests/NATIVE_TESTING.md#small-document-hierarchy-u22)

With A under B, moving A under Gap outside recorded history left a stale source link. The previous EXE overwrote that link on Undo and Redo of both an assignment and a wrap. The previous PWA reported success on Undo and replaced the document. These were deliberate internal fault injections. The first browser fix checked each step in isolation. A stale second step could still leave the first step on Redo.

The [parent writer](src/editor/parent_edit.cpp) validates the source GUID and both affine endpoints and returns the chosen link and local frame together. [Desktop replay](src/scene/scene_history.cpp) checks against the projected tree before any write. The [browser](../index.html) carries changed links across the UI records of an atomic entry and consumes the prepared results once. The [WASM adapter](wasm/wasm_core_io_api.cpp) takes 240 bytes of immutable edits and 112 bytes of scratch per changed link. Stable GUIDs survive native slot compaction and replacement of browser rows.

The paired API and both Hub targets moved A under B, moved B under Gap, removed B while promoting A and returned A to the root in one batch. Undo recovered B at 42.25 mm with its original GUID. A rejected fifth operation rolled back all four edits and kept the prior Redo usable. Browser fault injection covered 12 conflicts and repairs, including two valid destinations separated by a metadata edit.

| Private counter window | Forward per editor | Inverse per editor | Outside the owning command |
| --- | ---: | ---: | ---: |
| Assignment, no-op, rename, precision and replay | 6 | 3 | 0 |
| Group, promotion, assignment and alternating focus | 17 | 12 | 0 |
| Browser drag, menus and keyboard | 14 | 10 | 0 |
| Atomic replay and failed fifth command | 16 | 12 | 0 |

The release pair passed on RTX 2080 Ti with WebGPU and DX12 at DPR 1. The isolated release Hub checked 479 states per editor. Input used a headless browser and Win32 messages on a private desktop. The six native CPU suites passed 2,694 assertions including 762 in AtomicHistory. Physical Windows input, interactive WebView2, DPR 2, other plugins and full local gates remain unverified.

### Parent edit cost

An ordinary group assignment in object mode keeps only its binary parent edit and UI selection state in the browser journal. With selection empty, one assignment, its Undo and its Redo each retained 392 bytes in the PWA and 3,808 bytes in the EXE. The cost was unchanged when increasing the fixture from two groups to 34. These are journal charges. The hosts have different storage and allocation policies.

At 34 groups the previous browser charged 6,380 bytes, 6,478 after Undo and 6,380 after Redo. Desktop charges were unchanged. The following API round trips include transport. Values in ms show median / p95 / worst across 80 warm samples per build. Two launches per host ran in opposite build order. Each repetition included a separate untimed check of the link, local and world positions and a final Undo.

| Operation | Original f0c7990 | Previous 8385303 | Candidate 2bcf3ae |
| --- | ---: | ---: | ---: |
| PWA assign | 7.1300 / 10.1478 / 20.9094 | 7.1616 / 8.0957 / 9.5862 | 6.2332 / 6.9363 / 7.8289 |
| PWA Undo | 7.6876 / 9.0274 / 15.6250 | 7.8948 / 9.4669 / 10.5286 | 6.4111 / 7.1288 / 7.4374 |
| PWA Redo | 7.7392 / 10.2349 / 49.4889 | 8.0033 / 9.2082 / 11.0185 | 6.6451 / 7.6549 / 8.4839 |
| EXE assign | 0.0915 / 0.1982 / 0.2400 | 0.0623 / 0.1202 / 0.5546 | 0.0629 / 0.1256 / 0.3580 |
| EXE Undo | 0.2407 / 0.5141 / 0.6684 | 0.2097 / 0.2844 / 0.4344 | 0.2054 / 0.2981 / 0.4294 |
| EXE Redo | 0.2277 / 0.5420 / 0.5995 | 0.2077 / 0.2470 / 0.2846 | 0.2041 / 0.2436 / 0.3638 |

None of these assignment timings exceeded both previous launches in both candidate launches. The desktop median changed by less than 0.005 ms in each case. The browser median fell by 0.93 to 1.48 ms on this fixture.

Both broader replay comparisons requested review. The paired counts were 33 and 19, with two recurring metrics for PWA `scene.new` in the expanded fixture. Its p95 and worst both measured the largest of ten samples, rising from 13.9750 to 16.7558 ms and from 15.3634 to 17.0327 ms. A separate check repeated the full explicit-ID case 30 times per launch in previous, candidate, candidate, previous order. Over 60 warm calls per build the median / p95 / worst fell from 10.7976 / 11.1949 / 11.6963 to 10.7097 / 11.1174 / 11.3862 ms. The increase did not repeat there. The historical comparison against U2.2e still flagged 24 recurring metrics including nested and atomic browser replay. The receipt retains both reviews, raw measurements and unchanged thresholds.

The new span export brings the WASM total to 221. The module grew by 744 bytes. The hosted shell grew by 8,258 bytes for journal storage, admission, projection and publication. The standalone editor grew by 3,511 bytes. The EXE gained 1,024 bytes of code and 2,700 bytes of overlay. Release maps retain the native endpoint check and its SceneStore consumer. The small assignment wrapper has no standalone symbol after link-time optimization. The byte-matched WASM exposes the batch entry point. The separate counter builds identify the calls inside the wrapper.

**U2.2 remains open.** Selection, primary focus, inspection and row lifetime still have host-specific publication paths. Compound browser changes use binary UI snapshots for other fields. The checks above cover ordinary group operations and non-copy moves. They exclude plugin detachment, opaque history callbacks and late resource failures. Keep U2.3 and broad manual acceptance pending.

## U2.2 Coordinate precision and empty selection

[Measured pair 7716104](https://github.com/mozg4D/frame/commit/7716104fe0774ff1f10043b7a960e0262227257a) · [Receipt and samples](evidence/U2.2j.json) · [Reproduction](../tests/NATIVE_TESTING.md#small-document-hierarchy-u22)

The previous EXE could lose Redo on an exact repeat and keep it on a real change. Assigning A at 0.25 mm to B at 42.25 mm made A report 0.2500000000000002 mm in world space. Separately, dividing -1.9600000000000002 and -1.9600000000000004 by 1000 collapses them to one metre double. The first value is also the local needed to restore -2.39 mm under -0.43 mm. Rounding the result or adding a comparison tolerance loses authored input.

[SceneFrame](src/scene/scene_frame.hpp) holds a single packed affine. The position and hierarchy kernels now receive mm from both editors. Native snapshots, placement, API reads, numeric entry, inverse writes and the default HASH translation keep that unit. Geometry, camera and rendering read metre matrices by value. A native metre axis that cannot round-trip through mm retains its original bits until a write replaces it. The unit mask stays in memory. The file still stores twelve Float64 coefficients. [The affine product](src/core/math.hpp) preserves operation order for both column strides.

Both uninstrumented APIs and the two Hub targets agreed through 227 exact position and Redo states each, including assignment, Group, promotion, negative inputs, both adjacent directions and edits of 2^-42 mm. A repeat preserved the 12 mm Redo. The field and keyboard runs checked 20 states per host. The 31 distant-origin states now require exact locals. Native tests cover 288 coupled combinations plus a binary HASH round trip with pivots and shear. The 14 selected CPU suites passed 434,284 assertions including the three real HASH fixtures.

A new document in object mode starts in `objects` scope, matching explicit deselection. The 9 scope states include a real mesh vertex, inspection and an empty history action. Weights [1, 0, 0, 0] confirm the selected vertex. PWA mesh counts and native component ID lists still differ. Clearing just the vertices with the owner retained can also report a different scope.

The [first portable run](https://github.com/mozg4D/frame/actions/runs/51569570989) found two extracted New File environments missing the editor mode. Both now supply it. Local reruns passed 168 HASH and 720 Scene Control checks including object, vertex, edge and polygon modes. The correction changes only test setup and assertions. All five release files are unchanged.

The release pair passed on RTX 2080 Ti, DX12 and WebGPU at DPR 1. Isolated Hub input covered 473 states per editor with a private desktop for Win32 messages. The separate probe builds found 30 history API steps and 12 keyboard steps on each host, zero unowned in either sample. The placement counters agreed on three group and three ungroup calls via API and two group and one ungroup via input. The shipping links matched both maps. The inventory retained 153 live commands per editor with 21 shared routes. Instrumentation stays outside the release.

### Measurements for the exact position case

Wall times in ms for a parent at 2^54 mm. Each cell shows median / p95 / worst across 80 warm calls from two launches. [The precision report](evidence/U2.2j.json) includes cold samples, counters and the actual local positions returned by each build.

| Operation | Original f0c7990 | Previous b0dea80 | Candidate 7716104 |
| --- | ---: | ---: | ---: |
| PWA group | 15.7055 / 16.6193 / 17.4477 | 15.7411 / 16.6454 / 17.0595 | 15.6781 / 16.5817 / 18.4933 |
| PWA ungroup | 12.7165 / 13.7215 / 14.1486 | 13.1204 / 13.8798 / 14.0334 | 12.7357 / 13.7041 / 15.0234 |
| EXE group | 0.0910 / 0.1217 / 0.1996 | 0.0933 / 0.1478 / 0.2186 | 0.0895 / 0.1530 / 0.3080 |
| EXE ungroup | 0.0742 / 0.1200 / 0.1443 | 0.0925 / 0.1735 / 0.5333 | 0.0881 / 0.1274 / 0.4394 |

The two worst-case PWA times exceeded the previous pair in both launches. Neither median nor p95 did so on this fixture. The broader replay budget flagged 14 paired comparisons in the first run and 44 in the second. Both runs exited 1 with unchanged thresholds. Only p95 and worst for desktop scene.new in the atomic fixture repeated, by 0.0034 and 0.0068 ms in the respective comparisons. Ten calls per launch make p95 and worst the same sample. A 7.47 ms median shift for empty-group removal in the second web run warrants a larger control. Both builds had samples near 3 and 17 ms. Over 120 isolated repeats per build, medians were 4.641 and 4.644 ms with p95 of 19.37 and 16.38 ms. The larger shift did not reproduce there. These runs do not establish the cause of the tails. The budget remains flagged.

In a separate CPU comparison, moving 1,000 roots affected all 500,000 slots. The first trial was slower because it repacked matrices and walked a complete closure serially. Direct packed composition and reusing the parallel depth order when all slots are dirty reduced the release median from 23.16 to 7.56 ms for evaluation and 78.99 to 6.19 ms for instance preparation. Camera motion within the origin sector uploaded no instance data. Single-leaf edits rose from 45.78 to 61.37 ns including conversion from a native metre input. These measurements cover CPU work. They do not measure a rendered frame.

The three dense affine arrays use 36,000,000 fewer payload bytes at 500,000 entries. The median process peak working set in the isolated harness changed from 325.3 to 287.1 MiB. For the 1,000-object engineering fixture the two unmodified EXEs completed ten opens and ten HASH exports each. Across eight warm samples per build, median open time changed from 1,098 to 1,080 ms and export from 241.5 to 237.4 ms. The separate single-asset CPU control changed from 1.480 to 1.502 ms at import and 0.969 to 1.042 ms at export. An earlier private harness replaced the Car resource with a scene containing a Car. This caused a recursive load in that temporary directory. The receipt excludes this invalid experiment from comparisons.

Against b0dea80 the EXE grew by 24,060 bytes. Its code section grew by 24,064 bytes and read-only data by 512 bytes, with 516 fewer overlay bytes. The additional code includes native frame views, exact history and the hierarchy path. Link-time inlining limits independent attribution. WASM lost 527 bytes and retained 220 Frame exports. The standalone editor lost 516 bytes. The receipt includes raw, compressed and cumulative deltas.

**U2.2 remains open.** The shared planner does not own every publication or inverse. Follow `commitParentChanges` and `installParentFrame` in the PWA and `HistoryReparentOp` in [desktop replay](src/scene/scene_history.cpp) through forward, Undo, Redo and rollback. Consolidate the remaining selection and inspection writes on this document before U2.3. Physical Windows input, interactive WebView2, full suites, unrelated plugins, DPR 2 and broad manual acceptance remain outside this run.

## U2.2 History replay

[Measured pair 1d7c073](https://github.com/mozg4D/frame/commit/1d7c0734f5d4efef12f4f574ad8388362e21be4e) · [Receipt, timings and next case](evidence/U2.2i.json) · [Reproduction](../tests/NATIVE_TESTING.md#small-document-hierarchy-u22)

**Keep U2.2 open.** The native journal now checks typed dependencies before applying a history entry. Both editors describe the result of an Undo or Redo, including an empty stack. Each still owns its journal.

### Refusing a stale entry

The [CPU test](src/tests/main_tests.cpp) deliberately removes B outside recorded history. Before the change, Undo of a detach and Redo of an attach succeeded even though A stayed detached. Redo of a wrap could also create a partial group. All three moved an entry and advanced the replay revision. This fault injection tests an internal invariant. We have no ordinary UI sequence that removes B this way.

[SceneStore](src/scene/scene_history.cpp) visits operations in replay order and tracks changed links by GUID. A later operation can consume an ID restored earlier in the same entry. Rejection leaves both stacks, labels, revision, resource accounting, order, selection and frames in place. Restoring the missing ID permits the pending operation. Undo and Redo share the replay loop. Rollback of an unpublished atomic batch remains separate.

The original fixture failed 14 assertions. All 730 now pass in AtomicHistory. The six selected native suites passed 1,071 assertions together. This covers the tested typed operations. The check cannot predict failures inside an opaque callback, midway through an allocation or while restoring web GPU resources.

### History calls and input

- [The shared registry](src/editor/command_service.hpp) describes `edit.history`. The browser uses its generated schema. Invalid arguments fail before a batch writes, and atomic batches exclude history commands. The release inventory found 153 live tools on each side and 120 schema differences, down from 121.
- Undo and Redo return `changed` plus the live selection. Empty stacks return `false` in that field. A rejected pending replay in the EXE returns `HISTORY_CONFLICT`. Desktop consumers should read the structured result instead of parsing the former message. The object selection and primary can be referenced by later commands in a non-atomic batch.
- `status` and `inspect` return depths, labels and byte accounting. `clear` releases both stacks without replacing the scene. The PWA counts an atomic group once across its history owners. Labels and retained bytes depend on the host. On a new empty scene both editors report object mode and no primary. The PWA reports `components` scope while the EXE reports `objects`. Both match their own inspection.
- The [direct contract](../tests/command-contract.mjs) checked 21 reply states per editor, including raw results, plus 55 replay and 31 precision states. The [isolated Hub](../tests/document-hub.mjs) checked 217 states per editor, including 20 reply states. Traces recorded all 30 API and 12 keyboard operations in each host through command admission. The position trace counted 12 forward writes and 6 inverse writes after replacing scratch writes with a coordinate check.
- The release pair passed U0 pressure, rollback and cancellation, the standalone editor and both exported Players on an RTX 2080 Ti at DPR 1. Scene Control passed 2,095 browser checks. A CPU run during compilation observed a worker still stopping after 30 ms. An isolated rerun passed all 716 checks at the original deadline. Physical input and interactive WebView2 remain unverified.

### Measured cost

Times below are API round trips in ms for Undo and Redo of a wrap. The [fixture](../tests/document-timings.mjs) includes the live selection and the 42.25 mm control. Values are median / p95 / maximum. The previous release is [e391e00](https://github.com/mozg4D/frame/commit/e391e00a2da833a6810003ca94320ae0ee4de928).

| Host and samples per direction per build | Previous Undo | Current Undo | Previous Redo | Current Redo |
| --- | --- | --- | --- | --- |
| Web, 80 | 4.506 / 5.343 / 6.624 | 4.518 / 5.094 / 5.556 | 4.698 / 5.209 / 6.006 | 4.676 / 5.253 / 5.523 |
| Desktop, 80 | 0.189 / 0.255 / 0.266 | 0.192 / 0.221 / 0.455 | 0.185 / 0.211 / 0.294 | 0.192 / 0.216 / 0.229 |
| Desktop repeat, 800 | 0.189 / 0.230 / 0.438 | 0.200 / 0.303 / 0.610 | 0.188 / 0.229 / 0.415 | 0.197 / 0.295 / 0.838 |

The first desktop comparison flagged the slowest Undo and the Redo median. In the longer comparison all four new processes had higher medians in both directions. The measured desktop result grew from 26 to 203 bytes. Each replay now checks dependencies and returns a structured selection. The keyboard shortcut avoids serializing the object selection.

A separate CPU test bypassed both transports. With two groups, the median for an Undo and Redo pair rose from 1.046 to 1.766 **microseconds** for wrapping, 0.252 to 0.628 for parenting and 0.267 to 0.314 for position. These are medians of 64 block averages of 2,000 pairs each per build. The two experiments measure different workloads. They establish a cost in the journal and leave part of the API difference unattributed.

Two [budget comparisons](../tests/ungroup-budget.mjs) returned 1. They raised 30 and 35 paired signals, eight recurring. The recorded U2.2e reference raised 32 and 26 signals, 15 recurring. Against the previous pair, longer repeats showed a lower desktop rollback median (0.682 to 0.664 ms) and higher web medians on the expanded fixture for Undo (3.994 to 4.112 ms) and Redo (3.796 to 3.934 ms). Web atomic cube creation rose at p95 (50.424 to 50.538 ms) and maximum (50.714 to 52.144 ms). No limits changed. The original f0c7990 measurements, cold calls and outliers are in the receipt.

In the web history blocks, CPU time rose from 609–719 to 750–813 ms. GPU time went from 1,090–1,121 to 1,094–1,105 ms. The browser ended at 631–636 MiB private and 113 MiB dedicated. The longer desktop runs ended at 440–444 MiB private and 167 MiB dedicated. These counters include fixture setup and checks. End samples can miss transient peaks.

The EXE grew by 8,614 bytes including 6,144 of code, 1,536 of read-only data and 934 of overlay. The shell grew by 1,993 bytes and the standalone editor by 1,160. The worker size stayed constant. WASM grew by 495 bytes, shrank by 905 under Brotli 11 and kept all 220 exports.

### Pending Redo after promotion

1. Create groups A and B. Give them world X positions of 0.25 and 42.25 mm.
2. Assign A to B and ungroup B. A second route groups A and B together and ungroups the new wrapper.
3. Set A to 12 mm and Undo. Both editors now have six Undo entries and one Redo. The PWA reports 0.25 mm. The EXE reports 0.2500000000000002 mm.
4. Set A to 0.25 mm again. The PWA retains Redo. The EXE adds a seventh Undo entry and clears Redo. Redo moves A to 12 mm in the PWA and leaves it at 0.25 mm in the EXE.

Both routes also reproduce at -13.5 mm. The [receipt](evidence/U2.2i.json) retains all four command sequences under `nextCase.cases`. Check where the EXE converts between metres and mm before changing comparison policy. Keep the deliberate 2^-42 mm edit from the preceding stage observable.

## U2.2 Group frame placement

**Keep U2.2 open.** Both editors calculate the group's frame and the local frames of the adopted or promoted rows in [placeHierarchy](src/editor/ungroup.cpp). Each editor still records its own history.

[Measured pair 2868669](https://github.com/mozg4D/frame/commit/28686693c8125ca49261389532a5f86130666fd9) · [Receipt and raw measurements](evidence/U2.2h.json) · [Reproduction](../tests/NATIVE_TESTING.md#small-document-hierarchy-u22)

### Three ways to see the lost offset

Set A and B at X 0.25 and 42.25 mm under P. Move P to 2^54 mm. At this scale even a correct world position for A can round to the position of P. Check the authored locals, bring P back to zero and replay both edits. Run each case with a fresh document.

| Edit | Previous PWA | New PWA and EXE |
| --- | ---: | ---: |
| Wrap A and B, read A under the new group | -44 mm | -42 mm |
| Put A under B, ungroup B and read A under P | 0 mm | 0.25 mm |
| Wrap A and B and immediately ungroup, read both under P | 0 and 44 mm | 0.25 and 42.25 mm |

The [previous desktop](https://github.com/mozg4D/frame/commit/f803c68b070cabc415ed7bbb295ed83bfb131863) already preserved these positions. Its internal metre translations yield 0.2500000000000002 mm on promotion at both parent positions. Only the desktop check of A at 0.25 mm allows the cancellation residue, at most four times `Number.EPSILON` times 42.25 mm. Web offsets and -42 mm are exact.

A separate [five-state check](../tests/document-hierarchy.mjs) uses A at 1 and B at 1 + 2^-42 mm. The previous PWA treated A's new local as identity and moved it to B. Both editors keep A at world X 1 mm through Group, Undo, Redo and Ungroup. The browser keeps the exact -2^-42 mm local. Desktop local error is bounded by four times `Number.EPSILON` times B's position.

### Before either host changes a parent

- The [planner](src/editor/ungroup.hpp) returns the ordered row edits. The new function consumes those edits, cancels the common ancestor before multiplying and reuses a destination inverse across siblings. Ordinary promotion is the product of the removed group's local and its child's local. A Cloner cuts inheritance for its children. The PWA supplies resolved world poses where required.
- The [WASM adapter](wasm/wasm_core_io_api.cpp) appends 104 bytes of temporary pose data per projected row and one pending group slot. One call places all affected rows. The browser copies the changed frames out before freeing the span and installs links and locals together. It no longer recomputes these locals from rounded world positions during synchronization. Matrix records omit only an exact identity. Ordinary creation skips the pose span.
- [SceneStore](src/scene/scene_hierarchy.cpp) validates every placement before changing order keys, inserting a group or recording an edit. Rejecting a singular anchor leaves selection, revision, history bytes and an existing Redo intact. The old loop could ignore a reparenting failure after inserting the group.

### Exact numbers through the Hub

The first run through the resident Hub on port 38450 changed B to exactly 1 mm **before** the wrap. The old [JSON writer](src/mcp_hub/mcp_json.hpp) rounded any number within 10^-12 of an integer. Only exact integers now take that shortcut, both in the Hub and in the desktop WebSocket client.

To test the actual embedded binary alongside a running installation, [start a private leader](../tests/NATIVE_TESTING.md#small-document-hierarchy-u22) with `--port=0`. The editor reads its temporary discovery file. Chromium redirects only the default loopback endpoint to this port. The second stdio process joins as a proxy. Check the packaged Hub digest, the initial empty target set and the two new target IDs.

The new leader preserved all ten numbers in a separate JSON-RPC echo test. The older leader rounded five. The default launch still starts at 38450. A running leader keeps its old behavior until it exits and the updated Hub starts. No existing session was terminated.

### Checks on the new pair

- The two release Hub clients passed 197 states apiece. The [direct tests](../tests/command-contract.mjs) include all 31 precision states and 55 history states in each editor. A separate comparison checked 84 live states and 282 group descriptions per host.
- [Private counters](tests/trace/probe.hpp) recorded three wraps and three promotions for the precision calls and two wraps and one promotion for input in each host. Every placement matched a successful command. No placement ran outside an admitted operation. The negative controls still detect a skipped handler or an unowned edit. The normal link audit compares the release EXE code and WASM bytes independently.
- Passed the paired release and U0 cases, isolated editor and Player exports, 1,014 native assertions in six focused suites, 31 browser history CPU checks, 212 WASM checks, 16 syntax checks, five sync checks and seven inventory controls. Scene Control passed 716 CPU and 2,095 hardware browser checks at DPR 1 on the RTX 2080 Ti. The longest field write took 2,039 ms under the unchanged 3,000 ms limit.
- Window input uses Playwright and Win32 messages. Physical input, interactive WebView2, full local suites, DPR 2, other plugins and large scenes remain open. No exceptions added.

### Timing and size

| Operation below a parent at 2^54 mm | Previous median / p95 | New median / p95 |
| --- | ---: | ---: |
| PWA Group | 15.6699 / 15.9587 ms | 15.6694 / 16.1687 ms |
| PWA Ungroup | 12.9933 / 13.5656 ms | 12.9622 / 13.4579 ms |
| EXE Group | 0.0893 / 0.1186 ms | 0.0869 / 0.1018 ms |
| EXE Ungroup | 0.0863 / 0.1165 ms | 0.0872 / 0.1059 ms |

The [precision test](../tests/document-timings.mjs) retains the previous PWA's different coordinates. Three increases in the first two launches prompted the longer comparison above. Each build ran 120 repetitions on the web and 400 on desktop across four fresh processes per host. The slowest wrap rose from 16.2114 to 18.6573 ms on the web and from 0.3188 to 0.4385 ms on desktop. Launch ranges overlapped. The independent 96-group inspection and history comparisons raised no paired flags.

The two short budget comparisons returned 1 with 22 and 49 paired signals. Ten recurred. Against the original f0c7990 the counts were 28 and 38, with 20 recurring. Longer comparisons left two calls with higher medians in every new process. Desktop atomic rollback rose from 0.6572 to 0.6900 ms. Web Undo after an atomic batch rose from 12.1652 to 12.3745 ms.

Repeat in eight more processes per host, starting with the new build. Across 1,600 desktop rollbacks per build, the median went from 0.6485 to 0.6408 ms. Across 480 web Undo calls the median went from 12.5693 to 12.3290 ms and the maximum from 16.7328 to 17.7992 ms. The first new desktop process was slower on assignment, inspection, Group and inspection together. For 1,600 more sequences per build starting with the previous editor, the medians were 0.4761 and 0.4778 ms and p95 fell from 0.6436 to 0.6097 ms. These repeats did not isolate a consistent slowdown. Keep the original flags and outliers.

Across 400 expanded desktop sequences per process, median GPU time fell from 3,510 to 3,496 ms. Dedicated memory at the end stayed at 231,968,768 bytes. For 60 web atomic sequences, median GPU time rose from 5,987 to 6,038 ms. One new browser process ended with 184,455,168 dedicated bytes against the previous maximum of 180,576,256. The other three overlapped the previous range. These samples include setup and checks and can miss transient peaks.

The shell grew by 2,078 bytes, the standalone editor by 2,572, WASM by 3,637 (1,550 compressed with Brotli 11) and the EXE by 7,228. `frame-sw.js` stayed the same size. WASM has 220 `frame_wasm_` exports, one more than the previous release. The placement export accounts for 3,811 body bytes. Sharing the frame helpers reduced the parent assignment export by 312 bytes. On Windows the executable gained 4,608 bytes of code, 512 of resources and 2,108 of overlay. The main `placeHierarchy` range spans 3,658 bytes in the x64 exception directory. Both the editor and Hub match their separate uninstrumented code sections byte for byte.

Relative to f0c7990, the shell has grown by 26,619 bytes (7,778 gzip), WASM by 97,584 (12,392 gzip) and the EXE by 248,528 (127,551 gzip). The original revision lacks the standalone editor. See the receipt for all five sizes, process counters and per-launch measurements.

### Next journal check

Start with a failed internal write. The [CPU diagnostic](evidence/U2.2h.json) under `openReplayFailure` creates A and B. Run Undo of a detach, Redo of an attach and Redo of a wrap. All three controls restore both entities. Repeat after removing B with `destroyEntity` outside recorded history. In [SceneStore](src/scene/scene_history.cpp), Undo ignores the failure from `replayUndo` and Redo ignores failures from `applyHistoryOp`. Each reports success, advances the revision and transfers the entry. The first two operations leave A without its intended parent. The last recreates the wrapper with only A attached.

Compiling the previous hierarchy and ungroup sources against the same CPU library gives the same six results. The journal source is unchanged. This intervention tests an internal invariant. No ordinary UI or API action has produced the missing reference in these tests. Validate the whole operation before changing either stack. Include GUIDs created or removed inside that same entry, the U0 pressure and rollback cases and the successful selection exchange.

Create A and B, set B to 42.25 mm, wrap them, select A and B with A as primary, then Undo and Redo. The rows and focus agree. The PWA returns the selection with each history result and the desktop returns a success message. Try Redo again. The PWA succeeds with unchanged selection. The EXE reports `Nothing to redo`. The first Undo on an empty scene also differs. [Native history readers](../tests/runtime-pair.mjs) already use `status`. Preserve them when consolidating [command results](src/editor/frame_ai_editing.cpp) and [the browser journal](../index.html). Hold U2.3 until the small document shares its forward and inverse writes.

## U2.2 History and primary focus

**Keep U2.2 open.** Creation of a group, wrapping rows, ungrouping and moving a branch now restore the selection that was live when the user last crossed the edit. An unrelated position edit leaves the live selection alone. Both editors still own their own history stores.

[Measured pair 881a9b6](https://github.com/mozg4D/frame/commit/881a9b6604287f87ad6c0e89a9a6a6274fab7738) · [Receipt and raw measurements](evidence/U2.2g.json) · [Reproduction](../tests/NATIVE_TESTING.md#small-document-hierarchy-u22)

### Replay and command order

- On [0e86bc4](https://github.com/mozg4D/frame/commit/0e86bc4a8b9782036f72d9a6258cd1743d6e0b2c), changing focus before Undo and Redo exposed six desktop mismatches in 35 states. The new projection matches the previous PWA on all 35. Direct calls in both editors also passed [55 states](../tests/document-hierarchy.mjs) including an empty selection, new group focus after restoration, and a failed atomic batch between Undo and Redo.
- In [SceneStore](src/scene/scene_history.cpp) the desktop exchanges one ordered GUID list and primary GUID at each replay. [Row changes](src/scene/scene_hierarchy.cpp) carry typed keys and one selection per edit. They replace the captured callbacks with fixed results on these routes. Standalone reparenting uses the same exchange. The history budget counts saved vector capacity, including growth and shrinkage. Rollback discards its temporary history without recording the opposite selection. The PWA restores the saved primary object independently of list order after a rollback.
- With A in the scene, issue Create B, Undo, Inspect, Redo and Inspect together. The two reads used to see B both times in the PWA. The first read now sees only A and the second sees B with its original ID and focus, followed by A. The window request reserves its FIFO place immediately and opens History after pending input settles. An API call uses its existing admission. Holding the Browser pointer over a parent previously let window Undo delete its child. A conflicting window request now returns `BUSY` and Ctrl+Z leaves both the document and diagnostics intact.
- Before this change, all 30 API replays and none of 12 shortcuts had a History ticket on the web. The private builds now observe 15 Undo and 15 Redo entries through the API and seven Undo and five Redo entries through keyboard input in **each** editor. Each entry has one successful History step. No entry escaped admission. The normal link audit verifies the shipped desktop code and WASM separately from this diagnostic build.

### Timing and size

| Calls after changing focus | Previous median / p95 | New median / p95 |
| --- | ---: | ---: |
| PWA Undo | 4.6917 / 5.1651 ms | 4.6846 / 5.1769 ms |
| PWA Redo | 4.8757 / 5.5415 ms | 4.8228 / 5.3020 ms |
| EXE Undo | 0.1823 / 0.2519 ms | 0.1807 / 0.2093 ms |
| EXE Redo | 0.1781 / 0.2410 ms | 0.1801 / 0.2126 ms |

The [release timing fixture](../tests/document-timings.mjs) sets B to world X 42.25 mm and wraps A and B. Each timed pair uses a fresh edit. The original f0c7990 browser doubled B's X on the second Redo of the same wrap. The previous and current browsers held 42.25 mm across all 17 repetitions. In the table each build has four fresh launches per host, with 120 calls per direction in the browser and 400 on Windows. Only the history round trips are timed.

The two short comparisons returned 1 with 47 and 10 paired signals. Only the longest desktop Undo after an atomic edit repeated in both. In the longer sample of 800 Undo calls per build that maximum rose from 1.432 to 1.548 ms, while the median fell from 0.575 to 0.572 ms. No median, p95 or worst time had a higher candidate minimum than the previous maximum across all four launches of the longer comparisons. In another four desktop processes per build, each with 400 repetitions, the median of assignment, inspection, grouping and inspection together rose from 0.4773 to 0.4928 ms. The slowest atomic Undo fell from 1.703 to 1.605 ms. Atomic Redo had one longer tail, from a maximum of 1.576 to 4.698 ms, with medians of 0.561 and 0.553 ms. The launch ranges overlapped. The [receipt](evidence/U2.2g.json) includes the outliers.


The EXE shrank by 9,699 bytes, the shell grew by 1,461 and the standalone editor by 712. WASM kept the same size and 219 exports. Replacing the previous 64-byte source ID with the new one reproduced the complete shipped WASM. The browser uses the existing command service. Compressed sizes, raw timing samples, process counters and coverage limits are in the receipt.

### Verification and remaining work

- The two release Hub targets each passed 166 states. These include 32 input steps and 50 history states. The separate 84-state comparison includes 282 group descriptions. Input uses Playwright events and Win32 messages on an inactive desktop.
- Passed the release pair, the U0 pressure and rollback cases, both Player exports, isolated offline editor, 999 assertions in six focused native suites, 31 browser history CPU checks, 16 syntax checks, 211 WASM checks, five web sync checks and seven inventory controls. Scene Control passed 716 CPU and 2,095 hardware browser checks at DPR 1 on the RTX 2080 Ti. The Force Color write took 2,058 ms against 3,000 ms on this run. Previous intermittent overruns remain recorded.
- Physical input, interactive WebView2, full local suites, DPR 2, other plugins and large scenes remain untested here. No exceptions added.
- Next, create A and B under P. Set X to 0.25 and 42.25 mm while P is at zero. Move P to 2^54 mm. Grouping the two leaves A at local -44 mm on the web and -42 mm on desktop. In a fresh copy, assign A under B and ungroup B. The PWA reports A at local zero and the EXE preserves 0.25 mm within metre storage roundoff. Redo reproduces both differences. The zero-parent controls pass. Resolve this precision loss and the separate forward and inverse writers before cross-save.

## U2.2 Group inspection

**Keep U2.2 open.** On the 42.25 mm document both editors now describe A under B, including B's direct inputs and world bounds. Changing the selection between history commands still exposes a difference after creating a group, wrapping A and B or ungrouping B. Reparent and absolute position are separate controls.

[Measured pair 858cea0](https://github.com/mozg4D/frame/commit/858cea0adb42350b0cf4d41126b6676b8f4355aa) · [Receipt and raw measurements](evidence/U2.2f.json) · [Reproduction](../tests/NATIVE_TESTING.md#small-document-hierarchy-u22)

- On [d24598e](https://github.com/mozg4D/frame/commit/d24598e353e7a9bf6dcd7d0916282ce707c5fc82), the EXE reported no sources for B and null group bounds. In the seven before/after projections the PWA result stayed identical. The EXE changed eight source lists and 24 group boxes and supplied an explicit null build error for those 24 groups.
- [The shared inspection code](src/editor/inspection.cpp) links direct inputs in authored order, then propagates world geometry boxes once from leaves to roots. An empty group gets a view-dependent box centered on its own world origin. The 12-pixel helper contributes no geometry to an ancestor. Each adapter supplies current geometry and the pixel scale in millimetres. Scratch costs 72 bytes per authored row plus the desktop slot lookup. A full browser inspection with groups uses one WASM projection, with no polygon transfer or GPU readback.
- The typed read can run during a gesture and in a batch. It creates no Undo entry. The native bridge emits the structured result and the desktop command log keeps only success status. The private builds recorded ten calls to the handler and ten admitted reads per host, with no projection outside an admitted read. Private desktop code and WASM match the corresponding shipped code in the separate link audit.
- Compared 84 live states per host, including 282 group descriptions. Checked local and world frames, stable IDs, pivots, flags, selection and ordered children. Checked the box radius with independent projections within 0.02 CSS px and the 100 mm cube within 0.000003 mm. The release Hub passed 113 states per target. Direct calls include four additional selection and inspection checks. Synthetic input does not qualify physical focus or device routing.
- Other descriptors, individual mutation replies, geometry producers and general generator semantics remain outside this claim. Direct creation of a Target under B still places it at world X 42.25 mm in the PWA and X 0 mm in the EXE. Track this separate, unchanged discrepancy in U3.

### Inspection measurements

| Median on the 96-group chain | Original f0c7990 | Previous d24598e | Current 858cea0 |
| --- | ---: | ---: | ---: |
| PWA | 49.7009 ms | 50.0752 ms | 49.2774 ms |
| Windows EXE | 4.0350 ms | 3.9372 ms | 2.4995 ms |

Each figure includes 80 reads from two fresh launches. P95 went from 58.1191 to 55.9991 ms on the web and from 5.0824 to 3.0141 ms on Windows. The desktop reply grew from 54,710 to 73,972 bytes with the missing inputs and boxes. The first candidate [fe67ea5](https://github.com/mozg4D/frame/commit/fe67ea5ede35f2676c6ef6085c840f4ceb0fe650) took 4.6254 ms against 3.8979 ms on its paired control. Writing the literals 0 for either sign of zero and 1 for exact unit entries saved conversion time. All other entries retain 17-digit precision. The old and new encoders emitted identical bytes for 10,000 matrix pairs. Both editors retained the same 84 projected states after the optimization.

The full measurement on the expanded fixture covered 400 repetitions per build on Windows and 120 on the web. Median inspection fell from 0.2804 to 0.1947 ms on desktop and from 3.7451 to 3.6673 ms in the browser. The two short budget comparisons returned 1 with 28 and 23 paired signals. The document timing comparisons returned no signals. The longer runs covered every recurring paired and historical signal in both launch orders.

Three individual p95 increases stayed separate across launches. Browser grouping took 0.273 ms longer. Desktop Undo and Redo around an atomic edit took 0.066 and 0.065 ms longer. All three immediately followed inspection. Summing the calls for each repetition, p95 for assign, inspect, group and inspect fell from 20.932 to 20.749 ms in the PWA. For the EXE the first Undo bracketed by reads fell from 1.616 to 1.504 ms and Redo from 1.567 to 1.488 ms. After an untimed 25 ms pause the desktop p95 differences changed sign. With a 45 ms pause the browser group median remained 0.451 ms higher. The per-launch ranges overlapped. Keep this comparison for the history work. No budget changed.

WASM grew by 1,529 bytes, 620 with gzip and 743 with Brotli. It has one new export for the shared projection. The shell grew by 3,288 bytes, the EXE by 10,308 and the offline editor by 2,188. The receipt includes cumulative sizes, process counters, raw samples and function sizes. Memory samples at measurement boundaries can miss short-lived allocations.

### Checks and remaining work

- Passed the release pair, U0 pressure and rollback, standalone editor, both Player exports, command contract, hardware Hub replay, six focused CPU suites, 16 syntax checks, 211 WASM checks, five web sync checks and seven inventory checks. Hardware was an RTX 2080 Ti at DPR 1.
- Scene Control passed 716 CPU and 2,095 browser checks. The Force Color write crossed its 3,000 ms limit twice. Alternating the two builds reproduced an overrun and a pass on **each** version under variable machine load. The isolated retry took 2,258 ms and the final suite 2,034 ms. The limit stands and the intermittent timing remains open.
- Skipped physical input, interactive WebView2, DPR 2, other plugins, full local suites and heavy projects. No exception was added.
- The next [history comparison](evidence/U2.2f.json) changes the selection before Undo and before Redo. The EXE returned the wrong membership or focus in six of 35 states. The browser also lost primary focus on a failed batch. The API entered the browser History ticket 30 times out of 30. None of the twelve shortcut replays did. Resolve these before comparing the two journals and starting cross-save.

## U2.2 Object selection and primary focus

**Keep U2.2 open.** The PWA and Windows editor agree on the selected rows and primary object in the 42.25 mm document. The next check is the object description from `scene.inspect` after adopting A under B with Gap between them.

[Measured pair f620448](https://github.com/mozg4D/frame/commit/f620448c48533700064bed7e23b9d17c87da343a) · [Receipt and raw measurements](evidence/U2.2e.json) · [Reproduction](../tests/NATIVE_TESTING.md#small-document-hierarchy-u22)

- On [b5273fc](https://github.com/mozg4D/frame/commit/b5273fc1210201aacf9187406d91b9a856d36bdb), `scene.select` with Gap, B, Gap returned `objects` in the browser and `ids` in the EXE. Neither exposed primary focus. Clicking Gap and Ctrl-clicking B put B first in the browser tree, while the viewport and EXE reported Gap first.
- [The portable planner](src/editor/ungroup.cpp) orders and deduplicates requested rows, retaining the first requested hash as primary. The same rows in a different request order can change focus. Clicking a row makes it primary. Ctrl removal focuses the first remaining row. Clearing the selection yields a null primary. Browser adapters still resolve hits, modifiers and Shift anchors. [SceneStore](src/scene/scene_hierarchy.cpp) and [the web editor](../index.html) apply the plan to their live state.
- [The registry](src/editor/command_service.hpp) provides the public `scene.select` schema and keeps selection outside atomic batches. Supply string IDs to the public command. Object mode returns `objects` and `ids` in authored order, `count`, `primary`, `mode`, `scope` and `components`. The browser retains its viewport diagnostics. The [desktop adapter](src/editor/frame_ai_bridge.cpp) returns a structured result and avoids storing the hash arrays in the command log. [Inspection](src/editor/frame_ai_tools.cpp) includes the live primary and count. The ordered selection, primary, count, scope and mode matched in 74 observations per release editor.
- [Direct checks](../tests/command-contract.mjs) covered 14 selection states including preflight rejection, primary-only changes, Undo, Redo and references to `primary`, `objects` and `ids`. A request containing 10,001 copies of one hash selected one owner. The schema no longer caps the ID list at 10,000. Clearing selected vertices kept the editable owner. [The Hub](../tests/document-hub.mjs) exercised 31 hierarchy, 12 assignment, 19 position, 12 selection and 29 input states per release editor.
- The private builds each counted eight planner calls and eight successful Select steps in the selection scenario. In the UI replay each counted 17 calls and 17 Select steps including seven toggles. No observed call escaped its Select ticket. Playwright and synthetic Win32 messages exercised the row and keyboard paths. The private PWA used its intercepted shell and direct API reads. Physical input and operating system focus transfer remain untested.
- The release pair, both Player exports, offline editor, history pressure, rollback and bypass probes, 980 assertions in six native suites, 210 WASM checks, syntax and web sync passed. Scene Control passed 716 CPU and 2,095 browser checks. The inventory maps 153 public commands and 45,400 routes. Its WASM bytes and desktop code section match the release.
- Relative to b5273fc, WASM grew by 1,145 bytes (290 gzip), the EXE by 8,220 bytes, the shell by 908 bytes and the offline editor by 780 bytes. The service worker kept its size. The ordered selection and toggle exports occupy 241 and 450 body bytes. The WASM call uses eight temporary bytes per input row. The first scratch key returns the primary slot. No geometry is copied. Cumulative size deltas from f0c7990 are in the receipt.
- Both short latency comparisons requested review (exit 1). Of 25 and 39 paired signals, seven repeated across five operations. None repeated for the same selection percentile. Both separate document controls had zero signals. The longer comparison repeated all recurring signals and four selection cases on the release pair in A-B-B-A and B-A-A-B order. Each build ran four times per host with five warmups per launch. No thresholds changed.
- Starting from A, selecting Gap, B, Gap took 33.3695 to 33.3375 ms at the median in the PWA, 33.9393 to 33.9111 ms at p95 and 34.2860 to 38.0027 ms at worst (120 calls per build). In the EXE the median went from 0.0495 to 0.0442 ms, p95 from 0.0947 to 0.0807 ms and the maximum from 0.3658 to 0.1628 ms (400 calls per build). For a 131-byte request the first JSON result grew from 444 to 577 bytes in the PWA and from 121 to 266 bytes in the EXE. Both keys share the same array in the browser and are serialized separately.
- In the expanded PWA replay, the `scene.select` median rose from 31.9747 to 32.3005 ms (360 calls per build). The maximum `scene.new` time in the shorter PWA scenario rose from 10.6518 to 20.0055 ms. A further four launches isolated the change to selecting the parent after Undo and inspection. Across six launches per build, that median went from 29.9528 to 32.2332 ms (200 samples per step). The other two medians increased by less than 0.07 ms. The two short runs put the median for all three consecutive commands together at 39.1048 to 40.4908 ms on the previous build and 38.8274 to 40.4879 ms on this one. The six launches put `scene.new` p95 at 9.3847 and 9.4757 ms respectively, with worst calls of 19.2538 and 20.0055 ms. These API times include host scheduling and transport. Keep both measures visible in subsequent reviews.

In a separate `scene.inspect` probe after assigning A to B and selecting Gap and B, both editors reported B, Gap, A and the same parent, local and world matrices, pivots and selected rows. The PWA listed A in `B.sources` and returned bounds for the three groups. The EXE returned an empty `B.sources` and null bounds. The receipt records both observations for the next comparison. The live scenes, other selection writers, viewport gestures, component editing, inspection and host journals still need separate review. Keep U2.3 and broad manual acceptance on hold.

## U2.2 Absolute position

**Keep U2.2 open.** Numeric entry and `transform.set` now use the same C++ operation for absolute position and both directions of replay on one ordinary root. Next, select Gap followed by B on the same document. Compare the returned `scene.select` fields, order and primary focus with `scene.inspect` and both viewports.

[Measured pair 8fc1795](https://github.com/mozg4D/frame/commit/8fc17957bbc5d6b2c23a2c3442d76f4abbf6de2a) · [Receipt and raw measurements](evidence/U2.2d.json) · [Reproduction](../tests/NATIVE_TESTING.md#small-document-hierarchy-u22)

- On [4713f7c](https://github.com/mozg4D/frame/commit/4713f7ca1003d188ea535f26ce373d0d766af000), setting world X from 2^54 mm to 42.25 mm produced 42 mm in the PWA and 42.96875 mm in the EXE. Both added a rounded delta to the previous translation. [The shared handler](src/editor/position.cpp) solves an aligned axis directly, takes account of the local pivot and uses the inverse parent basis for coupled axes. The local linear frame stays unchanged. Object coordinates exclude the parent origin.
- The [browser](../index.html) and [desktop field](src/ui/editor_ui_fields.cpp) use the same placement calculation as their public commands. Direct desktop entry for this case no longer clips positions at ten million metres. [Desktop command results](src/editor/frame_ai_editing.cpp) now preserve round-trip precision. The [WASM adapter](wasm/wasm_core_io_api.cpp) uses 264 bytes for placement or 144 bytes for replay. Each operation makes one core call plus allocation and release. The shared edit holds two triples of Float64 coordinates. Hosts bind the edit to a stable identity and retain their own journal and pivot bookkeeping. [Desktop history](src/scene/scene_history.cpp) no longer replays a full transform delta for this edit. No geometry crosses this boundary.
- [The release Hub](../tests/document-hub.mjs) routed 31 hierarchy, 12 parent assignment, 19 absolute position and 22 input states per editor. After changing B, selecting Gap and undoing the edit, typing 99 for Gap and pressing Escape preserved Redo for B. Gap stayed selected and stationary. [Direct API checks](../tests/document-hierarchy.mjs) also covered World and Object coordinates, repeated values and atomic rollback.
- In each private build the eight position commands made six changes under Transform. With Redo the probes counted twelve forward writes and six inverse writes. The field replay produced one change, two forward writes and one inverse. The intercepted PWA used direct calls in this trace. The private EXE used the Hub. Playwright and synthetic Win32 messages on an isolated desktop exercise UI paths. Physical input and operating system focus transfer remain untested.
- Paired release, U0 history pressure, both standalone exports, 974 assertions in six native CPU suites, 210 WASM checks, syntax, web sync, numeric display, affine and history contracts, Scene Control (716 CPU and 2,095 browser checks), inventory and bypass probes passed. The CPU affine harness now loads the extracted freeze and publish helpers alongside the production delta code. The inventory maps all 153 public commands and records 45,380 routes. Its WASM bytes and desktop code section match the release. The Windows link map contains `placePosition`. The build has no separate `writePosition` symbol. Private execution probes cover both functions.
- Relative to 4713f7c, WASM grew by 2,382 bytes (977 gzip), the EXE by 7,276 bytes, the HTML shell by 3,507 bytes and the standalone editor by 2,347 bytes. The service worker kept its size. The two new export bodies occupy 1,578 and 177 bytes. The receipt includes cumulative deltas from f0c7990.
- Both short latency comparisons requested review (exit 1). Of 47 and 25 paired signals, twelve repeated. The two document comparisons had three signals and then none. The longer controls covered every recurring paired signal and both position fixtures. Each build ran first and last in four-launch sequences, A-B-B-A and B-A-A-B, with five warmups per launch. No measured metric put all four candidate launches above all four previous launches.
- For a root at world X = 42.25 mm, the PWA median rose from 17.0565 to 17.1430 ms and p95 fell from 17.5286 to 17.4984 ms (120 calls per build). The worst call rose from 17.6797 to 19.1401 ms. In the larger hierarchy the PWA median fell from 17.0085 to 16.9528 ms. Desktop median went from 0.1995 to 0.1940 ms and p95 from 0.2392 to 0.2241 ms for the simple case (400 calls per build).
- Keep watching desktop `scene.new` in the atomic replay. Its median rose from 0.2031 to 0.2666 ms. The ranges of per-launch medians were 0.1830 to 0.2794 and 0.1859 to 0.2997 ms. This replay has no position command. These API times include transport and scheduling on one machine. No thresholds changed.

The two editors still own separate scene and history stores. Selection results use `objects` in the PWA and `ids` in the EXE. Other selection paths, inspection, numeric gesture previews, multiple independent roots, component and pivot edits, cameras, constraints and other transform channels remain outside this proof. Keep U2.3 and broad manual acceptance on hold.

## U2.2 Direct parent assignment

**Keep U2.2 open.** On the small document, direct assignment and a Browser drop now put A at the same position under B while preserving their distinct ordering rules. Next, share the absolute X edit and its inverse across the numeric field and `transform.set`. Check changes to selection between the edit and Undo.

[Measured pair 25186fe](https://github.com/mozg4D/frame/commit/25186fee2143c07adcb3af09573beec79bcfdc7d) · [Receipt and raw measurements](evidence/U2.2c.json) · [Reproduction](../tests/NATIVE_TESTING.md#small-document-hierarchy-u22)

- Create A, Gap and B in that order and set B to world X = 42.25 mm. [Assign A to B](../tests/document-hierarchy.mjs) to keep B, Gap, A. [Drag A into B](../tests/document-input.mjs) to get B, A, Gap. Both routes give A local X = -42.25 mm and world X = 0. Selecting Gap then B gives B, Gap in both editors. Select A before Undo to restore B, Gap on Undo and A on Redo.
- [The shared calculation](src/editor/ungroup.cpp) cancels the common ancestry before composing the two paths. It uses caller-owned rows and preserves reflection and shear. Existing Cloner inheritance breaks stop matrix composition. Validate the rest of each path for cycles. Each host stages all moved roots before applying a drop. A second root that overflows leaves both objects and history unchanged in the desktop test.
- The first release build failed the new precision check. [Desktop inspection](src/editor/frame_ai_tools.cpp) rounded the world translation of B to 12 significant digits. Position and matrix fields now retain Float64 precision. Under a shared ancestor at X = 2^54 mm, A and B at local 0.25 and 42.25 mm produce exactly -42 mm after assignment. The replay checks exact local and world matrices through Undo and Redo.
- [Desktop history](src/scene/scene_history.cpp) exchanges selection and primary GUIDs on replay. A parent change and rename share one history entry. A repeat assignment leaves Undo untouched. The empty string detaches. Invalid types, cycles and missing parents reject without changing the document. An atomic failure after creating a referenced parent and renaming the child restores the original scene.
- The second candidate passed assignment but failed Cloner Undo. [Generator creation](src/editor/scene_creation.cpp) now takes explicit sources without using the live selection as scratch space. Three sources in the order Two, Three, One retain this order. Undo restores Three, Two, One or just One, depending on the prior selection.
- The [Hub replay](../tests/document-hub.mjs) checked 31 hierarchy, 12 assignment and 20 input states per editor. In the private builds each editor made three changed assignments under Update and one multi-object sort under Select. One drop applied one frame and one ordered move inside one Update. The input test used browser events and synthetic Win32 messages on an isolated desktop. Physical input and OS focus transfer remain untested.
- Paired release, both standalone exports, 966 assertions in six native suites, 210 WASM checks, syntax and web sync, U0 pressure, atomic rollback and bypass probes passed. Scene Control passed 716 CPU and 2,095 WebGPU browser checks. One CPU operation exceeded its 4-second limit during simultaneous linking and passed with the same limit after the builds finished. The inventory reconciles all 153 public command names and 45,345 routes. Its WASM bytes and native code section match the shipping pair. The Windows link map shows the selection sort helper in the shared object file, with no standalone wrapper symbol.
- Relative to [473e957](https://github.com/mozg4D/frame/commit/473e9576b4a381ab2b57f75de01289fe2661102e), WASM grew by 8,634 bytes (3,285 gzip), the EXE by 28,803 bytes, the HTML shell by 4,787 bytes and the offline editor by 6,075 bytes. The service worker kept its size. The new exports transfer one 104-byte row per ancestor plus one result, or 8 bytes per requested selection item. No geometry passes through these calls.
- Both short timing checks requested review (exit 1). With 12 launches per comparison, 22 and 23 paired metrics exceeded the previous range. Only PWA Redo p95 repeated, 7.0413 to 7.5954 ms pooled. No assignment or group metric repeated in both separate document comparisons. Across 40 calls per build, median assignment took 3.5970 to 3.6042 ms in the PWA and 0.0629 to 0.0625 ms in the EXE. Desktop p95 rose from 0.0783 to 0.1607 ms.
- In longer A-B-B-A controls with five warmups per launch, PWA Redo p95 went from 5.9032 to 4.9190 ms (120 calls per build). Desktop assignment p95 went from 0.0897 to 0.0852 ms and group p95 from 0.1480 to 0.1420 ms (200 each per build). The worst desktop group call rose from 0.2240 to 0.2558 ms. Keep all raw signals and thresholds. These are small-document API round trips on one machine.

The shared operations cover placement and the order of an explicit object selection. Each host still owns the live scene and its journal. Selection results use `objects` in the PWA and `ids` on Windows. Other fields, focus and gesture handling, constraints, copying, implicit hierarchy edits, inspector projections and inverse publication remain separate. Keep U2.3 and manual acceptance on hold.

## U2.2 Browser moves and numeric input

**Keep U2.2 open.** The release replay passes 31 API states and 20 input states on each editor. Next, assign A to translated B through `scene.update` with Gap between them. A direct parent assignment must retain A's authoring slot. A Browser drop moves the entire branch. Preserve world frames, focus and the exact inverse for both operations.

[Measured pair ad411f3](https://github.com/mozg4D/frame/commit/ad411f3d2a056cf3f1063d5de45ccd44b74de35e) · [Receipt and raw measurements](evidence/U2.2b.json) · [Reproduction](../tests/NATIVE_TESTING.md#small-document-hierarchy-u22)

- After setting B to world X = 42.25 mm, dragging A across Gap into B left the desktop order at B, Gap, A with B selected. The PWA Browser selected A but the viewport still reported B. The [input replay](../tests/document-input.mjs) now requires B, A, Gap, A selected, local X = -42.25 mm and world X = 0 mm. Undo restores B, Gap, A and keeps A selected. Redo restores the drop.
- [The portable move](src/editor/ungroup.cpp) resolves covered targets and cycles iteratively and splices whole branches in authored order. It replaces the JS branch collection and splice and the desktop sibling-only renumbering for non-copy drops. [The WASM adapter](wasm/wasm_core_io_api.cpp) accepts 12 scratch bytes per row. [SceneStore](src/scene/scene_hierarchy.cpp) maps existing order keys and saves changes and focus by GUID. No persistent scene copy or new geometry readback is involved. Copy and reference assignment still follow separate paths.
- [The browser](../index.html) synchronizes the viewport at the drag threshold. [The desktop](src/ui/editor_ui_frame.cpp) keeps the reference field available until it knows the destination. Both editors reject Group while the pointer is held. Private probes observed one `moveRows` entry inside Update, none outside it, one successful Update and one successful Transform per UI replay. A ticket covers the commit. Hosts still implement previews, local and world conversion, selection, inspection and history storage.
- The packaged editor and PWA ran through two explicit Hub targets. The [Windows driver](../tests/document-window.py) sent synthetic Win32 messages to its own inactive desktop. The browser used Playwright events at DPR 1. The tests covered Alt+G, the Group and Ungroup menus and Ctrl+Z / Ctrl+Y. The desktop context menu has no Redo item. Physical device routing and focus transitions remain untested. The private PWA used direct reads because its intercepted shell did not attach to the Hub.
- Paired runtime, history pressure, contract, both standalone exports, 957 assertions across six native CPU suites, syntax, web sync, WASM matrix, numeric display, Scene Control, inventory and private trace controls passed. During concurrent linking the suite recorded a `fields.write` timing failure. The complete Scene Control browser suite passed on retry with the unchanged 3000 ms limit. An earlier package with stale embedded HTML was rejected by the build. Only the verified second package is included.
- Against `8e0b0b7`, WASM grew by 833 raw bytes, 352 gzip bytes and 608 Brotli bytes. The additional export occupies 803 function body bytes. The HTML shell grew by 1,777 bytes, standalone Frame.html by 1,052 and the EXE by 11,168. The service worker length stayed constant. The receipt also compares each file with `f0c7990`.


### U2.2b timing review

Two complete comparisons alternated `f0c7990`, `8e0b0b7` and `ad411f3` on the same RTX 2080 Ti. The API table pools warm samples and reports median / p95 in milliseconds, including transport. Each cell compares a single backend with its previous release. Startup, raw samples, memory snapshots and the original release are in the receipt. One run was discarded when Chromium changed processes between counter reads.

| Operation | PWA previous | PWA current | EXE previous | EXE current |
| --- | ---: | ---: | ---: | ---: |
| Assign parent | 3.610 / 4.325 | 3.676 / 4.308 | 0.071 / 0.111 | 0.074 / 0.118 |
| Group | 9.679 / 10.510 | 9.327 / 10.471 | 0.111 / 0.165 | 0.113 / 0.186 |
| Explicit ungroup | 14.109 / 14.572 | 14.142 / 14.971 | 0.153 / 0.210 | 0.148 / 0.186 |
| Undo in expanded replay | 4.690 / 11.531 | 4.966 / 11.384 | 0.210 / 0.714 | 0.214 / 0.730 |
| Redo in expanded replay | 4.469 / 7.305 | 5.031 / 7.095 | 0.204 / 0.245 | 0.204 / 0.261 |

The timing review command returned 1 in both comparisons. There were 53 and 32 signals against the alternating control. Thirteen recurred across seven desktop calls. None recurred in the separate reparent and group replay. The longer desktop replay alternated both builds in both orders with 100 repetitions per launch. All seven pooled p95 values fell, including Undo from 0.360 to 0.318 ms and rollback from 1.385 to 1.267 ms. The selection and Undo medians rose by 0.004 and 0.003 ms. Short-run signals remain in the receipt, including the historical comparison. No timing limit changed.

The input comparison used the same three rows on both releases. Start the timer when sending button release and stop at the first Hub inspection with A under B. This includes transport, target validation, synchronization and frame scheduling. Twenty samples per build and editor gave PWA 17.30 / 17.96 to 17.53 / 18.27 ms and desktop 28.26 / 29.05 to 28.31 / 33.50 ms. Both desktop outliers came from a single candidate launch. In a further 50 desktop drops per build, median / p95 was 28.37 / 28.83 ms previously and 28.31 / 28.75 ms in the candidate. One candidate sample took 93.59 ms. Its first inspection already had the correct parent. This end-to-end measurement cannot isolate the source of that delay. Keep it visible for the next input pass.

## U2.2 group hierarchy and ordered selection

**Keep U2.2 open.** The A then B case now agrees through a mixed document and ten Undo and Redo cycles. Continue with a native Browser drop of A onto B after setting B to world X = 42.25 mm. A must stay at world X = 0 mm, with local X = -42.25 mm. Undo the drop with the keyboard and redo it from the menu. Compare the actual Windows input path with [the browser replay](../tests/document-input.mjs), including the selection and the transaction that owns each edit. Do this before starting U2.3.

[Measured pair bdf1258](https://github.com/mozg4D/frame/commit/bdf12583f0fc547987f2268b3375d62afdcf8576) · [Receipt and raw data](evidence/U2.2a.json) · [Reproduction](../tests/NATIVE_TESTING.md#small-document-hierarchy-u22)

- [The shared editor](src/editor/ungroup.cpp) accepts targets, ancestor paths and direct children for promotion. It validates the projection, chooses the first Browser row, removes covered roots and emits ordered inserts, parent changes, removals and selected rows. [WASM](wasm/wasm_core_io_api.cpp) uses 36 bytes per projected row plus 12 bytes in caller memory. The old planner export and JS `groupObjects` and `ungroupObjects` are gone. The [browser adapter](../index.html) and [SceneStore](src/scene/scene_hierarchy.cpp) apply the writes to the existing document and history.
- [The desktop inspector](src/editor/frame_ai_tools.cpp) exposes flat authoring order. B,A,P is the flat order while the Browser visits P,B,A. New owners go to the front. The first mixed-owner build changed the nested Cloner from seven to eight occurrences. Preserving explicit `inputs` at the tail in argument order fixed this. [The paired tests](../tests/command-contract.mjs) verify a three-input permutation through one history entry. Dense order keys use a scan when a gap runs out. The inverse records only changed keys. The live registries expose 153 commands on each host, with 122 schema differences remaining.
- Group returns an object descriptor. An atomic batch can use `wrapped.hash` in a subsequent call. [The command service](src/editor/command_service.hpp) admits the document edits and history. The [Windows menu and shortcuts](src/app_frame/main.cpp) invoke `edit.history` through the bus after settling active input. [The Hub](src/mcp_hub/ws_hub.hpp) now reads the bounded health response through connection close. The header alone previously made a later process start a second server and split the targets.
- [The replay](../tests/document-hierarchy.mjs) verified 31 document states on each API and again via routed `frame_call` for each host. Checks include stable identities, exact local and world transforms, ordered selection, parentage, creation under a translated parent and mixed solid insertion. The real Hub test also matched the extracted executable to the build and confirmed a second proxy. Tests used isolated documents on RTX 2080 Ti at DPR 1. Browser input covered the numeric field, drag, Group and Ungroup menus, Alt+G and keyboard history. Private traces covered explicit ungroup, atomic commit, rollback and bypass controls on both backends.
- Passed the release build including U0 histories, standalone editor and both exported Players, 849 native CPU assertions in five suites, 210 WASM checks, 16 syntax checks, five web sync checks and 716 CPU and 214 browser Scene Control checks. Physical Windows input, interactive WebView2, large scenes, DPR 2, other plugins and full local suites were outside this change.
- The independent parent, numeric transform, selection and inspector code in `index.html`, `frame_ai_editing.cpp`, `frame_ai_tools.cpp` and the native UI still needs consolidation. The browser and native history stores and GPU resource lifetimes remain separate. The two journals applying shared group writes do not demonstrate a single document writer. No exception requested.

### U2.2 timing and size review

Two runs of [the release benchmark](../tests/ungroup-baseline.mjs) and two of [the reparent and group benchmark](../tests/document-timings.mjs) alternated original `f0c7990`, accepted `0ac7da2` and current `bdf1258` in both directions. Each cell gives pooled median / p95 API round-trip time in ms. Each build has four isolated launches per host per benchmark, with ten warm replays per launch. The receipt includes cold calls, raw data, process and GPU counters, and transfers. A separate attempt lost a Chromium process before counter sampling and was discarded in full.

| Operation | Web accepted | Web current | EXE accepted | EXE current |
| --- | ---: | ---: | ---: | ---: |
| Create Group | 15.8851 / 19.3463 | 15.9854 / 19.3358 | 0.2743 / 0.4744 | 0.2673 / 0.5078 |
| Reparent | 3.7043 / 4.2728 | 3.7357 / 4.5272 | 0.0620 / 0.0862 | 0.0641 / 0.1052 |
| Group A and B | 9.4994 / 10.3018 | 9.6283 / 10.8294 | 0.0744 / 0.1292 | 0.1117 / 0.1899 |
| Set world X | 17.0812 / 18.3139 | 17.4305 / 18.1228 | 0.2200 / 0.2950 | 0.2125 / 0.2375 |
| Inspect | 3.0574 / 3.8795 | 3.1485 / 3.7418 | 0.1938 / 0.3587 | 0.1829 / 0.2512 |
| Explicit ungroup | 14.5154 / 15.6452 | 14.4477 / 15.8328 | 0.1440 / 0.1896 | 0.1455 / 0.2072 |
| Undo | 4.5740 / 11.7534 | 4.5864 / 11.7506 | 0.1963 / 0.7866 | 0.1981 / 0.8647 |
| Redo | 4.9250 / 6.9290 | 4.8011 / 7.3611 | 0.1872 / 0.4205 | 0.1903 / 0.3882 |
| Atomic rollback | 79.9117 / 81.0042 | 80.3877 / 81.4709 | 0.6554 / 0.7633 | 0.7192 / 1.5833 |

- **Timing review remains open.** The ungroup comparison flagged 17 recurring metrics against the simultaneous control and 76 against archived measurements. Several concern Windows atomic commit, rollback and history. The expanded web case peaked at 750.3 MiB of sampled private bytes and 171.8 MiB of dedicated GPU memory on the new pair, compared with 759.3 and 172.3 MiB. Windows samples were 496.8 and 221.2 MiB, compared with 502.2 and 221.2 MiB. Samples only cover block endpoints.
- To investigate the Windows tails, replayed `atomicUngroup` via `desktopHost` with five warmups and 100 replays per launch, in accepted, current, current, accepted order. Over 200 samples per command per build, commit median / p95 was 0.7758 / 1.5683 then 0.7777 / 1.4471 ms. Rollback was 0.7455 / 1.5161 then 0.7568 / 1.5267 ms. The p95 ranges across launches overlapped for each command. The short-run p95 increase did not persist at that magnitude. Keep the original alerts.
- All three recurring metrics in the additional benchmark concern desktop Group. It now serializes a usable group descriptor, increasing the logical response from 91 to 471 bytes. The median increased by 0.0373 ms. Menu dispatch skips JSON serialization. The original Windows and web Group times were 0.0982 / 0.1717 and 8.9032 / 10.3544 ms respectively. Revisit the desktop adapter cost during inspector migration.
- Relative to U2.1, the shell grew 1,159 bytes (434 gzip), WASM 999 bytes (261 gzip, 731 fewer Brotli), EXE 1,730 bytes (1,177 gzip) and offline editor 924 bytes (1,097 gzip). The service worker stayed the same size. The hierarchy ABI body is 1,128 bytes with inlined editor logic. Its sort helpers occupy 6,014 bytes in this build. The previous planner export was removed, keeping 212 public WASM functions. The receipt includes cumulative changes from the original pair.

## U2.1 command contract

**Continue with U2.2 on current remote main.** Create A and then B under the same group. The PWA inserts B,A and the EXE inserts A,B. Both preserve their own order in the promoted selection. Pin the PWA order, world X = 42.25 mm and one Undo and Redo through creation, parenting, selection, transform, inspect and ungroup before replacing either hierarchy writer. Include the actual entry routes specified in [U2.2](../UNIFIED_CORE_PLAN.md#u2-prove-the-entire-route-on-a-small-document). Keep broad manual acceptance on hold.

[Measured pair 5152928](https://github.com/mozg4D/frame/commit/51529288db7e13964f17fa18368648d7aa1f9a26) · [Receipt and raw measurements](evidence/U2.1.json) · [Reproduction](../tests/NATIVE_TESTING.md#command-contract-u21) · [Public batch contract](../tools/README.md#batch-placement-and-measurement)

- [CommandService](src/editor/command_service.cpp) and its [typed registry](src/editor/command_service.hpp) now cover `scene.ungroup` and `api.batch`. The browser promise queue and desktop event loop schedule requests. The service admits one ticket, rejects overlapping work and gestures, advances the batch and decides whether to return, commit or roll back. Coordination reads can proceed outside the editing queue. Host journals still have to confirm restoration.
- [Browser calls and menu](../index.html) and the native [CommandBus](src/editor/command_bus.cpp), [menu](src/app_frame/main.cpp), [pipe and script](src/editor/frame_ai_bridge.cpp) use the same admission policy. Removed the direct Browser menu write, the old atomic list and export, separate alias rules and independent batch completion counters. The [native collaboration handler](src/editor/frame_ai_collaboration.cpp) now distinguishes dispatch failure from a completed request containing a failed batch. Updated the Scene Control decoder.
- Ungroup returns `objects` in promoted order. Unknown IDs report `NOT_FOUND`. Both hosts reject an undeclared reference before executing a prefix. Empty, nested and malformed batches fail preflight. Ordinary runtime errors preserve completed edits. Only ordinary batches allow `continueOnError`. Atomic batches require reversible commands. Direct retries execute against current state. An identical attributed retry returns the stored result. See [executable cases](../tests/command-contract.mjs).
- Passed the paired release build, U0 pressure histories, standalone editor, both exported Players, WebGPU and DX12 on RTX 2080 Ti at DPR 1. The contract checked 24 invalid requests per host, FIFO, references to returned children, attributed retries, Undo, Redo, a held browser pointer and a real Browser context menu action. Native menu admission and the gesture hook ran on CPU. Private probes observed one actual ticket per atomic replay on each host and detected bypasses. The final WASM and desktop code section matched the link proofs. Both hosts advertise 153 commands. Schema differences fell from 125 to 123.
- Document changes and history storage are still in `ungroupObjects` and [SceneStore::ungroup](src/scene/scene_hierarchy.cpp). Local IDs, descriptive inspector fields, eligibility for pending commands, the legacy Windows batch transport and live Hub routing remain separate. Physical Windows input, interactive WebView2, live Hub, DPR 2, heavy scenes, other plugins and full local suites were outside this check. No exceptions.

### U2.1 timing and size review

Two independent runs alternated the original `f0c7990`, the accepted `9630a94` (same shipping bytes as `9299402`) and the current pair in both orders. Each cell gives the pooled median / p95 in ms over 40 warm API round trips. Original selected ungroup measured 14.355 / 15.121 on web and 0.083 / 0.112 on Windows.

| Operation | Web accepted | Web current | EXE accepted | EXE current |
| --- | ---: | ---: | ---: | ---: |
| Selected parent | 14.726 / 15.158 | 14.668 / 14.969 | 0.069 / 0.103 | 0.093 / 0.120 |
| Explicit parent | 14.411 / 14.792 | 14.295 / 14.793 | 0.078 / 0.120 | 0.137 / 0.184 |
| Unknown ID | 1.233 / 1.526 | 1.206 / 1.415 | 0.074 / 0.117 | 0.060 / 0.086 |
| Atomic commit | 80.015 / 80.449 | 80.087 / 80.441 | 0.676 / 0.895 | 0.715 / 0.965 |
| Atomic rollback | 80.335 / 80.748 | 80.516 / 80.988 | 0.650 / 0.909 | 0.661 / 0.947 |

- Both timing checks requested review. Six signals repeated against the paired control. Five concern the Windows success path. The new JSON result formats each promoted child with `formatCanonicalEntityJson`. Logical replies grew by 429 bytes in the one-child replay and 4,337 across the expanded replay. We accept the measured 24 and 59 microsecond median increases for these two pipe calls to provide usable child references. The menu and bus log skip serialization. Recheck this path when U2.2 shares the inspector. No timing limit was relaxed.
- The other repeated signal was the web inspection maximum, 3.690 to 4.692 ms. A separate reverse-first run after settling browser processes and ten warmups recorded 180 inspections per build. Median / p95 / worst went from 2.953 / 3.391 / 4.247 to 2.982 / 3.471 / 3.941 ms. The maximum increase did not repeat. The small median difference remains visible. Two attempts with changing process sets were discarded. Neither entered the budget.
- Relative to U1.4, WASM grew by 5,123 bytes raw, 2,223 gzip-9 and 1,895 Brotli-11. Four new function bodies include the 3,399-byte batch validator and 492 bytes for ticket operations. One export retired, leaving 212. The HTML shell gained 2,673 bytes, the standalone editor 4,071 and the EXE 23,198 including the exporter and JSON validation. The receipt records cumulative deltas, process cycles, GPU engine time, sampled memory, startup and transfer sizes. No permanent polygon copy or new GPU readback. Endpoint samples cannot establish peak memory.

## U1.4 ungroup release baseline

**U1.4 handoff to U2.1.** Start with the typed contract for `scene.ungroup`. Inspect the web registration, `CommandBus` and `executeFrameAiJson`. A successful web call returns promoted `objects` while the desktop returns a message. An unknown ID fails at different boundaries. Pin these differences before replacing either path. Cover FIFO admission, BUSY, validation, typed results, batch policy and a single transaction owner for the first case. Keep broad manual acceptance on hold.

[Measured revision 1a9dddb](https://github.com/mozg4D/frame/commit/1a9dddbd011615dac132bc3d21bd5197a3ce4a9e) · [Baseline and samples](evidence/U1.4.json) · [Run and compare](../tests/NATIVE_TESTING.md#ungroup-release-baseline-u14)

- The [release benchmark](../tests/ungroup-baseline.mjs) alternated `f0c7990` and current in both orders. The accepted `9630a94` pair has the same five shipping hashes as current. No release delta, production writer removal, runtime modification or exception. Eight fresh launches on Ryzen 7 3700X, RTX 2080 Ti, driver 621.47 and Chromium 156 at DPR 1 yielded 76 timing series. All 62 current series have a [comparison check](../tests/ungroup-budget.mjs). A single measured sample includes the host API round trip. Compare only within a backend.
- Median / p95 in ms for 20 warm calls per row. Each scenario also stores its first replay, worst stalls, host process CPU time and cycles, summed GPU engine time, memory samples and payload sizes.

| Fixture | WebGPU via Playwright | DX12 via pipe |
| --- | ---: | ---: |
| Selected group, one child at X = 42.25 mm, original | 14.554 / 14.896 | 0.089 / 0.104 |
| Same selected group, current | 14.723 / 15.334 | 0.070 / 0.084 |
| Explicit parent and unrelated selection | 14.285 / 14.838 | 0.074 / 0.086 |
| Atomic pair, one Undo | 80.282 / 80.471 | 0.673 / 0.993 |
| Second command rejects, first rolled back | 80.556 / 80.789 | 0.652 / 0.676 |

- Both hosts produced identical named parent links, world matrices and selection membership. Exact order was stable within each host. Creating A then B under a parent yields B,A on web and A,B on desktop, including the promoted selection. Preserve each observed order in evidence until U2.2 aligns it. The original Windows build rejected explicit IDs and the original browser viewport disagreed with the tree after Undo. The current [replays](../tests/ungroup-replay.mjs) pass both checks.
- [CI on 9630a94](https://github.com/mozg4D/frame/actions/runs/51405129184/job/158834636456) failed in `transformMetadataWork`. Reproduced locally and fixed the stale test fixture in [362a6e0](https://github.com/mozg4D/frame/commit/362a6e0d2987ba03914bb4993f0ccd3434817f3e). It now reads real HASH owner keys once, rejects pose cache reads and checks implicit identity restoration. Passed 344 CPU performance checks, 17 harness checks, release ungroup, unchanged U1.3 trace report and budget controls for slowdown, changed state and hardware.
- Windows process counters can lag or round short intervals to zero. All warm blocks recorded positive cycle counts. Desktop `diagnostics.frame` currently reports fixed times, so these measurements exclude it. No claim for frame presentation, per-call GPU duration, peak memory, interactive input, Hub, heavy scenes, other plugins, DPR 2 or full suites.

## U1.3 ungroup transaction traces

**Continue with U1.4 on current remote main.** Establish a reproducible baseline on uninstrumented builds before changing either transaction service. Start with the [42.25 mm replay](../tests/ungroup-replay.mjs) and the two-command success and rollback cases. Pin fixture inputs, hardware, source ID and artifact hashes. Record per-operation costs separately from launch, and compare observable results across repeated runs. Keep broad manual acceptance on hold.

[Implementation 6bacd69](https://github.com/mozg4D/frame/commit/6bacd69c944f982487cbfbb90178cafae0b098c5) · [Trace evidence](evidence/U1.3.json) · [Reproduction](../tests/NATIVE_TESTING.md#ungroup-transaction-traces-u13)

- The [private build](tests/trace/probes.cmake) instruments the real `frame::editor::planUngroup` entry. The [browser probe](../tests/ungroup-trace-web.mjs) reads the WASM entry counter before applying the plan. The [desktop probes](tests/trace/instrument.mjs) observe CommandBus, SceneStore and history publication. The [paired test](../tests/ungroup-trace.mjs) checks final link evidence, transaction ownership, revisions, child splices, selection, world frames and history. Each host passed seven ordinary edits and three rejections. An unknown GUID reaches the web handler but fails before desktop dispatch.
- Two valid operations staged twice and published once. One Undo restored the entire scene. Trying to ungroup the promoted cube reached the planner, rolled back the first edit, published nothing and retained Redo. Direct calls and host substitutes produced the expected visible edit but failed validation on both hosts. A desktop write with history disabled also failed validation. Missing and duplicate events, crossed transactions and a stalled revision were rejected.
- Shipping replay, inventory and link checks, syntax, bidirectional HASH and standalone packaging passed. Two isolated WebGPU and DX12 runs on RTX 2080 Ti at DPR 1 produced identical reports in 6.17 and 6.13 seconds including startup. All five shipping hashes match U1.2. No release, runtime change, retired production writer or exception. The private WASM adds 58 bytes and one counter export. Do not ship these test images.
- U2 still owns the first result mismatch. Web returns `objects` and desktop returns a message. `ungroupObjects` and `SceneStore::ungroup` still apply the plan independently. Browser stores two grouped UI snapshots where desktop retains one merged journal. Menu, keyboard, gesture cancellation, live Hub, plugin execution, DPR 2, large scenes and full suites were outside this run.

## U1.2 portable ungroup targets

**Continue with U1.3 on current remote main.** Add test-only probes for the live planner and both commit sites. Pair them with the existing repeated ungroup case and a deliberately bypassed call. Count one commit per successful transaction and zero for rejection or rollback. Keep broad manual acceptance on hold.

[Implementation 07c74e6](https://github.com/mozg4D/frame/commit/07c74e6ba9d0e2f8e77bc39c925a41a7f1674a91) · [Release evidence](evidence/U1.2.json) · [Reproduction](../tests/NATIVE_TESTING.md#portable-ungroup-targets-u12) · Version `2026 23 dec 20:54`

- [One portable list](src/core_sources.cmake) compiles [planUngroup](src/editor/ungroup.cpp) into desktop, CPU tests and speed WASM. It validates all targets, rejects cycles and keeps the outermost groups in authored order. The previous JS and selection-only C++ root filters are gone from this operation. Explicit IDs never replace the pre-edit selection. Omitted IDs use current selection.
- The [browser adapter](../index.html) and [Windows adapter](src/scene/scene_hierarchy.cpp) project only the requested paths. The [versioned export](wasm/wasm_core_io_api.cpp) takes 24 bytes per distinct path node including output and scratch, with one planner call and no retained data. Desktop and WASM maps correspond to the packaged bytes. LTO inlines the planner into the export and retains its sort helpers. The full desktop editor library remains outside WASM.
- Hosts still own child splices, frame application and history. Windows journals sibling changes once per affected parent, composes the child local with its group and restores selection order independently of dense storage. Web applies the plan in one pass. The browser history lock previously suppressed viewport selection restoration. Reading owners through the pose cache during restore could also preserve a dissolved group's offset in an identity child. The second Undo then returned X = 84.5 instead of 42.25 mm. The pair now checks both selection representations and three repeated edits with exact replay.
- Verified the release build, standalone editor and both offline Players, WebGPU and DX12 at DPR 1 on RTX 2080 Ti, CPU suites, ABI matrix, syntax, HASH interop and route inventory. The live pair still has 153 commands per host and 125 schema differences. Top-level property differences fell from five to four. The separate Atomic inventory digest is unchanged. No new exceptions. UI input, live Hub routing, plugin execution, large-scene measurements, DPR 2 and full suites remain outside this check.
- Relative to U0, WASM grew by 6,551 raw bytes, 2,171 gzip-9 bytes and 2,509 Brotli-11 bytes for the planner, its sort specialization and one export. EXE grew by 7,911 bytes including the exporter. The standalone editor grew by 3,784 bytes. In 30 timed implicit ungroup calls per host on fresh two-child scenes, median and p95 were 14.958 and 15.613 ms on web, 0.070 and 0.117 ms on desktop. U0 measured 14.934 and 15.746 ms, 0.087 and 0.184 ms respectively. These include local transport. The receipt includes the original baseline and worst sample. U1.4 still owes representative replay and resource measurements.
- **Next observable mismatch for U2.** Inspect the direct result of `scene.ungroup` on a valid group. Web returns `objects` and Windows returns `message`. Native also lacks the browser's item restrictions on `ids`. Keep these pending alongside the shared document, transaction service and cross-save proof.

## U1.1 route inventory

The U1.1 handoff identified explicit group targeting as the first portable operation.

[Source pair 899b1d0](https://github.com/mozg4D/frame/tree/899b1d09956bcb9a48045552e1c64b92f313fa38) · [Inventory implementation f97e079](https://github.com/mozg4D/frame/commit/f97e0798bf798d8f25650586b012af72ab8656a0) · [Receipt](evidence/U1.1.json) · [Reproduction](../tests/NATIVE_TESTING.md#unified-core-route-inventory-u11)

### What the next edit must cover

| Operation | Web owners | Desktop owners | Open obligation |
| --- | --- | --- | --- |
| Explicit ungroup | [API](../index.html#L74467), [Browser](../index.html#L19272), [ungroupObjects](../index.html#L19078) | [Menu](src/app_frame/main.cpp#L8683), [schema and handler](src/editor/command_bus.cpp#L284), [ungroupSelected](src/scene/scene_hierarchy.cpp#L843) | Resolve explicit IDs independently of the current selection. Preserve order, world frames, selection and inverse. |
| Group and parent | [groupObjects](../index.html#L19060), [moveRows](../index.html#L19317), [Alt+G](../index.html#L23935) | [Alt+G](src/app_frame/main.cpp#L6497), [menu](src/app_frame/main.cpp#L8682), [direct Browser drop](src/ui/editor_ui_frame.cpp#L6476) | Preserve the previous selection before dispatch and restore sibling order. |
| Transform | [Numeric](../index.html#L43860), [drag](../index.html#L55242), [release](../index.html#L59419) | [Field](src/ui/editor_ui_fields.cpp#L962), [gizmo](src/editor/transform_gizmo.cpp#L1675), [Escape](src/ui/editor_ui_frame.cpp#L1144), [window cancellation](src/ui/editor_ui_windows.cpp#L97) | Include direct setters and cancellation. A preview may publish only one final history record. |
| Undo and Redo | [History](../index.html#L17376), [Curves](../index.html#L11547), [shortcuts](../index.html#L23902) | [API](src/editor/frame_ai_editing.cpp#L17), [direct shortcuts](src/app_frame/main.cpp#L6504), [direct events](src/app_frame/main.cpp#L8075) | Reconcile replay, evaluation and the API action set. Doc history remains independent. |
| Batch | [JS coordinator](../index.html#L71628), including UI, metadata and GPU journals | [Bridge](src/editor/frame_ai_bridge.cpp#L1017) and [SceneStore staging](src/scene/scene_history.cpp#L105) | Share preflight, rollback and publication. Only the U0 eligibility declaration has shared ownership here. |

**Original failing case.** `node tests/runtime-pair.mjs --ungroup-only` creates two children, places their parent at world X = 42.25 mm, selects an unrelated group, then passes the parent's hash to `scene.ungroup`. The browser preserved order and matrices, selected the lifted children, restored the original state in one Undo and replayed it in one Redo. Windows rejected the undeclared `ids` and left the inspected state unchanged. U1.2 fixed this case. Keep the test through U2.

### Scope and evidence

- The shipping pair returned 153 names per host on hardware WebGPU and DX12 at DPR 1. The [scanner](../tools/inventory/report.py) reconciled 153 browser registrations, 185 native registrations including 32 desktop overrides and 14 Hub definitions. The [desktop registry](src/editor/command_bus.cpp#L85) replaces earlier handlers by name. The report retains both source locations and checks the active descriptor, including conditional WebView2 registrations.
- Of the 125 schema differences, five involve top-level properties (`authorData.replace`, `fields.list`, `fields.read`, `fields.write`, `scene.ungroup`). The first four also differ on required fields. Twelve read-only hints differ. The generated reports keep these sets separate.
- 45,180 editor rows cover public routes and conservative source candidates. Of these, 45,094 are pending review, 85 cover platform primitives and one records the U0 shared eligibility declaration. No exceptions approved. This count includes local temporaries, helper calls and overlapping routes. Four parser recoveries have explicit review rows for SVG radii and animation parameter packs. U1.3 must establish actual execution and detect bypasses. U11 must retire or reconcile every remaining candidate.
- Plugin implementation stays outside the editor migration register. The separate Atomic report includes 18 operation registrations. [PluginHost status](src/editor/plugin_host.cpp#L313) only reports native capability. The pre-existing U0 offline package and detachable EXE resources are unchanged.
- The speed WASM rebuild matched the shipped bytes. A clean MSVC Release build produced different machine code layout. Relinking the retained U0 objects with `/MAP` in a private output directory reproduced the shipped `.text` SHA-256. The final maps contain 136 matching ordinary qualified names. The Windows link includes `frame_editor` with 142 observed editor names. The WASM link omits it and shows zero such names. Inlining and overloaded names limit these counts. No handler parity is inferred.
- Passed seven scanner controls, source census, report regeneration, artifact identity, live capture and `--history-only` on both hosts, including interruption cases. No shipping writer changed or retired. All five shipping files match U0 byte for byte, giving zero size delta and 208 Frame WASM exports. No new runtime timing measurement. Live Hub routing, input replay, plugin execution, broad suites, DPR 2 and large-project performance remain untested here.

## U0 atomic history and offline packaging

**Release `2026 22 dec 23:45`** · [Artifact hashes, measurements and scope](evidence/U0.json) · [Download the editor](https://mozg4d.github.io/frame/Frame.html)

- U0.1 reproduced five native failures on [1184a4d](https://github.com/mozg4D/frame/tree/1184a4df151b380678236dac2a70bd1ebdb99c2e). With 99, 100 or 101 preceding moves, Undo stopped at X = 201. At 100 and 101 a rejected batch left X = 123 despite reporting rollback. Web passed these cases. Mixed edits also revealed delayed browser selection clearing after rollback.
- U0.2 replaces native depth-based rollback and the 100-transform eviction rule with private staging in [SceneStore](src/scene/scene_history.cpp). Redo stays published until commit. Selection uses stable GUIDs, staged mesh and texture references survive reclamation, and commit merges once. Under memory pressure a prefix of older records is retired in one vector move. Both hosts use [the original C++ eligibility list](https://github.com/mozg4D/frame/blob/899b1d0/native/src/core/atomic_commands.hpp) through the [native bridge](src/editor/frame_ai_bridge.cpp) and the WASM export `frame_wasm_atomic_commands`. Unsupported commands, including file writes, clipboard changes, preview-only transforms and independent histories, must run outside atomic mode. Ordinary batches keep their existing semantics.
- U0.3 covers cancellation, no-op, previous Redo, mixed rename/transform/triangle creation, next edit, constrained reservation, staged mesh references and unavailable inverses. The PWA still owns UI snapshots, GPU history and grouping in [index.html](../index.html). It now checks cancellation around awaited commands, pins saved snapshots, verifies rollback progress and rebinds object selection after the GPU queue drains. U2 still owes a shared coordinator, including per-producer memory admission. Tests inject allocation refusal and limited budgets. They do not exhaust physical memory or qualify every command.
- The [pair build](build-pair.cmd) also packs [Frame.html](../Frame.html) with the pristine source and 46 resources. Browser and Windows exports reopen without adjacent files. The [offline test](../tests/standalone-editor.mjs) renames the editor, exports a cube, deletes the temporary editor, then checks the Player in a clean offline context. It independently exports from the EXE and checks the same guarantees. This covers the Atomic catalogue and a geometry fixture. External project dependencies and every plugin operation have not been qualified.
- Passed `frame_tests.exe --suite=AtomicHistory` (673 assertions), `--suite=AxisTravelBeltStockAndSurfaces` (35), syntax, web-sync contract, release runtime pair on hardware WebGPU/DX12 at DPR 1, packaged exporter and standalone tests. Use `node tests/runtime-pair.mjs --history-only` for focused replay. Full suites, DPR 2 and other plugins were outside this change.
- Median time for a two-move atomic request on one group changed from 0.525 to 0.532 ms on Windows and 30.882 to 30.779 ms in Chromium. P95 changed from 0.640 to 0.847 ms and 32.309 to 32.518 ms respectively. These short runs include transport and concurrent build load. They establish no general speed improvement. Keep large-scene latency and peak memory measurements in U1.4.

- The shipped WASM moved from 5,288,039 to 5,354,790 bytes (+66,751 raw, +885 gzip-9). Rebuilding the unmodified baseline with this machine's speed toolchain produced 5,353,865 bytes. With compiler and flags held constant the new eligibility table and accessor cost **925 bytes raw, 361 gzip-9 and 212 Brotli-11**. The public Frame export count changed from 207 to 208. The old toolchain's internal `setThrew` export is absent in both local builds. The standalone editor is 8,824,154 bytes and is outside the PWA startup path.

## December 22, 2026

- **Unified core audit and plan** — [f0c7990](https://github.com/mozg4D/frame/tree/f0c7990e0524c66ee19a23dc4753531830f1f9f4) is the measured baseline. Both editors reported the same source ID and 153 tool names. The browser still owns editor operations in JavaScript, and the shipped WASM target omits `frame_editor`. The [baseline](../UNIFIED_CORE_PLAN.md#baseline) records the scope of the paired checks and the differences found.
- **Cleanup** — superseded the old handoff, UI parity matrix and native roadmap. Deferred avatar work remains in the [wishlist](../wishlist.md). Removed the two offline repackers for the retired HTML font blob. `node tests/spline-surfaces-cpu.mjs --only=textPresets` passed 601 checks including the 591 glyphs supplied by WASM.

- **Editor-unused WASM geometry exports removed (`2026 22 dec 18:20`)**
  - Removed the web-unused exports `frame_wasm_unite` (monolithic Unite; the editor uses the slab `unite_*` kernel), `retopo_qem`, `isotropic_remesh`, `subdivide`, `taubin_smooth`, `plane_slice`, `uv_project`, `spline_patch_eval`, `spline_patch_rmf_plan` with `rmf_plan_{header,free}`, `param_solid_from_spl1`, `procedural_plant` and `plant_texture_png`, plus `WasmRmfPlanHeader`, `WasmUniteOperandDesc`, their uncalled `FrameWasmCore` wrappers (`retopoQem`, `subdivide`, `planeSlice`, `evalSplinePatch`, `projectUv`, `gzipCompress`, `gzipDecompress`) and the matching standalone loader methods. The native C++ kernels (retopology, remesh, subdivision, Taubin, plane slice, UV projection, SplinePatch/RMF plan, parametric solids, plants) remain unchanged and keep serving the DX12 editor.
  - Exports that are test oracles for live web kernels stay: `gzip_{compress,decompress}` (the HASH block codec's gzip contract), the Boolean diagnostics, `unite_solve_qef_batch`, `unite_volume_clear_hermite`, `cloner_path_indices`, `surface_sample_points`, `fast_patch_wire_*`, `anim_auto_slope` and `spline_font_control_bytes`.
  - `wasm/frame-core.wasm` shrinks from `5,563,685` to `5,288,039` bytes (gzip-9 `1,983,795` → `1,876,765`, brotli `1,410,279` → `1,332,607`). The browser `frameWasm` check in `tests/hash-browser.mjs`, the plane slice/UV/subdivision rows in `tests/wasm-contract-matrix.mjs` and the Unite/retopology/parametric/plant/SplinePatch sections in `tests/wasm-core-phase1.mjs` were retired with the exports.

- **Standalone WASM converter removed (`2026 22 dec 17:45`)**
  - Removed the seven web-unused standalone exports `frame_wasm_io_convert`, `frame_wasm_io_import_flat`, `frame_wasm_flat_scene_{header,mesh,free}`, `frame_wasm_hash_to_share_url` and `frame_wasm_share_url_to_hash`, together with `WasmFlatSceneHeader`, their `FrameWasmCore` wrappers and the matching standalone loader methods. No editor path called them. Web HASH, Share URL and file import/export keep their existing browser paths, and the native `io`/`hash` libraries remain unchanged.
  - `wasm/frame-core.wasm` shrinks from `7,253,157` to `5,563,685` bytes (gzip-9 `2,538,423` → `1,983,795`, brotli `1,786,152` → `1,410,279`). The release build still uses `-O3`, LTO and SIMD128. The standalone HASH→STL checks in `tests/runtime-pair.mjs` and the flat-import, format round-trip and Share URL sections of `tests/wasm-core-phase1.mjs` were retired with the exports.

- **Runtime cleanup and plugin archive (`2026 22 dec 16:36`)**
  - Removed the unused web Quad Patch BVH and topology bridge and its four WASM exports. The native DX12 solver and the shared geometry library remain intact. The release build still uses `-O3`, LTO and SIMD128.
  - The WASM contract matrix now compares all `frame_wasm_*` exports with the references in the browser, embedded workers and standalone loader. The Slang sync tool emits only the helpers reachable from the WGSL wrappers.
  - Both plugin grids and catalogues now contain Atomic alone. The other ten packages and their original catalogues are preserved in `_archive/plugins-2026-12-22.zip`. Core browser tests own their box fixture independently of 3D Printer.

- **Plane slice and polygon history (`2026 22 dec 13:53`):**
  - The shared C++ plane slicer distinguishes an unchanged mesh from a cut or a failed operation. The editor keeps the original mesh and history when the retained half already contains every indexed vertex within the clipping tolerance. WASM returns the input geometry in that case.
  - The polygon matrix copies the edge flags of both grids and recognizes the specific Bridge rejection for an occupied span. It checks that accepted pairs add two triangles and rejected pairs leave all mesh bytes and history intact. All 200 polygon cases passed, including case 13. The frozen JavaScript kernel agreed on all 141 disjoint pairs (70 accepted, 71 rejected).
  - Native and browser regressions cover repeat and tangent slices. The native Oak fixture now verifies that `scene.create` returns a ready mesh and that reevaluation skips unchanged geometry.

- **Canonical frameAI registry and MCP dispatch (`2026 22 dec 13:30`):**
  - Removed 114 native-only command registrations and the MCP exclusion list. Native discovery, `app.describe`, schema lookup, direct calls and batch preflight use the same registry. Scripts using retired names must switch to the commands returned by `listTools`.
  - The desktop editor and `scene.create` share creation transactions in `native/src/editor/scene_creation.cpp`. Gizmo gestures, coordinate edits, file actions and history use editor operations or canonical commands directly.
  - `tests/runtime-pair.mjs` compares all native tool names with the live browser registry and verifies that retired calls fail before a batch can change the scene or its history.
  - Verified 153 matching names on WebGPU and DX12 (RTX 3060), 439 shared desktop cases and bidirectional HASH interop. The portable bridge and desktop pipe each rejected all 114 retired names through six request forms with no scene or history changes. The hub forwarded direct and batched calls to a test WebSocket adapter backed by the desktop pipe.
  - Standalone CAD matrix case 13 still reports the same nine edge-flag, Bridge and Slice assertions with both the previous (`85fef4c`) and current editor code.

- **Axis Travel, Belt Pitch-Line Routing, Stock Audit, Atomic `api.batch`, Scene Control Lifecycle & Persistent Patch Surfaces (`2026 22 dec 01:15`, `coreSourceId = a6f1081a058977c5e31a6544031f6a78771544aa09a02698aec8c5da272f492c`, `wasm/frame-core.wasm` `sha256-cpQKzPEFdIDJteOrAvhPmNJyItjoXywWn3+vlLeA1tU=`):**
  - **Shared C++23/WASM Kernels (`native/src/geometry/{clearance_kernel,belt_routing,stock_audit}.{hpp,cpp}`, `native/wasm/{wasm_web_accel_api.cpp,frame_wasm_loader.mjs,CMakeLists.txt}`, `native/src/core_sources.cmake`):**
    - `clearance_kernel`: exact 3D triangle-mesh BVH closest-points (`findClosestMeshes`) and 1-Lipschitz branch-and-bound swept linear-axis clearance & first-contact solver (`solveSweptClearance`) with per-pair `exclude`/`excludePairs` support.
    - `belt_routing`: exact 2D/3D pitch-line belt router (`routeBeltPitchLine`) computing external/internal roller tangents, circular arc wraps, tilted/raised return planes, total pitch length, arc/span lengths, and optional spline/surface cages (CoreXY 4-corner invariance verified to `0.000000 mm` spread).
    - `stock_audit`: exact 2D stock-sheet vs contour layout auditor (`auditStockLayout`) computing per-sheet installed vs spare areas/yields (by live `Instance`/source references) and minimum contour-to-contour clearance violations against `cutterAllowance`.
    - Exported `_frame_wasm_{clearance_closest,clearance_swept,belt_route,stock_audit}` (`237` WASM exports total, `0 B` linear-memory growth over 50× iterations).
  - **Atomic `api.batch` & Scene Control Subscriptions/Lifecycle (`index.html`, `native/src/scene/{scene_store.{hpp,cpp},scene_history.cpp}`, `native/src/editor/frame_ai_tools.cpp`, `native/src/ui/scene_control_host.{hpp,cpp}`):**
    - Added `atomic: true` mode on `api.batch` collapsing multi-command edits into 1 Undo/Redo transaction with full rollback and Redo-stack preservation on failure (Browser + Native).
    - Exposed `ctx.subscribe` (`fieldSubscriptions: true`) and `ctx.lifecycle.{onHistory, onBeforeSave, onSave}` (`frameLifecycle: true`) in `programs.describe` and live Scene Control runtime on both hosts.
  - **Browser ↔ `Frame.exe` `scene.inspect` & `measure.gap` Parity (`index.html`, `native/src/editor/{frame_ai_tools.cpp,frame_ai_views.cpp}`):**
    - Removed the 512-object cap in native `scene.inspect`, emitted `pos` in mm, and unified nested hierarchy + exact 3D `closest` + `swept` clearance schemas (`from`, `to`, `axis`, `travel`, `clearanceMargin`, `exclude`, `excludePairs`, `includeCopies`) across `Instance`/`Symmetry`/`Cloner` copies on both hosts.
    - Exposed native + Web AI tools `belt.route` and `stock.audit`.
  - **Persistent Named Patch Surfaces & Pre-Save Material Checks (`index.html`, `native/src/scene/{scene_store.{hpp,cpp},scene_properties.cpp,scene_hierarchy.cpp}`, `native/src/io/hash_codec.cpp`, `native/src/editor/{frame_ai_materials.cpp,frame_ai_tools.cpp}`, `native/src/app_frame/main.cpp`):**
    - Added topology-keyed named patch surfaces (`material.surfaces`, `material.assign` with `cells`/`surface`/`surfaces`, persisted in binary HASH across Web ↔ Native and surviving subdivision/mode rebuilds) plus `diagnostics.materials` and `strictMaterials` / `materialWarnings` guards on `scene.save`, `scene.saveAs`, and `scene.export`.
  - **Artifacts:** `index.html` = `4,084,958` B (`77,107` lines, `12` synced Slang WGSL blocks = `130,752` B), `frame-sw.js` = `6,106` B, `wasm/frame-core.wasm` = `7,256,416` B (`237` exports), `Frame.exe` = `24,403,961` B (`base=17.95 MB + modules=6.45 MB`).
  - **Tests & Live Verification (RTX 2080 Ti, hardware WebGPU + DX12, plus read-only `meltus8.hash` 553-object assembly):**
    - `native\build-pair.cmd` (**PASS**), `node tests/runtime-pair.mjs --artifacts-only` (**PASS**), `node tests/syntax.mjs` (**16/16 PASS**), `node tests/web-sync-contract.mjs` (**5/5 PASS**, `12` Slang blocks `mode=slangc`).
    - `npm run test:cpu`: all **21/21** Web/WASM CPU stages **PASS** (`3,903` checks, `0` failures), incl. `scene-control-ai-cpu` (`711/711`), `performance-cpu` (`343/343`), `hash-cpu` (`168/168`), `materials-uv-cpu` (`98/98`), `wasm-web-accel` (**33/33 PASS**, `0 B` growth over 50×).
    - `node tests/scene-control-ai-browser.mjs --headless` (**2,095/2,095 PASS**, `71,056 ms`), `node tests/native-shared.mjs --desktop --binary=Frame.exe` (**3,281/3,281 PASS**, `4,505 ms`) & `--legacy-only` (**206/206 PASS**, `2,830 ms`).
    - `frame_tests.exe`: `AxisTravelBeltStockAndSurfaces` (**35/35 PASS**, `7.6 ms`), `SharedPwaCore` (`306/306`), `FullCoreGeneratorsTagsDocAndFrameAi` (`29/29`), `Wave5CoreUndoJobGeometryAndStep` (`45/45`).
    - Read-only `meltus8.hash` (`1,836,325` B, `553` objects) Browser ↔ `Frame.exe` parity: `553/553` `scene.inspect` (`maxDelta = 0.000000 mm`), `measure.gap` 3D closest (`A return`↔`B return` `1.9408 mm`, Δ `0.000024 mm`) + swept `+X [-250, 250]` with `excludePairs` (`659.3219 mm`, `60` excluded, Δ `0.0000042 mm`), `stock.audit` (`Ply sheets` `93.050579%` installed / `0` violations; `Steel sheet` `68.312674%` spare — identical to 12 digits), `belt.route` 4-corner CoreXY (`1748.49555922 mm`, spread `0.000000 mm`), atomic `api.batch`, and persistent `Bed` patch surface surviving `organic subdiv=8` rebuild + Web→Native HASH round-trip + `strictMaterials: true`.

## December 21, 2026

- **Viewport Isoparms, Generator Collinearity, Hardware Audit, Sweep/Gap/Render/SW Polish & CI Green (`2026 21 dec 22:55`, `wasm/frame-core.wasm` `sha256-XaFKUANHDVxChDkKdz6HIFtf4MXN1CctKWwcbNoWSiE=`):**
  - **Perspective Multicolored & Selected-Brightened Isoparms (`native/shaders/shared/frame_viewport_math.slang`, `line_overlay.slang`, `dxr_resolve.slang`, `index.html`):**
    - Added shared `frameSelectedLineTint` (`l = dot(c, kLuma); saturate(l + 0.28 + (c - l) * 2.4)`) in Slang (`12` synced WGSL blocks = `130,752` B, `mode=slangc`). Colored Perspective isoparms with per-part `frameUnshadedLineTint` matching Orthographic views across WebGPU, DX12 VisBuf, and DXR resolve, and brightened selected objects' isoparms (packing RGBA8 into `ObjectFrame.nx.w` on Web with 4-byte partial updates and `kEntitySelected` on DX12).
  - **Extrude & Generator Perimeter Collinearity Smoothing (`native/src/geometry/{spline_generators.{hpp,cpp},canonical_mesh.{hpp,cpp},cage_resolver.cpp,fast_patch_topology.cpp}`, `native/wasm/wasm_web_accel_api.cpp`, `frame_wasm_loader.mjs`, `index.html`):**
    - Replaced 44° angle-based smoothing on planar `Extrude` with exact cubic tangent collinearity (`dot(tIn, tOut) > 0 && |tIn × tOut| <= 1e-4`), added `CanonicalMesh::computePatchHardNormals` on Native and serialized `patchHardEdges` in `SGO1` so Web `installSplineSurface` uses `PATCH_HARD_WGSL` (`creasePolicy = 2`), and tightened `computeFastPatchHardEdges` (`flipSign` inward transverse normal on planar cells, `dot(vA, vB) >= 0 || |vA × vB| > 5e-4`, Lathe seam threshold `-0.9999998`).
  - **Circular Sweep, Full Bolt Catalogue Audit & Native `measure.gap` / `scene.inspect` Parity (`native/src/geometry/{spline_generators.cpp,frame_parametric.cpp}`, `native/src/editor/{frame_ai_tools.cpp,frame_ai_views.cpp}`, `native/src/scene/scene_store.cpp`, `tests/hardware-*reference.json`):**
    - Fixed `buildSweepFields` anchor-independent reach bound (`deltaRot`) eliminating 360° revolution distortion on bent circular sweeps across all bend directions.
    - Audited all 8 bolt families (`71` sizes / `1,422` lengths: added `DIN 7991 M2`, `DIN 933 M2`/`M2.5`, `ISO 7380-1` M3×14/18/22 & M4×18/60, `DIN 7991 M6` 85/130/140/150, `DIN 912 M2` 7/18/25, etc.) and replaced silent length clamping in native `scene.create`/`scene.update` with explicit rejection; verified M3 lock nut (`DIN 985` `self-locking M3`: `s = 5.5 mm`, `h = 4.0 mm`, `e = 6.351 mm`).
    - Fixed native `measure.gap` to collect `Instance`/`Cloner`/`Symmetry` occurrences and emit browser-compatible `from`/`to`/`reverseGap`/`projectionOverlap`/`units`; added `lighting` block to native `scene.inspect` and stopped `SceneStore::setVisible` from unnecessarily bumping `lightRevision_`.
  - **UI Responsiveness, Interactive Render Anti-Flicker & Startup Network Trim (`index.html`, `frame-sw.js`, `native/src/ui/editor_ui_frame.cpp`):**
    - Added fast O(1) DOM control patching (`patchTreeRowControl`), lightweight `frameEngine.syncVisibilityFast`, and deferred visibility-only Undo checkpointing (`~1.1 ms` toggle latency on 80+ objects).
    - Added double-click on Object reference field (`.cloner-object-drop` on Web; `kActInstancePick`/`kActClnPickTarget`/`kActTargetPick` on Native) to unfold ancestors, select the target object, and scroll into view.
    - Eliminated interactive Render start flicker by warming `ensureRenderOverlay` in parallel with `pt.syncScene`, guarding `presentCached` against stale camera/scene poses, ignoring cold first-dispatch JIT in `msPerMPix`, and raising `bootstrap` threshold to `40 ms` steady-state.
    - Trimmed `frame-sw.js` `CORE` to 4 essential files and removed install-time precaching of 10 hidden plugin SVGs + 5 unused PWA install PNG/ICO files (cutting cold-visit requests from ~28 to 10 / 7 unique files while passing full offline PWA lifecycle checks).
  - **Portable CI Fixes (`tests/{plugins-core-cpu,performance-cpu}.mjs`, `tests/features-suite.js`, `native/src/geometry/mesh_edit.cpp`, `native/src/tests/{core_coverage_combinations,surface_coverage,main_tests}.cpp`):**
    - Fixed all 6 failing CI checks (`AGFzbQE` count `0`, mock device `limits`, `autoWeldSingleVertex` UV alignment on primitives, logical-order HASH corner comparison, Organic `6 * edgeCount` cageEdges, and headless `sceneDocument` null guards) and added `W5.5` C++23 regression tests.

- **Phase 5d Single-Codebase Unification — Shared Slang GPU Compute for Unite (`Frame.exe` DX12 + PWA WebGPU, Phase 5 COMPLETE) (`2026 21 dec 21:40`, `coreSourceId = e8185438e135d0d945fea2581649a2a351e739839d531be9719c1be4e536cf7b`, WASM `sha256-HS1yHRolJ0V6JUyLr5tRfWl/oBwCUArYm7JXUXMzgXI=`):**
  - **5 Single-Source Slang Compute Shaders (17 entry points → DXIL `cs_6_6` + WebGPU WGSL, zero `#ifdef`):**
    - Added `native/shaders/shared/frame_unite_raster.slang` (`small`, `large`, `scan`, `pack`, using Slang `Atomic<int>`/`Atomic<uint>` structs and `__ref uint` `uniteWgUniformLoad` emitting `workgroupUniformLoad(&sNextTask_0)` on WGSL and `GroupMemoryBarrierWithGroupSync()` on DXIL), `frame_unite_filter.slang` (`seed`, `extend`, `blurX`, `blurY`, `blurZ`), `frame_unite_restore.slang` (`restore`), `frame_unite_qef.slang` (`solveQef`), and `frame_unite_relax.slang` (`relaxInit`, `relaxPrepare`, `relaxPropose`, `relaxProject`, `relaxValidateVerts`, `relaxValidateTris`).
    - Extended `tools/sync-slang-wgsl.mjs` with full multi-entry compute module compilation & strict declaration/binding deduplication (`unite-{raster,filter,restore,qef,relax}`), replacing all 5 handwritten Unite `<script id="frame-unite-*">` WGSL blocks in `index.html` (`12` synced Slang WGSL blocks total = `130,752` B, `mode=slangc`, zero drift enforced in `tests/web-sync-contract.mjs` and `tests/wasm-web-accel.mjs`).
    - Registered all 17 `unite_*.dxil` compute shaders in `native/CMakeLists.txt` (`frame_shaders`, automatically packed into `Frame.exe`'s embedded resource bundle and hashed into `coreSourceId` via `native/cmake/CoreId.cmake`).
  - **DX12 Compute Queue Unite Backend (`native/src/render/gpu_unite.{hpp,cpp}`) & Portable CPU Fallback (`native/src/geometry/mesh_unite.{hpp,cpp}`):**
    - Defined zero-platform-header `cad::UniteGpuBackend` interface in `native/src/geometry/mesh_unite.hpp` (100% WASM & Linux GCC 14 clean), retaining portable C++23 CPU fallback whenever `gpu == nullptr`, and also aligned CPU `smoothVolumeCPU` with `frame_unite_restore.slang` (`step > 1` coarse-to-fine detail restoration).
    - Implemented `frame::render::Dx12UniteEvaluator` executing all 5 GPU stages on `Dx12Context::computeQueue()` via one unified root signature (`b0` CBV + `t0..t2` SRV table + `u0..u6` UAV table serialized through `ID3D12DeviceConfiguration::SerializeVersionedRootSignature` for standalone Agility SDK 621 `DeviceFactory` compatibility), `ExecuteIndirect` Dispatch for `large`, private shader-visible + CPU clear descriptor heaps (zero fragmentation of `bindlessHeap()`), and monotonically pooled VRAM buffers. Wired into `SceneStore::hostUniteEvaluator`, `scene_evaluation.cpp`, and `main.cpp` (with idle deferred PSO precompilation).
    - Artifacts: `index.html` = `3,998,172` B (`75,546` lines, `0` embedded `AGFzbQE` blobs, `12` synced Slang WGSL blocks = `130,752` B), `frame-sw.js` = `6,596` B, `wasm/frame-core.wasm` = `7,116,871` B (`228` exports), `Frame.exe` = `24,042,087` B (`base=17.66 MB + modules=6.38 MB`).
  - **Tests & Verification (RTX 2080 Ti, DPR 1, hardware WebGPU + DX12, 0 D3D12 Debug Layer warnings):**
    - `npm.cmd run build:pair` (**PASS**), `npm.cmd run test:pair -- --artifacts-only` (**PASS**), `npm.cmd run test:pair -- --large-cloner` (**PASS**: 250,500-copy grid `maxDelta = 8.88e-16`; **Unite pair WebGPU PWA ↔ DX12 `Frame.exe`**: cubes **`744/744`** tris, 3-level cavity `260/228` tris `<1e-3` vol, smooth **`5368/5368`** tris, **`step=2` restore + relax `9738/9738` tris**, dust `0/0`, `uniteOps = +5`; all Phase 1–5c pairs PASS).
    - `node tests/boolean-unite-cpu.mjs` (**6/6 PASS**, `125 ms`), `node tests/boolean-unite-browser.mjs --headless` (**208/208 PASS**, `115,145 ms`, 0 WebGPU validation errors on all 5 Slang-compiled Unite WGSL modules).
    - `node tests/syntax.mjs` (**16/16 PASS**, `638 ms`), `node tests/web-sync-contract.mjs` (**5/5 PASS**, `syncSlangWgsl` `12` blocks / `130,752` B / `mode=slangc`), `node tests/wasm-web-accel.mjs` (**32/32 PASS**, `7,924 ms`, **`0 B` growth** across 50× all kernels, 12 Slang blocks verified), `node tests/native-shared.mjs --desktop --binary=Frame.exe` (**3,265/3,265 PASS**, `5,278 ms`).
    - `frame_tests.exe` 8 suites (**962/962 PASS**, `0` failures, `0` D3D12 Debug Layer warnings): **`Dx12UniteParity`** (**24/24 PASS**, `12,837.5 ms` with D3D12 Debug Layer ON: `res=512` sharp `380,992` vs `380,990` tris, **`relVol = 6.30e-09`**, **`boundsDelta = 0.0000 mm`**, `141` dispatches, `gpuMs = 5027.89 ms` / `cpuMs = 5039.77 ms` CPU-extraction-dominated; `res=256` smooth+restore+relax `35,124` vs `35,096` tris, **`relVol = 5.56e-07`**, `219` dispatches, **`gpuMs = 824.37 ms` vs `cpuMs = 1091.07 ms` = `1.32x`** even with Debug Layer enabled), `SharedPwaCore` (306/306, `2,180.8 ms`), `SharedSlangParity` (22/22, `364.4 ms`), `Dx12Hardware500k` (245/245, `938.5 ms`), `QaParityAndRegressions` (63/63, `24,238.2 ms`), `Wave6Cat7To9Parity` (234/234, `2,626.9 ms`), `FullCoreGeneratorsTagsDocAndFrameAi` (29/29, `127.7 ms`), `Wave5CoreUndoJobGeometryAndStep` (39/39, `6.6 ms`).
  - **Remaining host-specific behavior (intentional by architecture):** DX12 Mesh Shaders / 2-Pass Hi-Z / Bindless / DXR 1.1 / DLSS-RR (`Frame.exe`) vs WebGPU RenderBundles / compute PT (`index.html`); platform UI/file/SW/popup/HTML-Player shells; `unite_kernel` sparse-field/MDC extraction runs in native C++23 (`Frame.exe`) vs identical C++23 compiled to `wasm/frame-core.wasm` (PWA), while all 5 GPU compute stages run from the exact same `native/shaders/shared/frame_unite_*.slang` sources on both hosts.
  - **Phase 5 status:** **ALL Phase 5 increments (5a, 5b-1, 5b-2, 5c, 5d) are COMPLETE and shipped.** Next optional follow-up if requested: double-buffered async slab readback & `unite_kernel` parallelization for `>=512` Unite volumes, or deeper `SceneStore`/history unification.

- **Phase 5c Single-Codebase Unification — Single-Source Slang→WGSL Auto-Sync in `index.html` + Unified C++23/WASM Core Animation, Expression Parser, Target/Camera Orientation & AuthorData Rules (`2026 21 dec 20:50`, `coreSourceId = 2744d033608a4e1c348c8bca56d098436127e491e2748b4c78d762ce9f9e591f`, WASM `sha256-rDfrU8yygmeusdju1xKyZfa6nrYlsUKzMfGOnwTr81o=`):**
  - **Phase 5c-1 — Single-source `Slang → WGSL` auto-sync (`native/shaders/shared/{frame_viewport_math,wgsl_sync_exports}.slang`, `tools/sync-slang-wgsl.mjs`, `index.html`, `tests/web-sync-contract.mjs`):**
    - Fixed a real normal-map tangent-basis bug in `native/shaders/shared/frame_viewport_math.slang` (`uvDdx.x * uvDdy.y - uvDdx.y * uvDdx.x` → `uvDdx.x * uvDdy.y - uvDdx.y * uvDdy.x`, fixing rotated-UV normal mapping in both DX12 and WebGPU) and factored out `frameModulateWireStroke(...)`.
    - Added `native/shaders/shared/wgsl_sync_exports.slang` (7 minimal compute roots covering `frame_pbr.slang`, `frame_viewport_math.slang`, and `frame_patch_math.slang`) and `tools/sync-slang-wgsl.mjs` (`--write` / `--check`, verifying source `slang` SHA-256 + body `wgsl` SHA-256 on all hosts and live `slangc` byte-for-byte recompile whenever `slangc` is installed).
    - Replaced 7 handwritten WGSL math blocks (`−459` handwritten WGSL lines) across `#frame-pathtracer`, viewport material/wire WGSL, and `#frame-fast-patch-wgsl` COMMON + ORGANIC Gregory patches in `index.html` with `44,454` B of Slang-compiled WGSL delimited by `BEGIN/END GENERATED SLANG WGSL` markers, enforced in `tests/web-sync-contract.mjs`. Also awaited queued async material/overlay pipelines in `view.set` (matching `settle()`).
  - **Phase 5c-2 — Portable C++23 core math & animation (`native/src/core/pure_math.{hpp,cpp}`, `native/src/scene/animation_eval.{hpp,cpp}`, registered in `native/src/core_sources.cmake`):**
    - Unified `frame::parseFiniteExpression` (full W3C/HTML + Native contract: 4096-codepoint raw cap before trim, `-0.0` preservation, `5e-324` subnormals, embedded NUL rejection, Fullwidth/Arabic-Indic/Persian Unicode digits, `−–—π×÷`, leading `=`, decimal comma outside function args, right-assoc `^`/`**`, 128 nesting cap, JS-compatible `round`, overflow-safe N-arg `hypot`, all 26 functions + 4 constants), `frame::orientTargetWorldFrame` (Target `+X` shortest-rotation preserving custom pivot & stretch/shear + Camera horizon leveling), and `frame::author_rules` (`kMaxRecordsPerOwner=512`, `kMaxRetiredPerOwner=4096`, forbidden keys, hex32/recordId/ownerRef/fieldName/objectName, CAS envelope & record-step validation).
    - Unified `frame::anim` (`AxisKey` 64-byte POD ABI, overflow-safe `autoSlopeFritschButland` / `autoTangentsFritschButland` — fixing a real unequal-interval auto-tangent drift in `Frame.exe`'s `AnimationTrack::recomputeAutoTangents` where native previously used unweighted harmonic mean while PWA used Fritsch-Butland weighted harmonic mean — `keySecantSlope`, `segmentControl` with overflow-safe proportional handle clamping, unit-interval 64-iteration Newton+bisection `solveBezierTime`, `std::lerp` de Casteljau `evalCubicScalar`, `evalCubicSegment`, `evalTrackAxis`, `evalTrackAxisBatch`).
    - Deleted duplicated native C++ implementations across `native/src/editor/selection_tools.cpp` (`−351` lines), `native/src/scene/animation.cpp` (`−97` lines), `native/src/scene/scene_evaluation.cpp` (`−57` lines), and `native/src/scene/scene_data.hpp` (zero Emscripten Clang `-Wall -Wextra` and zero MSVC `/W4` warnings; explicit STL headers for Linux GCC 14 CI).
  - **WASM C-ABI (`native/wasm/{wasm_pure_anim_api.cpp,CMakeLists.txt,frame_wasm_loader.mjs}`) & thin PWA bridge (`index.html`):**
    - Exported 9 new WASM C-ABI entry points (`_frame_wasm_{eval_expr,target_orient,anim_auto_slope,anim_segment_control,anim_bezier_time,anim_eval_cubic,anim_sample_batch,author_validate_text,author_validate_cas}`; `228` total exports) backed by a single reusable scratch arena (`0 B` linear-memory growth over 50× iterations) and an `O(log K)` / ≤4-key neighborhood window for hot animation sampling (`animSampleTrackAxis` / `animSegmentControlTrack`).
    - Deleted handwritten JS `NUMERIC_FUNCTIONS` + tokenizer/parser, handwritten JS animation curve math (`frameAutoSlope`, `frameSegmentControl`, `frameBezierTime`, `frameCubicNumber`, `frameSampleCurveComponent`, `frameSampleRaw`), handwritten JS `orientWorldFrame`, and duplicated `FrameAuthorData`/`FrameFields` validation rules from `index.html`, routing all isolated CPU test harnesses (`scene-data-runtime.mjs`, `plugins-core-cpu.mjs`, `animation-morph-cpu.mjs`, `pro-w3c-html-core-contracts.mjs`, `viewport-gizmo-cpu.mjs`) through the real `FrameWasmCore`.
    - Artifacts: `index.html` = `3,945,805` B (`72,830` lines, `0` embedded `AGFzbQE` blobs, `7` synced Slang WGSL blocks = `44,454` B), `frame-sw.js` = `6,596` B, `wasm/frame-core.wasm` = `7,112,553` B, `Frame.exe` = `23,866,701` B (`base=17.49 MB + modules=6.38 MB`).
  - **Tests & Verification (RTX 2080 Ti, DPR 1, hardware WebGPU + DX12):**
    - `npm.cmd run build:pair` (**PASS**), `npm.cmd run test:pair -- --artifacts-only` (**PASS**), `npm.cmd run test:pair -- --large-cloner` (**PASS**: 250,500-copy grid `maxDelta = 8.88e-16`; **Phase 5c pair `maxDelta = 0.000000 mm`, `pureAnimOps = +899`** across unequal-interval Fritsch-Butland animation `0→10→50`, sheared Target shortest-rotation, and rolled Camera horizon leveling; Phase 4 Slang WGSL↔DXIL GPU `maxDelta = 1.94e-5`).
    - `node tests/wasm-web-accel.mjs` (**32/32 PASS**, `11,408 ms`: Subsystem 32 `Phase 5c Core Anim/Expr/Target/Auth`, 7 Slang blocks + `NUMERIC_FUNCTIONS` hygiene, 50× memory stability **`0 B` growth**).
    - `node tests/syntax.mjs` (**16/16 PASS**, `598 ms`), `node tests/web-sync-contract.mjs` (**5/5 PASS** with `frame_tests.exe`, `syncSlangWgsl` `7` blocks / `44,454` B / `mode=slangc`), `node tests/animation-morph-cpu.mjs` (**95/95 PASS**, `8,137 ms`), `node tests/viewport-gizmo-cpu.mjs` (**276/276 PASS**, `4,352 ms`), `node tests/pro-w3c-html-core-contracts.mjs` (**102/102 PASS**, `12,204 ms`), `node tests/scene-control-ai-cpu.mjs` (**711/711 PASS**, `8,244 ms`).
    - Browser & desktop GPU suites: `node tests/camera-lines-browser.mjs --headless --only=cameraView,cameraAntialias,cameraPathTracer` (**43/43 PASS**, `22,524 ms`), `node tests/spline-surfaces-browser.mjs --headless --only=fastSplinePatch` (**19/19 PASS**, `13,009 ms`), `node tests/animation-morph-browser.mjs --headless --only=animationTransactionBrowser,october24Curves,morphGesture,morphSkeletonPhysics` (**184/184 PASS**, `22,658 ms`; `animationFeedback` passed through line 151, only line 152 references unbundled `tests/scenes/material-gallery.hash`), `node tests/native-shared.mjs --desktop --binary=Frame.exe` (**3,265/3,265 PASS**, `4,166 ms`).
    - `frame_tests.exe` 7 suites (**784/784 PASS**, `0` failures): `SharedPwaCore` (306/306, `2,056.5 ms`), `SharedSlangParity` (22/22, `369.5 ms` hardware DX12), `QaParityAndRegressions` (63/63, `20,771.0 ms`), `Wave6Cat7To9Parity` (234/234, `2,870.4 ms`), `Stage310FullCoreParity` (91/91, `251.9 ms`), `FullCoreGeneratorsTagsDocAndFrameAi` (29/29, `122.7 ms`), `Wave5CoreUndoJobGeometryAndStep` (39/39, `5.6 ms`).
  - **Remaining host-specific behavior (intentional by architecture):** Curves editor DOM/canvas/gizmo UI (`CURVE_GIZMO`) stays in `index.html`; `FrameAuthorData` string-UUID document epochs and JS plain-object/acyclic-JSON walking stay host-side while calling shared WASM key/owner/field/CAS validators; WebGPU vs DX12 pipeline orchestration stays per-host while sharing Slang math.
  - **Next concrete task:**
    1. **Phase 5d — Shared Slang GPU Compute for Unite (`Frame.exe` DX12 + PWA WebGPU):** Port the 5 Unite GPU passes (`frame-unite-{wgsl,filter,restore-wgsl,qef-wgsl,relax-wgsl}`) to `native/shaders/shared/frame_unite_*.slang` → DXIL (DX12 Compute acceleration on `>=512` volumes with portable C++23 CPU fallback) + synced WGSL in `index.html` via `tools/sync-slang-wgsl.mjs`.

- **Phase 5b-2 Single-Codebase Unification — Unified C++23 STEP & glTF/GLB Decoders in `Frame.exe` + `wasm/frame-core.wasm` + PWA (`2026 21 dec 20:15`, `coreSourceId = b162123396f1dd91886c7eebc4d2c6bee23771a1ff9acf9b57aa10181964d1c3`, WASM `sha256-mKSurRwIICLUmykJToqdi5CBwPgLmWBpNg6pVRbiTsg=`):**
  - **Shared portable C++23 STEP & glTF 2.0/GLB decoders (`native/src/io/{web_io.hpp,web_io_step.cpp,web_io_gltf.cpp}`, registered in `native/src/core_sources.cmake`):**
    - Exception-free/RTTI-free portable C++23 implementations compiled identically into both `Frame.exe` and `wasm/frame-core.wasm` (zero Clang `-Wall -Wextra` and zero MSVC `/W4` warnings; explicit STL headers audited for Linux GCC 14 CI):
    - `parseStepWeb`: full ISO 10303-21 Part-21 tokenizer & AST (`FILE_SCHEMA`, `\X2\...\X0\` UTF-16 decode, dangling/duplicate ref & limit checks), `GLOBAL_UNIT_ASSIGNED_CONTEXT` SI + conversion units (`EXA..PICO`), Z-up→Y-up mapping, analytic & rational B-spline curves (`LINE`/`CIRCLE`/`ELLIPSE`/`B_SPLINE_CURVE`/`TRIMMED_CURVE`/`SURFACE_CURVE`/`SEAM_CURVE`) & surfaces (`PLANE`/`CYLINDRICAL`/`CONICAL`/`SPHERICAL`/`TOROIDAL`/`B_SPLINE_SURFACE`), adaptive cubic Bezier edge fitting, rectangular parameter grid + shared B-rep T-junction splitting, direct native calls to `frame::surface_builder::buildSplineCell` (zero JS/WASM round-trips!), interior surface projection, 3×3 interior error verification (`surface interior cannot be tessellated with a bounded error`), and atomic assembly rejection (`mapped assemblies` / `transformed assemblies`).
    - `decodeGltfWeb` + `extractGltfExternalUris`: unified binary `.glb` + UTF-8 `.gltf` JSON parser with native `data:` base64 decoding + external resource map, all 13 extensions (`KHR_materials_unlit`, `KHR_texture_transform`, `KHR_mesh_quantization`, `EXT_texture_webp`, `KHR_materials_pbrSpecularGlossiness`, `KHR_materials_ior`, `KHR_materials_transmission`, `KHR_materials_emissive_strength`, `KHR_materials_clearcoat`, `KHR_materials_specular`, `KHR_materials_sheen`, `KHR_materials_volume`, `EXT_mesh_gpu_instancing`), sparse & normalized accessors, KTX2/DDS magic & MIME filtering, exact Float32 `-0.0f`-canonical vertex welding, `JOINTS_0`/`WEIGHTS_0` skinning, `primitives[0].targets[].POSITION` morph targets, unused-UV gating, `emm = emTex ? 0 : ...`, full `skeletonData` (`nodes`/`skins`/`animations`/`skinnedMeshes`), and structured `GltfImportReport`.
  - **Native `Frame.exe` unification (`native/src/io/{step_io.cpp,gltf_io.cpp}`):**
    - Routed all standard ISO 10303-21 B-Rep STEP imports in `step_io.cpp` directly through `parseStepWeb` (retaining desktop-extended `MAPPED_ITEM`, AP242 `TRIANGULATED_FACE`/`TESSELLATED_SHELL`, `POLY_LOOP`, and untrimmed NURBS `ADVANCED_FACE('',(),...)` paths for `W5.4` compatibility).
    - Replaced duplicated JSON/GLB/accessor/material/mesh/node parsing in `gltf_io.cpp` (`2,010` → `843` lines, **`−1,167` duplicate C++ lines deleted**) with delegation to `decodeGltfWeb` + `extractGltfExternalUris` while preserving MorphTargets, 60fps `AnimationSystem`, skeletal `MorphTag` baking, and `exportSceneToGlbBytes`.
  - **WASM C-ABI (`native/wasm/wasm_file_io_api.cpp`, `CMakeLists.txt`, `frame_wasm_loader.mjs`) & thin PWA bridge (`index.html`):**
    - Exported 2 new WASM C-ABI entry points (`_frame_wasm_parse_step` returning `"STPO"`, `_frame_wasm_decode_gltf` taking optional `"GLTE"` external resource packet and returning `"GLTO"`; `219` total exports; `0 B` linear-memory growth over 50× iterations).
    - Routed ALL 9 worker-parsed formats (`stl`, `ply`, `vtk`, `obj`, `dxf`, `3mf`, `svg`, `step`, `gltf`) through the single cached WASM Web Worker in `parseInWorker`, deleted JS `parseSTEP`, JS `decodeGLTF` body, and the entire remaining legacy JS Blob worker branch from `index.html`.
    - `index.html` shrunk `3,964,816` → **`3,914,110` B** (`73,061` → `71,916` lines, **`−1,145` lines / `−50,706` B net** in Phase 5b-2; **`−2,781` lines / `−132,067` B net** across all of Phase 5b; `0` embedded `AGFzbQE` blobs; `wasm/frame-core.wasm` = `7,086,932` B; `Frame.exe` = `23,850,998` B).
  - **Tests & Verification (RTX 2080 Ti, DPR 1, hardware WebGPU + DX12):**
    - `npm.cmd run build:pair` (**PASS**), `npm.cmd run test:pair -- --artifacts-only` (**PASS**), `npm.cmd run test:pair -- --large-cloner` (**PASS**: 250,500-copy grid `maxDelta = 8.88e-16`; **Phase 5b-2 pair `maxDelta = 0.000001 mm`, `meshParses = +5`** across STEP `washer.step` + `rounded-cube-rounded-cube.step` + `mixed.step` + `material-selects.gltf` + GLB roundtrip).
    - `node tests/wasm-web-accel.mjs` (**31/31 PASS**, `7,584 ms`: Subsystem 31 `Phase 5b-2 STEP & glTF/GLB (all fixtures)` in `330.75 ms` covering all 12 STEP fixtures + `washer.step` + `mixed.step` + `interior-bulge.step` + `DamagedHelmet.gltf` 5 images + `material-selects.gltf` + `EXT_mesh_gpu_instancing`/`KHR_materials_pbrSpecularGlossiness`/`KHR_texture_transform`/`JOINTS_0`, source hygiene checks pass, 50× memory stability = `40.9 MiB` / **`0 B` growth**).
    - `node tests/file-io-browser.mjs --headless --only=stepImport,geometryFormats,objImport,printFormats,svgImport,dxfImport` (**1,318/1,318 PASS**, `61,540 ms`, incl. all 309 `stepImport` checks), `node tests/animation-morph-browser.mjs --headless --only=morphSkeletonPhysics` (**7/7 PASS**, `11,151 ms`), `node tests/file-io-cpu.mjs` (**107/107 PASS**, `9,265 ms`), `node tests/syntax.mjs` (**16/16 PASS**, `672 ms`), `node tests/web-sync-contract.mjs` (**5/5 PASS** with real `frame_tests.exe`), `node tests/native-shared.mjs --desktop --binary=Frame.exe` (**3,265/3,265 PASS**, `4,170 ms`).
    - `frame_tests.exe` 7 suites (**770/770 PASS**, `0` failures): `SharedPwaCore` (284/284, `2,181.3 ms`, incl. Phase 5b-2 `parseStepWeb`, `decodeGltfWeb`, `extractGltfExternalUris`), `FullCoreModelingToolsAndExtraIo` (30/30, `4.5 ms`), `QaParityAndRegressions` (63/63, `21,372.2 ms`), `Wave6Cat7To9Parity` (234/234, `2,615.7 ms`), `Stage310FullCoreParity` (91/91, `254.0 ms`), `FullCoreGeneratorsTagsDocAndFrameAi` (29/29, `123.5 ms`), `Wave5CoreUndoJobGeometryAndStep` (39/39, `5.8 ms`, incl. `W5.4 DomedPatch` + `MAPPED_ITEM` + `TrimTest`).
  - **Remaining host-specific behavior (intentional by architecture):** Browser async external URI resolution (`files`/`baseURL`/`readResource`/`SOURCE_FOLDER_REQUIRED`) stays in the thin ~40-line `decodeGLTF` shell in `index.html`, passing fetched buffers to WASM via `"GLTE"`; `step_io.cpp` retains desktop-extended `MAPPED_ITEM`/`TRIANGULATED_FACE`/`POLY_LOOP`/untrimmed-NURBS handling for existing desktop STEP assemblies and exporter round-trips; streaming `saveGLB`/`save3MF`/`saveIndexedMesh` stay on host GPU readback/writable streams.
  - **Next concrete tasks (in order):**
    1. **Phase 5c — Single-Source Slang→WGSL Injection into `index.html` + Unified Core Animation & Pure-Math Helpers:** Add `tools/sync-slang-wgsl.mjs` (`--write`/`--check` enforced in `tests/web-sync-contract.mjs`) and unify core animation evaluation (`frameChannels`/`frameEvaluateAnimation` ↔ `native/src/scene/animation.cpp`) + pure-math helpers (`parseFiniteExpression`, `Target`, `FrameAuthorData`/`Fields` CAS) via WASM.
    2. **Phase 5d (Optional) — Shared Slang GPU Compute for Unite (`Frame.exe` DX12 + PWA WebGPU).**

- **Phase 5b-1 Single-Codebase Unification — Unified C++23 SVG, 3MF & DXF Decoders + Retired Legacy JS OBJ/PLY/VTK Fallbacks in `Frame.exe` + `wasm/frame-core.wasm` + PWA (`2026 21 dec 19:45`, `coreSourceId = 2d2961105067f5ef90827fea7a3457e5c5d9e9a1473461df8845dda3ac3ed6dd`, WASM `sha256-qBLljxKsoI736MTma7TDTolG1Atd/zhgdmgbN33NBXA=`):**
  - **Shared portable C++23 SVG, 3MF & DXF decoders (`native/src/io/{web_io.hpp,dxf_codepages.hpp,web_io_xml.cpp,web_io_dxf.cpp}`, registered in `native/src/core_sources.cmake`):**
    - Exception-free/RTTI-free portable C++23 implementations compiled identically into both `Frame.exe` and `wasm/frame-core.wasm` (zero Clang `-Wall -Wextra` and zero MSVC `/W4` warnings; explicit STL headers audited for Linux GCC 14 CI):
    - `decodeSvgWeb`: strict UTF-8 & namespace-aware arena XML DOM parser rejecting `<!DOCTYPE`/`<!ENTITY>` XXE, safe DOCTYPE stripping, `viewBox` + `preserveAspectRatio`, `<use>`, `<g>`/`<a>` hierarchy, full W3C path `M/L/H/V/C/S/Q/T/A/Z`, rounded `<rect rx ry>`, collapsed-loop de Casteljau splitting, and `spline_authoring::validateSpline`.
    - `decode3mfWeb`: strict ZIP64 + CRC32 + raw deflate reader, `requiredextensions` enforcement, `production:path`, `basematerials`/`colorgroup` HSL conversion, singular-transform rejection, and Z-up→Y-up conjugation.
    - `parseDxfWeb` + `dxf_codepages.hpp`: ASCII (LF/CRLF/CR/BOM/UTF-16LE/BE) & Binary DXF R12/R13+, exact 21-table DOS/ANSI codepage (`DOS437..DOS869`, `WINDOWS-1250..1258`, `WINDOWS-874`) + `\U+XXXX` decoding, reactor `102{}` & XDATA `>=1000` stripping, all 25 `$INSUNITS`, `LAYER` visibility, `BLOCKS`/`INSERT`/`DIMENSION`, `LINE`/`CIRCLE`/`ARC`/`ELLIPSE`/`LWPOLYLINE`+bulge/`POLYLINE` (polyface/mesh/legacy-fit)/`SPLINE` (NURBS + natural cubic)/`3DFACE`/`SOLID`/`TRACE`/`MESH`/`HATCH`/`LEADER`, exact Float32 `-0.0f`-canonical welding, 3D Newell-projected earcut triangulation, and structured `DxfImportReport`.
  - **Native `Frame.exe` unification (`native/src/io/extra_io.cpp`):**
    - Delegated `importSvgBytesImpl`, `import3mfBytesImpl`, and `importDxfBytesImpl` directly to `decodeSvgWeb`, `decode3mfWeb`, and `parseDxfWeb` (`−1,618` net lines in `extra_io.cpp`) and aligned `importDxfBytesImpl` to always create the root Group + preserve exact UTF-8 layer names matching the PWA reference (`Контур_Ω`, etc.).
  - **WASM C-ABI (`native/wasm/wasm_file_io_api.cpp`, `CMakeLists.txt`, `frame_wasm_loader.mjs`) & thin PWA bridge (`index.html`):**
    - Exported 3 new WASM C-ABI entry points (`_frame_wasm_decode_svg`, `_frame_wasm_decode_3mf`, `_frame_wasm_parse_dxf`; `217` total exports) returning aligned zero-copy binary `"SVGO"`, `"3MFO"`, `"DXFO"` blobs via `storeBytesResult` (`0 B` linear-memory growth over 50× iterations).
    - Routed all 7 worker-parsed formats (`stl`, `ply`, `vtk`, `obj`, `dxf`, `3mf`, `svg`) through the cached WASM Web Worker in `parseInWorker`, and deleted 8 duplicated JS parsers/helpers (`parseVTKSource`, `parsePLYSource`, `parseOBJSource`, `triangulatePolygon`, `parseDXF`, JS `decodeSVG`/`decode3MF` bodies, `packagePath`, `readMeshPackage`, `packageXML`) from `index.html` (retaining `convertBinarySTL` for `plugins-core-cpu` reference check and streaming `save3MF`/`writeMeshPackage`/`zipCRC32`).
    - `index.html` shrunk `4,046,177` → **`3,964,816` B** (`74,697` → `73,061` lines, **`−1,636` lines / `−81,361` B net**, `0` embedded `AGFzbQE` blobs; `wasm/frame-core.wasm` = `6,897,391` B; `Frame.exe` = `23,458,507` B).
  - **Tests & Verification (RTX 2080 Ti, DPR 1, hardware WebGPU + DX12):**
    - `npm.cmd run build:pair` (**PASS**), `node tests/runtime-pair.mjs --artifacts-only` (**PASS**), `node tests/runtime-pair.mjs --large-cloner` (**PASS**: 250,500-copy grid `maxDelta = 8.88e-16`; **Phase 5b-1 pair `maxDelta = 0.000114 mm`, `meshParses = +4`** across SVG `octagon.svg`, 3MF `box.3mf`, DXF `unicode-R2000.dxf` `Контур_Ω`, and `3dface.dxf` `<0.5 ULP` Float32 m↔mm precision).
    - `node tests/wasm-web-accel.mjs --verbose` (**30/30 PASS**: Subsystem 30 `Phase 5b-1 SVG/3MF/DXF (all fixtures)` in `639.96 ms`, source hygiene verified all 8 retired JS codecs removed, 50× memory stability = `40.9 MiB` / **`0 B` growth**).
    - `node tests/syntax.mjs` (**16/16 PASS**, `654 ms`), `node tests/file-io-cpu.mjs` (**107/107 PASS**, `8,958 ms`), `node tests/file-io-browser.mjs --headless --only=geometryFormats,objImport,printFormats,svgImport,dxfImport` (**1,009/1,009 PASS**, `45,187 ms`), `node tests/web-sync-contract.mjs` (**5/5 PASS** with real `frame_tests.exe`), `node tests/native-shared.mjs --desktop --binary=Frame.exe` (**3,265/3,265 PASS**, `4,054 ms`).
    - `frame_tests.exe` 7 suites (**766/766 PASS**, `0` failures): `SharedPwaCore` (280/280, `2,089.4 ms`, incl. Phase 5b-1 SVG/3MF/DXF + `ANSI_1251` `\U+03A9` + inch scaling + root Group), `FullCoreModelingToolsAndExtraIo` (30/30, `5.0 ms`), `QaParityAndRegressions` (63/63, `21,348.8 ms`), `Wave6Cat7To9Parity` (234/234, `2,512.9 ms`), `Stage310FullCoreParity` (91/91, `257.5 ms`), `FullCoreGeneratorsTagsDocAndFrameAi` (29/29, `124.0 ms`), `Wave5CoreUndoJobGeometryAndStep` (39/39, `5.8 ms`).
  - **Remaining host-specific behavior (intentional by architecture):** Streaming `save3MF`/`writeMeshPackage` stays in `index.html` for browser `FileSystemWritableFileStream` abort/streaming semantics (`file-io-browser.mjs:802`); `extra_io.cpp` calls `decodeSvgWeb` with `strictNamespace=false, preserveGroups=false` to preserve existing desktop SVG fixtures while WASM uses `strictNamespace=true, preserveGroups=true`; `Frame.exe` stores `CanonicalMesh::positions` in Float32 meters vs PWA Float32 millimeters (`<= 0.5 ULP` = `0.000114 mm` at `3857 mm`).
  - **Next concrete tasks (in order):**
    1. **Phase 5b-2 — Unified C++23 `STEP` & `glTF/GLB`:** Implement shared `parseStepWeb` (calling C++23 `surface_builder::buildSplineCell` directly) and `decodeGltfWeb` (all 13 glTF extensions, exact Float32 `fround` welding, `JOINTS_0`/`WEIGHTS_0`, skeleton/animations, importReport) in `Frame.exe` + `wasm/frame-core.wasm` (`parseInWorker`), deleting JS `parseSTEP`, `decodeGLTF`, and the remaining JS Blob worker branch from `index.html`.
    2. **Phase 5c — Auto-injected Slang→WGSL in `index.html` + Unified Core Animation & Pure-Math Helpers.**
    3. **Phase 5d (Optional) — Shared Slang GPU Compute for Unite.**

- **Phase 5a Single-Codebase Unification — Unified C++23 `frame::morph_math` Kernel in `Frame.exe` + `wasm/frame-core.wasm` + PWA (`2026 21 dec 18:55`, `coreSourceId = 1563acaf5beb28077b94155deecd72ac62688aee3ac538e488006d216f9d740f`, WASM `sha256-g5JFLZZA6i6QqMFD/1rZdN4OCuYBPtn3VPCy4C6S2Ew=`):**
  - **Shared portable C++23 Morph kernel (`native/src/scene/morph_math.{hpp,cpp}`, registered in `native/src/core_sources.cmake`):**
    - Unified Float64 `FrameMorphMath`, `frameMorphPoseTracks`, `frameMorphEvaluateNative`, `FrameMorph.adaptPolygon`, and `morph.importSkeleton` skeletal baking into one exception-free/RTTI-free portable module compiled identically into both `Frame.exe` and `wasm/frame-core.wasm` (zero Clang `-Wall -Wextra` and zero MSVC `/W4` warnings; explicit STL headers audited for Linux GCC 14 CI):
    - Exact region frame builders (`computeAnchor`, `evalAnchorPoint`, `computeFrame`, `computeBasis`, `toLocalBasis`, `toWorldBasis`, `buildRegion`), Horn 4×4 Jacobi rigid fitter (`fitRigid`), connected-component capture (`capturePoseKey`), topology adaptation (`adaptModel` with 32-step adjacency BFS + `adaptPolygonModel` preserving surviving `directDeltas` and region keys), 0..100 cubic Bezier pose track materializer & Newton-bisection sampler (`buildPoseTracks`, `samplePoseTrack`), dense slot-compiled forward evaluator (`evaluateModel` supporting `nativeCurves` + `curveMeta` + `transformGroups` rigid frame warp + `directDeltas` + `Arc`/`Spline`/`Linear` region keys), bounded damped Gauss-Newton + 8-restart IK solver (`solveInverse`), and glTF skeletal baker (`bakeSkeletonPoses` with STEP/LINEAR/CUBICSPLINE sampling, FK hierarchy, direct/nearest/bone-IDW skinning, polygon LBS, and 3×3 Higham Newton-Schulz polar rotation `polarRotation3x3ColMajor` for spline handles).
  - **Native `Frame.exe` Morph unification (`native/src/scene/{morph_physics.{hpp,cpp},scene_store_helpers.cpp}`, `native/src/io/hash_codec.cpp`, `native/src/editor/frame_ai_materials.cpp`):**
    - Replaced ~1,556 lines of duplicated Morph evaluation/solver/polar code in `morph_physics.cpp` with delegation to `frame::morph_math` (`−652` net lines), keeping a fast linear direct-delta path and crease-split shading-alias propagation (`evaluatePolygonMorphPreservingVertices` + `restIndices`).
    - Eliminated opaque `rawKeysValue`/`rawCurveMetaValue`/`rawTransformGroupsValue` blobs from `MorphPose` and `hash_codec.cpp`, replacing them with structured `keys` (`hasSlopeIn`/`hasSlopeOut`/`hasKeysField`), `curveMeta` (scaling spatial `hin`/`hout` by `0.001`/`1000.0` while keeping frame-space `tin`/`tout` dimensionless and preserving `null` axis slots), `transformGroups` (scaling 1-point `anchor.offset`), and `restCage.freeHandles`.
    - Upgraded `morph.edit` in `frame_ai_materials.cpp` to full canonical PWA actions (`inspect`, `create`, `add`, `capture`, `mode`, `set`, `key`, `options`, `solve`, `rename`, `remove`) including `regions`, `groups`, `nativeCurves`, and `solveInverse` IK; upgraded `morph.importSkeleton` spline transfers to rotate incident cubic handles via `morph_math::fitRigid` + `rotateByQuat`.
  - **WASM C-ABI (`native/wasm/wasm_morph_api.cpp`, `CMakeLists.txt`, `frame_wasm_loader.mjs`) & thin PWA bridge (`index.html`):**
    - Exported 11 new WASM C-ABI entry points (`_frame_wasm_morph_{anchor,frame,region,fit,capture,adapt,adapt_polygon,evaluate,inverse,pose_tracks,bake_skeleton}`; `214` total exports) using deterministic `storeBytesResult` wire handles (`0 B` growth over 50× iterations) and added `stats.morphOps` to `FrameWasmCore`.
    - Thinned `index.html` `FrameMorphMath` (`anchor`/`frame`/`region`/`fit`/`capture`/`adapt`/`evaluate`/`inverse`), `frameMorphPoseTracks`, `FrameMorph.adaptPolygon`, and `morph.importSkeleton` to `globalThis.frameWasm.morph*`, deleting superseded JS bodies (`robustInverse`, `inverseSubset`, `applyRegion`, `interpolate`, `frameMorphEvaluateNative`, `polarRotation3x3`, `quatSlerp`, `sampleGLTFSampler`, `evaluateGLTFSkeleton`, `computeTargetSkinWeights`, `blendJointMatrix`) while keeping zero-allocation `FrameMorph.applyFastSync` and GPU-owned polygon vertex buffers (`index.html` shrunk `4,060,659` → `4,046,177` B, `75,271` → `74,697` lines, `−574` lines / `−14,482` B net, `0` embedded `AGFzbQE` blobs; `wasm/frame-core.wasm` = `6,782,903` B; `Frame.exe` = `23,324,857` B).
  - **Tests & Verification (RTX 2080 Ti, DPR 1, hardware WebGPU + DX12, 0 D3D12 Debug Layer warnings):**
    - `npm.cmd run build:pair` (**PASS**, promoted `Frame.exe` & `wasm/frame-core.wasm`, zero warnings in all new/modified C++ on Clang & MSVC), `npm.cmd run test:pair -- --artifacts-only` (**PASS**), `npm.cmd run test:pair -- --large-cloner` (**PASS**: 250,500-copy grid `maxDelta = 8.88e-16`; **Phase 5a pair `maxDelta = 0.000000 mm`**, `morphOps = +25`, covering Arc+Spline multi-joint finger + `nativeCurves`/`curveMeta` midpoint `80.0 mm` + bidirectional EXE↔PWA HASH round-trip + `Modelling` `addPoint` topology adaptation).
    - `node tests/wasm-web-accel.mjs --verbose` (**29/29 PASS**: Subsystem 29 `Phase 5a Unified FrameMorph` in `15.79 ms`, r248 golden `maxEvalErr = 1.07e-14`, `maxInvErr = 1.32e-13`, curved spline polar handle `hb:s5 = [33, 33, 0]`, source hygiene checks pass, 50× memory stability across all kernels = `40.9 MiB` / **`0 B` growth**).
    - `node tests/syntax.mjs` (16/16 PASS, `693 ms`), `node tests/animation-morph-cpu.mjs` (95/95 PASS, `9,252 ms`), `morphTrajectoryChecks` on WebGPU (**45/45 PASS**: mesh IK `402 ms`, mesh topo `229 ms`, patch IK `498 ms`, patch topo `167 ms`, extrusion+history `552 ms`), `animation-morph-browser.mjs` Morph/Animation stages (`morphGesture` **146/146 PASS** `8,015 ms`, `morphSkeletonPhysics` **7/7 PASS** `8,108 ms`, `animationTransactionBrowser` **16/16 PASS** `4,244 ms`, `october24Curves` **15/15 PASS** `794 ms`; pre-existing `animationFeedback` line 152 references unbundled fixture `tests/scenes/material-gallery.hash`), `node tests/web-sync-contract.mjs` (5/5 PASS with real `frame_tests.exe`), `node tests/native-shared.mjs --desktop --binary=Frame.exe` (**3,265/3,265 PASS**, `4,187 ms`).
    - `frame_tests.exe` 7 suites (**971/971 PASS**, `0` failures): `SharedPwaCore` (270/270, `1,578.7 ms`, incl. Phase 5a r248 forward/IK, `nativeCurves`+`curveMeta` HASH round-trip `0.08 m`, polar skeleton bake), `QaParityAndRegressions` (63/63, `22,616.0 ms`), `Wave6Cat7To9Parity` (234/234, `2,575.0 ms`), `Stage310FullCoreParity` (91/91, `270.8 ms`), `FullCoreGeneratorsTagsDocAndFrameAi` (29/29, `120.1 ms`), `Wave5CoreUndoJobGeometryAndStep` (39/39, `6.3 ms`), `Dx12Hardware500k` (245/245, `900.1 ms`, `1.186 ms` GPU / `1.191 ms` CPU, `98.2%` culled).
  - **Remaining host-specific behavior (intentional by architecture):** `FrameMorph.applyFastSync` (`Float32Array` direct-delta linear fast path into WebGPU `updateFastPatchInPlace`) and GPU-owned polygon rest/edit buffers stay host-local on each GPU backend; Curves editor UI/gizmo DOM lives in `index.html`.
  - **Next concrete tasks (in order):**
    1. **Phase 5b — Unified 3D/CAD File I/O (`STEP`, `DXF`, `SVG`, `3MF`, `glTF/GLB`):** Align `native/src/io/{step_io.cpp,extra_io.cpp,gltf_io.cpp}` with PWA behavioral reference (`index.html`), export typed C-ABI worker entry points in `wasm/frame-core.wasm` (`parseInWorker`), add paired PWA↔EXE import/export parity tests, and delete all 5 duplicate JS codecs plus superseded legacy JS `OBJ`/`PLY`/`VTK` fallbacks.
    2. **Phase 5c — Auto-injected Slang→WGSL in `index.html` + Unified Core Animation & Pure-Math Helpers:** Add `tools/sync-slang-wgsl.mjs` (`--write`/`--check` enforced in `tests/web-sync-contract.mjs`) and unify core animation evaluation (`frameChannels`/`frameEvaluateAnimation` ↔ `native/src/scene/animation.cpp`) via WASM.
    3. **Phase 5d (Optional) — Shared Slang GPU Compute for Unite:** Port the 5 Unite GPU shaders to `native/shaders/shared/frame_unite_*.slang` → DXIL + synced WGSL.

- **Phase 4 Single-Codebase Unification — Shared `Slang → DXIL/WGSL` Shader Math, Organic & CAD FastPatch GPU Parity, Guaranteed-Fit Paged Draw Worklists & Cross-Host Pixel/Gesture Verification (`2026 21 dec 17:45`, `coreSourceId = abb5ad64af45927fc7d3a6dd17a97f28198fa0bee8b7412ca13f6a60c8aa33c4`, WASM `sha256-4JdwLhDlZ7GZqC9HsxuYJaP+y11zi+HNgeFWAbIPRyc=`):**
  - **Expanded shared `Slang → DXIL/WGSL` shader modules (`native/shaders/shared/`):**
    - `native/shaders/shared/frame_pbr.slang`: added `frameSrgbToLinear`, `frameDirToEquirect`, `frameEquirectToDir`, `frameBuildOrthonormalBasis`, `frameSampleCosineHemisphere`, `frameSampleGgxVndf`, and `frameEvalStudioDome`.
    - `native/shaders/shared/frame_viewport_math.slang` (new): canonical viewport background (`kFrameViewportBgU8 = 16u`, `kFrameViewportBgSrgb = 16/255`), surface cage & ortho grid constants/blending (`frameOrthoGridMajorStep`, `frameOrthoGridBlend`), triplanar cube UV/derivatives & normal perturbation (`frameCubeWeights`, `frameCubeAxisUV`, `frameCubeAxisUVDeriv`, `frameMapChannel`, `framePerturbWorldNormal`), display dither (`frameIgn`, `frameApplyDisplayDither8`), plain surface wire stroke (`frameApplyPlainWireStroke`), and unshaded part tint (`frameHslHueToRgb`, `frameUnshadedLineTint`).
    - `native/shaders/shared/frame_patch_math.slang` (new): canonical CAD & Organic FastPatch math (`FpCubic`, `FpOrgEdgeCD`, `FpOrgQuadCore`, `fpBezEval`/`Deriv`/`Tangent`, `fpHermiteEval`, `fpIdealSpeed`, `fpSlerpDir`, `fpAngularBlend`, `fpAimInPlane`, `fpLagrange5`, `fpDensityAt`, `fpSampleOrgDensity`, `fpOrgShiftEdge`, `fpOrgLoadB0`/`B3`, `fpOrgEdgeCDQuad`/`EdgeCD`, `fpOrgSectionNormal`, `fpOrgSurfaceShift`, `fpEvalOrgTriPosRaw`, `fpEvalOrgQuadCore`).
    - `native/shaders/shared/wgsl_exports.slang`, `native/CMakeLists.txt`, `native/cmake/CoreId.cmake`: added 4 dual-target DXIL + WGSL compute modules (`frame_{pbr,curvature,viewport,patch}_shared.wgsl` = `17,459 / 13,331 / 12,616 / 33,076` B; all 42/42 Slang shaders compile with 0 warnings) and included `native/shaders/shared/*.slang` in `coreSourceId`. Delegated duplicated shader math across `native/shaders/{common,visbuf_lighting,visbuf_shade,line_overlay,dxr_pathtrace,dxr_resolve}.slang` to `shared/frame_{pbr,viewport_math}.slang` (`−184` duplicate shader lines).
  - **Organic & CAD FastPatch GPU parity (`native/src/geometry/rmf_ribbon_plan.cpp`, `native/cmake/pack_patch.py`, `native/shaders/spline_rmf_ribbon.slang`, `native/src/render/gpu_spline_patch.cpp`):**
    - Packed the 16-entry cumulative length+tangent-turn Organic edge density tables (`spline_sampling::packOrganicEdgeDensities`) into `cageEdges` in `rmf_ribbon_plan.cpp`; emitted `orgGridTriangleSrv` directly from `index.html`'s `gridTriangle` in `pack_patch.py`; aligned `csOrganicEval` 1:1 with `index.html` (`orgBezierTSrv`, `fpOrgSurfaceShift`, tangent-continuous corner normal limit in `evalOrgQuadGpu`, `orgGridTriangleSrv`, fixed 4-edge 5-sided Gregory ribbon weight & transverse `dirA`, no rim quantization).
    - Upgraded all 4 FastPatch compute shaders (`csPrepEdges`, `csPrepCells`, `csEvalAliases`, `csOrganicEval`) and dispatches (`gpu_spline_patch.cpp`), plus `dxr_tlas_build.slang`/`dxr_accel.cpp` and `quad_patch_gpu.slang`/`gpu_quad_patch.cpp`, to 2D thread IDs (`65535`-safe for `>4M`-element dispatches).
  - **Guaranteed-fit paged draw worklists & zero silent loss (`native/shaders/cull_instances.slang`, `native/src/render/visbuf_renderer.{hpp,cpp}`, `native/src/app_frame/main.cpp`, `index.html`):**
    - Partitioned draw batches into guaranteed-fit `WorklistPage` slices (including single-instance LOD0 meshlet slicing when one hero instance exceeds `maxDrawMeshlets`) with a zero-overhead 1-page fast path; added `lodFlags & 64u` (`useCurrentFrameHiZ` for multi-page `p > 0`), 2D `occGroups` indirect dispatch, overflow counters (`counters[36/40/44]` accumulated into frame totals `[48..92]` via `stageIndex == 2u`), and exposed `diagnostics.frame.worklist` (`{pages, visMeshlets, drawOverflow, largeOverflow, occludedOverflow}`).
    - Fixed two real D3D12 Debug Layer barrier layout bugs uncovered by `Phase4WorklistPaging` (`WboitAccum`/`WboitReveal` transitioning back to `RENDER_TARGET` instead of `COMMON`, and dedicated `ViewportTargets::hizInitialized` separate from `hizValid`) plus `diagnostics.pixels` background threshold `24 → 16` (`rgb(16,16,16)`).
    - Clamped and chunked `drawReplicaBatches` storage buffer allocation in `index.html` against `min(maxBufferSize, maxStorageBufferBindingSize) / 128` so giant replica clouds never exceed WebGPU binding limits.
  - **Tests & Artifacts:** Added `SharedSlangParity` (22 assertions executing all 4 DXIL compute kernels & emitting `[SHARED_SLANG_DXIL_JSON]`) and `Phase4WorklistPaging` (36 assertions comparing 1-page vs 7-page forced-paged rendering + single-instance hero slicing across all 6 shading/culling modes: `maxChannelDiff = 0`, `diffPx = 0`, `pickMatch = 1`, `overflow = 0/0/0`) in `native/src/tests/main_tests.cpp`; added Phase 4a/4b/4c cross-host checks in `tests/runtime-pair.mjs` (Organic SplinePatches quad/tri/pentagon STL parity, rendered RGB+sky16 pixels & 4 shading modes, `selection.pick` + `view.pick` + Pivot Edit Undo/Redo, live WebGPU WGSL ↔ DX12 DXIL execution across all 4 shared Slang modules); expanded `tests/web-sync-contract.mjs` to inspect all 4 compiled WGSL outputs and locate `ReleaseStandalone/frame_tests.exe`. Bumped paired `frame-version` (`index.html`) and `VERSION` (`frame-sw.js`) to `2026 21 dec 17:45`; `index.html` = `4,060,659` B (`75,271` lines, **`0`** embedded `AGFzbQE` blobs), `wasm/frame-core.wasm` = `6,466,205` B, `Frame.exe` = `23,034,024` B.
  - **Verified (RTX 2080 Ti, DPR 1, hardware WebGPU + DX12, D3D12 Debug Layer 0 warnings):**
    - `node tests/runtime-pair.mjs --artifacts-only` (**PASS**), `node tests/runtime-pair.mjs --large-cloner` (**PASS** against promoted `Frame.exe`: 250,500-copy grid `maxDelta = 8.88e-16`; **Organic SplinePatches `maxSTLDelta = 0.000023 mm`** across twisted curved quad, curved triangle & curved pentagon; **CAD SplinePatches `maxSTLDelta = 0.000046 mm`**; pixels RGB + `sky = rgb(16,16,16)` + 4 shading modes `0` overflows; `selection.pick` + Pivot Edit Undo/Redo exact match + **`view.pick` delta `0.000 mm`**; live **Slang WGSL WebGPU ↔ DXIL DX12 GPU compute `maxDelta = 1.94e-5`** across 224 outputs in all 4 modules).
    - `frame_tests.exe` 10 suites (**1,148/1,148 PASS**, `0` failures, `0` D3D12 Debug Layer warnings): `SharedSlangParity` (22/22, `492.9 ms`), `Phase4WorklistPaging` (36/36, `578.3 ms`, 1-page vs 7-page bit-identical `maxChannelDiff = 0`, `diffPx = 0`, `pickMatch = 1`), `Dx12Hardware500k` (245/245, **500k instances `1.201 ms` GPU / `1.221 ms` CPU**, `CullPass1 0.111 ms`), `Stage2MaterialsAndGpuRmfSplinePatch` (22/22, `unique-patches.hash` 2,304 cells / `195,847` tris in `9.453 ms`), `SharedPwaCore` (257/257, `1,904.1 ms`), `CadBooleanAndRetopology` (42/42, `19.7 ms`), `QaParityAndRegressions` (63/63, `22,678.7 ms`), `Wave3RenderAndNavParity` (119/119, `453.1 ms`), `Wave4GizmoInputMenusParity` (108/108, `3.1 ms`), `Wave6Cat7To9Parity` (234/234, `2,554.2 ms`).
    - Browser & contract suites: `node tests/syntax.mjs` (16/16 PASS, `628 ms`), `node tests/web-sync-contract.mjs` (5/5 PASS), `node tests/wasm-web-accel.mjs` (28/28 PASS, `7,075 ms`), `node tests/camera-lines-browser.mjs --headless` (457/457 PASS, `103.8 s`), `node tests/spline-surfaces-browser.mjs --headless --only=fastSplinePatch` (19/19 PASS, `12.3 s`), `node tests/native-shared.mjs --desktop --binary=Frame.exe` (3,265/3,265 PASS, `4,107 ms`).
  - **Remaining host-specific behavior (intentional by architecture):** WebGPU/WGSL runtime in `index.html` vs DX12/DXR1.1/Mesh-Shader runtime in `Frame.exe`; browser DOM/Worker/IndexedDB/PWA Service Worker shell vs Win32/ImGui/native file-host shell; DXIL vs WGSL transcendental/FMA rounding (`<= 1.94e-5` across shared shader outputs, `<= 0.000046 mm` on CAD/Organic FastPatch vertices).
  - **Historical Phase 5 tasks** ([handoff at f0c7990](https://github.com/mozg4D/frame/blob/f0c7990e0524c66ee19a23dc4753531830f1f9f4/ANTIGRAVITY_HANDOFF.md))
    1. **Phase 5a — Unified `FrameMorph` in C++23 / WASM + `Frame.exe`:** Unify `FrameMorphMath` (`index.html` L25127–26045, `~70 KB` total with `FrameMorph`, `0` WASM calls) and `native/src/scene/morph_physics.{hpp,cpp}` into one `frame::morph_math` kernel (region frames, `Arc`/`Spline`/`Linear` multi-key, `nativeCurves` + `transformGroups`, polar handle rotation, damped least-squares `solve`/`fit`, `Modelling` topology adapt) with WASM exports + paired PWA↔EXE regressions.
    2. **Phase 5b — Unified 3D/CAD File I/O (`STEP`, `DXF`, `SVG`, `3MF`, `glTF/GLB`):** Wire `native/src/io/{step_io,extra_io,gltf_io}.cpp` into `wasm/frame-core.wasm` (`parseInWorker`), align behavioral parity with PWA reference, and delete all 5 duplicate JS codecs plus superseded legacy `OBJ`/`PLY`/`VTK` JS fallbacks (`~170 KB` removed).
    3. **Phase 5c — Auto-injected Slang→WGSL in `index.html` + Unified Core Animation:** Add `tools/sync-slang-wgsl.mjs` (`--write`/`--check` enforced in `tests/web-sync-contract.mjs`) so `native/shaders/shared/*.slang` directly updates both DXIL and `index.html` WGSL blocks, and unify core animation evaluation (`index.html` L9024–9573, `22.8 KB`) with `native/src/scene/animation.cpp` via WASM (+ `parseFiniteExpression`, `Target`, `FrameAuthorData`/`Fields` CAS rules).
    4. **Phase 5d (Optional) — Shared Slang GPU Compute for Unite:** Port `frame-unite-{wgsl,filter,restore-wgsl,qef-wgsl,relax-wgsl}` (`34.1 KB`) to shared `Slang → DXIL/WGSL` for DX12 Compute acceleration on `>=512` volumes + bit-identical GPU parity.

- **Phase 3b Single-Codebase Unification — Unified `web_poly` Polygon Ops, Full `frameAI` Canonical Parity & 100% Non-DOM `shared.native-legacy` Convergence (`2026 21 dec 17:02`, `coreSourceId = ffd2d1bf5c7f07683de8b1e1c44b3143633709b8730f5d655b2e60f0c2855aee`, WASM `sha256-e82VWimRM0DdF+NKE6J8OVhHVJ72LmtTut71+MMehLw=`):**
  - **All remaining polygon ops unified in shared C++23 `frame::mesh_edit::web_poly` (`native/src/geometry/mesh_edit.{hpp,cpp}`):** Ported `extrudeFaces` (perimeter-only walls preserving UVs), `extrudeEdges` (returning frontier edges), `duplicateFaces`, `autoWeldSingleVertex` (retaining bowtie/non-degenerate triangles & dropping degenerate faces/orphans), and `connectMeshes` (multi-material palette, reflected `det < 0` winding flip + `triEdgeFlags` bit1↔bit2 swap) into `web_poly`, delegated desktop `CanonicalMesh` wrappers to `web_poly`, and exported all 6 new C-ABI entry points (`_frame_wasm_poly_{extrude_faces,extrude_edges,duplicate_faces,auto_weld,connect,crease_normals}`) in `native/wasm/{wasm_web_accel_api.cpp,CMakeLists.txt,frame_wasm_loader.mjs}` and `index.html` (`FrameWasmCore.polygonKernel`).
  - **100% `native-desktop-shared` (549/549) & 100% non-DOM `shared.native-legacy` (25/25 tests, 176/176 non-DOM assertions) convergence on `Frame.exe`:**
    - **Canonical `frameAI` entity/API schema (`native/src/editor/{frame_ai_bridge.{hpp,cpp},frame_ai_internal.hpp,frame_ai_values.cpp,frame_ai_tools.cpp,frame_ai_editing.cpp,frame_ai_views.cpp,command_bus.{hpp,cpp}}`):** Added `"version":"1.3.0"`, `"inputSchema"`, and `"annotations":{"readOnlyHint":...}` to `listTools` (`tests/native-test-harness.mjs`); implemented `formatCanonicalEntityJson` with exact logical vertex counts (`countCanonicalLogicalVertices`/`extractCanonicalLogicalMesh` matching PWA's 1-logical-vertex=1-position contract across `diagnostics.mesh` and `scene.inspect` — exact plant vertex parity `1826/1826` oak, `1446/1446` pine, `120/120` grass, `64/64` daisy), complete mm/deg `params` (resolving `Extrude` `-1.0` fillet sentinel, `Spline` `"angle approximation"`, `SplinePatch` without `"angle approximation"`), `tags` (`mask: !isUnmasked`), `sources`, `evaluation`, and `buildError`.
    - **Picking, Selection, Component Transform & Auto-Weld:** Added `getEditMode`/`setEditMode` on `HostViewportAccessor`; implemented real `view.pick` and `selection.pick` (ray-triangle + visible-spline screen pick respecting `isSlotVisibleEffective`, vertex-sharing connected island BFS for bowtie meshes and spline graphs); implemented component-mode `transform.set` with single-vertex auto-weld for both Mesh and Spline (zero no-op Undo on unchanged axes); wired in-place `mesh.toSplinePatch` (`SceneStore::convertMeshEntityToSplinePatchInPlace` with exact Undo/Redo), canonical `spline.outline` report, and multi-source `SplinePatch` rejection in `spline.replace`.
    - **2D Planar Spline Boolean, Empty Boolean & In-Place Bake (`native/src/scene/{scene_store.{hpp,cpp},scene_evaluation.cpp,scene_hierarchy.cpp,scene_instances.cpp}`):** Added bottom-up Boolean depth evaluation, empty-Boolean child consumption & clean empty nested propagation, 2D planar spline Boolean evaluation via shared `boolean_kernel::evaluatePlanarBoolean` (with `cad.createBoolean` accepting 2+ spline operands), `BooleanEvalReport` / `ResolvedSplineSummary`, and 1-Undo in-place Boolean `Make Editable` (3D Mesh with per-material face masks or 2D Spline) plus `ParamSolid -> SplinePatch` approx-angle propagation.
    - **Views, 4-View Independent Shadings, Camera, DX12 Readbacks & Line Color (`native/src/app_frame/main.cpp`, `native/src/scene/viewport_camera.cpp`, `native/src/io/hash_codec.cpp`, `native/shaders/line_overlay.slang`):** Persisted/restored all 4 view shadings in `K::camera[23..26]` (defaulting ortho views to isoparms `4.0` matching PWA), placed `scene.create({type:'render'})` at active viewport pose, matched `view.set({camera})` angle-only updates while preserving explicit eye/pivot poses, matched `loadSceneFile` STL/mesh import framing floor (`0.1256 m` = 100 mm cube reference), aligned `resolvePartLineColor` in `line_overlay.slang` to exact `index.html` `unshadedLineColor` (`targetLuma = frameOrthoMajorGrid + 0.09`, `spread = 0.14`), added real DX12 offscreen `diagnostics.pixels` & `diagnostics.frame` overrides plus `render.*` canonical fields (`visible`, `hasImage`, `sharedDevice: true`, `colors`), and fixed `LightParams::color` / `kelvinToLinearRgb` 6500K neutral white.
  - **Tests & Artifacts:** Updated stale Phase-2 checks in `tests/spline-surfaces-browser.mjs` (`proceduralTrees` -> `wasmCore.polygonKernel({op:'creaseNormals'})`), `tests/scene-control-ai-cpu.mjs` (unified WASM Boolean worker + `creaseNormals` at `43..47°`), and `tests/suite.js:81` (`unique-patches.hash` `195,247 → 195,847` triangles, verified bit-identical `98,462` verts / `195,847` tris on both WebGPU PWA and DX12 `Frame.exe`). Added Phase 3b unit, parity & 0-byte growth tests in `tests/wasm-web-accel.mjs` (Subsystem 28 + 50× loop), `tests/runtime-pair.mjs` (mesh weld `6->5` + Undo, 2D planar spline Boolean + convert, bidirectional 4-view shadings HASH round-trip), and `native/src/tests/main_tests.cpp` (`SharedPwaCore`). Bumped paired `frame-version` (`index.html`) and `VERSION` (`frame-sw.js`) to `2026 21 dec 17:02`; `index.html` = `4,059,915` B (`75,260` lines, **`0`** embedded `AGFzbQE` blobs), `wasm/frame-core.wasm` = `6,464,480` B, `Frame.exe` = `22,938,221` B (`base=16.73 MB + modules=6.21 MB = 22.94 MB`).
  - **Verified (RTX 2080 Ti, DPR 1, hardware WebGPU + DX12):** `npm.cmd run build:pair` (PASS, promoted `Frame.exe` & `wasm/frame-core.wasm`, zero Clang/MSVC warnings in all modified files), `npm.cmd run test:pair -- --artifacts-only` (PASS), `npm.cmd run test:pair -- --large-cloner` (PASS, 250,500-copy grid max delta `8.88e-16`, `Phase 3b pair (mesh weld 6->5/5v, spline boolean subtract 6/6 segs, 4-view shadings HASH PWA<->EXE)`), `node tests/native-shared.mjs --desktop --binary=Frame.exe` (**549/549 PASS**, `3,265` assertions, `4,348 ms`), `node tests/native-shared.mjs --desktop --binary=Frame.exe --legacy-only` (**176/178** assertions — **25/25 non-DOM legacy suites PASS**; only the 2 browser-DOM-only tests `sceneDocument.getElementById`/`querySelectorAll` in `tests/features-suite.js:22,50` are browser-only), `node tests/web-shared.mjs --legacy-suite --headless` (**2,976/2,976 PASS**, `64,800 ms`, incl. all 27/27 legacy tests on WebGPU PWA), `node tests/syntax.mjs` (16/16 PASS, `639 ms`), `node tests/wasm-web-accel.mjs --verbose` (28/28 PASS, `40.9 MiB` / `0 B` growth over 50× all kernels, Phase 3b `4.03 ms`), `node tests/wasm-core-phase1.mjs` (12/12 PASS, `35,738 ms`), `node tests/polygon-tools-cpu.mjs` (22/22 PASS, `118 ms`), `node tests/scene-control-ai-cpu.mjs` (711/711 PASS, `8,549 ms`), `node tests/boolean-unite-cpu.mjs` (6/6 PASS, `135 ms`), `node tests/polygon-tools-browser.mjs --headless` (158/158 PASS, `20,308 ms`), `node tests/spline-surfaces-browser.mjs --headless --only=proceduralTrees` (1/1 PASS, `6,535 ms`), `node tests/boolean-unite-browser.mjs --headless` (208/208 PASS, `110,439 ms`), `node tests/web-sync-contract.mjs` (5/5 PASS with real `frame_tests.exe`), `frame_tests.exe` 7 suites (**893/893 PASS**, `0` failures: `SharedPwaCore` 257/257 `1,575.1 ms`, `CadBooleanAndRetopology` 42/42 `18.5 ms`, `QaParityAndRegressions` 63/63 `23,215.4 ms`, `Dx12Hardware500k` 245/245 `1,067.2 ms` at `1.200 ms` GPU / `98.2%` culled, `Wave6Cat7To9Parity` 234/234 `2,627.3 ms`, `FullCoreModelingToolsAndExtraIo` 30/30 `3.5 ms`, `Stage2MaterialsAndGpuRmfSplinePatch` 22/22 `940.8 ms` with `unique-patches.hash` `195,847` tris in `10.094 ms`).
  - **Next concrete task:**
    1. **Phase 4 — Share shader math & scene evaluation:** Expand shared `Slang → DXIL/WGSL` shader modules (`native/shaders/`, `native/cmake/pack_patch.py`), audit fixed draw worklists for silent loss (page/split when a single dispatch cannot fit), and verify rendered pixels and interactive gestures across both hosts.

- **Phase 3a-2 Single-Codebase Unification — Unified C++23 Spline Surface Builder, Exact Source-Accuracy & Canonical Spline Authoring Kernels (`surface_builder`, `source_accuracy`, `spline_authoring`, `earcut2D`) in `Frame.exe` + `wasm/frame-core.wasm` + PWA (`2026 21 dec 15:40`, `coreSourceId = 81106294be0f9838bf6eae4c2679500af4aa8643b562a989305371caaf625951`, WASM `sha256-16eNJTwIHUsofhk+HAzTSNyL5FkdEMDw6Y6YjqeIKd8=`):**
  - **Portable C++23 modules added/expanded in `native/src/core_sources.cmake`** (zero warnings under Emscripten Clang `-std=c++23 -Wall -Wextra` and MSVC `/W4`, explicit STL headers audited for Linux GCC 14 CI):
    - `native/src/geometry/fast_patch_topology.{hpp,cpp}`: exposed `earcut2D`, `PlanarTriangulationStats`, optional `outFlatUv` on `triangulatePlanarLoops3D`, and public `EdgeArcSample`/`cadEdgeKnots`/`cadEdgeSamples`/`organicEdgeSamples`.
    - `native/src/geometry/surface_builder.{hpp,cpp}`: full Float64 `SurfacePatch` (2/3/4/5-sided RMF-hybrid evaluator, `differential`, `parametricDifferential`, `transverse`, `enclosure`), `buildSurfaceCell`, `classifySurfaceCell`, `orientSurfaceF64`/`orientSurfaceF32`, `buildSplineCell`, and `buildSplineSurfaceFull`.
    - `native/src/geometry/source_accuracy.{hpp,cpp}`: exact 256-bit SBO `ExactInt` + full IEEE-754 arbitrary-precision fallback, unified `computeSourceAccuracy` supporting both `Worker` (CPU/hybrid) and `FastPatch` (GPU) modes plus cached planar proofs.
    - `native/src/geometry/spline_authoring.{hpp,cpp}` & `native/src/geometry/spline_edit.cpp`: canonical `deleteSplineElements` (degree-2 dissolve + last-segment removal), `weldSplineVertices` (curved lobe split + `sourceCells` preservation), `setSplineSoft`, `setSegmentsAsSequence`, `resolveSplineTopology`, and `validateSplineRaw`/`validateSpline`; delegated `native/src/geometry/spline_edit.cpp` to `spline_authoring` (`−574` duplicate lines).
  - **20 new WASM C-ABI entry points & thin PWA bridges:** Exported `_frame_wasm_earcut_2d`, `_frame_wasm_surface_patch_{create,free,eval,diff,transverse,enclosure}` (64-entry / 16 MiB LRU + `SURFACE_PATCH_HANDLE_EVICTED` transparent recreate), `_frame_wasm_surface_builder_cell`, `_frame_wasm_spline_{classify_cell,triangulate_planar,orient_surface,build_cell,build_surface}`, `_frame_wasm_source_accuracy`, and `_frame_wasm_spline_{delete_elements,weld_vertices,set_soft,set_sequence,resolve_topology,validate}` in `native/wasm/{wasm_web_accel_api.cpp,CMakeLists.txt,frame_wasm_loader.mjs}`. Wired all 20 methods into `index.html` (`createSplineWasmHelpers`, `createWorkerSplineBridge`, `FrameWasmCore`), added `surfaceBuilds`/`sourceAccuracies`/`splineAuthorOps` WASM stat counters, and forwarded `init-wasm` + `wasmStats` to nested `cellWorkers` inside `frame-spline-worker`. Thinned `<script id="frame-spline-kernel">` (`180,191` → `37,132` B, `−143,059` B / `−79.4%`), `<script id="frame-spline-worker">` (`67,775` → `47,147` B, `−20,628` B / `−30.4%`), and replaced the 22.7 KB `computeFastPatchSourceAccuracy` in `frame-native-engine` with a 1-line WASM call.
  - **Artifacts & size deltas:** Bumped paired `frame-version` (`index.html`) and `VERSION` (`frame-sw.js`) to `2026 21 dec 15:40`; `index.html` shrunk `4,185,243` → `4,052,917` bytes (`−132,326` B / `−129.2` KB net, `78,653` → `75,152` lines, **`0`** embedded `AGFzbQE` WASM blobs), `wasm/frame-core.wasm` = `6,400,973` bytes, `Frame.exe` = `22,691,112` bytes (`base=16.51 MB + modules=6.18 MB = 22.69 MB`). Added Phase 3a-2 unit, parity, LRU eviction, thin-script hygiene & 50× 0-byte growth tests in `tests/wasm-web-accel.mjs` (Section 23 / Subsystem 27), `tests/runtime-pair.mjs` (PWA↔EXE `spline.tangents` soft + `spline.delete` degree-2 dissolve + `splineAuthorOps` delta), and `native/src/tests/main_tests.cpp` (`SharedPwaCore`).
  - **Verified (RTX 2080 Ti, DPR 1, hardware WebGPU + DX12):** `npm.cmd run build:pair` (PASS, promoted `Frame.exe` & `wasm/frame-core.wasm`, zero warnings on Clang & MSVC), `npm.cmd run test:pair -- --artifacts-only` (PASS), `npm.cmd run test:pair -- --large-cloner` (PASS, 250,500-copy grid max delta `8.88e-16`, `Phase 3a-2 pair (soft handle 13.33/13.33, delete dissolve 4->3/3v) + WASM stats (splineAuthorOps +2)`), `node tests/syntax.mjs` (16/16 PASS, `619 ms`), `node tests/wasm-web-accel.mjs --verbose` (27/27 PASS, **Outline 20/20 SHA-256 exact match in `582.5 ms`**, **Phase 3a-2 `40.58 ms`**, `40.9 MiB` / `0 B` growth over 50× all kernels, `surfaceBuilds: 355`, `sourceAccuracies: 57`, `splineAuthorOps: 341`), `node tests/spline-surfaces-cpu.mjs` (859/859 PASS, `858 ms`), `node tests/performance-cpu.mjs` (343/343 PASS, `7,157 ms`), `node tests/wasm-core-phase1.mjs` (12/12 PASS, `30,322 ms`), `node tests/polygon-tools-cpu.mjs` (22/22 PASS, `108 ms`), `node tests/pro-w3c-html-core-contracts.mjs` (102/102 PASS, `863 ms`), `node tests/web-sync-contract.mjs` (5/5 PASS with real `frame_tests.exe`), `node tests/file-io-browser.mjs --headless --only=stepImport` (309/309 PASS, `29,900 ms`), `node tests/plugins-core-browser.mjs --headless --only=modelingPlugins` (44/44 PASS, `10,351 ms`), `node tests/viewport-gizmo-browser.mjs --headless --only=october24Geometry,october24Latency,october24Editor` (191/191 PASS, `22,643 ms`), `node tests/spline-surfaces-browser.mjs --headless` (all 24 spline/surface/generator/recognition/hardware/stock/workflow stages PASS; only pre-existing `proceduralTrees` failed on Phase-2-retired `extractFunction(..., 'polygonCreaseData')`), `frame_tests.exe` 7 suites (`886/886` PASS, `0` failures: `SharedPwaCore` 250/250 `1,734.7 ms`, `FullCoreModelingToolsAndExtraIo` 30/30 `3.5 ms`, `CadBooleanAndRetopology` 42/42 `16.6 ms`, `Stage2MaterialsAndGpuRmfSplinePatch` 22/22 `949.2 ms` with `unique-patches.hash` in `8.143 ms`, `Wave6Cat7To9Parity` 234/234 `2,506.9 ms`, `QaParityAndRegressions` 63/63 `21,222.5 ms`, `Dx12Hardware500k` 245/245 `962.9 ms` at `1.196 ms` GPU / `98.2%` culled).
  - **Next concrete tasks (in order):**
    1. **Phase 3b — Finish polygon `web_poly` & public API convergence:** Move remaining desktop-only polygon ops (`extrudeSelectedFaces`, `extrudeSelectedEdges`, `autoWeldSingleVertex`, `connectMeshes`, `duplicateSelectedFaces`) into shared `web_poly`; converge remaining `shared.native-legacy` diffs and selection/history/transform/HASH edge cases (and update stale Phase-2 `polygonCreaseData`/`worker-polygon-crease-area` source-extract checks in `tests/spline-surfaces-browser.mjs` & `tests/scene-control-ai-cpu.mjs`).
    2. **Phase 4 — Share more shader math & scene evaluation:** Expand shared `Slang → DXIL/WGSL` shader modules, audit fixed draw worklists for silent loss, and verify pixels and gestures across both hosts.

- **Phase 3a Single-Codebase Unification — Unified C++23 Geometry & Normal-Map Kernels (`normal_map_kernel`, `spline_line_cut`, `spline_bevel`, `spline_outline_cage`, `surface_recognition`) in `Frame.exe` + `wasm/frame-core.wasm` + PWA (`2026 21 dec 14:30`, `coreSourceId = 2817739cbff2392e30e42d5e9eac318f6b7ef0fb0cd744a2c2454477bf8f6ce5`, WASM `sha256-1enHqy8AJr0+5zfSzuRDUkzmQA0VoiGULFYys/IpmbU=`):**
  - **5 portable C++23 modules added to `native/src/core_sources.cmake`** (zero warnings under Emscripten Clang `-std=c++23 -Wall -Wextra` and MSVC `/W4`, explicit STL headers audited for Linux GCC 14 CI):
    - `native/src/geometry/normal_map_kernel.{hpp,cpp}`: single authoritative table of all 32 `tex-01..tex-32` normal-map presets (`presetCount`, `presetAt`, `presetIndexFromPath`, `presetsJson`) + portable CPU normal-from-albedo Sobel/luminance synthesis (`generateDerivedNormalMapRgba8`). WebGPU WGSL `frame-normal-map-kernel` compute shader remains on web, hydrating presets from WASM.
    - `native/src/geometry/spline_line_cut.{hpp,cpp}`: unified `frameSplineLineCut` (homogeneous cubic cut, perspective/ortho spatial projection, hole border propagation, `visibleOnly` depth filter).
    - `native/src/geometry/spline_bevel.{hpp,cpp}`: unified curve vertex racing-front bevel + 3D cage edge bevel (`bevelCage`, `round` / flat fillet, preserving `sourceCells`).
    - `native/src/geometry/spline_outline_cage.{hpp,cpp}`: unified 2D planar + 3D spatial spline outline graph wrapper (`analyzeSplineOutline`, `prepareSplineOutlineFlexible`, `applySplineOutline`) and `distribute` (`surface_distribute`), with `#pragma fp_contract(off)` / V8-exact `hypot3` / exact `lift` parenthesization matching all **20/20 `tests/outline-reference.json` SHA-256** digests bit-for-bit.
    - `native/src/geometry/surface_recognition.{hpp,cpp}`: unified engineering surface recognizer (`recognizeMesh` — planes, cylinders, cones, spheres, revolved bands, extruded contours, fallback triangulation, `sourceCells`).
  - **Native `Frame.exe` unification:** `native/src/render/material_system.{hpp,cpp}` delegates presets and CPU derived normal maps to `frame::normal_map` (−274 duplicate lines); `native/src/geometry/spline_edit.{hpp,cpp}` delegates `outlineSplineSelection`, `bevelSplineVertices`, `bevelSplineCageEdges` (new), `splineLineCut`, and `convertMeshToSplinePatch` to the shared C++23 kernels; `native/src/editor/frame_ai_editing.cpp` wires `geometry.bevel` for both curve vertices and 3D cage edges (`edges` + `round`).
  - **WASM C-ABI, loader & thin PWA bridges:** Exported 10 new entry points (`_frame_wasm_normal_map_{presets_json,generate}`, `_frame_wasm_spline_line_cut`, `_frame_wasm_spline_bevel`, `_frame_wasm_spline_outline_{analyze,prepare,free,apply}` with 16-entry / 32 MiB LRU & `OUTLINE_CAGE_HANDLE_EVICTED`, `_frame_wasm_surface_{distribute,recognize}`) in `native/wasm/{wasm_web_accel_api.cpp,CMakeLists.txt,frame_wasm_loader.mjs}`. Replaced `<script id="frame-geometry-kernel">` in `index.html` with a `1,643`-byte WASM bridge (`170,136` → `1,643` B, `−168,493` B / `−99.0%`), replaced `frameSplineLineCut` (~12 KB → 5-line WASM bridge), deleted the duplicate 32-preset table from `FrameNormalMaps` (hydrated from WASM during `FrameWasmCore.init()`), fixed `rdCage`/`readCageRecord` canonical key order (`{id, segments, closed, first}`, `approximation` before `soft`), and added `splineLineCuts`/`splineBevels`/`surfaceRecognitions`/`normalMapOps` WASM diagnostics counters.
  - **Artifacts & size deltas:** Bumped paired `frame-version` (`index.html`) and `VERSION` (`frame-sw.js`) to `2026 21 dec 14:30`; `index.html` shrunk `4,338,929` → `4,185,243` bytes (`−153,686` B / `−150.1` KB net, `81,670` → `78,653` lines, `0` embedded `AGFzbQE` WASM blobs), `wasm/frame-core.wasm` = `5,872,470` bytes, `Frame.exe` = `22,537,487` bytes (`base=16.49 MB + modules=6.05 MB = 22.54 MB`). Added Phase 3a parity & 0-byte growth tests in `tests/wasm-web-accel.mjs` (Subsystem 26 + 50× memory loop + LRU eviction), `tests/runtime-pair.mjs` (PWA↔EXE curve bevel, planar outline, cube surface recognition + WASM stat deltas), and `native/src/tests/main_tests.cpp` (`SharedPwaCore` 5-kernel parity block).
  - **Verified (RTX 2080 Ti, DPR 1, hardware WebGPU + DX12):** `npm.cmd run build:pair` (PASS, promoted `Frame.exe` & `wasm/frame-core.wasm`), `npm.cmd run test:pair -- --artifacts-only` (PASS), `npm.cmd run test:pair -- --large-cloner` (PASS, 250,500-copy grid max delta `8.88e-16`, `Phase 3a pair (bevel 5/5 v, outline 8/8 segs, recognize cube 8v/12s vol 64000/64000) + WASM stats (bevels +1, outlines +2, recognitions +1)`), `node tests/syntax.mjs` (16/16 PASS, `608 ms`), `node tests/wasm-web-accel.mjs --verbose` (26/26 PASS, **Outline 20/20 SHA-256 exact match in `577.3 ms`**, `40.9 MiB` / `0 B` growth over 50× all kernels), `node tests/wasm-core-phase1.mjs` (12/12 PASS, `27,332 ms`), `node tests/polygon-tools-cpu.mjs` (22/22 PASS, `105 ms`), `node tests/spline-surfaces-cpu.mjs` (859/859 PASS, `1,262 ms`), `node tests/web-sync-contract.mjs` (5/5 PASS with real `frame_tests.exe`), `node tests/materials-uv-browser.mjs --headless --only=automaticNormal` (15/15 PASS, `5,654 ms`), `node tests/plugins-core-browser.mjs --headless --only=modelingPlugins` (44/44 PASS, `10,198 ms`), `node tests/spline-surfaces-browser.mjs --headless --only=surfaceRecognition` (44/44 PASS, `28,660 ms`), `node tests/viewport-gizmo-browser.mjs --headless --only=october24Latency,october24Editor` (143/143 PASS, `18,094 ms`), `node tests/polygon-tools-browser.mjs --headless` (158/158 PASS, `20,277 ms`), `frame_tests.exe` 8 suites (`892/892` PASS, `0` failures: `SharedPwaCore` 234/234 `2,056.2 ms`, `FullCoreModelingToolsAndExtraIo` 30/30 `3.6 ms`, `CadUvToolsAndAnimationHashRoundTrip` 22/22 `22.1 ms`, `CadBooleanAndRetopology` 42/42 `17.1 ms`, `Stage2MaterialsAndGpuRmfSplinePatch` 22/22 `982.3 ms`, `Wave6Cat7To9Parity` 234/234 `2,579.4 ms`, `QaParityAndRegressions` 63/63 `21,659.2 ms`, `Dx12Hardware500k` 245/245 `866.1 ms` at `1.218 ms` GPU / `98.2%` culled).
  - **Next concrete tasks (in order):**
    1. **Phase 3a-2 — Unify remaining `frame-spline-kernel` (`SurfaceBuilder` 92.4 KB) & `frame-spline-worker` (66.2 KB) authoring/STEP helpers:** Move remaining JS spline-kernel topology/display/STEP builders into portable C++23 (`native/src/core_sources.cmake`) + `wasm/frame-core.wasm` and thin `frame-spline-kernel` / `frame-spline-worker` in `index.html`.
    2. **Phase 3b — Finish polygon `web_poly` & public API convergence:** Move remaining desktop-only polygon ops (`extrudeSelectedFaces`, `extrudeSelectedEdges`, `autoWeldSingleVertex`, `connectMeshes`, `duplicateSelectedFaces`) into shared `web_poly`; converge remaining `shared.native-legacy` diffs and selection/history/transform/HASH edge cases.
    3. **Phase 4 — Share more shader math & scene evaluation:** Expand shared `Slang → DXIL/WGSL` shader modules, audit fixed draw worklists for silent loss, and verify pixels and gestures across both hosts.

- **Phase 2b Single-Codebase Unification — Unified C++23 Unite MDC/Hermite/QEF/Relax-Prep Kernel & 1:1 Native `Frame.exe` Unite Parity (`2026 21 dec 05:40`, `coreSourceId = ecf99dcd7ce26004f0d387543941b8b995d38afb862034c8c1871c6d8099f0c8`, WASM `sha256-gTtAW4XVeD8kJE3BYOXelbR+nn4qv2eFebnGOKQ4Bg8=`):**
  - **Shared C++23 Hermite Dual Contouring, QR-QEF & Relax-Prep module (`native/src/geometry/unite_mdc.hpp`):** Moved the entire Unite worker MDC/Hermite/QEF/octree-clustering/manifold-repair/restore-detail/relax-prep stack into portable C++23 (`unite_mdc.hpp`, `unite_field.hpp`, `unite_kernel.{hpp,cpp}`) compiled into both `Frame.exe` and `wasm/frame-core.wasm` (exporting 20 additional `frame_wasm_unite_*` entry points in `native/wasm/{wasm_geometry_api.cpp,CMakeLists.txt,frame_wasm_loader.mjs}`): strict IEEE-754 `float` active-set bounded QR-QEF (`solve_qef_batch`), `HermiteStore`, `CellIndexMap`, `decodeOct24`, `prepare_hermite` (ambiguous-face pinch resolution, dual-contouring edge loops, `cos(44°)` feature classification), deterministic insertion-order `clusterOctreeMDC` (levels 1–3), `validateManifoldFast` / `repairTinyEdgesFast` / `repairDegenerateTrisFast`, `finish_hermite` (retry ladder + `refine_contour` + `finish_surface`), `volume_{begin,finish}_restore` + `volume_restore_tile`, and `prepare_relax` (vertex class/lock analysis + GPU sparse field packing).
  - **Thin WASM `frame-unite-worker` bridge in `index.html`:** Replaced the 78.7 KB JS `<script id="frame-unite-worker">` with a thin 20.2 KB WASM bridge (`78,712` → `20,209` B, `−58,503` B / `−74%`), deleting duplicate JS `SparseField`, `HermiteStore`, `qef*`, `prepareHermite`, `clusterOctreeMDC`, `repair*`, `validateManifoldFast`, `buildLocalRestoredSparse`, and `exportRelaxInput` — eliminating duplicate sparse volume storage in worker RAM while preserving the `fastMesh` reuse cache and WebGPU compute shaders (`frame-unite-{wgsl,filter,restore-wgsl,qef-wgsl,relax-wgsl}`).
  - **Native `Frame.exe` Unite 1:1 parity (`native/src/geometry/mesh_unite.{hpp,cpp}`, `native/src/scene/scene_evaluation.cpp`):** Replaced the divergent 1,043-line CPU SDF/QEF Unite implementation (which previously produced `31,720` EXE tris vs `744` PWA tris on paired cubes) and aligned `UniteParams::resolution` default (`64` → `512`, matching PWA `{resolution: 512, smoothing: 0, optimize: 0, fast: true}`). Native `computeMeshUnite` now scales meter inputs to canonical PWA millimeters (`×1000`, output `×0.001`), invokes shared `unite_kernel::prepare`, runs multi-threaded L2-cache-resident `8×8`-tiled directional solid rasterization (`small`/`large`/`scan`/`pack` exact port of `frame-unite-wgsl` with `std::nearbyintf` banker's rounding + `encodeOct24` + slabbed `volume_slab`/`volume_ingest_hermite`), evaluates Hermite MDC (`prepare_hermite` + parallel `solve_qef_batch` + `finish_hermite`) when `smoothing == 0` or exact C++23 port of `frame-unite-filter` (`seed`, `eikonal3`, separable slit-protected parabolic `blurX`/`blurY`/`blurZ` + `finish_filter`/`restoreDetail`) + `contour_volume`/`refine_contour`/`finish_surface`, and runs exact parallel C++23 port of `frame-unite-relax-wgsl` (`prepare_relax` + CSR adjacency + `relaxInit`/`relaxPrepare`/`relaxPropose`/`relaxProject`/`relaxValidateVerts`/`relaxValidateTris` with half-step backtracking & rollback) when `!fast`. Cleanly handles empty debris-only Unite results (`clearEntityError` + `clearGeneratedMesh`).
  - **Artifacts, size deltas & Unite parity measurements:** Bumped paired `frame-version` (`index.html`) and `VERSION` (`frame-sw.js`) to `2026 21 dec 05:40`; `index.html` shrunk `4,397,431` → `4,338,929` bytes (`−58,502` B / `−57.1` KB, `81,670` lines, `0` embedded WASM blobs), `wasm/frame-core.wasm` = `4,983,710` bytes, `Frame.exe` = `21,444,237` bytes (`base=15.65 MB + modules=5.79 MB = 21.44 MB`). Tightened `tests/runtime-pair.mjs` (4 Unite cases: cubes `744/744`, 3-level nested cavity+island, smoothed Quality spheres `5,368/5,368`, sub-cell debris `0/0`), added Phase 2b `SharedPwaCore` tests in `native/src/tests/main_tests.cpp`, and hardened `tests/wasm-web-accel.mjs` (fixed pre-existing `begin_surface`/`end_surface` handle leak + added 50× `begin_volume`/`volume_ingest_hermite`/`end_volume` 0-byte growth check & thin-worker assertion). 9-case PWA↔EXE hardware parity probe: cubes `res=32 fast=true` `744 == 744` (`1,516 ms` PWA vs `33.2 ms` EXE, `volDelta 1.09e-8`, `boundsDelta 0.000000 mm`); smooth spheres `res=48 s=8 opt=25 fast=false` `5,368 == 5,368` (`769 ms` vs `51.2 ms`, `volDelta 6.09e-8`, `boundsDelta 0.000000 mm`); sub-cell debris `0 == 0` (`125 ms` vs `1.9 ms`); Stock Car `res=512 fast=true` `333,684` PWA (`3,919 ms` WebGPU) vs `333,690` EXE (`3,776 ms` CPU, `volDelta 1.22e-9`, `boundsDelta 0.000061 mm`); Stock Car `res=512 s=50 opt=50 fast=false` `38,066` PWA (`2,186 ms`) vs `38,120` EXE (`3,722 ms`, `volDelta 6.96e-6`, `boundsDelta 0.000003 mm`). Remaining minor host-specific differences (`<= 0.14%` tris when `optimize > 0` or `step > 1`, volume deltas `<= 2.2e-5`, bounds deltas `<= 0.027 mm`) come solely from WebGPU `f32` FMA/rounding in `solveQefGPU`/`frame-unite-restore-wgsl` vs CPU strict `f32`/`double` `restoreDetail`.
  - **Verified (RTX 2080 Ti, DPR 1, hardware WebGPU + DX12):** `npm.cmd run build:pair` (PASS, promoted `Frame.exe` & `wasm/frame-core.wasm`, zero warnings in all new/modified C++ files on Clang & MSVC), `node tests/syntax.mjs` (16/16 PASS, `622 ms`), `npm.cmd run test:pair -- --artifacts-only` (PASS), `npm.cmd run test:pair -- --large-cloner` (PASS, 250,500-copy grid max delta `8.88e-16`, `Unite pair (cubes 744/744, cavity 260/302, smooth 5368/5368, dust 0/0)` + WASM `booleanOps +3` / `uniteOps +4`), `node tests/wasm-web-accel.mjs --verbose` (25/25 PASS, `40.9 MiB` / `0 B` growth over 50× all 9 kernels), `node tests/wasm-core-phase1.mjs` (12/12 PASS, `22,954 ms`), `node tests/boolean-unite-cpu.mjs` (6/6 PASS, `117 ms`), `node tests/boolean-unite-browser.mjs --headless` (208/208 PASS, `108,713 ms`), `node tests/web-sync-contract.mjs` (5/5 PASS with real `frame_tests.exe`), `frame_tests.exe` 7 suites (`925/925` PASS, `0` failures: `SharedPwaCore` 221/221 `1,963.9 ms`, `CadBooleanAndRetopology` 42/42 `17.7 ms`, `FullCoreGeneratorsTagsDocAndFrameAi` 29/29 `129.2 ms`, `Stage310FullCoreParity` 91/91 `239.0 ms`, `Wave6Cat7To9Parity` 234/234 `2,514.5 ms`, `QaParityAndRegressions` 63/63 `20,906.3 ms`, `Dx12Hardware500k` 245/245 `891.2 ms` at `1.195 ms` GPU / `98.2%` culled).
  - **Next concrete tasks (in order):**
    1. **Phase 3a — Unify remaining JS geometry & map kernels into C++23 / `frame-core.wasm`:** Port `frame-geometry-kernel` (`166.1 KB`: surface recognition, spline bevel, spline line-cut), `frame-normal-map-kernel` (`5.9 KB`), and remaining `frame-spline-kernel` (`176 KB`) / `frame-spline-worker` (`66.2 KB`) authoring helpers into portable C++23 (`native/src/core_sources.cmake`) + `wasm/frame-core.wasm`, wire PWA workers to WASM, and delete superseded duplicate JS bodies from `index.html`.
    2. **Phase 3b — Finish polygon `web_poly` & public API convergence:** Move remaining desktop-only polygon ops (`extrudeSelectedFaces`, `extrudeSelectedEdges`, `autoWeldSingleVertex`, `connectMeshes`, `duplicateSelectedFaces`) into shared `web_poly`; converge remaining `shared.native-legacy` diffs and selection/history/transform/HASH edge cases.
    3. **Phase 4 — Share more shader math & scene evaluation:** Expand shared `Slang → DXIL/WGSL` shader modules, audit fixed draw worklists for silent loss, and verify pixels and gestures across both hosts.

- **Phase 2 Single-Codebase Unification — Unified C++23 Unite Kernel & CSG/Planar Boolean Engine in `Frame.exe` + `wasm/frame-core.wasm` (`2026 21 dec 04:28`, `coreSourceId = f4f6bb0c52ebcb8788d20badbff85118ff8cc02609fc96dec3976ab979c303ee`, WASM `sha256-FE2qY2oN+nqKmZLT+4M4oHtHGjNQRZTqEkzFVKfvLVY=`):**
  - **Shared C++23 Unite kernel (`frame::unite_kernel`) & retirement of final embedded WASM blob:** Moved `tools/unite-*` into `native/src/geometry/unite_{kernel.{hpp,cpp},surface.hpp,contour.hpp,field.hpp,regions.hpp,quality.hpp}`, registered `unite_kernel.cpp` in `native/src/core_sources.cmake`, exported all 20 `frame_wasm_unite_*` functions in `native/wasm/wasm_geometry_api.cpp` / `native/wasm/CMakeLists.txt` (`GEOM_EXPORTS`) / `native/wasm/frame_wasm_loader.mjs` (`uniteKernel()`), deleted the 209 KB `<script id="frame-unite-wasm">` blob from `index.html` (**`0`** embedded `AGFzbQE` blobs remain in `index.html`), and removed obsolete `tools/build-unite.mjs`, `tools/unite-*`, and `tools/vendor/earcut/`.
  - **Shared C++23 3D CSG & 2D Planar Spline Boolean engine (`frame::cad::boolean_kernel`):** Ported the authoritative `frame-boolean-worker` 3D CSG and 2D Planar Spline Boolean engine (`frame-wasm-r6`) into `native/src/geometry/boolean_{kernel.{hpp,cpp},kernel_internal.hpp,csg.cpp,planar.cpp}` and exported 14 WASM C-ABI entry points (`frame_wasm_boolean_{prepare_operand,begin,session_header,session_free,finish,result_header,result_free,planar,float_check,display_edges,triangulate_pslg,ray_vote_batch,ray_leaves_check,topo_check}`) in `native/wasm/wasm_boolean_api.cpp`, `native/wasm/frame_wasm_abi.hpp`, `native/wasm/CMakeLists.txt`, and `native/wasm/frame_wasm_loader.mjs` — preserving true 2-worker parallel operand preparation via serialized `"FBPM"` blobs, hybrid WebGPU 1-bit/tri pair-grid filtering, lazy coplanar resolution, unbounded `>255` material IDs, exact Float32 defect non-regression with inherited-defect tracking, and exact Float32 Isoparms display edges. Replaced `<script id="frame-boolean-worker">` in `index.html` with a thin `15,772`-byte WASM bridge (`239,517` → `15,772` B, `−93.4%`), recorded `booleanOps` & `uniteOps` stats, and upgraded worker WASI `clock_time_get` to sub-ms `performance.now()`.
  - **Native `Frame.exe` CSG Boolean & crease-normal parity:** Replaced ~1,580 lines of duplicate Native CSG in `native/src/geometry/mesh_boolean.{hpp,cpp}` with a unified adapter delegating `computeMeshBoolean` and multi-part `computeMeshBooleanParts` to `boolean_kernel::evaluateBoolean3D`; updated `native/src/scene/scene_evaluation.cpp` to pass each Boolean branch's parts directly to `computeMeshBooleanParts` (matching PWA `resolveOperandParts` unioning of overlapping sub-parts instead of pre-flattening via `connectMeshes`); fixed `CanonicalMesh::computeCreaseNormals` (`native/src/geometry/canonical_mesh.cpp`) to group coincident positions by exact normalized Float32 bits (matching PWA `index.html`) instead of `llround(d * 1e6)` quantization, preventing meter-scale Boolean seam vertices from collapsing into non-manifold edges on `boolean-meltus8.hash` `Coupling`.
  - **Artifacts & size deltas:** Bumped paired `frame-version` (`index.html`) and `VERSION` (`frame-sw.js`) to `2026 21 dec 04:28`; `index.html` shrunk `4,828,228` → `4,397,431` bytes (`−430,797` B / `−420.7` KB, `0` embedded WASM blobs), `wasm/frame-core.wasm` = `4,906,483` bytes, `Frame.exe` = `21,215,889` bytes (`base=15.43 MB + modules=5.78 MB = 21.21 MB`). Updated tests (`tests/boolean-unite-cpu.mjs`, `tests/animation-morph-cpu.mjs`, `tests/boolean-unite-browser.mjs`, `tests/wasm-web-accel.mjs`, `tests/wasm-core-phase1.mjs`, `tests/runtime-pair.mjs`, `tests/web-sync-contract.mjs`, `tests/README.md`, `native/src/tests/main_tests.cpp`).
  - **Verified (RTX 2080 Ti, DPR 1, hardware WebGPU + DX12):** `npm.cmd run build:pair` (PASS, promoted `Frame.exe` & `wasm/frame-core.wasm`, zero warnings in all new C++ files on Clang & MSVC), `npm.cmd run test:pair -- --artifacts-only` (PASS), `npm.cmd run test:pair -- --large-cloner` (PASS, 250,500-copy grid max delta `8.88e-16`, exact PWA↔EXE Boolean triangle parity `42/44/30` tris with bounds `<0.01 mm`, Unite pair + WASM `booleanOps +3` / `uniteOps +1`, offline HTML Player `12` placements / `6` `splineSamples`), `node tests/syntax.mjs` (16/16 PASS, `672 ms`), `node tests/web-sync-contract.mjs` (5/5 PASS with real `frame_tests.exe`), `node tests/boolean-unite-cpu.mjs` (6/6 PASS, `114 ms`), `node tests/animation-morph-cpu.mjs` (95/95 PASS, `10,050 ms`), `node tests/wasm-core-phase1.mjs` (12/12 PASS, `24,450 ms`, sphere CSG `1,216+1,216 → 1,902` tris in `7.64 ms`, `0 B` growth over 50× Boolean), `node tests/wasm-web-accel.mjs` (25/25 PASS, `7,546 ms`, `40.9 MiB` / `0 B` growth over 50× all 9 kernels), `node tests/boolean-unite-browser.mjs --headless` (208/208 PASS, `181,472 ms`, incl. 786k-tri `engineeringChecks`, `booleanGpuGridChecks`, `booleanIsoparmsChecks`, `booleanThreadingChecks`, `booleanPatchFeedbackChecks` on `boolean-meltus8.hash`, `regionKernelChecks`, `surfaceControls`), `node tests/replicas-instances-browser.mjs --headless` (335/335 PASS, `62,628 ms`), `frame_tests.exe` 7 suites (`399,503/399,503` PASS, `0` failures: `QaParityAndRegressions` 63/63 `22,470.4 ms` incl. watertight `Coupling` on `boolean-meltus8.hash`, `SharedPwaCore` 217/217 `1,913.7 ms`, `CadBooleanAndRetopology` 42/42 `18.8 ms`, `FullCoreGeneratorsTagsDocAndFrameAi` 29/29 `141.7 ms`, `Stage310FullCoreParity` 91/91 `324.2 ms`, `RealWebCoreHashFixtures` 398,796/398,796 `23,488.1 ms`, `Dx12Hardware500k` 245/245 `920.7 ms` at `1.202 ms` GPU / `98.2%` culled).
  - **Next concrete tasks (in order):**
    1. **Phase 2b — Native `Frame.exe` Unite 1:1 Parity (`mesh_unite.cpp` → `frame::unite_kernel`):** Replace the separate CPU SDF/QEF implementation in `native/src/geometry/mesh_unite.cpp` with the shared `frame::unite_kernel` pipeline (directional solid rasterization, sparse volume filtering, adaptive contouring, region/QEM refinement — plus DX12 compute parity for Hermite/QEF/relaxation where applicable) so PWA and `Frame.exe` match 1:1 in Unite triangle counts, topology, cavities, sub-cell debris removal, and bounds (`tests/runtime-pair.mjs` tightened Unite check + `frame_tests.exe`).
    2. **Phase 3 — Remaining JS Kernels, `web_poly` Ops & Shader/API Convergence:** Move `frame-geometry-kernel` (`166.1 KB`: surface recognition, spline bevel, spline line-cut), `frame-normal-map-kernel` (`5.9 KB`), and remaining `frame-spline-kernel`/`frame-spline-worker` authoring helpers from `index.html` into shared C++23 (`native/src/core_sources.cmake`) + `wasm/frame-core.wasm`; move remaining desktop-only polygon ops (`extrudeSelectedFaces`, `extrudeSelectedEdges`, `autoWeldSingleVertex`, `connectMeshes`, `duplicateSelectedFaces`) into shared `web_poly`; converge remaining `shared.native-legacy` diffs and expand shared `Slang → DXIL/WGSL` shader math.
    3. **Release verification:** After promoting paired binaries (`npm run build:pair`) and confirming GitHub Pages byte-for-byte SHA-256 parity, also verify live `diagnostics.frame.coreSourceId` on `https://mozg4d.github.io/frame/`.

- **Phase 1 Single-Codebase Unification — Text Spline & 591-Glyph Font in WASM, DIN/ISO Hardware Catalogue & Car Presets from C++23, SIMD128 Affine Kernel in `frame-core.wasm`, Single-Node Native `StockAsset` (Paint+Seams Parity) & Unified UI SVG Icons (`2026 21 dec 03:25`, `coreSourceId = bad833cc49b742130a61202b6b26c28243bcbeece64e67cc3b6b2984208b41e5`, WASM `sha256-9hZIXcUYrYH7lMmxJpD4bdoeIEWdF7uw13AQvr+ENMQ=`):**
  - **Text spline & 591-glyph font unified in C++23 / `frame-core.wasm`:** Added `ProfileKind::Text = 7`, `EmbeddedFontCache`, `embeddedFontInfo()`, `serializeEmbeddedFontControlBytes()`, and exact multiline-centered layout + cubic bbox shifting in `native/src/geometry/spline_primitives.{hpp,cpp}` and `native/src/geometry/frame_parametric.cpp`; exported `_frame_wasm_spline_font_control_bytes` and extended `_frame_wasm_spline_primitive` for `kind == 7` (`native/wasm/wasm_web_accel_api.cpp`, `native/wasm/CMakeLists.txt`, `native/wasm/frame_wasm_loader.mjs`); deleted the 98,420-byte embedded `<script id="frame-spline-font">` base64 blob and legacy `decodeTextFont` / `cachedText` / `loadFont` from `index.html`; fixed `\n`/`\r`/`\t`/`\"`/`\\` unescaping in `extractJsonStringField` (`native/src/editor/frame_ai_values.cpp`).
  - **Authoritative DIN/ISO hardware catalogue & Car paint presets from C++23:** Exposed `parametric::carPaintPresets()` and `parametric::hardwareCatalogueJson()` in `native/src/geometry/frame_parametric.{hpp,cpp}` and exported `_frame_wasm_hardware_catalog_json` / `_frame_wasm_hardware_auto_name` in `frame-core.wasm`; removed 418 lines of duplicate DIN/ISO tables from `index.html` (`frame-spline-kernel`), wired lazy `hwCat()` + `FrameWasmCore.init()` hydration of `boltLabels`, `carPaintPresets`, and `definitions.{nut,washer,bolt,car}`, wired `hardwareName(n)` to WASM `hardwareAutoName`, and replaced all 4 duplicated `kCarPresets[10]` arrays in `native/src/ui/editor_ui_frame.cpp` and `native/src/ui/editor_ui_windows.cpp`.
  - **SIMD128 affine transform kernel moved into `frame-core.wasm`:** Added `#include <wasm_simd128.h>` and `_frame_wasm_affine_transform` (`wasm_f64x2_*` under `-ffp-contract=off`, Float64 & Float32 output + `destinationOffset`, bit-exact vs scalar JS) in `native/wasm/wasm_web_accel_api.cpp`; wired `createWasmAffineTransform` + `init-wasm` module handoff into `frame-boolean-worker` and `FrameWasmCore.affineTransform` in `index.html` & `frame_wasm_loader.mjs`; removed `FrameAffineSIMD()` and the dead `stl-simd` base64 blob from `index.html` (leaving only `frame-unite-wasm` as the single embedded `AGFzbQE` blob) and deleted `tools/stl-simd.c` & `tools/build-simd.mjs`.
  - **Single-node Native `StockAsset` & Car Paint+Seams parity:** Added `hash::resolveStockAssetRelPath` and `hash::loadStockAssetCombinedMesh` (`native/src/io/hash_codec.{hpp,cpp}`) and authored car finish fields on `StockAssetParams` (`native/src/scene/scene_store.hpp`); unified `spawnStockAsset`/`reloadStockAsset` (`native/src/app_frame/main.cpp`), `stock.create`/`applyCanonicalParamsJson` (`native/src/editor/frame_ai_tools.cpp`), and `importHashToScene` (`hash_codec.cpp`) to own a single `EntityKind::StockAsset` node with combined `CanonicalMesh`, `materialTags`, and `librarySlots` (retaining legacy child-hierarchy migration/fallback); updated `SceneStore::applyStockCarColorPreset` (`native/src/scene/scene_properties.cpp`) to read `parametric::carPaintPresets()` and update BOTH body `Paint` and `Seams` (proportional luminance + exact authored `"blue"` restoration) in one Undo step.
  - **Single-source UI SVG icons & palette:** Created `tools/ui-icons.json` and `tools/sync-ui-icons.mjs` (`--write` / `--check`) syncing `frameObjectPalette` and all 109 UI SVG icons across `index.html` (74 icons), `native/src/ui/svg_icons.hpp` (109 icons), and verifying all 11 `plugins/*/icon.svg` files; enforced zero-drift in `tests/web-sync-contract.mjs`.
  - **Artifacts & size deltas:** Bumped paired `frame-version` (`index.html`) and `VERSION` (`frame-sw.js`) to `2026 21 dec 03:25`; `index.html` shrunk `4,951,976` → `4,828,228` bytes (`−123,748` B / `−120.8` KB), `Frame.exe` shrunk `20,903,405` → `20,847,710` bytes (`−55,695` B), `wasm/frame-core.wasm` = `4,307,650` bytes. Updated docs (`tests/README.md`, `tools/README.md`) and regressions (`tests/spline-surfaces-cpu.mjs`, `tests/plugins-core-cpu.mjs`, `tests/wasm-web-accel.mjs`, `tests/runtime-pair.mjs`, `tests/web-sync-contract.mjs`, `native/src/tests/main_tests.cpp`).
  - **Verified (RTX 2080 Ti, DPR 1, hardware WebGPU + DX12):** `npm.cmd run build:pair` (PASS, promoted `Frame.exe` & `wasm/frame-core.wasm`, incl. `text-multiline` `"Frame\nТекст 42"` 131 verts / 131 segs `maxDelta = 4.88e-11 mm`), `node tests/syntax.mjs` (16/16 PASS, `722 ms`), `node tools/sync-ui-icons.mjs --check` (109 C++ / 74 HTML / 11 plugin SVGs PASS), `node tests/web-sync-contract.mjs` (5/5 PASS with real `frame_tests.exe`), `npm.cmd run test:pair -- --artifacts-only` (PASS), `npm.cmd run test:pair -- --large-cloner` (PASS, 250,500-copy grid max delta `8.88e-16`), `node tests/wasm-web-accel.mjs --verbose` (24/24 subsystems PASS, `40.9 MiB` / `0 B` growth, `SIMD128 Affine Transform (50k v)` JS `0.46 ms` vs WASM `0.27 ms` `1.71×`, font control bytes SHA-256 `98b4b25d...`, 68 bolt sizes / 1,337 lengths), `node tests/spline-surfaces-cpu.mjs` (859/859 PASS, `1,247 ms`), `node tests/plugins-core-cpu.mjs` (194/194 PASS, `2,066 ms`), `node tests/scene-control-ai-cpu.mjs` (711/711 PASS, `8,539 ms`), `node tests/spline-surfaces-browser.mjs --headless --only=hardwareCatalogue` (232/232 PASS, `13,110 ms`), `node tests/boolean-unite-browser.mjs --headless` (208/208 PASS, `155,838 ms`), `frame_tests.exe` 9 suites (`1,162/1,162` PASS, `0` failures: `SharedPwaCore` 208/208 `1,741.2 ms`, `CoreSceneHistoryGeneratorsAndCommands` 78/78 `2.3 ms`, `QaParityAndRegressions` 63/63 `621.8 ms`, `Wave4GizmoInputMenusParity` 108/108 `3.2 ms`, `Wave4QaParity` 48/48 `217.7 ms`, `Wave5UiIconsMaterialParity` 51/51 `96.4 ms`, `Wave6Cat4To6Parity` 127/127 `516.3 ms`, `Wave6Cat7To9Parity` 234/234 `3,009.8 ms`, `Dx12Hardware500k` 245/245 `942.7 ms` at `1.204 ms` GPU / `98.2%` culled).
  - **Next concrete task:** Phase 2 single-codebase unification — unify CSG Boolean (`_frame_wasm_boolean`) and Unite (`_frame_wasm_unite`, retiring the final embedded `frame-unite-wasm` blob) into `frame-core.wasm`.

- **Library Hardware & Stock Asset Parity, Native Realtime Zoom→Orbit Stability, Scroll-on-Label & Vertex-Mode Front-Object Picking (`2026 21 dec 02:45`, `coreSourceId = 38905dda15ceda82555e097c37946f9c4d6245938ff89beb181f5f42e9c8451d`, WASM `sha256-HsyFBWPh5uNmtOMP0OlTrCMOdZisko7cQfaX4rPUXxA=`):**
  - **100% Library Hardware & Stock File Parity:** Aligned `T-slot slide` fallback/default size (`"8/M6"` → `"5/M3"`) and `tswivel` fallback (`"6/M3"`) in `native/src/geometry/frame_parametric.cpp` with `index.html`; evaluated CPU `generateParamSolid` and `scene_evaluation.cpp` `evalPatch` fallback in millimetre scale (`coordScale = 1000.0`) before rescaling output positions to metres so CPU evaluation matches GPU FastPatch tolerances; clamped and auto-named `nut`/`washer`/`bolt` in `native/src/editor/command_bus.cpp` (`param.createSolid`) and `native/src/editor/frame_ai_tools.cpp` (`applyCanonicalParamsJson`) to match HTML defaults (`"regular M6"`, `"DIN 125 M6"`, `"DIN 912 M6*20"`, `"T-slot slide 5/M3"`). Fixed `index.html` SPL1 `.hash` deserializer so dynamic hardware sizes (`M2`, `M2.5`, `M20`, `M24`, `T-slot slide` `5/M3..10/M8`, `ST2.2..ST6.3`) are preserved instead of dropped against the static 8-entry `hardware.size` table. Added `CONFIGURE_DEPENDS` globs for `../models/*.hash` and `../textures/*` to `frame_bundle.bin` in `native/CMakeLists.txt` so `Frame.exe` always embeds the exact same stock files on disk as `index.html`; added `hash::setFallbackAssetRoots` (`native/src/io/hash_codec.{hpp,cpp}`, `main.cpp`), aligned human stock defaults (`"male"`, `"man"`/`"woman"`, `"stand"`/`"sit"`/`"walk"`), and removed all 3 stale hardcoded `"c:/Framge_gimini"` paths.
  - **Native Realtime Zoom → Orbit Camera Jump Fix:** Cleared accumulated `mouseDeltaX`/`mouseDeltaY` on button/touch press in `native/src/gpu/win32_window.cpp` so pre-press cursor travel cannot leak into frame-1 orbit during slow DXR frames; lowered `beginOrbitDrag` and pan depth clamps from `0.05` m to `1e-4` m (`0.1 mm`) in `native/src/scene/viewport_camera.{hpp,cpp}` and `native/src/app_frame/main.cpp`; added exact Float64 `ViewportCamera::basisFloat64` for Look-Through camera sync; snapshotted exact VisBuf camera pose (`visBufCamPosWorld`, `visBufViewCameraRel`, `visBufViewProjCameraRel`, `visBufInvViewProjCameraRel`) on `ViewportTargets` (`native/src/render/visbuf_renderer.{hpp,cpp}`) for `pickPixelSync` and `resolvePanePick`; picked orbit anchors at `in.pressStartX, in.pressStartY`; invalidated/re-anchored `orbitAnchor` after right-drag and wheel zoom (main & detached windows) and synced Look-Through camera on wheel zoom.
  - **Scroll on Attribute Name/Label (Native + HTML):** Added `kActParamHwTypeLab`/`kActParamHwSizeLab`/`kActParamBoltLenLab`/`kActStockCarPresetLab` (`native/src/ui/editor_ui_internal.hpp`) and unified wheel handling in `native/src/ui/editor_ui_frame.cpp` across `kActNumEditBase`, `kActNumScrubBase` (all attribute/triple/Material/Camera/Timeline/HUD labels), `kActHslBarBase..+3`, and `resolveWheelEnumAct` (both cycle buttons and wrapped `flexGrow=1` labels), with `blocksViewportInput = true` on H/S/L labels; hardened `.me-plab` child detection in `index.html` `numericAt(e)`.
  - **Vertex-Mode Front-Object Picking (Native + HTML):** Added `allowCycle` to `ClickStackPicker::resolveClick` (`native/src/editor/selection_tools.{hpp,cpp}`), restricting stack cycling in `native/src/app_frame/main.cpp` (main & detached) strictly to `Object` mode on wireframe/isoparms or transparent targets so opaque/component-mode clicks never alternate behind the clicked object; added foreign-surface depth occlusion in `native/src/app_frame/viewport_picking.cpp` (`pickMeshComponentScreen`) and on `pickSplineControl` in `main.cpp`, and allowed component-mode object switching to any visible entity kind (not just `EntityKind::Mesh`). In `index.html`, added GPU ray solid-occlusion rejection on `hitSpline` in `selectElementNow` and `bestDepth` tie-breaking on curve segments in `hitSpline`.
  - **Version, Artifacts & Tests:** Bumped `frame-version` in `index.html` and `VERSION` in `frame-sw.js` to `2026 21 dec 02:45`; promoted `wasm/frame-core.wasm` (`4,112,581` bytes) and `Frame.exe` (`20,903,405` bytes: `base=15.11 MB + modules=5.80 MB = 20.90 MB`). Added Native regressions in `native/src/tests/main_tests.cpp` (`SharedPwaCore` block 6: T-slot `"5/M3"`, hardware auto-names, `<10 mm` orbit zero-jump + `basisFloat64`, `ClickStackPicker(allowCycle=false)`; `Dx12Hardware500k`: mouse wheel over numeric & enum attribute labels).
  - **Verified (RTX 2080 Ti, DPR 1, hardware WebGPU + DX12):** `npm.cmd run build:pair` (PASS, incl. `runtime-pair.mjs` + promoted `Frame.exe` & `wasm/frame-core.wasm`), `node tests/syntax.mjs` (16/16 PASS, `627 ms`), `node tests/web-sync-contract.mjs` (4/4 PASS), `npm.cmd run test:pair -- --artifacts-only` (PASS), `node tests/wasm-web-accel.mjs` (23/23 PASS, `6,986 ms`), `node tests/spline-surfaces-cpu.mjs` (862/862 PASS, `1,455 ms`), `node tests/viewport-gizmo-cpu.mjs` (276/276 PASS, `1,805 ms`), `node tests/viewport-gizmo-browser.mjs --headless --only=selectionBoundsFlashBrowser,interaction,workflowDetails` (103/103 PASS, `16,835 ms`), `frame_tests.exe` all 7 suites (`784/784` PASS, `0` failures: `SharedPwaCore` 194/194 `1,902.7 ms`, `Dx12Hardware500k` 245/245 `884.6 ms` at `1.202 ms` GPU / `98.2%` culled, `Stage2MaterialsAndGpuRmfSplinePatch` 22/22 `862.1 ms` with `unique-patches.hash` in `8.166 ms`, `Stage3DxrPathTracerAndStreamline` 25/25 `4,741.6 ms`, `QaParityAndRegressions` 63/63 `643.6 ms`, `Wave4GizmoInputMenusParity` 108/108 `3.2 ms`, `Wave6Cat4To6Parity` 127/127 `470.4 ms`). Paired WebGPU + DX12 hardware probe verified: all 7 nut types + `DIN 125`/`DIN 9021`/`DIN 127A` (`maxOrd <= 0.000002 mm`, `100%` winding & vertex match, identical default names incl. `"T-slot slide 5/M3"`), `DIN 6797J` (`368/368` tris, `vol 34.0700 == 34.0700`, `1,104/1,104` vertices), bolts `DIN 912`/`ISO 7380-1`/`DIN 7982 C-H` (`100%` winding & vertex match), Native→Web `.hash` roundtrip preserving `T-slot slide 8/M6`, `M2`, `ST4.2` (`430/430` tris, `100%` winding match), `c:\melttus\meltus8.hash` all `24/24` hardware objects present, HTML label wheel scroll (`"size x"` `100->110`, Nut `"size"` `M6->M8`, `"Roughness"` `50->51`, `"H"` `0->1`), and HTML Vertex-mode front-object clicking over an exact-pixel occluded background spline vertex (`5/5`) and occluded rear editable mesh (`5/5`).

- **Unified C++23 Parametric Solids, Material Tag/Precedence Parity, Planar/Meshlet Isoparms & Zero-Bias Geometric Line Occlusion (`2026 21 dec 01:30`, `coreSourceId = f5d9f88ab86b542f2dbd327f93c8c785b74856f4427c400b0cc7d00c3aceda4d`, WASM `sha256-6G2irlShojJXz4owTLD20C9KSNV/j524kUd/4SIjfmU=`):**
  - **Single-codebase C++23 `ParamSolid` unification (EXE + WASM + PWA):** Replaced divergent Native direct-mesh solid builders (`native/src/geometry/frame_parametric.{hpp,cpp}`) and duplicate JS solid cage builders (`index.html`, −434 net lines) with one portable C++23 `buildParamSolidCageUnified` covering all 8 `ParamSolid` types (`Cube`, `Cylinder`, `Tube`, `Sphere`, `Capsule` via Lathe, all 9 `Nut` kinds, all 4 `Washer` standards, all 8 `Bolt` standards), compiled into both `Frame.exe` and `wasm/frame-core.wasm` (`_frame_wasm_param_solid_cage` returning `SGO1` in `native/wasm/wasm_web_accel_api.cpp`, `native/wasm/CMakeLists.txt`, `native/wasm/frame_wasm_loader.mjs`, wired in `index.html`). Fixed `Capsule` custom total height and `approxAngleDeg` `[1, 180]` clamping, populated `cell.hasPlanar`/`cell.planar` in `native/src/geometry/cage_resolver.cpp`, scaled cages into mm before `resolveSplineCells` in `native/src/geometry/rmf_ribbon_plan.cpp`, evaluated `EntityKind::ParamSolid` in `native/src/scene/scene_evaluation.cpp` via `generateParamSolidCage` → `evalPatch(..., Cad)`, preserved authored identity `K::pivot` on `Extrude` via `EntityCreateDesc::hasExplicitPivot` (`native/src/io/hash_codec.cpp`, `native/src/scene/scene_store.{hpp,cpp}`), and locked full LOD + `syncReplicas()` during `saveSTL` in `index.html`.
  - **Multi-source `SplinePatch` unification:** Updated `EntityKind::SplinePatch` evaluation in `native/src/scene/scene_evaluation.cpp` to resolve each child spline cage independently in mm, merge via `spline_generators::mergeSplineCages`, flatten `sourceCells` with `segOffset`, and evaluate once via `evalPatch` (matching `index.html` instead of separate per-child evaluation + `connectMeshes`), fixing face-masked material index shifts (e.g., `JST` in `meltus8.hash`: `106/128` mismatched face indices → **`0/128`**, `maxTriCentroidDelta = 0.0000086 mm`).
  - **Isoparms wireframe & meshlet edge-flag fixes:** Added `ExtrusionPlan::isCornerVertex` and `DirectExtrusionSurface::triEdgeFlags` (`native/src/geometry/spline_generators.{hpp,cpp}`) so direct planar extrusions emit exact 3-bit isoparm edge masks (`CanonicalMesh::triEdgeFlags`) instead of falling back to full triangle wireframe. Fixed swapped `rot == 1u` vs `rot == 2u` `triEdgeFlags` bit rotations in `buildMeshlets` (`native/src/geometry/canonical_mesh.cpp`), eliminating stray triangle diagonals on meshlet-rotated triangles in `SolidIsoparms`.
  - **Zero Z-bias geometric isoparm occlusion:** Replaced depth-bias comparison in `native/shaders/line_overlay.slang` (`psMeshEdgeLines`) with an exact DX12 port of `index.html` `NATIVE_LINE_VISIBILITY`: per-vertex camera-relative positions (`POSREL`), edge endpoint vertex indices (`EDGEV`), `visBuf` incident check with coplanar fan tolerance, camera-relative occluding triangle plane-side certification (`lineForeignVisible`, supporting both Perspective `camSide = d` and Orthographic `camSide = dot(N, gFrame.viewCameraRel[2].xyz)`), `contactVisible`, and 4-neighbor silhouette check.
  - **Material tag deduplication & instance precedence parity:** Added canonical `SceneStore::collectEntityMaterialChips` and `isUnmaskedMaterialTag` (`native/src/scene/scene_store.hpp`, `native/src/scene/scene_properties.cpp`), wired across `native/src/ui/editor_ui_frame.cpp`, `native/src/editor/frame_ai_tools.cpp`, and `native/src/editor/frame_ai_materials.cpp`, and synchronized `materialIds_` + `materialTags_` across Undo/Redo. Added `EvaluatedOccurrence::overrideMeshMaterialMasks`, GPU-only bit 5 `kGpuInstanceOverrideMeshMats`, and `applyGeneratorMaterialPrecedence` (`own → source → parent`) for `Instance`, `Symmetry`, and `Cloner` (`native/src/scene/scene_instances.cpp`), gating per-triangle `triMatSlot` / `matTableCount` / `cachedMeshMatKind_` lookups in `native/shaders/{common,visbuf_shade,visbuf_mesh,dxr_pathtrace,cull_instances}.slang` and `native/src/render/visbuf_renderer.cpp`.
  - **Version & tests:** Bumped `frame-version` in `index.html` and `VERSION` in `frame-sw.js` to `2026 21 dec 01:30`; rebuilt and promoted `wasm/frame-core.wasm` (`4,111,068` bytes) and `Frame.exe` (`base=15.09 MB + modules=5.80 MB = 20.89 MB`). Added 5 regression blocks in `SharedPwaCore` (planar circle extrude `triEdgeFlags`, material tag dedup + Undo/Redo, Instance `own → source → parent` + GPU bit 5, explicit `Extrude` identity pivot preservation, all 8 unified `ParamSolid` cages + `triEdgeFlags`) and a hardware DX12 `ThinPlate` (`1.5 mm @ 2.5 m`) `SolidIsoparms` zero bleed-through test in both Perspective and Orthographic (`FullCoreDx12Sync009OrganicIsoparmsAndGlass`) in `native/src/tests/main_tests.cpp`.
  - **Verified (RTX 2080 Ti, DPR 1, hardware WebGPU + DX12):** `npm.cmd run build:pair` (PASS, promoted `Frame.exe` & `wasm/frame-core.wasm`), `node tests/syntax.mjs` (16/16 PASS, `738 ms`), `node tests/web-sync-contract.mjs` (4/4 PASS), `npm.cmd run test:pair -- --artifacts-only` (PASS), `node tests/spline-surfaces-cpu.mjs` (862/862 PASS, `1,862 ms`), `node tests/wasm-web-accel.mjs --verbose` (23/23 PASS, `40.9 MiB` / `0 B` growth), `node tests/replicas-instances-browser.mjs --headless --only=instanceFiles,symmetrySelection` (190/190 PASS, `37,905 ms`), `node tests/camera-lines-browser.mjs --headless --only=viewLive` (30/30 PASS, `16,648 ms`), `node tests/spline-surfaces-browser.mjs --headless` (3,374/3,374 PASS, `178,591 ms`), `frame_tests.exe` all 8 suites (0 failures: `SharedPwaCore` 189/189, `FullCoreDx12Sync009OrganicIsoparmsAndGlass` 13/13 with `ThinPlate persp bleed=0 totalCyan=460 | ortho bleed=0 totalCyan=684`, `Stage38CoreCompleteness` 47/47, `CadBooleanAndRetopology` 42/42, `QaParityAndRegressions` 63/63, `Stage2MaterialsAndGpuRmfSplinePatch` 22/22, `Stage3DxrPathTracerAndStreamline` 25/25, `Dx12Hardware500k` 245/245 at `1.212 ms` GPU / `98.2%` culled). Verified read-only on `c:\melttus\meltus8.hash`: `0/302` occurrence transform/AABB mismatches (`<= 0.05 mm`, `<= 1e-3 rad`), material tag parity `160 == 160` (`0` diffs across 354 inspected objects), `Head plate` `676 == 676` verts / `1,380 == 1,380` tris (`maxW2N = 0.000092 mm`), `JST` `128 == 128` tris with `0/128` face-order diffs (`maxTriCentroidDelta = 0.0000086 mm`), and visual side-by-side belt colors + hardware orientation parity.

## December 20, 2026

- PWA geometry is the reference. For CAD cages with source cells and no custom patch UVs, the desktop runs the PWA topology planner through the existing private QuickJS context. `cmake/pack_cage.py` packages the same code that chooses subdivisions, angular knots, aliases, triangles and cell ranges. `cmake/pack_patch.py` adapts the PWA WGSL for revolution, sweep, grid grading and exact edge evaluation to the DX12 Slang bindings. Both interactive and AI edits use the DX12 compute queue. Organic, other cage paths, shading, input and GPU scheduling still have host-specific implementations.
- `npm run test:pair` now checks the full-detail meshes as well as the cages. It compares triangle counts, bounds, signed volume about the origin and every ordered triangle coordinate exported to binary STL (0.001 mm tolerance). The CPU-only bridge cannot certify the GPU result. The source ID includes the patch translation step and Slang entry point. The embedded shell check covers the WGSL and planner source.
- Grid and radial placements, open/closed spline index ranges, interpolation and tangent frames use shared C++ in the EXE and WASM. The interactive editors take their spline samples from the PWA kernel, including per-segment approximation. The standalone WASM file converter has no host kernel and retains its own curve sampling. A polygon without an authored pivot uses the center of its local bounds. The native evaluator reuses family templates, checks generator cycles and no longer truncates at 250,000 placements or eight hierarchy levels. Counts must fit the host's address space, instance IDs and available memory. Surface sampling still uses host-specific geometry and precision. Native mesh export and external file loading reject incomplete expansions so they cannot silently omit an oversized generator.
- `npm run test:pair -- --large-cloner` also builds 250,500 placements with an off-center source. It compares matrices on both sides of the former cutoff and at each end. `diagnostics.replicas` accepts a zero-based `offset` and a page `limit` up to 1,000. The page size only bounds a diagnostic response. The default paired check also compares object distributions on a circle, helix, square and triangle mesh.
- DX12 marquee storage grows with the instance count and selection area. `Dx12Hardware500k` verifies 20,000 distinct visible hits above slot 1,048,576 and reports CPU submission and GPU times. The Hi-Z retest queue draws conservatively on overflow. GPU resource and per-pass meshlet budgets still apply.
- **CAD evaluation stability, realtime DXR performance & inside-volume isoparm occlusion (`2026 20 dec 23:55`, `coreSourceId = 8e72b70b193182766e4a35b88b0f3cf099afff0707fae3f3e9dcfc6ea9a541ab`, WASM `sha256-ymBU9l0Ftk5dPmTczKsEOHyLn/axvyo0Tfv6x6tF8tY=`):**
  - **Realtime render lag fix (Fix 1):** Added `SceneStore::updateLocalSphere` (`native/src/scene/scene_store.{hpp,cpp}`) so `updateDeformedMeshesFast` (`native/src/app_frame/main.cpp`) updates bounding spheres without unconditionally bumping `structureRevision_` (which caused an infinite per-frame full CAD/Boolean rebuild, BLAS refit, TLAS rebuild, and DXR accumulation reset loop at 1 spp). Split `transformOnlyCsgDirty` from `genOrStructDirty` in `SceneStore::evaluateCadGenerators` (`native/src/scene/scene_evaluation.cpp`), removed `Boolean`/`Unite` from `setLocalTransform`'s `affectsCad` check, added per-Boolean/Unite operand signature caching (`lastCsgEvalCache_`) and Pass 3/4 gating, added `SceneStore::restoreSplinePatchFullLod()` to keep full tessellation locked during active/offscreen DXR realtime rendering, skipped redundant post-tool hierarchy/CAD evaluation for read-only Scene Control tools in `onScToolExecuted`, and added per-triangle AABB culling plus `bestD2 <= 0.0` early exit in `measure.gap` (`native/src/editor/frame_ai_views.cpp`).
  - **Inside-volume isoparm occlusion fix (Fix 2):** Disabled closed-solid normal-cone and mesh-shader backface culling in `VisBufRenderer::renderViewport` (`native/src/render/visbuf_renderer.cpp`) and `visbuf_mesh.slang` when `skipShadingAndBlit` is active (DXR Render modes) via `cullPush.lodFlags` bit `32u` and `VisMeshPushConstants::pad` bit `8u`, keeping `visBuf`/`depthBuf` two-sided 1:1 with DXR `RAY_FLAG_NONE` primary rays (while preserving `Solid*` closed-solid backface culling), and added a `ptDepth >= 0.9999f && depthRevZ < 0.995f` near-plane guard in `dxr_resolve.slang` (`csPtResolveOverlay`).
  - **Tests & verification (RTX 2080 Ti, DX12 + WASM):** Added regressions in `native/src/tests/main_tests.cpp` (`CadBooleanAndRetopology`: `updateLocalSphere`, Auto-LOD no-loop, transform-only CSG isolation, `restoreSplinePatchFullLod`; `Stage3DxrPathTracerAndStreamline`: inside-volume `RenderIsoparms` center pick hits enclosing wall, `cyanIsoPx=0`). Verified `native\build-pair.cmd` (PASS; `Frame.exe` + `wasm/frame-core.wasm` + `tests/runtime-pair.mjs`), `node tests/syntax.mjs` (16/16 PASS), `node tests/web-sync-contract.mjs` (4/4 PASS), `node tests/runtime-pair.mjs --artifacts-only` (PASS), `frame_tests.exe` 8 suites (0 failures: `CadBooleanAndRetopology` 42/42, `QaParityAndRegressions` 63/63, `SharedPwaCore` 163/163, `Stage2MaterialsAndGpuRmfSplinePatch` 22/22, `Stage3DxrPathTracerAndStreamline` 25/25, `FullCoreDx12Sync009OrganicIsoparmsAndGlass` 10/10, `Dx12Hardware500k` 245/245 at `0.879 ms` GPU / `98.2%` culled, `Wave4Dx12MultiQueueRetirementAndInPlaceMesh` 45/45). Measured on `c:\melttus\meltus8.hash` (`Frame.exe`): non-benchmark `--render-iso --frames=100` `49.82 s` (stuck at 1 spp) → **`5.97 s` wall** (`64 spp` converged); `--benchmark --frames=30` orbit `4.369 ms / 228.9 FPS` → **`2.755 ms / 362.9 FPS`**; `--benchmark --static-cam --frames=100` `2.052 ms / 487.4 FPS` → **`1.540 ms / 649.5 FPS`** (`64 spp`); inside `NEMA23 FL` (`eye=[54,1476,100]` mm) zero external isoparms leak through.
- **Instance/object picking reliability, yellow bounds flash & distance-based Perspective quantization (`2026 20 dec 22:00`, `coreSourceId = 898f37024c139012d95e01d3f717900c8ac73a2e0cf7fca7cbd83b883119133f`, WASM `sha256-wekQJ9SecAb/me8tg9hKlKlEay83t2TlIQdZD6kuYGA=`):**
  - **Picking reliability:** PWA (`index.html`) now queues object-mode left clicks during `selectionBusy`/`gizmoSession?.ending`/`editFinishing` (no longer dropped in `queuedComponentPress`), serializes `selectElementNow` and `selectObjectAt` behind `selectionQueue`, propagates FastPatch exact bounds/normals/LOD changes across chained replicas (`replicaInheritsMesh`, invalidating `navigationScene.ready` and `orderedReplicas`), preserves visible non-`kind===1` meshes (`extraSurfaces`) in `rayPickMeshes`, and resolves Symmetry replicas via `objectPickHash`/`objectPickOccurrence` in `selectGeneratedAt`. Native (`native/src/app_frame/main.cpp`) now sets `mainPressPickValid` strictly when `resolvePanePick` actually ran and clears it when consumed on click so empty press state before `visBufValid` cannot mask click picks.
  - **Yellow `#ffda00` bounds flash:** PWA `flashObjectBounds()` latches `boundsFlashUntil = Infinity` until first paint so slow frames never expire the 350 ms animation before `drawGizmo()` executes; `drawGizmo()` renders `.frame-bounds-flash` and auxiliary shapes even when `unit <= 0` or the gizmo pivot is behind the camera (using `svg.children.length`/`svg.children[0]`). Both PWA (`projectedBoundsFlash`) and Native (`native/src/app_frame/viewport_bounds.cpp` `appendProjectedBoundsFlashBox`) emit 4 inset `#ffda00` viewport-border lines when a selected object's AABB intersects the frustum (via Sutherland-Hodgman face clipping + affine frustum-center check) yet all 12 outer edges clip outside the viewport (skipped when `frame` is passed on UV projection helpers).
  - **Distance-based Perspective quantization:** Replaced `lastOrthoQuantStep` inheritance with camera-to-gizmo distance scaling (`2 * dist * tan(fovY / 2) / hCss`, same power-of-10 minor-grid rule as Ortho) across PWA (`quantStepForView(pivot)` + `gizmoMatrix`, arrow nudge, `splinePlanePoint`, `splineSnapPoint`), Native (`TransformGizmo::computeQuantStep`/`quantStepForView` with optional `pivotWorld`, `main.cpp`), and `AGENTS.md`. Rebuilt and promoted `Frame.exe` (`base=15.08 MB + modules=5.80 MB = 20.88 MB`).
  - **Tests & verification (RTX 2080 Ti, DPR 1, hardware WebGPU + DX12):** Added `src/app_frame/viewport_bounds.cpp` to `frame_tests` (`native/CMakeLists.txt`), updated/added regressions in `tests/viewport-gizmo-cpu.mjs`, `tests/viewport-gizmo-browser.mjs`, `tests/replicas-instances-browser.mjs`, and `native/src/tests/main_tests.cpp`. Verified `npm.cmd run build:pair` (PASS), `node tests/syntax.mjs` (16/16 PASS, `653 ms`), `npm.cmd run test:pair -- --artifacts-only` (PASS), `node tests/web-sync-contract.mjs` (4/4 PASS), `node tests/viewport-gizmo-cpu.mjs` (276/276 PASS, `1,870 ms`), `node tests/performance-cpu.mjs --only=transformMetadataWork` (3/3 PASS, `149 ms`), `node tests/pro-w3c-html-core-contracts.mjs` (102/102 PASS, `1,087 ms`), `node tests/viewport-gizmo-browser.mjs --headless --only=selectionBoundsFlashBrowser,interaction,workflowDetails` (103/103 PASS, `17,426 ms`), `node tests/replicas-instances-browser.mjs --headless --only=instanceFiles,symmetrySelection` (190/190 PASS, `37,538 ms`), `frame_tests.exe` (`QaParityAndRegressions` 63/63 `666.022 ms`, `GizmoAndCoordRegressions` 36/36 `2.402 ms`, `Wave4GizmoInputMenusParity` 108/108 `3.171 ms`, `Wave6Cat4To6Parity` 127/127 `499.370 ms`, `CoreSceneHistoryGeneratorsAndCommands` 78/78 `1.798 ms`), plus read-only real-scene WebGPU check on `c:\melttus\meltus8.hash` (direct `M10 rod` 10/10 clicks + 12-segment flash + rapid clicks; linked File Instance `NestedMeltus8` 489 meshes / 211 FI meshes 10/10 clicks + 6-segment flash + rapid clicks; Perspective `quantStep` `10 / 100 / 1000` at `100 / 1000 / 10000` mm, unchanged at `100` after 50× Top ortho zoom).
- **Unified minimal top-left auto-hiding viewport notices (`2026 20 dec 17:20`, `coreSourceId = aedb4ae6da02afafa774770b60288471bea9131922e6c83ec735c2ad6249d730`, WASM `sha256-cxLub2gcKRyluLHx/40Fy9M7SCXQRL0yZRAkf4H3msA=`):**
  - Unified all web viewport notices (`#frame-project-notice`, `#shareNotice`, `.frame-view-notice`, `#frame-recognition-notice`, and progress/status overlays) to minimal unboxed single-line text at `top: 8px; left: 8px; right: 24px` with no close (`×`) button and automatic dismissal.
  - Removed the boxed bottom-left `#frame-project-notice` styling and `#frame-project-dismiss` button/handler; shortened conflict/folder/update labels and auto-hid them (`6000 ms` conflict/folder, `4500 ms` error, `2500 ms` updated; pausing while an action link is hovered/focused).
  - Moved `#shareNotice` inside `#frame-engine-host` without inline top-right positioning (hidden in Player), switched `.frame-view-notice` from top-right gray box to top-left unboxed text with `4000 ms` auto-hide (clearing prior timers and `replicaDrawError` on retry), defaulted `frameViewportNotice` to `2500 ms` auto-hide, added `4000 ms` self-cleaning auto-hide timer to `frameOrderedReplicaError`, and extended `#frame-shader-progress` / `#frame-shader-precompile` overlap detection to `#frame-project-notice:not([hidden])`, `#shareNotice:not([hidden])`, and `.frame-view-notice:not([hidden])`.
  - Native `EditorUi` viewport notices/toasts (`editor_ui_frame.cpp`, `editor_ui_windows.cpp`) were already minimal top-left auto-fading text without close buttons; rebuilt and promoted `Frame.exe` (`base=15.08 MB + modules=5.80 MB = 20.88 MB`) embedding the updated `index.html`.
  - Bumped `frame-version` in `index.html` and `VERSION` in `frame-sw.js` to `2026 20 dec 17:20`. Added regression assertions in `tests/viewport-gizmo-browser.mjs` (`viewportStatusChecks`) and `tests/file-io-browser.mjs` (`projectFilesBrowser`).
  - Verified on RTX 2080 Ti (DPR 1, hardware WebGPU + DX12): `node tests/syntax.mjs` (16/16 PASS, `680 ms`), `npm.cmd run build:pair` (PASS, promoted `Frame.exe`), `npm.cmd run test:pair -- --artifacts-only` (PASS), `node tests/replicas-instances-cpu.mjs --only=clonerWarningDomCPU` (1/1 PASS, `23 ms`), `node tests/html-player-cpu.mjs` (92/92 PASS, `348 ms`), `node tests/web-sync-contract.mjs` (4/4 PASS), `node tests/viewport-gizmo-browser.mjs --only=ui --headless` (27/27 PASS, `13,261 ms`), `node tests/file-io-browser.mjs --only=projectFilesBrowser --headless` (12/12 PASS, `37,707 ms`), `node tests/replicas-instances-browser.mjs --only=instanceFiles --headless` (61/61 PASS, `32,364 ms`), `node tests/camera-lines-browser.mjs --only=shaderCompileStatus,viewLive --headless` (38/38 PASS, `22,306 ms`), `node tests/spline-surfaces-browser.mjs --only=surfaceRecognition --headless` (44/44 PASS, `34,616 ms`).
- **Milestone 7 — Shared C++23 Polygon Modeling Kernel Unification, Logical Vertex/HASH Preservation & Public API Convergence (`2026 20 dec 17:15`, `coreSourceId = aedb4ae6da02afafa774770b60288471bea9131922e6c83ec735c2ad6249d730`, WASM `sha256-cxLub2gcKRyluLHx/40Fy9M7SCXQRL0yZRAkf4H3msA=`):**
  - Preserved authored logical vertex IDs `0..N-1` across `CanonicalMesh::computeCreaseNormals` (`native/src/geometry/canonical_mesh.cpp`) by stably reordering primary aliases ahead of crease/UV-split aliases, and welded crease/UV-split shading aliases during `exportSceneToHash` (`native/src/io/hash_codec.cpp`) for newly created/edited non-`MorphTag` meshes while retaining face-varying UVs.
  - Eliminated ~1,350 lines of divergent desktop-only polygon algorithms in `native/src/geometry/mesh_edit.{hpp,cpp}` (removing `cad_generators.hpp` dependency, `CutPlaneSegment`, `meshLineCutPlanes`, and superseded hole-capping/bridge/vertex-insert/plane-cut implementations) and routed `deleteSelectedComponents`, `meshAvailability`/`hasBoundaryHole`, `findSimpleBoundaryLoop`, `closeHole`/`closeBoundaryHole`, `bridge`/`bridgeEdges`/`bridgeEdgeChains`, `addPointOnEdge`/`addPointOnFace`/`insertVertexOnEdge`/`insertVertexOnTriangleOrEdge`, `lineCutWithCamera`/`meshLineCut`, and `selectEdgeLoopDetailed` through the single portable C++23 `frame::mesh_edit::web_poly` kernel shared with WASM/PWA (using plain-data `CloseHoleRequest`/`LineCutCameraDesc` + `LocalTriBvh` for `visibleOnly=true` occlusion with zero `frame_scene` coupling).
  - Added `SceneStore::remapEntityMaterialFaceTagsBySourceFaces` (`native/src/scene/scene_store.hpp`, `native/src/scene/scene_properties.cpp`), atomic `beforeMatTags` Undo/Redo snapshotting in `makeCommitMeshUndo` (`native/src/editor/frame_ai_internal.hpp`) and `commitMeshMutationWithUndo` (`native/src/app_frame/main.cpp`), replaced desktop `buildCutPlaneSegment`+`executeMeshLineCutSegment` with `mesh_edit::lineCutWithCamera`, and converged desktop `frameAI` (`native/src/editor/frame_ai_editing.cpp`, `native/src/editor/frame_ai_views.cpp`) for `mesh.inspect` (logical vertices/faces), `mesh.replace` (per-corner `triCount * 6` UVs + `sourceFaces` material-tag remapping), `mesh.edit` (`addPoint`/`lineCut`/`bridge`/`closeHole`/`delete` with PWA JSON contract), `selection.loop` (walk-order `{vertices, edges, closed, loopEdges}`), `selection.soft` (rejects `!(radius > 0)`), and `diagnostics.softSelection` (world-transform evaluation + `influenced` count + zeroed disabled response).
  - Updated `native/src/tests/main_tests.cpp` (`OP-10.06`/`OP-10.07` via `lineCutWithCamera` + 5 new Milestone 7 `SharedPwaCore` parity/Undo/UV-seam/material-tag/HASH tests) and extended `tests/runtime-pair.mjs` with `polygonToolsPair(web, native)` covering `addPoint` edge/face + UV seam + Undo/Redo, `selection.loop` + sheared `selection.soft`/`diagnostics.softSelection` + `radius=0` rejection, `delete` + `closeHole` + bidirectional creased-cube `HASH` round trip + `bridge` chains, `lineCut` (`visibleOnly` false/true) + Undo, and WASM `polygonOps` delta (`+9`). Bumped `frame-version` in `index.html` and `VERSION` in `frame-sw.js` to `2026 20 dec 17:15`; promoted `wasm/frame-core.wasm` (`4,125,448` bytes) and `Frame.exe` (`base=15.08 MB + modules=5.80 MB = 20.88 MB`).
  - Verified on RTX 2080 Ti (DPR 1, hardware WebGPU + DX12): `node tests/runtime-pair.mjs --binary=native\build\ReleaseStandalone\frame_native.exe --large-cloner` (PASS, incl. `polygonToolsPair` & `polygonOps=+9`); `npm.cmd run test:pair -- --artifacts-only` (PASS, `aedb4ae6da02afafa774770b60288471bea9131922e6c83ec735c2ad6249d730`); `node tests/wasm-web-accel.mjs --verbose` (23/23 subsystems PASS, `40.9 MiB` with `0 bytes growth` over 50× all 9 kernels; `Soft Selection Dijkstra (20k tris)` `10.36 ms` vs `1.40 ms` `7.41×`, `Mesh Delete Compact (20k tris)` `3.64 ms` vs `0.62 ms` `5.84×`, `Polygon LineCut (5k tris)` `21.72 ms` vs `4.25 ms` `5.11×`); `node tests/native-shared.mjs --desktop --binary=Frame.exe` (3,265/3,265 PASS, `27,832 ms`); `node tests/web-shared.mjs --headless` (2,737/2,737 PASS, `57,734 ms`); `node tests/polygon-tools-browser.mjs --headless` (158/158 PASS, `19,685 ms`); `node tests/polygon-tools-cpu.mjs` (22/22 PASS, `125 ms`); `node tests/wasm-core-phase1.mjs` (12/12 PASS, `19,697 ms`); `node tests/scene-control-ai-cpu.mjs` (711/711 PASS, `8,347 ms`); `node tests/syntax.mjs` (16/16 PASS, `665 ms`); `node tests/web-sync-contract.mjs` (4/4 PASS); `node tests/performance-cpu.mjs --only=replicaVisibilityWork,scopedReplicaSync,replicaFailedPath` (28/28 PASS, `1,375 ms`); `node tests/replicas-instances-cpu.mjs --only=clonerCopyCapacityCPU,clonerCopyRollbackCPU,clonerWarningDomCPU` (3/3 PASS, `226 ms`); `frame_tests.exe` (13 suites, 0 failures: `SharedPwaCore` 163/163 `3,043.9 ms`, `CoreSceneHistoryGeneratorsAndCommands` 78/78 `1.9 ms`, `CorePolygonModelingAndPrimitives` 3,186/3,186 `5.3 ms`, `FullCoreModelingToolsAndExtraIo` 30/30 `3.0 ms`, `Stage310FullCoreParity` 91/91 `288.7 ms`, `Stage311CoreFidelityAndPerf` 57/57 `77.5 ms`, `Wave6Cat10To12Parity` 105/105 `461.5 ms`, `Wave5CoreUndoJobGeometryAndStep` 39/39 `3.9 ms`, `RealWebCoreHashFixtures` PASS, `QaParityAndRegressions` 59/59 `637.0 ms`, `Dx12Hardware500k` 245/245 `907.3 ms` with `0.887 ms` CPU / `0.876 ms` GPU / `98.2%` culled / `20,000` marquee hits beyond slot `1,048,576`, `Stage2MaterialsAndGpuRmfSplinePatch` 22/22 `902.5 ms` with `unique-patches.hash` 2,304 cells → `126,061` verts / `195,847` tris in `8.755 ms` on ComputeQueue, `FullCoreDx12Sync009OrganicIsoparmsAndGlass` 10/10 `426.5 ms`).
  - Remaining host-specific behavior: desktop-only polygon helpers not yet in `web_poly` (`extrudeSelectedFaces`, `extrudeSelectedEdges`, `autoWeldSingleVertex`, `connectMeshes`, `duplicateSelectedFaces`), native `Text` font decoder, CPU `evalPatch` fallback in standalone WASM `frame_wasm_io_convert`, shading/input/GPU scheduling, and the pre-existing 27 legacy diffs in `shared.native-legacy`.
  - **Next concrete task:** Priority 3, Part 2 — converge remaining selection/history/transform/command-validation/HASH contracts and unify remaining polygon ops (`extrude`, `autoWeld`, `connect`, `duplicate`) across EXE, WASM, and PWA.
- **Milestone 6 — Shared C++23 Spline Generators, CubicFit, Planar Outline & Complete QuickJS Retirement (`2026 20 dec 05:30`, `coreSourceId = 3fd8468b245b4da15be923b3e9d64b7912cb6d615f2fff2fd4204af55ff2f989`, WASM `sha256-FiyeYpccZ/yEPkXhZPZJwQ5aT3eL6aYwEU4BIa9AKmY=`):**
  - Added portable C++23 `native/src/geometry/spline_outline.{hpp,cpp}` (`fitCubic2D`/`fitCubic3D`, `prepareOutline`, `offsetOutline`, `arrangement`, `refinePlanarOffsetFixedCubics` with exact IEEE-754 order `1.0 + 3.0 * (u * u)` and `toLocal` multiply by `1.0 / scale`) and `native/src/geometry/spline_generators.{hpp,cpp}` (`Extrude` contour/fillet/open/`planarExtrusion`/`orderedExtrusion`/`reusePlanarExtrusion` + `ConstructedSurface`, `Lathe`, `Sweep` with JS-matching `mix3 = a + (b - a) * t`, independent multi-profile merge, and `buildGeneratorCageMeters`). Registered both in `FRAME_GEOMETRY_SOURCES` (`native/src/core_sources.cmake`) and exposed shared helpers `triangulatePlanarLoops3D` (`fast_patch_topology.{hpp,cpp}`), `PlanarNestRegion`/`nestPlanarRegions` (`cage_resolver.{hpp,cpp}`), and transient `SplineCell` planar fields (`spline_patch.hpp`, `rmf_ribbon_plan.cpp`).
  - Completely retired QuickJS: deleted `native/src/geometry/pwa_cage.{hpp,cpp,js}`, `native/cmake/pack_cage.py`, and `native/cmake/PwaCage.cmake`; removed `frame_quickjs`/`PwaCage`/`pack_cage`/`pwa_cage` from `native/CMakeLists.txt` (moving `find_package(Python3 COMPONENTS Interpreter REQUIRED)` above `pack_patch.py`), `native/tests/CMakeLists.txt`, `native/cmake/CoreId.cmake`, `native/tests/build_cpu.py`, and `tests/native-test-harness.mjs`. Unified `native/src/scene/scene_evaluation.cpp` onto `spline_generators.hpp` with zero `#ifndef __EMSCRIPTEN__` splits. Updated `native/src/tests/main_tests.cpp` (`SharedPwaCore` now calls `spline_generators::buildGeneratorCageMeters` + added `spline_outline` and rounded-fillet `Extrude` unit tests). `Frame.exe` shrunk to `base=15.02 MB + modules=5.80 MB = 20.81 MB`.
  - Added 8 WASM C-ABI exports (`_frame_wasm_cubic_fit`, `_frame_wasm_outline_prepare`, `_frame_wasm_outline_free`, `_frame_wasm_outline_offset`, `_frame_wasm_outline_arrangement`, `_frame_wasm_spline_generate`, `_frame_wasm_extrusion_reuse`, `_frame_wasm_extrusion_plan_free`) with binary protocols (`CFT1`/`CFO1`, `OLP1`/`OLO1`/`OLR1`, `OLA1`/`OLP2`, `SGI1`/`SGO1`/`SGN0`) and pointer-stable (`std::unique_ptr`) bounded LRU tables (`8` entries / `16 MiB`, transparent re-prepare on `"OUTLINE_HANDLE_EVICTED"`) in `native/wasm/CMakeLists.txt`, `native/wasm/wasm_web_accel_api.cpp`, and `native/wasm/frame_wasm_loader.mjs`. Fixed `sweepRows` placement on `resolved` (instead of `diagnostics`) in `unpackSgo1` inside both `index.html` and `frame_wasm_loader.mjs`.
  - Wired PWA `FrameWasmCore` (`splineGenerators`/`splineOutlines` stats, `createSplineWasmHelpers`, `createWorkerSplineBridge`, worker stat forwarding, `K.generateSplineCage`) and deleted superseded JS (`nestPlanarRegions`, `FrameOutline` body, `ConstructedSurface`, `ue`, `tt`/`nt`/`lt`/`xt` bodies, `profileNormal`, `extrusionProfiles`..`extrusionMesh`, `directExtrusions`, shrinking `index.html` from 90,372 to 88,083 lines). Bumped `frame-version` and `frame-sw.js` to `2026 20 dec 05:30`. Froze verbatim pre-change JS oracles in `tests/reference/spline_outline.mjs` and `tests/reference/spline_generators.mjs`.
  - Verified on RTX 2080 Ti (DPR 1, hardware WebGPU + DX12): `npm.cmd run build:pair` (PASS, promoted `Frame.exe` & `wasm/frame-core.wasm`); `node tests/syntax.mjs` (16/16 PASS, `628 ms`); `npm.cmd run test:pair -- --artifacts-only` (PASS); `npm.cmd run test:pair -- --large-cloner` (PASS; 11/11 generator cages incl. `extrude circle+square` `152 === 152`, max cage error `4.81e-11 mm`, ordered STL max `0.0000191 mm`, `splineGenerators=+11`, `splineOutlines=+2`, standalone WASM `frame_wasm_io_convert` HASH→STL `Extrude` `12` exact tris `0.000002 mm` + `Lathe` + `Sweep` `5,312` CPU tris Y-up bounds delta `0.494900 mm`; 7 spline primitive pairs max `4.91e-11 mm`, `splinePrimitives=+7`; 4 `spline_patch` pairs max STL `0.000046 mm`, `plans=+4`, `packs=+4`, `resolves=+8`; custom spline Object Cloner max `2.77e-12`/`2.16e-12`; 250,500-copy grid max `8.88e-16`; offline HTML Player `12` placements + `6` `splineSamples`; digest-mismatch rejection); `node tests/wasm-web-accel.mjs --verbose` (23/23 subsystems PASS, source hygiene PASS incl. zero QuickJS files/tokens, multi-profile LRU reuse regression PASS, `40.9 MiB` with `0 bytes growth` over 50× all 9 kernels; `Outline 20/20 SHA-256` exact match in `1,112.4 ms`; `Spline Generators (15 cases)` JS `65.41 ms` vs WASM `20.30 ms` `3.22×`; `Cage Resolver (2,304 cells)` JS `441.84 ms` vs WASM `68.20 ms` `6.48×`; `FastPatch Topology (2,304 cells)` JS `487.92 ms` vs WASM `259.39 ms` `1.88×`; `Spline Profile Primitives (22)` JS `12.17 ms` vs WASM `4.85 ms` `2.51×`, `maxDelta=7.93e-13`; `Adaptive Spline + Organic Density` JS `170.16 ms` vs WASM `140.03 ms` `1.22×`, `maxStatErr=0`, `maxTurnErr=4.44e-15`, `maxOrgF64Err=0`); `node tests/wasm-core-phase1.mjs` (12/12 PASS, `19,196 ms`); `node tests/spline-surfaces-cpu.mjs` (862/862 PASS, `1,424 ms`); `node tests/polygon-tools-cpu.mjs` (22/22 PASS, `99 ms`); `node tests/performance-cpu.mjs` (343/343 PASS, `7,791 ms`); `node tests/scene-control-ai-cpu.mjs` (711/711 PASS, `8,463 ms`); `node tests/pro-w3c-html-core-contracts.mjs` (102/102 PASS, `998 ms`); `node tests/web-sync-contract.mjs` (4/4 PASS); `node tests/spline-surfaces-browser.mjs --headless` (3,374/3,374 PASS, `175,574 ms`); `node tests/viewport-gizmo-browser.mjs --headless --only=october24Latency` (77/77 PASS, `14,790 ms`); `frame_tests.exe` (`SharedPwaCore` 135/135 `1,556.017 ms`, `CoreSceneHistoryGeneratorsAndCommands` 78/78 `2.167 ms`, `Dx12Hardware500k` 245/245 `853.377 ms` with `0.902 ms` CPU / `0.872 ms` GPU / `98.2%` culled / `20,000` marquee hits beyond slot `1,048,576`, `Stage2MaterialsAndGpuRmfSplinePatch` 22/22 `859.065 ms` with `unique-patches.hash` 2,304 cells → `126,061` verts / `195,847` tris in `7.914 ms` on ComputeQueue, `FullCoreDx12Sync009OrganicIsoparmsAndGlass` 10/10 `383.512 ms` with `GPU_Organic=9.146 == CPU_Organic=9.146` / `3,072` tris in `0.745 ms`, `SurfaceCoverage` 68,677/68,677 `107.908 ms`).
  - Remaining host-specific behavior: QuickJS is completely retired on both hosts; native `Text` font decoder remains host-specific; standalone WASM `frame_wasm_io_convert` has no GPU (`gpuPatchFn = nullptr`) and evaluates shared C++23 generator cages via direct planar extrusion for `Extrude` (`12` exact tris) and CPU `evalPatch` fallback for curved `Lathe`/`Sweep` (`5,312` CPU tris, Y-up bounds delta `0.4949 mm` on combined scene / `1.1955 mm` on tangent `sweep` `max.x`), whereas `Frame.exe` DX12 and PWA WebGPU both run GPU `FastPatch` to `<= 0.0000191 mm` ordered STL parity; shading/input/GPU scheduling remain host-specific; `shared.native-legacy` retains its pre-existing 27 legacy diffs.
  - **Next concrete task:** Priority 3 — continue unifying remaining host-specific geometry/UI contracts (or CPU `FastPatch` evaluation for standalone WASM `frame_wasm_io_convert` if exact curved-patch STL parity without a GPU is required).
- **Milestone 5 — Shared C++23 Spline Profile Primitives & 3D Spatial Cage Topology Resolver (`2026 20 dec 04:45`, `coreSourceId = 6645992443e23effe364aece4eec5202df16590c31583ac436a3d4ef4d88c400`, WASM `sha256-YJy23Y9y9grABnWpxKI2moDLolab48LgpzzBTjKfHn0=`):**
  - Added portable C++23 `native/src/geometry/spline_primitives.{hpp,cpp}` (zero Win32/DX12/DOM/QuickJS headers; registered in `FRAME_GEOMETRY_SOURCES` in `native/src/core_sources.cmake`) unifying all 6 spline profile primitives (`square`, `circle`, `polyhedron`, `helix`, `gear`, `pulley` with `GT2`/`GT3`/`GT5`/`H3M`/`H5M` profiles and bore loops) without arbitrary caps. Updated `native/src/geometry/frame_parametric.cpp`, `command_bus.cpp`, and `frame_ai_tools.cpp` to delegate unconditionally to `spline_primitives::buildProfilePrimitive` (keeping `Text` native font decoder), removed duplicate `#ifdef __EMSCRIPTEN__` cases and unused pulley/cubic helpers, and relaxed `faces`/`teeth` caps.
  - Added portable C++23 `native/src/geometry/cage_resolver.{hpp,cpp}` (registered in `FRAME_GEOMETRY_SOURCES`) unifying `buildSplineSurface.resolve`, `resolveTranslatedRingCells` (`>= 1000`-sequence fast path with perpendicular hard-edge detection, sheared ring `ringHardEdges = null`, and deformed control rejection), `tryResolvePinchedFans` (deterministic JS-matching insertion order), `nestPlanarRegions`, internal planar partition filtering (two-pass non-aliasing filter fixing a Stage 3 use-after-move), coincident duplicate-span deduplication, and 128-bit selection-key reuse (suppressed when `coincidentSpans > 0`). Deleted 1,563 lines of stale `namespace cell_extract` and unused `triangulatePlanarPolygon2D` from `native/src/geometry/spline_patch.cpp`, routing `resolveFallbackCells` to `cage_resolver::resolveCageCells`.
  - Retired `cad::buildPwaProfile` from QuickJS (`native/src/geometry/pwa_cage.{hpp,cpp,js}`), exposed `nativeCageResolve` and `nativeTranslatedRingCells` on the interim QuickJS bridge (preserving full `previous.diagnostics` on reuse and removing unused `readCageFromJs` parameters), and added binary wire protocols `"SPR1"` and `"CGR1"`/`"CGO1"`/`"CGN0"` with 3 WASM C-ABI exports (`_frame_wasm_spline_primitive`, `_frame_wasm_cage_resolve`, `_frame_wasm_cage_translated_rings`) in `native/wasm/CMakeLists.txt`, `native/wasm/wasm_web_accel_api.cpp`, and `native/wasm/frame_wasm_loader.mjs`.
  - Wired PWA `FrameWasmCore`, closure-free `createSplineWasmHelpers`, `createWorkerSplineBridge`, and `frame-spline-worker` `wasmStats` forwarding (`splinePrimitives`, `cageResolves`) in `index.html`; deleted `h()`/`extractCells`, `resolvePinchedFans`, `fitPulleyFlank`, `$e`/`Ge`/`_e`/`We`/`Je`, `translatedRingCells` JS body, and `createFrameCageCells` (~1,544 net lines removed from `index.html`; kept `nestPlanarRegions` for `orderedExtrusion` and `splineSpanKey` for `mergeEditedSplineSpans`). Bumped `frame-version` and `frame-sw.js` to `2026 20 dec 04:45`. Froze verbatim pre-change JS oracles in `tests/reference/spline_primitives.mjs` and `tests/reference/cage_resolver.mjs`.
  - Fixed explicit `null` parity for `diagnostics.score` (when selection search completes without finite score) and `diagnostics.genus` (when absent on non-translated-ring results) across `frame_wasm_loader.mjs`, `index.html`, and `pwa_cage.cpp`, and fixed `translatedRings` wall `area: undefined` vs general `area: null` via CGO1 flag bit `8`.
  - Verified on RTX 2080 Ti (DPR 1, hardware WebGPU + DX12, core + Atomic): `npm.cmd run build:pair` (PASS, promoted `Frame.exe` & `wasm/frame-core.wasm`); `node tests/runtime-pair.mjs --large-cloner` (PASS; 11 generator cages max `4.81e-11 mm`, ordered STL max `0.0000191 mm`; 7 new spline primitive pairs — `square`, `circle`, `polyhedron-72`, `helix-conical`, `gear-bore`, `pulley-GT2-bore`, `pulley-H5M-bore`, max delta `4.91e-11 mm`, `splinePrimitives=+7`; 4 editable `spline_patch` pairs including `pinched cube` `846` tris max STL `0.000011 mm`, `curved quad + triangle` `94` tris `0.000004 mm`, `planar cap with hole` `8` tris `0.000002 mm`, `graded corner quad` `682` tris `0.000046 mm`, `plans=+4`, `packs=+4`, `resolves=+8`; 250,500-copy grid max `8.88e-16`; offline HTML Player `12` placements + `6` `splineSamples`; digest-mismatch rejection); `node tests/syntax.mjs` (16/16 PASS, `659 ms`); `npm.cmd run test:pair -- --artifacts-only` (PASS); `node tests/wasm-web-accel.mjs --verbose` (21/21 subsystems PASS, source hygiene PASS, 50× memory stability `40.9 MiB` with `0 B` growth; `Spline Profile Primitives (22)` JS `11.33 ms` vs WASM `4.67 ms` `2.43×` `maxPrimDelta=7.93e-13`; `Cage Resolver (2,304 cells)` JS `428.28 ms` vs WASM `70.91 ms` `6.04×`; `Cage Resolver (14 cases + rings)` JS `29.77 ms` vs WASM `6.89 ms` `4.32×`); `node tests/wasm-core-phase1.mjs` (12/12 PASS, `18,436 ms`); `node tests/spline-surfaces-cpu.mjs` (862/862 PASS, `1,530 ms`); `node tests/polygon-tools-cpu.mjs` (22/22 PASS, `116 ms`); `node tests/performance-cpu.mjs` (343/343 PASS, `7,883 ms`); `node tests/scene-control-ai-cpu.mjs` (711/711 PASS, `8,655 ms`); `node tests/pro-w3c-html-core-contracts.mjs` (102/102 PASS, `1,086 ms`); `node tests/web-sync-contract.mjs` (4/4 PASS); `node tests/spline-surfaces-browser.mjs --headless` (3,374/3,374 PASS, `183,527 ms`); `node tests/viewport-gizmo-browser.mjs --headless --only=modelingViewport,followup,octoberFeedback,workflowDetails` (`modelingViewport`/`followup`/`workflowDetails` PASS; `octoberFeedback` hit pre-existing `diagnostics.mesh` after `enabled: false` at line 1398/`index.html:42778-42782`, while standalone checks for `resolver-feedback.json` 14 cells/28 tris, `gear-adaptive` 164 verts, `border-cube` 5→6 cells, `sphere-surface` closed manifold vol `514,897.26`, and `gear-40-60` 84/75 & 124/115 all PASS with `splinePrimitives=3`, `cageResolves=13`); `frame_tests.exe` (`SharedPwaCore` 132/132 `2,010.2 ms`, `CoreSceneHistoryGeneratorsAndCommands` 78/78 `1.8 ms`, `Dx12Hardware500k` 245/245 `1,030.3 ms` with `0.877 ms` CPU/GPU 500k frame / `98.2%` culled / `20,000` marquee hits beyond slot `1,048,576`, `Stage2MaterialsAndGpuRmfSplinePatch` 22/22 `1,731.5 ms` with `unique-patches.hash` 2,304 cells → `126,061` verts / `195,847` tris in `8.627 ms` on ComputeQueue, `FullCoreDx12Sync009OrganicIsoparmsAndGlass` 10/10 `427.9 ms` with `GPU_Organic=9.146 == CPU_Organic=9.146` / `3,072` tris in `0.842 ms`, `SurfaceCoverage` 68,677/68,677 `115.3 ms`).
  - Remaining host-specific behavior: generator cages (`Sweep`, `Lathe`, `Extrude`) and `FrameOutline` still run via the interim QuickJS bridge on desktop (`pwa_cage.{cpp,js}`), shading/input/GPU scheduling remain host-specific, and `shared.native-legacy` retains its pre-existing 27 legacy diffs.
  - **Next concrete task:** Priority 2, Part 3B — move `Sweep`, `Lathe`, `Extrude` + `FrameOutline` into shared C++23 compiled into both EXE and WASM and retire QuickJS completely.
- **Milestone 4 — Shared C++23 FastPatch Topology Planning & QuickJS `'cad-plan'` Retirement (`2026 20 dec 03:40`, `coreSourceId = b5f9276245948d95a6c29fa923484271c4ab33802e165e93f3ac1f3cff96d67c`, WASM `sha256-D0TMdyKokG/tmHPiUrjFG1rtE0PFeM+ghindT70zO7c=`):**
  - Fixed GCC 14 CI compile error in `native/src/scene/scene_instances.cpp` by adding missing `#include <cstring>` for `std::memcmp`.
  - Added portable C++23 `native/src/geometry/fast_patch_topology.{hpp,cpp}` (zero Win32/DX12/DOM/QuickJS headers; registered in `FRAME_GEOMETRY_SOURCES` in `native/src/core_sources.cmake`) unifying CAD & Organic FastPatch planning: 2/3/4/5-sided curved cells, planar Earcut caps (holes, Z-order Morton curve, collinear chord re-split, curved fallback), graded corners, collinear side collapse with virtual edges, closed-shell orientation, RMF hard-edge detection (with partial reuse), and wire packing (`packFastPatchWire`). Added `writeAllFlatCapTasks` (enabled for DX12 `RmfRibbonPlan`, disabled by default for WASM/PWA bit-exactness).
  - Replaced the divergent `native/src/geometry/rmf_ribbon_plan.cpp` with an adapter over `fast_patch::compileFastPatchTopology`, added `f64 coordScale = 1.0` to `SplinePatchOptions`, fixed `csOrganicEval` output indexing (`outVerts[vid]` → `outVerts[i]`) in `native/shaders/spline_rmf_ribbon.slang:1680`, and routed `Dx12SplinePatchGenerator::evaluateCageOnGpu` directly through `buildRmfRibbonPlan` (`coordScale = 1000.0`, `posScale *= 0.001f`). Retired QuickJS `'cad-plan'`, `buildPwaCadPlan`, `desktopPatchBuffers`, and the `topology` scrape in `native/cmake/pack_cage.py` / `native/src/geometry/pwa_cage.{hpp,cpp,js}`.
  - Added `WasmFastPatchPlanHeader` (208 bytes, static-asserted) in `native/wasm/frame_wasm_abi.hpp`, delegated `frame_wasm_fast_patch_wire_pack` to `fast_patch::packFastPatchWire`, added strict `"FPP1"` binary wire parser and 5 WASM C-ABI exports (`_frame_wasm_fast_patch_compile`, `_frame_wasm_fast_patch_plan_header`, `_frame_wasm_fast_patch_plan_free`, `_frame_wasm_fast_patch_hard_edges`, `_frame_wasm_fast_patch_subdiv_key`) in `native/wasm/wasm_web_accel_api.cpp`, `native/wasm/CMakeLists.txt`, and `native/wasm/frame_wasm_loader.mjs`.
  - Wired PWA `FrameWasmCore` (`stats.fastPatchPlans`, `packFastPatchInput`, `compileFastPatchTopology`, `fastPatchHardEdges`, `fastPatchSubdivKey`) and thin wrappers in `index.html` (updating the 2 `fastPatchComputeHardEdges` call sites), removing ~1,050 net lines of duplicate JS planning helpers, bumping `frame-version` and `frame-sw.js` to `2026 20 dec 03:40`, and freezing the verbatim pre-change JS oracle in `tests/reference/fast_patch_topology.mjs`.
  - Verified on RTX 2080 Ti (DPR 1, hardware WebGPU + DX12): `npm.cmd run build:pair` built `wasm/frame-core.wasm` and `Frame.exe` (`coreSourceId` verified); `node tests/runtime-pair.mjs --binary=native/build/ReleaseStandalone/frame_native.exe --large-cloner` (PASS; 11 generator cages max `4.81e-11 mm`, ordered STL max `0.0000191 mm`; 3 new editable `spline_patch` pairs — curved quad + triangle `94` tris max STL `0.000004 mm`, planar cap with hole `8` tris max STL `0.000002 mm`, graded corner quad `682` tris max STL `0.000046 mm`, `fastPatchPlans=+3`, `fastPatchPacks=+3`; 250,500-copy grid max `8.88e-16`; offline HTML Player `12` placements + `6` `splineSamples`; stale-core digest rejection); `node tests/syntax.mjs` (16/16 PASS); `node tests/runtime-pair.mjs --artifacts-only` (PASS); `node tests/wasm-web-accel.mjs --verbose` (18/18 subsystems PASS; `FastPatch Topology (2,304 cells)` on `unique-patches.hash` JS `505.49 ms` vs WASM `279.10 ms` `1.81×` bit-exact, `FastPatch Wire Pack (51k tris)` JS `40.09 ms` vs WASM `4.41 ms` `9.10×`, 26 synthetic cases bit-exact with `1e-6` UV tolerance on `pent-uv-byKey` `maxErr=1.54e-9` and loader==core bit-exact, source-hygiene PASS, 50× memory stability `40.9 MiB` with `0 B` growth); `node tests/wasm-core-phase1.mjs` (12/12 PASS); `node tests/spline-surfaces-cpu.mjs` (862/862 PASS); `node tests/pro-w3c-html-core-contracts.mjs` (102/102 PASS); `node tests/web-sync-contract.mjs` (4/4 PASS); `node tests/spline-surfaces-browser.mjs --headless` (3,374/3,374 PASS, `185,990 ms`); `node tests/hash-browser.mjs --only=wasmPwaBrowser --headless` (7/7 PASS, `6,293 ms`; note full `hash-browser.mjs` hits unrelated `test-policy.mjs:284` plugin-allowlist error on `hash-known-fixture` during `hashBestEffortBrowser`); `frame_tests.exe` (`SharedPwaCore` 114/114 `1,944.037 ms`, `CoreSceneHistoryGeneratorsAndCommands` 78/78 `2.143 ms`, `Dx12Hardware500k` 245/245 `870.765 ms` with `0.911 ms` CPU / `0.884 ms` GPU / `98.2%` culled / `20,000` marquee hits beyond slot `1,048,576`, `Stage2MaterialsAndGpuRmfSplinePatch` 22/22 `3,693.974 ms` with `unique-patches.hash` 2,304 cells → `126,061` verts / `195,847` tris in `8.750 ms` on ComputeQueue, `FullCoreDx12Sync009OrganicIsoparmsAndGlass` 10/10 `418.621 ms` with `GPU_Organic=9.146 == CPU_Organic=9.146` / `3,072` tris in `0.802 ms`, `SurfaceCoverage` 68,677/68,677 `109.384 ms`).
  - Remaining host-specific behavior: generator cages (`Sweep`/`Lathe`/`Extrude`) and profile primitives still live in QuickJS (`buildPwaCage`/`buildPwaProfile`), shading/input/GPU scheduling remain host-specific, and `shared.native-legacy` has the pre-existing 27 legacy diffs.
  - **Next concrete task:** Priority 2, Part 3 — move generator cages (`Sweep`, `Lathe`, `Extrude`) and profile primitives into shared C++23 compiled into both EXE and WASM and retire QuickJS completely.
- **Milestone 3 — Shared C++23 Adaptive Spline Sampling & Organic Edge Density (`2026 20 dec 02:48`, `coreSourceId = 7d53693e20c19a722ba2d798470a18f0309e3137e931c2ddf2ad37f137d50b59`, WASM `sha256-FjuEKoWCysi87IR/GFiSVBYkmQ2SmL+Ts1O2buGH1OU=`):**
  - Added portable C++23 `native/src/geometry/spline_sampling.{hpp,cpp}` (zero Win32/DX12/DOM/QuickJS headers) implementing `isStraightCubic`, `isStraightCubicCp`, `cubicPoint`, `cubicDerivative`, `cubicUnitTangent`, `normalizeAngleDeg`, `splineTurnIntegral`, `stationaryParameters`, `adaptiveCubicBreaks`, `sampleCubicSegment`, `sampleSplineCagePaths` (with 1000× m→mm scaling and JS-matching per-segment `approxAngle` fallback), `computeOrganicEdgeDensity`, and `packOrganicEdgeDensities`. Added to `FRAME_GEOMETRY_SOURCES` in `native/src/core_sources.cmake`.
  - Retired QuickJS `cad::samplePwaPaths` / `'cloner-paths'` (`src/geometry/pwa_cage.{hpp,cpp,js}`) and removed the `#ifdef __EMSCRIPTEN__` 24-subdivision divergence in `src/scene/scene_instances.cpp`; EXE and standalone WASM both call `spline_sampling::sampleSplineCagePaths(tsd->cage, 1000.0, pls)`.
  - Wired QuickJS `pwa_cage.{cpp,js}` to native C++ bindings (`nativeSplineAdaptiveBreaks`, `nativeSplineStationaryParams`, `nativeSplineTurnIntegral`) via reusable `Float64Array(12)` scratch while keeping generator cage and CAD planning in QuickJS for Part 2.
  - Exported 6 WASM C-ABI functions (`frame_wasm_spline_is_straight`, `frame_wasm_spline_stationary_params`, `frame_wasm_spline_turn_integral`, `frame_wasm_spline_adaptive_breaks`, `frame_wasm_organic_edge_density_one`, `frame_wasm_organic_edge_density_pack`) in `wasm/wasm_web_accel_api.cpp`, `wasm/CMakeLists.txt`, and `wasm/frame_wasm_loader.mjs` (including dynamic scratch reallocation that rewrites control points before retrying).
  - Wired PWA `FrameWasmCore`, `FrameSpline`, `frame-spline-kernel`, `frame-spline-worker`, `FrameGeometry` worker, `parseSTEP` worker, and `frame-native-engine` to shared C++23 WASM, removed superseded JS `cubicTurnRate`/`splineTurnIntegral`/`splineTurnParameter`/`balanceChordTurns`/`stationaryParameters`/`organicDensity`/`organicTurns` from `index.html`, bumped `frame-version` and `frame-sw.js` to `2026 20 dec 02:48`, and froze the verbatim JS oracle in `tests/reference/spline_sampling.mjs`. Updated CPU/browser harnesses (`tests/wasm-browser-core.mjs`, `performance-cpu.mjs`, `spline-surfaces-cpu.mjs`, `polygon-tools-cpu.mjs`, `scene-control-ai-cpu.mjs`, `pro-w3c-html-core-contracts.mjs`, `spline-surfaces-browser.mjs`). Fixed `meltus8Rod` Auto-LOD buffer-reuse assertion in `tests/spline-surfaces-browser.mjs` so unrelated FastPatch Auto-LOD switches keep checking `controlStamp`/full-LOD invariance while `rod` and non-FastPatch meshes remain strictly reference-checked.
  - Verified on RTX 2080 Ti (DPR 1, hardware WebGPU + DX12): `npm.cmd run build:pair` (PASS, promoted `Frame.exe` 21.42 MB & `wasm/frame-core.wasm`); `npm.cmd run test:pair -- --large-cloner` (PASS; custom curved spline Object Cloner tangent/parallel 12 placements max deltas `2.77e-12`/`2.16e-12`, standalone WASM `frame_wasm_io_convert` HASH→STL 12 triangles, offline HTML Player 12 placements + 6 `splineSamples`, 250,500-copy grid max `8.88e-16`, 11 generator cages max `4.81e-11 mm`, ordered STL max `0.0000191 mm`, digest-mismatch rejection); `tests/wasm-web-accel.mjs --verbose` (17/17 PASS; `maxStatErr=0` across 389 curves, `maxTurnErr=4.44e-15`, `maxOrgF64Err=0`, `maxBreakErr=2.96e-7` on `tight-hairpin 5` / `<= 1e-11` on normal curves, `maxChordDegErr=9.56e-6°`, `maxBreaks=362`, JS `171.57 ms` vs WASM `141.12 ms` `1.22×`, source-hygiene assertions PASS, 50× memory stability `16.0 MiB` with `0 B` growth); `tests/spline-surfaces-browser.mjs --headless` (3,374 checks PASS, `189,005 ms`); `tests/replicas-instances-browser.mjs --only=objectClonerWitch,replicaFeedback --headless` (42 checks PASS, `12,958 ms`); `tests/spline-surfaces-cpu.mjs` (862 PASS, `1,645 ms`); `tests/polygon-tools-cpu.mjs` (22 PASS, `114 ms`); `tests/performance-cpu.mjs` (343 PASS, `7,890 ms`); `tests/replicas-instances-cpu.mjs --only=clonerCopyCapacityCPU,clonerCopyRollbackCPU,clonerWarningDomCPU` (3 PASS, `238 ms`); `tests/scene-control-ai-cpu.mjs` (711 PASS, `8,482 ms`); `tests/pro-w3c-html-core-contracts.mjs` (102 PASS, `1,052 ms`); `tests/web-sync-contract.mjs` (4/4 PASS); `tests/syntax.mjs` (16 PASS, `665 ms`); `npm.cmd run test:pair -- --artifacts-only` (PASS); `frame_tests.exe` (`SharedPwaCore` 97/97 `1,935.899 ms`, `CoreSceneHistoryGeneratorsAndCommands` 78/78 `3.520 ms`, `Dx12Hardware500k` 245/245 `914.353 ms` with `0.902 ms` CPU / `0.887 ms` GPU / `98.2%` culled / `20,000` marquee hits beyond slot `1,048,576`, `Stage2MaterialsAndGpuRmfSplinePatch` 22/22 `1,996.469 ms` with `unique-patches.hash` 2,304 cells → 127,423 verts / 196,883 tris in `8.039 ms`).
  - Remaining host-specific behavior: generator cages (`Sweep`/`Lathe`/`Extrude`/`buildPwaCage`), CAD/Organic topology planning (`compileFastPatchTopology` / QuickJS `'cad-plan'`), shading/input/GPU scheduling, and the pre-existing 27 legacy diffs in `shared.native-legacy`.
  - **Next concrete task:** Priority 2, Part 2 — move CAD/Organic topology planning (`compileFastPatchTopology` + `RmfRibbonPlan` unification) into shared C++23 compiled into both EXE and WASM and retire QuickJS `'cad-plan'`.
- **Milestone 2 — Cloner Parity & Shared Spline Path Planner (`2026 20 dec 02:35`, `coreSourceId = 2d447a01a47b0c0713b1b28825c5b0f19fa4b9ba7ba00c62fa7b6c69870ea806`, WASM `sha256-3hlMEuh/uy+GYiZ0STmNV/o7d3XoS2IIiCEPDiTggn4=`):**
  - Added shared C++23 `ClonerPathPlan` (`reset`, `addPolyline`, `totalPlacements`, `sampleFrame`, `1e-10` dedup, cumulative arc-lengths, binary search, coordinate scaling) and `clonerFamilyPivotCancel` (`src/scene/cloner.{hpp,cpp}`), exported `_frame_wasm_cloner_path_create` / `_frame_wasm_cloner_path_destroy` and Mode 6 in `frame_wasm_cloner_placements` (`wasm/wasm_web_accel_api.cpp`, `wasm/CMakeLists.txt`, `wasm/frame_wasm_loader.mjs`). Replaced JS `frameClonerPathPlan` dedup/arc-length/binary-search logic in `index.html` with thin WASM delegation and ensured `dispose()` runs in `finally`.
  - Delivered full Cloner parity across PWA and EXE: nested `Cloner`/`Symmetry`/`Group` family visibility and enabled rules (disabled subtrees pruned; hidden direct-child generators and Object targets evaluated; removed `families.size() == cloneCount` early break); Object Cloner missing-target safety (errors with 0 replicas and rejects export instead of falling back to Radial); target evaluation order supporting reflected `Instance`/generator targets in any node order; custom pivots and authored identity `[0,0,0]` pivot round-tripped in `HASH` (`src/io/hash_codec.cpp`); omitted Web SPL1 `angle approximation` defaults (`10 deg` for splines/non-hardware solids, `20 deg` for `Nut`/`Washer`/`Bolt`, plus `DIN 125`/`DIN 912`) in `paramSolidFromSplineBlob`/`paramSplineFromSplineBlob` (`src/geometry/frame_parametric.cpp`); in-place Make Editable (`Cloner`/`Symmetry` -> `Group` with named `Mesh` children, single Undo/Redo, safe rejection without mutation when errored/overflowed) in both `bakeGeneratorToEntities` (`src/scene/scene_hierarchy.cpp`) and `bakeCloner` (`index.html`); per-owner recoverable failure isolation (`ClonerGood`/`ClonerBad`) including `--ai-pipe` mode calling `syncGpuInstances` (`src/app_frame/main.cpp`); and multi-mesh Surface Cloner cofactor streaming + overflow guards (`src/scene/scene_instances.cpp`, `src/scene/scene_store.{hpp,cpp}`).
  - Verified on RTX 2080 Ti (DPR 1, hardware WebGPU + DX12): `npm.cmd run build:pair` (PASS, promoted `Frame.exe` & `wasm/frame-core.wasm`); `tests/runtime-pair.mjs --large-cloner` (PASS; nested families 7 max delta `2.13e-14`, reflected Instance target 12 max `2.28e-7`, custom pivots radial 6 max `7.11e-15`, transformed helix path 16 max `8.17e-14`, bidirectional `PWA <-> EXE` custom-pivots/helix HASH max `7.11e-15`/`8.17e-14`, Make Editable + Undo/Redo 6 max `0`/`1.42e-14`, `ClonerBad` retained 20 / recovered 10 max `0` on both PWA and EXE, 250,500-copy grid max `8.88e-16`, 11 generator cages max `4.81e-11 mm`, ordered STL max `0.0000191 mm`); `frame_tests.exe` (`SharedPwaCore` 83/83 `2061.732 ms`, `CoreSceneHistoryGeneratorsAndCommands` 78/78 `2.162 ms`, `Dx12Hardware500k` 245/245 `901.951 ms` with `0.929 ms` CPU / `0.880 ms` GPU / `98.2%` culled / `20,000` marquee hits beyond slot `1,048,576`, `Stage2MaterialsAndGpuRmfSplinePatch` 22/22 `2881.897 ms` with `unique-patches.hash` 2304 cells -> 127,423 verts / 196,883 tris in `8.661 ms`); `tests/wasm-web-accel.mjs --verbose` (16/16 PASS, 0 B growth at `16.0 MiB` over 50 iterations, Surface Cloner 50k JS `7.92 ms` vs WASM `5.11 ms` `1.55x`); `tests/syntax.mjs` (16/16 PASS `652 ms`); `tests/replicas-instances-cpu.mjs` (3/3 PASS `266 ms`); `tests/performance-cpu.mjs` (28/28 PASS `1268 ms`); `tests/replicas-instances-browser.mjs --headless` (42/42 PASS `13041 ms`); `tests/web-sync-contract.mjs` (4/4 PASS); `npm.cmd run test:pair -- --artifacts-only` (PASS).
  - Remaining host-specific behavior: adaptive spline sampling (`samplePwaPaths` / `FrameSplineKernel`), generator cages (`Sweep`/`Lathe`/`Extrude`), Organic `SplinePatch` tessellation, shading/input/GPU scheduling, and the pre-existing 27 legacy diffs in `shared.native-legacy`.
  - **Next concrete task:** Priority 2 — move adaptive spline sampling, generator cages, and CAD topology planning into shared C++23 compiled into both EXE and WASM.
- **Unified bounded-memory Surface Cloner sampler (`2026 20 dec 01:48`, `coreSourceId = 19c65cbaed9bca84b551cb183a44f6e04049eb349bd09902a0d274b920936f95`, WASM `sha256-mEUTg5s0jFRbfCaRuYjrdHagpPGU/wMRUlbq7wiqPJ0=`):**
  - Added shared `lcg32Jump`/`lcg32Advance` (`src/core/math.hpp`), range/continuation surface sampler `sampleSurfacePointsLcgContinue`/`sampleSurfacePointsLcgRange` (`src/geometry/canonical_mesh.{hpp,cpp}`), and shared cofactor measure + rigid right-handed surface frame builders `buildSurfaceCofactorMeasure`/`surfaceSampleWorldFrame`/`surfaceSampleToClonerFrame` (`src/scene/cloner.{hpp,cpp}`), preserving independent 3-draw surface and 9-draw random PSR LCG streams.
  - Exported `frame_wasm_surface_sample_points_range` (64-bit lo/hi `first`/`stride`, caller-allocated bounded output, `size_t` overflow guards) and Mode 5 (local surface sample + target/cloner world matrices) in `frame_wasm_cloner_placements` (`wasm/wasm_web_accel_api.cpp`, `wasm/CMakeLists.txt`, `wasm/frame_wasm_loader.mjs`).
  - Replaced `surfaceWorker` in `index.html` with a thin WASM-only paged adapter (`16,384` samples / `768 KiB` max chunk, reusable output buffer, full-page prefix reuse, `AbortError` cancellation), removing the `<= 10,000,000` cutoff, duplicate JS area/LCG sampler, `placementFrame`, and `worldFrames`/`frames` arrays. `surfacePlacements` validates `frameReplicaLayout` via `checkCount` before mutating cache.
  - `src/scene/scene_instances.cpp` now streams single-mesh area Surface Cloner placements in 256-sample stack batches without allocating `samples(maxClones * 6)` or `cloneLocals(maxClones)`, marks cyclic/empty/degenerate Surface Cloner targets as `path.ok = false`, and preserves prior `lastEvaluatedOccurrences_` on failed `syncGpuInstances`. Added `assertExportableVisibleScene()` to `saveSTL`, `saveGLB`, `save3MF`, and `saveIndexedMesh` so visible enabled failed generators/file instances reject export instead of omitting geometry.
  - Repaired `tests/performance-cpu.mjs` (`replicaVisibilityWork` and `scopedReplicaSync` now load the real `FrameWasmCore` via `tests/wasm-browser-core.mjs`); all 343 checks pass. Note `shared.native-legacy` still has the 27 pre-existing legacy DOM/WebGPU/field failures recorded below.
  - Verified on RTX 2080 Ti (DPR 1): `npm run build:pair` (PASS), `tests/runtime-pair.mjs --large-cloner` (PASS; asymmetric reflected 2-family `300`/`600`/`120` max deltas `8.62e-7`/`8.62e-7`/`8.46e-7`, prefix delta `0`, overflow retains prior `20` copies & rejects STL export on both hosts, recovery `12` max `6.75e-7` & prefix delta `0`; 250,500-copy grid max `8.88e-16`; 11 generator cages max `4.81e-11 mm`; ordered STL max `0.0000191 mm`), `tests/wasm-web-accel.mjs --verbose` (16/16 PASS, 0 B growth over 50 iterations, Surface Cloner 50k JS `9.29 ms` vs WASM `5.64 ms`, bit-exact range/stride/high-offset `10,000,007` checks), `tests/replicas-instances-cpu.mjs` (3/3 PASS), `tests/replicas-instances-browser.mjs --only=objectClonerWitch,replicaFeedback --headless` (42/42 PASS; full 1,129,448-tri witch `prepareMs=206.36 ms`, `readbackBytes=20,329,152`, count `200`/`1000`/`50` updates `35.65`/`100.63`/`41.29 ms`, `preparations=1`, `requests=4`, 0 WebGPU errors), `frame_tests.exe` (`SharedPwaCore` 61/61, `CoreSceneHistoryGeneratorsAndCommands` 77/77, `Dx12Hardware500k` 245/245 with `0.868 ms` CPU / `0.887 ms` GPU & `20,000` marquee hits beyond slot `1,048,576`, `Stage2MaterialsAndGpuRmfSplinePatch` 22/22), `tests/web-sync-contract.mjs` (PASS), `tests/syntax.mjs` (16/16 PASS), and `npm run test:pair -- --artifacts-only` (PASS).
  - **Next concrete task:** Priority 1 — finish Cloner parity (nested families, multi-mesh / Vertex / Edge / Poisson targets, pivots, HASH round trips, Make Editable) and continue shrinking handwritten JS into shared C++23.

## December 19, 2026

### Build and check both hosts

- On the provisioned Windows machine run `npm run build:pair`. The command builds speed WASM, updates the shell integrity value, builds the Release editor with static CRT, runs the paired tests and copies the verified candidate to `Frame.exe`. A failed test stops the EXE copy. The workspace may already contain a new shell and WASM at that point. Bump the matching application and service worker versions for each runtime release.
- Run `npm run test:pair` to compare the checked-in files on WebGPU and DX12. The test launches the real editor through `--ai-pipe` and the PWA in a clean browser, compares Cloner matrices, exchanges HASH files directly, exercises polygon deletion and history, checks XPBD and plant geometry, compares 11 generator cages, loads an exported offline HTML Player and verifies startup rejects a valid WASM module with the wrong digest. The PWA and service worker check the digest of the required WASM module. A failed load stops startup.
- `npm run test:pair -- --artifacts-only` runs the portable check. It verifies the EXE source marker, the index and WASM bytes embedded in the web exporter, the shell digest and the running WASM source marker. `diagnostics.frame.coreSourceId` identifies the source files listed by `cmake/CoreId.cmake` in both hosts. It covers the C++ core, editor, WASM bindings and build definitions. This identifies a source revision even when a host compiles only some of the files. It does not attest to DXIL/WGSL output, window handling, compiler flags, GPU execution or full behavioral parity.
- `src/scene/cloner.cpp` computes grid and radial frames and deterministic variation for all distributions. The web adapter reads batches of up to 256 matrices. Sampling and family traversal still belong to each host. This build still imposed a 250,000-copy ceiling on native placement evaluation. The desktop and web hosts can split different shading vertices even with matching triangles and bounds.
- Polygon operations, plant geometry, bark pixels and XPBD steps now use the compiled library in the PWA and HTML Player. Frozen JS oracles live under `tests/reference/`. Desktop polygon editing still has separate adapters and algorithms for some tools. Standard padded Base64 is used for API data on both hosts. Share links keep unpadded Base64URL.
- Browser authoring, transactions, input, WebGPU dispatch and the spline kernel remain in JavaScript. The desktop still embeds the cage kernel through QuickJS. Native DX12 and WebGPU surface tessellation and rendering remain separate. Use `node tests/generator-cage-parity.mjs --desktop` to compare generated cages and see the triangle counts for each renderer.

## December 18, 2026

- The Windows editor, portable CPU tests and WebAssembly build use the source lists in `src/core_sources.cmake`. File watching, PE packaging and Win32 path lookup belong to the host. The standalone exporter embeds the same PWA shell and optimized WASM file served by the service worker.
- Shared C++ algorithms cover polygon graph traversal, geodesic weights, component removal, plant geometry and bark, STL coordinate conversion and welding, spline physics and surface sampling. The PWA worker and main thread dispatch polygon operations through one WASM adapter. JS remains the reference and fallback. Native editing retains its own mesh representation and history. Native complete-file import rejects malformed STL input more strictly than browser import.
- Cloner uses the PWA random sequence, family pivots and surface frames. Morph Solve stops at the PWA residual tolerance. XPBD uses the PWA defaults, damping fraction and pinned mass semantics. Public gravity uses mm/s² and ground coordinates use mm. Native storage uses metres. HASH and physics inspection share configuration serialization. Named pins follow authored vertex IDs across save and reload.
- The Windows editor and portable CPU bridge build profile curves, Sweep, Lathe and Extrude with the production `FrameSplineKernel` from `index.html`. The build embeds the worker's independent-profile merge, planar extrusion and binary SPL1 codec using `cmake/pack_cage.py`. CMake fetches the pinned QuickJS-NG source with SHA-256 verification. The executable needs no JS installation or network for modeling. Only built-in geometry code runs in the private context. No user script, file handle or GPU device enters it.
- Scene Control and frameAI use canonical type names, including plugin-defined types. Interactive generators consume selection and stay empty without inputs. The API accepts explicit inputs. Sweep uses two splines, tangent or parallel movement and no pivot. A relative roundoff tolerance resolves equal-distance anchors before coordinate tie-breaking. The centered Helix, Square, Circle, Polyhedron, Gear and Pulley share the PWA primitive implementation. Text still uses the native font decoder.
- Lathe uses the owner's rigid pivot and angle. Extrude preserves independent profiles, caps, fillets and negative offsets. Planar Extrude also shares triangle generation. Native-only twist, taper, custom direction and Lathe segment controls are no longer applied or emitted. There is no migration. Make Editable converts the same owner to a Spline Patch with editable child splines, then to a polygon. Undo and Redo preserve adopted inputs and lift unrelated children with their world transforms.
- `node tests/generator-cage-parity.mjs --desktop` compares public vertex positions and cubic spans in the hardware browser and standalone EXE. All 11 examples matched within 5e-11 mm. WebGPU and DX12 still tessellate curved patches independently. A one-turn tangent Sweep of a circle yielded 3,940 and 4,932 triangles respectively. No pixel or polygon identity is implied. Standalone WASM file conversion retains its low-level C++ mesh builders. Browser modeling runs the JS worker directly.
- Desktop file loading transfers imported meshes to the editor and rebinds both scene references in one place. A shared OBJ test assigns a material, deletes the imported owner and checks that Undo restores the triangle and the binding. Previously, material pruning could dereference the temporary import vector after it expired.
- The upstream Wave 6 host, atlas paging, recording and modular packaging are retained. Targeted tests cover desktop glyph page selection and quad readback, spline reparent and Undo, named pins, high drag, HASH round trips and 18 rope trajectories against the PWA. Generator, replica, material and physics scenarios cover 302 checks per runtime on the browser, portable bridge and standalone DX12 editor.
- The original JS API suite still reports 27 case errors on the portable bridge, with the same failing cases and messages as the upstream `9733413` build. These include web-specific GPU expectations and differences in native response fields. The legacy suite remains enabled.

## December 17, 2026

- Web Sweep now builds a symmetric two-spline lattice with a geometry-based joint and no pivot input. The independent native C++ Sweep still uses profile and path roles. Web editable cages with matching translated rings can skip cycle search after geometric validation. Ordered planar Extrude profiles share cap triangulation and boundary samples with the spline kernel. Make Editable still resolves an ordinary Spline Patch. These web construction changes do not alter the HASH format.
- Native Scene Control publishes all scene objects with canonical shape and light names. The desktop, portable CPU bridge and WebAssembly builds share the split SceneStore implementation. The standalone editor bundles the versioned web shell, speed-optimized WASM and Atomic overlay.
- Native viewport rendering initializes newly placed color targets before UAV shading. Text quads retain their atlas page. Video writing owns Media Foundation on a dedicated MTA thread and indexes AVI frames for seeking.
- Wave 6 verification passed with 49 native suites (743,761 assertions), 3,030 native bridge checks, 3,155 standalone checks, 2,631 web checks, native HASH interop and 16 syntax checks. The DX12 debug layer still warns about feature queries and reports live objects at shutdown.

## Historical automated qualification

The historical implementation status below is not a current all-features test
certificate. [JS/native testing](../tests/NATIVE_TESTING.md) describes the common
API scenarios, original JS suite reuse, real desktop `--ai-pipe` mode, portable
CTest suites, source-bound build receipts, and measured GCC execution coverage.
Schema rejection coverage is recorded separately from successful behavior.

The regression suite exposes remaining API mismatches and invalid empty Boolean
results in the shipped WASM artifact. Native callback lifetime, numeric/JSON
validation, effective-crease history, and `view.project.point` fixes are covered
by focused CPU regressions; the desktop projection override has the same world-mm
correction. Native source edits do not rebuild the shipped WASM or `Frame.exe`.
Actual Windows/DX12 and browser WebGPU qualification requires those dedicated
hardware lanes. `tests/web-sync-contract.mjs` checks shader source constants and
HASH interoperability; its source inspection is not shader compilation or a GPU
execution pass.

Журнал архитектурных, форматных и шейдерных контрактов, синхронизированных между нативным DX12-движком (`native/`) и веб-версией Frame (`index.html`).

> **Правило работы:** при изменении общего формата, геометрии, камеры или шейдерной математики обновлять оба движка и подтверждать паритет тестами `tests/web-sync-contract.mjs` и `native/build/<cfg>/frame_tests.exe`.

---

## Статус синхронизации

| ID | Область | Суть изменения | Направление | Статус |
| --- | --- | --- | --- | --- |
| SYNC-001 | `SplinePatch` | Зафиксирован data-only контракт (`SPL1 AuthoringBlob → CanonicalMesh`) в `native/src/geometry/spline_patch.{hpp,cpp}`: кодек `SPL1` (`0x31504C53`), все 27 `SplineShapeType`, Gregory 2..5-сторонние патчи + ear-clip плоские крышки, аналитические нормали, face-varying `PatchUvTable`, signed-volume ориентация замкнутых оболочек, `splinePatchLodChain`, биты рёбер клетки в `GpuVertex::edgeFlags`, генератор `SplinePatchGenerator : IGeometryGenerator`. | Web → Native | Реализовано и проверено |
| SYNC-002 | Precision / Camera | В `index.html` внедрена Float64 origin-relative упаковка матриц `ObjectFrame` (бит `flags.x & 2u`, хелпер `objectCenterOffset` в `POSE_WGSL`), сплайновых клеток (`writeSplineDisplayFrame`), GPU snap readback и `FramePathTracer` (точный Float64 `-(inv3x3 * (t - origin))` без катастрофического сокращения). Публичный 144-байтный `cameraUniform` и `CAMERA_RELATIVE_WGSL` для плагинов сохранены без изменений. | Native → Web | Реализовано и проверено |
| SYNC-003 | Шейдеры (`Slang`) | Созданы общие Slang-модули `native/shaders/shared/frame_pbr.slang` (multi-scatter GGX BRDF, Smart Glass, Smart SSS, точный AgX tonemap с матрицами inset/outset из `index.html`, Oct16 normal pack/unpack) и `native/shaders/shared/frame_curvature.slang` (`curvTriII`, `curvEigen2`, `curvTransformMetrics`, `curvHeatmap`), плюс `wgsl_exports.slang`. Сборка `CMake` компилирует их одновременно в DXIL SM 6.6 (`visbuf_shade.slang` + `ShadingMode::Curvature`) и WebGPU WGSL (`shaders/wgsl/frame_pbr_shared.wgsl`, `frame_curvature_shared.wgsl`). | Shared (`Slang → DXIL/WGSL`) | Реализовано и проверено |
| SYNC-004 | Формат `HASH` | Реализован полный бинарный кодек `HASH` v1 в `native/src/io/hash_codec.{hpp,cpp}` и беззависимостный RFC 1952/1951 `gzip_codec.{hpp,cpp}`: все 26 GUID `K.*`, типы `0/3/4/5/6/7/8`, флаги `ZIP(256)`/`PREDICT(512)`/`CHUNKED(1024)`, точные предикторы `Float32`/`Uint32`, дерево `FrameValue` (теги `0..14`), двусторонний `importHashToScene` / `exportSceneToHash` с материалами (`frameMaterialKeys[0..19]`), иерархией, `SPL1` и CLI `--open=<path.hash>` в `frame_native.exe`. | Bidirectional | Реализовано и проверено |
| SYNC-005 | Floating Origin Sector | Секторная схема `kRebaseRadius = 128 м` (`128000 мм`) синхронизирована в `native/` и `index.html` (Modeling Viewport `syncFloatingOriginSector` + `FramePathTracer.syncFloatingOrigin`): 0 ребейзов при обычном орбите внутри 128 м, бесшовный ребейз всех активных/пассивных видов на > 128 м, точность `Float32 < 0.015 мм` на 10+ км (`0.000013 мм` в Modeling Viewport и `0.000046 мм` в PathTracer на 10 км). Телеметрия доступна в `canvas.dataset.floatingOrigin` и `window.frameAI.call('diagnostics.frame')`. | Native → Web | Реализовано и проверено |
| SYNC-006 | GPU RMF-Ribbon `SplinePatch` | В `index.html` (коммит `47481f3`) внедрён единый GPU-движок поверхностей `SplinePatch` на RMF-Ribbon с per-edge сабдивижном. В `native/` реализованы платформо-независимые `IGpuGeometryGenerator` (`native/src/geometry/gpu_geometry_generator.hpp`) + `RmfRibbonPlan` (`rmf_ribbon_plan.{hpp,cpp}`: 2..5-сторонние кривые патчи, смешанный per-edge сабдивижн, 6+-угольные плоские крышки, замкнутая ориентация), Slang SM 6.6 compute-шейдеры `native/shaders/spline_rmf_ribbon.slang` (`csPrepEdges` / `csPrepCells` / `csEvalAliases`) и DX12 Async Compute Queue генератор `Dx12SplinePatchGenerator` (`native/src/render/gpu_spline_patch.{hpp,cpp}`), записывающий `GpuVertex[]` прямо в VRAM без CPU-readback (`unique-patches.hash`: 2 304 ячейки → 112 896 вершин, 165 888 треуг. за ~3.4 ms на RTX 3060). | Web → Native | Реализовано и проверено |
| SYNC-007 | Zero-AS Meshlet Cull + LOD1 | В `native/` убран Amplification Shader: переход на упакованный Compute Meshlet Cull + Direct `MS+PS` (`SV_CullPrimitive` для замкнутых тел и sub-pixel reject) + опциональный source-owned LOD1 (<10 px только в Solid вьюпорте, аналог 12 px preview для Plants в вебе). Ускорение худшего сценария на 382k видимых объектов: `13.1 ms → 4.44 ms` (198–225 FPS на RTX 3060). | Native only (DX12) | Реализовано и проверено |
| SYNC-008 | DXR 1.1 Path Tracer + DLSS-RR | В `native/` реализован аппаратный DXR 1.1 `RayQuery` Path Tracer (`shaders/dxr_pathtrace.slang`, `dxr_resolve.slang`, `src/render/dxr_{accel,pathtracer}.*`) поверх общего `shaders/shared/frame_pbr.slang` (Smart Glass thin/solid Snell+Beer-Lambert, Smart SSS local-BLAS thickness probe, AgX tonemap, `K.faces`, WIC bindless, Floating Origin TLAS) + NVIDIA Streamline `v2.14.16` (`src/gpu/streamline_bridge.*`: DLSS-RR / DLSS-SR / Reflex / авто-детект DLSS-G) + Progressive A-Trous fallback и композитинг `Render`/`Render+Wire` без сброса аккумуляции на hover/select. | Shared (`frame_pbr.slang`) + Native DX12 | Реализовано и проверено |
| SYNC-009 | Dual-Mode GPU `SplinePatch` (`CAD` + `Organic`) | Перенесены обновления `SplinePatch` из `index.html` (`cee94b8` + `cef0e61`): режимы `CAD` (3-pass RMF-Ribbon, 16-step интеграл поворота касательной, `applyNormalTwistSubdivs`, прогрессивные 2:1 концентрические переходы, сохранение узких 1-row полос, симметричная сшивка и плоские крышки с отверстиями через 2D ear-clipping) и `Organic` (`subdivision 1..256` с лимитом `kFastPatchMaxQuads = 2,000,000`, 1-pass compute-шейдер `csOrganicEval` в `spline_rmf_ribbon.slang` -> `rmf_organic_eval.dxil` для 16-pt Ferguson quad / 10-pt Farin tri / digon / Charrot-Gregory pent / flat cap), Auto LOD-цепочка `1..256` и живая интеграция `Dx12SplinePatchGenerator` в `frame_native.exe` на `ComputeQueue`. | Web → Native | Реализовано и проверено |
| SYNC-010 | Полное ядро Frame Core (`Full Parity`) | Реализован полный паритет ядра Frame в `native/`: все 27 канонических `SplineShapeType` (параметрические тела, DIN-крепеж `Bolt`/`Nut`/`Washer`, `Text`/`Gear`/`Pulley`/`Helix`/`Polyhedron`), 16 процедурных растений `FramePlants`, объёмный SDF/Dual-Contouring `Unite`, `Target` (+X кратчайший поворот), многоосевая `Symmetry` (X/Y/Z 2/4/8), `Surface Cloner` + детерминированный `Random PSR`, теги `MorphTag`/`SplinePhysicsTag`/`CurvatureTag`, расширенные полигональные и сплайновые инструменты, I/O (`PLY`/`VTK`/`3MF`/`SVG`/`DXF`/`.gltf`+morph+anim), `Solid`/`Render`/`Off` × `Isoparms`/`Wire`/`Off`, Viewport Smart Glass, `SceneDocStore`, `AuthorDataStore` (CAS + tombstones) и JSON-мост `frameAI`. Проверено на реальных сложных веб-фикстурах (`spline-surface-zoo.hash`, `engineering-zoo-1000.hash`, `boolean-meltus8.hash`, `forest-100m.hash`, `october25-render.hash`, `stock-sedan.hash`). | Bidirectional | Реализовано и проверено |
| SYNC-011 | Полный функциональный паритет ядра (`Stage 3.10`) | Доведены до полного паритета с `index.html`: 591-глифовый шрифт Droid Sans (`frame_font_data.hpp`), полные DIN `M1.6..M30`, Hermite QEF Dual Contouring `Unite`, все 9 режимов шейдинга в `HASH` v1 (`render`/`render-wire`/`render-isoparms` после 6 legacy), потоковая запись `kFlagChunked` (>1.5 MiB) и сохранение `unknownRecords`, экспорт/импорт 11 форматов (включая STEP AP214 + `POLY_LOOP`, многокомпонентный 3MF, SVG `A/S/T`, DXF `SPLINE`/`BULGE`, standalone `.gltf`, HTML 3D Player), `CustomProperty` + `PointDeformTrack` анимация и 1D/2D/3D Curves Editor, `MorphMode::Solve/Edit` + glTF skin baking, `FrameFields` (CAS), декларативный `frame.scene-control`, `frameAI` `$ref` batching + `measure.gap`/`diagnostics.normals` + CLI `--ai-pipe`. | Bidirectional | Реализовано и проверено |
| SYNC-012 | Core Fidelity, 500k Perf Recovery & True `index.html` Parity (`Stage 3.11`) | Восстановление 500k perf (`1.661 ms` Solid / `1.865 ms` Solid+Iso), WBOIT + GGX IBL, Native Line Pass, Quad-View DXR, Detached Viewports & Tool Windows, Win32 `WM_POINTER*` touch, Auto-Split/Rejoin неизменяемого `Default`, 32-пресетный `FrameNormalMaps`, Cubic UV Box `K::projection`, multi-`CurvatureTag` + бинарный `K::faces`, канонический веб `K::camera` (27-Float64 `validNativeCamera`), `K::light` (3-Float64 Kelvin/intensity/radius), полный конверт `FrameAuthorData` (`records`/`retired`), `parameters.animation` + `global.frame/total`, реальный WebGPU `index.html` HTML Player (`window.frameHTMLPlayer`), аналитический STEP AP214 (`SPHERICAL`/`CYLINDRICAL`/`B_SPLINE_SURFACE_WITH_KNOTS`), `SceneDocStore` diff-undo + 1s word-coalescing + 4M UTF-16 cap, рекурсивный `FileInstance` с детекцией циклов и `isRuntimeExternal`, все **120** канонических инструментов `window.frameAI` (`frame_ai_tools.cpp`), WASM-чистый `PluginHost` (`plugins/*/manifest.json`), декларативный рантайм формул `Scene Control` и веб-совместимый Share URL `#scene=v1.<base64url(gzip(hash))>`. | Bidirectional | Реализовано и проверено |
| SYNC-013 | Единое C++23 WASM-ядро в Web PWA (`Stage 5 Phase 1+2`) | Платформо-независимое C++23 ядро (`core`/`geometry`/`scene`/`io` + `meshoptimizer`, `-O3 -flto -msimd128 -fno-exceptions -fno-rtti`, Standalone WASM без Emscripten JS-glue) скомпилировано через портативный Emscripten 7.0.1 (`native/wasm/*`, `native/build-wasm.cmd`) в `wasm/frame-core.wasm` (`1.87 MiB` raw / `511 KiB` Brotli) и интегрировано в `index.html` (`FrameWasmCore` / `window.frameWasm`), `frame-sw.js` (offline cache `CORE`) и `tools/serve.py` (`application/wasm`). Гибридное ускорение `FrameHash` + параллельного пула `hashWorker` (передача скомпилированного `WebAssembly.Module` в воркеры: fused WASM `hashDecodeBlock`/`hashEncodeBlock` для блоков `<=128 KiB`/`<64 KiB` и native `DecompressionStream`/`CompressionStream` + WASM `hashPreparePredict`/`hashRestorePredict` для чанков >128 KiB → `car.hash` 7.1× быстрее), экспорт C++23 ядер (`boolean`, `unite`, `retopoQem`, `isotropicRemesh`, `subdivide`, `taubinSmooth`, `planeSlice`, `splinePatchEval`/`RmfPlan`, `paramSolidFromSpl1`, `uvProject`, `proceduralPlant`, 11-форматный `ioConvert`, `hashToShareUrl`), телеметрия `diagnostics.frame.wasm`, graceful-пропуск в standalone HTML Player, фикс `BUG-P032` (регистронезависимые физические единицы SVG в `decodeSVG`). | Native → Web (Shared C++23) | Реализовано и проверено |
| SYNC-014 | Ускорение горячих Web CPU-JS подсистем на C++23 WASM (`Stage 5 Phase 3`) | В `native/wasm/wasm_web_accel_api.cpp` и `frame_wasm_abi.hpp` добавлены 25 C-ABI экспортов (67 всего в `wasm/frame-core.wasm`: `1,970.9 KiB` raw / `627.5 KiB` Brotli, `-Os` ядро + `-O3` для `wasm_web_accel_api.cpp` с точным fast-path Clinger для decimal float) и подключены в `index.html` с общим `createWorkerWasmRuntime` и безопасным JS-фолбэком для standalone HTML Player: (1) Path Tracer Child-Pair BVH2 BLAS (`frame-bvh-worker` + sync `<4096` tris), (2) BVH2 TLAS с refit-ссылками, (3) HDR `.hdr` RGBE+RLE декодер и Float16 + 2D CDF упаковщик, (4) XPBD/Verlet физика сплайновых клеток + Higham `polarSO3` вращение ручек (`FrameSplinePhysics`), (5) геодезический Dijkstra для Soft Selection (`polygonWorker`), (6) удаление/компактизация полигональных мешей с UV (`polygonWorker`), (7) Surface Cloner CDF площадей и LCG-сэмплирование (`surfaceWorker`), (8) FastPatch упаковка уникальных рёбер и wire-масок (`compileFastPatchTopology`), (9) UV Unwrap всех 6 веб-методов + `uvStats` и zero-copy веб-контрактные импортеры PLY / VTK / OBJ (`parseInWorker`). Проверено `tests/wasm-web-accel.mjs` (100% паритет на всех 35 реальных PLY/VTK/OBJ фикстурах и 9 подсистемах, ускорения `1.1–19.2×`, `0 B` роста памяти), `tests/pro-w4b-wasm-api-matrix.mjs` (`370/370` контракт) и живыми Chrome WebGPU регрессиями. | Shared C++23 WASM → Web | Реализовано и проверено |

---

## Реестр канонического формата `HASH` v1 (SYNC-004)

- **Заголовок записи (26 байт, little-endian):** `u16 encoding` (`baseType | flags`) + `u8[16] id` (128-bit GUID, XOR-адресация `owner ^ field`) + `u64 payloadByteLength`.
- **Базовые типы (`RecordType`):**
  - `0` (`Bytes`) — сырые байты (`type`, `flags`, `units`, `SPL1` spline blob, изображения).
  - `3` (`Uint32`) — 32-битные беззнаковые (`version`, `indices`, `faces`).
  - `4` (`Ids`) — массив 16-байтных GUID (`all`, `parent`, `materials`, `assets`, `tags`, `maps`, `material`).
  - `5` (`Float32`) — 32-битные float (`positions`, `uv`).
  - `6` (`Float64`) — 64-битные float (`camera`, `matrix[12]`, `pivot[12]`, `parameters[20]` материала, `projection`, `light`).
  - `7` (`Text`) — UTF-8 строка (`name`, `path`).
  - `8` (`Value`) — бинарное дерево `FrameValue` (теги `0..14`: null/undefined/false/true/int32/f64/string/array/object/typed arrays; используется для `creaseAngle`, `patchUV`, `physics`, `curvature`/`morph` тегов, таймлайна, `authorData`).
- **Флаги кодирования:** `ZIP = 256` (RFC 1952 gzip), `PREDICT = 512` (3-осевой XOR + 4 байтовые плоскости для `Float32`; фазовый zigzag-varint для `Uint32`), `CHUNKED = 1024` (блоки по `1.5 MiB` для крупных мешей).
- **26 канонических GUID-ключей (`FrameHash.K` / `frame::hash::K`):**
  `spline`, `version`, `all`, `type`, `name`, `parent`, `flags`, `positions`, `indices`, `camera`, `matrix`, `pivot`, `units`, `zero`, `materials`, `assets`, `tags`, `parameters`, `maps`, `path`, `image`, `material`, `faces`, `projection`, `uv`, `light`.
- **Материалы (`K.materials` → `address(uid, K.parameters)`):** 20 `Float64` значений по канонической схеме `frameMaterialKeys` (`index.html` и `native/src/scene/material.hpp`):
  `[h, s, l, emm, rough, metal, opac, bump, opacityChannel, roughChannel, metalChannel, aoChannel, alphaMode, alphaCutoff, aoStrength, heightBump, normalY, ior, sss, sssRadius]`, плюс 8 слотов карт `K.maps` (`frameMapFields`: `albedo, opacity, roughness, metallic, ao, bump, normal, emissive`), встроенные изображения `K.assets` (`K.image`/`K.path`, декодируемые через WIC в DX12 Bindless SRV с мипмапами) и per-triangle маски материалов `K.faces` (упакованные в 8-битный слот `meshletTriangles[24..31]`, с поддержкой authored UV и Frame Cubic Triplanar UV в `visbuf_shade.slang`).
- **Spline Authoring Blob (`K.spline`):** magic `SLP1` (`0x31504C53`), `u8 type (0..26)`, `u16 paramCount`, `bool hasData`, затем `SplineCageData` v2/v3/v4 (`vertices`, `segments`, `sequences`, `freeHandles`, `sourceCells`).

---

## Общие Slang-модули (`Slang → DXIL + WGSL`, SYNC-003)

| Исходник Slang | DXIL (SM 6.6) | WebGPU WGSL | Покрытие |
| --- | --- | --- | --- |
| `native/shaders/shared/frame_pbr.slang` | `visbuf_shade.dxil`, `shared_pbr_eval.dxil` | `wgsl/frame_pbr_shared.wgsl` | Multi-scatter GGX BRDF, Smart Glass (Fresnel + Beer-Lambert), Smart SSS slab, AgX tonemapping (inset/outset + punchy look), sRGB, Oct16 normals |
| `native/shaders/shared/frame_curvature.slang` | `visbuf_shade.dxil`, `shared_curv_eval.dxil` | `wgsl/frame_curvature_shared.wgsl` | Rusinkiewicz II-tensor (`curvTriII`), собственные значения (`curvEigen2`), трансформация метрик (`curvTransformMetrics`), тепловая карта (`curvHeatmap`), `ShadingMode::Curvature` (клавиша `5`) |

---

## Проверки и регрессия

- **Веб CPU-контракты и кросс-движковая синхронизация:**
  - `node tests/web-sync-contract.mjs` — Floating Origin Sector (Modeling Viewport + PathTracer, `< 0.015 мм` на 10 км), Slang DXIL/WGSL паритет, двусторонний бинарный round-trip `Web FrameHash ↔ Native C++ hash_codec`.
  - `node tests/camera-relative-depth.mjs`, `tests/camera-shader-order.mjs`, `tests/spline-depth.mjs`, `tests/spline-palette.mjs`, `tests/perspective-clipping.mjs`, `npm run test:hash:cpu`.
- **Веб GPU-проверки (Chrome WebGPU):** `tests/plain-polygon-lines-browser.mjs --headless`, `tests/surface-wire-pan-browser.mjs --headless`.
- **Нативные тесты и DX12 железо:** `native/build.cmd RelWithDebInfo && native/build/RelWithDebInfo/frame_tests.exe` (включая загрузку реальных веб-фикстур `models/car.hash`, `models/human-female-1-standing.hash`, `tests/scenes/spline-surface-zoo.hash` [WIC bindless PNG], `tests/scenes/october25-connected.hash`, `tests/scenes/october26-cube.hash`, `tests/scenes/component-square.hash`, `tests/scenes/unique-patches.hash` [165,888 tris из 2,304 ячеек: CPU Gregory + DX12 ComputeQueue GPU RMF-Ribbon], `tests/scenes/morph-hands.hash`, Editor Core [CommandBus/Gizmo/Polar/Click-Stack/Expr], DX12 MaterialSystem/`K.faces`, DX12 500k VisBuf + GPU Marquee + `ShadingMode::Curvature`).

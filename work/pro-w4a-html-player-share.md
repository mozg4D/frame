# W4A: Standalone HTML Player and Share URL interoperability

## Result

**FAIL: 446 checks passed, 121 checks failed; no harness or prerequisite failure.**
The failures are reproducible product-contract findings, not expected failures
hidden behind `xfail`. Several checks exercise the same defect through HTML,
Web-to-Native Share, and Native-to-Web Share; **121 is an assertion count, not a
count of distinct defects**. No P0 finding was demonstrated.

The complete Linux run on 2026-12-05 started at `17:14:09.096 UTC` and finished
at `17:14:46.988 UTC` (37.892 seconds). The suite returned exit code **1** and the
main C++ bridge shut down with code **0**, without a protocol error. All eight
fixtures passed the actual Web HASH metadata preflight before comparison.

| Check group | PASS | FAIL |
| --- | ---: | ---: |
| Harness scanner and eight fixture preflights | 9 | 0 |
| HTML export and comparison matrix | 253 | 51 |
| `#scene=v1.` Share matrix | 102 | 50 |
| Legacy `#hash=` routing | 2 | 5 |
| Invalid URL rejection, scene preservation and recovery | 52 | 12 |
| Packed/decoded limits, encoder limits and resource chunks | 28 | 2 |
| Missing application template | 0 | 1 |
| **Total** | **446** | **121** |

Failed assertions comprise 72 P1 checks and 49 P2 checks. Priorities describe
the tested consequence: P1 covers lost scene state, missing required assets,
failed loading, or replacement of a scene by an input that should be rejected;
P2 covers metadata, protocol, size-limit and packaging inconsistencies.

Only [the new Node suite](../tests/pro-w4a-html-player-share.mjs) and this report
are task changes. `index.html`, `native/src/`, existing helpers and build files
were not edited. Build output and the meshoptimizer dependency are ignored.

## Reproduction and build

The requested branch preparation was executed:

```sh
git fetch origin && git checkout -B pro/w4a origin/main
```

Tested application baseline:
`ed03e2d2db7b74a536278f225ab3791ff839c13f`
(`fix(dx12): serialize root signature via ID3D12DeviceConfiguration for standalone Frame.exe`).
Both `AGENTS.md` and `native/AGENTS.md` were read before implementation.

The CPU bridge was built with CMake 4.5.1, GCC 14.2.0, C++23, and Release
configuration. meshoptimizer is the clean `v1.3` checkout at
`9e1f07b159d3cb777f1c67ed31fc11fd117986f4`. The actual build reused a verified
local checkout through `git clone --no-hardlinks --branch v1.3`; a fresh setup
can obtain the same tag as follows:

```sh
git clone --depth 1 --branch v1.3 https://github.com/zeux/meshoptimizer.git native/third_party/meshoptimizer
cmake -S native -B native/build/cpu -DFRAME_CPU_TESTS_ONLY=ON -DCMAKE_BUILD_TYPE=Release -DFRAME_MESHOPT_DIR="$PWD/native/third_party/meshoptimizer"
cmake --build native/build/cpu --target frame_core_bridge -j 3

node --check tests/pro-w4a-html-player-share.mjs
node tests/pro-w4a-html-player-share.mjs --report=/tmp/pro-w4a-reviewed.json
```

Runtime: **Node v24.22.3, Linux x64**. No npm dependency was added. The suite
requires Node 22 or newer and uses the repository's existing
`hash-codec-fixture.mjs`, `scene-data-runtime.mjs`, and `native-bridge.mjs`.
The actual executable was `native/build/cpu/frame_core_bridge`, 6,909,120 bytes,
SHA-256 `ee51d0547f88388ac628bec34be801f9f89feac80437ade91e6740fc63323f33`.

Bridge discovery tries `--bridge=...`, `FRAME_NATIVE_CORE_BRIDGE`, conventional
CPU/Release/RelWithDebInfo/Debug build locations, a bounded recursive search of
`native/build`, then `PATH`. Both `frame_core_bridge` and
`frame_core_bridge.exe` names are supported. An explicit missing executable
fails as a prerequisite error instead of silently choosing another build.
Windows discovery is implemented; this qualification run was Linux only.

Focused reproduction examples:

```sh
node tests/pro-w4a-html-player-share.mjs --section=matrix --case=cameras-environment
node tests/pro-w4a-html-player-share.mjs --section=matrix --case=unicode-doc
node tests/pro-w4a-html-player-share.mjs --section=invalid
node tests/pro-w4a-html-player-share.mjs --section=limits
node tests/pro-w4a-html-player-share.mjs --section=fallback
node tests/pro-w4a-html-player-share.mjs --bridge=/absolute/path/frame_core_bridge
```

Default `--section=all` includes the actual 512 MiB boundary probes. Each large
decoded-size probe runs sequentially in a fresh timed process; constants are
not reduced for the test. The JSON report records selections so a focused run
cannot be mistaken for a complete one. Exit codes: **0** all selected checks
pass; **1** product failures; **2** missing prerequisites or harness failure.
The optional JSON report and redirected logs are run artifacts, not additional
repository deliverables.

## What executes, and what is qualified

The Web side extracts and executes the shipped `frameSaveHTML`,
`framePlayerAssets`, `createFrameHTMLPackage`, `frameShareURL`,
`frameDecodeShare`, the `scene.open` URL handler and startup `start` function.
It also executes the actual HASH metadata/appearance preflight,
`createFrameSplineCodec`, and `FrameSpline.restore`. Source-boundary assertions
make an incompatible extraction fail explicitly. The source files are hashed
at entry and checked again at completion.

Host adapters provide a ready HASH snapshot, deterministic IDs, local fixture
resource bytes, minimal DOM operations and API recording. The actual empty
`FramePlugins.exportResources` path runs, including its two JSON catalogues.
No plugin is activated. The renderer, GPU uploads, authoring save queue and
unused plugin discovery are outside this CPU gate; HASH authoring data is
validated by production preflight, not by an unconditional mock success.

The Native side invokes the real JSON-RPC `scene.open`, `scene.export`,
`scene.share`, `scene.inspect`, `scene.new` and `scene.create` commands through
the compiled bridge. Export byte counts and SHA-256 digests are validated;
transfer handles are released. HTML reaches
`io::exportSceneToHtmlPlayerBytes` in
[extra_io.cpp](../native/src/io/extra_io.cpp). This is evidence for that exporter
and the core API paths, not a claim that the Windows GUI passed a test.

For each HTML output, the suite parses raw script/style elements correctly,
compiles every executable inline script, requires the original application
scripts/styles to remain unchanged, and executes the injected Player
bootstrap under a `file:` location with network access rejected. It decodes
the embedded HASH, validates every expected resource, checks Blob URL aliases,
tests data escaping, verifies cleanup of encoded chunks/manifest, and bounds
the output size against the pristine source plus base64 payload and overhead.

"Zero external resources" means no active unembedded resource reference in
HTML attributes or CSS, and no external network origin admitted by the Player
CSP. Inert source URLs, XML namespaces, documentation strings and hyperlinks
inside application source are not misreported as CDN dependencies. Bootstrap
execution, syntax and policy structure are verified; **actual browser CSP
enforcement, full application startup, WebGPU/DX12 pixels, material appearance,
interactive playback and Windows EXE behavior are not qualified here**.

## Eight-scene matrix

All sizes below are exact bytes from the complete run. Fixtures are generated
in memory from shipped codecs, with deterministic owner/asset IDs and a
distinct valid 27-value global camera, four viewport shading codes, independent
display/rescale units and Doc content. Across the matrix, all nine shading
codes and all seven unit indices are exercised.

| Fixture | Owners | Authored coverage | Input HASH | Web HTML | Native HTML |
| --- | ---: | --- | ---: | ---: | ---: |
| `primitives` | 7 | Cube, sphere, cylinder, tube, bolt, nut, washer; translations | 2,229 | 4,878,720 | 4,879,216 |
| `spline-patch` | 4 | CAD and Organic patches; curved closed cages, handles, sequences, accuracy and subdivision | 1,944 | 4,878,342 | 4,877,584 |
| `materials-embedded` | 2 | Mesh and cube, 20 PBR channels, eight-slot map tables, transparency, embedded PNG | 3,328 | 4,880,196 | 4,879,388 |
| `cameras-environment` | 4 | Sphere; cameras with off/default/image environments, external image, samples, resolution and navigation setting | 1,831 | 4,879,391 | 4,877,464 |
| `animation` | 1 | Three position keys at frames 0/30/60, evaluated pose and playhead 17, timeline end 240 | 821 | 4,876,842 | 4,877,228 |
| `hierarchy` | 6 | Four nested groups, shear, custom pivots, cube and instance reference | 2,566 | 4,879,171 | 4,878,764 |
| `unicode-doc` | 2 | Cyrillic, Japanese, emoji, combining marks, U+2028/U+2029, hostile names/Doc/filename | 1,089 | 4,877,316 | 4,876,767 |
| `mixed-resources` | 6 | Hierarchy, textured mesh, outlined Cyrillic text, Organic patch/cage, camera and declared SVG resource | 3,079 | 4,881,745 | 4,878,500 |

The hostile text contains literal `</script>`, an attempted injected script,
double and single quotes, `&`, `<` and `>`. Owner names and Doc survive both
exporters without executing the payload. Web also preserves the hostile
filename; Native substitutes a fixed name (W4A-09).

The matrix compares exact owner identities/order, names, parents, instance
references, Doc, geometry indices, texture data/path references and animation
key metadata. Numeric geometry/affine comparisons have explicit tolerances;
camera/shading/unit checks remain independent so a missing camera does not
hide other defects. Material maps exercise two populated slots and six empty
slots; this is not coverage of every image format or every shading channel's
rendered effect.

Spline approximation is compared through the real restoration logic: an
angle stored in cage data need not be duplicated in the parameter table.
Animation keys, frame 17, total 240 and the evaluated frame-17 transform all
pass. The `frame.player-assets` author-data declaration also survives every
fidelity path; its declared resource bytes are missing from Native HTML.

Each Web v1 URL is decoded locally and imported into a distinct Native
sentinel scene. The resulting Native HASH and Native-generated URL are read
by Web, followed by another Web-to-Native cycle. Canonical encoding,
base64url pad bits, gzip signatures, no `+/=` in generated payloads and
post-Native stability all pass. Semantic preservation still fails for the
specific state listed below; a stable lossy round trip is not a fidelity pass.

## Findings

### P0

None observed. No arbitrary script execution, bridge crash or protocol
corruption was demonstrated by the selected fixtures and invalid inputs.

### P1 — scene fidelity and loading

| ID | Finding and observed consequence | Reproduction / evidence |
| --- | --- | --- |
| **W4A-01** | Native HTML and core Share/HASH export omit global `K.camera`. All 23 camera/layout values and the four viewport shading codes disappear. All eight fixtures fail in Native HTML and both Share directions: 48 assertions. | `--section=matrix`; `*/viewport-camera`, `*/four-view-shading`. `exportSceneToHtmlPlayerBytes` passes `nullptr`; core `scene.export`/`scene.share` omit/pass a null camera. `exportSceneToHash` writes `K.camera` only with a camera pointer. Import retains only the first shading code when no camera is supplied. Sources: [extra_io.cpp](../native/src/io/extra_io.cpp), [frame_ai_tools.cpp](../native/src/editor/frame_ai_tools.cpp), [hash_codec.cpp](../native/src/io/hash_codec.cpp), owning symbols above. |
| **W4A-02** | Native HTML does not package required resources. Every fixture lacks `plugins/index.json` and `plugins/icons.json`; camera/mixed fixtures also lack the path PNG, and the mixed fixture lacks the declared SVG. Their Native manifests have zero auxiliary resources. Ten assertions fail. | `html/*/native/plugin-catalogues` and `html/{cameras-environment,mixed-resources}/native/all-resource-bytes`. Native `exportSceneToHtmlPlayerBytes` builds the HASH and stock-asset list only. Web `frameSaveHTML` and `FramePlugins.exportResources` package these dependencies. The declaration itself is preserved. No plugin-object or linked-assembly fixture was executed, so those additional paths are not claimed as tested. |
| **W4A-03** | Camera `environment: 'off'` becomes `'default'` after Native. Web's default omission is valid, but Native initializes a different default. | `--section=matrix --case=cameras-environment`; the collected `shapes-cages-and-camera-environment` differences show off-to-default in Native HTML and both Share paths. Web `definitions.render` / `FrameSpline` codec use `off`; Native `CameraParams::environment` defaults to `default` in [scene_store.hpp](../native/src/scene/scene_store.hpp), and `importHashToScene` only overrides an explicitly stored parameter. |
| **W4A-04** | Boolean `realtime during navigation: false` is re-emitted by Native as the string `'off'` on all three authored cameras. The actual Web restore retains this wrong type. | Same three aggregate shape/camera assertions as W4A-03, not three additional failures. Native `exportSceneToHash` camera branch uses `std::string`; Web `definitions.render` specifies a boolean. Web camera render settings test `!== false`, so the string is not equivalent to disabled navigation rendering. This behavioral implication follows from source; GPU rendering was not run. |
| **W4A-05** | Web does not load legacy `#hash=` URLs. API open rejects them as an unsupported file; startup ignores the fragment and creates one empty scene. Both raw-HASH and gzipped-HASH legacy links work in Native. | `--section=invalid`; four `legacy/{raw,gzip}/web-{open,start}` failures. Web `scene.open` and `start` inspect only the `scene` fragment parameter. No legacy Web encoder is invented in the test: the compatibility probes use deterministic base64url raw/gzip payloads. |
| **W4A-06** | Six malformed/noncanonical v1 inputs are accepted by Native and replace a distinct current scene. Web rejects all six before installation. This violates the requested rejection/preservation contract; it does not demonstrate random corruption or a crash. | `--section=invalid`; reserved gzip flags, internal `=`, internal space, trailing `=`, standard base64 alphabet, and unversioned raw HASH under `#scene=`. Each has a P2 rejection failure and a P1 scene-preservation failure. Native `decodeBase64Url` accepts `+/`, skips padding/whitespace and treats `v1.` as optional; `importShareUrlToScene` permits raw HASH; `gzipDecompress` does not reject the reserved flag bits. Sources: [hash_codec.cpp](../native/src/io/hash_codec.cpp) and [gzip_codec.cpp](../native/src/io/gzip_codec.cpp). All recovery checks pass after reopening the sentinel. |
| **W4A-07** | With no discoverable `index.html`, Native reports successful HTML export but returns the geometry-only Canvas fallback without the Player manifest or embedded HASH. Authored scene behavior cannot round-trip from that output. | `--section=fallback`; `html/missing-template/authentic-player-or-explicit-error`. A separate bridge runs from an empty temporary repository root. `exportSceneToHtmlPlayerBytes` searches a small set of working-directory-relative paths and a hardcoded Windows path, then enters its lightweight fallback. The gate requires either an authentic Player or an explicit export error. The temporary directory and bridge are cleaned up. |

The Player's intended presentation policy opens the saved Perspective view
full-page. W4A-01 checks preservation of the saved HASH camera record; it does
not misclassify that intentional presentation policy as a layout defect.

### P2 — protocol, metadata and packaging

| ID | Finding and observed consequence | Reproduction / evidence |
| --- | --- | --- |
| **W4A-08** | Native collapses independent display/rescale units to two copies of the display unit. All eight fixtures deliberately use different valid values; 24 assertions fail across HTML and both Share directions. | `*/display-and-rescale-units`. `importHashToScene` reads only `doc.units[0]`; `exportSceneToHash` writes `{savedDisplayUnit(), savedDisplayUnit()}` in [hash_codec.cpp](../native/src/io/hash_codec.cpp). |
| **W4A-09** | Native core HTML export ignores the requested scene name and always embeds `Frame Scene.hash`; Web preserves the requested name. Eight assertions fail. | `html/*/native/export-name`. The `scene.export` HTML branch in [frame_ai_tools.cpp](../native/src/editor/frame_ai_tools.cpp) passes literal `"Frame Scene"`. Object and Doc escaping pass; this API path cannot validate Native handling of the supplied hostile title because it discards it. |
| **W4A-10** | Native HTML retains unembedded `./frame-icon.svg` and `./manifest.webmanifest` head references. Web removes them. All eight Native outputs violate the zero-external-resource-reference requirement. | `html/*/native/zero-external-resources`. `exportSceneToHtmlPlayerBytes` appends the original head unchanged after the bootstrap. The restrictive CSP also passes, so this finding is not evidence that a forbidden network request succeeded in a browser. |
| **W4A-11** | A valid raw legacy link at `https://v1.example/#hash=...` is rejected by Native because version detection scans the entire URL. | `legacy/native-version-is-fragment-local`. `importShareUrlToScene` uses `urlOrHash.find("v1.")`, misclassifying the hostname as a gzip version prefix. The same payload at the normal legacy base passes. |
| **W4A-12** | Both importers accept a valid packed payload of 16 MiB + 1 byte, although both encoders enforce 16 MiB and `AGENTS.md` documents that Share limit. | `limits/packed-16777217/{web,native}`. Web `frameDecodeShare` limits the encoded string to 24 MiB but never checks decoded compressed bytes; Native `importShareUrlToScene` has no compressed-size guard. These are valid gzip streams independently checked with zlib, not malformed gzip probes. Actual decoded 512 MiB boundaries pass. |
| **W4A-13** | **Observed routing inconsistency; deployment impact unverified:** Web generates `https://mozg4d.github.io/frame/`, Native core `scene.share` generates `https://frame.app/`. All eight payload comparisons show the difference. | `report.scenes[].shareBases`; literals in `frameShareURL` and Native `scene.share`. Payload interoperability was tested locally. DNS, redirect behavior and the application currently deployed at either host were not tested, so this is not presented as a proven broken public URL. No failing assertion is added for host inequality alone. |

W4A-06 also accounts for the six P2 `native-rejects` failures. Noncanonical
base64 tolerance by itself is a compatibility/parity issue; the separate P1
checks record the visible scene-replacement consequence under the stricter
v1 rejection contract.

## Malformed URL and limit results

For each of 16 malformed inputs, Web must reject before HASH installation and
without fetching a URL. Native starts with a distinct scene, must reject,
must preserve its full exported-record fingerprint, and must still accept a
subsequent valid import. This prevents a false preservation pass from opening
the same scene that is already present.

| Input category | Web | Native |
| --- | --- | --- |
| Empty v1, unsupported v2, illegal character, one base64 digit | Rejects before install | Rejects and preserves scene |
| Truncated gzip, wrong CRC, wrong ISIZE | Rejects before install | Rejects and preserves scene |
| Raw HASH labelled v1, gzipped non-HASH, gzipped truncated HASH | Rejects before install | Rejects and preserves scene |
| Reserved gzip flag bit | Rejects before install | Accepts and replaces scene |
| Internal padding, internal whitespace, trailing padding | Rejects before install | Accepts and replaces scene |
| Standard base64 alphabet, missing v1 prefix under `#scene=` | Rejects before install | Accepts and replaces scene |

| Boundary | Web | Native |
| --- | --- | --- |
| Packed 16,777,215 bytes (16 MiB - 1) | Accept | Accept |
| Packed 16,777,216 bytes (16 MiB) | Accept | Accept |
| Packed 16,777,217 bytes (16 MiB + 1) | **Accept: FAIL** | **Accept: FAIL** |
| Encoded input above Web's 24 MiB string guard | Reject | No equivalent claim |
| Incompressible outbound fixture: 16,713,935 raw bytes | Emit canonical URL; recover exact extension bytes | Emit canonical URL; recover exact extension bytes |
| Incompressible outbound fixture: 16,779,472 raw bytes | Reject at packed limit | Reject at packed limit |
| Decoded 536,870,911 bytes (512 MiB - 1) | Accept | Accept and inspect sentinel |
| Decoded 536,870,912 bytes (512 MiB) | Accept | Accept and inspect sentinel |
| Decoded 536,870,913 bytes (512 MiB + 1) | Reject with size error | Reject with native command error |

The accepted incompressible encoder probe produced 16,718,118 packed bytes in
Web and 16,715,816 in Native. Differences in HASH normalization/compression
are allowed; the unknown binary record's SHA-256 must survive exactly. The
rejected fixture independently compresses to 16,783,675 bytes with Node zlib.

Exact packed-boundary inputs use legal gzip FCOMMENT padding around a small
valid scene. Exact decoded-boundary inputs stream a valid small HASH plus a
large unknown binary record into gzip. Thus both families control the real
byte boundary without editing production limits. The three large decoded
probes compress to about 522 KB and include a named sentinel for Native
inspection. Child crashes, timeouts and missing tools cannot count as a
successful oversized-input rejection.

All 13 HTML resource round trips pass at sizes **0, 1, 2, 3, 16,383, 16,384,
16,385, 196,607, 196,608, 196,609, 1,572,863, 1,572,864 and 1,572,865 bytes**.
These exercise base64 remainders, the 16 KiB encoding boundary, 192 KiB HTML
chunks and the 1.5 MiB HASH chunk scale through the actual Web package builder
and bootstrap. This isolated resource-boundary probe is Web-only; the Native
matrix uses the eight real exported scene files.

The largest observed Web boundary-worker RSS was 1,277,677,568 bytes. JSON
`rssBytes` is the Node worker's RSS; for Native it excludes the separate C++
bridge process and must not be used to compare engine memory consumption.

## Complete failure accounting

The following stable ID families account for every failed check. The JSON
report generated by `--report` retains the exact assertion messages and
per-check timings; no failure is silently dropped from the process status.

| Failed ID suffix / family | Count | Finding |
| --- | ---: | --- |
| `viewport-camera` | 24 | W4A-01 |
| `four-view-shading` | 24 | W4A-01 |
| `plugin-catalogues` | 8 | W4A-02 |
| `all-resource-bytes` | 2 | W4A-02 |
| `shapes-cages-and-camera-environment` | 3 | W4A-03 and W4A-04 |
| Legacy Web `web-open` / `web-start` | 4 | W4A-05 |
| `native-rejects` / `native-preserves-current-scene` | 12 | W4A-06 |
| `authentic-player-or-explicit-error` | 1 | W4A-07 |
| `display-and-rescale-units` | 24 | W4A-08 |
| `export-name` | 8 | W4A-09 |
| `zero-external-resources` | 8 | W4A-10 |
| `native-version-is-fragment-local` | 1 | W4A-11 |
| `limits/packed-16777217/{web,native}` | 2 | W4A-12 |
| **Total** | **121** | |

## Source identities

These SHA-256 values identify the production code actually executed/read in
the complete run, independently of the later test/report commit.

| Path | SHA-256 |
| --- | --- |
| `index.html` | `89bb427ac60c6bcddede1a1cc746bbba79f1372232609ffc7af262c8fa5acdfa` |
| `native/src/io/extra_io.cpp` | `691aaf2afce9ceabb85b6d0370792cdacf4b816b7266b4e79cb04b50494920fb` |
| `native/src/io/hash_codec.cpp` | `a6955e99b3c80d846ad4a67a89ebc13e059735efda4f72da8160bf16d40ec1d3` |
| `native/src/io/gzip_codec.cpp` | `10a3e88c411a9fcb2e0220b23a39ba0f8df7dee595eda1442769608395101451` |
| `native/src/editor/frame_ai_tools.cpp` | `7fa6c1cb5fad580f15d03b48d9c4c111aae8c8614ce8802cfca142a70538f583` |
| `native/tests/frame_core_bridge.cpp` | `3a250d2b63e8aee609226741df3bd0dea4fef25ca5e19a558944fdb106a35fe2` |

The suite also records every fixture's exact HASH SHA-256, output sizes,
resource-capture requests, Share bases, selected sections, bridge identity and
cleanup result in its optional JSON report. Re-running after a production
change yields a new result; the failures above remain visible until the
underlying implementations satisfy the asserted contracts.

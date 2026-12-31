"""Generate the U1 route register and reconcile it with live and linked evidence."""
import argparse
from collections import Counter, defaultdict
from hashlib import sha256
import json
from pathlib import Path
import re
import subprocess

from architecture import architecture
from contracts import public_rows, WEB, APP, HUB
from links import link_report, digest, BUILD
from sources import read, scan_sources


OUT = Path('tests/results/unified-core')
STAGE = 'U14b'
RECEIPT = Path('native/evidence') / (STAGE + '.json')
# An owner can contain several kinds of work. These are review queues, never
# permission to skip nodes which don't match a known mutation or entry name.
QUEUES = {
    'U9': ('plugin|atomic|program|webview|scene.control|author.data|framefields|documentation',
           'Preserve the extension boundary, revision checks, cancellation and resource lifetime.'),
    'U7': ('file|hash|/io/|import|export|save|load|codec|frame-sw|package|reader|writer',
           'Preserve units, identity, precision, ordering, failure state and bounded streaming on round trip.'),
    'U6': ('anim|timeline|curve[sg]|physics|morph|trajectory|track',
           'Preserve samples, timeline ordering, rest state, cancellation and replay.'),
    'U5': ('material|texture|appearance|normal.map|uv|atlas',
           'Preserve assignments, masks, texture and UV ownership, appearance and Undo.'),
    'U4': ('/geometry/|spline|polygon|patch|unite|boolean|cloner|replica|generator|mesh|plant|cage|belt|stock',
           'Preserve operand selection, transforms, topology, invalidation, geometry lifetime and Undo.'),
    'U8': ('shader|render|view|pick|camera|/gpu/|pathtracer|bvh|grid|light|draw|projection',
           'Preserve visibility, hit order, output, latency and resource budgets on real devices.'),
    'U10': ('collab|frame.ai|frameai|mcp|command_bus|bridge',
            'Preserve admission, identity, capability, typed results, rejection and retry semantics.'),
    'U2': ('undo|redo|history|groupobjects|ungroup|transaction|batch|applynumeric|reparent|moverows',
           'Check one successful commit, stable hierarchy, selection and resource restoration on rollback and replay.'),
    'U3': ('', 'Preserve input intent, defaults, selected roots, transforms, cancellation and history.'),
}
RULES = [(work, re.compile(pattern, re.I)) for work, (pattern, _) in QUEUES.items()]
# Adapter classification is deliberately limited to the individual platform
# calls. Any surrounding input, lifetime or document rule stays pending.
PRIMITIVES = {'document.createElement', 'document.createTextNode', 'document.createDocumentFragment',
              'window.open', 'CreateWindowExW', 'PeekMessageW', 'DispatchMessageW', 'TranslateMessage',
              'GetClientRect', 'SetWindowPos', 'GetDpiForWindow', 'PostMessageW', 'DestroyWindow'}

# Keep a row for the complete expression even if the grammar recovered only a
# subtree. New parser gaps must be reviewed before accepting a new baseline.
RECOVERIES = {
    ('native/shaders/shared/frame_studio.h', '[unroll]'): ('U8', 'Slang panel loop attribute excluded by __cplusplus'),
    ('native/src/editor/selection.hpp', 'enum : u32 { Visible'): ('U3', 'Effective visibility flags'),
    ('native/src/geometry/position_index.hpp', '[[clang::always_inline]]'): ('U7', 'Inline vertex lookup in the Emscripten import loop'),
    ('native/src/geometry/position_index.hpp', 'template<class T>'): ('U7', 'Insert STL and CAD positions through the Emscripten inline specialization'),
    ('native/src/geometry/clearance_kernel.hpp', 'enum : u32 { Visible'): ('U4', 'Candidate membership flags'),
    ('native/src/geometry/spline_authoring.hpp', 'enum : u32 { FirstB'): ('U4', 'Spline end selection'),
    ('native/src/scene/material.hpp', 'MaterialRecord::* member'): ('U5', 'Scalar material parameter binding'),
    ('native/src/scene/material.hpp', 'this->*field.member = value'): ('U5', 'Update validated material parameter'),
    ('native/src/ui/editor_ui_fields.cpp', 'ct->*field, after'): ('U4', 'Capture previous curvature setting'),
    ('native/src/ui/editor_ui_fields.cpp', 'ct->*field = after'): ('U4', 'Edit curvature setting'),
    ('native/src/ui/editor_ui_fields.cpp', 'c->*field = value'): ('U4', 'Replay curvature setting'),
    ('native/src/io/web_io_xml.cpp', 'ry = rx, true'): ('U7', 'SVG circle radius assignment'),
    ('native/src/scene/animation.cpp', 'Params::*... members'): ('U6', 'Capture parameter member pack'),
    ('native/src/scene/animation.cpp', 'params->*members'): ('U6', 'Read authoring member values'),
    ('native/src/scene/animation.cpp', 'next.*(field.first) = field.second'): ('U6', 'Restore authoring member values'),
}


def review_recoveries(scan, sources):
    for path, block, start, end, kind, token in scan.recoveries:
        text = '\n'.join(sources[path].splitlines()[start-1:end])
        for (file, snippet), (work, op) in RECOVERIES.items():
            if file == path and snippet in text:
                yield dict(operation=op, route=block, work=work, disposition='pending',
                           owners=[dict(file=path, line=start, via=snippet)], outcome=QUEUES[work][1],
                           proof='Exercise this expression in a compiled fixture and check its result.')
                break
        else:
            raise ValueError(f'Unreviewed parser recovery {path}:{start} {kind} {token}')


def queue(scope, landmarks):
    path, block = scope['file'], scope['block']
    if path.startswith('plugins/'):
        return 'U9'
    if path == 'frame-sw.js' or path.startswith('tools/file-'):
        return 'U7'
    if path == HUB:
        return 'U10'
    if path == WEB and block in ('frame-native-engine', '(main-ui-authoring)'):
        block = next((name for line, name in landmarks if line <= scope['line']), block)
    for context in (scope['owner'], block + '/' + path):
        for key, regex in RULES[:-1]:
            if regex.search(context):
                return key
    return 'U3'


def lexical_rows(scan, index, dormant):
    landmarks = sorted(((s['line'], s['name']) for s in index['symbols']), reverse=True)
    inactive = {d['file'] for d in dormant if 'file' in d}
    for scope in scan.scopes:
        if scope['file'] in inactive:
            continue  # Separate loader for tests and external consumers.
        shadow = next((d['operation'] for d in dormant if (reg := d.get('registration'))
                       and reg['file'] == scope['file'] and reg['line'] <= scope['line'] <= reg['end']), None)
        groups = defaultdict(list)
        for line, col, kind, target, trigger, signature in scope['sites']:
            primitive = kind in ('call', 'mutator') and target in PRIMITIVES
            # Keep direct writes in a large UI loop independently addressable.
            ui = scope['file'] in (WEB, APP) or '/ui/' in scope['file']
            operation = target if ui and kind in ('write', 'mutator') else scope['owner']
            groups[operation, trigger or scope['owner'], primitive].append([line, col, kind, target, signature])
        if not groups:
            groups[scope['owner'], scope.get('trigger', scope['owner']), False] = []
        work = queue(scope, landmarks)
        for (operation, trigger, primitive), sites in groups.items():
            yield dict(operation=operation, route=trigger, work=work,
                       **({'shadowedOnDesktop': shadow} if shadow else {}),
                       owners=[{k: v for k, v in scope.items() if k != 'sites'}],
                       sites=sites, disposition='adapter' if primitive else 'pending',
                       outcome=('Execute the platform call and return its result to the owner.' if primitive else QUEUES[work][1]),
                       proof=('Exercise the native primitive, errors and teardown.' if primitive else
                              'Trace caller, decisions and effects. Replay affected inputs on both hosts. Review remaining writes.'))


def shader_rows(sources):
    cmake = read('native/CMakeLists.txt')
    variables = dict(re.findall(r'set\((\w+)\s+"[^"]*?/shaders/([\w/]+\.slang)"', cmake))
    patterns = [
        (r'frame_add_slang(_wgsl)?_shader\(TARGET \w+ SOURCE "([^"]+)"\s+ENTRY (\w+).*?OUTPUT_NAME (\w+)', cmake, 'native/CMakeLists.txt'),
        *[(r'@(vertex|fragment|compute)\b', sources[p], p) for p in sources if p == WEB or p.endswith('plugin.js')]
    ]
    for pattern, text, path in patterns:
        for m in re.finditer(pattern, text):
            line = 1 + text.count('\n', 0, m.start())
            site = dict(file=path, line=line)
            if path.endswith('.txt'):
                flag, file, name, output = m.groups()
                site['source'] = 'native/shaders/' + (file.split('/shaders/')[1] if '/shaders/' in file else variables[file[2:-1]])
                if site['source'] not in sources:
                    raise ValueError('Check shader path ' + site['source'])
                route = ('Slang/WGSL/' if flag else 'Slang/DXIL/') + output
            else:
                name_match = re.search(r'\bfn\s+(\w+)', text[m.end():m.end()+300])
                name = name_match[1] if name_match else 'generated entry'
                route = 'WGSL/' + m[1]
            yield dict(operation=name, route=route, owners=[site], work='U9' if path.startswith('plugins/') else 'U8',
                       disposition='pending', outcome='Preserve shader packing, classification and numerical output.',
                       proof='Verify generated sources, bound pipeline, hardware execution and output tolerances.')


def fingerprint(obj):
    return sha256(json.dumps(obj, sort_keys=True, separators=(',', ':')).encode()).hexdigest()


def is_plugin(row):
    return row['owners'][0]['file'].startswith('plugins/')


def store(name, obj):
    (OUT / name).write_text(json.dumps(obj, indent=2) + '\n', encoding='utf8')


def census(scan, sources, index):
    # Include source digests as a backstop for macros, generated code, default
    # values, dynamic keys and same-count substitutions. No test names as input.
    paths = {path: sha256(text.encode()).hexdigest() for path, text in sources.items()}
    sites = Counter(site[2] for scope in scan.scopes for site in scope['sites'])
    return dict(files=len(paths), scopes=len(scan.scopes), sites=dict(sites),
                scriptBlocks=len([b for b in index['blocks'] if b['tag'] == 'script']),
                workerFragments=[block for _, block, _, _ in scan.embedded],
                recoveries=len(scan.recoveries), sourceSHA256=fingerprint(paths),
                sitesSHA256=fingerprint(scan.scopes))


def run(args):
    OUT.mkdir(exist_ok=True, parents=True)
    print('Scanning JS, C++, workers, platform conditionals and plugin sources', flush=True)
    scan, sources, index = scan_sources()
    counts = census(scan, sources, index)
    store('parse-review.json', scan.recoveries)
    reviewed = list(review_recoveries(scan, sources))
    if args.source_only:
        if counts != json.loads(read(RECEIPT))['source']:
            raise ValueError('Route inventory changed. Regenerate and review the full U1 report.')
        print('PASS source inventory only', counts['scopes'], 'owners', counts['sites'])
        return
    print('Reconciling live commands, Hub shortcuts, direct input routes and final links', flush=True)
    registry = json.loads(read(OUT / 'registries.json'))
    rows, dormant, public, problems = public_rows(scan, sources, registry)
    links = link_report(registry, sources, args.desktop, args.wasm)
    if 'frame_wasm_loader.mjs' not in sources[WEB]:
        dormant.append(dict(route='shipping hosts', file='native/wasm/frame_wasm_loader.mjs',
                            reason='External and test loader. The PWA hosts FrameWasmCore directly.'))
    store('links.json', links)
    store('public.json', [row for row in rows if not is_plugin(row)])
    store('dormant.json', dormant)
    shaders = list(shader_rows(sources))
    store('shaders.json', [row for row in shaders if not is_plugin(row)])
    store('blocks.json', index)
    by_work, dispositions, packages = Counter(), Counter(), Counter()
    with (OUT / 'routes.jsonl').open('w', encoding='utf8', newline='\n') as report, \
            (OUT / 'plugins.jsonl').open('w', encoding='utf8', newline='\n') as plugins:
        for group in [rows, shaders, reviewed, lexical_rows(scan, index, dormant)]:
            for row in group:
                if not all(row.get(k) for k in ('operation', 'route', 'owners', 'outcome', 'proof', 'work', 'disposition')):
                    problems.append('unassigned route ' + str(row['owners'][0])[:150])
                if is_plugin(row):
                    package = row['owners'][0]['file'].split('/')[1]
                    packages[package] += 1
                    plugins.write(json.dumps(row, separators=(',', ':')) + '\n')
                    continue
                by_work[row['work']] += 1
                dispositions[row['disposition']] += 1
                report.write(json.dumps(row, separators=(',', ':')) + '\n')
    diff = public.pop('differences')
    store('differences.json', diff)
    public['differences'] = {k: len(v) for k, v in diff.items()}
    summary = dict(stage=STAGE, revision=subprocess.check_output(['git', 'rev-parse', 'HEAD'], text=True).strip(),
                   coreSourceId=registry['coreSourceId'], device=registry['dx12'], browser=registry['adapter'],
                   source=counts, public=public, links=links['summary'], ungroup=registry['ungroup'],
                   architecture=architecture(rows, links, sources, index),
                   shaders=sum(not is_plugin(row) for row in shaders),
                   pluginRows=dict(packages), pluginReportSHA256=digest(OUT / 'plugins.jsonl'),
                   routes=sum(dispositions.values()), byWork=dict(by_work), dispositions=dict(dispositions),
                   artifacts={p: dict(bytes=Path(p).stat().st_size, sha256=digest(p))
                              for p in ('index.html', 'frame-sw.js', 'Frame.html', 'wasm/frame-core.wasm', 'Frame.exe')},
                   reportSHA256=digest(OUT / 'routes.jsonl'), problems=problems)
    store('summary.json', summary)
    if problems:
        raise ValueError(f'{len(problems)} unresolved entries: ' + str(problems[:4]))
    if args.check:
        expected = json.loads(read(RECEIPT))
        for key in ('stage', 'source', 'coreSourceId', 'public', 'artifacts', 'ungroup', 'architecture',
                    'reportSHA256', 'pluginReportSHA256'):
            if expected[key] != summary[key]:
                raise ValueError('Review changed U1 inventory: ' + key)
        if not summary['links']['sameCode'] or not summary['links']['sameWasm']:
            raise ValueError('Review changed U1 inventory: links code/wasm identity')
        for link_key in ('shippedText', 'sameCode', 'sameWasm', 'frameExports', 'libraries',
                         'hardwareSelection', 'commandValidation', 'commands', 'parentAssignment', 'replicaLinks',
                         'cameraOrientation', 'pointProjection', 'patchDetail', 'patchIncidence', 'patchSampling', 'patchOrigin',
                         'cursorZoom', 'navigationPlane', 'chordParameter', 'navigationChord', 'navigationWinner',
                         'creaseCosine', 'curvePlot', 'curveBounds', 'meshClearance', 'meshRecords', 'stockAudit', 'radiance', 'animationSegment',
                         'splineResolver', 'splineClassification',
                         'splineSplit', 'splineCopy', 'splineCut', 'tangentEdit', 'tangentCarry', 'splineBoundary', 'selection',
                         'inspection', 'position', 'affineInverse', 'transformEdit', 'propertyEdits', 'soloState', 'deletePlan',
                         'creationEdit', 'copyEdit', 'convertEdit', 'historyEdit', 'componentSelection', 'materialEdit', 'uvEdit',
                         'replicaEval', 'splineOps', 'meshOps', 'animEdit', 'morphEdit', 'physicsEdit', 'hashPlan', 'filePolicy',
                         'docSession', 'pluginContract', 'sceneControlContract', 'fieldDescriptorBatch', 'viewState',
                         'renderDiagnostics', 'collabContract', 'beltRouting', 'meshInspect', 'meshToPatch', 'softSelection',
                         'wasmEditorCore', 'gizmoGesture', 'rescale', 'numericScrub', 'numericExpression', 'browserDrop', 'rowOrder',
                         'hierarchyPlacement', 'ungroup', 'fieldsContract', 'valueWire', 'u14aCodecs', 'documentHistorySHA256',
                         'authorContract', 'authorLedger', 'transactionJournal', 'historyCut', 'docSearch', 'docEdit', 'docRefs',
                         'docStatus', 'docAppend', 'authorMerge', 'authorClosure', 'instanceSource', 'scopedRefs',
                         'instanceLocal', 'instanceBinding'):
            if expected['links'].get(link_key) != summary['links'].get(link_key):
                raise ValueError('Review changed U1 inventory: links.' + link_key)
    print('PASS', public, 'routes', dict(dispositions), 'see', OUT / 'summary.json')
    if not links['summary']['sameCode']:
        print('NOTE native map is for a rebuild with different .text bytes. Keep that distinction in the receipt.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--desktop', type=Path, default=BUILD / 'desktop', help='Directory with matching frame_native.exe and .map')
    parser.add_argument('--wasm', type=Path, default=BUILD / 'wasm', help='Directory with matching WASM and symbol map')
    parser.add_argument('--source-only', action='store_true', help='Compare source census to the reviewed receipt without running hosts')
    parser.add_argument('--check', action='store_true', help='Compare generated routes and artifacts to the reviewed receipt')
    run(parser.parse_args())

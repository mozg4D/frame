"""Connect live public operations to registration sites and non-API input routes."""
from collections import Counter
from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "native/cmake"))
from command_catalog import read_catalog

from sources import read


WEB = 'index.html'
APP = 'native/src/app_frame/main.cpp'
HUB = 'native/src/mcp_hub/main.cpp'
BRIDGE = 'native/src/editor/frame_ai_bridge.cpp'
PROOF = 'Match handler and commit traces, typed success and rejection, effects, inverse, replay and retired writers.'
OUTCOMES = {
    'api.batch': 'Reject invalid references before edits. Preserve ordinary partial results and U0 atomic rollback, Redo and one Undo.',
    'edit.history': 'Apply one chronological step. Preserve the playhead and selection. Resolve status, inspect and clear explicitly.',
    'scene.create': 'Create one owner with stable identity, parent, name, pivot and selection. Undo once.',
    'scene.group': 'Wrap selected roots in order, preserve world frames and restore selection on Undo.',
    'scene.ungroup': 'Honor explicit parent IDs despite unrelated selection. Lift children in order with unchanged world frames. Undo once.',
    'scene.update': 'Preserve world frames and sibling order on reparent. Reject cycles before writing. Restore on Undo.',
    'scene.select': 'Resolve stable IDs, selection mode and primary owner. Synchronize the Browser, components and gizmo.',
    'scene.inspect': 'Read identity, parent order, selection and local and world frames without changing history.',
    'transform.set': 'Set the requested absolute channel on selected roots once. Preserve shear and restore the previous pose on cancel or Undo.',
    'scene.save': 'Persist authored Float64 frames and stable relationships. Reopen and edit on both hosts.',
    'scene.open': 'Decode the same document and invalidate old jobs. Verify identity, frames, selection and subsequent edits.',
}
# These are input sites, not a substitute for scanning the rest of the program.
# Missing anchors block refresh so a deleted writer needs explicit review.
INPUTS = [
    ('scene.create', 'web/creation palette', WEB, 'function add(type)', 'n = createOwner(type,'),
    ('scene.select', 'web/Browser row', WEB, 'function selectRow(', 'function frameMergeSelection('),
    ('scene.select', 'web/viewport', WEB, 'function applyObjectSelection(', 'function selectObjects('),
    ('scene.select', 'native/Browser row', 'ui/editor_ui_frame.cpp', 'selectBrowserRow(click.index,', 'scene.selectObjectRows(request)'),
    ('scene.select', 'native/viewport', APP, 'scene.setSelection(ids)'),
    ('scene.group', 'web/Browser menu', WEB, "['Group',groupSelection]", 'function groupSelection('),
    ('scene.group', 'web/Alt+G', WEB, "key==='g'&&selected.size", 'function groupSelection('),
    ('scene.group', 'native/menu', APP, 'case ui::EditorHostEvent::GroupSelected:'),
    ('scene.group', 'native/Alt+G', APP, "kin.keyPressed == 'G'", 'auto handleViewportShortcut ='),
    ('scene.ungroup', 'web/Browser menu', WEB, "['Ungroup',()=>window.frameAI.call('scene.ungroup')", 'function commitHierarchy('),
    ('scene.ungroup', 'native/menu', APP, 'case ui::EditorHostEvent::UngroupSelected:'),
    ('scene.update', 'web/Browser drop', WEB, 'function moveRows(', 'globalThis.frameWasm.finishGesture(5,', 'window.frameEngine.commitBrowserMove(', 'function commitParentChanges('),
    ('scene.update', 'native/Browser drop', 'ui/editor_ui_frame.cpp', 'bus.finishGesture(editor::Operation::Update', 'scene.reparentOrReorderRootsWithUndo('),
    ('transform.set', 'web/numeric field', WEB, 'window.frameEngine.applyNumeric(channel, axis,', 'globalThis.frameWasm.finishGesture(7,', 'function applyNumeric('),
    ('transform.set', 'native/numeric commit', 'ui/editor_ui_frame.cpp', 'bus.finishGesture(editor::Operation::Transform'),
    ('transform.set', 'native/numeric field', 'ui/editor_ui_fields.cpp', 'EditorUi::applyCoordField(', 'scene.setObjectPositionMm(', 'scene.setLocalTransform(item.id, item.afterLocal)'),
    ('transform.set', 'native/Escape', 'ui/editor_ui_frame.cpp', 'auto revertActiveNumericField =', 'scene.setLocalTransform(rs.id, rs.beforeLocal)'),
    ('transform.set', 'native/window cancel', 'ui/editor_ui_windows.cpp', 'EditorUi::cancelActiveInteractions(', 'scene.setLocalTransform(rs.id, rs.beforeLocal)'),
    ('transform.set', 'web/numeric cancel', WEB, 'function settleNumericDrag(', 'function finishNumeric('),
    ('transform.set', 'web/gizmo', WEB, 'function startViewTransform(', 'function flushTransform(', 'function endTransform('),
    ('transform.set', 'native/gizmo', 'editor/transform_gizmo.cpp', 'TransformGizmo::updateDrag(', 'TransformGizmo::endDrag(', 'TransformGizmo::cancelDrag('),
    ('edit.history', 'web/Ctrl+Z or Shift+Ctrl+Z', WEB, "if (key === 'z') history(!e.shiftKey)", 'function history(back)'),
    ('edit.history', 'web/Ctrl+Y', WEB, "if (key === 'y') history(false)", 'function history(back)'),
    ('edit.history', 'web/Curves Ctrl+Z or Shift+Ctrl+Z', WEB, 'e.shiftKey ? redo() : undo()', 'function undo(){history(true);}', 'function undoEdit()'),
    ('edit.history', 'web/Curves Ctrl+Y', WEB, 'function redo(){history(false);}', 'function redoEdit()'),
    ('edit.history', 'native/Ctrl+Z or Shift+Ctrl+Z', APP, "if (shortcutCtrl && kin.keyPressed == 'Z')", 'dispatchHistory(shortcutShift)', 'cmdBus.dispatch("edit.history"'),
    ('edit.history', 'native/Ctrl+Y', APP, "if (shortcutCtrl && kin.keyPressed == 'Y')"),
    ('scene.save', 'web/file', WEB, 'function saveSceneFile(', 'function saveHash('),
    ('scene.save', 'native/file', APP, 'auto exportSceneFile =', 'cmdBus.dispatch("scene.saveAs",'),
    ('scene.open', 'web/file', WEB, 'function loadHash(', 'function loadHashMeshes('),
    ('scene.open', 'native/file', APP, 'hash::loadHashFile(', 'hash::importHashToScene('),
]
TARGETS = {
    'scene.ungroup': ('scene/scene_hierarchy.cpp', 'SceneStore::ungroup(', 'editor::editHierarchy('),
    'scene.group': ('scene/scene_hierarchy.cpp', 'SceneStore::group(', 'editor::editHierarchy('),
    'edit.history': ('scene/scene_history.cpp', 'SceneStore::undo()', 'SceneStore::redo()'),
    'api.batch': ('scene/scene_history.cpp', 'SceneStore::beginAtomicBatch(', 'SceneStore::commitAtomicBatch(', 'SceneStore::rollbackAtomicBatch('),
}
ENTRIES = {
    'web': [('frameAI', WEB, 'window.frameAI=Object.freeze('),
            ('plugin context.api', WEB, 'return window.frameAI;'),
            ('Scene Control', WEB, 'FrameScenePrograms.install({call:'),
            ('Hub frame_call', WEB, 'window.frameAI.call(p.tool||p.name,')],
    'native': [('pipe', APP, 'executeFrameAiJson(line,'),
               ('script', APP, 'executeFrameAiJson(req,'),
               ('WebView2', 'ui/scene_control_host.cpp', 'executeFrameAiRequest(req.payload,'),
               ('Hub frame_call', APP, 'executeFrameAiRequest(request, isolated,')],
}


def locate(sources, path, *needles):
    if path not in sources:
        path = 'native/src/' + path
    text = sources[path]
    result = []
    for needle in needles:
        offset = text.find(needle)
        if offset < 0:
            raise ValueError(f'Review retired route in {path} containing {needle!r}')
        result.append(dict(file=path, line=1 + text.count('\n', 0, offset), via=needle))
    return result


def plan():
    commands = {}
    for line in read('UNIFIED_CORE_PLAN.md').splitlines():
        if not line.startswith('| U') or ' | ' not in line:
            continue
        parts = [s.strip() for s in line.strip('|').split('|')]
        if len(parts) == 4 and parts[2].isdigit():
            work, family, count, names = parts
            names = re.findall(r'\x60([^\x60]+)\x60', names)
            if len(names) != int(count) or set(names) & commands.keys() or len(set(names)) != len(names):
                raise ValueError('Update command map for ' + family)
            commands.update({n: work for n in names})
    return commands


def canonical(value, key=''):
    if isinstance(value, dict):
        return {k: canonical(v, k) for k, v in value.items()}
    if isinstance(value, list):
        return sorted(value) if key == 'required' else [canonical(v) for v in value]
    return value


def differences(web, native):
    a, b = [d['inputSchema'] for d in (web, native)]
    return [label for label, diff in [
        ('schema', canonical(a) != canonical(b)),
        ('properties', a.get('properties', {}).keys() != b.get('properties', {}).keys()),
        ('required', set(a.get('required', [])) != set(b.get('required', []))),
        ('readOnlyHint', web['annotations']['readOnlyHint'] != native['annotations']['readOnlyHint'])
    ] if diff]


def command_union(scan, commands, registry):
    live, problems = {}, []
    for host in ENTRIES:
        live[host] = {d['name']: d for d in registry[host]}
        if len(live[host]) != len(registry[host]):
            problems.append('duplicate live names on ' + host)
    names = set(commands).union(*live.values(), (n for h, n in scan.registrations if h in live))
    problems.extend('unassigned command ' + n for n in sorted(names - commands.keys()))
    return live, names, problems


def public_rows(scan, sources, registry):
    commands = plan()
    catalog_file = 'native/src/editor/command_catalog.cpp'
    catalog = read_catalog(sources[catalog_file])
    handlers = {name: 'bus.registerCommand(Operation::' + op + ',' for op, name, *_ in catalog}
    rows, dormant, drift = [], [], {}
    live, names, problems = command_union(scan, commands, registry)
    html = sources[WEB]
    family_filter = re.search(r'const families=new Set\(\[(.*?)\]\)', html[html.index('const modelContext=document.modelContext'):])
    families = set(re.findall(r"'(\w+)'", family_filter[1]))
    routes = {host: [(label, locate(sources, path, site)) for label, path, site in entries]
              for host, entries in ENTRIES.items()}

    def add(op, route, owners, outcome, work=None, disposition='pending'):
        rows.append(dict(operation=op, route=route, owners=owners, outcome=outcome,
                         proof=PROOF, work=work or commands.get(op), disposition=disposition))

    app_lines = sources[APP].splitlines()
    for name in sorted(names):
        if all(name in live[h] for h in live):
            drift[name] = differences(live['web'][name], live['native'][name])
        for host, by_name in live.items():
            entries = list(scan.registrations.get((host, name), []))
            descriptor = by_name.get(name)
            if not entries or not descriptor:
                problems.append(f'{host} {name} missing registration or live descriptor')
            if len(entries) > 1:
                overrides = [e for e in entries if e['file'] == APP]
                if len(overrides) != 1 or len(entries) != 2:
                    problems.append('review multiple registrations ' + name)
                else:
                    override = overrides[0]
                    # The WebView2 override is conditional. Check the actual descriptor.
                    declaration = '\n'.join(app_lines[override['line']-1:override['end']])
                    # Handlers attached to a portable schema keep its description.
                    # The live host must confirm the condition that installs them.
                    if override['via'].endswith('.attachHandler'):
                        managed = registry.get('desktopPrograms') or {}
                        active = (name.startswith('programs.') and managed.get('available') is True and
                                  managed.get('runtime') == 'webview2' and f'attachHandler("{name}",' in declaration)
                    else:
                        active = descriptor and descriptor['description'] in declaration
                    if active:
                        other = next(e for e in entries if e != override)
                        dormant.append(dict(operation=name, route='desktop', registration=other,
                                            replacedBy=override, reason='overridden on this desktop, retained for portable callers'))
                        entries = [override]
                    else:
                        problems.append('verify active desktop registration for ' + name)
            if host == 'native' and name in TARGETS:
                entries += locate(sources, *TARGETS[name])
            if host == 'native' and name == 'api.batch':
                entries += locate(sources, BRIDGE, 'if (tool == "api.batch")', 'dispatchBatch(*cmdsV,', 'scene.beginAtomicBatch(')
            paths = list(routes[host])
            if host == 'web' and name.split('.')[0] in families and name != 'collab.run':
                paths.append(('WebMCP', locate(sources, WEB, 'modelContext.registerTool(definition)')))
            if name == 'api.batch':
                paths.append(('Hub frame_batch', locate(sources, WEB, 'window.frameAI.batch(p.calls') if host == 'web'
                              else locate(sources, BRIDGE, 'if (op == "batch"')))
            for label, entry in paths:
                reference = live['web'].get(name) or descriptor or {}
                add(name, host + '/' + label, entry + entries, OUTCOMES.get(name, reference.get('description', name)))

    for name, route, file, *needles in INPUTS:
        sites = locate(sources, file, *needles)
        if route.startswith('native/') and name in TARGETS:
            sites += locate(sources, *TARGETS[name])
        add(name, route, sites, OUTCOMES[name])
    for op in ('render.start', 'render.export'):
        add(op, 'portable Radiance decoder',
            locate(sources, 'io/radiance.cpp', 'inspectRadiance(', 'bool decodeRadiance(', 'bool scanlines(', 'bool components(') +
            locate(sources, 'render/material_system.cpp', 'io::inspectRadiance(', 'io::decodeRadiance(') +
            locate(sources, 'native/wasm/wasm_web_accel_api.cpp', 'frame_wasm_decode_rgbe(', 'frame::io::inspectRadiance(', 'frame::io::decodeRadiance(') +
            locate(sources, WEB, 'globalThis.frameWasm.decodeRGBE(bytes, true)', 'ex.frame_wasm_decode_rgbe('),
            'Validate all scanlines, honor Y orientation and decode RGBE directly into the requested float grid.', 'U5', 'shared')
        add(op, 'host environment selection and texture publication',
            locate(sources, 'editor/frame_ai_views.cpp', handlers[op]) +
            locate(sources, 'app_frame/main.cpp', 'hostRenderRuntime->start =' if op == 'render.start' else 'hostRenderRuntime->exportImage =', 'syncCameraEnvironment(camEnt);', 'scene.findEnvironmentAsset(cp->envImagePath)') +
            locate(sources, 'scene/scene_store.cpp', 'u32 SceneStore::findEnvironmentAsset(') +
            locate(sources, 'render/material_system.cpp', 'decodeRadianceHdrBytes(encodedBytes,', 'uploadPrefilteredEnvTexture(*ctx_, w, h,') +
            locate(sources, WEB, f'"{op}":[', 'decodeRGBE(envAsset.bytes)', 'globalThis.frameWasm.packEnvF16Cdf('),
            'Desktop prefilters full-range HDR. The WebGPU camera uses a bounded half-float environment and sampling CDF.', 'U5')
    add('scene.export', 'portable STL records',
        locate(sources, 'io/mesh_io.cpp', 'bool writeStlTriangles(', 'writeStlTriangles(m.positions, m.indices, occ.world,') +
        locate(sources, 'editor/frame_ai_tools.cpp', 'io::exportSceneToStlBytes(*exportScene, ms, bytes, 1000.0)') +
        locate(sources, 'native/wasm/wasm_web_accel_api.cpp', 'frame_wasm_write_stl(', 'frame::io::writeStlTriangles(') +
        locate(sources, WEB, 'FrameWasmCore.stlRecords(raw,world,first,', 'ex.frame_wasm_write_stl('),
        'Transform coordinates, account for reflection and emit binary triangle records. Hosts supply mesh spans and headers.', 'U7', 'shared')
    add('uv.inspect', 'portable polygon and Patch UV statistics',
        locate(sources, 'geometry/uv_tools.cpp', 'bool measureUv(') +
        locate(sources, 'editor/frame_ai_animation.cpp', 'measurePatch(stats, table, cells)', 'uv_tools::measureUv(stats, {}, loops,', 'uv_tools::measureUv(stats, cm.uvs,') +
        locate(sources, 'native/wasm/wasm_web_accel_api.cpp', 'frame_wasm_uv_cell_stats(', 'frame_wasm_uv_stats(', 'uv_tools::measureUv(') +
        locate(sources, WEB, 'FrameWasmCore.uvStats(uv,0,counts)', 'ex.frame_wasm_uv_cell_stats(', 'ex.frame_wasm_uv_stats('),
        'Measure translated Float64 Patch loops and polygon corner UVs through uv_tools::measureUv.', 'U5', 'shared')
    add('uv.inspect', 'host UV storage access and coverage field',
        locate(sources, 'editor/frame_ai_animation.cpp', 'cm.indices, &coverage)') +
        locate(sources, WEB, 'const uv=await readUV(mesh),triCount=mesh.triangleCount,maxItems='),
        'Desktop requests Float32 coverage on indexed UVs while WebGPU reads the authored corner buffer.', 'U5')
    for name in ('material.create', 'material.rename', 'material.texture'):
        add(name, 'portable material validation and texture edits',
            locate(sources, 'editor/material_edit.cpp', 'Status validateCreate(', 'Status validateRename(',
                   'bool parseTextureSlot(', 'bool parseTextureChannel(', 'Status planAndApplyTextureEdit(') +
            locate(sources, 'editor/command_bus.cpp', 'material::validateCreate(', 'material::validateRename(') +
            locate(sources, 'editor/frame_ai_materials.cpp', 'material::parseTextureSlot(', 'material::parseTextureChannel(', 'material::planAndApplyTextureEdit(') +
            locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_material_validate_v1(') +
            locate(sources, 'native/wasm/wasm_document_api.cpp', 'frame_wasm_doc_session_exec_v1(') +
            locate(sources, WEB, 'const runMaterialCreate =', 'frameWasm.validateMaterialRename(',
                   'const runMaterialTexture =', 'FrameWasmCore.materialTexture(', 'ex.frame_wasm_material_validate_v1(',
                   'ex.frame_wasm_doc_session_exec_v1('),
            'Share material creation defaults/aliases, rename trimming, Default protection, numeric ranges and texture slot/channel edits.',
            'U5', 'shared')
    for name in ('material.create', 'material.assign', 'material.remove'):
        add(name, 'portable material shelf and inheritance',
            locate(sources, 'editor/material_edit.cpp', 'ShelfCommand shelfShortcut(', 'ShelfInsert shelfInsert(',
                   'ShelfFocus selectShelf(', 'bool shouldAutoSplitMaterial(',
                   'void planMaterialCleanup(', 'void resolveEffectiveMaterialChains(') +
            locate(sources, 'scene/scene_store.cpp', 'editor::material::shouldAutoSplitMaterial(') +
            locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_material_shelf_plan_v1(', 'frame_wasm_material_select_v1(',
                   'frame_wasm_material_shortcut_v1(', 'frame_wasm_material_insert_v1(') +
            locate(sources, WEB, 'FrameWasmCore.packedMaterialName(', 'FrameWasmCore.materialShouldAutoSplit(',
                   'FrameWasmCore.materialCleanupPlan(', 'FrameWasmCore.resolveEffectiveMaterials(', 'ex.frame_wasm_material_shelf_plan_v1(',
                   'ex.frame_wasm_material_select_v1(', 'ex.frame_wasm_material_shortcut_v1(', 'ex.frame_wasm_material_insert_v1('),
            'Share material alias deduplication, auto-split policy, unused cleanup and own->replica->inherited precedence with cycle safety.',
            'U5', 'shared')
    for name in ('material.assign', 'material.surfaces', 'diagnostics.materials'):
        add(name, 'portable patch surfaces and material diagnostics',
            locate(sources, 'editor/material_edit.cpp', 'std::string canonicalPatchCellKey(', 'PatchCellIndex::PatchCellIndex(',
                   'void resolveTagCells(', 'Status resolveCellsArgument(', 'bool validateNamedSurfaceName(', 'DiagnosticReport diagnoseMaterials(') +
            locate(sources, 'scene/scene_properties.cpp', 'editor::material::resolveTagCells(', 'editor::material::diagnoseMaterials(') +
            locate(sources, 'editor/frame_ai_materials.cpp', 'material::resolveCellsArgument(', 'material::validateNamedSurfaceName(') +
            locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_material_tags_plan_v1(') +
            locate(sources, 'native/wasm/wasm_document_api.cpp', 'frame_wasm_doc_session_exec_v1(') +
            locate(sources, WEB, 'FrameWasmCore.canonicalPatchCellKeys(', 'FrameWasmCore.resolvePatchTagCells(',
                   'const runMaterialAssign =', 'const runMaterialSurfaces =',
                   'FrameWasmCore.diagnoseMaterials(', 'ex.frame_wasm_material_tags_plan_v1(',
                   'ex.frame_wasm_doc_session_exec_v1('),
            'Share canonical cell keys, ambiguity-safe PatchCellIndex, prototype-pollution guards and all 5 material diagnostic checks.',
            'U5', 'shared')
    add('diagnostics.appearance', 'portable appearance report',
        locate(sources, 'core/sha256.cpp', 'void Sha256::update(', 'std::string Sha256::hex(') +
        locate(sources, 'editor/material_edit.cpp', 'Status buildAppearanceReport(') +
        locate(sources, 'editor/frame_ai_views.cpp', 'material::buildAppearanceReport(') +
        locate(sources, 'native/wasm/wasm_document_api.cpp', 'frame_wasm_doc_session_exec_v1(') +
        locate(sources, WEB, 'const runDiagnosticsAppearance =', 'ex.frame_wasm_doc_session_exec_v1('),
        'Compute exact raw corner UV SHA-256 digests, corner samples and tail-masked face popcounts on both hosts.',
        'U5', 'shared')
    add('uv.unwrap', 'portable indexed, partial and Patch projection',
        locate(sources, 'editor/uv_edit.cpp', 'Status parseUnwrapRequest(', 'Status validateUvSubset(') +
        locate(sources, 'geometry/uv_tools.cpp', 'bool projectUvFaces(', 'bool measureUv(') +
        locate(sources, 'editor/frame_ai_animation.cpp', 'uv::parseUnwrapRequest(', 'uv_tools::projectUvFaces(faces, projected, {})',
               'uv_tools::projectUvFaces(projection, {}, coords)', 'uv_tools::measureUv(stats, projected,') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_uv_unwrap(', 'parseUnwrapRequest(method, axis,',
               'validateUvSubset(raw, elements / 3,', 'uv_tools::projectUvFaces(faces,') +
        locate(sources, WEB, 'FrameWasmCore.uvUnwrapMesh(', 'FrameWasmCore.uvUnwrapCells(', 'ex.frame_wasm_uv_unwrap('),
        'Apply authoring options to the original face slots and Patch loops, then measure the published corner layout.', 'U5', 'shared')
    add('uv.transform', 'portable UV affine edit and normalization',
        locate(sources, 'editor/uv_edit.cpp', 'Status validateTransformRequest(', 'Status validateUvSubset(',
               'bool transformPoints(', 'bool TransformPlan::apply(', 'bool TransformPlan::applyFaces(') +
        locate(sources, 'editor/frame_ai_animation.cpp', 'uv::validateTransformRequest(', 'uv::validateUvSubset(',
               'plan.applyFaces(source.uvs,', 'transform.apply(coords)') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_uv_transform(', 'validateTransformRequest(t, s,',
               'validateUvSubset(read(faces),', 'plan.applyFaces(uv,', 'plan.apply({reinterpret_cast<Vec2d*>') +
        locate(sources, WEB, 'FrameWasmCore.uvTransform(uv,a,subset)', 'FrameWasmCore.uvTransform(uv,a)', 'ex.frame_wasm_uv_transform('),
        'Validate parameters, select each face once and apply the same Float64 edit before writing mesh or Patch UVs.', 'U5', 'shared')
    add('uv.set', 'portable Patch UV validation and change detection',
        locate(sources, 'editor/uv_edit.cpp', 'Status patchLoopChange(') +
        locate(sources, 'editor/frame_ai_animation.cpp', 'patchCommand(scene, id, args, Operation::UvSet)', 'uv::patchLoopChange(old, loop,') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_uv_patch(', 'patchLoopChange({p + n, m},') +
        locate(sources, WEB, 'await uvCommitPatch(n,info,subset,loops)', 'FrameWasmCore.uvPatchChanges(', 'ex.frame_wasm_uv_patch('),
        'Validate supplied Patch corner counts and finite UVs. Compare each requested loop before publishing one reversible edit.', 'U5', 'shared')
    add('uv.renderTemplate', 'portable UV template colors and raster',
        locate(sources, 'editor/uv_edit.cpp', 'bool parseCssColorRgba8(', 'Status validateTemplateOptions(') +
        locate(sources, 'geometry/uv_tools.cpp', 'bool renderUvTemplate(') +
        locate(sources, 'editor/frame_ai_animation.cpp', 'uv::validateTemplateOptions(', 'uv_tools::renderUvTemplate(') +
        locate(sources, 'native/wasm/wasm_document_api.cpp', 'frame_wasm_doc_session_exec_v1(') +
        locate(sources, 'native/wasm/wasm_web_accel_api.cpp', 'frame_wasm_uv_template(', 'uv_tools::renderUvTemplate(') +
        locate(sources, WEB, 'const runUvRenderTemplate =', 'FrameWasmCore.uvTemplate(',
               'ex.frame_wasm_doc_session_exec_v1(', 'ex.frame_wasm_uv_template('),
        'Validate template dimensions and CSS colors and encode the UV layout into a PNG.', 'U5', 'shared')
    add('material.texture', 'portable normal-map range and settings',
        locate(sources, 'geometry/normal_map_kernel.cpp', 'void analyzeQuantileRange(', 'NormalMapPreset resolveNormalMapSettings(') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_normal_map_settings_v1(') +
        locate(sources, WEB, 'globalThis.frameWasm.normalMapSettings(', 'ex.frame_wasm_normal_map_settings_v1('),
        'Share preset lookup and 2%/98% premultiplied quantile height-range analysis across desktop and WebGPU normal-map generation.',
        'U5', 'shared')
    add('stock.audit', 'portable stock audit',
        locate(sources, 'editor/ungroup.cpp', 'u32 projectStock(', 'projectBrowser(nodes, sheets)') +
        locate(sources, 'geometry/stock_audit.cpp', 'StockSheetReport auditStockSheet(', 'shapeToShapeDistance(',
               'void StockYield::finish()', 'StockAuditBatchReport auditStockBatch(', 'auto rep = auditStockSheet(sheet,') +
        locate(sources, 'editor/stock_layout.cpp', 'StockRow stockRow(', 'projectStock(tree, stock, rows, roots, discover)',
               'CommandResult StockLayout::audit(', 'stock_audit::auditStockBatch(inputs,', 'const auto& placement = data[part.owner]') +
        locate(sources, 'editor/frame_ai_views.cpp', 'layout.project(tree, stock, roots, discover)', 'return layout.audit(data,') +
        locate(sources, 'native/wasm/wasm_document_api.cpp', 'frame_wasm_doc_session_exec_v1(') +
        locate(sources, WEB, 'const runStockAudit = async a =>', 'FrameWasmCore.encodeSplineShape(s)', 'ex.frame_wasm_doc_session_exec_v1('),
        'Resolve individual sheet placements, pivots and consumer chains. Audit geometry and emit one ordered result.', 'U4', 'shared')
    add('stock.audit', 'host stock cage extraction',
        locate(sources, 'editor/frame_ai_views.cpp', 'for (const auto [slot, fields] : layout.reads())', 'return layout.audit(data,') +
        locate(sources, WEB, 'const runStockAudit = async a =>', 'const cageIds = a.cageIds || [], occIds = a.occurrenceIds || [];', 'return { cages, occurrences };'),
        'Bind requested control nets, identifiers and transforms to the shared layout.', 'U4')
    add('measure.gap', 'portable mesh clearance',
        locate(sources, 'geometry/clearance_kernel.hpp', 'const char* setMode(std::string_view name)') +
        locate(sources, 'geometry/clearance_kernel.cpp', 'bool groupParts(', 'bool normalizeDirection(',
               'Mat4d projectionFrame(', 'bool selectProjectionCopies(', 'void ProjectionInterval::project(', 'ProjectedGap measureProjection(',
               'ClearanceMesh buildClearanceMesh(', 'ClosestPointsResult computeClosestPoints(',
               'SweptClearanceResult computeSweptClearance(', 'QueryPlanStatus planClearanceQuery(', 'void projectControlBox(') +
        locate(sources, 'editor/frame_ai_views.cpp', 'clearance::groupParts(rows)', 'qOpt.setMode(*mode)', 'clearance::planClearanceQuery(',
               'PartRow::ReducedLod', 'clearance::projectControlBox(', 'clearance::selectProjectionCopies(copies)',
               'out.appendSurface(guid(owner)', 'measureGap(qPlan, a, b,') +
        locate(sources, 'editor/clearance_measurement.hpp', 'void appendSurface(', 'clearance::buildClearanceMesh(',
               'project(placed.vertices, *projectAlong)', 'auto measureGap(', 'clearance::measureProjection(',
               'clearance::computeClosestPoints(', 'clearance::computeSweptClearance(', '"distanceMeters", closest.distance * 0.001') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_clearance_parts_v1(', 'clearance::groupParts(',
               'frame_wasm_clearance_plan_v1(', 'in.setMode(mode)', 'planClearanceQuery(in, *plan, &err)', '*clearancePlanSlot(handle) = std::move(plan)') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_measure_geometry_v1(', 'planExtents(*basis,') +
        locate(sources, 'editor/inspection.cpp', 'bool planExtents(', 'clearance::selectProjectionCopies(') +
        locate(sources, 'native/wasm/wasm_web_accel_api.cpp', 'clearance::projectControlBox(', 'out.appendSurface(',
               'frame_wasm_clearance_measure_v1(', 'frame::editor::measureGap(*plan, a, b,', 'frame::hash::FrameRecordTape(fields)') +
        locate(sources, WEB, 'measureClearance.parts(poseObjects()', 'ex.frame_wasm_clearance_parts_v1(',
               'measureClearance.plan({', 'ex.frame_wasm_clearance_plan_v1(',
               'FrameWasmCore.measureGeometry(second,', 'ex.frame_wasm_measure_geometry_v1(',
               'measureClearance(plan, parts, projectReadback)', 'ex.frame_wasm_clearance_measure_v1('),
        'Validate query modes and allowances, group part roots with full-LOD flags, retain extreme occurrences, project signed intervals and control boxes, and evaluate nearest and swept contact.', 'U4', 'shared')
    add('measure.gap', 'host surface collection',
        locate(sources, 'editor/frame_ai_views.cpp', 'scene.visitSubtree(rootId,', 'scene.ensureFullPatchMeshes(',
               'sd->cage.controlBounds(&display)') +
        locate(sources, WEB, 'const packMeshes = async (list) =>', 'measureFrameBounds(fromMeshes,reference,false,toMeshes)'),
        'Hosts supply visible full-detail occurrences. WebGPU reduces projection-only bounds and adds plugin bounds. Both hosts keep control bounds separate from surface distances.', 'U4')
    for name in ('transform.set', 'transform.apply', 'transform.setLiveBatch'):
        add(name, 'portable affine inverse',
            locate(sources, 'core/math.hpp', 'static bool balancedLinearInverse(', 'static bool tryInverseAffine(', 'bool invertible() const') +
            locate(sources, 'editor/position.cpp', 'Mat4d::tryInverseAffine(basis, inverse)') +
            locate(sources, 'editor/transform_edit.cpp', '!delta.invertible()', '!target.invertible()', 'Mat4d::tryInverseAffine(parentW, invParent)') +
            locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_inverse_affine_v1(') +
            locate(sources, WEB, 'ex.frame_wasm_inverse_affine_v1(', 'const inv=a=>FrameWasmCore.inverseAffine(a);', 'const invertible=a=>FrameWasmCore.inverseAffine(a,true);'),
            'Invert representable Float64 affines with two-sided power-of-two balancing and reject singular or non-finite inverses without arbitrary determinant thresholds.',
            'U3', 'shared')
        add(name, 'portable transform math',
            locate(sources, 'core/math.hpp', 'static Mat4d rigidFrame(', 'static Vec3d extractEulerXYZ(', 'static Mat4d fromEulerXYZ(',
                   'static Mat4d applyStretchAbout(', 'static Mat4d applyUniformScaleAbout(') +
            locate(sources, 'editor/transform_edit.cpp', 'f64 minimumScaleSize(', 'f64 coordDisplayZeroTolerance(',
                   'Mat4d rigidFrame(', 'Vec3d extractEulerXYZ(', 'Mat4d fromEulerXYZ(', 'Mat4d applyStretchAbout(') +
            locate(sources, 'ui/editor_ui_fields.cpp', 'coordDisplayZeroTolerance(Channel::Position,', 'minimumScaleSize(restMaxM * 1000.0,') +
            locate(sources, 'editor/transform_gizmo.cpp', 'editor::transform::minimumScaleSize(restMaxAbs,') +
            locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_rigid_frame_v1(', 'frame_wasm_euler_xyz_v1(',
                   'frame_wasm_axis_rotation_v1(', 'frame_wasm_matrix_product_v1(',
                   'frame_wasm_transform_point_v1(', 'frame_wasm_vector_v1(',
                   'frame_wasm_dot_v1(', 'frame_wasm_determinant_v1(',
                   'frame_wasm_values_equal_v1(', 'frame_wasm_roundoff_tolerance_v1(', 'frame_wasm_min_scale_size_v1(') +
            locate(sources, WEB, 'ex.frame_wasm_rigid_frame_v1(', 'ex.frame_wasm_euler_xyz_v1(',
                   'ex.frame_wasm_axis_rotation_v1(', 'ex.frame_wasm_matrix_product_v1(',
                   'ex.frame_wasm_transform_point_v1(', 'ex.frame_wasm_vector_v1(',
                   'ex.frame_wasm_dot_v1(', 'ex.frame_wasm_determinant_v1(',
                   'ex.frame_wasm_values_equal_v1(', 'ex.frame_wasm_roundoff_tolerance_v1(', 'ex.frame_wasm_min_scale_size_v1(',
                   'globalThis.frameWasm.roundoffTolerance(values)', 'FrameWasmCore.minScaleSize(rest, world)'),
            'Share polar decomposition, Euler XYZ, overflow-safe axis/uniform stretch, relative display-zero tolerance and minimum scale floor in canonical Float64 mm.',
            'U3', 'shared')
    for name in ('transform.set', 'transform.apply'):
        add(name, 'portable transform deltas and object application',
            locate(sources, 'editor/transform_edit.cpp', 'Status computeCoordPose(', 'Status buildNumericDelta(',
                   'Status buildTransformApplyDelta(', 'Status conjugateWorldDelta(', 'Status planObjectDelta(') +
            locate(sources, 'editor/frame_ai_editing.cpp', 'computeCoordPose(req, pose)', 'buildTransformDelta(request, apply,',
                   'measureComponents(', 'planObjectDelta(rows, hdr)') +
            locate(sources, 'ui/editor_ui_fields.cpp', 'buildNumericDelta(pose,', 'conjugateWorldDelta(wd,', 'planObjectDelta(rows, hdr)') +
            locate(sources, 'editor/transform_gizmo.cpp', 'conjugateWorldDelta(wd, symSourceToOcc_,') +
            locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_coord_pose_v1(', 'frame_wasm_transform_delta_v1(', 'buildTransformDelta(',
                   'frame_wasm_apply_object_delta_v1(') +
            locate(sources, WEB, 'ex.frame_wasm_coord_pose_v1(', 'ex.frame_wasm_transform_delta_v1(',
                   'ex.frame_wasm_apply_object_delta_v1(', 'FrameWasmCore.coordPose(', 'FrameWasmCore.transformDelta(',
                   'FrameWasmCore.applyObjectDelta('),
            'Compute cancellation-free coordinate poses, numeric/apply deltas, Symmetry conjugation and descendant-checked root transform application.',
            'U3', 'shared')
    add('transform.setLiveBatch', 'portable live transform batch',
        locate(sources, 'editor/transform_edit.cpp', 'Status planLiveBatch(') +
        locate(sources, 'editor/frame_ai_editing.cpp', 'planLiveBatch(batchNodes, batchItems, worldSpace)') +
        locate(sources, 'native/wasm/wasm_document_api.cpp', 'frame_wasm_doc_session_exec_v1(') +
        locate(sources, WEB, "if (name === 'transform.setLiveBatch'",
               'ex.frame_wasm_doc_session_exec_v1('),
        'Sort parent-first, preserve shear on position-only edits and exact rotation on scale-only edits, and preflight descendant finiteness before mutating.',
        'U14b', 'shared')
    add('Auto Pivot', 'portable auto pivot',
        locate(sources, 'editor/transform_edit.cpp', 'Status planAutoPivot(') +
        locate(sources, 'scene/scene_hierarchy.cpp', 'editor::transform::planAutoPivot(hdr, rows)') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_auto_pivot_v1(') +
        locate(sources, WEB, 'ex.frame_wasm_auto_pivot_v1(', 'FrameWasmCore.autoPivot('),
        'Choose the farthest AABB corner with overflow-safe hypot, undo Symmetry occurrence and solve local pivots relative to the reference origin.',
        'U3', 'shared')
    for name in ('edit.history', 'transform.apply', 'transform.set'):
        add(name, 'portable object transform history',
            locate(sources, 'editor/transform_edit.cpp', 'BatchPlanStatus planTransformBatch(', 'bool resolveTransformEdit(',
                   'bool encodeTransformBatch(', 'bool decodeTransformBatch(') +
            locate(sources, 'scene/scene_history.cpp', 'planTransformBatch(reqs, frozen, planned)', 'resolveTransformEdit(edit, cur,') +
            locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_transform_plan_v1(', 'frame_wasm_transform_replay_v1(') +
            locate(sources, WEB, 'ex.frame_wasm_transform_plan_v1(', 'ex.frame_wasm_transform_replay_v1(',
                   'FrameWasmCore.planTransformBatch(', 'FrameWasmCore.replayTransformBatch(',
                   'function restoreTransformBatch(', 'function prepareTransformWrite('),
            'Plan compact immutable FTB\\x01 transform journals with frozen default pivots and validate live or projected state with AllowLocalDrift on Undo/Redo.',
            'U3', 'shared')
    add('transform.set', 'portable single-root position',
        locate(sources, 'editor/position.cpp', 'PositionResult placePosition(', 'bool writePosition(') +
        locate(sources, 'scene/scene_history.cpp', 'bool SceneStore::setObjectPositionMm(', 'HistoryPositionOp::capture(', 'bool HistoryPositionOp::apply(', 'editor::writePosition(') +
        locate(sources, 'editor/frame_ai_editing.cpp', 'scene.setObjectPositionMm(') +
        locate(sources, 'ui/editor_ui_fields.cpp', 'scene.setObjectPositionMm(') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_position_v1(', 'frame_wasm_replay_position_v1(') +
        locate(sources, WEB, 'function applyObjectPosition(', 'function admitPosition(', 'function projectGroupLeases(',
               'function restorePosition(', 'FrameWasmCore.replayPosition('),
        'Set one pivot coordinate in mm. Check the projected owner before transfer and replay exact local translations on the live basis. Preserve live selection.',
        'U2.2', 'shared')
    add('edit.history', 'portable rescale',
        locate(sources, 'editor/rescale.cpp', 'RescaleStatus planRescale(') +
        locate(sources, 'scene/scene_hierarchy.cpp', 'bool SceneStore::rescaleSelectedOrScene(', 'editor::planRescale(') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_plan_rescale_v1(') +
        locate(sources, WEB, 'ex.frame_wasm_plan_rescale_v1(', 'FrameWasmCore.planRescale(', 'async function rescaleScene('),
        'Select transform roots stopping at Cloner boundaries, stage local mm frames and validate all affected root and descendant world frames before mutating.',
        'U3', 'shared')
    add('Numeric field', 'portable numeric expression',
        locate(sources, 'core/pure_math.cpp', 'bool parseFiniteExpression(', 'bool expressionText(', 'readFiniteDecimal(') +
        locate(sources, 'core/decimal.hpp', 'const char* readFiniteDecimal(') +
        locate(sources, 'ui/editor_ui_frame.cpp', 'editor::parseFiniteExpression(editBuffer_, parsed)') +
        locate(sources, 'native/wasm/wasm_pure_anim_api.cpp', 'frame_wasm_eval_expr(', 'frame::parseFiniteExpression(') +
        locate(sources, WEB, 'numericExpressionValue(input.value)', 'globalThis.frameWasm.evalExpression(', 'ex.frame_wasm_eval_expr('),
        'Read Unicode field expressions, preserving finite Float64 values, decimal commas and right-associative powers. Public commands receive numbers.',
        'U3', 'shared')
    add('transform.set', 'portable numeric scrub',
        locate(sources, 'editor/numeric_scrub.cpp', 'i32 advanceNumericScrub(', 'f64 numericStepFor(', 'f64 numericEdit(') +
        locate(sources, 'ui/editor_ui_frame.cpp', 'editor::advanceNumericScrub(', 'editor::numericStepFor(', 'editor::numericEdit(') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_numeric_scrub_step_v2(',
               'frame_wasm_numeric_step_v1(', 'frame_wasm_numeric_edit_v1(') +
        locate(sources, WEB, 'ex.frame_wasm_numeric_scrub_step_v2(', 'FrameWasmCore.numericScrubStep(',
               'ex.frame_wasm_numeric_step_v1(', 'FrameWasmCore.numericStepFor(',
               'ex.frame_wasm_numeric_edit_v1(', 'FrameWasmCore.numericEdit('),
        'Keep typed precision and share integer bounds, wheel and arrow increments, modifiers and 6-DIP scrub rounding across hosts.',
        'U3', 'shared')
    for name in ('scene.update', 'fields.write', 'edit.history'):
        add(name, 'portable object property edits',
            locate(sources, 'editor/property_edit.cpp', 'PlanStatus planPropertyEdits(', 'bool resolvePropertyEdit(',
                   'bool finishPropertyPaint(', 'bool encodePropertyBatch(', 'bool decodePropertyBatch(') +
            locate(sources, 'scene/scene_properties.cpp', 'return planPropertyEdits(requests, out);',
                   'editor::property::finishPropertyPaint(enable, rows, commit, batch)') +
            locate(sources, 'scene/scene_history.cpp', 'editor::property::resolvePropertyEdit(edit,') +
            locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_property_plan_v1(',
                   'frame_wasm_property_replay_v1(') +
            locate(sources, WEB, 'ex.frame_wasm_property_plan_v1(', 'ex.frame_wasm_property_replay_v1(',
                   'function frameWriteProperties(',
                   'function finishTreePaint(', 'function preparePropertyWrite('),
            'Validate UTF-8 names, coalesce duplicate owners, resolve competing Camera Enable ownership, commit ordered Browser writes on release and replay immutable bidirectional PropertyBatch records across both hosts.',
            'U3', 'shared')
    for name in ('scene.update', 'fields.write'):
        add(name, 'portable polygon crease cosine',
            locate(sources, 'geometry/canonical_mesh.cpp', 'f32 polygonCreaseCos(', 'polygonCreaseCos(mesh.creaseAngleDeg)',
                   'geometry::dihedralCos(faceUnitND[c / 3], faceUnitND[m / 3],') +
            locate(sources, 'native/wasm/wasm_web_accel_api.cpp', 'float frame_wasm_poly_crease_cos(',
                   'return frame::polygonCreaseCos(', 'mesh.computeCreaseNormals({})') +
            locate(sources, WEB, 'ex.frame_wasm_poly_crease_cos(', 'FrameWasmCore.polygonCreaseCos(',
                   'function writeCreaseSettings(', 'writeCreaseSettings(gpu,proxy)', 'fn classifyEdgeCrease('),
            'Compute the cosine before narrowing and preserve the smooth tie at 90 degrees. GPU normals and alias allocation remain host operations.',
            'U3', 'shared')
    for name, entry, native in (
        ('fields.read', 'const runFieldsRead =', 'describeFields(curRev, obsFrame)(row, out)'),
        ('fields.list', 'const runFieldsList =', 'auto append = [&](std::string fid)'),
        ('fields.readBatch', 'const runFieldsReadBatch =', 'std::move(rows), describeFields(curRev, obsFrame)'),
    ):
        add(name, 'portable field validation',
            locate(sources, 'editor/fields_contract.cpp', 'bool validateParamStringUtf8(', 'bool validateParamStringUtf16(') +
            locate(sources, 'editor/frame_ai_collaboration.cpp', 'auto observeField =', 'fields::classifyField(') +
            locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_field_validate_text_v1(') +
            locate(sources, 'native/wasm/wasm_document_api.cpp', 'frame_wasm_doc_session_exec_v1(') +
            locate(sources, WEB, entry, 'FrameFields.query(', 'globalThis.frameWasm.validateFieldText(2,', 'ex.frame_wasm_field_validate_text_v1(',
                   'ex.frame_wasm_doc_session_exec_v1('),
            'Validate text and scalar values through the portable fields contract.', 'U9', 'shared')
        add(name, 'host descriptor construction',
            locate(sources, WEB, 'function descriptor(n,field,', 'function query(a) {') +
            locate(sources, 'editor/frame_ai_collaboration.cpp', 'auto fieldRow =', 'auto describeFields =', native),
            'Project captured field values and availability at the observed epoch.')
    add('fields.write', 'portable fields contract',
        locate(sources, 'editor/fields_contract.cpp', 'validateNativeNameUtf16(', 'validateWriteBatch(') +
        locate(sources, 'editor/frame_ai_collaboration.cpp', 'fields::validateWriteBatch(') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_field_validate_text_v1(',
               'frame_wasm_field_native_options_v2(') +
        locate(sources, 'native/wasm/wasm_document_api.cpp', 'frame_wasm_doc_session_exec_v1(') +
        locate(sources, WEB, 'FrameFields.query(', 'FrameFields.apply(', 'ex.frame_wasm_field_validate_text_v1(',
               'ex.frame_wasm_field_native_options_v2(', 'ex.frame_wasm_doc_session_exec_v1('),
        'Apply shared text limits, parameter options and write preflight to host-supplied classifications and CAS flags.',
        'U9', 'shared')
    add('fields.write', 'host field classification and publication',
        locate(sources, WEB, 'function descriptor(n,field,', 'function query(a) {', 'function apply(a) {', 'function checkpoint(before)', 'async function frameApplyUiLease(') +
        locate(sources, 'editor/frame_ai_collaboration.cpp', 'fields::classifyField(', 'applyBags(scene,', 'applyBags(self,'),
        'Compare field availability, observed revisions, no-op detection, publication and replay. Preserve pending Redo on refusal.')
    add('authorData.replace', 'portable document reservation admission',
        locate(sources, 'core/pure_math.cpp', 'ReservationLedger::Status ReservationLedger::admit(',
               'after - before > std::numeric_limits<size_t>::max() - ids') +
        locate(sources, 'scene/scene_data.hpp', 'reservations().admit(prior, prior + 1)') +
        locate(sources, 'editor/author_contract.cpp', 'AuthorStatus preflightAuthorLedger(', 'plan.admit(prior, env.identityCount())') +
        locate(sources, 'editor/frame_ai_collaboration.cpp', 'author::preflightAuthorLedger(scene.authorData(), guid') +
        locate(sources, 'scene/scene_store.cpp', 'preflightAuthorLedger(scene.authorData(), {}, root_') +
        locate(sources, 'io/hash_codec.cpp', 'ledger.admit(0, count)') +
        locate(sources, 'native/wasm/wasm_pure_anim_api.cpp', 'frame_wasm_author_ledger(', 'plan.admit(words[i], words[i + 1])') +
        locate(sources, WEB, 'function reservationPlan(', 'globalThis.frameWasm.authorLedger(rows)',
               'ex.frame_wasm_author_ledger(', 'reservationPlan([[value, next]]'),
        'Admit distinct per-owner identity counts for editing, history, copy and HASH input. The hosts own '
        'membership storage, replay snapshots and publication.', 'U3', 'shared')
    for name in ('authorData.replace', 'authorData.get'):
        add(name, 'portable authorData contract',
            locate(sources, 'editor/author_contract.cpp', 'validateAuthorEnvelope(', 'remapStoredAuthorEnvelope(', 'planAuthorReplace(') +
            locate(sources, 'editor/frame_ai_collaboration.cpp', 'author::planAuthorReplace(') +
            locate(sources, 'native/wasm/wasm_document_api.cpp', 'frame_wasm_doc_session_exec_v1(', 'frame_wasm_doc_session_host_v1(') +
            locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_author_validate_v1(', 'frame_wasm_author_transform_v1(') +
            locate(sources, WEB,  "dispatchAuthor(h, 'authorData.replace',", 'wasm.editorSessionExec(', 'ex.frame_wasm_author_validate_v1(',
                   'ex.frame_wasm_author_transform_v1('),
            'Share schema validation, reference remapping, semantic replacement and inverse capacity planning.',
            'U9', 'shared')
    for name in ('scene.convert', 'scene.connect'):
        single = name == 'scene.convert'
        add(name, 'portable scoped author references',
            locate(sources, 'editor/author_contract.cpp', 'bool remapAuthorRefsArray(', 'findStringMap(ownerMap, "scene")',
                   'changed |= remapAuthorRefsArray(', 'const bool changed = remapAuthorRefsArray(') +
            locate(sources, 'io/file_instance.cpp', 'owners.emplace_back("scene",', 'editor::author::remapStoredAuthorEnvelope(') +
            locate(sources, 'editor/frame_ai_tools.cpp', 'state->fileRuntime->makeInstancesEditable(',
                   'return localize({&id, 1});' if single else 'auto result = localize(instIds);') +
            locate(sources, 'io/file_instance.cpp', 'return localizeFileInstance(scene, meshes, jobs,',
                   'bool ready = localizeExternalFileRecursive(resolved,') +
            locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'editor::author::remapAuthorEnvelope(') +
            locate(sources, WEB, "authorMapping.set('scene', fileRoot)", 'FrameAuthorData.remap(importedAuthorData,',
                   'globalThis.frameWasm.authorTransform(0,', 'ex.frame_wasm_author_transform_v1(',
                   'await unpackInstance(n)' if single else 'await frameEngine.unpackInstance(firstEntry.node, copies)'),
            'Resolve record IDs within the linked scope. Move scene references to the local file root. Keep unresolved links inert.',
            'U3', 'shared')
        add(name, 'portable Instance pivot cancellation',
            locate(sources, 'core/math.hpp', 'static bool tryInverseAffine(') +
            locate(sources, 'scene/scene_instances.cpp', 'bool InstanceParams::localizeFrame(', 'Mat4d::tryInverseAffine(') +
            locate(sources, 'scene/scene_hierarchy.cpp', 'InstanceParams::localizeFrame(', 'SceneFrame::fromMm(rootLocal)') +
            locate(sources, 'native/wasm/wasm_core_io_api.cpp', '!InstanceParams::localizeFrame(') +
            locate(sources, WEB, 'ex.frame_wasm_instance_local_v1(', 'globalThis.frameWasm.instanceLocal(objectPivot(',
                   'await unpackInstance(n)' if single else 'await frameEngine.unpackInstance(firstEntry.node, copies)'),
            'Keep the placement. Cancel only the source pivot in the new local frame. Reject a singular inverse.', 'U3', 'shared')
    add('scene.convert', 'portable convert and cleanup plan',
        locate(sources, 'editor/convert_edit.cpp', 'planConvert(', 'planConsumedCleanup(') +
        locate(sources, 'scene/scene_hierarchy.cpp', 'SceneStore::buildConvertInputs(', 'SceneStore::applyConvertCleanup(', 'planConsumedCleanup(', 'planConvert(') +
        locate(sources, 'editor/frame_ai_tools.cpp', 'planConvert(cNodes, cRefs, slot,') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_plan_convert_v1(', 'editor::convert::planConvert(', 'editor::convert::planConsumedCleanup(') +
        locate(sources, WEB, 'function frameApplyConvertCleanup(', 'globalThis.frameWasm.planConvert(', 'ex.frame_wasm_plan_convert_v1('),
        'Classify Make Editable stages across all kinds, reject active descendant build errors, preserve transitive external references, freeze surviving Targets and delete consumed inputs in strict post-order.',
        'U4k', 'shared')
    add('scene.connect', 'portable connect planner',
        locate(sources, 'editor/convert_edit.cpp', 'planConnect(', 'isConnectableKind(') +
        locate(sources, 'editor/frame_ai_tools.cpp', 'planConnect(cNodes, reqSlots, plan)') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_plan_connect_v1(', 'editor::convert::planConnect(') +
        locate(sources, WEB, 'globalThis.frameWasm.planConnect(nodes, liveTargets)', 'ex.frame_wasm_plan_connect_v1('),
        'Filter top-level antichain roots, reject non-convertible kinds and Morph-tagged topology merges, and schedule ordered family steps (Instance, ReplicaGroup, QuadPatch, Spline, Mesh, SplinePatch).',
        'U4k', 'shared')
    for name in ('scene.convert', 'scene.connect'):
        add(name, 'portable local origin bake',
            locate(sources, 'editor/convert_edit.cpp', 'bakeLocalOriginFrame(') +
            locate(sources, 'scene/scene_hierarchy.cpp', 'bakeLocalOriginFrame(') +
            locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_bake_local_origin_v1(', 'editor::convert::bakeLocalOriginFrame(') +
            locate(sources, WEB, 'FrameWasmCore.bakeLocalOrigin(', 'globalThis.frameWasm.bakeLocalOrigin(', 'ex.frame_wasm_bake_local_origin_v1('),
            'Fold mesh localOrigin into owner local frame, owner pivot and surviving direct children in exact Float64 millimetres with finiteness validation.',
            'U4k', 'shared')
    instance_reads = {
        'scene.create': 'readInstanceSource(scene, pView, resolvedInstance, true)',
        'scene.update': 'readInstanceSource(scene, pobj, proposed)',
    }
    for name, instance_read in instance_reads.items():
        create = name == 'scene.create'
        add(name, 'portable Instance source patch',
            locate(sources, 'scene/scene_instances.cpp', 'u32 InstanceParams::sourceWrites(', 'const u32 write = sourceWrites(') +
            locate(sources, 'editor/frame_ai_tools.cpp', 'return proposed.applySource(', instance_read) +
            locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'return InstanceParams::sourceWrites(') +
            locate(sources, WEB, 'globalThis.frameWasm.instanceSource(patch)', 'ex.frame_wasm_instance_source_v1(',
                   'return FramePlugins.parameterPatch(owner ||', 'checkOwnerStorage(a.type, params, null, inputs, parent)' if create else
                   'checkOwnerStorage(n.type, params, n)'),
            'Apply omitted, cleared and bound source fields atomically. Reject conflicting assignments before publication.',
            'U3', 'shared')
    for name in ('edit.paste', 'scene.merge', 'scene.convert', 'scene.connect'):
        add(name, 'portable author root merge',
            locate(sources, 'editor/author_contract.cpp', 'AuthorStatus mergeAuthorEnvelopes(') +
            locate(sources, 'scene/scene_store.cpp', 'AuthorTransfer::prepare(', 'const auto status = mergeAuthorEnvelopes(') +
            locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'editor::author::mergeAuthorEnvelopes(') +
            locate(sources, WEB, 'globalThis.frameWasm.authorTransform(1,', 'ex.frame_wasm_author_transform_v1(') +
            (locate(sources, 'scene/scene_store.cpp', 'author.prepare(scene,') +
             locate(sources, WEB, 'g.clipboard ? FrameAuthorData.merge(') if name == 'edit.paste' else
             locate(sources, 'io/hash_codec.cpp', 'author.prepare(scene,') +
             locate(sources, WEB, 'FrameAuthorData.prepareMerge(', 'preparedAuthor.resolve()') if name == 'scene.merge' else
             locate(sources, 'scene/scene_hierarchy.cpp', 'author.prepare(*this, editor::author::authorEnvelopeValue(incoming), snaps)') +
             locate(sources, WEB, 'const g={space,clipboard:{objects:copied,roots,resources,records}}', 'await duplicateGizmoObjects(g);',
                    'g.clipboard ? FrameAuthorData.merge(')),
            'Append in source order, remap typed references and preserve destination reservations across replay.',
            'U3', 'shared')
    for name in ('edit.copy', 'scene.export', 'scene.convert', 'scene.connect'):
        add(name, 'portable outgoing record traversal',
            locate(sources, 'editor/author_contract.cpp', 'void AuthorClosure::follow(', 'graph.follow(') +
            locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'editor::author::computeAuthorClosure(') +
            locate(sources, WEB, 'globalThis.frameWasm.authorTransform(2,', 'ex.frame_wasm_author_transform_v1(') +
            (locate(sources, 'scene/scene_store.cpp', 'closure.include(') +
             locate(sources, WEB, 'FrameAuthorData.closure(FrameAuthorData.root(), clip.objects)') if name == 'edit.copy' else
             locate(sources, 'io/hash_plan.cpp', 'closure.include(*objectAuthors[cur])') +
             locate(sources, 'editor/frame_ai_tools.cpp', 'hash::plan::planExportSubset(') +
             locate(sources, WEB, 'globalThis.frameWasm.exportSubsetPlan({') if name == 'scene.export' else
             locate(sources, 'scene/scene_store.cpp', 'AuthorTransfer::reachable(', 'closure.include(') +
             locate(sources, 'scene/scene_hierarchy.cpp', 'AuthorTransfer::reachable(*this, snaps)') +
             locate(sources, WEB, 'FrameAuthorData.closure(FrameAuthorData.root(),copied)')),
            'Visit each reachable root once. Ignore unresolved and incoming-only links. Protect referenced retired IDs.',
            'U3', 'shared')
    # The four modes consume one UTF-16 buffer. No string encoding, epoch or resource
    # lookup in the host counts as evidence of a shared decision.
    doc_abi = 'native/wasm/wasm_core_io_api.cpp'
    doc_api = 'editor/frame_ai_views.cpp'
    doc_bridge = (locate(sources, WEB, 'ex.frame_wasm_doc_v1(') +
                  locate(sources, doc_abi, 'frame_wasm_doc_v1('))
    for name, route, fn, mode, why in (
        ('docs.search', 'literal search', 'search', 1, 'Find all non-overlapping UTF-16 matches.'),
        ('docs.replace', 'replacement guard', 'replacement', 0, 'Check expected content, surrogate boundaries and final length.'),
        ('docs.inspect', 'reference scanner', 'references', 2, 'Report exact tokens, line numbers and invalid mentions.'),
        ('scene.merge', 'reference scanner', 'references', 3, 'Remap incoming links without rewriting prose.'),
        ('scene.merge', 'append policy', 'admission', 3, 'Include the divider when checking the combined text limit.'),
    ):
        caller = 'doc::' + fn + '('
        if mode == 3:
            abi_call = 'doc::references(text)) if (ref.id)' if fn == 'references' else caller
            host = (doc_bridge +
                    locate(sources, 'io/hash_codec.cpp', 'scene.documentation().mergeDocumentation(') +
                    locate(sources, 'scene/scene_data.hpp', caller) +
                    locate(sources, WEB, 'FrameDocumentation.merge(checkedText,', 'globalThis.frameWasm.documentation(3,') +
                    locate(sources, doc_abi, abi_call))
        else:
            host = (locate(sources, doc_api, handlers[name], caller) +
                    locate(sources, 'native/wasm/wasm_document_api.cpp', 'frame_wasm_doc_session_exec_v1(', 'editor::registerCoreSceneCommands(') +
                    locate(sources, WEB, f'"{name}":[', "'" + name + "'", 'editorSessionExec('))
        add(name, 'portable Scene Doc ' + route,
            host + locate(sources, 'scene/documentation.cpp', ' ' + fn + '(') +
            (locate(sources, doc_api, '->bind(result.value->root, "matches", std::move(matches)') if fn == 'search' else []),
            why, 'U3', 'shared')
    add('docs.inspect', 'portable Scene Doc reference status',
        locate(sources, 'scene/documentation.cpp', 'const char* referenceStatus(') +
        locate(sources, doc_api, 'doc::referenceStatus(') +
        locate(sources, 'native/wasm/wasm_document_api.cpp', 'frame_wasm_doc_session_exec_v1(') +
        locate(sources, WEB, "dispatch('docs.inspect',{},true)", 'ex.frame_wasm_doc_session_exec_v1('),
        'Classify valid and invalid mentions with live owner counts via live WasmDocumentSession.', 'U3', 'shared')
    add('authorData.inspect', 'portable author reference status',
        locate(sources, 'editor/author_contract.cpp', 'const char* classifyReferenceStatus(') +
        locate(sources, 'editor/frame_ai_collaboration.cpp', 'author::classifyReferenceStatus(') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_author_reference_status_v1(',
               'editor::author::classifyReferenceStatus(') +
        locate(sources, WEB, 'globalThis.frameWasm.authorReferenceStatus(', 'ex.frame_wasm_author_reference_status_v1('),
        'Resolve detached references, owner multiplicity and record presence before reading field state.', 'U3', 'shared')
    for name in ('scene.create', 'scene.update', 'scene.group'):
        add(name, 'portable replica dependencies',
            locate(sources, 'editor/parent_edit.cpp', 'bool validReplicaLinks(') +
            locate(sources, 'scene/scene_hierarchy.cpp', 'bool SceneStore::validReplicaGraph(',
                   'editor::validReplicaLinks(rows)', 'validReplicaGraph(inputs, parent, {}, &desc)',
                   'validReplicaGraph({&id, 1}, newParent, replacement)', 'validReplicaGraph(adopted, parent)') +
            locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_replica_links_v1(',
                   'editor::validReplicaLinks({rows, count})') +
            locate(sources, WEB, 'globalThis.frameWasm.replicaLinks(', 'ex.frame_wasm_replica_links_v1(',
                   'FrameSpline.dependencyValid(parents, new Map(), [pending])',
                   'FrameSpline.dependencyValid(a.parent', 'FrameSpline.dependencyValid(parents,new Map(),[group])'),
            'Validate the final child and replica edges together, including newly adopted paths and indirect placement sources.',
            'U3', 'shared')
    for name in ('scene.update', 'diagnostics.replicas'):
        add(name, 'portable relative frames and occurrence paths',
            locate(sources, 'editor/replica_graph.cpp', 'objectRelativeFrame(', 'splineOccurrenceFrame(', 'resolvePickOccurrence(') +
            locate(sources, 'scene/scene_instances.cpp', 'replica::solveRelativeFrame(', 'replica::solveInstanceFrames(', 'replica::resolvePickOccurrence(') +
            locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_relative_frame_v1(', 'frame_wasm_replica_pick_v1(') +
            locate(sources, WEB, 'relativeFrames=FrameWasmCore.relativeFrames', 'FM.relativeFrames(', 'FrameWasmCore.replicaPick(',
                   'ex.frame_wasm_relative_frame_v1(', 'ex.frame_wasm_replica_pick_v1('),
            'Compose Float64 mm relative frames cancelling common ancestors across Cloner cuts, Instance pivots and nested Symmetry pick conjugation.',
            'U4', 'shared')
    for name in ('scene.update', 'view.solo'):
        add(name, 'portable dirty replica closure',
            locate(sources, 'editor/profile.hpp', 'bool visitProfiles(', 'bool visitProfileDependencies(') +
            locate(sources, 'editor/replica_graph.cpp', 'computeDirtyReplicaClosure(', 'visitProfileDependencies(') +
            locate(sources, 'scene/scene_evaluation.cpp', 'editor::visitProfileDependencies(') +
            locate(sources, 'scene/scene_instances.cpp', 'replica::computeDirtyReplicaClosure(') +
            locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_replica_dirty_v1(') +
            locate(sources, WEB, 'globalThis.frameWasm.replicaDirtyOwners(', 'ex.frame_wasm_replica_dirty_v1('),
            'Compute O(N+E) transitive replica invalidation without rebuilding unrelated generators on plain moves.',
            'U4', 'shared')
    for name in ('scene.update', 'scene.inspect', 'diagnostics.replicas'):
        add(name, 'portable replica occurrence graph and Cloner/Symmetry evaluation',
            locate(sources, 'editor/replica_graph.cpp', 'buildSymmetryMirrors(', 'computeSurfaceCofactorMeasure(',
                   'checkClonerCapacity(', 'checkReplicaLayout(', 'planReplicaFamily(', 'packWebGpuObjectFrame(') +
            locate(sources, 'scene/cloner.cpp', 'clonerFamilyPivotCanceledFrame(') +
            locate(sources, 'scene/scene_instances.cpp', 'replica::buildSymmetryMirrors(', 'replica::checkClonerCapacity(',
                   'replica::planReplicaFamily(', 'clonerFamilyPivotCanceledFrame(', 'replica::computeSurfaceCofactorMeasure(') +
            locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_surface_cofactor_v1(',
                   'frame_wasm_replica_plan_v1(', 'frame_wasm_symmetry_placements(', 'frame_wasm_pack_object_frames_v1(') +
            locate(sources, WEB, 'FrameWasmCore.surfaceCofactor(', 'FrameWasmCore.replicaPlan(',
                   'FrameWasmCore.symmetryPlacements(', 'FrameWasmCore.replicaPackObjectFrames(',
                   'ex.frame_wasm_surface_cofactor_v1(', 'ex.frame_wasm_replica_plan_v1(', 'ex.frame_wasm_symmetry_placements(', 'ex.frame_wasm_pack_object_frames_v1('),
            'Evaluate Symmetry mirror ordering, overflow-safe surface cofactor measures, Cloner capacity/pivot-cancel and batched WebGPU ObjectFrame packing.',
            'U4', 'shared')
    add('diagnostics.replicas', 'portable replica diagnostics',
        locate(sources, 'editor/replica_graph.cpp', 'void ReplicaDiagReport::append(') +
        locate(sources, 'editor/frame_ai_views.cpp', 'rep.append(isDirect,', 'std::move(rep.copies)') +
        locate(sources, 'native/wasm/wasm_document_api.cpp', 'frame_wasm_doc_replica_rows_v1(', 'report->append(true,') +
        locate(sources, WEB, 'FrameWasmCore.observeReplicas(', 'ex.frame_wasm_doc_replica_rows_v1('),
        'Count occurrences and extract requested rows from the live host publication. GPU allocation and draw counters stay with the renderer.',
        'U4', 'shared')
    for name in ('scene.update', 'edit.history'):
        add(name, 'portable Instance binding replay',
            locate(sources, 'editor/parent_edit.cpp', 'const Guid128* instanceTarget(') +
            locate(sources, 'editor/frame_ai_tools.cpp', 'const InstanceBinding binding{',
                   'instanceTarget(binding, prior.sourceGuid, false)') +
            locate(sources, 'scene/scene_history.cpp', 'return binding(item, undo);',
                   'editor::instanceTarget(edit, *current, undo)', 'editor::instanceTarget(item, current->sourceGuid, isUndo)') +
            locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_write_instance_v1(',
                   'editor::instanceTarget(*edit, *live, inverse != 0)') +
            locate(sources, WEB, 'ex.frame_wasm_write_instance_v1(', 'FrameWasmCore.writeInstance(',
                   'commitInstanceSource(n,params)', 'prepareInstanceWrite(state.instanceEdit,back,projection',
                   'frameNodeByHash(writes.binding.hash).params.object=writes.binding.source;'),
            'Write the other Object GUID only if the live Instance matches the recorded endpoint.',
            'U3', 'shared')
    add('scene.update', 'portable parent assignment', locate(sources, 'editor/ungroup.cpp', 'ParentResult changeParent(') +
        locate(sources, 'scene/scene_hierarchy.cpp', 'editor::changeParent(') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_change_parent_v1(') +
        locate(sources, WEB, 'function prepareParentChange(', 'function commitParentChanges('),
        'Preserve the row slot, cancel the shared ancestor path and compute the new local frame.',
        'U2.2', 'shared')
    add('edit.history', 'portable parent writes',
        locate(sources, 'editor/parent_edit.cpp', 'const ParentState* parentTarget(', 'bool writeParent(') +
        locate(sources, 'scene/scene_history.cpp', 'editor::parentTarget(', 'ok = installParentFrame(') +
        locate(sources, 'scene/scene_hierarchy.cpp', 'editor::writeParent(') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_write_parents_v1(') +
        locate(sources, WEB, 'function prepareParentWrites(', 'function publishParentWrites('),
        'Check the live source link and publish the chosen GUID and local frame on edit, replay and rollback.',
        'U2.2', 'shared')
    for name in ('scene.open', 'scene.save', 'authorData.replace'):
        add(name, 'portable FrameValue wire rules',
            locate(sources, 'core/frame_value_wire.hpp', 'auto readToken(', 'i64 readUint(', 'int vectorTag(',
                   'bool writeTyped(', 'void writeInteger(', 'void writeString(', 'void writeCollection(') +
            locate(sources, 'core/frame_value.cpp', 'bool encodeFrameValue(', 'bool decodeFrameValue(',
                   'bool encodeFrameValueStream(', 'bool flattenFrameValueToTape(',
                   'bool extractFrameValueStrings(', 'wire::readToken(*this, false)',
                   'wire::writeTyped(writer,', 'wire::vectorTag(') +
            locate(sources, 'io/hash_codec.cpp', 'decodeFrameValue(', 'encodeFrameValue(') +
            locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_fv_encode_v1(',
                   'frame_wasm_fv_decode_v1(', 'frame_wasm_fv_strings_v1(',
                   'hash::decodeFrameValue(', 'hash::encodeFrameValue(') +
            locate(sources, WEB, 'function encode(input,replacer,command=false){',
                   'function decode(input,reviver,stringsOnly=false){',
                   'ex.frame_wasm_fv_encode_v1(', 'ex.frame_wasm_fv_decode_v1(', 'ex.frame_wasm_fv_strings_v1('),
            'Use one C++23 wire codec for tags, widths, string interning, command key ordering, vector selection and expansion-budgeted decoding across Desktop and WASM.',
            'U14a', 'shared')
    for name in ('scene.open', 'scene.merge'):
        add(name, 'portable HASH document validation and hierarchy plan',
            locate(sources, 'io/hash_plan.cpp', 'Status validateHashDocumentPlan(', 'const char* meshLayoutError(') +
            locate(sources, 'io/hash_codec.cpp', 'plan::validateHashDocumentPlan(gm, metaRows,', 'plan::meshLayoutError(') +
            locate(sources, 'native/wasm/wasm_io_plan_api.cpp', 'frame_wasm_hash_validate_plan_v2(', 'validateHashDocumentPlan(', 'frame_wasm_hash_mesh_v1(') +
            locate(sources, WEB, 'globalThis.frameWasm.hashValidatePlan({', 'ex.frame_wasm_hash_validate_plan_v2,',
                   'ex.frame_wasm_hash_mesh_v1(', 'FrameWasmCore.hashMesh(o,pBytes,', 'globalThis.frameWasm.hashMesh(o,p.byteLength,'),
            'Validate schema v1, owner uniqueness, balanced affine transforms, iterative hierarchy cycles, XOR plugin collisions, appearance references, polygon masks and UV layout across both hosts.',
            'U7', 'shared')
    for name in ('scene.file.sync', 'scene.file.reload', 'scene.file.changes', 'scene.save'):
        add(name, 'portable HASH file index version and diff',
            locate(sources, 'io/hash_plan.cpp', 'std::string computeIndexVersion(', 'void diffFileIndexes(') +
            locate(sources, 'native/wasm/wasm_io_plan_api.cpp', 'frame_wasm_hash_index_diff_v1(', 'computeIndexVersion(', 'diffFileIndexes(') +
            locate(sources, WEB, 'globalThis.frameWasm.hashIndexVersion(records)', 'globalThis.frameWasm.hashIndexDiff(',
                   'ex.frame_wasm_hash_index_diff_v1('),
            'Compute deterministic 2048-line SHA-256 HASH index versions and 13-field owner/global change diffs from one C++23 implementation.',
            'U7', 'shared')
    for name in ('scene.export', 'scene.saveAs'):
        add(name, 'portable HASH export subset closure',
            locate(sources, 'io/hash_plan.cpp', 'Status planExportSubset(') +
            locate(sources, 'editor/frame_ai_tools.cpp', 'hash::plan::planExportSubset(rows, extraRefs,') +
            locate(sources, 'native/wasm/wasm_io_plan_api.cpp', 'frame_wasm_export_subset_plan_v1(', 'planExportSubset(') +
            locate(sources, WEB, 'globalThis.frameWasm.exportSubsetPlan({', 'ex.frame_wasm_export_subset_plan_v1,'),
            'Resolve iterative transitive export dependencies (Instance, Target, Cloner, extraRefs, AuthorClosure, retired tombstones), promoted roots and inherited materials.',
            'U7', 'shared')
    for name in ('scene.share', 'scene.open'):
        add(name, 'portable share URL v1 and legacy #hash codec',
            locate(sources, 'io/hash_plan.cpp', 'Status encodeShareUrl(', 'Status decodeShareUrl(') +
            locate(sources, 'io/hash_codec.cpp', 'plan::encodeShareUrl(rawHash, baseUrl, outUrl)', 'plan::decodeShareUrl(urlOrHash, 0u, hashPayload)') +
            locate(sources, 'native/wasm/wasm_io_plan_api.cpp', 'frame_wasm_share_link_v1(', 'encodeShareUrl(', 'decodeShareUrl(') +
            locate(sources, WEB, 'globalThis.frameWasm.shareEncode(raw,', 'globalThis.frameWasm.shareDecode(value,',
                   'ex.frame_wasm_share_link_v1('),
            'Encode and decode canonical RFC1952 gzip + base64url #scene=v1. and legacy #hash= links with duplicate-fragment and 16 MiB / 512 MiB payload bounds.',
            'U7', 'shared')
    for name in ('scene.export', 'scene.export.read', 'scene.save', 'scene.saveAs', 'instance.files', 'scene.file.sync', 'scene.file.reload', 'scene.file.request'):
        add(name, 'portable file containment, export and sync policy',
            locate(sources, 'io/file_policy.cpp', 'FileError normalizeContainedRelativePath(', 'std::string computeDependencyDigest(',
                   'FileError validateExportRequest(', 'FileError validateExportReadRange(', 'FileError validateFileRequest(',
                   'SyncDecision evaluateProjectSync(') +
            locate(sources, 'io/file_instance.cpp', 'policy::computeDependencyDigest(pairs)', 'policy::normalizeContainedRelativePath(relUtf8,') +
            locate(sources, 'editor/frame_ai_tools.cpp', 'io::policy::validateExportRequest(', 'io::policy::validateExportReadRange(',
                   'io::policy::validateFileRequest(', 'io::policy::evaluateProjectSync(') +
            locate(sources, 'native/wasm/wasm_io_plan_api.cpp', 'frame_wasm_file_policy_v1(') +
            locate(sources, WEB, "globalThis.frameWasm.filePolicy('normalizePath',", "globalThis.frameWasm.filePolicy('validateExport',",
                   "globalThis.frameWasm.filePolicy('validateExportRead',", "globalThis.frameWasm.filePolicy('evaluateSync',",
                   'review(current,snapshot,dirty(),options)', 'review(expected,remote,true)', 'ex.frame_wasm_file_policy_v1('),
            'Share path containment and DOS reserved-name rejection, dependency digests, export/chunk range checks and project sync conflict rules.',
            'U7', 'shared')
    add('scene.export', 'portable Player assets declaration parser',
        locate(sources, 'io/file_policy.cpp', 'FileError parsePlayerAssetsRecords(', 'FileError parsePlayerAssetsEnvelopes(') +
        locate(sources, 'io/player_overlay.cpp', 'policy::parsePlayerAssetsEnvelopes(envelopes, spec,') +
        locate(sources, 'native/wasm/wasm_io_plan_api.cpp', 'frame_wasm_player_assets_v1(', 'parsePlayerAssetsRecords(') +
        locate(sources, WEB, 'globalThis.frameWasm.playerAssets(recs)', 'ex.frame_wasm_player_assets_v1,'),
        'Validate and deduplicate frame.player-assets v1 resource, plugin and stock declarations identically across HTML Player and EXE Player export.',
        'U7', 'shared')
    for name in ('docs.get', 'docs.create', 'docs.update', 'docs.delete', 'docs.replace'):
        add(name, 'portable Scene Doc session, version token, barrier and local Undo OT',
            locate(sources, 'scene/documentation.cpp', 'bool isWhitespaceOnlyUtf8(', 'bool isWhitespaceOnlyUtf16(',
                   'bool parseVersionToken(', 'std::string formatVersionToken(', 'DocBarrierState::beginSeal(',
                   'u8 transformDocPatchForRemoteEdit(') +
            locate(sources, 'scene/scene_data.hpp', 'doc::isWhitespaceOnlyUtf8(s)', 'doc::formatVersionToken(') +
            locate(sources, 'editor/frame_ai_views.cpp', 'scene.documentation().versionToken()') +
            locate(sources, 'native/wasm/wasm_u9_data_api.cpp', 'frame_wasm_doc_session_v1(') +
            locate(sources, WEB, 'globalThis.frameWasm.docSession(', 'ex.frame_wasm_doc_session_v1('),
            'Share ECMAScript whitespace normalization, canonical <epoch>:<revision> tokens, flush/seal barrier transitions and O(1) disjoint local-undo OT.',
            'U9', 'shared')
    for name in ('tag.list', 'tag.read', 'tag.set', 'plugins.list', 'plugins.describe', 'plugins.create'):
        add(name, 'portable plugin manifest, tag declaration, record and tag.set contract',
            locate(sources, 'editor/plugin_contract.cpp', 'PluginStatus validatePluginTagDeclaration(',
                   'PluginStatus validatePluginTagParams(', 'PluginStatus validateManifest(',
                   'PluginStatus validatePluginRecordValue(', 'PluginStatus planPluginTagSet(',
                   'PluginStatus remapPluginAuthoring(') +
            locate(sources, 'editor/plugin_host.cpp', 'plugin::validateManifest(root,') +
            locate(sources, 'editor/frame_ai_materials.cpp', 'plugin::validatePluginTagDeclaration(', 'plugin::planPluginTagSet(') +
            locate(sources, 'native/wasm/wasm_u9_data_api.cpp', 'frame_wasm_plugin_contract_v1(') +
            locate(sources, WEB, 'globalThis.frameWasm.pluginContract(0,', 'globalThis.frameWasm.pluginContract(1,',
                   'globalThis.frameWasm.pluginContract(2,', 'globalThis.frameWasm.pluginContract(3,',
                   'globalThis.frameWasm.pluginContract(4,', 'ex.frame_wasm_plugin_contract_v1('),
            'Validate plugin manifests, catalogues, tag declarations/params, binary HASH records and atomic multi-target tag.set plans from one C++23 core.',
            'U9', 'shared')
    for name in ('programs.describe', 'programs.status', 'programs.panel', 'programs.surfaces',
                 'programs.start', 'programs.stop', 'programs.restart', 'programs.invoke',
                 'programs.job', 'programs.terminateContext'):
        add(name, 'portable Scene Control commands, surface layout and descriptors',
            locate(sources, 'editor/scene_control_contract.cpp', 'OverlayRect computeOverlayRect(',
                   'ControlStatus validateSurfaceOptions(', 'ControlStatus validateControlCommand(',
                   'ControlStatus validateSceneControlDescriptor(', 'FV ProgramIndex::collect(', 'FV programPlans(const SceneStore&', 'FV programPlans(FV&') +
            locate(sources, 'editor/frame_ai_collaboration.cpp', 'scene_control::validateControlCommand(') +
            locate(sources, 'ui/scene_control_host.cpp', 'computeOverlayRect(cfg, vpW, vpH,',
                   'appendFrameValueJson(programs, catalog, true)') +
            locate(sources, 'app_frame/main.cpp', 'editor::scene_control::programPlans(scene)') +
            locate(sources, 'native/wasm/wasm_u9_data_api.cpp', 'frame_wasm_scene_control_v1(') +
            locate(sources, WEB, 'globalThis.frameWasm.sceneControl(1,',
                   'globalThis.frameWasm.sceneControl(2,', 'globalThis.frameWasm.sceneControl(3,',
                   'ex.frame_wasm_scene_control_v1('),
            'Validate commands and overlay layout. Resolve program owners, source dependencies, aliases, bindings and startup in C++ before invoking the ESM host.',
            'U9', 'shared')
    for name in ('fields.list', 'fields.read', 'fields.readBatch', 'fields.write'):
        add(name, 'portable batched field descriptor projection',
            locate(sources, 'editor/fields_contract.cpp', 'void planFieldReadBatch(') +
            locate(sources, 'editor/frame_ai_collaboration.cpp', 'fields::planFieldReadBatch(') +
            locate(sources, 'native/wasm/wasm_u9_data_api.cpp', 'frame_wasm_field_descriptor_batch_v1(') +
            locate(sources, WEB, 'globalThis.frameWasm.fieldDescriptorBatch(0,', 'ex.frame_wasm_field_descriptor_batch_v1('),
            'Project canonical field access, phase, availability, writeUnavailable and numeric bounds flags identically across Desktop and PWA.',
            'U9', 'shared')
    for name in ('authorData.replace', 'edit.history'):
        add(name, 'portable author history tombstone union',
            locate(sources, 'editor/author_contract.cpp', 'AuthorStatus unionHistoryEnvelope(') +
            locate(sources, 'native/wasm/wasm_u9_data_api.cpp', 'editor::author::unionHistoryEnvelope(') +
            locate(sources, WEB, 'globalThis.frameWasm.fieldDescriptorBatch(1,'),
            'Preserve retired and allocated author record tombstones across history replay without host-specific union loops.',
            'U9', 'shared')
    for name in ('edit.history', 'api.batch'):
        add(name, 'portable transaction journal',
            locate(sources, 'editor/history_journal.hpp', 'class HistoryJournal {', 'bool begin(', 'uint64_t append(',
                   'void combine(', 'ReplayOrder plan(', 'bool complete(', 'void retire(') +
            locate(sources, 'editor/command_service.cpp', 'ReplayOrder replayOrder(') +
            locate(sources, 'scene/scene_store.hpp', 'editor::HistoryJournal<HistoryEntry> history_', 'struct HistoryHostLeaseOp {') +
            locate(sources, 'scene/scene_history.cpp', 'history_.begin(', 'history_.append(', 'history_.combine(',
                   'history_.rollback()', 'history_.plan(isUndo)', 'history_.complete(isUndo, entry.seq)',
                   'projection.accept(entry.ops[replay.index(i)]', 'entry.ops[steps.index(i)]',
                   'SceneStore::commitHostLease(', 'SceneStore::beginTransfer(', 'SceneStore::stepTransfer(') +
            locate(sources, 'native/wasm/wasm_document_api.cpp', 'frame_wasm_doc_session_history_v1(',
                   'doc.scene.commitHostLease(', 'doc.scene.beginTransfer(', 'doc.scene.stepTransfer(',
                   'doc.scene.commitAtomicBatch(') +
            locate(sources, WEB, 'ex.frame_wasm_doc_session_history_v1(', 'function frameSessionHistory(',
                   'function projectGroupLeases(', 'async function transferHistory('),
            'Assign ordered transaction IDs, stage batches, select and move complete ranges, preserve Redo on rollback '
            'and expose branch status through one C++23 SceneStore::HistoryJournal<HistoryEntry> on both hosts.', 'U13b', 'shared')
    for name in ('edit.history', 'api.batch'):
        add(name, 'portable history budget ledger',
            locate(sources, 'editor/history_edit.cpp', 'size_t computeBudgetEvictionPrefix(') +
            locate(sources, 'scene/scene_history.cpp', 'editor::history::computeBudgetEvictionPrefix(',
                   'SceneStore::admitHostTransfer(', 'SceneStore::trimHostHistory(') +
            locate(sources, 'native/wasm/wasm_document_api.cpp', 'doc.scene.admitHostTransfer(', 'doc.scene.trimHostHistory(') +
            locate(sources, WEB, 'function frameTrimHistory(', 'frameSessionHistory(10,', 'frameSessionHistory(11,'),
            'Enforce unified 64-bit total and UI byte budgets, exact C-16 transfer admission and prefix retirement across both branches.',
            'U13b', 'shared')
    for name in ('edit.history', 'scene.update', 'material.rename', 'material.surfaces'):
        add(name, 'portable compact history payloads',
            locate(sources, 'editor/history_edit.cpp', 'Status planHistoryBatch(', 'bool encodeHistoryBatch(',
                   'bool decodeHistoryBatch(', 'Status resolveParamDelta(', 'Status resolveMaterialDelta(') +
            locate(sources, 'scene/scene_history.cpp', 'editor::history::SelectionEdit', 'editor::history::RowOrderEdit',
                   'editor::history::MaterialDeltaEdit', 'editor::history::resolveMaterialDelta(') +
            locate(sources, 'native/wasm/wasm_document_api.cpp', 'packHistoryBatchFhb1(', 'replayHistoryBatchFhb1(') +
            locate(sources, WEB, 'packHistoryBatch(', 'replayHistoryBatch(', 'function framePublishHistoryBatch('),
            'Encode bidirectional zero-JSON FHB1 deltas (selection, row order, param/shape, material rename/surfaces) with pre-mutation replay validation.',
            'U4l', 'shared')
    add('edit.history', 'portable history retention',
        locate(sources, 'editor/command_service.cpp', 'HistoryCut historyCut(') +
        locate(sources, 'scene/scene_history.cpp', 'const auto cut = editor::historyCut({history_.depth(true)',
               'editor::historyCut({1, 1}') +
        locate(sources, 'native/wasm/wasm_document_api.cpp', 'doc.scene.configureHistoryBudget(',
               'doc.scene.trimHostHistory(') +
        locate(sources, WEB, 'function frameTrimHistory(', 'function syncHistoryBudget('),
        'Protect the active inverse and retire complete transactions under byte pressure via SceneStore::enforceHistoryBudget on both hosts.',
        'U13b', 'shared')
    add('scene.new', 'empty perspective',
        locate(sources, 'scene/viewport_camera.hpp', 'kEmptyPerspective{') +
        locate(sources, 'scene/viewport_camera.cpp', 'void ViewportCamera::resetEmptyPerspective()', 'fromHashCameraArray(kEmptyPerspective)') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_empty_perspective_v1(', 'kEmptyPerspective.data()') +
        locate(sources, WEB, 'ex.frame_wasm_empty_perspective_v1(', 'restoreCamera(normalizedPerspective(FrameWasmCore.emptyPerspective()))') +
        locate(sources, APP, 'panes[0].cam.resetEmptyPerspective()'),
        'Use one exact empty document pose in world millimetres. Each host converts it to its live coordinate frame.',
        'U2.3', 'shared')
    spline = 'geometry/spline_authoring.cpp'
    edit = 'geometry/spline_edit.cpp'
    wire = 'native/wasm/wasm_web_accel_api.cpp'
    cut = 'geometry/spline_line_cut.cpp'
    pane = 'editor/selection_tools.cpp'
    add('Spline Split', 'portable cubic subdivision',
        locate(sources, spline, 'bool ControlInsert::split(', 'u32 ControlInsert::append(', 'if (!split({edge.b,',
               'u32 splitSegment(', 'edit.append(cage, segIdx,', 'ControlInsert::insertion(i, ref.reversed)') +
        locate(sources, edit, 'spline_authoring::splitSegment(cage, segIdx, t, 0.001, false, connect)') +
        locate(sources, pane, 'bool SplineSelectionState::click(', 'spline_edit::subdivideSegmentAt(next.cage, hit.index, hit.segmentT, from)') +
        locate(sources, APP, 'splineControlState.click(scene, source, surface, hit,') +
        locate(sources, wire, 'frame_wasm_spline_insert_v1(', 'edit.reserveKeys()', 'edit.split({left,', 'ControlInsert::insertion(') +
        locate(sources, WEB, 'K().splitSplineSegment(data,h.segment,h.t,from)', 'requireSplineWasm().splineInsert(',
               'ex.frame_wasm_spline_insert_v1('),
        'Share cubic subdivision, ID allocation and insertion order for the sequence and oriented cell references.', 'U4', 'shared')
    add('Spline Split', 'host reference binding and history',
        locate(sources, WEB, 'seq.segments.splice(w[1],0,right)', 'refs[i].splice(') +
        locate(sources, spline, 'ids.insert(ids.begin() + edit.position, right)'),
        'Bind one span and its incident references to host storage. Apply the shared plan inside the existing edit transaction.', 'U4')
    add('Spline copy', 'portable spline copy plan',
        locate(sources, spline, 'bool planSplineCopies(', 'u32 applySplineCopyOrExtrude(') +
        locate(sources, edit, 'spline_authoring::applySplineCopyOrExtrude(') +
        locate(sources, wire, 'frame_wasm_spline_extrude_v1(', 'frame::editor::spline_ops::applySplineCopyOrExtrude(') +
        locate(sources, WEB, 'globalThis.frameWasm.splineExtrude(base,',
               'ex.frame_wasm_spline_extrude_v1('),
        'Plan ordered copies and execute copy/extrude topology mutations including rail creation and interior cleanup in one C++23 kernel.', 'U4', 'shared')
    add('Spline copy', 'host spline identity allocation and history',
        locate(sources, WEB, 'const res = globalThis.frameWasm.splineExtrude(base,') +
        locate(sources, edit, 'u32 duplicateSplineSelection(', 'std::vector<u32> extrudeSplineSegments('),
        'Attach the mutated cage to host state and commit through the host journal.', 'U4')
    for op in ('animation.seek', 'animation.trajectory', 'animation.sampleTransforms'):
        add(op, 'portable animation segment sampling',
            locate(sources, 'scene/animation_eval.cpp', 'f64 evalCubicSegment(', 'return evalCubicSegment(k0.frame',
                   'void limitHandles(', 'u = solveUnitTime(u1, u2, target)', 'f64 evalCubicScalar(') +
            locate(sources, 'scene/animation.cpp', 'f64 AnimationTrack::evaluate(', 'return anim::evalCubicSegment(') +
            locate(sources, 'native/wasm/wasm_pure_anim_api.cpp', 'frame_wasm_anim_frame_v1(', 'row.value = anim::evalTrackAxis(') +
            locate(sources, WEB, 'function frameSampleRaw(', 'globalThis.frameWasm.animSampleTrack(',
                   'ex.frame_wasm_anim_frame_v1(paTextPtr,keys'),
            'Sample Step, hard and cubic intervals with relative handle times and proportional clamping.', 'U6', 'shared')
    for op, native_call, web_call, residual in (
            ('animation.seek', 'scene.animation().evaluateIntoScene(scene, clock.currentFrame);',
             'function frameEvaluateAnimation(', 'host playhead installation, Morph/physics evaluation order and publication'),
            ('animation.trajectory', 'evaluateTimedRead(scene, host, {&id, 1}, req, traj)',
             'function motionInfo(', 'host key selection and drawing')):
        add(op, residual,
            locate(sources, 'editor/frame_ai_animation.cpp', handlers[op], native_call) +
            locate(sources, WEB, f'"{op}":[', web_call),
            'Check live and sampled transforms, selection of key frames and host result schemas.', 'U6')
    add('animation.trajectory', 'portable timed command binding and projected motion path',
        locate(sources, 'editor/frame_ai_animation.cpp', 'Operation::AnimationTrajectory', 'evaluateTimedRead(',
               'graph.evaluate(req, out, &error)') +
        locate(sources, 'editor/animation_edit.cpp', 'Status evaluateTimedGraph(') +
        locate(sources, WEB, "'animation.trajectory': readTimedChannels", 'function motionPath(',
               'function authorPose(', 'function packTimedTracks('),
        'Bind the same hierarchy and tracks in both commands and use the portable motion graph for picking and drawing.', 'U6', 'shared')
    add('animation.sampleTransforms', 'portable timed command binding and reply',
        locate(sources, 'editor/frame_ai_animation.cpp', handlers['animation.sampleTransforms'],
               'scene.bindTimedGraph(ids, graph, !host)', 'graph.evaluate(req, out, &error)',
               'result.value->view("objects", ids.size()', 'result.value->view("items", ids.size()') +
        locate(sources, 'scene/animation.cpp', 'SceneStore::bindTimedGraph(', 'SceneStore::TimedGraph::evaluate(') +
        locate(sources, 'editor/animation_edit.cpp', 'bool readTimedTracks(', 'Status evaluateTimedGraph(') +
        locate(sources, 'native/wasm/wasm_pure_anim_api.cpp', 'if (!readTimedTracks(') +
        locate(sources, WEB, '"animation.sampleTransforms":[', "'animation.sampleTransforms': readTimedChannels",
               'FrameWasmCore.timedChannelBytes('),
        'Resolve requests, parents, Target order and sampling once in the shared command. Project desktop items from the same ordered world matrices.', 'U6', 'shared')
    add('animation.seek', 'portable timeline seek and Morph Edit isolation',
        locate(sources, 'editor/animation_edit.cpp', 'Status planSeek(') +
        locate(sources, 'editor/frame_ai_animation.cpp', 'anim_edit::planSeek(') +
        locate(sources, 'scene/animation.cpp', 'editor::anim_edit::advancePlaybackStep(') +
        locate(sources, 'native/wasm/wasm_pure_anim_api.cpp', 'frame_wasm_anim_timeline_v1(') +
        locate(sources, WEB, 'globalThis.frameWasm.animTimeline(op,', 'ex.frame_wasm_anim_timeline_v1('),
        'Share timeline seek bounds, fromFrame staleness, Morph Edit 0..100 isolation and PhysicsClockAction rules.', 'U6', 'shared')
    for op in ('animation.play', 'animation.pause', 'animation.loop'):
        add(op, 'portable timeline transport state',
            locate(sources, 'editor/animation_edit.cpp', 'void applyTimelineTransport(') +
            locate(sources, 'editor/frame_ai_animation.cpp', 'anim_edit::applyTimelineTransport(') +
            locate(sources, 'native/wasm/wasm_pure_anim_api.cpp', 'frame_wasm_anim_timeline_v1(', 'applyTimelineTransport(') +
            locate(sources, WEB, 'timelineCommand(2)', 'timelineCommand(3)',
                   'timelineCommand(4,', 'ex.frame_wasm_anim_timeline_v1('),
            'Apply Play, Pause and Loop state transitions and accumulator resets through one C++23 timeline clock kernel.',
            'U6', 'shared')
    for op in ('animation.key', 'animation.capture', 'animation.inspect'):
        add(op, 'portable keyframe planning, de Casteljau insert and PSR composition',
            locate(sources, 'editor/animation_edit.cpp', 'Status planKeyEdit(', 'Status applyPsrToLocalMm(') +
            locate(sources, 'editor/frame_ai_animation.cpp', 'anim_edit::planKeyEdit(') +
            locate(sources, 'scene/animation.cpp', 'editor::anim_edit::applyPsrToLocalMm(', 'editor::anim_edit::insertKeyDeCasteljau(') +
            locate(sources, 'native/wasm/wasm_pure_anim_api.cpp', 'frame_wasm_anim_plan_key_v1(', 'frame_wasm_anim_frame_v1(') +
            locate(sources, WEB, 'FrameWasmCore.animPlanKey(', 'FrameWasmCore.animSetTransform(', 'FrameWasmCore.animPlayback(',
                   'ex.frame_wasm_anim_plan_key_v1,', 'ex.frame_wasm_anim_frame_v1('),
            'Share keyframe validation, no-op Redo preservation, de Casteljau insertion and shear-preserving PSR.', 'U6', 'shared')
    add('animation.tangent', 'portable spatial tangent editing',
        locate(sources, 'editor/animation_edit.cpp', 'Status editSpatialTangent(') +
        locate(sources, 'editor/frame_ai_animation.cpp', 'anim_edit::editSpatialTangent(') +
        locate(sources, 'native/wasm/wasm_pure_anim_api.cpp', 'frame_wasm_anim_plan_key_v1(') +
        locate(sources, WEB, 'FrameWasmCore.animPlanKey(', 'ex.frame_wasm_anim_plan_key_v1,'),
        'Share linked ratio-preserving spatial tangent edits, independent breaks, handle commands and no-op detection.', 'U6', 'shared')
    for op in ('animation.trajectory', 'animation.sampleTransforms'):
        add(op, 'portable timed graph evaluation',
            locate(sources, 'editor/animation_edit.cpp', 'Status evaluateTimedGraph(') +
            locate(sources, 'scene/animation.cpp', 'editor::anim_edit::evaluateTimedGraph(') +
            locate(sources, 'native/wasm/wasm_pure_anim_api.cpp', 'frame_wasm_anim_timed_graph_v1(') +
            locate(sources, WEB, 'FrameWasmCore.animTimedGraph(', 'ex.frame_wasm_anim_timed_graph_v1,'),
            'Evaluate timed hierarchy transforms, Target constraints, Morph Edit BUSY lock and position-key trajectories in one C++23 kernel.', 'U6', 'shared')
    add('curves.inspect', 'portable Curves value bounds',
        locate(sources, 'scene/animation_eval.cpp', 'void extendAxisValueBounds(') +
        locate(sources, 'scene/animation.cpp', 'void AnimationTrack::extendValueBounds(', 'anim::extendAxisValueBounds(pair, 2,') +
        locate(sources, 'ui/editor_ui_frame.cpp', 'track.extendValueBounds(lo, hi)') +
        locate(sources, 'native/wasm/wasm_pure_anim_api.cpp', 'frame_wasm_curves_value_bounds(', 'frame::anim::extendAxisValueBounds(') +
        locate(sources, WEB, 'function frameCurveValueBounds(', 'globalThis.frameWasm.curvesValueBounds(', 'ex.frame_wasm_curves_value_bounds('),
        'Extend the visible value range using the same keys, interpolation and segment extrema.', 'U6', 'shared')
    add('curves.inspect', 'portable Curves dependency plot',
        locate(sources, WEB, 'globalThis.frameWasm.curvesDependency(', 'ex.frame_wasm_curves_dependency(') +
        locate(sources, 'native/wasm/wasm_pure_anim_api.cpp', 'frame_wasm_curves_dependency(', 'curvesDependency(axes[0]') +
        locate(sources, 'scene/curves_dependency.hpp', 'CurvePlot curvesDependency(', 'plot.normalizeAndTriangulate(') +
        locate(sources, 'scene/curves_dependency.cpp', 'void CurvePlot::normalizeAndTriangulate(', 'triangulate(points, keys, triangles)') +
        locate(sources, 'ui/editor_ui_fields.cpp', 'anim::curvesDependency(*visible') +
        locate(sources, 'ui/editor_ui_frame.cpp', 'anim::curvesDependency(trX, trY, &trZ)'),
        'Check selected-axis samples, normalized coordinates, coincident values and stable Delaunay triangles on both hosts.',
        'U6', 'shared')
    for op in ('curves.inspect', 'curves.view'):
        add(op, 'portable Curves axis normalization and view planning',
            locate(sources, 'editor/animation_edit.cpp', 'Status planCurvesView(', 'bool moveCurves(',
                   'CurveRange fitCurveRange(', 'CurveGrid curveGrid(', 'CurveSurface CurveProjector::surface(') +
            locate(sources, 'ui/editor_ui_frame.cpp', 'ae::moveCurves(', 'ae::fitCurveRange(', 'ae::curveGrid(', 'projection.surface(plot)') +
            locate(sources, 'editor/frame_ai_animation.cpp', 'anim_edit::planCurvesView(') +
            locate(sources, 'ui/editor_ui_fields.cpp', 'editor::anim_edit::normalizeDepAxes(') +
            locate(sources, 'native/wasm/wasm_pure_anim_api.cpp', 'frame_wasm_curves_view_v1(',
                   'frame_wasm_curves_fit(', 'frame_wasm_curves_grid(', 'frame_wasm_curves_motion(') +
            locate(sources, WEB, 'ex.frame_wasm_curves_fit(', 'ex.frame_wasm_curves_grid(',
                   'ex.frame_wasm_curves_motion(', 'globalThis.frameWasm.curvesMotion(') +
            locate(sources, WEB, 'const runCurvesView =', 'globalThis.frameWasm.curvesView(', 'ex.frame_wasm_curves_view_v1('),
            'Validate Curves axes, time and dependency gestures, view fitting, visible grid divisions and projected surfaces.', 'U6', 'shared')
    add('curves.inspect', 'host axis choices, Time mode and rendering',
        locate(sources, WEB, 'function frameCurvesDependencyData(', 'frameCurvesNormalizeDepAxes(channels,mode)') +
        locate(sources, 'ui/editor_ui_fields.cpp', 'bool EditorUi::getCurvesStateForApi('),
        'Keep axis binding, channel sources and Time mode independent of dependency triangulation.', 'U6')
    add('morph.edit', 'portable Morph validation, planning and pose track sync',
        locate(sources, 'editor/morph_edit.cpp', 'Status planMorphEdit(', 'Status prepareKeyEdit(', 'bool syncMorphPoseTracks(') +
        locate(sources, 'editor/frame_ai_materials.cpp', 'morph_edit::validateMorphLimits(', 'morph_edit::prepareKeyEdit(') +
        locate(sources, 'scene/morph_math.cpp', 'PoseTracksResult buildPoseTracks(', 'InverseResult solveInverse(') +
        locate(sources, 'scene/morph_math.hpp', 'inline f64 poseTrackFrame(', 'bool applyLinearSplinePose(') +
        locate(sources, 'scene/morph_physics.cpp', 'morph_math::applyLinearSplinePose(') +
        locate(sources, 'native/wasm/wasm_web_accel_api.cpp', 'frame::morph_math::applyLinearSplinePose(') +
        locate(sources, 'native/wasm/wasm_morph_api.cpp', 'frame_wasm_morph_plan_v1(', 'frame_wasm_morph_sync_tracks_v1(',
               'frame_wasm_morph_pose_tracks(', 'frame_wasm_morph_evaluate(', 'frame_wasm_morph_inverse(') +
        locate(sources, WEB, 'globalThis.frameWasm.morphPlan(', 'globalThis.frameWasm.morphSyncTracks(',
               'globalThis.frameWasm.morphPoseTracks(', 'globalThis.frameWasm.morphEvaluate(', 'globalThis.frameWasm.morphInverse(',
               'ex.frame_wasm_morph_plan_v1,', 'ex.frame_wasm_morph_sync_tracks_v1,', 'ex.frame_wasm_morph_pose_tracks,',
               'ex.frame_wasm_morph_evaluate,', 'ex.frame_wasm_morph_inverse,'),
        'Prepare region and group keys, validate Morph inputs, share pose weights for solving and direct spline edits, and sync exact Curves key positions.', 'U6', 'shared')
    add('morph.importSkeleton', 'portable Morph skeleton track planning',
        locate(sources, 'editor/morph_edit.cpp', 'Status planSkeletonImportTracks(') +
        locate(sources, 'io/gltf_io.cpp', 'editor::morph_edit::planSkeletonImportTracks(') +
        locate(sources, 'native/wasm/wasm_morph_api.cpp', 'frame_wasm_morph_skeleton_plan_v1(') +
        locate(sources, WEB, 'FrameWasmCore.morphSkeletonPlan(', 'ex.frame_wasm_morph_skeleton_plan_v1,'),
        'Generate deduplicated pose names, tent keyframes and expanded timeline total identically on both hosts.', 'U6', 'shared')
    physics = 'portable spline physics planning and topology'
    physics_wasm = 'native/wasm/wasm_pure_anim_api.cpp'
    physics_commands = 'editor/frame_ai_materials.cpp'
    physics_tag = 'scene/morph_physics.cpp'
    for op, path, planner in (
            ('physics.configure', 'editor/command_bus.cpp', 'planPhysicsConfigure'),
            ('physics.setMasses', physics_commands, 'planPhysicsSetMasses')):
        add(op, physics,
            locate(sources, path, 'edit.read(*host,', 'physics_edit::' + planner + '(', 'edit.publish(*host,') +
            locate(sources, 'editor/physics_edit.cpp', 'Status ' + planner + '(', 'Status validatePhysicsConfig(') +
            locate(sources, physics_commands, 'PhysicsEdit::read(', 'PhysicsEdit::publish(') +
            locate(sources, 'io/hash_codec.cpp', 'bool readPhysicsConfig(', 'static FrameValue physicsRecord(') +
            locate(sources, 'native/wasm/wasm_document_api.cpp', 'frame_wasm_doc_session_exec_v1(', 'editor::registerCoreSceneCommands(') +
            locate(sources, WEB, 'ex.frame_wasm_doc_session_exec_v1(', 'deps.resolvePhysicsTarget(id)',
                   'const applyPhysicsEdit =', "'" + op + "': applyPhysicsEdit"),
            'Run one CommandBus parser and planner against the live tag. Publish only a changed configuration or removal.', 'U6', 'shared')
    add('physics.step', physics,
        locate(sources, 'editor/physics_edit.cpp', 'bool buildPhysicsTopology(', 'Status planPhysicsStep(') +
        locate(sources, physics_commands, 'physics_edit::planPhysicsStep(', 'scene.stepSplinePhysics(') +
        locate(sources, physics_tag, 'editor::physics_edit::buildPhysicsTopology(', 'PhysicsSolve::begin(',
               'PhysicsSolve::advance(', 'PhysicsSolve::commit(') +
        locate(sources, physics_wasm, 'frame_wasm_physics_create(', 'job.begin(p->tag,', 'job.advance(p->tag,', 'trial.commit(tag)') +
        locate(sources, WEB, 'globalThis.frameWasm.createPhysicsCage(', 'ex.frame_wasm_physics_create(',
               'ex.frame_wasm_physics_run(', 'for(const advance of batch.advance)'),
        'Use one XPBD solver and topology. Prepare every browser trial before advancing or publishing any owner.', 'U6', 'shared')
    add('physics.inspect', physics,
        locate(sources, 'editor/physics_edit.cpp', 'PhysicsMassSummary summarizePhysicsCounts(') +
        locate(sources, physics_commands, 'physics_edit::summarizePhysicsCounts(') +
        locate(sources, physics_wasm, 'frame_wasm_physics_bind(', 'summarizePhysicsCounts(cfg, ids,') +
        locate(sources, WEB, 'globalThis.frameWasm.bindPhysics(cfg,st.vIds,st.handle)', 'ex.frame_wasm_physics_bind('),
        'Resolve named masses and compute pinned and dynamic counts in display order.', 'U6', 'shared')
    add('physics.reset', physics,
        locate(sources, physics_commands, 'pt->restoreToRest(sd->cage)') +
        locate(sources, physics_tag, 'SplinePhysicsTag::restoreToRest(', 'SplinePhysicsTag::resetMotion(') +
        locate(sources, physics_wasm, 'frame_wasm_physics_end(', 'tag.resetMotion()') +
        locate(sources, WEB, 'globalThis.frameWasm.resetPhysicsCage(st)', 'ex.frame_wasm_physics_end(st.handle,action)'),
        'Reset motion and counters on the core tag before the host publishes its rest cage.', 'U6', 'shared')
    add('physics.inspect', 'host tag and telemetry access with different inspection envelopes',
        locate(sources, physics_commands, 'Operation::PhysicsInspect,', 'auto buildPhysicsInspectResult =') +
        locate(sources, WEB, "'physics.inspect': runPhysicsInspect", 'const runPhysicsInspect ='),
        'Verify the live tag lookup and telemetry on both hosts after a step and after reset.', 'U6')
    add('physics.reset', 'host cage selection and rest-pose publication',
        locate(sources, physics_commands, 'Operation::PhysicsReset,', 'pt->restoreToRest(sd->cage)') +
        locate(sources, WEB, "'physics.reset': runPhysicsReset", 'const runPhysicsReset ='),
        'Check the visible cage and telemetry immediately after reset.', 'U6')
    add('spline.lineCut', 'portable projected spline cut',
        locate(sources, 'geometry/spline_line_cut.hpp', 'Proj4 projectPoint(') +
        locate(sources, cut, 'bool execute(', 'cubicBernsteinRoots(vals)',
               'spline_authoring::splitSegment(result, current,', 'connectSplineCellPaths(result, firstBridge)') +
        locate(sources, 'geometry/spline_patch.cpp', 'void connectSplineCellPaths(', 'if (insertSplineCellPath(') +
        locate(sources, pane, 'bool cutSplineInView(', 'spline_line_cut::execute(sd->cage, std::move(options)') +
        locate(sources, 'editor/frame_ai_editing.cpp', 'if (!cutSplineInView(scene, id,') +
        locate(sources, APP, 'if (!editor::cutSplineInView(') +
        locate(sources, wire, 'frame_wasm_spline_line_cut(', 'frame::spline_line_cut::execute(') +
        locate(sources, WEB, 'async function cutSpline(', 'await FrameSpline.cutPlan(data, options)',
               'core.splineLineCut(m.data, m.options)', 'ex.frame_wasm_spline_line_cut('),
        'Form homogeneous intersections, group repeated hits and edit cage topology and cell paths.', 'U4', 'shared')
    add('spline.lineCut', 'host cut visibility and publication',
        locate(sources, WEB, 'async function visibleSplinePoints(', 'FrameSpline.lineCut(n, result)') +
        locate(sources, pane, 'auto occlude =', 'void commitSplineCut('),
        'WebGPU reads depth. Windows tests evaluated geometry. Keep selection and history host-specific.', 'U4')
    add('Spline surfaces', 'portable control binding for generated CAD plans',
        locate(sources, 'geometry/fast_patch_topology.cpp', 'void FastPatchCageInput::readControls(',
               'void FastPatchCageInput::addCell(') +
        locate(sources, 'geometry/rmf_ribbon_plan.cpp', 'input.readControls(', 'input.addCell(') +
        locate(sources, wire, 'cage.readControls(out.cage,', 'cage.addCell(', 'compilePatchPlan(') +
        locate(sources, WEB, 'function readCompiledPatch(', 'prepared:build.plan'),
        'Pass the ordered generated cage to the same patch compiler on desktop and in a WASM worker.', 'U4', 'shared')
    add('spline.tangents', 'portable tangent edits',
        locate(sources, spline, 'bool editTangents(', 'bool TangentStar::add(', 'bool TangentStar::finish(') +
        locate(sources, 'editor/spline_ops_edit.cpp', 'Status planSplineTangents(', 'TangentMenuState classifyTangentMenu(') +
        locate(sources, edit, 'return spline_authoring::editTangents(cage, vertices, mode, 0.001)') +
        locate(sources, 'editor/frame_ai_editing.cpp', 'spline_ops::planSplineTangents(',
               'spline_edit::setVertexHandles(next.cage, tplan.vertices, tplan.action)') +
        locate(sources, APP, 'spline_edit::setVertexHandles(next.cage, verts, mode)') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_spline_edit_plan_v1(', 'planSplineTangents(',
               'classifyTangentMenu(') +
        locate(sources, wire, 'frame_wasm_spline_tangent_ends(', 'frame::spline_authoring::editTangents(') +
        locate(sources, WEB, 'FrameSpline.command(a.action, a.vertices, n)', 'function editSplineTangents(',
               'ex.frame_wasm_spline_tangent_ends(', 'ex.frame_wasm_spline_set_soft,', 'ex.frame_wasm_spline_edit_plan_v1,'),
        'Validate soft|hard|equal actions, classify tangent menu stars and apply edits in cage units without clobbering selection.', 'U4', 'shared')
    add('spline.tangents', 'host tangent selection and publication',
        locate(sources, WEB, 'function tangentVertices()', 'function menuItems(vertices = tangentVertices())') +
        locate(sources, 'editor/frame_ai_editing.cpp', 'splineRows(args, "vertices", sd->cage.vertices, \'v\', verts, &vertIdsOut)'),
        'Reconcile selection resolution, live preview and inverse payload installation.', 'U4')
    add('geometry.bevel', 'portable spline bevel planning',
        locate(sources, 'editor/spline_ops_edit.cpp', 'Status planSplineBevel(') +
        locate(sources, 'editor/frame_ai_editing.cpp', 'spline_ops::planSplineBevel(') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_spline_edit_plan_v1(', 'planSplineBevel(') +
        locate(sources, WEB, 'globalThis.frameWasm.splineEditPlan(data,', 'ex.frame_wasm_spline_edit_plan_v1,'),
        'Validate bevel size, Morph locks, vertex/edge mutual exclusion and curve-vs-edge mode selection.', 'U4', 'shared')
    add('spline.outline', 'portable spline outline planning and inner rings',
        locate(sources, 'editor/spline_ops_edit.cpp', 'Status planSplineOutline(') +
        locate(sources, 'geometry/spline_outline_cage.cpp', 'void connectOutlineInnerRings(') +
        locate(sources, 'editor/frame_ai_editing.cpp', 'spline_ops::planSplineOutline(', 'opts.inner = oplan.inner;') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_spline_edit_plan_v1(', 'planSplineOutline(') +
        locate(sources, wire, 'spline_outline_cage::applySplineOutline(input.cage, input.ids, distance, inner != 0u,') +
        locate(sources, WEB, 'globalThis.frameWasm.splineEditPlan(data,', 'ex.frame_wasm_spline_edit_plan_v1,'),
        'Validate outline distance, Morph lock and segment selection, and connect inner quad rings in one C++23 kernel.', 'U4', 'shared')
    add('spline.border', 'portable spline border planning',
        locate(sources, 'editor/spline_ops_edit.cpp', 'Status planSplineBorder(', 'Status editSplineBorder(') +
        locate(sources, 'editor/frame_ai_editing.cpp', 'spline_ops::editSplineBorder(') +
        locate(sources, APP, 'editor::spline_ops::editSplineBorder(') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_spline_edit_plan_v1(', 'planSplineBorder(') +
        locate(sources, WEB, 'ex.frame_wasm_spline_edit_plan_v1,'),
        'Validate Morph lock, segment membership and source-cell invalidation for border constraints.', 'U4', 'shared')
    add('spline.delete', 'portable spline delete planning',
        locate(sources, 'editor/spline_ops_edit.cpp', 'Status planSplineDelete(') +
        locate(sources, 'editor/frame_ai_editing.cpp', 'spline_ops::planSplineDelete(') +
        locate(sources, wire, 'frame_wasm_spline_delete_elements(', 'planSplineDelete(') +
        locate(sources, WEB, 'K().deleteSplineElements(data,{', 'ex.frame_wasm_spline_delete_elements,'),
        'Validate Morph lock, resolve vertex/segment/cell/handle deletions and detect empty-owner removal with Target freeze.', 'U4', 'shared')
    add('spline.lineCut', 'portable spline line-cut planning',
        locate(sources, 'editor/spline_ops_edit.cpp', 'Status planSplineLineCut(') +
        locate(sources, 'editor/frame_ai_editing.cpp', 'spline_ops::planSplineLineCut(') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_spline_edit_plan_v1(', 'planSplineLineCut(') +
        locate(sources, WEB, 'FrameWasmCore.splineEditPlan(data, {', 'ex.frame_wasm_spline_edit_plan_v1,'),
        'Validate Morph lock, segment/cell cut filters, depth testing and post-cut selection mode.', 'U4', 'shared')
    add('Spline surfaces', 'portable patch material remap ranges',
        locate(sources, 'editor/spline_ops_edit.cpp', 'std::vector<MaterialRangeRow> planMaterialRemapRanges(') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_patch_remap_v1(', 'planMaterialRemapRanges(') +
        locate(sources, WEB, 'FrameWasmCore.patchMaterialRemap(from,to,origins)', 'ex.frame_wasm_patch_remap_v1,'),
        'Map source-to-target Spline Patch cell ranges and origin assignments across topology edits.', 'U4', 'shared')
    add('mesh.edit', 'portable mesh edit planning and mask remap',
        locate(sources, 'editor/mesh_ops_edit.cpp', 'Status planMeshEdit(', 'void remapFaceBitsetMask(') +
        locate(sources, 'editor/frame_ai_editing.cpp', 'mesh_ops::planMeshEdit(') +
        locate(sources, 'scene/scene_properties.cpp', 'editor::mesh_ops::remapFaceBitsetMask(') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_mesh_edit_plan_v1(', 'planMeshEdit(',
               'remapFaceBitsetMask(') +
        locate(sources, WEB, 'FrameWasmCore.meshEditPlan({', 'FrameWasmCore.meshRemapMasks(',
               'ex.frame_wasm_mesh_edit_plan_v1,'),
        'Validate mesh.edit op arguments, mode/selection filters and remap face bitset material masks by sourceFaces.', 'U4', 'shared')
    add('mesh.replace', 'portable mesh replace validation',
        locate(sources, 'editor/mesh_ops_edit.cpp', 'Status validateMeshReplace(') +
        locate(sources, 'editor/frame_ai_editing.cpp', 'mesh_ops::validateMeshReplace(') +
        locate(sources, 'editor/frame_ai_editing.cpp', 'return uploadGeometry(*fx, slot,', 'fx.queueRequest(slot, std::move(params), std::move(blob))') +
        locate(sources, 'native/wasm/wasm_document_api.cpp', 'encodeEnvelopeListFde2(ex.effects.pendingRequests()',
               'encodeEnvelopeListFde2(doc->effectCtx.pendingRequests()') +
        locate(sources, WEB, 'const runMeshReplace = async (a, blob)', 'function uploadColumns(a, blob) {'),
        'Enforce Morph lock, masked sourceFaces requirement, authored UV guard and index/vertex bounds before mesh replacement.', 'U4', 'shared')
    add('mesh.create', 'portable mesh creation validation',
        locate(sources, 'editor/mesh_ops_edit.cpp', 'Status validateMeshCreate(') +
        locate(sources, 'editor/frame_ai_editing.cpp', 'mesh_ops::validateMeshCreate(') +
        locate(sources, 'editor/frame_ai_editing.cpp', 'return uploadGeometry(*fx, slot,', 'fx.queueRequest(slot, std::move(params), std::move(blob))') +
        locate(sources, 'native/wasm/wasm_document_api.cpp', 'encodeEnvelopeListFde2(ex.effects.pendingRequests()',
               'encodeEnvelopeListFde2(doc->effectCtx.pendingRequests()') +
        locate(sources, WEB, 'const runMeshCreate = async (a, blob)', 'function uploadColumns(a, blob) {'),
        'Validate mesh.create storage, creaseAngle, Float32 coordinate finiteness and vertex index bounds from one C++23 core.', 'U4', 'shared')
    add('diagnostics.mesh', 'portable mesh geometry diagnostics and Kahan signed volume',
        locate(sources, 'editor/render_diagnostics.cpp', 'evaluateMeshDiagnostics(') +
        locate(sources, 'editor/frame_ai_views.cpp', 'diag::evaluateMeshDiagnostics(') +
        locate(sources, 'native/wasm/wasm_document_api.cpp', 'frame_wasm_doc_session_exec_v1(') +
        locate(sources, WEB, 'const runDiagnosticsMesh = async a =>', 'ex.frame_wasm_doc_session_exec_v1('),
        'Compute exact Kahan compensated signed volume, finiteness, index bounds and synchronous SHA-256 mesh/cell digests identically on both hosts.', 'U4', 'shared')
    add('belt.route', 'portable belt pitch-line routing',
        locate(sources, 'geometry/belt_routing.cpp', 'BeltRouteResult solveBeltRoute(') +
        locate(sources, 'editor/frame_ai_views.cpp', 'belt_routing::solveBeltRoute(') +
        locate(sources, 'native/wasm/wasm_document_api.cpp', 'frame_wasm_doc_session_exec_v1(') +
        locate(sources, WEB, 'const runBeltRoute =', 'FrameWasmCore.decodeSplineShape(blob)', 'ex.frame_wasm_doc_session_exec_v1('),
        'Solve 3D pulley wraps, tangent transitions, belt pitch length and spline/surface cages in one C++23 kernel.', 'U4', 'shared')
    add('mesh.inspect', 'portable mesh topology inspection',
        locate(sources, 'geometry/mesh_edit.cpp', 'LogicalMeshTopology LogicalMeshTopology::build(') +
        locate(sources, 'editor/frame_ai_editing.cpp', handlers['mesh.inspect']) +
        locate(sources, 'native/wasm/wasm_document_api.cpp', 'frame_wasm_doc_session_exec_v1(') +
        locate(sources, WEB, 'const runMeshInspect =', 'ex.frame_wasm_doc_session_exec_v1('),
        'Compute logical vertices, crease-split topology, manifold edges and boundaries from one C++23 kernel.', 'U4', 'shared')
    add('mesh.toSplinePatch', 'portable polygon-to-spline-patch surface recognition',
        locate(sources, 'geometry/surface_recognition.cpp', 'bool recognizeMesh(') +
        locate(sources, 'geometry/spline_edit.cpp', 'sr::recognizeMesh(', 'sr::buildRemainder(') +
        locate(sources, 'scene/scene_hierarchy.cpp', 'spline_edit::convertMeshToSplinePatch(') +
        locate(sources, 'editor/frame_ai_editing.cpp', 'scene.convertMeshEntityToSplinePatchInPlace(') +
        locate(sources, 'native/wasm/wasm_web_accel_api.cpp', 'frame_wasm_surface_recognize(') +
        locate(sources, WEB, 'ex.frame_wasm_surface_recognize(', 'core.surfaceRecognize(m.positions,m.indices,m.options)'),
        'Recognize analytic and B-spline patch faces from polygon meshes in one C++23 surface recognition engine.', 'U4', 'shared')
    add('diagnostics.softSelection', 'portable geodesic soft selection weights',
        locate(sources, 'geometry/mesh_edit.cpp', 'computeSoftSelectionWeights(') +
        locate(sources, 'editor/frame_ai_views.cpp', 'mesh_edit::computeSoftSelectionWeights(') +
        locate(sources, 'native/wasm/wasm_web_accel_api.cpp', 'frame_wasm_soft_selection_weights(') +
        locate(sources, WEB, 'ex.frame_wasm_soft_selection_weights('),
        'Compute geodesic Dijkstra soft-selection falloff weights from one C++23 kernel across Desktop and PWA.', 'U4', 'shared')
    add('Spline handle drag', 'portable tangent transport',
        locate(sources, spline, 'TangentCarry::TangentCarry(', 'Vec3d TangentCarry::apply(') +
        locate(sources, edit, 'const spline_authoring::TangentCarry carry(') +
        locate(sources, 'editor/transform_gizmo.cpp', 'splineControls_.relatch(', 'splineControls_.apply(') +
        locate(sources, wire, 'frame_wasm_spline_carry_handles(', 'frame::spline_authoring::TangentCarry carry(') +
        locate(sources, 'geometry/spline_authoring.hpp', 'struct ControlTransform') +
        locate(sources, edit, 'const spline_authoring::ControlTransform motion') +
        locate(sources, wire, 'frame_wasm_spline_transform_v1(', 'const frame::spline_authoring::ControlTransform motion') +
        locate(sources, WEB, 'ex.frame_wasm_spline_transform_v1(', 'applyTangentCarry(d,tangents,t.plan',
               'moveSplineControls(t,m,!!t.independent)', 'moveSplineControls(g,delta,',
               'ex.frame_wasm_spline_carry_handles('),
        'Rotate and scale sibling handles from the latched source. Include reversals and free ends.', 'U4', 'shared')
    add('spline.delete', 'portable oriented boundary check',
        locate(sources, 'geometry/spline_patch.cpp', 'struct BoundaryPath {', 'bool readBoundaries(',
               'bool validSplineBoundaries(', 'if (!validSplineBoundaries(*cage))',
               '!readBoundaries(br, cage.version,', '!readBoundaries(br, 4u, cage, vertexCells)') +
        locate(sources, 'editor/frame_ai_editing.cpp', 'if (!validSplineBoundaries(next.cage))') +
        locate(sources, wire, 'frame::readSplineCells(', '!readCageCells(r, cage, vertexCells)',
               'frame_wasm_spline_shape_v1(', 'Malformed SDL2 cells', 'Malformed SSQ1 cells') +
        locate(sources, WEB, 'ex.frame_wasm_spline_delete_elements,', 'ex.frame_wasm_spline_set_sequence(',
               'globalThis.frameWasm.encodeSplineShape(shape)', 'globalThis.frameWasm.decodeSplineShape(bytes)',
               'ex.frame_wasm_spline_shape_v1('),
        'Resolve vertex rims and check oriented outer boundaries and holes on SLP1 import and export, '
        'WASM topology edits and native cage replacement.', 'U4', 'shared')
    for op in ('Spline surfaces', 'spline.inspect', 'spline.replace', 'spline.rebuild'):
        add(op, 'portable spline cage resolution',
            locate(sources, 'geometry/cage_resolver.cpp', 'bool resolveCage(', 'bool searchShell(',
                   'if (!translatedRingCandidate(cage.sequences.size()))', 'if (!resolveCage(cage, {}, res, nullptr))') +
            locate(sources, 'geometry/spline_patch.cpp', 'std::vector<SplineCell> resolveSplineCells(const SplineCageData& cage)',
                   'cage.sourceCells : cage_resolver::resolveCageCells(cage)') +
            locate(sources, wire, 'frame_wasm_cage_resolve(', 'frame_wasm_cage_ring_candidate(',
                   'frame::cage_resolver::resolveCage(cage, opts, res, &err)') +
            locate(sources, WEB, 'requireSplineWasm().resolveCage(data,previous)',
                   'ex.frame_wasm_cage_ring_candidate(', 'ex.frame_wasm_cage_resolve('),
            'Find spatial and planar cells, including nested holes and subdivided straight sides.', 'U4', 'shared')
    add('Spline surfaces', 'portable spline quad classification',
        locate(sources, 'geometry/surface_builder.cpp', 'bool classifyQuad(', 'if (classifyQuad(out, fill.planar))') +
        locate(sources, 'geometry/spline_generators.cpp', 'surface_builder::classifyQuad(quad, planar, len3)') +
        locate(sources, wire, 'frame_wasm_spline_surface_kinds(',
               'frame::surface_builder::classifyQuad(quad, planar)') +
        locate(sources, WEB, 'K().classifySurfaceKinds(data,fills)', 'ex.frame_wasm_spline_surface_kinds('),
        'Classify flat, translated and ruled quads with shared oriented cubic predicates.', 'U4', 'shared')
    add('Spline surfaces', 'host patch scheduling and material publication',
        locate(sources, 'scene/scene_evaluation.cpp', 'bool SceneStore::resolvePatchSources(',
               'bindPatchMasks(id, generated, *index)') +
        locate(sources, WEB, 'async function installFastPatch(', 'async function prepareSplineMaterials('),
        'Schedule surface jobs, bind cell identities and publish materials in each renderer.', 'U4')
    patch_file = 'geometry/fast_patch_topology.cpp'
    ribbon = 'geometry/rmf_ribbon_plan.cpp'
    add('Spline control drag', 'portable patch incident ranges',
        locate(sources, patch_file, 'bool IncidentJobs::addEdge(', 'bool IncidentJobs::addCell(') +
        locate(sources, ribbon, 'bool RmfRibbonDrag::begin(', 'jobs.addCell(', 'jobs.partial(') +
        locate(sources, wire, 'frame_wasm_fast_patch_jobs_v1(', 'jobs.addCell(', 'jobs.partial(') +
        locate(sources, WEB, 'ex.frame_wasm_fast_patch_jobs_v1(', 'FrameWasmCore.fastPatchJobs(fp,lod,changedSegments)'),
        'Deduplicate control endpoints, order affected cells, and tile sparse alias and corner writes within device storage.',
        'U3', 'shared')
    add('Spline control drag', 'portable patch edge sampling',
        locate(sources, patch_file, 'cadEdgeKnots(Vec3d', 'EdgeArcSample CadEdgeSampler::sample(', 'void sampleCadKnots(', 'void cadEdgeSamples(Vec3d', 'void organicEdgeSamples(') +
        locate(sources, ribbon, 'bool RmfRibbonDrag::update(', 'fast_patch::cadEdgeSamples(', 'fast_patch::organicEdgeSamples(') +
        locate(sources, 'geometry/spline_patch.hpp', 'static constexpr Row resolve(') +
        locate(sources, 'geometry/spline_edit.cpp', 'SplineDisplay::segment(', 'plan.resolve(edge') +
        locate(sources, wire, 'frame_wasm_spline_display_v1(', 'frame_wasm_spline_samples_v1(', 'cadEdgeKnots(pts[0]', 'curve.sample(knots[i]', 'organicEdgeSamples(pts[0]') +
        locate(sources, WEB, 'ex.frame_wasm_spline_samples_v1(', 'FrameWasmCore.fastPatchKnots(fp,lod,edges,first,j,out)',
               'ex.frame_wasm_spline_display_v1(', 'FrameWasmCore.sampleSplineEdges(data,work,parameters||patchInfo?.plan?.parameters)',
               'function sampledDisplaySegments(', 'const start=row.range?row.range.line/6:at,end=parameters.indexOf(1,start)'),
        'Share compiled CAD and planar Extrude knots on first display, reuse live CAD rows for GPU updates and evaluate Organic boundaries.', 'U3', 'shared')
    add('Spline control drag', 'portable patch control origin',
        locate(sources, patch_file, 'bool controlOrigin(', 'bool packControls(') +
        locate(sources, 'geometry/rmf_ribbon_plan.cpp', 'fast_patch::packControls(', 'fast_patch::packControl(') +
        locate(sources, 'scene/scene_evaluation.cpp', 'fast_patch::controlOrigin(') +
        locate(sources, 'geometry/spline_generators.cpp', 'fast_patch::controlOrigin(minMm', 'fast_patch::controlOrigin(wMin') +
        locate(sources, wire, 'frame_wasm_fast_patch_controls_v1(', 'frame::fast_patch::packControls(') +
        locate(sources, WEB, 'ex.frame_wasm_fast_patch_controls_v1(', 'FrameWasmCore.packPatchControls('),
        'Pack the control hull, Float32 vertices, exact endpoint IDs and Organic densities in one shared pass.', 'U3', 'shared')
    add('Spline control drag', 'host input, mesh updates and settlement',
        locate(sources, APP, 'splinePreview.hold(', 'splinePreview.draw(') +
        locate(sources, 'app_frame/viewport_tools.hpp', 'renderer.beginSplinePreview(', 'renderer.drawSplinePreview(') +
        locate(sources, 'render/visbuf_renderer.cpp', 'generator.recordPreview(') +
        locate(sources, 'render/gpu_spline_patch.cpp', 'Dx12SplinePatchGenerator::recordPreview(', 'recordPlan(cmd, drag.plan') +
        locate(sources, WEB, 'function uploadPatchControls(', 'function dispatchFastPatchLod(', 'function finishTransform('),
        'Hosts own gesture latching, eligibility, GPU dispatch, normal updates and history.', 'U3')
    add('view.set', 'portable patch detail',
        locate(sources, 'geometry/patch_lod.hpp', 'inline u32 tier(', 'inline u32 select(', 'f64 averageSize(') +
        locate(sources, 'geometry/fast_patch_topology.cpp', 'patch_lod::organic(', 'patch_lod::averageSize(') +
        locate(sources, 'geometry/rmf_ribbon_plan.cpp', 'result.subdiv, result.avgPatchSize') +
        locate(sources, 'scene/scene_evaluation.cpp', 'bool SceneStore::updateSplinePatchAutoLodViews(', 'return patch_lod::select(') +
        locate(sources, APP, 'scene.updateSplinePatchAutoLodViews(lodViews, componentEdit)') +
        locate(sources, 'native/wasm/wasm_web_accel_api.cpp', 'frame_wasm_fast_patch_levels_v1(', 'r.full = frame::patch_lod::select(') +
        locate(sources, WEB, 'ex.frame_wasm_fast_patch_levels_v1(', 'FrameWasmCore.selectPatchLevels(views,owners)'),
        'Choose the finest visible tier from projected cell size. Hosts supply visible bounds, edit locks and resources.',
        'U3', 'shared')
    add('view.set', 'host camera installation, scheduling and renderer resource publication',
        locate(sources, WEB, 'viewStates[0]=normalizedPerspective(v,0,poses[0])', 'async function runFastPatchLodQueue(',
               'function bindFastPatchLodToMesh(') +
        locate(sources, 'editor/frame_ai_views.cpp', 'CommandResult applyViewCamera(') +
        locate(sources, APP, 'scene.updateSplinePatchAutoLodViews(lodViews, componentEdit)') +
        locate(sources, 'scene/scene_evaluation.cpp', 'pendingAutoLodEntities_.insert(raw)',
               'lodOnlyIds = std::move(pendingAutoLodEntities_)'),
        'Trace camera changes through the pending tier, edit locks and the installed mesh in each renderer.', 'U3')
    add('view.set', 'perspective admission',
        locate(sources, 'scene/viewport_camera.hpp', 'bool validCameraRecord(') +
        locate(sources, 'editor/view_state.cpp', 'validCameraRecord(req.camera)') +
        locate(sources, 'editor/frame_ai_views.cpp', 'CommandResult applyViewCamera(', 'view::planViewSet(') +
        locate(sources, APP, 'hostViewRuntime->perspectiveForCameraApply =') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_valid_camera_v1(', 'return validCameraRecord(') +
        locate(sources, WEB, 'ex.frame_wasm_valid_camera_v1(', 'return FrameWasmCore.validCamera(v)'),
        'Validate the supplied Float64s before changing the live camera or its layout.',
        'U2.3', 'shared')
    for op in ('view.set', 'view.project', 'view.window', 'view.windows', 'diagnostics.frame'):
        add(op, 'portable view shading, camera basis, framing, Floating Origin and view.set planner',
            locate(sources, 'editor/view_state.cpp', 'bool parseShadingMode(', 'CameraBasis computeViewBasis(',
                   'FramingPlan planCameraFraming(', 'bool FloatingOriginState::evaluateViewportRebase(',
                   'size_t PaneLayout::write(', 'OrbitPose OrbitSpace::restore(', 'size_t OrbitSpace::record(',
                   'ViewStatus planViewSet(', 'ViewStatus ViewWindowRegistry::open(') +
            locate(sources, 'editor/frame_ai_views.cpp', 'view::planViewSet(', 'host->readViewState(', 'hv->openWindow(') +
            locate(sources, APP, 'viewWindows.open(pIdx, dw.viewIds)', 'viewWindows.close(dw.viewIds.root)') +
            locate(sources, 'scene/scene_instances.cpp', 'floatingOrigin_.evaluateViewportRebase(') +
            locate(sources, 'editor/view_state.cpp', 'ViewVolume ViewVolume::fromCamera(', 'ViewVolume::Relation ViewVolume::classify(') +
            locate(sources, 'scene/viewport_camera.cpp', 'editor::view::reverseZFrustum(') +
            locate(sources, 'native/wasm/wasm_gizmo_gesture_api.cpp', 'frame_wasm_view_volume_v1(', 'frame_wasm_navigation_index_v1(', 'frame_wasm_spline_bounds_v1(') +
            locate(sources, 'native/wasm/wasm_u8_view_diag_api.cpp', 'frame_wasm_shading_flags(',
                   'frame_wasm_view_camera_math_v1(', 'frame_wasm_needs_rebase(', 'frame_wasm_view_tools(',
                   'frame_wasm_open_view(', 'frame_wasm_close_view(') +
            locate(sources, WEB, 'ex.frame_wasm_shading_flags(', 'ex.frame_wasm_view_camera_math_v1(', 'ex.frame_wasm_view_volume_v1(', 'ex.frame_wasm_navigation_index_v1(', 'ex.frame_wasm_spline_bounds_v1(',
                   'ex.frame_wasm_needs_rebase(', 'ex.frame_wasm_view_tools(',
                   'globalThis.frameWasm.reserveView(source)', 'globalThis.frameWasm.releaseView(r.index)',
                   'FrameWasmCore.viewTools(', 'const runViewSet = async a =>', 'req?.access === HostAccess.ViewState', 'FrameWasmCore.needsRebase('),
            'Share 9-mode shading mapping, pole-safe camera basis, Float64 framing, 128 m Floating Origin state machine, atomic view.set preflight and ViewWindowRegistry across Desktop and PWA.',
            'U8', 'shared')
    for op in ('render.start', 'render.stop', 'render.inspect', 'render.export', 'render.pixels', 'diagnostics.pixels', 'diagnostics.normals'):
        add(op, 'portable render settings, phase state machine, export preflight and diagnostics',
            locate(sources, 'editor/render_diagnostics.cpp', 'u32 clampRenderSamples(',
                   'RenderPhaseSummary computeRenderPhase(', 'preflightRenderExport(',
                   'void oct16Decode(', 'evaluateNormalsOct16(', 'evaluateNormalsF32(', 'summarizePixelProbe(') +
            locate(sources, 'editor/frame_ai_views.cpp', 'render_cfg::computeRenderPhase(',
                   'render_cfg::parseRenderExportKind(', 'diag::evaluateNormalsOct16(', 'diag::evaluateNormalsF32(', 'diag::summarizePixelProbe(') +
            locate(sources, 'native/wasm/wasm_u8_view_diag_api.cpp', 'frame_wasm_render_settings_v1(') +
            locate(sources, 'native/wasm/wasm_document_api.cpp', 'frame_wasm_doc_session_exec_v1(') +
            locate(sources, WEB, 'ex.frame_wasm_render_settings_v1(', 'FrameWasmCore.renderSettings(',
                   'const runDiagnosticsNormals =', 'const runDiagnosticsPixels =', 'ex.frame_wasm_doc_session_exec_v1('),
            'Share render sample clamping, path-tracer phase/progress state machine, export range preflight, oct16/F32 normal audit and pixel probe summarization across Desktop and PWA.',
            'U8', 'shared')
    for op in ('collab.join', 'collab.update', 'collab.leave', 'collab.participants', 'collab.claims',
               'collab.claim', 'collab.release', 'collab.message', 'collab.events', 'collab.run', 'collab.request'):
        add(op, 'portable collaboration state machine, claims, events and idempotent runs',
            locate(sources, 'editor/collab_contract.cpp', 'Status CollabStore::join(',
                   'Status CollabStore::claim(', 'Status CollabStore::beginRun(', 'CollabStore::finishRun(') +
            locate(sources, 'editor/frame_ai_collaboration.cpp', 'state->collabStore.join(',
                   'state->collabStore.claim(', 'state->collabStore.beginRun(', 'state->collabStore.finishRun(') +
            locate(sources, 'native/wasm/wasm_document_api.cpp', 'frame_wasm_doc_session_exec_v1(', 'frame_wasm_doc_session_host_v1(') +
            locate(sources, WEB, 'ex.frame_wasm_doc_session_exec_v1(', 'ex.frame_wasm_doc_session_host_v1(',
                   'FrameWasmCore.editorSessionExec(', 'FrameWasmCore.editorSessionHost('),
            'Share advisory sessions, claims/overlaps, private-message cursor rules, synchronous SHA-256 request deduplication and 4 MiB ring eviction across Desktop and PWA via live WasmDocumentSession.',
            'U13a', 'shared')
    add('app.describe', 'portable app.describe capability metadata and Hub catalog projection',
        locate(sources, 'editor/collab_contract.cpp', 'AppDescribeMeta appDescribeMeta()') +
        locate(sources, 'editor/frame_ai_tools.cpp', 'collab::appDescribeMeta()') +
        locate(sources, HUB, 'Json ruleToJsonSchema(', 'frame::editor::publicCommand(op)') +
        locate(sources, 'native/wasm/wasm_document_api.cpp', 'frame_wasm_doc_session_exec_v1(') +
        locate(sources, WEB, "name === 'app.describe' && deps.augmentDescribe", 'FrameWasmCore.editorSessionExec('),
        'Share canonical API version, units, capability notes and catalog-derived Hub tool schemas across Desktop, PWA and MCP Hub via live WasmDocumentSession.',
        'U13a', 'shared')
    add('uv.window', 'inspection view',
        locate(sources, 'core/pure_math.cpp', 'bool UvView::fit(', 'bool UvView::pan(', 'bool UvView::wheel(') +
        locate(sources, 'ui/editor_ui_windows.cpp', 'uvView_.fit(', 'uvView_.pan(', 'uvView_.wheel(') +
        locate(sources, 'native/wasm/wasm_pure_anim_api.cpp', 'frame_wasm_uv_view(') +
        locate(sources, WEB, 'core.uvView(0,', 'core.uvView(1,', 'core.uvView(2,', 'ex.frame_wasm_uv_view('),
        'Fit UV bounds, pan and keep the cursor anchor with a normalized view.', 'U5', 'shared')
    add('uv.window', 'host UV window lifecycle adapter',
        locate(sources, 'editor/frame_ai_animation.cpp', handlers['uv.window'], 'state->viewport.uvWindow') +
        locate(sources, APP, 'hostUvWindowRuntime->openOrFocus =') +
        locate(sources, WEB, 'const runUvWindow =', "'uv.window': runUvWindow"),
        'Retire shadowed desktop uv.window registration behind HostUvWindowRuntime while keeping Win32 HWND vs browser popup lifecycle host-specific.',
        'U5')
    add('scene.export', 'flat HASH owner list',
        locate(sources, 'io/hash_codec.hpp', 'bool writeOwnerIds(') +
        locate(sources, 'scene/scene_hierarchy.cpp', 'SceneStore::AuthoredOrder SceneStore::authoredOrder() const') +
        locate(sources, 'io/hash_codec.cpp', 'const auto order = scene.authoredOrder()', 'writeOwnerIds(owners, n,', 'const u32 i = order[authoredIndex]') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_hash_ids_v1(', 'hash::writeOwnerIds(') +
        locate(sources, WEB, 'ex.frame_wasm_hash_ids_v1(ptr,size,0)', 'function packNativeRecords(', 'blockCodec().hashOwners(value)'),
        'Write K.all in flat authored order. A Browser traversal can move parents ahead of children.',
        'U2.3', 'shared')
    add('scene.export', 'HASH owner fields',
        locate(sources, 'io/hash_codec.cpp', 'u8 ownerFields(', 'const auto fields = ownerFields(objType,') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_hash_owner_fields_v2(', 'hash::ownerFields(') +
        locate(sources, WEB, 'ex.frame_wasm_hash_owner_fields_v2(', 'globalThis.frameWasm.hashOwnerFields(objects,i,frames)'),
        'Share type, name, parent, flags, matrix and pivot decisions for groups. Keep explicit origins and exact offsets.',
        'U2.3', 'shared')
    add('scene.open', 'HASH property addresses',
        locate(sources, 'io/hash_codec.hpp', 'constexpr Guid128 address(', 'canonicalKeys =', 'constexpr std::array ownerSlots{') +
        locate(sources, 'io/hash_plan.cpp', 'K::keySlot(rid)', 'K::ownerFields[fi]', 'overlaps(matSet, K::materialFields)') +
        locate(sources, 'io/hash_codec.cpp', 'const Guid128 nameRecId = address(oid, K::name)') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_hash_addresses_v1(', 'hash::address(*owner,') +
        locate(sources, WEB, 'ex.frame_wasm_hash_addresses_v1(', 'ownerFields:fNames', 'exclude(sources,ownerFields)', 'FrameHash.addresses(ids)', 'FrameHash.addresses(objects)'),
        'Resolve native and custom field ids with the same Guid128 operation in bounded windows.',
        'U2.3', 'shared')
    add('scene.export', 'ordered HASH record assembly',
        locate(sources, 'io/hash_codec.hpp', 'void writeDocumentHeader(', 'void writeOwnerFields(', 'if (fields & WritePivot)') +
        locate(sources, 'io/hash_codec.cpp', 'writeDocumentHeader(writeUnits(', 'writeOwnerFields(fields,') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_hash_layout_v4(', 'hash::writeDocumentHeader(layout & 1,', 'hash::writeOwnerFields(fields, append)') +
        locate(sources, WEB, 'ex.frame_wasm_hash_layout_v4(', 'const {headers,owners}=globalThis.frameWasm.hashLayout()', 'const columns=owners[mask]', 'const {headers,tagFields,materialFields}=FrameWasmCore.hashLayout()'),
        'Use one typed sequence per header and owner mask. Bind local payloads in that sequence and stream records in authored order.',
        'U2.3', 'shared')
    for op in ('scene.open', 'scene.export'):
        add(op, 'SLP1 authoring codec',
            locate(sources, 'geometry/spline_patch.cpp', 'bool decodeSplineBlob(', 'bool encodeSplineBlob(') +
            locate(sources, 'io/hash_codec.cpp', '!decodeSplineBlob(tmp, sb,', 'auto writeSplineBlob =') +
            locate(sources, 'native/wasm/wasm_web_accel_api.cpp', 'frame_wasm_spline_shape_v1(',
                   '!decodeSplineBlob({input, bytes}, shape,', '!encodeSplineBlob(shape, w.data,') +
            locate(sources, WEB, 'ex.frame_wasm_spline_shape_v1(', 'globalThis.frameWasm.encodeSplineShape(shape)',
                   'globalThis.frameWasm.decodeSplineShape(bytes)'),
            'Encode and decode typed SLP1 authoring records using the native codec for all 27 shape types.',
            'U3', 'shared')
    add('scene.export', 'Target reference record',
        locate(sources, 'geometry/spline_patch.cpp', 'bool encodeTargetBlob(', 'return encodeSplineBlob(SplineShapeType::Target, {&ref,1},') +
        locate(sources, 'io/hash_codec.cpp', 'if (!encodeTargetBlob(target ?') +
        locate(sources, 'native/wasm/wasm_web_accel_api.cpp', 'frame_wasm_spline_target_v1(', '!encodeSplineBlob(SplineShapeType::Target,') +
        locate(sources, WEB, 'function encodeTargetReference(object){', 'ex.frame_wasm_spline_target_v1('),
        'Emit the compact empty or single-reference SLP1 record before the common Target fields.',
        'U3', 'shared')
    add('scene.export', 'HASH display and rescale units',
        locate(sources, 'io/hash_codec.hpp', 'constexpr bool writeUnits(') +
        locate(sources, 'io/hash_codec.cpp', 'writeDocumentHeader(writeUnits(units[0], units[1])') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_hash_write_plan_v1(', 'hash::writeUnits(') +
        locate(sources, WEB, 'ex.frame_wasm_hash_write_plan_v1(', 'FrameWasmCore.hashWritePlan(displayUnitIndex,rescaleUnitIndex,generated)'),
        'Omit units only if both labels are the document default.',
        'U2.3', 'shared')
    add('scene.open', 'HASH headers and block layout',
        locate(sources, 'io/hash_codec.cpp', 'const char* readHashHeader(', 'const char* readHashChunkTable(', 'const char* readHashChunk(') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_hash_headers_v1(', 'frame_wasm_hash_blocks_v1(') +
        locate(sources, WEB, 'ex.frame_wasm_hash_headers_v1(', 'ex.frame_wasm_hash_blocks_v1(', 'blockCodec().hashHeaders(page,'),
        'Use the same record and block parser. The PWA supplies header pages and chunk-table windows independently of payloads.',
        'U2.3', 'shared')
    add('scene.export', 'HASH stream prefixes',
        locate(sources, 'io/hash_codec.cpp', 'size_t writeHashPrefix(', 'const size_t prefix = writeHashPrefix(') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_hash_prefix_v1(', 'hash::writeHashPrefix(') +
        locate(sources, WEB, 'ex.frame_wasm_hash_prefix_v1(', 'blockCodec().hashPrefix(id,', 'FrameHash.packBlocks('),
        'Write one header and omit the table for all-raw streams. Browser workers return block bytes separately.',
        'U2.3', 'shared')
    add('scene.export', 'HASH metadata encoding',
        locate(sources, 'io/hash_codec.cpp', 'u16 encodeHashBlock(', 'bool appendHashRecord(', 'if (!appendHashRecord(outBytes,', 'validOutput = appendHashRecord(output,', 'writeHeader(out, static_cast<u16>(type) | flags,') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_hash_records_v2(', 'hash::appendHashRecord(', 'hash::encodeHashBlock(') +
        locate(sources, WEB, 'ex.frame_wasm_hash_records_v2(', 'FrameWasmCore.hashRecords(rows,bytes)', 'of packNativeRecords(records)', 'of packNativeRecords(clip.records.values())'),
        'Share typed framing and compression. The browser passes bounded metadata windows. The desktop consumes each payload before preparing the next one.',
        'U2.3', 'shared')
    add('scene.export', 'HASH generated material admission',
        locate(sources, 'scene/material.hpp', 'static bool omitGeneratedDefault(') +
        locate(sources, 'scene/scene_store.cpp', 'first.omitGeneratedDefault(') +
        locate(sources, 'io/hash_codec.cpp', 'hasUnusedGeneratedDefault(') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'MaterialRecord::omitGeneratedDefault(') +
        locate(sources, WEB, 'FrameWasmCore.hashWritePlan(displayUnitIndex,rescaleUnitIndex,generated)', 'omittedIds.set(FrameHash.K.materials,'),
        'Keep authored first rows and all referenced, mapped or animated materials. Omit only a neutral generated placeholder.',
        'U3', 'shared')
    add('edit.history', 'portable keyboard admission',
        locate(sources, WEB, 'function requestHistory(', 'enqueueHistory=enter=>enqueueCommand(', 'FrameWasmCore.openCommand(operation,') +
        locate(sources, 'native/wasm/wasm_document_api.cpp', 'frame_wasm_command_open_v1(', 'frame_wasm_command_step_v1(') +
        locate(sources, APP, 'dispatchHistory(shortcutShift)', 'cmdBus.dispatch("edit.history"') +
        locate(sources, 'editor/command_bus.cpp', 'service.open(', 'service.step(') +
        locate(sources, 'editor/command_service.cpp', 'CommandService::open(', 'CommandService::step('),
        'Admit a keyboard Undo or Redo once. Release its ticket after replay. The hosts retain separate journals.',
        'U2.2', 'shared')
    add('scene.inspect', 'portable group description', locate(sources, 'editor/inspection.cpp', 'bool inspectGroups(') +
        locate(sources, 'editor/frame_ai_tools.cpp', 'return inspectGroups(rows)', 'inspection.read(scene, meshes, cam, vh)') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_inspect_groups_v1(') +
        locate(sources, WEB, 'FrameWasmCore.inspectGroups(', 'function inspectSceneObjects('),
        'Report ordered direct inputs and world bounds for groups and Targets. Exclude empty helpers from descendant geometry.',
        'U2.2', 'shared')
    for name, web in [('scene.create', 'inspectSceneObjects([n],true)'),
                      ('scene.update', 'inspectSceneObjects([n])'),
                      ('scene.group', 'return inspectSceneObjects(out)[0]'),
                      ('scene.duplicate', 'objects: inspectSceneObjects(nodes.filter'),
                      ('scene.ungroup', 'objects: inspectSceneObjects(out)')]:
        add(name, 'portable group reply', locate(sources, 'editor/inspection.cpp', 'bool inspectGroups(') +
            locate(sources, BRIDGE, 'CommandBus::Reply::Api') +
            locate(sources, 'editor/command_bus.cpp', 'projectReply(spec->operation, res)') +
            locate(sources, 'editor/frame_ai_tools.cpp', 'bus.projectReply =', 'inspection.read(scene, meshes, cam, vh, ids') +
            locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_inspect_groups_v1(') +
            locate(sources, WEB, 'FrameWasmCore.inspectGroups(', web),
            'Project group and Target branches in the owning command. Share ordered sources and bounds with inspection.',
            'U2.2', 'shared')
    add('scene.select', 'portable object selection and focus', locate(sources, 'editor/ungroup.cpp', 'SelectionPlan orderSelection(',
               'BrowserClick browserClick(', 'BrowserNavigation navigateBrowser(', 'BrowserMarquee::clip(', 'i32 browserDropZone(', 'BrowserScroll browserScroll(') +
        locate(sources, 'scene/scene_hierarchy.cpp', 'editor::orderSelection(rows, toggle)') +
        locate(sources, 'editor/frame_ai_tools.cpp', 'scene.selectObjectRows(', 'objectSelectionValue(', 'primaryHash(scene)') +
        locate(sources, 'ui/editor_ui_frame.cpp', 'scene.selectObjectRows(') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_order_selection_v1(', 'frame_wasm_browser_click_v1(',
               'frame_wasm_browser_navigation_v1(', 'frame_wasm_browser_drop_zone_v1(', 'frame_wasm_browser_scroll_v1(', 'frame_wasm_browser_marquee_v1(') +
        locate(sources, WEB, 'globalThis.frameWasm.orderSelection(', 'globalThis.frameWasm.browserClick(', 'frameWasm.browserMarquee(', 'frameWasm.browserScroll(', 'function selectionInfo()'),
        'Order requested objects by authored row. Keep primary focus independent of that order through API and Browser clicks.',
        'U2.2', 'shared')
    add('scene.select', 'portable component selection and mode switching',
        locate(sources, 'editor/component_selection.cpp', 'validateSelectRequest(', 'validateSplineSelectionBatch(', 'validateMeshSelectionBatch(', 'planModeSwitch(') +
        locate(sources, 'editor/frame_ai_tools.cpp', 'comp_sel::validateSelectRequest(', 'comp_sel::validateSplineSelectionBatch(', 'comp_sel::validateMeshSelectionBatch(') +
        locate(sources, 'editor/frame_ai_internal.hpp', 'applyLiveModeSwitch(', 'comp_sel::planModeSwitch(') +
        locate(sources, APP, 'editor::comp_sel::planModeSwitch(', 'editor::comp_sel::convertSplineSegmentsToVertices(') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_comp_mode_switch_v1(') +
        locate(sources, 'native/wasm/wasm_document_api.cpp', 'frame_wasm_doc_session_exec_v1(') +
        locate(sources, WEB, 'const runSceneSelect =', 'FrameWasmCore.planModeSwitch(', 'ex.frame_wasm_comp_mode_switch_v1(', 'ex.frame_wasm_doc_session_exec_v1('),
        'Validate spline/mesh component batches (including colon IDs and empty components:[]), plan mode transitions and convert Edge->Vertex endpoints for both meshes and splines.',
        'U4m', 'shared')
    add('selection.invert', 'portable component invert and set operations',
        locate(sources, 'editor/component_selection.cpp', 'invertSplineSelection(', 'invertMeshSelection(', 'mergeOrderedIndices(', 'mergeOrderedStrings(') +
        locate(sources, 'editor/frame_ai_editing.cpp', 'comp_sel::invertSplineSelection(', 'comp_sel::invertMeshSelection(', 'comp_sel::mergeOrderedStrings(') +
        locate(sources, APP, 'editor::comp_sel::invertSplineSelection(', 'editor::comp_sel::invertMeshSelection(') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_comp_set_op_v1(') +
        locate(sources, WEB, 'FrameWasmCore.invertSelectionIndices(', 'globalThis.frameWasm.mergeSelectionKeys(', 'ex.frame_wasm_comp_set_op_v1('),
        'Share order-preserving Replace/Add/Toggle set merging, Object-mode invert no-op, spline vertex/edge/cell invert and mesh invert decisions.',
        'U4m', 'shared')
    add('selection.loop', 'portable edge-key validation and spline loop walk',
        locate(sources, 'editor/component_selection.cpp', 'parseMeshEdgeKey(', 'walkSplineLoop(') +
        locate(sources, 'editor/frame_ai_editing.cpp', 'comp_sel::parseMeshEdgeKey(') +
        locate(sources, APP, 'editor::comp_sel::walkSplineLoop(') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'parseMeshEdgeKey(', 'walkSplineLoop(') +
        locate(sources, WEB, 'globalThis.frameWasm.splineLoop(', 'ex.frame_wasm_comp_set_op_v1(0x7fffffff,4,'),
        'Share strict unsigned mesh edge-key parsing and cosine -0.7071 outgoing-tangent spline loop traversal.',
        'U4m', 'shared')
    add('selection.pick', 'portable connected traversal and click-stack policy',
        locate(sources, 'editor/component_selection.cpp', 'traverseSplineConnected(', 'traverseMeshConnected(', 'shouldAdvanceClickStack(', 'evaluateGizmoEligibility(') +
        locate(sources, 'editor/frame_ai_editing.cpp', 'comp_sel::traverseSplineConnected(', 'comp_sel::traverseMeshConnected(') +
        locate(sources, 'editor/selection_tools.cpp', 'comp_sel::shouldAdvanceClickStack(') +
        locate(sources, 'editor/transform_gizmo.cpp', 'comp_sel::evaluateGizmoEligibility(') +
        locate(sources, APP, 'editor::comp_sel::traverseSplineConnected(', 'editor::comp_sel::evaluateGizmoEligibility(') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_viewport_sel_policy_v1(') +
        locate(sources, WEB, 'globalThis.frameWasm.splineConnected(', 'FrameWasmCore.clickStackAndMiss(', 'FrameWasmCore.gizmoEligibility(', 'ex.frame_wasm_viewport_sel_policy_v1('),
        'Share spline/mesh connected BFS, 8 CSS px click-stack invariance and gizmo eligibility across both hosts.',
        'U4m', 'shared')
    add('selection.rectangle', 'portable marquee rect validation and spline marquee filter',
        locate(sources, 'editor/component_selection.cpp', 'validateSelectionRect(', 'filterSplineMarquee(') +
        locate(sources, 'editor/frame_ai_editing.cpp', 'comp_sel::validateSelectionRect(', 'comp_sel::filterSplineMarquee(') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'validateSelectionRect(') +
        locate(sources, WEB, 'FrameWasmCore.validateSelectionRect('),
        'Validate non-empty in-viewport marquee rects and share spline vertex/edge/cell marquee filtering while excluding non-mesh helpers.',
        'U4m', 'shared')
    add('selection.soft', 'portable soft selection configuration',
        locate(sources, 'editor/component_selection.cpp', 'applySoftSelectionUpdate(') +
        locate(sources, 'editor/frame_ai_editing.cpp', 'comp_sel::applySoftSelectionUpdate(', 'syncLiveSoftSelection(state);') +
        locate(sources, 'editor/frame_ai_internal.hpp', 'HostNotice::ViewportSyncSelection, reply::record(') +
        locate(sources, 'native/wasm/wasm_document_api.cpp', 'request->effects.postEffects(), fde2Post') +
        locate(sources, WEB, 'polygonTools.soft = !!p.softEnabled', 'polygonTools.radius = p.softRadiusMm'),
        'Enforce finite positive soft-selection radius and synchronize AI and live viewport soft-selection configuration.',
        'U4m', 'shared')
    add('view.solo', 'portable Solo state and effective visibility',
        locate(sources, 'editor/solo_edit.cpp', 'Status SoloState::set(', 'bool projectSoloVisibility(') +
        locate(sources, 'scene/scene_store.cpp', 'editor::solo::Status SceneStore::setSolo(', 'solo_.prune(') +
        locate(sources, 'scene/scene_instances.cpp', 'editor::solo::projectSoloVisibility(solo_, guids_, rows)') +
        locate(sources, 'editor/frame_ai_views.cpp', 'scene.setSolo(en,') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_solo_v1(', 'frame_wasm_solo_visibility_v1(') +
        locate(sources, WEB, 'ex.frame_wasm_solo_v1(', 'ex.frame_wasm_solo_visibility_v1(',
               'solo.toggle(guids)', 'function framePruneSolo('),
        'Store canonical Solo root GUIDs, propagate Solo dynamically via VisibilityRow, reject empty API solo without mutating active Solo, and prune per C-26.',
        'U3', 'shared')
    add('scene.delete', 'portable delete planning and focus recovery',
        locate(sources, 'editor/delete_edit.cpp', 'Status planDelete(') +
        locate(sources, 'scene/scene_hierarchy.cpp', 'editor::del::planDelete(', 'HistorySelectionOp selOp{};') +
        locate(sources, 'editor/frame_ai_tools.cpp', 'scene.deleteEntitiesWithUndo(targets, true)') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_plan_delete_v1(') +
        locate(sources, WEB, 'ex.frame_wasm_plan_delete_v1(', 'wasm.planDelete(nodes,',
               'function preflightDeleteTargetFreeze('),
        'Plan iterative post-order subtree deletion, no-op empty ids, preflight Target freeze, C-26 Solo exit and uncapped selection/primary focus recovery.',
        'U3', 'shared')
    add('edit.history', 'ordered object selection replay', locate(sources, 'editor/selection.hpp', 'bool writeSelection(') +
        locate(sources, 'editor/ungroup.cpp', 'bool selectionFocus(') +
        locate(sources, 'scene/scene_history.cpp', 'editor::selectionFocus(', 'bool SceneStore::exchangeSelection(') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_write_selection_v1(') +
        locate(sources, WEB, 'function prepareSelectionWrite(', 'function prepareHistoryWrite(', 'ex.frame_wasm_write_selection_v1('),
        'Resolve saved GUIDs against the target rows before publishing ordered membership and primary focus. Host journals retain the opposite selection.',
        'U2.2', 'shared')
    add('edit.history', 'portable Browser row order', locate(sources, 'editor/ungroup.cpp', 'bool writeRowOrder(') +
        locate(sources, 'scene/scene_hierarchy.cpp', 'bool SceneStore::exchangeRows(', 'editor::writeRowOrder(moved, prior', 'editor::writeRowOrder(writes') +
        locate(sources, 'scene/scene_history.cpp', 'ok = exchangeRows(') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_write_row_order_v1(') +
        locate(sources, WEB, 'function resolveRowOrder(', 'function resolveGroupSlot(', 'ex.frame_wasm_write_row_order_v1('),
        'Resolve drops, group insertion and promotion by live GUID. Preserve untouched row order and exchange prior neighbors on replay.',
        'U2.2', 'shared')
    add('scene.ungroup', 'portable motion slot restoration',
        locate(sources, 'editor/ungroup.hpp', 'std::size_t restoreSlots(') +
        locate(sources, 'scene/animation.cpp', '#include "editor/ungroup.hpp"', 'HistoryMotionOp::exchange(', 'editor::restoreSlots(') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', '#include "editor/ungroup.hpp"', 'frame_wasm_restore_slots_v1(', 'editor::restoreSlots(') +
        locate(sources, WEB, 'function restoreGroupChannels(', 'FrameWasmCore.restoreSlots(', 'ex.frame_wasm_restore_slots_v1('),
        'Reinsert withdrawn animation at saved slots in live order. Each host owns the track payload. WASM passes indices only.', 'U3', 'shared')
    add('scene.duplicate', 'portable duplicate branch plan',
        locate(sources, 'editor/copy_edit.cpp', 'planDuplicate(', 'duplicateRows(rows)') +
        locate(sources, 'scene/scene_hierarchy.cpp', 'SceneStore::duplicateEntities(', 'editor::copy::planDuplicate(') +
        locate(sources, 'editor/command_bus.cpp', 'scene.duplicateEntities(ids, true, &authorError)') +
        locate(sources, 'editor/transform_gizmo.cpp', 'scene.duplicateEntities(origRoots, false, nullptr, &pendingCopy_)') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_copy_plan_v1(', 'editor::copy::planDuplicate(') +
        locate(sources, WEB, 'planRowCopy(g.clipboard?.objects || currentObjects,', "FrameWasmCore.planCopy('duplicate',", 'ex.frame_wasm_copy_plan_v1('),
        'Resolve roots and descendants in place, reject cycles, admit CameraTransfer and issue parent-first installation indices while preserving source slots.',
        'U4j', 'shared')
    add('edit.copy', 'portable clipboard capture plan',
        locate(sources, 'editor/copy_edit.cpp', 'planClipboardCapture(') +
        locate(sources, 'scene/scene_store.cpp', 'SceneClipboard::copySelected(', 'editor::copy::planClipboardCapture(') +
        locate(sources, 'editor/command_bus.cpp', 'clipboard->copySelected(scene)') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_clipboard_capture_v1(', 'editor::copy::planClipboardCapture(') +
        locate(sources, WEB, 'function copySelection(', 'FrameWasmCore.clipboardCapture(', 'ex.frame_wasm_clipboard_capture_v1('),
        'Compute non-destructive antichain roots, parent-first installation order and flat authoring ranks across both hosts.',
        'U4j', 'shared')
    add('edit.paste', 'portable clipboard paste plan',
        locate(sources, 'editor/copy_edit.cpp', 'planPaste(', 'resolveUnitePasteParent(') +
        locate(sources, 'scene/scene_store.cpp', 'SceneClipboard::paste(', 'editor::copy::planPaste(') +
        locate(sources, 'editor/command_bus.cpp', 'clipboard->paste(scene, true, &error)') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_paste_plan_v1(', 'editor::copy::planPaste(') +
        locate(sources, WEB, 'function pasteSelection(', 'FrameWasmCore.planPaste(', 'ex.frame_wasm_paste_plan_v1('),
        'Preflight missing external refs (NOT_FOUND), Unite auto-paste parenting, Target/Instance/Cloner cycles, balanced tryInverseAffine fallback and CameraTransfer.',
        'U4j', 'shared')
    add('scene.duplicate', 'portable owner lifetime',
        locate(sources, 'editor/parent_edit.cpp', 'bool writeOwnerLink(') +
        locate(sources, 'scene/scene_history.cpp', 'lifetime(item.snap, !undo)', 'editor::writeOwnerLink(current') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_write_owner_links_v1(') +
        locate(sources, WEB, 'function copyTarget(', 'frameProjectOwners({create: true,records,copies}', 'ex.frame_wasm_write_owner_links_v1('),
        'Verify owner availability and parent links before replaying a copy. Ordinary and atomic Duplicate project inserted rows before dependent commands. Placement snapshots remain host-owned.', 'U3', 'shared')
    add('scene.duplicate', 'portable transfer camera and channel references',
        locate(sources, 'editor/parent_edit.cpp', 'CameraTransfer::admit(', 'std::string_view channelReference(') +
        locate(sources, 'editor/copy_edit.cpp', 'camTransfer.admit(') +
        locate(sources, 'scene/animation.cpp', 'editor::channelReference(propertyPath)', 'tr.rebindTag(oldName, newName)') +
        locate(sources, 'io/hash_codec.cpp', 'desc.flags = cameras.admit(', 'tr.rebindTag(previousMorphUid') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'cameras.admit(', 'editor::channelReference(') +
        locate(sources, WEB, 'ex.frame_wasm_camera_transfer_v1(', 'ex.frame_wasm_channel_reference_v1(',
               'globalThis.frameWasm.channelPath(path,', 'globalThis.frameWasm.transferCameras(specs,'),
        'Retain one authored camera and identify the referenced channel token. Track and point storage, local ID maps and replay remain with the hosts.', 'U4j', 'shared')
    add('scene.duplicate', 'host copy payload installation and history',
        locate(sources, WEB, 'async function duplicateGizmoObjects(', 'function commitObjectCopy(', 'async function undoObjectCopy(',
               'const added=nativeObjects(records,objects.map(', 'function notifyObjects(') +
        locate(sources, 'scene/scene_hierarchy.cpp', 'SceneStore::duplicatePlanned(', 'SceneStore::finishDuplicate('),
        'Allocate GUIDs, bind transferred animation to its owners, clone geometry and exchange the payload through the host journal. Browser prefix edits retain identical live suffix rows.', 'U3')
    add('scene.update', 'portable Browser copy placement',
        locate(sources, 'editor/copy_edit.cpp', 'planCopyDrop(', 'copyRows(rows, authTarget, zone)') +
        locate(sources, 'scene/scene_hierarchy.cpp', 'editor::copy::planCopyDrop(', 'SceneStore::reparentOrReorderRootsWithUndo(') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'editor::copy::planCopyDrop(') +
        locate(sources, 'ui/editor_ui_frame.cpp', 'scene.reparentOrReorderRootsWithUndo(browserDragRoots_, tgt, zone, copy)') +
        locate(sources, WEB, 'window.frameEngine.duplicateRows(ids,', 'function planRowCopy(', "FrameWasmCore.planCopy('drop',", 'ex.frame_wasm_copy_plan_v1('),
        'Find copy roots, descendants, parent, local frames, external dependency cycles and insertion cut before changing selection. Reject stale or cyclic drops.',
        'U4j', 'shared')
    add('scene.update', 'portable Browser drop', locate(sources, 'editor/ungroup.cpp', 'bool moveRows(', 'return planDrop(rows, target, zone, false)') +
        locate(sources, 'scene/scene_hierarchy.cpp', 'editor::moveRows(') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'editor::moveRows(') +
        locate(sources, WEB, 'globalThis.frameWasm.moveRows(', 'ex.frame_wasm_move_rows_v1('),
        'Splice whole branches in authoring order. A changed move focuses the first selected root. A no-op preserves focus and Redo.',
        'U2.2', 'shared')
    add('scene.create', 'portable generator frame placement',
        locate(sources, 'editor/ungroup.cpp', 'op == HierarchyOp::Adopt', 'const bool adopt = anchor == noParent') +
        locate(sources, 'scene/scene_hierarchy.cpp', 'projectHierarchy(HierarchyOp::Adopt', 'editor::placeHierarchy(') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_place_hierarchy_v1(') +
        locate(sources, WEB, 'const adoption = inputs.length && FrameWasmCore.editHierarchy(', 'ex.frame_wasm_place_hierarchy_v1('),
        'Start at the parent origin. Project all paths once, handle Cloner cuts and place descendants before ancestors.',
        'U3', 'shared')
    for name in ('scene.group', 'scene.ungroup'):
        add(name, 'portable group frame placement', locate(sources, 'editor/ungroup.cpp', 'bool placeHierarchy(') +
            locate(sources, 'scene/scene_hierarchy.cpp', 'projectHierarchy(op, ids,', 'if (!editor::placeHierarchy(rows, writes, poses)) return 0;') +
            locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_place_hierarchy_v1(') +
            locate(sources, WEB, 'FrameWasmCore.editHierarchy(', 'ex.frame_wasm_place_hierarchy_v1(', 'function publishParentWrites('),
            'Resolve group and child frames before changing parents. Cancel common ancestors. Each host still records its own inverse.',
            'U2.2', 'shared')
    for name in ('scene.create', 'scene.update'):
        add(name, 'Target constraint validation',
            locate(sources, 'editor/parent_edit.cpp', 'bool validTargetLinks(') +
            locate(sources, 'scene/scene_hierarchy.cpp', 'bool SceneStore::validTargetGraph(', 'editor::validTargetLinks(graph.rows)') +
            locate(sources, 'editor/frame_ai_tools.cpp', 'bool readTargetReference(') +
            locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_target_links_v1(', 'editor::validTargetLinks({rows, count})') +
            locate(sources, WEB, 'function frameConstraintHierarchyValid(', 'globalThis.frameWasm.targetLinks(rows)', 'ex.frame_wasm_target_links_v1('),
            'Check the proposed parent and Target binding as a single dependency graph before publishing.',
            'U3', 'shared')
    add('scene.inspect', 'Fixed pivot during orientation',
        locate(sources, 'core/pure_math.cpp', 'void preservePivotTranslation(', 'preservePivotTranslation(constrainedW, world, pivot)') +
        locate(sources, 'editor/parent_edit.cpp', 'preservePivotTranslation(frozen, local,'),
        'Resolve the new translation from the change of basis during evaluation and Target removal.',
        'U3', 'shared')
    math = 'core/pure_math.cpp'
    camera = 'scene/viewport_camera.cpp'
    adapter = 'native/wasm/wasm_pure_anim_api.cpp'
    add('Cursor zoom', 'portable cursor zoom',
        locate(sources, math, 'bool solveCursorZoom(') +
        locate(sources, camera, 'void ViewportCamera::zoomAtCursor(', 'if (!solveCursorZoom(') +
        locate(sources, adapter, 'frame_wasm_cursor_zoom(', 'frame::solveCursorZoom(') +
        locate(sources, WEB, 'function zoomAt(', 'FrameWasmCore.cursorZoom(', 'ex.frame_wasm_cursor_zoom('),
        'Apply perspective or orthographic zoom about cursor depth even for a nearby spline sample.', 'U3', 'shared')
    add('Cursor zoom', 'portable navigation plane',
        locate(sources, math, 'bool navigationPlaneMm(') +
        locate(sources, camera, 'Vec3d ViewportCamera::resolveNavigationAnchor(', 'if (navigationPlaneMm(') +
        locate(sources, adapter, 'frame_wasm_navigation_plane_v1(', 'frame::navigationPlaneMm(') +
        locate(sources, WEB, 'function navigationMiss(', 'FrameWasmCore.navigationPlane(', 'ex.frame_wasm_navigation_plane_v1('),
        'Resolve a miss against the remembered surface plane or a finite ground guide in mm.', 'U3', 'shared')
    add('Cursor zoom', 'portable projected chord parameter',
        locate(sources, math, 'f64 projectedChordParameter(', 'projectedChordParameter(t, a.z, b.z)') +
        locate(sources, 'geometry/mesh_edit.cpp', 'projectedChordParameter(u, wa, wb)') +
        locate(sources, camera, 'pickProjectedChord(') +
        locate(sources, adapter, 'frame_wasm_pick_chord_v1(', 'frame::pickProjectedChord(') +
        locate(sources, WEB, 'FrameWasmCore.pickChord(', 'ex.frame_wasm_pick_chord_v1('),
        'Recover the local parameter from a perspective screen fraction.', 'U3', 'shared')
    add('Cursor zoom', 'portable navigation chord hit',
        locate(sources, math, 'bool pickProjectedChord(') +
        locate(sources, camera, 'bool pickVisibleSplineWorldPoint(', 'pickProjectedChord(') +
        locate(sources, adapter, 'frame_wasm_pick_chord_v1(', 'frame::pickProjectedChord(') +
        locate(sources, WEB, 'function splineNavigationPoint(', 'FrameWasmCore.pickChord(', 'ex.frame_wasm_pick_chord_v1('),
        'Test the projected aperture and keep the nearest chord by camera depth.', 'U3', 'shared')
    for op in ('Cursor zoom', 'view.pick'):
        add(op, 'portable navigation surface priority',
            locate(sources, math, 'NavigationHit navigationWinner(') +
            locate(sources, camera, 'Vec3d ViewportCamera::resolveSceneAnchor(', 'navigationWinner(') +
            locate(sources, APP, 'cam.resolveSceneAnchor(', 'dCam.resolveSceneAnchor(') +
            locate(sources, 'editor/frame_ai_views.cpp', 'SplinePick::Navigation') +
            locate(sources, 'editor/frame_ai_values.cpp', 'cam.resolveSceneAnchor(') +
            locate(sources, adapter, 'frame_wasm_navigation_winner_v1(', 'frame::navigationWinner(') +
            locate(sources, WEB, 'FrameWasmCore.navigationWinner(', 'ex.frame_wasm_navigation_winner_v1('),
            'Resolve occlusion and ties between available mesh, curve and plugin hits.', 'U3', 'shared')
    add('Cursor zoom', 'host input, depth sampling and publication',
        locate(sources, APP, 'activeCam.zoomAtCursor(', 'dCam.zoomAtCursor(') +
        locate(sources, WEB, 'async function processWheel(', 'async function wheelSurfacePoint(',
               'async function warmWheelDepth(', 'async function navigationDepth(', 'drawCameraMotion(frame)'),
        'Normalize inputs, sample the current viewport, enforce camera limits and schedule a draw.', 'U3')
    add('view.project', 'Point projection',
        locate(sources, 'core/pure_math.cpp', 'ProjectedPoint projectPointMm(') +
        locate(sources, 'scene/viewport_camera.cpp', 'ProjectedPoint ViewportCamera::projectWorldMmToScreen(', 'return projectPointMm(') +
        locate(sources, 'editor/frame_ai_views.cpp', 'cam.projectWorldMmToScreen(', 'proj = projectPointMm(',
               'view::computeViewBasis(', 'const auto& data = read->blob;') +
        locate(sources, 'native/wasm/wasm_document_api.cpp', 'frame_wasm_doc_session_exec_v1(') +
        locate(sources, WEB, 'const readProjectionView = ', 'ex.frame_wasm_doc_session_exec_v1('),
        'Project world or local millimetre points through the active camera in Float64 without metre round-trip or shadowed desktop handlers.',
        'U3', 'shared')
    orientation = (locate(sources, 'core/pure_math.cpp', 'Mat4d orientTargetWorldFrame(') +
        locate(sources, 'scene/scene_evaluation.cpp', 'SceneFrame SceneStore::evaluatedFrame(', 'orientTargetWorldFrame(world.millimetres()') +
        locate(sources, 'native/wasm/wasm_pure_anim_api.cpp', 'frame_wasm_target_orient(', 'frame::orientTargetWorldFrame(') +
        locate(sources, WEB, 'function orientWorldFrame(', 'globalThis.frameWasm.orientTargetWorldFrame(', 'ex.frame_wasm_target_orient('))
    add('animation.sampleTransforms', 'Evaluated camera horizon', orientation +
        locate(sources, 'scene/animation.cpp', 'SceneStore::bindTimedGraph(', 'editor::anim_edit::evaluateTimedGraph(') +
        locate(sources, WEB, 'FrameWasmCore.animTimedGraph(', 'function authorPose('),
        'Apply active Target orientation and camera leveling to timed transforms without seeking the timeline.',
        'U6', 'shared')
    add('scene.inspect', 'Evaluated camera horizon', orientation,
        'Level evaluated cameras independently of an active Target and retain the authored pose.',
        'U3', 'shared')
    add('scene.delete', 'Target removal',
        locate(sources, 'editor/parent_edit.cpp', 'bool freezeTargetLocal(') +
        locate(sources, 'scene/scene_hierarchy.cpp', 'bool SceneStore::freezeDeletedTargets(', 'editor::freezeTargetLocal(freeze)') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_freeze_targets_v1(', 'editor::freezeTargetLocal(rows[i])') +
        locate(sources, WEB, 'FrameWasmCore.freezeTargets(freezes)', 'ex.frame_wasm_freeze_targets_v1('),
        'Freeze the winning Target orientation while keeping the authored local pivot fixed. Hosts remove objects and record history.',
        'U3', 'shared')
    add('view.set', 'portable camera dependencies',
        locate(sources, 'editor/parent_edit.cpp', 'u32 targetOrder(', 'push(driver.first)', 'push(driver.parent)') +
        locate(sources, 'scene/scene_store.cpp', 'SceneStore::isCameraNavigationOwnedByAnimation(', 'editor::anim_edit::evaluateTimedGraph(req, res)') +
        locate(sources, 'scene/scene_hierarchy.cpp', 'slot(graph.camera)') +
        locate(sources, 'editor/frame_ai_views.cpp', 'scene.isCameraNavigationOwnedByAnimation(') +
        locate(sources, APP, 'scene.isCameraNavigationOwnedByAnimation(activeCameraEntity)') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'editor::targetOrder({rows, count}, camera)') +
        locate(sources, WEB, 'ex.frame_wasm_target_order_v2(', 'cameraDrivers.ids.push(n.id)', 'function cameraNavigationOwned(', 'FrameWasmCore.animTimedGraph('),
        'Mark the effective transform dependencies of the active camera. Host track stores supply live position, rotation and scale membership.',
        'U3', 'shared')
    add('scene.update', 'Target dependency order',
        locate(sources, 'editor/parent_edit.cpp', 'static bool solveTargetGraph(', 'u32 targetOrder(') +
        locate(sources, 'scene/scene_hierarchy.cpp', 'bool SceneStore::readTargetGraph(') +
        locate(sources, 'scene/scene_evaluation.cpp', 'editor::targetOrder(graph.rows)') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_target_order_v2(', 'editor::targetOrder({rows, count}, camera)') +
        locate(sources, WEB, 'function frameTargetRows(', 'FrameWasmCore.targetLinks(rows,true)', 'ex.frame_wasm_target_order_v2('),
        'Select the last active Target for each owner and evaluate transform dependencies first.',
        'U3', 'shared')
    for name in ('scene.create', 'scene.group', 'scene.ungroup', 'edit.history'):
        add(name, 'portable owner properties', locate(sources, 'editor/parent_edit.cpp', 'bool writeOwnerPayload(') +
            locate(sources, 'scene/scene_hierarchy.cpp', 'static void installOwnerPayload(',
                   'bool SceneStore::saveGroupPayload(', 'writeOwnerPayload(initial,') +
            locate(sources, 'scene/scene_history.cpp', '!saveGroupPayload(*snap') +
            locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_write_owner_payload_v1(') +
            locate(sources, WEB, 'ownerPayload(rows,mode,saved)', 'ex.frame_wasm_write_owner_payload_v1(',
                   'globalThis.frameWasm.ownerPayload(', 'FrameWasmCore.ownerPayload(state.groupRows,',
                   'state.groupPayload=FrameWasmCore.ownerPayload('),
            'Create groups and Targets in the requested frame. Capture and restore group names, flags, local frames and pivots. Hosts retain tags, UI identity and resource leases.',
            'U2.2', 'shared')
    for name in ('scene.create', 'scene.group', 'scene.ungroup'):
        add(name, 'portable owner lifetime', locate(sources, 'editor/parent_edit.cpp', 'bool writeOwnerLink(') +
            locate(sources, 'scene/scene_hierarchy.cpp', 'writeOwnerLink(destination', 'writeOwnerLink(live') +
            locate(sources, 'scene/scene_history.cpp', 'editor::writeOwnerLink(current') +
            locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_write_owner_links_v1(') +
            locate(sources, WEB, 'function frameGroupJournal(', 'function frameProjectOwners(', 'state.groupEdits&&frameProjectOwners('),
            'Resolve the lifetime of a group GUID and the expected parent before a forward edit or history transfer. Verify the group kind before removal.',
            'U2.2', 'shared')
        add(name, 'portable group hierarchy edits', locate(sources, 'editor/ungroup.cpp', 'uint32_t editHierarchy(') +
            locate(sources, 'scene/scene_hierarchy.cpp', 'editor::editHierarchy(') +
            locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'editHierarchy(static_cast<HierarchyOp>') +
            locate(sources, WEB, 'globalThis.frameWasm.editHierarchy(' if name == 'scene.create' else
                   'FrameWasmCore.editHierarchy(', 'ex.frame_wasm_edit_hierarchy_v1('),
            'Write group placement, parent links and selection in authored order. Host journals remain separate.',
            'U2.2', 'shared')
    for name, mode in (('scene.catalogue', 'creation::ParamMode::Catalogue'),
                       ('scene.create', 'creation::ParamMode::Create'),
                       ('scene.update', 'creation::ParamMode::Update')):
        add(name, 'portable hardware selection',
            locate(sources, 'geometry/frame_parametric.cpp', 'HardwareChoice chooseHardware(',
                   'const auto selected = chooseHardware(shape,', 'std::ranges::min(lengths,') +
            locate(sources, 'editor/creation_edit.cpp', 'parametric::selectHardware(') +
            locate(sources, 'editor/frame_ai_tools.cpp', mode) +
            locate(sources, 'native/wasm/wasm_web_accel_api.cpp', 'choice = chooseHardware(', 'frame_wasm_hardware_catalog_v1(') +
            locate(sources, WEB, 'requireSplineWasm().hardwareSelection(kind,', 'ex.frame_wasm_hardware_choice_v1('),
            'Resolve family, size, default and nearest length in catalogue order. Host validation and publication remain.',
            'U4', 'shared')
        add(name, 'portable creation catalog, parameter validation, placement and input admission',
            locate(sources, 'editor/creation_edit.cpp', 'validateAndNormalizeParams(',
                   'planCreationPlacement(', 'validateCreateInputs(', 'resolveCreateName(') +
            locate(sources, 'editor/scene_creation.cpp', 'creation::planCreationPlacement(') +
            locate(sources, 'editor/frame_ai_tools.cpp', mode) +
            locate(sources, 'native/wasm/wasm_core_io_api.cpp',
                   'frame_wasm_creation_catalog_v1(', 'frame_wasm_plan_creation_placement_v1(') +
            locate(sources, 'editor/frame_ai_tools.cpp', 'creation::validateCreateInputs(objType, rows)',
                   'creation::resolveCreateName(', 'creation::validateAndNormalizeParams(canonType, baseParams',
                   'plan.set("params", std::move(pView))',
                   'plan.set("params", std::move(pobj))') +
            locate(sources, 'native/wasm/wasm_document_api.cpp', 'frame_wasm_doc_session_exec_v1(',
                   'ex.effects.beginRound(doc.bus)') +
            locate(sources, WEB, 'ex.frame_wasm_creation_catalog_v1(', 'ex.frame_wasm_plan_creation_placement_v1(',
                   'ex.frame_wasm_doc_session_exec_v1(', 'const readHostState = requests =>', 'sessionBridge.readHostState(step.requests)'),
            'Validate canonical parameters, hardware/tube/tree/instance invariants, placement frames and generator inputs from one C++23 core.',
            'U3', 'shared')
    # Check source against the actual public projections on both hosts.
    if {row[1] for row in catalog} != names:
        problems.append('public command catalogue differs from live registrations')
    validation = (locate(sources, 'editor/command_bus.cpp', 'void CommandBus::registerCommand(Operation op,',
                         'const auto& spec = *publicCommand(op);', 'parameterType(prop), prop.required') +
                  locate(sources, 'editor/command_validation.hpp', 'bool validate(const Rule& rule,') +
                  locate(sources, BRIDGE, 'argument::validate(schema, JsonInput', 'return spec->input;') +
                  locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'editor::argument::validate(*spec->input,') +
                  locate(sources, WEB, 'ex.frame_wasm_command_validate_v1(', 'FrameWasmCore.commandAdmission('))
    policy = (locate(sources, 'editor/command_service.cpp', 'CommandService::open(', 'CommandService::step(') +
              locate(sources, 'native/wasm/wasm_document_api.cpp', 'frame_wasm_command_open_v1(', 'frame_wasm_command_step_v1(') +
              locate(sources, WEB, 'FrameWasmCore.openCommand(', 'FrameWasmCore.commandStep('))
    for operation, name, flags, description, schema in catalog:
        flags = set(flags.split(' | '))
        for host, by_name in live.items():
            desc = by_name.get(name)
            if not desc:
                continue
            if desc['annotations']['readOnlyHint'] != ('ReadOnly' in flags):
                problems.append(f'{host} {name} read-only policy drift')
            if desc['description'] != description:
                problems.append(f'{host} {name} description drift')
            if desc['inputSchema'] != schema:
                problems.append(f'{host} {name} argument rule drift')
        definition = locate(sources, catalog_file, '{Operation::' + operation + ', "' + name + '",')
        add(name, 'portable command input validation', definition + validation,
            'Validate public shapes, required properties, ordinals, lengths, types and numeric bounds before effects.',
            'U3', 'shared')
        if 'Coordination' in flags:
            continue
        add(name, 'portable admission and transaction policy',
            definition + policy +
            locate(sources, BRIDGE if name == 'api.batch' else 'editor/command_bus.cpp', 'service.open(', 'service.step('),
            'Gate the active ticket. Host handlers still own effects, payloads and parts of result publication.',
            'U3', 'shared')
    add('api.batch', 'portable batch reference binding', locate(sources, 'editor/command_service.cpp', 'BatchSymbols::validate(', '!spec->has(command::Atomic)') +
        locate(sources, BRIDGE, 'checks.check(Token::Command', 'symbols.validate(type,', 'for (const auto& item : batch.refs)', 'ai_detail::BatchSession::begin(') +
        locate(sources, WEB, 'FrameWasmCore.editorSessionBatch(', 'ex.frame_wasm_doc_session_batch_v1(') +
        locate(sources, 'native/wasm/wasm_document_api.cpp', 'frame_wasm_doc_session_batch_v1(', 'doc.batchSession.begin('),
        'Apply eligibility and compile/resolve each earlier result reference through portable C++23 BatchSession on both hosts.', 'U13b', 'shared')
    doc_session_owners = (
        locate(sources, 'editor/command_bus.cpp', 'void registerCoreSceneCommands(') +
        locate(sources, 'editor/frame_ai_tools.cpp', 'void registerCoreAppAndCatalogue(', 'void registerCanonicalFrameAiCommands(') +
        locate(sources, 'editor/frame_ai_editing.cpp', 'void registerEditing(') +
        locate(sources, 'editor/frame_ai_materials.cpp', 'void registerMaterialsAndPhysics(') +
        locate(sources, 'editor/frame_ai_animation.cpp', 'void registerAnimationAndUv(') +
        locate(sources, 'editor/frame_ai_views.cpp', 'void registerCoreDocumentation(', 'void registerViewAndDiagnostics(') +
        locate(sources, 'editor/frame_ai_collaboration.cpp', 'void registerCollaborationAndData(') +
        locate(sources, 'editor/frame_ai_bridge.cpp', 'executeCommand(', 'ai_detail::BatchSession::begin(') +
        locate(sources, 'scene/scene_store.cpp', 'SceneStore::allocHostMeshSlot(', 'SceneStore::resolveMeshMeta(') +
        locate(sources, 'scene/scene_store.hpp', 'bool drainHostChanges(', 'void discardHostChanges(') +
        locate(sources, 'native/wasm/wasm_document_api.cpp', 'editor::registerCoreSceneCommands(',
               'frame_wasm_doc_session_default_v1(', 'frame_wasm_doc_session_exec_v1(',
               'frame_wasm_doc_session_mesh_meta_v1(', 'frame_wasm_doc_session_views_v1(',
               'frame_wasm_doc_session_host_v1(', 'frame_wasm_doc_session_history_v1(', 'frame_wasm_doc_session_batch_v1(',
               'editor::ai_detail::executeCommand(') +
        locate(sources, WEB, 'function createFrameSessionBridge(', 'FrameWasmCore.editorSessionExec(',
               'ex.frame_wasm_doc_session_default_v1(', 'ex.frame_wasm_doc_session_exec_v1(',
               'ex.frame_wasm_doc_session_mesh_meta_v1(', 'ex.frame_wasm_doc_session_views_v1(',
               'ex.frame_wasm_doc_session_host_v1(', 'ex.frame_wasm_doc_session_history_v1(', 'ex.frame_wasm_doc_session_batch_v1(')
    )
    for _, op, _, _, _ in catalog:
        add(op, 'portable live CommandBus document session', doc_session_owners,
            'Admit the public commands through CommandBus. Browser handlers can suspend for an operation-bound FDE2 request. GPU, program and UI mutations still require host execution.',
            'U14b', 'shared')
    add('api.batch', 'portable batch path compilation and rollback',
        locate(sources, 'editor/command_service.cpp', 'BatchSymbols::compilePath(', 'CommandService::batchReceipt(') +
        locate(sources, 'editor/history_edit.cpp', 'resolveCompiledPath(') +
        locate(sources, BRIDGE, 'symbols.compilePath(', 'history::resolveCompiledPath(', 'bus.service.batchReceipt(',
               'bus.service.commitFailed(st.ticket)', 'ai_detail::BatchSession::stepRollback(') +
        locate(sources, 'native/wasm/wasm_document_api.cpp', 'doc.batchSession.resumeHostEffects(', 'doc.batchSession.stepRollback(') +
        locate(sources, WEB, 'FrameWasmCore.editorSessionBatch(h, 5,', 'FrameWasmCore.editorSessionBatch(h, 2,'),
        'Compile nested dot/array-index reference paths, compute per-step lastUse and writeCount, and unify commit-failure rollback receipts via BatchSession.',
        'U13b', 'shared')
    add('transform.set', 'portable Gizmo geometry, reflection, quant/snap, Skew/Scale/Rotate/Arrow delta, bounds flash, helpers and gesture policy',
        locate(sources, 'editor/gizmo_math.cpp', 'buildProjectedGizmoShapes(', 'evalSkewDelta(', 'evalUniformScaleDelta(',
               'clipProjectedBoundsFlash(', 'clipSegmentTo6Planes(', 'buildNativeHelperWireframe(') +
        locate(sources, 'editor/gesture_session.cpp', 'PivotKeyState::onFocusLost(', 'computeDragThresholdPx(', 'routeGizmoPress(') +
        locate(sources, APP, 'editor::gesture::routeGizmoPress(') +
        locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'editor::gesture::routeGizmoPress(') +
        locate(sources, 'editor/transform_gizmo.cpp', 'gizmo_math::buildProjectedGizmoShapes(', 'gizmo_math::evalSkewDelta(',
               'gizmo_math::evalUniformScaleDelta(', 'pivotKey_.onFocusLost(') +
        locate(sources, 'app_frame/viewport_bounds.cpp', 'gizmo_math::clipProjectedBoundsFlash(') +
        locate(sources, 'app_frame/viewport_picking.cpp', 'gizmo_math::clipSegmentTo6Planes(') +
        locate(sources, 'native/wasm/wasm_gizmo_gesture_api.cpp', 'frame_wasm_marquee_clip_6p_v1(',
               'frame_wasm_bounds_flash_batch_v1(', 'frame_wasm_native_helper_v1(',
               'frame_wasm_gizmo_math_v1(', 'frame_wasm_gesture_policy_v1(') +
        locate(sources, WEB, 'ex.frame_wasm_marquee_clip_6p_v1(', 'ex.frame_wasm_bounds_flash_batch_v1(',
               'ex.frame_wasm_native_helper_v1(', 'ex.frame_wasm_gizmo_math_v1(', 'ex.frame_wasm_gesture_policy_v1(',
               'FrameWasmCore.gizmoPress(', 'FrameWasmCore.gizmoCanonicalTables('),
        'Share canonical 3D/flat-ortho gizmo geometry, reflection signs, quant/snap steps, Skew/Scale/Rotate/Arrow deltas, 6-plane bounds flash/marquee clipping, helper wireframes and P/L/threshold/Alt-Skew gesture policy across Desktop and PWA.',
        'U12b', 'shared')
    for name, instance_read in instance_reads.items():
        add(name, 'portable numeric parameter validation',
            locate(sources, WEB, 'core.validateFieldNumber(flags, value,', 'ex.frame_wasm_field_validate_number_v1(') +
            locate(sources, 'editor/creation_edit.cpp', 'fields::validateNumericValue(') +
            locate(sources, 'editor/fields_contract.cpp', 'FieldStatus validateNumericValue(') +
            locate(sources, 'native/wasm/wasm_core_io_api.cpp', 'frame_wasm_field_validate_number_v1(',
                   'validateNumericValue(hasMin, minimum, hasMax, maximum,'),
            'Use identical finite, range and safe integer decisions given the same declaration.', 'U3', 'shared')
        add(name, 'host parameter adapters and dependency guards',
            locate(sources, 'editor/frame_ai_tools.cpp', instance_read) +
            locate(sources, WEB, 'const FrameParameters=', 'FrameParameters.validate(', 'function dependencyValid('),
            'Keep explicit and implicit inputs, parameter types, dynamic choices and cycle checks consistent before publishing owners.')
    hub = re.findall(r'(?:makeToolDef\(|t\.set\("name", Json::makeString\()"(\w+)"', sources[HUB])
    special = {'frame_targets': 'List sessions without invoking a document.', 'frame_tools_search': 'Filter the selected live registry.',
               'frame_call': 'Route by target and preserve the command receipt.', 'frame_batch': OUTCOMES['api.batch'],
               'view_screenshot': 'Return the selected viewport as MCP image content.'}
    if set(special) - set(hub) or len(set(hub)) != len(hub):
        problems.append('missing or duplicate Hub entries')
    for name in hub:
        sites = locate(sources, HUB, '"' + name + '"')
        op = name.replace('_', '.')
        if name == 'view_screenshot':
            sites += locate(sources, APP, 'reqTool == "view.screenshot"') + locate(sources, WEB, "p.tool==='view.screenshot'")
        elif name not in special and op not in commands:
            problems.append('unmapped Hub shortcut ' + name)
        add(name, 'Hub', sites, special.get(name) or OUTCOMES.get(op) or 'Forward ' + op + ' to the selected host.', 'U10')
    add('plugins.command', 'native/status diagnostic', locate(sources, 'editor/plugin_host.cpp',
        'manifest.commands.push_back({"status"'), 'Report host capability independently of plugin execution.', 'U9')
    add('animation.play', 'native/frame', locate(sources, APP, 'scene.animation().advancePlayback(scene,',
        'scene.animation().lastAdvanceSteppedFrame()', 'scene.animation().evaluatePointDeforms(scene, assets.canonical, curF,'),
        'Advance simulation and point deformation on the same clock as playback.', 'U6')
    add('animation.play', 'web/frame', locate(sources, WEB, 'function setTimelineFrame(', 'function frameEvaluateAnimation('),
        'Advance the timeline, evaluate tracks, then await simulations before presentation.', 'U6')
    add('viewport', 'web/frame', locate(sources, WEB, 'function renderFrameNow()', 'function withRenderMaterials('),
        'Pick the finest required LOD, shading and overlays without stale selection or redundant uploads.', 'U8')
    add('viewport', 'native/frame', locate(sources, APP, 'scene.evaluateCadGenerators(assets.canonical, rebuiltMeshes,',
        'pathTracer.render(cmd,', 'uiRenderer.render(cmd, frameIdx, mainTargets'),
        'Publish current geometry and preserve view shading, visibility and overlay order.', 'U8')
    for (kind, name), sites in scan.registrations.items():
        if kind == 'plugin':
            for site in sites:
                package = site['file'].split('/')[1]
                add(package + '/' + name, 'plugin/operations', [site],
                    'Expose ' + name + ' via the plugin interface. Verify capability and effects in the plugin.', 'U9')
    summary = dict(live={k: len(v) for k, v in live.items()}, mapped=len(commands), union=len(names),
                   registrations=dict(Counter(k for (k, _), sites in scan.registrations.items() for site in sites)),
                   shadowed=len(dormant), hub=len(hub), inputRoutes=len(INPUTS),
                   differences={k: [op for op in drift if k in drift[op]]
                                for k in ('schema', 'properties', 'required', 'readOnlyHint')})
    return rows, dormant, summary, problems

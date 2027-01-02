"""Release link evidence. Symbol presence alone never closes a behavior."""
from base64 import b64encode, b64decode
import gzip
from hashlib import sha256
from pathlib import Path
import re
import struct

from sources import read


BUILD = Path('native/build/inventory')


def digest(path):
    return sha256(Path(path).read_bytes()).hexdigest()


def pe_layout(data):
    if len(data) < 64 or data[:2] != b'MZ':
        raise ValueError('Not a PE executable')
    pe = struct.unpack_from('<I', data, 60)[0]
    if pe + 24 > len(data) or data[pe:pe + 4] != b'PE\0\0':
        raise ValueError('Invalid PE header')
    count, stamp, _, _, size = struct.unpack_from('<HIIIH', data, pe + 6)
    sections = {}
    end_pe = pe + 24 + size + count * 40
    for i in range(count):
        name, _, _, length, offset = struct.unpack_from('<8sIIII', data, pe + 24 + size + i * 40)
        key = name.rstrip(b'\0')
        sections[key] = (offset, length)
        if offset + length > end_pe:
            end_pe = offset + length
    if b'.text' not in sections:
        raise ValueError('Missing PE code section')
    return stamp, sections, end_pe


def pe_text(image, link_map=None):
    data = image.read_bytes()
    stamp, sections, _ = pe_layout(data)
    if link_map and f'Timestamp is {stamp:08x} ' not in link_map[:256]:
        raise ValueError('MSVC map timestamp differs from the mapped EXE')
    offset, length = sections[b'.text']
    return sha256(data[offset:offset + length]).hexdigest()


def embedded_core(html_bytes):
    payload = re.search(rb'<script id="frame-core" type="text/plain">([^<]+)</script>', html_bytes)
    if not payload:
        raise ValueError('Missing embedded core')
    module = gzip.decompress(b64decode(payload[1], validate=True))
    integrity = b'sha256-' + b64encode(sha256(module).digest())
    if b'<meta name="frame-wasm" content="' + integrity + b'">' not in html_bytes:
        raise ValueError('Stale embedded WASM')
    return module


def verify_exe_image(path, core_id, html_bytes=None, wasm_bytes=None):
    """Verify coreSourceId in the PE body and, for shipping EXE, the FRMP0001 web-exporter overlay."""
    data = Path(path).read_bytes()
    _, _, end_pe = pe_layout(data)
    if core_id.encode('ascii') not in data[:end_pe]:
        raise ValueError(f'EXE image does not contain current coreSourceId: {path}')
    if html_bytes is None and wasm_bytes is None:
        return
    if len(data) < end_pe + 64:
        raise ValueError(f'Shipping EXE missing FRMP0001 overlay: {path}')
    footer = len(data) - 64
    if data[footer:footer + 8] != b'FRMP0001':
        raise ValueError(f'Shipping EXE missing FRMP0001 footer: {path}')
    base = struct.unpack_from('<Q', data, footer + 8)[0]
    dir_off = base + struct.unpack_from('<Q', data, footer + 24)[0]
    dir_len = struct.unpack_from('<Q', data, footer + 32)[0]
    if base < end_pe or dir_off + dir_len != footer or data[dir_off:dir_off + 4] != b'FRMD':
        raise ValueError(f'Corrupt FRMP0001 overlay directory: {path}')
    pkg_count, file_count = struct.unpack_from('<II', data, dir_off + 12)
    cursor = dir_off + 24
    exporter = None
    for _ in range(pkg_count):
        name_len = struct.unpack_from('<I', data, cursor)[0]
        name = data[cursor + 32:cursor + 32 + name_len].decode('utf-8')
        if name == 'web-exporter':
            exporter = (
                base + struct.unpack_from('<Q', data, cursor + 8)[0],
                struct.unpack_from('<I', data, cursor + 24)[0],
                struct.unpack_from('<I', data, cursor + 28)[0],
            )
        cursor += 32 + name_len
    if exporter is None:
        raise ValueError(f'Shipping EXE overlay has no web-exporter package: {path}')
    expected = {}
    if html_bytes is not None:
        expected['index.html'] = html_bytes
    if wasm_bytes is not None:
        if embedded_core(html_bytes) != wasm_bytes:
            raise ValueError('Stale embedded WASM')
        if exporter[2] != 1:
            raise ValueError('Unexpected duplicate web-exporter resources')
    exp_offset, exp_first, exp_count = exporter
    for i in range(file_count):
        name_len = struct.unpack_from('<I', data, cursor)[0]
        flags = struct.unpack_from('<I', data, cursor + 4)[0]
        rel_off = struct.unpack_from('<Q', data, cursor + 8)[0]
        raw_len = struct.unpack_from('<Q', data, cursor + 16)[0]
        name = data[cursor + 40:cursor + 40 + name_len].decode('utf-8')
        cursor += 40 + name_len
        if exp_first <= i < exp_first + exp_count and name in expected:
            payload = data[exp_offset + rel_off:exp_offset + rel_off + raw_len]
            actual = gzip.decompress(payload) if (flags & 1) else payload
            if actual != expected[name]:
                raise ValueError(f'Stale EXE web-exporter resource: {name}')
            del expected[name]
    if expected:
        raise ValueError('Missing EXE web-exporter resources: ' + ', '.join(sorted(expected)))


def wasm_layout(wasm_bytes):
    """Read export indices, section sizes including framing, and direct function body sizes."""
    if len(wasm_bytes) < 8 or wasm_bytes[:8] != b'\x00asm\x01\x00\x00\x00':
        raise ValueError('Invalid WASM binary header')
    pos = 8
    size = len(wasm_bytes)

    def uleb():
        nonlocal pos
        res, shift = 0, 0
        while True:
            if pos >= size:
                raise ValueError('Truncated WASM LEB128')
            b = wasm_bytes[pos]
            pos += 1
            res |= (b & 0x7f) << shift
            if not (b & 0x80):
                return res
            shift += 7
            if shift > 35:
                raise ValueError('Overflowing WASM LEB128')

    def read_str():
        nonlocal pos
        n = uleb()
        if pos + n > size:
            raise ValueError('Truncated WASM string')
        s = wasm_bytes[pos:pos + n].decode('utf-8')
        pos += n
        return s

    imported_funcs = 0
    defined_funcs = 0
    exports = {}
    export_count = 0
    sections = {}
    bodies = {}
    while pos < size:
        start = pos
        sec_id = wasm_bytes[pos]
        pos += 1
        sec_len = uleb()
        sec_end = pos + sec_len
        if sec_end > size:
            raise ValueError('Truncated WASM section')
        sections[sec_id] = sections.get(sec_id, 0) + sec_end - start
        if sec_id == 2:  # import section
            cnt = uleb()
            for _ in range(cnt):
                read_str()  # module
                read_str()  # field
                kind = wasm_bytes[pos]
                pos += 1
                if kind == 0:
                    uleb()
                    imported_funcs += 1
                elif kind == 1:  # table
                    pos += 1
                    lim = wasm_bytes[pos]
                    pos += 1
                    uleb()
                    if lim & 1:
                        uleb()
                elif kind == 2:  # memory
                    lim = wasm_bytes[pos]
                    pos += 1
                    uleb()
                    if lim & 1:
                        uleb()
                elif kind == 3:  # global
                    pos += 2
                elif kind == 4:  # tag
                    pos += 1
                    uleb()
                else:
                    raise ValueError(f'Unknown WASM import kind {kind}')
        elif sec_id == 3:  # function section
            defined_funcs = uleb()
        elif sec_id == 7:  # export section
            export_count = uleb()
            for _ in range(export_count):
                name = read_str()
                kind = wasm_bytes[pos]
                pos += 1
                idx = uleb()
                if kind == 0:
                    exports[name] = idx
        elif sec_id == 10:  # code section
            if uleb() != defined_funcs:
                raise ValueError('WASM function and code counts differ')
            for i in range(defined_funcs):
                length = uleb()
                if length < 2:
                    raise ValueError('Incomplete WASM function body')
                bodies[imported_funcs + i] = length
                pos += length
                if pos > sec_end:
                    raise ValueError('Truncated WASM function body')
            if pos != sec_end:
                raise ValueError('Unexpected trailing WASM code')
        pos = sec_end
    if defined_funcs != len(bodies):
        raise ValueError('Missing WASM function bodies')
    return dict(functions=imported_funcs + defined_funcs, exports=exports,
                exportCount=export_count, sections=sections, bodies=bodies)


def verify_wasm_symbols(wasm_bytes, symbol_map_text, expected_exports):
    """Bind the Emscripten .symbols file to the actual WASM binary export indices."""
    layout = wasm_layout(wasm_bytes)
    total_funcs, bin_exports = layout['functions'], layout['exports']
    sym_by_idx = {}
    for line in symbol_map_text.splitlines():
        if ':' not in line:
            continue
        idx_s, sym = line.split(':', 1)
        if not idx_s.isdigit():
            continue
        idx = int(idx_s)
        if idx >= total_funcs:
            raise ValueError(f'WASM symbol index {idx} out of range for binary ({total_funcs} functions)')
        sym_by_idx[idx] = sym
    by_idx_names = {}
    for name, idx in bin_exports.items():
        by_idx_names.setdefault(idx, set()).add(name)
    for name in expected_exports:
        if name not in bin_exports:
            raise ValueError(f'Missing WASM binary export: {name}')
        idx = bin_exports[name]
        mapped = sym_by_idx.get(idx)
        if mapped not in by_idx_names[idx]:
            raise ValueError(f'WASM symbol map mismatch for {name}: binary idx {idx} != map {mapped!r}')


def verify_pair(registry, desktop, wasm_dir):
    html_bytes = Path('index.html').read_bytes()
    wasm_bytes = embedded_core(html_bytes)
    for key, blob in [('binary', Path('Frame.exe').read_bytes()), ('wasm', wasm_bytes), ('shell', html_bytes)]:
        if b64encode(sha256(blob).digest()).decode() != registry[key]:
            raise ValueError('Recapture live registries for ' + key)
    for host, directory in [('desktop', desktop), ('wasm', wasm_dir)]:
        if registry['coreSourceId'] not in read(directory / 'generated/frame_core_id.hpp'):
            raise ValueError('Rebuild stale ' + host + ' link evidence')
    if (wasm_dir / 'frame_core_io_wasm.wasm').read_bytes() != wasm_bytes:
        raise ValueError('Mapped WASM differs from the shipping module')
    verify_exe_image(desktop / 'frame_native.exe', registry['coreSourceId'])
    verify_exe_image(Path('Frame.exe'), registry['coreSourceId'], html_bytes=html_bytes, wasm_bytes=wasm_bytes)


def require_orient_links(pc, web, objects, functions, exports, refs):
    """Verify shared Target/camera orientation linkage even when LTO folds the helper."""
    orient = 'frame::orientTargetWorldFrame'
    pivot = 'frame::preservePivotTranslation'
    consumer = 'frame::SceneStore::evaluatedFrame'
    abi = 'frame_wasm_target_orient'
    if (consumer not in pc or {'pure_math.cpp', 'scene_evaluation.cpp'} - objects
            or abi not in (functions & set(exports) & refs)):
        raise ValueError('Missing camera/Target orientation link evidence')
    return dict(desktop=consumer, implementation=orient, wasmExport=abi,
                orientStandalone=orient in pc, wasmOrientStandalone=orient in web,
                pivotPreserveStandalone=pivot in pc, wasmPivotPreserveStandalone=pivot in web)


def require_patch_links(pc, web, objects, functions, exports, refs):
    """Inline tier selection must reach both live camera consumers and the full compute plan."""
    caller = 'frame::SceneStore::updateSplinePatchAutoLodViews'
    # LTO can fold the refinement loop into buildRmfRibbonPlan. Require the
    # actual linked topology compiler, including its owning translation unit.
    plan = ('frame::fast_patch::compileTopology' if 'frame::fast_patch::compileTopology' in pc
            else 'frame::fast_patch::compileFastPatchTopology')
    decision = 'frame::patch_lod::select'
    abi = 'frame_wasm_fast_patch_levels_v1'
    if ({'scene_evaluation.cpp', 'rmf_ribbon_plan.cpp', 'fast_patch_topology.cpp'} - objects
            or {caller, plan, 'frame::buildRmfRibbonPlan'} - pc
            or abi not in (functions & set(exports) & refs)):
        raise ValueError('Missing portable patch detail link evidence')
    return dict(desktop=caller, implementation=decision, computePlan=plan, wasmExport=abi,
                desktopStandalone=decision in pc, wasmStandalone=decision in web)


def require_replica_links(pc, web, objects, functions, exports, refs):
    decision = 'frame::editor::validReplicaLinks'
    caller = 'frame::SceneStore::validReplicaGraph'
    entry = 'frame_wasm_replica_links_v1'
    # Both optimizers may inline the single-call solver. Require its linked
    # unit, desktop consumers and the actual WASM entry used by the editor.
    if ({'parent_edit.cpp', 'scene_hierarchy.cpp'} - objects or
            {caller, 'frame::SceneStore::isInstanceLinkValid', 'frame::SceneStore::createGeneratorWithInputs'} - pc or
            entry not in functions & set(exports) & refs):
        raise ValueError('Missing replica dependency evidence')
    return dict(implementation=decision, desktop=caller, wasmExport=entry,
                desktopStandalone=decision in pc, wasmStandalone=decision in web)


def require_patch_drag_links(pc, web, objects, functions, exports, refs):
    """Incident lists can inline. Check the retained planners, both dispatches and every export."""
    linked = functions & set(exports) & refs
    namespace = 'frame::fast_patch::'
    # Both linkers inline cadEdgeSamples. Require the two retained CAD kernels.
    edges = {namespace + name for name in ('cadEdgeKnots', 'sampleCadKnots', 'organicEdgeSamples')}
    origin = namespace + 'controlOrigin'
    begin, update = 'frame::RmfRibbonDrag::begin', 'frame::RmfRibbonDrag::update'
    # MSVC folds the two short preview wrappers into draw. Require the
    # initiating gesture, the renderer's range setup and the emitting body.
    start = 'frame::render::VisBufRenderer::beginSplinePreview'
    entry = 'frame::app::SplineDragPreview::draw'
    dispatch = 'frame::render::Dx12SplinePatchGenerator::recordPlan'
    preview = 'frame::render::Dx12SplinePatchGenerator::recordPreview'
    names = ['frame_wasm_fast_patch_jobs_v1', 'frame_wasm_spline_samples_v1', 'frame_wasm_fast_patch_controls_v1']
    if ({'fast_patch_topology.cpp', 'rmf_ribbon_plan.cpp', 'gpu_spline_patch.cpp', 'scene_evaluation.cpp',
         'visbuf_renderer.cpp', 'main.cpp'} - objects
            or {begin, update, start, entry, dispatch, origin} - pc or origin not in web
            or edges - (web & pc) or set(names) - linked):
        raise ValueError('Missing patch control link evidence')
    jobs = namespace + 'IncidentJobs::addCell'
    return dict(patchIncidence=dict(implementation=jobs, desktop=begin, renderer=start, entry=entry,
                                    dispatch=dispatch, previewStandalone=preview in pc, wasmExport=names[0],
                                    desktopStandalone=jobs in pc, wasmStandalone=jobs in web),
                patchSampling=dict(implementation=sorted(edges), desktop=update, wasmExport=names[1]),
                patchOrigin=dict(implementation=origin, wasmExport=names[2]))


def mapped_calls(native, code, unit, symbol, required):
    """Check MSVC x64 calls from specific final consumers when LTCG folds a wrapper."""
    symbols = sorted((int(at, 16), name, obj.split(':')[-1]) for at, name, obj in
                     re.findall(r'^ 0001:(\w+)\s+(\S+)\s+[\da-f]+ f\s+(\S+)', native, re.M))
    targets = {at for at, name, obj in symbols if obj == unit and name.startswith(symbol)}
    if len(targets) != 1:
        return False
    target = targets.pop()
    required = dict(required)
    for (start, name, obj), (end, _, _) in zip(symbols, symbols[1:]):
        if obj not in required or required[obj] not in name or end > len(code):
            continue
        # Section-relative E8 rel32. Only inspect the mapped caller's range.
        if any(i + 5 + struct.unpack_from('<i', code, i + 1)[0] == target
               for i in range(start, end - 4) if code[i] == 0xe8):
            required.pop(obj)
    return not required


def inlined_tangent_calls(native, code):
    return mapped_calls(native, code, 'spline_authoring.cpp.obj', '?editTangents@spline_authoring@frame@@',
                        {'main.cpp.obj': '??main@@', 'frame_ai_editing.cpp.obj': '??registerEditing@ai_detail@editor@frame@@'})


def inlined_resolver_calls(native, code):
    return mapped_calls(native, code, 'cage_resolver.cpp.obj', '?resolveCage@cage_resolver@frame@@',
                        {'spline_patch.cpp.obj': '?resolveSplineCells@frame@@YA?AV?$vector@USplineCell@frame@@'})


def require_spline_links(pc, web, objects, functions, exports, refs, *, tangent_calls=False, resolver_calls=False):
    """Require both the desktop caller and the live WASM consumer of each spline operation."""
    linked = functions & set(exports) & refs
    operations = {
        'splineSplit': ('spline_authoring::ControlInsert::split', 'spline_authoring::splitSegment', ['insert_v1']),
        'splineResolver': ('cage_resolver::resolveCage', 'cage_resolver::resolveCageCells',
                           ['resolve', 'translated_rings', 'ring_candidate']),
        'splineClassification': ('surface_builder::classifyQuad', 'surface_builder::classifySurfaceCell',
                                 ['surface_kinds']),
        'splineCopy': ('spline_authoring::planSplineCopies', 'spline_authoring::applySplineCopyOrExtrude',
                       ['extrude_v1']),
        'splineCut': ('spline_line_cut::execute', 'editor::cutSplineInView', ['line_cut']),
        'tangentEdit': ('spline_authoring::editTangents', 'spline_edit::setVertexHandles',
                        ['tangent_ends', 'set_soft']),
        'tangentCarry': ('spline_authoring::TangentCarry::apply', 'spline_edit::ControlDrag::setHandle',
                         ['carry_handles', 'transform_v1']),
        'splineBoundary': ('(anonymous namespace)::readBoundaries', 'decodeSplineBlob', ['shape_v1', 'delete_elements', 'set_sequence']),
    }
    result = {}
    for key, (decision, caller, names) in operations.items():
        decision, caller = 'frame::' + decision, 'frame::' + caller
        prefix = 'frame_wasm_cage_' if key == 'splineResolver' else 'frame_wasm_spline_'
        abi = [prefix + name for name in names]
        if key == 'splineSplit':
            proof = {caller, 'frame::editor::SplineSelectionState::click'} <= pc and decision in pc & web
        elif key == 'splineResolver' and caller not in pc:
            proof = resolver_calls and 'frame::resolveSplineCells' in pc and decision in pc and decision in web
        elif key == 'tangentCarry':
            proof = {decision, caller, 'frame::spline_edit::ControlDrag::apply'} <= pc
        elif key == 'tangentEdit' and caller not in pc:
            proof = tangent_calls and decision in pc and decision in web
        elif key == 'splineBoundary':
            proof = {decision, caller, 'frame::validSplineBoundaries'} <= pc and decision in web
        else:
            proof = {decision, caller} <= pc
        if ({'spline_authoring.cpp', 'spline_edit.cpp', 'spline_patch.cpp', 'spline_line_cut.cpp',
             'cage_resolver.cpp', 'spline_generators.cpp', 'surface_builder.cpp'} - objects or
                not proof or set(abi) - linked):
            raise ValueError('Missing linked spline operation ' + key)
        result[key] = dict(implementation=decision, desktop=caller, wasmExports=abi,
                           desktopStandalone=decision in pc, wasmStandalone=decision in web)
        if key in ('tangentEdit', 'splineResolver'):
            result[key]['desktopCallerStandalone'] = caller in pc
        if key == 'splineSplit':
            result[key]['desktopEntry'] = 'frame::editor::SplineSelectionState::click'
        if key == 'splineBoundary':
            result[key]['typedCheck'] = 'frame::validSplineBoundaries'
    return result


def require_hardware_links(pc, web, objects, functions, exports, refs):
    chooser = 'frame::parametric::chooseHardware'
    abi = {'frame_wasm_hardware_catalog_v1', 'frame_wasm_hardware_choice_v1'}
    if ('frame_parametric.cpp' not in objects or chooser not in pc & web or
            not abi <= functions & set(exports) & refs):
        raise ValueError('Missing portable hardware selection or typed table')
    return dict(symbol=chooser, wasmExports=sorted(abi))


def require_command_validation_links(native, wasm, objects, functions, exports, refs):
    abi = 'frame_wasm_command_validate_v1'
    # The two readers borrow different representations of the same arguments.
    # Verify both specializations and the real catalogue translation unit.
    host = re.search(r'^\s*\S+\s+\?\?\$validate@UJsonInput@ai_protocol@editor@frame@@@argument@editor@frame@@'
                     r'[^\n]*?URule@[^\n]*? f [^\n]*:frame_ai_bridge\.cpp\.obj\s*$', native, re.M)
    catalog = re.search(r'^\s*\S+\s+\?publicCommand@editor@frame@@[^\n]*? f [^\n]*:command_catalog\.cpp\.obj\s*$',
                        native, re.M)
    web = re.search(r'^\d+:bool frame::editor::argument::validate<\(anonymous namespace\)::ArgumentView>'
                    r'\(frame::editor::argument::Rule const&,', wasm, re.M)
    if (not host or not web or not catalog or 'command_catalog.cpp' not in objects or
            abi not in functions & set(exports) & refs):
        raise ValueError('Missing typed command validation, catalogue or live ABI')
    return dict(header='native/src/editor/command_validation.hpp', catalog='native/src/editor/command_catalog.cpp',
                desktop='JsonInput', wasm='ArgumentView', wasmExport=abi)


def require_command_links(pc, web, objects, functions, exports, refs, native):
    abi = ['frame_wasm_doc_session_batch_v1', 'frame_wasm_command_open_v1',
           'frame_wasm_command_step_v1', 'frame_wasm_command_close_v2']
    validator = 'frame::editor::BatchSymbols::validate'
    step = 'frame::editor::CommandService::step'
    # MSVC can fold validate into BatchChecks::check. Require the typed
    # binding consumer and its preflight caller in the bridge in that case.
    if validator not in pc:
        bridge = [line for line in native.splitlines()
                  if ' f ' in line and line.endswith(':frame_ai_bridge.cpp.obj')]
        if not (any(' ?check@BatchChecks@?A0x' in line and '@editor@frame@@' in line
                    and 'PEAUBatchBinding@' in line for line in bridge)
                and any(' ?preflightBatchCall@?A0x' in line and 'UBatchChecks@' in line for line in bridge)):
            raise ValueError('Missing desktop batch validator or its typed consumer')
    stale = {'frame_wasm_batch_check_v1', 'frame_wasm_atomic_commands', 'frame_wasm_batch_plan_v3',
             'frame_wasm_batch_plan_v4', 'frame_wasm_command_commit_failed_v1'}
    if ('command_service.cpp' not in objects or step not in pc or
            not set(abi) <= functions & set(exports) & refs or
            stale & set(exports)):
        raise ValueError('Missing portable command service or stale eligibility export')
    return dict(desktop=[validator if validator in pc else 'frame::editor::BatchChecks::check', step],
                validator=validator, validatorStandalone=validator in pc, wasmValidatorStandalone=validator in web,
                wasmExports=abi)


def require_curve_links(pc, web, objects, functions, exports, refs, native=''):
    impl = 'frame::anim::CurvePlot::normalizeAndTriangulate'
    abi = 'frame_wasm_curves_dependency'
    if impl not in pc:
        # LTO can retain the AnimationTrack specialization and a triangulation
        # body while folding the wrapper into the template.
        code = [line for line in native.splitlines() if ' f ' in line]
        if not (any(' ??$curvesDependency@UAnimationTrack@frame@@@anim@frame@@' in line
                    and line.endswith((':editor_ui_fields.cpp.obj', ':editor_ui_frame.cpp.obj')) for line in code)
                and any(' ??R<lambda_' in line and '??triangulate@?A0x' in line
                        and 'UCurvePoint@anim@frame@@' in line and 'UCurveTriangle@anim@frame@@' in line
                        and line.endswith(':curves_dependency.cpp.obj') for line in code)):
            raise ValueError('Missing linked curve specialization or triangulation body')
    if ('curves_dependency.cpp' not in objects
            or abi not in functions & set(exports) & refs):
        raise ValueError('Missing linked dependency plot or browser consumer')
    return dict(desktop=impl if impl in pc else 'frame::anim::curvesDependency<frame::AnimationTrack>',
                implementation=impl, desktopStandalone=impl in pc, wasmExport=abi, wasmStandalone=impl in web)


def require_crease_links(pc, web, objects, functions, exports, refs):
    impl = 'frame::polygonCreaseCos'
    consumer = 'frame::CanonicalMesh::computeCreaseNormals'
    abi = ['frame_wasm_poly_crease_cos', 'frame_wasm_poly_crease_normals']
    if ('canonical_mesh.cpp' not in objects or consumer not in pc
            or not set(abi) <= functions & set(exports) & refs):
        raise ValueError('Missing polygon crease consumers or WASM entry points')
    return dict(implementation=impl, desktop=consumer, wasmExports=abi,
                desktopStandalone=impl in pc, wasmStandalone=impl in web)


def require_radiance_links(pc, web, objects, functions, exports, refs):
    kernel = 'frame::io::(anonymous namespace)::scanlines'
    desktop = 'frame::render::MaterialSystem::loadEnvironmentImageFromMemory'
    abi = 'frame_wasm_decode_rgbe'
    # Both linkers can inline the public wrapper. Require the shared row loop in both maps.
    if ({'radiance.cpp', 'material_system.cpp'} - objects or kernel not in pc & web or
            desktop not in pc or abi not in functions & set(exports) & refs):
        raise ValueError('Missing Radiance scanlines or environment consumer')
    return dict(implementation=kernel, desktop=desktop, wasmExports=[abi])


def require_mesh_record_links(pc, objects, functions, exports, refs):
    # Both short kernels fold into the exported WASM wrappers after LTO.
    # contracts.py also traces the calls inside each wrapper and consumer.
    kernels = {'frame::io::writeStlTriangles', 'frame::uv_tools::measureUv'}
    abi = {'frame_wasm_write_stl', 'frame_wasm_uv_cell_stats', 'frame_wasm_uv_stats'}
    if ({'mesh_io.cpp', 'uv_tools.cpp', 'frame_ai_animation.cpp', 'frame_ai_tools.cpp'} - objects or
            kernels - pc or abi - (functions & set(exports) & refs)):
        raise ValueError('Missing STL or UV kernel, consumer or ABI')
    return dict(desktop=sorted(kernels), wasmExports=sorted(abi))


def require_stock_links(pc, web, objects, functions, exports, refs):
    # Require the shared audit, placement consumers and geometry in deployed code.
    pc_ops = {'frame::editor::projectStock', 'frame::stock_audit::auditStockSheet', 'frame::editor::StockLayout::audit'}
    kernels = {'frame::editor::projectBrowser', 'frame::stock_audit::(anonymous namespace)::shapeToShapeDistance', 'frame::editor::StockLayout::audit'}
    abi = {'frame_wasm_doc_session_exec_v1'}
    if ({'ungroup.cpp', 'stock_audit.cpp', 'stock_layout.cpp', 'frame_ai_views.cpp'} - objects or
            pc_ops - pc or kernels - web or abi - (functions & set(exports) & refs)):
        raise ValueError('Missing stock layout, geometry or consumer')
    return dict(desktop=sorted(pc_ops), wasmKernels=sorted(kernels), wasmExports=sorted(abi),
                desktopBatchStandalone='frame::stock_audit::auditStockBatch' in pc,
                wasmBatchStandalone='frame::stock_audit::auditStockBatch' in web)


def require_clearance_links(pc, web, objects, functions, exports, refs):
    shared = {'frame::clearance::' + name for name in
              ('nearestPrepared', 'triangleTriangleDistance', 'computeSweptClearance')}
    impl = shared | {'frame::clearance::groupParts', 'frame::clearance::normalizeDirection'}
    abi = {'frame_wasm_clearance_parts_v1', 'frame_wasm_measure_geometry_v1',
           'frame_wasm_clearance_measure_v1', 'frame_wasm_clearance_plan_v1'}
    # LTO folds the projection loop into the shared measurement. Trace its
    # source binding and require the live grouping, projection and motion kernels.
    loops = shared | {'frame::clearance::groupParts', 'frame::clearance::selectProjectionCopies',
                      'frame::clearance::projectControlBox', 'frame::clearance::planClearanceQuery'}
    if ({'clearance_kernel.cpp', 'frame_ai_views.cpp'} - objects or impl - pc or loops - web or
            abi - (functions & set(exports) & refs)):
        raise ValueError('Missing mesh clearance implementation or consumer')
    return dict(implementations=sorted(impl | loops), wasmExports=sorted(abi), wasmStandalone=sorted((impl | loops) & web),
                desktopPlanStandalone='frame::clearance::planClearanceQuery' in pc,
                wasmPlanStandalone='frame::clearance::planClearanceQuery' in web,
                desktopControlBoxStandalone='frame::clearance::projectControlBox' in pc)


def require_segment_links(pc, web, objects, functions, exports, refs):
    consumer = 'frame::AnimationTrack::evaluate'
    sampler = 'frame::anim::evalTrackAxis'
    helpers = {'frame::anim::(anonymous namespace)::solveUnitTime', 'frame::anim::evalCubicScalar'}
    kernel = 'frame::anim::evalCubicSegment'
    abi = 'frame_wasm_anim_frame_v1'
    if ({'animation.cpp', 'animation_eval.cpp'} - objects or helpers - (pc & web) or
            {consumer, kernel} - pc or {sampler, kernel} - web or abi not in functions & set(exports) & refs):
        raise ValueError('Missing animation sampler, numerical kernel or ABI')
    return dict(implementation=kernel, desktop=consumer, wasm=sampler,
                numericalKernels=sorted(helpers), wasmExport=abi,
                desktopStandalone=kernel in pc, wasmStandalone=kernel in web)


def require_curve_bounds_links(pc, web, objects, functions, exports, refs):
    impl = 'frame::anim::extendAxisValueBounds'
    consumer = 'frame::AnimationTrack::extendValueBounds'
    abi = 'frame_wasm_curves_value_bounds'
    if ({'animation.cpp', 'animation_eval.cpp'} - objects or {impl, consumer} - pc or
            abi not in functions & set(exports) & refs):
        raise ValueError('Missing curve bounds implementation or consumer')
    return dict(implementation=impl, desktop=consumer, wasmExport=abi,
                desktopStandalone=impl in pc, wasmStandalone=impl in web)


def require_zoom_links(pc, web, objects, functions, exports, refs):
    linked = functions & set(exports) & refs
    result = {}
    if {'pure_math.cpp', 'viewport_camera.cpp', 'editor_ui_windows.cpp'} - objects:
        raise ValueError('Missing viewport or UV object file')
    for key, impl, caller, abi in [
        ('uvView', 'UvView::wheel', 'ui::EditorUi::renderStandaloneToolWindow', 'uv_view'),
        ('cursorZoom', 'solveCursorZoom', 'ViewportCamera::zoomAtCursor', 'cursor_zoom'),
        ('navigationPlane', 'navigationPlaneMm', 'ViewportCamera::resolveNavigationAnchor', 'navigation_plane_v1'),
        ('chordParameter', 'projectedChordParameter', 'pickVisibleSplineWorldPoint', 'pick_chord_v1'),
        ('navigationChord', 'pickProjectedChord', 'pickVisibleSplineWorldPoint', 'pick_chord_v1'),
        ('navigationWinner', 'navigationWinner', 'ViewportCamera::resolveSceneAnchor', 'navigation_winner_v1'),
    ]:
        impl, caller = 'frame::' + impl, 'frame::' + caller
        abi = 'frame_wasm_' + abi
        # Release MSVC folds the zoom, hit and priority functions into the
        # linked camera consumers. Keep the standalone-symbol flags explicit.
        folded = key in {'uvView', 'cursorZoom', 'navigationChord', 'navigationWinner'}
        required = {caller} if folded else {impl, caller}
        if required - pc or abi not in linked:
            raise ValueError('Missing linked viewport operation ' + key)
        result[key] = dict(implementation=impl, desktop=caller, wasmExport=abi,
                           desktopStandalone=impl in pc, wasmStandalone=impl in web)
    return result


def require_project_links(pc, web, objects, functions, exports, refs):
    """Verify shared Float64 mm point projection linkage even when LTO folds helpers."""
    impl = 'frame::projectPointMm'
    cam_method = 'frame::ViewportCamera::projectWorldMmToScreen'
    consumer = 'frame::editor::ai_detail::registerViewAndDiagnostics'
    abi = 'frame_wasm_doc_session_exec_v1'
    if ({'pure_math.cpp', 'viewport_camera.cpp', 'frame_ai_views.cpp'} - objects
            or consumer not in pc or impl not in web
            or abi not in (functions & set(exports) & refs)):
        raise ValueError('Missing portable point projection link evidence')
    return dict(desktop=consumer, implementation=impl, wasmExport=abi,
                projectStandalone=impl in pc, camMethodStandalone=cam_method in pc,
                wasmProjectStandalone=impl in web)


def require_rescale_links(pc, web, objects, functions, exports, refs):
    """Verify shared portable C++23 Rescale planner linkage across Desktop and WASM."""
    impl = 'frame::editor::planRescale'
    consumer = 'frame::SceneStore::rescaleSelectedOrScene'
    abi = 'frame_wasm_plan_rescale_v1'
    if ({'rescale.cpp', 'scene_hierarchy.cpp'} - objects
            or (impl not in pc and consumer not in pc)
            or abi not in (functions & set(exports) & refs)):
        raise ValueError('Missing portable rescale link evidence')
    return dict(desktop=consumer, implementation=impl, wasmExport=abi,
                rescaleStandalone=impl in pc, wasmRescaleStandalone=impl in web)


def require_expression_links(pc, web, objects, functions, exports, refs):
    impl, abi = 'frame::parseFiniteExpression', 'frame_wasm_eval_expr'
    if ({'pure_math.cpp', 'editor_ui_frame.cpp'} - objects
            or impl not in pc or abi not in (functions & set(exports) & refs)):
        raise ValueError('Missing portable numeric expression link evidence')
    return dict(desktop=impl, implementation=impl, wasmExport=abi, wasmStandalone=impl in web)


def require_solo_links(pc, web, objects, functions, exports, refs):
    """Verify portable SoloState and dynamic Solo visibility projection across Desktop and WASM."""
    impls = ('frame::editor::solo::SoloState::set', 'frame::editor::solo::projectSoloVisibility')
    callers = ('frame::SceneStore::setSolo', 'frame::SceneStore::displayRows')
    abis = ('frame_wasm_solo_v1', 'frame_wasm_solo_visibility_v1')
    needed_objs = {'solo_edit.cpp', 'scene_store.cpp', 'scene_instances.cpp', 'frame_ai_views.cpp'}
    linked = functions & set(exports) & refs
    if (needed_objs - objects
            or (impls[0] not in pc and callers[0] not in pc)
            or (impls[1] not in pc and callers[1] not in pc)
            or not set(abis) <= linked
            or 'frame_wasm_visibility_v1' in set(exports)):
        raise ValueError('Missing portable Solo link evidence')
    return dict(desktop=list(impls), callers=list(callers), wasmExports=list(abis),
                desktopStandalone=[s in pc for s in impls], wasmStandalone=[s in web for s in impls])


def require_delete_links(pc, web, objects, functions, exports, refs):
    """Verify portable iterative post-order delete planner and focus recovery across Desktop and WASM."""
    impl = 'frame::editor::del::planDelete'
    caller = 'frame::SceneStore::deleteEntitiesWithUndo'
    abi = 'frame_wasm_plan_delete_v1'
    needed_objs = {'delete_edit.cpp', 'scene_hierarchy.cpp', 'frame_ai_tools.cpp'}
    linked = functions & set(exports) & refs
    if (needed_objs - objects
            or (impl not in pc and caller not in pc)
            or abi not in linked):
        raise ValueError('Missing portable delete plan link evidence')
    return dict(desktop=impl, caller=caller, wasmExport=abi,
                desktopStandalone=impl in pc, wasmStandalone=impl in web)


def require_affine_inverse_links(pc, web, objects, functions, exports, refs):
    """Verify balanced Float64 affine inverse linkage across Desktop and WASM."""
    impl = 'frame::Mat4d::tryInverseAffine'
    abi = 'frame_wasm_inverse_affine_v1'
    if ({'transform_edit.cpp', 'position.cpp'} - objects
            or impl not in pc or impl not in web
            or abi not in (functions & set(exports) & refs)):
        raise ValueError('Missing portable affine inverse link evidence')
    return dict(desktop=impl, implementation=impl, wasmExport=abi,
                desktopStandalone=impl in pc, wasmStandalone=impl in web)


def require_transform_edit_links(pc, web, objects, functions, exports, refs):
    """Verify portable C++23 affine math, deltas, live batch, autoPivot and FTB\\x01 history across Desktop and WASM."""
    impls = ('frame::editor::transform::computeCoordPose',
             'frame::editor::transform::buildNumericDelta',
             'frame::editor::transform::buildTransformApplyDelta',
             'frame::editor::transform::planObjectDelta',
             'frame::editor::transform::planLiveBatch',
             'frame::editor::transform::planAutoPivot',
             'frame::editor::transform::planTransformBatch',
             'frame::editor::transform::resolveTransformEdit')
    abis = ('frame_wasm_rigid_frame_v1',
            'frame_wasm_euler_xyz_v1',
            'frame_wasm_axis_rotation_v1', 'frame_wasm_matrix_product_v1',
                'frame_wasm_transform_point_v1', 'frame_wasm_vector_v1',
                'frame_wasm_dot_v1', 'frame_wasm_determinant_v1',
                'frame_wasm_values_equal_v1',
            'frame_wasm_roundoff_tolerance_v1',
            'frame_wasm_min_scale_size_v1',
            'frame_wasm_coord_pose_v1',
            'frame_wasm_transform_delta_v1',
            'frame_wasm_apply_object_delta_v1',
            'frame_wasm_doc_session_exec_v1',
            'frame_wasm_auto_pivot_v1',
            'frame_wasm_transform_plan_v1',
            'frame_wasm_transform_replay_v1')
    needed_objs = {'transform_edit.cpp', 'frame_ai_editing.cpp', 'editor_ui_fields.cpp',
                   'scene_hierarchy.cpp', 'scene_history.cpp'}
    if (needed_objs - objects
            or not set(impls) <= pc
            or not set(abis) <= (functions & set(exports) & refs)
            or 'frame_wasm_plan_live_batch_v1' in set(exports)):
        raise ValueError('Missing portable transform edit link evidence')
    return dict(desktop=impls[0], implementation=impls[0],
                desktopOperations=list(impls), wasmExports=list(abis),
                wasmPlanStandalone='frame::editor::transform::planTransformBatch' in web,
                wasmReplayStandalone='frame::editor::transform::resolveTransformEdit' in web,
                wasmLiveBatchStandalone='frame::editor::transform::planLiveBatch' in web)


def require_property_links(pc, web, objects, functions, exports, refs):
    """Verify portable C++23 object property planning, paint, and typed replay across Desktop and WASM."""
    impls = ('frame::editor::property::planPropertyEdits',
             'frame::editor::property::resolvePropertyEdit',
             'frame::editor::property::finishPropertyPaint')
    abis = ('frame_wasm_property_plan_v1',
            'frame_wasm_property_replay_v1')
    if ({'property_edit.cpp', 'scene_properties.cpp', 'scene_history.cpp'} - objects
            or not set(impls) <= pc
            or not set(abis) <= (functions & set(exports) & refs)):
        raise ValueError('Missing portable object property link evidence')
    return dict(desktop=impls[0], implementation=impls[0],
                desktopOperations=list(impls), wasmExports=list(abis),
                wasmPlanStandalone='frame::editor::property::planPropertyEdits' in web,
                wasmReplayStandalone='frame::editor::property::resolvePropertyEdit' in web)


def require_numeric_scrub_links(pc, web, objects, functions, exports, refs):
    """Verify typed input, keyboard and wheel steps, and scrubbing on both hosts."""
    impls = ('frame::editor::advanceNumericScrub', 'frame::editor::numericStepFor', 'frame::editor::numericEdit')
    abis = ('frame_wasm_numeric_scrub_step_v2', 'frame_wasm_numeric_step_v1', 'frame_wasm_numeric_edit_v1')
    if ({'numeric_scrub.cpp', 'editor_ui_frame.cpp'} - objects or not set(impls) <= pc
            or not set(abis) <= (functions & set(exports) & refs)):
        raise ValueError('Missing portable numeric input link evidence')
    return dict(desktop=impls[0], implementation=impls[0], wasmExport=abis[0],
                desktopOperations=list(impls), wasmExports=list(abis),
                scrubStandalone=impls[0] in pc, wasmScrubStandalone=impls[0] in web)


def require_creation_links(pc, web, objects, functions, exports, refs):
    """Verify portable C++23 creation catalog, parameter validation, placement and input admission."""
    impls = ('frame::editor::creation::validateAndNormalizeParams',
             'frame::editor::creation::planCreationPlacement',
             'frame::editor::creation::validateCreateInputs',
             'frame::editor::creation::resolveCreateName')
    abis = ('frame_wasm_creation_catalog_v1',
            'frame_wasm_plan_creation_placement_v1',
            'frame_wasm_doc_session_exec_v1')
    needed_objs = {'creation_edit.cpp', 'scene_creation.cpp', 'frame_ai_tools.cpp'}
    linked = functions & set(exports) & refs
    if (needed_objs - objects
            or not set(impls) <= pc
            or not set(abis) <= linked):
        raise ValueError('Missing portable creation edit link evidence')
    return dict(desktop=impls[0], implementation=impls[0],
                desktopOperations=list(impls), wasmExports=list(abis),
                wasmValidateStandalone='frame::editor::creation::validateAndNormalizeParams' in web,
                wasmPlacementStandalone='frame::editor::creation::planCreationPlacement' in web)


def require_copy_links(pc, web, objects, functions, exports, refs):
    """Verify portable C++23 clipboard capture, duplicate, Browser copy drop, and paste planner linkage."""
    impls = ('frame::editor::copy::planClipboardCapture',
             'frame::editor::copy::planDuplicate',
             'frame::editor::copy::planCopyDrop',
             'frame::editor::copy::planPaste')
    abis = ('frame_wasm_clipboard_capture_v1',
            'frame_wasm_copy_plan_v1',
            'frame_wasm_paste_plan_v1')
    needed_objs = {'copy_edit.cpp', 'scene_store.cpp', 'scene_hierarchy.cpp'}
    linked = functions & set(exports) & refs
    if (needed_objs - objects
            or not set(impls) <= pc
            or not set(abis) <= linked):
        raise ValueError('Missing portable copy/paste/duplicate link evidence')
    return dict(desktop=impls[0], implementation=impls[0],
                desktopOperations=list(impls), wasmExports=list(abis),
                wasmCaptureStandalone='frame::editor::copy::planClipboardCapture' in web,
                wasmPasteStandalone='frame::editor::copy::planPaste' in web)


def require_convert_links(pc, web, objects, functions, exports, refs):
    """Verify portable C++23 convert/connect planner and localOrigin bake linkage."""
    impls = ('frame::editor::convert::planConsumedCleanup',
             'frame::editor::convert::planConvert',
             'frame::editor::convert::planConnect',
             'frame::editor::convert::bakeLocalOriginFrame')
    abis = ('frame_wasm_plan_convert_v1',
            'frame_wasm_plan_connect_v1',
            'frame_wasm_bake_local_origin_v1')
    needed_objs = {'convert_edit.cpp', 'scene_hierarchy.cpp', 'frame_ai_tools.cpp'}
    linked = functions & set(exports) & refs
    if (needed_objs - objects
            or not set(impls) <= pc
            or not set(abis) <= linked):
        raise ValueError('Missing portable convert/connect link evidence')
    return dict(desktop=impls[1], implementation=impls[1],
                desktopOperations=list(impls), wasmExports=list(abis),
                wasmConvertStandalone='frame::editor::convert::planConvert' in web,
                wasmConnectStandalone='frame::editor::convert::planConnect' in web,
                wasmOriginStandalone='frame::editor::convert::bakeLocalOriginFrame' in web)


def require_fields_links(pc, web, objects, functions, exports, refs):
    """Verify shared portable C++23 fields contract linkage across Desktop and WASM."""
    abis = ('frame_wasm_field_validate_text_v1',
            'frame_wasm_doc_session_exec_v1',
            'frame_wasm_field_native_options_v2',
            'frame_wasm_field_validate_number_v1')
    consumer = 'frame::editor::ai_detail::registerCollaborationAndData'
    checker = 'frame::editor::creation::validateAndNormalizeParams'
    if ({'fields_contract.cpp', 'frame_ai_collaboration.cpp', 'creation_edit.cpp'} - objects
            or checker not in pc
            or consumer not in pc
            or not set(abis) <= (functions & set(exports) & refs)):
        raise ValueError('Missing portable fields contract link evidence')
    return dict(desktop=consumer,
                wasmExports=list(abis),
                parameterConsumer=checker,
                classifyStandalone='frame::editor::fields::classifyField' in pc,
                batchStandalone='frame::editor::fields::validateWriteBatch' in pc,
                nameStandalone='frame::editor::fields::validateNativeNameUtf8' in pc,
                wasmBatchStandalone='frame::editor::fields::validateWriteBatch' in web)


def require_ledger_links(pc, web, objects, functions, exports, refs):
    """The document decision can be inlined into Hash, editing and the WASM loop."""
    owner = 'frame::author_rules::ReservationLedger::admit'
    caller = 'frame::editor::author::preflightAuthorLedger'
    abi = 'frame_wasm_author_ledger'
    if ({'pure_math.cpp', 'author_contract.cpp', 'frame_ai_collaboration.cpp', 'hash_codec.cpp'} - objects
            or caller not in pc or abi not in (functions & set(exports) & refs)):
        raise ValueError('Missing portable author ledger link evidence')
    return dict(implementation=owner, desktop=caller, wasmExports=[abi],
                desktopStandalone=owner in pc, wasmStandalone=owner in web)


def require_projection(sources, label, header, namespace):
    from frame_value import value_wire

    emitted = value_wire(sources['native/src/' + header], namespace)
    binding = f'    // generated {label}\n{emitted}\n    // end {label}'
    if sources['index.html'].count(binding) != 1:
        raise ValueError(f'Rebuild the {label} projection')
    return sha256(emitted.encode()).hexdigest()


def require_value_wire(sources, pc, web, objects, functions, exports, refs):
    codecs = {'frame::hash::encodeValues', 'frame::hash::decodeFrameValue'}
    abis = ('frame_wasm_fv_encode_v1', 'frame_wasm_fv_decode_v1', 'frame_wasm_fv_strings_v1')
    linked = functions & set(exports) & refs
    if 'frame_value.cpp' not in objects or not codecs <= pc & web or not set(abis) <= linked:
        raise ValueError('Missing native or WASM FrameValue codec')
    if '// generated FrameValue wire' in sources['index.html']:
        raise ValueError('Retired JS FrameValue wire projection returned in index.html')
    return dict(symbols=sorted(codecs), wasmExports=list(abis),
                desktopStandalone='frame::hash::encodeFrameValue' in pc,
                wasmStandalone='frame::hash::encodeValues' in web)


def require_u14a_codec_links(pc, web, objects, functions, exports, refs):
    """Verify shared C++23 plant foliage, Wavefront MTL and binary PLY/VTK writers across Desktop and WASM."""
    needed_objs = {'procedural_plants.cpp', 'mesh_io.cpp', 'extra_io.cpp'}
    abis = ('frame_wasm_plant_foliage_shapes_v1',
            'frame_wasm_plant_garden_png_v1',
            'frame_wasm_obj_materials',
            'frame_wasm_write_indexed_mesh_v1')
    linked = functions & set(exports) & refs
    if (needed_objs - objects or not set(abis) <= linked):
        raise ValueError('Missing U14a plant foliage / MTL / PLY-VTK codec link evidence')
    return dict(wasmExports=list(abis),
                desktopMtl='frame::io::ObjMaterials::read' in pc,
                wasmMtl='frame::io::ObjMaterials::read' in web,
                desktopIndexed='frame::io::writeIndexedMeshVertices' in pc,
                wasmIndexed='frame::io::writeIndexedMeshVertices' in web)


def require_author_links(pc, web, objects, functions, exports, refs):
    """Verify shared portable C++23 AuthorData contract linkage across Desktop and WASM."""
    abis = ('frame_wasm_author_validate_v1',
            'frame_wasm_author_transform_v1',
            'frame_wasm_doc_session_exec_v1',
            'frame_wasm_author_reference_status_v1')
    consumer = 'frame::editor::ai_detail::registerCollaborationAndData'
    if ({'author_contract.cpp', 'frame_value.cpp', 'frame_ai_collaboration.cpp'} - objects
            or consumer not in pc
            or 'frame_wasm_author_plan_replace_v1' in set(exports)
            or not set(abis) <= (functions & set(exports) & refs)):
        raise ValueError('Missing portable authorData contract link evidence')
    return dict(desktop=consumer,
                wasmExports=list(abis),
                planStandalone='frame::editor::author::planAuthorReplace' in pc,
                remapStandalone='frame::editor::author::remapStoredAuthorEnvelope' in pc,
                validateStandalone='frame::editor::author::validateAuthorEnvelope' in pc,
                wasmPlanStandalone='frame::editor::author::planAuthorReplace' in web,
                referenceStandalone='frame::editor::author::classifyReferenceStatus' in pc,
                wasmReferenceStandalone='frame::editor::author::classifyReferenceStatus' in web)


def author_merge_calls(native, code):
    # validate, remap and order inside the linked merge consumer after LTCG.
    return all(mapped_calls(native, code, 'author_contract.cpp.obj', '?' + fn + '@author@editor@frame@@',
                            {'scene_store.cpp.obj': '?prepare@AuthorTransfer@frame@@'})
               for fn in ('validateAuthorJsonValue', 'remapAuthorRefsArray', 'orderAuthorRecordFields'))


def require_transfer_links(pc, web, objects, functions, exports, refs, *, merge_helper=False):
    """Check desktop decisions plus exported, referenced WASM adapters after LTO."""
    # Report folded wrappers with the exact surviving consumer or template.
    scanner = 'frame::doc::references' if 'frame::doc::references' in pc else 'frame::doc::referencesIn'
    folded_guards = {
        'historyCut': {'frame::SceneStore::beginTransfer', 'frame::SceneStore::enforceHistoryBudget'},
        'docSearch': {'frame::editor::ai_detail::registerViewAndDiagnostics::bind<u32>', 'frame::SceneDocStore::text', 'frame::hash::utf16Units'},
        'docRefs': {'frame::doc::referencesIn'},
        'docEdit': {'frame::hash::utf16Units', 'frame::SceneDocStore::setText'},
        'docStatus': {scanner, 'frame::SceneDocStore::utf16CodeUnitCount'},
        'docAppend': {'frame::hash::validSceneDocumentation', 'frame::SceneDocStore::utf16CodeUnitCount'},
    }
    decisions = {
        'docSearch': ('frame::doc::search', 'frame::editor::ai_detail::registerViewAndDiagnostics',
                      'frame_wasm_doc_v1', 'documentation.cpp'),
        'docEdit': ('frame::doc::replacement', 'frame::editor::ai_detail::registerViewAndDiagnostics',
                    'frame_wasm_doc_v1', 'documentation.cpp'),
        'docRefs': ('frame::doc::references', 'frame::editor::ai_detail::registerViewAndDiagnostics',
                    'frame_wasm_doc_v1', 'documentation.cpp'),
        'historyCut': ('frame::editor::historyCut', 'frame::SceneStore::enforceHistoryBudget',
                       'frame_wasm_doc_session_history_v1', 'command_service.cpp'),
        'docStatus': ('frame::doc::referenceStatus', 'frame::editor::ai_detail::registerViewAndDiagnostics',
                      'frame_wasm_doc_session_exec_v1', 'documentation.cpp'),
        'docAppend': ('frame::doc::admission', 'frame::hash::importHashToScene',
                      'frame_wasm_doc_v1', 'documentation.cpp'),
        'scopedRefs': ('frame::editor::author::remapAuthorRefsArray', 'frame::io::FileInstanceManager::localizeFileInstance',
                       'frame_wasm_author_transform_v1', 'file_instance.cpp'),
        # Both linkers inline the pivot wrapper. Require the checked inverse on
        # both targets, the placement consumer and its dedicated Web adapter.
        'instanceLocal': ('frame::Mat4d::tryInverseAffine', 'frame::SceneStore::bakeGeneratorToEntities',
                          'frame_wasm_instance_local_v1', 'scene_hierarchy.cpp'),
        'instanceBinding': ('frame::editor::instanceTarget', 'frame::SceneStore::replayHistory',
                            'frame_wasm_write_instance_v1', 'parent_edit.cpp'),
        'instanceSource': ('frame::InstanceParams::applySource', 'frame::editor::registerCanonicalFrameAiCommands',
                           'frame_wasm_instance_source_v1', 'scene_instances.cpp'),
        'authorMerge': ('frame::editor::author::mergeAuthorEnvelopes', 'frame::AuthorTransfer::prepare',
                        'frame_wasm_author_transform_v1', 'author_contract.cpp'),
        'authorClosure': ('frame::editor::author::AuthorClosure::follow', 'frame::editor::author::AuthorClosure::include',
                          'frame_wasm_author_transform_v1', 'author_contract.cpp'),
        # Both single-line wrappers inline into the desktop consumer. Require the
        # actual linked algorithm for browser drop and its distinct ABI.
        'browserDrop': ('frame::editor::planDrop', 'frame::SceneStore::reparentOrReorderRootsWithUndo',
                        'frame_wasm_move_rows_v1', 'ungroup.cpp'),
    }
    linked = functions & set(exports) & refs
    if 'frame_wasm_doc_status_v1' in set(exports):
        raise ValueError('Retired frame_wasm_doc_status_v1 export must not remain')
    proof = {}
    for key, (fn, consumer, abi, obj) in decisions.items():
        folded = key == 'authorMerge' and fn not in pc and merge_helper
        if folded:
            for helper in ('remapAuthorRefsArray', 'orderAuthorRecordFields'):
                if 'frame::editor::author::' + helper not in pc & web:
                    raise ValueError('Missing author merge component ' + helper)
        support = folded_guards.get(key) if fn not in pc else None
        if (obj not in objects or consumer not in pc or abi not in linked or
                (fn not in pc and not folded and not (support and support <= pc))):
            raise ValueError('Missing final transfer link for ' + key)
        proof[key] = dict(desktop=fn + ('::<validation, remap and order>' if folded else ''), caller=consumer,
                          wasmExport=abi, wasmStandalone=fn in web)
        if key in folded_guards:
            proof[key].update(desktopStandalone=fn in pc, supportingSymbols=sorted(support or ()))
    if not proof['docRefs']['wasmStandalone']:
        raise ValueError('Missing document parser shared by Web inspection and Merge')
    if not proof['instanceLocal']['wasmStandalone']:
        raise ValueError('Missing checked affine inverse in the Web module')
    return proof


def require_component_selection_links(pc, web, objects, functions, exports, refs):
    """Verify portable C++23 component selection, mode switching and viewport/gizmo FSM linkage."""
    desktop_syms = ('frame::editor::comp_sel::validateSplineSelectionBatch',
                    'frame::editor::comp_sel::traverseSplineConnected')
    abis = ('frame_wasm_doc_session_exec_v1',
            'frame_wasm_comp_mode_switch_v1',
            'frame_wasm_comp_set_op_v1',
            'frame_wasm_viewport_sel_policy_v1')
    needed_objs = {'component_selection.cpp', 'frame_ai_tools.cpp', 'frame_ai_editing.cpp'}
    linked = functions & set(exports) & refs
    if (needed_objs - objects
            or not set(desktop_syms) <= pc
            or not set(abis) <= linked):
        raise ValueError('Missing portable component selection / viewport FSM link evidence')
    return dict(desktop=desktop_syms[0], implementation=desktop_syms[0],
                desktopOperations=list(desktop_syms), wasmExports=list(abis),
                wasmValidateStandalone='frame::editor::comp_sel::validateSplineSelectionBatch' in web,
                wasmLoopStandalone='frame::editor::comp_sel::walkSplineLoop' in web,
                wasmConnectedStandalone='frame::editor::comp_sel::traverseSplineConnected' in web)


def require_material_edit_links(pc, web, objects, functions, exports, refs):
    """Verify portable C++23 material validation, shelf, patch surfaces, appearance and normal-map settings linkage."""
    # MSVC LTCG folds single-caller resolveNormalMapSettings into generateDerivedNormalMapRgba8.
    desktop_syms = ('frame::editor::material::validateCreate',
                    'frame::editor::material::planAndApplyTextureEdit',
                    'frame::editor::material::diagnoseMaterials',
                    'frame::editor::material::buildAppearanceReport',
                    'frame::normal_map::analyzeQuantileRange',
                    'frame::normal_map::generateDerivedNormalMapRgba8')
    abis = ('frame_wasm_material_validate_v1',
            'frame_wasm_material_tags_plan_v1',
            'frame_wasm_material_shelf_plan_v1',
            'frame_wasm_material_select_v1',
            'frame_wasm_material_shortcut_v1',
            'frame_wasm_material_insert_v1',
            'frame_wasm_doc_session_exec_v1',
            'frame_wasm_normal_map_settings_v1')
    needed_objs = {'material_edit.cpp', 'normal_map_kernel.cpp', 'scene_properties.cpp',
                   'frame_ai_materials.cpp', 'frame_ai_views.cpp', 'command_bus.cpp'}
    linked = functions & set(exports) & refs
    if (needed_objs - objects
            or not set(desktop_syms) <= pc
            or not set(abis) <= linked
            or {'frame_wasm_material_texture', 'frame_wasm_material_aliases'} & set(exports)):
        raise ValueError('Missing portable material / appearance / normal-map link evidence')
    return dict(desktop=desktop_syms[0], implementation=desktop_syms[0],
                desktopOperations=list(desktop_syms), wasmExports=list(abis),
                wasmDiagnoseStandalone='frame::editor::material::diagnoseMaterials' in web,
                wasmAppearanceStandalone='frame::editor::material::buildAppearanceReport' in web,
                wasmNormalMapStandalone='frame::normal_map::resolveNormalMapSettings' in web,
                desktopResolveSettingsStandalone='frame::normal_map::resolveNormalMapSettings' in pc)


def require_uv_edit_links(pc, web, objects, functions, exports, refs):
    """Verify the active UV edit, projection and template routes."""
    # MSVC LTCG folds single-caller validateTemplateOptions into registerAnimationAndUv while retaining parseCssColorRgba8.
    desktop_syms = ('frame::editor::uv::parseUnwrapRequest',
                    'frame::editor::uv::validateTransformRequest',
                    'frame::editor::uv::parseCssColorRgba8')
    abis = ('frame_wasm_uv_patch', 'frame_wasm_doc_session_exec_v1', 'frame_wasm_uv_unwrap', 'frame_wasm_uv_transform', 'frame_wasm_uv_template')
    needed_objs = {'uv_edit.cpp', 'uv_tools.cpp', 'frame_ai_animation.cpp'}
    linked = functions & set(exports) & refs
    if (needed_objs - objects
            or not set(desktop_syms) <= pc
            or not set(abis) <= linked):
        raise ValueError('Missing portable UV planning / CSS color link evidence')
    return dict(desktop=desktop_syms[0], implementation=desktop_syms[0],
                desktopOperations=list(desktop_syms), wasmExports=list(abis),
                desktopPatchStandalone='frame::editor::uv::patchLoopChange' in pc,
                desktopProjectionStandalone='frame::uv_tools::projectUvFaces' in pc,
                desktopTransformStandalone='frame::editor::uv::TransformPlan::applyFaces' in pc,
                wasmTemplateStandalone='frame::editor::uv::validateTemplateOptions' in web,
                wasmCssColorStandalone='frame::editor::uv::parseCssColorRgba8' in web,
                desktopTemplateStandalone='frame::editor::uv::validateTemplateOptions' in pc)


def require_spline_ops_links(pc, web, objects, functions, exports, refs):
    """Verify portable C++23 spline editing plans, extrude, outline inner rings and patch remap linkage."""
    # The tangent planner can inline on Windows. Require the shared mutation
    # on both targets and the surviving planner in the browser build.
    desktop_syms = ('frame::editor::spline_ops::planSplineBevel',
                    'frame::editor::spline_ops::planSplineOutline',
                    'frame::editor::spline_ops::planSplineDelete',
                    'frame::editor::spline_ops::planSplineLineCut',
                    'frame::editor::spline_ops::planSplineBorder',
                    'frame::spline_authoring::editTangents',
                    'frame::spline_outline_cage::applySplineOutline',
                    'frame::spline_authoring::applySplineCopyOrExtrude')
    wasm_syms = ('frame::editor::spline_ops::planMaterialRemapRanges',
                 'frame::editor::spline_ops::planSplineTangents', 'frame::spline_authoring::editTangents',
                 'frame::spline_outline_cage::prepareSplineOutline', 'frame::spline_outline_cage::applySplineOutline')
    abis = ('frame_wasm_spline_edit_plan_v1',
            'frame_wasm_spline_extrude_v1', 'frame_wasm_spline_outline_prepare',
                   'frame_wasm_spline_outline_apply', 'frame_wasm_spline_outline_free',
            'frame_wasm_patch_remap_v1')
    needed_objs = {'spline_ops_edit.cpp', 'spline_outline_cage.cpp', 'spline_authoring.cpp', 'frame_ai_editing.cpp'}
    linked = functions & set(exports) & refs
    if (needed_objs - objects
            or not set(desktop_syms) <= pc
            or not set(wasm_syms) <= web
            or not set(abis) <= linked):
        raise ValueError('Missing portable spline ops / extrude / outline / patch remap link evidence')
    return dict(desktop=desktop_syms[0], implementation='frame::editor::spline_ops::planSplineDelete',
                desktopOperations=list(desktop_syms), wasmExports=list(abis),
                desktopTangentsStandalone='frame::editor::spline_ops::planSplineTangents' in pc,
                desktopBorderStandalone='frame::editor::spline_ops::planSplineBorder' in pc,
                desktopInnerRingStandalone='frame::spline_outline_cage::connectOutlineInnerRings' in pc,
                wasmBevelStandalone='frame::editor::spline_ops::planSplineBevel' in web,
                wasmOutlineStandalone='frame::editor::spline_ops::planSplineOutline' in web,
                wasmLineCutStandalone='frame::editor::spline_ops::planSplineLineCut' in web,
                wasmTangentsStandalone='frame::editor::spline_ops::planSplineTangents' in web,
                wasmRemapStandalone='frame::editor::spline_ops::planMaterialRemapRanges' in web)


def require_mesh_ops_links(pc, web, objects, functions, exports, refs):
    """Verify portable C++23 mesh edit planning, replace validation and face mask remap linkage."""
    # MSVC LTCG and Emscripten -O3 LTO fold single-caller validateMeshReplace and
    # remapFaceBitsetMask into their dispatchers; require surviving planMeshEdit /
    # parseEdgeKey symbols, contributing C++ objects, and the typed binary WASM export.
    desktop_syms = ('frame::editor::mesh_ops::planMeshEdit',
                    'frame::editor::mesh_ops::parseEdgeKey')
    wasm_syms = ('frame::editor::mesh_ops::parseEdgeKey',)
    abis = ('frame_wasm_mesh_edit_plan_v1',)
    needed_objs = {'mesh_ops_edit.cpp', 'frame_ai_editing.cpp', 'scene_properties.cpp'}
    linked = functions & set(exports) & refs
    if (needed_objs - objects
            or not set(desktop_syms) <= pc
            or not set(wasm_syms) <= web
            or not set(abis) <= linked):
        raise ValueError('Missing portable mesh ops / replace / mask remap link evidence')
    return dict(desktop=desktop_syms[0], implementation='frame::editor::mesh_ops::planMeshEdit',
                desktopOperations=list(desktop_syms), wasmExports=list(abis),
                desktopReplaceStandalone='frame::editor::mesh_ops::validateMeshReplace' in pc,
                desktopRemapStandalone='frame::editor::mesh_ops::remapFaceBitsetMask' in pc,
                wasmPlanStandalone='frame::editor::mesh_ops::planMeshEdit' in web,
                wasmReplaceStandalone='frame::editor::mesh_ops::validateMeshReplace' in web,
                wasmRemapStandalone='frame::editor::mesh_ops::remapFaceBitsetMask' in web)


def require_anim_edit_links(pc, web, objects, functions, exports, refs):
    """Verify portable C++23 animation, timeline, Curves view and timed-graph linkage across Desktop and WASM."""
    # Single-caller helpers may inline under MSVC LTCG / Emscripten -O3 LTO; require
    # contributing C++ objects, surviving core/consumer symbols on both targets, and all U6a animation exports.
    desktop_syms = ('frame::editor::anim_edit::planKeyEdit',
                    'frame::editor::anim_edit::evaluateTimedGraph',
                    'frame::editor::anim_edit::applyPsrToLocalMm',
                    'frame::editor::anim_edit::editSpatialTangent')
    wasm_syms = ('frame::editor::anim_edit::evaluateTimedGraph',
                 'frame::editor::anim_edit::applyPsrToLocalMm',
                 'frame::editor::anim_edit::editSpatialTangent')
    abis = ('frame_wasm_anim_plan_key_v1',
            'frame_wasm_anim_timeline_v1',
            'frame_wasm_anim_frame_v1',
            'frame_wasm_anim_timed_graph_v1',
            'frame_wasm_curves_fit',
            'frame_wasm_curves_grid',
            'frame_wasm_curves_motion',
            'frame_wasm_curves_view_v1')
    needed_objs = {'animation_edit.cpp', 'animation.cpp', 'frame_ai_animation.cpp', 'editor_ui_fields.cpp'}
    linked = functions & set(exports) & refs
    if (needed_objs - objects
            or not set(desktop_syms) <= pc
            or not set(wasm_syms) <= web
            or not set(abis) <= linked):
        raise ValueError('Missing portable animation / timeline / Curves / timed-graph link evidence')
    return dict(desktop=desktop_syms[0], implementation='frame::editor::anim_edit::evaluateTimedGraph',
                desktopOperations=list(desktop_syms), wasmExports=list(abis),
                desktopSeekStandalone='frame::editor::anim_edit::planSeek' in pc,
                desktopCurvesStandalone='frame::editor::anim_edit::planCurvesView' in pc,
                wasmPlanKeyStandalone='frame::editor::anim_edit::planKeyEdit' in web,
                wasmApplyPsrStandalone='frame::editor::anim_edit::applyPsrToLocalMm' in web,
                wasmTimedGraphStandalone='frame::editor::anim_edit::evaluateTimedGraph' in web)


def require_morph_links(pc, web, objects, functions, exports, refs):
    """Verify portable C++23 Morph planning, pose track sync and skeleton track planning linkage."""
    shared_syms = ('frame::editor::morph_edit::prepareKeyEdit',)
    desktop_syms = (*shared_syms, 'frame::editor::morph_edit::planSkeletonImportTracks')
    abis = ('frame_wasm_morph_plan_v1',
            'frame_wasm_morph_pose_tracks',
            'frame_wasm_morph_evaluate',
            'frame_wasm_morph_inverse',
            'frame_wasm_morph_sync_tracks_v1',
            'frame_wasm_morph_skeleton_plan_v1')
    needed_objs = {'morph_edit.cpp', 'morph_math.cpp', 'morph_physics.cpp', 'frame_ai_materials.cpp', 'gltf_io.cpp'}
    linked = functions & set(exports) & refs
    if (needed_objs - objects
            or not set(desktop_syms) <= pc
            or not set(shared_syms) <= web
            or not set(abis) <= linked):
        raise ValueError('Missing portable Morph edit / pose sync / skeleton track link evidence')
    return dict(desktop=desktop_syms[0], implementation=shared_syms[0],
                desktopOperations=list(desktop_syms), wasmExports=list(abis),
                desktopPlanStandalone='frame::editor::morph_edit::planMorphEdit' in pc,
                desktopSyncStandalone='frame::editor::morph_edit::syncMorphPoseTracks' in pc,
                wasmPlanStandalone='frame::editor::morph_edit::planMorphEdit' in web,
                wasmSyncStandalone='frame::editor::morph_edit::syncMorphPoseTracks' in web,
                wasmSkeletonStandalone='frame::editor::morph_edit::planSkeletonImportTracks' in web)


def require_physics_links(pc, web, objects, functions, exports, refs):
    """Verify portable C++23 spline physics config, mass, topology and step planning linkage."""
    desktop_syms = ('frame::editor::physics_edit::planPhysicsConfigure',
                    'frame::editor::physics_edit::planPhysicsSetMasses',
                    'frame::editor::physics_edit::validatePhysicsConfig')
    wasm_syms = ('frame::editor::physics_edit::validatePhysicsConfig',
                 'frame::editor::physics_edit::configsEqual')
    abis = ('frame_wasm_physics_bind',
            'frame_wasm_physics_create',
            'frame_wasm_physics_run', 'frame_wasm_physics_end')
    needed_objs = {'physics_edit.cpp', 'morph_physics.cpp', 'command_bus.cpp', 'frame_ai_materials.cpp', 'hash_codec.cpp'}
    linked = functions & set(exports) & refs
    if (needed_objs - objects
            or not set(desktop_syms) <= pc
            or not set(wasm_syms) <= web
            or not set(abis) <= linked
            or 'frame_wasm_physics_plan_v1' in exports):
        raise ValueError('Missing portable spline physics planning / topology link evidence')
    return dict(desktop=desktop_syms[0], implementation='frame::editor::physics_edit::planPhysicsConfigure',
                desktopOperations=list(desktop_syms), wasmExports=list(abis),
                desktopTopologyStandalone='frame::editor::physics_edit::buildPhysicsTopology' in pc,
                desktopStepStandalone='frame::editor::physics_edit::planPhysicsStep' in pc,
                wasmTopologyStandalone='frame::editor::physics_edit::buildPhysicsTopology' in web,
                wasmConfigureStandalone='frame::editor::physics_edit::planPhysicsConfigure' in web)


def require_hash_plan_links(pc, web, objects, functions, exports, refs, wasm=""):
    """Verify portable C++23 HASH validation, index/diff, subset closure and share URL codec linkage."""
    # Single-caller helpers may inline under MSVC LTCG / Emscripten -O3 LTO; require
    # contributing C++ objects, surviving standalone symbols on both targets, and all 4 HASH plan WASM exports.
    desktop_syms = ('frame::hash::plan::validateHashDocumentPlan',
                    'frame::hash::plan::planExportSubset',
                    'frame::hash::plan::encodeShareUrl',
                    'frame::hash::plan::decodeShareUrl')
    # Sorting instantiations retain the enclosing function name when the
    # optimizer inlines computeIndexVersion into the index/diff ABI.
    index = 'frame::hash::plan::computeIndexVersion'
    index_sort = re.search(r'^\d+:.*?std::.*?sort\w*.*?frame::hash::plan::computeIndexVersion\(', wasm, re.M)
    wasm_syms = ('frame::hash::plan::diffFileIndexes',
                 'frame::hash::plan::planExportSubset')
    abis = ('frame_wasm_hash_validate_plan_v2', 'frame_wasm_hash_mesh_v1',
            'frame_wasm_hash_index_diff_v1',
            'frame_wasm_export_subset_plan_v1',
            'frame_wasm_share_link_v1')
    needed_objs = {'hash_plan.cpp', 'hash_codec.cpp', 'frame_ai_tools.cpp'}
    linked = functions & set(exports) & refs
    if (needed_objs - objects
            or (index not in web and not index_sort)
            or not set(desktop_syms) <= pc
            or not set(wasm_syms) <= web
            or not set(abis) <= linked):
        raise ValueError('Missing portable HASH validation / index / subset / share link evidence')
    return dict(desktop=desktop_syms[0], implementation='frame::hash::plan::validateHashDocumentPlan',
                desktopOperations=list(desktop_syms), wasmExports=list(abis),
                desktopIndexStandalone=index in pc, wasmIndexStandalone=index in web,
                wasmIndexSort=bool(index_sort),
                desktopDiffStandalone='frame::hash::plan::diffFileIndexes' in pc,
                wasmValidateStandalone='frame::hash::plan::validateHashDocumentPlan' in web,
                wasmDecodeShareStandalone='frame::hash::plan::decodeShareUrl' in web,
                wasmEncodeShareStandalone='frame::hash::plan::encodeShareUrl' in web)


def require_file_policy_links(pc, web, objects, functions, exports, refs):
    """Verify portable C++23 file path containment, dependency digest, export/sync policy and player assets linkage."""
    # Emscripten -O3 LTO folds single-caller file_policy helpers into frame_wasm_file_policy_v1
    # and frame_wasm_player_assets_v1; require contributing objects, surviving desktop symbols, and both exports.
    desktop_syms = ('frame::io::policy::computeDependencyDigest',
                    'frame::io::policy::parsePlayerAssetsRecords',
                    'frame::io::policy::parsePlayerAssetsEnvelopes',
                    'frame::io::policy::validateExportRequest')
    abis = ('frame_wasm_file_policy_v1',
            'frame_wasm_player_assets_v1')
    needed_objs = {'file_policy.cpp', 'file_instance.cpp', 'player_overlay.cpp', 'frame_ai_tools.cpp'}
    linked = functions & set(exports) & refs
    if (needed_objs - objects
            or not set(desktop_syms) <= pc
            or not set(abis) <= linked):
        raise ValueError('Missing portable file policy / player assets link evidence')
    return dict(desktop=desktop_syms[0], implementation='frame::io::policy::parsePlayerAssetsRecords',
                desktopOperations=list(desktop_syms), wasmExports=list(abis),
                desktopNormalizeStandalone='frame::io::policy::normalizeContainedRelativePath' in pc,
                desktopSyncStandalone='frame::io::policy::evaluateProjectSync' in pc,
                wasmNormalizeStandalone='frame::io::policy::normalizeContainedRelativePath' in web,
                wasmPlayerAssetsStandalone='frame::io::policy::parsePlayerAssetsRecords' in web)


def require_doc_session_links(pc, web, objects, functions, exports, refs):
    """Verify portable C++23 Scene Doc session, version token, barrier and local Undo OT linkage."""
    abis = ('frame_wasm_doc_session_v1',)
    needed_objs = {'documentation.cpp', 'frame_ai_views.cpp'}
    linked = functions & set(exports) & refs
    if (needed_objs - objects or not set(abis) <= linked):
        raise ValueError('Missing portable Scene Doc session / barrier / OT link evidence')
    return dict(desktop='frame::doc::formatVersionToken', implementation='frame::doc::DocBarrierState::beginSeal',
                wasmExport=abis[0],
                desktopFormatStandalone='frame::doc::formatVersionToken' in pc,
                desktopWsStandalone='frame::doc::isWhitespaceOnlyUtf8' in pc,
                wasmBarrierStandalone='frame::doc::DocBarrierState::beginSeal' in web)


def require_plugin_contract_links(pc, web, objects, functions, exports, refs):
    """Verify portable C++23 plugin manifest, tag declaration/params/plan, record and remap linkage."""
    desktop_syms = ('frame::editor::plugin::validateManifest',
                    'frame::editor::plugin::validatePluginTagDeclaration',
                    'frame::editor::plugin::planPluginTagSet')
    abis = ('frame_wasm_plugin_contract_v1',)
    needed_objs = {'plugin_contract.cpp', 'plugin_host.cpp', 'frame_ai_materials.cpp'}
    linked = functions & set(exports) & refs
    if (needed_objs - objects
            or not set(desktop_syms) <= pc
            or not set(abis) <= linked):
        raise ValueError('Missing portable plugin contract link evidence')
    return dict(desktop=desktop_syms[0], implementation='frame::editor::plugin::validateManifest',
                desktopOperations=list(desktop_syms), wasmExport=abis[0],
                wasmManifestStandalone='frame::editor::plugin::validateManifest' in web,
                wasmTagDeclStandalone='frame::editor::plugin::validatePluginTagDeclaration' in web,
                wasmTagPlanStandalone='frame::editor::plugin::planPluginTagSet' in web)


def require_scene_control_links(pc, web, objects, functions, exports, refs):
    """Verify portable C++23 Scene Control command, surface options, overlay rect and job budget linkage."""
    desktop_syms = ('frame::editor::scene_control::validateControlCommand',
                    'frame::editor::scene_control::computeOverlayRect')
    abis = ('frame_wasm_scene_control_v1',)
    needed_objs = {'scene_control_contract.cpp', 'frame_ai_collaboration.cpp', 'scene_control_host.cpp'}
    linked = functions & set(exports) & refs
    if (needed_objs - objects
            or not set(desktop_syms) <= pc
            or not set(abis) <= linked):
        raise ValueError('Missing portable Scene Control contract link evidence')
    return dict(desktop=desktop_syms[0], implementation='frame::editor::scene_control::computeOverlayRect',
                desktopOperations=list(desktop_syms), wasmExport=abis[0],
                wasmValidateOptsStandalone='frame::editor::scene_control::validateSurfaceOptions' in web,
                wasmOverlayRectStandalone='frame::editor::scene_control::computeOverlayRect' in web)


def require_field_descriptor_batch_links(pc, web, objects, functions, exports, refs):
    """Verify portable C++23 batched field descriptor projection and author history union linkage."""
    abis = ('frame_wasm_field_descriptor_batch_v1',)
    needed_objs = {'fields_contract.cpp', 'author_contract.cpp', 'frame_ai_collaboration.cpp'}
    linked = functions & set(exports) & refs
    if (needed_objs - objects or not set(abis) <= linked):
        raise ValueError('Missing portable field descriptor batch / author history union link evidence')
    return dict(desktop='frame::editor::fields::planFieldReadBatch',
                implementation='frame::editor::fields::planFieldReadBatch',
                wasmExport=abis[0],
                desktopBatchStandalone='frame::editor::fields::planFieldReadBatch' in pc,
                wasmBatchStandalone='frame::editor::fields::planFieldReadBatch' in web,
                wasmUnionStandalone='frame::editor::author::unionHistoryEnvelope' in web)


def require_view_state_links(pc, web, objects, functions, exports, refs):
    """Verify portable C++23 view shading, camera basis/framing, Floating Origin and view.set planner linkage."""
    abis = ('frame_wasm_shading_flags',
            'frame_wasm_view_camera_math_v1', 'frame_wasm_view_volume_v1', 'frame_wasm_navigation_index_v1',
            'frame_wasm_needs_rebase',
            'frame_wasm_view_tools', 'frame_wasm_open_view', 'frame_wasm_close_view', 'frame_wasm_doc_session_exec_v1')
    needed_objs = {'view_state.cpp', 'frame_ai_views.cpp', 'scene_instances.cpp', 'viewport_bounds.cpp'}
    linked = functions & set(exports) & refs
    if (needed_objs - objects or not set(abis) <= linked):
        raise ValueError('Missing portable view_state / Floating Origin / view.set link evidence')
    return dict(desktop='frame::editor::view::planViewSet',
                implementation='frame::editor::view::planViewSet',
                wasmExports=list(abis),
                desktopPlanViewSetStandalone='frame::editor::view::planViewSet' in pc,
                desktopFramingStandalone='frame::editor::view::planCameraFraming' in pc,
                desktopFloatingOriginStandalone='frame::editor::view::FloatingOriginState::evaluateViewportRebase' in pc,
                wasmPlanViewSetStandalone='frame::editor::view::planViewSet' in web,
                wasmFramingStandalone='frame::editor::view::planCameraFraming' in web)


def require_render_diagnostics_links(pc, web, objects, functions, exports, refs):
    """Verify portable C++23 render settings/phase/export preflight and normals/pixel diagnostics linkage."""
    abis = ('frame_wasm_render_settings_v1',
            'frame_wasm_doc_session_exec_v1')
    needed_objs = {'render_diagnostics.cpp', 'frame_ai_views.cpp'}
    linked = functions & set(exports) & refs
    if (needed_objs - objects or not set(abis) <= linked):
        raise ValueError('Missing portable render_diagnostics link evidence')
    return dict(desktop='frame::editor::diag::evaluateNormalsF32',
                implementation='frame::editor::render_cfg::computeRenderPhase',
                wasmExports=list(abis),
                desktopPhaseStandalone='frame::editor::render_cfg::computeRenderPhase' in pc,
                desktopNormalsStandalone='frame::editor::diag::evaluateNormalsF32' in pc,
                desktopPixelsStandalone='frame::editor::diag::summarizePixelProbe' in pc,
                wasmPhaseStandalone='frame::editor::render_cfg::computeRenderPhase' in web,
                wasmNormalsOct16Standalone='frame::editor::diag::evaluateNormalsOct16' in web)


def require_collab_contract_links(pc, web, objects, functions, exports, refs):
    """Verify portable C++23 collaboration state machine and app.describe metadata via WasmDocumentSession."""
    abis = ('frame_wasm_doc_session_exec_v1', 'frame_wasm_doc_session_host_v1')
    retired = {'frame_wasm_collab_v1', 'frame_wasm_app_describe_v1'}
    needed_objs = {'collab_contract.cpp', 'frame_ai_collaboration.cpp', 'frame_ai_tools.cpp'}
    linked = functions & set(exports) & refs
    if (needed_objs - objects or not set(abis) <= linked or (retired & set(exports))):
        raise ValueError('Missing portable collab_contract / app.describe link evidence or retired U10a export returned')
    return dict(desktop='frame::editor::collab::CollabStore::beginRun',
                implementation='frame::editor::collab::CollabStore::beginRun',
                wasmExports=list(abis),
                retiredExports=sorted(retired),
                desktopBeginRunStandalone='frame::editor::collab::CollabStore::beginRun' in pc,
                desktopClaimStandalone='frame::editor::collab::CollabStore::claim' in pc,
                desktopDescribeStandalone='frame::editor::collab::appDescribeMeta' in pc,
                wasmBeginRunStandalone='frame::editor::collab::CollabStore::beginRun' in web,
                wasmClaimStandalone='frame::editor::collab::CollabStore::claim' in web)


def require_replica_eval_links(pc, web, objects, functions, exports, refs):
    """Verify portable C++23 replica graph, relative frames, cofactor, dirty closure and picking."""
    # Single-caller helpers in replica_graph.cpp may fold under MSVC LTCG.
    # Require replica_graph.cpp and host consumer objects, live SceneStore consumers,
    # surviving WASM core symbols, and all live typed replica exports.
    desktop_syms = ('frame::SceneStore::objectRelativeFrame',
                    'frame::SceneStore::syncGpuInstances',
                    'frame::SceneStore::resolvePickedOccurrence')
    wasm_syms = ('frame::editor::replica::objectRelativeFrame',
                 'frame::editor::replica::computeDirtyReplicaClosure',
                 'frame::editor::replica::planReplicaFamily')
    abis = ('frame_wasm_relative_frame_v1',
            'frame_wasm_surface_cofactor_v1',
            'frame_wasm_replica_dirty_v1',
            'frame_wasm_replica_plan_v1',
            'frame_wasm_symmetry_placements', 'frame_wasm_pack_object_frames_v1',
            'frame_wasm_replica_pick_v1', 'frame_wasm_doc_replica_rows_v1')
    needed_objs = {'replica_graph.cpp', 'cloner.cpp', 'scene_instances.cpp',
                   'frame_ai_views.cpp', 'frame_ai_editing.cpp'}
    linked = functions & set(exports) & refs
    if (needed_objs - objects
            or not set(desktop_syms) <= pc
            or not set(wasm_syms) <= web
            or not set(abis) <= linked):
        raise ValueError('Missing portable replica evaluation / relative frame / diagnostics link evidence')
    return dict(desktop=desktop_syms[0], implementation='frame::editor::replica::planReplicaFamily',
                desktopOperations=list(desktop_syms), wasmExports=list(abis),
                desktopRelativeStandalone='frame::editor::replica::objectRelativeFrame' in pc,
                desktopDirtyStandalone='frame::editor::replica::computeDirtyReplicaClosure' in pc,
                desktopReportStandalone='frame::editor::replica::ReplicaDiagReport::append' in pc,
                wasmRelativeStandalone='frame::editor::replica::objectRelativeFrame' in web,
                wasmDirtyStandalone='frame::editor::replica::computeDirtyReplicaClosure' in web,
                wasmPlanStandalone='frame::editor::replica::planReplicaFamily' in web,
                wasmPickStandalone='frame::editor::replica::resolvePickOccurrence' in web)


def require_history_edit_links(pc, web, objects, functions, exports, refs):
    """Verify portable C++23 compact history payloads, SceneStore host-lease journal and BatchSession linkage."""
    desktop_syms = ('frame::editor::history::resolveMaterialDelta',
                    'frame::editor::history::MaterialDeltaEdit::heapBytes',
                    'frame::SceneStore::enforceHistoryBudget',
                    'frame::SceneStore::applyHistoryOp')
    wasm_syms = ('frame::editor::history::decodeHistoryBatch',
                 'frame::SceneStore::enforceHistoryBudget')
    abis = ('frame_wasm_doc_session_history_v1',
            'frame_wasm_doc_session_batch_v1')
    needed_objs = {'history_edit.cpp', 'scene_history.cpp', 'frame_ai_bridge.cpp'}
    linked = functions & set(exports) & refs
    stale = {'frame_wasm_journal_v1', 'frame_wasm_journal_v2', 'frame_wasm_batch_plan_v3',
             'frame_wasm_batch_plan_v4', 'frame_wasm_history_cut_v2', 'frame_wasm_history_pack_v1',
             'frame_wasm_history_replay_v1', 'frame_wasm_command_commit_failed_v1'}
    if (needed_objs - objects
            or not set(desktop_syms) <= pc
            or not set(wasm_syms) <= web
            or not set(abis) <= linked
            or stale & set(exports)
            or 'frame::editor::history::JournalLedger::trim' in pc
            or 'frame::editor::history::JournalLedger::trim' in web):
        raise ValueError('Missing portable history edit / SceneStore session / BatchSession link evidence')
    return dict(desktop=desktop_syms[0], implementation=desktop_syms[0],
                desktopOperations=list(desktop_syms), wasmExports=list(abis),
                wasmDecodeStandalone='frame::editor::history::decodeHistoryBatch' in web,
                wasmPackStandalone='frame::editor::history::planHistoryBatch' in web,
                wasmBudgetStandalone='frame::SceneStore::enforceHistoryBudget' in web)


def require_journal_links(native, wasm, functions, exports, refs):
    # Both Desktop and WASM instantiate the exact same HistoryJournal<frame::HistoryEntry>
    # owned by SceneStore; the legacy JournalLedger<LedgerEntry> wrapper is retired.
    abi = 'frame_wasm_doc_session_history_v1'
    desktop = sorted(set(re.findall(
        r'^\s*\S+\s+\?(\w+)@\?\$HistoryJournal@UHistoryEntry@frame@@@editor@frame@@[^\n]*'
        r' f [^\n]*frame_scene:scene_history\.cpp\.obj\s*$', native, re.M)))
    web = sorted(set(re.findall(
        r'^\d+:frame::editor::HistoryJournal<frame::HistoryEntry>::(\w+)\(', wasm, re.M)))
    if not web:
        web = sorted(set(re.findall(
            r'^\d+:[^\n]*vector<frame::HistoryEntry[^\n]*::(\w+)\(', wasm, re.M)))
    if (not desktop or not web or abi not in functions & set(exports) & refs or
            {'frame_wasm_journal_v1', 'frame_wasm_journal_v2'} & set(exports)):
        raise ValueError('Missing document journal template or live ABI')
    return dict(header='native/src/editor/history_journal.hpp', desktop=desktop, wasm=web, wasmExport=abi)


def require_belt_routing_links(pc, web, objects, functions, exports, refs):
    """Verify portable belt pitch-line routing solver linkage across Desktop and WASM."""
    needed_objs = {'belt_routing.cpp', 'frame_ai_views.cpp'}
    abi = 'frame_wasm_doc_session_exec_v1'
    if (needed_objs - objects or abi not in (functions & set(exports) & refs)):
        raise ValueError('Missing portable belt routing link evidence')
    return dict(desktop='frame::belt_routing::solveBeltRoute',
                wasmExport=abi,
                desktopStandalone='frame::belt_routing::solveBeltRoute' in pc,
                wasmStandalone='frame::belt_routing::solveBeltRoute' in web)


def require_mesh_inspect_links(pc, web, objects, functions, exports, refs):
    """Verify portable polygon mesh topology inspection linkage across Desktop and WASM."""
    needed_objs = {'mesh_edit.cpp', 'frame_ai_editing.cpp'}
    abi = 'frame_wasm_doc_session_exec_v1'
    if (needed_objs - objects or abi not in (functions & set(exports) & refs)):
        raise ValueError('Missing portable mesh topology inspection link evidence')
    return dict(desktop='frame::mesh_edit::LogicalMeshTopology::build',
                wasmExport=abi,
                desktopStandalone='frame::mesh_edit::LogicalMeshTopology::build' in pc,
                wasmStandalone='frame::mesh_edit::LogicalMeshTopology::build' in web)


def require_mesh_to_patch_links(pc, web, objects, functions, exports, refs):
    """Verify portable polygon-to-SplinePatch surface recognition linkage across Desktop and WASM."""
    needed_objs = {'surface_recognition.cpp', 'spline_edit.cpp', 'scene_hierarchy.cpp', 'frame_ai_editing.cpp'}
    abi = 'frame_wasm_surface_recognize'
    if (needed_objs - objects or abi not in (functions & set(exports) & refs)):
        raise ValueError('Missing portable mesh.toSplinePatch surface recognition link evidence')
    return dict(desktop='frame::surface_recognition::recognizeMesh',
                wasmExport=abi,
                desktopStandalone='frame::surface_recognition::recognizeMesh' in pc,
                wasmStandalone='frame::surface_recognition::recognizeMesh' in web)


def require_soft_selection_links(pc, web, objects, functions, exports, refs):
    """Verify portable geodesic soft-selection weight solver linkage across Desktop and WASM."""
    needed_objs = {'mesh_edit.cpp', 'frame_ai_views.cpp'}
    abi = 'frame_wasm_soft_selection_weights'
    if (needed_objs - objects or abi not in (functions & set(exports) & refs)):
        raise ValueError('Missing portable geodesic soft selection link evidence')
    return dict(desktop='frame::mesh_edit::computeSoftSelectionWeights',
                wasmExport=abi,
                desktopStandalone='frame::mesh_edit::computeSoftSelectionWeights' in pc,
                wasmStandalone='frame::mesh_edit::computeSoftSelectionWeights' in web)


def require_wasm_editor_core_links(pc, web, objects, functions, exports, refs, catalogue_handlers=()):
    """Verify live portable 153-command CommandBus + SceneStore document session linked into both Desktop and WASM."""
    needed_objs = {
        'command_bus.cpp', 'scene_creation.cpp', 'frame_ai_bridge.cpp', 'frame_ai_tools.cpp',
        'frame_ai_editing.cpp', 'frame_ai_materials.cpp', 'frame_ai_animation.cpp',
        'frame_ai_views.cpp', 'frame_ai_collaboration.cpp',
        'scene_store.cpp', 'scene_properties.cpp', 'scene_hierarchy.cpp',
        'scene_history.cpp', 'scene_evaluation.cpp', 'scene_instances.cpp',
        'history_edit.cpp',
    }
    dual_syms = (
        'frame::editor::registerCoreSceneCommands',
        'frame::editor::registerCanonicalFrameAiCommands',
        'frame::editor::ai_detail::registerCoreAppAndCatalogue',
        'frame::editor::ai_detail::registerCoreDocumentation',
        'frame::editor::ai_detail::registerEditing',
        'frame::editor::ai_detail::registerMaterialsAndPhysics',
        'frame::editor::ai_detail::registerAnimationAndUv',
        'frame::editor::ai_detail::registerViewAndDiagnostics',
        'frame::editor::ai_detail::registerCollaborationAndData',
        'frame::editor::ai_detail::executeCommand',
    )
    abis = ('frame_wasm_doc_session_default_v1',
            'frame_wasm_doc_session_exec_v1',
            'frame_wasm_doc_session_mesh_meta_v1',
            'frame_wasm_doc_session_views_v1',
            'frame_wasm_doc_session_host_v1',
            'frame_wasm_doc_session_history_v1',
            'frame_wasm_doc_session_batch_v1')
    stale = {
        'frame_wasm_doc_session_create_v1',
        'frame_wasm_doc_session_destroy_v1',
        'frame_wasm_doc_session_reset_v1',
        'frame_wasm_doc_session_dispatch_v1',
        'frame_wasm_doc_status_v1',
        'frame_wasm_author_plan_replace_v1',
        'frame_wasm_place_spline_v1',
        'frame_wasm_plan_live_batch_v1',
    }
    linked = functions & set(exports) & refs
    # MSVC can inline this registrar into registerCanonicalFrameAiCommands.
    # The three CommandBus handler implementations must still exist in .text.
    catalog = 'frame::editor::ai_detail::registerCoreAppAndCatalogue'
    inline = {catalog} if set(catalogue_handlers) == {1, 2, 3} else set()
    if (needed_objs - objects
            or not set(dual_syms) <= (pc | inline)
            or not set(dual_syms) <= web
            or not set(abis) <= linked
            or (stale & set(exports))):
        raise ValueError('Missing live WASM FrameWasmDocument / frame_editor link evidence')
    return dict(desktop='frame::editor::registerCoreSceneCommands',
                dualSymbols=[name for name in dual_syms if name in pc],
                desktopCatalogueHandlers=sorted(catalogue_handlers),
                wasmExports=list(abis),
                retiredExports=sorted(stale),
                desktopStandalone='frame::editor::registerCoreSceneCommands' in pc,
                wasmStandalone='frame::editor::registerCoreSceneCommands' in web)


def require_gizmo_gesture_links(pc, web, objects, functions, exports, refs):
    """Verify portable Gizmo Math & Gesture Session linked across Desktop and WASM."""
    needed_objs = {'gizmo_math.cpp', 'transform_gizmo.cpp'}
    abis = ('frame_wasm_marquee_clip_6p_v1',
            'frame_wasm_bounds_flash_batch_v1',
            'frame_wasm_native_helper_v1',
            'frame_wasm_gizmo_math_v1',
            'frame_wasm_gesture_policy_v1')
    linked = functions & set(exports) & refs
    if (needed_objs - objects or not set(abis) <= linked):
        raise ValueError('Missing portable Gizmo Math / Gesture Session link evidence')
    return dict(desktop='frame::editor::gizmo_math::buildProjectedGizmoShapes',
                wasmExports=list(abis),
                desktopStandalone='frame::editor::gizmo_math::buildProjectedGizmoShapes' in pc,
                wasmStandalone='frame::editor::gizmo_math::clipProjectedBoundsFlash' in web,
                gestureDesktopCaller='frame::editor::TransformGizmo::onPivotKeyDown' in pc)


def has_lto_parent_helper(native_text):
    # MSVC LTO may inline frame::editor::changeParent into its desktop caller
    # and emit only its lambda helper from ungroup.cpp.obj.
    return any(
        ('UParentChange@23@@' in line or 'UParentChange@editor@frame@@' in line)
        and '??changeParent@editor@frame@@' in line
        and ' f ' in line
        and line.endswith(':ungroup.cpp.obj')
        for line in native_text.splitlines()
    )


def has_lto_position_helper(native_text):
    # MSVC LTO may inline frame::editor::placePosition into its desktop caller
    # and emit only its lambda helper from position.cpp.obj.
    return any(
        ('UPositionChange@23@@' in line or 'UPositionChange@editor@frame@@' in line)
        and '??placePosition@editor@frame@@' in line
        and ' f ' in line
        and line.endswith(':position.cpp.obj')
        for line in native_text.splitlines()
    )


def link_report(registry, sources, desktop, wasm_dir):
    verify_pair(registry, desktop, wasm_dir)
    image = desktop / 'frame_native.exe'
    map_file = image.with_suffix('.map')
    native = read(map_file)
    wasm_file = wasm_dir / 'frame_core_io_wasm.wasm.symbols'
    wasm = read(wasm_file)
    exe_text = pe_text(image, native)
    shipping_text = pe_text(Path('Frame.exe'))
    # MSVC gives mangled names and contributing objects. Emscripten emits
    # demangled function names after LTO. Only compare ordinary qualified names.
    pc = set()
    merge_helper = False
    catalogue_handlers = set()
    objects = set()
    for line in native.splitlines():
        if not line.endswith('.cpp.obj'):
            continue
        objects.add(line.split()[-1].split(':')[-1].removesuffix('.obj'))
        if (' ?_Do_call@' in line and ' f ' in line and line.endswith(':frame_ai_tools.cpp.obj')
                and (m := re.search(r'<lambda_(\d+)>@\?1\?\?registerCoreAppAndCatalogue@ai_detail@editor@frame@@', line))):
            catalogue_handlers.add(int(m[1]))
        # docs.search is the only u32 lazy projection in frame_ai_views.
        # Require the emitted callback, not a type tag or an unrelated handler.
        if (' ?_Do_call@' in line and '???$bind@IV<lambda_' in line and
                ('??registerCoreDocumentation@ai_detail@editor@frame@@' in line or
                 '??registerViewAndDiagnostics@ai_detail@editor@frame@@' in line) and
                'AEAUFrameValue@hash@frame@@@Z ' in line and ' f ' in line and line.endswith(':frame_ai_views.cpp.obj')):
            pc.add('frame::editor::ai_detail::registerViewAndDiagnostics::bind<u32>')
        if (' ??$referencesIn@V?$basic_string_view@D' in line and '@doc@frame@@YA?AV?$vector@UReference@doc@frame@@' in line
                and ' f ' in line and line.endswith('documentation.cpp.obj')):
            pc.add('frame::doc::referencesIn')
        if (' ?readBoundaries@?A0x' in line and '@frame@@' in line and 'SplineCageData@' in line and
                ' f ' in line and line.endswith(':spline_patch.cpp.obj')):
            pc.add('frame::(anonymous namespace)::readBoundaries')
        if (' ?scanlines@?A0x' in line and '@io@frame@@' in line and 'RadianceImage@' in line and
                ' f ' in line and line.endswith(':radiance.cpp.obj')):
            pc.add('frame::io::(anonymous namespace)::scanlines')
        if (' ?validSceneDocumentation@?A0x' in line and '@hash@frame@@' in line and
                ' f ' in line and line.endswith(':hash_codec.cpp.obj')):
            pc.add('frame::hash::validSceneDocumentation')
        if (' ??$encodeValues@' in line and '@hash@frame@@' in line and ' f ' in line and line.endswith(':frame_value.cpp.obj')):
            pc.add('frame::hash::encodeValues')
        m = re.match(r' \w+:\w+\s+\?(\w+(?:@\w+)*@frame)@@', line)
        if m:
            pc.add('::'.join(reversed(m[1].split('@'))))
        elif '?solveUnitTime@?A' in line and '@anim@frame@@' in line and line.endswith('animation_eval.cpp.obj'):
            pc.add('frame::anim::(anonymous namespace)::solveUnitTime')
    web = set(re.findall(r'^\d+:(frame::[\w:]+)\(', wasm, re.M))
    if re.search(r'^\d+:bool frame::hash::encodeValues<(?:true|false),\s*(?:true|false)>\(', wasm, re.M):
        web.add('frame::hash::encodeValues')
    if re.search(r'^\d+:frame::\(anonymous namespace\)::readBoundaries\(.*?::ByteReader&', wasm, re.M):
        web.add('frame::(anonymous namespace)::readBoundaries')
    if re.search(r'^\d+:frame::io::\(anonymous namespace\)::scanlines\(frame::io::RadianceImage const&', wasm, re.M):
        web.add('frame::io::(anonymous namespace)::scanlines')
    if re.search(r'^\d+:frame::stock_audit::\(anonymous namespace\)::shapeToShapeDistance\(', wasm, re.M):
        web.add('frame::stock_audit::(anonymous namespace)::shapeToShapeDistance')
    if re.search(r'frame::editor::StockLayout::audit\(', wasm):
        web.add('frame::editor::StockLayout::audit')
    if re.search(r'^\d+:frame::anim::\(anonymous namespace\)::solveUnitTime\(double, double, double\)', wasm, re.M):
        web.add('frame::anim::(anonymous namespace)::solveUnitTime')
    exports = sorted(n for n in registry['exports'] if n.startswith('frame_wasm_'))
    verify_wasm_symbols((wasm_dir / 'frame_core_io_wasm.wasm').read_bytes(), wasm, exports)
    # ICF can give two export names the same implementation address.
    functions = set(re.findall(r'^\d+:(frame_wasm_\w+)$', wasm, re.M))
    if not pc or not web or not functions or 'frame::editor::executeFrameAiJson' not in pc:
        raise ValueError('Missing final symbols')
    headers = read('native/src/core_sources.cmake')
    groups = {p: group for group, block in re.findall(r'set\(FRAME_(\w+)_SOURCES(.*?)\n\)', headers, re.S)
              for p in re.findall(r'/([\w/]+\.cpp)', block)}
    targets = {}
    for host, filename in [('desktop', 'frame_native.exe'), ('wasm', 'frame_core_io_wasm.wasm')]:
        ninja = read((desktop if host == 'desktop' else wasm_dir) / 'build.ninja')
        target = next(line for line in ninja.splitlines() if line.startswith('build ' + filename + ':'))
        targets[host] = sorted(set(re.findall(r'(?:lib)?(frame_\w+)\.(?:lib|a)\b', target)))
    if 'frame_editor' not in targets['desktop'] or 'frame_editor' not in targets['wasm'] or 'frame_io' not in targets['wasm']:
        raise ValueError('Could not resolve link inputs (frame_editor must link into both desktop and wasm)')
    units = []
    for path in sources:
        if path.endswith('.cpp'):
            units.append(dict(path=path, sourceList=groups.get(path.removeprefix('native/src/')),
                              desktopObject=Path(path).name in objects and '/mcp_hub/' not in path))
    refs = set(re.findall(r'\bframe_wasm_\w+', sources['index.html']))
    # O3 can fold the only call into the export. Keep instantiated helper
    # evidence separate from the count of standalone editor symbols.
    symbol = 'frame::editor::editHierarchy'
    abi = 'frame_wasm_edit_hierarchy_v1'
    if (symbol not in pc or 'ungroup.cpp' not in objects or
            abi not in functions or abi not in exports or abi not in refs or symbol + '(' not in wasm):
        raise ValueError('Missing portable ungroup link evidence')
    placement = 'frame::editor::placeHierarchy'
    place_abi = 'frame_wasm_place_hierarchy_v1'
    if placement not in pc or place_abi not in functions or place_abi not in exports or place_abi not in refs:
        raise ValueError('Missing group placement link evidence')
    row_order = 'frame::editor::writeRowOrder'
    row_abi = 'frame_wasm_write_row_order_v1'
    if row_order not in pc or row_abi not in functions or row_abi not in exports or row_abi not in refs:
        raise ValueError('Missing portable row order link evidence')
    slot_abi = 'frame_wasm_restore_slots_v1'
    exchange = 'frame::HistoryMotionOp::exchange'
    if exchange not in pc or slot_abi not in functions or slot_abi not in exports or slot_abi not in refs:
        raise ValueError('Missing animation slot consumers')
    parent = 'frame::editor::changeParent'
    parent_helper = has_lto_parent_helper(native)
    selection = 'frame::editor::orderSelection'
    # MSVC may inline the selection wrapper and emit only its sort helpers.
    # Require a code symbol with this row, comparator and contributing object.
    selection_sort = any('USelectionRow@editor@frame@@' in line and '??orderSelection@' in line
                         and ' f ' in line and line.endswith(':ungroup.cpp.obj') for line in native.splitlines())
    parent_abi = ['frame_wasm_change_parent_v1', 'frame_wasm_order_selection_v1', 'frame_wasm_write_parents_v1',
                  'frame_wasm_write_owner_links_v1', 'frame_wasm_write_owner_payload_v1', 'frame_wasm_target_links_v1',
                  'frame_wasm_target_order_v2', 'frame_wasm_freeze_targets_v1', 'frame_wasm_target_orient',
                  'frame_wasm_camera_transfer_v1', 'frame_wasm_channel_reference_v1']
    parent_write = 'frame::editor::writeParent'
    # Release LTO folds the small write wrapper into the adapter. Require
    # the endpoint check from its own unit and the consumer in SceneStore.
    # The private build counts writes independently of symbol visibility.
    # Single-caller helpers in parent_edit.cpp and pure_math.cpp may fold
    # into their desktop SceneStore consumers under MSVC LTO.
    freezer = 'frame::editor::freezeTargetLocal'
    scheduler = 'frame::editor::targetOrder'
    validator = 'frame::editor::validTargetLinks'
    orient = 'frame::orientTargetWorldFrame'
    parent_symbols = ['frame::editor::parentTarget', 'frame::SceneStore::installParentFrame',
                      'frame::editor::writeOwnerLink', 'frame::editor::writeOwnerPayload',
                      'frame::SceneStore::validTargetGraph', 'frame::SceneStore::updateTargetPlacement',
                      'frame::SceneStore::readTargetGraph', 'frame::SceneStore::evaluateHierarchy',
                      'frame::SceneStore::isCameraNavigationOwnedByAnimation',
                      'frame::HistoryMotionOp::publish', 'frame::HistoryMotionOp::exchange',
                      'frame::SceneStore::evaluatedFrame', 'frame::SceneStore::deleteEntitiesWithUndo']
    if ({'parent_edit.cpp', 'pure_math.cpp', 'scene_evaluation.cpp'} - objects
            or not set(parent_symbols) <= pc):
        raise ValueError('Missing parent edit or SceneStore publication evidence')
    orient_links = require_orient_links(pc, web, objects, functions, exports, refs)
    project_links = require_project_links(pc, web, objects, functions, exports, refs)
    rescale_links = require_rescale_links(pc, web, objects, functions, exports, refs)
    scrub_links = require_numeric_scrub_links(pc, web, objects, functions, exports, refs)
    fields_links = require_fields_links(pc, web, objects, functions, exports, refs)
    author_links = require_author_links(pc, web, objects, functions, exports, refs)
    if ((parent not in pc and not parent_helper) or (selection not in pc and not selection_sort)
            or not set(parent_abi) <= functions & set(exports) & refs):
        raise ValueError('Missing parent assignment or selection order link evidence')
    selection_abi = ['frame_wasm_order_selection_v1', 'frame_wasm_browser_click_v1', 'frame_wasm_write_selection_v1',
                     'frame_wasm_browser_navigation_v1', 'frame_wasm_browser_drop_zone_v1', 'frame_wasm_browser_scroll_v1', 'frame_wasm_browser_marquee_v1']
    focus = 'frame::editor::selectionFocus'
    exchange = 'frame::SceneStore::exchangeSelection'
    if focus not in pc and exchange not in pc:
        raise ValueError('Missing selection history link evidence')
    if not set(selection_abi) <= functions & set(exports) & refs:
        raise ValueError('Missing selection or browser gesture link evidence')
    inspection = 'frame::editor::inspectGroups'
    inspect_abi = 'frame_wasm_inspect_groups_v1'
    if (inspection not in pc or 'inspection.cpp' not in objects or
            inspect_abi not in functions or inspect_abi not in exports or inspect_abi not in refs):
        raise ValueError('Missing group inspection link evidence')
    position = ['frame::editor::placePosition', 'frame::editor::writePosition']
    position_helper = has_lto_position_helper(native)
    position_abi = ['frame_wasm_position_v1', 'frame_wasm_replay_position_v1']
    if ('position.cpp' not in objects or (position[0] not in pc and not position_helper)
            or not set(position_abi) <= functions & set(exports) & refs):
        raise ValueError('Missing position or position history link evidence')
    tangent_calls = resolver_calls = False
    standalone_merge = 'frame::editor::author::mergeAuthorEnvelopes' in pc
    if not standalone_merge or not {'frame::spline_edit::setVertexHandles', 'frame::cage_resolver::resolveCageCells'} <= pc:
        data = image.read_bytes()
        offset, length = pe_layout(data)[1][b'.text']
        code = memoryview(data)[offset:offset + length]
        if 'frame::spline_edit::setVertexHandles' not in pc:
            tangent_calls = inlined_tangent_calls(native, code)
        if 'frame::cage_resolver::resolveCageCells' not in pc:
            resolver_calls = inlined_resolver_calls(native, code)
        if not standalone_merge:
            merge_helper = author_merge_calls(native, code)
        del code, data
    summary = dict(nativeMap=digest(map_file), wasmMap=digest(wasm_file),
                   hardwareSelection=require_hardware_links(pc, web, objects, functions, exports, refs),
                   commandValidation=require_command_validation_links(native, wasm, objects, functions, exports, refs),
                   commands=require_command_links(pc, web, objects, functions, exports, refs, native),
                   parentAssignment=dict(desktop=parent, parentStandalone=parent in pc,
                                         parentHelper=parent_helper, publication=parent_symbols,
                                         validatorStandalone=validator in pc, wasmValidatorStandalone=validator in web,
                                         orderStandalone=scheduler in pc, wasmOrderStandalone=scheduler in web,
                                         transferStandalone='frame::editor::CameraTransfer::admit' in pc,
                                         referenceStandalone='frame::editor::channelReference' in pc,
                                         freezeStandalone=freezer in pc, wasmFreezeStandalone=freezer in web,
                                         orientStandalone=orient in pc, wasmOrientStandalone=orient in web,
                                         writeStandalone=parent_write in pc, wasmWriteStandalone=parent_write in web,
                                         selection=selection, selectionStandalone=selection in pc,
                                         selectionSortHelper=selection_sort, wasmExports=parent_abi),
                   cameraOrientation=orient_links,
                   pointProjection=project_links,
                   curvePlot=require_curve_links(pc, web, objects, functions, exports, refs, native),
                   meshClearance=require_clearance_links(pc, web, objects, functions, exports, refs),
                   meshRecords=require_mesh_record_links(pc, objects, functions, exports, refs),
                   stockAudit=require_stock_links(pc, web, objects, functions, exports, refs),
                   radiance=require_radiance_links(pc, web, objects, functions, exports, refs),
                   animationSegment=require_segment_links(pc, web, objects, functions, exports, refs),
                   curveBounds=require_curve_bounds_links(pc, web, objects, functions, exports, refs),
                   creaseCosine=require_crease_links(pc, web, objects, functions, exports, refs),
                   **require_zoom_links(pc, web, objects, functions, exports, refs),
                   replicaLinks=require_replica_links(pc, web, objects, functions, exports, refs),
                   patchDetail=require_patch_links(pc, web, objects, functions, exports, refs),
                   **require_patch_drag_links(pc, web, objects, functions, exports, refs),
                   **require_spline_links(pc, web, objects, functions, exports, refs, tangent_calls=tangent_calls,
                                          resolver_calls=resolver_calls),
                   selection=dict(desktop=selection, wasmExports=selection_abi,
                                  focusStandalone=focus in pc, exchangeStandalone=exchange in pc),
                   inspection=dict(desktop=inspection, wasmExport=inspect_abi, wasmStandalone=inspection in web),
                   position=dict(desktop=position[0], positionStandalone=position[0] in pc,
                                 positionHelper=position_helper, writeStandalone=position[1] in pc, wasmExports=position_abi),
                   affineInverse=require_affine_inverse_links(pc, web, objects, functions, exports, refs),
                   transformEdit=require_transform_edit_links(pc, web, objects, functions, exports, refs),
                   propertyEdits=require_property_links(pc, web, objects, functions, exports, refs),
                   soloState=require_solo_links(pc, web, objects, functions, exports, refs),
                   deletePlan=require_delete_links(pc, web, objects, functions, exports, refs),
                   creationEdit=require_creation_links(pc, web, objects, functions, exports, refs),
                   copyEdit=require_copy_links(pc, web, objects, functions, exports, refs),
                   convertEdit=require_convert_links(pc, web, objects, functions, exports, refs),
                   historyEdit=require_history_edit_links(pc, web, objects, functions, exports, refs),
                   componentSelection=require_component_selection_links(pc, web, objects, functions, exports, refs),
                   materialEdit=require_material_edit_links(pc, web, objects, functions, exports, refs),
                   uvEdit=require_uv_edit_links(pc, web, objects, functions, exports, refs),
                   replicaEval=require_replica_eval_links(pc, web, objects, functions, exports, refs),
                   splineOps=require_spline_ops_links(pc, web, objects, functions, exports, refs),
                   meshOps=require_mesh_ops_links(pc, web, objects, functions, exports, refs),
                   animEdit=require_anim_edit_links(pc, web, objects, functions, exports, refs),
                   morphEdit=require_morph_links(pc, web, objects, functions, exports, refs),
                   physicsEdit=require_physics_links(pc, web, objects, functions, exports, refs),
                   hashPlan=require_hash_plan_links(pc, web, objects, functions, exports, refs, wasm),
                   filePolicy=require_file_policy_links(pc, web, objects, functions, exports, refs),
                   docSession=require_doc_session_links(pc, web, objects, functions, exports, refs),
                   pluginContract=require_plugin_contract_links(pc, web, objects, functions, exports, refs),
                   sceneControlContract=require_scene_control_links(pc, web, objects, functions, exports, refs),
                   fieldDescriptorBatch=require_field_descriptor_batch_links(pc, web, objects, functions, exports, refs),
                   viewState=require_view_state_links(pc, web, objects, functions, exports, refs),
                   renderDiagnostics=require_render_diagnostics_links(pc, web, objects, functions, exports, refs),
                   collabContract=require_collab_contract_links(pc, web, objects, functions, exports, refs),
                   beltRouting=require_belt_routing_links(pc, web, objects, functions, exports, refs),
                   meshInspect=require_mesh_inspect_links(pc, web, objects, functions, exports, refs),
                   meshToPatch=require_mesh_to_patch_links(pc, web, objects, functions, exports, refs),
                   softSelection=require_soft_selection_links(pc, web, objects, functions, exports, refs),
                   wasmEditorCore=require_wasm_editor_core_links(pc, web, objects, functions, exports, refs, catalogue_handlers),
                   gizmoGesture=require_gizmo_gesture_links(pc, web, objects, functions, exports, refs),
                   rescale=rescale_links,
                   numericScrub=scrub_links,
                   numericExpression=require_expression_links(pc, web, objects, functions, exports, refs),
                   fieldsContract=fields_links,
                   valueWire=require_value_wire(sources, pc, web, objects, functions, exports, refs),
                   u14aCodecs=require_u14a_codec_links(pc, web, objects, functions, exports, refs),
                   documentHistorySHA256=require_projection(sources, 'document history', 'scene/documentation.hpp', 'frame::doc::history'),
                   authorContract=author_links,
                   authorLedger=require_ledger_links(pc, web, objects, functions, exports, refs),
                   transactionJournal=require_journal_links(native, wasm, functions, exports, refs),
                   **require_transfer_links(pc, web, objects, functions, exports, refs, merge_helper=merge_helper),
                   rowOrder=dict(desktop=row_order, wasmExport=row_abi, wasmStandalone=row_order in web,
                                 restoreSlots=dict(desktopCaller=exchange, wasmExport=slot_abi,
                                                   templateHeader='native/src/editor/ungroup.hpp')),
                   hierarchyPlacement=dict(desktop=placement, wasmExport=place_abi, wasmStandalone=placement in web),
                   ungroup=dict(desktop=symbol, wasmExport=abi, wasmStandalone=symbol in web),
                   mappedPE=digest(image), mappedText=exe_text, shippedText=shipping_text,
                   sameCode=exe_text == shipping_text, sameWasm=True, libraries=targets,
                   frameExports=len(exports), commonQualifiedNames=len(pc & web),
                   editorNames={k: len([s for s in names if s.startswith('frame::editor::')])
                                for k, names in [('desktop', pc), ('wasm', web)]})
    return dict(summary=summary, units=units, common=sorted(pc & web),
                desktop=sorted(pc), wasm=sorted(web), exports=exports,
                withoutLiteralReference=sorted(set(exports) - refs),
                withoutDistinctSymbol=sorted(set(exports) - functions))

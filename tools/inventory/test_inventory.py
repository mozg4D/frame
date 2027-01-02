"""Focused scanner controls. No document, device or live registries required."""
import gzip
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest
from unittest.mock import patch

from architecture import ARCHIVE, EARLY_ARCHIVE, architecture, receipt_for, source_bytes, trend
from contracts import command_union, differences
from links import (require_mesh_record_links, require_stock_links, require_projection, require_value_wire, require_hardware_links, require_command_validation_links, require_journal_links, require_history_edit_links, require_component_selection_links, require_material_edit_links, require_uv_edit_links, require_replica_eval_links, require_spline_ops_links, require_mesh_ops_links, require_anim_edit_links, require_morph_links, require_physics_links, require_hash_plan_links, require_file_policy_links, require_doc_session_links, require_plugin_contract_links, require_scene_control_links, require_field_descriptor_batch_links, require_view_state_links, require_render_diagnostics_links, require_collab_contract_links, require_belt_routing_links, require_mesh_inspect_links, require_mesh_to_patch_links, require_soft_selection_links, require_wasm_editor_core_links, require_gizmo_gesture_links, author_merge_calls, inlined_resolver_calls, has_lto_parent_helper, has_lto_position_helper, pe_text, require_command_links,
                   require_ledger_links, require_author_links, require_clearance_links, require_radiance_links, require_curve_links, require_curve_bounds_links, require_segment_links, require_crease_links, require_fields_links, require_affine_inverse_links, require_transform_edit_links, require_property_links, require_solo_links, require_delete_links, require_creation_links, require_copy_links, require_convert_links, require_numeric_scrub_links, require_expression_links, require_orient_links,
                   require_patch_links, require_patch_drag_links, require_replica_links, require_project_links, require_zoom_links, require_rescale_links, require_spline_links, require_transfer_links,
                   inlined_tangent_calls, verify_exe_image, verify_wasm_symbols, wasm_layout)
from report import census, lexical_rows, review_recoveries
from routes import Scan


INDEX = {'symbols': [], 'blocks': []}


def scan_text(text, lang='js'):
    scan = Scan()
    scan.parse('index.html' if lang == 'js' else 'native/src/app_frame/main.cpp', 'sample', text, lang=lang)
    return scan


class BrowserOperations(unittest.TestCase):
    def test_unique_current_operations(self):
        from architecture import browser_bindings
        def parse(*keys):
            table = ''.join("\n          '" + key + "': run," for key in keys)
            return browser_bindings('const sessionBridge = createFrameSessionBridge({\n        hostOps: {' +
                                    table + '\n        }\n      });', ['mesh.edit', 'scene.open'])
        self.assertEqual(parse('mesh.edit'), ['mesh.edit'])
        for keys in [(), ('mesh.edit', 'mesh.edit'), ('scene.open', 'retired')]:
            with self.assertRaises(ValueError):
                parse(*keys)


class InventoryTests(unittest.TestCase):
    def test_value_wire_projection_and_links(self):
        sources = {'index.html': 'function createValues(){}'}
        symbols = {'frame::hash::encodeValues', 'frame::hash::decodeFrameValue'}
        abis = {'frame_wasm_fv_encode_v1', 'frame_wasm_fv_decode_v1', 'frame_wasm_fv_strings_v1'}
        unit = {'frame_value.cpp'}
        proof = require_value_wire(sources, symbols, symbols, unit, abis, list(abis), abis)
        self.assertEqual(proof['symbols'], sorted(symbols))
        self.assertEqual(sorted(proof['wasmExports']), sorted(abis))
        for missing in symbols:
            with self.assertRaises(ValueError):
                require_value_wire(sources, symbols, symbols - {missing}, unit, abis, list(abis), abis)
        for missing in abis:
            with self.assertRaises(ValueError):
                require_value_wire(sources, symbols, symbols, unit, abis - {missing}, list(abis), abis)
        with self.assertRaises(ValueError):
            require_value_wire({'index.html': '    // generated FrameValue wire'}, symbols, symbols, unit, abis, list(abis), abis)

    def test_document_projection(self):
        root = Path(__file__).resolve().parents[2]
        header = 'native/src/scene/documentation.hpp'
        sources = {k: (root / k).read_text(encoding='utf-8') for k in (header, 'index.html')}
        args = sources, 'document history', 'scene/documentation.hpp', 'frame::doc::history'
        self.assertEqual(len(require_projection(*args)), 64)
        sources[header] = sources[header].replace('elapsed > 1000', 'elapsed > 1001')
        with self.assertRaises(ValueError):
            require_projection(*args)

    def test_receipt_selection(self):
        with patch('architecture.subprocess.check_output') as git:
            for stage in ('../U0', 'U3bh-cleanup/other', 'current/..'):
                with self.assertRaises(ValueError):
                    receipt_for(stage)
            with patch.object(Path, 'read_bytes', return_value=b'{"stage":"current"}'):
                self.assertEqual(receipt_for('current')['stage'], 'current')
            with patch.object(Path, 'read_bytes', return_value=b'{'):
                with self.assertRaises(ValueError):
                    receipt_for('current')
            git.assert_not_called()
            git.return_value = b'{"stage":"U3bh-cleanup"}'
            self.assertEqual(receipt_for('U3bh-cleanup')['stage'], 'U3bh-cleanup')
            self.assertEqual(git.call_args.args[0], ['git', 'cat-file', 'blob', f'{ARCHIVE}:native/evidence/U3bh-cleanup.json'])
            git.side_effect = [subprocess.CalledProcessError(128, 'git'), b'{"stage":"U1.4","revision":"abc"}']
            self.assertEqual(trend(receipt_for('U1.4'))['deliveryBytes'], {})
            self.assertEqual(git.call_args.args[0], ['git', 'cat-file', 'blob', f'{EARLY_ARCHIVE}:native/evidence/U1.4.json'])

    def test_hardware_needs_both_choosers_and_bound_views(self):
        names = {'frame::parametric::chooseHardware'}
        abi = {'frame_wasm_hardware_catalog_v1', 'frame_wasm_hardware_choice_v1'}
        args = [names, names, {'frame_parametric.cpp'}, abi, sorted(abi), abi]
        self.assertEqual(require_hardware_links(*args)['wasmExports'], sorted(abi))
        for i, group in enumerate(args):
            for item in group:
                with self.assertRaisesRegex(ValueError, 'hardware selection'):
                    require_hardware_links(*args[:i], set(group) - {item}, *args[i+1:])

    def test_command_validation_requires_typed_rules_and_both_readers(self):
        native = (' 0001:f ??$validate@UJsonInput@ai_protocol@editor@frame@@@argument@editor@frame@@'
                  'YA_NAEBURule@012@... f i frame_editor:frame_ai_bridge.cpp.obj\n'
                  ' 0001:b ?publicCommand@editor@frame@@YAPEBUCommandSpec@... f frame_scene:command_catalog.cpp.obj')
        wasm = ('42:bool frame::editor::argument::validate<(anonymous namespace)::ArgumentView>'
                '(frame::editor::argument::Rule const&, ...)\n')
        abi = {'frame_wasm_command_validate_v1'}
        args = [native, wasm, {'command_catalog.cpp'}, abi, abi, abi]
        self.assertEqual(require_command_validation_links(*args)['wasm'], 'ArgumentView')
        for i in range(len(args)):
            with self.assertRaisesRegex(ValueError, 'typed command validation'):
                require_command_validation_links(*args[:i], '' if i < 2 else set(), *args[i+1:])
        for old in ['JsonInput', 'URule@', 'publicCommand', 'frame_ai_bridge.cpp', 'command_catalog.cpp']:
            with self.assertRaisesRegex(ValueError, 'typed command validation'):
                require_command_validation_links(native.replace(old, 'legacy'), *args[1:])
        with self.assertRaisesRegex(ValueError, 'typed command validation'):
            require_command_validation_links(native, wasm.replace('Rule const&', 'JsonVal const&'), *args[2:])

    def test_journal_requires_both_payload_instantiations_and_live_export(self):
        native = ' 0001:ac ?complete@?$HistoryJournal@UHistoryEntry@frame@@@editor@frame@@QEAAX f i frame_scene:scene_history.cpp.obj'
        wasm = '42:frame::editor::HistoryJournal<frame::HistoryEntry>::close()'
        names = {'frame_wasm_doc_session_history_v1'}
        proof = require_journal_links(native, wasm, names, names, names)
        self.assertEqual((proof['desktop'], proof['wasm']), (['complete'], ['close']))
        for bad in range(5):
            args = [native, wasm, names, names, names]
            args[bad] = '' if bad < 2 else set()
            with self.assertRaisesRegex(ValueError, 'journal'):
                require_journal_links(*args)
        with self.assertRaisesRegex(ValueError, 'journal'):
            require_journal_links(native.replace('scene_history.cpp', 'main_tests.cpp'), wasm, names, names, names)
        for stale in ('frame_wasm_journal_v1', 'frame_wasm_journal_v2'):
            with self.assertRaisesRegex(ValueError, 'journal'):
                require_journal_links(native, wasm, names | {stale}, names | {stale}, names)

    def test_folded_tangent_adapter_needs_both_mapped_calls(self):
        native = """ 0001:0000 ??R<lambda_1>@?1??main@@ 140001000 f main.cpp.obj
 0001:0010 ??R<lambda_9>@?1??registerEditing@ai_detail@editor@frame@@ 140001010 f frame_editor:frame_ai_editing.cpp.obj
 0001:0020 ?another 140001020 f main.cpp.obj
 0001:0030 ?editTangents@spline_authoring@frame@@ 140001030 f frame_geometry:spline_authoring.cpp.obj"""
        code = bytearray(64)
        for at in (2, 20, 32):
            struct.pack_into('<Bi', code, at, 0xe8, 48 - at - 5)
        self.assertTrue(inlined_tangent_calls(native, code))
        for at in (2, 20):
            wrong = code.copy()
            wrong[at + 1] += 1
            self.assertFalse(inlined_tangent_calls(native, wrong))
        self.assertFalse(inlined_tangent_calls(native.replace('spline_authoring.cpp', 'other.cpp'), code))
        self.assertFalse(inlined_tangent_calls(native, code[:22]))

    def test_spline_adapters_require_live_consumers_and_native_algorithms(self):
        pc = {'frame::' + name for name in ('spline_authoring::editTangents', 'spline_edit::setVertexHandles',
              'spline_authoring::TangentCarry::apply', 'spline_edit::ControlDrag::setHandle', 'spline_edit::ControlDrag::apply',
              'editor::SplineSelectionState::click', 'spline_authoring::splitSegment', 'spline_authoring::ControlInsert::split',
              'cage_resolver::resolveCage', 'cage_resolver::resolveCageCells',
              'surface_builder::classifyQuad', 'surface_builder::classifySurfaceCell',
              'spline_authoring::planSplineCopies', 'spline_authoring::applySplineCopyOrExtrude',
              'spline_line_cut::execute', 'editor::cutSplineInView', 'validSplineBoundaries', 'decodeSplineBlob')}
        objects = {'spline_authoring.cpp', 'spline_edit.cpp', 'spline_patch.cpp', 'spline_line_cut.cpp',
                   'cage_resolver.cpp', 'spline_generators.cpp', 'surface_builder.cpp'}
        abi = {'frame_wasm_spline_' + name for name in
               ('tangent_ends', 'set_soft', 'carry_handles', 'transform_v1', 'shape_v1', 'delete_elements', 'set_sequence', 'insert_v1', 'line_cut', 'extrude_v1')}
        abi.update({'frame_wasm_spline_surface_kinds', 'frame_wasm_cage_resolve',
                    'frame_wasm_cage_translated_rings', 'frame_wasm_cage_ring_candidate'})
        reader = 'frame::(anonymous namespace)::readBoundaries'
        pc.add(reader)
        web = {'frame::spline_authoring::ControlInsert::split', reader}
        rows = require_spline_links(pc, web, objects, abi, abi, abi)
        native = """ 0001:0000 ?resolveSplineCells@frame@@YA?AV?$vector@USplineCell@frame@@ 140001000 f spline_patch.cpp.obj
 0001:0010 ?resolveCage@cage_resolver@frame@@ 140001010 f cage_resolver.cpp.obj"""
        code = bytearray(32)
        struct.pack_into('<Bi', code, 2, 0xe8, 9)
        self.assertTrue(inlined_resolver_calls(native, code))
        self.assertFalse(inlined_resolver_calls(native.replace('SplineCell@', 'Other@'), code))
        code[3] += 1
        self.assertFalse(inlined_resolver_calls(native, code))
        resolver = (pc - {'frame::cage_resolver::resolveCageCells'}) | {'frame::resolveSplineCells'}
        present = web | {'frame::cage_resolver::resolveCage'}
        call = require_spline_links(resolver, present, objects, abi, abi, abi, resolver_calls=True)
        self.assertFalse(call['splineResolver']['desktopCallerStandalone'])
        for consumers, evidence in ((present, False), (web, True)):
            with self.assertRaisesRegex(ValueError, 'splineResolver'):
                require_spline_links(resolver, consumers, objects, abi, abi, abi, resolver_calls=evidence)
        folded = pc - {'frame::spline_edit::setVertexHandles'}
        both = web | {'frame::spline_authoring::editTangents'}
        for present, evidence in [(both, False), (web, True)]:
            with self.assertRaisesRegex(ValueError, 'tangentEdit'):
                require_spline_links(folded, present, objects, abi, abi, abi, tangent_calls=evidence)
        inline = require_spline_links(folded, both, objects, abi, abi, abi, tangent_calls=True)
        self.assertFalse(inline['tangentEdit']['desktopCallerStandalone'])
        self.assertEqual(set(rows), {'tangentEdit', 'tangentCarry', 'splineBoundary', 'splineSplit', 'splineCut', 'splineCopy',
                                     'splineClassification', 'splineResolver'})
        for key in ('splineClassification', 'splineResolver'):
            with self.assertRaisesRegex(ValueError, key):
                require_spline_links(pc - {rows[key]['implementation']}, web, objects, abi, abi, abi)
        for symbol in ['frame::spline_authoring::planSplineCopies', 'frame::spline_authoring::applySplineCopyOrExtrude']:
            with self.assertRaisesRegex(ValueError, 'splineCopy'):
                require_spline_links(pc - {symbol}, web, objects, abi, abi, abi)
        self.assertTrue(rows['splineSplit']['desktopStandalone'])
        self.assertTrue(rows['splineSplit']['wasmStandalone'])
        for symbol in ['frame::spline_authoring::ControlInsert::split', 'frame::spline_authoring::splitSegment', 'frame::editor::SplineSelectionState::click']:
            with self.assertRaisesRegex(ValueError, 'splineSplit'):
                require_spline_links(pc - {symbol}, web, objects, abi, abi, abi)
        with self.assertRaisesRegex(ValueError, 'splineSplit'):
            require_spline_links(pc, set(), objects, abi, abi, abi)
        for name in abi:
            with self.assertRaisesRegex(ValueError, 'Missing linked spline'):
                require_spline_links(pc, web, objects, abi, abi, abi - {name})
        with self.assertRaisesRegex(ValueError, 'splineCut'):
            require_spline_links(pc - {'frame::editor::cutSplineInView'}, web, objects, abi, abi, abi)
        with self.assertRaisesRegex(ValueError, 'splineBoundary'):
            require_spline_links(pc - {'frame::validSplineBoundaries'}, web, objects, abi, abi, abi)
        with self.assertRaisesRegex(ValueError, 'splineBoundary'):
            require_spline_links(pc, web, objects, abi, abi, abi - {'frame_wasm_spline_shape_v1'})
        for native, browser in ((pc - {reader}, web), (pc, web - {reader})):
            with self.assertRaisesRegex(ValueError, 'splineBoundary'):
                require_spline_links(native, browser, objects, abi, abi, abi)

    def test_names_and_exports_do_not_prove_one_implementation(self):
        links = dict(summary=dict(sameCode=True, sameWasm=True, position=True), units=[])
        row = dict(operation='transform.set', route='portable single-root position', disposition='shared',
                   owners=[dict(file='index.html'), dict(file='native/wasm/adapter.cpp')])
        with self.assertRaisesRegex(ValueError, 'Missing shared source'):
            architecture([row], links, {}, {})
        links['summary']['sameCode'] = False
        with self.assertRaisesRegex(ValueError, 'shipping maps'):
            architecture([], links, {}, {})

    def test_source_volumes_separate_implementations_from_headers_and_standalone_shaders(self):
        index = dict(blocks=[dict(language='js', bodyBytes=5), dict(language='wgsl', bodyBytes=17)])
        units = [dict(path='native/src/math.cpp', sourceList='CORE'),
                 dict(path='native/src/editor/bus.cpp', sourceList='EDITOR'),
                 dict(path='native/wasm/bridge.cpp', sourceList=None),
                 dict(path='native/src/io/host.cpp', sourceList='HOST_IO')]
        sources = {row['path']: 'Ω' for row in units}
        sources.update({'native/src/api.hpp': 'abc', 'plugins/example/plugin.js': 'separate'})
        self.assertEqual(source_bytes(sources, index, units),
                         dict(commonCpp=4, wasmAdapterCpp=2, desktopCpp=2, headers=3, applicationJs=5))
        bridge = 'const {FrameWasmCore,measureClearance}=(()=>{ /* Ω */ return {FrameWasmCore:api,measureClearance};})();'
        sources['index.html'] = 'prelude\n' + bridge + '\nrest'
        self.assertEqual(source_bytes(sources, index, units)['frameWasmCore'], len(bridge.encode('utf-8')))
        old = trend(dict(stage='before', revision='abc', artifacts={'Frame.exe': dict(bytes=44)}))
        self.assertIsNone(old['performance'])
        self.assertIsNone(old['sourceBytes'])
        self.assertEqual(old['deliveryBytes'], {'Frame.exe': 44})

    def test_direct_writer_alters_census_even_with_same_call_count(self):
        code = "button.onclick = () => { node(id).parent = parent; commit(); };"
        original = scan_text(code)
        edited = scan_text(code.replace('= parent;', '= null;'))
        extra = scan_text(code.replace('commit();', 'selected.clear(); commit();'))
        def counts(scan):
            return census(scan, {}, INDEX)
        self.assertEqual(counts(original)['sites'], counts(edited)['sites'])
        self.assertNotEqual(counts(original)['sitesSHA256'], counts(edited)['sitesSHA256'])
        self.assertEqual(counts(extra)['sites']['mutator'], counts(original)['sites']['mutator'] + 1)
        rows = list(lexical_rows(original, INDEX, []))
        self.assertTrue(any(r['operation'] == 'node(id).parent' and r['route'] == 'button.onclick' for r in rows))

    def test_native_bypass_and_command_are_independent(self):
        scan = scan_text('''void menu() {
            bus.registerCommand({"edit.history", "History", {}}, [](auto a){ return scene.undo(); });
            if (keyPressed == 'Z') scene.undo();
            switch (action) { case Event::Undo: scene.undo(); break; }
            // scene.undo();
            const char* example = "scene.undo();";
        }''', 'cpp')
        self.assertEqual(len(scan.registrations['native', 'edit.history']), 1)
        routes = [r['route'] for r in lexical_rows(scan, INDEX, []) if r['operation'] == 'scene.undo']
        self.assertEqual(len(routes), 3)
        self.assertIn('edit.history', routes)
        self.assertIn('case Event::Undo', routes)
        self.assertTrue(any('keyPressed' in r for r in routes))

    def test_named_worker_reference(self):
        scan = scan_text("new Blob([prefix(),';onmessage=',parseWorker.toString()]);")
        self.assertEqual(scan.embedded[0][2], ';onmessage=parseWorker')
        scan.parse(*scan.embedded[0])
        self.assertFalse(scan.recoveries)

    def test_workers_and_multiple_writes_on_one_line(self):
        scan = scan_text("new Blob(['onmessage=e=>{a.x=0;a.x=1;}']);")
        self.assertEqual(len(scan.embedded), 1)
        scan.parse(*scan.embedded[0])
        writes = [site for scope in scan.scopes for site in scope['sites'] if site[2] == 'write' and site[3] == 'a.x']
        self.assertEqual(len(writes), 2)
        self.assertNotEqual(writes[0][1], writes[1][1])

    def test_same_shape_is_independent_of_required_order(self):
        def descriptor(required, hint):
            return dict(inputSchema={'required':required, 'properties':{'x':{}, 'y':{}}},
                        annotations=dict(readOnlyHint=hint))
        x = descriptor(['x', 'y'], True)
        self.assertEqual(differences(x, descriptor(['y', 'x'], True)), [])
        self.assertEqual(differences(x, descriptor(['x'], False)), ['schema', 'required', 'readOnlyHint'])

    def test_operation_registration_uses_the_live_catalogue(self):
        scan = scan_text('void f(){bus.registerCommand(Operation::Batch, executor);}', 'cpp')
        self.assertEqual(len(scan.registrations['native', 'api.batch']), 1)
        with self.assertRaisesRegex(ValueError, 'Unknown catalogue operation'):
            scan_text('void f(){bus.registerCommand(Operation::NotACommand, executor);}', 'cpp')

    def test_unknown_dynamic_registration_fails_closed(self):
        with self.assertRaisesRegex(ValueError, 'dynamic registerCommand'):
            scan_text('void a(){bus.registerCommand({variable, "desc", {}}, executor);}', 'cpp')

    def test_new_command_enters_union_before_review(self):
        table = 'const commandCatalog=(()=>{return {"example.new":[1,"Test",{},false]};})();'
        self.assertFalse(scan_text(table).registrations)
        scan = scan_text(table + 'bindFrameCommands(commandCatalog, tools, collaboration, sessionBridge.exec, runBatch);')
        live = {'web':[], 'native':[{'name':'example.live'}]}
        _, names, problems = command_union(scan, {'example.old':'U2'}, live)
        self.assertEqual(names, {'example.old','example.new','example.live'})
        self.assertIn('unassigned command example.new', problems)
        self.assertIn('unassigned command example.live', problems)

    def test_new_parse_gap_requires_review(self):
        scan = scan_text('function edit() { ??? }')
        with self.assertRaisesRegex(ValueError, 'Unreviewed parser recovery'):
            list(review_recoveries(scan, {'index.html':'function edit() { ??? }'}))

    def test_orient_link_proof_requires_consumer_objects_and_wasm_export(self):
        pc = {'frame::SceneStore::evaluatedFrame'}
        web = set()
        objects = {'pure_math.cpp', 'scene_evaluation.cpp'}
        functions = {'frame_wasm_target_orient'}
        exports = ['frame_wasm_target_orient']
        refs = {'frame_wasm_target_orient'}
        proof = require_orient_links(pc, web, objects, functions, exports, refs)
        self.assertEqual(proof['desktop'], 'frame::SceneStore::evaluatedFrame')
        self.assertEqual(proof['implementation'], 'frame::orientTargetWorldFrame')
        self.assertEqual(proof['wasmExport'], 'frame_wasm_target_orient')
        self.assertFalse(proof['orientStandalone'])
        self.assertFalse(proof['wasmOrientStandalone'])
        with self.assertRaises(ValueError):
            require_orient_links(set(), web, objects, functions, exports, refs)
        with self.assertRaises(ValueError):
            require_orient_links(pc, web, {'scene_evaluation.cpp'}, functions, exports, refs)
        with self.assertRaises(ValueError):
            require_orient_links(pc, web, {'pure_math.cpp'}, functions, exports, refs)
        with self.assertRaises(ValueError):
            require_orient_links(pc, web, objects, set(), exports, refs)
        with self.assertRaises(ValueError):
            require_orient_links(pc, web, objects, functions, [], refs)
        with self.assertRaises(ValueError):
            require_orient_links(pc, web, objects, functions, exports, set())

    def test_pe_timestamp_zero_padded_8_hex_digits(self):
        pe = bytearray(0x200)
        pe[0:2] = b'MZ'
        struct.pack_into('<I', pe, 60, 0x80)
        pe[0x80:0x84] = b'PE\0\0'
        struct.pack_into('<HIIIH', pe, 0x86, 1, 0x01234567, 0, 0, 0x10)
        struct.pack_into('<8sIIII', pe, 0x80 + 24 + 0x10, b'.text\0\0\0', 4, 0x1000, 4, 0x180)
        pe[0x180:0x184] = b'\x90\x90\x90\xc3'
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / 'sample.exe'
            exe.write_bytes(pe)
            self.assertEqual(len(pe_text(exe, 'Timestamp is 01234567 (stub)\n')), 64)
            with self.assertRaises(ValueError):
                pe_text(exe, 'Timestamp is 01234568 (stub)\n')

    def test_exe_image_rejects_tampered_core_id_and_overlay(self):
        core_id = 'a' * 64
        from base64 import b64encode
        wasm = b'\x00asm\x01\x00\x00\x00'
        pe = bytearray(0x200)
        pe[0:2] = b'MZ'
        struct.pack_into('<I', pe, 60, 0x80)
        pe[0x80:0x84] = b'PE\0\0'
        struct.pack_into('<HIIIH', pe, 0x86, 2, 0x65000000, 0, 0, 0x10)
        struct.pack_into('<8sIIII', pe, 0x80 + 24 + 0x10, b'.text\0\0\0', 4, 0x1000, 4, 0x180)
        struct.pack_into('<8sIIII', pe, 0x80 + 24 + 0x10 + 40, b'.rdata\0\0', 64, 0x2000, 64, 0x190)
        pe[0x180:0x184] = b'\x90\x90\x90\xc3'
        pe[0x190:0x190 + 64] = core_id.encode('ascii')

        from hashlib import sha256
        html = (b'<meta name="frame-wasm" content="sha256-' + b64encode(sha256(wasm).digest()) + b'">'
                b'<script id="frame-core" type="text/plain">' + b64encode(gzip.compress(wasm)) + b'</script>')
        def build_overlay(html_payload):
            gz_html = gzip.compress(html_payload)
            base = len(pe)
            blob = gz_html
            pkg_name = b'web-exporter'
            pkg_rec = struct.pack('<IIQQII', len(pkg_name), 0, 0, len(blob), 0, 1) + pkg_name
            f1_name = b'index.html'
            f1_rec = struct.pack('<IIQQQQ', len(f1_name), 1, 0, len(gz_html), len(html_payload), 0) + f1_name
            directory = b'FRMD' + struct.pack('<IIIII', 1, 0, 1, 1, 0) + pkg_rec + f1_rec
            footer = b'FRMP0001' + struct.pack('<QQQQQQQ', base, len(blob), len(blob), len(directory), 0, 0, 0)
            return bytes(pe) + blob + directory + footer

        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / 'Frame.exe'
            exe.write_bytes(build_overlay(html))
            verify_exe_image(exe, core_id, html_bytes=html, wasm_bytes=wasm)
            # Tamper overlay html
            exe.write_bytes(build_overlay(b'<html>stale</html>'))
            with self.assertRaises(ValueError):
                verify_exe_image(exe, core_id, html_bytes=html, wasm_bytes=wasm)
            # Tamper .rdata coreSourceId
            bad_pe = bytearray(build_overlay(html))
            bad_pe[0x190:0x190 + 64] = (b'b' * 64)
            exe.write_bytes(bad_pe)
            with self.assertRaises(ValueError):
                verify_exe_image(exe, core_id, html_bytes=html, wasm_bytes=wasm)

    def test_wasm_sizes_include_framing_and_skip_imports(self):
        # Import a.b, export the sole local function as f, with two custom sections.
        header = b'\x00asm\x01\x00\x00\x00'
        custom = b'\x00\x02\x01x'
        module = (header + custom + b'\x01\x04\x01\x60\x00\x00' +
                  b'\x02\x07\x01\x01a\x01b\x00\x00' + b'\x03\x02\x01\x00' +
                  b'\x07\x05\x01\x01f\x00\x01' + custom)
        code = b'\x0a\x04\x01\x02\x00\x0b'
        layout = wasm_layout(module + code)
        self.assertEqual(layout['exports'], {'f': 1})
        self.assertEqual(layout['bodies'], {1: 2})
        self.assertEqual(layout['sections'][0], 2 * len(custom))
        self.assertEqual(layout['sections'][10], len(code))
        self.assertEqual(sum(layout['sections'].values()), len(module + code) - len(header))
        for bad in (b'', b'\x0a\x01\x00', b'\x0a\x02\x01\x03', b'\x0a\x03\x01\x01\x00',
                    b'\x0a\x05\x01\x02\x00\x0b\x00'):
            with self.assertRaises(ValueError):
                wasm_layout(module + bad)

    def test_wasm_symbol_map_binding_rejects_stale_symbols(self):
        # Minimal valid WASM module: 1 type ()->(), 1 function, 1 export frame_wasm_ok -> idx 0.
        type_sec = bytes([1, 4, 1, 0x60, 0, 0])
        func_sec = bytes([3, 2, 1, 0])
        exp_name = b'frame_wasm_ok'
        exp_body = bytes([1, len(exp_name)]) + exp_name + bytes([0, 0])
        exp_sec = bytes([7, len(exp_body)]) + exp_body
        code_sec = bytes([10, 4, 1, 2, 0, 0x0b])
        good_wasm = b'\x00asm\x01\x00\x00\x00' + type_sec + func_sec + exp_sec + code_sec
        verify_wasm_symbols(good_wasm, '0:frame_wasm_ok\n', ['frame_wasm_ok'])
        with self.assertRaises(ValueError):
            verify_wasm_symbols(good_wasm, '0:frame_wasm_other\n', ['frame_wasm_ok'])
        with self.assertRaises(ValueError):
            verify_wasm_symbols(good_wasm, '1:frame_wasm_ok\n', ['frame_wasm_ok'])
        empty_wasm = b'\x00asm\x01\x00\x00\x00'
        with self.assertRaises(ValueError):
            verify_wasm_symbols(empty_wasm, '0:frame_wasm_ok\n', ['frame_wasm_ok'])

    def test_patch_tier_needs_both_plans_and_browser_call(self):
        pc = {'frame::SceneStore::updateSplinePatchAutoLodViews', 'frame::fast_patch::compileFastPatchTopology',
              'frame::buildRmfRibbonPlan'}
        objects = {'scene_evaluation.cpp', 'rmf_ribbon_plan.cpp', 'fast_patch_topology.cpp'}
        abi = {'frame_wasm_fast_patch_levels_v1'}
        args = [pc, set(), objects, abi, abi, abi]
        self.assertFalse(require_patch_links(*args)['desktopStandalone'])
        inner = 'frame::fast_patch::compileTopology'
        folded = (pc - {'frame::fast_patch::compileFastPatchTopology'}) | {inner}
        self.assertEqual(require_patch_links(folded, *args[1:])['computePlan'], inner)
        with self.assertRaises(ValueError):
            require_patch_links(folded, set(), objects - {'fast_patch_topology.cpp'}, abi, abi, abi)
        for i, names in enumerate(args):
            for name in names:
                with self.assertRaises(ValueError):
                    require_patch_links(*args[:i], names - {name}, *args[i+1:])

    def test_replica_dependency_owners(self):
        pc = {'frame::SceneStore::' + name for name in ('validReplicaGraph', 'isInstanceLinkValid', 'createGeneratorWithInputs')}
        objects = {'parent_edit.cpp', 'scene_hierarchy.cpp'}
        abi = {'frame_wasm_replica_links_v1'}
        args = [pc, set(), objects, abi, abi, abi]
        self.assertFalse(require_replica_links(*args)['wasmStandalone'])
        for i, names in enumerate(args):
            for name in names:
                with self.assertRaisesRegex(ValueError, 'replica dependency'):
                    require_replica_links(*args[:i], names - {name}, *args[i+1:])

    def test_patch_control_owners(self):
        calculators = {'frame::fast_patch::' + name for name in ('cadEdgeKnots', 'sampleCadKnots', 'organicEdgeSamples', 'controlOrigin')}
        pc = calculators | {'frame::RmfRibbonDrag::begin', 'frame::RmfRibbonDrag::update',
                            'frame::render::VisBufRenderer::beginSplinePreview', 'frame::app::SplineDragPreview::draw',
                            'frame::render::Dx12SplinePatchGenerator::recordPlan'}
        objects = {'fast_patch_topology.cpp', 'rmf_ribbon_plan.cpp', 'gpu_spline_patch.cpp', 'scene_evaluation.cpp',
                   'visbuf_renderer.cpp', 'main.cpp'}
        abi = {'frame_wasm_fast_patch_jobs_v1', 'frame_wasm_spline_samples_v1', 'frame_wasm_fast_patch_controls_v1'}
        args = [pc, calculators, objects, abi, abi, abi]
        proof = require_patch_drag_links(*args)
        self.assertEqual(set(proof), {'patchIncidence', 'patchSampling', 'patchOrigin'})
        self.assertFalse(proof['patchIncidence']['previewStandalone'])
        standalone = pc | {'frame::render::Dx12SplinePatchGenerator::recordPreview'}
        self.assertTrue(require_patch_drag_links(standalone, *args[1:])['patchIncidence']['previewStandalone'])
        for i, names in enumerate(args):
            for name in names:
                with self.assertRaisesRegex(ValueError, 'patch control'):
                    require_patch_drag_links(*args[:i], names - {name}, *args[i+1:])

    def test_batch_link_evidence(self):
        validator = 'frame::editor::BatchSymbols::validate'
        step = 'frame::editor::CommandService::step'
        abi = {'frame_wasm_doc_session_batch_v1', 'frame_wasm_command_open_v1',
               'frame_wasm_command_step_v1', 'frame_wasm_command_close_v2'}
        native = (' ?check@BatchChecks@?A0x1@editor@frame@@PEAUBatchBinding@34@@Z f frame_editor:frame_ai_bridge.cpp.obj\n'
                  ' ?preflightBatchCall@?A0x1@editor@frame@@UBatchChecks@123@ f frame_editor:frame_ai_bridge.cpp.obj')
        args = [{step}, set(), {'command_service.cpp'}, abi, abi, abi, native]
        self.assertFalse(require_command_links(*args)['validatorStandalone'])
        self.assertTrue(require_command_links({step, validator}, *args[1:-1], '')['validatorStandalone'])
        for i in (0, 2, 3, 4, 5):
            with self.assertRaises(ValueError):
                require_command_links(*args[:i], set(), *args[i+1:])
        for stale in ('frame_wasm_batch_check_v1', 'frame_wasm_batch_plan_v3',
                      'frame_wasm_batch_plan_v4', 'frame_wasm_command_commit_failed_v1'):
            with self.assertRaises(ValueError):
                require_command_links(*args[:4], abi | {stale}, *args[5:])
        for needle in ('BatchBinding', 'preflightBatchCall', ' f ', 'frame_ai_bridge.cpp.obj'):
            with self.assertRaises(ValueError):
                require_command_links(*args[:-1], native.replace(needle, 'x', 1))

    def test_curve_plot_links(self):
        impl = 'frame::anim::CurvePlot::normalizeAndTriangulate'
        abi = 'frame_wasm_curves_dependency'
        args = [{impl}, set(), {'curves_dependency.cpp'}, {abi}, [abi], {abi}]
        self.assertEqual(require_curve_links(*args)['desktop'], impl)
        native = (' ??$curvesDependency@UAnimationTrack@frame@@@anim@frame@@ f i frame_ui:editor_ui_fields.cpp.obj\n'
                  ' ??R<lambda_4>@?1??triangulate@?A0x1@anim@frame@@UCurvePoint@anim@frame@@'
                  'UCurveTriangle@anim@frame@@ f frame_scene:curves_dependency.cpp.obj')
        self.assertFalse(require_curve_links(set(), *args[1:], native)['desktopStandalone'])
        for needle in ('AnimationTrack', 'UCurvePoint', ' f ', 'curves_dependency.cpp.obj', ' ??R<lambda_'):
            with self.assertRaises(ValueError):
                require_curve_links(set(), *args[1:], native.replace(needle, 'x', 1))
        for i in (0, 2, 3, 4, 5):
            with self.assertRaises(ValueError):
                require_curve_links(*args[:i], set(), *args[i+1:])

    def test_polygon_crease_link_evidence(self):
        pc = {'frame::CanonicalMesh::computeCreaseNormals'}
        obj = {'canonical_mesh.cpp'}
        abi = {'frame_wasm_poly_crease_cos', 'frame_wasm_poly_crease_normals'}
        def check(desktop, units, functions, exports, refs):
            return require_crease_links(desktop, set(), units, functions, exports, refs)
        args = [pc, obj, abi, abi, abi]
        proof = check(*args)
        self.assertEqual(set(proof['wasmExports']), abi)
        for i, required in enumerate(args):
            for name in required:
                with self.assertRaises(ValueError):
                    check(*args[:i], required - {name}, *args[i+1:])

    def test_radiance_links(self):
        loop = {'frame::io::(anonymous namespace)::scanlines'}
        pc = loop | {'frame::render::MaterialSystem::loadEnvironmentImageFromMemory'}
        abi = {'frame_wasm_decode_rgbe'}
        args = [pc, loop, {'radiance.cpp', 'material_system.cpp'}, abi, abi, abi]
        self.assertEqual(set(require_radiance_links(*args)['wasmExports']), abi)
        for i, required in enumerate(args):
            for name in required:
                with self.assertRaises(ValueError):
                    require_radiance_links(*args[:i], required - {name}, *args[i+1:])

    def test_mesh_record_links(self):
        pc = {'frame::io::writeStlTriangles', 'frame::uv_tools::measureUv'}
        abi = {'frame_wasm_write_stl', 'frame_wasm_uv_cell_stats', 'frame_wasm_uv_stats'}
        args = [pc, {'mesh_io.cpp', 'uv_tools.cpp', 'frame_ai_animation.cpp', 'frame_ai_tools.cpp'}, abi, abi, abi]
        self.assertEqual(set(require_mesh_record_links(*args)['wasmExports']), abi)
        for i, required in enumerate(args):
            for name in required:
                with self.assertRaises(ValueError):
                    require_mesh_record_links(*args[:i], required - {name}, *args[i+1:])

    def test_stock_links(self):
        pc = {'frame::editor::projectStock', 'frame::stock_audit::auditStockSheet', 'frame::editor::StockLayout::audit'}
        web = {'frame::editor::projectBrowser', 'frame::stock_audit::(anonymous namespace)::shapeToShapeDistance', 'frame::editor::StockLayout::audit'}
        abi = {'frame_wasm_stock_plan_v1', 'frame_wasm_stock_audit_v1'}
        args = [pc, web, {'ungroup.cpp', 'stock_audit.cpp', 'stock_layout.cpp', 'frame_ai_views.cpp'}, abi, abi, abi]
        self.assertEqual(set(require_stock_links(*args)['wasmExports']), abi)
        for i, required in enumerate(args):
            for name in required:
                with self.assertRaises(ValueError):
                    require_stock_links(*args[:i], required - {name}, *args[i+1:])

    def test_clearance_links(self):
        shared = {'frame::clearance::' + name for name in
                  ('nearestPrepared', 'triangleTriangleDistance', 'computeSweptClearance')}
        pc = shared | {'frame::clearance::groupParts', 'frame::clearance::normalizeDirection'}
        abi = {'frame_wasm_clearance_parts_v1', 'frame_wasm_measure_geometry_v1',
               'frame_wasm_clearance_measure_v1', 'frame_wasm_clearance_plan_v1'}
        web = shared | {'frame::clearance::groupParts', 'frame::clearance::selectProjectionCopies',
                      'frame::clearance::projectControlBox', 'frame::clearance::planClearanceQuery'}
        args = [pc, web, {'clearance_kernel.cpp', 'frame_ai_views.cpp'}, abi, abi, abi]
        self.assertEqual(set(require_clearance_links(*args)['wasmExports']), abi)
        for i, required in enumerate(args):
            for name in required:
                with self.assertRaises(ValueError):
                    require_clearance_links(*args[:i], required - {name}, *args[i+1:])

    def test_segment_links(self):
        helpers = {'frame::anim::(anonymous namespace)::solveUnitTime', 'frame::anim::evalCubicScalar'}
        abi = {'frame_wasm_anim_frame_v1'}
        args = [helpers | {'frame::AnimationTrack::evaluate', 'frame::anim::evalCubicSegment'},
                helpers | {'frame::anim::evalTrackAxis', 'frame::anim::evalCubicSegment'},
                {'animation.cpp', 'animation_eval.cpp'}, abi, abi, abi]
        self.assertTrue(require_segment_links(*args)['desktopStandalone'])
        self.assertTrue(require_segment_links(*args)['wasmStandalone'])
        for i, required in enumerate(args):
            for name in required:
                with self.assertRaises(ValueError):
                    require_segment_links(*args[:i], required - {name}, *args[i+1:])

    def test_curve_bounds_links(self):
        consumer = 'frame::AnimationTrack::extendValueBounds'
        pc = {consumer, 'frame::anim::extendAxisValueBounds'}
        abi = {'frame_wasm_curves_value_bounds'}
        args = [pc, set(), {'animation.cpp', 'animation_eval.cpp'}, abi, abi, abi]
        self.assertEqual(require_curve_bounds_links(*args)['desktop'], consumer)
        for missing in pc:
            with self.assertRaises(ValueError):
                require_curve_bounds_links(pc - {missing}, *args[1:])
        for i in (2, 3, 4, 5):
            with self.assertRaises(ValueError):
                require_curve_bounds_links(*args[:i], set(), *args[i+1:])

    def test_zoom_links(self):
        pc = {'frame::ui::EditorUi::renderStandaloneToolWindow',
              'frame::ViewportCamera::zoomAtCursor', 'frame::ViewportCamera::resolveNavigationAnchor',
              'frame::pickVisibleSplineWorldPoint', 'frame::projectedChordParameter', 'frame::navigationPlaneMm',
              'frame::pickProjectedChord', 'frame::navigationWinner', 'frame::ViewportCamera::resolveSceneAnchor'}
        abi = {'frame_wasm_uv_view', 'frame_wasm_cursor_zoom', 'frame_wasm_navigation_plane_v1',
               'frame_wasm_pick_chord_v1', 'frame_wasm_navigation_winner_v1'}
        objects = {'pure_math.cpp', 'viewport_camera.cpp', 'editor_ui_windows.cpp'}
        proof = require_zoom_links(pc, set(), objects, abi, list(abi), abi)
        self.assertEqual(set(proof), {'uvView', 'cursorZoom', 'navigationPlane', 'chordParameter',
                                      'navigationChord', 'navigationWinner'})
        for missing in abi:
            with self.assertRaises(ValueError):
                require_zoom_links(pc, set(), objects, abi, list(abi), abi - {missing})
        folded = {'frame::pickProjectedChord', 'frame::navigationWinner'}
        linked = require_zoom_links(pc - folded, set(), objects, abi, list(abi), abi)
        for key in ('navigationChord', 'navigationWinner'):
            self.assertTrue(proof[key]['desktopStandalone'])
            self.assertFalse(linked[key]['desktopStandalone'])
        for missing in pc - folded:
            with self.assertRaises(ValueError):
                require_zoom_links(pc - {missing}, set(), objects, abi, list(abi), abi)
        for missing in objects:
            with self.assertRaises(ValueError):
                require_zoom_links(pc, set(), objects - {missing}, abi, list(abi), abi)

    def test_project_link_proof_requires_objects_symbol_and_wasm_export(self):
        pc = {'frame::editor::ai_detail::registerViewAndDiagnostics'}
        web = {'frame::projectPointMm'}
        objects = {'pure_math.cpp', 'viewport_camera.cpp', 'frame_ai_views.cpp'}
        functions = {'frame_wasm_doc_session_exec_v1'}
        exports = ['frame_wasm_doc_session_exec_v1']
        refs = {'frame_wasm_doc_session_exec_v1'}
        proof = require_project_links(pc, web, objects, functions, exports, refs)
        self.assertEqual(proof['desktop'], 'frame::editor::ai_detail::registerViewAndDiagnostics')
        self.assertEqual(proof['implementation'], 'frame::projectPointMm')
        self.assertEqual(proof['wasmExport'], 'frame_wasm_doc_session_exec_v1')
        self.assertFalse(proof['projectStandalone'])
        with self.assertRaises(ValueError):
            require_project_links(set(), web, objects, functions, exports, refs)
        with self.assertRaises(ValueError):
            require_project_links(pc, web, {'pure_math.cpp'}, functions, exports, refs)
        with self.assertRaises(ValueError):
            require_project_links(pc, web, objects, set(), exports, refs)

    def test_lto_change_parent_helper_requires_code_symbol_and_ungroup_obj(self):
        good = (
            ' 0001:00625c10       '
            '??R<lambda_3>@?1??changeParent@editor@frame@@YA?AW4ParentResult@23@'
            'V?$span@$$CBUParentFrame@editor@frame@@$0?0@std@@0AEAUParentChange@23@@Z@QEBA@0@Z '
            '0000000140626c10 f   frame_scene:ungroup.cpp.obj'
        )
        self.assertTrue(has_lto_parent_helper(good))
        self.assertTrue(has_lto_parent_helper(good.replace('UParentChange@23@@', 'UParentChange@editor@frame@@')))
        self.assertFalse(has_lto_parent_helper(good.replace(' f   ', '     ').replace('0001:', '0002:').replace('??R', '$unwind$??R')))
        self.assertFalse(has_lto_parent_helper(good.replace(':ungroup.cpp.obj', ':other.cpp.obj')))
        self.assertFalse(has_lto_parent_helper(good.replace('UParentChange@23@@', 'UOther@23@@')))
        self.assertFalse(has_lto_parent_helper(good.replace('??changeParent@editor@frame@@', '??other@editor@frame@@')))

    def test_rescale_link_proof_requires_objects_symbol_and_wasm_export(self):
        pc = {'frame::SceneStore::rescaleSelectedOrScene'}
        objects = {'rescale.cpp', 'scene_hierarchy.cpp'}
        functions = {'frame_wasm_plan_rescale_v1'}
        exports = ['frame_wasm_plan_rescale_v1']
        refs = {'frame_wasm_plan_rescale_v1'}
        proof = require_rescale_links(pc, set(), objects, functions, exports, refs)
        self.assertEqual(proof['implementation'], 'frame::editor::planRescale')
        self.assertEqual(proof['wasmExport'], 'frame_wasm_plan_rescale_v1')
        with self.assertRaises(ValueError):
            require_rescale_links(set(), set(), objects, functions, exports, refs)
        with self.assertRaises(ValueError):
            require_rescale_links(pc, set(), {'scene_hierarchy.cpp'}, functions, exports, refs)
        with self.assertRaises(ValueError):
            require_rescale_links(pc, set(), objects, set(), exports, refs)

    def test_numeric_expression_requires_parser_field_and_abi(self):
        abi, parser = 'frame_wasm_eval_expr', 'frame::parseFiniteExpression'
        args = [{parser}, set(), {'pure_math.cpp', 'editor_ui_frame.cpp'}, {abi}, [abi], {abi}]
        self.assertEqual(require_expression_links(*args)['wasmExport'], abi)
        for i in (0, 2, 3, 4, 5):
            with self.assertRaises(ValueError):
                require_expression_links(*args[:i], set(), *args[i + 1:])

    def test_affine_inverse_links(self):
        impl, abi = 'frame::Mat4d::tryInverseAffine', 'frame_wasm_inverse_affine_v1'
        args = [{impl}, {impl}, {'transform_edit.cpp', 'position.cpp'}, {abi}, [abi], {abi}]
        proof = require_affine_inverse_links(*args)
        self.assertEqual(proof['implementation'], impl)
        self.assertEqual(proof['wasmExport'], abi)
        for i, required in enumerate(args):
            for name in required:
                with self.assertRaises(ValueError):
                    require_affine_inverse_links(*args[:i], set(required) - {name}, *args[i + 1:])

    def test_transform_edit_links(self):
        pc = {'frame::editor::transform::computeCoordPose',
              'frame::editor::transform::buildNumericDelta',
              'frame::editor::transform::buildTransformApplyDelta',
              'frame::editor::transform::planObjectDelta',
              'frame::editor::transform::planLiveBatch',
              'frame::editor::transform::planAutoPivot',
              'frame::editor::transform::planTransformBatch',
              'frame::editor::transform::resolveTransformEdit'}
        objects = {'transform_edit.cpp', 'frame_ai_editing.cpp', 'editor_ui_fields.cpp',
                   'scene_hierarchy.cpp', 'scene_history.cpp'}
        abis = {'frame_wasm_rigid_frame_v1', 'frame_wasm_euler_xyz_v1', 'frame_wasm_axis_rotation_v1', 'frame_wasm_matrix_product_v1',
                'frame_wasm_transform_point_v1', 'frame_wasm_vector_v1',
                'frame_wasm_dot_v1', 'frame_wasm_determinant_v1',
                'frame_wasm_values_equal_v1',
                'frame_wasm_roundoff_tolerance_v1', 'frame_wasm_min_scale_size_v1', 'frame_wasm_coord_pose_v1',
                'frame_wasm_transform_delta_v1', 'frame_wasm_apply_object_delta_v1',
                'frame_wasm_doc_session_exec_v1', 'frame_wasm_auto_pivot_v1',
                'frame_wasm_transform_plan_v1', 'frame_wasm_transform_replay_v1'}
        args = [pc, set(), objects, abis, list(abis), abis]
        proof = require_transform_edit_links(*args)
        self.assertEqual(proof['implementation'], 'frame::editor::transform::computeCoordPose')
        self.assertEqual(set(proof['desktopOperations']), pc)
        self.assertEqual(set(proof['wasmExports']), abis)
        for i in (0, 2, 3, 4, 5):
            for missing in args[i]:
                with self.subTest(stage=i, missing=missing), self.assertRaises(ValueError):
                    require_transform_edit_links(*args[:i], set(args[i]) - {missing}, *args[i + 1:])
        with self.assertRaises(ValueError):
            require_transform_edit_links(pc, set(), objects, abis, list(abis) + ['frame_wasm_plan_live_batch_v1'], abis)

    def test_property_links(self):
        pc = {'frame::editor::property::planPropertyEdits',
              'frame::editor::property::resolvePropertyEdit',
              'frame::editor::property::finishPropertyPaint'}
        objects = {'property_edit.cpp', 'scene_properties.cpp', 'scene_history.cpp'}
        abis = {'frame_wasm_property_plan_v1', 'frame_wasm_property_replay_v1'}
        args = [pc, set(), objects, abis, list(abis), abis]
        proof = require_property_links(*args)
        self.assertEqual(proof['implementation'], 'frame::editor::property::planPropertyEdits')
        self.assertEqual(set(proof['desktopOperations']), pc)
        self.assertEqual(set(proof['wasmExports']), abis)
        for i in (0, 2, 3, 4, 5):
            for missing in args[i]:
                with self.subTest(stage=i, missing=missing), self.assertRaises(ValueError):
                    require_property_links(*args[:i], set(args[i]) - {missing}, *args[i + 1:])

    def test_numeric_scrub_link_proof_requires_objects_symbols_and_wasm_stages(self):
        pc = {'frame::editor::advanceNumericScrub', 'frame::editor::numericStepFor', 'frame::editor::numericEdit'}
        objects = {'numeric_scrub.cpp', 'editor_ui_frame.cpp'}
        abis = {'frame_wasm_numeric_scrub_step_v2', 'frame_wasm_numeric_step_v1', 'frame_wasm_numeric_edit_v1'}
        args = [pc, set(), objects, abis, list(abis), abis]
        proof = require_numeric_scrub_links(*args)
        self.assertEqual(proof['implementation'], 'frame::editor::advanceNumericScrub')
        self.assertEqual(proof['wasmExport'], 'frame_wasm_numeric_scrub_step_v2')
        self.assertEqual(set(proof['desktopOperations']), pc)
        self.assertEqual(set(proof['wasmExports']), abis)
        for i in (0, 2, 3, 4, 5):
            for missing in args[i]:
                with self.subTest(stage=i, missing=missing), self.assertRaises(ValueError):
                    require_numeric_scrub_links(*args[:i], set(args[i]) - {missing}, *args[i + 1:])

    def test_lto_place_position_helper_requires_code_symbol_and_position_obj(self):
        good = (
            ' 0001:006298a0       '
            '??R<lambda_1>@?1??placePosition@editor@frame@@YA?AW4PositionResult@23@'
            'AEBUMat4d@3@0UVec3d@3@IN_NAEAUPositionChange@23@@Z@QEBA@I@Z '
            '000000014062a8a0 f   frame_scene:position.cpp.obj'
        )
        self.assertTrue(has_lto_position_helper(good))
        self.assertTrue(has_lto_position_helper(good.replace('UPositionChange@23@@', 'UPositionChange@editor@frame@@')))
        self.assertFalse(has_lto_position_helper(good.replace(' f   ', '     ').replace('0001:', '0002:').replace('??R', '$unwind$??R')))
        self.assertFalse(has_lto_position_helper(good.replace(':position.cpp.obj', ':other.cpp.obj')))
        self.assertFalse(has_lto_position_helper(good.replace('UPositionChange@23@@', 'UOther@23@@')))
        self.assertFalse(has_lto_position_helper(good.replace('??placePosition@editor@frame@@', '??other@editor@frame@@')))

        pc = {'frame::editor::ai_detail::registerCollaborationAndData',
              'frame::editor::creation::validateAndNormalizeParams'}
        web = {'frame::editor::fields::validateWriteBatch'}
        objects = {'fields_contract.cpp', 'frame_ai_collaboration.cpp', 'creation_edit.cpp'}
        abis = ['frame_wasm_field_validate_text_v1',
                'frame_wasm_field_write_preflight_v1',
                'frame_wasm_field_native_options_v2',
                'frame_wasm_field_validate_number_v1']
        proof = require_fields_links(pc, web, objects, set(abis), abis, set(abis))
        self.assertEqual(proof['wasmExports'], abis)
        self.assertTrue(proof['wasmBatchStandalone'])
        with self.assertRaises(ValueError):
            require_fields_links(pc - {proof['parameterConsumer']}, web, objects, set(abis), abis, set(abis))
        with self.assertRaises(ValueError):
            require_fields_links(pc, web, objects, set(abis), abis, set(abis[:-1]))
        with self.assertRaises(ValueError):
            require_fields_links(set(), web, objects, set(abis), abis, set(abis))
        with self.assertRaises(ValueError):
            require_fields_links(pc, web, {'frame_ai_collaboration.cpp'}, set(abis), abis, set(abis))
        with self.assertRaises(ValueError):
            require_fields_links(pc, web, objects, set(abis[:2]), abis, set(abis))

    def test_transfer_paths_need_decisions_and_product_callers(self):
        pc = {'frame::SceneStore::beginTransfer', 'frame::SceneStore::enforceHistoryBudget',
              'frame::doc::search', 'frame::doc::referenceStatus', 'frame::doc::references', 'frame::doc::replacement', 'frame::doc::admission',
              'frame::editor::ai_detail::registerViewAndDiagnostics', 'frame::hash::importHashToScene',
              'frame::editor::author::remapAuthorRefsArray', 'frame::io::FileInstanceManager::localizeFileInstance',
              'frame::Mat4d::tryInverseAffine', 'frame::SceneStore::bakeGeneratorToEntities',
              'frame::editor::instanceTarget', 'frame::SceneStore::replayHistory',
              'frame::InstanceParams::applySource', 'frame::editor::registerCanonicalFrameAiCommands',
              'frame::editor::author::mergeAuthorEnvelopes', 'frame::AuthorTransfer::prepare',
              'frame::editor::author::AuthorClosure::follow', 'frame::editor::author::AuthorClosure::include',
              'frame::editor::planDrop', 'frame::SceneStore::reparentOrReorderRootsWithUndo'}
        objects = {'command_service.cpp', 'documentation.cpp', 'author_contract.cpp', 'ungroup.cpp', 'file_instance.cpp',
                   'scene_instances.cpp', 'scene_hierarchy.cpp', 'parent_edit.cpp'}
        abi = {'frame_wasm_doc_session_history_v1', 'frame_wasm_doc_session_exec_v1', 'frame_wasm_doc_v1', 'frame_wasm_write_instance_v1', 'frame_wasm_instance_local_v1', 'frame_wasm_instance_source_v1', 'frame_wasm_author_transform_v1',
               'frame_wasm_move_rows_v1'}
        web = {'frame::Mat4d::tryInverseAffine', 'frame::doc::references'}
        for missing in web:
            with self.assertRaises(ValueError):
                require_transfer_links(pc, web - {missing}, objects, abi, abi, abi)
        proof = require_transfer_links(pc, web, objects, abi, abi, abi)
        self.assertEqual(set(proof), {'authorClosure', 'authorMerge', 'browserDrop',
                                      'historyCut', 'docSearch', 'docEdit', 'docRefs', 'docStatus', 'docAppend',
                                      'scopedRefs', 'instanceSource', 'instanceLocal', 'instanceBinding'})
        for missing in objects:
            with self.assertRaises(ValueError):
                require_transfer_links(pc, web, objects - {missing}, abi, abi, abi)
        for missing in pc:
            with self.assertRaises(ValueError):
                require_transfer_links(pc - {missing}, web, objects, abi, abi, abi)
        for missing in abi:
            with self.assertRaises(ValueError):
                require_transfer_links(pc, web, objects, abi, abi, abi - {missing})
        with self.assertRaises(ValueError):
            require_transfer_links(pc, web, objects, abi, abi | {'frame_wasm_doc_status_v1'}, abi)

        # Exercise the same inlining as the Scene Doc Release build.
        search_guards = {'frame::editor::ai_detail::registerViewAndDiagnostics::bind<u32>', 'frame::SceneDocStore::text', 'frame::hash::utf16Units'}
        inlined = (pc - {'frame::doc::search'}) | search_guards
        search = require_transfer_links(inlined, web, objects, abi, abi, abi)['docSearch']
        self.assertFalse(search['desktopStandalone'])
        self.assertEqual(set(search['supportingSymbols']), search_guards)
        for missing in search_guards:
            with self.assertRaisesRegex(ValueError, 'docSearch'):
                require_transfer_links(inlined - {missing}, web, objects, abi, abi, abi)
        guards = {'frame::doc::admission', 'frame::doc::replacement', 'frame::doc::referenceStatus'}
        support = {'frame::hash::utf16Units', 'frame::SceneDocStore::setText',
                   'frame::hash::validSceneDocumentation', 'frame::SceneDocStore::utf16CodeUnitCount'}
        linked = (pc - guards) | support
        folded_docs = require_transfer_links(linked, web, objects, abi, abi, abi)
        for key in ('historyCut', 'docAppend', 'docEdit', 'docStatus'):
            self.assertFalse(folded_docs[key]['desktopStandalone'])
            self.assertEqual(len(folded_docs[key]['supportingSymbols']), 2)
        for missing in support:
            with self.assertRaises(ValueError):
                require_transfer_links(linked - {missing}, web, objects, abi, abi, abi)
        templated = (linked - {'frame::doc::references'}) | {'frame::doc::referencesIn'}
        proof = require_transfer_links(templated, web, objects, abi, abi, abi)
        self.assertEqual(proof['docRefs']['supportingSymbols'], ['frame::doc::referencesIn'])
        with self.assertRaises(ValueError):
            require_transfer_links(templated - {'frame::doc::referencesIn'}, web, objects, abi, abi, abi)

        native = """ 0001:0000 ?prepare@AuthorTransfer@frame@@ 140001000 f scene:scene_store.cpp.obj
 0001:0020 ?validateAuthorJsonValue@author@editor@frame@@ 140001020 f scene:author_contract.cpp.obj
 0001:0030 ?remapAuthorRefsArray@author@editor@frame@@ 140001030 f scene:author_contract.cpp.obj
 0001:0040 ?orderAuthorRecordFields@author@editor@frame@@ 140001040 f scene:author_contract.cpp.obj"""
        code = bytearray(80)
        for at, target in ((1, 32), (8, 48), (16, 64)):
            struct.pack_into('<Bi', code, at, 0xe8, target - at - 5)
        self.assertTrue(author_merge_calls(native, code))
        self.assertFalse(author_merge_calls(native.replace('scene_store.cpp', 'bad.cpp'), code))
        for at in (1, 8, 16):
            wrong = code.copy()
            wrong[at + 1] += 1
            self.assertFalse(author_merge_calls(native, wrong))
        folded = pc - {'frame::editor::author::mergeAuthorEnvelopes'}
        parts = {'frame::editor::author::' + n for n in ('remapAuthorRefsArray', 'orderAuthorRecordFields')}
        proof = require_transfer_links(folded | parts, web | parts, objects, abi, abi, abi, merge_helper=True)
        self.assertIn('validation, remap and order', proof['authorMerge']['desktop'])
        for missing in parts:
            with self.assertRaises(ValueError):
                require_transfer_links(folded | parts, (web | parts) - {missing}, objects, abi, abi, abi, merge_helper=True)

    def test_ledger_proof_requires_the_live_admission_route(self):
        pc = {'frame::editor::author::preflightAuthorLedger'}
        objects = {'pure_math.cpp', 'author_contract.cpp', 'frame_ai_collaboration.cpp', 'hash_codec.cpp'}
        abi = {'frame_wasm_author_ledger'}
        proof = require_ledger_links(pc, set(), objects, abi, abi, abi)
        self.assertFalse(proof['wasmStandalone'])
        for slot in (0, 2, 3, 4, 5):
            args = [pc, set(), objects, abi, abi, abi]
            args[slot] = set()
            with self.assertRaisesRegex(ValueError, 'ledger'):
                require_ledger_links(*args)

    def test_author_link_proof_requires_objects_consumer_and_wasm_exports(self):
        pc = {'frame::editor::ai_detail::registerCollaborationAndData'}
        web = {'frame::editor::author::planAuthorReplace'}
        objects = {'author_contract.cpp', 'frame_value.cpp', 'frame_ai_collaboration.cpp'}
        abis = ['frame_wasm_author_validate_v1',
                'frame_wasm_author_transform_v1',
                'frame_wasm_doc_session_exec_v1',
                'frame_wasm_author_reference_status_v1']
        proof = require_author_links(pc, web, objects, set(abis), abis, set(abis))
        self.assertEqual(proof['wasmExports'], abis)
        self.assertTrue(proof['wasmPlanStandalone'])
        self.assertFalse(proof['wasmReferenceStandalone'])
        for missing in abis:
            with self.assertRaises(ValueError):
                require_author_links(pc, web, objects, set(abis), abis, set(abis) - {missing})
        with self.assertRaises(ValueError):
            require_author_links(pc, web, objects, set(abis), abis + ['frame_wasm_author_plan_replace_v1'], set(abis))
        with self.assertRaises(ValueError):
            require_author_links(set(), web, objects, set(abis), abis, set(abis))
        with self.assertRaises(ValueError):
            require_author_links(pc, web, {'frame_ai_collaboration.cpp'}, set(abis), abis, set(abis))
        with self.assertRaises(ValueError):
            require_author_links(pc, web, objects, set(abis[:2]), abis, set(abis))

    def test_u4h_solo_and_delete_link_proofs(self):
        solo_pc = {'frame::editor::solo::SoloState::set', 'frame::editor::solo::projectSoloVisibility'}
        solo_objs = {'solo_edit.cpp', 'scene_store.cpp', 'scene_instances.cpp', 'frame_ai_views.cpp'}
        solo_abis = ['frame_wasm_solo_v1', 'frame_wasm_solo_visibility_v1']
        proof = require_solo_links(solo_pc, solo_pc, solo_objs, set(solo_abis), solo_abis, set(solo_abis))
        self.assertEqual(proof['wasmExports'], solo_abis)
        with self.assertRaises(ValueError):
            require_solo_links(solo_pc, solo_pc, solo_objs, set(solo_abis), solo_abis + ['frame_wasm_visibility_v1'], set(solo_abis))
        with self.assertRaises(ValueError):
            require_solo_links(set(), solo_pc, solo_objs, set(solo_abis), solo_abis, set(solo_abis))
        del_pc = {'frame::editor::del::planDelete'}
        del_objs = {'delete_edit.cpp', 'scene_hierarchy.cpp', 'frame_ai_tools.cpp'}
        del_abis = ['frame_wasm_plan_delete_v1']
        dproof = require_delete_links(del_pc, del_pc, del_objs, set(del_abis), del_abis, set(del_abis))
        self.assertEqual(dproof['wasmExport'], 'frame_wasm_plan_delete_v1')
        with self.assertRaises(ValueError):
            require_delete_links(del_pc, del_pc, {'scene_hierarchy.cpp'}, set(del_abis), del_abis, set(del_abis))
        with self.assertRaises(ValueError):
            require_delete_links(del_pc, del_pc, del_objs, set(), [], set())

    def test_u4i_creation_link_proof(self):
        pc = {'frame::editor::creation::validateAndNormalizeParams',
              'frame::editor::creation::planCreationPlacement',
              'frame::editor::creation::validateCreateInputs',
              'frame::editor::creation::resolveCreateName'}
        objs = {'creation_edit.cpp', 'scene_creation.cpp', 'frame_ai_tools.cpp'}
        abis = ['frame_wasm_creation_catalog_v1',
                'frame_wasm_plan_creation_placement_v1',
                'frame_wasm_doc_session_exec_v1']
        proof = require_creation_links(pc, pc, objs, set(abis), abis, set(abis))
        self.assertEqual(proof['wasmExports'], abis)
        self.assertTrue(proof['wasmValidateStandalone'])
        self.assertTrue(proof['wasmPlacementStandalone'])
        for missing in abis:
            with self.assertRaises(ValueError):
                require_creation_links(pc, pc, objs, set(abis), abis, set(abis) - {missing})
        for missing in pc:
            with self.assertRaises(ValueError):
                require_creation_links(pc - {missing}, pc, objs, set(abis), abis, set(abis))
        with self.assertRaises(ValueError):
            require_creation_links(pc, pc, {'scene_creation.cpp'}, set(abis), abis, set(abis))

    def test_u4j_copy_link_proof(self):
        pc = {'frame::editor::copy::planClipboardCapture',
              'frame::editor::copy::planDuplicate',
              'frame::editor::copy::planCopyDrop',
              'frame::editor::copy::planPaste'}
        objs = {'copy_edit.cpp', 'scene_store.cpp', 'scene_hierarchy.cpp'}
        abis = ['frame_wasm_clipboard_capture_v1',
                'frame_wasm_copy_plan_v1',
                'frame_wasm_paste_plan_v1']
        proof = require_copy_links(pc, pc, objs, set(abis), abis, set(abis))
        self.assertEqual(proof['wasmExports'], abis)
        self.assertTrue(proof['wasmCaptureStandalone'])
        self.assertTrue(proof['wasmPasteStandalone'])
        for missing in abis:
            with self.assertRaises(ValueError):
                require_copy_links(pc, pc, objs, set(abis), abis, set(abis) - {missing})
        for missing in pc:
            with self.assertRaises(ValueError):
                require_copy_links(pc - {missing}, pc, objs, set(abis), abis, set(abis))
        with self.assertRaises(ValueError):
            require_copy_links(pc, pc, {'scene_store.cpp'}, set(abis), abis, set(abis))

    def test_u4k_convert_link_proof(self):
        pc = {'frame::editor::convert::planConsumedCleanup',
              'frame::editor::convert::planConvert',
              'frame::editor::convert::planConnect',
              'frame::editor::convert::bakeLocalOriginFrame'}
        objs = {'convert_edit.cpp', 'scene_hierarchy.cpp', 'frame_ai_tools.cpp'}
        abis = ['frame_wasm_plan_convert_v1',
                'frame_wasm_plan_connect_v1',
                'frame_wasm_bake_local_origin_v1']
        proof = require_convert_links(pc, pc, objs, set(abis), abis, set(abis))
        self.assertEqual(proof['wasmExports'], abis)
        self.assertTrue(proof['wasmConvertStandalone'])
        self.assertTrue(proof['wasmConnectStandalone'])
        self.assertTrue(proof['wasmOriginStandalone'])
        for missing in abis:
            with self.assertRaises(ValueError):
                require_convert_links(pc, pc, objs, set(abis), abis, set(abis) - {missing})
        for missing in pc:
            with self.assertRaises(ValueError):
                require_convert_links(pc - {missing}, pc, objs, set(abis), abis, set(abis))
        with self.assertRaises(ValueError):
            require_convert_links(pc, pc, {'scene_hierarchy.cpp'}, set(abis), abis, set(abis))

    def test_u4l_history_edit_link_proof(self):
        pc = {'frame::editor::history::resolveMaterialDelta',
              'frame::editor::history::MaterialDeltaEdit::heapBytes',
              'frame::SceneStore::enforceHistoryBudget',
              'frame::SceneStore::applyHistoryOp'}
        web = {'frame::editor::history::decodeHistoryBatch',
               'frame::editor::history::planHistoryBatch',
               'frame::SceneStore::enforceHistoryBudget'}
        objs = {'history_edit.cpp', 'scene_history.cpp', 'frame_ai_bridge.cpp'}
        abis = ['frame_wasm_doc_session_history_v1',
                'frame_wasm_doc_session_batch_v1']
        proof = require_history_edit_links(pc, web, objs, set(abis), abis, set(abis))
        self.assertEqual(proof['wasmExports'], abis)
        self.assertTrue(proof['wasmDecodeStandalone'])
        self.assertTrue(proof['wasmPackStandalone'])
        self.assertTrue(proof['wasmBudgetStandalone'])
        for missing in abis:
            with self.assertRaises(ValueError):
                require_history_edit_links(pc, web, objs, set(abis), abis, set(abis) - {missing})
        for missing in pc:
            with self.assertRaises(ValueError):
                require_history_edit_links(pc - {missing}, web, objs, set(abis), abis, set(abis))
        with self.assertRaises(ValueError):
            require_history_edit_links(pc, set(), objs, set(abis), abis, set(abis))
        for stale in ('frame_wasm_journal_v1', 'frame_wasm_journal_v2', 'frame_wasm_batch_plan_v3',
                      'frame_wasm_batch_plan_v4', 'frame_wasm_history_cut_v2', 'frame_wasm_history_pack_v1',
                      'frame_wasm_history_replay_v1', 'frame_wasm_command_commit_failed_v1'):
            with self.assertRaises(ValueError):
                require_history_edit_links(pc, web, objs, set(abis) | {stale}, abis + [stale], set(abis))

    def test_u4m_component_selection_link_proof(self):
        pc = {'frame::editor::comp_sel::validateSplineSelectionBatch',
              'frame::editor::comp_sel::traverseSplineConnected'}
        web = {'frame::editor::comp_sel::validateSplineSelectionBatch',
               'frame::editor::comp_sel::walkSplineLoop',
               'frame::editor::comp_sel::traverseSplineConnected'}
        objs = {'component_selection.cpp', 'frame_ai_tools.cpp', 'frame_ai_editing.cpp'}
        abis = ['frame_wasm_comp_validate_v1',
                'frame_wasm_comp_mode_switch_v1',
                'frame_wasm_comp_set_op_v1',
                'frame_wasm_viewport_sel_policy_v1']
        proof = require_component_selection_links(pc, web, objs, set(abis), abis, set(abis))
        self.assertEqual(proof['wasmExports'], abis)
        self.assertTrue(proof['wasmValidateStandalone'])
        self.assertTrue(proof['wasmLoopStandalone'])
        self.assertTrue(proof['wasmConnectedStandalone'])
        for missing in abis:
            with self.assertRaises(ValueError):
                require_component_selection_links(pc, web, objs, set(abis), abis, set(abis) - {missing})
        for missing in pc:
            with self.assertRaises(ValueError):
                require_component_selection_links(pc - {missing}, web, objs, set(abis), abis, set(abis))
        with self.assertRaises(ValueError):
            require_component_selection_links(pc, web, {'frame_ai_tools.cpp'}, set(abis), abis, set(abis))

    def test_u5a_material_and_uv_link_proof(self):
        mat_pc = {'frame::editor::material::validateCreate',
                  'frame::editor::material::planAndApplyTextureEdit',
                  'frame::editor::material::diagnoseMaterials',
                  'frame::editor::material::buildAppearanceReport',
                  'frame::normal_map::analyzeQuantileRange',
                  'frame::normal_map::generateDerivedNormalMapRgba8'}
        mat_web = {'frame::editor::material::diagnoseMaterials',
                   'frame::editor::material::buildAppearanceReport',
                   'frame::normal_map::resolveNormalMapSettings'}
        mat_objs = {'material_edit.cpp', 'normal_map_kernel.cpp', 'scene_properties.cpp',
                    'frame_ai_materials.cpp', 'frame_ai_views.cpp', 'command_bus.cpp'}
        mat_abis = ['frame_wasm_material_validate_v1',
                    'frame_wasm_material_tags_plan_v1',
                    'frame_wasm_material_shelf_plan_v1',
                    'frame_wasm_material_select_v1',
                    'frame_wasm_material_shortcut_v1',
                    'frame_wasm_material_insert_v1',
                    'frame_wasm_appearance_report_v1',
                    'frame_wasm_normal_map_settings_v1']
        proof = require_material_edit_links(mat_pc, mat_web, mat_objs, set(mat_abis), mat_abis, set(mat_abis))
        self.assertEqual(proof['wasmExports'], mat_abis)
        self.assertTrue(proof['wasmDiagnoseStandalone'])
        self.assertTrue(proof['wasmAppearanceStandalone'])
        self.assertTrue(proof['wasmNormalMapStandalone'])
        for missing in mat_abis:
            with self.assertRaises(ValueError):
                require_material_edit_links(mat_pc, mat_web, mat_objs, set(mat_abis), mat_abis, set(mat_abis) - {missing})
        for stale in ('frame_wasm_material_texture', 'frame_wasm_material_aliases'):
            with self.assertRaises(ValueError):
                require_material_edit_links(mat_pc, mat_web, mat_objs, set(mat_abis) | {stale}, mat_abis + [stale], set(mat_abis))
        uv_pc = {'frame::editor::uv::parseUnwrapRequest',
                 'frame::editor::uv::validateTransformRequest',
                 'frame::editor::uv::parseCssColorRgba8'}
        uv_web = {'frame::editor::uv::validateTemplateOptions',
                  'frame::editor::uv::parseCssColorRgba8'}
        uv_objs = {'uv_edit.cpp', 'uv_tools.cpp', 'frame_ai_animation.cpp'}
        uv_abis = ['frame_wasm_uv_patch', 'frame_wasm_uv_template_options', 'frame_wasm_uv_unwrap', 'frame_wasm_uv_transform', 'frame_wasm_uv_template']
        uproof = require_uv_edit_links(uv_pc, uv_web, uv_objs, set(uv_abis), uv_abis, set(uv_abis))
        self.assertEqual(uproof['wasmExports'], uv_abis)
        self.assertTrue(uproof['wasmTemplateStandalone'])
        self.assertTrue(uproof['wasmCssColorStandalone'])
        with self.assertRaises(ValueError):
            require_uv_edit_links(uv_pc, uv_web, {'frame_ai_animation.cpp'}, set(uv_abis), uv_abis, set(uv_abis))
        with self.assertRaises(ValueError):
            require_uv_edit_links(uv_pc, uv_web, uv_objs - {'uv_tools.cpp'}, set(uv_abis), uv_abis, set(uv_abis))
        for name in uv_abis:
            with self.assertRaises(ValueError):
                require_uv_edit_links(uv_pc, uv_web, uv_objs, set(uv_abis), uv_abis, set(uv_abis) - {name})

    def test_u4n_replica_eval_link_proof(self):
        pc = {'frame::SceneStore::objectRelativeFrame',
              'frame::SceneStore::syncGpuInstances',
              'frame::SceneStore::resolvePickedOccurrence'}
        web = {'frame::editor::replica::objectRelativeFrame',
               'frame::editor::replica::computeDirtyReplicaClosure',
               'frame::editor::replica::planReplicaFamily',
               'frame::editor::replica::resolvePickOccurrence'}
        objs = {'replica_graph.cpp', 'cloner.cpp', 'scene_instances.cpp',
                'frame_ai_views.cpp', 'frame_ai_editing.cpp'}
        abis = ['frame_wasm_relative_frame_v1',
                'frame_wasm_surface_cofactor_v1',
                'frame_wasm_replica_dirty_v1',
                'frame_wasm_replica_plan_v1',
                'frame_wasm_symmetry_placements', 'frame_wasm_pack_object_frames_v1',
                'frame_wasm_replica_pick_v1', 'frame_wasm_doc_replica_rows_v1']
        proof = require_replica_eval_links(pc, web, objs, set(abis), abis, set(abis))
        self.assertEqual(proof['wasmExports'], abis)
        self.assertTrue(proof['wasmRelativeStandalone'])
        self.assertTrue(proof['wasmDirtyStandalone'])
        self.assertTrue(proof['wasmPlanStandalone'])
        self.assertTrue(proof['wasmPickStandalone'])
        for missing in abis:
            with self.assertRaises(ValueError):
                require_replica_eval_links(pc, web, objs, set(abis), abis, set(abis) - {missing})
        for missing in pc:
            with self.assertRaises(ValueError):
                require_replica_eval_links(pc - {missing}, web, objs, set(abis), abis, set(abis))
        with self.assertRaises(ValueError):
            require_replica_eval_links(pc, web, objs - {'replica_graph.cpp'}, set(abis), abis, set(abis))

    def test_u4o_modeling_and_audit_link_proof(self):
        sp_pc = {'frame::editor::spline_ops::planSplineBevel',
                 'frame::editor::spline_ops::planSplineOutline',
                 'frame::editor::spline_ops::planSplineDelete',
                 'frame::editor::spline_ops::planSplineLineCut',
                 'frame::editor::spline_ops::planSplineBorder',
                 'frame::spline_authoring::editTangents',
                 'frame::spline_outline_cage::applySplineOutline',
                 'frame::spline_authoring::applySplineCopyOrExtrude'}
        sp_web = {'frame::editor::spline_ops::planMaterialRemapRanges',
                 'frame::editor::spline_ops::planSplineTangents', 'frame::spline_authoring::editTangents',
                  'frame::spline_outline_cage::prepareSplineOutline', 'frame::spline_outline_cage::applySplineOutline'}
        sp_objs = {'spline_ops_edit.cpp', 'spline_outline_cage.cpp', 'spline_authoring.cpp', 'frame_ai_editing.cpp'}
        sp_abis = ['frame_wasm_spline_edit_plan_v1',
                   'frame_wasm_spline_extrude_v1', 'frame_wasm_spline_outline_prepare',
                   'frame_wasm_spline_outline_apply', 'frame_wasm_spline_outline_free',
                   'frame_wasm_patch_remap_v1']
        sproof = require_spline_ops_links(sp_pc, sp_web, sp_objs, set(sp_abis), sp_abis, set(sp_abis))
        self.assertEqual(sproof['wasmExports'], sp_abis)
        self.assertTrue(sproof['wasmRemapStandalone'])
        for missing in sp_abis:
            with self.assertRaises(ValueError):
                require_spline_ops_links(sp_pc, sp_web, sp_objs, set(sp_abis), sp_abis, set(sp_abis) - {missing})
        for missing in sp_pc:
            with self.assertRaises(ValueError):
                require_spline_ops_links(sp_pc - {missing}, sp_web, sp_objs, set(sp_abis), sp_abis, set(sp_abis))
        with self.assertRaises(ValueError):
            require_spline_ops_links(sp_pc, sp_web, sp_objs - {'spline_ops_edit.cpp'}, set(sp_abis), sp_abis, set(sp_abis))

        mo_pc = {'frame::editor::mesh_ops::planMeshEdit',
                 'frame::editor::mesh_ops::parseEdgeKey'}
        mo_web = {'frame::editor::mesh_ops::parseEdgeKey'}
        mo_objs = {'mesh_ops_edit.cpp', 'frame_ai_editing.cpp', 'scene_properties.cpp'}
        mo_abis = ['frame_wasm_mesh_edit_plan_v1']
        mproof = require_mesh_ops_links(mo_pc, mo_web, mo_objs, set(mo_abis), mo_abis, set(mo_abis))
        self.assertEqual(mproof['wasmExports'], mo_abis)
        for missing in mo_pc:
            with self.assertRaises(ValueError):
                require_mesh_ops_links(mo_pc - {missing}, mo_web, mo_objs, set(mo_abis), mo_abis, set(mo_abis))
        with self.assertRaises(ValueError):
            require_mesh_ops_links(mo_pc, set(), mo_objs, set(mo_abis), mo_abis, set(mo_abis))
        with self.assertRaises(ValueError):
            require_mesh_ops_links(mo_pc, mo_web, mo_objs - {'mesh_ops_edit.cpp'}, set(mo_abis), mo_abis, set(mo_abis))

    def test_u6a_anim_morph_physics_link_proof(self):
        a_pc = {'frame::editor::anim_edit::planKeyEdit',
                'frame::editor::anim_edit::evaluateTimedGraph',
                'frame::editor::anim_edit::applyPsrToLocalMm',
                'frame::editor::anim_edit::editSpatialTangent'}
        a_web = {'frame::editor::anim_edit::evaluateTimedGraph',
                 'frame::editor::anim_edit::applyPsrToLocalMm',
                 'frame::editor::anim_edit::editSpatialTangent'}
        a_objs = {'animation_edit.cpp', 'animation.cpp', 'frame_ai_animation.cpp', 'editor_ui_fields.cpp'}
        a_abis = ['frame_wasm_anim_plan_key_v1',
                  'frame_wasm_anim_timeline_v1',
                  'frame_wasm_anim_frame_v1',
                  'frame_wasm_anim_timed_graph_v1',
                  'frame_wasm_curves_fit',
                  'frame_wasm_curves_grid',
                  'frame_wasm_curves_motion',
                  'frame_wasm_curves_view_v1']
        aproof = require_anim_edit_links(a_pc, a_web, a_objs, set(a_abis), a_abis, set(a_abis))
        self.assertEqual(aproof['wasmExports'], a_abis)
        for missing in a_abis:
            with self.assertRaises(ValueError):
                require_anim_edit_links(a_pc, a_web, a_objs, set(a_abis), a_abis, set(a_abis) - {missing})
        with self.assertRaises(ValueError):
            require_anim_edit_links(a_pc, a_web, a_objs - {'animation_edit.cpp'}, set(a_abis), a_abis, set(a_abis))

        m_web = {'frame::editor::morph_edit::prepareKeyEdit'}
        m_pc = m_web | {'frame::editor::morph_edit::planSkeletonImportTracks'}
        m_objs = {'morph_edit.cpp', 'morph_math.cpp', 'morph_physics.cpp', 'frame_ai_materials.cpp', 'gltf_io.cpp'}
        m_abis = ['frame_wasm_morph_plan_v1',
                  'frame_wasm_morph_pose_tracks',
                  'frame_wasm_morph_evaluate',
                  'frame_wasm_morph_inverse',
                  'frame_wasm_morph_sync_tracks_v1',
                  'frame_wasm_morph_skeleton_plan_v1']
        mproof = require_morph_links(m_pc, m_web, m_objs, set(m_abis), m_abis, set(m_abis))
        self.assertEqual(mproof['wasmExports'], m_abis)
        for pc, web in ((m_pc - m_web, m_web), (m_pc, set())):
            with self.assertRaises(ValueError):
                require_morph_links(pc, web, m_objs, set(m_abis), m_abis, set(m_abis))
        for missing in m_abis:
            with self.assertRaises(ValueError):
                require_morph_links(m_pc, m_web, m_objs, set(m_abis), m_abis, set(m_abis) - {missing})
        with self.assertRaises(ValueError):
            require_morph_links(m_pc, m_web, m_objs - {'morph_edit.cpp'}, set(m_abis), m_abis, set(m_abis))

        p_pc = {'frame::editor::physics_edit::planPhysicsConfigure',
                'frame::editor::physics_edit::planPhysicsSetMasses',
                'frame::editor::physics_edit::validatePhysicsConfig'}
        p_web = {'frame::editor::physics_edit::validatePhysicsConfig',
                 'frame::editor::physics_edit::configsEqual'}
        p_objs = {'physics_edit.cpp', 'morph_physics.cpp', 'command_bus.cpp', 'frame_ai_materials.cpp', 'hash_codec.cpp'}
        p_abis = ['frame_wasm_physics_bind',
                  'frame_wasm_physics_create',
                  'frame_wasm_physics_run', 'frame_wasm_physics_end']
        pproof = require_physics_links(p_pc, p_web, p_objs, set(p_abis), p_abis, set(p_abis))
        self.assertEqual(pproof['wasmExports'], p_abis)
        for missing in p_abis:
            with self.assertRaises(ValueError):
                require_physics_links(p_pc, p_web, p_objs, set(p_abis), p_abis, set(p_abis) - {missing})
        with self.assertRaises(ValueError):
            require_physics_links(p_pc, p_web, p_objs - {'physics_edit.cpp'}, set(p_abis), p_abis, set(p_abis))
        with self.assertRaises(ValueError):
            require_physics_links(p_pc, p_web, p_objs, set(p_abis), p_abis + ['frame_wasm_physics_plan_v1'], set(p_abis))

    def test_u7a_hash_plan_and_file_policy_link_proof(self):
        hp_pc = {'frame::hash::plan::validateHashDocumentPlan',
                 'frame::hash::plan::planExportSubset',
                 'frame::hash::plan::encodeShareUrl',
                 'frame::hash::plan::decodeShareUrl'}
        hp_web = {'frame::hash::plan::computeIndexVersion',
                  'frame::hash::plan::diffFileIndexes',
                  'frame::hash::plan::planExportSubset'}
        hp_objs = {'hash_plan.cpp', 'hash_codec.cpp', 'frame_ai_tools.cpp'}
        hp_abis = ['frame_wasm_hash_validate_plan_v2', 'frame_wasm_hash_mesh_v1',
                   'frame_wasm_hash_index_diff_v1',
                   'frame_wasm_export_subset_plan_v1',
                   'frame_wasm_share_link_v1']
        hproof = require_hash_plan_links(hp_pc, hp_web, hp_objs, set(hp_abis), hp_abis, set(hp_abis))
        self.assertEqual(hproof['wasmExports'], hp_abis)
        inline = hp_web - {'frame::hash::plan::computeIndexVersion'}
        with self.assertRaises(ValueError):
            require_hash_plan_links(hp_pc, inline, hp_objs, set(hp_abis), hp_abis, set(hp_abis))
        proof = require_hash_plan_links(hp_pc, inline, hp_objs, set(hp_abis), hp_abis, set(hp_abis),
            "11:void std::__2::__introsort<int, frame::hash::plan::computeIndexVersion(std::span<int>)::cmp>()")
        self.assertTrue(proof['wasmIndexSort'])
        self.assertFalse(proof['wasmIndexStandalone'])
        for missing in hp_abis:
            with self.assertRaises(ValueError):
                require_hash_plan_links(hp_pc, hp_web, hp_objs, set(hp_abis), hp_abis, set(hp_abis) - {missing})
        with self.assertRaises(ValueError):
            require_hash_plan_links(hp_pc, hp_web, hp_objs - {'hash_plan.cpp'}, set(hp_abis), hp_abis, set(hp_abis))

        fp_pc = {'frame::io::policy::computeDependencyDigest',
                 'frame::io::policy::parsePlayerAssetsRecords',
                 'frame::io::policy::parsePlayerAssetsEnvelopes',
                 'frame::io::policy::validateExportRequest'}
        fp_web = set()
        fp_objs = {'file_policy.cpp', 'file_instance.cpp', 'player_overlay.cpp', 'frame_ai_tools.cpp'}
        fp_abis = ['frame_wasm_file_policy_v1',
                   'frame_wasm_player_assets_v1']
        fproof = require_file_policy_links(fp_pc, fp_web, fp_objs, set(fp_abis), fp_abis, set(fp_abis))
        self.assertEqual(fproof['wasmExports'], fp_abis)
        for missing in fp_abis:
            with self.assertRaises(ValueError):
                require_file_policy_links(fp_pc, fp_web, fp_objs, set(fp_abis), fp_abis, set(fp_abis) - {missing})
        with self.assertRaises(ValueError):
            require_file_policy_links(fp_pc, fp_web, fp_objs - {'file_policy.cpp'}, set(fp_abis), fp_abis, set(fp_abis))

    def test_u9a_doc_plugin_control_and_fields_link_proof(self):
        ds_objs = {'documentation.cpp', 'frame_ai_views.cpp'}
        ds_abis = ['frame_wasm_doc_session_v1']
        self.assertEqual(
            require_doc_session_links(set(), set(), ds_objs, set(ds_abis), ds_abis, set(ds_abis))['wasmExport'],
            'frame_wasm_doc_session_v1')
        with self.assertRaises(ValueError):
            require_doc_session_links(set(), set(), {'documentation.cpp'}, set(ds_abis), ds_abis, set(ds_abis))

        pl_pc = {'frame::editor::plugin::validateManifest',
                 'frame::editor::plugin::validatePluginTagDeclaration',
                 'frame::editor::plugin::planPluginTagSet'}
        pl_objs = {'plugin_contract.cpp', 'plugin_host.cpp', 'frame_ai_materials.cpp'}
        pl_abis = ['frame_wasm_plugin_contract_v1']
        self.assertEqual(
            require_plugin_contract_links(pl_pc, set(), pl_objs, set(pl_abis), pl_abis, set(pl_abis))['wasmExport'],
            'frame_wasm_plugin_contract_v1')
        with self.assertRaises(ValueError):
            require_plugin_contract_links(pl_pc - {'frame::editor::plugin::validateManifest'}, set(), pl_objs, set(pl_abis), pl_abis, set(pl_abis))

        sc_pc = {'frame::editor::scene_control::validateControlCommand',
                 'frame::editor::scene_control::computeOverlayRect'}
        sc_objs = {'scene_control_contract.cpp', 'frame_ai_collaboration.cpp', 'scene_control_host.cpp'}
        sc_abis = ['frame_wasm_scene_control_v1']
        self.assertEqual(
            require_scene_control_links(sc_pc, set(), sc_objs, set(sc_abis), sc_abis, set(sc_abis))['wasmExport'],
            'frame_wasm_scene_control_v1')
        with self.assertRaises(ValueError):
            require_scene_control_links(sc_pc, set(), sc_objs - {'scene_control_host.cpp'}, set(sc_abis), sc_abis, set(sc_abis))

        fd_objs = {'fields_contract.cpp', 'author_contract.cpp', 'frame_ai_collaboration.cpp'}
        fd_abis = ['frame_wasm_field_descriptor_batch_v1']
        self.assertEqual(
            require_field_descriptor_batch_links(set(), set(), fd_objs, set(fd_abis), fd_abis, set(fd_abis))['wasmExport'],
            'frame_wasm_field_descriptor_batch_v1')
        with self.assertRaises(ValueError):
            require_field_descriptor_batch_links(set(), set(), fd_objs, set(), [], set())

    def test_u8a_view_origin_render_and_diagnostics_link_proof(self):
        vs_objs = {'view_state.cpp', 'frame_ai_views.cpp', 'scene_instances.cpp', 'viewport_bounds.cpp'}
        vs_abis = ['frame_wasm_shading_flags', 'frame_wasm_view_camera_math_v1', 'frame_wasm_view_volume_v1', 'frame_wasm_navigation_index_v1',
                   'frame_wasm_needs_rebase', 'frame_wasm_view_tools', 'frame_wasm_open_view', 'frame_wasm_close_view', 'frame_wasm_doc_session_exec_v1']
        self.assertEqual(
            require_view_state_links(set(), set(), vs_objs, set(vs_abis), vs_abis, set(vs_abis))['wasmExports'],
            vs_abis)
        for missing in vs_abis:
            with self.assertRaises(ValueError):
                require_view_state_links(set(), set(), vs_objs, set(vs_abis), vs_abis, set(vs_abis) - {missing})
        with self.assertRaises(ValueError):
            require_view_state_links(set(), set(), vs_objs - {'view_state.cpp'}, set(vs_abis), vs_abis, set(vs_abis))

        rd_objs = {'render_diagnostics.cpp', 'frame_ai_views.cpp'}
        rd_abis = ['frame_wasm_render_settings_v1', 'frame_wasm_diagnostics_view_v1']
        self.assertEqual(
            require_render_diagnostics_links(set(), set(), rd_objs, set(rd_abis), rd_abis, set(rd_abis))['wasmExports'],
            rd_abis)
        for missing in rd_abis:
            with self.assertRaises(ValueError):
                require_render_diagnostics_links(set(), set(), rd_objs, set(rd_abis), rd_abis, set(rd_abis) - {missing})
        with self.assertRaises(ValueError):
            require_render_diagnostics_links(set(), set(), rd_objs - {'render_diagnostics.cpp'}, set(rd_abis), rd_abis, set(rd_abis))
        with self.assertRaises(ValueError):
            require_render_diagnostics_links(set(), set(), rd_objs, set(), [], set())

    def test_u10a_collab_and_app_describe_link_proof(self):
        objs = {'collab_contract.cpp', 'frame_ai_collaboration.cpp', 'frame_ai_tools.cpp'}
        abis = ['frame_wasm_doc_session_exec_v1', 'frame_wasm_doc_session_host_v1']
        self.assertEqual(
            require_collab_contract_links(set(), set(), objs, set(abis), abis, set(abis))['wasmExports'],
            abis)
        for missing in abis:
            with self.assertRaises(ValueError):
                require_collab_contract_links(set(), set(), objs, set(abis), abis, set(abis) - {missing})
        with self.assertRaises(ValueError):
            require_collab_contract_links(set(), set(), objs - {'collab_contract.cpp'}, set(abis), abis, set(abis))
        for retired in ('frame_wasm_collab_v1', 'frame_wasm_app_describe_v1'):
            with self.assertRaises(ValueError):
                require_collab_contract_links(set(), set(), objs, set(abis) | {retired}, abis + [retired], set(abis))

    def test_u11_final_parity_and_group_b_link_proofs(self):
        cases = [
            (require_belt_routing_links, {'belt_routing.cpp', 'frame_ai_views.cpp'}, 'frame_wasm_belt_route'),
            (require_mesh_inspect_links, {'mesh_edit.cpp', 'frame_ai_editing.cpp'}, 'frame_wasm_mesh_topology_v1'),
            (require_mesh_to_patch_links, {'surface_recognition.cpp', 'spline_edit.cpp', 'scene_hierarchy.cpp', 'frame_ai_editing.cpp'}, 'frame_wasm_surface_recognize'),
            (require_soft_selection_links, {'mesh_edit.cpp', 'frame_ai_views.cpp'}, 'frame_wasm_soft_selection_weights'),
        ]
        for fn, objs, abi in cases:
            self.assertEqual(fn(set(), set(), objs, {abi}, [abi], {abi})['wasmExport'], abi)
            with self.assertRaises(ValueError):
                fn(set(), set(), objs, {abi}, [abi], set())
            with self.assertRaises(ValueError):
                fn(set(), set(), objs - {next(iter(objs))}, {abi}, [abi], {abi})

    def test_u12a_wasm_editor_core_link_proof(self):
        objs = {
            'command_bus.cpp', 'scene_creation.cpp', 'frame_ai_bridge.cpp', 'frame_ai_tools.cpp',
            'frame_ai_editing.cpp', 'frame_ai_materials.cpp', 'frame_ai_animation.cpp',
            'frame_ai_views.cpp', 'frame_ai_collaboration.cpp',
            'scene_store.cpp', 'scene_properties.cpp', 'scene_hierarchy.cpp',
            'scene_history.cpp', 'scene_evaluation.cpp', 'scene_instances.cpp',
            'history_edit.cpp',
        }
        syms = {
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
        }
        abis = ['frame_wasm_doc_session_default_v1', 'frame_wasm_doc_session_exec_v1',
                'frame_wasm_doc_session_mesh_meta_v1', 'frame_wasm_doc_session_views_v1',
                'frame_wasm_doc_session_host_v1', 'frame_wasm_doc_session_history_v1',
                'frame_wasm_doc_session_batch_v1']
        pc = syms - {'frame::editor::ai_detail::registerCoreAppAndCatalogue'}
        for rows in ({1}, {1, 2}, {1, 3}, {2, 3}):
            with self.assertRaises(ValueError):
                require_wasm_editor_core_links(pc, syms, objs, set(abis), abis, set(abis), rows)
        inline = require_wasm_editor_core_links(pc, syms, objs, set(abis), abis, set(abis), {1, 2, 3})
        self.assertEqual(inline['desktopCatalogueHandlers'], [1, 2, 3])
        proof = require_wasm_editor_core_links(syms, syms, objs, set(abis), abis, set(abis))
        self.assertEqual(proof['wasmExports'], abis)
        self.assertTrue(proof['desktopStandalone'])
        self.assertTrue(proof['wasmStandalone'])
        for missing in abis:
            with self.subTest(missing_abi=missing), self.assertRaises(ValueError):
                require_wasm_editor_core_links(syms, syms, objs, set(abis), abis, set(abis) - {missing})
        for missing in objs:
            with self.subTest(missing_obj=missing), self.assertRaises(ValueError):
                require_wasm_editor_core_links(syms, syms, objs - {missing}, set(abis), abis, set(abis))
        for missing in syms:
            with self.subTest(missing_pc=missing), self.assertRaises(ValueError):
                require_wasm_editor_core_links(syms - {missing}, syms, objs, set(abis), abis, set(abis))
            with self.subTest(missing_web=missing), self.assertRaises(ValueError):
                require_wasm_editor_core_links(syms, syms - {missing}, objs, set(abis), abis, set(abis))
        for retired in ('frame_wasm_doc_status_v1', 'frame_wasm_author_plan_replace_v1',
                        'frame_wasm_place_spline_v1', 'frame_wasm_plan_live_batch_v1'):
            with self.subTest(retired=retired), self.assertRaises(ValueError):
                require_wasm_editor_core_links(syms, syms, objs, set(abis), abis + [retired], set(abis))

    def test_u12b_gizmo_gesture_link_proof(self):
        objs = {'gizmo_math.cpp', 'transform_gizmo.cpp'}
        abis = ['frame_wasm_marquee_clip_6p_v1', 'frame_wasm_bounds_flash_batch_v1',
                'frame_wasm_native_helper_v1', 'frame_wasm_gizmo_math_v1', 'frame_wasm_gesture_policy_v1']
        proof = require_gizmo_gesture_links(set(), set(), objs, set(abis), abis, set(abis))
        self.assertEqual(proof['wasmExports'], abis)
        for missing in abis:
            with self.assertRaises(ValueError):
                require_gizmo_gesture_links(set(), set(), objs, set(abis), abis, set(abis) - {missing})
        with self.assertRaises(ValueError):
            require_gizmo_gesture_links(set(), set(), objs - {'gizmo_math.cpp'}, set(abis), abis, set(abis))


if __name__ == '__main__':
    unittest.main(verbosity=2)

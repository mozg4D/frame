"""Release link evidence. Symbol presence alone never closes a behavior."""
from base64 import b64encode
from hashlib import sha256
from pathlib import Path
import re
import struct

from sources import read


BUILD = Path('native/build/inventory')


def digest(path):
    return sha256(Path(path).read_bytes()).hexdigest()


def pe_text(image, link_map=None):
    data = image.read_bytes()
    pe = struct.unpack_from('<I', data, 60)[0]
    count, stamp, _, _, size = struct.unpack_from('<HIIIH', data, pe + 6)
    if link_map and f'Timestamp is {stamp:x} ' not in link_map[:256]:
        raise ValueError('MSVC map timestamp differs from the mapped EXE')
    for i in range(count):
        name, _, _, length, offset = struct.unpack_from('<8sIIII', data, pe + 24 + size + i * 40)
        if name.rstrip(b'\0') == b'.text':
            return sha256(data[offset:offset+length]).hexdigest()
    raise ValueError('Missing PE code section')


def verify_pair(registry, desktop, wasm_dir):
    for key, filename in [('binary', 'Frame.exe'), ('wasm', 'wasm/frame-core.wasm'), ('shell', 'index.html')]:
        if b64encode(sha256(Path(filename).read_bytes()).digest()).decode() != registry[key]:
            raise ValueError('Recapture live registries for ' + filename)
    for host, directory in [('desktop', desktop), ('wasm', wasm_dir)]:
        if registry['coreSourceId'] not in read(directory / 'generated/frame_core_id.hpp'):
            raise ValueError('Rebuild stale ' + host + ' link evidence')
    if digest(wasm_dir / 'frame_core_io_wasm.wasm') != digest('wasm/frame-core.wasm'):
        raise ValueError('Mapped WASM differs from the shipping module')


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
    objects = set()
    for line in native.splitlines():
        if not line.endswith('.cpp.obj'):
            continue
        objects.add(line.split()[-1].split(':')[-1].removesuffix('.obj'))
        m = re.match(r' \w+:\w+\s+\?(\w+(?:@\w+)*@frame)@@', line)
        if m:
            pc.add('::'.join(reversed(m[1].split('@'))))
    web = set(re.findall(r'^\d+:(frame::[\w:]+)\(', wasm, re.M))
    exports = sorted(n for n in registry['exports'] if n.startswith('frame_wasm_'))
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
    if 'frame_editor' not in targets['desktop'] or 'frame_io' not in targets['wasm']:
        raise ValueError('Could not resolve link inputs')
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
    move = 'frame::editor::moveRows'
    drop = 'frame_wasm_move_rows_v1'
    if move not in pc or drop not in functions or drop not in exports or drop not in refs:
        raise ValueError('Missing portable Browser drop link evidence')
    row_order = 'frame::editor::writeRowOrder'
    row_abi = 'frame_wasm_write_row_order_v1'
    if row_order not in pc or row_abi not in functions or row_abi not in exports or row_abi not in refs:
        raise ValueError('Missing portable row order link evidence')
    parent = 'frame::editor::changeParent'
    selection = 'frame::editor::orderSelection'
    # MSVC may inline the selection wrapper and emit only its sort helpers.
    # Require a code symbol with this row, comparator and contributing object.
    selection_sort = any('USelectionRow@editor@frame@@' in line and '??orderSelection@' in line
                         and ' f ' in line and line.endswith(':ungroup.cpp.obj') for line in native.splitlines())
    parent_abi = ['frame_wasm_change_parent_v1', 'frame_wasm_order_selection_v1', 'frame_wasm_write_parents_v1',
                  'frame_wasm_write_group_rows_v1', 'frame_wasm_write_owner_payload_v1', 'frame_wasm_target_links_v1',
                  'frame_wasm_target_order_v1', 'frame_wasm_freeze_targets_v1', 'frame_wasm_target_orient']
    parent_write = 'frame::editor::writeParent'
    # Release LTO folds the small write wrapper into the adapter. Require
    # the endpoint check from its own unit and the consumer in SceneStore.
    # The private build counts writes independently of symbol visibility.
    # Both graph operations may fold into their only desktop callers.
    freezer = 'frame::editor::freezeTargetLocal'
    scheduler = 'frame::editor::targetOrder'
    validator = 'frame::editor::validTargetLinks'
    parent_symbols = ['frame::editor::parentTarget', 'frame::SceneStore::installParentFrame',
                      'frame::editor::writeGroupRow', 'frame::editor::writeOwnerPayload',
                      'frame::SceneStore::validTargetGraph', 'frame::SceneStore::updateTargetPlacement',
                      'frame::SceneStore::readTargetGraph', 'frame::SceneStore::evaluateHierarchy',
                      'frame::SceneStore::deleteEntitiesWithUndo', 'frame::orientTargetWorldFrame']
    if 'parent_edit.cpp' not in objects or not set(parent_symbols) <= pc:
        raise ValueError('Missing parent edit or SceneStore publication evidence')
    if (parent not in pc or (selection not in pc and not selection_sort)
            or not set(parent_abi) <= functions & set(exports) & refs):
        raise ValueError('Missing parent assignment or selection order link evidence')
    selection_abi = ['frame_wasm_order_selection_v1', 'frame_wasm_toggle_selection_v1', 'frame_wasm_write_selection_v1']
    focus = 'frame::editor::selectionFocus'
    exchange = 'frame::SceneStore::exchangeSelection'
    if focus not in pc and exchange not in pc:
        raise ValueError('Missing selection history link evidence')
    if not set(selection_abi) <= functions & set(exports) & refs:
        raise ValueError('Missing selection or toggle link evidence')
    inspection = 'frame::editor::inspectGroups'
    inspect_abi = 'frame_wasm_inspect_groups_v1'
    if (inspection not in pc or 'inspection.cpp' not in objects or
            inspect_abi not in functions or inspect_abi not in exports or inspect_abi not in refs):
        raise ValueError('Missing group inspection link evidence')
    position = ['frame::editor::placePosition', 'frame::editor::writePosition']
    position_abi = ['frame_wasm_position_v1', 'frame_wasm_replay_position_v1']
    if ('position.cpp' not in objects or position[0] not in pc
            or not set(position_abi) <= functions & set(exports) & refs):
        raise ValueError('Missing position or position history link evidence')
    command_abi = ['frame_wasm_' + name + '_v1' for name in
                   ('batch_check', 'command_open', 'command_step', 'command_close')]
    command_symbols = ['frame::editor::BatchSymbols::validate', 'frame::editor::CommandService::step']
    if ('command_service.cpp' not in objects or not set(command_symbols) <= pc or
            not set(command_abi) <= functions & set(exports) & refs or
            'frame_wasm_atomic_commands' in exports):
        raise ValueError('Missing portable command service or stale eligibility export')
    summary = dict(nativeMap=digest(map_file), wasmMap=digest(wasm_file),
                   commands=dict(desktop=command_symbols, wasmExports=command_abi),
                   parentAssignment=dict(desktop=parent, publication=parent_symbols,
                                         validatorStandalone=validator in pc, wasmValidatorStandalone=validator in web,
                                         orderStandalone=scheduler in pc, wasmOrderStandalone=scheduler in web,
                                         freezeStandalone=freezer in pc, wasmFreezeStandalone=freezer in web,
                                         writeStandalone=parent_write in pc, wasmWriteStandalone=parent_write in web,
                                         selection=selection, selectionStandalone=selection in pc,
                                         selectionSortHelper=selection_sort, wasmExports=parent_abi),
                   selection=dict(desktop=selection, wasmExports=selection_abi,
                                  focusStandalone=focus in pc, exchangeStandalone=exchange in pc),
                   inspection=dict(desktop=inspection, wasmExport=inspect_abi, wasmStandalone=inspection in web),
                   position=dict(desktop=position[0], writeStandalone=position[1] in pc, wasmExports=position_abi),
                   browserDrop=dict(desktop=move, wasmExport=drop, wasmStandalone=move in web),
                   rowOrder=dict(desktop=row_order, wasmExport=row_abi, wasmStandalone=row_order in web),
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

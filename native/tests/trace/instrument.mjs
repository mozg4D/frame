// Generate only the observed translation units, directly from the sources
// selected by the build. Fail closed on a missing or ambiguous anchor.
import {mkdirSync, readFileSync, writeFileSync, existsSync} from 'node:fs';
import {basename, join} from 'node:path';

const [, , out, project] = process.argv;
mkdirSync(out, {recursive:true});
function instrument(path, edits) {
  let source = readFileSync(new URL('../../src/'+path,import.meta.url),'utf8').replaceAll('\r\n','\n');
  for (const [anchor, code, before] of edits) {
    if (source.split(anchor).length !== 2) throw Error(path+' expected one '+anchor);
    source = source.replace(anchor, () => before === 'replace' ? code : before ? code+'\n'+anchor : anchor+'\n'+code);
  }
  const file = join(out,basename(path));
  const define = path === 'editor/ungroup.cpp' ? '#define FRAME_PROBE_EXPORTS\n' : '';
  source = define+'#include "probe.hpp"\n'+source;
  if (!existsSync(file) || readFileSync(file,'utf8') !== source) writeFileSync(file,source);
}
instrument('core/pure_math.cpp', [
  ['void preservePivotTranslation(Mat4d& frame, const Mat4d& original, Vec3d pivot) {', '    trace::gesture(61);'],
  ['    Mat4d constrainedW = world;', '    if (isCamera) trace::gesture(hasGoal ? 59 : 60);'],
  ['    ProjectedPoint out{};', '    trace::gesture(62);'],
]);
instrument('editor/command_service.cpp', [
  ['    ReplayOrder entry{0, size, undo};', '    if (size) trace::onReplayOrder(undo);'],
  ['    return owner_ = serial_;', '    trace::operation = static_cast<unsigned>(op);', true],
  ['    if (success) ++completed_;', '    if (success) trace::onSuccess();', true],
  ['    owner_ = 0;', '    trace::operation = 0;']
]);
instrument('editor/inspection.cpp', [
  ['bool inspectGroups(std::span<InspectionRow> rows) {', '    trace::onInspection();']
]);
instrument('editor/position.cpp', [
  ['    change = {before, after};', '    trace::onPosition();'],
  ['    local.m[14] = position.z;', '    trace::onWrite(inverse);']
]);
instrument('editor/parent_edit.cpp', [
  ['bool validTargetLinks(std::span<TargetRow> rows) {', '    trace::onTargetLinks();'],
  ['u32 targetOrder(std::span<TargetRow> rows, u32 camera) {', '    trace::gesture(57);'],
  ['bool freezeTargetLocal(TargetFreeze& row) {', '    trace::gesture(58);'],
  ['    target = next;', '    trace::onGroupPayload(static_cast<unsigned>(transfer));'],
  ['    live = *target;', '    trace::onParentWrite(inverse);'],
  ['        live = row.parent;', '        trace::onOwnerLink(true);'],
  ['        live.reset();', '        trace::onOwnerLink(false);']
]);
instrument('editor/ungroup.cpp', [
  ['    // The first common ancestor cancels,', '    trace::onPlacement(writes.front().node == newGroup);', true],
  ['    change = {before, after, packed};', '    trace::onParent();'],
  ['SelectionPlan orderSelection(std::span<SelectionRow> rows, bool toggle) {', '    trace::onSelection(toggle);'],
  ['bool moveRows(std::span<MoveRow> rows, uint32_t target, int32_t zone) {', '    trace::onMove();'],
  ['    rows[preferred].role = RowRole::Primary;', '    trace::onMoveFocus();'],
  ['        w.destination = at - removed + placed++;\n    }', '    trace::onRowOrder();'],
  ['bool selectionFocus(SelectionView saved, u32& ordinal) {', '    trace::onSelectionReplay(false);'],
  ['std::span<uint32_t> output, std::span<HierarchyWrite> writes) {', '    if (op == HierarchyOp::Ungroup) trace::enter();']
]);
if (project === 'FrameNative') {
  instrument('editor/frame_ai_bridge.cpp', [
    ['        Decision decision{};', '        trace::tx = ticket;'],
    ['    const std::string& op = opV->sVal;', String.raw`    trace::Request probe(scene);
    trace::skipPlanner = root.find("testSkipPlanner") != nullptr;
    if (op == "testBypass") return scene.ungroupSelected() ? R"({"ok":true})" : R"({"ok":false})";
    if (op == "testUnowned") return scene.ungroupSelected(false) ? R"({"ok":true})" : R"({"ok":false})";`]
  ]);
  instrument('editor/command_bus.cpp', [
    ['        res = it->second.handler(normalized ? *normalized : args);',
     '        if (name == "scene.ungroup") trace::dispatch(ticket);', true]
  ]);
  instrument('scene/scene_hierarchy.cpp', [
    // Deliberately reproduce the two writes for the single-child fixture
    // without entering the portable operation. The trace must reject it.
    ['    const u32 written = editor::editHierarchy(op, rows, roots, writes);',
     '    const u32 written = trace::skipPlanner && rows.size() == 2 ? '+
     '(writes[0] = {0, noParent, 0}, writes[1] = {1, noParent, 0}, 2u) : editor::editHierarchy(op, rows, roots, writes);', 'replace'],
    ['    if (!groups.empty()) destroyEntitiesBatch(groups);',
     '    if (op == HierarchyOp::Ungroup) trace::event(recordUndo && !hist.ops.empty() ? "apply" : "unowned", groups.size(), selected.size());']
  ]);
  instrument('scene/scene_history.cpp', [
    ['    setSelectionWithPrimary(restored, primary);', '    trace::onSelectionReplay(true);'],
    ['bool SceneStore::undo() {', '    trace::onHistory(false);'],
    ['bool SceneStore::redo() {', '    trace::onHistory(true);'],
    ['    atomic_ = std::move(batch);', '    trace::begin();'],
    ['        atomic_.entries.push_back(std::move(entry));', '        trace::event("stage");'],
    ['    historyBytes_ += entry.approxBytes();\n    undoStack_.push_back(std::move(entry));', '    trace::event("commit");'],
    ['    refreshHistoryTextureBytes();\n    return restored;', '    trace::event("rollback");', true]
  ]);
}

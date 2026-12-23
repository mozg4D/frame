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
    source = source.replace(anchor, () => before ? code+'\n'+anchor : anchor+'\n'+code);
  }
  const file = join(out,basename(path));
  source = '#include "probe.hpp"\n'+source;
  if (!existsSync(file) || readFileSync(file,'utf8') !== source) writeFileSync(file,source);
}
instrument('editor/ungroup.cpp', [
  ['uint32_t planUngroup(std::span<UngroupRow> rows, std::span<uint32_t> output) {', '    trace::enter();']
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
    // A single root group has index zero in the value-initialized plan.
    // Exercise a host substitute under real dispatch on this fixture only.
    ['    const u32 countGroups =',
     '        trace::skipPlanner && rows.size() == 1 && rows[0].role == UngroupRole::Group ? 1u :'],
    ['    destroyEntitiesBatch(groups);',
     '    trace::event(recordUndo && !hist.ops.empty() ? "apply" : "unowned", groups.size(), lifted.size());']
  ]);
  instrument('scene/scene_history.cpp', [
    ['    atomic_ = std::move(batch);', '    trace::begin();'],
    ['        atomic_.entries.push_back(std::move(entry));', '        trace::event("stage");'],
    ['    historyBytes_ += entry.approxBytes();\n    undoStack_.push_back(std::move(entry));', '    trace::event("commit");'],
    ['    refreshHistoryTextureBytes();\n    return restored;', '    trace::event("rollback");', true]
  ]);
}

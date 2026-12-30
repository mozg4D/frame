#!/usr/bin/env node
// Prints current <style>/<script> block boundaries and owning-symbol line numbers in index.html.
import {readFile} from 'node:fs/promises';

const htmlPath = new URL('../index.html', import.meta.url);
const html = await readFile(htmlPath, 'utf8');
const lines = html.split(/\r?\n/);

const blocks = [];
for (let i = 0; i < lines.length; i++) {
  const trimmed = lines[i].trimStart();
  const open = /^<(style|script)\b([^>]*)>/.exec(trimmed);
  if (!open) continue;
  const [, tag, attrs] = open;
  const id = (/\bid=["']([^"']+)["']/.exec(attrs) || [, tag === 'style' ? '(editor-css)' : '(main-ui-authoring)'])[1];
  const type = (/\btype=["']([^"']+)["']/.exec(attrs) || [, tag === 'style' ? 'text/css' : 'executable-js'])[1];
  const close = `</${tag}>`;
  let end = i;
  while (end < lines.length && !lines[end].includes(close)) end++;
  let chars = 0;
  for (let k = i; k <= end && k < lines.length; k++) chars += lines[k].length + 1;
  blocks.push({tag, id, type, startLine: i + 1, endLine: end + 1, lines: end - i + 1, kb: +(chars / 1024).toFixed(1)});
  i = end;
}

const LANDMARKS = [
  // Main UI & authoring script
  ['createFrameHTMLPackage', /\bfunction\s+createFrameHTMLPackage\s*\(/, 'HTML Player packager'],
  ['FrameHash / createFrameHashCodec', /\bfunction\s+createFrameHashCodec\s*\(/, 'Binary HASH & FrameValue codec'],
  ['FrameNormalMaps', /\bconst\s+FrameNormalMaps\s*=/, 'WGSL normal-from-albedo estimator'],
  ['frameObjectPalette / numericExpressionValue', /\bconst\s+frameObjectPalette\s*=/, 'Palette, gizmo opacity & numeric parser'],
  ['frameChannels / frameEvaluateAnimation', /\blet\s+frameChannels\s*=/, 'Animation tracks, transactions & evaluator'],
  ['CURVE_GIZMO / framePaintCurves', /\bconst\s+CURVE_GIZMO\s*=/, 'Curves editor, gizmo & 2D/3D dependency views'],
  ['framePopupDocumentURL / Doc window', /\bfunction\s+framePopupDocumentURL\s*\(/, 'Popup shell URLs & Doc window geometry/host'],
  ['FrameViewWindows', /\bconst\s+FrameViewWindows\s*=/, 'Detached viewport window manager'],
  ['FramePlants', /\bconst\s+FramePlants\s*=/, 'Procedural trees, foliage & seasonal atlases'],
  ['frameReadHierarchy / node lookup', /\bfunction\s+createFrameNodeLookup\s*\(/, 'Scoped synchronous hierarchy index'],
  ['FramePluginRecords / FramePluginTags', /\bconst\s+FramePluginRecords\s*=/, 'Plugin binary records & tag definitions'],
  ['FrameAuthorData / Parameters / Fields', /\bconst\s+FrameAuthorData\s*=/, 'Author data, CAS fields & reservations'],
  ['FrameDocumentation / FrameUVWindow', /\bconst\s+FrameDocumentation\s*=/, 'Scene Doc barrier & detached UV viewer'],
  ['FramePlugins', /\bconst\s+FramePlugins\s*=/, 'Plugin lazy loader, bridge & contexts'],
  ['FrameSceneControl / FrameScenePrograms', /\bconst\s+FrameSceneControl\s*=/, 'Scene Control surfaces & ESM program runtime'],
  ['UI Undo / renderTree / bindNumber', /\bfunction\s+frameTrimHistory\s*\(/, 'UI history cap, Browser tree & numeric binding'],
  ['renderAttributes / renderMaterials', /\bfunction\s+renderAttributes\s*\(/, 'Attributes & Material/Texture managers'],
  ['frameInstallMaterialState / frameViewKind', /\bfunction\s+frameInstallMaterialState\s*\(/, 'Material state sync & projection kind'],
  ['FrameProjectFile / FrameFileSources', /\bconst\s+FrameProjectFile\s*=/, 'Bound HASH watcher & linked Instance files'],
  ['frameSaveHTML', /\basync\s+function\s+frameSaveHTML\s*\(/, 'Self-contained HTML Player export'],
  ['FrameGeometry', /\bconst\s+FrameGeometry\s*=/, 'Spline/surface worker pool coordinator'],
  ['FrameMorphMath / FrameMorph', /\bconst\s+FrameMorphMath\s*=/, 'Morph Tag solver, poses & skeleton import'],
  ['FrameSplinePhysics', /\bwindow\.FrameSplinePhysics\s*=/, 'XPBD spline vertex-mass physics'],
  ['FrameSpline', /\bwindow\.FrameSpline\s*=/, 'Editable cubic cages, tools & Patch orchestration'],
  // Native WebGPU engine script
  ['FrameWasmCore', /\bconst\s+\{\s*FrameWasmCore\s*,\s*measureClearance\s*\}\s*=/, 'Standalone WASM geometry/IO bridge'],
  ['FrameUnite', /\bconst\s+FrameUnite\s*=/, 'GPU slab/Hermite QEF Unite generator'],
  ['window.frameEngine', /\bwindow\.frameEngine\s*=\s*\(\(\)\s*=>/, 'WebGPU single-device engine root'],
  ['initializeCreaseSettings / normals', /\bfunction\s+initializeCreaseSettings\s*\(/, 'Logical vertex aliases & crease normal leases'],
  ['writePoseUniform / motion paths / grid', /\bfunction\s+writePoseUniform\s*\(/, 'Floating-origin poses, motion paths & grid'],
  ['evaluateBoolean', /\basync\s+function\s+evaluateBoolean\s*\(/, 'Boolean pool, GPU grid filter & seam isoparms'],
  ['withRenderMaterials / tiered atlas', /\bfunction\s+withRenderMaterials\s*\(/, 'Tiered 2D-array texture atlas & PBR pipelines'],
  ['drawNativeSurfaceLines / drawReplicaBatches', /\bfunction\s+drawNativeSurfaceLines\s*\(/, 'Occlusion-plane lines & affine replica batches'],
  ['renderFrameNow', /\bfunction\s+renderFrameNow\s*\(/, 'Frame render, Auto LOD, PathTracer & floating origin'],
  ['createRayPick / pickWorldPoint', /\bfunction\s+createRayPick\s*\(/, 'GPU surface/edge picking & navigation anchor'],
  ['undoEdit / drawGizmo / selectObjects', /\basync\s+function\s+undoEdit\s*\(/, 'Chronological GPU history, 3D gizmo & selection'],
  ['syncReplicas', /\bfunction\s+syncReplicas\s*\(/, 'Instance/Cloner/Symmetry occurrence evaluator'],
  ['loadHashMeshes / saveHash / loadHash', /\basync\s+function\s+loadHashMeshes\s*\(/, 'Streaming binary HASH & multi-format importers'],
  ['installSplineSurface / installFastPatch', /\basync\s+function\s+installSplineSurface\s*\(/, 'GPU CAD RMF-Ribbon & Organic fast-patch builder'],
  ['objectRelativeFrame / spline displays', /\bfunction\s+objectRelativeFrame\s*\(/, 'Lowest-common-ancestor frames & cage strokes'],
  ['runWasmPolygonKernel', /\bfunction\s+runWasmPolygonKernel\s*\(/, 'Mesh Line Cut, Loop, Close Hole, Bridge & weld'],
  ['createFrameCollaboration / initializeFrameAI', /\bfunction\s+createFrameCollaboration\s*\(/, 'Advisory collab & window.frameAI / WebMCP tools'],
];

const symbols = LANDMARKS.map(([name, pattern, role]) => {
  const idx = lines.findIndex(line => pattern.test(line));
  return {name, line: idx >= 0 ? idx + 1 : null, role};
});

if (process.argv.includes('--json')) {
  console.log(JSON.stringify({totalLines: lines.length, blocks, symbols}, null, 2));
} else {
  console.log(`index.html (${lines.length} lines, ${(Buffer.byteLength(html) / 1024).toFixed(1)} KB)\n`);
  console.log('Embedded <style>/<script> blocks:');
  for (const b of blocks) {
    const range = `${b.startLine}..${b.endLine}`.padEnd(14);
    console.log(`  ${range} ${b.id.padEnd(28)} ${b.type.padEnd(26)} ${String(b.kb + ' KB').padStart(10)}`);
  }
  console.log('\nOwning symbols & subsystems:');
  for (const s of symbols) {
    const ln = (s.line ? `L${s.line}` : 'MISSING').padEnd(8);
    console.log(`  ${ln} ${s.name.padEnd(44)} ${s.role}`);
  }
}
const missing = symbols.filter(s => !s.line);
if (missing.length) {
  console.error('Missing landmarks:', missing.map(s => s.name).join(', '));
  process.exitCode = 1;
}

import {readFile} from 'node:fs/promises';
import {createHash} from 'node:crypto';
import {morphPreviewWorkChecks} from './morph-preview-work.mjs';
import {gizmoRegressionChecks} from './gizmo-query-work.mjs';
import {findCode} from './source-extract.mjs';

function replaceBlock(html,start,next,replacement){
  const a=findCode(html,start),b=a?findCode(html,next,a.end):null;
  if(!a||!b||findCode(html,start,a.end))throw Error('Native source region missing or ambiguous: '+start);
  return html.slice(0,a.start)+replacement+html.slice(b.start);
}
export function reconstructLegacySource(current,morph,gizmo){
  if(!morph.sourceIndexSHA256||morph.sourceIndexSHA256!==gizmo.sourceIndexSHA256)throw Error('Legacy source provenance mismatch');
  let legacy=replaceBlock(current,'function previewEdit(','function afterEdit(',morph.previewEdit+'\n  ');
  legacy=replaceBlock(legacy,'function preview(n,segments,vertices=[])','function tangentBase(',morph.splinePreview+'\n  ');
  const needle='FrameMorph.previewEdit(t.morph.n,',call=findCode(legacy,needle);
  if(!call||findCode(legacy,needle,call.end))throw Error('Native polygon Morph caller missing or ambiguous');
  const beforeCall=legacy.slice(0,call.start),ifs=[...beforeCall.matchAll(/if\s*\(\s*t\s*\.\s*morph\s*\)\s*\{/g)],start=ifs.at(-1)?.index??-1,endHit=findCode(legacy,'new Float32Array(data)',call.end);
  if(start<0||!endHit)throw Error('Native polygon Morph caller missing or ambiguous');
  legacy=legacy.slice(0,start)+morph.polygonTransformBranch+legacy.slice(endHit.start);
  // Compare query work with the current appearance policy on both sides. The
  // immutable fixture retains its historical opacity; no old proof is relabelled.
  const oldOpacity="name==='P'?'.6':name==='SR'?'.55':'.5'",sharedOpacity="name==='P'?frameGizmoOpacity.plane:name==='SR'?frameGizmoOpacity.rotation:frameGizmoOpacity.normal";
  if(gizmo.drawGizmo.split(oldOpacity).length!==2)throw Error('Legacy gizmo opacity anchor missing or ambiguous');
  legacy=replaceBlock(legacy,'function singleSelectedControl(','function gizmoPart(',gizmo.singleSelectedControl+'\n    ');
  return replaceBlock(legacy,'function drawGizmo(','function pointerWorld(',gizmo.drawGizmo.replace(oldOpacity,sharedOpacity)+'\n    ');
}
export async function livePreviewWorkChecks(){
  const [html,morphText,gizmoText]=await Promise.all([
    readFile(new URL('../index.html',import.meta.url),'utf8'),
    readFile(new URL('./fixtures/morph-preview-legacy.json',import.meta.url),'utf8'),
    readFile(new URL('./fixtures/gizmo-query-legacy.json',import.meta.url),'utf8'),
  ]);
  const legacy=reconstructLegacySource(html,JSON.parse(morphText),JSON.parse(gizmoText));
  const morph=await morphPreviewWorkChecks(html,legacy),gizmo=await gizmoRegressionChecks(legacy,html);
  return {pass:morph.pass&&gizmo.pass,checks:[...morph.checks,...gizmo.checks],indexSHA256:createHash('sha256').update(html).digest('hex'),workcounts:{morph:morph.workcounts,gizmo:gizmo.workcounts??gizmo.largeWork}};
}

// Execute the shipped embedded helpers; fixtures supply only host state/DOM/ports.
import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {codecSource} from './hash-codec-fixture.mjs';
import {extractBetween,extractScript,findCode} from './source-extract.mjs';
const html=await readFile(new URL('../index.html',import.meta.url),'utf8').then(s=>s.replaceAll('\r\n','\n'));
const block=id=>extractScript(html,id);
export const inlineSource=block('frame-documentation-editor');
export const documentationPopupMarkup='<base href="/">'+['frame-documentation-shell','frame-documentation-editor'].map(id=>'<script id="'+id+'" type="text/plain">'+block(id)+'</script>').join('\n');
export const documentationHostSource=codecSource+'const FrameValue=createFrameHashCodec().values;\n'+extractBetween(html,'// Embedded popup documents.','const FrameViewWindows=');
const boundaryHit=findCode(inlineSource,'// Editor UI.');assert.ok(boundaryHit,'Embedded editor UI boundary exists');
export const editorSource=inlineSource.slice(boundaryHit.end);
const helpers=inlineSource.slice(0,boundaryHit.start);
const api=await import('data:text/javascript;base64,'+Buffer.from(helpers+'\n'+documentationHostSource+'\nconst {documentationWindowFeatures,installDocumentationGeometry}=createFrameDocumentationGeometry();\nexport {edit,selectionAfter,presentation,rebase,draftLimit,rescueRecord,readRescue,session,history,documentationWindowFeatures,installDocumentationGeometry,installDocumentationWindow};').toString('base64'));
export const {edit,selectionAfter,presentation,rebase,draftLimit,rescueRecord,readRescue,session,history,documentationWindowFeatures,installDocumentationGeometry,installDocumentationWindow}=api;
// CPU lifecycle fixtures inject the popup transport; native packaging has its own browser gate.
export const openPopupFixture=(host,token,features)=>host.open(new URL('blob:https://frame.example/'+token+'#'+token),'frame-docs-'+token,features);

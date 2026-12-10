// Structural verification of save/history/material entry points and shipped texture inputs.
import assert from 'node:assert/strict';
import {readFile,readdir} from 'node:fs/promises';
import {createHash} from 'node:crypto';
import {fileURLToPath} from 'node:url';
import {extractFunction} from './source-extract.mjs';

const root=new URL('../',import.meta.url),sha=value=>createHash('sha256').update(value).digest('hex');
const REQUIRED_FUNCTIONS=[
 'createFrameHashCodec','snapshot','checkpoint','commit','restore','frameUndoUI',
 'replaceMaterials','copySelectedMaterials','appearanceLibrary','syncMaterials',
 'undoObjectCopy','redoObjectCopy','decodeAppearancePlan','saveHash',
 'saveSceneFile','frameSaveBoundFile'
];

export async function textureDndSourceContractChecks(){
 const html=await readFile(new URL('index.html',root),'utf8'),checks=[];
 for(const fn of REQUIRED_FUNCTIONS){
  const body=extractFunction(html,fn);
  assert.ok(body.length>32,fn+' body');
  checks.push({name:'Owning runtime symbol '+fn,pass:true});
 }
 const files=(await readdir(new URL('textures/',root))).filter(f=>/^tex-\d+\.[0-9a-f]+\.webp$/.test(f)).sort();
 assert.equal(files.length,32,'Expected 32 built-in runtime WebP textures');
 for(const file of files){
  const bytes=await readFile(new URL('textures/'+file,root));
  assert.ok(bytes.length>64&&bytes.subarray(0,4).toString()==='RIFF'&&bytes.subarray(8,12).toString()==='WEBP',file);
  checks.push({name:'Valid WebP input textures/'+file,pass:true});
 }
 assert.ok(!html.includes('function framePruneGeneratedMaterials('));
 assert.ok(!html.includes('materialArchive'));
 checks.push({name:'No unpublished generated-material lifecycle dependency',pass:true});
 return {pass:true,indexSHA256:sha(html),checks,sourceBindingOnly:true,browserVerified:false,gpuVerified:false};
}
if(process.argv[1]===fileURLToPath(import.meta.url))console.log(JSON.stringify(await textureDndSourceContractChecks(),null,2));

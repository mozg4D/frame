// Lightweight bridge and reservation controls. This does not exercise either
// editor's scene file I/O. Run authorValueInterchange on the matching pair.
import assert from 'node:assert/strict';
import {authorRuntime,frameWasm} from './scene-data-runtime.mjs';
import {FrameValue} from './hash-codec-fixture.mjs';
import {isMainModule,runCPUSuite} from './test-policy.mjs';
import {guid,stamp} from './document-author-checks.mjs';
import {authorValueCases,editValue,valueRecord} from './document-author-values.mjs';

function authorValue(fixture){
  let root=null,commits=0;
  const node={nativeHash:guid(2)},owner=fixture.object?node.nativeHash:'scene';
  const {FrameAuthorData:data}=authorRuntime({nodes:[node],commit:fn=>{fn();commits++;}});
  data.attach(()=>root,v=>root=v);
  data.installed();
  const record=valueRecord(fixture),initial=stamp(data.get(owner));
  const expected={version:1,revision:1,records:[record]};
  const write=(next,token=stamp(data.get(owner)))=>data.replace(owner,token,[structuredClone(next)]);
  let written;
  try{
    written=write(record);
  }catch(e){
    assert.equal(commits,0,'Failed admission must not commit');
    assert.deepEqual(data.get(owner).data,{version:1,revision:0,records:[]});
    throw e;
  }
  assert.deepEqual(written.data,expected);
  assert.deepEqual(data.get(owner).data,expected);
  assert.throws(()=>write(editValue(record),initial),{code:'CONFLICT'});
  assert.deepEqual(write(record).data,expected);
  assert.equal(commits,1);
  const edited=editValue(record);
  assert.deepEqual(write(edited).data,{version:1,revision:2,records:[edited]});
  assert.deepEqual(data.history(expected,data.get(owner).data,owner),expected);
  assert.equal(commits,2);
  return {checks:['write and read','stale and unchanged writes','edit and inverse envelope']};
}

export const authorValueCpuStages=authorValueCases.map(fixture=>({id:fixture.id,run:()=>authorValue(fixture)}));
authorValueCpuStages.push({id:'G11-06-packed',run:()=>{
  // The native validator re-encodes the payload. An extra tag per element
  // would put all three admissible vectors above the 4 MiB wire limit.
  const checks=[];
  for(const [name,n,number,expected,suffix=''] of [['f64',685000,0.25,4190178],['negative zero',685000,-0,4190178],
      ['i32',697354,0,4194304,'xx'],['oversize',697354,0,4194305,'xxx']]){
    const record=valueRecord({item:()=>''});
    record.payload.data={a:'一'.repeat(n),b:'丁'.repeat(n)+suffix,v:Array(10000).fill(number)};
    const bytes=FrameValue.encode({version:1,revision:1,records:[record]});
    assert.equal(bytes.byteLength,expected,name+' fixture size');
    const error=frameWasm.authorValidate(3,bytes);
    if(expected<=4194304)assert.equal(error,'',name);
    else assert.match(error,/encoded limit/i);
    checks.push(name);
  }
  return {checks};
}});
authorValueCpuStages.push({id:'G11-06-over-limit',run:()=>{
  const node={nativeHash:guid(2)};
  const {FrameAuthorData:data}=authorRuntime({nodes:[node]});
  data.installed();
  const initial=data.get(node.nativeHash);
  // The values alone consume 4 MiB. Keys and envelope text exceed it.
  const over=valueRecord({item:()=>'A'.repeat(8192)});
  assert.throws(()=>data.replace(node.nativeHash,stamp(initial),[over]),{code:'INVALID_ARGUMENT'});
  assert.deepEqual(data.get(node.nativeHash),initial);
  return {checks:['over-limit text rejected before publication']};
}});
if(isMainModule(import.meta.url))await runCPUSuite('document-author-values-cpu',authorValueCpuStages,{cli:true});

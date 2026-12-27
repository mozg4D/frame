// Probe admission with the Web adapter and shipped planner. The byte length
// checks below guard the fixture. Expected envelopes come only from the input.
import assert from 'node:assert/strict';
import {authorRuntime} from './scene-data-runtime.mjs';
import {FrameValue} from './hash-codec-fixture.mjs';
import {isMainModule,runCPUSuite} from './test-policy.mjs';
import {stamp} from './document-author-checks.mjs';
import {budgetCases,budgetInput} from './document-author-budget.mjs';

function units(value){
  if(typeof value==='string')return value.length;
  if(value===null||typeof value!=='object')return 0;
  if(Array.isArray(value))return value.reduce((sum,v)=>sum+units(v),0);
  return Object.entries(value).reduce((sum,[k,v])=>sum+k.length+units(v),0);
}

function items(value){
  if(value===null||typeof value!=='object')return 1;
  return Object.values(value).reduce((sum,v)=>sum+items(v),1);
}

function run(fixture){
  const {original,inverse,added,allowed}=budgetInput(fixture);
  if(fixture.items){
    assert.equal(items(inverse),100000+fixture.offset);
    assert.equal(items(original),99998+fixture.offset);
    assert.ok(units(inverse)<2097152);
    assert.ok(FrameValue.encode(inverse).byteLength<4194304);
  }else if(fixture.wire){
    assert.equal(FrameValue.encode(inverse).byteLength,4194304+fixture.offset);
    assert.equal(FrameValue.encode(original).byteLength,4194304+fixture.offset-35);
    assert.ok(units(inverse)<2097152);
  }else{
    assert.equal(units(inverse),2097152+fixture.offset);
    assert.equal(units(original),2097152+fixture.offset-(fixture.retired?32:39));
    assert.ok(FrameValue.encode(inverse).byteLength<4194304);
  }
  let root=original,commits=0;
  const {FrameAuthorData:data}=authorRuntime({commit:fn=>{fn();commits++;data.changed();}});
  data.attach(()=>root,v=>root=v);
  data.installed();
  const before=data.get('scene');
  assert.deepEqual(before.data,original);
  const write=()=>data.replace('scene',stamp(before),added.records);
  if(allowed){
    assert.deepEqual(write().data,added);
    assert.deepEqual(data.history(before.data,root),inverse);
    assert.equal(commits,1);
  }else{
    assert.throws(write,{code:'LIMIT_EXCEEDED'});
    assert.deepEqual(data.get('scene'),before);
    assert.equal(commits,0);
  }
  return {checks:['fixture at stated boundary',allowed?'admit and restore':'refuse without mutation']};
}

export const budgetStages=budgetCases.map(fixture=>({id:fixture.id,run:()=>run(fixture)}));
if(isMainModule(import.meta.url))await runCPUSuite('document-author-budget-cpu',budgetStages,{cli:true});

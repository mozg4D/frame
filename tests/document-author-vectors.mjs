// G11-06. Compare packed numeric arrays and repeated CJK strings through the
// same writer, reader and history sequence as the scalar value fixtures.
import assert from 'node:assert/strict';
import {isMainModule,runCPUSuite} from './test-policy.mjs';
import {address,guid,stamp} from './document-author-checks.mjs';
import {authorValueInterchange,editValue,valueRecord} from './document-author-values.mjs';

function vector(id,length,value,wire){
  return {id,wire,item:i=>i===0?'字'.repeat(length):i===1?'語'.repeat(length):
    i===2?Array(10000).fill(value):null};
}

export const vectorCases=[
  vector('G11-06-int-control',680000,0,4090480),
  // The integer case fits the original WASM even without packing. Turning
  // those 10000 integers into Float64 instead costs 70000 additional bytes.
  vector('G11-06-int',692000,0,4162480),
  // A per-element tag in the Float64 vector would cost another 10000 bytes.
  vector('G11-06-double',685000,0.25,4190480),
  {id:'G11-06-cjk',item:()=>'字'.repeat(8180),wire:25270}
];

export function authorVectorInterchange(web,desktop,cases=vectorCases){
  return authorValueInterchange(web,desktop,cases);
}

if(isMainModule(import.meta.url)){
  const {authorRuntime}=await import('./scene-data-runtime.mjs');
  const {FrameValue}=await import('./hash-codec-fixture.mjs');
  const stages=vectorCases.map(fixture=>({id:fixture.id,run(){
    let root=null,commits=0;
    const owner='scene',peer=guid(2);
    const {FrameAuthorData:data}=authorRuntime({nodes:[{nativeHash:peer}],commit:fn=>{fn();commits++;}});
    data.attach(()=>root,v=>root=v);
    data.installed();
    const record=valueRecord(fixture,[address(peer,guid(1))]);
    const original={version:1,revision:1,records:[record]};
    // Guard only the synthetic input lengths. All expected values below
    // are constructed directly, without decoding the bytes under test.
    assert.equal(FrameValue.encode(original).byteLength,fixture.wire);
    const request={owner,expected:stamp(data.get(owner)),records:[record]};
    if(fixture.id!=='G11-06-cjk')assert.ok(Buffer.byteLength(JSON.stringify(request))<4194304);
    const write=args=>{
      const {owner,expected,records}=data.json(args);
      return data.replace(owner,expected,records);
    };
    try{
      assert.deepEqual(write(request).data,original);
    }catch(e){
      assert.equal(commits,0,'No failed write may publish');
      assert.equal(root,null);
      throw e;
    }
    const next=editValue(record);
    const written=write({owner,expected:stamp(data.get(owner)),records:[next]});
    assert.deepEqual(written.data,{version:1,revision:2,records:[next]});
    assert.deepEqual(data.history(original,root),original);
    assert.equal(commits,2);
    return {checks:['bounded input','write and edit','inverse']};
  }}));
  await runCPUSuite('document-author-vectors',stages,{cli:true});
}

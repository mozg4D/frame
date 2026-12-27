// G11-06 / G21-01. A JSON round trip cannot distinguish an integer from the
// same number stored as Float64. Check the numeric tags of small saved fixtures
// separately from semantic checks and the existing exact 4 MiB admissions.
import assert from 'node:assert/strict';
import {gunzipSync} from 'node:zlib';
import {isMainModule,runCPUSuite} from './test-policy.mjs';
import {H} from './hash-codec-fixture.mjs';
import {checkAuthor,checkDocument,guid,replace,save} from './document-author-checks.mjs';
import {authorFile,envelope,sourceRecord} from './document-author-fixtures.mjs';

const owner=guid(8600),rows=[[owner,'Numbers',null]];
const ints=[-2147483648,-65,-1,0,63,64,2147483647],floats=[0.125,-0.5,4.25];
const mixed=[1,0.25,-2],wide=[2147483648,1,-3];
const opaque={id:guid(8601),name:'Numbers',revision:0,kind:'opaque',refs:[],
  payload:{format:'frame.test',version:1,data:{ints,floats,mixed,wide,high:9007199254740991,signed:-128,decimal:0.125}}};
const cases={
  metadata:[envelope(7,[sourceRecord(8601),sourceRecord(8602)]),envelope(4,[sourceRecord(8601)])],
  empty:[envelope(7,[]),envelope(4,[])],
  json:[envelope(1,[opaque]),envelope(1,[opaque])]
};
const input=([root,authorData])=>authorFile({root,groups:[{hash:owner,name:'Numbers',authorData}]});

// Read a single unchunked parameter block. H.index supplies only outer record
// framing. Keep numeric representations and values without using H.read or the
// application's value decoder. No general file-reader or import path is needed.
function tags(raw){
  let pos=0;
  const dictionary=[],out={};
  function bytes(n){
    assert.ok(Number.isSafeInteger(n)&&n>=0&&n<=raw.length-pos,'truncated fixture');
    const at=pos;pos+=n;
    return raw.subarray(at,pos);
  }
  function uint(){
    let result=0;
    for(let scale=1;scale<=2**49;scale*=128){
      const b=bytes(1)[0];
      result+=(b&127)*scale;
      if(b<128)return result;
    }
    assert.fail('unexpected integer length');
  }
  const number=()=>bytes(8).readDoubleLE();
  function visit(path,depth){
    assert.ok(depth<64);
    const tag=bytes(1)[0];
    const child=k=>visit(path?path+'.'+k:k,depth+1);
    const put=value=>{if(path.startsWith('authorData.'))out[path.slice(11)]=[tag,value];};
    if(tag<=3)return;
    if(tag===4||tag===5)return put(tag===4?uint():-uint()-1);
    if(tag===6)return put(number());
    if(tag===7||tag===12){
      const s=tag===7?bytes(uint()).toString('utf8'):bytes(2*uint()).toString('utf16le');
      dictionary.push(s);return s;
    }
    if(tag===8){const n=uint();assert.ok(n<dictionary.length);return dictionary[n];}
    if(tag===11){bytes(1);bytes(uint());return;}
    const count=uint();
    assert.ok(count<=raw.length-pos);
    if(tag===9){for(let i=0;i<count;i++)child(i);return;}
    if(tag===10){
      for(let i=0;i<count;i++){
        const k=visit('',depth+1);assert.equal(typeof k,'string');child(k);
      }
      return;
    }
    assert.ok(tag===13||tag===14,'unknown fixture tag');
    const values=[];
    for(let i=0;i<count;i++){
      if(tag===13)values.push(number());
      else {const n=uint();values.push(n%2?-(n+1)/2:n/2);}
    }
    put(values);
  }
  visit('',0);
  assert.equal(pos,raw.length);
  return out;
}

function expected(data){
  const result={version:[4,1],revision:[4,data.revision]};
  for(const [i,r] of data.records.entries()){
    const prefix='records.'+i+'.';
    result[prefix+'revision']=[4,r.revision];
    if(r.kind==='opaque'){
      result[prefix+'payload.version']=[4,1];
      result[prefix+'payload.data.ints']=[14,ints];
      result[prefix+'payload.data.floats']=[13,floats];
      result[prefix+'payload.data.mixed']=[13,mixed];
      result[prefix+'payload.data.wide']=[13,wide];
      result[prefix+'payload.data.high']=[4,9007199254740991];
      result[prefix+'payload.data.signed']=[5,-128];
      result[prefix+'payload.data.decimal']=[6,0.125];
    }
  }
  return result;
}

async function inspect(file,values,label){
  const bytes=Buffer.from(file.base64,'base64'),index=await H.index(new Blob([bytes]));
  const actual=[];
  for(const key of [H.K.parameters,H.address(owner,'parameters')]){
    const row=index.get(key);
    if(!row){actual.push(null);continue;}
    assert.ok(row.encoding===8||row.encoding===264,label+' unexpected parameter framing');
    const raw=bytes.subarray(row.offset,row.offset+row.length);
    actual.push(tags(row.encoding===8?raw:gunzipSync(raw)));
  }
  assert.deepEqual(actual,values.map(expected),label+' scene and object numeric types');
}

async function check(call,values,depth,label){
  await checkDocument(call,{rows,depth},label);
  await checkAuthor(call,'scene',values[0],label+' scene');
  await checkAuthor(call,owner,values[1],label+' object');
}

// Run the writer-only probes separately from the four-direction budget tests.
// A binary input isolates metadata writing. A JSON command exercises conversion.
export async function authorNumberTypes(web,desktop,modes=Object.keys(cases)){
  const results=[],failures=[];
  for(const mode of modes)for(const [host,call] of [['Web',web],['EXE',desktop]]){
    const values=cases[mode],label='G11-06-'+mode+' '+host;
    try{
      if(mode==='json'){
        await call('scene.open',await input([]));
        await replace(call,'scene',[opaque]);
        await replace(call,owner,[opaque]);
      }else await call('scene.open',await input(values));
      await check(call,values,mode==='json'?[2,0]:[0,0],label);
      const file=await save(call);
      await inspect(file,values,label);
      await call('scene.open',file);
      await check(call,values,[0,0],label+' reopened');
      results.push({host,mode});
      console.log('PASS',label,'numeric tags and semantic reopen');
    }catch(e){failures.push(e);console.error('FAIL',label,e.message);}
  }
  for(const call of [web,desktop])await call('scene.new');
  if(failures.length)throw new AggregateError(failures,'Author number representations differ');
  return results;
}

if(isMainModule(import.meta.url)){
  const stages=Object.entries(cases).map(([mode,values])=>({id:mode,run:async()=>{
    await inspect(await input(values),values,mode);
    return {checks:['scene and object tags from synthetic binary']};
  }}));
  stages.push({id:'double-control',run:()=>{
    const value=Buffer.alloc(8);value.writeDoubleLE(1);
    const body=Buffer.from([10,1,7,10,...Buffer.from('authorData'),10,1,7,7,...Buffer.from('version')]);
    const integer=Buffer.concat([body,Buffer.of(4,1)]),double=Buffer.concat([body,Buffer.of(6),value]);
    assert.deepEqual(tags(integer),{version:[4,1]});
    assert.deepEqual(tags(double),{version:[6,1]});
    assert.equal((double.length-integer.length)*Object.keys(expected(cases.metadata[0])).length,28);
    return {checks:['same value, different encoding']};
  }});
  await runCPUSuite('document-author-numbers',stages,{cli:true});
}

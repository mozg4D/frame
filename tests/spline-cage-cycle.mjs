// One authored spline. Inspect/replace and unedited save/reopen are independent.
// Pass --pair for four routes, --fixture for the codec, --headless for PWA or --desktop --binary=... for EXE.
import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {H} from './hash-codec-fixture.mjs';
import {extractBetween} from './source-extract.mjs';
import {loadActualBrowserFrameWasmCore} from './wasm-browser-core.mjs';
import {connectNativeBridge, option, repoRoot} from './native-test-harness.mjs';

const html=await readFile(new URL('../index.html',import.meta.url),'utf8');
const frameWasm=await loadActualBrowserFrameWasmCore();
const codec=Function('globalThis','defaults','definitions',extractBetween(html,'function frameCellLoops(','// The cubic kernel')
  +';return createFrameSplineCodec(["spline"]);')({frameWasm},fields=>({...fields}),{spline:['Spline','',{'angle approximation':10}]});
const id='123456789abcdef0123456789abcdef0';
const expected={
  version:2,next:73,approximation:{angle:13},vertices:{v1:[1.123456789012345,0,0],v2:[8,0,0]},
  segments:{s1:{id:'s1',a:'v1',b:'v2',ha:[4,0,0],hb:[-1,0,0],soft:false,boundary:true,sequence:'q1',approximation:{angle:7}}},
  sequences:[{id:'q1',first:'v1',closed:false,segments:['s1']}],
  freeHandles:{v1:{in:[-2,0,0],out:[90,0,0]}}
};
const equal=structuredClone(expected);
equal.segments.s1.ha=[3,0,0];
equal.freeHandles.v1.in=[-3,0,0];
function aliasCage(sep='|'){
 const data={version:3,next:78,approximation:{angle:10},vertices:{},segments:{},sequences:[],freeHandles:{},sourceCells:[]};
 const rings=[['a','b'+sep+'c','d'],['a'+sep+'b','c','e']];
 for(const [i,vertices] of rings.entries()){
  for(const [j,a] of vertices.entries()){
   const b=vertices[(j+1)%3],id='s'+i+j,sequence='q'+i+j;
   data.vertices[a]=[10*i+(j===1?3:0),j===2?4:0,0];
   data.segments[id]={id,a,b,ha:[0,0,0],hb:[0,0,0],sequence};
   data.sequences.push({id:sequence,first:a,segments:[id],closed:false});
  }
  data.sourceCells.push(vertices);
 }
 return data;
}
function vertexRecord(data) {
  // v3 used vertex indices. Replace only the v4 version and empty cell count.
  const prefix=codec.encode({type:'spline',params:{},data:{...data,sourceCells:[]}}).slice(0,-4);
  const h=new DataView(prefix.buffer);
  assert.equal(h.getUint16(8,true),4);
  h.setUint16(8,3,true);
  const ids=Object.keys(data.vertices);
  const words=[data.sourceCells.length,...data.sourceCells.flatMap(c=>[c.length,...c.map(v=>ids.indexOf(v))])];
  const bytes=new Uint8Array(prefix.length+4*words.length);
  bytes.set(prefix);
  const block=new DataView(bytes.buffer,prefix.length);
  words.forEach((w,i)=>block.setUint32(4*i,w,true));
  return bytes;
}
function checkIndexedRims() {
  const data=aliasCage(),put=d=>codec.encode({type:'spline',params:{},data:d});
  const expected=data.sourceCells.map((c,i)=>({loops:[c.map((_,j)=>({edge:'s'+i+j,reversed:false}))]}));
  const bytes=put(data);
  const get=b=>codec.decode(b.slice()).data.sourceCells;
  assert.deepEqual(get(bytes),expected);
  assert.deepEqual(get(vertexRecord(data)),expected);
  assert.deepEqual(codec.decode(bytes).data.sourceCells,expected);
  const mixed=structuredClone(data);
  mixed.sourceCells[1]=expected[1];
  assert.deepEqual(put(mixed),bytes);
  const missing=aliasCage(':');
  delete missing.segments.s00;
  missing.sequences.shift();
  assert.throws(()=>get(vertexRecord(missing)),/boundary/);
  assert.throws(()=>put(missing),/boundary/);
  const invalid=bytes.slice();
  invalid[invalid.length-1]=2;
  assert.throws(()=>get(invalid),/boundary/);
  assert.throws(()=>get(bytes.slice(0,-1)),/boundary/);
  const long={...data,sourceCells:Array(4096).fill(data.sourceCells[0])};
  const stats=()=>frameWasm.diagnostics().stats.splineBoundaryChecks;
  const start=stats(),last=get(put(long)).at(-1);
  assert.deepEqual(last,expected[0]);
  assert.equal(stats()-start,2,'One bounded pass per encode or decode, independent of cell count');
  checks+=10;
}
function cellCage() {
  const loops=[], d={version:4,next:73,approximation:{angle:13},vertices:{},segments:{},sequences:[],freeHandles:{},sourceCells:[{loops}]};
  // Opposite windings for the rim and hole. Each loop traverses its last edge backwards.
  for(const [prefix,points] of [['a',[[0,0,0],[8,0,0],[0,8,0]]],['b',[[1,1,0],[1,2,0],[2,1,0]]]]) {
    const loop=[];
    for(let i=0;i<3;i++) {
      d.vertices[prefix+i]=points[i];
      const id='e'+prefix+i, a=prefix+(i===2?0:i), b=prefix+(i===2?2:i+1), sequence='q'+prefix+i;
      d.segments[id]={id,a,b,ha:[0,0,0],hb:[0,0,0],sequence};
      d.sequences.push({id:sequence,first:a,closed:false,segments:[id]});
      loop.push({edge:id,reversed:i===2});
    }
    loops.push(loop);
  }
  return d;
}
async function seed(data=expected,breakHole=false) {
  const {K,T,address}=H;
  const bytes=data instanceof Uint8Array?data:codec.encode({type:'spline',params:{},data});
  if(breakHole) {
    // Last field in this v4 shape is the orientation of the hole closing edge.
    assert.equal(bytes.at(-1),1);
    bytes[bytes.length-1]=0;
  }
  const rows=[
    [K.version,T.uint32,Uint32Array.of(1)],[K.all,T.ids,[id]],
    [K.parameters,T.value,{version:1,frame:0,total:120,materials:[]}],
    [address(id,'type'),T.bytes,Uint8Array.of(0)],[address(id,'name'),T.text,'Spline cycle'],
    [address(id,'spline'),T.bytes,bytes]
  ];
  const blobs=await Promise.all(rows.map(async([id,type,value])=>(await H.pack({id,type,value})).blob));
  return Buffer.from(await new Blob(blobs).arrayBuffer()).toString('base64');
}
async function decode(base64) {
  const blob=new Blob([Buffer.from(base64,'base64')]),index=await H.index(blob);
  const bytes=await H.read(blob,index.get(H.address(id,'spline')));
  return codec.decode(bytes).data;
}
const pair=process.argv.includes('--pair');
const errors=[],zeroSigns=[];
let checks=0;
function verify(stage,d,want=expected) {
  function normalizeZero(v,w,path) {
    if(typeof v==='number' && v===0 && w===0 && !Object.is(v,w)) {
      zeroSigns.push({stage,path,actual:Object.is(v,-0)?'-0':'+0'});
      return w;
    }
    if(Array.isArray(v)) return v.map((x,i)=>normalizeZero(x,w?.[i],path+'['+i+']'));
    if(v&&typeof v==='object') return Object.fromEntries(Object.entries(v).map(
      ([k,x])=>[k,normalizeZero(x,w?.[k],path+'.'+k)]));
    return v;
  }
  const check=(key,got,want)=>{
    checks++;
    try {assert.deepEqual(normalizeZero(got,want,key),want);}
    catch(e) {errors.push({stage,key,got:got??null,want,detail:e.message});}
  };
  check('freeHandles',d?.freeHandles?.v1,want.freeHandles.v1);
  check('vertex precision',d?.vertices?.v1?.[0],want.vertices.v1[0]);
  check('angle',d?.approximation?.angle,13);
  check('next',d?.next,73);
  check('version',d?.version,2);
  const edge=d?.segments?.s1;
  for(const key of ['id','a','b','ha','hb','soft','boundary','sequence','approximation'])
    check('segment.'+key,edge?.[key],want.segments.s1[key]);
  check('sequences',d?.sequences,want.sequences);
}
const fixture=await seed();
verify('fixture',await decode(fixture));
assert.deepEqual(errors,[]);
const cells=pair||process.argv.includes('--cells')?cellCage():null;
if(cells) {
  checkIndexedRims();
  const typed=await decode(await seed(cells));
  const prepare=Function('n',extractBetween(html,"if(n.type==='spline'&&n.splineData){",
    'const editingNow = isEditing(), version = liveVersions.get(n)'));
  const run=data=>prepare({type:'spline',splineData:data,params:{'angle approximation':13}});
  run(typed);
  assert.deepEqual(typed.sourceCells,cells.sourceCells);
  const generated=cellCage(),legacy=cellCage();
  generated.sourceCells[0].id=1;
  legacy.version=2;
  for(const derived of [generated,legacy]) {
    run(derived);
    assert.equal(derived.sourceCells,undefined);
    assert.equal(derived.version,2);
  }
  checks+=5;
}
// Run with --fixture --wire on a freshly built module. Reordering the rim
// reverses a segment. Deleting it must not leave a stale reference or lose
// the second, independent cell.
function checkCellWire(core) {
  const input=cellCage();
  input.sourceCells=input.sourceCells[0].loops.map(loop=>({loops:[loop]}));
  const ordered=core.splineSetSegmentsAsSequence(input,['ea0','ea1','ea2']);
  assert.equal(ordered.ok,true);
  const d=ordered.data;
  assert.equal(d.sourceCells.length,2);
  assert.notDeepEqual(d.sourceCells[0],input.sourceCells[0]);
  assert.deepEqual(d.sourceCells[1],input.sourceCells[1]);
  const reparse=data=>codec.decode(codec.encode({type:'spline',params:{},data}).slice()).data;
  assert.deepEqual(reparse(d).sourceCells,d.sourceCells);
  const bad=structuredClone(d);
  const edge=bad.sourceCells[1].loops[0][2];
  edge.reversed=!edge.reversed;
  assert.throws(()=>core.splineDeleteElements(bad,{segments:['ea1']}),'disconnected WASM boundary');
  const cut=core.splineDeleteElements(d,{segments:['ea1']}).data;
  assert.equal(Object.hasOwn(cut.segments,'ea1'),false);
  assert.deepEqual(reparse(cut).sourceCells,[input.sourceCells[1]]);
  checks+=8;
}
if(process.argv.includes('--wire')) {
  const {loadFrameWasm}=await import('../native/wasm/frame_wasm_loader.mjs');
  checkCellWire(frameWasm);
  const loader=await loadFrameWasm(await readFile(new URL('../wasm/frame-core.wasm',import.meta.url)));
  checkCellWire(loader);
  const ex=loader.exports,p=ex.frame_wasm_alloc(32);
  assert(p);
  try {
    new Uint32Array(loader.memory.buffer,p,8).fill(0);
    const call=(ptr,bytes,n,legacy,v)=>ex.frame_wasm_spline_boundaries(ptr,bytes,5,n,legacy,v);
    for(const args of [[0,4,0,0,4],[p+1,4,0,0,4],[p,3,0,0,4],[p,32,0xffffffff,0,4],
      [p,32,0,0xffffffff,4],[p,4,0,0,2],[loader.memory.buffer.byteLength-4,8,0,0,4]])
      assert.equal(call(...args),0);
    assert.equal(call(p,4,0,0,4),1);
    checks+=8;
  } finally {ex.frame_wasm_free(p);}
}
async function exercise(write,read=write) {
  let call;
  const open=async (base64,target=write)=>{
    call=target;
    await call('scene.new');
    await call('scene.open',{name:'spline-cycle.hash',base64});
  };
  const inspect=async()=>(await call('spline.inspect',{id})).data;
  const save=async (stage,want=expected)=>{
    const {base64}=await call('scene.export',{format:'hash',includeData:true});
    try {verify(stage,await decode(base64),want);} catch(e) {errors.push({stage,error:e.message});}
    return base64;
  };
  try {
    await open(fixture);
    const cycles=pair||process.argv.includes('--strict-mm')?6:1;
    for(let i=0;i<cycles;i++) {
      const untouched=await save('untouched bytes '+i);
      await open(untouched,i%2?write:read);
      verify('untouched reopen '+i,await inspect());
    }
  } catch(e) {errors.push({stage:'untouched',error:e.message});}
  // An omitted conversion on both import and export cancels out until
  // the first operation combines a segment end with a free handle.
  try {
    await open(fixture);
    await call('spline.tangents',{id,vertices:['v1'],action:'equal'});
    await save('equal bytes',equal);
    await call('edit.history',{action:'undo'});
    await save('undo bytes');
    if (pair||process.argv.includes('--negative')) {
      for (const [name,mutate] of [
        ['malformed free end',d=>{d.freeHandles.v1.in=[1,2];}],
        ['orphaned vertex',d=>{d.vertices.v3=[1,1,1];}],
        ['duplicate sequence',d=>{d.sequences.push({...d.sequences[0],segments:[],first:null});}],
      ]) {
        const data=structuredClone(expected);
        mutate(data);
        await assert.rejects(call('spline.replace',{id,data}),name);
        verify(name,await inspect());
      }
    }
    await call('edit.history',{action:'redo'});
    const redone=await save('redo bytes',equal);
    await open(redone,read);
    const edited=await inspect();
    verify('redo reopen',edited,equal);
    if(pair) {
      await call('spline.replace',{id,data:edited});
      await open(await save('edited return bytes',equal));
      verify('edited return',await inspect(),equal);
    }
  } catch(e) {errors.push({stage:'equal',error:e.message});}
  await open(fixture);
  const original=await inspect();
  verify('inspect',original);
  await call('spline.replace',{id,data:original});
  verify('replace',await inspect());
  const replaced=await save('replaced bytes');
  await open(replaced,read);
  verify('replaced reopen',await inspect());
  if(cells) {
    const checkLoops=(stage,data)=>{
      checks++;
      try {assert.deepEqual(data.sourceCells,cells.sourceCells);}
      catch(e) {errors.push({stage,detail:e.message});}
    };
    await open(await seed(cells));
    const initial=await inspect();
    checkLoops('cell inspect',initial);
    await call('spline.replace',{id,data:initial});
    checkLoops('cell replace',await inspect());
    const {base64}=await call('scene.export',{format:'hash',includeData:true});
    checkLoops('cell bytes',await decode(base64));
    await open(base64,read);
    checkLoops('cell reopen',await inspect());
    const broken=structuredClone(cells);
    broken.sourceCells[0].loops[1][2].reversed=false;
    await assert.rejects(call('spline.replace',{id,data:broken}),'broken hole');
    checkLoops('rejected hole edit',await inspect());
    const badFile=await seed(cells,true);
    await assert.rejects(decode(badFile),'disconnected SLP1 boundary');
    await assert.rejects(call('scene.open',{name:'broken-hole.hash',base64:badFile}),'disconnected HASH boundary');
    checkLoops('rejected hole import',await inspect());
    if(pair) {
      const {base64:returned}=await call('scene.export',{format:'hash',includeData:true});
      checkLoops('returned cell bytes',await decode(returned));
      await open(returned);
      checkLoops('returned cell reopen',await inspect());
    }
    // Both vertex pairs stringify to the same delimiter key. Start from an
    // actual v3 wire record, edit the projected v4 cage and return it to the writer.
    const input=aliasCage();
    await open(await seed(vertexRecord(input)));
    const edited=await inspect();
    const expectedEdges=[['s00','s01','s02'],['s10','s11','s12']];
    const checkEdges=d=>assert.deepEqual(d.sourceCells.map(c=>c.loops[0].map(r=>r.edge)),expectedEdges);
    assert.equal(edited.version,4);
    const untouched=await call('scene.export',{format:'hash',includeData:true});
    checkEdges(await decode(untouched.base64));
    checkEdges(edited);
    edited.vertices.a[2]=.375;
    await call('spline.replace',{id,data:edited});
    await call('edit.history',{action:'undo'});
    const undone=await inspect();
    assert.equal(undone.vertices.a[2],0);
    checkEdges(undone);
    const invalid=structuredClone(edited);
    invalid.sourceCells[0].loops[0][0].edge='s10';
    await assert.rejects(call('spline.replace',{id,data:invalid}));
    await call('edit.history',{action:'redo'});
    const saved=await call('scene.export',{format:'hash',includeData:true});
    checkEdges(await decode(saved.base64));
    await open(saved.base64,read);
    const actual=await inspect();
    checkEdges(actual);
    assert.equal(actual.vertices.a[2],.375);
    checks+=9;
  }
}
let session;
try {
  if(pair) {
    const {webHost,desktopHost}=await import('./ungroup-baseline-hosts.mjs');
    session=await webHost(repoRoot);
    const desktop=await desktopHost(repoRoot);
    try {
      const core=(await session.call('diagnostics.frame')).coreSourceId;
      assert.ok(core);
      assert.equal((await desktop.call('diagnostics.frame')).coreSourceId,core);
      console.log(core,session.adapter,desktop.adapter);
      const hosts=Object.entries({web:session.call,native:desktop.call});
      for(const [from,write] of hosts) for(const [to,read] of hosts) {
        const start=checks, prior=errors.length;
        try {await exercise(write,read);} catch(e) {errors.push({stage:'route',error:e.stack});}
        console.log(errors.length===prior?'PASS':'FAIL',from,'to',to,checks-start,'spline checks');
        for(let i=prior;i<errors.length;i++) Object.assign(errors[i],{from,to});
      }
    } finally {await desktop.close();}
  } else if (option('binary')) {
    session=await connectNativeBridge({executable:option('binary'),mode:process.argv.includes('--desktop')?'desktop':'cpu-core'});
    await exercise((name,args={})=>session.call(name,args));
  } else if (process.argv.includes('--headless')) {
    const {launch,ready}=await import('../tools/browser.mjs');
    session=await launch({headless:true});
    await ready(session.page);
    const adapter=await session.page.evaluate(()=>{
      const a=frameEngine.renderer.device.adapterInfo;
      return [a.vendor,a.architecture,a.device,a.description,a.isFallbackAdapter];
    });
    assert.ok(adapter.slice(0,4).some(Boolean)&&!adapter[4]&&!/swiftshader|software|llvmpipe|lavapipe|basic render/i.test(adapter.join(' ')));
    console.log({adapter});
    await exercise((name,args={})=>session.page.evaluate(async([name,args])=>{
      const start=performance.now();
      while(!frameEngine.idle||frameFiles.busy) {
        if(performance.now()-start>15000) throw Error('Editor busy before '+name);
        await new Promise(requestAnimationFrame);
      }
      return frameAI.call(name,args);
    },[name,args]));
  } else assert.ok(process.argv.includes('--fixture'),'Pass --headless, --binary or --fixture');
} catch(e) {
  errors.push({error:e.stack});
} finally {
  const exit=await session?.close();
  if(exit) assert.equal(exit.code,0);
}
console.log(JSON.stringify({checks,zeroSigns,errors},null,2));
if(errors.length)process.exitCode=1;

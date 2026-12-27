// Launch from the checkout under test. The runner can live in another checkout.
// Node alone checks the real binary codec and browser sampling adapter.
// --hosts opens isolated hardware editors in sequence. --binary=<exe> is optional.
// --incoming also checks right-hand Step handles and requires a rebuilt core.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {join,resolve} from 'node:path';
import {fileURLToPath,pathToFileURL} from 'node:url';

const root=process.cwd(),load=name=>import(pathToFileURL(join(root,'tests',name+'.mjs')).href);
const {H}=await load('hash-codec-fixture');
const owner='1'.repeat(32),hard=['hard','hard','hard'],mixed=['step','hard','hard'];

async function pack(track) {
  const {K,T,address}=H;
  const rows=[
    [K.version,T.uint32,new Uint32Array([1])],[K.all,T.ids,[owner]],
    [K.parameters,T.value,{version:1,frame:0,total:120,materials:[]}],
    [address(owner,'type'),T.bytes,new Uint8Array([0])],[address(owner,'name'),T.text,'Step'],
    [address(owner,'parameters'),T.value,{version:1,tags:[],animation:[['position',track]]}]
  ];
  const blob=new Blob(await Promise.all(rows.map(async ([id,type,value])=>(await H.pack({id,type,value})).blob)));
  return Buffer.from(await blob.arrayBuffer()).toString('base64');
}

export async function stepFixture(modes=mixed) {
  const key=(v,mode)=>({v:[v,v,v],axes:[0,1,2],modes:mode,interp:mode[0],auto:[false,false,false]});
  return pack({kind:'number',dimensions:3,base:[0,0,0],keys:[[0,key(0,modes)],[3,key(6,hard)]]});
}

const incomingFrames=[0,1,2,3,4,5,6],holdFrames=[0,1,2,3];
const incomingValues=[[0,0,0],[0,3,3],[9,6,6]];
// hash_codec.cpp imports position keys in metres (x * .001) and writes
// millimetres (x * 1000). For 9 mm these are consecutive Float64 values
// after zero, one and two native saves. A browser save must keep every bit.
const wireX=[9,9.000000000000002,9.000000000000004];
export async function incomingFixture() {
  return pack({kind:'number',dimensions:3,base:[0,0,0],keys:incomingValues.map((v,i)=>[i*3,{
    v,axes:[0,1,2],modes:i===1?mixed:hard,interp:i===1?'step':'hard',auto:[false,false,false],
    ...(i===1?{tin:[1,0,0],hin:[100,0,0]}:{})
  }])});
}

function incomingExpected() {
  // The explicit incoming control is (2,100). Solve x(u) independently.
  return incomingFrames.map(f=>{
    if(f===0||f>=3)return [f===6?9:0,f,f];
    let lo=0,hi=1;
    for(let i=0;i<60;i++){
      const u=(lo+hi)/2;
      if(3*u*u*(2-u)<f)lo=u;else hi=u;
    }
    return [300*lo*lo*(1-lo),f,f];
  });
}

async function wire(base64,incoming=false,nativeSaves=0) {
  const blob=new Blob([Buffer.from(base64,'base64')]),index=await H.index(blob);
  const read=key=>H.read(blob,index.get(key));
  const [id]=await read(H.K.all);
  const data=await read(H.address(id,'parameters'));
  const track=data.animation.find(([path])=>path==='position')?.[1];
  assert.equal(track?.kind,'number');
  assert.deepEqual(track.keys.map(([f])=>f),incoming?[0,3,6]:[0,3]);
  assert.deepEqual(track.keys.map(([,k])=>k.v),incoming?[[0,0,0],[0,3,3],[wireX[nativeSaves],6,6]]:[[0,0,0],[6,6,6]]);
  if(incoming) {
    const key=track.keys[1][1];
    assert.equal(key.tin[0],1);
    assert.equal(key.hin[0],100);
    assert.equal(key.auto[0],false);
  }
  return {id,track,modes:track.keys.map(([,k])=>k.modes)};
}

function expected(modes) {
  return [0,1,2,3].map(f=>modes.map(mode=>mode==='step'&&f<3?0:2*f));
}

function verify(reports) {
  // Finish save and reopen before reporting any evaluation disagreement.
  const failures=[];
  for(const {label,initial,saved,samples,reopened,wanted} of reports){
    if(JSON.stringify(initial)!==JSON.stringify(wanted)||JSON.stringify(saved)!==JSON.stringify(wanted))
      failures.push(label+' wire');
    for (const [name,points] of Object.entries({samples,reopened})) {
      const target=wanted.length===3?incomingExpected():expected(wanted[0]);
      if(points.length!==target.length||points.some((p,i)=>p.length!==3||p.some((v,j)=>!Number.isFinite(v)||Math.abs(v-target[i][j])>1e-8)))
        failures.push(label+' '+name);
    }
  }
  console.log(JSON.stringify(reports));
  assert.deepEqual(failures,[],'Step interchange failures: '+failures.join(', '));
}

async function cpu() {
  const {extractFunction}=await load('source-extract');
  const {loadActualBrowserFrameWasmCore}=await load('wasm-browser-core');
  const core=await loadActualBrowserFrameWasmCore(),html=readFileSync(join(root,'index.html'),'utf8');
  const names=['framePackTrack','frameUnpackTrack','frameHasAxis','frameSortedFrames','frameCurveDimensions',
    'frameBaseNumbers','frameKeyNumbers','frameSampleRaw','frameSampleCurveComponent','frameSetAuto',
    'frameSetKeyComponent','frameKeyMode','frameHandleTime','frameSetHandleTime','frameSetMode',
    'frameSegmentControl','frameBezierTime','frameAxisHandle','frameWriteAxisHandle','frameFreezeAxis',
    'frameNewVectorKey','framePutAxisRecord','frameAxisRecord','frameDeleteAxisKey','frameInsertCurveKey'];
  const src=names.map(n=>extractFunction(html,n)).join('\n');
  const browser=new Function('globalThis',src+'\nreturn {'+names.join(',')+'};')({frameWasm:core});
  const sample=(t,frames=holdFrames)=>frames.map(f=>browser.frameSampleRaw(t,f));
  const reports=[];
  for(const modes of [hard,mixed]) {
    const first=await wire(await stepFixture(modes)),t=browser.frameUnpackTrack(first.track);
    const samples=sample(t),second=await wire(await pack(browser.framePackTrack(t,false)));
    reports.push({label:'CPU '+modes[0],wanted:[modes,hard],initial:first.modes,saved:second.modes,
      samples,reopened:sample(browser.frameUnpackTrack(second.track))});
  }
  if(process.argv.includes('--incoming')) {
    const first=await wire(await incomingFixture(),true),t=browser.frameUnpackTrack(first.track);
    const samples=sample(t,incomingFrames),second=await wire(await pack(browser.framePackTrack(t,false)),true);
    reports.push({label:'CPU incoming',wanted:[hard,mixed,hard],initial:first.modes,saved:second.modes,
      samples,reopened:sample(browser.frameUnpackTrack(second.track),incomingFrames)});
    const record=browser.frameAxisRecord(t,3,0);
    assert.deepEqual(record.in,[-1,100]);
    assert.deepEqual(record.out,[0,0]);
    assert.ok(Math.abs(browser.frameSampleRaw(t,16/9)[0]-400/9)<1e-9);
    browser.frameDeleteAxisKey(t,3,0);
    browser.framePutAxisRecord(t,3,0,record);
    assert.deepEqual(sample(t,incomingFrames),samples);

    // Splitting the hold changes the next neighbour of the Step key.
    // Freeze its automatic incoming tangent before that change.
    const automatic=browser.frameUnpackTrack(first.track);
    automatic.keys.get(3).v[0]=3;
    automatic.keys.get(3).auto[0]=true;
    const before=sample(automatic,incomingFrames);
    const autoRecord=browser.frameAxisRecord(automatic,3,0);
    browser.frameDeleteAxisKey(automatic,3,0);
    browser.framePutAxisRecord(automatic,3,0,autoRecord);
    assert.equal(automatic.keys.get(3).auto[0],true);
    assert.deepEqual(sample(automatic,incomingFrames),before);
    assert.equal(browser.frameInsertCurveKey(automatic,4,0),true);
    assert.deepEqual(sample(automatic,incomingFrames),before);
  }
  verify(reports);
  const {track}=await wire(await stepFixture());
  const discrete=browser.frameUnpackTrack({...track,kind:'discrete'});
  assert.deepEqual(sample(discrete),expected(['step','step','step']));
  const scalar=browser.frameUnpackTrack({kind:'number',dimensions:1,base:0,
    keys:[[0,{v:0,interp:'step'}],[3,{v:6,interp:'hard'}]]});
  assert.deepEqual(sample(scalar),[0,0,0,6]);

  // Use the actual Curves move and insertion primitives. A moved component
  // must keep its mode on the wire. Splitting a hold must not invent a ramp.
  for(const move of [true,false]){
    const t=browser.frameUnpackTrack(track);
    if(move){
      const record=browser.frameAxisRecord(t,0,0);
      assert.equal(record.mode,'step');
      browser.frameDeleteAxisKey(t,0,0);
      browser.framePutAxisRecord(t,1,0,record);
    }else assert.equal(browser.frameInsertCurveKey(t,1,0),true);
    const data=await pack(browser.framePackTrack(t,false));
    const blob=new Blob([Buffer.from(data,'base64')]),index=await H.index(blob);
    const params=await H.read(blob,index.get(H.address(owner,'parameters')));
    const restored=browser.frameUnpackTrack(params.animation[0][1]);
    assert.equal(restored.keys.get(1).modes[0],'step');
    assert.deepEqual(sample(restored),expected(mixed));
  }
}

const save=async api=>(await api.call('scene.export',{includeData:true})).base64;
export async function stepRoundTrip(api,base64,modes,label,incoming=false,[before,after]=[0,0]) {
  const open=data=>api.call('scene.open',{name:'curves-step.hash',base64:data});
  const sample=async id=>{
    const result=[];
    for(const frame of incoming?incomingFrames:holdFrames) result.push((await api.call('animation.trajectory',{id,frame})).sample.world);
    return result;
  };
  const first=await wire(base64,incoming,before);
  await open(base64);
  const samples=await sample(first.id),output=await save(api),second=await wire(output,incoming,after);
  await open(output);
  const reopened=await sample(second.id);
  const report={label,wanted:incoming?[hard,mixed,hard]:[modes,hard],initial:first.modes,saved:second.modes,samples,reopened};
  if(incoming)report.wireXmm={input:first.track.keys[2][1].v[0],saved:second.track.keys[2][1].v[0]};
  return {output,report};
}

async function hosts() {
  const {webHost}=await load('ungroup-baseline-hosts');
  const {connectNativeBridge,option}=await load('native-test-harness');
  const reports=[],files=[];
  const desktop=async run=>{
    let adapter;
    const api=await connectNativeBridge({executable:option('binary',join(root,'Frame.exe')),repoRoot:root,
      mode:'desktop',onDiagnostic:s=>{if(s.includes('[DX12] Adapter:'))adapter=s;}});
    try {
      assert.ok(adapter&&!/warp|software/i.test(adapter),'Hardware DX12 required');
      await run(api);
    } finally {
      const result=await api.close();
      assert.ok(result.quitAcknowledged&&result.code===0);
    }
  };
  await desktop(async exe=>{
    const cases=[{modes:hard},{modes:mixed}];
    if(process.argv.includes('--incoming'))cases.push({modes:mixed,incoming:true});
    for(const {modes,incoming} of cases) {
      const name=incoming?'incoming':modes[0],fixture=await (incoming?incomingFixture():stepFixture(modes));
      const {output,report}=await stepRoundTrip(exe,fixture,modes,'EXE '+name,incoming,[0,1]);
      reports.push(report);
      files.push({native:output,modes,incoming,name});
    }
  });
  const web=await webHost(root);
  try {
    for(const row of files){
      const {output,report}=await stepRoundTrip(web,row.native,row.modes,'EXE to PWA '+row.name,row.incoming,[1,1]);
      reports.push(report);
      row.web=output;
    }
  } finally {await web.close();}
  await desktop(async exe=>{
    for(const row of files)reports.push((await stepRoundTrip(exe,row.web,row.modes,'PWA to EXE '+row.name,row.incoming,[1,2])).report);
  });
  verify(reports);
}

if (process.argv[1]&&resolve(process.argv[1])===fileURLToPath(import.meta.url)) {
  if (process.argv.includes('--hosts')) await hosts();
  else await cpu();
}

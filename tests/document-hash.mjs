// Release interchange. The binary oracle reads actual K.all bytes. The two
// editors also have to agree with an independent timeline after the transfer.
import assert from 'node:assert/strict';
import {mkdir,mkdtemp,open,readFile,rm} from 'node:fs/promises';
import {join,relative,sep} from 'node:path';
import {gunzipSync} from 'node:zlib';
import {H} from './hash-codec-fixture.mjs';
import {repoRoot} from './native-test-harness.mjs';

async function stream(call,file) {
  const result=await call('scene.export',{format:'hash',transfer:true});
  const id=result.transfer.id;
  let offset=0,parts=0;
  try {
    assert.equal(result.base64,undefined);
    const sink=await open(file,'wx');
    try {
      // Cross the middle of records, GUIDs and Base64 triplets.
      const length=131;
      do {
        const chunk=await call('scene.export.read',{id,offset,length});
        assert.equal(chunk.id,id);
        assert.equal(chunk.totalBytes,result.bytes);
        assert.equal(chunk.offset,offset);
        assert.equal(chunk.bytes,Math.min(length,result.bytes-offset));
        const data=Buffer.from(chunk.base64,'base64');
        assert.equal(data.length,chunk.bytes);
        assert.equal(data.toString('base64'),chunk.base64);
        await sink.writeFile(data);
        ++parts;
        offset+=data.length;
        assert.equal(chunk.nextOffset,offset);
        assert.equal(chunk.eof,offset===result.bytes);
      } while(offset<result.bytes);
      assert.ok(parts>1);
    } finally { await sink.close(); }
  } finally {
    assert.equal((await call('scene.export.release',{id})).released,true);
  }
  assert.equal((await call('scene.export.release',{id})).released,false);
  return {parts,bytes:offset};
}

async function exportLifecycle(call) {
  const {transfer:{id},bytes}=await call('scene.export',{format:'hash',transfer:true});
  const read=(id,offset=0)=>call('scene.export.read',{id,offset,length:31});
  const release=async id=>(await call('scene.export.release',{id})).released;
  const variants=[id+'extra',' '+id,'0'+id,'+'+id];
  try{
    const first=await read(id);
    assert.equal(first.bytes,31);
    assert.deepEqual(Object.keys(first).sort(),['base64','bytes','eof','id','nextOffset','offset','totalBytes']);
    const last=await read(id,bytes);
    assert.deepEqual([last.bytes,last.nextOffset,last.base64,last.eof],[0,bytes,'',true]);
    await assert.rejects(()=>read(id,bytes+1));
    for(const other of variants){
      await assert.rejects(()=>read(other),/not found/i);
      assert.equal(await release(other),false,'Only the exact transfer ID can release the file');
      assert.deepEqual(await read(id),first);
    }
  }finally{assert.ok(await release(id));}
  await assert.rejects(()=>read(id),/not found/i);
  assert.equal(await release(id),false);
  console.log('PASS exact export ID, EOF, out-of-range read, release and retry');
  return {variants:variants.length,eof:true,released:true};
}

const local=x=>[1,0,0,0,1,0,0,0,1,x,0,0];
const world=x=>[1,0,0,0,0,1,0,0,0,0,1,0,x,0,0,1];
async function state(call) {
  const {objects,selection}=await call('scene.inspect');
  const {undoDepth,redoDepth}=await call('edit.history',{action:'status'});
  return {rows:objects.map(({hash,name,parent,matrix,worldMatrix,pivot})=>({hash,name,parent,matrix,worldMatrix,pivot})),
    selected:selection.objects,primary:selection.primary,depth:[undoDepth,redoDepth]};
}

// Observe physical order independently of any core field mask. A retained
// unknown record, a duplicate or a gap must not escape the byte comparison.
async function orderedGroupFile(path,targetId){
  const data=await readFile(path),blob=new Blob([data]),index=await H.index(blob);
  const ids=await H.read(blob,index.get(H.K.all));
  const order=[H.K.version,H.K.all,...(index.has(H.K.units)?[H.K.units]:[]),H.K.camera];
  for(const id of ids){
    if(id===targetId)order.push(H.address(id,'spline'));
    for(const key of ['type','name','parent','flags','matrix','pivot']){
      const address=H.address(id,key);
      if(index.has(address))order.push(address);
    }
  }
  assert.deepEqual([...index.keys()],order,'HASH records must follow the header, then each owner in K.all order');
  let offset=0;
  for(const key of order){
    const record=index.get(key);
    assert.equal(record.offset,offset+26,'Contiguous HASH record');
    offset=record.offset+record.length;
  }
  assert.equal(offset,data.length);
  return data;
}

async function sameGroupFile(source,target){
  assert.deepEqual(await orderedGroupFile(target),await orderedGroupFile(source),'Complete group file bytes');
}

// Read the complete encoded records including their 26-byte headers.
// Even a fresh desktop group file must declare its perspective.
async function compareRecords(source,target,required) {
  const read=async path=>{
    const data=await readFile(path),index=await H.index(new Blob([data]));
    return new Map([...index].map(([key,h])=>[key,data.subarray(h.offset-26,h.offset+h.length)]));
  };
  const before=await read(source),after=await read(target);
  for(const key of required)assert.ok(before.has(key)&&after.has(key),'Missing shared record '+key);
  let common=0,bytes=0;
  for(const [key,raw] of before){
    assert.ok(after.has(key),'The opposite host lost record '+key);
    assert.deepEqual(after.get(key),raw,'Header, encoding and body for '+key);
    common++;bytes+=raw.length;
  }
  assert.ok(after.has(H.K.camera),'Cross-save includes the PWA camera');
  assert.equal(after.size,before.size,'Unexpected record added on cross-save');
  await sameGroupFile(source,target);
  return {before:before.size,after:after.size,common,bytes,required:required.length,identical:true};
}

async function groupNames(from,to,webTarget,dir){
  const file=join(dir,webTarget?'desktop-names.hash':'browser-names.hash');
  const cases=['','Scene','\uFEFFFrame','Box 𝄞','   ','Тест','\uFEFF'+'x'.repeat(255)];
  const expected=[];
  await from('scene.new');
  for(const name of cases){
    const {hash}=await from('scene.create',{type:'group',name:'Seed'});
    await from('scene.update',{id:hash,name,visible:false,enabled:false});
    expected.unshift({hash,name,visible:false,enabled:false});
  }
  const read=async call=>(await call('scene.inspect')).objects.map(({hash,name,visible,enabled})=>({hash,name,visible,enabled}));
  assert.deepEqual(await read(from),expected);
  const transfer=await stream(from,file);
  const blob=new Blob([await readFile(file)]),headers=await H.index(blob);
  for(const {hash,name} of expected){
    const record=headers.get(H.address(hash,'name'));
    if(name==='Scene'){
      assert.equal(record,undefined,'Default group name may be omitted');
      continue;
    }
    assert.equal(record?.type,H.T.text,'An empty name still needs a text record');
    const bytes=Buffer.from(await blob.slice(record.offset,record.offset+record.length).arrayBuffer());
    assert.deepEqual(record.encoding===record.type?bytes:gunzipSync(bytes),Buffer.from(name,'utf8'));
  }
  const url='/'+relative(repoRoot,file).split(sep).join('/');
  let compared;
  for(const call of [to,from]){
    const web=call===to?webTarget:!webTarget;
    await call('scene.open',web?{url}:{path:file});
    assert.deepEqual(await read(call),expected,'Keep empty text and initial U+FEFF on open');
    if(call===to){
      const target=join(dir,webTarget?'web-labels.hash':'native-labels.hash');
      await stream(to,target);
      compared=await compareRecords(file,target,[H.K.version,H.K.all,...expected.flatMap(({hash,name})=>
        (name==='Scene'?['type','flags']:['type','flags','name']).map(k=>H.address(hash,k)))]);
    }
    await call('scene.new');
  }
  return {...transfer,names:cases.length,compared};
}

// A group pivot is normally the local origin. A move freezes that value
// for every descendant. Compare record presence as well as numeric values.
async function pivotPresence(from,to,webTarget,dir){
  const label=webTarget?'desktop':'browser',opposite=webTarget?'browser':'desktop';
  await from('scene.new');
  const create=async(name,parent)=>(await from('scene.create',{type:'group',name,...parent&&{parent}})).hash;
  const p=await create('Parent'),a=await create('A',p),b=await create('B',p),other=await create('Other');
  await from('edit.history',{action:'clear'});
  const ids=[p,a,b,other],out=[];
  async function check(stage,x,frozen){
    const expected=frozen?[p,a,b]:[];
    const verify=async path=>{
      const blob=new Blob([await readFile(path)]),headers=await H.index(blob);
      const present=key=>ids.filter(h=>headers.has(H.address(h,key)));
      assert.deepEqual(present('pivot'),expected,label+' '+stage+' explicit pivots');
      for(const hash of expected)assert.deepEqual(Array.from(await H.read(blob,headers.get(H.address(hash,'pivot')))),local(0));
      assert.deepEqual(present('matrix'),x?[p]:[],stage+' matrix records');
      if(x)assert.deepEqual(Array.from(await H.read(blob,headers.get(H.address(p,'matrix')))),local(x));
      assert.ok(!headers.has(H.K.units),'Defaults omit the units record');
      assert.ok(!headers.has(H.K.materials),'The runtime material must stay out of a plain group file');
    };
    const source=join(dir,label+'-pivot-'+stage+'.hash'),target=join(dir,opposite+'-again-'+stage+'.hash');
    await stream(from,source);
    await verify(source);
    const url='/'+relative(repoRoot,source).split(sep).join('/');
    await to('scene.open',webTarget?{url}:{path:source});
    assert.deepEqual((await state(to)).rows,(await state(from)).rows);
    await stream(to,target);
    await verify(target);
    await sameGroupFile(source,target);
    out.push({stage,x,pivots:expected.length,identical:true});
  }
  const move=value=>from('transform.set',{ids:[p],channel:'position',coordinates:'world',axis:0,value});
  await check('create',0,false);
  await move(42.25);
  await check('move',42.25,true);
  await from('edit.history',{action:'undo'});
  await check('undo',0,false);
  await from('edit.history',{action:'redo'});
  await check('redo',42.25,true);
  await move(0);
  await check('return',0,true);
  await from('scene.group',{ids:[a,b]});
  await check('group',0,true);
  await from('scene.new');
  await to('scene.new');
  console.log('PASS',label,out.length,'explicit pivot and matrix states after cross-save');
  return out;
}

async function direction(from,to,webTarget,dir) {
  await from('scene.new');
  await to('scene.new');
  const group=async(name,parent)=>(await from('scene.create',{type:'group',name,...parent&&{parent}})).hash;
  const p=await group('P'),a=await group('A',p),b=await group('B',p),z=await group('Z');
  const move=(id,value)=>({name:'transform.set',args:{ids:[id],coordinates:'world',axis:0,channel:'position',value}});
  await from('transform.set',move(p,42.25).args);
  await from('scene.update',{id:z,parent:p});
  await from('scene.select',{ids:[z]});
  const {hash:g}=await from('scene.group',{ids:[a,b,a]});
  const names=new Map([[z,'Z'],[g,'Group'],[b,'B'],[a,'A'],[p,'P']]);
  assert.equal(names.size,5);
  const row=(hash,parent,x,wx=x)=>({hash,name:names.get(hash),parent,matrix:local(x),worldMatrix:world(wx),pivot:local(0)});
  const first=[row(z,p,-42.25,0),row(g,p,0,42.25),row(b,g,0,42.25),row(a,g,0,42.25),row(p,null,42.25)];
  const second=[first[2],first[3],row(z,null,0),row(g,null,42.25)];
  const last=(x=42.25)=>[second[2],row(b,null,42.25),row(a,null,x)];
  const file=join(dir,webTarget?'desktop.hash':'browser.hash');
  const label=webTarget?'EXE to PWA':'PWA to EXE';
  const initial={rows:first,selected:[g],primary:g,depth:[7,0]};
  assert.deepEqual(await state(from),initial,label+' before saving');
  const lifecycle=await exportLifecycle(from);
  const transfer=await stream(from,file);
  assert.deepEqual(await state(from),initial,label+' after saving');
  // This tiny fixture uses a separate file reader outside the live sessions.
  const blob=new Blob([await readFile(file)]);
  const headers=await H.index(blob);
  const owners=await H.read(blob,headers.get(H.K.all));
  assert.deepEqual(owners,first.map(r=>r.hash),label+' binary owner order');
  assert.ok(!headers.has(H.K.materials),label+' has no authored materials');
  const url='/'+relative(repoRoot,file).split(sep).join('/');
  await to('scene.open',webTarget?{url}:{path:file});
  assert.deepEqual(await state(to),{rows:first,selected:[],primary:null,depth:[0,0]},label+' open');
  const target=join(dir,webTarget?'web-rows.hash':'native-rows.hash');
  await stream(to,target);
  const compared=await compareRecords(file,target,[H.K.version,H.K.all,H.K.camera,
    ...[p,b,a].map(hash=>H.address(hash,'pivot')),
    ...first.flatMap(({hash,parent})=>['type','name',...(parent?['parent']:[]),...(hash===p||hash===z?['matrix']:[])]
      .map(k=>H.address(hash,k)))]);
  const steps=[];
  async function check(action,rows,selected,primary,undo,redo=0) {
    const expected={rows,selected,primary,depth:[undo,redo]};
    for(const call of [from,to])assert.deepEqual(await state(call),expected,label+' '+action+(call===from?' original':' reopened'));
    steps.push({action,order:rows.map(r=>r.name),selected:selected.map(h=>names.get(h)),primary:names.get(primary),
      depth:expected.depth,x:rows.find(r=>r.hash===a).worldMatrix[12]});
  }
  await from('edit.history',{action:'clear'});
  for(const call of [from,to])await call('scene.select',{ids:[b,z]});
  await check('select',first,[z,b],b,0);
  async function both(name,args) {
    for(const call of [from,to])await call(name,args);
  }
  const history=action=>both('edit.history',{action});
  await both('scene.ungroup',{ids:[p]});
  await check('remove parent',second,[z,g],z,1);
  await history('undo');
  await check('restore parent',first,[z,b],b,0,1);
  await history('redo');
  await check('remove parent again',second,[z,g],z,1);
  await both('scene.ungroup',{ids:[g]});
  await check('remove wrapper',last(),[b,a],b,2);
  await history('undo');
  await check('restore wrapper',second,[z,g],z,1,1);
  await history('redo');
  await check('remove wrapper again',last(),[b,a],b,2);

  // The U0 failure and success controls run on the continued document. A
  // pending Redo must survive rollback after 100 prior, separate transforms.
  await history('clear');
  const batch=async(call,commands)=>call('api.batch',{commands,atomic:true});
  for(const call of [from,to]){
    const fill=await call('api.batch',{commands:Array.from({length:100},(_,i)=>move(a,i+1))});
    assert.equal(fill.completed,100);
  }
  await check('100 moves',last(100),[a],a,100);
  const reject=async()=>{
    for(const call of [from,to]){
      const failure=await batch(call,[move(a,123),{name:'scene.create',args:{type:'notAFrameType'}}]);
      assert.equal(failure.failedIndex,1);
      assert.equal(failure.rolledBack,true);
      assert.equal(failure.completed,0);
    }
  };
  await reject();
  await check('rollback',last(100),[a],a,100);
  for(const call of [from,to]){
    const success=await batch(call,[move(a,201),move(a,202)]);
    assert.equal(success.completed,2);
    assert.equal(success.ok,true);
  }
  await check('commit',last(202),[a],a,101);
  await history('undo');
  await check('undo atomic',last(100),[a],a,100,1);
  await reject();
  await check('rollback with redo',last(100),[a],a,100,1);
  await history('redo');
  await check('redo atomic',last(202),[a],a,101);
  console.log('PASS',label,transfer.bytes,'bytes in',transfer.parts,'parts,',steps.length,'paired states');
  const payload=await groupNames(from,to,webTarget,dir);
  console.log('PASS',label,payload.names,'exact group names, visibility and enable flags in both readers');
  console.log('PASS',label,'identical encoded records after cross-save',compared,payload.compared);
  const pivots=await pivotPresence(from,to,webTarget,dir);
  return {label,transfer,owners:owners.map(h=>names.get(h)),steps,payload,compared,pivots,lifecycle};
}

// The 12-value perspective record and the 23-value layout record are
// complete saves. A later object edit must keep all of their authored data.
// A world-space eye and an orbit pivot need not share the viewing axis.
// Compare coordinates relative to each viewport center and height.
async function perspectiveProjection(page,web,desktop,expected){
  const [yaw,pitch]=expected,eye=expected.slice(8,11);
  const cy=Math.cos(yaw),sy=Math.sin(yaw),cp=Math.cos(pitch),sp=Math.sin(pitch);
  const f=[cp*sy,-sp,cp*cy],r=[cy,0,-sy],u=[sp*sy,cp,sp*cy];
  const rect=await page.evaluate(()=>{
    const {left,top,width,height}=document.querySelector('#frame-engine-canvas').getBoundingClientRect();
    return [left+width/2,top+height/2,height];
  });
  const out=[];
  for(const [z,x,y] of [[240,0,0],[800,0,0],[800,80,0],[800,0,80]]){
    const point=eye.map((v,i)=>v+f[i]*z+r[i]*x+u[i]*y);
    const normalized=async call=>{
      const {screen,viewport}=await call('view.project',{point});
      assert.ok(screen?.length===2);
      const [cx,cy,h]=viewport?[viewport[0]/2,viewport[1]/2,viewport[1]]:rect;
      return [(screen[0]-cx)/h,(screen[1]-cy)/h];
    };
    const a=await normalized(web),b=await normalized(desktop);
    const focal=.5/Math.tan(Math.PI/8);
    assert.ok(Math.hypot(a[0]-x*focal/z,a[1]+y*focal/z)<1e-8,'Perspective reference');
    assert.ok(Math.hypot(a[0]-b[0],a[1]-b[1])<1e-6,'Loaded EXE projection must match the PWA');
    out.push({point,web:a,desktop:b});
  }
  return out;
}

async function livePerspective(page,web,desktop,dir){
  for(const call of [web,desktop]){
    await call('scene.new');
    // New can retain the previous quad layout. Both projections below
    // use the center and height of a single perspective viewport.
    await call('view.set',{index:0,single:true});
    await call('scene.create',{type:'group',name:'Basis'});
  }
  const initial=(await web('scene.inspect')).view.camera;
  assert.equal(initial.length,12);
  const out=[];
  const read=async file=>{
    const blob=new Blob([await readFile(file)]),headers=await H.index(blob);
    return Array.from(await H.read(blob,headers.get(H.K.camera)));
  };
  for(const name of ['new','loaded','pan','pole','flipped','angles']){
    let reply;
    if(name==='angles'){
      const camera=(await desktop('scene.inspect')).view.camera;
      camera[0]+=.127;
      camera[1]-=.31;
      reply=await desktop('view.set',{camera});
      await web('view.set',{camera});
    }else if(name!=='new'){
      if(name!=='loaded'){
        const pitch=name==='pole'?Math.PI/2:name==='flipped'?1.6:.67;
        await web('view.set',{camera:[-.257,pitch,1.25,28.25,-13.5,12.345,3,-1,25,531.25,-273,740]});
      }
      const path=join(dir,name+'.hash');
      await stream(web,path);
      if(name==='pan')await desktop('scene.open',{name:'pan.hash',base64:(await readFile(path)).toString('base64')});
      else await desktop('scene.open',{path});
    }
    const expected=(await web('scene.inspect')).view.camera;
    const points=await perspectiveProjection(page,web,desktop,expected);
    const live=(await desktop('scene.inspect')).view.camera;
    const file=join(dir,name+'-out.hash');
    await stream(desktop,file);
    const saved=await read(file);
    assert.equal(expected.length,12);
    assert.deepEqual(live,saved,'Live and saved perspectives agree on '+name);
    if(reply)assert.deepEqual(reply.camera,saved,'Angle edits keep the world eye');
    assert.deepEqual(saved,expected,'All perspective fields survive '+name);
    out.push({name,expected,live,saved,points});
  }
  for(const call of [web,desktop]){
    const before=(await call('scene.inspect')).view;
    const layout=[...initial,2.5,7,300,10,-9,450,-7,80,900,2,0];
    for(const camera of [initial.slice(1),initial.with(2,0),initial.with(11,-1),layout.with(17,0),
      layout.with(21,1.5),layout.with(22,2),[...layout,5,1,9,0]]){
      await assert.rejects(()=>call('view.set',{index:1,single:false,camera}),/camera/i);
      const fresh=(await call('scene.inspect')).view;
      assert.deepEqual([fresh.camera,fresh.index,fresh.single],[before.camera,before.index,before.single]);
    }
  }
  console.log('PASS',out.length,'live perspectives, saved poses and normalized screen projections');
  return out;
}

async function cameraFields(web,desktop,dir){
  const names=['solid','wireframe','solid-wire','isoparms','solid-isoparms','off','render','render-wire','render-isoparms'];
  await web('scene.new');
  const pose=(await web('scene.inspect')).view.camera.slice(0,12);
  for(const [i,modes] of [[0,1,2,3],[4,5,6,7],[8,3,7,1]].entries()){
    const camera=[...pose,1,2,1e-4,0,-6,1e10,3,0,53,0,1,...modes];
    await web('view.set',{camera});
    const a=join(dir,'web-modes-'+i+'.hash'),b=join(dir,'desktop-modes-'+i+'.hash');
    await stream(web,a);
    await desktop('scene.open',{path:a});
    const expected=modes.map(m=>names[m]);
    assert.deepEqual((await desktop('scene.inspect')).view.shadings,expected);
    await stream(desktop,b);
    await web('scene.open',{url:'/'+relative(repoRoot,b).split(sep).join('/')});
    const {view}=await web('scene.inspect');
    assert.deepEqual(view.shadings,expected);
    assert.deepEqual(view.camera.slice(23),modes);
    for(const k of [14,17,20])assert.ok(Math.abs(view.camera[k]/camera[k]-1)<1e-12);
  }
  for(const [i,api] of [web,desktop].entries()){
    await api('scene.new');
    const {hash}=await api('scene.create',{type:'render',params:{realtime:'off',fov:2.875}});
    const read=async call=>(await call('scene.inspect')).objects.find(o=>o.hash===hash).params.fov;
    assert.equal(await read(api),2.875);
    for(const fov of [0,180])await assert.rejects(()=>api('scene.update',{id:hash,params:{fov}}));
    await api('scene.update',{id:hash,params:{fov:175.625}});
    assert.equal(await read(api),175.625);
    await api('edit.history',{action:'undo'});
    assert.equal(await read(api),2.875);
    await api('edit.history',{action:'redo'});
    const file=join(dir,'camera-fov-'+i+'.hash'),other=i?web:desktop;
    await stream(api,file);
    await other('scene.open',i?{url:'/'+relative(repoRoot,file).split(sep).join('/')}:{path:file});
    assert.equal(await read(other),175.625);
  }
  await web('scene.new');
  await desktop('scene.new');
  console.log('PASS all nine saved shading modes, projection scales and Camera FOV in both directions');
}

async function cameraRoundTrip(web,desktop,dir){
  const result=[];
  const cameraOf=async file=>{
    const blob=new Blob([await readFile(file)]),headers=await H.index(blob);
    return Array.from(await H.read(blob,headers.get(H.K.camera)));
  };
  for(const size of [12,23,27]){
    await web('scene.new');
    await desktop('scene.new');
    const {hash}=await web('scene.create',{type:'group',name:'Axis'});
    const pose=(await web('scene.inspect')).view.camera.slice(0,12);
    if(size>=23)pose.push(2.5,7,300,10,-9,450,-7,80,900,2,0);
    if(size===27)pose.push(5,1,2,0);
    await web('view.set',{camera:pose});
    const source=join(dir,'browser-'+size+'.hash'),target=join(dir,'desktop-'+size+'.hash');
    await stream(web,source);
    const expected=await cameraOf(source);
    assert.equal(expected.length,size);
    await desktop('scene.open',{path:source});
    assert.deepEqual((await desktop('scene.inspect')).view.camera,expected,'Inspect perspective in every layout');
    await desktop('transform.set',{ids:[hash],channel:'position',axis:0,coordinates:'world',value:42.25});
    await stream(desktop,target);
    const saved=await cameraOf(target);
    assert.deepEqual(saved,expected,'Preserve all '+size+' Float64 camera values after moving Axis');
    const url='/'+relative(repoRoot,target).split(sep).join('/');
    await web('scene.open',{url});
    const {objects,view}=await web('scene.inspect');
    assert.equal(objects.find(o=>o.hash===hash).worldMatrix[12],42.25);
    const actual=view.camera;
    assert.equal(actual.length,expected.length);
    for(let i=0;i<actual.length;i++)assert.ok(Math.abs(actual[i]-expected[i])<=(i<21?1e-9:0),'Reopened camera component '+i);
    await desktop('view.set',{index:1,single:false});
    const layoutFile=join(dir,'pane-'+size+'.hash');
    await stream(desktop,layoutFile);
    const layout=await cameraOf(layoutFile);
    assert.equal(layout.length,Math.max(23,size));
    const keep=size===12?12:21;
    assert.deepEqual(layout.slice(0,keep),expected.slice(0,keep));
    assert.deepEqual(layout.slice(21),[1,0,...expected.slice(23)]);
    await desktop('scene.open',{path:layoutFile});
    const second=join(dir,'second-'+size+'.hash');
    await stream(desktop,second);
    assert.deepEqual(await cameraOf(second),layout,'Opening Top must keep the perspective mode');
    await desktop('view.set',{index:1,single:false,shading:'solid-wire'});
    const changed=join(dir,'layout-'+size+'.hash');
    await stream(desktop,changed);
    const expanded=await cameraOf(changed);
    assert.equal(expanded.length,27);
    assert.deepEqual(expanded.slice(0,23),layout.slice(0,23));
    assert.deepEqual(expanded.slice(21),size===27?[1,0,5,2,2,0]:[1,0,4,2,3,3]);
    result.push({size,expected,saved,reopened:actual,layout,expanded});
    console.log('PASS camera HASH',size,'values, edit, reopen, layout and shading');
  }
  await web('scene.new');
  await desktop('scene.new');
  return result;
}

// Exercise the actual Browser and a desktop history exchange. HASH bit 2
// belongs to the folded row even if the desktop independently hovers it.
async function branchFlags(page,web,desktop,dir){
  const saved=async(call,path,hash)=>{
    await stream(call,path);
    const blob=new Blob([await readFile(path)]),record=(await H.index(blob)).get(H.address(hash,'flags'));
    if(!record)return 3;
    assert.equal(record.type,H.T.bytes);
    const raw=await H.read(blob,record);
    assert.equal(raw.length,1);
    assert.notEqual(raw[0],3,'Omit default flags');
    return raw[0];
  };
  const show=page.locator('.ob-show[title$=" Branch"]');
  const toggle=page.locator('.ob-foldcell[title$=" Branch"]');
  const verify=async flags=>{
    assert.equal(await toggle.getAttribute('title'),(flags&4?'Expand':'Collapse')+' Branch');
    assert.equal(await page.locator('.ob-name[aria-label="Leaf"]').count(),flags&4?0:1);
    const {visible,enabled}=(await web('scene.inspect')).objects.find(o=>o.name==='Branch');
    assert.deepEqual([visible,enabled],[!!(flags&1),!!(flags&2)]);
  };
  const out=[];
  for(const flags of [7,4,5,6,0,1,2,3]){
    await web('scene.new');
    const {hash}=await web('scene.create',{type:'group',name:'Branch'});
    await web('scene.create',{type:'group',name:'Leaf',parent:hash});
    await web('scene.select',{ids:[hash]});
    if(!(flags&2))await web('scene.update',{id:hash,enabled:false});
    if(flags&4)await toggle.click({timeout:3000});
    if(!(flags&1))await show.click({timeout:3000});
    const staged=()=>page.evaluate(id=>{
      const key=FrameHash.address(id,'flags'),entry=frameEngine.scene.records.get(key);
      return entry?[entry.type,entry.value[0]]:null;
    },hash);
    if(!(flags&1))assert.deepEqual(await staged(),[H.T.bytes,flags],'Typed visibility preview');
    if(flags===2){
      await web('edit.copy');
      assert.deepEqual(await staged(),[H.T.bytes,2]);
      await show.click({timeout:3000});
      assert.equal(await staged(),null,'Restore default without a redundant record');
      await show.click({timeout:3000});
    }
    await verify(flags);
    const source=join(dir,'browser-flags-'+flags+'.hash'),target=join(dir,'desktop-flags-'+flags+'.hash');
    assert.equal(await saved(web,source,hash),flags,'Browser HASH flags');
    await desktop('scene.open',{path:source});
    await desktop('scene.ungroup',{ids:[hash]});
    await desktop('edit.history',{action:'undo'});
    assert.equal(await saved(desktop,target,hash),flags,'Desktop HASH after Undo');
    await sameGroupFile(source,target);
    await web('scene.open',{url:'/'+relative(repoRoot,target).split(sep).join('/')});
    await verify(flags);
    out.push(flags);
  }
  await web('scene.new');
  await desktop('scene.new');
  console.log('PASS all',out.length,'Browser flag combinations after desktop Open, Ungroup, Undo and web Open');
  return out;
}

// A plain Target stores one shape record before its common owner fields.
// Use the actual GUID in a 51-byte reference and omit the empty property.
async function targetRecords(from,to,dir,label) {
  const cases=[];
  for(const [name,parented,linked] of [['Goal',true,false],['',false,false],['Aim',true,true],['Root',false,true]]){
    await from('scene.new');
    const b=(await from('scene.create',{type:'group',name:'B'})).hash;
    const other=(await from('scene.create',{type:'group',name:'Other'})).hash;
    await from('transform.set',{ids:[b],channel:'position',axis:0,coordinates:'world',value:42.25});
    const parent=parented?b:null,object=linked?other:'';
    // Both a direct hash and the authored name must save the same kind of reference.
    const reference=parented?object:'Other';
    const {hash}=await from('scene.create',{type:'target',name,...parent&&{parent},...linked&&{params:{object:reference}}});
    const stem=join(dir,label+'-target-'+cases.length);
    async function check(call){
      const {objects}=await call('scene.inspect');
      assert.deepEqual(objects.map(o=>o.hash),[hash,other,b]);
      const t=objects[0];
      assert.deepEqual([t.type,t.name,t.parent,t.params.object],['target',name,parent,object]);
      assert.deepEqual(t.matrix,local(0));
      assert.deepEqual(t.worldMatrix,world(parented?42.25:0));
    }
    await check(from);
    assert.ok((await from('edit.history',{action:'undo'})).changed);
    assert.deepEqual((await from('scene.inspect')).objects.map(o=>o.hash),[other,b]);
    assert.ok((await from('edit.history',{action:'redo'})).changed);
    await check(from);
    await stream(from,stem+'.hash');
    const source=await orderedGroupFile(stem+'.hash',hash);
    const blob=new Blob([source]),index=await H.index(blob);
    assert.ok(!index.has(H.K.materials),'Unused generated material');
    assert.ok(!index.has(H.address(hash,'matrix')),'Identity at the parent origin');
    const entry=index.get(H.address(hash,'spline'));
    const hex=linked?'534c503119010006006f626a656374012000'+Buffer.from(object).toString('hex')+'00':'534c503119000000';
    assert.equal(entry.type,H.T.bytes);
    assert.equal(Buffer.from(await H.read(blob,entry)).toString('hex'),hex);
    await to('scene.open',{name:'target.hash',base64:source.toString('base64')});
    await check(to);
    await stream(to,stem+'-saved.hash');
    assert.deepEqual(await orderedGroupFile(stem+'-saved.hash',hash),source,'Complete Target file bytes');
    cases.push({name,parented,linked,bytes:source.length,record:entry.length});
  }
  console.log('PASS',label,cases.length,'Target files, binding, local origin, Undo, Redo and complete cross-save');
  return cases;
}

// An authored material can match the fallback in every field and name.
// Build each library independently from the same clean group document.
async function materialRoundTrip(web,desktop,dir) {
  const {K,T}=H,baseline=[0,0,50,0,50,0,0,0,4,0,0,0,0,50,100,0,1,1.5,0,1];
  await web('scene.new');
  await web('scene.create',{type:'group',name:'Root'});
  const seed=join(dir,'material-root.hash'),out=[];
  await stream(web,seed);
  const data=await readFile(seed);
  assert.ok(!(await H.index(new Blob([data]))).has(K.materials));
  for(const names of [[],['Default'],['Lake'],['Lake','Default'],['Default','Default']]){
    const parts=[data],values=[],ids=names.map(()=>H.newId());
    const put=async(id,type,value)=>parts.push((await H.pack({id,type,value})).blob);
    for(const [i,uid] of ids.entries()){
      const params=Float64Array.from(baseline);
      if(i||names[i]==='Lake')params[0]=142.25;
      values.push(params);
      await put(H.address(uid,'name'),T.text,names[i]);
      await put(H.address(uid,'parameters'),T.float64,params);
    }
    if(ids.length)await put(K.materials,T.ids,ids);
    let bytes=Buffer.from(await new Blob(parts).arrayBuffer());
    const sizes=[];
    for(const call of [desktop,web,desktop]){
      await call('scene.open',{name:'materials.hash',base64:bytes.toString('base64')});
      const path=join(dir,'library-'+out.length+'-'+sizes.length+'.hash');
      await stream(call,path);
      bytes=await readFile(path);
      const blob=new Blob([bytes]),index=await H.index(blob);
      const read=key=>H.read(blob,index.get(key));
      assert.equal(index.has(K.materials),ids.length>0);
      if(ids.length)assert.deepEqual(await read(K.materials),ids);
      for(const [i,uid]of ids.entries()){
        assert.equal(await read(H.address(uid,'name')),names[i]);
        assert.deepEqual(await read(H.address(uid,'parameters')),values[i]);
      }
      sizes.push(bytes.length);
    }
    out.push({names,sizes});
  }
  await web('scene.new');
  await desktop('scene.new');
  console.log('PASS',out.length,'libraries preserve material IDs, order, duplicate names and all 20 values');
  return out;
}

// A reader must accept any order. The writer always restores the same
// header, including when the input supplies redundant default units.
async function orderedUnits(web,desktop,dir){
  await web('scene.new');
  await web('scene.create',{type:'group',name:'Header'});
  const path=join(dir,'unit-base.hash');
  await stream(web,path);
  const data=await readFile(path),headers=await H.index(new Blob([data]));
  assert.ok(!headers.has(H.K.units));
  const parts=[...headers.values()].reverse().map(h=>data.subarray(h.offset-26,h.offset+h.length));
  const out=[];
  for(const [display,rescale] of [[1,2],[2,3],[1,3],[2,2],[0,6],[4,1],[5,4],[6,0],[3,5]]){
    const pair=Uint8Array.of(display,rescale);
    const units=(await H.pack({id:H.K.units,type:H.T.bytes,value:pair})).blob;
    const input=Buffer.from(await new Blob([units,...parts]).arrayBuffer());
    let ref;
    for(const call of [desktop,web]){
      await call('scene.open',{name:'unsorted.hash',base64:input.toString('base64')});
      const target=join(dir,'units-'+out.length+'-'+(ref?'pwa':'desktop')+'.hash');
      await stream(call,target);
      const bytes=await orderedGroupFile(target);
      const blob=new Blob([bytes]),index=await H.index(blob);
      if(display===2&&rescale===2)assert.deepEqual(bytes,data);
      else assert.deepEqual(await H.read(blob,index.get(H.K.units)),pair);
      if(ref)assert.deepEqual(bytes,ref);
      ref=bytes;
    }
    out.push({display,rescale,bytes:ref.length});
  }
  await web('scene.new');
  await desktop('scene.new');
  console.log('PASS',out.length,'unsorted HASH inputs, canonical headers and unit labels');
  return out;
}

// Read the binary records directly. A second proximity weld in an inspector
// could otherwise hide a change to the mesh's independently authored IDs.
async function polygonRows(from,to) {
  const vertices=[0,0,0, 1000,0,0, 0,1000,0, 1000,0,0, 0,0,0, 0,-1000,0,
    2000,0,0, 3000,0,0, 2000,1000,0, 2000,-1000,0, 8000,9000,10000];
  const indices=[0,1,2,3,4,5, 6,7,8,7,6,9];
  const uv=[0,0,1,0,0,1,1,0,0,0,0,-1, 0,0,1,0,0,1,1,0,1e-6,0,0,-1];
  await from('scene.new');
  const {hash}=await from('mesh.create',{vertices,indices});
  await from('mesh.replace',{id:hash,vertices,indices,uv});
  let uvId;
  for(const [writer,reader] of [[from,to],[to,from]]) {
    const saved=await writer('scene.export',{includeData:true});
    if(saved.transfer)await writer('scene.export.release',{id:saved.transfer.id});
    const blob=new Blob([Buffer.from(saved.base64,'base64')]),records=await H.index(blob);
    const read=(owner,key)=>H.read(blob,records.get(H.address(owner,key)));
    assert.deepEqual(await read(hash,'positions'),new Float32Array(vertices));
    assert.deepEqual(await read(hash,'indices'),new Uint32Array(indices));
    const tag=(await read(hash,'tags')).find(id=>records.has(H.address(id,'uv')));
    assert.ok(tag,'Face-varying UV tag');
    uvId??=tag;
    assert.equal(tag,uvId,'Preserve the UV tag ID');
    assert.deepEqual(await read(tag,'uv'),new Float32Array(uv));
    await reader('scene.open',{name:'polygon-rows.hash',base64:saved.base64});
    assert.equal((await reader('mesh.inspect',{id:hash,topology:true})).vertexCount,vertices.length/3);
  }
  return {vertices:vertices.length/3,corners:indices.length,roundTrip:true};
}

export async function documentHash(web,desktop,page) {
  const results=join(repoRoot,'tests/results/unified-core');
  await mkdir(results,{recursive:true});
  const dir=await mkdtemp(join(results,'interchange-'));
  try {
    const forward=await direction(web,desktop,false,dir),back=await direction(desktop,web,true,dir);
    forward.cameras=await cameraRoundTrip(web,desktop,dir);
    await cameraFields(web,desktop,dir);
    forward.perspectives=await livePerspective(page,web,desktop,dir);
    forward.flags=await branchFlags(page,web,desktop,dir);
    forward.libraries=await materialRoundTrip(web,desktop,dir);
    forward.units=await orderedUnits(web,desktop,dir);
    forward.polygonRows=await polygonRows(web,desktop);
    back.polygonRows=await polygonRows(desktop,web);
    forward.targets=await targetRecords(web,desktop,dir,'PWA');
    back.targets=await targetRecords(desktop,web,dir,'EXE');
    return [forward,back];
  } finally {
    await rm(dir,{recursive:true,force:true,maxRetries:3});
  }
}

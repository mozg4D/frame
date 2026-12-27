// F27 G25-02 / WG8-01 / G8-02. Expected API limits, independent of UI clamping.
// Default is a CPU test of the actual PWA validators and shipped WASM.
import assert from 'node:assert/strict';

const limits = [
  ...['size x','size y','size z'].map(k => ['cube',k,0]),
  ...['mesh','car','human','tree'].map(t => [t,'crease angle',0,180]),
  ['spline_patch','subdivision',1,256,true],
  ['unite','resolution',8,2048,true], ['unite','optimize',0,100,true], ['unite','smoothing',0],
  ['render','samples',1,4294967295,true],
  ['tree','height',100,100000], ['tree','trunks',1,8,true],
  ['tree','seed',0,99999,true], ['tree','day of year',1,365,true],
  ...['spread','conifer shape','branching','crookedness','trunk thickness','growth',
      'twig thickness','leaf density','leaf slenderness'].map(k => ['tree',k,0,100])
];

// Adjacent representable numbers, including the negative subnormal below zero.
function adjacent(n, step) {
  if (!n) return step * Number.MIN_VALUE;
  const f = new Float64Array([n]);
  new BigUint64Array(f.buffer)[0] += BigInt(step);
  return f[0];
}

function* matrix() {
  for (const [type,key,min,max,int] of limits) {
    const pass = [min, int ? min+1 : adjacent(min,1)];
    const fail = [adjacent(min,-1), String(min), null, false, {}, []];
    if (max !== undefined) {
      pass.push(max, int ? max-1 : adjacent(max,-1));
      fail.push(adjacent(max,1));
    }
    if (int) fail.push(min+0.5,adjacent(min,1));
    yield [type,key,pass,fail];
  }
  yield ['spline_patch','mode',['organic','cad'],['CAD','other',0,false]];
  yield ['spline_patch','auto lod',[false,true],['false',0,null]];
  yield ['unite','fast',[false,true],['true',1,null]];
  yield ['tree','detail',['procedural'],['',1,null]];
  yield ['tree','type',['oak','iris'],['unknown',1,null]];
}

async function cpu() {
  const {authorRuntime,fragment,frameWasm,html} = await import('./scene-data-runtime.mjs');
  const {extractScript} = await import('./source-extract.mjs');
  const defs = Function(fragment('const boltLabels =') +
    fragment('const approximation =','const generatorTypes =') + ';return definitions;')();
  const opts = frameWasm.nativeFieldOptions();
  for (const [type,options] of Object.entries(opts)) defs[type][3] = options;
  const defaults = Function('definitions',fragment('const defaults = fields =>')+';return defaults;')(defs);
  const owner = 'a'.repeat(32), nodes = [];
  let commits = 0;
  const plugins = {owner:()=>null,referenceField:()=>false,parameterPatch:(_,p)=>p};
  const {FrameParameters,FrameFields,FrameAuthorData} = authorRuntime({
    definitions:defs,nodes,FramePlugins:plugins,
    commit:fn=>{fn();commits++;FrameAuthorData.changed();}
  });
  let root = null;
  FrameAuthorData.attach(()=>root,v=>root=v);
  FrameAuthorData.installed();
  const validate = Function('definitions','defaults','FramePlugins','FrameParameters','fail',
    fragment('function parameters(',"register('scene.catalogue'")+';return parameters;')(
      defs,defaults,plugins,FrameParameters,(code,message)=>{throw Object.assign(Error(message),{code});});
  const covered = new Set();
  let count = 0;
  for (const [type,key,pass,fail] of matrix()) {
    covered.add(type+'.'+key);
    const n = nodes[0] = {id:'test',type,nativeHash:owner,name:'Original',visible:true,params:defaults(defs[type][2])};
    const field = 'param:'+key;
    const stamp = ()=>{const {epoch,revision}=FrameFields.read(owner,field);return {owner,epoch,revision};};
    assert.deepEqual(validate(type,{}),{});
    for (const [ok,values] of [[true,pass],[false,fail]]) for (const value of values) {
      const label = type+' '+key+' '+JSON.stringify(value), before = commits, s = stamp();
      for (const base of [undefined,n.params]) {
        const check = ()=>validate(type,{[key]:value},base);
        if (ok) assert.equal(check()[key],value,label);
        else assert.throws(check,{code:'INVALID_ARGUMENT'},label);
      }
      if (ok) {
        const expected = Number(n.params[key] !== value);
        assert.equal(FrameFields.write([{...s,field,value}])[0].value,value,label);
        FrameFields.write([{...stamp(),field,value}]);
        assert.equal(commits-before,expected,label);
      } else {
        const original = structuredClone(n);
        assert.throws(()=>FrameFields.write([{...s,field:'name',value:'Rejected'},
          {...s,field:'visible',value:false},{...s,field,value}]),{code:'INVALID_ARGUMENT'},label);
        assert.deepEqual(n,original,label);
        assert.deepEqual(stamp(),s,label);
        assert.equal(commits,before,label);
      }
      count++;
    }
  }
  assert.deepEqual(covered,new Set(Object.entries(opts).flatMap(([type,options])=>
    Object.keys(options).filter(k=>options[k].access==='read-write').map(k=>type+'.'+k))));
  assert.throws(()=>validate('cube',{diameter:2}),{code:'INVALID_ARGUMENT'});
  console.log('PASS PWA parameter admission and WASM fields.write',covered.size,'writable fields,',count,'values');

  const kernel = Function('return ('+extractScript(html,'frame-spline-kernel')+')')()();
  const previous = globalThis.FrameSpline;
  let sizesTested = 0, families = 0;
  try {
    globalThis.FrameSpline = {K:()=>kernel};
    const field = 'param:size';
    for (const type of ['bolt','nut','washer']) for (const family of defs[type][2].type) {
      const {sizes} = kernel.catalogue(type,{type:family});
      const n = nodes[0] = {id:'test',type,nativeHash:owner,name:'Hardware',visible:true,params:{type:family}};
      families++;
      for (const size of sizes) {
        n.params.size = size;
        const r = FrameFields.read(owner,field);
        assert.equal(r.availability,'available',family+' '+size);
        assert.equal(r.value,size);
        assert.equal(r.access,'read-only');
        assert.deepEqual(r.enum,sizes);
        r.enum.length = 0; // A reader must not corrupt the cached choices.
        sizesTested++;
      }
      const row = FrameFields.list(owner).fields.find(f=>f.id===field);
      assert.deepEqual(row.enum,sizes);
      n.params.size = 'invalid';
      assert.equal(FrameFields.readBatch([{owner,field}]).items[0].availability,'invalid-value');
    }
    for (const type of ['bolt','nut','washer']) {
      const params = {size:'M6'};
      nodes[0] = {id:'test',type,nativeHash:owner,name:'Hardware',visible:true,params};
      assert.deepEqual(FrameFields.read(owner,field).enum,kernel.catalogue(type,params).sizes);
      params.type = 'unknown';
      assert.deepEqual(FrameFields.read(owner,field).enum,kernel.catalogue(type,{}).sizes);
    }
  } finally {
    if (previous === undefined) delete globalThis.FrameSpline;
    else globalThis.FrameSpline = previous;
  }
  assert.equal(families,21);
  assert.equal(sizesTested,197);
  console.log('PASS hardware choices',families,'families,',sizesTested,'sizes');
}

// Run on one isolated editor at a time. Check each host independently so
// two matching, incorrect results cannot pass.
async function editor(host, call) {
  const history = action=>call('edit.history',{action});
  const reject = (tool,args)=>assert.rejects(call(tool,args),{code:'INVALID_ARGUMENT'},host+' '+tool);
  const durations = [];
  for (const [type,key,start,next,invalid] of [
    ['cube','size x',0,adjacent(100,1),[-1,'2']],
    ['spline_patch','subdivision',1,256,[0,1.5,257]],
    ['unite','optimize',0,100,[101,0.5]],
    ['tree','seed',0,99999,[100000,'42']],
    ['render','samples',1,4294967295,[0,4294967296,1.5]]
  ]) {
    await call('scene.new');
    const extras = type==='tree' ? {growth:0} : type==='render' ? {realtime:'off'} : {};
    const {hash:owner} = await call('scene.create',{type,name:'Original',params:{...extras,[key]:start}});
    const field = 'param:'+key, read = ()=>call('fields.read',{owner,field});
    const state = async()=>{
      const {selection,objects} = await call('scene.inspect');
      const {epoch,revision,value} = await read();
      const {undoDepth,redoDepth} = await history('status');
      return {epoch,revision,value,undoDepth,redoDepth,selection:selection.objects,
        rows:objects.map(({hash,name,visible,params})=>({hash,name,visible,params}))};
    };
    assert.equal((await read()).value,start,host+' create '+type);
    await call('scene.update',{id:owner,name:'Sentinel',params:{[key]:next}});
    assert.equal((await read()).value,next,host+' update '+type);
    await history('undo');
    const before = await state(), {epoch,revision} = before;
    assert.equal(before.value,start);
    assert.equal(before.redoDepth,1);
    assert.deepEqual(before.selection,[owner]);
    assert.equal(before.rows[0].name,'Original');
    const write = (field,value)=>({owner,epoch,revision,field,value});
    for (const value of invalid) {
      const params = {[key]:value};
      const t = performance.now();
      await reject('scene.create',{type,params});
      await reject('scene.update',{id:owner,name:'Rejected',visible:false,params});
      await reject('fields.write',{writes:[write('name','Rejected'),write('visible',false),write(field,value)]});
      durations.push(performance.now()-t);
      assert.deepEqual(await state(),before,host+' '+type+' rejected '+JSON.stringify(value));
    }
    await reject('scene.create',{type,name:'x'.repeat(4097)});
    await reject('scene.update',{id:owner,name:'Rejected',params:{missingKey:1}});
    await call('scene.update',{id:owner,params:{[key]:start}});
    await call('fields.write',{writes:[write(field,start)]});
    assert.deepEqual(await state(),before,host+' '+type+' no-op');
    await history('redo');
    const after = await state();
    assert.equal(after.value,next);
    assert.equal(after.rows[0].name,'Sentinel');
    assert.equal(after.undoDepth,before.undoDepth+1);
    assert.equal(after.redoDepth,0);
    await history('undo');
    const fresh = await read();
    await call('fields.write',{writes:[{owner,field,value:next,epoch:fresh.epoch,revision:fresh.revision}]});
    assert.equal((await read()).value,next);
    assert.equal((await history('status')).redoDepth,0);
  }
  // A canonical key from another shape is not a cube parameter.
  await call('scene.new');
  await reject('scene.create',{type:'cube',params:{diameter:10}});
  await reject('scene.create',{type:'spline_patch',params:{mode:'other'}});
  await reject('scene.create',{type:'unite',params:{fast:1}});
  const bolt = {type:'DIN 7991',size:'M2',length:10};
  await reject('scene.create',{type:'bolt',params:{...bolt,length:adjacent(10,1)}});
  const b = await call('scene.create',{type:'bolt',params:bolt});
  assert.equal(b.params.length,10);
  const size = ()=>call('fields.read',{owner:b.hash,field:'param:size'});
  const current = await size();
  assert.equal(current.value,'M2');
  assert.equal(current.access,'read-only');
  assert.deepEqual(current.enum,(await call('scene.catalogue',{type:'bolt',params:bolt})).sizes);
  await call('scene.update',{id:b.hash,params:{type:'DIN 6921',size:'M6',length:20}});
  const changed = await size();
  assert.equal(changed.value,'M6');
  assert.ok(!changed.enum.includes('M2'));
  await history('undo');
  assert.deepEqual((await size()).enum,current.enum);
  await history('redo');
  assert.deepEqual((await size()).enum,changed.enum);
  const maxMs = Math.max(...durations);
  assert.ok(maxMs<1000,'Three rejected API calls exceeded 1 s: '+maxMs);
  console.log('PASS',host,'parameter admission, history and CAS; slowest rejection triplet ms',maxMs);
}

async function pair() {
  assert.ok(process.argv.includes('--headless'),'Use --pair --headless');
  const {launch,ready} = await import('../tools/browser.mjs');
  const {connectNativeBridge,option} = await import('./native-test-harness.mjs');
  const session = await launch({headless:true});
  let id;
  try {
    await ready(session.page);
    const {page} = session;
    const info = await page.evaluate(()=>{
      const a = frameEngine.renderer.device.adapterInfo;
      return {vendor:a.vendor,description:a.description,fallback:a.isFallbackAdapter,dpr:devicePixelRatio};
    });
    assert.ok(info.vendor && !info.fallback && !/swiftshader|llvmpipe|software/i.test(JSON.stringify(info)));
    assert.equal(info.dpr,1);
    const web = async (name,args={})=>{
      const reply = await page.evaluate(async ([n,a])=>{
        try { return {result:await frameAI.call(n,a)}; }
        catch(e) { return {error:e.message,code:e.code}; }
      },[name,args]);
      if ('error' in reply) throw Object.assign(Error(reply.error),{code:reply.code});
      return reply.result;
    };
    id = (await web('diagnostics.frame')).coreSourceId;
    assert.match(id,/^[a-f0-9]{64}$/);
    console.log('WASM',id,info);
    await editor('PWA',web);
  } finally { await session.close(); }
  let dx12;
  const bridge = await connectNativeBridge({executable:option('binary','Frame.exe'),mode:'desktop',
    onDiagnostic:line=>{if (line.includes('[DX12] Adapter:')) dx12=line;}});
  try {
    assert.equal((await bridge.call('diagnostics.frame')).coreSourceId,id);
    assert.ok(dx12 && !/warp|software/i.test(dx12),'Expected a hardware DX12 adapter');
    console.log(dx12);
    await editor('EXE',(n,a)=>bridge.call(n,a));
  } finally { await bridge.close(); }
}


if (process.argv.includes('--pair')) await pair();
else if (process.argv.includes('--matrix')) {
  for (const [type,key,pass,fail] of matrix()) for (const [ok,values] of [[true,pass],[false,fail]])
    for (const value of values) console.log(JSON.stringify({ok,type,params:{[key]:value}}));
} else await cpu();

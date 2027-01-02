// F27 G25-02 / WG8-01 / G8-02. Expected API limits, independent of UI clamping.
// Default is a CPU test of the actual PWA validators and shipped WASM.
import assert from 'node:assert/strict';

const limits = [
  ...['size x','size y','size z'].map(k => ['cube',k,0]),
  ...['mesh','car','human','tree'].map(t => [t,'crease angle',0,180]),
  ['spline_patch','subdivision',1,Math.floor(Math.sqrt(0xffffffff/6)),true],
  ['unite','resolution',1,32761,true], ['unite','optimize',0,100,true], ['unite','smoothing',0],
  ['render','samples',1,4294967295,true],
  ['tree','height',2**-126*1000,(2-2**-23)*2**127], ['tree','trunks',1,0xffffffff,true],
  ['tree','seed',0,0xffffffff,true], ['tree','day of year',1,365,true],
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

async function checkNumbers(frameWasm, authorRuntime, FrameParameters) {
  const {loadFrameWasm} = await import('../native/wasm/frame_wasm_loader.mjs');
  const {readFile} = await import('node:fs/promises');
  const loader = await loadFrameWasm();
  const scalar = loader.exports.frame_wasm_field_validate_number_v1;
  const safe = Number.MAX_SAFE_INTEGER;
  const values = [
    [0, Number.MAX_VALUE, 0, 0, 0], [0, -Number.MIN_VALUE, 0, 0, 0],
    [7, -0, 0, 1, 0], [7, 1, 0, 1, 0], [7, 0.5, 0, 1, 14],
    [7, 1.5, 0, 1, 13], [7, -0.5, 0, 1, 13],
    [1, -Number.MIN_VALUE, 0, 0, 13], [2, Number.MIN_VALUE, 0, 0, 13],
    [4, -safe, 0, 0, 0], [4, safe, 0, 0, 0], [4, safe+1, 0, 0, 14], [4, -safe-1, 0, 0, 14],
    [3, 0, 1, -1, 1], [8, 0, 0, 0, 1], [0x80000007, 0, 0, 1, 1]
  ];
  for (const bad of [NaN, Infinity, -Infinity]) {
    values.push([7, bad, 0, 1, 12], [1, 0, bad, 0, 1], [2, 0, 0, bad, 1]);
  }
  for (const [flags, value, min, max, status] of values) {
    assert.equal(scalar(flags,value,min,max),status);
    for (const core of [loader,frameWasm])
      assert.equal(core.validateFieldNumber(flags,value,min,max),status);
  }
  for (const core of [loader,frameWasm]) {
    for (const flags of [null,'3',1.5,-1,2**32])
      assert.equal(core.validateFieldNumber(flags,0,0,1),1);
    for (const args of [['0',0,1],[0,'0',1],[0,0,null]])
      assert.equal(core.validateFieldNumber(3,...args),1);
  }

  const obj = {type:'plugin',fieldOptions:{
    gain:{minimum:-1,maximum:1,integer:true,unit:'mm'},plain:{},mode:{}
  }};
  const fields = {gain:0,plain:0,mode:['auto',1],other:false};
  let catalogs = 0;
  const {FrameParameters:custom} = authorRuntime({
    definitions:{plugin:[null,null,fields]},
    FramePlugins:{owner:()=>{catalogs++;return {manifest:{objects:[obj]}};}}
  });
  custom.validateOptions(fields,obj.fieldOptions);
  custom.validate('plugin',{gain:-1,plain:2.5,mode:'auto'});
  assert.deepEqual(custom.schema('plugin'),{
    gain:{type:'integer',minimum:-1,maximum:1},plain:{type:'number'},
    mode:{type:['string','number'],enum:['auto',1]}
  });
  assert.deepEqual(custom.attributes('plugin'),{
    units:{gain:'mm'},ranges:{gain:{min:-1,max:1,int:true}}
  });
  assert.equal(catalogs,3,'one manifest lookup per patch, schema or attributes request');
  obj.fieldOptions = {...obj.fieldOptions,gain:{maximum:0}};
  assert.throws(()=>custom.validate('plugin',{gain:1}),{code:'INVALID_ARGUMENT'});
  obj.fieldOptions.gain = {minimum:-1,maximum:1,integer:true};
  for (const changes of [{gain:1.5},{gain:0.5},{gain:Infinity},{plain:NaN},{gain:'0'}])
    assert.throws(()=>custom.validate('plugin',changes),{code:'INVALID_ARGUMENT'});
  try {
    for (const core of [undefined,{isReady:()=>false,validateFieldNumber:()=>0},{isReady:()=>true}]) {
      globalThis.frameWasm = core;
      assert.throws(()=>FrameParameters.validate('cube',{'size x':1}),{code:'NOT_READY'});
      assert.throws(()=>custom.validate('plugin',{gain:0}),{code:'NOT_READY'});
    }
  } finally { globalThis.frameWasm = frameWasm; }
  console.log('PASS scalar admission, bounds, integer precedence, plugin and startup',values.length,'ABI cases');
}

function checkSkeleton(wasm) {
  const base = {units:1,nodes:[{}],skin:{joints:[0]},targetPositions:new Float32Array([0,0,0,1,0,0]),
    animation:{samplers:[{times:[0,1],values:[0,0,0,1,0,0]}],channels:[{node:0,sampler:0,path:'translation'}]}};
  const bake = (sampling,options) => wasm.morphBakeSkeleton({...base,...options,sampling:{duration:1,keyframes:true,...sampling}});
  const middle = [];
  const {frames,poses} = bake({frameStart:100001,fps:500,putKey(i,frame,value) {
    if (i === 250) middle.push([frame,value]);
  }});
  assert.deepEqual(middle,[[100001,0],[100250,0],[100251,100],[100252,0],[100501,0]]);
  assert.equal(poses.length,501);
  assert.equal(frames[250],100251);
  assert.deepEqual(poses[250],[['0',[.5,0,0]],['1',[.5,0,0]]]);
  const end = Number.MAX_SAFE_INTEGER;
  assert.deepEqual(bake({frameStart:end-5,frameEnd:end,samples:5}).frames,[end-5,end-4,end-2,end-1,end]);
  const legacy = wasm.morphBakeSkeleton({...base,sampleTimes:[1,.25,0]});
  assert.deepEqual(bake({keyframes:false},{sampleTimes:[1,.25,0]}),{poses:legacy,frames:[]});
  for(const s of [{frameStart:end-59},{samples:5,frameEnd:3},{keyframes:false,samples:0xffffffff},{fps:Infinity}])
    assert.throws(()=>bake(s),/skeleton/i);
  for(const options of [{sampleTimes:[-1]},{nodes:[{parent:0}]},{meshNodeIndex:0,nodes:[{s:[0,0,0]}]}])
    assert.throws(()=>bake({},options),/skeleton/i);
  const reference={vertices:{a:[0,0,0],b:[1,0,0]},segments:{s:{a:'a',b:'b',ha:[0,2,0],hb:[0,-2,0]}},
    freeHandles:{a:{in:[5,6,7],out:[-5,-6,-7]}}};
  const channel={min:0,max:1,value:1,interpolation:'Linear',directDeltas:true,relativeHandles:true,
    deltas:[['a',[5,0,0]],['b',[-1,2,3]],['h:s:hb',[1,-1,3]]]};
  const model={reference,morphs:[channel]}, points=wasm.morphEvaluate(model,[1]);
  assert.deepEqual(points['h:s:ha'],[5,2,0]);
  assert.deepEqual(points['h:s:hb'],[1,-1,6]);
  assert.deepEqual(points['f:a:in'],[10,6,7]);
  assert.deepEqual(points['f:a:out'],[0,-6,-7]);
  const inverse=wasm.morphInverse(model,[{id:'h:s:ha',position:[2.5,2,0]}]);
  assert.ok(inverse.converged&&Math.abs(inverse.values[0]-.5)<.002);
  channel.relativeHandles=false;
  assert.deepEqual(wasm.morphEvaluate(model,[1])['h:s:ha'],[0,2,0]);
  const linear={reference:{vertices:{0:[1,2,3]},segments:{},freeHandles:{}},
    morphs:[{value:3.5,min:0,max:1,interpolation:'Linear',directDeltas:true,deltas:[['0',[2,0,0]]]}]};
  assert.deepEqual(wasm.morphEvaluate(linear)['0'],[8,2,3]);
  assert.deepEqual(wasm.morphEvaluate(linear,[-3.5])['0'],[-6,2,3]);
  assert.throws(()=>wasm.morphEvaluate(linear,[1e100]),/Float32/);
  linear.morphs[0].deltas[0][1][0]=1e20;
  assert.deepEqual(wasm.morphEvaluate(linear,[1e-20])['0'],[2,2,3]);
  // A quarter-millimetre stroke exposes damping computed in the wrong unit.
  const rig={reference:{vertices:{0:[0,0,0]},segments:{},freeHandles:{}},
    morphs:[{...linear.morphs[0],value:0,deltas:[['0',[.25,0,0]]]}]};
  const target=[{id:'0',position:[.125,0,0]}], options={tolerance:1e-6};
  const fit=wasm.morphInverse(rig,target,options);
  assert.ok(Math.abs(fit.values[0]-.499936010238)<1e-9&&Math.abs(fit.error-1.599744e-5)<1e-9);
  const posed={reference:{vertices:{a:[3,0,0],b:[-4,0,0]},segments:{},freeHandles:{}},
    morphs:[{name:'Lift',_fraction:.25,min:-2,max:6,interpolation:'Linear',directDeltas:true,deltas:[['a',[4,0,0]]]},
            {name:'Rest',_fraction:1/3,min:-.3,max:1.1,interpolation:'Linear',directDeltas:true,deltas:[['b',[1,0,0]]]}]};
  const updates={Rest:1/3*100};
  const pointsAtRest=wasm.morphEvaluate(posed);
  assert.deepEqual(pointsAtRest.a,[3,0,0]);
  const changed=wasm.morphInverse(posed,[{id:'a',position:[7,0,0]}],{tolerance:1e-6},updates);
  assert.ok(Math.abs(changed.values[0]-1)<1e-6&&Math.abs(updates.Lift-37.5)<1e-5);
  assert.equal(updates.Rest,1/3*100,'An inactive pose retains its original percentage bit-for-bit');
  assert.deepEqual(wasm.morphEvaluate(posed,[1,0]).a,[7,0,0],'Explicit external values remain in pose units');
  const first=posed.morphs[0];
  Object.assign(first,{_fraction:.5,min:-Number.MAX_VALUE,max:Number.MAX_VALUE});
  assert.deepEqual(wasm.morphEvaluate(posed).a,[3,0,0]);
  first._fraction=2;
  assert.throws(()=>wasm.morphEvaluate(posed),/Float32/);
  // Wide, nearly collinear pose sets must not allocate a square of the pose count.
  const channels=2001;
  rig.morphs=Array.from({length:channels},(_,i)=>({...rig.morphs[0],
    id:String(i),deltas:[['0',[1,1e-9*(i%3-1),0]]]}));
  const wide=wasm.morphInverse(rig,target,options);
  assert.ok(wide.converged&&wide.active===channels&&wide.values.length===channels);
  assert.ok(Math.abs(wide.values.reduce((a,b)=>a+b,0)-.125)<1e-6);
  assert.throws(()=>wasm.morphInverse(rig,[{id:'0',position:[Infinity,0,0]}]),/finite targets/);
  console.log('PASS shared skeleton sampling, moving handles, Linear extrapolation and damped inverse');
}

function checkPatchSampling(wasm,kernel) {
  const build = (points,handles,angle) => {
    const data=kernel.createSplineData({angle}), q=kernel.addSplineSequence(data);
    const ids=points.map(p=>kernel.addSplineVertex(data,p));
    const loop=ids.map((id,i)=>({edge:kernel.addSplineSegment(data,q,id,ids[(i+1)%ids.length],
      ...(handles?.[i]??[[0,0,0],[0,0,0]])),reversed:false}));
    data.sequences[0].closed=true;
    const resolved={fills:[{id:'0',loops:[loop],planar:false}]};
    return opts=>wasm.compileFastPatchTopology(data,resolved,opts);
  };
  const saddle=[[-1,-1,1],[1,-1,-1],[1,1,1],[-1,1,-1]];
  for (const angle of [1,2,5,7,10]) {
    const plan=build(saddle,null,angle);
    // The cosine of the maximum corner-normal turn on this saddle is -1/3.
    const wanted=Math.ceil(Math.acos(-1/3)*180/Math.PI/angle);
    for (const lodScale of [1,.25]) {
      const r=plan({mode:'cad',captureSubdivKey:true,lodScale});
      assert.equal(r.cellCodes[0],wanted);
      const inside=(Math.round(wanted*lodScale)-1)**2;
      assert.equal(r.vertexCount,4+inside);
      assert.equal(r.triangleCount,2+2*inside);
    }
  }
  const compile=build(saddle,null,1), options={mode:'cad',bytes:2**33,binding:2**30};
  for (const limit of [{bytes:65536},{binding:65536}])
    assert.throws(()=>compile({...options,...limit}),/capacity/);
  assert.equal(compile(options).triangleCount,23764,'request after refusal remains valid');
  const lens=build([[-1,0,0],[1,0,0]],[[[0,1,0],[0,1,0]],[[0,-1,0],[0,-1,0]]],5);
  for (const subdiv of [32,33,64,128]) {
    const r=lens({mode:'organic',subdiv});
    assert.equal(r.triangleCount,2*Math.ceil(subdiv/2)*(subdiv-1));
    assert.equal(r.aliasCount,r.vertexCount);
  }
  console.log('PASS CAD saddle and Organic digon sampling, LOD and memory refusal');
}

function checkQuadPatch(wasm) {
  const worker = Function('module', wasm.splineWorkerRuntimeSource() +
    '\nreturn createWorkerSplineBridge(createWorkerWasmRuntime(module));')(wasm.compiledModule());
  const xyz = new Float32Array([0,0,0,1000,0,0,1000,1000,0,0,1000,0,0,0,1000,1000,0,1000,1000,1000,1000,0,1000,1000]);
  const faces = new Uint32Array([0,2,1,0,3,2,4,5,6,4,6,7,0,1,5,0,5,4,3,7,6,3,6,2,0,4,7,0,7,3,1,2,6,1,6,5]);
  const cage = cells => wasm.decodeQuadPatch(worker.quadPatchBytes(xyz,faces,44,cells));
  for (const [target,fills,level] of [[6,6,6],[64,24,6],[4294967295,24,3]]) {
    const {data,resolved,subdiv} = cage(target);
    assert.equal(subdiv,level);
    assert.equal(resolved.fills.length,fills);
    const plan = wasm.compileFastPatchTopology(data,resolved,{mode:'organic',subdiv});
    assert.equal(plan.triangleCount,fills*2*level*level);
  }
  for (const n of [5,6.5,4294967296,Infinity]) assert.throws(()=>cage(n),/Quad Patch/);
  const fold = (degrees, angle) => {
    const a = degrees*Math.PI/180, x = degrees === 90 ? 0 : Math.cos(a), z = Math.sin(a);
    const points = Float32Array.of(-1,0,0, 0,0,0, x,0,z, -1,1,0, 0,1,0, x,1,z);
    const indices = Uint32Array.of(0,1,4, 0,4,3, 1,2,5, 1,5,4);
    const {data} = wasm.decodeQuadPatch(worker.quadPatchBytes(points, indices, angle, 64));
    return Object.values(data.segments).filter(e=>e.soft).length;
  };
  for (const [bend, hard, soft] of [[3,0,5],[3,1,5],[90,89.999999,90],[177,175,178],[177,175,180]])
    assert.equal(fold(bend, hard) + 2, fold(bend, soft), 'Both half edges must follow the authored angle');
  for (const angle of [-1,181,NaN]) assert.throws(()=>fold(90, angle), /Quad Patch|crease angle/);
  const tiny = xyz.map(v=>v*1e-14);
  assert.equal(wasm.decodeQuadPatch(worker.quadPatchBytes(tiny,faces,44,64)).resolved.fills.length,24);
  assert.throws(()=>worker.quadPatchBytes(tiny.fill(0),faces,44,64), /extent/);
  console.log('PASS Quad Patch worker and Organic Fast Patch plans');
}

async function cpu() {
  const {authorRuntime,fragment,frameWasm,html} = await import('./scene-data-runtime.mjs');
  const {extractScript} = await import('./source-extract.mjs');
  const defs = Function(fragment('const boltLabels =') +
    fragment('const approximation =','const generatorTypes =') + ';return definitions;')();
  const opts = frameWasm.nativeFieldOptions();
  for (const [type,options] of Object.entries(opts)) defs[type][3] = options;
  const defaults = Function('definitions',fragment('const defaults = (type,')+';return defaults;')(defs);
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
  const {freshBrowserCore} = await import('./wasm-browser-core.mjs');
  const {sceneCommandPlan,projectView} = await import('./scene-command-plan.mjs');
  const plan = sceneCommandPlan(await freshBrowserCore());
  const targetId = 'f1'.repeat(16), fileChecks = [];
  const admissionError = (code,message)=>{throw Object.assign(new Error(message),{code});};
  const {pluginParameters,checkOwnerStorage} = Function('FrameFileSources','FrameParameters','FramePlugins','defaults','fail',
    fragment('function pluginParameters(', 'function checkTarget(')+';return {pluginParameters,checkOwnerStorage};')(
      {validate:path=>fileChecks.push(path)},FrameParameters,plugins,defaults,admissionError);
  function validate(type,params,base) {
    const existing = base !== undefined || type==='mesh';
    const n = existing ? {type,name:'Original',params:base||defaults(type)} : null;
    if (n) plan.sync([{...n,guid:targetId}]);
    const result = n ? plan.update({id:targetId,params},n) : plan.create({type,params});
    checkOwnerStorage(type,result.params,n);
    return result.params;
  }
  await checkNumbers(frameWasm,authorRuntime,FrameParameters);
  checkQuadPatch(frameWasm);
  checkSkeleton(frameWasm);
  for (const distance of [1e-20,1e-8,2e8,1e25]) {
    const zoom=1/distance, rect=[0,0,100,100];
    const project=ortho=>projectView(frameWasm,[distance/2,0,distance],{kind:ortho?2:0,zoom,fov:90,rect});
    for(const ortho of [true,false]) {
      const hit=project(ortho);
      assert.equal(hit.visible,true);
      assert.deepEqual(hit.screen,[75,50]);
      const step=frameWasm.cursorZoom(ortho,75,50,100,100,zoom,1,distance,2,1,.87);
      assert.ok(Math.abs(step[0]/distance+.065)<1e-14);
      if (!ortho) assert.ok(Math.abs(step[4]/distance-.87)<1e-14);
    }
  }
  for(const requested of [0,1e-45,1e45,Infinity])
    assert.equal(frameWasm.cursorZoom(true,50,50,100,100,1,1,1,2,requested,1),null);
  console.log('PASS shared viewport projection and cursor zoom at tiny and distant anchors');
  const oak = {height:200001,trunks:12,branching:76,'conifer shape':0,growth:100,'leaf density':88};
  const fits = changes => frameWasm.plantExpansionFits(2,{...oak,...changes});
  assert.equal(fits({}),true);
  for (const trunks of [0,1.1,0xffffffff,0x100000000]) assert.equal(fits({trunks}),false);
  assert.equal(fits({trunks:0xffffffff,growth:0}),true);
  assert.equal(fits({height:1e42}),false);
  const bad = {type:'tree',params:{...oak,type:'oak',trunks:0xffffffff,growth:0}};
  assert.throws(()=>FrameParameters.validate('tree',{growth:100},bad),{code:'INVALID_ARGUMENT'});
  for(const p of [{seed:-1},{seed:0x100000000},{trunks:0},{trunks:2.5},{trunks:0x100000000}])
    assert.throws(()=>frameWasm.makePlant({form:'oak',...p}),/seed or trunk count/);
  console.log('PASS shared plant expansion bounds');
  // Light properties have native numeric metadata, but are read-only for fields.write.
  const maxIntensity=100*((2**128-2**104)/(Math.PI*1.8*1.15));
  for (const [key,min,max] of [['angular size',0,180],['temperature K',1000,40000],['intensity',0,maxIntensity]]) {
    for (const value of [min,adjacent(min,1),adjacent(max,-1),max])
      assert.equal(validate('infinite',{[key]:value})[key],value,key);
    for (const value of [adjacent(min,-1),adjacent(max,1)])
      assert.throws(()=>validate('infinite',{[key]:value}),{code:'INVALID_ARGUMENT'},key);
  }
  for (const key of ['start fillet','end fillet']) {
    for (const value of [0,1e-11,1e15]) assert.equal(validate('extrude',{[key]:value})[key],value);
    assert.throws(()=>validate('extrude',{[key]:-1}),{code:'INVALID_ARGUMENT'});
  }
  console.log('PASS light and Extrude controls at representable boundaries');
  const covered = new Set();
  let count = 0;
  for (const [type,key,pass,fail] of matrix()) {
    covered.add(type+'.'+key);
    const n = nodes[0] = {id:'test',type,nativeHash:owner,name:'Original',visible:true,params:defaults(type)};
    // Test the full authored count on a dormant tree. Activation checks the generated workload separately.
    if (key === 'trunks') n.params.growth = 0;
    const field = 'param:'+key;
    const stamp = ()=>{const {epoch,revision}=FrameFields.read(owner,field);return {owner,epoch,revision};};
    assert.deepEqual(validate(type,{}),{});
    for (const [ok,values] of [[true,pass],[false,fail]]) for (const value of values) {
      const label = type+' '+key+' '+JSON.stringify(value), before = commits, s = stamp();
      for (const base of [undefined,n.params]) {
        const check = ()=>validate(type,key === 'trunks' ? {growth:0,trunks:value} : {[key]:value},base);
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

  const refRows = [{id:'local',type:'cube',name:'Source',nativeHash:owner}];
  const normalize = Function('deps',fragment('const normRef = v =>', 'const normalizeBatchCommands =')+
    ';return normalizeArgs;')({nodeByRef:key=>refRows.find(n=>n.id===key||n.nativeHash===key)});
  const createRef = args=>plan.create(normalize('scene.create',args)).params;
  const updateRef = (n,a)=>plan.update(normalize('scene.update',{id:n.id,...a}),n).params;
  plan.sync([{type:'cube',guid:owner,name:'Source'}]);
  for (const type of ['cloner','instance']) {
    for (const object of [owner,'Source','local','Drop object','']) {
      const args = {type,name:'Source',params:{object}};
      const result = createRef(args);
      if (type==='cloner' && object && object!=='Drop object') assert.equal(result.object,owner);
      assert.equal(args.params.object,object);
    }
    for (const object of ['Missing','b'.repeat(32)])
      assert.throws(()=>createRef({type,name:object,params:{object}}),{code:'INVALID_ARGUMENT'});
  }
  const replica = {id:'new',name:'Other',type:'cloner',params:{type:'matrix',object:'Source'}};
  replica.nativeHash = targetId;
  refRows.unshift(replica);
  plan.sync([{type:'cloner',name:'Other',guid:targetId,sourceGuid:owner}]);
  for (const params of [{type:'object'},{object:'Source'},{object:'local'}])
    assert.equal(updateRef(replica,{name:'Source',params}).object,owner);
  assert.equal(updateRef(replica,{params:{object:''}}).object,'');
  assert.throws(()=>updateRef(replica,{params:{object:'Missing'}}),{code:'NOT_FOUND'});
  // Exercise command admission and publication together. Ordinary built-in
  // numbers never re-enter JS field checks. Only external plugin hooks run here.
  const originalPatch = plugins.parameterPatch, originalOwner = plugins.owner;
  let checks = 0, hooks = 0;
  try {
    globalThis.frameWasm = {...frameWasm, validateFieldNumber(...args) {
      ++checks;
      return frameWasm.validateFieldNumber(...args);
    }};
    plugins.parameterPatch = (n,p) => { ++hooks; return {...p, derived:n.params.seed}; };
    const cube = {type:'cube',params:defaults('cube')};
    const patch = v=>validate(cube.type,{'size x':v},cube.params);
    assert.deepEqual(patch(17),{'size x':17});
    assert.equal(checks,0);
    assert.equal(hooks,0);
    for (const v of [NaN,Infinity,'17',false])
      assert.throws(()=>patch(v),{code:'INVALID_ARGUMENT'});
    assert.equal(hooks,0);
    assert.throws(()=>validate('cube',{'size x':17},{'size x':'old'}),{code:'INVALID_ARGUMENT'});
    assert.throws(()=>validate('cloner',{type:'bad'}),{code:'INVALID_ARGUMENT'});
    assert.throws(()=>validate('cube',{constructor:1}),{code:'INVALID_ARGUMENT'});
    plugins.owner = n => n.type==='custom' ? {} : null;
    assert.deepEqual(pluginParameters('custom',{x:1},{type:'custom',params:{seed:19,x:0}}),{x:1,derived:19});
    assert.equal(hooks,1);
  } finally {
    plugins.parameterPatch = originalPatch;
    plugins.owner = originalOwner;
    globalThis.frameWasm = frameWasm;
  }

  const selectedSource = 'c3'.repeat(16);
  plan.sync([{type:'cube',name:'Selected source',guid:selectedSource}]);
  const file = 'missing.hash', object = 'Selected source';
  for (const base of [{},{file},{object}])
    assert.throws(()=>validate('instance',{file,object},base),{code:'INVALID_ARGUMENT',message:'Choose either Object or File'});
  assert.deepEqual(fileChecks,[]);
  for (const patch of [{object},{file:'',object}])
    assert.deepEqual(validate('instance',patch,{file}),{file:'',object:selectedSource});
  for (const patch of [{file},{object:'',file}])
    assert.deepEqual(validate('instance',patch,{object}),{file,object:''});
  assert.deepEqual(fileChecks,[file,file]);
  console.log('PASS instance source switches and conflict rejection before file access');

  // Exercise the web predicates before the command reaches createOwner.
  const objects = new Map(), resolve = id=>objects.get(id);
  const sceneRows = [];
  const lookup = Function(fragment('function createFrameNodeLookup(', 'const frameLookupNode=')+
    ';return createFrameNodeLookup;')()(()=>sceneRows);
  const shapes = Function('objectReference','nodes','frameLookupNode',
    'const '+fragment("solids = new Set(['cube',", 'const special=new Set(') +
    fragment("supported.add('unite')","const K=()=>kernel||") +
    fragment('function dependencyValid(', 'function addGenerator(') +
    ';return {generators,dependencyValid};')(resolve,sceneRows,lookup);
  const constraints = Function('nodes','node','objectReference',
    fragment('function frameTargetRows(', 'function frameTargetValid(') +
    ';return frameConstraintHierarchyValid;')(sceneRows,resolve,resolve);
  const checkGraph = Function('FrameSpline','resolve','refs','frameConstraintHierarchyValid','fail',
    'return (a,params)=>{'+fragment('const parent = a.parent ? resolve(a.parent) : null, inputs = refs(',
      'checkOwnerStorage(a.type, params, null, inputs, parent);')+fragment('const pending = {\n          id: Symbol(\'new object\')',
      "const placement = a.type === 'infinite'")+
    'return inputs;}')(shapes,resolve,ids=>ids.map(resolve),constraints,admissionError);
  const graph = sceneCommandPlan(await freshBrowserCore());
  const guid = id=>id&&resolve(id)?.nativeHash || '';
  function inspectInputs(a, params = {}) {
    graph.sync([...objects.values()].map(n=>({type:n.type,guid:n.nativeHash,name:n.id,
      parentGuid:guid(n.parent),sourceGuid:guid(n.params.object),clonerSurface:n.params.type==='object'})));
    const req = graph.create({...a,params,...a.parent && {parent:guid(a.parent)},
      ...a.inputs && {inputs:a.inputs.map(guid)}});
    return checkGraph(a,req.params.object ? {...req.params,object:params.object} : req.params);
  }
  for (const [id,type,object] of [
    ['box','cube'], ['group','group'], ['empty','instance'], ['alias','instance','box'],
    ['nested','instance','alias'], ['cycle','instance','cycle'], ['camera','render'],
    ['other','cloner','alias'], ['aim','target','box']
  ]) objects.set(id,{id,type,params:{object},nativeHash:(objects.size+32).toString(16).repeat(16)});
  // A deliberately broken alias is checked by the C++ command before the graph projection.
  sceneRows.push(...[...objects.values()].filter(n=>n.id!=='cycle'));
  assert.deepEqual(inspectInputs({type:'boolean'}),[]);
  assert.deepEqual(inspectInputs({type:'boolean',inputs:[]}),[]);
  assert.deepEqual(inspectInputs({type:'boolean',inputs:['box']}),[objects.get('box')]);
  for (const type of ['lathe','sweep','spline_patch']) {
    inspectInputs({type,inputs:['box','group','nested']});
    for (const id of ['empty','cycle','camera','other'])
      assert.throws(()=>inspectInputs({type,inputs:[id]}),{code:'INVALID_ARGUMENT'});
  }
  for (const type of ['cloner','symmetry','boolean','unite','extrude']) {
    inspectInputs({type,inputs:['box','camera']});
    assert.throws(()=>inspectInputs({type,inputs:['box','camera','box']}),{code:'INVALID_ARGUMENT'});
    assert.throws(()=>inspectInputs({type,inputs:['box'],parent:'box'}),{code:'INVALID_ARGUMENT'});
    for (const id of ['nested','other','aim']) {
      assert.throws(()=>inspectInputs({type,inputs:['camera',id],parent:'box'}),{code:'INVALID_ARGUMENT'});
      inspectInputs({type,inputs:['camera',id],parent:'group'});
    }
  }
  for (const type of ['cube','instance','group','target'])
    assert.throws(()=>inspectInputs({type,inputs:['box']}),{code:'INVALID_ARGUMENT'});
  assert.throws(()=>inspectInputs({type:'cloner',parent:'box'},{type:'object',object:'alias'}),
    {code:'INVALID_ARGUMENT'});
  inspectInputs({type:'cloner',parent:'group'},{type:'object',object:'alias'});
  const move = new Map([['other','box']]);
  assert.equal(shapes.dependencyValid(move),false);
  assert.equal(shapes.dependencyValid(move,new Map([['other','group']])),true);
  const active = {type:'object',object:'alias'};
  const beneath = (owner,mode)=>shapes.dependencyValid(new Map(),new Map(),[],{owner,mode});
  const cloner = resolve('other'), alias = resolve('alias'), group = resolve('group');
  cloner.params.type = 'matrix';
  assert.throws(()=>inspectInputs({type:'cloner',inputs:['alias']},active),{code:'INVALID_ARGUMENT'});
  alias.parent = group.id;
  assert.throws(()=>inspectInputs({type:'cloner',inputs:['group']},active),{code:'INVALID_ARGUMENT'});
  inspectInputs({type:'cloner',inputs:['group']},{...active,type:'matrix'});
  inspectInputs({type:'cloner',inputs:['group']},{...active,object:'box'});
  group.parent = cloner.id;
  assert.equal(beneath(cloner,'object'),false,'dormant target cannot be activated as a child');
  assert.equal(beneath(cloner,'radial'),true);
  for (const object of ['box','','Drop object'])
    assert.equal(shapes.dependencyValid(new Map(),new Map([[cloner.id,object]]),[],
      {owner:cloner,mode:'object'}),true,'a broken binding can be replaced or cleared');
  cloner.params.type = 'object';
  assert.equal(shapes.dependencyValid(),true,'unrelated edits leave pre-existing links alone');
  assert.equal(shapes.dependencyValid(new Map(),new Map([[cloner.id,'alias']])),false);
  group.parent = null;
  assert.equal(shapes.dependencyValid(new Map([['group',cloner.id]])),false);
  assert.equal(shapes.dependencyValid(new Map([['group',cloner.id],['alias',null]])),true);
  assert.throws(()=>inspectInputs({type:'symmetry',parent:cloner.id,inputs:['group']}),{code:'INVALID_ARGUMENT'});
  console.log('PASS generator inputs, hierarchy and Instance, Cloner and Target paths');

  const kernel = Function('return ('+extractScript(html,'frame-spline-kernel')+')')()();
  checkPatchSampling(frameWasm,kernel);
  const edge = kernel.undirectedEdgeKey;
  for (const b of [2 ** 20 + 2, 2 ** 26 - 1, 2 ** 26, 2 ** 32 - 1]) {
    assert.equal(edge(0,b), edge(b,0));
    assert.notEqual(edge(0,b), edge(1,b-2**20));
    assert.notEqual(edge(0,b), edge(0,b-1));
  }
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
    ['spline_patch','subdivision',1,257,[0,1.5,26755,3000000000,4294967296]],
    ['unite','optimize',0,100,[101,0.5]],
    ['tree','seed',0,0xffffffff,[0x100000000,'42']],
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
    await reject('scene.create',{type,name:'x\0y'});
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
  for (const params of [{size:'M20',length:30},{size:'M6',length:75},{type:'ISO 7380-1',size:'M6',length:30}]) {
    const family = params.type || 'DIN 912';
    const offer = await call('scene.catalogue',{type:'bolt',params});
    const made = await call('scene.create',{type:'bolt',params});
    for (const value of [offer.params,made.params]) {
      assert.equal(value.type,family);
      assert.equal(value.size,params.size);
      assert.equal(value.length,params.length);
    }
    assert(offer.lengths.includes(params.length));
  }
  for (const name of ['scene.catalogue','scene.create'])
    for (const [size,length] of [['M20',30],['M6',75]])
      await reject(name,{type:'bolt',params:{type:'ISO 7380-1',size,length}});
  await call('scene.new');
  for (const type of ['bolt','washer','nut']) {
    const angle = adjacent(14,1);
    const offer = await call('scene.catalogue',{type,params:{'angle approximation':angle}});
    assert.equal(offer.params['angle approximation'],angle);
    for (const params of [{unknown:1},{'angle approximation':false}])
      await reject('scene.catalogue',{type,params});
  }
  const bolt = {type:'DIN 7991',size:'M2',length:10};
  await reject('scene.catalogue',{type:'bolt',params:{...bolt,length:adjacent(10,1)}});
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
  await call('scene.new');
  const source = await call('scene.create',{type:'cube',name:'Source'});
  assert.equal((await call('scene.create',{type:'instance'})).params.object,'');
  const inst = await call('scene.create',{type:'instance',params:{object:'Source'}});
  assert.equal(inst.params.object,source.hash);
  const aim = await call('scene.create',{type:'target',params:{object:source.hash}});
  const indirect = await call('scene.create',{type:'cloner',inputs:[],params:{type:'object',object:inst.hash}});
  await call('scene.update',{id:inst.hash,name:'Changed',params:{object:''}});
  await history('undo');
  const snapshot = async()=>{
    const {objects,selection} = await call('scene.inspect');
    const {undoDepth,redoDepth} = await history('status');
    const {epoch,revision} = await call('fields.read',{owner:inst.hash,field:'name'});
    return {objects:objects.map(({hash,name,visible,params})=>({hash,name,visible,params})),
      selection:selection.objects,undoDepth,redoDepth,epoch,revision};
  };
  const original = await snapshot();
  assert.equal(original.redoDepth,1);
  const conflict = {file:'missing.hash',object:source.hash};
  for (const params of [conflict,{object:'missing'},{object:'b'.repeat(32)}]) {
    await reject('scene.create',{type:'instance',params});
    await reject('scene.update',{id:inst.hash,name:'Rejected',visible:false,params});
  }
  await reject('scene.update',{id:inst.hash,name:'Rejected',visible:false,params:{object:inst.hash}});
  await call('scene.update',{id:inst.hash,params:{object:source.hash}});
  assert.deepEqual(await snapshot(),original,host+' instance source preflight');
  await history('redo');
  const cleared = (await snapshot()).objects.find(row=>row.hash===inst.hash);
  assert.equal(cleared.name,'Changed');
  assert.equal(cleared.params.object,'');
  await history('undo');
  const pending = await snapshot();
  for (const object of ['Missing','b'.repeat(32)])
    await reject('scene.create',{type:'cloner',name:object,params:{type:'object',object}});
  const empty = pending.objects.find(row=>row.params.object==='').hash;
  for (const args of [
    {type:'cube',inputs:[source.hash]}, {type:'instance',inputs:[source.hash]},
    {type:'cloner',inputs:[source.hash,inst.hash,source.hash]},
    {type:'sweep',inputs:[source.hash],parent:source.hash},
    ...[inst.hash,indirect.hash,aim.hash].map(id=>({type:'symmetry',inputs:[id],parent:source.hash})),
    {type:'cloner',inputs:[],parent:source.hash,params:{type:'object',object:inst.hash}},
    {type:'cloner',inputs:[empty,inst.hash],parent:source.hash},
    ...['spline_patch','lathe','sweep'].map(type=>({type,inputs:[empty]}))
  ]) await reject('scene.create',args);
  assert.deepEqual(await snapshot(),pending,host+' generator input preflight');
  await history('redo');
  assert.equal((await snapshot()).redoDepth,0);
  await history('undo');
  const checkSource = async (object,file,depth)=>{
    const {objects,undoDepth} = await snapshot();
    const params = objects.find(row=>row.hash===inst.hash).params;
    assert.deepEqual([params.object,params.file,undoDepth],[object,file,depth],host+' Instance switch');
  };
  await call('scene.update',{id:inst.hash,params:{file:conflict.file}});
  await checkSource('',conflict.file,pending.undoDepth+1);
  await call('scene.update',{id:inst.hash,params:{object:source.hash}});
  await checkSource(source.hash,'',pending.undoDepth+2);
  await history('undo');
  await checkSource('',conflict.file,pending.undoDepth+1);
  await history('redo');
  await checkSource(source.hash,'',pending.undoDepth+2);
  if (process.argv.includes('--with-d0')) {
    // JSON argument resolution and omitted input lists belong to the D0 bridge.
    await call('scene.new');
    const selected = await call('scene.create',{type:'cube'});
    await assert.rejects(call('scene.create',{type:'symmetry',inputs:['missing']}),{code:'NOT_FOUND'});
    await call('scene.create',{type:'symmetry'});
    const row = (await call('scene.inspect')).objects.find(n=>n.hash===selected.hash);
    assert.ok(!row.parent,host+' omitted inputs must leave selected objects in place');
  }
  const capture = async()=>{
    const {objects,selection} = await call('scene.inspect');
    const {undoDepth,redoDepth} = await history('status');
    return {rows:objects.map(({hash,parent,worldMatrix,name,params})=>
      ({hash,parent,worldMatrix,name,source:params?.object??'',mode:params?.type})),
      selected:selection.objects,undoDepth,redoDepth};
  };
  await call('scene.new');
  {
    const source = await call('scene.create',{type:'cube',name:'Shared'});
    const cloner = await call('scene.create',{type:'cloner',inputs:[],name:'Shared',
      params:{type:'object',object:'Shared'}});
    const target = async()=> (await capture()).rows.find(r=>r.hash===cloner.hash).source;
    assert.equal(await target(),source.hash,host+' insertion cannot capture its own alias');
    const other = await call('scene.create',{type:'cube',name:'Other'});
    await call('scene.update',{id:cloner.hash,name:'Other',params:{object:'Other'}});
    assert.equal(await target(),other.hash,host+' rename cannot capture its own alias');
    await call('scene.update',{id:other.hash,name:'Renamed source'});
    assert.equal(await target(),other.hash,host+' renamed target keeps its binding');
    await history('undo');
    await history('undo');
    assert.equal(await target(),source.hash,host+' alias Undo');
    await history('redo');
    assert.equal(await target(),other.hash,host+' alias Redo');
  }
  // Object placement cannot sample its own inputs. A dormant matrix target
  // is checked when activated and can be repaired in the same operation.
  await call('scene.new');
  {
    const a = await call('scene.create',{type:'cube'});
    const b = await call('scene.create',{type:'cube',parent:a.hash});
    const c = await call('scene.create',{type:'cube'});
    const make = (type,object)=>({type:'cloner',inputs:[a.hash],params:{type,object}});
    const pristine = await capture();
    for (const object of [a.hash,b.hash]) await reject('scene.create',make('object',object));
    assert.deepEqual(await capture(),pristine,host+' Cloner inputs untouched');
    const n = await call('scene.create',make('matrix',b.hash));
    const activate = {id:n.hash,params:{type:'object'}};
    const restore = {id:n.hash,params:{type:'object',object:c.hash}};
    await call('scene.update',restore);
    const after = await capture();
    const binding = state=>state.rows.find(r=>r.hash===n.hash);
    assert.equal(binding(after).source,c.hash);
    assert.equal(binding(after).mode,'object');
    await history('undo');
    const before = await capture();
    assert.equal(binding(before).source,b.hash);
    assert.equal(binding(before).mode,'matrix');
    await reject('scene.update',activate);
    await reject('scene.update',{id:n.hash,params:{type:'object',object:a.hash}});
    assert.deepEqual(await capture(),before,host+' dormant child activation keeps Redo');
    await history('redo');
    assert.deepEqual(await capture(),after,host+' repaired target replays');
    await reject('scene.update',{id:c.hash,parent:n.hash});
    await reject('scene.create',{type:'symmetry',parent:n.hash,inputs:[c.hash]});
    assert.deepEqual(await capture(),after,host+' active Cloner cannot adopt its external target');
    await history('undo');
    await call('scene.update',{id:n.hash,params:{type:'object',object:''}});
    assert.equal(binding(await capture()).source,'',host+' dormant child can be cleared');
  }
  for(const type of ['instance','cloner']) for(const indirect of [false,true]){
    await call('scene.new');
    const a=await call('scene.create',{type:'cube'});
    const source=indirect?await call('scene.create',{type:'instance',params:{object:a.hash}}):a;
    const owner=await call('scene.create',type==='instance'?{type,params:{object:source.hash}}:
      {type,inputs:[],params:{type:'object',object:source.hash}});
    await call('scene.update',{id:a.hash,name:'Pending'});
    const pending=await capture();
    await history('undo');
    const before=await capture();
    await reject('scene.update',{id:a.hash,parent:owner.hash,name:'Invalid'});
    await reject('scene.create',{type:'symmetry',parent:owner.hash,inputs:[a.hash]});
    if(indirect)await reject('scene.create',{type:'cloner',inputs:[a.hash],params:{type:'object',object:source.hash}});
    const label=host+' source under '+type+' indirect='+indirect;
    assert.deepEqual(await capture(),before,label+' keeps the scene and Redo');
    await history('redo');
    assert.deepEqual(await capture(),pending,label+' replays the previous edit');
  }
  // The old source points at the new parent, directly or through an alias.
  for (const type of ['instance','cloner']) for (const indirect of [false,true]) {
    await call('scene.new');
    const a = await call('scene.create',{type:'cube'});
    const b = await call('scene.create',{type:'cube'});
    const old = indirect ? await call('scene.create',{type:'instance',params:{object:a.hash}}) : a;
    const n = await call('scene.create',type==='instance' ? {type,params:{object:old.hash}} :
      {type,inputs:[],params:{type:'object',object:old.hash}});
    const link = await call('scene.create',{type:'instance',params:{object:n.hash}});
    const args = {id:n.hash,parent:a.hash,name:'Changed'};
    const label = host+' source and parent '+type+' indirect='+indirect;
    await call('scene.update',{id:n.hash,name:'Pending'});
    const pending = await capture();
    await history('undo');
    const before = await capture();
    await reject('scene.update',args);
    for (const object of [n.hash,a.hash,link.hash])
      await reject('scene.update',{...args,params:{object}});
    assert.deepEqual(await capture(),before,label+' refusal');
    await history('redo');
    assert.deepEqual(await capture(),pending,label+' preserved Redo');
    await history('undo');
    for (const object of [b.hash,'']) {
      await call('scene.update',{...args,params:{object}});
      const after = await capture();
      assert.equal(after.undoDepth,before.undoDepth+1,label);
      assert.equal(after.redoDepth,0,label);
      assert.deepEqual(after.selected,before.selected,label);
      const row = state=>state.rows.find(r=>r.hash===n.hash);
      assert.deepEqual(row(after),{...row(before),parent:a.hash,name:'Changed',source:object},label);
      await history('undo');
      assert.deepEqual(await capture(),before,label+' Undo');
      await history('redo');
      assert.deepEqual(await capture(),after,label+' Redo');
      await history('undo');
    }
  }
  // A -> J -> I stops reaching I as soon as both siblings leave A. The
  // same edit must work with either input first, including on history replay.
  for (const type of ['instance','cloner']) for (const reverse of [false,true]) {
    await call('scene.new');
    const a = await call('scene.create',{type:'cube'});
    const i = await call('scene.create',{type:'cube',parent:a.hash});
    const j = await call('scene.create',{type:'instance',parent:a.hash,params:{object:i.hash}});
    const p = await call('scene.create',type==='instance' ? {type,params:{object:a.hash}} :
      {type,inputs:[],params:{type:'object',object:a.hash}});
    const inputs = reverse ? [j.hash,i.hash] : [i.hash,j.hash];
    const before = await capture();
    const parent = (state,hash)=>state.rows.find(r=>r.hash===hash)?.parent;
    for (const id of inputs) assert.equal(parent(before,id),a.hash);
    const owner = await call('scene.create',{type:'symmetry',parent:p.hash,inputs});
    const after = await capture();
    const label = host+' generator under '+type+' reversed='+reverse;
    assert.equal(parent(after,owner.hash),p.hash,label);
    assert.deepEqual(after.rows.filter(r=>r.parent===owner.hash).map(r=>r.hash),inputs,label);
    assert.equal(after.undoDepth,before.undoDepth+1,label);
    assert.deepEqual(after.selected,[owner.hash],label);
    for (const row of before.rows) {
      const now = after.rows.find(r=>r.hash===row.hash);
      assert.equal(now.parent,inputs.includes(row.hash) ? owner.hash : row.parent,label);
      assert.deepEqual(now.worldMatrix,row.worldMatrix,label);
    }
    await history('undo');
    assert.deepEqual(await capture(),{...before,redoDepth:1},label+' Undo');
    await history('redo');
    assert.deepEqual(await capture(),after,label+' Redo');
  }
  // The public bridge supplies an empty list for omitted inputs. Deliberately
  // select two operands so a fallback to menu selection cannot pass unnoticed.
  for (const count of process.argv.includes('--with-d0') ? [0,1,-1] : [0,1]) {
    await call('scene.new');
    const a = await call('scene.create',{type:'cube'}), b = await call('scene.create',{type:'cube'});
    await call('scene.select',{ids:[a.hash,b.hash]});
    const before = await capture();
    const args = count<0 ? {type:'boolean'} : {type:'boolean',inputs:count ? [a.hash] : []};
    const made = await call('scene.create',args);
    const after = await capture();
    assert.equal(after.rows[0].hash,made.hash);
    assert.equal(after.undoDepth,before.undoDepth+1);
    assert.deepEqual(after.selected,[made.hash]);
    for (const old of before.rows) {
      const row = after.rows.find(r=>r.hash===old.hash);
      assert.equal(row.parent,count===1 && row.hash===a.hash ? made.hash : old.parent);
      assert.deepEqual(row.worldMatrix,old.worldMatrix);
    }
    await history('undo');
    assert.deepEqual(await capture(),{...before,redoDepth:1},host+' Boolean Undo '+count);
    await history('redo');
    assert.deepEqual(await capture(),after,host+' Boolean Redo '+count);
  }
  for (const type of ['cube','square','polyhedron','cloner','render']) {
    await call('scene.new');
    const args = {type,inputs:[],...type==='render'?{params:{realtime:'off','realtime during navigation':false}}:{}};
    const made = await call('scene.create',args);
    if (type==='render') {
      assert.equal(made.params['realtime during navigation'],false);
      assert.equal(made.params['environment image'],'');
    } else if (type==='cloner') assert.equal(made.params.type,'matrix');
    else assert.ok(!Object.hasOwn(made.params,'angle approximation'));
    const status = await history('status');
    await call('scene.update',{id:made.hash,params:made.params});
    assert.deepEqual(await history('status'),status,host+' replay '+type);
    if (process.argv.includes('--with-d0')) {
      const batch = await call('api.batch',{commands:[
        {name:'scene.create',as:'made',args},
        {name:'scene.update',args:{id:{$ref:'made.hash'},params:{$ref:'made.params'}}}
      ]});
      assert.ok(batch.ok && batch.completed===2,host+' batch replay '+type);
      assert.equal((await history('status')).undoDepth,status.undoDepth+1);
    }
  }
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
    await editor('EXE',(n,a)=>n==='api.batch'?bridge.request({op:'call',tool:n,args:a}):bridge.call(n,a));
  } finally { await bridge.close(); }
}


if (process.argv.includes('--pair')) await pair();
else if (process.argv.includes('--matrix')) {
  for (const [type,key,pass,fail] of matrix()) for (const [ok,values] of [[true,pass],[false,fail]])
    for (const value of values) console.log(JSON.stringify({ok,type,params:{[key]:value}}));
} else await cpu();

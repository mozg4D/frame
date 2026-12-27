// This module executes unchanged in Node against the native CommandBus and in
// Chromium against window.frameAI. It does not import either implementation.
// Small representation projections below count actual arrays/counters; exact
// public response-shape conformance has separate, strict cases.
import {duplicateCases} from './scene-duplicate-explicit.mjs';

export const SHARED_PRIMITIVES=['square','circle','polyhedron','text','helix','gear','pulley','cube','cylinder','tube','sphere','capsule','nut','washer','bolt'];
export const SHARED_SHADING=['solid','wireframe','solid-wire','isoparms','solid-isoparms','off','render','render-wire','render-isoparms'];
const SOLIDS=new Set(['cube','cylinder','tube','sphere','capsule','nut','washer','bolt']);
const TETRA={vertices:[0,0,0,10,0,0,0,10,0,0,0,10],indices:[0,2,1,0,1,3,0,3,2,1,2,3]};
const clone=value=>JSON.parse(JSON.stringify(value));
const stringify=value=>JSON.stringify(value);
const closeNumber=(a,b,tolerance=1e-5)=>Number.isFinite(a)&&Math.abs(a-b)<=tolerance;
const closeVector=(a,b,tolerance=1e-5)=>Array.isArray(a)&&a.length===b.length&&a.every((n,i)=>closeNumber(n,b[i],tolerance));
const permutations=values=>values.length?values.flatMap((v,i)=>permutations(values.filter((_,j)=>j!==i)).map(rest=>[v,...rest])):[[]];
const triangles=mesh=>mesh.triangleCount??mesh.triangles;
const vertices=mesh=>mesh.vertexCount??(Array.isArray(mesh.vertices)?mesh.vertices.length:mesh.vertices);
const boundary=mesh=>mesh.topology?.boundary?.length??mesh.boundaryEdges;
const nonmanifold=mesh=>mesh.topology?.nonmanifold?.length??mesh.nonManifoldEdges;
const uvArea=info=>info.uvArea??info.coverage;
const hasUv=info=>info.hasUV??info.hasAuthoredUv;
const decode64=text=>Uint8Array.from(atob(text.replace(/-/g,'+').replace(/_/g,'/')),c=>c.charCodeAt(0));
function semanticObjects(scene){
  return scene.objects.map(n=>({hash:n.hash,name:n.name,parent:n.parent||null,visible:n.visible,enabled:n.enabled,type:n.type,
    ...(n.matrix?{matrix:n.matrix}:{}),...(n.pos?{pos:n.pos}:{}),...(n.params?{params:n.params}:{})})).sort((a,b)=>a.hash.localeCompare(b.hash));
}
function errorInfo(error){return {message:error?.message||String(error),code:error?.code,stack:error?.stack};}

export async function runSharedContractSuite(api,{progress=()=>{},beforeCase=async()=>{},filter='',schemaChecks=true,nativeExtensions=false}={}){
  await api.ready;
  const cases=[],results=[],commandEvidence={},started=performance.now();
  let current=null;
  const call=async(name,args={},intent='behavior')=>{
    const at=performance.now(),evidence=commandEvidence[name]??={successCalls:0,rejectedCalls:0,latencyFailures:0,behaviorCases:[],rejectionCases:[],maxMs:0};
    current?.tools.add(name);
    if(current)current.calls++;
    try{const value=await api.call(name,args);evidence.successCalls++;return value;}
    catch(error){evidence.rejectedCalls++;throw error;}
    finally{
      const ms=performance.now()-at,budgetMs=/^(scene\.(create|open|export|convert|share)|spline\.(replace|rebuild)|mesh\.toSplinePatch)$/.test(name)?60000:5000;
      evidence.maxMs=Math.max(evidence.maxMs,ms);
      current?.timings.push({name,intent,ms,budgetMs});
      if(ms>budgetMs){evidence.latencyFailures++;current?.latencyFailures.push({name,ms,budgetMs});}
    }
  };
  const check=(name,condition,actual)=>{
    current.checks.push({name,pass:!!condition,...actual===undefined?{}:{actual}});
    if(!condition)throw Error(name+(actual===undefined?'':': '+stringify(actual).slice(0,1800)));
  };
  const inspect=()=>call('scene.inspect');
  const object=async hash=>(await inspect()).objects.find(n=>n.hash===hash);
  const create=async(type,name=type,args={})=>{
    const before=new Set((await inspect()).objects.map(n=>n.hash));
    await call('scene.create',{type,name,...args});
    const added=(await inspect()).objects.filter(n=>!before.has(n.hash));
    const found=added.find(n=>n.name===name)||added.find(n=>!added.some(p=>p.hash===n.parent));
    check('creation exposes a new stable hash',typeof found?.hash==='string'&&/^[0-9a-f]{32}$/i.test(found.hash),added);
    return found;
  };
  const mesh=async(data=TETRA,name='Explicit tetrahedron',extra={})=>{
    const created=await call('mesh.create',{name,...clone(data),...extra});
    check('mesh.create returns its stable hash',typeof created.hash==='string',created);
    return created.hash;
  };
  const snapshot=async()=>semanticObjects(await inspect());
  const rejected=async(name,args)=>{
    let error;
    try{await call(name,args,'rejection');}catch(e){error=e;}
    check(name+' rejects invalid input',!!error,error&&errorInfo(error));
    return error;
  };
  const add=(id,family,run,{intent='behavior'}={})=>cases.push({id,family,run,intent});
  const history=action=>call('edit.history',{action});
  duplicateCases({add,call,check,create,history,inspect,rejected});
  const roundtrip=async(mode='base64')=>{
    if(mode==='base64'){
      const exported=await call('scene.export',{includeData:true});
      check('HASH export contains bytes and base64',exported.bytes>0&&typeof exported.base64==='string',exported.bytes);
      await call('scene.new');
      await call('scene.open',{name:'shared-contract.hash',base64:exported.base64});
    }else{
      const shared=await call('scene.share');
      check('share link carries canonical scene payload',typeof shared.url==='string'&&shared.url.includes('#scene=v1.'),shared);
      await call('scene.new');await call('scene.open',{url:shared.url});
    }
  };

  // Every finite type/visibility/enabled combination gets the same lifecycle.
  for(const type of SHARED_PRIMITIVES)for(const visible of [false,true])for(const enabled of [false,true]){
    add(`primitive/${type}/visible=${visible}/enabled=${enabled}`,'primitives',async()=>{
      const n=await create(type,`Shared ${type}`),base=await snapshot();
      check('explicit name is exact',n.name===`Shared ${type}`,n.name);
      if(SOLIDS.has(type)){
        const g=await call('mesh.inspect',{id:n.hash,topology:true,vertices:[0],faces:[0]});
        check('solid has nonempty triangles',triangles(g)>0,g);
        check('solid has no nonmanifold edges',nonmanifold(g)===0,g);
      }else{
        const cage=await call('spline.inspect',{id:n.hash});
        const segmentCount=cage.data?Object.keys(cage.data.segments).length:cage.segments;
        check('curve has authored segments',segmentCount>0,cage);
      }
      await call('scene.update',{id:n.hash,name:`Edited ${type}`,visible,enabled});
      const changed=await object(n.hash);
      check('name, visible and enabled apply together',changed.name===`Edited ${type}`&&changed.visible===visible&&changed.enabled===enabled,changed);
      await history('undo');check('one Undo restores metadata',stringify(await snapshot())===stringify(base));
      await history('redo');check('one Redo restores all flags',(await object(n.hash)).visible===visible&&(await object(n.hash)).enabled===enabled);
      await call('scene.delete',{ids:[n.hash]});check('Delete removes owner',!await object(n.hash));
      await history('undo');check('Delete Undo restores stable identity and flags',(await object(n.hash))?.name===`Edited ${type}`&&(await object(n.hash)).visible===visible);
      await history('redo');check('Delete Redo removes owner again',!await object(n.hash));
    });
  }

  for(const name of ['', 'Part 42','Two\nlines','Quote " and \\ slash','Модель 🔩','e\u0301 / é']){
    add('identity/exact-name/'+JSON.stringify(name),'scene',async()=>{
      const a=await create('group',name),b=await create('group',name);
      check('names remain exact even when empty, duplicated or Unicode',a.name===name&&b.name===name,{a,b});
      check('duplicate names never alias stable identities',a.hash!==b.hash);
      await call('scene.update',{id:a.hash,name:'Only first'});
      check('identity-based update changes only its owner',(await object(a.hash)).name==='Only first'&&(await object(b.hash)).name===name);
      await history('undo');check('Undo restores exact label',(await object(a.hash)).name===name);
    });
  }

  for(const order of permutations(['name','visible','enabled'])){
    add('history/order/'+order.join('-'),'history',async()=>{
      const n=await create('group','Original'),states=[await snapshot()];
      for(const field of order){await call('scene.update',{id:n.hash,[field]:field==='name'?'Changed':false});states.push(await snapshot());}
      for(let i=states.length-2;i>=0;i--){await history('undo');check('Undo restores chronological state '+i,stringify(await snapshot())===stringify(states[i]));}
      for(let i=1;i<states.length;i++){await history('redo');check('Redo restores chronological state '+i,stringify(await snapshot())===stringify(states[i]));}
      await history('undo');await call('scene.update',{id:n.hash,name:'New branch'});const branched=await snapshot();
      try{await history('redo');}catch(error){check('Empty Redo returns an explicit error',!!error.message);}
      check('new edit invalidates old Redo',stringify(await snapshot())===stringify(branched));
    });
  }

  for(const axis of [0,1,2])for(const value of [-123.5,0.125,10000000]){
    add(`hierarchy/world-axis=${axis}/value=${value}`,'transforms',async()=>{
      const parent=await create('group','Parent'),child=await create('group','Child',{parent:parent.hash});
      await call('transform.set',{ids:[parent.hash],channel:'position',axis,value,coordinates:'world'});
      const local=[2,3,5],expected=local.map((x,k)=>x+(k===axis?value:0));
      const projected=await call('view.project',{id:child.hash,point:local});
      check('world parent transform applies exactly once to local point',closeVector(projected.point,expected,1e-4),projected);
      const other=await create('group','Other');
      await call('transform.set',{ids:[other.hash],channel:'position',axis:(axis+1)%3,value:83,coordinates:'world'});
      const before=(await call('view.project',{id:child.hash,point:local})).point;
      await call('scene.update',{id:child.hash,parent:other.hash});
      check('reparent preserves world point',closeVector((await call('view.project',{id:child.hash,point:local})).point,before));
      await history('undo');check('reparent Undo restores hierarchy',(await object(child.hash)).parent===parent.hash);
      check('reparent Undo preserves world point',closeVector((await call('view.project',{id:child.hash,point:local})).point,before));
    });
  }

  for(const order of permutations(['position','rotation','size'])){
    add('transforms/absolute-apply/'+order.join('-'),'transforms',async()=>{
      const id=await mesh(),values={position:[21,32,43],rotation:[10,20,30],size:[15,20,25]};
      for(const field of order){
        const args={ids:[id],[field]:values[field],coordinates:'world'};
        await call('transform.apply',args);
        const once=(await call('view.project',{id,point:[3,4,5]})).point;
        await call('transform.apply',args);
        check('absolute '+field+' is idempotent',closeVector((await call('view.project',{id,point:[3,4,5]})).point,once,1e-4));
      }
    });
  }

  for(const sourceType of ['group','cube','circle']){
    add('hierarchy/delete-subtree/'+sourceType,'hierarchy',async()=>{
      const root=await create('group','Root'),branch=await create('group','Branch',{parent:root.hash}),leaf=await create(sourceType,'Leaf',{parent:branch.hash}),outside=await create('group','Outside');
      const before=await snapshot();
      await call('scene.delete',{ids:[root.hash,branch.hash]});
      check('ancestor+descendant Delete keeps only unrelated object',stringify((await inspect()).objects.map(n=>n.hash))===stringify([outside.hash]));
      await history('undo');check('one Undo restores entire original hierarchy',stringify(await snapshot())===stringify(before));
      await call('scene.duplicate',{ids:[root.hash]});
      const copyState=(await inspect()).objects,originalHashes=new Set(before.map(n=>n.hash)),copies=copyState.filter(n=>!originalHashes.has(n.hash));
      check('duplicate copies each subtree member exactly once',copies.length===3,copies);
      check('copied leaf belongs to copied hierarchy',copies.some(n=>n.name===leaf.name&&copies.some(p=>p.hash===n.parent)));
      await history('undo');check('one Undo removes entire duplicate',stringify(await snapshot())===stringify(before));
    });
  }

  for(const scale of [0.01,1,1000])for(const creaseAngle of [0,44,90,180]){
    add(`mesh/tetra/scale=${scale}/crease=${creaseAngle}`,'mesh',async()=>{
      const data={vertices:TETRA.vertices.map(x=>x*scale),indices:TETRA.indices},id=await mesh(data,'Tetra',{creaseAngle});
      const info=await call('mesh.inspect',{id,topology:true});
      check('tetrahedron has exactly four faces',triangles(info)===4,info);
      check('tetrahedron is closed and manifold',boundary(info)===0&&nonmanifold(info)===0,info);
      const old=await call('mesh.inspect',{id,topology:true});
      const open={vertices:data.vertices,indices:TETRA.indices.slice(0,9)};
      await call('mesh.replace',{id,...open});const replaced=await call('mesh.inspect',{id,topology:true});
      check('removing a tetra face opens exactly three edges',triangles(replaced)===3&&boundary(replaced)===3&&nonmanifold(replaced)===0,replaced);
      await history('undo');const undo=await call('mesh.inspect',{id,topology:true});
      check('mesh replacement Undo restores topology',triangles(undo)===triangles(old)&&boundary(undo)===0&&nonmanifold(undo)===0,undo);
      await history('redo');check('mesh replacement Redo restores open topology',boundary(await call('mesh.inspect',{id,topology:true}))===3);
    });
  }

  for(const storage of ['auto','texture']){
    add('web-api/mesh-inspection/'+storage,'api-parity',async()=>{
      const id=await mesh(TETRA,'Exact vertices',{storage,creaseAngle:180}),info=await call('mesh.inspect',{id,topology:true});
      check('inspection returns actual vertex coordinates and triangle indices',Array.isArray(info.vertices)&&info.vertices.every(v=>Number.isInteger(v.id)&&Array.isArray(v.position))&&Array.isArray(info.faces),info);
      const points=new Set(info.vertices.map(v=>v.position.join(',')));
      check('all four supplied positions survive exact Float32 import',TETRA.vertices.every((_,i)=>i%3||points.has(TETRA.vertices.slice(i,i+3).join(','))),[...points]);
      check('independent analytic tetra volume is correct',closeNumber(info.topology.signedVolume,1000/6,1e-4),info.topology);
      const before=await call('diagnostics.mesh',{id,geometry:true});await call('transform.set',{ids:[id],channel:'position',axis:0,value:50,coordinates:'world'});const after=await call('diagnostics.mesh',{id,geometry:true});
      check('object transform preserves exact canonical geometry bytes',typeof before.positionsSHA256==='string'&&before.positionsSHA256===after.positionsSHA256&&before.indicesSHA256===after.indicesSHA256,{before,after});
    });
  }

  add('mesh/repeated-new-create-owns-real-geometry','mesh',async()=>{
    // Regression for a handler retaining a reference to a destroyed helper
    // lambda: the former native code lost the mesh or crashed on iteration 2.
    for(let i=0;i<8;i++){
      await call('scene.new');
      const id=await mesh(TETRA,'Lifetime '+i),info=await call('mesh.inspect',{id,topology:true});
      check('iteration '+i+' owns four actual triangles',triangles(info)===4,info);
      check('iteration '+i+' preserves closed manifold incidence',boundary(info)===0&&nonmanifold(info)===0,info);
      await history('undo');check('iteration '+i+' creation Undo removes owner',!await object(id));
      await history('redo');check('iteration '+i+' Redo restores real geometry',triangles(await call('mesh.inspect',{id,topology:true}))===4);
    }
  });

  for(const faces of [[0],[1,3],[0,1,2,3]])add('mesh/delete-faces/'+faces.join(','),'mesh',async()=>{
    const id=await mesh();
    await call('mesh.edit',{id,op:'delete',mode:'polygon',faces,useSelection:false});
    const info=await call('mesh.inspect',{id,topology:true});
    check('explicit face Delete removes exactly requested triangles',triangles(info)===4-faces.length,info);
    check('Delete retains the editable empty owner',!!await object(id));
    await history('undo');check('Delete Undo restores closed tetrahedron',triangles(await call('mesh.inspect',{id,topology:true}))===4&&boundary(await call('mesh.inspect',{id,topology:true}))===0);
    await history('redo');check('Delete Redo restores selected deletion',triangles(await call('mesh.inspect',{id,topology:true}))===4-faces.length);
  });

  for(const method of ['atlas','box','planar','cylindrical','spherical','grid'])for(const operation of ['translate','rotate','scale','flipU','flipV']){
    add(`uv/${method}/${operation}`,'uv',async()=>{
      const id=await mesh();await call('uv.unwrap',{id,method,padding:0.02});
      const before=await call('uv.inspect',{id}),beforeMesh=await call('mesh.inspect',{id,topology:true});
      check('unwrap publishes finite nonzero authored UV area',hasUv(before)===true&&Number.isFinite(uvArea(before))&&uvArea(before)>0,before);
      const options={translate:{translate:[0.125,-0.25]},rotate:{rotate:37},scale:{scale:[2,3]},flipU:{flipU:true},flipV:{flipV:true}};
      await call('uv.transform',{id,...options[operation]});const transformed=await call('uv.inspect',{id});
      const expected=uvArea(before)*(operation==='scale'?6:1),tolerance=Math.max(1e-5,Math.abs(expected)*1e-4);
      check('UV transform obeys independent area determinant',closeNumber(uvArea(transformed),expected,tolerance),{before,transformed,expected});
      const afterMesh=await call('mesh.inspect',{id,topology:true});
      check('UV transform preserves geometry incidence',triangles(afterMesh)===triangles(beforeMesh)&&boundary(afterMesh)===boundary(beforeMesh)&&nonmanifold(afterMesh)===nonmanifold(beforeMesh));
      await history('undo');check('UV transform Undo restores original area',closeNumber(uvArea(await call('uv.inspect',{id})),uvArea(before),tolerance));
      await history('redo');check('UV transform Redo restores transformed area',closeNumber(uvArea(await call('uv.inspect',{id})),expected,tolerance));
      await call('uv.set',{id,remove:true});check('UV removal clears authored coordinates',hasUv(await call('uv.inspect',{id}))===false);
      await history('undo');check('UV removal Undo restores authored coordinates',hasUv(await call('uv.inspect',{id}))===true);
    });
  }
  add('uv/exact-explicit-corners','uv',async()=>{
    const id=await mesh(),corners=Array.from({length:4},(_,i)=>[i+0.125,0.25,i+0.75,0.25,i+0.125,0.875]).flat();
    await call('uv.set',{id,triangles:corners});const info=await call('uv.inspect',{id,includeTriangles:true});
    check('explicit UV inspection returns every corner',Array.isArray(info.triangles)&&info.triangles.length===4,info);
    const actual=info.triangles.flatMap(t=>t.uv.flat());
    check('uv.set preserves every supplied Float32 corner',actual.length===corners.length&&actual.every((n,i)=>n===Math.fround(corners[i])),actual);
  });

  for(const format of ['hash','stl','glb','ply','vtk','3mf','html']){
    add('formats/export-bytes/'+format,'formats',async()=>{
      await mesh();const before=await snapshot(),result=await call('scene.export',{format,includeData:true});
      check('export returns its actual nonempty byte stream',typeof result.base64==='string'&&result.bytes>0,result.bytes);
      const bytes=decode64(result.base64),text=new TextDecoder().decode(bytes.subarray(0,2048));
      check('declared byte length matches returned payload',bytes.length===result.bytes,{declared:result.bytes,actual:bytes.length});
      if(format==='stl'){
        const view=new DataView(bytes.buffer,bytes.byteOffset,bytes.byteLength),count=view.getUint32(80,true);
        check('binary STL header and independent tetra count agree',count===4&&bytes.length===84+50*count,{count,length:bytes.length});
        const points=new Set();for(let t=0;t<count;t++)for(let v=0;v<3;v++)points.add([0,1,2].map(k=>view.getFloat32(84+50*t+12+12*v+4*k,true)).join(','));
        check('STL export retains all four unscaled tetra positions',points.size===4&&points.has('0,0,0')&&[...points].every(p=>p.split(',').every(n=>Math.abs(Number(n))===0||Math.abs(Number(n))===10)),[...points]);
      }else if(format==='glb'){
        const view=new DataView(bytes.buffer,bytes.byteOffset,bytes.byteLength);
        check('GLB magic, version and declared length are valid',view.getUint32(0,true)===0x46546c67&&view.getUint32(4,true)===2&&view.getUint32(8,true)===bytes.length);
        const jsonLength=view.getUint32(12,true),document=JSON.parse(new TextDecoder().decode(bytes.subarray(20,20+jsonLength)));
        check('GLB exports mesh primitives with indexed geometry',document.meshes?.some(m=>m.primitives.some(p=>Number.isInteger(p.indices)&&Number.isInteger(p.attributes.POSITION))),document.meshes);
      }else if(format==='ply')check('PLY stream declares four faces',text.startsWith('ply\n')&&/element face 4\b/.test(text),text);
      else if(format==='vtk')check('VTK stream identifies polygonal data',/vtk DataFile/i.test(text)&&/DATASET POLYDATA/.test(text),text);
      else if(format==='3mf')check('3MF stream is a nonempty ZIP container',bytes[0]===0x50&&bytes[1]===0x4b&&bytes[2]===3&&bytes[3]===4&&bytes.length>100);
      else if(format==='html')check('HTML Player contains a complete HTML document',/<!doctype html|<html/i.test(text),text.slice(0,200));
      else check('HASH export contains binary records',bytes.length>100);
      check('export preserves authored scene metadata',stringify(await snapshot())===stringify(before));
    });
  }
  add('formats/transfer-chunks-release','formats',async()=>{
    await mesh();const exported=await call('scene.export',{format:'hash',includeData:true,transfer:true}),expected=decode64(exported.base64),parts=[];
    const id=exported.transfer?.id ?? exported.id;
    check('transfer exposes an addressable id',typeof id==='string'&&id.length>0,exported);
    for(let offset=0;offset<expected.length;){
      const chunk=await call('scene.export.read',{id,offset,length:31});
      check('transfer chunk offset and byte count advance exactly',chunk.offset===offset&&chunk.nextOffset>offset&&chunk.nextOffset<=expected.length&&chunk.bytes===chunk.nextOffset-offset,chunk);
      parts.push(...decode64(chunk.base64));offset=chunk.nextOffset;
    }
    check('chunk assembly is byte-for-byte identical to export',parts.length===expected.length&&parts.every((b,i)=>b===expected[i]));
    await rejected('scene.export.read',{id,offset:expected.length+1,length:1});
    await call('scene.export.release',{id});await rejected('scene.export.read',{id,offset:0,length:1});
    await call('scene.export.release',{id});
  });

  add('physics/config-and-hash','physics',async()=>{
    const owner=await create('square','Dynamic cage');
    await call('scene.convert',{id:owner.hash});
    const id=owner.hash,read=()=>call('physics.inspect',{id});
    await call('physics.configure',{id,enabled:true});
    const initial=await read();
    check('default mass pins every vertex',initial.vertexCount>0&&initial.pinnedVertices===initial.vertexCount&&initial.config.defaultMass===0,initial);
    check('PWA solver defaults are preserved',initial.config.substeps===4&&initial.config.groundY===null&&initial.config.damping===.04&&initial.config.stiffness===.9&&initial.config.bendStiffness===.25&&initial.config.followStiffness===0,initial);
    const gravity=[50,-9810,20];
    await call('physics.configure',{id,defaultMass:2,damping:.85,gravity,substeps:8});
    const verify=async()=>{
      const state=await read();
      check('no implicit first-vertex pin',state.dynamicVertices===state.vertexCount&&state.dynamicVertices>0,state);
      check('high damping and mm/s² gravity survive',state.config.damping===.85&&state.config.substeps===8&&closeVector(state.config.gravity,gravity),state);
    };
    await verify();
    await rejected('physics.configure',{id,damping:1.1});
    await verify();
    await roundtrip();
    await verify();
    const vertex=Object.keys((await call('spline.inspect',{id})).data.vertices)[0];
    await call('physics.setMasses',{id,masses:{[vertex]:0}});
    const verifyPin=async()=>{
      const state=await read();
      check('a single named pin overrides defaultMass',state.pinnedVertices===1&&state.config.masses[vertex]===0,state);
    };
    await verifyPin();
    await rejected('physics.setMasses',{id,replace:true,masses:{unknownVertex:1}});
    await verifyPin();
    await roundtrip();
    await verifyPin();
    await call('physics.setMasses',{id,replace:true,masses:{}});
    await verify();
  });

  function chain(points){
    const vertices={},segments={},sequence={id:'q1',closed:false,first:'v2',segments:[]};
    points.forEach((p,i)=>{
      const id='v'+(i+2);
      vertices[id]=p;
      if(!i)return;
      const key='s'+(i+points.length+1);
      segments[key]={id:key,a:'v'+(i+1),b:id,ha:[0,0,0],hb:[0,0,0],sequence:'q1'};
      sequence.segments.push(key);
    });
    return {version:2,next:points.length*2+1,approximation:{angle:10},vertices,segments,sequences:[sequence],freeHandles:{}};
  }

  for(const swapped of [false,true]){
    add('generator/sweep/miter/swapped='+swapped,'generators',async()=>{
      const inputs=[];
      for(const points of [[[0,0,0],[2,0,0]],[[0,0,0],[0,10,0],[10,10,0]]]){
        const source=await create('spline','Sweep input');
        await call('spline.replace',{id:source.hash,data:chain(points)});
        inputs.push(source.hash);
      }
      if(swapped)inputs.reverse();
      const {hash:id}=await create('sweep','Right-angle Sweep',{inputs});
      const verify=async parallel=>{
        const {data}=await call('spline.inspect',{id,cells:true}),points=Object.values(data.vertices);
        const expected=parallel?[[2,0,10],[12,0,10]]:[[2,0,8],[10,0,8]];
        check('Swept lattice keeps six controls and seven edges',points.length===6&&Object.keys(data.segments).length===7,data);
        check(parallel?'Parallel movement translates the section':'Tangent movement miters the inner rail',
          expected.every(p=>points.some(v=>closeVector(v,p,1e-8))),points);
      };
      await verify(false);
      await rejected('scene.update',{id,params:{movement:'invalid'}});
      await verify(false);
      await call('scene.update',{id,params:{movement:'parallel'}});
      await verify(true);
      await roundtrip();
      await verify(true);
      await call('scene.convert',{id});
      const patch=await object(id),children=(await inspect()).objects.filter(n=>n.parent===id);
      check('Make Editable creates one editable spline on the original patch owner',
        patch?.type==='spline_patch'&&children.length===1&&children[0].type==='spline',{patch,children});
      await verify(true);
      await history('undo');
      check('Undo restores both original inputs',await Promise.all(inputs.map(object)).then(nodes=>nodes.every(n=>n?.parent===id)));
      await verify(true);
      await history('redo');
      await verify(true);
    });
  }

  add('generator/sweep/helix-controls','generators',async()=>{
    const ring=await create('circle','Section',{params:{diameter:100}});
    const rail=await create('helix','Rail',{params:{turns:1,pitch:10,'start diameter':20,'end diameter':20}});
    const {data:path}=await call('spline.inspect',{id:rail.hash});
    const first=Object.values(path.segments)[0];
    check('Helix uses the centered PWA cubic and pitch',closeVector(path.vertices[first.a],[10,0,-5])&&
      closeVector(first.ha,[0,5.522847498307933,10/12]),first);
    const owner=await create('sweep','Helical Sweep',{inputs:[ring.hash,rail.hash]});
    const {data}=await call('spline.inspect',{id:owner.hash});
    const points=Object.values(data.vertices);
    check('One-turn Sweep retains all cubic spans',points.length===20&&Object.keys(data.segments).length===36);
    check('The ring follows the centered rail',[[40,5,0],[60,0,0],[0,-5,40]].every(p=>points.some(v=>closeVector(v,p))),points);
  });

  add('generator/sweep/equal-distance-anchors','generators',async()=>{
    const ring=await create('polyhedron','Hexagonal section',{params:{faces:6,diameter:100}});
    const rail=await create('helix','Rail',{params:{turns:1,pitch:10}});
    const {hash:id}=await create('sweep','Symmetric section',{inputs:[ring.hash,rail.hash]});
    const {data}=await call('spline.inspect',{id});
    check('Equal-radius anchor ties preserve section orientation across math libraries',
      closeVector(data.vertices.v1,[-5,5,40])&&closeVector(data.vertices.v3,[5,0,60]),data.vertices);
  });

  add('generator/extrude/independent-caps','generators',async()=>{
    const inputs=[(await create('square','First')).hash,(await create('circle','Second')).hash];
    const {hash:id}=await create('extrude','Independent profiles',{inputs,params:{offset:-20,'end cap':false}});
    const {data}=await call('spline.inspect',{id});
    check('Both profiles extrude independently in the negative direction',Object.keys(data.vertices).length===16&&
      Object.values(data.vertices).filter(p=>closeNumber(p[1],-20)).length===8);
    await call('scene.convert',{id});
    const children=(await inspect()).objects.filter(n=>n.parent===id);
    check('Conversion preserves two editable source cages',children.length===2&&children.every(n=>n.type==='spline'),children);
    await history('undo');
    check('Undo restores both original profiles',await Promise.all(inputs.map(object)).then(nodes=>nodes.every(n=>n?.parent===id)));
  });

  add('generator/direct-profile-and-types','generators',async()=>{
    const owner=await create('extrude','Only direct profiles');
    const group=await create('group','Nested profiles',{parent:owner.hash});
    const profile=await create('square','Profile',{parent:group.hash});
    check('scene.inspect reports PWA object types',owner.type==='extrude'&&group.type==='group'&&profile.type==='square',
      [owner.type,group.type,profile.type]);
    check('a grouped profile contributes no triangles',!((await object(owner.hash)).mesh?.triangles>0));
    await call('scene.update',{id:profile.hash,parent:owner.hash});
    check('a direct profile builds the surface',(await object(owner.hash)).mesh?.triangles>0);
    await history('undo');
    check('undoing the reparent clears the surface',!((await object(owner.hash)).mesh?.triangles>0));
  });

  for(const generator of ['extrude','lathe','sweep'])for(const profileType of ['square','circle'])for(const nested of [false,true]){
    add(`generator/${generator}/${profileType}/nested=${nested}`,'generators',async()=>{
      const parent=nested?await create('group','Generator parent'):null;
      const profile=await create(profileType,'Profile'),inputs=[profile.hash];
      if(generator==='sweep')inputs.push((await create('helix','Path',{params:{turns:1}})).hash);
      const owner=await create(generator,'Generated',{inputs,...parent?{parent:parent.hash}:{},...generator==='extrude'?{params:{offset:30}}:{}});
      check('generator owns every input',await Promise.all(inputs.map(object)).then(ns=>ns.every(n=>n.parent===owner.hash)));
      const generated=await call('mesh.inspect',{id:owner.hash,topology:true,vertices:[0],faces:[0]});
      check('generator produces nonempty surface',triangles(generated)>0,generated);
      await call('scene.convert',{id:owner.hash});
      const converted=(await inspect()).objects.find(n=>n.hash===owner.hash);
      check('first conversion retains stable generator identity as a spline patch',converted?.type==='spline_patch',converted);
      const cage=await call('spline.inspect',{id:owner.hash});
      check('first conversion exposes an editable spline child',cage.editable&&cage.id!==owner.hash&&Object.keys(cage.data.segments).length>0,cage.id);
      await history('undo');check('Undo restores original generator kind',(await object(owner.hash))?.type===owner.type);
    });
  }

  for(const order of permutations(['instance','symmetry','cloner'])){
    add('replicas/order/'+order.join('-'),'replicas',async()=>{
      let source=await create('cube','Replica source');const original=source.hash;
      for(const type of order){
        source=await create(type,'Replica '+type,type==='instance'?{params:{object:source.hash}}:{inputs:[source.hash]});
      }
      const before=await snapshot();await call('scene.update',{id:original,name:'Edited source',params:{'size x':125}});
      check('replica chain retains every owner',(await inspect()).objects.length===before.length);
      // Cloner/Symmetry owners can consist solely of occurrences; inspect the
      // actual canonical source instead of inventing an owner-local mesh.
      const g=await call('diagnostics.mesh',{id:original,geometry:true});
      check('nested replica chain retains its canonical source surface',triangles(g)>0,g);
      await history('undo');check('source parameter Undo retains all chain identities',stringify((await snapshot()).map(n=>n.hash))===stringify(before.map(n=>n.hash)));
    });
  }

  for(const type of ['circle','square'])for(const action of ['hard','soft','equal']){
    add(`spline/tangents/${type}/${action}`,'splines',async()=>{
      const n=await create(type,'Editable curve');await call('scene.convert',{id:n.hash});
      const before=await call('spline.inspect',{id:n.hash});
      check('spline inspection exposes authored vertices and segments',!!before.data?.vertices&&!!before.data?.segments,before);
      const keys=Object.keys(before.data.vertices);
      await call('spline.tangents',{id:n.hash,vertices:keys,action});const changed=await call('spline.inspect',{id:n.hash});
      check('tangent operation preserves authored vertex positions',stringify(changed.data.vertices)===stringify(before.data.vertices));
      if(action==='hard')check('Hard clears every incident tangent',Object.values(changed.data.segments).every(e=>[...e.ha,...e.hb].every(v=>v===0)));
      if(action==='soft')check('Soft restores nonzero curved handles',Object.values(changed.data.segments).every(e=>Math.hypot(...e.ha)>0&&Math.hypot(...e.hb)>0));
      if(stringify(changed.data)!==stringify(before.data)){
        await history('undo');check('tangent Undo restores exact cage',stringify((await call('spline.inspect',{id:n.hash})).data)===stringify(before.data));
      }else check('already-satisfied tangent operation preserves exact cage',stringify(changed.data)===stringify(before.data));
    });
  }

  for(const mode of ['base64','share'])for(const type of ['group','cube','circle','extrude']){
    add(`persistence/${mode}/${type}`,'persistence',async()=>{
      const root=await create('group','Persistence root');
      const params=type==='extrude'?{inputs:[(await create('square','Profile')).hash],params:{offset:17}}:{};
      const n=await create(type,'Payload',{parent:root.hash,...params});
      await call('scene.update',{id:n.hash,visible:false,name:'Saved payload'});
      const before=await snapshot();await roundtrip(mode);
      check('HASH preserves stable identities and authoring metadata',stringify(await snapshot())===stringify(before),await snapshot());
    });
  }

  for(const text of ['ASCII text','Модель 🔩\nSecond line','Quote " slash \\','e\u0301\n\tΩ','', '𝄞😀']){
    add('docs/CAS/'+JSON.stringify(text),'documentation',async()=>{
      const before=await call('docs.get');
      await call('docs.update',{text,version:before.version});const stored=await call('docs.get');
      check('documentation preserves exact Unicode text',stored.text===text,stored);
      if(text!==''){
        await rejected('docs.update',{text:'Stale overwrite',version:before.version});
        check('stale documentation CAS cannot overwrite accepted text',(await call('docs.get')).text===text);
      }
      const replacement='Prefix '+text,version=(await call('docs.get')).version;
      await call('docs.replace',{start:0,end:0,expected:'',text:'Prefix ',version});
      check('UTF-16 range insertion preserves the suffix exactly',(await call('docs.get')).text===replacement);
      await rejected('docs.replace',{start:0,end:6,expected:'WRONG!',text:'bad',version:(await call('docs.get')).version});
      check('failed exact-range replacement is nonmutating',(await call('docs.get')).text===replacement);
    });
    for(const mode of ['share','base64'])add('docs/persistence/'+mode+'/'+JSON.stringify(text),'documentation',async()=>{
      const before=await call('docs.get');await call('docs.update',{text,version:before.version});
      await roundtrip(mode);check('HASH preserves document text exactly',(await call('docs.get')).text===text);
    });
  }

  for(const field of ['name','visible','param:size x']){
    add('fields/CAS/'+field,'fields',async()=>{
      const n=await create('cube','Fields owner'),before=await call('fields.read',{owner:n.hash,field});
      const value=field==='name'?'CAS name':field==='visible'?false:175;
      await call('fields.write',{writes:[{owner:n.hash,field,value,epoch:before.epoch,revision:before.revision}]});
      check('field write reads back its exact value',(await call('fields.read',{owner:n.hash,field})).value===value);
      await rejected('fields.write',{writes:[{owner:n.hash,field,value:before.value,epoch:before.epoch,revision:before.revision}]});
      check('stale CAS leaves accepted value intact',(await call('fields.read',{owner:n.hash,field})).value===value);
      await history('undo');check('field Undo restores original value',(await call('fields.read',{owner:n.hash,field})).value===before.value);
      await history('redo');check('field Redo restores committed value',(await call('fields.read',{owner:n.hash,field})).value===value);
    });
  }
  add('fields/atomic-batch-and-late-invalid-item','fields',async()=>{
    const a=await create('cube','A'),b=await create('cube','B'),reads=[{owner:a.hash,field:'name'},{owner:b.hash,field:'param:size x'}];
    const state=await call('fields.readBatch',{reads});
    check('ReadBatch preserves request count and order',state.items?.length===2,state);
    const writes=state.items.map((s,i)=>({...reads[i],value:i?140:'Changed A',epoch:s.epoch,revision:s.revision}));
    await call('fields.write',{writes});await history('undo');
    check('one Undo restores all fields',(await call('fields.read',{...reads[0]})).value==='A'&&(await call('fields.read',{...reads[1]})).value===100);
    const fresh=await call('fields.readBatch',{reads}),invalid=fresh.items.map((s,i)=>({...reads[i],value:i?-4:'Must not change',epoch:s.epoch,revision:s.revision}));
    await rejected('fields.write',{writes:invalid});check('invalid later batch item rolls back earlier item',(await call('fields.read',reads[0])).value==='A');
  });
  add('fields/matrix-eligibility-and-access','fields',async()=>{
    const cases=[
      ['cube','param:diameter',42,'unsupported'],
      ['cylinder','param:size x',42,'unsupported'],
      ['cylinder','param:diameter',42,'read-only'],
      ['cube','param:size x',42,'read-write'],
    ];
    for(const [type,field,value,expected] of cases){
      await call('scene.new');
      const owner=(await call('scene.create',{type,name:'probe'})).hash;
      const list=await call('fields.list',{owner});
      const entry=list.fields.find(f=>(f.id??f.field)===field);
      const beforeName=await call('fields.read',{owner,field:'name'});
      if(expected==='unsupported'){
        check(type+' '+field+' is absent from fields.list',!entry,list.fields);
        await rejected('fields.read',{owner,field});
        await rejected('fields.write',{writes:[
          {owner,field:'name',value:'changed',epoch:beforeName.epoch,revision:beforeName.revision},
          {owner,field,value,epoch:beforeName.epoch,revision:beforeName.revision}
        ]});
        const afterName=await call('fields.read',{owner,field:'name'});
        check(type+' '+field+' mixed write preserves name and revision',afterName.value==='probe'&&afterName.revision===beforeName.revision,afterName);
      }else if(expected==='read-only'){
        check(type+' '+field+' is listed read-only',!!entry&&entry.access==='read-only'&&entry.phase==='current'&&entry.revision===null,entry);
        const obs=await call('fields.read',{owner,field});
        check(type+' '+field+' is readable with availability available',obs.availability==='available'&&obs.access==='read-only'&&obs.revision===null,obs);
        await rejected('fields.write',{writes:[
          {owner,field:'name',value:'changed',epoch:beforeName.epoch,revision:beforeName.revision},
          {owner,field,value,epoch:beforeName.epoch,revision:beforeName.revision}
        ]});
        const afterName=await call('fields.read',{owner,field:'name'});
        check(type+' '+field+' mixed write preserves name and revision',afterName.value==='probe'&&afterName.revision===beforeName.revision,afterName);
      }else{
        check(type+' '+field+' is listed read-write',!!entry&&entry.access==='read-write'&&entry.phase==='authoring'&&entry.unit==='mm'&&entry.minimum===0,entry);
        const beforeParam=await call('fields.read',{owner,field});
        await call('fields.write',{writes:[
          {owner,field:'name',value:'changed',epoch:beforeName.epoch,revision:beforeName.revision},
          {owner,field,value,epoch:beforeParam.epoch,revision:beforeParam.revision}
        ]});
        check('cube mixed write commits name and size x',(await call('fields.read',{owner,field:'name'})).value==='changed'&&(await call('fields.read',{owner,field})).value===42);
        await history('undo');
        check('one Undo restores cube mixed write',(await call('fields.read',{owner,field:'name'})).value==='probe'&&(await call('fields.read',{owner,field})).value===100);
        await history('redo');
        check('Redo restores cube mixed write',(await call('fields.read',{owner,field:'name'})).value==='changed'&&(await call('fields.read',{owner,field})).value===42);
        const zeroTok=await call('fields.read',{owner,field});
        await call('fields.write',{writes:[{owner,field,value:0,epoch:zeroTok.epoch,revision:zeroTok.revision}]});
        check('cube param:size x accepts lower bound 0',(await call('fields.read',{owner,field})).value===0);
      }
    }
    await call('scene.new');
    const grp=(await create('group','Grp')).hash,tgt=(await call('scene.create',{type:'target',name:'Tgt'})).hash,spl=(await call('scene.create',{type:'spline',name:'Spl'})).hash;
    const grpFields=(await call('fields.list',{owner:grp})).fields.map(f=>f.id??f.field).sort();
    const tgtFields=(await call('fields.list',{owner:tgt})).fields.map(f=>f.id??f.field).sort();
    const splFields=(await call('fields.list',{owner:spl})).fields;
    check('group lists only name and visible',stringify(grpFields)===stringify(['name','visible']),grpFields);
    check('target lists only name and visible (no param:object)',stringify(tgtFields)===stringify(['name','visible']),tgtFields);
    check('spline lists param:angle approximation as read-only',splFields.some(f=>(f.id??f.field)==='param:angle approximation'&&f.access==='read-only'),splFields);
  });
  add('fields/name-utf16-boundaries-and-roundtrip','fields',async()=>{
    const accepted=[
      ['ascii-4095','a'.repeat(4095)],
      ['ascii-4096','a'.repeat(4096)],
      ['cyr-2048','\u0416'.repeat(2048)],
      ['cyr-2049','\u0416'.repeat(2049)],
      ['cyr-4096','\u0416'.repeat(4096)],
      ['astral-1025','\u{1f600}'.repeat(1025)],
      ['astral-2048','\u{1f600}'.repeat(2048)],
      ['combining','e\u0301'],
    ];
    const rejectedNames=[
      ['ascii-4097','a'.repeat(4097)],
      ['cyr-4097','\u0416'.repeat(4097)],
      ['astral-2049','\u{1f600}'.repeat(2049)],
      ['ascii-4095-plus-astral','a'.repeat(4095)+'\u{1f600}'],
      ['embedded-nul','a\0b'],
    ];
    const owner=(await create('cube','probe')).hash;
    check('name descriptor reports maxLength 4096',(await call('fields.read',{owner,field:'name'})).maxLength===4096);
    for(const [label,value] of accepted){
      const before=await call('fields.read',{owner,field:'name'});
      await call('fields.write',{writes:[{owner,field:'name',value,epoch:before.epoch,revision:before.revision}]});
      const after=await call('fields.read',{owner,field:'name'});
      check(label+' stored verbatim',after.value===value,{label,len:after.value?.length});
      await history('undo');
      check(label+' Undo restores prior name',(await call('fields.read',{owner,field:'name'})).value===before.value);
      await history('redo');
      check(label+' Redo restores exact name',(await call('fields.read',{owner,field:'name'})).value===value);
    }
    const stable=await call('fields.read',{owner,field:'name'});
    for(const [label,value] of rejectedNames){
      await rejected('fields.write',{writes:[{owner,field:'name',value,epoch:stable.epoch,revision:stable.revision}]});
      const after=await call('fields.read',{owner,field:'name'});
      check(label+' rejected without mutation',after.value===stable.value&&after.revision===stable.revision);
    }
    for(const [label,value] of [['cyr-2049','\u0416'.repeat(2049)],['astral-1025','\u{1f600}'.repeat(1025)],['combining','e\u0301']]){
      await call('scene.new');
      const id=(await create('cube','probe')).hash;
      const before=await call('fields.read',{owner:id,field:'name'}),szBefore=await call('fields.read',{owner:id,field:'param:size x'});
      await call('fields.write',{writes:[
        {owner:id,field:'name',value,epoch:before.epoch,revision:before.revision},
        {owner:id,field:'param:size x',value:73.5,epoch:szBefore.epoch,revision:szBefore.revision}
      ]});
      await roundtrip('base64');
      const reopened=await call('fields.read',{owner:id,field:'name'}),reopenedSz=await call('fields.read',{owner:id,field:'param:size x'});
      check(label+' survives HASH reopen verbatim',reopened.value===value&&reopenedSz.value===73.5);
      await rejected('fields.write',{writes:[{owner:id,field:'name',value:'stale',epoch:before.epoch,revision:before.revision}]});
    }
  });
  add('fields/rejections-preserve-redo-selection-playhead-and-readbatch-order','fields',async()=>{
    const a=(await create('cube','OwnerA')).hash,b=(await create('cube','OwnerB')).hash;
    await call('animation.key',{id:a,path:'param:size x',frame:0,value:100,interpolation:'hard'});
    await call('animation.key',{id:a,path:'param:size x',frame:10,value:150,interpolation:'hard'});
    await call('animation.seek',{frame:10});
    const initB=await call('fields.read',{owner:b,field:'name'});
    await call('fields.write',{writes:[{owner:b,field:'name',value:'RedoTarget',epoch:initB.epoch,revision:initB.revision}]});
    await history('undo');
    await call('scene.select',{ids:[b]});
    const beforeStatus=await call('edit.history',{action:'status'});
    const beforeSel=(await inspect()).selection.objects;
    const beforeAnim=(await call('animation.inspect')).currentFrame;
    const nameB=await call('fields.read',{owner:b,field:'name'});
    const animA=await call('fields.read',{owner:a,field:'param:size x'});
    check('animated cube param:size x is read-only with animated-field reason',animA.access==='read-only'&&animA.phase==='current'&&animA.revision===null&&animA.writeUnavailable==='animated-field',animA);
    const badBatches=[
      [{owner:b,field:'name',value:'No1',epoch:nameB.epoch,revision:nameB.revision},{owner:b,field:'param:size x',value:-5,epoch:nameB.epoch,revision:nameB.revision}],
      [{owner:b,field:'name',value:'Dup1',epoch:nameB.epoch,revision:nameB.revision},{owner:b,field:'name',value:'Dup2',epoch:nameB.epoch,revision:nameB.revision}],
      [{owner:b,field:'name',value:'Stale',epoch:nameB.epoch,revision:nameB.revision+1}],
      [{owner:b,field:'name',value:'BadEpoch',epoch:'0'.repeat(32),revision:nameB.revision}],
      [{owner:b,field:'name',value:'AnimMix',epoch:nameB.epoch,revision:nameB.revision},{owner:a,field:'param:size x',value:200,epoch:animA.epoch,revision:0}],
    ];
    for(const writes of badBatches)await rejected('fields.write',{writes});
    await call('fields.write',{writes:[{owner:b,field:'name',value:'OwnerB',epoch:nameB.epoch,revision:nameB.revision}]});
    const afterStatus=await call('edit.history',{action:'status'});
    check('rejections and no-op preserve Undo/Redo depths',afterStatus.undoDepth===beforeStatus.undoDepth&&afterStatus.redoDepth===beforeStatus.redoDepth&&afterStatus.redoDepth>=1,{beforeStatus,afterStatus});
    check('rejections and no-op preserve selection and playhead',stringify((await inspect()).selection.objects)===stringify(beforeSel)&&(await call('animation.inspect')).currentFrame===beforeAnim);
    check('rejections and no-op preserve name and revision',(await call('fields.read',{owner:b,field:'name'})).value==='OwnerB'&&(await call('fields.read',{owner:b,field:'name'})).revision===nameB.revision);
    await history('redo');
    check('pre-existing Redo still replays exactly',(await call('fields.read',{owner:b,field:'name'})).value==='RedoTarget');
    await history('undo');
    const preUndo=await call('fields.read',{owner:b,field:'name'});
    await call('fields.write',{writes:[{owner:b,field:'name',value:'ChangedB',epoch:preUndo.epoch,revision:preUndo.revision}]});
    await history('undo');
    await rejected('fields.write',{writes:[{owner:b,field:'name',value:'StaleAfterUndo',epoch:preUndo.epoch,revision:preUndo.revision}]});
    const missing='f'.repeat(32);
    const batchBefore=await call('fields.read',{owner:b,field:'name'});
    const batch=await call('fields.readBatch',{reads:[
      {owner:b,field:'param:size x'},
      {owner:missing,field:'name'},
      {owner:b,field:'param:diameter'},
      {owner:b,field:'param:size x'},
    ]});
    check('readBatch preserves order, duplicates and per-item availability',
      stringify(batch.items.map(it=>it.availability))===stringify(['available','missing-owner','unsupported-field','available'])&&
      batch.items[0].value===100&&batch.items[3].value===100,batch);
    check('readBatch does not mutate or bump revision',(await call('fields.read',{owner:b,field:'name'})).revision===batchBefore.revision);
    await rejected('fields.readBatch',{reads:[{owner:b,field:'name'}],epoch:'0'.repeat(32)});
    const mb=await call('fields.readBatch',{reads:[{owner:b,field:'name'},{owner:b,field:'param:size y'},{owner:a,field:'name'}]});
    await call('fields.write',{writes:[
      {owner:b,field:'name',value:'MultiB',epoch:mb.items[0].epoch,revision:mb.items[0].revision},
      {owner:b,field:'param:size y',value:123,epoch:mb.items[1].epoch,revision:mb.items[1].revision},
      {owner:a,field:'name',value:'MultiA',epoch:mb.items[2].epoch,revision:mb.items[2].revision},
    ]});
    await history('undo');
    check('multi-owner multi-field write restores in one Undo',
      (await call('fields.read',{owner:b,field:'name'})).value==='OwnerB'&&
      (await call('fields.read',{owner:b,field:'param:size y'})).value===100&&
      (await call('fields.read',{owner:a,field:'name'})).value==='OwnerA');
    await history('redo');
    check('multi-owner multi-field write redoes cleanly',
      (await call('fields.read',{owner:b,field:'name'})).value==='MultiB'&&
      (await call('fields.read',{owner:b,field:'param:size y'})).value===123&&
      (await call('fields.read',{owner:a,field:'name'})).value==='MultiA');
  });

  for(const ownerKind of ['scene','object']){
    add('author-data/CAS-history/'+ownerKind,'author-data',async()=>{
      const owner=ownerKind==='scene'?'scene':(await create('group','Records')).hash;
      const before=await call('authorData.get',{owner}),record={id:'a'.repeat(32),revision:0,name:'Inert record',kind:'opaque',refs:[],payload:{format:'frame.shared-test',version:1,data:{text:'Unicode 🔩',nested:[1,true,null]}}};
      const payloadJSON=value=>JSON.stringify(value,(_key,item)=>item&&typeof item==='object'&&!Array.isArray(item)
        ? Object.fromEntries(Object.keys(item).sort().map(key=>[key,item[key]])) : item);
      await call('authorData.replace',{owner,expected:{epoch:before.epoch,revision:before.data.revision},records:[record]});
      const written=await call('authorData.get',{owner});check('opaque record payload is preserved',payloadJSON(written.data.records[0]?.payload)===payloadJSON(record.payload),written);
      await rejected('authorData.replace',{owner,expected:{epoch:before.epoch,revision:before.data.revision},records:[]});
      check('failed CAS retains accepted record',(await call('authorData.get',{owner})).data.records.length===1);
      await history('undo');check('one Undo restores empty record set',(await call('authorData.get',{owner})).data.records.length===0);
      await history('redo');check('Redo restores record payload',payloadJSON((await call('authorData.get',{owner})).data.records[0].payload)===payloadJSON(record.payload));
    });
  }

  add('author-data/inspect-references-and-runtime-field','author-data',async()=>{
    const a=(await create('cube','RefOwnerA')).hash;
    const missingOwner='f'.repeat(32);
    const missingRec='e'.repeat(32);
    const recId='b'.repeat(32);
    const before=await call('authorData.get',{owner:a});
    check('authorData.get reports runtime managed',before.runtime==='managed',before);
    const rec={
      id:recId,
      revision:0,
      name:'RefsProbe',
      kind:'source',
      refs:[
        {kind:'field',owner:a,field:'param:size x'},
        {kind:'object',owner:missingOwner},
        {kind:'record',owner:'scene',id:missingRec},
        {kind:'field',owner:a,field:'param:diameter'},
        {kind:'record',owner:'scene',id:missingRec,unresolved:true},
      ],
      payload:{language:'text',text:'probe'},
    };
    const replaced=await call('authorData.replace',{owner:a,expected:{epoch:before.epoch,revision:before.data.revision},records:[rec]});
    check('authorData.replace reports runtime managed',replaced.runtime==='managed',replaced);
    const insp=await call('authorData.inspect',{owner:a});
    check('authorData.inspect reports runtime managed and exact reference statuses',
      insp.runtime==='managed'&&
      stringify(insp.references.map(r=>r.status))===stringify(['available','missing-owner','missing-record','unsupported-field','unresolved-reference']),insp);
    const histBefore=await call('edit.history',{action:'status'});
    const noop=await call('authorData.replace',{owner:a,expected:{epoch:replaced.epoch,revision:replaced.data.revision},records:replaced.data.records});
    const histAfter=await call('edit.history',{action:'status'});
    check('no-op authorData.replace preserves revision and Undo depth',
      noop.data.revision===replaced.data.revision&&histAfter.undoDepth===histBefore.undoDepth,{noop,histBefore,histAfter});
  });

  add('author-data/duplicate-preserves-refs-and-cas','author-data',async()=>{
    const a=(await create('cube','DupSrc')).hash;
    const before=await call('authorData.get',{owner:a});
    const r1='c'.repeat(32),r2='d'.repeat(32);
    await call('authorData.replace',{
      owner:a,
      expected:{epoch:before.epoch,revision:before.data.revision},
      records:[{id:r1,revision:0,name:'BindA',kind:'binding',refs:[{kind:'field',owner:a,field:'param:size x'}],payload:{target:0}}],
    });
    const dupRes=await call('scene.duplicate',{ids:[a]});
    const dup=(dupRes.objects||[]).find(o=>o.hash!==a)?.hash||(await inspect()).objects.find(o=>o.hash!==a&&o.name?.startsWith('DupSrc'))?.hash;
    check('scene.duplicate created a distinct owner',typeof dup==='string'&&dup.length===32&&dup!==a,dupRes);
    const dupInsp=await call('authorData.inspect',{owner:dup});
    check('duplicated binding keeps inspect reference available on new owner',
      dupInsp.references.length===1&&dupInsp.references[0].status==='available'&&dupInsp.references[0].ref.owner===dup,dupInsp);
    const noopDup=await call('authorData.replace',{owner:dup,expected:{epoch:dupInsp.epoch,revision:dupInsp.data.revision},records:dupInsp.data.records});
    check('no-op authorData.replace on duplicate succeeds without phantom CONFLICT',noopDup.data.revision===dupInsp.data.revision,noopDup);
    const added=await call('authorData.replace',{
      owner:dup,
      expected:{epoch:noopDup.epoch,revision:noopDup.data.revision},
      records:[...noopDup.data.records,{id:r2,revision:0,name:'Extra',kind:'source',refs:[],payload:{language:'text',text:'ok'}}],
    });
    check('adding sibling record on duplicate succeeds',added.data.records.length===2,added);
    await history('undo');
    check('Undo removes sibling record on duplicate',(await call('authorData.get',{owner:dup})).data.records.length===1);
    await history('redo');
    check('Redo restores sibling record on duplicate',(await call('authorData.get',{owner:dup})).data.records.length===2);
  });

  add('materials/import-delete-undo','materials',async()=>{
    const obj='o Triangle\nv 0 0 0\nv 100 0 0\nv 0 100 0\nf 1 2 3\n';
    await call('scene.open',{name:'triangle.obj',base64:btoa(obj)});
    const owner=(await inspect()).objects.find(n=>n.mesh?.triangles===1);
    check('OBJ has a triangle owner',!!owner);
    const {uid}=await call('material.create',{name:'Imported red',params:{h:0,s:100,l:50}});
    await call('material.assign',{id:owner.hash,material:uid});
    await call('scene.delete',{ids:[owner.hash]});
    check('the imported owner was deleted',!(await inspect()).objects.some(n=>n.hash===owner.hash));
    await history('undo');
    const restored=await object(owner.hash);
    check('Undo restores imported geometry and material binding',
      restored?.mesh?.triangles===1&&restored.tags.some(t=>t.kind==='material'),restored);
  });

  for(const rough of [0,50,100])for(const metal of [0,100]){
    add(`materials/rough=${rough}/metal=${metal}`,'materials',async()=>{
      const n=await create('cube','Material owner'),created=await call('material.create',{name:'Shared material',params:{h:185,s:35,l:60,rough,metal,opac:0}});
      check('material create exposes a stable UID',typeof created.uid==='string'&&created.uid.length===32,created);
      await call('material.assign',{id:n.hash,material:created.uid});
      const state=await inspect(),m=state.materials.find(m=>m.uid===created.uid);
      check('material parameters are retained exactly',m?.rough===rough&&m?.metal===metal,m);
      check('assignment creates an owner material binding',(await object(n.hash)).tags.some(t=>t.kind==='material'));
      await call('material.rename',{material:created.uid,name:'Renamed material'});
      check('rename updates the shared material label',(await inspect()).materials.find(m=>m.uid===created.uid)?.name==='Renamed material');
      await history('undo');check('material rename Undo preserves assignment',(await inspect()).materials.find(m=>m.uid===created.uid)?.name==='Shared material');
      await call('material.remove',{id:n.hash});check('remove clears material tags',!(await object(n.hash)).tags.some(t=>t.kind==='material'));
      await history('undo');check('material removal Undo restores assignment',(await object(n.hash)).tags.some(t=>t.kind==='material'));
    });
  }

  for(const index of [0,1,2,3])for(const shading of SHARED_SHADING){
    add(`views/index=${index}/shading=${shading}`,'views',async()=>{
      const n=await create('group','View-preserved owner'),before=await snapshot();
      const view=await call('view.set',{index,shading,single:true,mode:'object'});
      check('view response confirms requested projection and shading',view.index===index&&view.shading===shading&&view.single===true,view);
      check('view changes do not mutate authored objects',stringify(await snapshot())===stringify(before));
      await call('scene.update',{id:n.hash,name:'History probe'});await history('undo');
      const currentView=(await inspect()).view;check('unrelated Undo preserves view configuration',currentView.index===index&&currentView.shading===shading,currentView);
    });
  }

  for(const interpolation of ['hard','soft'])for(const axis of [0,1,2]){
    add(`animation/position/${interpolation}/axis=${axis}`,'animation',async()=>{
      const n=await create('group','Animated'),a=[0,0,0],b=[0,0,0];b[axis]=100;
      await call('animation.key',{id:n.hash,path:'position',frame:0,value:a,interpolation});
      await call('animation.key',{id:n.hash,path:'position',frame:60,value:b,interpolation});
      for(const frame of interpolation==='hard'?[0,15,30,60]:[0,30,60]){
        await call('animation.seek',{frame});const actual=(await call('view.project',{id:n.hash,point:[0,0,0]})).point;
        const expected=[0,0,0];expected[axis]=100*frame/60;
        check('symmetric position keys interpolate at frame '+frame,closeVector(actual,expected,1e-3),{actual,expected});
      }
      await call('scene.update',{id:n.hash,name:'Unrelated edit'});await history('undo');
      check('unrelated Undo preserves current playhead position',closeVector((await call('view.project',{id:n.hash,point:[0,0,0]})).point,b,1e-3));
    });
  }

  const invalidCases=[
    ['scene.create',{type:'unsupported'}],['scene.create',{type:'cube',params:{unknownParameter:42}}],
    ['scene.create',{type:'cube',name:7}],['mesh.create',{vertices:[0,0,0,1,0,0,0,1,0],indices:[0,1,3]}],
    ['mesh.create',{vertices:[0,0,0,1,0,0,0,1,0],indices:[0,1,1.5]}],
    ['mesh.create',{vertices:[0,0,0,1,0,0,0,1,0],indices:[0,1,-1]}],
    ['mesh.create',{vertices:[0,0,0,1,0,0,0,1,0],indices:[0,1,2],creaseAngle:181}],
    ['view.set',{shading:'invalid'}],['view.set',{mode:'invalid'}],['view.set',{index:999999}],
    ['material.create',{params:{rough:-1}}],['material.create',{params:{metal:101}}],
    ['material.create',{params:{ior:0}}],['material.create',{params:{bogus:42}}],
    ['scene.open',{name:'invalid.hash',base64:'bm90IGEgaGFzaA=='}]
  ];
  for(const [command,args] of invalidCases)add('validation/'+command+'/'+JSON.stringify(args),'validation',async()=>{
    await create('group','Sentinel');const before=await snapshot();await rejected(command,args);
    check('invalid input preserves authored state',stringify(await snapshot())===stringify(before));
  },{intent:'rejection'});

  add('validation/hierarchy-cycle-preserves-state','validation',async()=>{
    const a=await create('group','A'),b=await create('group','B',{parent:a.hash}),before=await snapshot();
    await rejected('scene.update',{id:a.hash,parent:b.hash});check('cycle rejection preserves parentage',stringify(await snapshot())===stringify(before));
  },{intent:'rejection'});
  add('validation/transform-input-preserves-state','validation',async()=>{
    const n=await create('group','Transform sentinel');await call('scene.select',{ids:[n.hash]});const before=await snapshot();
    for(const args of [{channel:'position',axis:3,value:12},{channel:'invalid',axis:0,value:1},{channel:'position',axis:0,value:Infinity},{channel:'position',axis:0,value:NaN}]){
      await rejected('transform.set',{ids:[n.hash],...args});check('invalid transform is nonmutating',stringify(await snapshot())===stringify(before));
    }
  },{intent:'rejection'});

  // These exercise additional C++ interfaces as they actually exist. They are
  // explicitly not counted as canonical web API conformance.
  if(nativeExtensions){
    for(const rough of [0,50,100])for(const metal of [0,100])add(`native-specific/material-values/${rough}/${metal}`,'native-specific',async()=>{
      const id=await mesh(),m=await call('material.create',{name:'Native material',params:{h:185,s:35,l:60,rough,metal,opac:0}});
      const read=async()=> (await call('scene.inspect')).materials.find(x=>x.index===m.id);
      check('native material store retains explicit PBR values',(await read()).rough===rough&&(await read()).metal===metal&&(await read()).h===185,await read());
      await call('material.assign',{id,material:m.material});
      await call('material.rename',{material:m.material,name:'Renamed native material'});
      check('native material rename reaches the store',(await read()).name==='Renamed native material');
      await history('undo');check('native material rename Undo restores exact values',(await read()).name==='Native material'&&(await read()).rough===rough);
      await call('material.remove',{id});await history('undo');
      check('native material history never changes geometry',triangles(await call('mesh.inspect',{id,topology:true}))===4);
    });
    for(const value of [0,1e-9,1e9,-123.25])add('native-specific/field-CAS/'+value,'native-specific',async()=>{
      await call('fields.write',{name:'answer',numValue:value});const first=await call('fields.read',{name:'answer'});
      check('native typed field stores exact numeric value',closeNumber(first.value,value,Math.abs(value)*1e-12),first);
      await call('fields.write',{name:'answer',numValue:42,expectedRevision:first.rev});
      await rejected('fields.write',{name:'answer',numValue:43,expectedRevision:first.rev});
      check('native stale revision cannot overwrite accepted number',(await call('fields.read',{name:'answer'})).value===42);
      await history('undo');
      check('native field Undo restores the first value',closeNumber((await call('fields.read',{name:'answer'})).value,value,Math.abs(value)*1e-12));
      await history('undo');await rejected('fields.read',{name:'answer'});
      check('undoing field creation removes it from discovery',!(await call('fields.list')).some(f=>f.name==='answer'));
    });
  }

  const discovered=await api.listTools();
  if(schemaChecks)for(const tool of discovered){
    add('schema/invalid-envelope/'+tool.name,'schema',async()=>{
      await create('group','Schema sentinel');const before=await snapshot();
      await rejected(tool.name,{__frame_test_unknown_argument__:true});
      check('schema rejection preserves authored objects',stringify(await snapshot())===stringify(before));
    },{intent:'rejection'});
  }

  for(const entry of cases){
    if(filter&&!entry.id.includes(filter))continue;
    const at=performance.now();
    current={id:entry.id,family:entry.family,intent:entry.intent,status:'RUNNING',checks:[],tools:new Set(),calls:0,timings:[],latencyFailures:[]};
    try{
      await beforeCase(entry.id);
      await call('scene.new',{},'setup');
      await entry.run();
      check('all completed operations remain within wall-time budgets',current.latencyFailures.length===0,current.latencyFailures);
      current.status='PASS';
    }catch(error){current.status='FAIL';current.error=errorInfo(error);}
    current.ms=performance.now()-at;
    for(const tool of current.tools){
      const e=commandEvidence[tool];
      if(current.status==='PASS')e[entry.intent==='rejection'?'rejectionCases':'behaviorCases'].push(entry.id);
    }
    current.tools=[...current.tools].sort();
    results.push(current);progress({id:entry.id,status:current.status,checks:current.checks.length,ms:current.ms});
  }
  const failed=results.filter(r=>r.status==='FAIL').length,passed=results.filter(r=>r.status==='PASS').length;
  const discoveredNames=new Set(discovered.map(t=>t.name));
  return {
    status:!results.length?'BLOCKED':failed?'FAIL':'PASS',pass:!failed&&results.length>0,passed,failed,blocked:results.length?0:1,
    assertions:results.reduce((n,r)=>n+r.checks.length,0),selectedCases:results.length,availableCases:cases.length,
    filter,ms:performance.now()-started,results,commandEvidence,
    discoveredCommands:discovered.map(t=>t.name).sort(),
    calledCommandsMissingFromDiscovery:Object.keys(commandEvidence).filter(name=>!discoveredNames.has(name)).sort(),
    commandsWithPassingBehavior:Object.keys(commandEvidence).filter(name=>commandEvidence[name].behaviorCases.length).sort(),
    commandsWithoutPassingBehavior:discovered.map(t=>t.name).filter(name=>!commandEvidence[name]?.behaviorCases.length).sort(),
    evidencePolicy:'A command listed in a passing behavior case was actually invoked in that asserted scenario. Rejection-only coverage is separate; neither count establishes complete branch or input-space coverage.',
    qualification:'Common API behavior and response contracts only. This is not a GPU, visual, native-input, or exhaustive program-path certification.'
  };
}

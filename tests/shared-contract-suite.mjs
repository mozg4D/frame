// This module executes unchanged in Node against the native CommandBus and in
// Chromium against window.frameAI. It does not import either implementation.
// Small representation projections below count actual arrays/counters; exact
// public response-shape conformance has separate, strict cases.
import {duplicateCases} from './scene-duplicate-explicit.mjs';
import {buildSkinnedBendGLB} from './scenes/skinned-bend.mjs';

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

export async function runSharedContractSuite(api,{progress=()=>{},beforeCase=async()=>{},filter='',schemaChecks=true,nativeExtensions=false,managedPrograms=false}={}){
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

  add('cad/expanded-profiles','primitives',async()=>{
    const profiles=[];
    for(const [type,key,value,extra] of [
      ['polyhedron','faces',719,{}],['helix','turns',257.25,{pitch:.0001}],
      ['gear','teeth',513,{module:1003}],['pulley','teeth',515,{profile:'H5M'}]
    ]){
      const n=await create(type,'Expanded '+type);
      const params={[key]:value,...extra};
      await call('scene.update',{id:n.hash,params});
      const before=await object(n.hash);
      check(type+' accepts authored controls',Object.entries(params).every(([k,v])=>before.params[k]===v),before.params);
      const cage=await call('spline.inspect',{id:n.hash});
      const count=cage.data?Object.keys(cage.data.segments).length:cage.segments;
      check(type+' builds the requested shape',type==='polyhedron'?count===719:type==='helix'?count===1029:count>=value*5,count);
      await rejected('scene.update',{id:n.hash,params:{[key]:1e100}});
      if(key!=='turns')await rejected('scene.update',{id:n.hash,params:{[key]:value+.25}});
      check(type+' keeps its last valid controls',(await object(n.hash)).params[key]===value);
      await history('undo');
      check(type+' rejected edits do not consume Undo',(await object(n.hash)).params[key]!==value);
      await history('redo');
      profiles.push([n.hash,params]);
    }
    await roundtrip();
    for(const [hash,params] of profiles){
      const after=await object(hash);
      check('HASH restores expanded profile controls',Object.entries(params).every(([k,v])=>after.params[k]===v),after.params);
    }
  });

  add('cad/expanded-organic','generators',async()=>{
    const source=await create('square','Patch square');
    const {hash:id}=await create('spline_patch','Organic grid',{inputs:[source.hash],
      params:{mode:'organic',subdivision:257,'auto lod':false}});
    const verify=async n=>{
      const {params}=await object(id);
      const mesh=await call('mesh.inspect',{id,vertices:[0],faces:[0]});
      check('Organic keeps authored resolution and exact triangles',
        params.subdivision===n&&params.mode==='organic'&&triangles(mesh)===2*n*n,[params,triangles(mesh)]);
    };
    await verify(257);
    await call('scene.update',{id,params:{subdivision:259}});
    await verify(259);
    await rejected('scene.update',{id,name:'Rejected',params:{subdivision:0xffffffff}});
    check('insufficient capacity leaves the object unchanged',(await object(id)).name==='Organic grid');
    await history('undo');await verify(257);
    await history('redo');await roundtrip();await verify(259);
  });

  add('stock/layout','primitives',async()=>{
    const cmds=[],ref=id=>({$ref:id+'.hash'});
    const addNode=(as,type,args={})=>cmds.push({name:'scene.create',as,args:{name:as,type,...args}});
    for(let i=0;i<21;i++)addNode('group'+i,'group',i?{parent:ref('group'+(i-1))}:{});
    addNode('sheet','square',{parent:ref('group20'),params:{'side 1':500,'side 2':500}});
    addNode('part','square',{parent:ref('sheet'),params:{'side 1':50,'side 2':50}});
    for(let i=0;i<21;i++)addNode('copy'+i,'instance',{params:{object:ref(i?'copy'+(i-1):'part')}});
    const batch=await call('api.batch',{commands:cmds});
    check('assembled a nested stock layout',batch.ok&&batch.completed===cmds.length,batch.failedIndex);
    const id=as=>batch.results[cmds.findIndex(c=>c.as===as)].result.hash;
    const roots={sheets:[id('group0'),id('group2'),id('sheet')]};
    for(const args of [roots,{}]){
      const r=await call('stock.audit',args),part=r.sheets[0]?.contours[0];
      check('one deep sheet with all consumer IDs',r.summary.sheetCount===1&&part?.consumerCount===21&&
        new Set(part.consumerIds).size===21&&part.consumerIds.includes(id('copy20')),r.summary);
    }
    await call('scene.update',{id:id('copy20'),enabled:false});
    const report=()=>call('stock.audit',roots).then(r=>r.sheets[0].contours[0].consumerCount);
    check('disabled Instance releases one use',await report()===20);
    await history('undo');check('Undo restores use',await report()===21);
    await roundtrip();check('round-trip retains all uses',await report()===21);
  });

  add('stock/placements','primitives',async()=>{
    const rect=(name,size,parent)=>create('square',name,{...(parent?{parent}:{}),params:{'side 1':size,'side 2':size}});
    const copy=(name,object,parent)=>create('instance',name,{...(parent?{parent}:{}),params:{object}});
    const sheet=(await rect('Plate',300)).hash;
    const {hash:base,pivot}=await rect('Blank',20,sheet);
    const first=(await copy('Left',base,sheet)).hash;
    const second=(await copy('Right',first,sheet)).hash;
    const use=(await copy('Assembled',second)).hash;
    const matrix=x=>[1,0,0,0,0,1,0,0,0,0,1,0,x,30,0,1];
    // Instance placement cancels the source pivot, including the rotation
    // that a primitive receives when it is created in Perspective.
    const copyMatrix=x=>[...pivot.slice(0,3),0,...pivot.slice(3,6),0,...pivot.slice(6,9),0,
      x+pivot[9],30+pivot[10],pivot[11],1];
    await call('transform.setLiveBatch',{coordinates:'world',items:[
      {id:sheet,matrix:[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]},
      {id:base,matrix:matrix(20)},{id:first,matrix:copyMatrix(43)},{id:second,matrix:copyMatrix(90)}
    ]});
    const read=(sheets=[sheet])=>call('stock.audit',{sheets,cutterAllowance:4});
    const verify=async(active,discover=false)=>{
      const r=discover?await call('stock.audit',{cutterAllowance:4}):await read();
      const parts=r.sheets[0]?.contours||[],at=id=>parts.find(p=>p.id===id);
      check('each laid-out copy has its own identity',parts.length===3&&at(base)&&at(first)&&at(second),parts);
      check('only the assembled blank is consumed',at(base).spare&&at(first).spare&&
        at(second).consumerCount===Number(active)&&(!active||at(second).consumerIds[0]===use)&&
        r.summary.spareCount===(active?2:3)&&r.summary.installedCount===Number(active),r.summary);
      check('clearance follows each placement',closeNumber(at(first).minGapToPeerMm,3,1e-5)&&
        closeNumber(at(second).minGapToPeerMm,27,1e-5)&&closeNumber(r.summary.totalUsedAreaMm2,1200,1e-4)&&
        r.clearanceViolations.length===1&&[r.clearanceViolations[0].idA,r.clearanceViolations[0].idB].includes(first),r);
    };
    await verify(true,true);
    await call('scene.update',{id:use,enabled:false});await verify(false);
    await history('undo');await verify(true);
    await history('redo');await verify(false);
    await history('undo');await roundtrip();await verify(true);
    const empty=await create('group','Elsewhere');
    check('selecting an empty group does not discover other sheets',(await read([empty.hash])).summary.sheetCount===0);
    await call('scene.update',{id:base,parent:empty.hash});
    const isolated=await call('stock.audit');
    check('a sheet containing only Instances is discoverable',isolated.sheets.some(s=>s.id===sheet&&s.contours.length===2),isolated.sheets);
  });

  add('stock/replicated-demand','primitives',async()=>{
    const sheet=(await create('square','Plate',{params:{'side 1':400,'side 2':300}})).hash;
    const {hash:base,pivot}=await create('square','Disc',{parent:sheet,params:{'side 1':20,'side 2':20}});
    const copy=async(name,object,parent)=>(await create('instance',name,{parent,params:{object}})).hash;
    const blanks=[];
    for(let i=0;i<5;i++)blanks.push(await copy('Disc',base,sheet));
    const scaled=await copy('Disc',base,sheet);
    const stray=(await create('square','Disc',{parent:sheet,params:{'side 1':20,'side 2':20}})).hash;
    const matrix=(x,y)=>[1,0,0,0,0,1,0,0,0,0,1,0,x,y,0,1];
    const place=(x,f=1)=>[...pivot.slice(0,3),0,...pivot.slice(3,6),0,...pivot.slice(6,9),0,
      x+pivot[9],30+pivot[10],pivot[11],1].map((v,i)=>i<12?v*f:v);
    await call('transform.setLiveBatch',{coordinates:'world',items:[
      {id:sheet,matrix:matrix(0,0)},{id:base,matrix:matrix(20,30)},{id:stray,matrix:matrix(20,120)},
      ...blanks.map((id,i)=>({id,matrix:place(55+35*i)})),{id:scaled,matrix:place(255,2)}
    ]});
    const cloner=(await create('cloner','Stack',{params:{type:'matrix','count x':2,'count y':1,'count z':1,'spacing x':50}})).hash;
    const mirror=(await create('symmetry','Pair',{parent:cloner,params:{X:true,Y:false,Z:false}})).hash;
    const solid=(await create('extrude','Disc',{parent:mirror,params:{offset:3}})).hash;
    await copy('Input',base,solid);
    const verify=async count=>{
      const r=await call('stock.audit',{sheets:[sheet]}),parts=r.sheets[0]?.contours||[];
      check('only matching blanks are used, including copies',r.summary.installedCount===count&&
        r.summary.spareCount===8-count&&parts.some(p=>p.id===scaled&&p.spare)&&parts.some(p=>p.id===stray&&p.spare)&&
        parts.filter(p=>p.consumed).every(p=>p.consumerCount===1&&p.consumerIds[0]===solid),parts);
    };
    await verify(4);
    await call('scene.update',{id:cloner,params:{'count x':4}});
    await verify(6);
    await history('undo');await verify(4);
    await history('redo');await verify(6);
    await roundtrip();await verify(6);
  });

  add('cad/expanded-distances','primitives',async()=>{
    const radius=1000000001, span=radius*5;
    const section={width:1000001,backingOffset:1000002,tipOffset:1000003};
    const rollers=[0,span].map(x=>({center:[x,0,0],pitchRadius:radius}));
    const route=await call('belt.route',{rollers,closed:true,section,approxAngleDeg:90});
    check('route length uses the full radii',closeNumber(route.pitchLengthMm/radius,10+2*Math.PI,1e-10));
    check('belt section keeps authored dimensions',Object.entries(section).every(([k,v])=>route.section[k]===v),route.section);
    const open={rollers:[],startAttachment:[0,0,0],endAttachment:[100,0,0]};
    const fine=await call('belt.route',{...open,section:{width:.001}});
    check('fine section width is preserved',fine.section.width===.001);
    const before=await snapshot();
    await rejected('belt.route',{...open,initialTwistDeg:1e100,create:{mode:'surface'}});
    await rejected('belt.route',{...open,section:{width:0}});
    await rejected('belt.route',{closed:true,rollers:[rollers[0],{...rollers[1],pitchRadius:0}]});
    check('invalid geometry leaves no partial objects',stringify(before)===stringify(await snapshot()));
    const sheet=await create('square','Sheet');
    const stock=await call('stock.audit',{sheets:[sheet.hash],cutterAllowance:1000001,edgeAllowance:1000002});
    check('stock allowances preserve dimensions',stock.cutterAllowanceMm===1000001&&stock.edgeAllowanceMm===1000002);
  });

  add('creation/empty-and-projected','primitives',async()=>{
    const xy=[1,0,0,0,1,0,0,0,1,0,0,0],xz=[1,0,0,0,0,1,0,-1,0,0,0,0],yz=[0,0,-1,0,1,0,1,0,0,0,0,0];
    const validate=async(index,id)=>{
      const n=await object(id);
      check('empty spline has no sample circle',n?.name==='Spline'&&n.type==='spline'&&!n.spline?.vertices&&!n.spline?.segments,n);
      check('view '+index+' preserves the plane and pivot',closeVector(n.matrix,[xz,xz,xy,yz][index])&&
        closeVector(n.pivot,index?xy:[1,0,0,0,0,-1,0,1,0,0,0,0]),[n.matrix,n.pivot]);
    };
    const ids=[];
    for(const index of [0,1,2,3]){
      await call('view.set',{index,single:true});
      const {hash}=await call('scene.create',{type:'spline'});
      ids.push(hash);await validate(index,hash);
    }
    const patch=await call('scene.create',{type:'spline_patch',inputs:[]});
    check('empty patch has no sample mesh',!(await object(patch.hash)).mesh?.triangles);
    await history('undo');
    check('empty owner is undoable',!(await object(patch.hash)));
    await history('redo');
    await roundtrip();
    for(const [index,id] of ids.entries())await validate(index,id);
    const p=await object(patch.hash);
    check('empty generator survives HASH',p?.type==='spline_patch'&&p.name==='Spline patch'&&!p.mesh?.triangles,p);
  });

  add('creation/expanded-quad-patch','generators',async()=>{
    // Native HASH. The authored cube has 8 positions and 12 faces. The
    // Quad Patch target is UINT32_MAX and the actual proxy has 24 cells.
    await call('scene.open',{name:'quad.hash',base64:'AwBjBVPTrn4nPK9psBQqu+WWBAAAAAAAAAABAAAABAC4pHVdUwnVkaUzFXHn7HJvEAAAAAAAAAAvoH9bdu4giiXtDwowiMynBwCOu+dNgbiIivQRs2BvwrNWEgAAAAAAAABRdWFkIE5hdGl2ZSBzb3VyY2UIAM96WSaUfNMhOJT2RRknS0B+AAAAAAAAAAoDBwR0YWdzCQEKAwcEa2luZAcKcXVhZF9wYXRjaAcDdWlkByA2NmI5NGU1YTc0Yzk5OWY2M2FkYzM1MjRjZjk3MTcxNAcGcGFyYW1zCgEHBWNlbGxzBgAA4P///+9BBwd2ZXJzaW9uBgAAAAAAAPA/BwlhbmltYXRpb24JAAUA9GmOoBoPPLAU4w4meFkMKWAAAAAAAAAAAAD6wwAA+sMAAPpDAAD6QwAA+sMAAPpDAAD6QwAA+kMAAPpDAAD6wwAA+kMAAPpDAAD6QwAA+sMAAPrDAAD6wwAA+sMAAPrDAAD6wwAA+kMAAPrDAAD6QwAA+kMAAPrDAwNeManj5aI9hcw6N1oqlH9NNwAAAAAAAAAfiwgAAAAAAAD/U2EAAiYWBhY2DjDJysbDwMPEwcnMwMzEzMjBwMHGwsjOwM4JAM/Pfy8oAAAA'});
    const verify=async count=>{
      const meshes=(await inspect()).objects.filter(o=>o.type==='mesh');
      check('Each Quad Patch evaluates its source exactly once',meshes.length===count&&
        meshes.every(o=>!o.buildError&&o.mesh?.generated&&o.mesh.triangles===432),meshes.map(o=>[o.name,o.mesh,o.buildError]));
      return meshes[0].hash;
    };
    const id=await verify(1);
    await call('scene.duplicate',{ids:[id]});await verify(2);
    await call('scene.update',{id,name:'Edited',params:{'crease angle':55}});await verify(2);
    await history('undo');await verify(2);await history('undo');await verify(1);
    await history('redo');await history('redo');await roundtrip();await verify(2);
    await call('scene.convert',{id});
    check('Make Editable creates a spline cage',(await inspect()).objects.some(o=>o.type==='spline_patch'&&!o.buildError));
    await history('undo');await verify(2);await history('redo');await history('undo');await verify(2);
    const before=await history('status');
    await rejected('mesh.edit',{id,op:'delete',mode:'polygon',faces:[0],useSelection:false});
    await rejected('mesh.replace',{id,vertices:Array(9).fill(0),indices:[0,1,2]});
    const after=await history('status');
    check('Rejected edits retain the source and redo branch',after.undoDepth===before.undoDepth&&
      after.redoDepth===before.redoDepth,[before,after]);
    await verify(2);
    const replaced=async()=>{
      const rows=(await inspect()).objects.filter(o=>o.type==='mesh');
      check('Replacement rebuilds only its own Quad Patch',rows.length===2&&
        rows.every(o=>o.mesh?.generated&&o.mesh.triangles===(o.hash===id?216:432)),rows.map(o=>o.mesh));
    };
    await call('mesh.replace',{id,...TETRA});await replaced();
    await history('undo');await verify(2);await history('redo');await replaced();await roundtrip();await replaced();
  });
  add('creation/expanded-unite','generators',async()=>{
    const source=await create('cube','Unite source');
    const {hash:id}=await create('unite','Unite radius',{inputs:[source.hash],params:{resolution:16}});
    const verify=async value=>{
      const row=await object(id);
      check('Unite radius remains authored in millimetres',row.params.smoothing===value,row.params);
    };
    for(const smoothing of [10000000.25,1e280]){
      await call('scene.update',{id,params:{smoothing}});
      await verify(smoothing);
    }
    await roundtrip();await verify(1e280);
    await call('scene.update',{id,params:{smoothing:0}});await verify(0);
    const before=await history('status'), current=await object(id);
    const field='param:resolution', {epoch,revision}=await call('fields.read',{owner:id,field});
    await rejected('scene.update',{id,name:'Rejected',params:{resolution:32761}});
    await rejected('fields.write',{writes:[{owner:id,field,value:32761,epoch,revision}]});
    await rejected('scene.create',{type:'unite',name:'Rejected',inputs:[id],params:{resolution:32761}});
    const after=await history('status'), row=await object(id);
    check('Unite refuses an oversized cube without touching the surface or history',
      row.name===current.name&&row.params.resolution===16&&row.parent===current.parent&&!row.buildError&&
      row.mesh?.triangles>0&&row.mesh.triangles===current.mesh?.triangles&&
      after.undoDepth===before.undoDepth&&after.redoDepth===before.redoDepth,[row,before,after]);
  });
  add('creation/expanded-unite-grid','generators',async()=>{
    const source=await create('cube','Long bar',{params:{'size x':8194,'size y':12,'size z':12}});
    const {hash:id}=await create('unite','Long volume',{inputs:[source.hash],params:{resolution:4097}});
    const verify=async resolution=>{
      const row=await object(id),mesh=await call('mesh.inspect',{id,vertices:[0],faces:[0]});
      check('Unite preserves a long narrow grid and publishes a surface',
        row.params.resolution===resolution&&!row.buildError&&triangles(mesh)>0,[row.params,row.buildError,triangles(mesh)]);
    };
    await verify(4097);
    await rejected('scene.update',{id,name:'Rejected',params:{resolution:32762}});
    check('Packed-coordinate overflow leaves the object unchanged',(await object(id)).name==='Long volume');
    await call('scene.update',{id,params:{resolution:2049}});await verify(2049);
    await history('undo');await verify(4097);await history('redo');await roundtrip();await verify(2049);
  });
  add('creation/expanded-extrude','generators',async()=>{
    const params={offset:-100000000.00000001,'start fillet':10000000.125,'end fillet':1e-11};
    const {hash:id}=await create('extrude','Precision',{params});
    const verify=async expected=>{
      const row=await object(id);
      check('Extrude keeps signed depth and exact fillets',Object.entries(expected).every(([k,v])=>row.params[k]===v),row.params);
    };
    await verify(params);
    await rejected('scene.update',{id,name:'Rejected',params:{'end fillet':-1}});
    await call('scene.update',{id,params:{offset:1e-11,'end fillet':2e-11}});
    const edited={...params,offset:1e-11,'end fillet':2e-11};await verify(edited);
    await history('undo');await verify(params);await history('redo');await roundtrip();await verify(edited);
  });
  add('creation/expanded-plant','primitives',async()=>{
    const oak={type:'oak',height:200001.125,trunks:12,seed:0xffffffff,growth:100};
    const {hash:id}=await create('tree','Full seed',{params:oak});
    const verify=async params=>{
      const row=await object(id);
      check('Plant preserves exact height, trunk count, seed and growth',
        row.name==='Full seed'&&Object.entries(params).every(([k,v])=>row.params[k]===v),row.params);
      if(params.growth)check('Active plant has geometry',!row.buildError&&row.mesh?.triangles>0,row.mesh);
    };
    await verify(oak);
    const dormant={...oak,height:25.125,growth:0,trunks:0xffffffff};
    await call('scene.update',{id,params:dormant});await verify(dormant);
    await history('undo');await verify(oak);await history('redo');await verify(dormant);
    await roundtrip();await verify(dormant);
    const field='param:growth',{epoch,revision}=await call('fields.read',{owner:id,field});
    const write=(field,value)=>({owner:id,field,value,epoch,revision});
    const before=await history('status');
    await rejected('scene.update',{id,name:'Rejected',params:{growth:100}});
    await rejected('fields.write',{writes:[write('name','Rejected'),write(field,100)]});
    await rejected('scene.create',{type:'tree',params:{...oak,trunks:0xffffffff}});
    for(const params of [{height:0},{seed:0x100000000},{trunks:1.25}])await rejected('scene.update',{id,params});
    const after=await history('status');
    check('Plant rejects expansion before changing history',after.undoDepth===before.undoDepth&&after.redoDepth===before.redoDepth,after);
    await verify(dormant);
    await call('fields.write',{writes:[write(field,100),write('param:trunks',9),write('param:seed',0x7fffffff)]});
    const active={...dormant,growth:100,trunks:9,seed:0x7fffffff};
    await verify(active);await roundtrip();await verify(active);
  });
  add('creation/expanded-cloner','primitives',async()=>{
    const params={step:1e-10,offset:-200000000.25,'random position x':300000000.5,angle:5400,seed:0xffffffff};
    const {hash:id}=await create('cloner','Wide distribution',{params});
    const verify=async()=>{
      const row=await object(id);
      check('cloner preserves authored ranges',Object.entries(params).every(([k,v])=>Math.abs(row.params[k]/v-1)<1e-14),row.params);
    };
    await verify();
    for(const invalid of [{step:0},{'count x':0x100000000},{count:2.25},{seed:-1},{'random scale x':100}])
      await rejected('scene.update',{id,params:invalid});
    await verify();await roundtrip();await verify();
  });
  add('creation/cloner-fields','primitives',async()=>{
    const params={step:22.5,offset:4.5,align:'tangent','random position x':1.5,'random angle y':24,'random scale z':17};
    const c=await create('cloner','Distribution',{params});
    const inspectFields=n=>check('all authored Cloner values are readable',Object.entries(params).every(([k,v])=>
      typeof v==='string'?n.params[k]===v:closeNumber(n.params[k],v)),n.params);
    inspectFields(c);
    await roundtrip();
    inspectFields(await object(c.hash));
  });

  if(!nativeExtensions||managedPrograms)add('creation/camera-samples','primitives',async()=>{
    const c=await create('render','Camera',{params:{renderer:'Viewport','resolution x':161,'resolution y':97,samples:3}});
    await create('cube','Subject');
    const points=[[0,0],[.5,.5],[1,1],[.79,.12],[.795,.12]];
    await call('render.export',{kind:'image',download:false});
    await rejected('render.pixels',{points:[[0,1.1]]});
    await rejected('render.pixels',{points,linear:true});
    const display=await call('render.pixels',{points});
    check('normalized endpoints and texel centers are addressable',display.colors.length===points.length);
    if(nativeExtensions)check('sample the containing texel, including the last endpoint',
      display.pixels.every(({x,y},i)=>x===Math.min(160,Math.floor(points[i][0]*161))&&y===Math.min(96,Math.floor(points[i][1]*97))),display.pixels);
    await call('scene.update',{id:c.hash,params:{renderer:'Path tracer'}});
    await call('render.export',{kind:'image',download:false});
    const linear=await call('render.pixels',{points,linear:true});
    check('linear readback preserves the radiance sample count',linear.samples===3&&
      linear.colors.every(rgba=>rgba.length===4&&rgba.every(Number.isFinite)&&rgba[3]===3),linear);
    const single=await call('render.pixels',{points:[points[1]],linear:true});
    check('a single pixel matches the same subregion of the camera buffer',
      closeVector(single.colors[0],linear.colors[1],0),single);
  });

  add('creation/instance-file','primitives',async()=>{
    const part=await create('cube','Original');
    const {hash}=await create('instance','Placed',{params:{object:part.hash}});
    const before=await object(hash);
    for(const file of ['part.txt','bad.txt?name=part.hash','bad\0name.hash']){
      const createError=await rejected('scene.create',{type:'instance',params:{file}});
      const updateError=await rejected('scene.update',{id:hash,name:'Must not change',params:{file}});
      check('Invalid Instance sources fail at admission',createError.code==='INVALID_ARGUMENT'&&
        updateError.code==='INVALID_ARGUMENT',{file,create:createError.code,update:updateError.code});
    }
    const after=await object(hash);
    check('A failed file preflight leaves names and source bindings untouched',after.name===before.name&&
      after.params.object===part.hash&&!after.params.file&&(await inspect()).objects.length===2,after);
    await history('undo');
    check('The first Undo still removes the placed Instance',(await inspect()).objects.length===1);
  });

  add('creation/hardware-warning','primitives',async()=>{
    const type='DIN 7985',params={type,size:'M3',length:20};
    await rejected('scene.create',{type:'bolt',params});
    const {hash}=await create('bolt','Imported screw',{params:{...params,type:'DIN 7991'}});
    const binary=async()=>atob((await call('scene.export',{includeData:true})).base64.replace(/-/g,'+').replace(/_/g,'/'));
    // Same UTF-8 byte count. Change the authored label in a real HASH without changing record sizes.
    const saved=await binary();
    check('HASH stores the original hardware type',saved.includes('DIN 7991'));
    await call('scene.new');
    await call('scene.open',{name:'unlisted-bolt.hash',base64:btoa(saved.replaceAll('DIN 7991',type))});
    const warned=async(length=20)=>{
      const row=await object(hash),w=row?.hardwareWarning;
      check('Unknown label survives and identifies the rendered family',row?.params?.type===type&&
        !row.buildError&&row.mesh?.triangles>0&&w?.unrecognizedType===type&&w.effectiveType==='DIN 912'&&
        w.effectiveSize==='M3'&&w.effectiveLength===length,row);
    };
    await warned();
    await rejected('scene.update',{id:hash,params:{type}});
    await warned();
    await call('scene.update',{id:hash,params:{length:25}});
    await warned(25);
    const again=await binary();
    check('HASH stores only authored hardware data',again.includes(type)&&!again.includes('hardwareWarning'));
    await call('scene.new');
    await call('scene.open',{name:'unlisted-bolt-saved.hash',base64:btoa(again)});
    await warned(25);
    const corrected=async()=>{
      const row=await object(hash);
      check('An explicit valid choice clears the diagnostic',row?.params?.type==='DIN 7985 H'&&
        !Object.hasOwn(row,'hardwareWarning')&&row.mesh?.triangles>0,row);
    };
    await call('scene.update',{id:hash,params:{type:'DIN 7985 H'}});
    await corrected();
    await history('undo');await warned(25);
    await history('redo');await corrected();
  });

  if(!nativeExtensions||managedPrograms)add('creation/bolt-render','primitives',async()=>{
    await create('render','Camera',{params:{renderer:'Viewport','resolution x':480,'resolution y':288,samples:1}});
    const bolt=await create('bolt','Library bolt',{params:{type:'DIN 912',size:'M8',length:40}});
    const block=await create('cube','Adjacent block',{params:{'size x':15,'size y':10,'size z':9}});
    await call('transform.set',{ids:[block.hash],axis:0,value:-30,channel:'position',coordinates:'world'});
    const frames=[],points=Array.from({length:96*56},(_,i)=>[(i%96+.5)/96,(Math.floor(i/96)+.5)/56]);
    for(const type of [null,'DIN 7985 H','undo','redo','DIN 912','DIN 7985 H','DIN 912']){
      if(type==='undo'||type==='redo')await history(type);
      else if(type)await call('scene.update',{id:bolt.hash,params:{type,size:'M8',length:40}});
      await call('render.export',{kind:'image',download:false});
      const {colors}=await call('render.pixels',{points});
      check('Viewport produced every requested pixel',colors.length===points.length);
      const data=stringify(colors);
      if(frames.length===1)check('different heads change pixels',frames[0]!==data);
      if(frames.length>1)check('replacement preserves all pixels for '+type,data===frames[frames.length%2]);
      frames.push(data);
    }
  });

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

  add('history/transaction-size','history',async()=>{
    const a=await create('group','A'),b=await create('group','A');
    const update=(id,name)=>({name:'scene.update',args:{id,name}});
    const commands=Array.from({length:503},(_,i)=>update(a.hash,'Name '+i));
    const receipt=await call('api.batch',{commands,atomic:true});
    check('one transaction may contain more edits than the entire history depth',
      receipt.ok&&receipt.completed===commands.length&&receipt.results.every(({result},i)=>result.name===commands[i].args.name));
    await history('undo');
    check('Undo restores both distinct owners',(await object(a.hash)).name==='A'&&(await object(b.hash)).name==='A');
    const failed=await call('api.batch',{commands:[update(a.hash,'Tmp'),update('Missing','Invalid')],atomic:true});
    check('rollback restores all previous writes',failed.rolledBack&&(await object(a.hash)).name==='A');
    await history('redo');
    await roundtrip();
    check('cancel keeps Redo and HASH keeps its exact result',(await object(a.hash)).name==='Name 502'&&(await object(b.hash)).name==='A');
  });

  add('history/visibility','history',async()=>{
    const hardware=!nativeExtensions||managedPrograms;
    if(hardware)await create('render','Camera',{params:{renderer:'Viewport','resolution x':200,'resolution y':128,samples:1}});
    const group=await create('group'),child=await create('cube','Box',{parent:group.hash});
    const sample=async()=>{
      await call('render.export',{kind:'image',download:false});
      return stringify((await call('render.pixels',{points:[[.5,.5],[.45,.45],[.6,.6]]})).colors);
    };
    if(hardware)await call('view.set',{index:0,focus:child.hash,single:true});
    const shown=hardware&&await sample();
    for(const owner of [group,child])for(const field of ['visible','enabled']){
      await call('scene.update',{id:owner.hash,[field]:false});
      const current=await object(child.hash);
      check('hidden branch keeps independent authored flags',!current.mesh.visible&&(owner===child||current.visible&&current.enabled));
      if(hardware)check('hidden branch leaves the rendered view',await sample()!==shown);
      await history('undo');
      check('Undo restores branch visibility',(await object(child.hash)).mesh.visible);
      if(hardware)check('Undo restores pixels',await sample()===shown);
    }
  });

  add('history/camera-properties','history',async()=>{
    const a=await create('render','First'),b=await create('render','Second');
    await call('scene.update',{id:b.hash,enabled:true});
    const before=await snapshot();
    await call('scene.update',{id:a.hash,name:'Active',visible:false,enabled:true});
    const after=await snapshot();
    check('one enabled camera',(await object(a.hash)).enabled&&!(await object(b.hash)).enabled);
    await history('undo');
    check('camera peers undo together',stringify(await snapshot())===stringify(before));
    await history('redo');
    check('camera peers redo together',stringify(await snapshot())===stringify(after));
  });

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

  add('mesh/local-origin','mesh',async()=>{
    const read=(id,options={})=>call('mesh.inspect',{id,...options});
    const source=await create('spline','Off-axis profile');
    const x=860.123456789,y=400.234567891;
    const data=chain([[x,y,0],[x+.5,y,0],[x+.5,y+.25,0],[x,y+.25,0]]);
    const loop=data.sequences[0],edge='s'+data.next++;
    loop.closed=true;loop.segments.push(edge);
    data.segments[edge]={id:edge,a:'v5',b:'v2',sequence:loop.id,ha:[0,0,0],hb:[0,0,0]};
    const replace=()=>call('spline.replace',{id:source.hash,data});
    await replace();
    const {hash:id}=await create('spline_patch','Local coordinates',{inputs:[source.hash],params:{'auto lod':false}});
    const map=(m,p)=>[0,1,2].map(i=>p.reduce((s,v,j)=>s+v*m[i+j*m.length/4],m[i+m.length*3/4]));
    const checkShape=async(stage,expected)=>{
      const {worldMatrix}=await object(id),m=await read(id,{topology:true});
      check(stage+' keeps a regular quad',m.triangleCount===2&&!m.topology.degenerate.length,m);
      const points=m.vertices.map(v=>map(worldMatrix,v.position.map((n,k)=>n+m.localOrigin[k])));
      check(stage+' adds the origin once before the pose',expected.every(p=>points.some(q=>closeVector(q,p,1e-5))),{points,expected});
      const bytes=decode64((await call('scene.export',{format:'stl',includeData:true})).base64);
      const stl=new DataView(bytes.buffer,bytes.byteOffset,bytes.byteLength),xs=[];
      for(let t=0;t<stl.getUint32(80,true);t++)for(let v=0;v<3;v++)xs.push(stl.getFloat32(96+50*t+12*v,true));
      check(stage+' exports the same world X in STL',xs.length===6&&expected.every(p=>xs.some(q=>closeNumber(q,p[0],.0002))),xs);
      return m;
    };
    const verify=async stage=>{
      const s=await object(source.hash),expected=Object.values(data.vertices).map(p=>map(s.worldMatrix,p));
      const center=map(s.matrix,[data.vertices.v2[0]+.25,y+.125,0]);
      const m=await checkShape(stage,expected);
      check(stage+' preserves the Float64 origin in mm',closeVector(m.localOrigin,center,1e-9),{origin:m.localOrigin,center});
      m.localOrigin[0]=0;
      const subset=await read(id,{vertices:[0,0],faces:[]});
      check(stage+' returns independent origin and unchanged raw rows on a subset',
        closeVector(subset.localOrigin,center,1e-9)&&subset.vertices.every(v=>closeVector(v.position,m.vertices[0].position,0)),subset);
      return expected;
    };
    await verify('Original');
    for(const p of Object.values(data.vertices))p[0]+=.012345678;
    await replace();
    const expected=await verify('Edited');
    await rejected('mesh.replace',{id,...TETRA});
    const {hash:copy}=await create('instance','Placed profile',{params:{object:id}});
    const copyRows=await read(copy,{vertices:[]}),base=await read(id,{faces:[]});
    check('Instance reads the source origin for an empty subset',closeVector(copyRows.localOrigin,base.localOrigin,0),copyRows);
    await call('scene.delete',{ids:[copy]});
    await call('scene.convert',{id});
    const baked=await checkShape('Baked',expected);
    check('Baking moves the origin into the owner frame',closeVector(baked.localOrigin,[0,0,0],0),baked.localOrigin);
    await history('undo');await verify('Undo bake');
    await history('redo');await checkShape('Redo bake',expected);
    await call('mesh.replace',{id,vertices:baked.vertices.flatMap(v=>v.position),indices:baked.faces.flatMap(f=>f.vertices)});
    await checkShape('Explicit replacement',expected);
    await roundtrip();await checkShape('Reopened',expected);
  });

  add('mesh/import/concave','mesh',async()=>{
    const ring=[[0,0],[60,0],[60,10],[10,10],[10,50],[60,50],[60,60],[0,60]];
    const points=ring.map(([x,y])=>x+' '+y+' 0').join('\n')+'\n';
    const obj=points.trim().split('\n').map(p=>'v '+p+'\n').join('')+'vn 0 0 -1\nf -8//1 -7//1 -6//1 -5//1 -4//1 -3//1 -2//1 -1//1\n';
    const ply='ply\nformat ascii 1.0\ncomment '+'x'.repeat(1048576)+'\nelement vertex 8\nproperty float x\nproperty float y\nproperty float z\nelement face 1\nproperty list uchar int vertex_indices\nend_header\n'+points+'8 0 1 2 3 4 5 6 7\n';
    const vtk='# vtk DataFile Version 5.1\nU profile\nASCII\nDATASET POLYDATA\nPOINTS 8 float\n'+points+'POLYGONS 2 8\nOFFSETS vtktypeint64\n0 8\nCONNECTIVITY vtktypeint64\n0 1 2 3 4 5 6 7\n';
    let first;
    for(const [ext,data] of Object.entries({obj,ply,vtk})){
      await call('scene.open',{name:'profile.'+ext,base64:btoa(data)});
      const owner=(await inspect()).objects[0];
      const info=await call('mesh.inspect',{id:owner.hash,vertices:[0,1,2,3,4,5,6,7],faces:[0,1,2,3,4,5]});
      const indices=info.faces.map(f=>f.vertices);
      const area=indices.reduce((sum,face)=>{
        const [a,b,c]=face.map(i=>info.vertices[i].position);
        return sum+Math.abs((b[0]-a[0])*(c[1]-a[1])-(b[1]-a[1])*(c[0]-a[0]))/2;
      },0);
      first??=indices;
      check(ext+' keeps the opening and corner order',triangles(info)===6&&Math.abs(area-1600)<.002&&stringify(first)===stringify(indices),{area,indices});
    }
    const before=(await inspect()).objects[0].hash;
    let failed=false;
    try{await call('scene.open',{name:'invalid.obj',base64:btoa(obj+'f 1 3 999\n')},'rejection');}catch{failed=true;}
    check('an invalid later face leaves the current scene intact',failed&&(await inspect()).objects[0].hash===before);
  });

  for(const storage of ['auto','texture']){
    add('mesh/winding/'+storage,'mesh',async()=>{
      for(const angle of [30,90,160]){
        const r=angle*Math.PI/180,vertices=[-100,0,0,100,0,0,-100,100,0,100,-100*Math.cos(r),100*Math.sin(r)];
        let baseline;
        for(const reversed of [false,true]){
          const indices=[0,1,2,...(reversed?[0,1,3]:[1,0,3])];
          const id=await mesh({vertices,indices},'Fold',{storage,creaseAngle:44});
          const info=await call('mesh.inspect',{id,vertices:[1,0,1],faces:[1],topology:true}),t=info.topology;
          check('authored indices and ordered subsets survive shading splits',info.vertices.map(v=>v.id).join()==='1,0,1'&&info.faces[0].vertices.join()===indices.slice(3).join(),info);
          check('dihedral ignores reversed winding and still warns',t.orientationWarnings===+reversed&&Math.abs(t.maxAngle-angle)<1e-4&&t.creases.length===+(angle>44),t);
          const preview=await call('mesh.inspect',{id,vertices:[],topology:true,angle:180});
          check('override only changes requested report',!preview.vertices.length&&!preview.faces.length&&!preview.topology.creases.length,preview);
          const report=await call('diagnostics.normals',{id,corners:[0,reversed?3:4]});
          const normals=report.cornerSamples||report.samples.map(v=>v.normal);
          const dot=(a,b)=>a.reduce((s,v,i)=>s+v*b[i],0);
          if(!reversed)baseline=normals;
          else check('smooth fans preserve signed normals for two-sided shading',dot(normals[0],baseline[0])>.9999&&dot(normals[1],baseline[1])<-.9999,report);
          check('only shallow folds are smoothed',(Math.abs(dot(...normals))>.9999)===(angle<44),normals);
        }
      }
    });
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

  function programProbe(target){
    const wait=async(read,ready)=>{
      const end=performance.now()+5000;
      let result;
      do{
        result=await read();
        if(ready(result))return result;
        await new Promise(resolve=>setTimeout(resolve,10));
      }while(performance.now()<end);
      throw Error('Program event timeout '+stringify(result));
    };
    const status=()=>call('programs.status',target);
    const running=()=>wait(status,v=>v?.state==='running');
    const invoke=async (method,...args)=>{
      const {jobId}=await call('programs.invoke',{...target,method,args});
      const job=await wait(()=>call('programs.job',{jobId}),v=>!['queued','running'].includes(v.state));
      check('program export completed',job.state==='completed',job);
      return job.result;
    };
    return {status,running,invoke};
  }

  if(managedPrograms)for(const context of ['main','worker:events'])add('programs/events/'+context,'programs',async()=>{
    const owner=(await create('cube','Controller')).hash,source='1'.repeat(32),id='2'.repeat(32);
    const target={owner,id}, before=await call('authorData.get',{owner});
    const text=[
      'export function activate(ctx){',
      ' const events={changes:[],history:[],saves:0};',
      context==='main'?' ctx.control.register(()=>{},{id:"hud".repeat(50),mode:"overlay",anchor:"center",width:120,height:100});':'',
      ' ctx.subscribe({events:["transform"],objects:[ctx.owner]},e=>events.changes.push(e.poses[ctx.owner].pos[0]));',
      ' ctx.lifecycle.onHistory(e=>events.history.push([e.action,e.poses[ctx.owner].pos[0]]));',
      ' return {onBeforeSave(){events.saves++},exports:{events:()=>events,async move(){',
      '   await ctx.call("transform.apply",{ids:[ctx.owner],position:[42,0,0],coordinates:"world"});',
      '   return (await ctx.call("scene.inspect")).objects.find(n=>n.hash===ctx.owner).worldMatrix.slice(12,15);',
      ' }}};',
      '}'
    ].join('\n');
    await call('authorData.replace',{owner,expected:{epoch:before.epoch,revision:before.data.revision},records:[
      {id:source,revision:0,name:'Event source',kind:'source',refs:[],payload:{language:'javascript',text}},
      {id,revision:0,name:'Event program',kind:'opaque',refs:[{kind:'record',owner,id:source}],
        payload:{format:'frame.scene-control',version:1,data:{source:0,context,start:'ready'}}}
    ]});
    const {status,running,invoke}=programProbe(target);
    const events=()=>invoke('events');
    const first=await running();
    if(context==='main'){
      const id='hud'.repeat(50),x=12.345678901234567,title='Panel '.repeat(70),background=' '.repeat(70)+'#123456';
      const surface=await call('programs.surfaces',{action:'update',id,x,title,background,zIndex:123456});
      check('the registered overlay keeps full-precision positions and authored strings',
        surface.id===id&&surface.x===x&&surface.title===title&&surface.background===background&&surface.zIndex===123456,surface);
      const panel=await call('programs.panel',{id,width:null,x:null,zIndex:-87654});
      check('the panel and surface commands share size and stacking rules',
        panel.width==='auto'&&panel.x===null&&panel.zIndex===-87654,panel);
      for(const patch of [{background:'red;display:none'},{zIndex:3.5}]){
        let rejected=false;
        try{await call('programs.surfaces',{action:'update',id,title:'changed',...patch});}catch{rejected=true;}
        check('invalid patch is rejected before any surface change',rejected&&(await call('programs.panel',{id})).title===title,patch);
      }
    }
    const moved=await invoke('move');
    check('the program can edit and read the document',closeVector(moved,[42,0,0],1e-5),moved);
    await history('undo');await history('redo');
    check('history preserves the running activation',(await status()).generation===first.generation);
    const received=await events();
    check('program sees the changed pose once',closeVector(received.changes,[42],1e-5),received);
    check('program sees both final history poses in order',received.history.length===2&&
      received.history.map(h=>h[0]).join()==='undo,redo'&&closeVector(received.history.map(h=>h[1]),[0,42],1e-5),received);
    const saved=await call('scene.export',{includeData:true});
    check('before-save ran once',(await events()).saves===1);
    await call('scene.new');
    await call('scene.open',{name:'controller.hash',base64:saved.base64});
    await running();
    const restored=await events();
    check('reopen starts a fresh activation',!restored.saves&&!restored.history.length,restored);
  });

  if(managedPrograms)add('programs/control-gesture','programs',async()=>{
    const owner=(await create('cube','Joint')).hash,source='a'.repeat(32),id='b'.repeat(32),paths=[],sweeps=[];
    const path=n=>chain([[0,0,0],[0,10,0],[n,10,0]]);
    for(let i=0;i<2;i++){
      const inputs=[];
      for(const data of [chain([[0,0,0],[2,0,0]]),path(10+i)]){
        const {hash}=await create('spline','Profile or path');
        await call('spline.replace',{id:hash,data});
        inputs.push(hash);
      }
      paths.push(inputs[1]);
      sweeps.push((await create('sweep','Cable',{inputs})).hash);
    }
    const door=(await create('cube','Door')).hash;
    function activate(ctx){
      let range,queued;
      ctx.control.register(({document,root})=>{
        range=document.createElement('input');
        range.type='range';
        root.append(range);
      },{mode:'overlay',id:'slider',width:180,height:64});
      return {exports:{
        ready:()=>!!range,
        async drag(steps){
          const fire=type=>range.dispatchEvent(new range.ownerDocument.defaultView.Event(type,{bubbles:true}));
          fire('pointerdown');
          const out=[];
          for(const {value,commands,live} of steps){
            range.value=String(value);
            range.oninput=()=>{
              queued=(async()=>{
                const reply=commands?await ctx.call('api.batch',{atomic:true,commands}):null;
                if(live)await ctx.call('transform.setLiveBatch',live);
                return reply;
              })();
            };
            fire('input');
            const reply=await queued;
            out.push([reply?.completed??0,reply?.failedIndex??null]);
          }
          fire('pointerup');fire('change');
          return out;
        }
      }};
    }
    const before=await call('authorData.get',{owner});
    await call('authorData.replace',{owner,expected:{epoch:before.epoch,revision:before.data.revision},records:[
      {id:source,revision:0,name:'Cable controller',kind:'source',refs:[],payload:{language:'javascript',text:'export '+activate}},
      {id,revision:0,name:'Axis',kind:'opaque',refs:[{kind:'record',owner,id:source}],
        payload:{format:'frame.scene-control',version:1,data:{source:0,context:'main',start:'ready'}}}
    ]});
    const {running,invoke}=programProbe({owner,id});
    await running();
    const deadline=performance.now()+6000;
    while(!await invoke('ready')) {
      if(performance.now()>deadline)throw Error('Control range did not mount');
      await new Promise(r=>setTimeout(r,25));
    }
    await history('clear');
    const step=value=>({value,commands:[
      {name:'transform.apply',args:{ids:[owner],coordinates:'world',position:[value,0,0]}},
      ...paths.map((id,i)=>{
        const data=path(10+i+value);
        data.segments.s6.hb=[-value/5,0,0];
        return {name:'spline.replace',args:{id,data}};
      })
    ]});
    const checkPose=async(value,undo,redo)=>{
      const h=await history('status');
      check('Each slider drag is one history entry',h.undoDepth===undo&&h.redoDepth===redo,h);
      const joint=await object(owner);
      check('The joint replays with the cables',closeNumber(joint.worldMatrix[12],value,1e-7),joint.worldMatrix);
      for(const [i,id] of paths.entries()){
        const {data}=await call('spline.inspect',{id});
        const sweep=await object(sweeps[i]);
        check('Cage, handle and evaluated Sweep agree',closeNumber(data.vertices.v4[0],10+i+value,1e-6)&&
          closeNumber(data.segments.s6.hb[0],-value/5,1e-6)&&sweep.mesh?.triangles>0&&!sweep.buildError&&
          closeNumber(sweep.bounds.max[0],10+i+value,1e-4),[data,sweep.bounds]);
      }
    };
    const first=await invoke('drag',[2,4,6,8].map(step));
    check('Every live edit completes',first.length===4&&first.every(([n])=>n===3),first);
    await checkPose(8,1,0);
    await invoke('drag',[11,13].map(step));
    await checkPose(13,2,0);
    for(const [action,v,u,r] of [['undo',8,1,1],['undo',0,0,2],['redo',8,1,1],['redo',13,2,0]]){
      await history(action);
      await checkPose(v,u,r);
    }
    const broken=step(23);
    broken.commands[2].args.data.segments.s6.a='missing';
    const rejected=await invoke('drag',[step(20),broken,step(24)]);
    check('Atomic failure within a drag does not leave partial paths',rejected[1][1]===2,rejected);
    await checkPose(24,3,0);
    await history('undo');await checkPose(13,2,1);

    await history('clear');
    await invoke('drag',[step(14),step(25)]);
    await checkPose(25,1,0);
    const short=(await history('status')).historyBytes;
    await history('undo');await checkPose(13,0,1);
    await history('clear');
    await invoke('drag',Array.from({length:12},(_,i)=>step(14+i)));
    await checkPose(25,1,0);
    const many=(await history('status')).historyBytes;
    check('A continuous drag retains only its two endpoints',short>0&&many===short,{short,many});
    await history('undo');await checkPose(13,0,1);
    await history('redo');await checkPose(25,1,0);

    const live=value=>({coordinates:'local',items:[{id:door,matrix:[1,0,0,0,0,1,0,0,0,0,1,0,value,0,0,1]}]});
    const checkDoor=async(x,u,r)=>{
      const h=await history('status'),m=(await object(door)).worldMatrix;
      check('Live poses follow the range across Undo and Redo',h.undoDepth===u&&h.redoDepth===r&&
        closeNumber(m[12],x,1e-9),[m,h]);
    };
    const slide=xs=>invoke('drag',xs.map(value=>({value,live:live(value)})));
    await history('clear');
    await call('transform.setLiveBatch',live(2));await checkDoor(2,0,0);
    await slide([3,4,5,6]);await checkDoor(6,1,0);
    await slide([8,10]);await checkDoor(10,2,0);
    await history('undo');await checkDoor(6,1,1);
    await slide([8,11,6]);await checkDoor(6,1,1);
    await history('redo');await checkDoor(10,2,0);
    await history('undo');await checkDoor(6,1,1);
    await history('undo');await checkDoor(2,0,2);
    await history('redo');await checkDoor(6,1,1);
    await history('redo');await checkDoor(10,2,0);
    await slide([9,8,10]);await checkDoor(10,2,0);
    const slideTogether=rows=>invoke('drag',rows.map(([value,joint,reverse])=>{
      const items=value===null?[]:live(value).items;
      if(joint!==null)items.push({...live(joint).items[0],id:owner});
      if(reverse)items.reverse();
      return {value:value??joint,live:{coordinates:'local',items}};
    }));
    const checkPair=async(d,j,u,r)=>{
      await checkDoor(d,u,r);
      const pose=(await object(owner)).worldMatrix;
      check('Each follower preserves its first and last local frame',closeNumber(pose[12],j,1e-9),pose);
    };
    await history('clear');
    await slideTogether([[13,26],[23,31]]);
    const pairBytes=(await history('status')).historyBytes;
    await history('undo');await checkPair(10,25,0,1);
    await history('clear');
    await slideTogether([[11,null],[12,null],[13,26],[14,27,true],[10,28],[null,30],[20,null],[23,31,true]]);
    await checkPair(23,31,1,0);
    const varyingBytes=(await history('status')).historyBytes;
    check('A changing set of followers retains one pair of poses per owner',pairBytes>0&&varyingBytes===pairBytes,{pairBytes,varyingBytes});
    await history('undo');await checkPair(10,25,0,1);
    await history('redo');await checkPair(23,31,1,0);
    await history('undo');await checkPair(10,25,0,1);
    await slideTogether([[12,null],[13,26,true],[10,null],[null,25]]);
    await checkPair(10,25,0,1);
    await history('redo');await checkPair(23,31,1,0);
    await history('undo');await checkPair(10,25,0,1);
    await history('clear');
    await invoke('drag',[26,27,28].map(value=>({...step(value),live:live(value+1)})));
    await checkDoor(29,1,0);await checkPose(28,1,0);
    await history('undo');await checkDoor(10,0,1);await checkPose(25,0,1);
    await history('redo');await checkDoor(29,1,0);await checkPose(28,1,0);
  });

  add('mesh/winding/batch','mesh',async()=>{
    const vertices=[12,0,0, 0,10,0, 0,0,10],id=await mesh({vertices,indices:[1,2,0]},'Reference');
    await call('api.batch',{commands:[
      {name:'mesh.inspect',args:{id,vertices:[0,1,0],faces:[0],topology:true},as:'before'},
      {name:'mesh.replace',args:{id,vertices:vertices.map(v=>2*v),indices:[0,1,2]}},
      {name:'mesh.replace',args:{id:{$ref:'before.id'},vertices:[{$ref:'before.vertices.2.position.0'},0,0,
        0,{$ref:'before.vertices.1.position.1'},0, 0,0,{$ref:'before.topology.edges'}],indices:{$ref:'before.faces.0.vertices'}}}
    ]});
    const result=await call('mesh.inspect',{id});
    check('typed rows hold scalars and whole arrays across a later replacement',
      result.vertices.flatMap(v=>v.position).join()==='12,0,0,0,10,0,0,0,3'&&result.faces[0].vertices.join()==='1,2,0',result);
  });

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

  add('replicas/instance-inspection-coincident','replicas',async()=>{
    const source=await mesh({vertices:[0,0,0,10,0,0,0,10,0,0,0,0,12,0,1,0,12,1],indices:[0,1,2,3,4,5]},'Separate islands');
    const copy=await create('instance','Coincident rows',{params:{object:source}});
    for(const id of [source,copy.hash]){
      const info=await object(id), rows=await call('mesh.inspect',{id,vertices:[0,3],faces:[0,1]});
      check('Authored coincident rows keep both vertex IDs on the source and its copy',
        info.mesh?.vertices===6&&rows.vertexCount===6&&closeVector(rows.vertices[0].position,rows.vertices[1].position)&&
        rows.faces[0].vertices[0]===0&&rows.faces[1].vertices[0]===3,{mesh:info.mesh,rows});
    }
    for(const geometry of [false,true]){
      const data=await call('diagnostics.mesh',{id:source,geometry});
      check('Summary and full readback use the same six authored vertices',data.vertices===6,data);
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
  add('uv/disconnected-surfaces','uv',async()=>{
    const id=await mesh({vertices:[0,0,0, 1,0,0, 0,0,1, 0,5,0, 1,5,0, 0,5,1],indices:[0,1,2,3,4,5]},'Stacked triangles');
    const planar=await call('uv.unwrap',{id,method:'planar',axis:'y',padding:0}),view=await call('uv.inspect',{id});
    check('Coincident projected corners join islands despite disconnected 3D surfaces',
      planar.triangleCount===2&&planar.islandCount===1&&planar.uvArea===1&&planar.flippedCount===2&&
      view.islandCount===planar.islandCount&&view.uvArea===planar.uvArea,{planar,view});
    const atlas=await call('uv.unwrap',{id,method:'atlas'}),packed=await call('uv.inspect',{id});
    check('Separated charts restore two UV islands',atlas.islandCount===2&&packed.islandCount===2&&
      atlas.uvArea===packed.uvArea&&packed.uvArea>0,{atlas,packed});
    await history('undo');
    check('Undo restores the projected overlap',(await call('uv.inspect',{id})).islandCount===1);
    await history('redo');
    check('Redo separates the charts again',(await call('uv.inspect',{id})).islandCount===2);
  });
  add('uv/pole-and-wrap','uv',async()=>{
    const id=await mesh({vertices:[-1,-1.5,-2, 1,-1.5,-2, 1,-1.5,2, -1,-1.5,2, 1,1.5,2],
      indices:[0,1,2, 3,2,4]},'Polar and crossing faces');
    for(const method of ['cylindrical','spherical']){
      await call('uv.unwrap',{id,method,axis:'y'});
      const info=await call('uv.inspect',{id,includeTriangles:true});
      const [a,b,c,d,e,f]=info.triangles.flatMap(t=>t.uv.map(p=>p[0]));
      check(method+' preserves a directed half-turn at the pole',a>b&&b>c&&closeNumber(a-c,.5,2e-7),info);
      check(method+' unwraps a true 1-to-0 crossing',d<1&&e>1&&e===f&&e-d<.15,info);
    }
  });
  add('uv/template','uv',async()=>{
    const id=await mesh(),width=33013,height=9;
    await call('uv.set',{id,triangles:Array(4).fill([-0.5,0.5,1.5,0.5,0.5,1.5]).flat()});
    const out=await call('uv.renderTemplate',{id,width,height,lineWidth:1,background:'transparent',lineColor:'#ff0088'});
    check('UV template identifies the mesh, dimensions and faces',out.id===id&&out.width===width&&out.height===height&&out.elements===4);
    const png=decode64(out.base64),view=new DataView(png.buffer);
    check('UV template returns one complete PNG in both wire formats',out.mime==='image/png'&&out.bytes===png.length&&
      out.dataUrl==='data:image/png;base64,'+out.base64&&view.getUint32(0)===0x89504e47&&view.getUint32(4)===0x0d0a1a0a);
    check('PNG dimensions survive long UV strokes',view.getUint32(16)===width&&view.getUint32(20)===height);
  });
  add('uv/template-patch','uv',async()=>{
    const cube=await create('cube','UV cage');
    await call('scene.convert',{id:cube.hash});
    const id=cube.hash,read=()=>call('uv.inspect',{id,includeCells:true}),initial=await read();
    check('converted cube exposes six source cells',initial.domain==='patch'&&initial.cellCount===6&&
      initial.cells.every(c=>c.sides===4&&c.vertices.length===4&&c.edgeKey),initial);
    const x=0.123456789012345,uv=[[x,.125],[.375,.125],[.375,.375],[x,.375]],edgeKey=initial.cells[3].edgeKey;
    const set=await call('uv.set',{id,cells:[{edgeKey,uv}]}),one=await read();
    check('an edge key writes just its own UV loop',set.updated===1&&one.hasUV&&one.cells[3].uv[0][0]===x&&
      one.cells.every((c,i)=>i===3||c.uv===null)&&/^[0-9a-f]{32}$/.test(one.tagUid),one);
    const same=await call('uv.set',{id,cells:[{index:3,uv},{edgeKey,uv}]});
    check('equal Patch updates retain the revision and tag',same.revision===set.revision&&
      (await read()).tagUid===one.tagUid,{set,same});
    await rejected('uv.set',{id,cells:[{index:1,uv},{index:2,uv:uv.slice(1)}]});
    await rejected('uv.set',{id,cells:[{index:1,uv},{index:3,uv:[[1e40,0],...uv.slice(1)]}]});
    check('invalid final cell rejects the entire update',(await read()).cells[1].uv===null);
    await history('undo');
    check('an unchanged or rejected set adds no history',!(await read()).hasUV);
    await history('redo');
    const altered=[[x+.125,.125],...uv.slice(1)];
    const ordered=await call('uv.set',{id,cells:[{edgeKey,uv:altered},{index:3,uv}]});
    check('repeated Patch edits use request order in one revision',ordered.revision===set.revision+1&&
      (await read()).cells[3].uv[0][0]===x,ordered);
    await roundtrip();
    const restored=await read();
    check('HASH retains tag identity, sparse cells and Float64 UVs',restored.tagUid===one.tagUid&&
      restored.cells[3].uv[0][0]===x&&restored.cells[0].uv===null,restored);
    const grid=await call('uv.unwrap',{id,cells:[1],method:'grid',padding:.02});
    const two=await read();
    check('partial unwrap preserves other cells and holes',grid.cellCount===1&&two.cells[1].uv[0][0]===.02&&
      two.cells[3].uv[0][0]===x&&two.cells[0].uv===null,two);
    await call('uv.transform',{id,cells:[1],translate:[.125,0]});
    const edited=await read();
    check('UV transform targets only the requested source cell',closeNumber(edited.cells[1].uv[0][0],.02+.125,1e-14)&&edited.cells[3].uv[0][0]===x);
    await history('undo');
    check('one Undo restores patch UVs',(await read()).cells[1].uv[0][0]===.02);
    const template=await call('uv.renderTemplate',{id,width:96,height:64,labels:true,fillIslands:true});
    check('only authored patch UVs enter the PNG',template.elements===2&&decode64(template.base64).length===template.bytes);
    await call('uv.set',{id,remove:true});
    check('UV removal clears patch metadata',!(await read()).hasUV);
    await history('undo');
    check('patch UV removal is reversible',(await read()).tagUid===one.tagUid);
  });
  add('transform/affine-inverse-scale','transform',async()=>{
    const {hash:id}=await create('group','Scale'),set=matrix=>({items:[{id,matrix}]});
    const tiny=[1e-9,0,0,0,0,1e-9,0,0,0,0,1e-9,0,0,0,0,1];
    await call('transform.setLiveBatch',set(tiny));
    check('Small nonsingular frames survive a live update',(await object(id)).matrix[0]===1e-9);
    const invalid=tiny.slice();invalid[10]=0;
    await rejected('transform.setLiveBatch',set(invalid));
    check('Rejecting a singular update leaves the live frame intact',(await object(id)).matrix[8]===1e-9);
  });
  for(const storage of ['auto','texture'])add('uv/split-rows/'+storage,'uv',async()=>{
    const vertices=[0,0,0, 10,0,0, 10,10,0, 0,10,0, -10,10,0, -10,0,0];
    const indices=[0,1,2, 0,2,3, 0,3,4, 0,4,5];
    const id=await mesh({vertices,indices},'UV seams',{storage,creaseAngle:180});
    const morph=args=>call('morph.edit',{id,...args});
    if(storage==='auto'){
      await morph({action:'create'});
      for(const [name,d] of [['Lift',[0,.5,0]],['Slide',[.25,0,0]]]){
        await morph({action:'add',name,interpolation:'Linear'});
        await morph({action:'set',pose:name,deltas:[['0',d]],values:{[name]:0}});
      }
    }
    const coords=indices.flatMap((v,c)=>[v ? v*.125 : c ? .25 : 0,.5]);
    const shift=(faces,x,y)=>coords.map((v,k)=>v+(faces.includes(Math.floor(k/6))?(k%2?y:x):0));
    const checkRows=async(label,expected)=>{
      const m=await call('mesh.inspect',{id,vertices:[0,1,2,3,4,5],faces:[0,1,2,3]});
      const uv=(await call('uv.inspect',{id,includeTriangles:true})).triangles.flatMap(t=>t.uv.flat());
      check(label+' retains authored rows and exact face-varying UVs',m.vertexCount===6&&
        m.faces.flatMap(f=>f.vertices).join()===indices.join()&&m.vertices.every((v,i)=>v.id===i)&&
        uv.length===expected.length&&uv.every((v,i)=>v===expected[i]),{m,uv});
    };
    await call('uv.set',{id,triangles:coords});
    await checkRows('first seam',coords);
    const first=shift([1,2],.125,0);
    await call('uv.transform',{id,faces:[1,2],translate:[.125,0]});
    const second=first.map((v,i)=>v+(i>=12&&i<18&&i%2 ? .25 : 0));
    await call('uv.transform',{id,faces:[2],translate:[0,.25]});
    await checkRows('split of an existing alias',second);
    await history('undo');await checkRows('Undo',first);
    await history('redo');await checkRows('Redo',second);
    await roundtrip();await checkRows('HASH round trip',second);
    if(storage==='auto')for(const [values,point] of [[{Lift:100,Slide:0},[0,.5,0]],[{Lift:0,Slide:100},[.25,0,0]]]){
      await morph({action:'set',values});
      const m=await call('mesh.inspect',{id,vertices:[0]});
      check('both stored Morph poses address the original vertex',closeVector(m.vertices[0].position,point,.0001),m);
      await checkRows('Morph evaluation',second);
    }
  });
  add('uv/typed-columns','uv',async()=>{
    const geometry={vertices:[0,0,0,10,0,0,0,10,0],indices:[0,1,2]};
    const id=await mesh(geometry,'Typed UVs'),uv=[.1,0,.25,.5,1e-5,1];
    const inspect=async()=>(await call('uv.inspect',{id,includeTriangles:true})).triangles[0].uv.flat();
    const matches=async expected=>{
      const actual=await inspect();
      check('exact Float32 UVs on the original corners',actual.length===6&&actual.every((v,i)=>v===Math.fround(expected[i])),actual);
    };
    await call('mesh.replace',{id,...geometry,uv});
    await matches(uv);
    const edit=[.375,...uv.slice(1)];
    await call('uv.set',{id,triangles:edit});
    for(const bad of [edit.slice(1),[...edit,2],[...edit.slice(0,5),1e40]]){
      await rejected('mesh.replace',{id,...geometry,uv:bad});
      await rejected('uv.set',{id,triangles:bad});
    }
    await matches(edit);
    await history('undo');await matches(uv);
    await history('redo');await matches(edit);
  });
  add('uv/exact-explicit-corners','uv',async()=>{
    const id=await mesh(),corners=Array.from({length:4},(_,i)=>[i+0.125,0.25,i+0.75,0.25,i+0.125,0.875]).flat();
    await call('uv.set',{id,triangles:corners});const info=await call('uv.inspect',{id,includeTriangles:true});
    check('explicit UV inspection returns every corner',Array.isArray(info.triangles)&&info.triangles.length===4,info);
    const full=await call('uv.inspect',{id,includeTriangles:true,maxItems:100001});
    const part=await call('uv.inspect',{id,includeTriangles:true,maxItems:2});
    check('UV inspection only truncates when requested',full.triangles.length===4&&part.triangles.length===2);
    const actual=info.triangles.flatMap(t=>t.uv.flat());
    check('uv.set preserves every supplied Float32 corner',actual.length===corners.length&&actual.every((n,i)=>n===Math.fround(corners[i])),actual);
    const inspect=async()=> (await call('uv.inspect',{id,includeTriangles:true})).triangles.flatMap(t=>t.uv.flat());
    const same=(a,b)=>a.length===b.length&&a.every((v,i)=>v===b[i]);
    await call('uv.transform',{id,faces:[2,0,2],pivot:[0,0],scale:[2,1],flipV:true,translate:[.5,-.25]});
    const transformed=await inspect();
    check('UV face edits apply once, preserving the original unselected corners',
      transformed.every((value,i)=>value===([0,2].includes(Math.floor(i/6))?(i%2?-actual[i]-.25:2*actual[i]+.5):actual[i])),transformed);
    await history('undo');
    check('UV Undo restores every explicit corner',same(await inspect(),actual));
    await history('redo');
    check('UV Redo restores the edited subset',same(await inspect(),transformed));
    await call('uv.unwrap',{id,faces:[2,0,2],method:'grid',padding:.125});
    const projected=await inspect();
    check('Partial unwrap scatters in request order and preserves the other faces',
      same(projected.slice(0,6),[.5625,.0625,.9375,.0625,.75,.4375])&&
      same(projected.slice(12,18),[.0625,.5625,.4375,.5625,.25,.9375])&&
      same(projected.slice(6,12),transformed.slice(6,12))&&same(projected.slice(18),transformed.slice(18)),projected);
    await history('undo');
    check('Undo of partial unwrap restores the transform',same(await inspect(),transformed));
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

  add('physics/expanded-controls','physics',async()=>{
    const {hash:id}=await create('square','Physics controls');
    await call('scene.convert',{id});
    const read=()=>call('physics.inspect',{id}),groundY=-200000000.5;
    await call('physics.configure',{id,enabled:true,defaultMass:1e-12,gravity:[0,-250000,0],groundY,substeps:43});
    const verify=async()=>{
      const state=await read();
      check('small positive masses are dynamic',state.dynamicVertices>0&&state.dynamicVertices===state.vertexCount&&
        state.config.defaultMass===1e-12,state);
      check('large physics fields survive',state.config.substeps===43&&Math.abs(state.config.groundY-groundY)<1e-6&&
        state.config.gravity[1]===-250000,state.config);
    };
    await verify();
    await rejected('physics.configure',{id,defaultMass:Number.MIN_VALUE});
    await rejected('physics.configure',{id,groundY:1e200});
    await verify();await roundtrip();await verify();
    await call('physics.configure',{id,defaultMass:1,damping:0,gravity:[0,-100,0],substeps:1});
    const moved=await call('physics.step',{id,dt:.25});
    check('physics uses the requested duration',moved.step===1&&closeNumber(moved.maxDisplacement,6.25,1e-6),moved);
    await call('physics.reset',{id});
    await call('physics.configure',{id,defaultMass:0,substeps:0xffffffff});
    const idle=await call('physics.step',{id,steps:131073});
    check('a stable pinned state advances exactly',idle.step===131073&&idle.dynamicVertices===0&&idle.kineticEnergy===0,idle);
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
    await call('physics.configure',{id,defaultMass:2,damping:.85,gravity,substeps:43});
    const verify=async()=>{
      const state=await read();
      check('no implicit first-vertex pin',state.dynamicVertices===state.vertexCount&&state.dynamicVertices>0,state);
      check('high damping and mm/s² gravity survive',state.config.damping===.85&&state.config.substeps===43&&closeVector(state.config.gravity,gravity),state);
    };
    await verify();
    await rejected('physics.configure',{id,damping:1.1});
    await rejected('physics.configure',{id,substeps:0x100000000});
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

  for(const type of ['symmetry','cloner','boolean'])add('generator/input-frames/'+type,'generators',async()=>{
    const root=(await create('group','Base')).hash,parent=(await create('group','Holder',{parent:root})).hash;
    const a=(await create('cube','Operand',{parent:root})).hash,b=(await create('cube','Tool',{parent:a})).hash;
    for(const [id,value] of [[root,100],[parent,200],[a,20],[b,10]])
      await call('transform.set',{ids:[id],channel:'position',axis:0,value,coordinates:'object'});
    const before=await history('status'),owner=(await create(type,'Adopted',{parent,inputs:[a,b]})).hash;
    const verify=async wrapped=>{
      const rows=(await inspect()).objects.filter(o=>[owner,a,b].includes(o.hash));
      const get=id=>rows.find(o=>o.hash===id);
      check('explicit inputs keep world frames, including a nested child',
        get(a)?.parent===(wrapped?owner:root)&&get(b)?.parent===(wrapped?owner:a)&&
        closeNumber(get(a).worldMatrix[12],120,1e-8)&&closeNumber(get(b).worldMatrix[12],130,1e-8));
      if(wrapped){
        check('the owner starts at its parent origin and inputs retain argument order',
          get(owner)?.parent===parent&&closeNumber(get(owner).worldMatrix[12],300,1e-8)&&rows.indexOf(get(a))<rows.indexOf(get(b)));
      }else check('Undo removes just the new owner',!get(owner));
    };
    await verify(true);await history('undo');await verify(false);
    await rejected('scene.create',{type,parent:b,inputs:[a,b]});
    await rejected('scene.create',{type,parent,inputs:[a,a]});
    await verify(false);await history('redo');await verify(true);
    check('the entire adoption uses one history step',(await history('status')).undoDepth===before.undoDepth+1);
  });

  add('generator/partitioned-bores','generators',async()=>{
    const data=chain([]),bores=[[5,18],[18,5],[30,43],[43,30]];
    const link=(i,j)=>{
      const a='v'+i,b='v'+j,id='s'+data.next++,sequence='q'+data.next++;
      data.segments[id]={id,a,b,sequence,ha:[0,0,0],hb:[0,0,0]};
      data.sequences.push({id:sequence,first:a,segments:[id],closed:false});
    };
    data.sequences=[];
    for(const [x,y,side=6] of [[0,0,60],...bores]){
      const base=data.next;
      for(const z of [0,20])for(const [u,v] of [[0,0],[side,0],[side,side],[0,side]])
        data.vertices['v'+data.next++]=[x+u,y+v,z];
      for(let i=0;i<4;i++){
        const a=base+i,b=base+(i+1)%4;
        link(a,b);link(a+4,b+4);link(a,a+4);
      }
    }
    const {hash:id}=await create('spline','Plate cage');
    await call('spline.replace',{id,data});
    const patch=await create('spline_patch','Plate',{inputs:[id]});
    async function verify(stage){
      const m=await call('mesh.inspect',{id:patch.hash,topology:true}),t=m.topology;
      check(stage+' has no open or nonmanifold edges',!boundary(m)&&!nonmanifold(m)&&!t.degenerate.length);
      check(stage+' has Euler characteristic -6 and the net plate volume',
        t.uniqueVertices-t.edges+m.faces.length===-6&&closeNumber(Math.abs(t.signedVolume),69120,.05),t.signedVolume);
      const frame=(await object(id)).matrix;
      const plane=m.vertices.map(({position:v})=>[0,3].map(offset=>
        v.reduce((s,d,k)=>s+frame[offset+k]*(d-frame[9+k]),0)));
      const hits=(x,y)=>m.faces.some(f=>{
        const p=f.vertices.map(i=>plane[i]);
        const side=p.map(([u,v],i)=>(u-x)*(p[(i+1)%3][1]-y)-(v-y)*(p[(i+1)%3][0]-x));
        return side.every(d=>d>=0)||side.every(d=>d<=0);
      });
      check(stage+' leaves all four axial rays clear and hits the solid',!bores.some(([x,y])=>hits(x+3.17,y+2.75))&&hits(3,50),[...bores.map(([x,y])=>hits(x+3.17,y+2.75)),hits(3,50),frame,plane.slice(0,3)]);
    }
    await verify('Original');
    link(5,7);
    await call('spline.replace',{id,data});
    await verify('Partitioned');
    await history('undo');await verify('Undo');
    await history('redo');await verify('Redo');
    await roundtrip();await verify('Reopened');
  });

  for(const inset of [0,.25])add('generator/long-bevel/inset='+inset,'generators',async()=>{
    const profile=()=>({version:2,next:1,vertices:{},segments:{},sequences:[],freeHandles:{},approximation:{angle:10}});
    function loop(data,points,r=0){
      const q={id:'q'+data.next++,closed:true,segments:[]},h=r*4*(Math.SQRT2-1)/3;
      const keys=points.map(([x,y,z])=>{
        const key='v'+data.next++;
        data.vertices[key]=[x,y,z];
        return key;
      });
      q.first=keys[0];data.sequences.push(q);
      keys.forEach((a,i)=>{
        const id='s'+data.next++,b=keys[(i+1)%keys.length],u=points[i],v=points[(i+1)%keys.length];
        const arc=r&&u[0]!==v[0]&&u[1]!==v[1],t=p=>arc?[p[4]*h,-p[3]*h,0]:[0,0,0];
        data.segments[id]={id,a,b,sequence:q.id,ha:t(u),hb:t(v).map(x=>-x),approximation:{angle:7}};
        q.segments.push(id);
      });
    }
    const flat=profile(),tool=profile();
    const arc=(x,y,u,v,r)=>[x+r*u,y+r*v,0,-u,-v];
    const dirs=[[-1,0],[0,-1],[1,0],[0,1]];
    loop(flat,[[2,2],[956,2],[956,531],[2,531]].flatMap(([x,y],i)=>
      [0,1].map(j=>arc(x,y,...dirs[(i+j)%4],2))),2);
    const holes=inset?21:18;
    for(let i=0;i<holes;i++){
      const x=37+i%7*146,y=10+Math.floor(i/7)*242;
      loop(flat,dirs.map(([u,v])=>arc(x,y,u,v,2.75)),2.75);
    }
    const cut=inset?2.5:3;
    loop(tool,[[inset,0],[inset+cut,21],[-3,21],[-3,0]].map(([u,v])=>[-1,inset?533-u:u,inset?-v:v-21]));
    async function extrude(data,offset,ref){
      const {hash:id}=await create('spline','Profile');
      await call('spline.replace',{id,data});
      const input=ref?(await create('instance','Template',{params:{object:id}})).hash:id;
      const owner=await create('extrude','Solid',{inputs:[input],params:{offset}});
      if(offset===960&&owner.bounds.max[0]<0)await call('scene.update',{id:owner.hash,params:{offset:-offset}});
      return owner.hash;
    }
    const inputs=[await extrude(flat,21,true),await extrude(tool,960,false)];
    const start=performance.now();
    const {hash:id}=await create('boolean','Bevel',{inputs,params:{op:'subtract'}});
    const elapsed=performance.now()-start;
    check('Long-edge subtraction finishes within 5 s',elapsed<5000,elapsed);
    for(const stage of ['Built','Reopened']){
      if(stage==='Reopened')await roundtrip();
      const {topology:t,faces}=await call('mesh.inspect',{id,topology:true});
      const volume=(958*533-(4-Math.PI)*4-holes*Math.PI*2.75**2-958*(inset+cut/2))*21;
      check(stage+' closed plate retains holes and taper',!t.boundary.length&&!t.nonmanifold.length&&!t.degenerate.length&&
        t.uniqueVertices-t.edges+faces.length===2-2*holes&&Math.abs(t.signedVolume-volume)<120,
        [t.boundary.length,t.nonmanifold.length,t.degenerate.length,t.signedVolume,volume]);
    }
  });

  add('generator/sweep/atomic-paths','generators',async()=>{
    const paths=[],sweeps=[],path=n=>chain([[0,0,0],[0,10,0],[n,10,0]]);
    for(let i=0;i<2;i++){
      const inputs=[];
      for(const data of [chain([[0,0,0],[2,0,0]]),path(10+i)]){
        const {hash:id}=await create('spline','Input');
        await call('spline.replace',{id,data});
        inputs.push(id);
      }
      paths.push(inputs[1]);
      sweeps.push((await create('sweep','Harness',{inputs})).hash);
    }
    const command=(i,n)=>({name:'spline.replace',args:{id:paths[i],data:path(n)}});
    const verify=async(expected,depth,redo)=>{
      const state=await history('status');
      check('One history entry for the entire gesture',state.undoDepth===depth&&state.redoDepth===redo,state);
      for(let i=0;i<2;i++){
        const {data}=await call('spline.inspect',{id:paths[i]});
        const sheet=await object(sweeps[i]);
        check('Path and evaluated Sweep agree after the batch',data.vertices.v4[0]===expected[i]&&
          sheet.mesh?.triangles>0&&!sheet.buildError&&Math.abs(sheet.bounds.max[0]-expected[i])<1e-4,[expected[i],data.vertices,sheet.bounds]);
      }
    };
    await history('clear');
    const batch={atomic:true,commands:[command(0,14),command(1,18)]};
    const {results}=await call('api.batch',batch);
    check('Both path results keep their input identities',results.length===2&&results.every((r,i)=>r.result.hash===paths[i]),results);
    await verify([14,18],1,0);
    await history('undo');await verify([10,11],0,1);
    const bad=command(1,22);bad.args.data.segments.s5.a='missing';
    const failure=await call('api.batch',{atomic:true,commands:[command(0,19),bad]});
    check('An invalid second path rolls back the first',failure.rolledBack&&failure.failedIndex===1,failure);
    await verify([10,11],0,1);
    await history('redo');await verify([14,18],1,0);
    const copy=command(1,1);
    copy.args.data.vertices.v4[0]={$ref:'old.data.vertices.v4.0'};
    copy.args.data.segments.s5={$ref:'old.data.segments.s5'};
    await call('api.batch',{commands:[
      {name:'spline.inspect',args:{id:paths[0]},as:'old'},command(0,33),copy,
      {name:'spline.replace',args:{id:paths[0],data:{$ref:'old.data'}}}
    ]});
    for(const id of paths){
      const {data}=await call('spline.inspect',{id});
      check('A captured coordinate, segment and complete cage outlive replacement',data.vertices.v4[0]===14,data);
    }
  });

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
  add('fields/large-batch-and-snapshots','fields',async()=>{
    const count=137,tail=count-1,label='Field '+'x'.repeat(4097);
    const made=await call('api.batch',{commands:Array.from({length:count},(_,i)=>({
      name:'scene.create',args:{type:'group',name:'Group '+i}
    }))});
    const names=made.results.map(r=>({owner:r.result.hash,field:'name'}));
    const reads=[...names,...names],items=(await call('fields.readBatch',{reads})).items;
    check('all duplicate reads retain their order',items.length===reads.length&&
      items.every((f,i)=>f.value==='Group '+i%count));
    const writes=names.map((target,i)=>({...target,value:label+i,epoch:items[i].epoch,revision:items[i].revision}));
    await rejected('fields.write',{writes:[...writes.slice(0,-1),{...writes[tail],value:'bad\0text'}]});
    check('invalid tail keeps earlier rows unchanged',(await call('fields.read',names[0])).value==='Group 0');
    const {results}=await call('api.batch',{commands:[
      {name:'fields.readBatch',args:{reads},as:'old'},
      {name:'fields.write',args:{writes},as:'edited'},
      {name:'scene.update',args:{id:{$ref:'edited.0.owner'},name:{$ref:'old.items.273.value'}}},
      {name:'scene.update',args:{id:{$ref:'old.items.1.owner'},name:{$ref:'edited.136.value'}}}
    ]});
    check('late reads preserve the observed names and every write',results[0].result.items[0].value==='Group 0'&&
      results[1].result.length===count&&results[1].result.every((r,i)=>r.value===label+i));
    const updated=await call('fields.readBatch',{reads});
    check('references project old batch and root array rows',updated.items.every((f,i)=>{
      const j=i%count;
      return f.value===(j===0?'Group '+tail:label+(j===1?tail:j));
    }));
    for(let i=0;i<3;i++)await history('undo');
    const restored=await call('fields.readBatch',{reads:names});
    check('one field Undo restores the entire batch',restored.items.every((f,i)=>f.value==='Group '+i));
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
      ['ascii-4097','a'.repeat(4097)],
      ['cyr-4097','\u0416'.repeat(4097)],
      ['astral-2049','\u{1f600}'.repeat(2049)],
      ['ascii-4095-plus-astral','a'.repeat(4095)+'\u{1f600}'],
    ];
    const rejectedNames=[
      ['embedded-nul','a\0b'],
    ];
    const owner=(await create('cube','probe')).hash;
    check('name descriptor admits long names',!Object.hasOwn(await call('fields.read',{owner,field:'name'}),'maxLength'));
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

  const maskHex=bytes=>Array.from(bytes,b=>b.toString(16).padStart(2,'0')).join('');
  function patchMaskBytes(raw,uid){
    const records=new Map(),dv=new DataView(raw.buffer,raw.byteOffset,raw.byteLength);
    for(let pos=0;pos<raw.length;){
      const n=Number(dv.getBigUint64(pos+18,true)),key=BigInt('0x'+maskHex(raw.subarray(pos+2,pos+18)));
      records.set(key,{type:dv.getUint16(pos,true),data:raw.subarray(pos+26,pos+26+n)});
      pos+=26+n;
    }
    for(const [addr,row] of records)if(row.type===4&&row.data.length===16&&maskHex(row.data)===uid){
      const mask=records.get(addr^0xb8d7c9e881c4aa1855aa13e2d5352839n^0x9b3809c5b3567cbc61b7590eec26ecc2n);
      if(mask?.type===0)return mask.data;
    }
  }
  const materialGlb=async()=>{
    const {base64}=await call('scene.export',{format:'glb',includeData:true}),raw=decode64(base64);
    const size=new DataView(raw.buffer).getUint32(12,true);
    return {base64,raw,doc:JSON.parse(new TextDecoder().decode(raw.subarray(20,20+size)))};
  };
  const materialIndices=async(label,expected)=>{
    const {doc}=await materialGlb(),counts={};
    for(const node of doc.nodes)if(node.mesh!==undefined)for(const part of doc.meshes[node.mesh].primitives){
      const name=doc.materials?.[part.material]?.name;
      counts[name]=(counts[name]||0)+doc.accessors[part.indices].count;
    }
    check(label,doc.materials?.length===Object.keys(expected).length&&Object.keys(counts).length===Object.keys(expected).length&&
      Object.keys(expected).every(k=>counts[k]===expected[k]),{counts,materials:doc.materials?.map(m=>m.name)});
  };
  add('materials/mask-visible-cut','materials',async()=>{
    await call('view.set',{index:2,single:true,mode:'object',shading:'solid-isoparms'});
    const {hash:id}=await create('spline','Behind glass'), data=chain([[-50,4,0],[50,4,0]]);
    await call('spline.replace',{id,data});
    await call('view.set',{index:2,single:true,focus:id});
    const cover=await mesh({vertices:[-70,-70,10,70,-70,10,70,70,10,-70,70,10],indices:[0,1,2,0,2,3]});
    const make=async(name,opac)=>(await call('material.create',{name,params:{opac}})).uid;
    const glass=await make('Glass',65),paint=await make('Paint',0);
    const assign=(material,faces)=>call('material.assign',{id:cover,material,...faces?{faces}:{}});
    const cut=async(x,visibleOnly)=>{
      const {screen:[u,v]}=await call('view.project',{id,point:[x,4,0]});
      const result=await call('spline.lineCut',{id,line:[[u,v-22],[u,v+22]],segments:Object.keys(data.segments),visibleOnly,useSelection:false});
      if(result.changed)await history('undo');
      return result.changed;
    };
    const checkCut=async(label,left,right,visibleOnly=true)=>{
      await call('scene.select',{ids:[],mode:'object'});
      const result=[await cut(-28,visibleOnly),await cut(28,visibleOnly)];
      check(label,result[0]===left&&result[1]===right,result);
    };
    await checkCut('Default blocks both cuts',false,false);
    await assign(glass,[0]);await checkCut('Glass face permits only its cut',false,true);
    await call('material.remove',{id:cover});await assign(glass);await checkCut('Glass base permits both cuts',true,true);
    await assign(paint,[1]);await checkCut('Opaque face blocks only its cut',false,true);
    await assign(paint,[0]);await checkCut('Masks cover both glass faces',false,false);
    await checkCut('Through cut ignores masks',true,true,false);
  });
  if(!nativeExtensions||managedPrograms)add('materials/mask-pixels','materials',async()=>{
    await create('render','Camera',{params:{renderer:'Viewport',realtime:'off','resolution x':128,'resolution y':80,samples:1}});
    const id=await mesh({vertices:[-105,-105,-105,105,-105,-105,105,105,-105,-105,105,-105,-105,-105,105,105,-105,105,105,105,105,-105,105,105],
      indices:[0,2,1,0,3,2,4,5,6,4,6,7,0,1,5,0,5,4,2,3,7,2,7,6,1,2,6,1,6,5,0,4,7,0,7,3]},'Masked cube');
    const faces=Array.from({length:12},(_,i)=>i),triangles=faces.flatMap(i=>[i,0,i+1,0,i+1,1]);
    await call('uv.set',{id,triangles});
    const paint=material=>call('material.assign',{id,material,faces});
    const make=async(name,h)=>(await call('material.create',{name,params:{h,s:98,l:50,rough:57}})).uid;
    const blue=await make('Blue',220),red=await make('Red',0);
    const sample=async()=>{
      await call('render.export',{kind:'image',download:false});
      const {colors:[rgb]}=await call('render.pixels',{points:[[.5,.5]]});
      const uv=await call('uv.inspect',{id,includeTriangles:true});
      check('mask changes preserve every UV corner',closeVector(uv.triangles.flatMap(t=>t.uv.flat()),triangles,0));
      return rgb;
    };
    const base=await sample();
    await paint(blue);await paint(red);await roundtrip();
    const before=await sample();
    check('the last mask wins after Open',before[0]>before[2],before);
    await paint(blue);
    const after=await sample();
    check('repainting with the same palette changes the visible face',after[2]>after[0],after);
    await call('material.remove',{id});
    const clear=await sample();
    check('removing all masks restores the default material',closeVector(clear,base,0),{clear,base});
    for(const [action,expected] of [['undo',after],['undo',before],['redo',after],['redo',clear]]){
      await history(action);const actual=await sample();
      check(action+' restores the visible mask exactly',closeVector(actual,expected,0),actual);
    }
    await call('material.assign',{id,material:red});
    check('a whole-object assignment matches the original red mask',closeVector(await sample(),before,0));
    await roundtrip();
    await call('material.remove',{id});
    check('removing a saved base material restores the unassigned color',closeVector(await sample(),base,0));
    await history('undo');
    check('Undo restores the saved base material',closeVector(await sample(),before,0));
    await history('redo');
    check('Redo restores the original unassigned color',closeVector(await sample(),base,0));
  });
  add('materials/texture-slots','materials',async()=>{
    const id=await mesh({vertices:[0,0,0,50,0,0,0,50,0],indices:[0,1,2]},'UV triangle');
    const {uid:material}=await call('material.create',{name:'Slot checks'});
    await call('material.assign',{id,material});
    const texture=(slot,input)=>call('material.texture',{material,slot,...input});
    const base64='iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGMITKyvBwAD6QGxaW35NgAAAABJRU5ErkJggg==';
    const first=await texture('roughness',{base64,packed:true}),asset=first.assets?.[4];
    check('Packed map binds G/B but leaves AO empty without UV',first.material===material&&first.slot==='roughness'&&
      first.assets?.length===8&&!!asset&&first.assets[5]===asset&&first.assets[7]===null,first);
    await rejected('material.texture',{material,slot:'ao',asset});
    await rejected('material.texture',{material,slot:'opacity',asset,base64});
    await rejected('material.texture',{material,slot:'normal',asset,channel:'g'});
    const opacity=await texture('opacity',{asset,channel:'luminance'});
    check('Opacity accepts the public luminance selector',opacity.assets[1]===asset,opacity);
    const color=await texture('baseColor',{base64});
    check('Loading color preserves a separate mask',!!color.assets[0]&&color.assets[1]===asset,color);
    const normal=await texture('normal',{asset});
    check('First normal initializes strength',normal.assets[6]===asset&&(await inspect()).materials.find(m=>m.uid===material).bump===100);
    await texture('normal',{remove:true});
    check('Removing twice is harmless',(await texture('normal',{remove:true})).assets[6]===null);
    await call('uv.set',{id,triangles:[0,0,1,0,0,1]});
    const uv=await texture('roughness',{asset,packed:true});
    check('Packed map binds AO to a UV-tagged owner',[4,5,7].every(i=>uv.assets[i]===asset),uv);
    await roundtrip();
    const saved=await texture('normal',{remove:true});
    check('HASH retains all packed and independent bindings',saved.assets.every((v,i)=>v===uv.assets[i]),saved);
  });
  add('materials/texture-glb','materials',async()=>{
    const id=await mesh({vertices:[0,0,0,50,0,0,0,50,0],indices:[0,1,2]},'UV triangle');
    const alpha='iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGMITKyvBwAD6QGxaW35NgAAAABJRU5ErkJggg==',
      opaque='iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGMITKz/DwAEaQIxHJxhNgAAAABJRU5ErkJggg==';
    const {uid:unused}=await call('material.create',{name:'Unused',params:{h:135,s:72,l:35}});
    const spare=await call('material.texture',{material:unused,slot:'roughness',base64:opaque,channel:'b'});
    const fallback=(await materialGlb()).doc,neutral=fallback.materials?.[fallback.meshes[0].primitives[0].material],
      neutralPbr=neutral?.pbrMetallicRoughness;
    check('Unassigned mesh uses Frame Default and skips unrelated shelf images',neutral?.name==='Default'&&
      !fallback.images?.length&&fallback.materials.length===1&&neutralPbr.metallicFactor===0&&neutralPbr.roughnessFactor===.5&&
      neutralPbr.baseColorFactor.slice(0,3).every(v=>Math.abs(v-.5**2.2)<1e-6),neutral);
    const {uid:material}=await call('material.create',{name:'Grain',params:{metal:55,rough:81,ior:1.7}});
    await call('material.assign',{id,material});
    await call('uv.set',{id,triangles:[0,0,1,0,0,1]});
    const texture=(slot,input)=>call('material.texture',{material,slot,...input}),
      orm=(await texture('roughness',{asset:spare.assets[4],packed:true})).assets[4],
      color=(await texture('baseColor',{base64:alpha})).assets[0];
    await texture('opacity',{asset:color,channel:'a'});
    const {base64,raw,doc}=await materialGlb(),m=doc.materials.find(x=>x.name==='Grain'),p=m.pbrMetallicRoughness;
    const direct=(ref,base64)=>{
      const image=doc.images[doc.textures[ref.index].source],view=doc.bufferViews[image.bufferView],
        start=new DataView(raw.buffer).getUint32(12,true)+28+(view.byteOffset||0),data=decode64(base64);
      return data.length===view.byteLength&&data.every((v,i)=>v===raw[start+i]);
    };
    check('GLB keeps packed ORM bytes and shares one texture with AO',doc.materials.length===1&&!!p.metallicRoughnessTexture&&
      p.metallicRoughnessTexture.index===m.occlusionTexture?.index&&direct(p.metallicRoughnessTexture,opaque),m);
    check('GLB keeps linked alpha and IOR',m.alphaMode==='BLEND'&&direct(p.baseColorTexture,alpha)&&
      doc.extensionsUsed?.includes('KHR_materials_ior')&&Math.abs(m.extensions.KHR_materials_ior.ior-1.7)<1e-6,m);
    await texture('opacity',{remove:true});
    const solid=await materialGlb();
    check('Removing linked alpha exports OPAQUE',solid.doc.materials.find(x=>x.name==='Grain').alphaMode==='OPAQUE');
    await texture('metalness',{asset:color,channel:'r'});
    await texture('opacity',{asset:orm,channel:'luminance'});
    if(nativeExtensions&&!managedPrograms){
      const error=await rejected('scene.export',{format:'glb',includeData:true});
      check('CPU export reports a missing decoder',/decoder/i.test(error.message));
    }else{
      const packed=(await materialGlb()).doc.materials.find(x=>x.name==='Grain');
      check('GLB combines independent channels without overwriting the AO image',packed.alphaMode==='BLEND'&&
        !!packed.pbrMetallicRoughness.metallicRoughnessTexture&&packed.pbrMetallicRoughness.metallicRoughnessTexture.index!==packed.occlusionTexture?.index,packed);
    }
    for(const [mode,bytes]of [['OPAQUE',solid.base64],['BLEND',base64]]){
      await call('scene.open',{name:'Grain.glb',base64:bytes});
      const mat=(await inspect()).materials.find(x=>x.name==='Grain');
      const {assets}=await call('material.texture',{material:mat.uid,slot:'normal',remove:true});
      check(mode+' reopens with the same IOR, alpha binding and ORM slots',Math.abs(mat.ior-1.7)<1e-6&&!!assets[0]&&
        assets[1]===(mode==='BLEND'?assets[0]:null)&&!!assets[3]&&[4,5,7].every(i=>assets[i]===assets[3]),{assets,ior:mat.ior});
    }
  });
  add('materials/texture-layout','materials',async()=>{
    const source=await mesh({vertices:[0,0,0,50,0,0,50,50,0,0,50,0],indices:[0,1,2,0,2,3]}),
      triangles=[0,0,1,0,1,1,.25,.75,1,1,0,1];
    await call('uv.set',{id:source,triangles});
    const {hash:copy}=await create('instance','UV copy',{params:{object:source}});
    await call('transform.set',{ids:[copy],channel:'position',axis:0,value:125,coordinates:'world'});
    const {base64,raw,doc}=await materialGlb(),view=new DataView(raw.buffer),start=28+view.getUint32(12,true);
    const address=id=>{
      const a=doc.accessors[id],v=doc.bufferViews[a.bufferView];
      return start+(v.byteOffset||0)+(a.byteOffset||0);
    };
    const placed=doc.nodes.filter(n=>n.mesh!==undefined);
    check('GLB instances share one vertex and index layout',doc.meshes.length===1&&placed.length===2&&placed.every(n=>n.mesh===0),placed);
    const part=doc.meshes[0].primitives[0],indices=address(part.indices),uv=address(part.attributes.TEXCOORD_0);
    const corners=Array.from({length:doc.accessors[part.indices].count},(_,i)=>{
      const p=uv+8*view.getUint32(indices+4*i,true);
      return [view.getFloat32(p,true),view.getFloat32(p+4,true)];
    });
    check('GLB keeps both UV corners at a shared point',closeVector(corners.flat(),triangles,0),corners);
    await call('scene.open',{name:'untextured.glb',base64});
    const owners=(await inspect()).objects.filter(o=>o.type==='mesh');
    check('Shared GLB geometry reopens as two editable objects',owners.length===2);
    for(const {hash:id} of owners){
      const {triangles:faces}=await call('uv.inspect',{id,includeTriangles:true});
      check('Frame GLB preserves authored UVs before adding a map',closeVector(faces?.flatMap(t=>t.uv.flat()),triangles,0),faces);
    }
  });
  add('materials/shared-instance','materials',async()=>{
    const source=await mesh(),make=async(name,h,rough=46)=>(await call('material.create',{name,params:{h,s:84,l:51,bump:35,rough}})).uid;
    const base=await make('Base',20),accent=await make('Accent',95),own=await make('Local',240);
    const bind=(id,material,extra={})=>call('material.assign',{id,material,...extra});
    await bind(source,base);await bind(source,accent,{faces:[0]});
    const {hash:copy}=await create('instance','Copy',{params:{object:source}});
    await call('transform.set',{ids:[copy],channel:'position',axis:0,value:50,coordinates:'world'});
    await materialIndices('The Instance inherits source masks',{Base:18,Accent:6});
    await bind(copy,own);
    await materialIndices('A local material overrides the entire occurrence',{Base:9,Accent:3,Local:12});
    await history('undo');await materialIndices('Undo restores inherited masks',{Base:18,Accent:6});
    const spare=await make('Shelf',20),same=await make('Incoming',20);
    const present=async uid=>(await inspect()).materials.some(m=>m.uid===uid);
    await bind(copy,same);
    check('Only the bound duplicate rejoins the original UID',await present(base)&&await present(spare)&&!await present(same));
    await materialIndices('Rejoining keeps a local base without inheriting a mask',{Base:21,Accent:3});
    await history('undo');check('One Undo restores the incoming material',await present(same));
    await materialIndices('The same Undo also restores inheritance',{Base:18,Accent:6});
    await history('redo');check('Redo reapplies the binding and merge',!await present(same));
    const close=await make('Close',20,46.000001);
    await bind(copy,close);
    check('Small authored Float64 differences remain distinct',await present(close)&&await present(base));
    await roundtrip();
    await materialIndices('HASH retains source masks and the local override',{Base:9,Accent:3,Close:12});
  });
  add('materials/shared-ancestor','materials',async()=>{
    const {hash:parent}=await create('group','Parent'),source=await mesh();
    await call('scene.update',{id:source,parent});
    const {uid:base}=await call('material.create',{name:'Inherited',params:{h:20,s:70,l:50}});
    const {uid:mask}=await call('material.create',{name:'Accent',params:{h:160,s:70,l:50}});
    await call('material.assign',{id:parent,material:base});
    await create('instance','Replica',{params:{object:source}});
    await materialIndices('Source and Instance both inherit a parent base',{Inherited:24});
    await call('material.assign',{id:source,material:mask,faces:[0]});
    await materialIndices('An own mask blocks parent bindings on the source and Instance',{Default:18,Accent:6});
    await history('undo');
    await materialIndices('Undo restores inherited bindings to both occurrences',{Inherited:24});
  });
  add('materials/shared-animation','materials',async()=>{
    const make=async(name,end)=>{
      const {uid}=await call('material.create',{name,params:{rough:37,h:144,s:72}});
      for(const [frame,value] of [[0,37],[10,end]])
        await call('animation.key',{id:'mat:'+uid,path:'material:rough',frame,value,interpolation:'hard'});
      return uid;
    };
    const slow=await make('Slow',41),fast=await make('Fast',42),copy=await make('Copy',41);
    const present=async uid=>(await inspect()).materials.some(m=>m.uid===uid);
    for(const material of [slow,fast,copy])await call('material.assign',{id:await mesh(),material});
    check('Only identical complete tracks rejoin at a matching frame',await present(slow)&&await present(fast)&&!await present(copy));
    await history('undo');check('Undo restores the duplicate track owner',await present(copy));
    await history('redo');await roundtrip();
    await call('animation.seek',{frame:10});
    const rows=(await inspect()).materials,rough=uid=>rows.find(m=>m.uid===uid)?.rough;
    check('HASH retains each animation on its canonical UID',rough(slow)===41&&rough(fast)===42&&rough(copy)===undefined,rows.map(m=>[m.name,m.rough]));
  });
  add('materials/patch-rebuild','materials',async()=>{
    const {hash:id}=await create('cube','Patch material owner');
    await call('scene.convert',{id});
    await call('scene.update',{id,params:{mode:'organic',subdivision:2,'auto lod':false}});
    const list=()=>call('material.surfaces',{id,action:'list'});
    const initial=await list(),first=initial.cells[1],second=initial.cells[3];
    check('Patch exposes distinct populated source cells',first?.triCount>0&&second?.triCount>0&&first.key!==second.key,initial);
    const a=(await call('material.create',{name:'Patch face tint',params:{h:20,s:80,l:52}})).uid;
    const b=(await call('material.create',{name:'Patch surface tint',params:{h:240,s:80,l:52}})).uid;
    check('The two surface materials have distinct IDs',a!==b,[a,b]);
    await call('material.assign',{id,material:a,faces:Array.from({length:first.triCount},(_,i)=>first.triStart+i)});
    await call('material.surfaces',{id,action:'set',name:'Fastener cap',cells:[second.key]});
    await call('material.assign',{id,material:b,surface:'Fastener cap'});
    // Inspect the actual K.faces bits, including trailing all-zero bytes. These
    // tiny masks are below the HASH compression threshold on both hosts.
    const verify=async label=>{
      const {cells,surfaces}=await list(),diagnostics=await call('diagnostics.materials',{id});
      check(label+' resolves the named surface',diagnostics.valid&&surfaces[0]?.valid&&surfaces[0].resolvedCount===1,diagnostics);
      const raw=decode64((await call('scene.export',{includeData:true,strictMaterials:true})).base64);
      const triangles=cells.reduce((sum,c)=>sum+c.triCount,0);
      for(const [uid,source] of [[a,first],[b,second]]){
        const cell=cells.find(c=>c.key===source.key);
        const expected=new Uint8Array(Math.ceil(triangles/8));
        if(cell)for(let f=cell.triStart;f<cell.triStart+cell.triCount;f++)expected[f>>3]|=1<<(f&7);
        const bits=patchMaskBytes(raw,uid);
        check(label+' keeps exactly the intended faces',cell?.triCount>0&&!!bits&&maskHex(bits)===maskHex(expected),
          {cell,actual:bits&&maskHex(bits),expected:maskHex(expected)});
      }
      return triangles;
    };
    const original=await verify('Initial');
    await call('scene.update',{id,params:{subdivision:4}});
    const rebuilt=await verify('Rebuilt');
    check('Subdivision changed the triangle count',rebuilt>original,[original,rebuilt]);
    await history('undo');check('Undo restores original topology',await verify('Undo')===original);
    await history('redo');check('Redo restores new topology',await verify('Redo')===rebuilt);
    await roundtrip();await verify('HASH reopen');
    await call('scene.update',{id,params:{subdivision:3}});await verify('Second rebuild');
    await call('material.surfaces',{id,action:'delete',name:'Fastener cap'});
    const d=await call('diagnostics.materials',{id});
    check('A missing named surface is reported before save',!d.valid&&d.warnings.some(w=>w.kind==='missing-surface'),d);
    await rejected('scene.export',{strictMaterials:true});
    for(const command of ['scene.export','scene.saveAs']){
      const result=await call(command,{includeData:false});
      check(command+' returns the unresolved named surface',result.materialWarnings?.some(w=>
        w.id===id&&w.kind==='missing-surface'&&w.surface==='Fastener cap'&&w.tagUid),result.materialWarnings);
      if(result.transfer?.id)await call('scene.export.release',{id:result.transfer.id});
    }
    await history('undo');await verify('Restored definition');
  });
  add('materials/patch-instance','materials',async()=>{
    const source=await create('circle','Bearing profile',{params:{'angle approximation':20}});
    const copies=[];
    for(const x of [0,150]){
      const copy=await create('instance','Bearing rim '+x,{params:{object:source.hash}});
      if(x)await call('transform.set',{ids:[copy.hash],channel:'position',axis:0,value:x,coordinates:'world'});
      copies.push(copy.hash);
    }
    const {hash:id}=await create('spline_patch','Two rims',{inputs:copies,params:{mode:'cad','auto lod':false}});
    const list=()=>call('material.surfaces',{id,action:'list'});
    const initial=await list();
    check('Repeated profile cells have distinct keys',initial.cellCount===2&&initial.cells[0].key!==initial.cells[1].key,initial);
    const key=initial.cells[1].key,local=key.split(',').map(e=>e.split('|').at(-1)).join(',');
    const {uid:material}=await call('material.create',{name:'Second rim tint'});
    await rejected('material.assign',{id,material,cells:[local]});
    await call('material.surfaces',{id,action:'set',name:'Second rim',cells:[key]});
    await call('material.assign',{id,material,surface:'Second rim'});
    const verify=async label=>{
      const {cells,surfaces}=await list(),report=await call('diagnostics.materials',{id});
      const cell=cells.find(c=>c.key===key);
      check(label+' resolves only the chosen occurrence',report.valid&&cell?.triCount>0&&surfaces[0]?.cellKeys[0]===key&&
        surfaces[0].resolvedCount===1,[cells,surfaces,report]);
      return cell.triCount;
    };
    const coarse=await verify('Original');
    await call('scene.update',{id:source.hash,params:{'angle approximation':5}});
    const fine=await verify('Fine');
    check('Angle approximation changes the selected surface',fine>coarse,[coarse,fine]);
    await history('undo');check('Source Undo restores each occurrence',await verify('Undo')===coarse);
    await history('redo');await roundtrip();
    check('HASH keeps occurrence paths',await verify('Reopened')===fine);
    const instance=copies.find(uid=>key.includes('/'+uid+'|'));
    check('The binding identifies its Instance',!!instance,key);
    await call('scene.delete',{ids:[instance]});
    const report=await call('diagnostics.materials',{id});
    check('Deleting the bound Instance cannot paint its sibling',
      !report.valid&&report.warnings.some(w=>w.kind==='missing-cell-key'),report);
    await rejected('scene.export',{strictMaterials:true});
    await history('undo');
    check('Undo resolves the original occurrence again',await verify('Restored')===fine);
  });
  add('materials/patch-partial','materials',async()=>{
    const {hash:id}=await create('cube','Partial face owner');
    await call('scene.convert',{id});
    await call('scene.update',{id,params:{mode:'organic',subdivision:2,'auto lod':false}});
    const surface=async()=>(await call('material.surfaces',{id,action:'list'})).cells[1];
    const cell=await surface(),{uid:material}=await call('material.create',{name:'Partial face tint',params:{h:87,s:70,l:50}});
    check('The test selects part of a single cell',cell.triCount>1,cell);
    await call('material.assign',{id,material,faces:[cell.triStart]});
    const clean=await call('scene.export',{includeData:true,strictMaterials:true});
    check('Strict export returns an empty warning list',clean.materialWarnings?.length===0,clean.materialWarnings);
    const saved=decode64(clean.base64);
    const open=async()=>{
      await call('scene.new');
      let binary='';
      for(const b of saved)binary+=String.fromCharCode(b);
      await call('scene.open',{name:'old-face-mask.hash',base64:btoa(binary)});
    };
    const resize=()=>call('scene.update',{id,params:{subdivision:4}});
    const diagnostics=()=>call('diagnostics.materials',{id});
    await open();
    check('Exact partial mask is valid on its source layout',(await diagnostics()).valid);
    await resize();
    const report=await diagnostics();
    check('A partial face cannot become a whole cell by accident',!report.valid&&report.warnings.some(w=>w.kind==='stale-face-mask'),report);
    await rejected('scene.export',{strictMaterials:true});
    await history('undo');
    check('Undo makes the original partial mask valid again',(await diagnostics()).valid);
    // Simulate a pre-cellMasks document. Only K.faces is changed, using
    // actual source triangle ranges so this does not depend on cell order.
    const mask=patchMaskBytes(saved,material);
    check('Legacy input contains exactly the selected face',!!mask&&[...mask].every((b,i)=>b===(i===(cell.triStart>>3)?1<<(cell.triStart&7):0)));
    for(let i=cell.triStart;i<cell.triStart+cell.triCount;i++)mask[i>>3]|=1<<(i&7);
    await open();await resize();
    const updated=await surface();
    const bits=patchMaskBytes(decode64((await call('scene.export',{includeData:true,strictMaterials:true})).base64),material);
    check('A complete legacy mask follows its cell after retessellation',updated.triCount>cell.triCount&&!!bits&&
      Array.from({length:bits.length*8},(_,i)=>!!(bits[i>>3]&(1<<(i&7)))).every((b,i)=>b===(i>=updated.triStart&&i<updated.triStart+updated.triCount)),updated);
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

  add('animation/expanded-transform','animation',async()=>{
    const {hash:id}=await create('group','Large scale'),{hash:child}=await create('group','Large coordinate',{parent:id});
    const frame=0,interpolation='hard',key=(id,path,value)=>({id,frame,interpolation,path,value});
    await call('animation.key',key(id,'scale',[1e160,1,1]));
    await call('animation.key',key(child,'position',[0,1e170,3]));
    const verify=async()=>{
      const root=await object(id),local=await object(child);
      check('large scale and translation remain finite and accurate',
        Math.abs(root.matrix[0]/1e160-1)<1e-14&&Math.abs(local.matrix[10]/1e170-1)<1e-14&&local.matrix[9]===0,
        [root.matrix,local.matrix]);
    };
    await verify();
    await rejected('animation.key',key(child,'position',[1e160,0,0]));
    await verify();await roundtrip();await verify();
  });
  add('animation/expanded-time','animation',async()=>{
    const {hash:id}=await create('group','Exact frame'),frame=Number.MAX_SAFE_INTEGER-2;
    await call('animation.key',{id,path:'position',frame,value:[17,2,-3]});
    await call('animation.seek',{frame,includeObjects:false});
    const verify=async()=>{
      const read=await call('animation.inspect');
      check('exact timeline frame and total survive without rounding',read.frame===frame&&read.total===frame,read);
    };
    await verify();
    await rejected('animation.seek',{frame:Number.MAX_SAFE_INTEGER+1});
    await rejected('animation.key',{id,path:'position',frame:Number.MAX_SAFE_INTEGER+1,value:[0,0,0]});
    await verify();await roundtrip();await verify();
    await call('scene.new');
    const fresh=await call('animation.inspect');
    check('New clears the frame, timeline and channels',fresh.frame===0&&fresh.total===120&&!fresh.channels.length,fresh);
  });
  add('animation/expanded-timeline','animation',async()=>{
    const {hash:id}=await create('group','Unkeyed source'),plain=await call('scene.export',{includeData:true});
    await call('animation.key',{id,path:'position',frame:4321,value:[11,2,3]});
    await call('animation.seek',{frame:3266,includeObjects:false});
    const verify=async merged=>{
      const t=await call('animation.inspect'),count=(await inspect()).objects.length;
      check('Merge and replay keep the destination frame, duration and tracks',
        t.frame===3266&&t.total===4321&&t.channels.some(c=>(c.id??c.target)===id),t);
      check('Merge is a single reversible addition',merged?count>1:count===1,count);
    };
    await call('scene.merge',{url:'models/car.hash'});await verify(true);
    await history('undo');await verify(false);await history('redo');await verify(true);
    await call('scene.open',{name:'unkeyed.hash',base64:plain.base64});
    const t=await call('animation.inspect');
    check('Opening a HASH without animation replaces the old timeline',t.frame===0&&t.total===120&&!t.channels.length,t);
  });
  add('animation/expanded-skeleton-clip','animation',async()=>{
    const base64=buildSkinnedBendGLB(),name='bend.glb',importClip=args=>call('morph.importSkeleton',{base64,name,...args});
    const seed=await create('group','Preserve selection'),original=await snapshot(),before=await call('animation.inspect');
    const info=await importClip({inspectOnly:true});
    check('inspection describes the actual skin and animation',
      info.skins?.[0]?.jointCount===2&&info.animations?.[0]?.name==='Bend90'&&info.skinnedMeshes?.[0]?.vertices===12,info);
    for(const options of [{frameEnd:2,samples:5},{animation:1},{skin:1},{times:[0,-1]}])
      await rejected('morph.importSkeleton',{base64,name,...options});
    check('failed clips leave the document unchanged',stringify(await snapshot())===stringify(original));
    const baked=await importClip({samples:5,frameStart:0,frameEnd:40}),id=baked.id;
    check('omission of id imports a separate mesh',id!==seed.hash&&baked.domain==='polygon'&&baked.animation==='Bend90'&&
      baked.poseCount===5&&baked.frames?.join()==='0,10,20,30,40',baked);
    await history('undo');
    check('one Undo removes both mesh and animation',!await object(id)&&
      (await call('animation.inspect')).total===before.total);
    await history('redo');
    const read=async()=> (await call('morph.edit',{id,action:'inspect'})).tag;
    const ids=async()=> (await read()).poses.map(p=>p.id).join();
    const verify=async()=>{
      check('pose identities survive replay',await ids()===baked.poses.map(p=>p.id).join());
      for(const [frame,x] of [[0,-20],[20,-84.852813742],[40,-100]]){
        await call('animation.seek',{frame,includeObjects:false});
        const m=await call('mesh.inspect',{id}),minX=Math.min(...m.vertices.map(v=>v.position[0]));
        check('joint transform at frame '+frame,closeNumber(minX,x,0.001),minX);
      }
    };
    await verify();
    const next=await importClip({id,times:[1,0.5,0],clearExisting:true,mode:'poses'});
    check('explicit sample times and poses mode',next.frames.length===0&&next.poseCount===3&&await ids()===next.poses.map(p=>p.id).join());
    await history('undo');
    await verify();
    const prior=await read(),reference=async()=> (await call('morph.edit',{id,action:'inspect',reference:true})).reference;
    const rest=await reference();
    check('the rest mesh stays straight after the bend',closeNumber(Math.max(...Object.values(rest.vertices).map(p=>p[1])),200,.001));
    // Missing source previously recaptured the current deformed mesh as rest.
    for(const args of [{},{base64:''},{base64,url:'bend.glb'},{base64,samples:5,frameEnd:2}])
      await rejected('morph.importSkeleton',{id,clearExisting:true,...args});
    check('rejected source preserves poses and rest',stringify(await read())===stringify(prior)&&stringify(await reference())===stringify(rest));
    await history('redo');
    check('failed imports preserve Redo',await ids()===next.poses.map(p=>p.id).join());
    await history('undo');
    await roundtrip();await verify();
  });
  const bendSpline=async()=>{
    const {hash:id}=await create('spline','Skeleton target');
    const data={version:2,approximation:{angle:10},next:20,freeHandles:{},vertices:{v2:[-20,100,0],v4:[-20,200,0]},
      segments:{s5:{id:'s5',a:'v2',b:'v4',ha:[0,33,8],hb:[0,-33,8],sequence:'q5'}},
      sequences:[{id:'q5',closed:false,first:'v2',segments:['s5']}]};
    await call('spline.replace',{id,data});
    return {id,data};
  };
  add('animation/spline-origin','animation',async()=>{
    // Float32 spacing here is 1 mm, wider than the entire control net.
    const x=10000000.125;
    const data=chain([[x,400,0],[x,400.25,0],[x+.25,400.25,0],[x+.25,400,0]]);
    const loop=data.sequences[0],edge='s'+data.next++;
    loop.closed=true;loop.segments.push(edge);
    data.segments[edge]={id:edge,a:'v5',b:'v2',sequence:loop.id,ha:[0,0,0],hb:[0,0,0]};
    const source=await create('spline','Plate profile');
    await call('spline.replace',{id:source.hash,data});
    const {hash:id}=await create('spline_patch','Moving plate',{inputs:[source.hash]});
    const edit=args=>call('morph.edit',{id,...args});
    async function verify(stage,dx){
      const m=await call('mesh.inspect',{id,topology:true});
      const xs=m.vertices.map(v=>v.position[0]+m.localOrigin[0]);
      const cage=(await call('spline.inspect',{id})).data;
      check(stage+' retains both triangles and all source distances',
        m.triangleCount===2&&m.topology.degenerate.length===0&&
        closeVector([Math.min(...xs),Math.max(...xs)],[x+dx,x+.25+dx],1e-7)&&
        Object.keys(data.vertices).every(k=>closeNumber(cage.vertices[k][0],data.vertices[k][0]+dx,1e-7)),
        {origin:m.localOrigin,xs,cage:cage.vertices});
    }
    await verify('Base',0);
    await edit({action:'create'});
    const {tag}=await edit({action:'add',name:'Carry',interpolation:'Linear'});
    await edit({action:'set',deltas:Object.keys(data.vertices).map(v=>['v:'+v,[3000,0,0]]),values:{Carry:100}});
    await edit({action:'mode',mode:'Solve'});
    await verify('Solve',3000);
    for(const [frame,value] of [[0,0],[30,100]])
      await call('animation.key',{id,path:'tag:'+tag.uid+':Carry',frame,value,interpolation:'hard'});
    for(const frame of [0,15,30,0]){
      await call('animation.seek',{frame});
      await verify('Seek '+frame,frame*100);
    }
    async function state(stage,mode){
      const {tag:current,reference}=await edit({action:'inspect',reference:true});
      check(stage+' preserves the direct pose and its reference',
        current.params.mode===mode&&current.poses.length===1&&current.poses[0].name==='Carry'&&
        Object.keys(data.vertices).every(k=>closeVector(reference.vertices[k],data.vertices[k],1e-7)),current);
    }
    await edit({action:'mode',mode:'Edit'});
    await state('Re-enter Edit','Edit');
    await history('undo');
    await state('Undo Edit','Solve');
    await rejected('morph.edit',{id,action:'mode',mode:'unknown'});
    await history('redo');
    await state('Redo Edit','Edit');
    await edit({action:'mode',mode:'Solve'});
    await call('animation.seek',{frame:30});
    await verify('Solve after replay',3000);
  });

  add('animation/expanded-morph-spline','animation',async()=>{
    const {id}=await bendSpline(),edit=options=>call('morph.edit',{id,action:'set',...options});
    await edit({action:'create'});
    await edit({action:'add',name:'Stem',interpolation:'Linear'});
    const deltas=[['v:v4',[1,0,0]],['hb:s5',[0,0,.25]]];
    const verify=async pct=>{
      const t=(await edit({action:'inspect'})).tag, c=(await call('spline.inspect',{id})).data, q=-1+4*pct/100;
      check('spline percentage and interval survive',t.params.Stem===pct&&t.poses[0].min===-1&&t.poses[0].max===3,t);
      check('sparse handle remains local to the moving endpoint',closeVector(c.vertices.v4,[-20+q,200,0],.0001)&&
        closeVector(c.segments.s5.hb,[0,-33,8+.25*q],.0001),[c.vertices.v4,c.segments.s5.hb]);
    };
    await edit({min:-1,max:3,deltas,values:{Stem:325}});await verify(325);
    await edit({values:{Stem:-325}});await verify(-325);
    await history('undo');
    await rejected('morph.edit',{id,action:'set',deltas:[['ha:missing',[0,1,2]]]});
    await rejected('morph.edit',{id,action:'set',deltas:[...deltas,deltas[0]]});
    await rejected('morph.edit',{id,action:'set',values:{Stem:-1e100}});
    await verify(325);await history('redo');await verify(-325);
    await roundtrip();await verify(-325);
  });
  add('animation/expanded-skeleton-spline','animation',async()=>{
    const {id,data}=await bendSpline();
    const base64=buildSkinnedBendGLB(),clip=await call('morph.importSkeleton',{id,base64,samples:5,frameEnd:40});
    check('clip targets an existing spline',clip.id===id&&clip.domain==='spline'&&clip.poseCount===5,clip);
    const verify=async()=>{
      await call('animation.seek',{frame:40,includeObjects:false});
      const c=(await call('spline.inspect',{id})).data;
      check('spline point and polar handle follow the selected joint',
        closeVector(c.vertices.v4,[-100,80,0],.001)&&closeVector(c.segments.s5.hb,[29.88277,0,7.24431],.001),
        [c.vertices.v4,c.segments.s5.hb]);
    };
    await verify();
    const read=async()=> (await call('morph.edit',{id,action:'inspect',reference:true})).reference;
    const rest=await read();
    await rejected('morph.importSkeleton',{id,clearExisting:true});
    check('missing source cannot overwrite the rest cage',
      closeVector(rest.vertices.v4,data.vertices.v4,.001)&&stringify(await read())===stringify(rest));
    await roundtrip();await verify();
  });
  add('animation/expanded-skeleton-range','animation',async()=>{
    const base64=buildSkinnedBendGLB(),frameStart=100001;
    for(const options of [{samples:4294967295},{samples:5,frameStart:Number.MAX_SAFE_INTEGER-2}])
      await rejected('morph.importSkeleton',{base64,...options});
    check('oversized clips are refused before mesh import',!(await inspect()).objects.length);
    const prior=await call('animation.inspect');
    const clip=await call('morph.importSkeleton',{base64,frameStart,fps:500});
    check('all exact frame samples are retained',clip.poseCount===501&&clip.frames.length===501&&
      clip.frames.every((v,i)=>v===frameStart+i),clip.frames.length);
    const verify=async()=>{
      check('timeline reflects all 501 samples',(await call('animation.inspect')).total===frameStart+500);
      await call('animation.seek',{frame:frameStart+250,includeObjects:false});
      const m=await call('mesh.inspect',{id:clip.id}),x=Math.min(...m.vertices.map(v=>v.position[0]));
      check('sample 250 is the exact 45 degree bend',closeNumber(x,-84.852813742,0.001),x);
    };
    await history('undo');
    check('clip Undo restores the old timeline',(await call('animation.inspect')).total===prior.total);
    await history('redo');await verify();await roundtrip();await verify();
  });
  add('animation/morph-region-key','animation',async()=>{
    const data=chain([[0,0,0],[20,0,0],[20,10,0],[40,0,0],[40,10,0]]),id=(await create('spline','Keyed handles')).hash;
    await call('spline.replace',{id,data});
    const edit=args=>call('morph.edit',{id,...args}),read=async()=> (await edit({action:'inspect'})).tag;
    const step=1e-25,group={controls:['ha:s7'],axes:['v:v2','v:v3','v:v4'],center:[20,0,0]};
    const region=y=>({controls:['ha:s7'],center:[0,0,0],axis:[0,0,1],angle:0,position:[0,y,0],referenceFrame:true});
    const put=(frame,y)=>edit({action:'key',frame,regions:[region(y)],values:{Turn:frame}});
    await edit({action:'create'});
    await edit({action:'add',name:'Turn',interpolation:'Linear'});
    await edit({action:'key',frame:0,min:0,max:step,regions:[],groups:[group]});
    await put(100,10);await put(50,5);await put(51,6);
    const verify=async(y,stage)=>{
      const t=await read(),p=t.poses[0],d=(await call('spline.inspect',{id})).data;
      check(stage+' preserves all four keys',(p.keyCount??p.keys?.length)===4,p);
      if(p.keys)check(stage+' preserves exact authored positions',
        [0,.50,.51,1].every((v,i)=>p.keys[i].q===step*v),p.keys.map(k=>k.q));
      check(stage+' applies the named handle once',closeVector(d.segments.s7.ha,[0,y,0],1e-7),d.segments.s7);
    };
    await verify(6,'Insert');
    await put(51,7);await verify(7,'Replace');
    await history('undo');await verify(6,'Undo');
    await rejected('morph.edit',{id,action:'key',frame:51,regions:[region(9)],groups:[{...group,axes:['v:v2','v:v2','v:v3']}]});
    await rejected('morph.edit',{id,action:'key',frame:1,min:1,max:1+Number.EPSILON,regions:[region(9)]});
    await verify(6,'Rejected ambiguous frame');
    await history('redo');await verify(7,'Redo');
    await roundtrip();await verify(7,'Reopen');
    await put(51,8);await verify(8,'Replace after reopen');
    for(const [frame,y] of [[0,0],[50,5],[51,8],[100,10]]){
      await edit({action:'set',values:{Turn:frame}});
      const handle=(await call('spline.inspect',{id})).data.segments.s7.ha;
      check('Play adjacent key '+frame,closeVector(handle,[0,y,0],1e-7),handle);
    }
  });

  add('animation/expanded-morph-weights','animation',async()=>{
    const id=await mesh(TETRA,'Linear pose extrapolation');
    const edit=options=>call('morph.edit',{id,action:'set',...options});
    await edit({action:'create'});
    const {tag}=await edit({action:'add',name:'Lift',min:-1,max:3,interpolation:'Linear'});
    const path='tag:'+tag.uid+':Lift';
    const verify=async pct=>{
      const t=(await edit({action:'inspect'})).tag;
      check('author percentage survives exactly',t.params.Lift===pct,t.params.Lift);
      check('authored pose interval survives',t.poses[0].min===-1&&t.poses[0].max===3,t.poses[0]);
      const p=(await call('mesh.inspect',{id,vertices:[0]})).vertices[0].position;
      check('linear extrapolation uses the authored interval',closeVector(p,[0,(-1+4*pct/100)*.25,0],.0001),p);
    };
    await edit({deltas:[['0',[0,.25,0]]],values:{Lift:350}});
    await verify(350);
    await edit({values:{Lift:-350}});
    await verify(-350);
    await history('undo');await verify(350);
    await rejected('morph.edit',{id,action:'set',values:{Lift:1e100}});
    await rejected('animation.key',{id,path,frame:10,value:-1e100});
    await verify(350);
    await history('redo');await verify(-350);
    for(const [frame,value] of [[0,-350],[20,350]])
      await call('animation.key',{id,path,frame,value,interpolation:'hard'});
    const seek=async frame=>{await call('animation.seek',{frame,includeObjects:false});await verify((frame-10)*35);};
    await seek(10);await seek(20);await roundtrip();await seek(0);await seek(20);
  });

  add('animation/expanded-light','animation',async()=>{
    const intensity=100000000000003.125,{hash:id}=await create('infinite','Exact light',{params:{intensity,'angular size':0}});
    const verify=async(angle,energy=intensity)=>{
      const {params}=await object(id);
      check('light percentages and angular size are exact',params.intensity===energy&&params['angular size']===angle,params);
    };
    await verify(0);await roundtrip();await verify(0);
    await call('scene.update',{id,params:{'angular size':174.125}});
    await rejected('scene.update',{id,params:{'angular size':181}});
    await rejected('scene.update',{id,params:{intensity:1e200}});
    await verify(174.125);await history('undo');await verify(0);await history('redo');await verify(174.125);
    await call('animation.key',{id,path:'param:intensity',frame:0,value:12345.125});
    await verify(174.125,12345.125);
    await rejected('animation.key',{id,path:'param:intensity',frame:0,value:1e200});
    await history('undo');await verify(174.125);
    await history('redo');await roundtrip();await verify(174.125,12345.125);
  });
  add('materials/expanded-values','materials',async()=>{
    const id=await mesh(),params={emm:1000000001.25,bump:1000000001.5,heightBump:-1000000001.75,sssRadius:1000000.125};
    const {uid}=await call('material.create',{name:'Exact fields',params});
    await call('material.assign',{id,material:uid});
    const verify=async()=>{
      const row=(await inspect()).materials.find(m=>m.uid===uid);
      check('extended material strengths and radius are exact',Object.entries(params).every(([key,v])=>row?.[key]===v),row);
    };
    await verify();
    for(const key of Object.keys(params))await rejected('material.create',{params:{[key]:1e200}});
    await roundtrip();await verify();
  });
  add('animation/sparse-time','animation',async()=>{
    const {hash:id}=await create('group','Sparse'),frame=1000000000,position=[1,2,3];
    await call('animation.key',{id,path:'position',frame,value:position});
    await call('animation.seek',{frame,includeObjects:false});
    const read=await call('animation.inspect'),p=(await call('view.project',{id,point:[0,0,0]})).point;
    check('large exact key times survive seek',read.frame===frame&&closeVector(p,position,1e-3),{read,p});
  });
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

  add('properties/unified-metadata-and-history','properties',async()=>{
    const box=await create('cube','PropBox');
    const cam1=await create('render','CamOne');
    const cam2=await create('render','CamTwo');
    const row=async id=>(await call('scene.inspect')).objects.find(o=>o.hash===id);
    check('second created camera takes active Enable',(await row(cam1.hash)).enabled===false&&(await row(cam2.hash)).enabled===true);

    // Rename (UTF-8 + empty) and visibility + no-op parent stay compact and reversible.
    await call('scene.update',{id:box.hash,name:'Болт 🔩',visible:false});
    check('scene.update publishes UTF-8 name and visibility',(await row(box.hash)).name==='Болт 🔩'&&(await row(box.hash)).visible===false);
    await history('undo');
    check('Undo restores original name and visibility',(await row(box.hash)).name==='PropBox'&&(await row(box.hash)).visible===true);
    const statusBeforeNoop=await call('edit.history',{action:'status'});
    await call('scene.update',{id:box.hash,name:'PropBox',visible:true,parent:''});
    await rejected('scene.update',{id:box.hash,name:'bad\0name'});
    const statusAfterNoop=await call('edit.history',{action:'status'});
    check('no-op and invalid name preserve Redo branch',statusAfterNoop.undoDepth===statusBeforeNoop.undoDepth&&statusAfterNoop.redoDepth===statusBeforeNoop.redoDepth&&statusAfterNoop.redoDepth>=1,{statusBeforeNoop,statusAfterNoop});
    await history('redo');
    check('Redo survives no-op and rejection',(await row(box.hash)).name==='Болт 🔩'&&(await row(box.hash)).visible===false);

    // Empty string name is a valid authored name.
    await call('scene.update',{id:box.hash,name:''});
    check('empty authored name round-trips',(await row(box.hash)).name==='');
    await history('undo');
    check('Undo from empty name restores previous UTF-8 name',(await row(box.hash)).name==='Болт 🔩');

    // Atomic batch combining create + rename + hide + competing Camera Enable -> 1 Undo / 1 Redo.
    const batchOk=await call('api.batch',{atomic:true,commands:[
      {name:'scene.create',args:{type:'cube',name:'BatchCube'},as:'c'},
      {name:'scene.update',args:{id:{$ref:'c.hash'},name:'BatchRenamed',visible:false}},
      {name:'scene.update',args:{id:cam1.hash,enabled:true}},
    ]});
    check('atomic property batch succeeds',batchOk.ok===true,batchOk);
    const createdHash=batchOk.results[0].result.hash;
    check('atomic batch applied rename, hide and Cam1 ownership',
      (await row(createdHash)).name==='BatchRenamed'&&(await row(createdHash)).visible===false&&
      (await row(cam1.hash)).enabled===true&&(await row(cam2.hash)).enabled===false);
    await history('undo');
    check('one Undo reverses entire atomic batch including Cam2 restoration',
      !(await row(createdHash))&&(await row(cam1.hash)).enabled===false&&(await row(cam2.hash)).enabled===true);
    await history('redo');
    check('one Redo replays entire atomic batch including Cam1 ownership',
      (await row(createdHash)).name==='BatchRenamed'&&(await row(createdHash)).visible===false&&
      (await row(cam1.hash)).enabled===true&&(await row(cam2.hash)).enabled===false);

    // Atomic rollback restores name, visible, competing camera and preserves prior Redo.
    await history('undo');
    const beforeFail=await call('edit.history',{action:'status'});
    const batchFail=await call('api.batch',{atomic:true,commands:[
      {name:'scene.update',args:{id:box.hash,name:'Transient',visible:true}},
      {name:'scene.update',args:{id:cam1.hash,enabled:true}},
      {name:'scene.update',args:{id:'0'.repeat(32),name:'Missing'}},
    ]});
    const afterFail=await call('edit.history',{action:'status'});
    check('failed atomic property batch rolls back all properties and preserves Redo',
      batchFail.ok===false&&batchFail.rolledBack===true&&
      (await row(box.hash)).name==='Болт 🔩'&&(await row(box.hash)).visible===false&&
      (await row(cam1.hash)).enabled===false&&(await row(cam2.hash)).enabled===true&&
      afterFail.undoDepth===beforeFail.undoDepth&&afterFail.redoDepth===beforeFail.redoDepth,
      {batchFail,beforeFail,afterFail});

    // fields.write metadata batch uses the unified property journal.
    const fb=await call('fields.readBatch',{reads:[
      {owner:box.hash,field:'name'},{owner:box.hash,field:'visible'},
      {owner:cam1.hash,field:'name'},
    ]});
    await call('fields.write',{writes:[
      {owner:box.hash,field:'name',value:'FieldNamed',epoch:fb.items[0].epoch,revision:fb.items[0].revision},
      {owner:box.hash,field:'visible',value:true,epoch:fb.items[1].epoch,revision:fb.items[1].revision},
      {owner:cam1.hash,field:'name',value:'CamAlpha',epoch:fb.items[2].epoch,revision:fb.items[2].revision},
    ]});
    check('fields.write metadata updates both owners',(await row(box.hash)).name==='FieldNamed'&&(await row(box.hash)).visible===true&&(await row(cam1.hash)).name==='CamAlpha');
    await history('undo');
    check('fields.write metadata Undo restores both owners',(await row(box.hash)).name==='Болт 🔩'&&(await row(box.hash)).visible===false&&(await row(cam1.hash)).name==='CamOne');
    await history('redo');
    check('fields.write metadata Redo restores both owners',(await row(box.hash)).name==='FieldNamed'&&(await row(box.hash)).visible===true&&(await row(cam1.hash)).name==='CamAlpha');

    // Multi-camera sequential switch + reverse off in one atomic batch -> single Undo/Redo.
    const cam3=await create('render','CamThree');
    check('third created camera owns Enable exclusively',
      (await row(cam1.hash)).enabled===false&&(await row(cam2.hash)).enabled===false&&(await row(cam3.hash)).enabled===true);
    const camSeq=await call('api.batch',{atomic:true,commands:[
      {name:'scene.update',args:{id:cam1.hash,enabled:true}},
      {name:'scene.update',args:{id:cam2.hash,enabled:true}},
      {name:'scene.update',args:{id:cam2.hash,enabled:false}},
    ]});
    check('atomic multi-camera batch [A on, B on, B off] settles cleanly with no dual active cameras',
      camSeq.ok===true&&(await row(cam1.hash)).enabled===false&&(await row(cam2.hash)).enabled===false&&(await row(cam3.hash)).enabled===false,
      camSeq);
    await history('undo');
    check('Undo of multi-camera batch restores CamThree exclusively',
      (await row(cam1.hash)).enabled===false&&(await row(cam2.hash)).enabled===false&&(await row(cam3.hash)).enabled===true);
    await history('redo');
    check('Redo of multi-camera batch replays all-off state cleanly',
      (await row(cam1.hash)).enabled===false&&(await row(cam2.hash)).enabled===false&&(await row(cam3.hash)).enabled===false);

    // Atomic duplicate of a hidden object followed by visibility show must survive Undo and Redo.
    const hidden=await create('cube','HiddenSource');
    await call('scene.update',{id:hidden.hash,visible:false});
    const dupShow=await call('api.batch',{atomic:true,commands:[
      {name:'scene.duplicate',args:{ids:[hidden.hash]},as:'dup'},
      {name:'scene.update',args:{id:{$ref:'dup.objects.0.hash'},visible:true}},
    ]});
    check('atomic duplicate(hidden) + show succeeds',dupShow.ok===true,dupShow);
    const dupHash=dupShow.results[0].result.objects[0].hash;
    check('duplicated hidden object is shown',(await row(dupHash))?.visible===true);
    await history('undo');
    check('Undo of duplicate(hidden) + show removes duplicate',!(await row(dupHash)));
    await history('redo');
    check('Redo of duplicate(hidden) + show restores shown duplicate',(await row(dupHash))?.visible===true);

    // Atomic hardware shapeEdit auto-rename + PropertyBatch custom rename must survive Undo, Redo and rollback.
    const bolt=await create('bolt','DIN 912 M6*20');
    const boltInitial=(await row(bolt.hash)).name;
    const boltBatch=await call('api.batch',{atomic:true,commands:[
      {name:'scene.update',args:{id:bolt.hash,params:{size:'M8'}}},
      {name:'scene.update',args:{id:bolt.hash,name:'CustomBolt'}},
    ]});
    check('atomic bolt auto-rename + custom rename succeeds',boltBatch.ok===true&&(await row(bolt.hash)).name==='CustomBolt',boltBatch);
    await history('undo');
    check('Undo of bolt shapeEdit + rename restores initial auto-name',(await row(bolt.hash)).name===boltInitial);
    await history('redo');
    check('Redo of bolt shapeEdit + rename restores CustomBolt',(await row(bolt.hash)).name==='CustomBolt');
    const boltFail=await call('api.batch',{atomic:true,commands:[
      {name:'scene.update',args:{id:bolt.hash,name:boltInitial}},
      {name:'scene.update',args:{id:bolt.hash,params:{size:'M10'}}},
      {name:'scene.update',args:{id:'0'.repeat(32),name:'Missing'}},
    ]});
    check('failed atomic rename + bolt shapeEdit rolls back cleanly',
      boltFail.ok===false&&boltFail.rolledBack===true&&(await row(bolt.hash)).name==='CustomBolt',boltFail);
  });

  add('transforms/u4g-unified-affine-and-parity','transforms',async()=>{
    const row=async id=>(await call('scene.inspect')).objects.find(o=>o.hash===id);
    const pivotWorld=o=>{
      const w=o.worldMatrix,p=o.pivot||[1,0,0,0,1,0,0,0,1,0,0,0];
      return [
        w[0]*p[9]+w[4]*p[10]+w[8]*p[11]+w[12],
        w[1]*p[9]+w[5]*p[10]+w[9]*p[11]+w[13],
        w[2]*p[9]+w[6]*p[10]+w[10]*p[11]+w[14]
      ];
    };
    // 1. transform.apply explicit ids, strict size rejection preserving state, and +-180 wrap no-op.
    const box=await create('cube','U4gBox');
    const initPos=pivotWorld(await row(box.hash));
    const r0=await call('transform.apply',{ids:[box.hash],position:[25,-10,5],rotation:[0,0,180],size:[20,10,15],coordinates:'world'});
    check('transform.apply updates position, rotation and size in 1 Undo',
      closeVector(r0.position,[25,-10,5],1e-4)&&closeVector(r0.size,[20,10,15],1e-3),r0);
    await rejected('transform.apply',{ids:[box.hash],size:[1e-30,10,15],coordinates:'world'});
    check('rejected tiny scale leaves prior transform intact',closeVector(pivotWorld(await row(box.hash)),[25,-10,5],1e-4));
    const depthBefore=(await call('edit.history',{action:'status'})).undoDepth;
    await call('transform.apply',{ids:[box.hash],rotation:[0,0,-180],coordinates:'world'});
    check('+-180 deg wrap is a no-op without adding Undo or shifting position',
      (await call('edit.history',{action:'status'})).undoDepth===depthBefore&&
      closeVector(pivotWorld(await row(box.hash)),[25,-10,5],1e-4));
    await history('undo');
    check('transform.apply Undo restores origin',closeVector(pivotWorld(await row(box.hash)),initPos,1e-4));
    await history('redo');
    check('transform.apply Redo restores transform',closeVector(pivotWorld(await row(box.hash)),[25,-10,5],1e-4));

    // 2. transform.setLiveBatch order independence ([child,parent] vs [parent,child]) + Undo drift survival.
    const worldPos=o=>o.worldMatrix.slice(12,15);
    const parent=await create('group','U4gParent');
    const child=await create('cube','U4gChild',{parent:parent.hash});
    await call('transform.apply',{ids:[parent.hash],position:[10,0,0],coordinates:'world'});
    await call('transform.setLiveBatch',{coordinates:'world',items:[
      {id:child.hash,position:[130,20,0],scale:[1e-15,1,1]},
      {id:parent.hash,position:[100,0,0]}
    ]});
    const pRow=await row(parent.hash),cRow=await row(child.hash);
    check('setLiveBatch accepts [child,parent] order and 1e-15 positive scale',
      closeVector(worldPos(pRow),[100,0,0],1e-4)&&
      closeVector(worldPos(cRow),[130,20,0],1e-4),{parent:worldPos(pRow),child:worldPos(cRow)});
    await history('undo');
    const pAfterUndo=await row(parent.hash);
    check('Undo succeeds via AllowLocalDrift after transform.setLiveBatch override',
      closeVector(worldPos(pAfterUndo),[0,0,0],1e-4),worldPos(pAfterUndo));

    // 3. U4f parity: explicit name wins over hardware auto-name, and root Instance source visible toggle keeps Instance visible.
    const bolt=await create('bolt','InitBolt');
    await call('scene.update',{id:bolt.hash,name:'CustomM10Bolt',params:{size:'M10',length:30}});
    check('explicit name wins when hardware params change in same scene.update',
      (await row(bolt.hash)).name==='CustomM10Bolt');
    const inst=await create('instance','BoltInstance',{params:{object:bolt.hash}});
    await call('scene.update',{id:bolt.hash,visible:false});
    const instRow=await row(inst.hash);
    const boltRow=await row(bolt.hash);
    check('hiding root Instance source keeps Instance visible',boltRow.visible===false&&instRow.visible===true,{boltRow,instRow});
  });

  add('visibility/solo-and-delete-unified','visibility',async()=>{
    const state=async()=>await call('scene.inspect');
    // 1. view.solo: empty rejection preserves prior Solo state, structured {enabled}, scene.inspect().view.solo, dynamic child inheritance.
    const parent=await create('group','SoloParent');
    const peer=await create('cube','PeerBox');
    await call('scene.select',{ids:[]});
    await rejected('view.solo',{enabled:true});
    check('empty view.solo keeps Solo OFF',(await state()).view.solo===false);

    await call('scene.select',{ids:[parent.hash]});
    const onRes=await call('view.solo',{enabled:true});
    check('view.solo({enabled:true}) returns {enabled:true} and updates scene.inspect().view.solo',
      onRes.enabled===true&&(await state()).view.solo===true,onRes);

    // Rejecting empty view.solo while ALREADY active must keep Solo ON!
    await call('scene.select',{ids:[]});
    await rejected('view.solo',{enabled:true});
    check('rejected empty view.solo preserves active Solo',(await state()).view.solo===true);

    // Newly created child under soloed parent inherits Solo without toggling Solo.
    const dynChild=await create('cube','DynChild',{parent:parent.hash});
    check('dynamic child under soloed parent keeps Solo active',(await state()).view.solo===true&&!!dynChild.hash);

    // C-26: Solo {parent, peer}; delete parent (subtree includes dynChild) -> peer survives so Solo stays ON; Undo restores parent+dynChild inside Solo; delete both -> Solo exits!
    await call('scene.select',{ids:[parent.hash,peer.hash]});
    await call('view.solo',{enabled:true});
    const delParent=await call('scene.delete',{ids:[dynChild.hash,parent.hash,parent.hash]});
    check('scene.delete returns deduplicated requested hashes and keeps Solo active while peer survives (C-26)',
      stringify(delParent.deleted)===stringify([dynChild.hash,parent.hash])&&(await state()).view.solo===true,delParent);
    await history('undo');
    const afterUndoParent=await state();
    check('Undo after C-26 delete restores subtree and keeps Solo active',
      afterUndoParent.view.solo===true&&afterUndoParent.objects.some(o=>o.hash===parent.hash)&&afterUndoParent.objects.some(o=>o.hash===dynChild.hash));
    await call('scene.delete',{ids:[parent.hash,peer.hash]});
    check('deleting all solo roots exits Solo cleanly',(await state()).view.solo===false);
    await call('view.solo',{enabled:false});

    // 2. scene.delete: empty ids no-op, unrelated selection preservation, partial primary recovery + Undo/Redo.
    const a=await create('cube','DelA');
    const b=await create('cube','DelB');
    const c=await create('cube','DelC');
    const u=await create('cube','Unselected');
    await call('scene.select',{ids:[b.hash,a.hash,c.hash]}); // authored order [c,b,a], primary=b!
    const selInit=(await state()).selection;
    const depthBefore=(await call('edit.history',{action:'status'})).undoDepth;
    const emptyRes=await call('scene.delete',{ids:[]});
    const selAfterEmpty=(await state()).selection;
    check('scene.delete({ids:[]}) is a no-op returning {deleted:[]} without touching Undo or selection',
      stringify(emptyRes.deleted)==='[]'&&(await call('edit.history',{action:'status'})).undoDepth===depthBefore&&
      stringify(selAfterEmpty.objects)===stringify(selInit.objects)&&selAfterEmpty.primary===selInit.primary,{emptyRes,selInit,selAfterEmpty});

    // Deleting unselected node leaves selection & primary untouched across Delete, Undo, Redo.
    const delU=await call('scene.delete',{ids:[u.hash]});
    const selAfterU=(await state()).selection;
    check('deleting unselected object preserves selection and primary',
      stringify(delU.deleted)===stringify([u.hash])&&stringify(selAfterU.objects)===stringify(selInit.objects)&&selAfterU.primary===selInit.primary,
      {delU,selAfterU,selInit});
    await history('undo');
    const selUndoU=(await state()).selection;
    check('Undo of unselected delete preserves selection and primary',
      stringify(selUndoU.objects)===stringify(selInit.objects)&&selUndoU.primary===selInit.primary,{selUndoU,selInit});
    await history('redo');
    const selRedoU=(await state()).selection;
    check('Redo of unselected delete preserves selection and primary',
      stringify(selRedoU.objects)===stringify(selInit.objects)&&selRedoU.primary===selInit.primary,{selRedoU,selInit});

    // Partial delete removing primary recovers primary to first surviving selected in authored order, and Undo restores original primary!
    const expectedSurviving=selInit.objects.filter(h=>h!==b.hash);
    await call('scene.delete',{ids:[b.hash]});
    const selPartial=(await state()).selection;
    check('deleting primary recovers primary to first surviving selected object',
      stringify(selPartial.objects)===stringify(expectedSurviving)&&selPartial.primary===expectedSurviving[0],
      {selPartial,expectedSurviving});
    await history('undo');
    const selRestored=(await state()).selection;
    check('Undo of partial delete restores full selection and original primary',
      stringify(selRestored.objects)===stringify(selInit.objects)&&selRestored.primary===b.hash,{selRestored,selInit});
    await history('redo');
    const selRedone=(await state()).selection;
    check('Redo of partial delete restores surviving selection and recovered primary',
      stringify(selRedone.objects)===stringify(expectedSurviving)&&selRedone.primary===expectedSurviving[0],{selRedone,expectedSurviving});

    // 3. Atomic api.batch delete rollback preserves object, selection, and Solo.
    await call('scene.select',{ids:[a.hash]});
    const batchFail=await call('api.batch',{atomic:true,commands:[
      {name:'scene.delete',args:{ids:[a.hash]}},
      {name:'scene.delete',args:{ids:['0'.repeat(32)]}}
    ]});
    const afterRollback=await state();
    check('failed atomic batch delete rolls back object and selection cleanly',
      batchFail.ok===false&&batchFail.rolledBack===true&&afterRollback.objects.some(o=>o.hash===a.hash)&&
      afterRollback.selection.primary===a.hash,{batchFail,sel:afterRollback.selection});
  });

  add('creation/u4i-unified-create-params-placement','creation',async()=>{
    const state=async()=>await call('scene.inspect');
    const row=async h=>(await state()).objects.find(o=>o.hash===h);
    // 1. scene.catalogue across diverse built-in types (solids, curves, hardware, stock, generators).
    for(const t of ['cube','tube','bolt','nut','washer','tree','car','cloner','spline_patch','render']){
      const cat=await call('scene.catalogue',{type:t});
      check(`scene.catalogue(${t}) returns canonical type and params`,cat.type===t&&!!cat.params,cat);
    }
    // 2. Tube C-121 atomic rejection on Create & Update.
    await rejected('scene.create',{type:'tube',params:{'outer diameter':40,'inner diameter':60}});
    check('rejected Tube create adds no objects',(await state()).objects.length===0);
    const tube=await create('tube','GoodTube',{params:{'outer diameter':100,'inner diameter':40}});
    await rejected('scene.update',{id:tube.hash,params:{'inner diameter':100}});
    check('rejected Tube update preserves original inner diameter',(await row(tube.hash)).params['inner diameter']===40);
    // 3. Symmetry all-false axes & explicit inputs isolation.
    const sym=await create('symmetry','ZeroSym',{params:{X:false,Y:false,Z:false}});
    const symRow=await row(sym.hash);
    check('Symmetry preserves explicit all-false axes',symRow.params.X===false&&symRow.params.Y===false&&symRow.params.Z===false,symRow.params);
    const box=await create('cube','SelCube');
    const emptyUnite=await create('unite','EmptyUnite');
    check('scene.create generator without inputs never steals active selection',(await row(box.hash)).parent==null&&!(await state()).objects.some(o=>o.parent===emptyUnite.hash));
    // 4. Duplicate generator input rejected atomically.
    await rejected('scene.create',{type:'boolean',inputs:[box.hash,box.hash]});
    // 5. Instance shape-only ancestor validation (reject under SplinePatch, allow under Unite).
    const cam=await create('render','CamSrc');
    const patch=await create('spline_patch','ShapePatch');
    await rejected('scene.create',{type:'instance',parent:patch.hash,params:{object:cam.hash}});
    const instInUnite=await create('instance','InstInUnite',{parent:emptyUnite.hash,params:{object:cam.hash}});
    check('non-shape Instance allowed under Unite',instInUnite.parent===emptyUnite.hash,instInUnite);
    await rejected('scene.update',{id:instInUnite.hash,parent:patch.hash});
    check('moving non-shape Instance into SplinePatch rejected atomically',(await row(instInUnite.hash)).parent===emptyUnite.hash);
    // 6. Tree Create birch adopts Birch preset seed=75; Update to oak preserves seed=75 & auto-renames Birch->Oak.
    const birch=await call('scene.create',{type:'tree',params:{type:'birch'}});
    check('Tree Create birch receives Birch auto-name and Birch seed=75',birch.name==='Birch'&&birch.params.seed===75&&birch.params.height===13000,birch);
    await call('scene.update',{id:birch.hash,params:{type:'oak'}});
    const oakRow=await row(birch.hash);
    check('Tree Update to oak preserves user seed=75 and auto-renames to Oak',oakRow.name==='Oak'&&oakRow.params.seed===75&&oakRow.params.height===10000,oakRow);
    await history('undo');
    const undoneTree=await row(birch.hash);
    check('Tree Update Undo restores Birch name and height',undoneTree.name==='Birch'&&undoneTree.params.height===13000,undoneTree);
    // 7. Camera creation under translated parent keeps exact world pose via balanced tryInverseAffine.
    const par=await create('group','CamParent');
    await call('transform.set',{ids:[par.hash],channel:'position',axis:0,value:250});
    await call('transform.set',{ids:[par.hash],channel:'position',axis:1,value:-120});
    await call('transform.set',{ids:[par.hash],channel:'position',axis:2,value:400});
    const childCam=await create('render','ChildCam',{parent:par.hash});
    const childCamRow=await row(childCam.hash);
    check('Camera created under translated parent stays parented cleanly with finite worldMatrix',
      childCamRow.parent===par.hash&&childCamRow.worldMatrix.every(Number.isFinite),childCamRow);
  });

  add('copy-paste/u4j-unified-duplicate-copy-paste','copy-paste',async()=>{
    const row=async h=>(await inspect()).objects.find(o=>o.hash===h);
    // 1. Empty edit.copy returns {objects:0, roots:0} and empty edit.paste returns {objects:[]} without mutating selection.
    const box=await create('cube','HeroBox');
    await call('scene.select',{ids:[box.hash]});
    const emptyBeforeCopy=await call('edit.paste');
    check('empty clipboard edit.paste returns {objects:[]} preserving selection',
      Array.isArray(emptyBeforeCopy.objects)&&emptyBeforeCopy.objects.length===0&&(await row(box.hash)).selected===true,emptyBeforeCopy);

    const cp=await call('edit.copy');
    check('edit.copy returns {objects:1, roots:1}',cp.objects===1&&cp.roots===1,cp);
    await call('scene.select',{ids:[]});
    const cpEmpty=await call('edit.copy');
    check('empty selection edit.copy returns {objects:0, roots:0} without clobbering clipboard',
      cpEmpty.objects===0&&cpEmpty.roots===0,cpEmpty);

    // 2. Paste uses preserved clipboard, returns {objects:[...]} and Undo/Redo restores exact scene count.
    const p1=await call('edit.paste');
    check('edit.paste installs preserved HeroBox and returns {objects:[1]}',
      Array.isArray(p1.objects)&&p1.objects.length===1&&p1.objects[0].name==='HeroBox'&&p1.objects[0].hash!==box.hash,p1);
    await history('undo');
    check('edit.paste Undo removes pasted HeroBox',(await inspect()).objects.length===1);
    await history('redo');
    check('edit.paste Redo restores pasted HeroBox',(await inspect()).objects.length===2);

    // 3. Unite auto-paste parenting: selecting a translated Unite parents pasted root under Unite keeping world pose.
    const unite=await create('unite','PasteUnite',{params:{resolution:32}});
    await call('transform.set',{ids:[unite.hash],channel:'position',axis:0,value:120});
    await call('scene.select',{ids:[unite.hash]});
    const pUnite=await call('edit.paste');
    check('edit.paste with Unite selected parents pasted root under Unite',
      pUnite.objects?.length===1&&pUnite.objects[0].parent===unite.hash,pUnite);
    await history('undo');
    check('Unite edit.paste Undo removes pasted child',(await inspect()).objects.length===3);

    // 4. CameraTransfer: duplicating an enabled Camera clears enabled on the duplicate.
    const cam=await create('render','MainCam');
    await call('scene.update',{id:cam.hash,enabled:true});
    const dupCam=await call('scene.duplicate',{ids:[cam.hash]});
    check('scene.duplicate disables copied Camera when resident Camera is enabled',
      dupCam.objects?.length===1&&dupCam.objects[0].enabled===false&&(await row(cam.hash)).enabled===true,dupCam);

    // 5. Missing external Instance reference on edit.paste rejects with NOT_FOUND.
    const src=await create('cube','InstSrc');
    const inst=await create('instance','ExtInst',{params:{object:src.hash}});
    await call('scene.select',{ids:[inst.hash]});
    await call('edit.copy');
    await call('scene.delete',{ids:[src.hash]});
    await rejected('edit.paste',{},'NOT_FOUND');
  });

  add('convert/u4k-unified-convert-and-connect','convert',async()=>{
    const row=async h=>(await inspect()).objects.find(o=>o.hash===h)||null;
    // 1. ParamSpline convert keeps GUID & approxAngleDeg (5 deg) across Undo/Redo.
    const circ=await create('circle','FineCirc',{params:{'angle approximation':5}});
    const convC=await call('scene.convert',{id:circ.hash});
    check('ParamSpline convert keeps GUID and editable spline type',
      convC.hash===circ.hash&&convC.type==='spline',convC);
    await history('undo');
    check('ParamSpline convert Undo restores circle',(await row(circ.hash))?.type==='circle');
    await history('redo');
    check('ParamSpline convert Redo restores spline',(await row(circ.hash))?.type==='spline');

    // 2. Unite convert IN-PLACE keeping GUID + external Instance preserves referenced operand!
    await call('scene.new');
    const b1=await create('cube','UB1'),b2=await create('cube','UB2');
    await call('transform.setLiveBatch',{coordinates:'world',items:[{id:b2.hash,matrix:[1,0,0,0,0,1,0,0,0,0,1,0,40,0,0,1]}]});
    const u=await create('unite','U4kUnite',{inputs:[b1.hash,b2.hash],params:{resolution:32}});
    const extInst=await create('instance','KeepB1',{params:{object:b1.hash}});
    const convU=await call('scene.convert',{id:u.hash});
    check('Unite converts in-place keeping GUID and mesh type',
      convU.hash===u.hash&&convU.type==='mesh'&&convU.mesh?.triangles>0,convU);
    const b1After=await row(b1.hash),b2After=await row(b2.hash);
    check('Unite bake preserves externally referenced operand at root and deletes unreferenced operand',
      !!b1After&&b1After.parent===null&&!b2After&&!!(await row(extInst.hash)),{b1After,b2After});
    await history('undo');
    check('Unite convert Undo restores unite and both operands',
      (await row(u.hash))?.type==='unite'&&!!(await row(b2.hash)));
    await history('redo');
    check('Unite convert Redo restores baked mesh',(await row(u.hash))?.type==='mesh'&&!(await row(b2.hash)));

    // 3. Group convert IN-PLACE keeping GUID and preserving BOTH mesh and curve children.
    await call('scene.new');
    const gm=await create('cube','GrpBox'),gs=await create('square','GrpSq');
    const grp=await call('scene.group',{ids:[gm.hash,gs.hash]});
    const convG=await call('scene.convert',{id:grp.hash});
    const gKids=(await inspect()).objects.filter(o=>o.parent===grp.hash);
    check('Group convert keeps GUID and preserves both mesh and spline children',
      convG.hash===grp.hash&&convG.type==='group'&&gKids.some(o=>o.type==='mesh')&&gKids.some(o=>o.type==='spline'),
      {convG,gKids});

    // 4. scene.connect 2 SplinePatches -> 1 SplinePatch with {objects:[...]} envelope + Undo.
    await call('scene.new');
    const c1=await create('cube','P1'),c2=await create('cube','P2');
    await call('transform.setLiveBatch',{coordinates:'world',items:[{id:c2.hash,matrix:[1,0,0,0,0,1,0,0,0,0,1,0,200,0,0,1]}]});
    await call('scene.convert',{id:c1.hash});
    await call('scene.convert',{id:c2.hash});
    const connP=await call('scene.connect',{ids:[c1.hash,c2.hash]});
    check('scene.connect 2 SplinePatches returns {objects:[spline_patch]}',
      connP.objects?.length===1&&connP.objects[0].type==='spline_patch',connP);
    await history('undo');
    check('SplinePatch connect Undo restores both patches',
      (await row(c1.hash))?.type==='spline_patch'&&(await row(c2.hash))?.type==='spline_patch');

    // 5. scene.connect 2 Meshes returns {objects:[mesh]} and rejects non-convertible Light.
    await call('scene.convert',{id:c1.hash});
    await call('scene.convert',{id:c2.hash});
    const connM=await call('scene.connect',{ids:[c1.hash,c2.hash]});
    check('scene.connect 2 Meshes returns {objects:[mesh]}',
      connM.objects?.length===1&&connM.objects[0].type==='mesh'&&connM.objects[0].mesh?.triangles>0,connM);
    const light=await create('infinite','NonConnLight');
    await rejected('scene.connect',{ids:[light.hash]},'UNSUPPORTED');
  });

  add('transactions/u4l-unified-history-and-batch','transactions',async()=>{
    const inspect=()=>call('scene.inspect');
    const row=async h=>(await inspect()).objects.find(o=>o.hash===h)||null;
    const hstat=()=>call('edit.history',{action:'status'});

    // 1. Failing atomic batch preserves pending Redo & restores live state identically on both hosts
    await call('scene.new');
    const a=await create('cube','U4lA'),b=await create('cube','U4lB');
    await call('scene.update',{id:a.hash,name:'U4lA_Edited'});
    await call('edit.history',{action:'undo'});
    const beforeFail=await hstat();
    check('Pre-batch state has pending Redo',beforeFail.redoDepth===1,beforeFail);
    const badBatch=await call('api.batch',{atomic:true,commands:[
      {name:'scene.create',as:'c',args:{type:'cube',name:'TempC'}},
      {name:'scene.update',args:{id:{$ref:'c.hash'},params:{'size x':150}}},
      {name:'material.create',as:'m',args:{name:'TempMat'}},
      {name:'material.rename',args:{material:{$ref:'m.uid'},name:'TempMatRenamed'}},
      {name:'scene.group',args:{ids:[a.hash,{$ref:'c.hash'}]}},
      {name:'scene.update',args:{id:'0'.repeat(32),name:'Missing'}}
    ]});
    check('Failing atomic batch rolls back cleanly with failedIndex 5',
      badBatch.ok===false&&badBatch.atomic===true&&badBatch.rolledBack===true&&
      badBatch.completed===0&&badBatch.failedIndex===5,badBatch);
    const afterFail=await hstat();
    check('Atomic rollback leaves Undo/Redo depths unchanged',
      afterFail.undoDepth===beforeFail.undoDepth&&afterFail.redoDepth===1,afterFail);
    check('Atomic rollback removed temp object and temp material',
      (await inspect()).objects.length===2&&!(await inspect()).materials.some(m=>m.name==='TempMatRenamed'));
    await call('edit.history',{action:'redo'});
    check('Preserved Redo replays cleanly after atomic rollback',(await row(a.hash))?.name==='U4lA_Edited');

    // 1b. Succeeding atomic compound batches [material.create -> material.rename] and
    //     [scene.create(bolt) -> scene.update(params auto-rename) -> scene.update(custom rename)] Undo + Redo cleanly!
    const compoundOk=await call('api.batch',{atomic:true,commands:[
      {name:'material.create',as:'cm',args:{name:'CompoundInit'}},
      {name:'material.rename',args:{material:{$ref:'cm.uid'},name:'CompoundFinal'}},
      {name:'scene.create',as:'cb',args:{type:'bolt'}},
      {name:'scene.update',args:{id:{$ref:'cb.hash'},params:{size:'M8'}}},
      {name:'scene.update',args:{id:{$ref:'cb.hash'},name:'CompoundBolt'}}
    ]});
    check('Compound atomic batch succeeds',compoundOk.ok===true&&compoundOk.completed===5,compoundOk);
    const cbHash=compoundOk.results[2].result.hash;
    await call('edit.history',{action:'undo'});
    check('Compound atomic Undo removes created bolt and material',
      !(await row(cbHash))&&!(await inspect()).materials.some(m=>m.name==='CompoundFinal'));
    await call('edit.history',{action:'redo'});
    check('Compound atomic Redo replays material.create->rename and bolt params->rename cleanly',
      (await row(cbHash))?.name==='CompoundBolt'&&(await row(cbHash))?.params?.size==='M8'&&
      (await inspect()).materials.some(m=>m.name==='CompoundFinal'));

    // 2. Repeated Undo/Redo cycles across compact FHB1 families (param delta, material rename, group, ungroup)
    await call('scene.new');
    await call('edit.history',{action:'clear'});
    const bolt=await create('bolt','U4lBolt');
    await call('scene.update',{id:bolt.hash,params:{size:'M8'}});
    const mat=await call('material.create',{name:'U4lSteel'});
    const matRef=mat.uid||mat.material;
    await call('material.rename',{material:matRef,name:'U4lTitanium'});
    await call('material.assign',{id:bolt.hash,material:matRef});
    const stFull=await hstat();
    const cycleBytes=[];
    for(let cycle=0;cycle<3;cycle++){
      for(let k=0;k<stFull.undoDepth;k++)await call('edit.history',{action:'undo'});
      check(`Cycle ${cycle} Undo reaches empty scene`,(await inspect()).objects.length===0);
      for(let k=0;k<stFull.undoDepth;k++)await call('edit.history',{action:'redo'});
      const boltAfter=await row(bolt.hash),matAfter=(await inspect()).materials.find(m=>m.name==='U4lTitanium');
      check(`Cycle ${cycle} Redo restores bolt size M8 and U4lTitanium material`,
        boltAfter?.params?.size==='M8'&&!!matAfter,{boltAfter,matAfter});
      cycleBytes.push((await hstat()).historyBytes);
    }
    const stAfterCycles=await hstat();
    check('Repeated Undo/Redo cycles across compact FHB1 records incur zero historyBytes drift',
      stAfterCycles.historyBytes<=stFull.historyBytes&&cycleBytes[1]===cycleBytes[0]&&cycleBytes[2]===cycleBytes[0],
      {stFull,stAfterCycles,cycleBytes});

    // 3. No-op commands preserve pending Redo & depths
    await call('edit.history',{action:'undo'});
    const preNoop=await hstat();
    await call('scene.update',{id:bolt.hash,params:{size:'M8'}});
    await call('material.rename',{material:matRef,name:'U4lTitanium'});
    await call('api.batch',{atomic:true,commands:[{name:'scene.inspect'}]});
    const postNoop=await hstat();
    check('No-op edits and read-only atomic batch preserve pending Redo',
      postNoop.undoDepth===preNoop.undoDepth&&postNoop.redoDepth===preNoop.redoDepth,{preNoop,postNoop});

    // 4. Compiled batch reference path parity (array index, leading-zero reject, length reject)
    const okRef=await call('api.batch',{atomic:true,commands:[
      {name:'scene.inspect',as:'s'},
      {name:'scene.update',args:{id:{$ref:'s.objects.0.hash'},name:'ViaIndex0'}}
    ]});
    check('Batch compiled path resolves array index 0',okRef.ok===true&&(await row(bolt.hash))?.name==='ViaIndex0',okRef);
    const badLeadZero=await call('api.batch',{atomic:true,commands:[
      {name:'scene.inspect',as:'s'},
      {name:'scene.update',args:{id:{$ref:'s.objects.00.hash'},name:'Bad'}}
    ]});
    check('Batch compiled path rejects leading-zero array index 00',badLeadZero.ok===false&&badLeadZero.rolledBack===true,badLeadZero);
    const badLen=await call('api.batch',{atomic:true,commands:[
      {name:'scene.inspect',as:'s'},
      {name:'scene.update',args:{id:{$ref:'s.objects.length'},name:'Bad'}}
    ]});
    check('Batch compiled path rejects Array.length',badLen.ok===false&&badLen.rolledBack===true,badLen);
  });

  add('selection/u4m-unified-component-selection','selection',async()=>{
    // 1. Editable Mesh: scene.select validation (including empty components:[]), invert, loop, soft selection, rect validation
    await call('scene.new');
    const grp=await create('group','U4mGrp');
    const meshHash=await mesh();
    const meshObj={hash:meshHash};
    check('Created editable mesh',!!meshHash);
    await rejected('scene.select',{ids:[grp.hash],mode:'vertex',components:[]});
    await rejected('scene.select',{ids:[grp.hash,meshObj.hash],mode:'vertex',components:[]});
    await rejected('scene.select',{ids:[meshObj.hash],mode:'edge',components:[0]});
    await rejected('scene.select',{ids:[meshObj.hash],mode:'edge',components:[]});
    await rejected('scene.select',{ids:[meshObj.hash],mode:'vertex',components:[-1]});
    await rejected('scene.select',{ids:[meshObj.hash],mode:'vertex',components:[99999]});
    const selMesh=await call('scene.select',{ids:[meshObj.hash],mode:'vertex',components:[0,1]});
    check('scene.select accepts valid mesh vertices',selMesh.mode==='vertex',selMesh);
    await call('scene.select',{ids:[meshObj.hash],mode:'vertex',components:[]});
    check('scene.select empty components:[] keeps active mesh owner',(await inspect()).selection.objects.includes(meshObj.hash));

    // selection.soft validation + diagnostics.softSelection parity
    await call('scene.select',{ids:[meshObj.hash],mode:'vertex',components:[0]});
    await rejected('selection.soft',{enabled:true,radius:0});
    await rejected('selection.soft',{enabled:true,radius:-15});
    const softRes=await call('selection.soft',{enabled:true,radius:150});
    check('selection.soft updates enabled & radius',softRes.enabled===true&&softRes.radius===150,softRes);
    const softDiag=await call('diagnostics.softSelection',{id:meshObj.hash,vertices:[0,1]});
    check('diagnostics.softSelection reflects live soft selection config',
      softDiag.enabled===true&&softDiag.radius===150&&Array.isArray(softDiag.weights)&&softDiag.weights.length===2&&softDiag.weights[0]>0.99,softDiag);
    await call('selection.soft',{enabled:false});

    // selection.loop strict edge-key validation
    await rejected('selection.loop',{id:meshObj.hash,edge:'+0:1'});
    await rejected('selection.loop',{id:meshObj.hash,edge:'0:0'});
    await rejected('selection.loop',{id:meshObj.hash,edge:'0:99999'});
    const loopRes=await call('selection.loop',{id:meshObj.hash,edge:'0:1'});
    check('selection.loop finds valid loop edges on mesh',Array.isArray(loopRes.edges)&&loopRes.edges.includes('0:1'),loopRes);

    // selection.rectangle rejects inverted & out-of-viewport rects
    await rejected('selection.rectangle',{rect:[100,100,50,50]});
    await rejected('selection.rectangle',{rect:[-20,-20,50,50]});

    // selection.invert in Object mode is a non-destructive no-op
    await call('scene.select',{ids:[meshObj.hash],mode:'object'});
    const invObj=await call('selection.invert');
    check('selection.invert in Object mode is a non-destructive no-op',
      invObj.mode==='object'&&invObj.objects.length===1&&invObj.objects[0]===meshObj.hash,invObj);

    // 2. Editable SplinePatch: vertex/handle/edge/cell validation, Edge->Vertex conversion via view.set, invert across all 3 modes
    const sq=await create('square','U4mSquare');
    await call('scene.convert',{id:sq.hash});
    const spObj=(await inspect()).objects.find(o=>o.type==='spline');
    check('Converted square yields editable spline',!!spObj);
    const patch=await call('scene.create',{type:'spline_patch',name:'U4mPatch',inputs:[spObj.hash]});
    const spInfo=await call('spline.inspect',{id:patch.hash});
    const vIds=Object.keys(spInfo.data?.vertices||{}),sIds=Object.keys(spInfo.data?.segments||{});
    check('SplinePatch has vertices and segments',vIds.length>=4&&sIds.length>=4,{vIds,sIds});
    await rejected('scene.select',{ids:[patch.hash],mode:'vertex',components:['v:'+vIds[0]]});
    await rejected('scene.select',{ids:[patch.hash],mode:'polygon',components:['cell:+0']});
    await rejected('scene.select',{ids:[patch.hash],mode:'polygon',components:['cell:99']});
    const selHandle=await call('scene.select',{ids:[patch.hash],mode:'vertex',components:[vIds[0],'h:'+sIds[0]+':ha']});
    check('scene.select accepts spline vertex and segment handle',selHandle.mode==='vertex'&&selHandle.components.length===2,selHandle);
    const selCell=await call('scene.select',{ids:[patch.hash],mode:'polygon',components:['cell:0']});
    check('scene.select accepts spline_patch cell:0',selCell.mode==='polygon'&&selCell.components.includes('cell:0'),selCell);
    const invCell=await call('selection.invert');
    check('selection.invert complements SplinePatch polygon cells',invCell.mode==='polygon'&&invCell.components.length===0,invCell);
    const invCellBack=await call('selection.invert');
    check('Second selection.invert restores cell:0',invCellBack.components.includes('cell:0'),invCellBack);

    // Select single spline edge, switch Edge->Vertex via view.set -> endpoint vertices preserved on BOTH hosts!
    await call('scene.select',{ids:[patch.hash],mode:'edge',components:[sIds[0]]});
    await call('view.set',{mode:'vertex'});
    const invAfterSwitch=await call('selection.invert');
    check('view.set Edge->Vertex converts spline segment to its 2 endpoints so invert leaves V-2 vertices',
      invAfterSwitch.mode==='vertex'&&invAfterSwitch.components.length===vIds.length-2,{vCount:vIds.length,invAfterSwitch});
  });

  add('materials/u5a-unified-materials-appearance-uv','materials',async()=>{
    // 1. material.create unnamed default "Material" + aliases + material.rename trim + Default immutability + Undo/Redo
    await call('scene.new');
    const mDef=await call('material.create',{params:{roughness:30,metallic:60}});
    const mDefUid=mDef.uid||mDef.material;
    check('Unnamed material.create defaults to Material on both hosts',
      mDef.name==='Material'&&!!mDefUid,mDef);
    await rejected('material.rename',{material:'Default',name:'CantRenameDefault'});
    await rejected('material.rename',{material:mDefUid,name:'   '});
    const renamed=await call('material.rename',{material:mDefUid,name:'  U5aBrushed  '});
    check('material.rename trims name and preserves uid',
      renamed.name==='U5aBrushed'&&(renamed.uid===mDefUid||renamed.material===mDefUid),renamed);
    await history('undo');
    check('material.rename Undo restores Material',
      (await inspect()).materials.some(m=>m.name==='Material'&&!m.name.includes('U5aBrushed')));
    await history('redo');
    check('material.rename Redo restores U5aBrushed',
      (await inspect()).materials.some(m=>m.name==='U5aBrushed'));

    // 2. Patch surfaces prototype-pollution guard + valid named surface + diagnostics.materials
    const cube=await create('cube','U5aCube');
    await call('scene.convert',{id:cube.hash});
    for(const badName of ['__proto__','constructor','prototype','   ']){
      await rejected('material.surfaces',{id:cube.hash,action:'set',name:badName,cells:[0]});
    }
    await rejected('material.surfaces',{id:cube.hash,action:'set',name:'BadCell',cells:[999]});
    const surfSet=await call('material.surfaces',{id:cube.hash,action:'set',name:'CapTop',cells:[0]});
    check('material.surfaces accepts valid surface name and cell 0',!!surfSet,surfSet);
    await call('material.assign',{id:cube.hash,material:mDefUid,surface:'CapTop'});
    const diag=await call('diagnostics.materials',{id:cube.hash});
    check('diagnostics.materials passes cleanly for valid named surface assignment',
      diag.ok===true&&diag.valid===true&&diag.warningCount===0,diag);

    // 3. Editable mesh: uv.unwrap + uv.inspect + uv.transform + diagnostics.appearance + uv.renderTemplate CSS colors
    await call('scene.convert',{id:cube.hash});
    const uw=await call('uv.unwrap',{id:cube.hash,method:'box'});
    check('uv.unwrap(box) succeeds',!!uw,uw);
    const uvInsp=await call('uv.inspect',{id:cube.hash});
    check('uv.inspect reports unified polygon mesh UV metrics',
      uvInsp.domain==='mesh'&&uvInsp.hasUV===true&&typeof uvInsp.uvArea==='number'&&
      typeof uvInsp.islandCount==='number'&&uvInsp.islandCount>=1&&uvInsp.bounds?.min?.length===2,uvInsp);
    const app0=await call('diagnostics.appearance',{id:cube.hash,corners:[0,1],faces:[0]});
    check('diagnostics.appearance returns exact UV SHA-256, corner samples and material tag reports',
      !!app0.uv&&app0.uv.corners>0&&typeof app0.uv.sha256==='string'&&app0.uv.sha256.length===64&&
      Array.isArray(app0.uv.samples)&&app0.uv.samples.length===2&&
      Array.isArray(app0.materials)&&app0.materials.length>=1&&typeof app0.materials[0].triangles==='number',app0);
    await call('uv.transform',{id:cube.hash,translate:[0.1,0.2],scale:[0.5,0.5]});
    const app1=await call('diagnostics.appearance',{id:cube.hash,corners:[0],faces:[0]});
    check('uv.transform changes diagnostics.appearance UV digest deterministically',
      app1.uv?.sha256&&app1.uv.sha256!==app0.uv.sha256,{before:app0.uv?.sha256,after:app1.uv?.sha256});
    const tpl=await call('uv.renderTemplate',{id:cube.hash,width:128,height:128,background:'#112233',lineColor:'rgb(240 240 255 / 80%)'});
    check('uv.renderTemplate accepts portable CSS colors and returns PNG payload',
      tpl.width===128&&tpl.height===128&&(typeof tpl.pngBase64==='string'||typeof tpl.dataUrl==='string'||typeof tpl.bytes==='number'),tpl);
    await rejected('uv.renderTemplate',{id:cube.hash,width:128,height:128,background:'definitely-not-a-css-color'});
  });

  add('replicas/instance-inspection-empty-first','replicas',async()=>{
    const source=await create('group','Source');
    const body=await mesh(TETRA,'Body');
    await call('scene.update',{id:body,parent:source.hash});
    const tip=await mesh({vertices:[30,0,0,40,0,0,30,10,0],indices:[0,1,2]},'Tip');
    await call('scene.update',{id:tip,parent:source.hash});
    const {hash:id}=await create('instance','Placed copy',{params:{object:source.hash}});
    await call('transform.apply',{ids:[id],position:[0,0,200]});
    const row=()=>object(id);
    const full=async()=>closeVector((await row()).bounds?.max,[40,10,210]);
    check('Bounds include every placed leaf',await full());
    await call('mesh.edit',{id:tip,op:'delete',mode:'polygon',faces:[0],useSelection:false});
    const empty=await call('mesh.inspect',{id:tip});
    check('The editable empty owner retains zero rows',empty.vertexCount===0&&empty.triangleCount===0,empty);
    for(const geometry of [false,true])await rejected('diagnostics.mesh',{id:tip,geometry});
    const inspectCopy=async()=>{
      const info=await row();
      check('Placed bounds and world pose are in millimetres',closeVector(info.bounds?.min,[0,0,200])&&
        closeVector(info.bounds?.max,[10,10,210])&&closeVector(info.worldMatrix.slice(12,15),[0,0,200]),info);
      const copy=await call('mesh.inspect',{id,vertices:[3],faces:[0]});
      check('The visible source supplies IDs and local positions',copy.id===id&&copy.vertexCount===4&&copy.triangleCount===4&&
        info.mesh?.vertices===copy.vertexCount&&info.mesh?.triangles===copy.triangleCount&&
        closeVector(copy.vertices[0].position,[0,0,10])&&closeVector(copy.faces[0].vertices,[0,2,1]),copy);
    };
    await inspectCopy();
    const original=await call('diagnostics.mesh',{id:body,geometry:true});
    for(const geometry of [false,true]){
      const placed=await call('diagnostics.mesh',{id,geometry});
      check('Diagnostics use the selected leaf in world space',placed.vertices===4&&placed.triangles===4&&
        closeVector(placed.bounds.min,[0,0,200])&&closeVector(placed.bounds.max,[10,10,210]),placed);
      if(geometry)check('The placement keeps source-local geometry and volume',
        placed.positionsSHA256===original.positionsSHA256&&placed.indicesSHA256===original.indicesSHA256&&
        closeNumber(placed.signedVolume,original.signedVolume),placed);
    }
    const gap=await call('measure.gap',{from:source.hash,to:id,direction:[0,0,1],mode:'all'});
    check('Projection and closest points agree on the translated instance',closeVector(
      [gap.from.min,gap.from.max,gap.to.min,gap.to.max,gap.gap,gap.closest.distance],[0,10,200,210,190,190]),gap);
    await inspectCopy();
    await history('undo');
    check('Undo restores the second extent',await full());
    await history('redo');
    await inspectCopy();
  });

  add('replicas/u4n-unified-evaluation-consumption-and-diagnostics','replicas',async()=>{
    // 1. Symmetry X+Y with 2 children [A, B]: source-contiguous flatMap order & unified diagnostics.replicas schema
    const sym=await create('symmetry','U4nSym',{params:{X:true,Y:true,Z:false}});
    const a=await create('cube','U4nA',{parent:sym.hash,params:{'size x':20,'size y':20,'size z':20}});
    const b=await create('cube','U4nB',{parent:sym.hash,params:{'size x':20,'size y':20,'size z':20}});
    await call('transform.apply',{ids:[a.hash],position:[20,30,0]});
    await call('transform.apply',{ids:[b.hash],position:[60,70,0]});
    const rep=await call('diagnostics.replicas',{id:sym.hash});
    check('Symmetry X+Y reports count=8, visible=8, mirrored=4, occurrences>=8, triangles>0',
      rep.count===8&&rep.visible===8&&rep.mirrored===4&&rep.occurrences>=8&&rep.triangles>0&&rep.hasActiveGenerators===true,rep);
    // New owners insert at top of parent's children, so authored order under sym is [b, a].
    check('Symmetry X+Y copies are source-contiguous [B,B,B,B,A,A,A,A] in PWA flatMap order',
      rep.copies.length===8&&
      rep.copies.slice(0,4).every(c=>c.source===b.hash)&&
      rep.copies.slice(4,8).every(c=>c.source===a.hash)&&
      Math.abs(rep.copies[1].worldMatrix[12]-60)<1e-6&&Math.abs(rep.copies[1].worldMatrix[13]+70)<1e-6&&
      Math.abs(rep.copies[2].worldMatrix[12]+60)<1e-6&&Math.abs(rep.copies[2].worldMatrix[13]-70)<1e-6&&
      Math.abs(rep.copies[3].worldMatrix[12]+60)<1e-6&&Math.abs(rep.copies[3].worldMatrix[13]+70)<1e-6&&
      Math.abs(rep.copies[5].worldMatrix[12]-20)<1e-6&&Math.abs(rep.copies[5].worldMatrix[13]+30)<1e-6&&
      Math.abs(rep.copies[6].worldMatrix[12]+20)<1e-6&&Math.abs(rep.copies[6].worldMatrix[13]-30)<1e-6&&
      Math.abs(rep.copies[7].worldMatrix[12]+20)<1e-6&&Math.abs(rep.copies[7].worldMatrix[13]+30)<1e-6,rep.copies);
    const sliced=await call('diagnostics.replicas',{id:sym.hash,offset:4,limit:2});
    check('diagnostics.replicas offset/limit slicing keeps full totals and slices copies deterministically',
      sliced.count===8&&sliced.copies.length===2&&sliced.copies.every(c=>c.source===a.hash),sliced);

    // 2. Nested Cloner(Symmetry(Instance(Cube))) with ancestor Group vs Cloner own material + Undo/Redo
    await call('scene.new');
    const src=await create('cube','U4nSrc',{params:{'size x':10,'size y':10,'size z':10}});
    const grp=await create('group','U4nMatGrp');
    const cln=await create('cloner','U4nCln',{parent:grp.hash,params:{type:'matrix','count x':2,'count y':1,'count z':1,'spacing x':50}});
    const innerSym=await create('symmetry','U4nInnerSym',{parent:cln.hash,params:{X:true,Y:false,Z:false}});
    await create('instance','U4nInst',{parent:innerSym.hash,params:{object:src.hash}});
    await call('transform.apply',{ids:[innerSym.hash],position:[0,0,0]});
    const clnRep=await call('diagnostics.replicas',{id:cln.hash});
    check('Nested Cloner(Symmetry(Instance)) produces 4 copies with 2 mirrored',
      clnRep.count===4&&clnRep.visible===4&&clnRep.mirrored===2&&clnRep.copies.every(c=>c.source===src.hash),clnRep);
    await call('scene.update',{id:cln.hash,params:{'count x':3}});
    check('Cloner update scales nested copies to 6',(await call('diagnostics.replicas',{id:cln.hash})).count===6);
    await history('undo');
    check('Cloner Undo restores nested copies to 4',(await call('diagnostics.replicas',{id:cln.hash})).count===4);
    await history('redo');
    check('Cloner Redo restores nested copies to 6',(await call('diagnostics.replicas',{id:cln.hash})).count===6);

    // 3. 10 km shared-ancestor Instance & Spline Object Cloner precision
    await call('scene.new');
    const farRoot=await create('group','FarRoot');
    await call('transform.apply',{ids:[farRoot.hash],position:[1e7,-2e7,3e7]});
    const farBox=await create('cube','FarBox',{parent:farRoot.hash,params:{'size x':10,'size y':10,'size z':10}});
    await call('transform.apply',{ids:[farBox.hash],position:[12.5,0,0],coordinates:'object'});
    const farInst=await create('instance','FarInst',{parent:farRoot.hash,params:{object:farBox.hash}});
    await call('transform.apply',{ids:[farInst.hash],position:[32.5,0,0],coordinates:'object'});
    const farRep=await call('diagnostics.replicas',{id:farInst.hash});
    check('10 km shared-ancestor Instance keeps sub-micron local matrix',
      farRep.count===1&&Math.abs(farRep.copies[0].matrix[12])<1e-6&&Math.abs(farRep.copies[0].worldMatrix[12]-(1e7+32.5))<1e-4,farRep);

    // 4. Clean-empty Boolean vs disabled Boolean + canonical instance.files schema
    const boolOp=await create('boolean','EmptyBool',{params:{op:'intersect'}});
    const ba=await create('cube','BA',{parent:boolOp.hash});
    const bb=await create('cube','BB',{parent:boolOp.hash});
    await call('transform.apply',{ids:[bb.hash],position:[500,0,0]});
    const boolRow=(await call('scene.inspect')).objects.find(o=>o.hash===boolOp.hash);
    check('Clean-empty Boolean intersect completes without error',boolRow&&!boolRow.buildError,boolRow);
    const files=await call('instance.files');
    check('instance.files returns canonical {mounts, instances} envelope',
      files&&Array.isArray(files.mounts)&&Array.isArray(files.instances),files);
  });

  add('modeling/u4o-spline-bevel-outline-tangents-delete','modeling',async()=>{
    // 1. geometry.bevel: reject edges && vertices, structured {id, report, object}, Undo/Redo
    const sq=await create('square','BevelSquare');
    const sp=await call('scene.convert',{id:sq.hash});
    const cage0=(await call('spline.inspect',{id:sp.hash})).data;
    const vIds=Object.keys(cage0.vertices),sIds=Object.keys(cage0.segments);
    await rejected('geometry.bevel',{id:sp.hash,size:5,vertices:[vIds[0]],edges:[sIds[0]]});
    await rejected('geometry.bevel',{id:sp.hash,size:0,vertices:['__no_such_vertex__']});
    const bev=await call('geometry.bevel',{id:sp.hash,size:5,round:true});
    check('geometry.bevel returns canonical {id, report, object}',
      bev&&bev.id===sp.hash&&bev.report&&bev.object&&bev.object.hash===sp.hash,bev);
    const cageBev=(await call('spline.inspect',{id:sp.hash})).data;
    check('geometry.bevel creates rounded corner vertices',Object.keys(cageBev.vertices).length>vIds.length,cageBev);
    await history('undo');
    check('geometry.bevel Undo restores original vertex count',
      Object.keys((await call('spline.inspect',{id:sp.hash})).data.vertices).length===vIds.length);
    await history('redo');
    check('geometry.bevel Redo reapplies rounded corners',
      Object.keys((await call('spline.inspect',{id:sp.hash})).data.vertices).length===Object.keys(cageBev.vertices).length);

    // 2. spline.outline inner=true returns real report + generated + version=2 (no sourceCells)
    const outCage0=(await call('spline.inspect',{id:sp.hash})).data;
    const outSegs=Object.keys(outCage0.segments);
    const outlined=await call('spline.outline',{id:sp.hash,distance:-5,segments:outSegs,inner:true});
    check('spline.outline inner returns id, generated and real report',
      outlined&&outlined.id===sp.hash&&outlined.generated?.segments?.length>0&&
      outlined.generated?.vertices?.length>0&&outlined.generated?.components?.length>0&&
      typeof outlined.report?.backend==='string'&&outlined.report.inputCurves>0&&outlined.report.outputCurves>0,outlined);
    const outCage1=(await call('spline.inspect',{id:sp.hash})).data;
    check('spline.outline inner clears sourceCells and sets version=2',
      !outCage1.sourceCells&&outCage1.version===2,outCage1);

    // 3. spline.tangents rejects legacy aliases and preserves unrelated object selection
    const other=await create('group','UnrelatedSelection');
    await call('scene.select',{ids:[other.hash],mode:'object'});
    const tanV=Object.keys((await call('spline.inspect',{id:sp.hash})).data.vertices)[0];
    await rejected('spline.tangents',{id:sp.hash,vertices:[],action:'soft'});
    await rejected('spline.tangents',{id:sp.hash,vertices:[tanV],action:'smooth'});
    await rejected('spline.tangents',{id:sp.hash,vertices:[tanV],action:'break'});
    const tanRes=await call('spline.tangents',{id:sp.hash,vertices:[tanV],action:'hard'});
    check('spline.tangents returns canonical {id, vertices}',
      tanRes&&tanRes.id===sp.hash&&Array.isArray(tanRes.vertices)&&tanRes.vertices[0]===tanV,tanRes);
    const selAfter=(await inspect()).selection;
    check('spline.tangents does not clobber unrelated object selection',
      selAfter?.objects?.length===1&&selAfter.objects[0]===other.hash,selAfter);

    // 3b. spline.border toggle + idempotent no-op
    const borderSegs=[Object.keys((await call('spline.inspect',{id:sp.hash})).data.segments)[0]];
    await call('spline.border',{id:sp.hash,segments:borderSegs,enabled:true});
    check('spline.border enables boundary flag on target segment',
      (await call('spline.inspect',{id:sp.hash})).data.segments[borderSegs[0]]?.boundary===true);
    await call('spline.border',{id:sp.hash,segments:borderSegs,enabled:true});
    await history('undo');
    check('spline.border repeat call is a no-op (single Undo clears boundary)',
      !(await call('spline.inspect',{id:sp.hash})).data.segments[borderSegs[0]]?.boundary);

    // 4. spline.delete last-segment removal freezes Target pointing to spline
    const aimCube=await create('cube','TargetWatcher');
    await call('transform.apply',{ids:[aimCube.hash],position:[0,0,-200]});
    const loneSp=await create('square','LastSegTarget');
    const loneEd=await call('scene.convert',{id:loneSp.hash});
    await call('transform.apply',{ids:[loneEd.hash],position:[200,0,0]});
    await create('target','AimTarget',{parent:aimCube.hash,params:{object:loneEd.hash}});
    const beforeMat=(await object(aimCube.hash)).matrix;
    const loneSegs=Object.keys((await call('spline.inspect',{id:loneEd.hash})).data.segments);
    const delRes=await call('spline.delete',{id:loneEd.hash,segments:loneSegs});
    check('spline.delete of all segments removes owner',delRes?.removed===true&&!await object(loneEd.hash),delRes);
    const afterMat=(await object(aimCube.hash)).matrix;
    check('spline.delete last-segment freezes active Target world orientation',
      beforeMat.every((v,i)=>closeNumber(v,afterMat[i],1e-3)),{beforeMat,afterMat});

    // 5. mesh.replace masked sourceFaces & authored UV guards + object envelope; mesh.edit lineCut mutual exclusion + object envelope
    const mId=await mesh();
    const {uid:matUid}=await call('material.create',{name:'U4oMaskMat',params:{h:120,s:60,l:50}});
    await call('material.assign',{id:mId,material:matUid,faces:[0]});
    await rejected('mesh.replace',{id:mId,vertices:[0,0,0,100,0,0,0,100,0],indices:[0,1,2]});
    const repOk=await call('mesh.replace',{id:mId,vertices:[0,0,0,100,0,0,0,100,0],indices:[0,1,2],sourceFaces:[0]});
    check('mesh.replace returns {id, changed, object}',repOk?.changed===true&&repOk?.object?.hash===mId,repOk);
    await call('scene.select',{ids:[mId],mode:'vertex'});
    const addPt=await call('mesh.edit',{id:mId,op:'addPoint',edge:'0:1',t:0.5});
    const postAddSel=(await inspect()).selection;
    check('mesh.edit addPoint returns object envelope and selects created vertex in vertex mode',
      addPt?.changed===true&&addPt?.object?.hash===mId&&Number.isInteger(addPt.createdVertex)&&
      postAddSel?.scope==='components'&&postAddSel?.mode==='vertex'&&
      (postAddSel.components?.includes(String(addPt.createdVertex))||
       postAddSel.counts?.[1]===1&&closeVector(postAddSel.bounds?.center,[50,0,0])),
      {addPt,postAddSel});
    await history('undo');
    check('mesh.edit addPoint Undo restores original vertex count',
      (await call('mesh.inspect',{id:mId})).vertexCount===3);
    await rejected('mesh.edit',{id:mId,op:'lineCut',line:[[10,10],[100,100]],faces:[0],edges:['0:1']});

    // 6. stock.audit rejects negative cutterAllowance
    await rejected('stock.audit',{cutterAllowance:-1});
  });

  add('animation/u6a-unified-timeline-curves-morph-physics','animation',async()=>{
    // 1. Keyframe no-op preserves Redo stack and playhead
    const mover=(await create('cube','U6Mover')).hash;
    await call('animation.key',{id:mover,path:'position',frame:0,value:[0,0,0],interpolation:'soft'});
    await call('animation.key',{id:mover,path:'position',frame:30,value:[100,0,0],interpolation:'soft'});
    await history('undo');
    const stBefore=await history('status');
    check('U6a Undo creates Redo entry before no-op key',stBefore.redoDepth===1,stBefore);
    await call('animation.key',{id:mover,path:'position',frame:0,value:[0,0,0],interpolation:'soft'});
    const stAfter=await history('status');
    check('U6a repeat identical animation.key is a no-op preserving Redo',stAfter.redoDepth===1,stAfter);
    await history('redo');

    // 2. Spatial tangent ratio edit + no-op Redo preservation + trajectory parity
    await call('animation.key',{id:mover,path:'position',frame:15,value:[50,25,0],interpolation:'soft'});
    await call('animation.tangent',{id:mover,frame:15,side:'out',vector:[20,0,0]});
    const trj1=await call('animation.trajectory',{id:mover,frame:15});
    const k15=trj1.keys?.find(k=>k.frame===15);
    check('U6a trajectory exposes position key and edited out tangent',
      !!k15&&closeVector(k15.out,[20,0,0],1e-4)&&closeVector(trj1.sample?.position,[50,25,0],1e-4),trj1);
    const samp15=await call('animation.sampleTransforms',{ids:[mover],timeSec:15/60});
    check('U6a sampleTransforms agrees with trajectory at t=0.25s',
      closeVector(samp15.objects?.[0]?.world?.slice(12,15),[50,25,0],1e-4),samp15);

    // 3. Camera Target PSR lock on animated driver
    const cam=(await create('render','U6Cam')).hash;
    await call('transform.apply',{ids:[cam],position:[0,0,200]});
    const tgt=(await create('target','U6Aim',{parent:mover,params:{object:cam}})).hash;
    check('U6a Target created aiming camera at animated mover',typeof tgt==='string');
    const camSamp=await call('animation.sampleTransforms',{ids:[cam],timeSec:0.5});
    check('U6a sampleTransforms evaluates Target-constrained camera at t=0.5s',
      camSamp.objects?.length===1&&camSamp.objects[0].world?.length===16&&camSamp.objects[0].world[0]>0.3&&camSamp.objects[0].world[2]<-0.5,camSamp);

    // 4. Curves view validation (duplicate axes rejected, distinct 2D accepted)
    await call('scene.select',{ids:[mover]});
    await call('curves.view',{open:true,mode:'time'});
    await rejected('curves.view',{mode:'2d',axes:[0,0]});
    const cv=await call('curves.view',{open:true,mode:'2d',axes:[0,1],fit:true});
    check('U6a curves.view accepts distinct 2D axes',cv.mode==='2d',cv);
    await call('curves.view',{open:false});

    // 5. Morph Edit isolation: timeline capped <= 100 and sampleTransforms BUSY
    const morphed=(await create('cube','U6Morph')).hash;
    await call('scene.convert',{id:morphed});
    await call('morph.edit',{id:morphed,action:'create'});
    await call('morph.edit',{id:morphed,action:'add',name:'PoseA'});
    await call('morph.edit',{id:morphed,action:'mode',mode:'Edit'});
    await rejected('animation.seek',{frame:101,includeObjects:false});
    const busyErr=await rejected('animation.sampleTransforms',{ids:[mover],timeSec:0.25});
    check('U6a sampleTransforms rejects with BUSY during Morph Edit',busyErr?.code==='BUSY'||/morph|busy/i.test(busyErr?.message||''),busyErr);
    await call('morph.edit',{id:morphed,action:'mode',mode:'Solve'});
    const postMorphSamp=await call('animation.sampleTransforms',{ids:[mover],timeSec:0.25});
    check('U6a sampleTransforms succeeds after exiting Morph Edit',postMorphSamp.objects?.length===1,postMorphSamp);

    // 6. Physics configure no-op preserves Redo + seek>0 does not step physics + seek 0 resets
    const physSq=(await create('square','U6Phys')).hash;
    await call('scene.convert',{id:physSq});
    await call('physics.configure',{id:physSq,enabled:true,defaultMass:1,gravity:[0,-100,0],damping:0,substeps:1});
    const step1=await call('physics.step',{id:physSq,dt:0.25});
    check('U6a physics.step advances simulation',step1.step===1&&step1.maxDisplacement>1,step1);
    await call('animation.seek',{frame:10,includeObjects:false});
    const afterSeek10=await call('physics.inspect',{id:physSq});
    check('U6a seeking to frame>0 never steps physics',afterSeek10.step===1,afterSeek10);
    await call('animation.seek',{frame:0,includeObjects:false});
    const afterSeek0=await call('physics.inspect',{id:physSq});
    check('U6a seeking to frame 0 resets physics state',afterSeek0.step===0,afterSeek0);
    await call('physics.configure',{id:physSq,substeps:2});
    await history('undo');
    const physRedoBefore=await history('status');
    await call('physics.configure',{id:physSq,enabled:true,defaultMass:1,gravity:[0,-100,0],damping:0,substeps:1});
    const physRedoAfter=await history('status');
    check('U6a physics.configure no-op preserves Redo stack',physRedoAfter.redoDepth===physRedoBefore.redoDepth&&physRedoAfter.redoDepth>=1,physRedoAfter);
    // Float64 mm<->m round-trip NoOp check (0.3 * 0.001 * 1000.0)
    await call('physics.configure',{id:physSq,groundY:0.3});
    await call('physics.configure',{id:physSq,groundY:0.6});
    await history('undo');
    const physRoundBefore=await history('status');
    await call('physics.configure',{id:physSq,groundY:0.3});
    const physRoundAfter=await history('status');
    check('U6a physics.configure mm<->m round-trip NoOp preserves Redo',physRoundAfter.redoDepth===physRoundBefore.redoDepth&&physRoundAfter.redoDepth>=1,physRoundAfter);
    await call('physics.configure',{id:physSq,groundY:null});
    await roundtrip();
    const afterRt=await call('physics.inspect',{id:physSq});
    check('U6a physics config survives HASH roundtrip',afterRt.config?.substeps===1&&afterRt.config?.defaultMass===1,afterRt);
  });

  add('io/u7a-hash-subset-share-export-parity','io',async()=>{
    // 1. scene.share -> scene.new -> scene.open({url}) & scene.merge({url}) through unified core
    const src=(await create('cube','U7Source')).hash;
    await call('transform.apply',{ids:[src],position:[40,0,0]});
    const grp=(await create('group','U7OuterGroup')).hash;
    await call('transform.apply',{ids:[grp],position:[0,30,0]});
    const inst=(await create('instance','U7Inst',{parent:grp,params:{object:src}})).hash;
    await call('transform.apply',{ids:[inst],position:[0,0,15]});
    const beforeInstWorld=(await object(inst)).worldMatrix;

    const shared=await call('scene.share');
    check('U7a scene.share produces canonical #scene=v1. URL',
      typeof shared?.url==='string'&&shared.url.includes('#scene=v1.'),shared);
    await call('scene.new');
    check('U7a scene.new resets document cleanly',(await inspect()).objects.length===0);
    await call('scene.open',{url:shared.url});
    const afterOpen=(await inspect()).objects;
    check('U7a scene.open({url}) restores all 3 objects',afterOpen.length===3,afterOpen);
    await rejected('scene.open',{url:shared.url+'&scene=v1.dup'});
    const liveObjs=(await inspect()).objects;
    const liveInst=liveObjs.find(o=>o.name==='U7Inst');
    check('U7a found restored Instance for subset export',!!liveInst,liveObjs);

    // 2. Partial HASH export (ids=[inst]) pulls in source dependency, promotes inst to root keeping world frame, and supports chunked read + range rejection
    const exp=await call('scene.export',{format:'hash',ids:[liveInst.hash],transfer:true,includeData:true});
    const tid=exp?.transfer?.id||exp?.id;
    check('U7a subset scene.export returns valid bytes and transfer id',
      typeof exp?.base64==='string'&&exp.base64.length>16&&typeof tid==='string',exp);
    const totalBytes=exp.bytes??decode64(exp.base64).length;
    const chunk=await call('scene.export.read',{id:tid,offset:0,length:totalBytes+64});
    check('U7a scene.export.read clamps length cleanly at EOF',
      chunk?.eof===true&&chunk?.base64===exp.base64,chunk);
    await rejected('scene.export.read',{id:tid,offset:totalBytes+1,length:1});
    await call('scene.export.release',{id:tid});

    // Re-open exported subset and verify promoted root + Instance source dependency preserved
    await call('scene.open',{name:'u7a-subset.hash',base64:exp.base64});
    const subObjs=(await inspect()).objects;
    const subInst=subObjs.find(o=>o.name==='U7Inst');
    const subSrc=subObjs.find(o=>o.name==='U7Source');
    check('U7a subset export includes Instance source dependency and excludes outer Group',
      subObjs.length===2&&!!subInst&&!!subSrc&&!subObjs.some(o=>o.name==='U7OuterGroup'),subObjs);
    check('U7a subset export promotes child to root preserving world placement',
      !subInst.parent&&closeVector(subInst.worldMatrix.slice(12,15),beforeInstWorld.slice(12,15),1e-4),
      {subWorld:subInst?.worldMatrix,beforeInstWorld});

    // 3. Export & file request rejection checks
    await rejected('scene.file.request',{action:'invalid_action'});
    await rejected('scene.export',{format:'invalid_fmt'});
  });

  add('data/u9a-unified-docs-fields-author-plugin-control','data',async()=>{
    // 1. Documentation: canonical <epoch>:<revision> version token, whitespace normalization, CAS, surrogate-split & inspect
    const d0=await call('docs.get');
    check('U9a docs.get emits canonical <epoch>:<revision> version token',
      typeof d0.version==='string'&&/^[^:]+:(?:0|[1-9]\d*)$/.test(d0.version),d0);
    const cube=(await create('cube','U9Box')).hash;
    await call('docs.create',{text:'Hello 😀\nObject: '+cube+'\nObject: '+'f'.repeat(32)+'\nObject: bad',version:d0.version});
    await rejected('docs.update',{text:'stale',version:d0.version});
    const d1=await call('docs.get');
    check('U9a docs.create advances version within epoch',d1.version!==d0.version&&d1.version.includes(':'),d1);
    const insp=await call('docs.inspect');
    check('U9a docs.inspect reports present/missing/invalid reference statuses',
      Array.isArray(insp.references)&&insp.references.map(r=>r.status).join(',')==='present,missing,invalid',insp);
    await rejected('docs.replace',{start:6,end:7,expected:'\ud83d',text:'x',version:d1.version});
    await call('docs.update',{text:' \t\u00a0\u3000\n ',version:d1.version});
    const dWs=await call('docs.get');
    check('U9a whitespace-only doc normalizes to empty string',dWs.text==='',dWs);
    await call('scene.new');
    const dNew=await call('docs.get');
    check('U9a scene.new mints a new doc epoch',
      dNew.version.slice(0,dNew.version.lastIndexOf(':'))!==d0.version.slice(0,d0.version.lastIndexOf(':')),
      {before:d0.version,after:dNew.version});

    // 2. Fields: unified descriptor projection, readBatch & CAS write
    const box=(await create('cube','U9FieldBox')).hash;
    const fl=await call('fields.list',{owner:box});
    const sx=fl.fields.find(f=>f.id==='param:size x');
    check('U9a fields.list projects unified descriptor metadata',
      sx?.access==='read-write'&&sx?.phase==='authoring'&&sx?.unit==='mm'&&sx?.unitKnown===true&&sx?.availability==='available',sx);
    const rb=await call('fields.readBatch',{reads:[{owner:box,field:'name'},{owner:'0'.repeat(32),field:'name'}]});
    check('U9a fields.readBatch returns available + missing-owner in order',
      rb.items?.length===2&&rb.items[0].availability==='available'&&rb.items[1].availability==='missing-owner',rb);
    const w0=await call('fields.write',{writes:[{owner:box,field:'param:size x',value:77,epoch:sx.epoch,revision:sx.revision}]});
    check('U9a fields.write commits and advances revision',w0[0]?.value===77&&w0[0]?.revision!==sx.revision,w0);
    await rejected('fields.write',{writes:[{owner:box,field:'param:size x',value:88,epoch:sx.epoch,revision:sx.revision}]});

    // 3. AuthorData: CAS replace + retired tombstone permanence across Undo
    const a0=await call('authorData.get',{owner:'scene'});
    const recId='a'.repeat(32);
    const a1=await call('authorData.replace',{
      owner:'scene',expected:{epoch:a0.epoch,revision:a0.data.revision},
      records:[{id:recId,revision:0,name:'U9Note',kind:'opaque',payload:{format:'frame.u9',version:1,data:{k:1}},refs:[{kind:'object',owner:box}]}]
    });
    const ai=await call('authorData.inspect',{owner:'scene'});
    check('U9a authorData.inspect resolves object reference as available',
      ai.references?.length===1&&ai.references[0].status==='available',ai);
    const a2=await call('authorData.replace',{
      owner:'scene',expected:{epoch:a1.epoch,revision:a1.data.revision},records:[]
    });
    check('U9a removing author record retires its ID permanently',
      Array.isArray(a2.data.retired)&&a2.data.retired.includes(recId),a2);
    await history('undo');
    await history('redo');
    const aAfter=await call('authorData.get',{owner:'scene'});
    await rejected('authorData.replace',{
      owner:'scene',expected:{epoch:aAfter.epoch,revision:aAfter.data.revision},
      records:[{id:recId,revision:0,name:'Reuse',kind:'opaque',payload:{format:'frame.u9',version:1,data:null},refs:[]}]
    });

    // 4. Tags, Plugins & Scene Control single-registration command contract
    const tl=await call('tag.list');
    check('U9a tag.list returns canonical tag catalog',!!tl&&typeof tl==='object',tl);
    const pl=await call('plugins.list');
    check('U9a plugins.list returns array',Array.isArray(pl),pl);
    const pd=await call('programs.describe');
    const pdFormat=pd?.descriptor?.format??pd?.format, pdVersion=pd?.descriptor?.version??pd?.version;
    check('U9a programs.describe reports frame.scene-control v1',pdFormat==='frame.scene-control'&&pdVersion===1,pd);
    const ps=await call('programs.status');
    check('U9a programs.status reports instances and contexts arrays',Array.isArray(ps?.instances)&&Array.isArray(ps?.contexts),ps);
    await rejected('programs.panel',{action:'invalid_panel_action'});
    await rejected('programs.surfaces',{action:'update'});
    await rejected('programs.surfaces',{action:'invalid_surface_action'});
  });

  add('views/u8a-unified-views-origin-diagnostics','behavior',async()=>{
    await call('scene.new');
    const cube=await create('cube','OriginCube',{params:{'size x':100,'size y':100,'size z':100}});
    await call('transform.set',{ids:[cube.hash],axis:0,value:12000000,channel:'position',coordinates:'world'});

    // 1. Cycle canonical shading modes & verify view.set Q/S mutual exclusion + UV clears pivot
    const v1=await call('view.set',{index:0,single:true,shading:'solid-wire',snap:true,quantize:true,pivot:true});
    check('U8a view.set applies shading mode on view 0',v1.shading==='solid-wire'&&v1.index===0,v1);
    await rejected('view.set',{focus:cube.hash,focusSelection:true});
    await rejected('view.set',{index:99});
    await rejected('view.set',{shading:'nonexistent-mode'});

    // 2. Focus cube at 12 km and verify projection + diagnostics.frame Floating Origin metadata
    await call('view.set',{index:0,focus:cube.hash});
    const proj=await call('view.project',{point:[12000050,50,50]});
    check('U8a view.project projects 12 km cube center cleanly',proj.visible&&Array.isArray(proj.screen)&&proj.screen.every(Number.isFinite),proj);
    const df=await call('diagnostics.frame',{frames:1});
    check('U8a diagnostics.frame reports canonical floatingOrigin with 128 m radiusMm',
      df.floatingOrigin&&df.floatingOrigin.radiusMm===128000&&Array.isArray(df.floatingOrigin.origin)&&df.floatingOrigin.origin.length===3,df);

    // 3. Camera animation navigation lock blocks view.set focus on view 0, allows shading & ortho view 1
    const cam=await create('render','AnimCam');
    await call('animation.key',{id:cam.hash,path:'position',frame:0,value:[0,200,500]});
    await rejected('view.set',{index:0,focusSelection:true});
    const shAllowed=await call('view.set',{index:0,shading:'solid-isoparms'});
    check('U8a shading edit stays allowed on animation-locked view 0',shAllowed.shading==='solid-isoparms',shAllowed);
    const orthoFocus=await call('view.set',{index:1,focus:cube.hash});
    check('U8a ortho view 1 focus succeeds while view 0 is animation-locked',orthoFocus.index===1,orthoFocus);

    // 4. Unified diagnostics.normals with explicit corners & OOB rejection
    const nrm=await call('diagnostics.normals',{id:cube.hash,corners:[0,1,2]});
    const nSamples=nrm.samples||nrm.cornerSamples;
    check('U8a diagnostics.normals returns 3 finite unit samples',
      Array.isArray(nSamples)&&nSamples.length===3&&nrm.invalidAliases===0,nrm);
    await rejected('diagnostics.normals',{id:cube.hash,corners:[999999]});

    // 5. Render lifecycle & invalid export kind rejection
    const ri=await call('render.inspect');
    check('U8a render.inspect reports renderer state',typeof ri.running==='boolean',ri);
    await rejected('render.export',{kind:'not-a-valid-kind'});
  });

  add('collab/u10a-unified-collab-describe-and-uv-window','behavior',async()=>{
    await call('scene.new');
    const cube=await create('cube','CollabCube',{params:{'size x':60,'size y':60,'size z':60}});

    // 1. Canonical app.describe metadata (version, units, 11 notes)
    const desc=await call('app.describe');
    check('U10a app.describe exposes canonical version, units and 11 notes',
      desc.version==='1.3.0'&&desc.units==='millimetres; rotation degrees; screen CSS pixels'&&
      Array.isArray(desc.notes)&&desc.notes.length===11,desc);

    // 2. Unified CollabStore join, Unicode whitespace rejection, claim precedence, overlap, private message & run replay
    await rejected('collab.join',{name:'\u3000'});
    const j1=await call('collab.join',{name:'Agent1',task:'u10a'});
    const j2=await call('collab.join',{name:'Agent2',task:'verify'});
    const s1=j1.participant.id,s2=j2.participant.id;
    try{
      // Duplicate missing IDs must fail with INVALID_ARGUMENT (before NOT_FOUND) on BOTH hosts
      let dupCode='';
      try{await call('collab.claim',{session:s1,ids:['deadbeefdeadbeefdeadbeefdeadbeef','deadbeefdeadbeefdeadbeefdeadbeef']});}
      catch(e){dupCode=e.code||String(e.message||'');}
      check('U10a collab.claim rejects duplicate missing IDs with INVALID_ARGUMENT before NOT_FOUND',
        dupCode==='INVALID_ARGUMENT',dupCode);

      const cl1=await call('collab.claim',{session:s1,ids:['scene']});
      const cl2=await call('collab.claim',{session:s2,ids:[cube.hash]});
      check('U10a collab.claim computes advisory ancestor overlap identically',
        cl1.advisory===true&&cl2.overlapCount===1&&cl2.overlaps[0].id===cl1.claim.id,{cl1,cl2});

      const beforeMsg=(await call('collab.participants')).cursor;
      const msg=await call('collab.message',{session:s1,to:s2,text:'u10a-private'});
      const pubEv=await call('collab.events',{after:beforeMsg,limit:100});
      const privEv=await call('collab.events',{session:s2,after:beforeMsg,limit:100});
      check('U10a private message advances public cursor without leaking contents',
        msg.delivered===true&&pubEv.nextCursor>=msg.cursor&&
        !pubEv.events.some(e=>e.type==='message')&&
        privEv.events.some(e=>e.type==='message'&&e.text==='u10a-private'),{msg,beforeMsg,pubLen:pubEv.events.length,privLen:privEv.events.length});

      const run1=await call('collab.run',{session:s1,requestId:'u10a-req-1',name:'scene.inspect',args:{}});
      const runReplay=await call('collab.run',{session:s1,requestId:'u10a-req-1',name:'scene.inspect',args:{}});
      check('U10a collab.run replays identical receipt for matching SHA-256 signature',
        run1.state==='complete'&&runReplay.state==='complete'&&runReplay.startedAt===run1.startedAt,{run1,runReplay});
      await rejected('collab.run',{session:s1,requestId:'u10a-req-1',name:'app.describe',args:{}});
    }finally{
      await call('collab.leave',{session:s1}).catch(()=>{});
      await call('collab.leave',{session:s2}).catch(()=>{});
    }

    // 3. Canonical uv.window status (retired final desktop shadow override)
    const uvw=await call('uv.window',{action:'status'});
    check('U10a uv.window status returns boolean open state',typeof uvw.open==='boolean',uvw);
  });

  add('parity/u11-mesh-diagnostics-transport-physics','behavior',async()=>{
    // 1. mesh.create validation + diagnostics.mesh Kahan signedVolume & SHA-256
    const cubeVerts=[0,0,0, 10,0,0, 10,10,0, 0,10,0, 0,0,10, 10,0,10, 10,10,10, 0,10,10];
    const cubeIdx=[0,2,1, 0,3,2, 4,5,6, 4,6,7, 0,1,5, 0,5,4, 2,3,7, 2,7,6, 0,4,7, 0,7,3, 1,2,6, 1,6,5];
    await rejected('mesh.create',{vertices:[0,0,0,10,0,0,0,10,0],indices:[0,1,9]});
    await rejected('mesh.create',{vertices:[0,0,0,10,0,0,0,10,0],indices:[0,1,2],creaseAngle:250});
    const m=await call('mesh.create',{name:'U11Cube',vertices:cubeVerts,indices:cubeIdx,creaseAngle:44});
    const dm=await call('diagnostics.mesh',{id:m.hash,geometry:true});
    check('U11 diagnostics.mesh computes exact Kahan signedVolume and 64-hex SHA-256 digests',
      dm.finite===true&&dm.indicesValid===true&&Math.abs(dm.signedVolume-1000)<1e-6&&
      /^[a-f0-9]{64}$/.test(dm.positionsSHA256)&&/^[a-f0-9]{64}$/.test(dm.indicesSHA256),dm);

    // 2. animation.loop / animation.play / animation.pause structured timeline status
    const lpOn=await call('animation.loop',{enabled:true});
    const pl=await call('animation.play',{});
    const ps=await call('animation.pause',{});
    const lpOff=await call('animation.loop',{enabled:false});
    check('U11 animation transport commands return structured playing/loop status',
      lpOn.loop===true&&pl.playing===true&&ps.playing===false&&ps.loop===true&&lpOff.loop===false,
      {lpOn,pl,ps,lpOff});

    // 3. physics.inspect + physics.reset structured counts
    const sq=await create('square','U11PhysSq');
    const ed=await call('scene.convert',{id:sq.hash});
    const targetId=ed.hash||sq.hash;
    await call('physics.configure',{id:targetId,enabled:true,defaultMass:0});
    const insp=await call('physics.inspect',{id:targetId});
    const rst=await call('physics.reset',{id:targetId});
    const rstAll=await call('physics.reset',{});
    check('U11 physics.inspect and physics.reset report identical vertex/dynamic/pinned counts and reset list',
      insp.vertexCount>=4&&insp.dynamicVertices===0&&insp.pinnedVertices===insp.vertexCount&&
      rst.vertexCount===insp.vertexCount&&Array.isArray(rstAll.reset)&&rstAll.reset.includes(targetId),
      {insp,rst,rstAll});
  });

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
  }

  for(const value of [0,1e-9,1e9,123.25])add('fields/numeric-CAS/'+value,'fields',async()=>{
    const {hash:owner}=await create('unite','Numeric fields',{params:{smoothing:5}});
    const field='param:smoothing',read=()=>call('fields.read',{owner,field});
    const write=({epoch,revision},value)=>({writes:[{owner,field,value,epoch,revision}]});
    const initial=await read();
    await call('fields.write',write(initial,value));
    const first=await read();
    check('numeric field keeps the authored value',first.value===value,first);
    await rejected('fields.write',write(first,-123.25));
    await call('fields.write',write(first,42));
    await rejected('fields.write',write(first,43));
    check('a stale revision cannot overwrite an accepted field',(await read()).value===42);
    await history('undo');
    check('Undo restores the authored field value',(await read()).value===value);
    await history('undo');
    check('Undo restores the original field value',(await read()).value===initial.value);
    await history('undo');
    await rejected('fields.read',{owner,field});
    await rejected('fields.list',{owner});
  });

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

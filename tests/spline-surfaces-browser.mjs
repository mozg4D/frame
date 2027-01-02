import {isMainModule, runBrowserSuite, createCapturedConsole, createScopedProcess, finalizeCapturedScript, pluginEnabled} from "./test-policy.mjs";
import assert from "node:assert/strict";
import {gunzipSync} from "node:zlib";
import {readFile, writeFile, mkdir} from "node:fs/promises";
import {readyWithDiagnostics as ready} from "../tools/browser.mjs";
import {createHash} from "node:crypto";
import {extractStatement} from "./source-extract.mjs";

// Spline topology edits
function cageWithOverlappingSpans(base,source,target){
  const old=structuredClone(base);
  for(const e of Object.values(old.segments)){
    if(e.a===source)e.a=target;
    if(e.b===source)e.b=target;
  }
  for(const q of old.sequences)if(q.first===source)q.first=target;
  delete old.vertices[source];
  return old;
}

async function splineTopologyEditChecks(){
  const {loadActualBrowserFrameWasmCore}=await import('./wasm-browser-core.mjs');
  globalThis.frameWasm=await loadActualBrowserFrameWasmCore();
  const html=await readFile(new URL('../index.html',import.meta.url),'utf8');
  const K=Function('return ('+html.match(/<script id="frame-spline-kernel"[^>]*>([\s\S]*?)<\/script>/)[1]+')')()();
  const checks=[],check=(name,fn)=>{fn();checks.push({name,pass:true});};
  function chain(count,closed=false){
    const data=K.createSplineData(),seq=K.addSplineSequence(data,closed),v=[],s=[];
    for(let i=0;i<count;i++)v.push(K.addSplineVertex(data,closed?[50*Math.cos(2*Math.PI*i/count),50*Math.sin(2*Math.PI*i/count),0]:[10*i,i%2,0]));
    for(let i=0;i<count-Number(!closed);i++)s.push(K.addSplineSegment(data,seq,v[i],v[(i+1)%count]));
    return {data,v,s,seq};
  }
  function valid(data){
    const result=K.validateSpline(data);assert.deepEqual(result.errors,[]);
    assert.deepEqual(data.sequences.flatMap(q=>q.segments).sort(),Object.keys(data.segments).sort());
  }
  check('Deleting interior runs preserves endpoints, exterior cubic handles, Border and accuracy',()=>{
    const {data,v,s}=chain(7);
    data.segments[s[0]].ha=[2,3,0];data.segments[s[3]].hb=[-1,2,0];
    data.segments[s[2]].boundary=true;data.segments[s[1]].approximation={angle:3};
    K.deleteSplineElements(data,{vertices:[v[3],v[1],v[2],v[5]]});
    valid(data);assert.deepEqual(Object.keys(data.vertices),[v[0],v[4],v[6]]);
    const [a,b]=data.sequences[0].segments.map(id=>data.segments[id]);
    assert.deepEqual([a.a,a.b,b.a,b.b],[v[0],v[4],v[4],v[6]]);
    assert.deepEqual([a.ha,a.hb,a.boundary,a.approximation.angle],[[2,3,0],[-1,2,0],true,3]);
  });
  check('Closed runs wrap across the first point and collapse cleanly to one straight edge',()=>{
    const {data,v}=chain(6,true);
    K.deleteSplineElements(data,{vertices:[v[5],v[0]]});valid(data);
    assert.equal(data.sequences.length,1);assert.equal(data.sequences[0].closed,true);
    assert.equal(data.sequences[0].segments.length,4);
    K.deleteSplineElements(data,{vertices:[v[1],v[2]]});valid(data);
    assert.equal(Object.keys(data.segments).length,1);assert.equal(data.sequences[0].closed,false);
    K.deleteSplineElements(data,{vertices:[v[3]]});valid(data);assert.deepEqual(data.sequences,[]);
  });
  check('Explicit edge cuts and deleted junctions leave gaps',()=>{
    const {data,v,s}=chain(8);
    const spur=K.addSplineVertex(data,[0,5,0]);K.addSplineSegment(data,K.addSplineSequence(data),v[5],spur);
    K.deleteSplineElements(data,{vertices:[v[2],v[5]],segments:[s[2]]});valid(data);
    assert.deepEqual(Object.keys(data.segments),[s[0],s[3],s[6]]);
    assert.deepEqual(data.sequences.map(q=>q.segments),[[s[0]],[s[3]],[s[6]]]);
  });
  check('Two reversed sequence ends join through their shared degree-two point',()=>{
    const {data,v,s}=chain(2),c=K.addSplineVertex(data,[20,0,0]);
    K.addSplineSegment(data,K.addSplineSequence(data),c,v[1],[1,2,0]);
    data.segments[s[0]].ha=[3,4,0];K.deleteSplineElements(data,{vertices:[v[1]]});valid(data);
    const [e]=Object.values(data.segments);assert.deepEqual([e.a,e.b,e.ha,e.hb],[v[0],c,[3,4,0],[1,2,0]]);
  });
  check('Dissolving exact subdivisions reconstructs the cubic, including a stationary join',()=>{
    for(const stationary of [false,true]){
      const {data,v,s}=chain(2),edge=data.segments[s[0]];
      if(stationary){data.vertices[v[0]]=[-1,0,0];data.vertices[v[1]]=[1,0,0];edge.ha=[2,0,0];edge.hb=[-2,0,0];}
      else{edge.ha=[3,8,0];edge.hb=[-1,-2,4];}
      const original=K.segmentPoints(data,edge),a=K.splitSplineSegment(data,edge.id,stationary?.5:.23),b=K.splitSplineSegment(data,a.right,.61);
      K.deleteSplineElements(data,{vertices:[b.vertex,a.vertex]});valid(data);
      const [bridge]=Object.values(data.segments),restored=K.segmentPoints(data,bridge);
      assert.ok(restored.every((p,i)=>p.every((x,k)=>Math.abs(x-original[i][k])<1e-12)));
    }
  });
  check('Weld keeps the destination span and its sequence, and preserves distinct curved parallel arcs',()=>{
    const {data,v,s}=chain(2),moving=K.addSplineVertex(data,data.vertices[v[1]]);
    const duplicate=K.addSplineSegment(data,K.addSplineSequence(data),moving,v[0]),arc=K.addSplineSegment(data,K.addSplineSequence(data),moving,v[0],[0,2,0]);
    data.segments[duplicate].boundary=true;
    K.weldSplineVertices(data,v[1],moving);valid(data);assert.deepEqual(Object.keys(data.segments),[s[0],arc]);
    assert.equal(data.segments[s[0]].boundary,true);assert.equal(data.segments[arc].a,v[1]);
  });
  check('Closing a single curved span retains its finite-area lobe',()=>{
    const {data,v,s}=chain(2),edge=data.segments[s[0]];
    edge.ha=[15,5,0];edge.hb=[-2,13,0];K.weldSplineVertices(data,v[0],v[1]);valid(data);
    assert.equal(data.sequences.length,1);assert.equal(data.sequences[0].closed,true);
    assert.equal(data.sequences[0].segments.length,2);
    assert.equal(K.buildSplineSurface.resolve(data).fills.length,1);
  });
  check('Every directed cube weld retains exactly the surviving face boundaries and a closed oriented mesh',()=>{
    const cube=frameWasm.splinePrimitive('cube',{'size x':30,'size y':55,'size z':80},true).data,ids=Object.keys(cube.vertices);
    const corners=(data,f)=>f.loops[0].map(ref=>data.segments[ref.edge][ref.reversed?'b':'a']);
    const faces=K.buildSplineSurface.resolve(cube).fills.map(f=>corners(cube,f));
    for(const target of ids)for(const source of ids){
      if(source===target)continue;
      const data=structuredClone(cube);K.weldSplineVertices(data,target,source);valid(data);
      // Opposite corners of the same face fold its two sides back on themselves.
      const expected=faces.filter(face=>!face.includes(source)||face[(face.indexOf(source)+2)%4]!==target)
        .map(face=>[...new Set(face.map(id=>id===source?target:id))]);
      const surface=K.buildSplineSurface(data),mesh=surface.report.meshValidation;
      assert.deepEqual(surface.cells.map(f=>corners(data,f).sort().join('|')).sort(),expected.map(face=>face.sort().join('|')).sort());
      assert.equal(surface.report.closed,true);assert.ok(mesh.volume>0);
      assert.deepEqual([mesh.boundaryEdges,mesh.nonManifoldEdges,mesh.windingErrors,mesh.degenerate],[0,0,0,0]);
    }
  });
  check('A pinched component can coexist with an open sheet, and marked rims stay open',()=>{
    const cube=frameWasm.splinePrimitive('cube',{'size x':30,'size y':55,'size z':80},true).data,ids=Object.keys(cube.vertices);
    K.weldSplineVertices(cube,ids[0],ids[7]);
    const isolated=K.buildSplineSurface.resolve(cube);
    assert.equal(isolated.diagnostics.pinchedVertices,1);assert.equal(isolated.diagnostics.vertexManifold,false);
    const corners=[[200,0,0],[250,0,0],[250,50,0],[200,50,0]].map(p=>K.addSplineVertex(cube,p)),q=K.addSplineSequence(cube,true);
    const rim=corners.map((v,i)=>K.addSplineSegment(cube,q,v,corners[(i+1)%4]));
    const combined=K.buildSplineSurface.resolve(cube);
    assert.deepEqual(combined.boundaryEdges.sort(),rim.sort());assert.equal(combined.fills.length,7);
    for(const e of Object.values(cube.segments))if(![e.a,e.b].includes(ids[0]))e.boundary=true;
    const open=K.buildSplineSurface.resolve(cube);
    assert.equal(open.diagnostics.pinchedVertices,0);assert.equal(open.fills.filter(f=>f.sides===3).length,6);
  });
  check('Previously welded cages resolve coincident spans without modifying their authored records',()=>{
    const cube=frameWasm.splinePrimitive('cube',{'size x':30,'size y':55,'size z':80},true).data,ids=Object.keys(cube.vertices);
    const data=cageWithOverlappingSpans(cube,ids[0],ids[3]),original=structuredClone(data);
    const result=K.buildSplineSurface(data);
    assert.equal(result.cells.length,5);assert.equal(result.report.topologyDiagnostics.coincidentSpans,2);
    assert.equal(result.report.meshValidation.boundaryEdges,0);assert.deepEqual(data,original);
  });
  return {pass:true,checks};
}

async function splineTopologyBrowserChecks(page){
  const call=(name,args={})=>page.evaluate(([name,args])=>frameAI.call(name,args),[name,args]);
  const data=async id=>(await call('spline.inspect',{id})).data,checks=[],timings=[];
  const check=async(name,fn)=>{await fn();checks.push({name,pass:true});};
  const digest=id=>call('diagnostics.mesh',{id,geometry:true});
  const signature=g=>[g.positionsSHA256,g.indicesSHA256];
  const checkClosed=async id=>{
    const defects=await page.evaluate(async id=>{
      const {indices}=await frameEngine.readGeometry(id),edges=new Map();
      for(let i=0;i<indices.length;i+=3)for(let k=0;k<3;k++){
        const a=indices[i+k],b=indices[i+(k+1)%3],key=Math.min(a,b)+':'+Math.max(a,b);
        const counts=edges.get(key)||[0,0];counts[Number(a<b)]++;edges.set(key,counts);
      }
      return [...edges.values()].filter(([a,b])=>a!==1||b!==1).length;
    },id);
    assert.equal(defects,0);
  };
  const timed=async(name,fn)=>{const at=performance.now();await fn();const ms=performance.now()-at;timings.push({name,ms,limit:2500});assert.ok(ms<2500,name+' took '+ms+' ms');};
  await call('scene.new');
  const cube=await call('scene.create',{type:'cube'}),patch=await call('scene.convert',{id:cube.hash}),source=patch.sources[0],base=await data(source);
  const atPoint=p=>Object.keys(base.vertices).find(id=>p.every((v,k)=>v===base.vertices[id][k]));
  const a=atPoint([0,0,100]),b=atPoint([100,100,100]);
  const before=signature(await digest(patch.hash));
  await check('Viewport snap across a cube face, undo, redo, rebuild and HASH reload',async()=>{
    await call('view.set',{index:2,single:true,mode:'vertex',focus:patch.hash,snap:true,pivot:false});
    await call('scene.select',{ids:[source],mode:'vertex',components:[a]});
    const xy=async v=>(await call('view.project',{id:source,point:base.vertices[v]})).screen;
    await call('diagnostics.frame',{frames:1});const from=await xy(a),to=await xy(b);
    await timed('Pointer weld and completed Patch publication',async()=>{
      await page.mouse.move(...from);await page.mouse.down();await page.mouse.move(...to,{steps:6});await page.mouse.up();
      await page.waitForFunction(()=>!frameEngine.transforming&&!FrameSpline.isEditing());await call('scene.inspect');
    });
    const q=await call('spline.inspect',{id:patch.hash,cells:true});
    assert.equal(Object.keys(q.data.vertices).length,7,JSON.stringify({from,to,vertices:q.data.vertices,selection:(await call('scene.inspect')).selection}));assert.ok(q.data.vertices[b]&&!q.data.vertices[a]);assert.equal(q.report.cells,5);
    const edited=signature(await digest(patch.hash));assert.notDeepEqual(edited,before);await checkClosed(patch.hash);
    await call('edit.history',{action:'undo'});assert.deepEqual(signature(await digest(patch.hash)),before);
    await call('edit.history',{action:'redo'});assert.deepEqual(signature(await digest(patch.hash)),edited);
    await call('spline.rebuild',{id:patch.hash});assert.deepEqual(signature(await digest(patch.hash)),edited);
    const saved=await call('scene.export',{includeData:true});await call('scene.open',{name:'weld.hash',base64:saved.base64});
    assert.deepEqual(signature(await digest(patch.hash)),edited);
  });
  await check('Space-diagonal weld publishes six cells through the native worker',async()=>{
    const cage=await page.evaluate(({base,a,b})=>{FrameSpline.K().weldSplineVertices(base,b,a);return base;},{base,a:atPoint([0,0,0]),b});
    await call('spline.replace',{id:source,data:cage});const q=await call('spline.inspect',{id:patch.hash,cells:true});
    assert.equal(q.report.cells,6);assert.ok((await digest(patch.hash)).signedVolume>0);await checkClosed(patch.hash);
  });
  await check('Opening a saved cage with overlapping spans recovers the missing faces',async()=>{
    const old=cageWithOverlappingSpans(base,a,b);await call('spline.replace',{id:source,data:old});
    const saved=await call('scene.export',{includeData:true});await call('scene.open',{name:'previous-weld.hash',base64:saved.base64});
    const q=await call('spline.inspect',{id:patch.hash,cells:true});
    assert.equal(q.report.cells,5);assert.equal(Object.keys(q.data.segments).length,12);await checkClosed(patch.hash);
  });
  await check('Keyboard Delete dissolves a spline point and one Undo restores it',async()=>{
    await call('scene.new');const spline=await call('scene.create',{type:'spline'}),chain=await page.evaluate(()=>{
      const K=FrameSpline.K(),d=K.createSplineData(),q=K.addSplineSequence(d),v=[[0,0,0],[20,15,0],[50,0,0]].map(p=>K.addSplineVertex(d,p));
      K.addSplineSegment(d,q,v[0],v[1]);K.addSplineSegment(d,q,v[1],v[2]);return {d,v};
    });
    await call('spline.replace',{id:spline.hash,data:chain.d});const original=await data(spline.hash);
    await call('view.set',{index:2,single:true,mode:'vertex',focus:spline.hash});
    await call('scene.select',{ids:[spline.hash],mode:'vertex',components:[chain.v[1]]});
    await page.mouse.move(400,350);await page.locator('#frame-engine-canvas').focus();
    await timed('Delete and completed spline publication',async()=>{await page.keyboard.press('Delete');await call('scene.inspect');});
    const edited=await data(spline.hash),edges=Object.values(edited.segments);
    assert.deepEqual(edges.map(e=>[e.a,e.b]),[[chain.v[0],chain.v[2]]]);
    await call('edit.history',{action:'undo'});assert.deepEqual(await data(spline.hash),original);
    await call('edit.history',{action:'redo'});assert.deepEqual(await data(spline.hash),edited);
    await assert.rejects(call('spline.delete',{id:spline.hash,vertices:['missing']}));
    assert.deepEqual(await data(spline.hash),edited);
    const last=await call('spline.delete',{id:spline.hash,segments:[edges[0].id]});assert.equal(last.removed,true);
    await call('edit.history',{action:'undo'});assert.deepEqual(await data(spline.hash),edited);
  });
  await check('Ctrl-copy restores selection across history and saves the copied cycle',async()=>{
    await call('scene.new');
    const {hash:id}=await call('scene.create',{type:'spline'});
    const seed=await page.evaluate(()=>{
      const K=FrameSpline.K(), d=K.createSplineData();
      const v=[[-40,-30,0],[40,-30,0],[40,30,0],[-40,30,0]].map(p=>K.addSplineVertex(d,p));
      const edges=[[1,2],[1,0],[2,3],[3,0]].map(([a,b])=>K.addSplineSegment(d,K.addSplineSequence(d),v[a],v[b]));
      d.segments[edges[1]].ha=[-7,2,0];d.segments[edges[1]].hb=[3,2,0];
      d.segments[edges[1]].approximation={angle:7};
      d.freeHandles[v[0]]={in:[-3.125,0,0],out:[2.75,0,0]};
      d.version=4;
      d.sourceCells=[{loops:[[1,0,2,3].map(i=>({edge:edges[i],reversed:i===1}))]}];
      return {d,edges};
    });
    await call('spline.replace',{id,data:seed.d});
    const original=await data(id);
    await call('view.set',{index:2,single:true,mode:'edge',focus:id,snap:false,quantize:false,pivot:false});
    await call('scene.select',{ids:[id],mode:'edge',components:seed.edges});
    const selected=async()=>(await call('scene.inspect')).selection.components;
    const before=await selected();
    assert.deepEqual(before,seed.edges);
    await call('diagnostics.frame',{frames:1});
    // An orthographic view exposes only its projected axes. Use a real
    // hit-tested suggestion and drag along its visible screen direction.
    const [xy,to]=await page.evaluate(()=>{
      const gizmo=frameEngine.gizmoState;
      const axis=gizmo?.handles.find(h=>/^move[012]$/.test(h.part));
      if(!axis)throw Error('Missing visible move axis: '+JSON.stringify(gizmo?.parts));
      const [x,y]=axis.suggested,dx=x-gizmo.at[0],dy=y-gizmo.at[1],length=Math.hypot(dx,dy);
      if(!(length>1))throw Error('Degenerate move axis');
      return [[x,y],[x+32*dx/length,y+32*dy/length]];
    });
    await timed('Prepare and publish a copied cycle',async()=>{
      await page.keyboard.down('Control');
      try {
        await page.mouse.move(...xy);await page.mouse.down();
        await page.mouse.move(...to,{steps:6});await page.mouse.up();
      } finally {await page.keyboard.up('Control');}
      await page.waitForFunction(()=>!frameEngine.transforming&&!FrameSpline.isEditing());
      await call('scene.inspect');
    });
    const edited=await data(id), copied=await selected();
    assert.equal(copied.length,4);
    assert.ok(copied.every(k=>edited.segments[k]&&!original.segments[k]));
    assert.equal(edited.sequences.length,5);
    const cycle=edited.sequences.at(-1);
    assert.ok(cycle.closed);
    assert.deepEqual(cycle.segments,[0,2,3,1].map(i=>copied[i]));
    assert.deepEqual(edited.sourceCells,original.sourceCells);
    assert.equal(Object.keys(edited.freeHandles).length,2);
    assert.equal(edited.segments[copied[1]].approximation.angle,7);
    await call('edit.history',{action:'undo'});
    assert.deepEqual(await data(id),original);
    assert.deepEqual(await selected(),before);
    await call('edit.history',{action:'redo'});
    assert.deepEqual(await data(id),edited);
    assert.deepEqual(await selected(),copied);
    const {base64}=await call('scene.export',{includeData:true});
    await call('scene.open',{name:'cycle-copy.hash',base64});
    assert.deepEqual(await data(id),edited);
  });
  return {pass:true,checks,timings};
}
export {splineTopologyEditChecks, splineTopologyBrowserChecks};

// Spline display samples
export async function splineDisplaySampleChecks(page,{expectReuse=false}={}){
  const checks=[],check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Object.assign(Error(name),{checks});};
  const call=(name,args={})=>page.evaluate(([name,args])=>frameAI.call(name,args),[name,args]);
  await page.evaluate(()=>{window.__sampleDevice=frameEngine.renderer.device;window.__sampleGPU=[];__sampleDevice.addEventListener('uncapturederror',e=>__sampleGPU.push(e.error.message));__sampleDevice.pushErrorScope('validation');});
  await call('scene.open',{url:'tests/scenes/unique-patches.hash'});
  const patch=(await call('scene.inspect')).objects.find(n=>n.type==='spline_patch'),source=patch.sources[0];
  const before=await call('diagnostics.mesh',{id:patch.hash,geometry:true,cells:[0,2303]});
  await call('view.set',{index:2,single:true,mode:'vertex',shading:'solid-isoparms',coordinates:'world',focus:patch.hash});
  const cage=await call('spline.inspect',{id:patch.hash});
  await call('scene.select',{ids:[source],mode:'vertex',components:[Object.keys(cage.data.vertices)[1200]]});
  const started=performance.now();
  await call('scene.update',{id:source,params:{'angle approximation':15}});
  const angleMs=performance.now()-started,updated=await call('spline.inspect',{id:patch.hash}),after=await call('diagnostics.mesh',{id:patch.hash,geometry:true,cells:[0,2303]});
  checks.push({name:'2304-cell completed global approximation stays below unchanged 5 s',pass:angleMs<5000&&updated.report.backend==='gpu-rmf-patch'&&updated.report.cells===2304,detail:{angleMs,report:updated.report}});
  // Verify display samples on the source spline stay synchronized with the GPU surface boundaries.
  const synced=await page.evaluate(({patchHash,sourceHash})=>{
    const pDisp=frameEngine.splineDisplays.get(patchHash),sDisp=frameEngine.splineDisplays.get(sourceHash);
    if(!pDisp||!sDisp||!sDisp.samples?.size)return {ok:false};
    let checked=0,mismatch=0;
    for(const [id,pts]of sDisp.samples){
      const pPts=pDisp.samples?.get(id);
      if(!pPts||pPts.length!==pts.length)mismatch++;
      checked++;
    }
    return {ok:checked>0&&mismatch===0,checked,mismatch};
  },{patchHash:patch.hash,sourceHash:source});
  check('source display spline stays synchronized with GPU surface edges',synced.ok,synced);
  await call('spline.rebuild',{id:patch.hash});
  const fresh=await call('diagnostics.mesh',{id:patch.hash,geometry:true,cells:[0,2303]});
  check('fresh GPU rebuild is an exact geometry oracle',fresh.positionsSHA256===after.positionsSHA256&&fresh.indicesSHA256===after.indicesSHA256&&fresh.cells.every((c,i)=>c.positionsSHA256===after.cells[i].positionsSHA256),{after,fresh});
  await call('edit.history',{action:'undo'});
  const undo=await call('diagnostics.mesh',{id:patch.hash,geometry:true,cells:[0,2303]});
  check('approximation remains one exact Undo',undo.positionsSHA256===before.positionsSHA256&&undo.indicesSHA256===before.indicesSHA256,{before,undo});
  const gpu=await page.evaluate(async()=>({validation:(await __sampleDevice.popErrorScope())?.message||null,uncaptured:__sampleGPU,changed:__sampleDevice!==frameEngine.renderer.device}));
  check('sample reuse and fresh oracle have no WebGPU validation error',!gpu.validation&&!gpu.uncaptured.length&&!gpu.changed,gpu);
  return {pass:checks.every(c=>c.pass),checks,angleMs,geometry:{positions:after.positionsSHA256,indices:after.indicesSHA256},report:updated.report};
}

// Spline modeling workflows
  // A replayable modeling macro: native Draw, Connect, Patch, pointer extrusion,
// component picking and tangent/vertex drags, with explicit precision sketch edits.
export async function splineModelingChecks(page,{artifacts}={}){
 const checks=[],timings=[],models=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]);
 const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));};
 const measure=async(name,budget,fn)=>{const t=performance.now(),r=await fn(),ms=performance.now()-t;timings.push({name,ms,budget});check(name+' completed latency',ms<budget,{ms,budget});return r;};
 const inspect=id=>call('spline.inspect',{id,cells:true}),geometry=id=>call('diagnostics.mesh',{id,geometry:true}),project=async(id,point)=>(await call('view.project',{...(id?{id}:{}),point})).screen;
 const clear=async()=>{await page.keyboard.press('Escape');await call('render.stop');const s=await call('scene.inspect');if(s.objects.length)await call('scene.delete',{ids:s.objects.filter(n=>!n.parent).map(n=>n.hash)});await call('view.set',{index:2,single:true,mode:'object',snap:false,quantize:false,pivot:false,coordinates:'world',shading:'solid-isoparms'});};
 const handle=async part=>{await call('diagnostics.frame',{frames:1});return page.evaluate(part=>{const h=frameEngine.gizmoState?.handles.find(h=>h.part===part);if(!h)throw Error('Missing '+part);return h.suggested;},part);};
 const drag=async(a,b,modifier)=>{if(modifier)await page.keyboard.down(modifier);try{await page.mouse.move(...a);await page.mouse.down();await page.mouse.move(...b,{steps:8});await page.mouse.up();}finally{if(modifier)await page.keyboard.up(modifier);}await page.waitForFunction(()=>!frameEngine.transforming);await call('scene.inspect');};
 const topology=async id=>page.evaluate(async id=>{const {vertices,indices}=await frameEngine.readGeometry(id),edges=new Map();for(let i=0;i<indices.length;i+=3)for(let k=0;k<3;k++){const a=indices[i+k],b=indices[i+(k+1)%3];if(a===b)continue;const key=Math.min(a,b)+':'+Math.max(a,b),row=edges.get(key)||[0,0];row[0]++;row[1]+=a<b?1:-1;edges.set(key,row);}return {boundary:[...edges.values()].filter(([n])=>n===1).length,nonmanifold:[...edges.values()].filter(([n])=>n>2).length,orientation:[...edges.values()].filter(([n,s])=>n===2&&s!==0).length,vertices:vertices.length/3,triangles:indices.length/3};},id);
 const oracle=async(id,name,closed=true)=>{const before=await geometry(id),t=closed?await topology(id):null;check(name+' finite valid indexed surface',before.finite&&before.indicesValid&&before.triangles>0,before);if(closed)check(name+' closed orientable manifold',t.boundary===0&&t.nonmanifold===0&&t.orientation===0,t);await measure(name+' fresh resolver',4000,()=>call('spline.rebuild',{id}));const after=await geometry(id);check(name+' incremental equals fresh resolution',before.positionsSHA256===after.positionsSHA256&&before.indicesSHA256===after.indicesSHA256,{before,after});return before;};
 const loopData=loops=>page.evaluate(loops=>{const K=FrameSpline.K(),d=K.createSplineData();for(const {points,border=false}of loops){const q=K.addSplineSequence(d,true),vs=points.map(p=>K.addSplineVertex(d,p));vs.forEach((v,i)=>{const id=K.addSplineSegment(d,q,v,vs[(i+1)%vs.length]);d.segments[id].boundary=border;});}return d;},loops);
 const patchFrom=async data=>{const n=await call('scene.create',{type:'spline'});await call('spline.replace',{id:n.hash,data});return call('scene.create',{type:'spline_patch',inputs:[n.hash]});};
 const drawOutline=async(points,name)=>{const ref=await call('scene.create',{type:'square',params:{'side 1':200,'side 2':200}});await call('transform.set',{channel:'position',axis:0,value:-100});await call('transform.set',{channel:'position',axis:1,value:-100});await call('view.set',{focus:ref.hash});await call('scene.delete',{ids:[ref.hash]});await page.locator('#btnSpline').click();for(const point of [...points,points[0]])await page.mouse.click(...await project(null,point));await page.keyboard.press('Enter');const n=(await call('scene.inspect')).objects.find(n=>n.type==='spline');check(name+' Draw publishes exactly one closed sketch',n?.spline.vertices===points.length&&n.spline.segments===points.length,n);return n;};
 const circles=async(n,holes)=>{const ids=[n.hash];for(const [x,y,diameter]of holes){await call('view.set',{mode:'object'});const c=await call('scene.create',{type:'circle',params:{diameter}});await call('transform.set',{channel:'position',axis:0,value:x});await call('transform.set',{channel:'position',axis:1,value:y});ids.push(c.hash);}await call('scene.select',{ids,mode:'object'});await page.mouse.move(...await project(null,[0,0,0]));await page.keyboard.press('KeyC');const s=await call('scene.inspect'),source=s.objects.find(n=>n.type==='spline');check('Connect uses one authored cage',s.objects.length===1&&source?.spline.segments>0,s.objects);const q=await inspect(source.hash),d=await page.evaluate(([d,m])=>FrameSpline.K().transformWholeSplineData(d,FrameSpline.K().matrix(m)),[q.data,source.worldMatrix]);await call('transform.set',{channel:'position',axis:0,value:0});await call('transform.set',{channel:'position',axis:1,value:0});await call('spline.replace',{id:source.hash,data:d});return source;};
 const extrude=async(patch,point,depth,name)=>{const q=await inspect(patch.hash);await call('view.set',{index:2,single:true,mode:'polygon',focus:patch.hash});await call('scene.select',{ids:[patch.hash],mode:'polygon',components:[]});await page.mouse.click(...await project(q.id,point));const selected=(await call('scene.inspect')).selection;check(name+' mouse selects the sketch face',selected.components.length===1&&selected.components[0].startsWith('cell:'),selected);await call('view.set',{index:0});const at=await handle('move2');await measure(name+' Shift face extrusion',2500,()=>drag(at,[at[0]+50,at[1]+35],'Shift'));await call('transform.set',{channel:'position',axis:2,value:depth});const after=await geometry(patch.hash);check(name+' exact extrusion depth',Math.abs(after.bounds.max[2]-depth)<.0001&&Math.abs(after.bounds.min[2])<.0001,after.bounds);};
 const exercise=async(patch,name,point)=>{
  const baseline=await oracle(patch.hash,name);await call('view.set',{index:2,single:true,mode:'polygon',shading:'solid-isoparms',focus:patch.hash});
  const q=await inspect(patch.hash),at=await project(q.id,point);
  for(let i=0;i<8;i++){await call('scene.select',{ids:[patch.hash],mode:'polygon',components:[]});await page.mouse.move(...at);await page.mouse.click(...at);const selection=(await call('scene.inspect')).selection;check(name+' repeated face click '+i,selection.components.length===1&&selection.components[0].startsWith('cell:'),selection);}
  // Exercise an actual authored edge click and verify the selected endpoint pair.
  const data=q.data,candidates=Object.values(data.segments).filter(e=>data.vertices[e.a][2]>0&&data.vertices[e.b][2]>0&&Math.hypot(...data.vertices[e.a].map((v,k)=>v-data.vertices[e.b][k]))>20),edge=candidates.find(e=>e.ha.every(v=>v===0)&&e.hb.every(v=>v===0))||candidates.sort((a,b)=>data.vertices[b.a][2]-data.vertices[a.a][2])[0];
  await call('scene.select',{ids:[q.id],mode:'edge',components:[]});const mid=await page.evaluate(([d,id])=>FrameSpline.K().cubicPoint(FrameSpline.K().segmentPoints(d,id),.5),[data,edge.id]);await page.mouse.click(...await project(q.id,mid));let selection=(await call('scene.inspect')).selection;check(name+' exact visible edge ownership',selection.components.includes(edge.id),{expected:edge.id,selection});
  const vertex=edge.a;await call('scene.select',{ids:[q.id],mode:'vertex',components:[vertex]});const start=await handle('move0');await measure(name+' vertex mouse drag',2000,()=>drag(start,[start[0]+7,start[1]]));await oracle(patch.hash,name+' after vertex drag');await call('edit.history',{action:'undo'});check(name+' vertex Undo restores exact surface',(await geometry(patch.hash)).positionsSHA256===baseline.positionsSHA256);
  // A visible circle tangent is edited through its native handle and one Undo.
  const fresh=await inspect(patch.hash),curved=Object.values(fresh.data.segments).filter(e=>e.ha.some(v=>v!==0)&&fresh.data.vertices[e.a][2]>0).sort((a,b)=>Math.hypot(...b.ha)-Math.hypot(...a.ha))[0];
  if(curved){await call('scene.select',{ids:[fresh.id],mode:'vertex',components:[curved.a]});const p=fresh.data.vertices[curved.a].map((x,k)=>x+curved.ha[k]*.5/.5522847498307936),a=await project(fresh.id,p);await measure(name+' tangent mouse drag',2000,()=>drag(a,[a[0]+7,a[1]-5]));check(name+' tangent edit changes surface',(await geometry(patch.hash)).positionsSHA256!==baseline.positionsSHA256);await oracle(patch.hash,name+' after tangent drag');await call('edit.history',{action:'undo'});check(name+' tangent Undo restores exact surface',(await geometry(patch.hash)).positionsSHA256===baseline.positionsSHA256);}
  const saved=await call('scene.export',{includeData:true});await call('scene.open',{base64:saved.base64,name:name+'.hash'});check(name+' HASH roundtrip remains exact',(await geometry(patch.hash)).positionsSHA256===baseline.positionsSHA256);await call('view.set',{index:2,single:true,mode:'polygon',focus:patch.hash});await call('scene.select',{ids:[patch.hash],mode:'polygon',components:[]});await page.mouse.click(...await project(q.id,point));check(name+' reopened surface picks its exact cell',(await call('scene.inspect')).selection.components.length===1);await oracle(patch.hash,name+' reopened');
  const frames=await call('diagnostics.frame',{frames:8});check(name+' native CPU and GPU frames',frames.frames.every(f=>f.gpuMs>=0&&f.cpuMs<80&&f.gpuMs<80),frames.frames);timings.push({name:name+' frames',frames});
  const state=await call('scene.inspect');check(name+' stays one Patch and one source without Boolean',state.objects.length===2&&state.objects.filter(n=>n.type==='spline_patch').length===1&&state.objects.filter(n=>n.type==='spline').length===1,state.objects.map(n=>n.type));models.push({name,mesh:baseline,controls:(await inspect(patch.hash)).data.vertices&&state.objects.find(n=>n.type==='spline').spline});
  if(artifacts){await mkdir(artifacts,{recursive:true});await writeFile(new URL(name+'.hash',artifacts),Buffer.from(saved.base64,'base64'));}
 };
 try{
  if(pluginEnabled('3d-printer')){await clear();const cold=await page.context().newPage();try{await cold.goto(page.url());await ready(cold);const r=await cold.evaluate(async()=>{const d=frameEngine.renderer.device,original=d.createRenderPipelineAsync.bind(d);let active=0,peak=0;d.createRenderPipelineAsync=async options=>{if(!options.label?.startsWith('3d-printer '))return original(options);peak=Math.max(peak,++active);try{return await original(options);}finally{active--;}};const started=performance.now(),n=await frameAI.call('plugins.create',{plugin:'3d-printer'}),first=performance.now()-started,t=performance.now(),second=await frameAI.call('plugins.create',{plugin:'3d-printer'}),repeat=performance.now()-t;await Promise.all([...frameEngine.renderer.pluginViewports.values()].map(v=>v.ready));return {first,repeat,ready:performance.now()-started,peak,selected:(await frameAI.call('scene.inspect')).objects.find(o=>o.hash===second.hash).selected,loaded:[...frameEngine.renderer.pluginViewports.values()].every(v=>v.loaded)};});check('Cold printer compiles independent native pipelines concurrently',r.peak>=8,r);check('Cold printer is ready and selected within one second',r.first<1000&&r.ready<1000&&r.loaded&&r.selected,r);check('Additional printer completes within 250ms',r.repeat<250,r);timings.push({name:'Printer cold/warm creation',...r});}finally{await cold.close();}}
  // Moving a hole out of its parent changes geometric cells without graph edits.
  let d=await loopData([{points:[[-50,-50,0],[50,-50,0],[50,50,0],[-50,50,0]]},{points:[[-15,-15,0],[15,-15,0],[15,15,0],[-15,15,0]],border:true}]),patch=await patchFrom(d),q=await inspect(patch.hash);
  check('Nested sketch starts with one holed cell',q.cells.length===1&&q.cells[0].loops.length===2,q.cells);await call('view.set',{index:2,mode:'vertex',focus:patch.hash});await call('scene.select',{ids:[q.id],mode:'vertex',components:Object.keys(q.data.vertices).slice(4)});let at=await handle('move0');const a=await project(q.id,[0,0,0]),b=await project(q.id,[90,0,0]);await measure('Move hole out of sketch',2000,()=>drag(at,[at[0]+b[0]-a[0],at[1]]));q=await inspect(patch.hash);check('In-place edit refreshes picker and builder cells',q.cells.length===2&&q.report.cells===2&&q.cells.every(c=>c.loops.length===1),{cells:q.cells,report:q.report});await oracle(patch.hash,'Moved nested contour',false);await call('edit.history',{action:'undo'});q=await inspect(patch.hash);check('Hole move Undo resolves the original hole',q.cells.length===1&&q.cells[0].loops.length===2,q.cells);
  // Two sloped faces have misleading mean boundary depths. Compare actual hits.
  await clear();d=await loopData([{points:[[-40,-20,-40],[40,-20,40],[40,20,40],[-40,20,-40]]},{points:[[-40,-20,41],[40,-20,-39],[40,20,-39],[-40,20,41]]}]);patch=await patchFrom(d);q=await inspect(patch.hash);await call('view.set',{index:2,mode:'polygon',focus:patch.hash});
  for(const x of [-25,25]){const expected=q.cells.findIndex(c=>c.loops[0].some(r=>r.edge===(x>0?Object.keys(d.segments)[0]:Object.keys(d.segments)[4])));at=await project(q.id,[x,5,0]);for(let repeat=0;repeat<5;repeat++){await call('scene.select',{ids:[patch.hash],mode:'polygon',components:[]});await page.mouse.move(...at);await page.waitForFunction(([id,key])=>frameEngine.splineDisplays.get(id)&&frameAI.call('spline.inspect',{id}).then(q=>q.display.hover===key),[q.id,'cell:'+expected]);await page.mouse.click(...at);check('Sloped surface exact cell '+x+'/'+repeat,(await call('scene.inspect')).selection.components[0]==='cell:'+expected);}}
  await call('mesh.create',{vertices:[-45,-25,100,45,-25,100,45,25,100,-45,25,100],indices:[0,1,2,0,2,3]});await call('scene.select',{ids:[patch.hash],mode:'polygon',components:[]});await page.mouse.click(...at);check('Foreground surface prevents selecting an occluded Patch cell',(await call('scene.inspect')).selection.components.length===0);
  // SK30: draw the silhouette, connect a 30mm bore, cut the clamp slit, extrude,
  // and drill the two perpendicular mounting holes with ordinary cubic rings.
  await clear();const outline=[[-42,0,0],[42,0,0],[42,12,0],[27,12,0],[24,62,0],[18,70,0],[-18,70,0],[-24,62,0],[-27,12,0],[-42,12,0]];
  let source=await drawOutline(outline,'SK30');source=await circles(source,[[0,42,30]]);q=await inspect(source.hash);
  d=await page.evaluate(([d,outline])=>{
   const K=FrameSpline.K();for(const p of Object.values(d.vertices)){const v=outline.find(v=>Math.hypot(...p.map((x,k)=>x-v[k]))<.001);if(v)p.splice(0,3,...v);}
   const splitAt=(x,top)=>{const entry=Object.entries(d.segments).find(([id,e])=>{const a=d.vertices[e.a],b=d.vertices[e.b];return (a[0]-x)*(b[0]-x)<0&&(top?a[1]===70&&b[1]===70:Math.min(a[1],b[1])>=42-.0001);});if(!entry)throw Error('Cannot split '+JSON.stringify({x,top,vertices:d.vertices}));const [id]=entry,cp=K.segmentPoints(d,id),rising=cp[3][0]>cp[0][0];let lo=0,hi=1;for(let i=0;i<48;i++){const t=(lo+hi)/2;if((K.cubicPoint(cp,t)[0]<x)===rising)lo=t;else hi=t;}return K.splitSplineSegment(d,id,(lo+hi)/2).vertex;};
   const top=Object.keys(d.vertices).find(v=>Math.abs(d.vertices[v][0])<1e-6&&Math.abs(d.vertices[v][1]-57)<1e-6),l=splitAt(-1.5,false),r=splitAt(1.5,false),L=splitAt(-1.5,true),R=splitAt(1.5,true);
   // Cut away both bore arcs and the top edge to leave an actual open slit.
   K.deleteSplineElements(d,{segments:Object.values(d.segments).filter(e=>e.a===top||e.b===top||([e.a,e.b].includes(L)&&[e.a,e.b].includes(R))).map(e=>e.id)});for(const [a,b]of [[l,L],[r,R]])K.addSplineSegment(d,K.addSplineSequence(d),a,b);for(const e of Object.values(d.segments))e.boundary=false;K.setSegmentsAsSequence(d,Object.keys(d.segments));return d;
  },[q.data,outline]);await call('spline.replace',{id:source.hash,data:d});await call('scene.select',{ids:[source.hash],mode:'object'});await page.locator('#btnSplinePatch').click();patch=(await call('scene.inspect')).objects.find(n=>n.type==='spline_patch');await extrude(patch,[0,10,0],24,'SK30');
  q=await inspect(patch.hash);d=await page.evaluate(d=>{const K=FrameSpline.K(),r=3.5,h=r*.5522847498307936;for(const cx of [-34,34]){const rings=[];for(const y of [0,12]){const q=K.addSplineSequence(d,true),vs=[[cx+r,y,12],[cx,y,12+r],[cx-r,y,12],[cx,y,12-r]].map(p=>K.addSplineVertex(d,p)),hs=[[0,0,h],[-h,0,0],[0,0,-h],[h,0,0]];vs.forEach((a,i)=>K.addSplineSegment(d,q,a,vs[(i+1)%4],hs[i],hs[(i+1)%4].map(v=>-v)));rings.push(vs);}for(let i=0;i<4;i++)K.addSplineSegment(d,K.addSplineSequence(d),rings[0][i],rings[1][i]);}return d;},q.data);await measure('SK30 perpendicular mounting holes',3000,()=>call('spline.replace',{id:q.id,data:d}));await call('scene.update',{id:patch.hash,name:'SK30 shaft clamp'});await exercise(patch,'sk30-spline-workflow',[-10,10,24]);
  // Multi-hole flange: connected circles, one filled sketch, one extrusion.
  for(const spec of [
   {name:'bearing-flange-spline-workflow',outline:[[-55,-40,0],[55,-40,0],[65,-30,0],[65,30,0],[55,40,0],[-55,40,0],[-65,30,0],[-65,-30,0]],holes:[[0,0,40],[-45,-24,8],[45,-24,8],[45,24,8],[-45,24,8]],depth:12,pick:[0,-30,12]},
   {name:'gearbox-plate-spline-workflow',outline:[[-85,-45,0],[65,-45,0],[85,-25,0],[85,15,0],[65,45,0],[-65,45,0],[-85,25,0]],holes:[[-32,0,36],[32,0,24],[-65,-28,7],[0,-30,7],[62,-28,7],[-60,27,7],[0,30,7],[58,28,7]],depth:18,pick:[0,-18,18]}
  ]){await clear();source=await drawOutline(spec.outline,spec.name);source=await circles(source,spec.holes);q=await inspect(source.hash);await call('spline.border',{id:source.hash,segments:Object.values(q.data.segments).filter(e=>e.ha.some(v=>v!==0)||e.hb.some(v=>v!==0)).map(e=>e.id),enabled:true});await call('scene.select',{ids:[source.hash],mode:'object'});await page.locator('#btnSplinePatch').click();patch=(await call('scene.inspect')).objects.find(n=>n.type==='spline_patch');await extrude(patch,[...spec.pick.slice(0,2),0],spec.depth,spec.name);await call('scene.update',{id:patch.hash,name:spec.name});await exercise(patch,spec.name,spec.pick);}
  await clear();d=await page.evaluate(()=>{const K=FrameSpline.K(),d=K.createSplineData(),stations=[];for(const [z,cx,cy,r,angle]of [[0,0,0,45,0],[30,14,-8,37,.22],[60,-8,10,27,.6]]){const rings=[];for(const radius of [r,r-7]){const vs=[],hs=[],q=K.addSplineSequence(d,true),h=radius*.5522847498307936;for(let i=0;i<4;i++){const t=angle+i*Math.PI/2;vs.push(K.addSplineVertex(d,[cx+radius*Math.cos(t),cy+radius*Math.sin(t),z]));hs.push([-h*Math.sin(t),h*Math.cos(t),0]);}vs.forEach((v,i)=>K.addSplineSegment(d,q,v,vs[(i+1)%4],hs[i],hs[(i+1)%4].map(v=>-v)));rings.push(vs);}stations.push(rings);}for(let j=0;j<2;j++)for(let k=0;k<2;k++)for(let i=0;i<4;i++){const a=stations[j][k][i],b=stations[j+1][k][i],delta=d.vertices[b].map((v,k)=>(v-d.vertices[a][k])/3);K.addSplineSegment(d,K.addSplineSequence(d),a,b,delta,delta.map(v=>-v));}return d;});patch=await measure('Three-station spatial duct creation',3000,()=>patchFrom(d));await call('scene.update',{id:patch.hash,name:'Twisted hollow duct transition'});q=await inspect(patch.hash);await call('scene.select',{ids:[q.id],mode:'vertex',components:Object.keys(q.data.vertices).filter(v=>q.data.vertices[v][2]===60)});await measure('Spatial cross-section twist',2000,()=>call('transform.set',{channel:'rotation',axis:2,value:12,coordinates:'world'}));await exercise(patch,'spatial-duct-spline-workflow',[16,10,60]);
  await clear();return {pass:true,checks,timings,models};
 }catch(e){await page.mouse.up().catch(()=>{});return {pass:false,checks,timings,models,error:e.stack};}
}

// Planar extrude
export async function planarExtrudeChecks(page,{benchmark=false,baseline=false}={}){
 const checks=[],timings=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},timed=async(name,limit,fn)=>{const at=performance.now(),result=await fn(),ms=performance.now()-at;timings.push({name,ms,limit});check(name+' completed-operation budget',ms<limit,{ms,limit});return result;},state=async id=>(await call('scene.inspect')).objects.find(n=>n.hash===id),mesh=id=>call('diagnostics.mesh',{id,geometry:true});
 try{
  await call('scene.new');await call('view.set',{single:true,index:2,shading:'solid-isoparms',mode:'object'});
  const text='Frame O8B 0123456789 '.repeat(benchmark?32:16),limit=baseline?90000:5000;
  const source=await timed('Large Text cold generation',limit,()=>call('scene.create',{type:'text',params:{text}}));
  check('Large Text exercises thousands of cubic spans',source.spline.segments>1000,source.spline);
  const owner=await timed('Large Text cold Extrude',limit,()=>call('scene.create',{type:'extrude',inputs:[source.hash],params:{offset:10}}));
  check('Planar Text builds finite native geometry',!owner.buildError&&owner.mesh?.triangles>0,owner.buildError);
  if(!baseline)check('Planar Text bypasses the patch evaluator',owner.evaluation.report.backend==='planar-extrude'&&owner.evaluation.report.diagnostics.directPlanar,owner.evaluation.report);
  const geometry=await mesh(owner.hash),startVolume=geometry.signedVolume;
  check('Large Text geometry is finite and indexed',geometry.finite&&geometry.indicesValid&&Math.abs(startVolume)>0,geometry);
  const rails=await page.evaluate(id=>{const n=nodes.find(n=>n.nativeHash===id),data=FrameSpline.states.get(n.id).data,display=frameEngine.splineDisplays.get(id);return {vertices:Object.keys(data.vertices).length,cage:Object.keys(data.segments).length,shown:Object.keys(display.data.segments).length,rails:Object.values(display.data.segments).filter(e=>e.a.includes('bottom:')&&e.b.includes('top:')).length};},owner.hash);
  if(!baseline)check('Dense Extrude displays every editable rail',rails.rails>0&&rails.rails*2===rails.vertices&&rails.cage===rails.shown,rails);
  for(let i=0;i<3;i++){const offset=i===2?-13:11+i;await timed('Large Text Offset '+offset,baseline?90000:2000,()=>call('scene.update',{id:owner.hash,params:{offset}}));const next=await mesh(owner.hash);check('Offset '+offset+' preserves filled area and outward orientation',startVolume>0&&next.signedVolume>0&&Math.abs(next.signedVolume/startVolume-Math.abs(offset)/10)<1e-5,{before:startVolume,after:next.signedVolume});}
  await call('view.set',{focus:owner.hash});const frames=await call('diagnostics.frame',{frames:6});check('Large Text native CPU/GPU frame budgets',frames.timestampQueries&&frames.frames.every(f=>f.cpuMs<30&&f.gpuMs>0&&f.gpuMs<80),frames);
  await timed('Large Text repeated generation',limit,()=>call('scene.update',{id:source.hash,params:{text:text+'Frame O8B'}}));
  if(benchmark){await call('scene.new');return{pass:true,checks,timings,frames,segments:source.spline.segments};}
  const denseBefore=await mesh(owner.hash);await timed('Dense negative Extrude Make Editable',5000,()=>call('scene.convert',{id:owner.hash}));const densePatch=await state(owner.hash),denseAfter=await mesh(owner.hash);check('Dense Make Editable restores complete ordinary cage and signed volume',densePatch.type==='spline_patch'&&!densePatch.evaluation.report.diagnostics.directPlanar&&Math.abs(denseAfter.signedVolume/denseBefore.signedVolume-1)<.002,densePatch.evaluation.report);
  check('Matching rings enter the editable fast path',densePatch.evaluation.report.diagnostics.translatedRings===true);
  const denseSaved=await call('scene.export',{includeData:true});
  await timed('Reopen the dense editable cage',5000,()=>call('scene.open',{name:'dense.hash',base64:denseSaved.base64}));
  const live=await state(owner.hash),restored=await mesh(owner.hash);
  check('Dense editable HASH retains cap holes and orientation',restored.finite&&restored.indicesValid&&
    restored.triangles===denseAfter.triangles&&Math.abs(restored.signedVolume/denseAfter.signedVolume-1)<1e-6);
  const sourceId=live.sources[0],editable=(await call('spline.inspect',{id:sourceId})).data;
  const changed=await page.evaluate(d=>{
    const K=FrameSpline.K(),plan=K.translatedRingCells(d);
    const e=d.segments[d.sequences.find(q=>q.closed).segments[0]],p=d.vertices[e.a];
    const initial=plan?.fills.length;
    p[2]+=1;
    const deformed=K.translatedRingCells(d);
    p[2]-=1;e.boundary=true;
    return initial>1000&&deformed===null&&K.translatedRingCells(d)===null;
  },editable);
  check('Moving one station or marking a partial Border rejects ring reuse',changed);
  const vertex=Object.keys(editable.vertices)[0];
  await call('scene.select',{ids:[sourceId],mode:'vertex',components:[vertex]});
  const pos=await page.evaluate(()=>frameEngine.transformState.position[2]);
  await call('transform.set',{channel:'position',axis:2,value:pos+.5,coordinates:'world'});
  const edited=await state(owner.hash),moved=await mesh(owner.hash);
  check('A real control edit rebuilds a general patch',!edited.buildError&&!edited.evaluation.report.diagnostics.translatedRings&&
    moved.finite&&moved.indicesValid&&Math.abs(moved.signedVolume-denseAfter.signedVolume)>1e-5);
  await call('edit.history',{action:'undo'});
  check('Undo restores the dense editable cage',Math.abs((await mesh(owner.hash)).signedVolume/denseAfter.signedVolume-1)<1e-6);
  // The source controls remain ordinary native splines after conversion and HASH.
  await call('scene.new');const small=await call('scene.create',{type:'text',params:{text:'O8B'}}),ex=await call('scene.create',{type:'extrude',inputs:[small.hash],params:{offset:10}}),before=await mesh(ex.hash);
  check('Small planar Extrude displays cap-connecting rails',await page.evaluate(id=>Object.values(frameEngine.splineDisplays.get(id).data.segments).some(e=>e.a.startsWith('bottom:')&&e.b.startsWith('top:')),ex.hash));
  await timed('Text Make Editable',2500,()=>call('scene.convert',{id:ex.hash}));let patch=await state(ex.hash);const after=await mesh(ex.hash);
  check('Make Editable enters ordinary Spline Patch with retained surface',patch.type==='spline_patch'&&patch.sources.length===1&&!patch.evaluation.report.diagnostics.directPlanar&&before.signedVolume*after.signedVolume>0&&Math.abs(after.signedVolume/before.signedVolume-1)<.002,patch);
  const data=(await call('spline.inspect',{id:patch.sources[0]})).data;check('Editable cage persists no fast-path metadata',Object.keys(data).every(k=>['version','approximation','next','vertices','segments','sequences','freeHandles'].includes(k)),Object.keys(data));
  await call('edit.history',{action:'undo'});check('Undo restores direct planar Extrude',(await state(ex.hash)).evaluation.report.backend==='planar-extrude');await call('edit.history',{action:'redo'});check('Redo restores ordinary Spline Patch',(await state(ex.hash)).type==='spline_patch');
  const saved=await call('scene.export',{includeData:true});await call('scene.open',{name:'text-extrude.hash',base64:saved.base64});patch=await state(ex.hash);check('Editable HASH roundtrip retains ordinary patch geometry',patch.type==='spline_patch'&&Math.abs((await mesh(ex.hash)).signedVolume/after.signedVolume-1)<1e-6);
  await call('scene.new');const square=await call('scene.create',{type:'square'}),sq=await call('scene.convert',{id:square.hash}),generator=await call('scene.create',{type:'extrude',inputs:[sq.hash],params:{offset:10}});
  await timed('Fillet enters patch evaluator',2000,()=>call('scene.update',{id:generator.hash,params:{'start fillet':1}}));check('Nonzero fillet uses Spline Patch',(await state(generator.hash)).evaluation.report.backend!=='planar-extrude');await call('scene.update',{id:generator.hash,params:{'start fillet':0}});check('Removing fillet restores direct evaluation',(await state(generator.hash)).evaluation.report.backend==='planar-extrude');
  const cage=(await call('spline.inspect',{id:sq.hash})).data,first=Object.keys(cage.segments)[0];cage.segments[first].ha[2]=.01;await timed('Nonplanar handle enters patch evaluator',2500,()=>call('spline.replace',{id:sq.hash,data:cage}));check('A handle outside the plane invalidates direct Extrude',(await state(generator.hash)).evaluation.report.backend!=='planar-extrude');await call('edit.history',{action:'undo'});check('Undo restores planar handle eligibility',(await state(generator.hash)).evaluation.report.backend==='planar-extrude');
  await call('scene.new');const open=await call('scene.create',{type:'spline'}),openData=await page.evaluate(()=>{const K=FrameSpline.K(),d=K.createSplineData(),q=K.addSplineSequence(d,false),a=K.addSplineVertex(d,[0,0,0]),b=K.addSplineVertex(d,[10,0,0]),c=K.addSplineVertex(d,[10,10,0]);K.addSplineSegment(d,q,a,b);K.addSplineSegment(d,q,b,c);return d;});await call('spline.replace',{id:open.hash,data:openData});const openEx=await timed('Open planar profile Extrude',1000,()=>call('scene.create',{type:'extrude',inputs:[open.hash],params:{offset:10}}));check('Open planar profile uses direct uncapped walls',openEx.evaluation.report.backend==='planar-extrude'&&openEx.mesh.triangles===4,openEx.evaluation);await call('scene.convert',{id:openEx.hash});check('Open profile Make Editable preserves uncapped walls',(await mesh(openEx.hash)).triangles===4);
  await call('scene.new');const regular=async(count,x)=>page.evaluate(({count,x})=>{const K=FrameSpline.K(),d=K.createSplineData(),q=K.addSplineSequence(d,true),ids=[];for(let i=0;i<count;i++){const a=i/count*Math.PI*2;ids.push(K.addSplineVertex(d,[x+50*Math.cos(a),50*Math.sin(a),0]));}for(let i=0;i<count;i++)K.addSplineSegment(d,q,ids[i],ids[(i+1)%count]);return d;},{count,x}),a=await call('scene.create',{type:'spline'}),b=await call('scene.create',{type:'spline'});await call('spline.replace',{id:a.hash,data:await regular(500,0)});
  await call('spline.replace',{id:b.hash,data:await regular(499,150)});
  const multi=await timed('999-segment independent Extrude',1500,()=>call('scene.create',{type:'extrude',inputs:[a.hash,b.hash],params:{offset:10}}));
  const shownRails=id=>page.evaluate(id=>Object.values(frameEngine.splineDisplays.get(id).data.segments).filter(e=>e.a.includes('bottom:')&&e.b.includes('top:')).length,id);
  for(const count of [999,1000,1001]){
    if(count!==999)await timed(count+'-segment source update',1500,async()=>call('spline.replace',{id:b.hash,data:await regular(count-500,150)}));
    check(count+' segments across both children retain all rails',await shownRails(multi.hash)===count);
  }
  await call('scene.convert',{id:multi.hash});const multiPatch=await state(multi.hash);check('Multiple direct children convert to independent source cages',multiPatch.sources.length===2&&!multiPatch.buildError,multiPatch);
  const wall=await page.evaluate(async()=>{
    const call=(n,a={})=>frameAI.call(n,a),state=async hash=>(await call('scene.inspect')).objects.find(n=>n.hash===hash);
    await call('scene.new');
    const src=await call('scene.create',{type:'square',params:{'side 1':40,'side 2':100}});
    const {hash:id}=await call('scene.create',{type:'extrude',inputs:[src.hash],params:{offset:13}});
    const initial=await state(id);
    await call('scene.update',{id,params:{offset:-17}});
    const updated=await state(id);
    await call('scene.convert',{id});
    const live=await state(id),source=live.sources[0];
    await call('uv.unwrap',{id,method:'atlas',padding:0.02});
    const set=[[.125,.125],[.375,.125],[.375,.375],[.125,.375]];
    await call('uv.set',{id,cells:[{index:0,uv:set}]});
    const paint=await call('material.create',{name:'Extrusion wall',params:{h:0,s:98,l:52}});
    await call('scene.select',{ids:[source],mode:'polygon',components:['cell:0']});
    await call('material.assign',{id:source,material:paint.uid,selection:true});
    const info=async()=>{
      const n=nodes.find(n=>n.nativeHash===id),m=frameEngine.scene.meshes.find(m=>m.hashId===id&&!m.replicaMatrix);
      const tag=n.tags.find(t=>t.kind==='material'&&materials[t.material].uid===paint.uid);
      const set=frameEngine.scene.records.get(FrameHash.address(tag.uid,'faces')).value;
      const d=frameEngine.renderer.device,size=set.count*4,r=d.createBuffer({size,usage:GPUBufferUsage.COPY_DST|GPUBufferUsage.MAP_READ});
      const e=d.createCommandEncoder();e.copyBufferToBuffer(set.resource,0,r,0,size);d.queue.submit([e.finish()]);
      await r.mapAsync(GPUMapMode.READ);const bits=new Uint32Array(r.getMappedRange()).slice();r.unmap();r.destroy();
      const cells=m.splineFaceRanges.map(([first,count])=>Array.from({length:count},(_,i)=>(bits[(first+i)>>5]>>>((first+i)&31))&1));
      const uv=await call('uv.inspect',{id,includeCells:true});
      const gpu=await call('diagnostics.appearance',{id,corners:Array.from({length:m.triangleCount*3},(_,i)=>i)});
      await call('scene.select',{ids:[id],mode:'polygon'});
      await frameEngine.restorePolygonSelection(id,tag.mask);
      const selected=(await call('scene.inspect')).selection.splines.filter(s=>s.id===source).flatMap(s=>s.components);
      return {cells,uv:uv.cells,tag:tag.uid,selected,material:materials[tag.material].uid,gpuUV:gpu.uv.samples.map(s=>s.value)};
    };
    const before=await info();
    await call('scene.open',{name:'extrude-wall.hash',base64:(await call('scene.export',{includeData:true})).base64});
    const after=await info();
    return {before,after,set,patch:live.type==='spline_patch'&&live.sources.length===1,
      direct:!!initial.evaluation.report.diagnostics.directPlanar,reused:updated.evaluation.report.profileReused};
  });
  check('Offset reuses the direct cage before Make Editable',wall.direct&&wall.reused&&wall.patch);
  check('One material wall selects one of six authored cells',wall.before.cells.length===6&&
    wall.before.cells.every((row,i)=>row.length>0&&row.every(bit=>bit===Number(i===0))),wall.before.cells);
  check('All face corners carry UVs',wall.before.gpuUV.length===36);
  assert.deepEqual(wall.before.uv[0].uv,wall.set);
  assert.deepEqual(wall.before.selected,['cell:0']);
  assert.deepEqual(wall.after,wall.before,'HASH roundtrip preserves the cell selection, material, face bits and GPU UVs');
  await call('scene.new');return{pass:true,checks,timings,frames};
 }catch(e){return{pass:false,checks,timings,error:e.stack};}
}

// Extrude mixed children
export async function extrudeMixedChildrenChecks(page){
 const checks=[],timings=[],call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},timed=async(name,fn,limit=3500)=>{const at=performance.now(),r=await fn(),ms=performance.now()-at;timings.push({name,ms,limit});check(name+' completed-operation budget',ms<limit,{ms,limit});return r;},state=async id=>(await call('scene.inspect')).objects.find(n=>n.hash===id),mesh=id=>call('diagnostics.mesh',{id,geometry:true}),same=(a,b)=>a.positionsSHA256===b.positionsSHA256&&a.indicesSHA256===b.indicesSHA256;
 const rectangle=(w,h)=>({version:2,approximation:{angle:10},next:10,vertices:{a:[0,0,0],b:[w,0,0],c:[w,h,0],d:[0,h,0]},segments:{ab:{id:'ab',a:'a',b:'b',ha:[0,0,0],hb:[0,0,0],sequence:'q'},bc:{id:'bc',a:'b',b:'c',ha:[0,0,0],hb:[0,0,0],sequence:'q'},cd:{id:'cd',a:'c',b:'d',ha:[0,0,0],hb:[0,0,0],sequence:'q'},da:{id:'da',a:'d',b:'a',ha:[0,0,0],hb:[0,0,0],sequence:'q'}},sequences:[{id:'q',closed:true,first:'a',segments:['ab','bc','cd','da']}],freeHandles:{}});
 const profile=async(parent,w=100,h=80)=>{const n=await call('scene.create',{type:'spline',...(parent===undefined?{}:{parent})});await call('spline.replace',{id:n.hash,data:rectangle(w,h)});return n;};
 try{
  await call('scene.new');await call('view.set',{index:2,single:true,mode:'object',shading:'solid-isoparms'});
  const p=await profile(),cube=await call('scene.create',{type:'cube',params:{'size x':10,'size y':12,'size z':14}}),parent=await timed('Create Extrude with mixed explicit inputs',()=>call('scene.create',{type:'extrude',inputs:[cube.hash,p.hash],params:{offset:21}}));
  const baseline=await mesh(parent.hash);check('Mixed explicit input extrudes only the 100 by 80 profile',!parent.buildError&&baseline.finite&&baseline.indicesValid&&Math.abs(Math.abs(baseline.signedVolume)-168000)<.01,{parent,baseline});
  check('Ignored native cube still evaluates and remains visible',(await state(cube.hash)).mesh?.visible&&(await mesh(cube.hash)).finite);
  const empty=await call('scene.create',{type:'extrude'}),emptyCube=await timed('Create ignored native child under empty Extrude',()=>call('scene.create',{type:'cube',parent:empty.hash}));check('Only ignored children leave Extrude empty and healthy',!(await state(empty.hash)).mesh&&!(await state(empty.hash)).buildError&&(await state(emptyCube.hash)).mesh?.visible);
  const polygon=await call('scene.create',{type:'cube'});await call('scene.convert',{id:polygon.hash});await call('scene.convert',{id:polygon.hash});const polygonBefore=await mesh(polygon.hash);await timed('Reparent polygon under populated Extrude',()=>call('scene.update',{id:polygon.hash,parent:parent.hash}));check('Ignored polygon geometry and Extrude remain unchanged',same(polygonBefore,await mesh(polygon.hash))&&same(baseline,await mesh(parent.hash))&&(await state(polygon.hash)).mesh.visible);
  const polygonCopy=await call('scene.create',{type:'instance',params:{object:polygon.hash}});await timed('Reparent polygon Instance under Extrude',()=>call('scene.update',{id:polygonCopy.hash,parent:parent.hash}));check('Polygon Instance is accepted as an ignored visible child',(await state(polygonCopy.hash)).mesh?.visible&&same(baseline,await mesh(parent.hash)));
  const light=await call('scene.create',{type:'infinite',parent:parent.hash});check('Light child does not enter profile evaluation',!(await state(parent.hash)).buildError&&same(baseline,await mesh(parent.hash))&&(await state(light.hash)).parent===parent.hash);
  const child=await call('scene.create',{type:'extrude',parent:parent.hash,params:{offset:7}});
  await profile(child.hash,12,15);const childGeometry=await mesh(child.hash);check('Nested Extrude evaluates independently without becoming a parent profile',Math.abs(Math.abs(childGeometry.signedVolume)-1260)<.01&&(await state(child.hash)).mesh.visible&&same(baseline,await mesh(parent.hash)));
  const childFlags=await page.evaluate(h=>({own:frameEngine.splineDisplays.get(h)?.consumed,source:frameEngine.splineDisplays.get(nodes.find(n=>n.parent===nodes.find(n=>n.nativeHash===h).id&&n.type==='spline').nativeHash)?.consumed}),child.hash);check('Ignored generated child stays visible while its own profile is consumed',childFlags.own===false&&childFlags.source===true,childFlags);
  await timed('Edit ignored solid without rebuilding parent geometry',()=>call('scene.update',{id:cube.hash,params:{'size x':24}}));check('Ignored solid updates its own volume only',Math.abs(Math.abs((await mesh(cube.hash)).signedVolume)-24*12*14)<.01&&same(baseline,await mesh(parent.hash)));await call('edit.history',{action:'undo'});check('Undo ignored child edit retains parent geometry',Math.abs(Math.abs((await mesh(cube.hash)).signedVolume)-10*12*14)<.01&&same(baseline,await mesh(parent.hash)));await call('edit.history',{action:'redo'});check('Redo ignored child edit retains parent geometry',same(baseline,await mesh(parent.hash)));
  await timed('Remove last valid profile with other children retained',()=>call('scene.update',{id:p.hash,parent:''}));check('No valid profile removes stale Extrude output',!(await state(parent.hash)).mesh&&!(await state(parent.hash)).buildError&&(await state(cube.hash)).mesh.visible&&(await state(child.hash)).mesh.visible);await call('edit.history',{action:'undo'});check('Undo restores exact valid-profile geometry',same(baseline,await mesh(parent.hash)));
  const saved=await call('scene.export',{includeData:true});await timed('HASH restores mixed children and independent outputs',()=>call('scene.open',{name:'mixed-extrude.hash',base64:saved.base64}),6000);check('HASH keeps ignored children and correct Extrude geometry',same(baseline,await mesh(parent.hash))&&(await state(cube.hash)).mesh.visible&&(await state(polygonCopy.hash)).mesh.visible&&(await state(child.hash)).mesh.visible&&!(await state(parent.hash)).buildError);
  await call('scene.new');await call('view.set',{index:2,single:true,mode:'object'});
  const stock=await call('scene.create',{type:'group'}),stockProfile=await profile(stock.hash),stockCube=await call('scene.create',{type:'cube',parent:stock.hash}),instance=await call('scene.create',{type:'instance',params:{object:stock.hash}}),generated=await timed('Extrude mixed group Instance',()=>call('scene.create',{type:'extrude',inputs:[instance.hash],params:{offset:21}}));
  check('Group Instance does not expose descendants to Extrude',!generated.buildError&&!(await state(generated.hash)).mesh);
  const flags=await page.evaluate(h=>({curves:frameEngine.scene.curveReplicas.filter(m=>m.hashId===h).map(m=>m.frameVisible),meshes:frameEngine.scene.meshes.filter(m=>m.hashId===h).map(m=>m.frameVisible)}),instance.hash);check('Ignored group retains both curve and mesh occurrences',flags.curves.length===1&&flags.curves[0]===true&&flags.meshes.length===1&&flags.meshes[0]===true,flags);
  await call('scene.update',{id:instance.hash,params:{object:stockProfile.hash}});
  check('Direct profile Instance supplies an Extrude input',Math.abs(Math.abs((await mesh(generated.hash)).signedVolume)-168000)<.01);
  await timed('Edit spline source of direct Instance',()=>call('spline.replace',{id:stockProfile.hash,data:rectangle(120,80)}));check('Instance source edits still rebuild dependent Extrude',Math.abs(Math.abs((await mesh(generated.hash)).signedVolume)-201600)<.01);const prior=await mesh(generated.hash);await call('scene.update',{id:stockCube.hash,params:{'size x':30}});check('Ignored Instance source mesh edit leaves extrusion unchanged',same(prior,await mesh(generated.hash)));
  await call('scene.select',{ids:[generated.hash]});await call('view.set',{focusSelection:true});const frames=await timed('Render mixed native children',()=>call('diagnostics.frame',{frames:6}),5000);check('Mixed children meet native CPU and GPU frame budgets',frames.timestampQueries&&frames.frames.every(f=>f.cpuMs<35&&f.gpuMs>0&&f.gpuMs<80),frames);
  await call('scene.new');return {pass:true,checks,timings,frames};
 }catch(error){return {pass:false,checks,timings,error:error.stack};}
}

// Extrude pivot
export async function extrudePivotBrowserChecks(page){
 const checks=[],call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
 const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});assert.ok(pass,name+': '+JSON.stringify(detail));};
 const near=(a,b)=>a.length===b.length&&a.every((v,i)=>Math.abs(v-b[i])<1e-5);
 const inspect=async hash=>(await call('scene.inspect')).objects.find(n=>n.hash===hash);
 const localMin=hash=>page.evaluate(async h=>{const {vertices}=await frameEngine.readGeometry(h),min=[Infinity,Infinity,Infinity];for(let i=0;i<vertices.length;i++)min[i%3]=Math.min(min[i%3],vertices[i]);return min;},hash);
 try{
  await call('scene.new');await call('view.set',{index:2,single:true,mode:'object'});
  await page.locator('#btnExtrude').click();let owner=(await call('scene.inspect')).objects.find(n=>n.type==='extrude');
  check('Toolbar creates an empty Extrude at the origin',owner&&!owner.mesh&&near(owner.pivot.slice(9),[0,0,0]),owner);
  const spline=await call('scene.create',{type:'spline',parent:owner.hash});
  const data=await page.evaluate(()=>{const K=FrameSpline.K(),d=K.createSplineData(),q=K.addSplineSequence(d,true),v=[[10,20,0],[40,20,0],[40,60,0],[10,60,0]].map(p=>K.addSplineVertex(d,p));v.forEach((id,i)=>K.addSplineSegment(d,q,id,v[(i+1)%v.length]));return d;});
  const started=performance.now();await call('spline.replace',{id:spline.hash,data});owner=await inspect(owner.hash);
  check('First Extrude surface settles within 2500 ms',performance.now()-started<2500,{ms:performance.now()-started});
  check('Adding a profile sets the lower near left local corner',owner.mesh?.triangles>0&&near(owner.pivot.slice(9),[10,20,0]),owner.pivot);
  const square=await call('scene.create',{type:'square'});
  const colors=await page.evaluate(([s,q])=>[s,q].map(id=>getComputedStyle(document.querySelector(`[data-id="${id}"] .ob-name`)).getPropertyValue('--object-color').trim()),[spline.id,square.id]);
  check('Editable and parametric spline rows share the curve palette',colors.every(c=>c==='#7bbcd2'),colors);
  owner=await call('scene.update',{id:owner.hash,params:{offset:-15}});
  check('Negative Extrude uses the actual minimum depth',near(owner.pivot.slice(9),await localMin(owner.hash))&&near(owner.pivot.slice(9),[10,20,-15]),owner.pivot);
  await call('scene.select',{ids:[owner.hash]});
  const geometryBefore=await call('diagnostics.mesh',{id:owner.hash,geometry:true});
  await call('view.set',{pivot:true});await call('transform.set',{channel:'position',axis:0,value:17});await call('view.set',{pivot:false});
  owner=await inspect(owner.hash);const geometryAfter=await call('diagnostics.mesh',{id:owner.hash,geometry:true}),explicit=owner.pivot;
  check('Editing the corner pivot leaves geometry and world frame in place',geometryBefore.positionsSHA256===geometryAfter.positionsSHA256&&near(owner.worldMatrix.slice(12,15),[0,0,0]),{before:geometryBefore.positionsSHA256,after:geometryAfter.positionsSHA256,world:owner.worldMatrix});
  owner=await call('scene.update',{id:owner.hash,params:{offset:-25}});
  check('Parameter changes preserve an explicitly edited pivot',near(owner.pivot,explicit),owner.pivot);
  const saved=await call('scene.export',{includeData:true});await call('scene.open',{name:'extrude-pivot.hash',base64:saved.base64});owner=await inspect(owner.hash);
  check('HASH preserves the explicit Extrude pivot',near(owner.pivot,explicit),owner.pivot);
  const freshSpline=await call('scene.create',{type:'spline'});await call('spline.replace',{id:freshSpline.hash,data});
  const fresh=await call('scene.create',{type:'extrude',inputs:[freshSpline.hash],params:{offset:12}}),corner=fresh.pivot;
  check('API creation sets the local corner',near(corner.slice(9),await localMin(fresh.hash))&&near(corner.slice(9),[10,20,0]),corner);
  const editable=await call('scene.convert',{id:fresh.hash});
  check('Make Editable retains the default Extrude corner',editable.type==='spline_patch'&&near(editable.pivot,corner),editable.pivot);
  await call('edit.history',{action:'undo'});const undone=await inspect(fresh.hash);
  check('Undo restores Extrude with its corner',undone.type==='extrude'&&near(undone.pivot,corner),undone.pivot);
  await call('edit.history',{action:'redo'});const redone=await inspect(fresh.hash);
  check('Redo retains the editable corner',redone.type==='spline_patch'&&near(redone.pivot,corner),redone.pivot);
  await call('scene.new');return {pass:true,checks};
 }catch(error){return {pass:false,checks,error:error.stack};}
}

// Extrude caps
export async function extrudeCapsBrowserChecks(page){
 const checks=[],timings=[],call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
 const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));};
 const state=async id=>(await call('scene.inspect')).objects.find(n=>n.hash===id);
 const caps=async(id,offset)=>{
  await call('diagnostics.mesh',{id,geometry:true});
  return page.evaluate(async({id,offset})=>{
   const {vertices,indices}=await frameEngine.readGeometry(id),edges=new Map();let start=0,end=0,walls=0;
   for(let i=0;i<indices.length;i+=3){const z=[0,1,2].map(j=>vertices[indices[i+j]*3+2]);if(z.every(v=>Math.abs(v)<1e-5))start++;else if(z.every(v=>Math.abs(v-offset)<1e-5))end++;else walls++;
    for(let j=0;j<3;j++){const a=indices[i+j],b=indices[i+(j+1)%3],key=Math.min(a,b)+':'+Math.max(a,b);edges.set(key,(edges.get(key)||0)+1);}}
   return {start,end,walls,boundary:[...edges.values()].filter(n=>n===1).length,nonManifold:[...edges.values()].some(n=>n>2)};
  },{id,offset});
 };
 try{
  await call('scene.new');await call('view.set',{single:true,index:2,mode:'object',shading:'solid-isoparms'});
  const profile=await call('scene.create',{type:'spline'}),data=await page.evaluate(()=>frameWasm.splinePrimitive('square',{'side 1':40,'side 2':30},true).data);
  await call('spline.replace',{id:profile.hash,data});
  const owner=await call('scene.create',{type:'extrude',inputs:[profile.hash],params:{offset:20}});
  check('New Extrude enables both caps',owner.params['start cap']===true&&owner.params['end cap']===true,owner.params);
  await call('scene.select',{ids:[owner.hash]});await page.locator('#tabAttributes').click();
  const buttons=page.locator('#attrContent [aria-label="Extrude caps"] button');
  check('Caps occupy one row with two independent buttons',await buttons.count()===2&&await buttons.nth(0).textContent()==='Start'&&await buttons.nth(1).textContent()==='End');
  await call('scene.update',{id:owner.hash,params:{'start fillet':2,'end fillet':2,'start fillet type':'round','end fillet type':'flat'}});
  const field=key=>page.locator('#attrContent [data-field="'+key+'"]');
  await field('start cap').click();let s=await state(owner.hash),geometry=await caps(owner.hash,20);
  check('Start click removes only its cap and Fillet controls',s.params['start cap']===false&&s.params['end cap']===true&&s.params['start fillet']===2&&await field('start fillet').count()===0&&await field('start fillet type').count()===0&&await field('end fillet').count()===1&&geometry.start===0&&geometry.end>0,{params:s.params,geometry});
  await field('end cap').click();s=await state(owner.hash);geometry=await caps(owner.hash,20);
  check('Both disabled caps ignore retained fillets and use direct walls',await field('end fillet').count()===0&&await field('end fillet type').count()===0&&s.params['end fillet']===2&&s.evaluation.report.backend==='planar-extrude'&&geometry.start===0&&geometry.end===0&&geometry.walls===8,{params:s.params,geometry});
  await call('edit.history',{action:'undo'});s=await state(owner.hash);
  check('Undo restores End cap and its Fillet row',s.params['end cap']===true&&await field('end fillet').count()===1&&await field('start fillet').count()===0,s.params);
  await call('edit.history',{action:'redo'});s=await state(owner.hash);
  check('Redo hides End Fillet again',s.params['end cap']===false&&await field('end fillet').count()===0,s.params);
  const saved=await call('scene.export',{includeData:true});await call('scene.open',{name:'extrude-caps.hash',base64:saved.base64});s=await state(owner.hash);geometry=await caps(owner.hash,20);
  check('Binary HASH preserves cap states and hidden Fillet values',s.params['start cap']===false&&s.params['end cap']===false&&s.params['start fillet']===2&&s.params['end fillet']===2&&geometry.start===0&&geometry.end===0,{params:s.params,geometry});
  await call('scene.select',{ids:[owner.hash]});await field('start cap').click();s=await state(owner.hash);
  check('Re-enabling Start restores its saved Fillet controls',s.params['start fillet']===2&&s.params['start fillet type']==='round'&&await field('start fillet').count()===1&&await field('start fillet type').count()===2,s.params);
  // Native builds, independent editable-cage resolution and negative offsets.
  for(const fillet of [0,2])for(const kind of fillet?['flat','round']:['flat'])for(const offset of [20,-20])for(const start of [true,false])for(const end of [true,false]){
   const params={offset,'start cap':start,'end cap':end,'start fillet':fillet,'end fillet':fillet,'start fillet type':kind,'end fillet type':kind},label=`${offset} ${kind} ${fillet} caps ${start}/${end}`,at=performance.now();
   await call('scene.update',{id:owner.hash,params});const before=await caps(owner.hash,offset),ms=performance.now()-at;timings.push({name:label,ms,budget:2500});
   check(label+' native caps and open boundaries',ms<2500&&(before.start>0)===start&&(before.end>0)===end&&before.walls>0&&!before.nonManifold&&(before.boundary===0)===(start&&end),before);
   await call('scene.convert',{id:owner.hash});const after=await caps(owner.hash,offset);
   check(label+' Make Editable preserves caps',JSON.stringify(after)===JSON.stringify(before),{before,after});
   await call('edit.history',{action:'undo'});
  }
  // A profile with a hole must retain the hole walls with either cap open.
  const hole=await page.evaluate(()=>{const K=FrameSpline.K(),outer=frameWasm.splinePrimitive('square',{'side 1':40,'side 2':30},true).data,inner=frameWasm.splinePrimitive('square',{'side 1':10,'side 2':10},true).data;for(const p of Object.values(inner.vertices)){p[0]+=10;p[1]+=10;}return K.merge([outer,inner]);});
  await call('spline.replace',{id:profile.hash,data:hole});
  for(const start of [true,false])for(const end of [true,false]){
   await call('scene.update',{id:owner.hash,params:{offset:20,'start cap':start,'end cap':end,'start fillet':0,'end fillet':0}});const before=await caps(owner.hash,20);
   check('Hole walls survive caps '+start+'/'+end,(before.start>0)===start&&(before.end>0)===end&&before.walls===16&&!before.nonManifold,before);
   await call('scene.convert',{id:owner.hash});const after=await caps(owner.hash,20);
   check('Editable hole preserves caps '+start+'/'+end,JSON.stringify(after)===JSON.stringify(before),{before,after});await call('edit.history',{action:'undo'});
  }
  await call('scene.new');return {pass:true,checks,timings};
 }catch(error){return {pass:false,checks,timings,error:error.stack};}
}

// Spline patch normals
const {normalOracle, shading, splinePatchNormalChecks} = (() => {
  const _logs = [], console = createCapturedConsole(_logs);
  // Independent corner-star oracle: union manifold edge endpoints by the authored
// fixture seam rule (or the 44-degree polygon rule), then area-weight each fan.
function normalOracle({positions:p,indices:ix,aliases,normals},{hardEdge=null,integrityOnly=false}={}){
 const parents=ix.map((_,i)=>i),root=i=>{while(parents[i]!==i){parents[i]=parents[parents[i]];i=parents[i];}return i;},join=(a,b)=>{parents[root(b)]=root(a);},faces=[],edges=new Map(),dot=(a,b)=>a.reduce((s,x,k)=>s+x*b[k],0),unit=a=>{const l=Math.hypot(...a);return a.map(x=>x/(l||1));};
 for(let c=0;c<ix.length;c+=3){const [a,b,d]=ix.slice(c,c+3).map(i=>p.slice(i*3,i*3+3)),u=b.map((x,k)=>x-a[k]),v=d.map((x,k)=>x-a[k]);faces.push([u[1]*v[2]-u[2]*v[1],u[2]*v[0]-u[0]*v[2],u[0]*v[1]-u[1]*v[0]]);for(let k=0;k<3;k++){const a=ix[c+k],b=ix[c+(k+1)%3],key=Math.min(a,b)+':'+Math.max(a,b),e=edges.get(key)||[];e.push(c+k);edges.set(key,e);}}
 const next=c=>Math.floor(c/3)*3+(c+1)%3;
 for(const e of edges.values())if(e.length===2){
  const [a,b]=e,ap=Math.floor(a/3),bp=Math.floor(b/3);
  const smooth=hardEdge?!hardEdge(ix[a],ix[next(a)]):dot(unit(faces[ap]),unit(faces[bp]))>=Math.cos(44*Math.PI/180);
  for(const c of [a,next(a)]){const d=ix[c]===ix[b]?b:next(b);if(integrityOnly?aliases[c]===aliases[d]:smooth)join(c,d);}
 }
 let aliasPartitionMismatches=0;
 const aliasRoots=new Map(),rootAliases=new Map();
 for(let c=0;c<ix.length;c++){
  if(aliasRoots.has(aliases[c])&&aliasRoots.get(aliases[c])!==root(c))aliasPartitionMismatches++;
  if(rootAliases.has(root(c))&&rootAliases.get(root(c))!==aliases[c])aliasPartitionMismatches++;
  aliasRoots.set(aliases[c],root(c));rootAliases.set(root(c),aliases[c]);
 }
 const sums=new Map();for(let c=0;c<ix.length;c++){const key=root(c),sum=sums.get(key)||[0,0,0],face=faces[Math.floor(c/3)];for(let k=0;k<3;k++)sum[k]+=face[k];sums.set(key,sum);}
 const snorm=v=>Math.max(-1,(v<<16>>16)/32767),decode=bits=>{let x=snorm(bits&65535),y=snorm(bits>>>16),z=1-Math.abs(x)-Math.abs(y);if(z<0){const a=x;x=(1-Math.abs(y))*(a>=0?1:-1);y=(1-Math.abs(a))*(y>=0?1:-1);}return unit([x,y,z]);};
 let maxDegrees=0,bad=0,invalidAliases=0,logicalVertexMismatches=0;for(let c=0;c<ix.length;c++){if(aliases[c]*2>=normals.length){invalidAliases++;continue;}if(normals[aliases[c]*2]!==ix[c])logicalVertexMismatches++;const expected=unit(sums.get(root(c)));if(!Math.hypot(...expected))continue;const actual=decode(normals[aliases[c]*2+1]),degrees=Math.acos(Math.max(-1,Math.min(1,dot(actual,expected))))*180/Math.PI;maxDegrees=Math.max(degrees,maxDegrees);if(degrees>.05)bad++;}
 return {maxDegrees,bad,invalidAliases,logicalVertexMismatches,aliasPartitionMismatches,invalidEdges:[...edges.values()].filter(e=>e.length!==2).length};
}

async function shading(page,id){return page.evaluate(async hash=>{
 const {scene,renderer}=frameEngine,mesh=scene.meshes.find(m=>m.hashId===hash&&!m.replicaMatrix),d=renderer.device;
 async function read(b,n){const r=d.createBuffer({size:n*4,usage:GPUBufferUsage.COPY_DST|GPUBufferUsage.MAP_READ}),e=d.createCommandEncoder();e.copyBufferToBuffer(b,0,r,0,n*4);d.queue.submit([e.finish()]);await r.mapAsync(GPUMapMode.READ);const a=new Uint32Array(r.getMappedRange()).slice();r.unmap();r.destroy();return a;}
 const raw=await frameEngine.readGeometry(mesh),aliases=[],normals=[];for(const part of mesh.parts||[mesh]){const offset=normals.length/2,a=await read(part.renderIndices,part.count),n=await read(part.normals,part.normalCount*2);for(const x of a)aliases.push(x+offset);for(const word of n)normals.push(word);}
 return {positions:Array.from(raw.vertices),indices:Array.from(raw.indices),aliases,normals};
 },id);}

async function splinePatchNormalChecks(page,{baseline=false}={}){
const checks=[],timings=[],errors=[],skipped=[],check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass||!name.startsWith('Meltus '))console.log(JSON.stringify({name,pass:!!pass,...!pass?{detail}:{}}));if(!pass)throw Error(name);};
let result;
try{
 if(baseline){const html=(await readFile(new URL('../index.html',import.meta.url),'utf8')).replace(/    async function withNormalWorkspace\(gpu,work\)\{[\s\S]*?\n    \}/,'    async function withNormalWorkspace(gpu,work){return work();}');await page.route('**/index.html',route=>route.fulfill({contentType:'text/html',body:html}));await page.reload();}
 await ready(page);page.on('pageerror',e=>errors.push(e.stack));page.on('console',m=>{if(m.type()==='error')errors.push(m.text());});
 const call=(name,args={})=>page.evaluate(([name,args])=>frameAI.call(name,args),[name,args]),timed=async(name,fn)=>{const start=performance.now(),value=await fn(),ms=performance.now()-start;timings.push({name,ms,limit:5000});check(name+' latency',ms<5000,{ms});return value;},digest=id=>call('diagnostics.mesh',{id,geometry:true}),normals=async(id,label,{polygon=false,expectedSeam=null}={})=>{
   const raw=await shading(page,id);
   // Imported user scenes have no authored expected seam labels. Check the
   // contiguous area-weighted native fan instead of guessing its crease rule.
   let seamPairs=0;
   const hardEdge=expectedSeam?((a,b)=>{const at=(v,k)=>raw.positions[v*3+k];if(at(a,1)!==0||at(b,1)!==0)return false;seamPairs++;return expectedSeam==='hard';}):null;
   const oracle=normalOracle(raw,{integrityOnly:!polygon&&!expectedSeam,hardEdge});
   check(label+(polygon?' matches independent 44-degree polygon normals':expectedSeam?' matches the authored seam and smooth cell interiors':' retains contiguous area-weighted corner fans'),oracle.bad===0&&oracle.invalidAliases===0&&oracle.logicalVertexMismatches===0&&oracle.aliasPartitionMismatches===0&&(!expectedSeam||seamPairs>0),{...oracle,seamPairs});if(!baseline){const d=await call('diagnostics.normals',{id,corners:[0,1,2]});check(label+' native alias diagnostics',d.invalidAliases===0&&d.logicalVertexMismatches===0&&d.samples.length===3,d);}return oracle;};
 await page.evaluate(()=>{window.__normalGPU=[];frameEngine.renderer.device.addEventListener('uncapturederror',e=>__normalGPU.push(e.error.message));frameEngine.renderer.device.pushErrorScope('validation');});
 const files={};for(const name of ['hgr15-normal-bug','nema23-normals'])files[name]=(await readFile(new URL('scenes/'+name+'.hash',import.meta.url))).toString('base64');
 for(const [name,base64]of Object.entries(files)){
  const scene=await timed('Open '+name,()=>call('scene.open',{name:name+'.hash',base64})),patch=scene.objects.find(n=>n.type==='spline_patch'&&n.name==='NEMA23')||scene.objects.find(n=>n.type==='spline_patch'&&n.mesh?.visible)||scene.objects.find(n=>n.type==='spline_patch');check(name+' healthy native Patch',patch?.mesh?.triangles>0&&!patch.buildError,patch?.mesh);
  const before=await digest(patch.hash);await normals(patch.hash,name+' cold open');
  if(name==='hgr15-normal-bug')check('Rail points and physical volume are preserved with outward winding',before.finite&&before.indicesValid&&Math.abs(before.signedVolume/327836.06903844624-1)<1e-6&&before.bounds.min.every((v,i)=>Math.abs(v-[100,335,43.5][i])<1e-3)&&before.bounds.max.every((v,i)=>Math.abs(v-[1600,350,58.5][i])<1e-3),before);
  await timed('Rebuild '+name,()=>call('spline.rebuild',{id:patch.hash}));const rebuilt=await digest(patch.hash);check(name+' rebuild preserves coordinates and winding',rebuilt.positionsSHA256===before.positionsSHA256&&rebuilt.indicesSHA256===before.indicesSHA256,{before,rebuilt});await normals(patch.hash,name+' rebuild');
  const saved=await call('scene.export',{includeData:true});await timed('Reopen '+name,()=>call('scene.open',{name:name+'.hash',base64:saved.base64}));const reopened=await digest(patch.hash);check(name+' HASH round trip preserves coordinates and winding',reopened.positionsSHA256===before.positionsSHA256&&reopened.indicesSHA256===before.indicesSHA256,reopened);await normals(patch.hash,name+' reopen');
 }
 // Force a realistic delayed metadata map so another cold build can overwrite
 // the shared scratch unless its lease covers dense packing as well.
 await call('scene.open',{name:'hgr15-normal-bug.hash',base64:files['hgr15-normal-bug']});await call('scene.merge',{url:'tests/scenes/nema23-normals.hash'});const mixed=await call('scene.export',{includeData:true});
 await page.evaluate(()=>{const original=GPUBuffer.prototype.mapAsync;GPUBuffer.prototype.mapAsync=async function(...args){await original.apply(this,args);if(this.label==='temporary metadata readback'){const mapped=this.getMappedRange();this.getMappedRange=()=>mapped;if(new Uint32Array(mapped)[17]===1520&&!window.__normalDelayed){window.__normalDelayed=true;await new Promise(resolve=>setTimeout(resolve,400));}}};});
 const mixedScene=await timed('Parallel cold Patch uploads with delayed metadata',()=>call('scene.open',{name:'mixed-normal-race.hash',base64:mixed.base64}));check('Motor metadata delay exercises the shared scratch lease',await page.evaluate(()=>!!__normalDelayed));for(const patch of mixedScene.objects.filter(n=>n.type==='spline_patch').sort((a,b)=>Number(b.name==='NEMA23')-Number(a.name==='NEMA23')))await normals(patch.hash,'Parallel '+patch.name);
 // The full assembly is a local user fixture, deliberately excluded from Git.
 let assemblyBase64;try{assemblyBase64=(await readFile(new URL('scenes/meltus8-normals.hash',import.meta.url))).toString('base64');}catch(error){if(error.code!=='ENOENT')throw error;skipped.push({fixture:'meltus8-normals.hash',reason:'Optional full user assembly is retained locally, not published'});}const assemblyBefore=new Map();let assemblyFrames=null;
 if(assemblyBase64){
 for(let attempt=0;attempt<3;attempt++){
  const scene=await timed('Meltus assembly open '+attempt,()=>call('scene.open',{name:'meltus8-normals.hash',base64:assemblyBase64})),canonical=new Set(await page.evaluate(()=>frameEngine.scene.meshes.filter(m=>!m.replicaMatrix).map(m=>m.hashId)));
  check('Meltus '+attempt+' evaluates every surface',scene.objects.every(n=>!n.buildError),scene.objects.filter(n=>n.buildError));
  for(const n of scene.objects.filter(n=>n.mesh&&canonical.has(n.hash))){const d=await digest(n.hash);if(!attempt)assemblyBefore.set(n.hash,d);else{const before=assemblyBefore.get(n.hash);check('Meltus '+attempt+' retains '+n.name+' geometry',before.positionsSHA256===d.positionsSHA256&&before.indicesSHA256===d.indicesSHA256,{before,after:d});}await normals(n.hash,'Meltus '+attempt+' '+n.name);}
 }
 assemblyFrames=await call('diagnostics.frame',{frames:3});check('Meltus assembly CPU/GPU frame budgets',assemblyFrames.timestampQueries&&assemblyFrames.frames.every(f=>f.cpuMs<35&&f.gpuMs>0&&f.gpuMs<80),assemblyFrames);
 }
 // An all-CPU closed cage exercises incremental GPU index remapping after the
 // raw resolver orientation has been reversed by closed-shell assembly.
 // Two open neighboring authored cells: shallow planar kink versus two
 // strips of the same translated cubic surface. Neither oracle reads the
 // worker seam flags, generated topology metadata, or classifier settings.
 for(const kind of ['shallow','ribbon','pentagon']){
  await call('scene.new');
  const sample=await call('scene.create',{type:'spline_patch',name:'Analytic '+kind});
  const cage=await page.evaluate(kind=>{
   const K=FrameSpline.K(),d=K.createSplineData({angle:kind==='ribbon'?32:10}),z=kind==='ribbon'?0:2;
   if(kind==='pentagon'){
    const points=[[0,0,0],[100,0,0],[115,60,15],[50,100,20],[-15,60,10],[0,-70,65],[100,-70,65]];
    const vertices=points.map(point=>K.addSplineVertex(d,point));
    for(const [a,b] of [[0,1],[1,2],[2,3],[3,4],[4,0],[0,5],[5,6],[6,1]])K.addSplineSegment(d,K.addSplineSequence(d),vertices[a],vertices[b]);
    return d;
   }
   const v=[[0,0,0],[100,0,0],[0,70,0],[0,-70,z],[100,70,0],[100,-70,z]].map(p=>K.addSplineVertex(d,p));
   const add=(a,b)=>K.addSplineSegment(d,K.addSplineSequence(d),v[a],v[b]);
   const seam=add(0,1),a=[add(1,4),add(4,2),add(2,0)],b=[add(0,3),add(3,5),add(5,1)];
   if(kind==='ribbon')for(const [id,dir]of [[seam,1],[a[1],-1],[b[1],1]]){
    const e=d.segments[id];e.ha=[30*dir,0,26];e.hb=[-30*dir,0,26];e.soft=true;
   }
   return d;
  },kind);
  await call('spline.replace',{id:sample.hash,data:cage});
  const evaluated=(await call('scene.inspect')).objects.find(n=>n.hash===sample.hash);
  check(kind+' has two resolved cells',evaluated?.evaluation?.report?.cells===2&&evaluated.mesh?.triangles>=4,{mesh:evaluated?.mesh,report:evaluated?.evaluation?.report,error:evaluated?.buildError});
  await normals(sample.hash,kind,{expectedSeam:kind==='ribbon'?'smooth':'hard'});
  if(kind==='shallow'){
   const converted=await call('scene.convert',{id:sample.hash});
   check('To Editable changes the shallow Patch into a polygon object',converted.type==='mesh',converted.type);
   await normals(converted.hash,'Converted shallow fold',{polygon:true});
   await call('edit.history',{action:'undo'});
   const restored=(await call('scene.inspect')).objects.find(n=>n.hash===sample.hash);
   check('Undo restores the original Patch owner',restored?.type==='spline_patch',restored?.type);
   await normals(sample.hash,'Restored shallow Patch',{expectedSeam:'hard'});
  }
 }
 // Exercise the real partial native preview path on a two-cell spatial
 // cage. Compare corner splits on the authored sampled shared edge only;
 // local and committed mesh IDs and tessellation order may differ.
 await call('scene.new');
 const live=await call('scene.create',{type:'spline_patch',name:'Spatial seam preview'});
 const spatial=await page.evaluate(()=>{
  const K=FrameSpline.K(),data=K.createSplineData();
  const v=[[0,0,0],[100,0,0],[0,70,0],[0,-70,0]].map(p=>K.addSplineVertex(data,p));
  const add=(a,b)=>K.addSplineSegment(data,K.addSplineSequence(data),v[a],v[b]),seam=add(0,1);
  for(const e of [add(1,2),add(2,0),add(0,3),add(3,1)])Object.assign(data.segments[e],{ha:[9,-10,16],hb:[-11,7,10],soft:true});
  Object.assign(data.segments[seam],{ha:[34,5,8],hb:[-34,6,-8],soft:true});return {data,seam};
 });
 await call('spline.replace',{id:live.hash,data:spatial.data});
 await call('view.set',{single:true,shading:'solid-isoparms'});
 await call('scene.select',{ids:[live.hash],mode:'vertex',components:['h:'+spatial.seam+':ha']});
 const seamCurve=preview=>page.evaluate(({hash,seam,preview})=>{
  const target=preview&&window.__patchNormalTestGesture?window.__patchNormalTestGesture.n:nodes.find(x=>x.nativeHash===hash);
  const K=FrameSpline.K(),cp=K.segmentPoints(target.splineData||FrameSpline.states.get(target.id).data,seam);
  return Array.from({length:257},(_,i)=>K.cubicPoint(cp,i/256));
 },{hash:live.hash,seam:spatial.seam,preview});
 await page.evaluate(()=>{
  const t=FrameSpline.beginTransform();if(!t)throw Error('Spatial seam gesture could not start');
  const m=[1,0,0,0,0,1,0,0,0,0,1,0,0,0,2,1];t.independent=true;window.__patchNormalTestGesture=t;
  FrameSpline.applyTransform(t,m);
 });
 const seamSplits=async preview=>page.evaluate(async({hash,preview,curve})=>{
  const r=frameEngine.renderer,mesh=(preview&&r.patchPreview?.base.hashId===hash)?r.patchPreview.mesh:frameEngine.scene.meshes.find(m=>m.hashId===hash&&!m.replicaMatrix),device=r.device;
  if(mesh.fastPatch?.normalTask)await mesh.fastPatch.normalTask;
  async function read(buffer,Type,count){
   const U=GPUBufferUsage,b=device.createBuffer({size:count*4,usage:U.COPY_DST|U.MAP_READ}),e=device.createCommandEncoder();
   let bounce=null;
   try{
    if(!(buffer.usage&U.COPY_SRC)){
     if(!(buffer.usage&U.STORAGE))throw Error("Unobservable GPU buffer: "+buffer.label);
     bounce=device.createBuffer({size:count*4,usage:U.STORAGE|U.COPY_SRC});
     const module=device.createShaderModule({code:"@group(0) @binding(0) var<storage,read> source:array<u32>; @group(0) @binding(1) var<storage,read_write> outputWords:array<u32>; @compute @workgroup_size(64) fn copy(@builtin(global_invocation_id) id:vec3u){if(id.x<arrayLength(&outputWords)){outputWords[id.x]=source[id.x];}}"});
     const pipeline=device.createComputePipeline({layout:"auto",compute:{module,entryPoint:"copy"}});
     const group=device.createBindGroup({layout:pipeline.getBindGroupLayout(0),entries:[{binding:0,resource:{buffer}},{binding:1,resource:{buffer:bounce}}]});
     const pass=e.beginComputePass();pass.setPipeline(pipeline);pass.setBindGroup(0,group);pass.dispatchWorkgroups(Math.ceil(count/64));pass.end();
    }
    e.copyBufferToBuffer(bounce||buffer,0,b,0,count*4);device.queue.submit([e.finish()]);await b.mapAsync(GPUMapMode.READ);return new Type(b.getMappedRange()).slice();
   }finally{b.destroy();bounce?.destroy();}
  }
  const [p,I,A]=await Promise.all([read(mesh.positions,Float32Array,mesh.vertexCount*3),read(mesh.indices,Uint32Array,mesh.count),read(mesh.renderIndices,Uint32Array,mesh.count)]);
  const onCurve=vi=>{
   const px=p[vi*3],py=p[vi*3+1],pz=p[vi*3+2];
   for(let i=0;i<curve.length-1;i++){
    const a=curve[i],b=curve[i+1],abx=b[0]-a[0],aby=b[1]-a[1],abz=b[2]-a[2],len2=abx*abx+aby*aby+abz*abz;
    const t=len2>0?Math.max(0,Math.min(1,((px-a[0])*abx+(py-a[1])*aby+(pz-a[2])*abz)/len2)):0;
    if(Math.hypot(px-(a[0]+abx*t),py-(a[1]+aby*t),pz-(a[2]+abz*t))<5e-2)return true;
   }
   return false;
  };
  const onSeam=new Uint8Array(mesh.vertexCount);
  for(let vi=0;vi<mesh.vertexCount;vi++)if(onCurve(vi))onSeam[vi]=1;
  const splits=[];
  const edges=new Map();
  for(let j=0;j<I.length;j+=3)for(let k=0;k<3;k++){
   const a=j+k,b=j+(k+1)%3;let x=I[a],y=I[b],u=A[a],v=A[b];if(x>y){[x,y]=[y,x];[u,v]=[v,u];}
   if(!onSeam[x]||!onSeam[y])continue;
   const edge=x+'|'+y,list=edges.get(edge)||[];list.push([u,v]);edges.set(edge,list);
  }
  for(const list of edges.values())if(list.length===2)splits.push(list[0].map((alias,k)=>alias!==list[1][k]));
  return splits;
 },{hash:live.hash,preview,curve:await seamCurve(preview)});
 try{
  await page.waitForFunction(hash=>{const m=frameEngine.scene.meshes.find(x=>x.hashId===hash&&!x.replicaMatrix);return !FrameSpline.busy&&(frameEngine.renderer.patchPreview?.base.hashId===hash||(m?.fastPatch&&!m.fastPatch.normalTask));},live.hash,{timeout:5000});
  const held=await seamSplits(true);
  check('Held nonplanar preview retains the authored hard seam',held.length>0&&held.every(e=>e?.every(Boolean)),held);
  await page.evaluate(async()=>{FrameSpline.finishTransform(__patchNormalTestGesture,true);delete window.__patchNormalTestGesture;await FrameSpline.flush();});
  const committed=await seamSplits(false);
  check('Committed seam aliases match held native preview',committed.length>=held.length&&committed.every(e=>e?.every(Boolean)),{held,committed});
 }finally{await page.evaluate(()=>{if(window.__patchNormalTestGesture){FrameSpline.finishTransform(__patchNormalTestGesture,false);delete window.__patchNormalTestGesture;}});}
 await call('scene.new');const patch=await call('scene.create',{type:'spline_patch'}),data=await page.evaluate(()=>{const K=FrameSpline.K(),d=K.createSplineData(),v=[[0,0,0],[30,0,0],[0,20,0],[0,0,40]].map(p=>K.addSplineVertex(d,p));for(const [a,b]of [[0,1],[1,2],[2,0],[0,3],[1,3],[2,3]])K.addSplineSegment(d,K.addSplineSequence(d),v[a],v[b]);return d;});
 await call('spline.replace',{id:patch.hash,data});const source=(await call('scene.inspect')).objects.find(n=>n.parent===patch.hash),cage=(await call('spline.inspect',{id:source.hash})).data;cage.vertices[Object.keys(cage.vertices)[1]][0]+=2;
 await call('spline.replace',{id:source.hash,data:cage});const edited=await digest(patch.hash),evaluation=(await call('scene.inspect')).objects.find(n=>n.hash===patch.hash).evaluation;check('Closed CPU-cell edit uses outward GPU RMF-Ribbon update',edited.signedVolume>0&&evaluation.report.backend==='gpu-rmf-patch'&&evaluation.report.inPlace,{edited,report:evaluation.report});await normals(patch.hash,'Incremental tetrahedron');await call('spline.rebuild',{id:patch.hash});const rebuilt=await digest(patch.hash);check('Incremental winding equals fresh assembly',edited.positionsSHA256===rebuilt.positionsSHA256&&edited.indicesSHA256===rebuilt.indicesSHA256,{edited,rebuilt});
 const frames=await call('diagnostics.frame',{frames:3});check('Hardware CPU/GPU frame budgets',frames.timestampQueries&&frames.frames.every(f=>f.cpuMs<35&&f.gpuMs>0&&f.gpuMs<80),frames);
 // Paged shading still uses the same logical-vertex contract and diagnostics.
 const paged=await call('mesh.create',{vertices:[0,0,0,30,0,0,0,20,0,0,0,40],indices:[0,2,1,0,1,3,1,2,3,2,0,3],storage:'texture'});await normals(paged.hash,'Texture-backed tetrahedron',{polygon:true});
 const gpu=await page.evaluate(async()=>({validation:(await frameEngine.renderer.device.popErrorScope())?.message||null,uncaptured:__normalGPU}));check('No browser or GPU errors',!errors.length&&!gpu.validation&&!gpu.uncaptured.length,{errors,gpu});result={pass:true,checks,timings,gpu,frames,assemblyFrames,skipped};
}catch(error){result={pass:false,checks,timings,errors,skipped,error:error.stack};}return result;
}
  return {normalOracle, shading, splinePatchNormalChecks};
})();
export {normalOracle, shading, splinePatchNormalChecks};

// Fast spline patch
export async function fastSplinePatchChecks(pool) {
  return (async () => {
    const {launch, ready} = pool;
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    const headless=process.env.FRAME_HEADLESS!=='0';
const checks=[];
const check=(name,pass,detail)=>{
  checks.push({name,pass:!!pass,...detail!==undefined?{detail}:{}});
  console.log((pass?'PASS':'FAIL')+' '+name+(detail!==undefined&&!pass?' '+JSON.stringify(detail):''));
};

const session=await launch({headless});
const {page}=session;
const errors=[];
page.on('pageerror',e=>errors.push(e.stack||e.message));
try{
  await ready(page);
  await page.evaluate(()=>{
    window.__gpuErrors=[];
    frameEngine.renderer.device.addEventListener('uncapturederror',e=>__gpuErrors.push(e.error.message));
    frameEngine.renderer.device.pushErrorScope('validation');
  });

  // 1. Default Spline Patch UI/params (CAD default, Auto LOD ON, Subdivision hidden in CAD & 1..256 in Organic) + Resolver reuse
  const gridPatch=await page.evaluate(async()=>{
    await frameAI.call('scene.new');
    const sp=await frameAI.call('scene.create',{type:'spline',name:'GridCage'});
    const rows=6,cols=6; // 36 quads -> 7*6*2 = 84 edges (>64!)
    const vertices={},segments={},sequences=[];
    const vid=(r,c)=>'v_'+r+'_'+c;
    for(let r=0;r<=rows;r++)for(let c=0;c<=cols;c++){
      vertices[vid(r,c)]=[c*40,Math.sin(r*0.5)*Math.cos(c*0.5)*20,r*40];
    }
    let next=1;
    const addEdge=(a,b)=>{
      const id='s'+(next++),qid='q'+next;
      segments[id]={id,a,b,ha:[0,0,0],hb:[0,0,0],sequence:qid};
      sequences.push({id:qid,closed:false,first:a,segments:[id]});
    };
    for(let r=0;r<=rows;r++)for(let c=0;c<cols;c++)addEdge(vid(r,c),vid(r,c+1));
    for(let r=0;r<rows;r++)for(let c=0;c<=cols;c++)addEdge(vid(r,c),vid(r+1,c));
    await frameAI.call('spline.replace',{id:sp.hash,data:{version:2,approximation:{angle:10},next,vertices,segments,sequences,freeHandles:{}}});
    const patch=await frameAI.call('scene.create',{type:'spline_patch',name:'AdaptiveGrid',inputs:[sp.hash]});
    await frameAI.call('scene.select',{ids:[patch.hash]});
    const uiCadHasSubdiv=!!document.querySelector('#attrContent [data-field="subdivision"]');
    const defParams=(await frameAI.call('scene.inspect')).objects.find(o=>o.hash===patch.hash)?.params;
    // Toggle to Organic -> subdivision input appears
    await frameAI.call('scene.update',{id:patch.hash,params:{mode:'organic'}});
    const uiOrgHasSubdiv=!!document.querySelector('#attrContent [data-field="subdivision"]');
    await frameAI.call('scene.update',{id:patch.hash,params:{mode:'cad'}});
    // Now move ALL 49 vertices (>64 edges moved!), expand AABB, and flatten some quads
    const moved=structuredClone((await frameAI.call('spline.inspect',{id:sp.hash})).data);
    for(const [id,p]of Object.entries(moved.vertices)){
      p[0]*=1.35;p[1]=(id.startsWith('v_0_')||id.startsWith('v_1_'))?0:p[1]+35;p[2]*=1.35;
    }
    await frameAI.call('spline.replace',{id:sp.hash,data:moved});
    const after=await frameAI.call('scene.inspect');
    const pObj=after.objects.find(o=>o.hash===patch.hash);
    return {patchHash:patch.hash,splineHash:sp.hash,defParams,uiCadHasSubdiv,uiOrgHasSubdiv,report:pObj?.evaluation?.report,tris:pObj?.mesh?.triangles||0};
  });
  check('Default spline_patch is CAD mode with Auto LOD ON, hiding Subdivision until Organic mode is selected',
    gridPatch.defParams?.mode==='cad'&&gridPatch.defParams?.['auto lod']===true&&!gridPatch.uiCadHasSubdiv&&gridPatch.uiOrgHasSubdiv,gridPatch);
  check('Resolver reuses topological shell across >64 moved edges, AABB growth & flat quads',
    gridPatch.report?.resolverReused===true&&gridPatch.tris>0,gridPatch.report);

  // 2. Dual-mode GPU evaluation on curved 2/3/4/5-sided cells (CAD RMF-Ribbon vs Organic Bicubic Coons/Gregory)
  const abResult=await page.evaluate(async()=>{
    async function testCell(name,makeCage,subdiv){
      await frameAI.call('scene.new');
      const sp=await frameAI.call('scene.create',{type:'spline',name:name+'Cage'});
      await frameAI.call('spline.replace',{id:sp.hash,data:makeCage()});
      const patch=await frameAI.call('scene.create',{type:'spline_patch',name:name+'Patch',inputs:[sp.hash],params:{mode:'cad'}});
      const cadMesh=await frameAI.call('mesh.inspect',{id:patch.hash});
      const cadBuild=JSON.parse(document.querySelector('#frame-engine-canvas').dataset.splineBuild||'{}');
      const cadCentroid=[0,0,0];
      for(const v of cadMesh.vertices){cadCentroid[0]+=v.position[0];cadCentroid[1]+=v.position[1];cadCentroid[2]+=v.position[2];}
      for(let k=0;k<3;k++)cadCentroid[k]/=Math.max(1,cadMesh.vertices.length);

      // Switch to Organic mode with uniform Subdivision
      await frameAI.call('scene.update',{id:patch.hash,params:{mode:'organic',subdivision:subdiv}});
      const orgMesh=await frameAI.call('mesh.inspect',{id:patch.hash});
      const orgCentroid=[0,0,0];
      for(const v of orgMesh.vertices){orgCentroid[0]+=v.position[0];orgCentroid[1]+=v.position[1];orgCentroid[2]+=v.position[2];}
      for(let k=0;k<3;k++)orgCentroid[k]/=Math.max(1,orgMesh.vertices.length);
      const centroidDist=Math.hypot(orgCentroid[0]-cadCentroid[0],orgCentroid[1]-cadCentroid[1],orgCentroid[2]-cadCentroid[2]);
      const buildInfo=JSON.parse(document.querySelector('#frame-engine-canvas').dataset.splineBuild||'{}');

      // Verify normals diagnostic & finite positions
      const normDiag=await frameAI.call('diagnostics.normals',{id:patch.hash});
      const allFinite=orgMesh.vertices.every(v=>v.position.every(Number.isFinite));

      // Move a vertex and confirm 1-pass in-place Organic GPU update
      const cur=structuredClone((await frameAI.call('spline.inspect',{id:sp.hash})).data);
      const firstId=Object.keys(cur.vertices)[0];
      cur.vertices[firstId][1]+=25;
      await frameAI.call('spline.replace',{id:sp.hash,data:cur});
      const afterMove=JSON.parse(document.querySelector('#frame-engine-canvas').dataset.splineBuild||'{}');
      const moved=await frameAI.call('mesh.inspect',{id:patch.hash});
      const world=(await frameAI.call('scene.inspect')).objects.find(o=>o.hash===sp.hash).worldMatrix;
      let gap=0;
      for(const samples of frameEngine.splineDisplays.get(sp.hash).samples.values())for(const {position:p} of samples){
        const w=p.map((_,i)=>world[i]*p[0]+world[4+i]*p[1]+world[8+i]*p[2]+world[12+i]);
        gap=Math.max(gap,Math.min(...moved.vertices.map(({position:q})=>Math.hypot(w[0]-q[0],w[1]-q[1],w[2]-q[2]))));
      }
      return {name,subdiv,gap,cadBackend:cadBuild.backend,cadTriCount:cadMesh.triangleCount,orgTriCount:orgMesh.triangleCount,centroidDist,allFinite,backend:buildInfo.backend,inPlaceAfterMove:afterMove.inPlace===true,normOk:normDiag.invalidAliases===0&&normDiag.logicalVertexMismatches===0};
    }

    const mkLoop=(pts,bulge=35)=>{
      const vertices={},segments={},sequences=[];
      const k=pts.length;
      for(let i=0;i<k;i++)vertices['v'+i]=pts[i];
      for(let i=0;i<k;i++){
        const a='v'+i,b='v'+((i+1)%k),pa=pts[i],pb=pts[(i+1)%k];
        const dx=pb[0]-pa[0],dy=pb[1]-pa[1],dz=pb[2]-pa[2];
        const ha=[dx/3,dy/3+bulge,dz/3],hb=[-dx/3,-dy/3+bulge,-dz/3];
        segments['s'+i]={id:'s'+i,a,b,ha,hb,sequence:'q'+i};
        sequences.push({id:'q'+i,closed:false,first:a,segments:['s'+i]});
      }
      return {version:2,approximation:{angle:10},next:k+1,vertices,segments,sequences,freeHandles:{}};
    };
    const mkDigon=()=>{
      const vertices={v0:[0,0,0],v1:[120,0,0]};
      const segments={
        s0:{id:'s0',a:'v0',b:'v1',ha:[40,30,45],hb:[-40,30,45],sequence:'q0'},
        s1:{id:'s1',a:'v1',b:'v0',ha:[-40,30,-45],hb:[40,30,-45],sequence:'q1'}
      };
      const sequences=[{id:'q0',closed:false,first:'v0',segments:['s0']},{id:'q1',closed:false,first:'v1',segments:['s1']}];
      return {version:2,approximation:{angle:10},next:3,vertices,segments,sequences,freeHandles:{}};
    };
    const pentPts=Array.from({length:5},(_,i)=>{const a=i*2*Math.PI/5;return [Math.cos(a)*80,0,Math.sin(a)*80];});
    return {
      digon:await testCell('Digon',mkDigon,6),
      tri:await testCell('Tri',()=>mkLoop([[0,0,0],[120,0,0],[60,0,104]],22),6),
      quad:await testCell('Quad',()=>mkLoop([[0,0,0],[100,0,0],[100,0,100],[0,0,100]],25),6),
      pentEven:await testCell('PentEven',()=>mkLoop(pentPts,18),6),
      pentOdd:await testCell('PentOdd',()=>mkLoop(pentPts,18),5)
    };
  });
  for(const [k,r]of Object.entries(abResult)){
    check(`GPU CAD & Organic ${k} (N=${r.subdiv}) evaluate validly with in-place Organic update`,
      r.cadBackend==='gpu-rmf-patch'&&r.backend==='gpu-organic-patch'&&r.cadTriCount>0&&r.orgTriCount>0&&r.allFinite&&r.inPlaceAfterMove&&r.gap<.001&&r.normOk&&r.centroidDist<16,r);
  }

  // 3. Flat cap (>5 sides), Subdivision=256 single patch, Long narrow curved CAD strip, Sphere exactness, & Display spline sync
  const flatCapRes=await page.evaluate(async()=>{
    await frameAI.call('scene.new');
    const sp=await frameAI.call('scene.create',{type:'spline',name:'HexCap'});
    const pts=Array.from({length:8},(_,i)=>{const a=i*2*Math.PI/8;return [Math.cos(a)*80,0,Math.sin(a)*80];});
    const vertices={},segments={},sequences=[];
    for(let i=0;i<8;i++)vertices['v'+i]=pts[i];
    for(let i=0;i<8;i++){
      segments['s'+i]={id:'s'+i,a:'v'+i,b:'v'+((i+1)%8),ha:[0,0,0],hb:[0,0,0],sequence:'q'+i};
      sequences.push({id:'q'+i,closed:false,first:'v'+i,segments:['s'+i]});
    }
    await frameAI.call('spline.replace',{id:sp.hash,data:{version:2,approximation:{angle:10},next:9,vertices,segments,sequences,freeHandles:{}}});
    const patch=await frameAI.call('scene.create',{type:'spline_patch',name:'OctCap',inputs:[sp.hash],params:{mode:'organic',subdivision:4}});
    const m=await frameAI.call('mesh.inspect',{id:patch.hash});
    const bi=JSON.parse(document.querySelector('#frame-engine-canvas').dataset.splineBuild||'{}');

    // Subdivision = 256 on a single curved Organic quad (131,072 tris, zero errors!)
    const sp256=await frameAI.call('scene.create',{type:'spline',name:'Quad256Cage'});
    await frameAI.call('spline.replace',{id:sp256.hash,data:{
      version:2,approximation:{angle:10},next:6,
      vertices:{v0:[0,0,0],v1:[100,0,0],v2:[100,0,100],v3:[0,0,100]},
      segments:{
        s0:{id:'s0',a:'v0',b:'v1',ha:[33,20,0],hb:[-33,20,0],sequence:'q0'},
        s1:{id:'s1',a:'v1',b:'v2',ha:[0,15,33],hb:[0,15,-33],sequence:'q1'},
        s2:{id:'s2',a:'v2',b:'v3',ha:[-33,20,0],hb:[33,20,0],sequence:'q2'},
        s3:{id:'s3',a:'v3',b:'v0',ha:[0,15,-33],hb:[0,15,33],sequence:'q3'}
      },
      sequences:['s0','s1','s2','s3'].map((s,i)=>({id:'q'+i,closed:false,first:'v'+i,segments:[s]})),
      freeHandles:{}
    }});
    const p256=await frameAI.call('scene.create',{type:'spline_patch',name:'Quad256',inputs:[sp256.hash],params:{mode:'organic',subdivision:256,'auto lod':false}});
    const d256=await frameAI.call('diagnostics.mesh',{id:p256.hash,geometry:true});

    // Long narrow curved CAD strip (500mm x 3mm curved rail + mismatched arch-to-straight narrow ribbon!)
    const spNarrow=await frameAI.call('scene.create',{type:'spline',name:'NarrowCadCage'});
    await frameAI.call('spline.replace',{id:spNarrow.hash,data:{
      version:2,approximation:{angle:10},next:10,
      vertices:{v0:[0,0,0],v1:[500,0,0],v2:[500,0,3],v3:[0,0,3],v4:[0,0,15],v5:[500,0,15]},
      segments:{
        s0:{id:'s0',a:'v0',b:'v1',ha:[140,180,0],hb:[-140,180,0],sequence:'q0'},
        s1:{id:'s1',a:'v1',b:'v2',ha:[0,0,0],hb:[0,0,0],sequence:'q1'},
        s2:{id:'s2',a:'v2',b:'v3',ha:[-140,180,0],hb:[140,180,0],sequence:'q2'},
        s3:{id:'s3',a:'v3',b:'v0',ha:[0,0,0],hb:[0,0,0],sequence:'q3'},
        s4:{id:'s4',a:'v2',b:'v5',ha:[0,0,0],hb:[0,0,0],sequence:'q4'},
        s5:{id:'s5',a:'v5',b:'v4',ha:[0,0,0],hb:[0,0,0],sequence:'q5'},
        s6:{id:'s6',a:'v4',b:'v3',ha:[0,0,0],hb:[0,0,0],sequence:'q6'}
      },
      sequences:[
        {id:'q0',closed:false,first:'v0',segments:['s0']},{id:'q1',closed:false,first:'v1',segments:['s1']},
        {id:'q2',closed:false,first:'v2',segments:['s2']},{id:'q3',closed:false,first:'v3',segments:['s3']},
        {id:'q4',closed:false,first:'v2',segments:['s4']},{id:'q5',closed:false,first:'v5',segments:['s5']},
        {id:'q6',closed:false,first:'v4',segments:['s6']}
      ],
      freeHandles:{}
    }});
    const pNarrow=await frameAI.call('scene.create',{type:'spline_patch',name:'NarrowCad',inputs:[spNarrow.hash],params:{mode:'cad','auto lod':false}});
    const narrowDiag=await frameAI.call('diagnostics.mesh',{id:pNarrow.hash,geometry:true});
    const narrowNorm=await frameAI.call('diagnostics.normals',{id:pNarrow.hash});
    const narrowFP=frameEngine.scene.meshes.find(x=>x.hashId===pNarrow.hash&&!x.replicaMatrix)?.fastPatch;
    const narrowLod=narrowFP?.lods?.get(narrowFP.fullLod);
    const s1Sub=narrowLod?.edgeSubdivs?.[narrowFP.edgeMap.get('s1')];
    const s3Sub=narrowLod?.edgeSubdivs?.[narrowFP.edgeMap.get('s3')];
    const s5Sub=narrowLod?.edgeSubdivs?.[narrowFP.edgeMap.get('s5')];

    // Exact Sphere + Display Spline Synchronization under CAD and Organic (3, 8)
    const sph=await frameAI.call('scene.create',{type:'sphere',name:'ExactSphere',params:{diameter:120}});
    const sphMesh=await frameAI.call('mesh.inspect',{id:sph.hash});
    let maxSphErr=0;
    for(const v of sphMesh.vertices){
      const r=Math.hypot(v.position[0],v.position[1],v.position[2]);
      maxSphErr=Math.max(maxSphErr,Math.abs(r-60));
    }
    const sphPatch=await frameAI.call('scene.convert',{id:sph.hash});
    const sphInspect=await frameAI.call('scene.inspect');
    const sphPatchObj=sphInspect.objects.find(o=>o.hash===sphPatch.hash);
    const childHash=sphPatchObj?.sources?.[0];
    const syncSamples=[];
    for(const cfg of [{mode:'cad','auto lod':false},{mode:'organic',subdivision:3,'auto lod':false},{mode:'organic',subdivision:8,'auto lod':false}]){
      await frameAI.call('scene.update',{id:sphPatch.hash,params:cfg});
      const gm=frameEngine.scene.meshes.find(x=>x.hashId===sphPatch.hash&&!x.replicaMatrix);
      const disp=frameEngine.splineDisplays.get(sphPatch.hash);
      const childDisp=childHash?frameEngine.splineDisplays.get(childHash):null;
      const pPts=disp?[...disp.samples.values()][0]?.length:0;
      const cPts=childDisp?[...childDisp.samples.values()][0]?.length:0;
      const mi=await frameAI.call('mesh.inspect',{id:sphPatch.hash});
      let maxGap=0;
      if(childDisp){
        for(const [,pts2]of childDisp.samples){
          for(const s of pts2){
            let best=Infinity;
            for(const v of mi.vertices){
              const d=Math.hypot(v.position[0]-s.position[0],v.position[1]-s.position[1],v.position[2]-s.position[2]);
              if(d<best)best=d;
              if(best<1e-4)break;
            }
            if(best>maxGap)maxGap=best;
          }
        }
      }
      syncSamples.push({mode:cfg.mode,sub:cfg.subdivision||0,tris:gm?.triangleCount||0,pPts,cPts,maxGap});
    }
    return {
      tris:m.triangleCount,backend:bi.backend,finite:m.vertices.every(v=>v.position.every(Number.isFinite)),
      sub256:{tris:d256.triangles,finite:d256.finite,indicesValid:d256.indicesValid},
      narrow:{tris:narrowDiag.triangles,finite:narrowDiag.finite,indicesValid:narrowDiag.indicesValid,normOk:narrowNorm.invalidAliases===0&&narrowNorm.logicalVertexMismatches===0,s1Sub,s3Sub,s5Sub},
      maxSphErr,syncSamples
    };
  });
  check('Organic flat cap (8-sided polygon) tessellates cleanly on GPU',
    flatCapRes.backend==='gpu-organic-patch'&&flatCapRes.tris>=6&&flatCapRes.finite,flatCapRes);
  check('Organic Subdivision = 256 builds 131,072 finite triangles on GPU cleanly',
    flatCapRes.sub256.tris===131072&&flatCapRes.sub256.finite&&flatCapRes.sub256.indicesValid,flatCapRes.sub256);
  check('CAD long narrow curved strip keeps every straight boundary at n=1 (twist stays inside cells) cleanly',
    flatCapRes.narrow.finite&&flatCapRes.narrow.indicesValid&&flatCapRes.narrow.normOk&&flatCapRes.narrow.s1Sub===1&&flatCapRes.narrow.s3Sub===1&&flatCapRes.narrow.s5Sub===1,flatCapRes.narrow);
  check('CAD RMF-Ribbon Sphere stays an exact sphere (max radial error < 0.05 mm)',
    flatCapRes.maxSphErr<0.05,{maxSphErr:flatCapRes.maxSphErr});
  check('Child spline display matches GPU surface edges across CAD and Organic (subdivision 3, 8)',
    flatCapRes.syncSamples.length===3&&flatCapRes.syncSamples.every(s=>s.pPts===s.cPts&&s.maxGap<1e-3)&&
    flatCapRes.syncSamples[1].cPts===4&&flatCapRes.syncSamples[2].cPts===9,flatCapRes.syncSamples);

  // 4. Auto LOD ON in BOTH Organic and CAD modes reduces distant tris, keeps shading/hard seams, keeps orbit-pick accurate & restores full LOD on Make Editable
  const lodRes=await page.evaluate(async()=>{
    async function testAutoLod(setup,checkShading=false){
      await frameAI.call('scene.new');
      const patchHash=await setup();
      const mesh=frameEngine.scene.meshes.find(m=>m.hashId===patchHash&&!m.replicaMatrix);
      const fullTris=mesh.triangleCount,fullLod=mesh.fastPatch.fullLod;
      const fullNormalCount=mesh.normalCount,fullVerts=mesh.vertexCount;
      const cam=(await frameAI.call('view.set',{index:0})).camera;
      const farCam=cam.slice();farCam[8]*=40;farCam[9]*=40;farCam[10]*=40;
      await frameAI.call('view.set',{index:0,camera:farCam});
      for(let i=0;i<8;i++){await new Promise(r=>setTimeout(r,120));await frameEngine.draw(true);if(mesh.fastPatch.activeLod<fullLod)break;}
      const farLod=mesh.fastPatch.activeLod,farTris=mesh.triangleCount,farNormalCount=mesh.normalCount,farVerts=mesh.vertexCount;
      let shadingOk=true,shadingDetail=null;
      if(checkShading){
        const r=frameEngine.renderer,d=r.device,l=mesh.fastPatch.lods.get(farLod);
        const readU32=async(buf,n)=>{const b=d.createBuffer({size:n*4,usage:GPUBufferUsage.COPY_DST|GPUBufferUsage.MAP_READ});const e=d.createCommandEncoder();e.copyBufferToBuffer(buf,0,b,0,n*4);d.queue.submit([e.finish()]);await b.mapAsync(GPUMapMode.READ);const out=new Uint32Array(b.getMappedRange()).slice();b.unmap();b.destroy();return out;};
        const info=new Float32Array((await readU32(l.info,12)).buffer);
        const norm=Array.from(await readU32(l.normals,Math.min(24,l.normalCount*2)));
        const nonZero=norm.filter((_,i)=>i%2===1&&norm[i]!==0).length;
        const hardPairs=(l.patchHardEdges?.length||0)/2;
        shadingDetail={infoScale:info[3],nonZero,hardPairs,farNormalCount,farVerts,farTris};
        // Info scale must be populated (>0), normals non-zero, not flat-faceted (nCount < 3*tris), and hard seams split when present
        shadingOk=info[3]>0&&Number.isFinite(info[3])&&nonZero>0&&farNormalCount<farTris*3&&(hardPairs===0||farNormalCount>farVerts);
      }
      // Quad view must agree on a coherent LOD without thrashing
      await frameAI.call('view.set',{single:false});
      await frameAI.call('diagnostics.frame',{frames:3});
      const quadCpuMs=frameEngine.renderer.lastFrameRaw?.cpuMs||0;
      await frameAI.call('view.set',{single:true});
      // Make Editable MUST restore full LOD before baking
      const baked=await frameAI.call('scene.convert',{id:patchHash});
      const bakedMesh=frameEngine.scene.meshes.find(m=>m.hashId===baked.hash&&!m.replicaMatrix);
      return {fullLod,fullTris,fullNormalCount,fullVerts,farLod,farTris,farNormalCount,farVerts,shadingOk,shadingDetail,quadCpuMs,bakedTris:bakedMesh?.triangleCount||0};
    }
    const orgLod=await testAutoLod(async()=>{
      const cube=await frameAI.call('scene.create',{type:'cube',params:{'size x':100,'size y':100,'size z':100}});
      const patch=await frameAI.call('scene.convert',{id:cube.hash});
      await frameAI.call('scene.update',{id:patch.hash,params:{mode:'organic',subdivision:8}});
      return patch.hash;
    },false);
    const cadLod=await testAutoLod(async()=>{
      const cyl=await frameAI.call('scene.create',{type:'cylinder',params:{diameter:100,height:100}});
      const patch=await frameAI.call('scene.convert',{id:cyl.hash});
      return patch.hash;
    },true);
    return {orgLod,cadLod};
  });
  check('Auto LOD (default ON) reduces Organic subdivision when distant & restores full LOD on Make Editable',
    lodRes.orgLod.fullLod===8&&lodRes.orgLod.farLod<lodRes.orgLod.fullLod&&lodRes.orgLod.farTris<lodRes.orgLod.fullTris&&lodRes.orgLod.bakedTris===lodRes.orgLod.fullTris&&lodRes.orgLod.quadCpuMs<25,lodRes.orgLod);
  check('CAD cylinder LOD preserves its angular boundary and seam normals through Make Editable',
    lodRes.cadLod.fullLod>2&&lodRes.cadLod.farLod<lodRes.cadLod.fullLod&&lodRes.cadLod.farTris===lodRes.cadLod.fullTris&&lodRes.cadLod.farVerts===lodRes.cadLod.fullVerts&&lodRes.cadLod.shadingOk&&lodRes.cadLod.bakedTris===lodRes.cadLod.fullTris&&lodRes.cadLod.quadCpuMs<25,lodRes.cadLod);

  // 4b. Orbit target ray-pick works 100% across alternating full <-> coarse LOD transitions (no stale pickPool buffers)
  const orbitPickRes=await (async()=>{
    await page.evaluate(async()=>{
      await frameAI.call('scene.new');
      const sph=await frameAI.call('scene.create',{type:'sphere',params:{diameter:200}});
      const patch=await frameAI.call('scene.convert',{id:sph.hash});
      await frameAI.call('scene.select',{ids:[]});
      frameEngine.focusSpline(patch.hash);
      await frameAI.call('diagnostics.frame',{frames:2});
      return patch.hash;
    });
    const baseCam=await page.evaluate(async()=>(await frameAI.call('view.set',{index:0})).camera);
    const farCam=baseCam.slice();farCam[8]*=18;farCam[9]*=18;farCam[10]*=18;
    const canvas=page.locator('#frame-engine-canvas'),box=await canvas.boundingBox();
    const hits=[];
    for(let k=0;k<4;k++){
      const wantCoarse=k%2===0;
      await page.evaluate(async([cam,coarse])=>{
        await frameAI.call('view.set',{index:0,camera:cam});
        const m=frameEngine.scene.meshes.find(x=>x.fastPatch&&!x.replicaMatrix);
        for(let i=0;i<10;i++){
          await new Promise(r=>setTimeout(r,80));
          await frameEngine.draw(true);
          if(coarse?m.fastPatch.activeLod<m.fastPatch.fullLod:m.fastPatch.activeLod===m.fastPatch.fullLod)break;
        }
      },[wantCoarse?farCam:baseCam,wantCoarse]);
      const pt=await page.evaluate(async()=>(await frameAI.call('view.project',{point:[0,0,0]})).screen);
      const px=box.x+pt[0],py=box.y+pt[1];
      await page.evaluate(()=>{const c=document.getElementById('frame-engine-canvas');delete c.dataset.orbitHit;delete c.dataset.orbitWorld;});
      await page.mouse.move(px,py);
      await page.mouse.down({button:'left'});
      await page.mouse.move(px+24,py+12,{steps:4});
      await page.mouse.up({button:'left'});
      await page.waitForTimeout(80);
      hits.push(await page.evaluate(()=>{
        const c=document.getElementById('frame-engine-canvas'),m=frameEngine.scene.meshes.find(x=>x.fastPatch&&!x.replicaMatrix);
        return {lod:m?.fastPatch?.activeLod,tris:m?.triangleCount,hit:c.dataset.orbitHit||null,hasWorld:!!c.dataset.orbitWorld};
      }));
    }
    return hits;
  })();
  check('Orbit target ray-pick succeeds across alternating LOD transitions without stale pickPool buffers',
    orbitPickRes.length===4&&orbitPickRes.every(h=>h.hit==='true'&&h.hasWorld)&&new Set(orbitPickRes.map(h=>h.lod)).size>=2,orbitPickRes);

  // 5. Large-scale Character Benchmark: 2,025 curved Organic patches (45x45) moving ALL vertices simultaneously in 1 GPU compute pass!
  const bench=await page.evaluate(async()=>{
    await frameAI.call('scene.new');
    const sp=await frameAI.call('scene.create',{type:'spline',name:'CharCage2025'});
    const R=45,C=45; // 2025 quad patches!
    const vertices={},segments={},sequences=[];
    const vid=(r,c)=>'v'+r+'_'+c;
    for(let r=0;r<=R;r++)for(let c=0;c<=C;c++){
      vertices[vid(r,c)]=[c*12,Math.sin(r*0.25)*Math.cos(c*0.25)*18,r*12];
    }
    let next=1;
    const addE=(a,b)=>{
      const id='e'+(next++),qid='q'+next;
      const pa=vertices[a],pb=vertices[b];
      const dx=pb[0]-pa[0],dy=pb[1]-pa[1],dz=pb[2]-pa[2];
      segments[id]={id,a,b,ha:[dx/3,dy/3+1.5,dz/3],hb:[-dx/3,-dy/3+1.5,-dz/3],sequence:qid};
      sequences.push({id:qid,closed:false,first:a,segments:[id]});
    };
    for(let r=0;r<=R;r++)for(let c=0;c<C;c++)addE(vid(r,c),vid(r,c+1));
    for(let r=0;r<R;r++)for(let c=0;c<=C;c++)addE(vid(r,c),vid(r+1,c));
    await frameAI.call('spline.replace',{id:sp.hash,data:{version:2,approximation:{angle:10},next,vertices,segments,sequences,freeHandles:{}}});
    const tBuild=performance.now();
    const patch=await frameAI.call('scene.create',{type:'spline_patch',name:'CharPatch2025',inputs:[sp.hash],params:{mode:'organic',subdivision:6,'auto lod':false}});
    const buildMs=performance.now()-tBuild;
    const mesh=frameEngine.scene.meshes.find(m=>m.hashId===patch.hash&&!m.replicaMatrix);
    const fp=mesh.fastPatch;
    const vCount=fp.cageVertIds.length,eCount=fp.cageEdgeIds.length;
    const flatPos=new Float32Array(vCount*3),flatHandles=new Float32Array(eCount*6);
    for(let i=0;i<vCount;i++){const p=vertices[fp.cageVertIds[i]];flatPos[i*3]=p[0];flatPos[i*3+1]=p[1];flatPos[i*3+2]=p[2];}
    for(let i=0;i<eCount;i++){const e=segments[fp.cageEdgeIds[i]];flatHandles.set(e.ha,i*6);flatHandles.set(e.hb,i*6+3);}
    // Benchmark 10 consecutive full-cage 1-pass Organic GPU in-place frame updates
    const frameTimes=[];
    for(let f=1;f<=10;f++){
      const t0=performance.now();
      for(let i=0;i<vCount;i++)flatPos[i*3+1]+=Math.sin(f*0.3+i*0.05)*1.2;
      frameEngine.updateFastPatchInPlace(null,mesh,null,{flatPositions:flatPos,flatHandles});
      await frameEngine.draw(true);
      await frameEngine.renderer.device.queue.onSubmittedWorkDone();
      frameTimes.push(performance.now()-t0);
    }
    const avgMs=frameTimes.reduce((a,b)=>a+b,0)/frameTimes.length;
    return {mode:fp.mode,patches:fp.resolvedCells.fills.length,triangles:mesh.triangleCount,vertices:mesh.vertexCount,buildMs,avgFrameMs:avgMs,minFrameMs:Math.min(...frameTimes),maxFrameMs:Math.max(...frameTimes)};
  });
  check('2,025 curved Organic patches (145k+ tris) animate ALL vertices simultaneously in 1 GPU compute pass',
    bench.mode==='organic'&&bench.patches===2025&&bench.triangles>=145800&&bench.avgFrameMs<250,bench);

  // 6. Sphere -> To Spline Patch: CAD live-drag stability (no polygon jumping) & Organic true G1 Gregory seams (< 0.1 deg)
  const sphChecks=await (async()=>{
    await page.evaluate(()=>frameAI.call('scene.new'));
    const sph=await page.evaluate(()=>frameAI.call('scene.create',{type:'sphere',params:{diameter:100}}));
    const patch=await page.evaluate(id=>frameAI.call('scene.convert',{id}),sph.hash);
    const childHash=await page.evaluate(ph=>frameAI.call('scene.inspect').then(s=>s.objects.find(o=>o.hash===ph)?.sources?.[0]||null),patch.hash);
    await page.evaluate(pHash=>frameAI.call('scene.update',{id:pHash,params:{mode:'cad','auto lod':false}}),patch.hash);
    await page.evaluate(pHash=>frameAI.call('view.set',{index:0,single:true,mode:'vertex',focus:pHash}),patch.hash);

    const eqVertex=await page.evaluate(async cHash=>{
      const sp=await frameAI.call('spline.inspect',{id:cHash});
      const entry=Object.entries(sp.data.vertices).find(([,p])=>p[0]>40&&Math.abs(p[1])<1&&Math.abs(p[2])<1)||Object.entries(sp.data.vertices)[0];
      await frameAI.call('scene.select',{ids:[cHash],mode:'vertex',components:[entry[0]]});
      const scr=(await frameAI.call('view.project',{point:entry[1]})).screen;
      return {vid:entry[0],pos:entry[1],screen:scr};
    },childHash);
    await page.waitForFunction(()=>frameEngine.gizmoState?.handles?.some(h=>h.part==='move0'),{timeout:5000});
    const box=await page.locator('#frame-engine-canvas').boundingBox();
    const handle=await page.evaluate(()=>frameEngine.gizmoState.handles.find(h=>h.part==='move0').suggested);
    const initialStats=await page.evaluate(pHash=>{
      const m=frameEngine.scene.meshes.find(x=>x.hashId===pHash&&!x.replicaMatrix);
      return {verts:m?.vertexCount||0,tris:m?.triangleCount||0};
    },patch.hash);

    await page.mouse.move(box.x+handle[0],box.y+handle[1]);
    await page.mouse.down();
    const liveSteps=[];
    for(let step=1;step<=5;step++){
      await page.mouse.move(box.x+handle[0]+step*10,box.y+handle[1]-step*6,{steps:2});
      await page.waitForTimeout(25);
      liveSteps.push(await page.evaluate(pHash=>{
        const c=document.getElementById('frame-engine-canvas');
        const build=c.dataset.splineBuild?JSON.parse(c.dataset.splineBuild):null;
        const m=frameEngine.scene.meshes.find(x=>x.hashId===pHash&&!x.replicaMatrix);
        return {inPlace:build?.inPlace??null,verts:m?.vertexCount||0,tris:m?.triangleCount||0,subdiv:build?.subdiv??null};
      },patch.hash));
    }
    await page.mouse.up();
    await page.waitForFunction(()=>!FrameSpline.busy,{timeout:5000});
    const postRelease=await page.evaluate(pHash=>{
      const m=frameEngine.scene.meshes.find(x=>x.hashId===pHash&&!x.replicaMatrix);
      return {verts:m?.vertexCount||0,tris:m?.triangleCount||0,finite:!!m};
    },patch.hash);

    // Check B: Organic G1 Gregory octant-seam continuity (< 0.1 deg) before and after moving a collinear-tangent vertex
    const measureOrganicSeamDeg=async()=>{
      const seamPairs=await page.evaluate(async pHash=>{
        const mi=await frameAI.call('mesh.inspect',{id:pHash});
        const posByVert=new Map(mi.vertices.map(v=>[v.id,v.position]));
        const cornersByVert=new Map();
        for(const f of mi.faces)for(let k=0;k<3;k++){
          const c=f.id*3+k,vi=f.vertices[k];
          let arr=cornersByVert.get(vi);if(!arr){arr=[];cornersByVert.set(vi,arr);}
          arr.push(c);
        }
        // Octant boundary seams + poles + displaced +X apex lie on |x|, |y|, or |z| < 0.05 (plus poles arr.length === 4/8)
        const seamEntries=[];
        for(const [vi,arr] of cornersByVert){
          if(arr.length<2)continue;
          const p=posByVert.get(vi);
          const onSeam=Math.abs(p[0])<0.05||Math.abs(p[1])<0.05||Math.abs(p[2])<0.05;
          if(onSeam)seamEntries.push({vi,arr,p});
        }
        // Prioritize +X moved apex & its neighbors, poles (arr.length === 4/8), and spread across all seams (~180 corners max -> 3 batches)
        seamEntries.sort((a,b)=>(b.p[0]-a.p[0])||(a.arr.length-b.arr.length));
        const groups=[],checkCorners=[];
        const picked=[];
        for(let i=0;i<seamEntries.length&&checkCorners.length+seamEntries[i].arr.length<=192;i++){
          if(i>8&&i%3!==0)continue;
          picked.push(seamEntries[i]);
          groups.push(seamEntries[i].arr);
          for(const c of seamEntries[i].arr)checkCorners.push(c);
        }
        const normByCorner=new Map();
        for(let i=0;i<checkCorners.length;i+=64){
          const batch=checkCorners.slice(i,i+64);
          const r=await frameAI.call('diagnostics.normals',{id:pHash,corners:batch});
          for(const s of r.samples)normByCorner.set(s.corner,s.normal);
        }
        let maxDeg=0,pairCount=0;
        for(const g of groups){
          for(let i=0;i<g.length;i++)for(let j=i+1;j<g.length;j++){
            const n0=normByCorner.get(g[i]),n1=normByCorner.get(g[j]);
            if(!n0||!n1)continue;
            const d=Math.max(-1,Math.min(1,n0[0]*n1[0]+n0[1]*n1[1]+n0[2]*n1[2]));
            const deg=Math.acos(d)*180/Math.PI;
            if(deg>maxDeg)maxDeg=deg;
            pairCount++;
          }
        }
        return {maxDeg,pairCount,seamVerts:groups.length};
      },patch.hash);
      return seamPairs;
    };

    await page.evaluate(pHash=>frameAI.call('scene.update',{id:pHash,params:{mode:'organic',subdivision:8,'auto lod':false}}),patch.hash);
    const organicInit=await measureOrganicSeamDeg();

    // Displace the selected collinear-tangent vertex outward by +18 mm (retaining collinear handles)
    await page.evaluate(async([cHash,vid])=>{
      const sp=await frameAI.call('spline.inspect',{id:cHash});
      const d=sp.data;
      d.vertices[vid][0]+=18;
      await frameAI.call('spline.replace',{id:cHash,data:d});
    },[childHash,eqVertex.vid]);
    const organicMoved=await measureOrganicSeamDeg();

    return {initialStats,liveSteps,postRelease,organicInit,organicMoved};
  })();
  check('Sphere To Spline Patch CAD live drag keeps constant topology and uses inPlace update',
    sphChecks.initialStats.tris>0&&sphChecks.liveSteps.length===5&&sphChecks.liveSteps.every(s=>s.inPlace===true&&s.verts===sphChecks.initialStats.verts&&s.tris===sphChecks.initialStats.tris)&&sphChecks.postRelease.finite,
    sphChecks);
  check('Sphere Organic G1 Gregory octant seams stay < 0.1 deg initially and after collinear-tangent move',
    sphChecks.organicInit.pairCount>0&&sphChecks.organicInit.maxDeg<0.1&&sphChecks.organicMoved.pairCount>0&&sphChecks.organicMoved.maxDeg<0.1,
    {organicInit:sphChecks.organicInit,organicMoved:sphChecks.organicMoved});

  const gpu=await page.evaluate(async()=>({validation:(await frameEngine.renderer.device.popErrorScope())?.message||null,uncaptured:window.__gpuErrors}));
  check('Zero JS or WebGPU validation errors',!errors.length&&!gpu.validation&&!gpu.uncaptured.length,{errors,gpu});

  const pass=checks.every(c=>c.pass);
  console.log(JSON.stringify({pass,passed:checks.filter(c=>c.pass).length,total:checks.length,bench,gpu},null,2));
  process.exitCode=pass?0:1;
}finally{
  await session.close();
}
    return finalizeCapturedScript("fastSplinePatch", _logs, _exitCode);
  })();
}

// Generator construction
const {constructionShapes, generatorConstructionChecks, constructionBenchmark} = (() => {
  const _logs = [], console = createCapturedConsole(_logs);
  function constructionShapes(){
 const ring=(count=8,radius=5,center=[0,0,0],plane='xy')=>{const d={version:2,approximation:{angle:10},next:100000,vertices:{},segments:{},sequences:[{id:'q',closed:true,first:'v0',segments:[]}],freeHandles:{}},point=(x,y)=>plane==='xz'?[center[0]+x,center[1],center[2]+y]:[center[0]+x,center[1]+y,center[2]],vector=(x,y)=>plane==='xz'?[x,0,y]:[x,y,0],h=4/3*Math.tan(Math.PI/(2*count))*radius;for(let i=0;i<count;i++){const a=i/count*Math.PI*2,b=(i+1)/count*Math.PI*2,id='s'+i;d.vertices['v'+i]=point(radius*Math.cos(a),radius*Math.sin(a));d.segments[id]={id,a:'v'+i,b:'v'+((i+1)%count),ha:vector(-Math.sin(a)*h,Math.cos(a)*h),hb:vector(Math.sin(b)*h,-Math.cos(b)*h),soft:true,sequence:'q'};d.sequences[0].segments.push(id);}return d;},path=(curved=false)=>({version:2,approximation:{angle:10},next:10,vertices:{a:[0,0,0],b:[0,0,100]},segments:{s:{id:'s',a:'a',b:'b',ha:curved?[20,0,33]:[0,0,0],hb:curved?[-20,0,-33]:[0,0,0],soft:curved,sequence:'q'}},sequences:[{id:'q',closed:false,first:'a',segments:['s']}],freeHandles:{}});
 return {ring,path};
}

async function generatorConstructionChecks(page){
 const checks=[],timings=[],call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},clear=async()=>{await call('scene.new');await call('view.set',{index:2,single:true,mode:'object',shading:'solid'});},source=async(data)=>{const n=await call('scene.create',{type:'spline'});await call('spline.replace',{id:n.hash,data});return n;},{ring,path}=constructionShapes();
 const pole=ring(4,10);delete pole.vertices.v2;delete pole.segments.s1;delete pole.segments.s2;pole.sequences[0]={id:'q',closed:false,first:'v3',segments:['s3','s0']};
 const cases=[{type:'lathe',name:'partial open profile at shared poles',profile:pole,params:{angle:180},volume:2*Math.PI*1000/3},{type:'lathe',name:'nonplanar closing boundary',profile:pole,params:{angle:120},digonCap:true},{type:'extrude',name:'soft profile',profile:ring(),params:{offset:30},volume:Math.PI*25*30,translation:true},{type:'extrude',name:'flat caps',profile:ring(),params:{offset:30,'start fillet':1,'end fillet':1,'start fillet type':'flat','end fillet type':'flat'}},{type:'extrude',name:'round caps',profile:ring(),params:{offset:30,'start fillet':1,'end fillet':1,'start fillet type':'round','end fillet type':'round'}},{type:'lathe',name:'soft closed profile',profile:ring(8,5,[30,0,0]),params:{angle:360},volume:2*Math.PI*Math.PI*30*25},{type:'lathe',name:'partial soft profile',profile:ring(8,5,[30,0,0]),params:{angle:120},volume:2*Math.PI*Math.PI*30*25/3},{type:'sweep',name:'soft profile straight path',profile:ring(),path:path(),params:{movement:'tangent'},volume:Math.PI*25*100,translation:true},{type:'sweep',name:'soft profile and path Parallel',profile:ring(),path:path(true),params:{movement:'parallel'},volume:Math.PI*25*100},{type:'sweep',name:'soft profile and path Tangent',profile:ring(),path:path(true),params:{movement:'tangent'}},{type:'sweep',name:'closed soft path',profile:ring(),path:ring(4,50,[0,0,0],'xz'),params:{movement:'tangent'},volume:2*Math.PI*Math.PI*50*25}];
 try{for(const test of cases){await clear();const profile=await source(test.profile),inputs=[profile.hash];if(test.path)inputs.push((await source(test.path)).hash);const start=performance.now(),owner=await call('scene.create',{type:test.type,inputs,params:test.params}),ms=performance.now()-start,label=test.type+' '+test.name;timings.push({name:label,ms,budget:4000});check(label+' completed build',!owner.buildError&&owner.mesh?.triangles>0&&ms<4000,{error:owner.buildError,ms});check(label+' uses its construction plan',owner.evaluation?.report?.diagnostics.generatedFamily===test.type,owner.evaluation);if(test.translation)check(label+' uses direct planar extrusion or the GPU translation family',owner.evaluation.report.diagnostics.directPlanar||owner.evaluation.report.gpuCells>0&&owner.evaluation.report.diagnostics.knownSurfaceKinds.translation>0,owner.evaluation.report);
   const geometry=await call('diagnostics.mesh',{id:owner.hash,geometry:true}),boxVol=Math.max(1,[0,1,2].reduce((p,k)=>p*Math.max(1e-3,geometry.bounds.max[k]-geometry.bounds.min[k]),1)),oracle=await page.evaluate(async id=>{const n=nodes.find(n=>n.nativeHash===id),data=FrameSpline.states.get(n.id).data,K=FrameSpline.K(),reference=K.buildSplineSurface(data),raw=await frameEngine.readGeometry(id),counts=new Map();let degenerate=0;for(let i=0;i<raw.indices.length;i+=3){const a=Array.from(raw.vertices.subarray(raw.indices[i]*3,raw.indices[i]*3+3)),b=Array.from(raw.vertices.subarray(raw.indices[i+1]*3,raw.indices[i+1]*3+3)),c=Array.from(raw.vertices.subarray(raw.indices[i+2]*3,raw.indices[i+2]*3+3)),u=b.map((v,k)=>v-a[k]),v=c.map((v,k)=>v-a[k]);if(Math.hypot(u[1]*v[2]-u[2]*v[1],u[2]*v[0]-u[0]*v[2],u[0]*v[1]-u[1]*v[0])<1e-9)degenerate++;for(let k=0;k<3;k++){const a=raw.indices[i+k],b=raw.indices[i+(k+1)%3],key=Math.min(a,b)+':'+Math.max(a,b),e=counts.get(key)||[0,0];e[0]++;e[1]+=a<b?1:-1;counts.set(key,e);}}return {reference:reference.report.meshValidation,invalidEdges:[...counts.values()].filter(([count,balance])=>count!==2||balance!==0).length,degenerate};},owner.hash);check(label+' agrees with independent cage recognition',geometry.finite&&geometry.indicesValid&&oracle.invalidEdges===0&&oracle.degenerate===0&&oracle.reference.boundaryEdges===0&&oracle.reference.nonManifoldEdges===0&&(test.digonCap?Math.abs(geometry.signedVolume)>0:Math.abs(Math.abs(geometry.signedVolume)-Math.abs(oracle.reference.volume))<=Math.max(Math.abs(oracle.reference.volume)*.002,test.volume?0:boxVol*.01)),{geometry,oracle});if(test.volume)check(label+' analytic volume',Math.abs(Math.abs(geometry.signedVolume)/test.volume-1)<.02,{actual:geometry.signedVolume,expected:test.volume});
   await call('scene.convert',{id:owner.hash});const s=await call('scene.inspect'),converted=s.objects.find(n=>n.hash===owner.hash),cage=s.objects.find(n=>n.hash===converted.sources[0]),data=(await call('spline.inspect',{id:cage.hash})).data;check(label+' Make Editable discards construction information',converted.type==='spline_patch'&&!converted.evaluation?.report?.diagnostics.generatedFamily&&Object.keys(data).every(k=>['version','approximation','next','vertices','segments','sequences','freeHandles'].includes(k)),converted.evaluation);const editable=await call('diagnostics.mesh',{id:owner.hash,geometry:true});check(label+' neutral cage retains the same physical volume',Math.abs(Math.abs(editable.signedVolume)-Math.abs(geometry.signedVolume))<=Math.max(Math.abs(geometry.signedVolume)*.002,test.volume?0:boxVol*1e-4),{before:geometry.signedVolume,after:editable.signedVolume});await call('edit.history',{action:'undo'});await call('spline.rebuild',{id:owner.hash});check(label+' Undo restores the constructive generator',(await call('scene.inspect')).objects.find(n=>n.hash===owner.hash)?.evaluation?.report?.diagnostics.generatedFamily===test.type);
  }await clear();const flatProfile=await source(ring(8,5,[30,0,0],'xz')),flat=await call('scene.create',{type:'lathe',inputs:[flatProfile.hash],params:{angle:360}}),flatGeometry=await call('diagnostics.mesh',{id:flat.hash,geometry:true});check('Perpendicular Lathe profile retains planar recognition',!flat.buildError&&!flat.evaluation?.report?.diagnostics.generatedFamily&&flatGeometry.finite&&flatGeometry.indicesValid&&Math.abs(flatGeometry.signedVolume)<1e-8&&flatGeometry.bounds.max[1]-flatGeometry.bounds.min[1]<1e-8,{flat,flatGeometry});await call('scene.convert',{id:flat.hash});const flatEditable=await call('diagnostics.mesh',{id:flat.hash,geometry:true});check('Perpendicular Lathe Make Editable retains the planar mesh',flatEditable.positionsSHA256===flatGeometry.positionsSHA256&&flatEditable.indicesSHA256===flatGeometry.indicesSHA256,{flatGeometry,flatEditable});await clear();return {pass:true,checks,timings};}catch(e){return {pass:false,checks,timings,error:e.stack};}
}

async function constructionBenchmark(page,{baseline=false}={}){
 const call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]),rows=[],checks=[],{ring,path}=constructionShapes(),median=a=>a.slice().sort((a,b)=>a-b)[Math.floor(a.length/2)];
 for(const type of ['extrude','lathe','sweep'])for(const count of [64,256]){await call('scene.new');await call('view.set',{index:2,single:true,mode:'object',shading:'solid'});const profile=await call('scene.create',{type:'spline'});await call('spline.replace',{id:profile.hash,data:ring(count,5,type==='lathe'?[30,0,0]:[0,0,0])});const inputs=[profile.hash],pathData=path();let pathOwner;if(type==='sweep'){pathOwner=await call('scene.create',{type:'spline'});await call('spline.replace',{id:pathOwner.hash,data:pathData});inputs.push(pathOwner.hash);}const params=type==='extrude'?{offset:30}:type==='lathe'?{angle:300}:{movement:'tangent'},at=performance.now(),owner=await call('scene.create',{type,inputs,params}),coldMs=performance.now()-at;if(owner.buildError)throw Error(owner.buildError);const samples=[];for(let i=0;i<3;i++){const start=performance.now();if(type==='sweep'){pathData.vertices.b[2]=101+i;await call('spline.replace',{id:pathOwner.hash,data:pathData});}else await call('scene.update',{id:owner.hash,params:type==='extrude'?{offset:31+i}:{angle:301+i}});await page.evaluate(()=>frameEngine.renderer.device.queue.onSubmittedWorkDone());samples.push(performance.now()-start);}const state=(await call('scene.inspect')).objects.find(n=>n.hash===owner.hash),mesh=await call('diagnostics.mesh',{id:owner.hash,geometry:true}),expected=type==='extrude'?Math.PI*25*33:type==='lathe'?2*Math.PI*Math.PI*30*25*303/360:Math.PI*25*103,frames=await call('diagnostics.frame',{frames:6});checks.push({name:type+' '+count+' analytic geometry and native timing',pass:mesh.finite&&mesh.indicesValid&&Math.abs(Math.abs(mesh.signedVolume)/expected-1)<.02&&samples.every(t=>t<15000)&&frames.frames.every(f=>f.cpuMs<25&&f.gpuMs>0&&f.gpuMs<80)&& (baseline||state.evaluation.report.diagnostics?.generatedFamily===type)});rows.push({type,count,coldMs,samples,medianMs:median(samples),report:state.evaluation.report,frames});if(!checks.at(-1).pass)throw Error(JSON.stringify(checks.at(-1)));console.log('[construction benchmark] '+JSON.stringify({type,count,coldMs,medianMs:median(samples),gpuCells:state.evaluation.report.gpuCells,known:state.evaluation.report.diagnostics?.generatedFamily||null}));}
 await call('scene.new');return {pass:checks.every(c=>c.pass),checks,rows,baseline};
}
  return {constructionShapes, generatorConstructionChecks, constructionBenchmark};
})();
export {constructionShapes, generatorConstructionChecks, constructionBenchmark};

// Generator revision
const {generatorRevisionChecks, extrudeBenchmark} = (() => {
  const _logs = [], console = createCapturedConsole(_logs);
async function generatorRevisionChecks(page){
 const checks=[],timings=[],call=(name,args={})=>page.evaluate(([name,args])=>frameAI.call(name,args),[name,args]),state=()=>call('scene.inspect'),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},timed=async(name,budget,fn)=>{const t=performance.now(),result=await fn(),ms=performance.now()-t;timings.push({name,ms,budget});check(name+' latency',ms<budget,{ms,budget});return result;},clear=async()=>{const s=await state();if(s.objects.length)await call('scene.delete',{ids:s.objects.filter(n=>!n.parent).map(n=>n.hash)});await call('view.set',{index:2,single:true,mode:'object'});},cage=async(points,{closed=true,parent}={})=>{let n=await call('scene.create',{type:'spline',...parent?{parent}:{}});const data=await page.evaluate(({points,closed})=>{const K=FrameSpline.K(),d=K.createSplineData(),q=K.addSplineSequence(d,closed),ids=points.map(p=>K.addSplineVertex(d,p));for(let i=0;i<ids.length-(closed?0:1);i++)K.addSplineSegment(d,q,ids[i],ids[(i+1)%ids.length]);return d;},{points,closed});await call('spline.replace',{id:n.hash,data});return n;},mesh=async(id)=>call('diagnostics.mesh',{id,geometry:true}),volume=async(id,expected,label)=>{const m=await mesh(id);check(label+' analytic volume',m.finite&&m.indicesValid&&Math.abs(Math.abs(m.signedVolume)-expected)<expected*(label.startsWith('lathe')?.01:2e-4),{actual:m.signedVolume,expected});return m;};
 try{
  await clear();const layout=await page.locator('#filebar>button').evaluateAll(es=>es.map(e=>e.id));check('New file is immediately before Open',layout[0]==='btnNew'&&layout[1]==='btnOpen',layout);
  const [newIcon,loopIcon] = await page.evaluate(() => ['btnNew','tlLoop'].map(id => {
    const button = document.getElementById(id), key = button.dataset.icon || buttonIcons[id];
    const probe = document.createElement('div');
    probe.style.cssText = 'position:fixed;visibility:hidden';
    probe.innerHTML = icons[key];
    document.body.append(probe);
    try {
      const svg = probe.querySelector('svg'), box = svg.querySelector('path').getBBox();
      const slot = button.getBoundingClientRect(), view = svg.viewBox.baseVal;
      return {id, asset:FrameUI.asset(key), w:box.width, h:box.height, width:getComputedStyle(svg).strokeWidth,
        native:view.width===svg.width.baseVal.value && view.height===svg.height.baseVal.value &&
          view.width<=slot.width && view.height<=slot.height && getComputedStyle(svg).transform==='none',
        center:[box.x+box.width/2,box.y+box.height/2], cap:svg.getAttribute('stroke-linecap')};
    } finally { probe.remove(); }
  }));
  check('New file and Loop use native-size redrawn artwork',newIcon.asset&&loopIcon.asset&&newIcon.native&&loopIcon.native&&
    newIcon.w<=14&&newIcon.h<=20&&loopIcon.w<18&&loopIcon.h<20,{newIcon,loopIcon});
  const neutral = await page.evaluate(async bytes => {
    const image = await createImageBitmap(new Blob([new Uint8Array(bytes)],{type:'image/png'}));
    const ctx = new OffscreenCanvas(image.width,image.height).getContext('2d');
    ctx.drawImage(image,0,0);
    const pixels = ctx.getImageData(0,0,image.width,image.height).data;
    image.close();
    let ink = 0;
    for(let i=0;i<pixels.length;i+=4) if(pixels[i]>160 && pixels[i]===pixels[i+1] && pixels[i]===pixels[i+2]) ink++;
    return ink;
  },Array.from(await page.locator('#btnNew').screenshot()));
  check('New file uses neutral centered one-pixel artwork',neutral>0&&newIcon.width==='1px'&&
    newIcon.center.every(v=>v===16)&&newIcon.cap==='square',{neutral,newIcon});
  let bad=false;try{await call('scene.new',{unknown:1});}catch{bad=true;}check('New file validates its empty schema',bad);
  await call('scene.create',{type:'cube'});await call('animation.loop',{enabled:true});await page.evaluate(()=>{sceneFileName='prior.stl';sceneFileHandle={name:'prior.hash'};lastSavedFormat='stl';});await timed('New file click to empty completed frame',1000,async()=>{await page.locator('#btnNew').click();await page.waitForFunction(()=>nodes.length===0&&sceneFileHandle===null&&!document.getElementById('app')?.inert);await state();});
  check('New file resets document target, timeline, history and GPU scene',await page.evaluate(()=>sceneFileName==='scene.hash'&&sceneFileHandle===null&&lastSavedFormat==='hash'&&timelineFrame===0&&timelineTotal===120&&!timelineLoop&&!frameSessionHistory(2).undoDepth&&!frameSessionHistory(2).redoDepth&&!frameEngine.scene.meshes.length));
  await call('scene.create',{type:'cube'});await call('view.set',{index:0,single:true});await call('scene.create',{type:'render',params:{realtime:'off'}});await call('render.start');await timed('New file during Camera preview',1500,()=>call('scene.new'));const render=await call('render.inspect');check('New file clears the render preview and scene statistics',!render.running&&!render.visible&&(await page.locator('#frame-engine-triangles').innerText())==='Triangles: 0'&&(await state()).objects.length===0,render);
  const rect=(x,y,w,h,z=0)=>[[x,y,z],[x+w,y,z],[x+w,y+h,z],[x,y+h,z]];
  for(const family of ['extrude','lathe']){
   await clear();const a=await cage(family==='extrude'?rect(-20,-20,40,40):rect(10,0,10,30)),b=await cage(family==='extrude'?rect(-10,-10,20,20):rect(30,0,5,20)),c=await cage(family==='extrude'?rect(50,0,10,20):rect(45,0,5,10));
   let owner=await timed(family+' three independent children build',3000,()=>call('scene.create',{type:family,inputs:[a.hash,b.hash,c.hash],params:family==='extrude'?{offset:10}:{angle:360}}));check(family+' includes every direct child',!owner.buildError&&owner.evaluation.report.diagnostics.independentSources===3,owner);const expected=family==='extrude'?22000:Math.PI*(300*30+325*20+475*10);const before=await volume(owner.hash,expected,family+' independent contours');
   const group=await call('scene.create',{type:'group',parent:owner.hash});
   const nested=await cage(rect(15,15,10,10),{parent:group.hash});
   const active=(await state()).objects.find(o=>o.hash===owner.hash);
   check(family+' ignores nested profiles',active.sources.length===3&&!active.sources.includes(nested.hash)&&
     active.evaluation.report.diagnostics.independentSources===3&&(await mesh(owner.hash)).triangles===before.triangles,active);
   await timed(family+' Make Editable',3000,()=>call('scene.convert',{id:owner.hash}));const editable=(await state()).objects.find(n=>n.hash===owner.hash);check(family+' Make Editable yields Spline Patch with three cages',editable.type==='spline_patch'&&editable.sources.length===3,editable);await volume(owner.hash,expected,family+' editable');await call('edit.history',{action:'undo'});check(family+' Undo restores generator',(await state()).objects.find(n=>n.hash===owner.hash).type===family);await volume(owner.hash,expected,family+' Undo');await call('edit.history',{action:'redo'});await volume(owner.hash,expected,family+' Redo');const hash=await call('scene.export',{includeData:true});await call('scene.open',{name:'multiple-generators.hash',base64:hash.base64});await volume(owner.hash,expected,family+' HASH round trip');
   check(family+' independent sources retain all triangles',(await mesh(owner.hash)).triangles===before.triangles);
  }
  // Rotate the actual control points. Object/pivot axes are deliberately unrelated.
  // Holes belong to one source; separate child sources never become holes.
  await clear();let ring=await cage(rect(-20,-20,40,40)),inner=await cage(rect(-10,-10,20,20));const combined=await page.evaluate(([a,b])=>{const data=id=>FrameSpline.states.get(nodes.find(n=>n.nativeHash===id).id).data;return FrameSpline.K().merge([data(a),data(b)]);},[ring.hash,inner.hash]);await call('scene.delete',{ids:[inner.hash]});await call('spline.replace',{id:ring.hash,data:combined});let hollow=await call('scene.create',{type:'extrude',inputs:[ring.hash],params:{offset:10}});check('Straight holed contour supplies native patch cell boundaries',hollow.evaluation.report.diagnostics.generatedFamily==='extrude',hollow.evaluation);const hollowBefore=await volume(hollow.hash,12000,'One-source hole');
  const topology=await page.evaluate(async id=>{const {vertices:p,indices:ix}=await frameEngine.readGeometry(id),edges=new Map();let degenerate=0;for(let i=0;i<ix.length;i+=3){const [a,b,c]=Array.from(ix.subarray(i,i+3),j=>Array.from(p.subarray(j*3,j*3+3))),u=b.map((v,k)=>v-a[k]),v=c.map((v,k)=>v-a[k]);if(Math.hypot(u[1]*v[2]-u[2]*v[1],u[2]*v[0]-u[0]*v[2],u[0]*v[1]-u[1]*v[0])<1e-9)degenerate++;for(let k=0;k<3;k++){const a=ix[i+k],b=ix[i+(k+1)%3],key=Math.min(a,b)+':'+Math.max(a,b),e=edges.get(key)||[0,0];e[0]++;e[1]+=a<b?1:-1;edges.set(key,e);}}return {degenerate,invalidEdges:[...edges.values()].filter(([count,balance])=>count!==2||balance!==0).length};},hollow.hash);check('Holed patch is closed, conforming and consistently oriented',topology.degenerate===0&&topology.invalidEdges===0,topology);
  await call('scene.convert',{id:hollow.hash});const hollowAfter=await volume(hollow.hash,12000,'Editable one-source hole');check('Make Editable preserves surface orientation',hollowBefore.signedVolume*hollowAfter.signedVolume>0,{before:hollowBefore.signedVolume,after:hollowAfter.signedVolume});
  await clear();const normal=[.36,.48,.8],u=[.8,-.6,0],v=[.48,.64,-.6],origin=[123,-42,78],points=[[-20,-10],[20,-10],[20,10],[-20,10]].map(([x,y])=>origin.map((p,k)=>p+x*u[k]+y*v[k]));let profile=await cage(points),owner=await call('scene.create',{type:'extrude',inputs:[profile.hash],params:{offset:30}});await volume(owner.hash,24000,'Tilted control-point plane');
  check('Extrude follows the thinnest oriented point-box axis',await page.evaluate(({id,points,normal})=>{const n=nodes.find(n=>n.nativeHash===id),d=FrameSpline.states.get(n.id).data;return Object.values(d.vertices).every(p=>points.some(q=>Math.hypot(...p.map((v,k)=>v-q[k]))<1e-6)||points.some(q=>Math.hypot(...p.map((v,k)=>v-q[k]-normal[k]*30))<1e-6));},{id:owner.hash,points,normal}));
  for(const params of [{'start fillet':2,'end fillet':2},{'start fillet type':'round','end fillet type':'round'},{'start fillet':0,'end fillet':0,offset:-12}]){owner=await timed('Tilted Extrude '+JSON.stringify(params),2500,()=>call('scene.update',{id:owner.hash,params}));check('Parameter changes retain Spline Patch surface evaluation',!owner.buildError&&owner.mesh.generated&&owner.evaluation.report.cells>0,owner);}
  await volume(owner.hash,9600,'Negative tilted Extrude');
  await clear();profile=await cage([[0,0,0],[30,0,.1],[30,20,-.1],[0,20,.15]],{closed:false});owner=await call('scene.create',{type:'extrude',inputs:[profile.hash],params:{offset:10}});check('Thin nonplanar open profile uses a finite point-derived direction',!owner.buildError&&owner.mesh?.triangles>0,owner);
  const base=(await call('spline.inspect',{id:profile.hash})).data;const key=Object.keys(base.segments)[0];base.segments[key].soft=true;base.segments[key].ha=[2,2,1];base.segments[key].hb=[-2,1,-1];await timed('Soft curve edit completes Spline Patch rebuild',2500,()=>call('spline.replace',{id:profile.hash,data:base}));owner=(await state()).objects.find(n=>n.hash===owner.hash);check('Soft interpolation automatically uses the common patch evaluator',!owner.buildError&&owner.mesh.generated&&owner.evaluation.report.cells>0,owner);
  await clear();return {pass:true,checks,timings};
 }catch(e){return {pass:false,checks,timings,error:e.stack};}
}

async function extrudeBenchmark(page,{counts=[1000,4000,12000],trials=3}={}){
 const call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]),rows=[],checks=[];
 for(const count of counts){
  await call('scene.new');const data=await page.evaluate(count=>{const K=FrameSpline.K(),d=K.createSplineData(),q=K.addSplineSequence(d,true),ids=[];for(let i=0;i<count;i++){const a=i/count*Math.PI*2,r=100+(i%2)*3;ids.push(K.addSplineVertex(d,[r*Math.cos(a),r*Math.sin(a),0]));}for(let i=0;i<count;i++)K.addSplineSegment(d,q,ids[i],ids[(i+1)%count]);return d;},count),profile=await call('scene.create',{type:'spline'});await call('spline.replace',{id:profile.hash,data});const coldStarted=performance.now(),owner=await call('scene.create',{type:'extrude',inputs:[profile.hash],params:{offset:10}}),coldMs=performance.now()-coldStarted;if(owner.buildError)throw Error(owner.buildError);
  const native=[];for(let trial=0;trial<trials;trial++){
   const offset=11+trial,t=performance.now();await call('scene.update',{id:owner.hash,params:{offset}});await page.evaluate(()=>frameEngine.renderer.device.queue.onSubmittedWorkDone());native.push(performance.now()-t);
   const d=await call('diagnostics.mesh',{id:owner.hash,geometry:true}),expected=count/2*100*103*Math.sin(2*Math.PI/count)*offset;checks.push({name:count+' runtime volume trial '+trial,pass:d.finite&&d.indicesValid&&Math.abs(Math.abs(d.signedVolume)/expected-1)<1e-5});if(!checks.at(-1).pass)throw Error(JSON.stringify(checks.at(-1)));
  }
  // Compare an independent full rebuild with the same analytic volume.
  await call('spline.rebuild',{id:owner.hash});const nativeMesh=await call('diagnostics.mesh',{id:owner.hash,geometry:true}),expected=count/2*100*103*Math.sin(2*Math.PI/count)*(10+trials);checks.push({name:count+' runtime patch volume and triangles',pass:nativeMesh.finite&&nativeMesh.indicesValid&&nativeMesh.triangles===4*count-4&&Math.abs(Math.abs(nativeMesh.signedVolume)/expected-1)<1e-5});
  const median=a=>a.slice().sort((a,b)=>a-b)[Math.floor(a.length/2)],patchMs=median(native),budget=count<=1000?1000:count<=4000?2500:7000;checks.push({name:count+' completed-operation latency',pass:Math.max(...native)<budget,detail:{native,budget}});const frames=await call('diagnostics.frame',{frames:6});checks.push({name:count+' cold build and native frame budgets',pass:coldMs<budget&&frames.frames.every(f=>f.cpuMs<25&&f.gpuMs>0&&f.gpuMs<80),detail:{coldMs,budget,frames}});rows.push({count,trials,coldMs,patchMs,native,frames});
  if(checks.some(c=>!c.pass))throw Error(JSON.stringify(checks.filter(c=>!c.pass)));console.log('[extrude benchmark] '+JSON.stringify(rows.at(-1)));
 }
 await call('scene.new');return {pass:checks.every(c=>c.pass),checks,rows};
}
  return {generatorRevisionChecks, extrudeBenchmark};
})();
export {generatorRevisionChecks, extrudeBenchmark};

// Surface efficiency
const {surfaceEfficiencyChecks, surfaceEfficiencyBenchmark} = (() => {
  const _logs = [], console = createCapturedConsole(_logs);
  async function surfaceEfficiencyChecks(page){
 const checks=[],timings=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));};
 try{
  const cases=[{name:'convex planar quad',points:[[0,0,0],[40,0,0],[30,20,0],[0,30,0]],fast:true,triangles:2},{name:'tilted planar quad',points:[[0,0,0],[40,0,40],[30,20,30],[0,30,0]],fast:true,triangles:2},{name:'concave planar quad',points:[[0,0,0],[40,0,0],[10,10,0],[0,40,0]],triangles:2,area:400},{name:'planar quad with a shared collinear boundary point',points:[[0,0,0],[20,0,0],[40,0,0],[40,30,0],[0,30,0]],triangles:3,vertices:5},{name:'curved planar perimeter',points:[[0,0,0],[40,0,0],[40,30,0],[0,30,0]],handles:{0:[[0,-20,0],[0,-20,0]]}},{name:'ordinary curved Extrude cell',points:[[0,0,0],[40,0,0],[40,0,50],[0,0,50]],handles:{0:[[0,20,0],[0,20,0]],2:[[0,20,0],[0,20,0]]},translation:true},{name:'oblique curved translation remains general',points:[[0,0,0],[40,0,0],[45,5,50],[5,5,50]],handles:{0:[[0,20,0],[0,20,0]],2:[[0,20,0],[0,20,0]]}},{name:'two curved axes remain general',points:[[0,0,0],[40,0,0],[40,0,50],[0,0,50]],handles:{0:[[0,20,0],[0,20,0]],2:[[0,20,0],[0,20,0]],1:[[0,10,0],[0,10,0]],3:[[0,10,0],[0,10,0]]}}];
  for(const c of cases){await call('scene.new');const data=await page.evaluate(c=>{const K=FrameSpline.K(),d=K.createSplineData(),q=K.addSplineSequence(d,true),ids=c.points.map(p=>K.addSplineVertex(d,p));for(let i=0;i<c.points.length;i++){const handles=c.handles?.[i]||[[0,0,0],[0,0,0]],id=K.addSplineSegment(d,q,ids[i],ids[(i+1)%ids.length],...handles);d.segments[id].soft=!!c.handles?.[i];}return d;},c),owner=await call('scene.create',{type:'spline_patch'}),at=performance.now();await call('spline.replace',{id:owner.hash,data});const ms=performance.now()-at,state=(await call('scene.inspect')).objects.find(n=>n.hash===owner.hash),geometry=await call('diagnostics.mesh',{id:owner.hash,geometry:true}),oracle=await page.evaluate(data=>{const K=FrameSpline.K(),cell=K.buildSplineSurface(data,{angle:10});let area=0;for(let i=0;i<cell.indices.length;i+=3){const p=Array.from(cell.indices.subarray(i,i+3),j=>Array.from(cell.positions.subarray(j*3,j*3+3))),a=p[1].map((v,k)=>v-p[0][k]),b=p[2].map((v,k)=>v-p[0][k]);area+=Math.hypot(a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0])/2;}return{algorithm:cell.report.fillReports[0].algorithm,triangles:cell.indices.length/3,area};},data);timings.push({name:c.name,ms,limit:2500});check(c.name+' builds finite native geometry within budget',!state.buildError&&geometry.finite&&geometry.indicesValid&&geometry.triangles>0&&ms<2500,{state,geometry,ms});check(c.name+' selects a certified surface family',c.fast||c.translation?state.evaluation.report.gpuCells===1:state.evaluation.report.gpuCells===0,state.evaluation.report);if(c.fast)check(c.name+' common CPU builder emits exactly two triangles',oracle.algorithm==='planar-two-triangles'&&oracle.triangles===2,oracle);if(c.triangles)check(c.name+' preserves triangulation size',geometry.triangles===c.triangles,geometry);if(c.vertices)check(c.name+' preserves shared boundary samples',geometry.vertices===c.vertices,geometry);if(c.area)check(c.name+' preserves analytic area',Math.abs(oracle.area-c.area)<1e-8,oracle);if(c.name==='curved planar perimeter')check('Curved planar boundaries are not reduced to corner quads',oracle.triangles>2&&oracle.algorithm!=='planar-two-triangles',oracle);
  }
  await call('scene.new');const {ring}=constructionShapes(),profile=await call('scene.create',{type:'spline'});await call('spline.replace',{id:profile.hash,data:ring(8,5)});const owner=await call('scene.create',{type:'extrude',inputs:[profile.hash],params:{offset:30}}),before=await call('diagnostics.mesh',{id:owner.hash,geometry:true});await call('scene.convert',{id:owner.hash});const scene=await call('scene.inspect'),patch=scene.objects.find(n=>n.hash===owner.hash),source=patch.sources[0],editable=await call('diagnostics.mesh',{id:patch.hash,geometry:true});check('Make Editable recognizes curved Extrude cells from geometry',!patch.evaluation.report.diagnostics.generatedFamily&&patch.evaluation.report.gpuCells===8&&Math.abs(Math.abs(editable.signedVolume)/Math.abs(before.signedVolume)-1)<.002,patch.evaluation.report);
  const data=(await call('spline.inspect',{id:source})).data,vertex=Object.keys(data.vertices)[0];data.vertices[vertex][2]+=1;await call('spline.replace',{id:source,data});let edited=(await call('scene.inspect')).objects.find(n=>n.hash===patch.hash);check('Changing an editable cage invalidates incompatible Extrude cells',!edited.buildError&&edited.evaluation.report.gpuCells<8,edited.evaluation.report);await call('edit.history',{action:'undo'});edited=(await call('scene.inspect')).objects.find(n=>n.hash===patch.hash);check('Undo restores ordinary geometry-based Extrude recognition',edited.evaluation.report.gpuCells===8,edited.evaluation.report);
  await call('scene.new');return{pass:true,checks,timings};
 }catch(e){return{pass:false,checks,timings,error:e.stack};}
}

async function surfaceEfficiencyBenchmark(page){
 const call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),rows=[],checks=[],median=a=>a.slice().sort((a,b)=>a-b)[Math.floor(a.length/2)];
 for(const count of [1000,4000,12000]){await call('scene.new');const data=await page.evaluate(count=>{const K=FrameSpline.K(),d=K.createSplineData(),q=K.addSplineSequence(d,true),ids=[];for(let i=0;i<count;i++){const a=i/count*Math.PI*2,r=100+(i%2)*3;ids.push(K.addSplineVertex(d,[r*Math.cos(a),r*Math.sin(a),0]));}for(let i=0;i<count;i++)K.addSplineSegment(d,q,ids[i],ids[(i+1)%count]);return d;},count),source=await call('scene.create',{type:'spline'});await call('spline.replace',{id:source.hash,data});const coldStart=performance.now(),owner=await call('scene.create',{type:'extrude',inputs:[source.hash],params:{offset:10}}),coldMs=performance.now()-coldStart,samples=[];for(let i=0;i<3;i++){const at=performance.now();await call('scene.update',{id:owner.hash,params:{offset:11+i}});await page.evaluate(()=>frameEngine.renderer.device.queue.onSubmittedWorkDone());samples.push(performance.now()-at);}const geometry=await call('diagnostics.mesh',{id:owner.hash,geometry:true}),expected=count/2*100*103*Math.sin(2*Math.PI/count)*13,frames=await call('diagnostics.frame',{frames:6}),report=(await call('scene.inspect')).objects.find(n=>n.hash===owner.hash).evaluation.report,limit=count===1000?1000:count===4000?2500:7000;checks.push({name:count+' completed native Extrude budget and analytic geometry',pass:!owner.buildError&&coldMs<limit&&samples.every(ms=>ms<limit)&&geometry.finite&&geometry.indicesValid&&geometry.triangles===4*count-4&&Math.abs(Math.abs(geometry.signedVolume)/expected-1)<1e-5&&frames.timestampQueries&&frames.adapter.vendor!=='google'&&frames.frames.every(f=>f.cpuMs<25&&f.gpuMs>0&&f.gpuMs<80)});rows.push({count,coldMs,samples,medianMs:median(samples),report,frames});if(!checks.at(-1).pass)throw Error(JSON.stringify(rows.at(-1)));console.log('[surface efficiency] '+JSON.stringify({count,coldMs,medianMs:median(samples)}));}
 await call('scene.new');return{pass:true,checks,rows};
}
  return {surfaceEfficiencyChecks, surfaceEfficiencyBenchmark};
})();
export {surfaceEfficiencyChecks, surfaceEfficiencyBenchmark};

// Surface correctness
export async function surfaceCorrectnessChecks(page){
 const checks=[],timings=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},measure=async(name,limit,fn)=>{const t=performance.now(),v=await fn(),ms=performance.now()-t;timings.push({name,ms,limit});check(name+' latency',ms<limit,{ms,limit});return v;},state=()=>call('scene.inspect'),clear=async()=>{const s=await state();if(s.objects.length)await call('scene.delete',{ids:s.objects.filter(n=>!n.parent).map(n=>n.hash)});await call('view.set',{index:2,single:true,pivot:false,mode:'object'});},digest=async id=>{const d=await call('diagnostics.mesh',{id,geometry:true});if(d.generated)Object.defineProperty(d,'surface',{value:await page.evaluate(async id=>{const {vertices:p,indices:ix}=await frameEngine.readGeometry(id);return Array.from({length:ix.length/3},(_,i)=>Array.from(ix.subarray(i*3,i*3+3),j=>Array.from(p.subarray(j*3,j*3+3))));},id)});return d;},same=(a,b)=>a.positionsSHA256===b.positionsSHA256&&(a.indicesSHA256===b.indicesSHA256||a.generated&&b.generated&&coincident(a.surface,b.surface));
 // Triangulators may choose another diagonal on a planar cell. Compare oriented surface coverage.
 function coincident(A,B){const sub=(a,b)=>a.map((v,k)=>v-b[k]),dot=(a,b)=>a.reduce((v,x,k)=>v+x*b[k],0),cross=(a,b)=>[a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]],prepare=tris=>tris.map(([a,b,c])=>{const u=sub(b,a),v=sub(c,a),normal=cross(u,v);return {a,u,v,normal,center:a.map((x,k)=>(x+b[k]+c[k])/3),uu:dot(u,u),vv:dot(v,v),uv:dot(u,v)};}),P=prepare(A),Q=prepare(B),covered=(P,Q)=>P.every(p=>Q.some(q=>{const w=sub(p.center,q.a),n=Math.hypot(...q.normal);if(dot(p.normal,q.normal)<=0||Math.abs(dot(w,q.normal))>1e-5*n)return false;const wu=dot(w,q.u),wv=dot(w,q.v),den=q.uu*q.vv-q.uv*q.uv,s=(wu*q.vv-wv*q.uv)/den,t=(wv*q.uu-wu*q.uv)/den;return s>=-1e-6&&t>=-1e-6&&s+t<=1+1e-6;}));return covered(P,Q)&&covered(Q,P);}

 const surface=async(id,label,{closed=false,volume=null,tolerance=.02}={})=>{const d=await digest(id),topology=await page.evaluate(async id=>{const {vertices:p,indices:ix}=await frameEngine.readGeometry(id),edges=new Map();let area=0,degenerate=0;const point=i=>Array.from(p.subarray(i*3,i*3+3)),key=i=>point(i).map(v=>Math.round(v*1e5)).join(',');for(let i=0;i<ix.length;i+=3){const a=point(ix[i]),b=point(ix[i+1]),c=point(ix[i+2]),u=b.map((v,k)=>v-a[k]),v=c.map((v,k)=>v-a[k]),n=[u[1]*v[2]-u[2]*v[1],u[2]*v[0]-u[0]*v[2],u[0]*v[1]-u[1]*v[0]],size=Math.hypot(...n)/2;area+=size;if(size<1e-9)degenerate++;for(let k=0;k<3;k++){const x=key(ix[i+k]),y=key(ix[i+(k+1)%3]);if(x===y)continue;const edge=x<y?x+'|'+y:y+'|'+x;let e=edges.get(edge);if(!e)edges.set(edge,e={count:0,balance:0});e.count++;e.balance+=x<y?1:-1;}}return {area,degenerate,boundary:[...edges.values()].filter(e=>e.count===1).length,nonmanifold:[...edges.values()].filter(e=>e.count>2).length,inconsistent:[...edges.values()].filter(e=>e.count===2&&e.balance).length};},id);check(label+' finite nondegenerate indexed surface',d.finite&&d.indicesValid&&d.triangles>0&&topology.area>0&&topology.degenerate===0,{d,topology});if(closed)check(label+' closed consistently oriented surface',topology.boundary===0&&topology.nonmanifold===0&&topology.inconsistent===0,topology);if(volume!==null)check(label+' analytic volume',Math.abs(Math.abs(d.signedVolume)/volume-1)<tolerance,{actual:d.signedVolume,expected:volume});return d;};
 const cage=async points=>{let n=await call('scene.create',{type:'square'});n=await call('scene.convert',{id:n.hash});const d=(await call('spline.inspect',{id:n.hash})).data,ids=Object.keys(d.vertices);if(points.length===2){const sid=Object.keys(d.segments)[0],e=d.segments[sid];d.vertices={[e.a]:points[0],[e.b]:points[1]};d.segments={[sid]:{...e,ha:[0,0,0],hb:[0,0,0]}};d.sequences=[{...d.sequences[0],segments:[sid],closed:false}];}else{points.forEach((p,i)=>d.vertices[ids[i]]=p);for(const e of Object.values(d.segments))e.ha=e.hb=[0,0,0];}await call('spline.replace',{id:n.hash,data:d});return n;};
 try{
  await clear();let profile=await cage([[-10,-10,0],[10,-10,0],[10,10,0],[-10,10,0]]),extrude=await measure('Rectangular Extrude build',2500,()=>call('scene.create',{type:'extrude',inputs:[profile.hash],params:{offset:40}}));
  for(const offset of [40,-25,1]){extrude=await measure('Extrude offset '+offset,2500,()=>call('scene.update',{id:extrude.hash,params:{offset}}));await surface(extrude.hash,'Extrude '+offset,{closed:true,volume:400*Math.abs(offset)});}
  for(const type of ['flat','round']){await call('scene.update',{id:extrude.hash,params:{offset:40,'start fillet':2,'end fillet':2,'start fillet type':type,'end fillet type':type}});await surface(extrude.hash,'Extrude '+type+' fillets',{closed:true});}
  await clear();profile=await cage([[10,0,0],[20,0,0],[20,30,0],[10,30,0]]);let lathe=await measure('Closed Lathe build',2500,()=>call('scene.create',{type:'lathe',inputs:[profile.hash]}));
  for(const angle of [360,180,90]){lathe=await measure('Lathe angle '+angle,2500,()=>call('scene.update',{id:lathe.hash,params:{angle}}));await surface(lathe.hash,'Lathe '+angle,{closed:true,volume:Math.PI*300*30*angle/360});}
  await clear();profile=await cage([[-5,-5,0],[5,-5,0],[5,5,0],[-5,5,0]]);const path=await cage([[0,0,0],[0,0,100]]);let sweep=await measure('Straight Sweep build',2500,()=>call('scene.create',{type:'sweep',inputs:[profile.hash,path.hash]}));
  for(const movement of ['parallel','tangent']){await call('scene.update',{id:sweep.hash,params:{movement}});await surface(sweep.hash,'Straight Sweep '+movement,{closed:true,volume:10000});}
  // Changes to vertex/tangent/edge/cell boundaries must publish the same surface as a fresh resolver.
  for(const family of ['extrude','lathe','sweep']){
   await clear();profile=await cage(family==='lathe'?[[10,0,0],[20,0,0],[20,30,0],[10,30,0]]:[[-10,-10,0],[10,-10,0],[10,10,0],[-10,10,0]]);const inputs=[profile.hash];if(family==='sweep')inputs.push((await cage([[0,0,0],[0,0,100]])).hash);const owner=await call('scene.create',{type:family,inputs}),original=(await call('spline.inspect',{id:profile.hash})).data;
   for(const mode of ['vertex','edge','polygon']){const before=await digest(owner.hash),axis=mode==='polygon'?0:family==='lathe'?1:0,channel=mode==='polygon'?'size':'position',components=[mode==='vertex'?Object.keys(original.vertices)[0]:mode==='edge'?Object.keys(original.segments)[0]:'cell:0'];await call('scene.select',{ids:[profile.hash],mode,components});const value=await page.evaluate(([channel,axis])=>frameEngine.transformState[channel][axis],[channel,axis]);await measure(family+' '+mode+' component transform',2500,()=>call('transform.set',{channel,axis,value:mode==='polygon'?value*1.2:value+3,coordinates:'world'}));const edited=await surface(owner.hash,family+' '+mode+' edited',{closed:true});check(family+' '+mode+' changes generated geometry',!same(before,edited));await measure(family+' '+mode+' fresh resolver',2500,()=>call('spline.rebuild',{id:owner.hash}));const rebuilt=await digest(owner.hash);check(family+' '+mode+' equals fresh full build',same(edited,rebuilt),{edited,rebuilt});await call('edit.history',{action:'undo'});const undone=await digest(owner.hash);check(family+' '+mode+' Undo restores surface',same(before,undone),{before,undone});await call('edit.history',{action:'redo'});check(family+' '+mode+' Redo restores surface',same(edited,await digest(owner.hash)));await call('spline.replace',{id:profile.hash,data:original});}
  }
  // Native polygon edits: split a shared edge / face, close and bridge holes; preserve area and winding.
  for(const storage of ['auto','texture']){
   for(const split of [{edge:'0:2',t:.37},{face:0,barycentric:[.2,.3,.5]}]){await clear();const n=await call('mesh.create',{vertices:[0,0,0,40,0,0,40,30,0,0,30,0],indices:[0,1,2,0,2,3],storage}),before=await digest(n.hash),r=await measure(storage+' Add Point '+(split.edge?'edge':'face'),1500,()=>call('mesh.edit',{id:n.hash,op:'addPoint',...split})),after=await surface(r.object.hash,storage+' split '+(split.edge?'edge':'face'));check(storage+' split triangle count',after.vertices===5&&after.triangles===4,after);const area=await page.evaluate(async id=>{const r=await frameEngine.readGeometry(id);let area=0;for(let i=0;i<r.indices.length;i+=3){const [a,b,c]=Array.from(r.indices.subarray(i,i+3),v=>Array.from(r.vertices.subarray(v*3,v*3+3)));area+=((b[0]-a[0])*(c[1]-a[1])-(b[1]-a[1])*(c[0]-a[0]))/2;}return area;},r.object.hash);check(storage+' split preserves oriented area',Math.abs(area-1200)<1e-3,area);await call('edit.history',{action:'undo'});check(storage+' split exact Undo',same(before,await digest(n.hash)));}
   for(const mode of ['vertex','edge','polygon']){await clear();const n=await call('mesh.create',{vertices:[0,0,0,40,0,0,40,30,0,0,30,0,100,0,0,110,0,0,100,10,0],indices:[0,1,2,0,2,3,4,5,6],storage}),before=await digest(n.hash),r=await measure(storage+' '+mode+' deletion',1500,()=>call('mesh.edit',{id:n.hash,op:'delete',mode,...mode==='vertex'?{vertices:[1]}:mode==='edge'?{edges:['0:1']}:{faces:[0]}})),after=await surface(r.object.hash,storage+' '+mode+' deletion');check(storage+' '+mode+' deletion compacts only orphan vertices',after.vertices===6&&after.triangles===2,after);await call('edit.history',{action:'undo'});check(storage+' '+mode+' deletion exact Undo',same(before,await digest(n.hash)));await call('edit.history',{action:'redo'});check(storage+' '+mode+' deletion exact Redo',same(after,await digest(r.object.hash)));}
  }
  // UV corner order and private material face masks follow surviving source faces.
  const imported=(await call('scene.open',{url:'tests/scenes/material-selects.gltf'})).objects.find(n=>n.mesh),appearance=await call('diagnostics.appearance',{id:imported.hash,corners:[0,1,2,3,4,5],faces:[0,1]}),beforeAppearance=await digest(imported.hash),deleted=await measure('UV/material polygon deletion',1500,()=>call('mesh.edit',{id:imported.hash,op:'delete',mode:'polygon',faces:[0]})),afterAppearance=await call('diagnostics.appearance',{id:deleted.object.hash,corners:[0,1,2],faces:[0]});
  check('Delete retains surviving UV corners exactly',JSON.stringify(afterAppearance.uv.samples.map(s=>s.value))===JSON.stringify(appearance.uv.samples.slice(3).map(s=>s.value)),{before:appearance.uv,after:afterAppearance.uv});check('Delete remaps private material face masks',afterAppearance.materials.every((m,i)=>m.samples[0].selected===appearance.materials[i].samples[1].selected),{before:appearance.materials,after:afterAppearance.materials});await call('edit.history',{action:'undo'});const undoneAppearance=await call('diagnostics.appearance',{id:imported.hash,corners:[0,1,2,3,4,5],faces:[0,1]});check('UV/material deletion exact Undo',same(beforeAppearance,await digest(imported.hash))&&JSON.stringify(appearance)===JSON.stringify(undoneAppearance));
  await clear();return {pass:true,checks,timings};
 }catch(e){return {pass:false,checks,timings,error:e.stack};}
}

// Surface recognition
const {camMesh, surfaceRecognitionChecks} = (() => {
  // Independent tessellation of a lobed cam with an eccentric elliptical through bore.
// Intermediate rows and alternating diagonals are part of the input, not cage hints.
function camMesh(steps,rows,{circular=false,bulge=0,shuffle=false}={}){
  const vertices=[],indices=[],ids=(side,row,i)=>(side*(rows+1)+row)*steps+i%steps;
  for(let side=0;side<2;side++)for(let row=0;row<=rows;row++)for(let i=0;i<steps;i++){
    const a=2*Math.PI*i/steps,h=12*row/rows;
    const r=side?8:30+(circular?0:5*Math.cos(3*a)+2*Math.sin(2*a))+bulge*Math.sin(Math.PI*row/rows);
    const x=(side&&!circular?3:0)+r*Math.cos(a),y=(side&&!circular?0.65:1)*r*Math.sin(a);
    vertices.push(15+.8*x-.36*y+.48*h,-23+.6*x+.48*y-.64*h,8+.8*y+.6*h);
  }
  const quad=(a,b,c,d,flip)=>flip?indices.push(a,b,d,b,c,d):indices.push(a,b,c,a,c,d);
  for(let i=0;i<steps;i++){
    const j=i+1;
    for(let row=0;row<rows;row++){
      quad(ids(0,row,i),ids(0,row,j),ids(0,row+1,j),ids(0,row+1,i),(row+i)%2);
      quad(ids(1,row,j),ids(1,row,i),ids(1,row+1,i),ids(1,row+1,j),(row+i)%2);
    }
    quad(ids(1,0,i),ids(1,0,j),ids(0,0,j),ids(0,0,i),i%2);
    quad(ids(0,rows,i),ids(0,rows,j),ids(1,rows,j),ids(1,rows,i),i%2);
  }
  if(shuffle){
    let seed=17;
    for(let i=indices.length/3-1;i>0;i--){
      seed=(Math.imul(seed,1664525)+1013904223)>>>0;
      const j=seed%(i+1);
      for(let k=0;k<3;k++)[indices[i*3+k],indices[j*3+k]]=[indices[j*3+k],indices[i*3+k]];
    }
  }
  return {vertices:Float32Array.from(vertices),indices:Uint32Array.from(indices)};
}

function touchingOctagons(){
  const vertices=[],indices=[];
  for(const x of [0,2]){
    const base=vertices.length/3;
    for(const z of [0,1])for(let i=0;i<8;i++){const a=i*Math.PI/4;vertices.push(x+Math.cos(a),Math.sin(a),z);}
    for(let i=1;i<7;i++)indices.push(base,base+i+1,base+i,base+8,base+8+i,base+9+i);
    for(let i=0;i<8;i++){const a=base+i,b=base+(i+1)%8;indices.push(a,b,b+8,a,b+8,a+8);}
  }
  return {vertices,indices};
}

// Evaluate the authored cubics, including between anchors. Straight chords
// with endpoints on the right circle must fail this measurement.
function circularSpans(data,axis,h,center,r,epsilon){
  const dims=[0,1,2].filter(k=>k!==axis),polar=p=>dims.map((k,i)=>p[k]-center[i]),ids=new Set();
  let count=0,degrees=0,error=0;
  for(const e of Object.values(data.segments)){
    const a=data.vertices[e.a],b=data.vertices[e.b],p=polar(a),q=polar(b);
    if([a,b].some(v=>Math.abs(v[axis]-h)>epsilon)||[p,q].some(v=>Math.abs(Math.hypot(...v)-r)>epsilon))continue;
    count++;ids.add(e.a);ids.add(e.b);
    degrees+=Math.abs(Math.atan2(p[0]*q[1]-p[1]*q[0],p[0]*q[0]+p[1]*q[1]))*180/Math.PI;
    for(let j=0;j<=64;j++){
      const t=j/64,u=1-t,s=a.map((x,k)=>u**3*x+3*u*u*t*(x+e.ha[k])+3*u*t*t*(b[k]+e.hb[k])+t**3*b[k]);
      error=Math.max(error,Math.abs(Math.hypot(...polar(s))-r),Math.abs(s[axis]-h));
    }
  }
  return {count,degrees,error,closed:count===ids.size};
}

function twoBorePlate(){
  const vertices=[],indices=[],ids=new Map(),steps=128;
  function vertex(p){const key=p.join(':');if(!ids.has(key)){ids.set(key,vertices.length/3);vertices.push(...p);}return ids.get(key);}
  const quad=(a,b,c,d)=>indices.push(a,b,c,a,c,d);
  for(const cx of [-16,16]){
    const rims=[],holes=[];
    for(let i=0;i<steps;i++){
      const u=(i%32)/32,p=[[-1+2*u,-1],[1,-1+2*u],[1-2*u,1],[-1,1-2*u]][Math.floor(i/32)],a=Math.atan2(p[1],p[0]),r=cx<0?6:7+1.5*Math.sin(3*a);
      rims.push([cx+16*p[0],16*p[1]]);holes.push([cx+r*Math.cos(a),r*.75*Math.sin(a)]);
    }
    for(let i=0;i<steps;i++){
      const j=(i+1)%steps,[a,b,c,d]=[rims[i],rims[j],holes[j],holes[i]];
      const [A,B,C,D]=[a,b,c,d].map(p=>vertex([...p,0])),[E,F,G,H]=[a,b,c,d].map(p=>vertex([...p,6]));
      quad(D,C,B,A);quad(E,F,G,H);quad(C,D,H,G);if(a[0]!==0||b[0]!==0)quad(A,B,F,E);
    }
  }
  return {vertices,indices};
}

// Intersect the actual output triangles with a mid-height plane, then compare
// both section contours in both directions with the independent input profile.
function camSection({vertices,indices}){
  const local=i=>{const x=vertices[i*3]-15,y=vertices[i*3+1]+23,z=vertices[i*3+2]-8;return [.8*x+.6*y,-.36*x+.48*y+.8*z,.48*x-.64*y+.6*z];};
  const section=[],edges=new Map();
  for(let i=0;i<indices.length;i+=3){
    const hits=[];
    for(let k=0;k<3;k++){
      const a=indices[i+k],b=indices[i+(k+1)%3],key=Math.min(a,b)+':'+Math.max(a,b),entry=edges.get(key)||[0,0];entry[0]++;entry[1]+=a<b?1:-1;edges.set(key,entry);
      const p=local(a),q=local(b);
      if((p[2]>5.31)!==(q[2]>5.31)){const t=(5.31-p[2])/(q[2]-p[2]);hits.push([p[0]+t*(q[0]-p[0]),p[1]+t*(q[1]-p[1])]);}
    }
    if(hits.length===2)section.push(hits);
  }
  function contour(hole){const ps=[];for(let i=0;i<1024;i++){const a=i*2*Math.PI/1024,r=30+5*Math.cos(3*a)+2*Math.sin(2*a);ps.push(hole?[3+8*Math.cos(a),5.2*Math.sin(a)]:[r*Math.cos(a),r*Math.sin(a)]);}return ps.map((p,i)=>[p,ps[(i+1)%ps.length]]);}
  const ref=[...contour(false),...contour(true)];
  const dist=(p,[a,b])=>{const x=b[0]-a[0],y=b[1]-a[1],t=Math.max(0,Math.min(1,((p[0]-a[0])*x+(p[1]-a[1])*y)/(x*x+y*y||1)));return Math.hypot(p[0]-a[0]-t*x,p[1]-a[1]-t*y);};
  const deviation=(from,to)=>{let error=0;for(const [a,b] of from)for(const p of [a,[(a[0]+b[0])/2,(a[1]+b[1])/2]]){let best=Infinity;for(const line of to)best=Math.min(best,dist(p,line));error=Math.max(error,best);}return error;};
  return {deviation:Math.max(deviation(ref,section),deviation(section,ref)),badEdges:[...edges.values()].filter(([count,winding])=>count!==2||winding!==0).length};
}

// Measure distances to triangle interiors, including large flat caps. Comparing
// only vertices would penalize a different, equally accurate triangulation.
function surfaceDeviation(original,rebuilt){
  const sub=(a,b)=>a.map((x,k)=>x-b[k]),dot=(a,b)=>a[0]*b[0]+a[1]*b[1]+a[2]*b[2],cross=(a,b)=>[a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]];
  function triangles(meshes){
    const out=[];
    for(const {vertices,indices} of meshes){
      const p=Array.from({length:vertices.length/3},(_,i)=>vertices.slice(3*i,3*i+3));
      for(let i=0;i<indices.length;i+=3){
        const a=p[indices[i]],b=p[indices[i+1]],c=p[indices[i+2]],u=sub(b,a),v=sub(c,a),n=cross(u,v);
        out.push({a,b,c,u,v,n,uu:dot(u,u),vv:dot(v,v),uv:dot(u,v),nn:dot(n,n),lo:a.map((x,k)=>Math.min(x,b[k],c[k])),hi:a.map((x,k)=>Math.max(x,b[k],c[k])),center:a.map((x,k)=>(x+b[k]+c[k])/3)});
      }
    }
    return out;
  }
  function tree(tris){
    const lo=[Infinity,Infinity,Infinity],hi=lo.map(()=>-Infinity);
    for(const t of tris)for(let k=0;k<3;k++){lo[k]=Math.min(lo[k],t.lo[k]);hi[k]=Math.max(hi[k],t.hi[k]);}
    if(tris.length<=8)return {lo,hi,tris};
    const size=sub(hi,lo),k=size.indexOf(Math.max(...size)),mid=tris.length>>1,sorted=tris.slice().sort((a,b)=>a.center[k]-b.center[k]);
    return {lo,hi,left:tree(sorted.slice(0,mid)),right:tree(sorted.slice(mid))};
  }
  function nearest(p,root){
    let best=Infinity;
    function box(b){let sum=0;for(let k=0;k<3;k++)sum+=Math.max(b.lo[k]-p[k],p[k]-b.hi[k],0)**2;return sum;}
    function edge(a,b){const d=sub(b,a),w=sub(p,a),t=Math.max(0,Math.min(1,dot(w,d)/(dot(d,d)||1)));return (w[0]-t*d[0])**2+(w[1]-t*d[1])**2+(w[2]-t*d[2])**2;}
    function visit(b,d){
      if(d>=best)return;
      if(!b.tris){const l=box(b.left),r=box(b.right);if(l<r){visit(b.left,l);visit(b.right,r);}else{visit(b.right,r);visit(b.left,l);}return;}
      for(const t of b.tris){const w=sub(p,t.a),wu=dot(w,t.u),wv=dot(w,t.v),x=wu*t.vv-wv*t.uv,y=wv*t.uu-wu*t.uv;
        const squared=t.nn>0&&x>=0&&y>=0&&x+y<=t.nn?dot(w,t.n)**2/t.nn:Math.min(edge(t.a,t.b),edge(t.b,t.c),edge(t.c,t.a));
        best=Math.min(best,squared);
      }
    }
    visit(root,0);return Math.sqrt(best);
  }
  const a=triangles(original),b=triangles(rebuilt),A=tree(a),B=tree(b);
  function sample(source,target){let max=0;const n=Math.min(2048,source.length);for(let j=0;j<n;j++){const t=source[Math.floor(j*source.length/n)];max=Math.max(max,nearest(t.center,target),nearest(t.a,target));}return max;}
  return {forward:sample(a,B),reverse:sample(b,A),diagonal:Math.hypot(...sub(A.hi,A.lo))};
}

async function surfaceRecognitionChecks(page){
  const checks=[],timings=[];
  function check(name,pass,detail){checks.push({name,pass:!!pass,detail});assert.ok(pass,name+' '+JSON.stringify(detail));}
  const call=(name,args={})=>page.evaluate(([name,args])=>frameAI.call(name,args),[name,args]);
  async function convert(name,args){
    await call('scene.new');
    const mesh=await page.evaluate(async args=>{const {vertices,indices}=window.makeRecognitionCam(...args);return frameAI.call('mesh.create',{vertices:Array.from(vertices),indices:Array.from(indices)});},args);
    const before=await call('diagnostics.mesh',{id:mesh.hash,geometry:true});
    const start=performance.now(),patch=await call('mesh.toSplinePatch',{id:mesh.hash}),ms=performance.now()-start;
    timings.push({name,inputTriangles:before.triangles,ms,cells:patch.spline?.cells});
    check(name+' completes within its native operation budget',ms<(before.triangles>100000?15000:5000)&&patch.type==='spline_patch'&&patch.sources.length===1&&!patch.buildError,timings.at(-1));
    return {mesh,patch,before};
  }
  try{
    await page.addScriptTag({content:'window.makeRecognitionCam='+camMesh.toString()+';window.measureRecognitionSection='+camSection.toString()});
    const {mesh,patch,before}=await convert('Oblique cam with through bore',[512,12,{shuffle:true}]);
    const cage=await call('spline.inspect',{id:patch.hash,cells:true}),after=await call('diagnostics.mesh',{id:patch.hash,geometry:true});
    check('Both caps keep the bore and share an editable cubic cage with the walls',patch.spline.cells<=40&&cage.report.diagnostics.genus===1&&cage.report.diagnostics.planarHoles===2&&cage.data.version===2&&!cage.data.sourceCells,patch.spline);
    const section=await page.evaluate(async id=>window.measureRecognitionSection(await frameEngine.readGeometry(id)),patch.hash);
    check('Native section follows both analytic contours with oriented watertight triangles',section.deviation<.10&&section.badEdges===0,section);
    const volumeError=Math.abs(Math.abs(after.signedVolume)/(12*Math.PI*(900+14.5-8*5.2))-1);
    check('Cam analytic volume',after.finite&&after.indicesValid&&volumeError<.003,{volumeError});
    await call('edit.history',{action:'undo'});const undo=await call('diagnostics.mesh',{id:mesh.hash,geometry:true});
    check('Undo restores both original GPU buffers',undo.positionsSHA256===before.positionsSHA256&&undo.indicesSHA256===before.indicesSHA256);
    await call('edit.history',{action:'redo'});const redo=await call('diagnostics.mesh',{id:patch.hash,geometry:true});
    check('Redo regenerates the same surface',redo.positionsSHA256===after.positionsSHA256&&redo.indicesSHA256===after.indicesSHA256);
    const saved=await call('scene.export',{includeData:true});await call('scene.open',{name:'cam.hash',base64:saved.base64});
    const loaded=await call('spline.inspect',{id:patch.hash}),reopened=await call('diagnostics.mesh',{id:patch.hash,geometry:true});
    check('HASH reopens with identical controls and evaluated GPU geometry',JSON.stringify(loaded.data.vertices)===JSON.stringify(cage.data.vertices)&&reopened.positionsSHA256===after.positionsSHA256&&reopened.indicesSHA256===after.indicesSHA256);
    const round=await convert('Dense rotated sleeve',[1024,75,{circular:true}]);
    check('More than 150k faces in one smooth region still yield a ten-cell sleeve',round.before.triangles===311296&&round.patch.spline.cells===10,round.patch.spline);
    const d=await call('diagnostics.mesh',{id:round.patch.hash,geometry:true}),roundError=Math.abs(Math.abs(d.signedVolume)/(Math.PI*(30*30-8*8)*12)-1);
    check('Dense sleeve retains its bore and volume',roundError<.003,{roundError});
    const rejected=await page.evaluate(async()=>{
      const {vertices,indices}=window.makeRecognitionCam(96,5,{bulge:2});
      try{
        const r=await FrameGeometry.worker('recognize',{positions:vertices,indices},[vertices.buffer,indices.buffer]);
        return {retained:r.faceted||!!r.remainder};
      }catch(e){return {reason:e.message};}
    });
    check('Identical end contours cannot erase a bulged wall',rejected.retained||
      /reconstruct|preserve the mesh topology|conforming|cells unresolved|invalid or intersecting/.test(rejected.reason),rejected);
    await call('scene.new');
    const plate=await call('mesh.create',twoBorePlate()),converted=await call('scene.convert',{id:plate.hash}),plateCage=await call('spline.inspect',{id:converted.hash,cells:true});
    const sharpCorners=Object.values(plateCage.data.vertices).filter(([x,y,z])=>Math.abs(x)===32&&Math.abs(y)===16&&(z===0||z===6));
    check('Make Editable reconstructs two different bores and preserves all eight sharp plate corners',converted.spline.cells<60&&sharpCorners.length===8&&plateCage.report.diagnostics.genus===2&&plateCage.report.diagnostics.planarHoles===4,{cells:converted.spline.cells,sharpCorners:sharpCorners.length,genus:plateCage.report.diagnostics.genus});
    await call('scene.new');
    const contact=await call('mesh.create',touchingOctagons()),separated=await call('mesh.toSplinePatch',{id:contact.hash});
    const contactScene=await call('scene.inspect'),cages=await Promise.all(contactScene.objects.filter(n=>n.type==='spline'&&n.parent===separated.hash).map(n=>call('spline.inspect',{id:n.hash})));
    check('Two closed octagonal prisms meeting along an edge retain all flats in two editable cages',separated.type==='spline_patch'&&separated.spline.cells===20&&cages.length===2&&cages.every(c=>Object.values(c.data.segments).every(s=>Math.hypot(...s.ha,...s.hb)===0)),separated.spline);
    await call('scene.new');
    const invalid=await call('mesh.create',{vertices:[0,0,0,10,0,0,0,10,0,0,-10,0,0,0,10],indices:[0,1,2,1,0,3,0,1,4]}),original=await call('diagnostics.mesh',{id:invalid.hash,geometry:true});let reason='';
    try{await call('mesh.toSplinePatch',{id:invalid.hash});}catch(error){reason=error.message;}
    const preserved=await call('diagnostics.mesh',{id:invalid.hash,geometry:true});
    check('A three-face edge rejects atomically with the source still editable',/non-manifold/.test(reason)&&preserved.positionsSHA256===original.positionsSHA256&&preserved.indicesSHA256===original.indicesSHA256&&(await call('scene.inspect')).objects.some(n=>n.hash===invalid.hash&&n.type==='mesh'));
    await page.evaluate(id=>{FrameGeometry.toPatch(node(id)).catch(()=>{});},invalid.id);
    const notice=page.locator('#frame-recognition-notice');
    await notice.waitFor({state:'visible',timeout:2000});
    check('A failed menu conversion shows a brief notice at the top left',await notice.evaluate(e=>{const a=e.getBoundingClientRect(),b=e.parentElement.getBoundingClientRect();return e.textContent==='Failed'&&Math.abs(a.x-b.x-8)<=1&&Math.abs(a.y-b.y-8)<=1;}));
    await notice.waitFor({state:'detached',timeout:1800});
    const stale=await page.evaluate(async plateInput=>{
      const mesh=await frameAI.call('mesh.create',plateInput),owner=nodes.find(n=>n.nativeHash===mesh.hash),post=Worker.prototype.postMessage;
      let entered,release;const reached=new Promise(resolve=>entered=resolve),gate=new Promise(resolve=>release=resolve);
      Worker.prototype.postMessage=function(request,...args){
        if(request?.op==='recognize'){
          const publish=this.onmessage;
          this.onmessage=async event=>{
            if(event.data.result?.batches){entered();await gate;}
            return publish.call(this,event);
          };
        }
        return post.call(this,request,...args);
      };
      try{
        const pending=FrameGeometry.toPatch(owner).then(()=>'',e=>e.message);
        await Promise.race([reached,pending.then(reason=>{throw Error('Preflight did not run: '+reason);})]);
        await frameAI.call('scene.delete',{ids:[mesh.hash]});release();const reason=await pending;
        return {reason,sourceSurvived:nodes.includes(owner),extraCages:nodes.filter(n=>n.type==='spline').length};
      }finally{release();Worker.prototype.postMessage=post;}
    },twoBorePlate());
    check('A deleted mesh cannot publish after asynchronous preflight',/changed during recognition/.test(stale.reason)&&!stale.sourceSurvived&&!stale.extraCages,stale);
    const objVertices=[[0,0,0],[5,0,0],[5,5,0],[0,5,0],[10,0,0],[12,0,0],[10,2,0],[10,-2,0],[10,0,2]],objFaces=[[1,2,3],[1,3,4],[5,6,7],[6,5,8],[5,6,9]];
    const obj=[...objVertices.map(p=>'v '+p.join(' ')),...Array.from({length:15},(_,i)=>'vt '+i/16+' '+(15-i)/16),...objFaces.map((f,i)=>'f '+f.map((v,j)=>v+'/'+(3*i+j+1)).join(' '))].join('\n');
    const sheet=(await call('scene.open',{name:'partial.obj',base64:Buffer.from(obj).toString('base64')})).objects.find(n=>n.mesh);
    const material=await call('material.create',{name:'Marked face'});await call('material.assign',{id:sheet.hash,material:material.uid,faces:[0,3]});
    const expectedUV=(await call('diagnostics.appearance',{id:sheet.hash,corners:[6,7,8,9,10,11,12,13,14]})).uv.samples.map(s=>s.value);
    const partial=await call('mesh.toSplinePatch',{id:sheet.hash}),rest=partial.children.find(n=>n.type==='mesh');
    check('A separate open sheet converts alongside an unresolved non-manifold piece',partial.type==='group'&&partial.children.find(n=>n.type==='spline_patch')?.spline.cells===1&&rest?.mesh.triangles===3);
    const appearance=await call('diagnostics.appearance',{id:rest.hash,corners:[0,1,2,3,4,5,6,7,8],faces:[0,1,2]});
    check('Polygon remainder keeps its UV seams and remapped material selection',JSON.stringify(appearance.uv?.samples.map(s=>s.value))===JSON.stringify(expectedUV)&&appearance.materials.some(m=>m.material===material.uid&&m.triangles===1&&m.samples.map(f=>f.selected).join(',')==='false,true,false'),appearance);
    check('Partial recognition is reported in the viewport',await page.locator('#frame-recognition-notice').textContent()==='Partial');
    const readMesh=id=>page.evaluate(async id=>{const g=await frameEngine.readGeometry(id);return {vertices:Array.from(g.vertices),indices:Array.from(g.indices)};},id);
    for(const [name,genus] of [['featuretype',9],['fixed_top',7],['octagonal_pocket',1],['cycloidal',null]]){
      const opened=await call('scene.open',{url:'tests/scenes/ply/'+name+'.ply'}),mesh=opened.objects.find(n=>n.type==='mesh');
      const raw=await readMesh(mesh.hash),before=await call('diagnostics.mesh',{id:mesh.hash,geometry:true});
      if(genus===null){await call('scene.select',{ids:[mesh.hash]});await call('transform.set',{channel:'position',axis:0,value:15});}
      const placement=await page.evaluate(h=>frameEngine.packLocalFrame(h),mesh.hash);
      const start=performance.now();await page.evaluate(id=>{FrameGeometry.toPatch(node(id)).catch(()=>{});},mesh.id);
      await page.waitForFunction(id=>node(id)?.type!=='mesh',mesh.id,{timeout:14000});
      const scene=await call('scene.inspect'),ms=performance.now()-start,patch=scene.objects.find(n=>n.type==='spline_patch'),remainder=scene.objects.find(n=>n.type==='mesh'),root=scene.objects.find(n=>n.id===mesh.id);
      const entry={name,ms,inputTriangles:before.triangles,patchCells:patch?.spline?.cells,sources:patch?.sources.length,retainedTriangles:remainder?.mesh?.triangles||0};
      timings.push(entry);check(name+' menu conversion yields an editable surface within budget',patch&&!patch.buildError&&patch.mesh.triangles>0&&entry.patchCells>0&&ms<14000,entry);
      const after=await call('diagnostics.mesh',{id:patch.hash,geometry:true}),parts=[await readMesh(patch.hash)];let volume=after.signedVolume;
      if(genus!==null){
        const cage=await call('spline.inspect',{id:patch.hash,cells:true});
        check(name+' preserves the holes in one closed patch',!remainder&&cage.report.diagnostics.genus===genus&&cage.data.version===2&&!cage.data.sourceCells,cage.report.diagnostics.genus);
        const circle=(axis,h,center,r,epsilon)=>{
          const s=circularSpans(cage.data,axis,h,center,r,epsilon);
          return s.closed&&s.count===4&&Math.abs(s.degrees-360)<.01&&s.error<=epsilon+r*.00028;
        };
        if(name==='fixed_top'){
          check('The main bore and both sides of its chamfer each consist of four circular arcs',[[0,50],[9.603125,50],[10,50.396875]].every(([h,r])=>circle(1,h,[0,0],r,.002)));
          const bolts=[[44.66003,34.26886],[7.34768,-55.81117],[-52.0077,21.5423]];
          check('Both rims of all six small bolt holes are round',bolts.every(c=>[c,c.map(x=>-x)].every(center=>[0,10].every(h=>circle(1,h,center,2.01929,.0025)))));
          const tooth=circularSpans(cage.data,1,0,[-14.7915,55.2026],3.175,.001);
          check('A scallop retains over 240 degrees of its own radius on three cubic spans',tooth.count===3&&tooth.degrees>240&&tooth.error<.0015,tooth);
          const saved=await call('scene.export',{includeData:true});await call('scene.open',{name:'round-rims.hash',base64:saved.base64});
          const restored=await call('diagnostics.mesh',{id:patch.hash,geometry:true});
          check('The bore tessellation is identical after HASH reload',restored.positionsSHA256===after.positionsSHA256&&restored.indicesSHA256===after.indicesSHA256);
          const source=scene.objects.find(n=>n.parent===patch.hash&&n.type==='spline');await call('scene.update',{id:source.hash,params:{'angle approximation':3}});
          const finer=await call('spline.inspect',{id:source.hash}),evaluated=await call('diagnostics.mesh',{id:patch.hash,geometry:true});
          check('Changing the source approximation resamples the recognized arcs',evaluated.triangles>after.triangles&&Object.values(finer.data.segments).every(s=>s.approximation?.angle===3));
        }else if(name==='octagonal_pocket'){
          check('The original 36-sided through bore has two four-arc rims', [0,.015875].every(h=>circle(2,h,[.2032,.0254],.01905,2e-7)));
          const fillet=circularSpans(cage.data,2,.00635,[.0466779,.0254],.003175,2e-7);
          check('The tangent pocket fillet is a single 60-degree circular arc',fillet.count===1&&Math.abs(fillet.degrees-60)<.01&&fillet.error<4e-7,fillet);
        }
      }else{
        check('Cycloidal rebuilds more than 90 percent of the source triangles',patch.sources.length>=69&&entry.retainedTriangles<=4152&&entry.retainedTriangles<.10*entry.inputTriangles,entry);
        check('Cycloidal splits independent cages and the polygon remainder under the original placement',root.type==='group'&&root.name===mesh.name&&patch.parent===root.hash&&remainder?.parent===root.hash&&JSON.stringify(await page.evaluate(h=>frameEngine.packLocalFrame(h),root.hash))===JSON.stringify(placement),entry);
        const raceId=await page.evaluate(id=>children(id).find(s=>Object.values(s.splineData?.vertices||{}).some(([x,y,z])=>Math.hypot(x-1.401887,y-.609443,z-1.164362)<.00003))?.nativeHash,patch.id);
        const race=raceId&&(await call('spline.inspect',{id:raceId})).data,shoulders=[[1.136584,.203983],[1.164362,.220009],[1.192140,.203983]];
        const groove=race&&shoulders.map(([h,r])=>circularSpans(race,2,h,[1.181878,.609443],r,.00002));
        const meridians=race&&Object.values(race.segments).filter(e=>Math.abs(race.vertices[e.a][2]-race.vertices[e.b][2])>.01&&Math.hypot(...e.ha)>0&&Math.hypot(...e.hb)>0);
        check('An irregularly meshed bearing groove retains both shoulders and its curved meridians',groove?.every(s=>s.closed&&s.count===4&&s.error<.00009)&&meridians.length===8,groove);
        const d=await call('diagnostics.mesh',{id:remainder.hash,geometry:true}),rest=await readMesh(remainder.hash);volume+=d.signedVolume;parts.push(rest);
        function triangle(mesh,i){return mesh.indices.slice(i,i+3).flatMap(v=>mesh.vertices.slice(v*3,v*3+3)).join(',');}
        let j=0;for(let i=0;i<raw.indices.length&&j<rest.indices.length;i+=3)if(triangle(raw,i)===triangle(rest,j))j+=3;
        check('Every residual triangle keeps its original coordinates, winding and source order',j===rest.indices.length&&j>0&&j<raw.indices.length,d.triangles);
        await call('edit.history',{action:'undo'});const undo=await call('diagnostics.mesh',{id:mesh.hash,geometry:true});
        check('One Undo restores the original cycloidal polygon buffers and placement',undo.positionsSHA256===before.positionsSHA256&&undo.indicesSHA256===before.indicesSHA256&&JSON.stringify(await page.evaluate(h=>frameEngine.packLocalFrame(h),mesh.hash))===JSON.stringify(placement));
        await call('edit.history',{action:'redo'});const saved=await call('scene.export',{includeData:true});await call('scene.open',{name:'partial.hash',base64:saved.base64});
        for(const [owner,obtained] of [[remainder,d],[patch,after]]){const loaded=await call('diagnostics.mesh',{id:owner.hash,geometry:true});check('Cycloidal '+owner.type+' keeps exact GPU geometry after Redo and HASH',loaded.positionsSHA256===obtained.positionsSHA256&&loaded.indicesSHA256===obtained.indicesSHA256);}
      }
      const deviation=surfaceDeviation([raw],parts),volumeError=Math.abs(volume/before.signedVolume-1);
      Object.assign(entry,{deviation,volumeError});
      check(name+' rebuilt and original surfaces agree in both directions',Math.max(deviation.forward,deviation.reverse)<deviation.diagonal*.001&&volumeError<.003,entry);
    }
    return {pass:true,checks,timings};
  }catch(error){return {pass:false,error:error.stack,checks,timings};}
}
  return {camMesh, surfaceRecognitionChecks};
})();
export {camMesh, surfaceRecognitionChecks};

// Procedural trees
export async function proceduralTreesChecks(pool) {
  return (async () => {
    const {launch, ready} = pool;
    const _logs = [], console = createCapturedConsole(_logs);
    const source=await readFile(new URL('../index.html',import.meta.url),'utf8');
const {loadActualBrowserFrameWasmCore}=await import('./wasm-browser-core.mjs');
const wasmCore=await loadActualBrowserFrameWasmCore();
const plants=new Function('globalThis',extractStatement(source,'const FramePlants=')+'\nreturn FramePlants;')({frameWasm:wasmCore});
const classify=(vertices,indices,creaseCos)=>wasmCore.polygonKernel({op:'creaseNormals',vertices,indices,creaseCos});
function* foliageCards(raw){
  for(let i=raw.ranges[0].count*3;i<raw.indices.length;){
    const root=raw.indices[i];let last=root,end=i;
    do{last=Math.max(last,...raw.indices.subarray(end,end+3));end+=3;}
    while(end<raw.indices.length&&raw.indices[end]<=last);
    yield {root,last,triangles:(end-i)/3};i=end;
  }
}
function geometry(type,overrides={}){
  const p=plants.settings({...plants.fields,...plants.presets[type],type,...overrides});
  const raw=plants.makePlant(p),wood=raw.ranges[0].count,verts=raw.vertices;
  assert.ok(verts.every(Number.isFinite)&&raw.uv.every(Number.isFinite));
  assert.equal(raw.uv.length,raw.indices.length*2);
  const y=verts.filter((_,i)=>i%3===1);
  assert.ok(Math.abs(Math.min(...y))<0.0001&&Math.abs(Math.max(...y)-p.height*10*p.growth)<0.02);
  const stemIndices=raw.indices.subarray(0,wood*3),stemVerts=wood?Math.max(...stemIndices)+1:0;
  if(wood){
    const smooth=classify(verts.subarray(0,stemVerts*3),stemIndices,Math.cos(44*Math.PI/180));
    if(!Object.keys(overrides).length)assert.equal(smooth.positions.length,stemVerts*3,'Default presets have smooth woody sleeves');
    const edgeCount=new Map();
    for(let i=0;i<stemIndices.length;i+=3)for(let k=0;k<3;k++){
      const a=stemIndices[i+k],b=stemIndices[i+(k+1)%3],key=Math.min(a,b)+':'+Math.max(a,b);
      edgeCount.set(key,(edgeCount.get(key)||0)+1);
    }
    const grounded=[...edgeCount].filter(([key,count])=>count===1&&key.split(':').every(id=>verts[id*3+1]===0));
    assert.ok(grounded.length>=6*p.trunks,'Each trunk starts with an open planar ring at zero');
  }
  const grid=['grass','tall-grass','daisy','poppy','lavender','iris'].includes(type);
  let upward=0,sideways=0,sky=0,bent=0,total=0;
  for(let i=wood*3;i<raw.indices.length;i+=3){
    const [a,b,c]=raw.indices.subarray(i,i+3).map(v=>v*3);
    const x=verts[b]-verts[a],y=verts[b+1]-verts[a+1],z=verts[b+2]-verts[a+2];
    const u=verts[c]-verts[a],v=verts[c+1]-verts[a+1],w=verts[c+2]-verts[a+2];
    const ny=z*u-x*w,mag=Math.hypot(y*w-z*v,ny,x*v-y*u);
    assert.ok(mag>0);
    if(ny/mag>Math.cos(Math.PI/4))upward++;
    if(ny/mag>=0&&ny/mag<.45)sideways++;
    if(ny>0)sky++;
    total++;
  }
  let cards=0;
  for(const {root,last,triangles} of grid?[]:foliageCards(raw)){
    const spans=(last-root+1)/2;
    assert.ok([2,4,6].includes(spans));
    assert.equal(triangles,2*spans-2);
    if(type==='fern'&&p.growth===100)assert.equal(spans,6,'A mature frond has five bends');
    if(type==='shrub'||type==='fern')assert.equal(verts[root*3+1],0,'Every shoot starts in the soil');
    const point=id=>Array.from(verts.subarray(3*id,3*id+3)),centers=[point(root)];
    for(let j=root+1;j<last;j+=2)centers.push(point(j).map((x,k)=>(x+verts[(j+1)*3+k])/2));
    centers.push(point(last));
    const distance=(a,b)=>Math.hypot(...a.map((x,k)=>x-b[k]));
    const arc=centers.slice(1).reduce((s,p,i)=>s+distance(p,centers[i]),0);
    if(arc>1.002*distance(centers[0],centers.at(-1)))bent++;
    if(type==='palm'||type==='fern'&&p.growth===100){
      const tangents=centers.slice(1).map((p,i)=>p.map((x,k)=>(x-centers[i][k])/distance(p,centers[i])));
      const angles=tangents.slice(1).map((t,i)=>Math.acos(t.reduce((s,x,k)=>s+x*tangents[i][k],0))*180/Math.PI);
      if(type==='palm')assert.ok(Math.max(...angles)-Math.min(...angles)<.15,'Palm joints turn uniformly: '+angles);
      else assert.ok(angles.every(a=>a>9&&a<19)&&Math.max(...angles)-Math.min(...angles)<5,'Smooth rachis from base to tip: '+angles);
    }
    cards++;
  }
  if(wood&&type!=='palm'&&p.habit===0&&total){
    assert.ok(sky/total>.8&&upward/total>.20&&sideways/total>.07,'Deciduous sprays cover elevated and oblique views');
    assert.ok(bent>cards*.67,'Most deciduous cards have a curved spine');
  }
  if((wood&&type!=='palm'||type==='shrub')&&!Object.keys(overrides).length&&cards){
    assert.equal(bent,cards,type+' foliage cards are all arched');
  }
  if(type==='spruce'&&!Object.keys(overrides).length){
    for(const {root,last} of foliageCards(raw)){
      const spans=(last-root+1)/2,a=(root+spans-1)*3,b=(root+spans)*3;
      const sx=verts[b]-verts[a],sy=verts[b+1]-verts[a+1],sz=verts[b+2]-verts[a+2];
      const sinRoll=Math.abs(sy)/Math.hypot(sx,sy,sz);
      assert.ok(sinRoll<Math.sin(24*Math.PI/180),'Spruce branch roll stays bounded: '+(Math.asin(Math.min(1,sinRoll))*180/Math.PI).toFixed(1)+' deg');
    }
  }
  if(type==='pine'&&!Object.keys(overrides).length){
    const diameter=2*Math.hypot(verts[0],verts[2]);
    assert.ok(Math.abs(diameter-600)<25,'Mature basal diameter in mm: '+diameter);
    const x=verts.filter((_,i)=>i%3===0),width=(Math.max(...x)-Math.min(...x))/Math.max(...y);
    assert.ok(width>.6&&width<.89,'Compact mature pine width to height: '+width);
  }
  if(grid){
    assert.equal(raw.triangleCount,4*Math.ceil((type==='grass'?16:9)*p.density/100),'Density sets the crossed clump count');
    const ground=new Set();
    for(let i=0;i<verts.length;i+=12)ground.add(verts.slice(i,i+6).join(','));
    assert.equal(ground.size,raw.triangleCount/2);
  }
  if(plants.isGround(type))assert.equal(wood,0);
  return {triangles:raw.triangleCount,upward:total?Math.round(100*upward/total):0};
}
for(const type of Object.keys(plants.presets)){
  console.log(type,geometry(type));
  for(const options of [{seed:0,trunks:8,crookedness:100},{seed:99999,growth:1},{spread:0,'conifer shape':51},{spread:100,height:100}])geometry(type,options);
}

function groundAnchors(raw,type){
  const v=raw.vertices;
  if(type==='fern'||type==='shrub')return [...foliageCards(raw)].flatMap(({root})=>[v[root*3],v[root*3+2]]);
  const roots=[];
  for(let i=0;i<v.length;i+=12)roots.push(v[i],v[i+2],v[i+3],v[i+5]);
  return roots;
}
for(const type of Object.keys(plants.presets).filter(plants.isGround)){
  const p=plants.settings({...plants.fields,...plants.presets[type],type}),adult=plants.makePlant(p);
  const anchors=groundAnchors(adult,type);
  for(const growth of [1,12,40,75]){
    const raw=plants.makePlant({...p,growth});
    assert.deepEqual(groundAnchors(raw,type),anchors,type+' grows from the same roots');
    if(type==='grass'||type==='tall-grass')for(let i=0;i<raw.vertices.length;i++){
      const expected=i%3===1?adult.vertices[i]*growth/100:adult.vertices[i];
      assert.ok(Math.abs(raw.vertices[i]-expected)<.0001,'Grass elongates only in Y');
    }
  }
}
const spruce=plants.settings({...plants.fields,...plants.presets.spruce,type:'spruce'});
for(const growth of [1,5,15,35]){
  const sapling=plants.makePlant({...spruce,growth}),v=sapling.vertices,x=v.filter((_,i)=>i%3===0);
  const height=spruce.height*10*growth,roots=[...foliageCards(sapling)].map(c=>v[c.root*3+1]/height);
  assert.ok(Math.max(...x)-Math.min(...x)>.30*height,'A young spruce has lateral growth');
  assert.ok([.22,.55,.85].every(at=>roots.some(y=>Math.abs(y-at)<.18)),'Needle sprays along the growing leader');
}

const session=await launch({headless:true}),page=session.page,errors=[];
const call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
const inspect=()=>call('scene.inspect');
const object=async id=>(await inspect()).objects.find(n=>n.hash===id);
const digest=id=>call('diagnostics.mesh',{id,geometry:true});
const appearance=id=>call('diagnostics.appearance',{id,corners:[0,1,2],faces:[0]});
const saved=()=>call('scene.export',{includeData:true});
async function mergePart(name,data){
  const route='**/'+name;
  await page.route(route,r=>r.fulfill({body:Buffer.from(data.base64,'base64'),contentType:'application/octet-stream'}));
  try{return await call('scene.merge',{url:name});}finally{await page.unroute(route);}
}
const mapStats=uid=>page.evaluate(async uid=>{
  const asset=frameMaterialState().assets.find(a=>a.uid===uid),image=await createImageBitmap(new Blob([asset.bytes]));
  const canvas=new OffscreenCanvas(image.width,image.height),ctx=canvas.getContext('2d');ctx.drawImage(image,0,0);image.close();
  const rgba=ctx.getImageData(0,0,canvas.width,canvas.height).data,count=rgba.length/4;
  let sum=0,squares=0,covered=0;
  for(let i=0;i<rgba.length;i+=4){
    const l=.299*rgba[i]+.587*rgba[i+1]+.114*rgba[i+2];sum+=l;squares+=l*l;
    if(rgba[i+3]>=.24*255)covered++;
  }
  return {mean:sum/count,contrast:Math.sqrt(squares/count-(sum/count)**2),coverage:covered/count};
},uid);
const leaf=n=>n.tags.find(t=>t.kind==='material'&&t.libraryIndex===1);
function assertMaps(a,n){
  const m=a.materials.find(m=>m.uid===leaf(n).materialUID);
  assert.ok(m.colorAsset&&!m.normalAsset,'Foliage uses one linked color and coverage image');
  assert.equal(m.opacityAsset,m.colorAsset);assert.equal(m.alphaMode,2);
  assert.equal(m.sss,100);assert.equal('translucency' in m,false);
  return m;
}
try{
  page.on('pageerror',e=>errors.push(e.message));
  page.on('console',e=>{if(e.type()==='error')errors.push(e.text());});
  await ready(page);
  await page.evaluate(()=>{frameEngine.renderer.device.addEventListener('uncapturederror',e=>console.error(e.error.message));});
  const stockRequests=[];page.on('request',r=>{if(r.url().includes('/models/'))stockRequests.push(r.url());});
  await page.getByRole('button',{name:'Add Tree',exact:true}).click();
  let state=await inspect(),tree=state.objects.find(n=>n.type==='tree'),id=tree.hash;
  assert.equal(tree.params.detail,'procedural');assert.equal(tree.name,'Oak');
  const original=assertMaps(state,tree),sun=await appearance(id),summerMesh=await digest(id);
  const barkSlot=tree.tags.find(t=>t.libraryIndex===0),barkMaterial=state.materials.find(m=>m.uid===barkSlot.materialUID);
  const bark=await mapStats(barkMaterial.colorAsset);
  assert.ok(bark.mean>73&&bark.mean<79&&bark.contrast>6&&bark.contrast<10,'Subtle bark grain at the original brightness: '+JSON.stringify(bark));
  assert.equal(sun.uv.corners,tree.mesh.triangles*3);assert.equal(tree.tags.filter(t=>t.kind==='uv').length,1);
  assert.equal(sun.materials[1].triangles,plants.makePlant(plants.settings(tree.params)).ranges[1].count);
  const presets=await page.locator('#attrContent .plant-presets').evaluateAll(rows=>rows.map(row=>[...row.children].map(button=>[button.offsetWidth,button.offsetHeight])));
  assert.deepEqual(presets,Array.from({length:2},()=>Array.from({length:8},()=>[32,32])));
  assert.deepEqual(await page.locator('#attrContent .plant-presets').evaluateAll(rows=>rows.map(row=>new Set([...row.children].map(button=>button.offsetTop)).size)),[1,1]);
  const fields=await page.locator('#attrContent input[data-field]').evaluateAll(inputs=>inputs.map(input=>input.dataset.field));
  assert.deepEqual(fields,['seed','day of year','growth','leaf density','crease angle']);
  await page.locator('#attrContent [data-field="type"][data-value="bush"]').click();
  tree=await object(id);assert.equal(tree.name,'Large Bush');assert.equal(tree.params.trunks,plants.presets.bush.trunks);assert.equal(tree.params.height,plants.presets.bush.height);
  await call('edit.history',{action:'undo'});tree=await object(id);assert.equal(tree.params.type,'oak');
  assert.equal((await digest(id)).positionsSHA256,summerMesh.positionsSHA256);
  const copy=(await call('scene.duplicate',{ids:[id]})).objects[0];
  assert.equal(copy.tags.filter(t=>t.kind==='uv').length,1);assert.notEqual(copy.tags.find(t=>t.kind==='uv').uid,tree.tags.find(t=>t.kind==='uv').uid);
  assert.equal(assertMaps(await inspect(),copy).uid,original.uid);
  const twin=await call('scene.update',{id:copy.hash,params:{seed:812,branching:88,crookedness:69,height:6300}});
  assert.equal(leaf(twin).materialUID,original.uid);assert.notEqual((await digest(twin.hash)).positionsSHA256,summerMesh.positionsSHA256);
  await page.evaluate(id=>{const mesh=frameEngine.scene.meshes.find(m=>m.hashId===id);window.treePositions=mesh.positions;window.treeVersion=mesh.version;},id);
  tree=await call('scene.update',{id,params:{'day of year':16}});state=await inspect();
  const winter=assertMaps(state,tree);assert.notEqual(winter.colorAsset,original.colorAsset);
  assert.ok(await page.evaluate(uid=>frameEngine.renderer.materialState.layers.has(uid),winter.colorAsset),'Seasonal binding is published with its GPU layer ready');
  assert.equal(leaf(await object(twin.hash)).materialUID,original.uid);
  assert.equal((await digest(id)).positionsSHA256,summerMesh.positionsSHA256);assert.equal((await appearance(id)).uv.sha256,sun.uv.sha256);
  assert.ok(await page.evaluate(id=>{const m=frameEngine.scene.meshes.find(m=>m.hashId===id);return m.positions===window.treePositions&&m.version===window.treeVersion;},id));
  const coverage=await page.evaluate(async ids=>Promise.all(ids.map(async uid=>{
    const a=window.frameMaterialState().assets.find(a=>a.uid===uid);
    const img=await createImageBitmap(new Blob([a.bytes])),canvas=new OffscreenCanvas(img.width,img.height),ctx=canvas.getContext('2d');
    if(img.width!==384||img.height!==384)throw Error('Expected a single foliage image');
    ctx.drawImage(img,0,0);img.close();const rgba=ctx.getImageData(0,0,canvas.width,canvas.height).data;
    let pixels=0;for(let i=3;i<rgba.length;i+=4)if(rgba[i]>96)pixels++;return pixels;
  })),[original.colorAsset,winter.colorAsset]);
  assert.ok(coverage[1]<0.45*coverage[0],JSON.stringify(coverage));
  await assert.rejects(call('scene.update',{id,params:{trunks:0}}));
  assert.equal((await object(id)).params.trunks,1);
  const grove=await call('scene.update',{id,params:{trunks:9}});
  assert.equal(grove.params.trunks,9);
  assert.notEqual((await digest(id)).positionsSHA256,summerMesh.positionsSHA256);
  await call('edit.history',{action:'undo'});
  assert.equal((await object(id)).params.trunks,1);
  assert.equal((await digest(id)).positionsSHA256,summerMesh.positionsSHA256);
  const compact=await saved(),stored=await page.evaluate(async({id,data})=>{
    const file=new Blob([Uint8Array.from(atob(data),v=>v.charCodeAt(0))]),records=await FrameHash.index(file);
    const get=async field=>{const row=records.get(FrameHash.address(id,field));return row?FrameHash.read(file,row):null;};
    return {geometry:!!records.get(FrameHash.address(id,'positions')),tags:await get('tags'),library:(await get('parameters')).library};
  },{id,data:compact.base64});
  assert.equal(stored.geometry,false);assert.equal(stored.tags?.length||0,0);assert.equal(stored.library.slots.length,2);
  await call('scene.open',{name:'trees.hash',base64:compact.base64});tree=await object(id);
  assert.equal(tree.params['day of year'],16);assert.equal(assertMaps(await inspect(),tree).uid,winter.uid);assert.equal((await appearance(id)).uv.sha256,sun.uv.sha256);
  const partial=await call('scene.export',{ids:[id],includeData:true});
  const merged=await mergePart('tree-part.hash',partial);
  const mergedTree=(await inspect()).objects.find(n=>n.hash!==id&&n.hash!==twin.hash&&n.type==='tree');
  assert.ok(merged&&mergedTree);assert.equal(leaf(mergedTree).materialUID,winter.uid);
  assert.equal((await appearance(mergedTree.hash)).uv.sha256,sun.uv.sha256);
  await call('scene.update',{id,params:{growth:0}});assert.equal((await object(id)).mesh,null);
  const dormant=await call('scene.export',{ids:[id],includeData:true});
  await mergePart('dormant.hash',dormant);
  tree=await call('scene.update',{id,params:{type:'spruce',height:8300,growth:100}});assert.equal(tree.params.height,8300);
  assert.equal(tree.params['conifer shape'],100);assert.equal(tree.params['day of year'],16);
  const built=await digest(id),mapped=await appearance(id);
  assert.equal(stockRequests.length,0,'Procedural geometry and textures are local');
  const editable=await call('scene.convert',{id});assert.equal(editable.type,'mesh');assert.ok(editable.tags.every(t=>!t.librarySlot));
  const baked=await saved();await call('scene.open',{name:'editable-tree.hash',base64:baked.base64});
  assert.equal((await digest(id)).positionsSHA256,built.positionsSHA256);assert.equal((await appearance(id)).uv.sha256,mapped.uv.sha256);
  const glb=Buffer.from((await call('scene.export',{format:'glb',includeData:true})).base64,'base64');
  const document=JSON.parse(glb.toString('utf8',20,20+glb.readUInt32LE(12)));
  assert.ok(document.materials.some(m=>m.alphaMode==='MASK'&&m.doubleSided&&m.pbrMetallicRoughness.baseColorTexture));
  assert.ok(document.materials.some(m=>m.name==='Bark'&&m.normalTexture));
  assert.ok(document.meshes.some(m=>m.primitives.some(p=>p.attributes.TEXCOORD_0!==undefined)));
  const animated=twin.hash;
  for(const [frame,value] of [[0,1],[10,4]])await call('animation.key',{id:animated,path:'param:trunks',frame,value});
  await call('animation.seek',{frame:5});const mid=await object(animated);assert.ok(Number.isInteger(mid.params.trunks)&&mid.params.trunks>1&&mid.params.trunks<4);
  await call('animation.seek',{frame:10});assert.equal((await object(animated)).params.trunks,4);
  for(const [frame,value] of [[0,2],[10,1]])await call('animation.key',{id:animated,path:'param:type',frame,value});
  await call('animation.seek',{frame:0});await call('animation.seek',{frame:10});let keyed=await object(animated);
  assert.equal(keyed.params.type,'spruce');assert.equal(keyed.params.height,plants.presets.spruce.height);assert.equal(keyed.params.trunks,4);
  const custom=leaf(keyed).materialUID;
  const normalImage=await page.evaluate(()=>textureFiles.find(name=>!name.includes('/')));
  await call('material.texture',{material:custom,slot:'normal',url:'textures/'+normalImage});
  keyed=await call('scene.update',{id:animated,params:{'day of year':136}});
  assert.equal(leaf(keyed).materialUID,custom);assert.ok((await inspect()).materials.find(m=>m.uid===custom).normalAsset);
  const still=await call('scene.create',{type:'tree',params:{growth:0}});
  assert.equal((await call('scene.convert',{id:still.hash})).type,'mesh');
  const fern=await call('scene.create',{type:'tree',params:{type:'fern'}});
  assert.equal(fern.mesh.triangles,10*Math.ceil(14*fern.params['leaf density']/100));
  assert.deepEqual(fern.tags.filter(t=>t.kind==='material').map(t=>t.libraryIndex),[1]);
  const fernStats=await mapStats(assertMaps(await inspect(),fern).colorAsset);
  assert.ok(fernStats.coverage>.36&&fernStats.coverage<.49,'Broad pinnules with open gaps: '+fernStats.coverage);
  for(const type of ['shrub','fern','grass','tall-grass','daisy','poppy','lavender','iris']){
    let p=plants.settings({...plants.fields,...plants.presets[type],type}),sparse=plants.makePlant({...p,density:20}),dense=plants.makePlant(p);
    assert.equal(dense.ranges[0].count,0);
    assert.ok(dense.triangleCount>sparse.triangleCount);
    assert.equal(plants.makePlant({...p,density:0}).triangleCount,0);
  }
  const shrub=await call('scene.update',{id:fern.hash,params:{type:'shrub'}});
  assert.deepEqual(shrub.tags.filter(t=>t.kind==='material').map(t=>t.libraryIndex),[1]);
  const grass=await call('scene.update',{id:fern.hash,params:{type:'tall-grass',growth:18}});
  const horizontal=()=>page.evaluate(async id=>Array.from((await frameEngine.readGeometry(id)).vertices).filter((_,i)=>i%3!==1),grass.hash);
  const tuft=await horizontal(),youngGrass=await appearance(grass.hash),grassAsset=assertMaps(await inspect(),grass).colorAsset;
  await call('scene.update',{id:grass.hash,params:{growth:95}});
  assert.deepEqual(await horizontal(),tuft,'Established grass blades keep their ground footprint');
  assert.notEqual((await appearance(grass.hash)).uv.sha256,youngGrass.uv.sha256,'Later tall grass develops seed heads');
  assert.equal(assertMaps(await inspect(),await object(grass.hash)).colorAsset,grassAsset);
  await call('edit.history',{action:'undo'});
  assert.equal((await appearance(grass.hash)).uv.sha256,youngGrass.uv.sha256);
  const flower=await call('scene.update',{id:fern.hash,params:{type:'poppy',growth:18}});
  const young=await appearance(flower.hash),flowerAsset=assertMaps(await inspect(),flower).colorAsset;
  const start=performance.now();
  const grown=await call('scene.update',{id:flower.hash,params:{growth:100}});
  assert.ok(performance.now()-start<500,'Completed flower Growth update under 500 ms');
  assert.equal(assertMaps(await inspect(),grown).colorAsset,flowerAsset);
  assert.notEqual((await appearance(grown.hash)).uv.sha256,young.uv.sha256,'Rosettes and open flowers select different atlas regions');
  assert.equal((await call('scene.update',{id:grown.hash,params:{'leaf density':0}})).mesh,null);
  await call('edit.history',{action:'undo'});
  assert.equal((await object(grown.hash)).mesh.triangles,grown.mesh.triangles);
  await call('scene.new');
  const pair=[];
  for(let i=0;i<2;i++)pair.push(await call('scene.create',{type:'tree',params:{type:'palm'}}));
  await page.locator('#tabTextures').click();
  const urls=await page.evaluate(()=>[...new Set(frameMaterialState().assets.map(a=>a.url))]);
  const shelf=()=>page.locator('#texGrid .tex-card').evaluateAll(cards=>cards.map(c=>c.dataset.texture));
  assert.equal(urls.length,3);
  await call('scene.delete',{ids:[pair[0].hash]});
  const shared=await shelf();assert.ok(urls.every(url=>shared.includes(url)));
  await call('scene.delete',{ids:[pair[1].hash]});
  const cleared=await shelf();assert.ok(urls.every(url=>!cleared.includes(url)));
  assert.equal(cleared.filter(url=>url.startsWith('textures/')).length,32);
  await call('edit.history',{action:'undo'});
  const restored=await shelf();assert.ok(urls.every(url=>restored.includes(url)));
  await call('edit.history',{action:'redo'});
  const redone=await shelf();assert.ok(urls.every(url=>!redone.includes(url)));
  assert.deepEqual(errors,[]);
  console.log('Native Tree toolbar, presets, undo, shared foliage images, seasons, compact HASH and editable geometry passed.');
}finally{await session.close();}
    return finalizeCapturedScript("proceduralTrees", _logs);
  })();
}

// Hardware catalogue
export async function hardwareCatalogueChecks(page){
  const checks=[],timings=[],check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));};
  const call=(name,args={})=>page.evaluate(([name,args])=>frameAI.call(name,args),[name,args]);
  const measure=async(name,budget,fn)=>{const start=performance.now(),value=await fn(),ms=performance.now()-start;timings.push({name,ms,budget});check(name+' latency',ms<budget,{ms,budget});return value;};
  try{
    const reference=JSON.parse(await readFile(new URL('./hardware-length-reference.json',import.meta.url),'utf8'));
    const dimensions=JSON.parse(await readFile(new URL('./hardware-reference.json',import.meta.url),'utf8'));
    const audited=await measure('Independent commercial catalogue coverage',1500,()=>page.evaluate(reference=>{
      const K=FrameSpline.K(),rows=[];
      for(const [family,f] of Object.entries(reference.families))for(const [size,row] of Object.entries(f.rows)){
        const actual=K.catalogue('bolt',{type:f.label,size,length:20});
        if(JSON.stringify(actual.lengths)!==JSON.stringify(row.lengths))throw Error(family+' '+size+' omits or invents catalogue lengths');
        if(!row.lengths.every((v,i)=>Number.isFinite(v)&&v>0&&(!i||v>row.lengths[i-1])))throw Error('Invalid source length order');
        for(const length of row.lengths){
          if(!row.previousLengths.includes(length)&&!row.catalogue[String(length)]&&!row.supplierCatalogue?.[String(length)])throw Error('Missing source for '+family+' '+size+'x'+length);
          const options=K.catalogue('bolt',{type:f.label,size,length}),data=frameWasm.splinePrimitive('bolt',{type:f.label,size,length,'angle approximation':20},true).data,valid=K.validateSpline(data);
          const y=Object.values(data.vertices).map(p=>p[1]),height=Math.max(...y)-Math.min(...y),expected=length+(['DIN965','DIN7991','DIN7982','Confirmat'].includes(family)?0:options.dimensions.h);
          if(options.length!==length||!valid.ok||Math.abs(height-expected)>1e-7)throw Error('Invalid generated length '+family+' '+size+'x'+length);
        }
        rows.push({family,type:f.label,size,min:row.lengths[0],max:row.lengths.at(-1),count:row.lengths.length});
      }
      return rows;
    },reference));
    check('Every documented diameter and all 1472 offered lengths are audited',audited.length===72&&audited.reduce((sum,row)=>sum+row.count,0)===1472,audited);
    const connector=await page.evaluate(()=>{
      const K=FrameSpline.K(),params={type:'Confirmat',size:'D7',length:40};
      const points=Object.values(frameWasm.splinePrimitive('bolt',params,true).data.vertices);
      const count=(r,y)=>points.filter(([x,h,z])=>Math.abs(h-y)<1e-6&&Math.abs(Math.hypot(x,z)-r)<1e-6).length;
      return {end:count(2.25,-40),guide:count(2.25,-37),neck:count(3.5,-1.6),head:count(5,0),cap:count(1.5,-7),hex:count(4/Math.sqrt(3),-3)};
    });
    check('Confirmat D7 x 40 has a blunt guide, a flush mounting plane, SW4 and a cap bore',
      ['end','guide','neck','head','cap'].every(k=>connector[k]===4)&&connector.hex===6,connector);
    const wood=await page.evaluate(()=>{
      const K=FrameSpline.K(),params={type:'Wood TX flange',size:'D6',length:30};
      const {dimensions}=K.catalogue('bolt',params);
      const points=Object.values(frameWasm.splinePrimitive('bolt',params,true).data.vertices);
      const ring=points.filter(([x,y,z])=>Math.abs(y-3.8)<1e-6&&Math.hypot(x,z)<3);
      const atRadius=r=>ring.filter(([x,,z])=>Math.abs(Math.hypot(x,z)-r)<1e-6).length;
      return {dimensions,peaks:atRadius(2.8),roots:atRadius(2.8*.72),tip:Math.min(...points.map(p=>p[1]))};
    });
    check('D6 x 30 has six TX30 lobes and a 15 mm bearing head',wood.peaks===6&&wood.roots===6&&wood.dimensions.head===15&&Math.abs(wood.tip+30)<1e-6,wood);
    const example=await call('scene.catalogue',{type:'bolt',params:{type:'DIN 912',size:'M6',length:60}});
    check('DIN 912 M6 x 60 has independent nominal dimensions',example.length===60&&example.dimensions.head===10&&example.dimensions.h===6&&example.dimensions.drive===5&&example.dimensions.pitch===1,example);
    const m2x30=await call('scene.catalogue',{type:'bolt',params:{type:'DIN 912',size:'M2',length:30}});
    check('DIN 912 M2 x 30 is listed with nominal M2 dimensions',m2x30.length===30&&m2x30.lengths.includes(30)&&!m2x30.lengths.includes(40)&&m2x30.dimensions.head===3.8&&m2x30.dimensions.h===2&&m2x30.dimensions.drive===1.5&&m2x30.dimensions.pitch===0.4,m2x30);
    const w9021m2=await call('scene.catalogue',{type:'washer',params:{type:'DIN 9021',size:'M2'}});
    check('DIN 9021 M2 wide washer has nominal 2.2 x 7 x 0.8 dimensions',w9021m2.size==='M2'&&w9021m2.sizes[0]==='M2'&&w9021m2.dimensions.id===2.2&&w9021m2.dimensions.od===7&&w9021m2.dimensions.t===0.8,w9021m2);
    await call('render.stop');await call('scene.new');
    for(const row of audited){
      const ref=dimensions.families[row.type],d=ref.rows.find(r=>r[0]===Number(row.size.replace(/^(?:M|ST|D)/,''))),h=d[ref.columns.indexOf('h')];
      for(const length of [row.min,row.max]){
        const n=await measure(row.type+' '+row.size+' x '+length+' completed surface',1800,()=>call('scene.create',{type:'bolt',params:{type:row.type,size:row.size,length,'angle approximation':20}}));
        const expected=length+(['DIN965','DIN7991','DIN7982','Confirmat'].includes(row.family)?0:h),height=n.bounds.max[1]-n.bounds.min[1];
        check(row.type+' '+row.size+' x '+length+' native surface and mounting pivot',!n.buildError&&n.mesh?.triangles>0&&Math.abs(height-expected)<.02&&n.pivot.slice(9).every(v=>Math.abs(v)<1e-8),{height,expected,triangles:n.mesh?.triangles,error:n.buildError,pivot:n.pivot});
        await call('scene.delete',{ids:[n.hash]});
      }
    }
    let n=await call('scene.create',{type:'bolt',params:{type:'DIN 912',size:'M6',length:55}});
    await page.locator('#tabAttributes').click();
    await measure('Native Attributes chooses M6 x 60',1800,async()=>{await page.locator('#attrContent [data-field="length"][data-cycle]').press('ArrowUp');await call('scene.inspect');});
    let state=await call('scene.inspect');
    check('Native length control reaches 60 mm',state.objects[0].params.length===60&&await page.locator('#attrContent [data-field="length"]').innerText()==='60 mm',state.objects[0].params);
    await call('edit.history',{action:'undo'});check('Length choice is one Undo',(await call('scene.inspect')).objects[0].params.length===55);
    await call('edit.history',{action:'redo'});check('Length Redo restores 60 mm',(await call('scene.inspect')).objects[0].params.length===60);
    const saved=await call('scene.export',{includeData:true});await call('scene.open',{name:'hardware-catalogue.hash',base64:saved.base64});
    check('M6 x 60 survives HASH and keeps the native generated surface',(await call('scene.inspect')).objects[0].params.length===60);
    const before=await call('scene.inspect');
    for(const params of [{type:'Confirmat',size:'M7',length:40},{type:'Confirmat',size:'D7',length:41},{type:'Wood TX flange',size:'D6',length:25},{type:'Wood TX flange',size:'M6',length:30},{type:'DIN 912',size:'M2',length:40},{type:'DIN 912',size:'M6',length:60.5},{type:'DIN 7982 C-H',size:'M6',length:20}]){
      let rejected=false;try{await call('scene.create',{type:'bolt',params});}catch(e){rejected=/not listed in this hardware catalogue/.test(e.message);}
      check('Unlisted combination rejects atomically '+JSON.stringify(params),rejected&&(await call('scene.inspect')).objects.length===before.objects.length);
    }
    n=(await call('scene.inspect')).objects[0];await call('view.set',{single:true,index:0,mode:'object',focus:n.hash});
    const frames=await call('diagnostics.frame',{frames:8});check('Native hardware CPU/GPU frames stay within budget',frames.timestampQueries&&frames.frames.every(f=>f.cpuMs<50&&f.gpuMs<50),frames);timings.push({name:'M6 x 60 native frames',...frames});
    await call('scene.new');return {pass:true,checks,timings};
  }catch(e){return {pass:false,checks,timings,error:e.stack};}
}

// October24 library
export async function october24LibraryChecks(page){
const checks=[],timings=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),state=()=>call('scene.inspect'),near=(a,b,eps=1e-6)=>a.length===b.length&&a.every((v,i)=>Math.abs(v-b[i])<eps),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},measure=async(name,limit,fn)=>{const t=performance.now(),r=await fn(),ms=performance.now()-t;timings.push({name,ms,limit});check(name+' latency',ms<limit,{ms,limit});return r;},clear=async()=>{await page.keyboard.press('Escape');await call('render.stop');const s=await state();if(s.objects.length)await call('scene.delete',{ids:s.objects.filter(n=>!n.parent).map(n=>n.hash)});await call('view.set',{pivot:false,snap:false,quantize:false,mode:'object',index:2,single:true});};
try{
 const reference=JSON.parse(await readFile(new URL('./hardware-reference.json',import.meta.url),'utf8'));
 const audited=await measure('All hardware catalogue geometry',3000,()=>page.evaluate(reference=>{const K=FrameSpline.K();
function bounds(d){const min=[Infinity,Infinity,Infinity],max=min.map(()=>-Infinity);for(const id of Object.keys(d.segments)){const cp=K.segmentPoints(d,id);for(let k=0;k<3;k++){const [a,b,c,e]=cp.map(p=>p[k]),A=-a+3*b-3*c+e,B=2*(a-2*b+c),C=b-a,ts=[0,1];if(Math.abs(A)<1e-15){if(Math.abs(B)>1e-15)ts.push(-C/B);}else{const D=B*B-4*A*C;if(D>=0)ts.push((-B-Math.sqrt(D))/(2*A),(-B+Math.sqrt(D))/(2*A));}for(const t of ts)if(t>=0&&t<=1){const v=K.cubicPoint(cp,t)[k];min[k]=Math.min(min[k],v);max[k]=Math.max(max[k],v);}}}return {min,max,size:min.map((v,i)=>max[i]-v)};}
const checks=[],timings=[],near=(a,b)=>Math.abs(a-b)<=Math.max(1e-7,Math.abs(b)*.001),check=(name,pass,detail)=>{checks.push({name,pass,detail});};
for(const [family,f]of Object.entries(reference.families)){const sizes=[];for(const row of f.rows){const r=Object.fromEntries(f.columns.map((k,i)=>[k,row[i]])),size=family==='T-slot slide'?r.slot+'/M'+r.d:(family==='DIN 7982 C-H'?'ST':['Wood TX flange','Confirmat'].includes(family)?'D':'M')+r.d;sizes.push(size);const p={type:family,size,length:20,'angle approximation':20},options=K.catalogue(f.kind,p);check(family+' '+size+' catalogue',options.size===size&&Object.entries(r).every(([k,v])=>k==='d'&&f.kind==='washer'||options.dimensions[k]===v),{expected:r,actual:options.dimensions});for(const length of options.lengths||[undefined]){const started=performance.now(),d=frameWasm.splinePrimitive(f.kind,{...p,...length?{length}:{}},true).data,b=bounds(d),ms=performance.now()-started;let x,z,h;
 if(f.kind==='nut'){h=family==='rivet nut'?r.L+r.K:family==='rivet nut CSK'?r.L:r.h;if(family==='T-slot slide'){x=r.l;z=r.w;}else if(family.startsWith('rivet'))x=z=r.head;else if(family==='flange'){x=Math.max(2*r.s/Math.sqrt(3),r.flange);z=Math.max(r.s,r.flange);}else{x=2*r.s/Math.sqrt(3);z=r.s;}}
 else if(f.kind==='washer'){x=z=family==='DIN 127A'?r.id+2*r.b:r.od;if(family==='DIN 127A')x*=(1+Math.cos(8*Math.PI/180))/2;h=family==='DIN 127A'?r.h:family==='DIN 6797J'?r.e:r.t;}
 else{x=family==='DIN 933'?2*r.drive/Math.sqrt(3):r.head;z=family==='DIN 933'?r.drive:r.head;h=length+(['DIN 965 H','DIN 7991','DIN 7982 C-H','Confirmat'].includes(family)?0:r.h);}
 const valid=K.validateSpline(d);check(family+' '+size+(length?' x '+length:'')+' native dimensions',valid.ok&&[x,h,z].every((v,i)=>near(b.size[i],v))&&ms<100,{actual:b.size,expected:[x,h,z],ms,errors:valid.errors});timings.push({family,size,length,ms});}
 }const listed=K.catalogue(f.kind,{type:family,size:sizes[0]}).sizes;check(family+' complete source coverage',listed.length===sizes.length&&listed.every(s=>sizes.includes(s)),{listed,sizes});}

 return {pass:checks.every(c=>c.pass),checks,timings};},reference));checks.push(...audited.checks);if(!audited.pass)throw Error('Hardware dimension audit failed');
 await clear();const schema=await call('scene.catalogue',{type:'bolt',params:{type:'DIN 912',size:'M2',length:3}});check('Catalogue exposes commercially listed DIN 912 M2 lengths',schema.choices.size.includes('M2')&&[3,4,5,6,8,10,12,14,16,20,25,30].every(v=>schema.choices.length.includes(v))&&!schema.choices.length.includes(40)&&schema.dimensions.head===3.8,schema);
 for(const [type,params,expected]of [['nut',{type:'rivet nut',size:'M3'},[8,10,8]],['nut',{type:'rivet nut',size:'M4'},[9,10.5,9]],['nut',{type:'rivet nut',size:'M10'},[19,21.5,19]],['nut',{type:'rivet nut',size:'M12'},[23,27,23]],['nut',{type:'T-slot slide',size:'6/M3'},[10,4.1,10]],['nut',{type:'T-slot slide',size:'8/M6'},[14,6.3,15]],['washer',{type:'DIN 9021',size:'M2'},[7,0.8,7]],['bolt',{type:'DIN 912',size:'M2',length:3},[3.8,5,3.8]],['bolt',{type:'DIN 912',size:'M2',length:30},[3.8,32,3.8]],['bolt',{type:'DIN 6921',size:'M5',length:10},[11.8,15.4,11.8]]]){await clear();const n=await measure(type+' '+params.type+' '+params.size+' native surface',1800,()=>call('scene.create',{type,params})),size=n.bounds.max.map((v,i)=>v-n.bounds.min[i]);check('Native generated dimensions '+JSON.stringify(params),!n.buildError&&n.mesh?.triangles>0&&near(size,expected,.012),{size,expected,error:n.buildError});check('Hardware pivot is at its mounting plane '+JSON.stringify(params),near(n.pivot.slice(9),[0,0,0]),n.pivot);}
 const saved=await call('scene.export',{includeData:true});await call('scene.open',{name:'hardware.hash',base64:saved.base64});check('M5 flange bolt catalogue parameters survive HASH',(await state()).objects[0].params.size==='M5');
 await clear();const before=(await state()).objects.length;for(const [type,params]of [['nut',{type:'rivet nut CSK',size:'M24'}],['nut',{type:'T-slot slide',size:'M6'}],['washer',{type:'DIN 125',size:'M1'}],['bolt',{type:'DIN 912',size:'M2',length:40}],['bolt',{type:'DIN 7982 C-H',size:'M6'}]]){let rejected=false;try{await call('scene.create',{type,params});}catch(e){rejected=/INVALID_ARGUMENT|unavailable|not listed/.test(e.message);}check('Unavailable hardware rejects before mutation '+JSON.stringify(params),rejected&&(await state()).objects.length===before);}
 const helix=await call('scene.create',{type:'helix',params:{'start diameter':24,'end diameter':40,pitch:12,turns:2.5}}),data=await call('spline.inspect',{id:helix.hash}),first=data.data.vertices[Object.values(data.data.segments)[0].a];check('Helix pivot uses zero authored origin',near(helix.pivot.slice(9),[0,0,0]),{pivot:helix.pivot,first});await call('scene.select',{ids:[helix.hash]});await call('transform.set',{channel:'rotation',axis:2,value:25});check('Helix authored origin survives transform',near((await state()).objects[0].pivot.slice(9),[0,0,0]));
 await clear();const text=await call('scene.create',{type:'text',params:{text:'H'}});check('Text pivot uses zero authored origin',near(text.pivot.slice(9),[0,0,0]),text.pivot);await call('scene.update',{id:text.hash,params:{text:'Hg\nH'}});const multiline=(await state()).objects[0];check('Text pivot stays zero across multiline parameter changes',near(multiline.pivot.slice(9),[0,0,0]),multiline.pivot);
 for(const type of ['car','tree','human']){await clear();const n=await measure(type+' library creation',2000,()=>call('scene.create',{type}));check(type+' pivot retains its authored ground origin',near(n.pivot.slice(9),[0,0,0]),n.pivot);}
 await clear();const car=await call('scene.create',{type:'car'});await page.locator('#tabAttributes').click();const field=page.locator('#attrContent [data-field="color preset"]'),label=page.locator('#attrContent .attr-row').filter({has:page.locator('[data-field="color preset"]')}).locator('.attr-lab');
 for(const [control,dx,dy]of [[field,18,0],[label,0,-18],[label,-12,12]]){const box=await control.boundingBox(),before=(await state()).objects.find(n=>n.hash===car.hash).params['color preset'];await measure('Completed diagonal choice scrub',1800,async()=>{await page.mouse.move(box.x+box.width/2,box.y+box.height/2);await page.mouse.down();await page.mouse.move(box.x+box.width/2+dx,box.y+box.height/2+dy,{steps:4});await page.mouse.up();await state();});const value=(await state()).objects.find(n=>n.hash===car.hash).params['color preset'];check('Field and label scrub enum using both mouse axes',value!==before,{before,value,dx,dy});await call('edit.history',{action:'undo'});check('Choice scrub is one Undo',(await state()).objects.find(n=>n.hash===car.hash).params['color preset']===before);await call('edit.history',{action:'redo'});}
 await clear();return {pass:true,checks,timings};
}catch(e){return {pass:false,checks,timings,error:e.stack};}finally{await page.keyboard.up('Alt');await page.mouse.up();}}

// October24 stock
async function checkStockHeading(page,call,check,node,file){
  // Symmetric vertex pairs on the front/rear lamps or the eyes/back of the head.
  const landmarks={
    car:[318,616,239,539],
    woman:[15,11,99,75],
    man:[30,24,74,86]
  };
  const ids=landmarks[node.type==='car'?'car':node.params.type];
  const {vertices}=await call('mesh.inspect',{id:node.hash,vertices:ids});
  function midpoint(a,b){return a.position.map((v,i)=>(v+b.position[i])/2);}
  const front=midpoint(vertices[0],vertices[1]),rear=midpoint(vertices[2],vertices[3]);
  const identity=[1,0,0,0,1,0,0,0,1,0,0,0];
  check(file+' faces local +X from its ground pivot',
    front[0]>rear[0]&&Math.abs(front[2]-rear[2])<0.1&&
    identity.every((v,i)=>node.matrix[i]===v&&node.pivot[i]===v),
    {front,rear,matrix:node.matrix,pivot:node.pivot});
  await call('view.set',{index:1,single:true,coordinates:'world',focus:node.hash});
  const project=point=>call('view.project',{id:node.hash,point});
  const nose=await project(front),tail=await project(rear);
  check(file+' faces right in Top view',nose.screen[0]>tail.screen[0]&&Math.abs(nose.screen[1]-tail.screen[1])<0.1,{nose,tail});
  const angles=()=>page.locator('#rx, #ry, #rz').evaluateAll(fields=>fields.map(el=>parseFloat(el.value)));
  const world=await angles();
  await call('view.set',{coordinates:'object'});
  const local=await angles();
  check(file+' starts at zero rotation in World and Object coordinates',
    [world,local].every(values=>values.length===3&&values.every(value=>value===0)),{world,local});
}
async function checkHatchbackPaint(page,call,check,car,materials,reference){
  const body=materials.find(m=>m.name==='Paint'),seams=materials.find(m=>m.name==='Seams');
  const hsl=m=>[m.h,m.s,m.l],near=(a,b)=>a.length===b.length&&a.every((v,i)=>Math.abs(v-b[i])<1e-9);
  const finishes=reference.materials,lookup=(rows,uid)=>rows.find(m=>m.uid===uid);
  const catalogue=await call('scene.catalogue',{type:'car'});
  check('New stock Car uses the supplied blue hatchback finish',car.params['color preset']==='blue'&&catalogue.params['color preset']==='blue'&&finishes.every(ref=>{
    const m=materials.find(m=>m.name===ref.name);
    return m&&['h','s','l','rough','metal','opac','emm'].every(k=>m[k]===ref[k]);
  }),{params:car.params,materials});
  const masks=await call('diagnostics.appearance',{id:car.hash,faces:finishes.map(m=>m.sampleFace)});
  const base=masks.materials.find(m=>m.material===body.uid),overlays=masks.materials.filter(m=>m!==base);
  check('The body paint supplies the whole-object and wire colour',base.triangles===car.mesh.triangles&&
    car.tags.some(t=>t.librarySlot&&t.materialUID===body.uid&&!t.mask),base);
  check('All ten materials cover their authored polygons',finishes.length===10&&masks.materials.length===finishes.length&&finishes.every((ref,i)=>{
    const effective=masks.materials.findLast(m=>m.samples[i].selected);
    const count=effective===base?base.triangles-overlays.reduce((sum,m)=>sum+m.triangles,0):effective?.triangles;
    return effective&&lookup(materials,effective.material)?.name===ref.name&&count===ref.triangles;
  }),masks);
  const samples=[502,513,524,541,1044,1055,1066,1083,413,417,955,959];
  const rims=await call('diagnostics.appearance',{id:car.hash,faces:samples}),trim=materials.find(m=>m.name==='Trim');
  check('Both headlamp and tail lamp rims share the door seams and all four handles share the trim',
    samples.every((_,i)=>rims.materials.findLast(m=>m.samples[i].selected)?.material===(i<8?seams:trim).uid),rims);
  await page.locator('#tabAttributes').click();
  const field=page.locator('#attrContent [data-field="color preset"]');
  await field.focus();await field.press('ArrowUp');
  let state=await call('scene.inspect');
  check('The Attributes colour control tints body and seams silver',state.objects.find(n=>n.hash===car.hash).params['color preset']==='silver'&&near(hsl(lookup(state.materials,body.uid)),[0,0,50])&&near(hsl(lookup(state.materials,seams.uid)),[0,0,42.5]));
  await call('edit.history',{action:'undo'});
  const otherMaterials=rows=>rows.filter(m=>m.uid!==body.uid&&m.uid!==seams.uid);
  const others=JSON.stringify(otherMaterials(materials)),seen=new Set();
  for(const preset of catalogue.choices['color preset']){
    await call('scene.update',{id:car.hash,params:{'color preset':preset}});
    state=await call('scene.inspect');
    const painted=lookup(state.materials,body.uid),trim=lookup(state.materials,seams.uid);
    check('Hatchback '+preset+' coordinates the paint colours and preserves other finishes',
      near(hsl(trim),[painted.h,painted.s,painted.l*seams.l/body.l])&&JSON.stringify(otherMaterials(state.materials))===others&&
      painted.rough===body.rough&&trim.rough===seams.rough&&(preset!=='blue'||near(hsl(painted),hsl(body))),
      {body:hsl(painted),seams:hsl(trim)});
    seen.add(JSON.stringify(hsl(painted)));
  }
  check('All ten car presets give distinct paint colours',seen.size===10&&catalogue.choices['color preset'].length===10,[...seen]);
  await call('scene.update',{id:car.hash,params:{'color preset':'blue'}});
}
async function checkCopyPaint(call,check,operation,sourceId,copyId){
  function finish(state,id){
    const n=state.objects.find(o=>o.hash===id),slots=n.tags.filter(t=>t.librarySlot).map(t=>state.materials.find(m=>m.uid===t.materialUID));
    return {preset:n.params['color preset'],body:slots.find(m=>m.name==='Paint'),seams:slots.find(m=>m.name==='Seams')};
  }
  const before=await call('scene.inspect'),source=finish(before,sourceId),copy=finish(before,copyId);
  const independent=state=>{
    const current=finish(state,copyId);
    return JSON.stringify(finish(state,sourceId))===JSON.stringify(source)&&current.preset==='green'&&
      current.body.h===82&&current.body.s===100&&current.body.l===22&&current.body.rough===copy.body.rough&&
      current.seams.h===82&&current.seams.s===100&&Math.abs(current.seams.l-18.7)<1e-8;
  };
  await call('scene.update',{id:copyId,params:{'color preset':'green'}});
  check(operation+' can paint its copy independently',independent(await call('scene.inspect')));
  if(operation==='duplicate'){
    await call('edit.history',{action:'undo'});
    const undone=await call('scene.inspect');
    check('Paint Undo restores the original material links on a duplicate',
      JSON.stringify(finish(undone,copyId))===JSON.stringify(copy)&&JSON.stringify(finish(undone,sourceId))===JSON.stringify(source));
    await call('edit.history',{action:'redo'});
    check('Paint Redo restores independent finishes',independent(await call('scene.inspect')));
  }
  const saved=await call('scene.export',{includeData:true});
  await call('scene.open',{name:'painted-copies.hash',base64:saved.base64});
  check(operation+' preserves both paint choices after reopening',independent(await call('scene.inspect')));
}
async function october24StockChecks(page){const checks=[],timings=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),state=()=>call('scene.inspect'),check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));},measure=async(name,limit,fn)=>{const at=performance.now(),r=await fn(),ms=performance.now()-at;timings.push({name,ms,limit});check(name+' latency',ms<limit,{ms,limit});return r;};try{
 let s=await state();if(s.objects.length)await call('scene.delete',{ids:s.objects.filter(n=>!n.parent).map(n=>n.hash)});const empty=await call('scene.export',{includeData:true}),manifest=JSON.parse(await readFile(new URL('./stock-models-reference.json',import.meta.url),'utf8')),requests=[];page.on('request',r=>{if(r.url().includes('/models/'))requests.push(r.url());});
 for(const entry of manifest.entries){await call('scene.open',{name:'empty.hash',base64:empty.base64});let type,params={},file=entry.filename;if(file.startsWith('car'))type='car';else{type='human';params={type:file.includes('female')?'woman':'man',pose:file.includes('sitting')?'sit':file.includes('walking')?'walk':'stand'};}const n=await measure(file+' library load',2000,()=>call('scene.create',{type,params})),geometry=await call('diagnostics.mesh',{id:n.hash,geometry:true});check(file+' exact converted geometry',geometry.positionsSHA256===entry.positionsSHA256&&geometry.indicesSHA256===entry.indicesSHA256&&!n.buildError,{geometry,reference:entry});check(file+' native material slots',n.tags.filter(t=>t.librarySlot).length===entry.materials.length-Number(entry.materials[0]?.name==='Default'),{tags:n.tags,materials:entry.materials});
 if(type==='car'||type==='human')await checkStockHeading(page,call,check,n,file);
 const saved=await measure(file+' compact HASH save',1200,()=>call('scene.export',{includeData:true})),contents=await page.evaluate(async ({base64,id})=>{const file=new Blob([Uint8Array.from(atob(base64),c=>c.charCodeAt(0))]),map=await FrameHash.index(file);return {size:file.size,positions:map.has(FrameHash.address(id,'positions')),indices:map.has(FrameHash.address(id,'indices')),records:map.size};},{base64:saved.base64,id:n.hash});check(file+' saves references without derived polygon buffers',!contents.positions&&!contents.indices&&contents.size<10000,contents);await measure(file+' compact HASH open',2000,()=>call('scene.open',{name:'library.hash',base64:saved.base64}));const round=await call('diagnostics.mesh',{id:n.hash,geometry:true}),opened=(await state()).objects.find(o=>o.hash===n.hash);check(file+' compact roundtrip restores geometry parameters and slots',round.positionsSHA256===geometry.positionsSHA256&&round.indicesSHA256===geometry.indicesSHA256&&opened.type===type&&JSON.stringify(opened.params)===JSON.stringify(n.params)&&opened.tags.filter(t=>t.librarySlot).every((t,i)=>t.materialUID===n.tags.filter(t=>t.librarySlot)[i].materialUID),{before:n,after:opened});}
 for(const type of ['square','circle','polyhedron','text','helix','gear','pulley','cube','cylinder','tube','sphere','capsule','nut','washer','bolt']){await call('scene.open',{name:'empty.hash',base64:empty.base64});const n=await call('scene.create',{type}),saved=await call('scene.export',{includeData:true}),content=await page.evaluate(async ({base64,id})=>{const f=new Blob([Uint8Array.from(atob(base64),c=>c.charCodeAt(0))]),m=await FrameHash.index(f);return {bytes:f.size,positions:m.has(FrameHash.address(id,'positions')),indices:m.has(FrameHash.address(id,'indices')),shape:m.has(FrameHash.address(id,'spline'))};},{base64:saved.base64,id:n.hash});check(type+' saves only parametric authoring',content.bytes<10000&&!content.positions&&!content.indices&&content.shape,content);}
 check('Built-in models load only native HASH assets',requests.length>0&&requests.every(u=>u.endsWith('.hash')),requests);
 await call('scene.open',{name:'empty.hash',base64:empty.base64});await page.locator('#tabObjects').click();await page.getByRole('button',{name:'Add Car',exact:true}).click();const car=(await state()).objects.find(n=>n.type==='car'),before=await call('diagnostics.mesh',{id:car.hash,geometry:true}),names=(await state()).materials;const paint=names.find(m=>/paint/i.test(m.name));await checkHatchbackPaint(page,call,check,car,names,manifest.entries.find(e=>e.filename==='car.hash'));await page.locator('#tabMaterials').click();await page.locator('[data-material="'+names.findIndex(m=>m.uid===paint.uid)+'"] canvas').click();await page.locator('#tabMaterialMgr').click();for(const [id,value]of [['inpRough','12'],['inpH','130']]){await page.locator('#'+id).fill(value);await page.locator('#'+id).press('Enter');}await state();const saved=await call('scene.export',{includeData:true});await call('scene.open',{name:'custom-car.hash',base64:saved.base64});const reopenedMaterials=(await state()).materials;check('Compact library roundtrip preserves edited stock materials',reopenedMaterials.length===names.length-Number(names[0]?.name==='Default')&&reopenedMaterials.find(m=>m.uid===paint.uid)?.rough===12&&reopenedMaterials.find(m=>m.uid===paint.uid)?.h===130);
 const requestCount=requests.length;await measure('Car paint preset update reuses geometry',1000,()=>call('scene.update',{id:car.hash,params:{'color preset':'gold'}}));const painted=await call('diagnostics.mesh',{id:car.hash,geometry:true});check('Paint change performs no model fetch and preserves geometry',requests.length===requestCount&&painted.positionsSHA256===before.positionsSHA256&&painted.indicesSHA256===before.indicesSHA256,{requestCount,after:requests.length});await call('edit.history',{action:'undo'});check('Paint Undo restores the edited material',(await state()).materials.find(m=>m.uid===paint.uid)?.h===130);
 const converted=await call('scene.convert',{id:car.hash}),editableSaved=await call('scene.export',{includeData:true}),editableRecords=await page.evaluate(async ({base64,id})=>{const f=new Blob([Uint8Array.from(atob(base64),c=>c.charCodeAt(0))]),m=await FrameHash.index(f);return m.has(FrameHash.address(id,'positions'))&&m.has(FrameHash.address(id,'indices'));},{base64:editableSaved.base64,id:car.hash});check('Make Editable saves its independent canonical polygon data',converted.type==='mesh'&&editableRecords&&converted.pivot.slice(9).every(v=>Math.abs(v)<1e-8));await call('edit.history',{action:'undo'});const undoneCar=await state();check('Library Make Editable Undo preserves materials and type',undoneCar.objects.find(n=>n.hash===car.hash)?.type==='car'&&undoneCar.materials.length===reopenedMaterials.length&&reopenedMaterials.every((m,i)=>undoneCar.materials[i]?.uid===m.uid));
 for(const operation of ['duplicate','paste','merge']){let added;if(operation==='duplicate')added=(await measure('Compact library duplicate',2000,()=>call('scene.duplicate',{ids:[car.hash]}))).objects[0];else if(operation==='paste'){await call('scene.select',{ids:[car.hash]});await call('edit.copy');added=(await measure('Compact library clipboard Paste',2000,()=>call('edit.paste'))).objects[0];}else{const saved=await call('scene.export',{includeData:true});await page.route('**/stock-roundtrip.hash',route=>route.fulfill({status:200,body:Buffer.from(saved.base64,'base64')}));try{added=(await measure('Compact library HASH Merge',2000,()=>call('scene.merge',{url:'stock-roundtrip.hash'}))).objects[0];}finally{await page.unroute('**/stock-roundtrip.hash');}}const s=await state(),owners=s.objects.filter(n=>n.type==='car'),tags=owners.flatMap(n=>n.tags.filter(t=>t.librarySlot).map(t=>t.uid));check(operation+' gives each stock owner independent material slot identities',owners.length===2&&tags.length===2*car.tags.filter(t=>t.librarySlot).length&&tags.length===new Set(tags).size&&added.type==='car',{owners,tags});const saved=await call('scene.export',{includeData:true});await call('scene.open',{name:'copies.hash',base64:saved.base64});const round=await state();check(operation+' compact roundtrip preserves both owners and custom paint',round.objects.filter(n=>n.type==='car').length===2&&round.objects.filter(n=>n.type==='car').every(n=>n.tags.filter(t=>t.librarySlot).length===car.tags.filter(t=>t.librarySlot).length)&&round.materials.filter(m=>/paint/i.test(m.name)).every(m=>m.h===130&&m.rough===12),round);await checkCopyPaint(call,check,operation,car.hash,added.hash);await call('scene.delete',{ids:[added.hash]});}
 const source=await call('scene.export',{includeData:true}),beforeInvalid=await state();
 const badSlot=await page.evaluate(async({base64,id})=>{const H=FrameHash,file=new Blob([Uint8Array.from(atob(base64),c=>c.charCodeAt(0))]),chunks=[];for(const [key,row]of await H.index(file)){let value=await H.read(file,row);if(key===H.address(id,'parameters')){const a=value;a.library.slots[0].uid='invalid';value=a;}chunks.push((await H.pack({id:key,type:row.type,value})).blob);}const bytes=new Uint8Array(await new Blob(chunks).arrayBuffer());return btoa(String.fromCharCode(...bytes));},{base64:source.base64,id:car.hash});
 let slotRejected=false;try{await call('scene.open',{name:'invalid-stock.hash',base64:badSlot});}catch(e){slotRejected=/Invalid library slots/.test(e.message);}
 const afterSlot=await state();check('Invalid stock slot identity rejects before mutation',slotRejected&&JSON.stringify(afterSlot.objects)===JSON.stringify(beforeInvalid.objects)&&JSON.stringify(afterSlot.materials)===JSON.stringify(beforeInvalid.materials));
 const badMat=await page.evaluate(async({base64,id})=>{const H=FrameHash,file=new Blob([Uint8Array.from(atob(base64),c=>c.charCodeAt(0))]),chunks=[];for(const [key,row]of await H.index(file)){let value=await H.read(file,row);if(key===H.address(id,'parameters')){const a=value;a.library.slots[0].materialUID='f'.repeat(32);value=a;}chunks.push((await H.pack({id:key,type:row.type,value})).blob);}const bytes=new Uint8Array(await new Blob(chunks).arrayBuffer());return btoa(String.fromCharCode(...bytes));},{base64:source.base64,id:car.hash});
 await call('scene.open',{name:'unknown-stock-material.hash',base64:badMat});
 const reportBadMat=await call('diagnostics.import');check('Unknown stock material reference degrades best-effort without crashing',reportBadMat?.ignoredFeatures?.some(f=>f?.kind==='library'&&f?.reason==='missing-material'),reportBadMat);
 const oldHatchback=await page.evaluate(async ({base64,id})=>{
   const H=FrameHash,file=new Blob([Uint8Array.from(atob(base64),c=>c.charCodeAt(0))]),chunks=[];
   for(const [key,row] of await H.index(file)){
     const value=await H.read(file,row);
     if(key===H.address(id,'parameters'))value.library.asset='car-hatchback-1';
     chunks.push((await H.pack({id:key,type:row.type,value})).blob);
   }
   return btoa(String.fromCharCode(...new Uint8Array(await new Blob(chunks).arrayBuffer())));
 },{base64:source.base64,id:car.hash});
 for(const [name,base64] of [['original-hatchback.hash',oldHatchback],
   ['stock-sedan.hash',(await readFile(new URL('./scenes/stock-sedan.hash',import.meta.url))).toString('base64')]]){
   await call('scene.open',{name,base64});
   const degraded=await state();
   check(name+' degrades retired stock car asset best-effort without requesting retired files',degraded.objects.length>0&&!degraded.objects.some(n=>n.type==='car'),degraded.objects.map(n=>({name:n.name,type:n.type})));
 }
 check('Only the current Car file is requested',requests.filter(u=>u.includes('/models/car')).every(u=>u.endsWith('/car.hash')),requests);
 await call('scene.open',{name:'empty.hash',base64:empty.base64});return {pass:true,checks,timings};}catch(e){return {pass:false,checks,timings,error:e.stack};}}
export {october24StockChecks};

// Hand workflow
export async function handWorkflowChecks(page){
 const checks=[],timings=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]),state=()=>call('scene.inspect');
 const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));};
 const measure=async(name,budget,fn)=>{const start=performance.now(),result=await fn(),ms=performance.now()-start;timings.push({name,ms,budget});check(name+' latency',ms<budget,{ms,budget});return result;};
 const rejects=async(name,fn)=>{let rejected=false;try{await fn();}catch{rejected=true;}check(name,rejected);};
 const quad={vertices:[-80,-60,0,80,-60,0,80,60,0,-80,60,0],indices:[0,1,2,0,2,3]};
 try{
  await call('scene.new');const start=(await state()).view;check('Empty document camera follows levelled shared view',Math.abs(start.camera[0]+Math.PI/4)<1e-10&&Math.abs(start.camera[1]-Math.PI/6)<1e-10&&start.camera[2]===.4,start.camera);
  for(const storage of ['auto','texture'])for(const angle of [43,43.9,44.1,45,46]){
   await call('scene.new');const rad=angle*Math.PI/180,n=await call('mesh.create',{storage,vertices:[0,-30,0,0,30,0,-60,0,0,60*Math.cos(rad),0,60*Math.sin(rad)],indices:[0,1,2,1,0,3]});
   const crease=await page.evaluate(h=>frameEngine.scene.meshes.find(m=>m.hashId===h).edgeCounts[1],n.hash);check(storage+' native crease at '+angle+' degrees',crease===(angle>44?1:0),{crease,angle});
  }
  await call('scene.new');let n=await call('mesh.create',quad);const red=await call('material.create',{name:'Red',params:{h:0,s:80,l:50}}),blue=await call('material.create',{name:'Blue',params:{h:220,s:80,l:50}});
  await measure('Assign explicit face material',600,()=>call('material.assign',{id:n.hash,material:red.uid,faces:[0]}));
  await call('view.set',{index:2,single:true,shading:'solid',focus:n.hash,mode:'polygon'});await call('scene.select',{ids:[n.hash],mode:'polygon'});
  const blank=(await call('view.project',{id:n.hash,point:[-40,20,0]})).screen;await page.locator('#tabAttributes').click();await measure('Pick polygon outside material selections',800,async()=>{await page.mouse.click(...blank);await state();});check('Unassigned polygon retains the current editor panel',await page.locator('#tabAttributes').getAttribute('aria-selected')==='true');
  await call('material.assign',{id:n.hash,material:blue.uid,faces:[1]});
  const p=(await call('view.project',{id:n.hash,point:[40,-20,0]})).screen;await measure('Pick polygon and resolve material mask',800,async()=>{await page.mouse.click(...p);await state();});check('Native polygon click opens its masked material',(await state()).materialEditor.material===red.uid,await state());
  check('Polygon click opens Material Editor',await page.locator('#tabMaterialMgr').evaluate(e=>e.classList.contains('active')||e.getAttribute('aria-selected')==='true'||document.querySelector('#matEditorContent').getClientRects().length>0));
  for(const mode of ['vertex','edge','polygon']){
   await call('scene.select',{ids:[n.hash],mode});await page.locator('#row-'+n.id+' [data-tag="1"]').click();await state();check(mode+' tag selects its material',(await state()).materialEditor.material===blue.uid);
   await measure(mode+' material context mode exit',800,async()=>{await page.locator({vertex:'#btnVertexMode',edge:'#btnEdgeMode',polygon:'#btnPolygonMode'}[mode]).click();await state();});check(mode+' exit retains chosen material',(await state()).selection.mode==='object'&&(await state()).materialEditor.material===blue.uid,await state());
  }
  const before=await call('diagnostics.appearance',{id:n.hash}),geometry=await call('diagnostics.mesh',{id:n.hash,geometry:true});
  const inspection=await measure('Inspect native IDs and topology',700,()=>call('mesh.inspect',{id:n.hash,topology:true}));check('Inspection exposes canonical vertex and face IDs',inspection.vertices.length===4&&inspection.faces[1].vertices.join(',')==='0,2,3'&&inspection.topology.boundary.length===4&&inspection.topology.creases.length===0,inspection);
  await rejects('Out of bounds inspection rejects',()=>call('mesh.inspect',{id:n.hash,vertices:[4]}));
  await rejects('Masked replacement requires material lineage',()=>call('mesh.replace',{id:n.hash,...quad}));
  await rejects('Float32 overflow rejects before publication',()=>call('mesh.replace',{id:n.hash,vertices:[1e100,0,0,10,0,0,0,10,0],indices:[0,1,2],sourceFaces:[0]}));
  await rejects('Invalid face lineage rejects before publication',()=>call('mesh.replace',{id:n.hash,...quad,sourceFaces:[0,2]}));
  const altered=[...quad.vertices];altered[0]-=20;const replaced=await measure('Replace same-count mesh and materials',1000,()=>call('mesh.replace',{id:n.hash,vertices:altered,indices:quad.indices,sourceFaces:[0,1]}));
  n=replaced.object;check('Same-count replacement changes actual positions',(await call('mesh.inspect',{id:n.hash,vertices:[0]})).vertices[0].position[0]===-100);
  check('Replacement preserves both source masks',(await call('diagnostics.appearance',{id:n.hash})).materials.map(m=>m.triangles).join(',')==='1,1');
  await call('edit.history',{action:'undo'});n=(await state()).objects[0];const undo=await call('diagnostics.mesh',{id:n.hash,geometry:true});check('One Undo restores exact positions and indices',undo.positionsSHA256===geometry.positionsSHA256&&undo.indicesSHA256===geometry.indicesSHA256);check('One Undo restores exact material masks',JSON.stringify(await call('diagnostics.appearance',{id:n.hash}))===JSON.stringify(before));
  await call('edit.history',{action:'redo'});n=(await state()).objects[0];check('Redo restores replacement',n.mesh.triangles===2&&(await call('mesh.inspect',{id:n.hash,vertices:[0]})).vertices[0].position[0]===-100);
  await measure('Select explicit native face IDs',600,()=>call('scene.select',{ids:[n.hash],mode:'polygon',components:[1]}));check('Explicit native face selection uses Polygon mode',(await state()).selection.mode==='polygon'&&(await state()).selection.counts.reduce((a,b)=>a+b,0)===1,await state());
  await rejects('Invalid explicit face selection rejects',()=>call('scene.select',{ids:[n.hash],mode:'polygon',components:[2]}));
  const focus=await measure('Focus current component selection',600,()=>call('view.set',{focusSelection:true}));check('Component focus retains selected face',focus.mode==='polygon'&&(await state()).selection.counts.reduce((a,b)=>a+b,0)===1);
  const frames=await call('diagnostics.frame',{frames:8});timings.push({name:'Changed crease shader CPU/GPU frames',frames:frames.frames,adapter:frames.adapter});check('Crease rendering supplies measured CPU and GPU frames',frames.frames.every(f=>f.cpuMs>=0&&f.gpuMs>=0),frames);
  const reference=JSON.parse(await readFile(new URL('scenes/hand-bend-reference.json',import.meta.url),'utf8'));check('Authored bend study contains no failed probes',reference.failures.length===0);
  const dot=(a,b)=>a.reduce((sum,v,k)=>sum+v*b[k],0),cross=(a,b)=>[a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]];
  await measure('Validate eight-sided bend fixture corpus',20000,async()=>{for(const [i,pose]of reference.cases.entries()){
   await call('scene.new');const n=await call('mesh.create',{vertices:pose.vertices,indices:pose.indices,...i%2?{storage:'texture'}:{}}),result=await call('mesh.inspect',{id:n.hash,vertices:[],faces:[],topology:true});
   const normals=[];for(let f=0;f<pose.indices.length;f+=3){const P=pose.indices.slice(f,f+3).map(v=>pose.vertices.slice(v*3,v*3+3)),N=cross(P[1].map((v,k)=>v-P[0][k]),P[2].map((v,k)=>v-P[0][k])),length=Math.hypot(...N);normals.push(N.map(v=>v/length));}const edges=new Map();for(let f=0;f<pose.indices.length/3;f++)for(let k=0;k<3;k++){const a=pose.indices[f*3+k],b=pose.indices[f*3+(k+1)%3],key=[Math.min(a,b),Math.max(a,b)].join(':');if(!edges.has(key))edges.set(key,[]);edges.get(key).push(f);}const expected=[...edges.values()].filter(f=>f.length===2&&dot(normals[f[0]],normals[f[1]])<Math.cos(44*Math.PI/180)).length;check(pose.name+' CPU topology follows independent 44 degree oracle',result.topology.creases.length===expected&&result.topology.angle===44,{expected,actual:result.topology.creases.length});check(pose.name+' retains one open root and oriented surface',result.topology.boundary.length===8&&result.topology.nonmanifold.length===0&&result.topology.orientationWarnings===0&&result.topology.degenerate.length===0);
   let volume=0;for(let f=0;f<pose.closedIndices.length;f+=3){const P=pose.closedIndices.slice(f,f+3).map(v=>pose.vertices.slice(v*3,v*3+3));volume+=dot(P[0],cross(P[1],P[2]))/6;}
   check(pose.name+' conserves finger volume after Float32 publication',Math.abs(Math.abs(volume)/pose.referenceVolume-1)<2e-6,{volume,reference:pose.referenceVolume});
   const crease=await page.evaluate(h=>frameEngine.scene.meshes.find(m=>m.hashId===h).edgeCounts[1],n.hash);check(pose.name+' native GPU agrees with 44 degree angle oracle',crease===expected,{crease,expected});
  }});
 }catch(error){return {pass:false,checks,timings,error:error.message,debug:await state().catch(()=>null)};}
 return {pass:checks.every(c=>c.pass),checks,timings};
}

// Meltus8 rod
export async function meltus8RodChecks(pool) {
  return (async () => {
    const {launch, ready} = pool;
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    const session=await launch({headless:true}),{page}=session,checks=[],timings=[],errors=[];
const call=(name,args={})=>page.evaluate(([name,args])=>frameAI.call(name,args),[name,args]);
const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});assert.ok(pass,name+': '+JSON.stringify(detail));console.log('PASS '+name);};
const timed=async(name,fn,limit=1500)=>{const start=performance.now(),result=await fn(),ms=performance.now()-start;timings.push({name,ms,limit});check(name+' latency',ms<limit,{ms,limit});return result;};
const inspect=()=>call('scene.inspect'),project=async point=>(await call('view.project',{point})).screen;
const pick=async(id,point,name)=>{await call('scene.select',{ids:[]});const at=await project(point);await timed(name,async()=>{await page.mouse.click(...at);const s=await inspect();check(name,s.selection.objects.length===1&&s.selection.objects[0]===id,s.selection);});};
let report;
try{
 await ready(page);page.on('pageerror',e=>errors.push(e.stack));
 const adapter=await page.evaluate(()=>{const a=frameEngine.renderer.device.adapterInfo;return {vendor:a.vendor,description:a.description,isFallbackAdapter:a.isFallbackAdapter};});
 const expectedDpr=Number(process.env.FRAME_DPR||1),dpr=await page.evaluate(()=>devicePixelRatio);check('Native hardware WebGPU at DPR '+expectedDpr,adapter.isFallbackAdapter===false&&!/swiftshader|software|llvmpipe/i.test(JSON.stringify(adapter))&&dpr===expectedDpr,{...adapter,dpr});
 await page.evaluate(()=>{window.__rodGPU=[];frameEngine.renderer.device.addEventListener('uncapturederror',e=>__rodGPU.push(e.error.message));frameEngine.renderer.device.pushErrorScope('validation');});
 const fixture=await readFile(new URL('./scenes/meltus8-rod.hash',import.meta.url));
 const opened=await timed('Open supplied meltus8',()=>call('scene.open',{base64:fixture.toString('base64'),name:'meltus8.hash'}),5000);
 const nema=opened.objects.find(o=>o.name==='NEMA23'),rod=opened.objects.find(o=>o.name==='M10 Rod'),bolts=opened.objects.filter(o=>o.parent===nema.hash&&o.type==='instance'&&o.name.startsWith('M5 Bolt')),cage=opened.objects.find(o=>o.name==='pN23');
 check('Patch evaluates only its actual cage',nema.sources.length===1&&nema.sources[0]===cage.hash&&nema.mesh.triangles===1532,{sources:nema.sources,triangles:nema.mesh.triangles});
 check('HASH preserves authored hidden rod and group',!rod.visible&&!opened.objects.find(o=>o.hash===nema.parent).visible);
 // The saved file hides Old internals and the rod; expose them and hide the enclosing panels for direct surface clicks.
 for(const root of opened.objects.filter(o=>!o.parent))await call('scene.update',{id:root.hash,visible:root.hash===nema.parent});
 for(const copy of opened.objects.filter(o=>o.type==='instance'&&o.params.object===nema.hash))await call('scene.update',{id:copy.hash,visible:false});
 await call('view.set',{index:2,single:true,mode:'object',shading:'solid',focus:rod.hash,snap:false,quantize:false});
 await call('scene.select',{ids:[]});const hiddenAt=await project([52,1000,98]);await page.mouse.click(...hiddenAt);check('Hidden child leaves no parent-owned rod surface',!(await inspect()).selection.objects.length);
 await call('scene.update',{id:rod.hash,visible:true});
 await pick(rod.hash,[52,1000,98],'Native click selects rod');
 await call('scene.select',{ids:[]});await call('diagnostics.frame',{frames:2});
 const pixel=(await call('diagnostics.pixels',{points:[await project([52,1000,98])]})).colors[0];
 check('Rod renders its reddish material',pixel[0]>pixel[1]+6&&pixel[0]>pixel[2]+6,{pixel});
 for(const bolt of bolts){await call('view.set',{focus:bolt.hash});await pick(bolt.hash,[bolt.bounds.center[0]+2,bolt.bounds.center[1],bolt.bounds.max[2]],'Native click selects '+bolt.name);}
 const bindings=await page.evaluate(ids=>frameEngine.scene.meshes.filter(m=>ids.includes(m.hashId)).map(m=>({id:m.hashId,tags:m.materialTags})),[rod.hash,...bolts.map(b=>b.hash)]);
 const library=await page.evaluate(()=>frameMaterialState().library.map(m=>({name:m.name,uid:m.uid}))),black=library.find(m=>m.name==='Black').uid,red=library.find(m=>m.name==='Rod').uid;
 check('Child occurrences retain source material ahead of parent inheritance',bindings.length===4&&bindings.every(m=>m.tags.some(t=>t.materialUID===(m.id===rod.hash?red:black))),bindings);
 await call('material.assign',{id:bolts[0].hash,material:red});const override=await page.evaluate(h=>frameEngine.scene.meshes.find(m=>m.hashId===h).materialTags,bolts[0].hash);check('Explicit Instance material still overrides its source',override.length===1&&override[0].materialUID===red,override);await call('edit.history',{action:'undo'});
 await call('scene.select',{ids:[rod.hash]});await call('view.set',{index:2,focus:rod.hash});await call('diagnostics.frame',{frames:2});
 await page.evaluate(()=>{window.__rodBefore=frameEngine.scene.meshes.filter(m=>!m.replicaSource).map(m=>({m,hashId:m.hashId,positions:m.positions,indices:m.indices,fp:m.fastPatch||null,controlStamp:m.fastPatch?.controlStamp??null,fullPositions:m.fastPatch?.lods?.get(m.fastPatch.fullLod)?.positions??null,fullIndices:m.fastPatch?.lods?.get(m.fastPatch.fullLod)?.indices??null}));window.__rodBuilds=[];const install=frameEngine.installSplineSurface;frameEngine.installSplineSurface=function(n,...args){__rodBuilds.push(n.nativeHash);return install.call(this,n,...args);};});
 const before=(await inspect()).objects.find(o=>o.hash===rod.hash),at=await page.evaluate(()=>frameEngine.gizmoState.handles.find(h=>h.part==='move0').suggested),frames=[];
 await timed('Native rod drag and completed evaluation',async()=>{await page.mouse.move(...at);await page.mouse.down();for(let i=1;i<=8;i++){await page.mouse.move(at[0]+i*6,at[1]);frames.push(await call('diagnostics.frame',{frames:1}));}await page.mouse.up();await page.waitForFunction(()=>!frameEngine.transforming);await inspect();},2500);
 const moved=(await inspect()).objects.find(o=>o.hash===rod.hash),work=await page.evaluate(rodHash=>({builds:__rodBuilds,shared:__rodBefore.every(({m,hashId,positions,indices,fp,controlStamp,fullPositions,fullIndices})=>frameEngine.scene.meshes.includes(m)&&((!fp||hashId===rodHash)?(m.positions===positions&&m.indices===indices):(m.fastPatch===fp&&fp.controlStamp===controlStamp&&fp.lods.get(fp.fullLod)?.positions===fullPositions&&fp.lods.get(fp.fullLod)?.indices===fullIndices&&m.positions===fp.lods.get(fp.activeLod)?.positions&&m.indices===fp.lods.get(fp.activeLod)?.indices)))}),rod.hash);
 check('Rod drag changes only affine placement and reuses surface buffers',Math.abs(moved.worldMatrix[12]-before.worldMatrix[12])>1&&work.shared&&!work.builds.length,{work,before:before.worldMatrix.slice(12,15),after:moved.worldMatrix.slice(12,15)});
 check('Native drag CPU and GPU frames stay bounded',frames.every(s=>s.timestampQueries&&s.frames.every(f=>f.cpuMs<35&&f.gpuMs>0&&f.gpuMs<80)),frames);
 await call('edit.history',{action:'undo'});check('Undo restores rod placement',JSON.stringify((await inspect()).objects.find(o=>o.hash===rod.hash).matrix)===JSON.stringify(before.matrix));
 await call('edit.history',{action:'redo'});check('Redo restores moved rod',JSON.stringify((await inspect()).objects.find(o=>o.hash===rod.hash).matrix)===JSON.stringify(moved.matrix));
 const saved=await call('scene.export',{includeData:true}),restored=await timed('Reopen corrected hierarchy',()=>call('scene.open',{base64:saved.base64,name:'rod-roundtrip.hash'}),5000);
 check('HASH retains child material and placement',JSON.stringify(restored.objects.find(o=>o.hash===rod.hash).matrix)===JSON.stringify(moved.matrix)&&restored.objects.find(o=>o.hash===rod.hash).tags.some(t=>t.materialUID===red));
 await call('view.set',{index:2,single:true,mode:'object',shading:'solid',focus:rod.hash});await pick(rod.hash,moved.bounds.center,'Rod remains independently pickable after HASH');
 await call('scene.convert',{id:nema.hash});const converted=await inspect();check('Baking Patch preserves independent children',converted.objects.find(o=>o.hash===nema.hash).type==='mesh'&&[rod.hash,...bolts.map(b=>b.hash)].every(h=>converted.objects.find(o=>o.hash===h)?.parent===nema.hash)&&!converted.objects.some(o=>o.hash===cage.hash));
 const gpu=await page.evaluate(async()=>({validation:(await frameEngine.renderer.device.popErrorScope())?.message||null,uncaptured:__rodGPU}));check('No GPU or browser errors',!gpu.validation&&!gpu.uncaptured.length&&!errors.length,{gpu,errors});
 report={pass:true,checks,timings,frames,adapter,gpu,errors,fixtureSHA256:createHash('sha256').update(fixture).digest('hex')};
}catch(error){report={pass:false,checks,timings,errors,error:error.stack};console.error(error.stack);}
finally{await session.close();}
report.indexSHA256=createHash('sha256').update(await readFile(new URL('../index.html',import.meta.url))).digest('hex');await mkdir(new URL('./results/',import.meta.url),{recursive:true});await writeFile(new URL('./results/meltus8-rod.json',import.meta.url),JSON.stringify(report,null,2));console.log(JSON.stringify({pass:report.pass,checks:checks.length,timings,error:report.error}));process.exitCode=report.pass?0:1;
    return finalizeCapturedScript("meltus8Rod", _logs, _exitCode);
  })();
}

async function splineCursorZoomChecks(page) {
  const checks=[],call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
  const check=(name,pass,detail)=>{checks.push({name,pass,detail});assert.ok(pass,name);};
  try{
    await call('scene.new');
    const source=await call('scene.create',{type:'text',params:{text:'Frame '.repeat(40)}});
    await call('view.set',{index:0,single:true,mode:'object',shading:'solid',focus:source.hash});
    const probe=()=>page.evaluate(id=>{
      const display=frameEngine.splineDisplays.get(id),canvas=document.getElementById('frame-engine-canvas');
      const rect=canvas.getBoundingClientRect();
      for(const list of display.samples.values())for(const {position} of list){
        const p=frameEngine.projectSplinePoint(id,position,0);
        if(p[0]>rect.left+60&&p[0]<rect.right-60&&p[1]>rect.top+60&&p[1]<rect.bottom-60)
          return {p,position};
      }
    },source.hash);
    for(const button of ['wheel','right']){
      const {p,position}=await probe(),x=Math.round(p[0]),y=Math.round(p[1])+5;
      await page.mouse.move(x,y);
      await page.evaluate(()=>{delete document.getElementById('frame-engine-canvas').dataset.zoomAnchor;});
      if(button==='wheel')await page.mouse.wheel(0,-1);
      else{await page.mouse.down({button});await page.mouse.move(x+2,y);}
      await page.waitForFunction(()=>document.getElementById('frame-engine-canvas').dataset.zoomAnchor,undefined,{timeout:4000});
      if(button==='right')await page.mouse.up({button});
      const after=await page.evaluate(([id,position])=>{
        const d=document.getElementById('frame-engine-canvas').dataset;
        return {p:frameEngine.projectSplinePoint(id,position,0),anchor:JSON.parse(d.zoomAnchor),screen:JSON.parse(d.zoomScreen)};
      },[source.hash,position]);
      const move=Math.hypot(after.p[0]-p[0],after.p[1]-p[1]);
      check(button+' starts a continuous perspective zoom near a spline',move>0&&move<.3&&Math.hypot(after.anchor[0]-after.screen[0],after.anchor[1]-after.screen[1])<1e-4,{p,after,move});
    }
    return {pass:true,checks};
  }catch(error){return {pass:false,checks,error:error.stack};}
}
async function surfaceGridChecks(page){
  const checks=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]);
  const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});assert.ok(pass,name+' '+JSON.stringify(detail));};
  const inspect=id=>call('diagnostics.mesh',{id,geometry:true});
  try{
    await call('scene.new');
    await call('view.set',{index:2,single:true,mode:'object',pivot:false});
    const profile=await call('scene.create',{type:'spline'});
    await call('spline.replace',{id:profile.hash,data:await page.evaluate(()=>{
      const K=FrameSpline.K(),d=K.createSplineData(),q=K.addSplineSequence(d,true);
      const v=[[20,0,0],[30,0,0],[30,30,0],[20,30,0]].map(x=>K.addSplineVertex(d,x));
      for(let i=0;i<4;i++)K.addSplineSegment(d,q,v[i],v[(i+1)%4]);
      return d;
    })});
    const lathe=await call('scene.create',{type:'lathe',inputs:[profile.hash]}),id=lathe.hash;
    const initial=await inspect(id);
    await call('view.set',{pivot:true});
    await call('transform.set',{channel:'position',axis:0,value:10});
    const moved=await inspect(id);
    check('Lathe rotates around the translated local Y axis',initial.bounds.min[0]===-30&&moved.bounds.min[0]===-10&&moved.bounds.max[0]===30,moved.bounds);
    await call('transform.set',{channel:'rotation',axis:2,value:20});
    await call('view.set',{pivot:false});
    const tilted=await inspect(id);
    await call('spline.rebuild',{id});
    check('Tilted Lathe axis survives a cold reconstruction',tilted.bounds.min[1]<-10&&tilted.positionsSHA256===(await inspect(id)).positionsSHA256,tilted.bounds);
    await call('scene.new');
    const group=await call('scene.create',{type:'group'});
    await call('scene.create',{type:'circle',parent:group.hash});
    for(const type of ['lathe','sweep','extrude']){
      const instance=await call('scene.create',{type:'instance',params:{object:group.hash}});
      const owner=await call('scene.create',{type,inputs:[instance.hash]});
      const count=await page.evaluate(hash=>FrameSpline.generatorSources(nodes.find(n=>n.nativeHash===hash)).length,owner.hash);
      check(type+' ignores nested group profiles',count===0&&!owner.mesh,count);
    }
    await call('scene.new');
    const sphere=await call('scene.create',{type:'sphere'}),patch=await call('scene.convert',{id:sphere.hash});
    const source=(await call('scene.inspect')).objects.find(n=>n.type==='spline').hash;
    const data=(await call('spline.inspect',{id:source})).data;
    const key=Object.keys(data.vertices).find(k=>data.vertices[k][1]>45);
    await call('scene.select',{ids:[source],mode:'vertex',components:[key]});
    await page.evaluate(hash=>selectRow(nodes.find(n=>n.nativeHash===hash).id),source);
    await page.waitForFunction(()=>frameEngine.transformState?.position?.every(x=>Math.abs(x)<1e-6));
    const jumps=await page.evaluate(async id=>{
      const seen=[],listen=()=>{const p=frameEngine.transformState?.position;if(p?.some(x=>Math.abs(x)>1e-6))seen.push([...p]);};
      addEventListener('frame-engine-transform',listen);
      try{for(const angle of [4,15,1])await frameAI.call('scene.update',{id,params:{'angle approximation':angle}});}
      finally{removeEventListener('frame-engine-transform',listen);}
      return seen;
    },source);
    check('Browser selection keeps its pivot throughout approximation changes',!jumps.length,jumps);
    data.vertices[key][1]=131.21;
    await call('spline.replace',{id:source,data});
    await call('scene.update',{id:source,params:{'angle approximation':1}});
    const grid=async (mode,subdivision=9)=>{
      await call('scene.update',{id:patch.hash,params:{mode,subdivision,'auto lod':false}});
      return page.evaluate(async id=>{
        const {vertices:p,indices:ix}=await frameEngine.readGeometry(id);
        const m=frameEngine.scene.meshes.find(m=>m.hashId===id),fp=m.fastPatch,lod=fp.lods.get(fp.fullLod);
        let bad=0;
        for(let j=0;j<ix.length;j+=3){
          const a=3*ix[j],b=3*ix[j+1],c=3*ix[j+2];
          const volume=p[a]*(p[b+1]*p[c+2]-p[b+2]*p[c+1])+p[a+1]*(p[b+2]*p[c]-p[b]*p[c+2])+p[a+2]*(p[b]*p[c+1]-p[b+1]*p[c]);
          if(!(volume>0))bad++;
        }
        const edges=Array.from(lod.edgeSubdivs),faces=ix.length/3;
        if(faces>10000)return {bad,faces,edges};
        const first=fp.cageVertIds.length,end=first+edges.reduce((s,n)=>s+n-1,0);
        const adjacent=new Map(),dot=(a,b)=>a[0]*b[0]+a[1]*b[1]+a[2]*b[2];
        let maxTurn=0,highest=-Infinity;
        for(let i=first;i<end;i++)highest=Math.max(highest,p[3*i+1]);
        for(let j=0;j<ix.length;j+=3){
          const a=ix[j]*3,delta=i=>[0,1,2].map(k=>p[3*i+k]-p[a+k]);
          const [x,y,z]=delta(ix[j+1]),[u,v,w]=delta(ix[j+2]),n=[y*w-z*v,z*u-x*w,x*v-y*u];
          for(let i=0;i<3;i++){
            const b=ix[j+i],c=ix[j+(i+1)%3],key=Math.min(b,c)*p.length+Math.max(b,c);
            const pair=adjacent.get(key)||[];
            if(pair.length&&b<end&&c<end){
              const cos=dot(n,pair[0])/(Math.hypot(...n)*Math.hypot(...pair[0]));
              maxTurn=Math.max(maxTurn,180/Math.PI*Math.acos(Math.min(1,Math.max(-1,cos))));
            }
            pair.push(n);adjacent.set(key,pair);
          }
        }
        const closed=[...adjacent.values()].every(pair=>pair.length===2);
        return {bad,faces,edges,maxTurn,highest,closed};
      },patch.hash);
    };
    const cad=await grid('cad'),organic=await grid('organic');
    check('Unequal angular sides retain a filled triangular grid without folds',!cad.bad&&cad.faces>60000&&new Set(cad.edges).size>1,cad);
    check('Organic rows follow subdivision independently of approximation',!organic.bad&&organic.faces===8*9*9&&organic.edges.every(n=>n===9),organic);
    const original=await inspect(patch.hash);
    await call('scene.update',{id:source,params:{'angle approximation':23}});
    check('Organic vertex positions ignore CAD angle',(await inspect(patch.hash)).positionsSHA256===original.positionsSHA256);
    const stretch=async (height,angle)=>{
      data.vertices[key][1]=height;
      await call('spline.replace',{id:source,data});
      await call('scene.update',{id:source,params:{'angle approximation':angle}});
      return grid('cad',6);
    };
    const rim=await stretch(179.71587737088143,10);
    check('CAD carries unequal angular rows into a narrow pole without a rim crease',
      rim.closed&&!rim.bad&&rim.maxTurn<20&&Math.min(...rim.edges)===9&&Math.max(...rim.edges)===11,rim);
    const bent=await grid('organic',6);
    check('Organic concentrates a fixed sample budget near a tight bend',
      bent.closed&&!bent.bad&&bent.faces===288&&bent.edges.every(n=>n===6)&&bent.highest>178&&bent.maxTurn<35,bent);
    const tall=await stretch(240,15);
    check('CAD preserves winding between steep rails',tall.closed&&!tall.bad&&tall.maxTurn<25,tall);
    await call('scene.update',{id:patch.hash,params:{mode:'organic',subdivision:6}});
    const quad=async height=>{
      const data=await page.evaluate(h=>{
        const K=FrameSpline.K(),d=K.createSplineData(),q=K.addSplineSequence(d,true);
        const v=[[0,0,0],[100,0,0],[100,100,h],[0,100,0]].map(p=>K.addSplineVertex(d,p));
        v.forEach((a,i)=>K.addSplineSegment(d,q,a,v[(i+1)%4]));
        return d;
      },height);
      await call('spline.replace',{id:source,data});
      return page.evaluate(async id=>{
        const {vertices:p}=await frameEngine.readGeometry(id);
        // Six intervals per side, followed by the five-by-five interior.
        return {rim:Array.from(p.slice(12,27)),center:Array.from(p.slice(108,110))};
      },patch.hash);
    };
    const flat=await quad(0),twisted=await quad(300);
    check('Organic responds to surface twist while keeping the shared straight edge fixed',
      flat.center.every(x=>Math.abs(x-50)<1e-4)&&twisted.center.every(x=>x>40&&x<49)&&
      flat.rim.every((x,i)=>Math.abs(x-twisted.rim[i])<1e-4),{flat,twisted});
    await call('scene.update',{id:patch.hash,params:{mode:'cad'}});
    const straight=await page.evaluate(async id=>{
      const {vertices:p}=await frameEngine.readGeometry(id);
      const fp=frameEngine.scene.meshes.find(m=>m.hashId===id).fastPatch;
      const lod=fp.lods.get(fp.fullLod);
      return {knots:lod.knotCount,count:p.length/3,finite:p.every(Number.isFinite)};
    },patch.hash);
    check('Straight CAD rails need no knot table for twist refinement',
      straight.knots===0&&straight.count>4&&straight.finite,straight);
    // Two straight edges meet opposite the two clustered angular chains.
    // Reorder the cage so each corner can be the sparse one.
    await call('scene.new');
    const corner=await call('scene.create',{type:'spline_patch',params:{'auto lod':false}});
    const sampleCorner=(turn,a,b)=>page.evaluate(async ({id,turn,a,b})=>{
      const K=FrameSpline.K(),d=K.createSplineData(),h=13.60827634879543;
      const points=[[100,0,0],[100,100,0],[149.71893645610234,100,100],[100,0,100]];
      const v=points.map((_,i)=>K.addSplineVertex(d,points[(i+turn)%4]));
      d.approximation={angle:a};
      for(let i=0;i<4;i++){
        const k=(i+turn)%4,q=K.addSplineSequence(d,false);
        const key=K.addSplineSegment(d,q,v[i],v[(i+1)%4],k===2?[h,-2*h,h]:[0,0,0],k===1?[h,h,-2*h]:[0,0,0]);
        d.segments[key].soft=k===1||k===2;
        d.segments[key].approximation={angle:k===2?b:a};
      }
      const start=performance.now();
      await frameAI.call('spline.replace',{id,data:d});
      const {vertices:p,indices:ix}=await frameEngine.readGeometry(id);
      const ms=performance.now()-start,fp=frameEngine.scene.meshes.find(m=>m.hashId===id).fastPatch;
      const lod=fp.lods.get(fp.fullLod),edges=Array.from(lod.edgeSubdivs);
      const adj=new Map(),dot=(a,b)=>a[0]*b[0]+a[1]*b[1]+a[2]*b[2];
      let minQuality=1,maxTurn=0,folds=0,boundary=0,invalid=0;
      for(let i=0;i<ix.length;i+=3){
        const delta=(j,k)=>[0,1,2].map(t=>p[3*ix[i+j]+t]-p[3*ix[i+k]+t]);
        const u=delta(1,0),v=delta(2,0),w=delta(2,1);
        const n=[u[1]*v[2]-u[2]*v[1],u[2]*v[0]-u[0]*v[2],u[0]*v[1]-u[1]*v[0]];
        const area2=Math.hypot(...n);
        if(!(n[0]>0))folds++;
        minQuality=Math.min(minQuality,2*Math.sqrt(3)*area2/(dot(u,u)+dot(v,v)+dot(w,w)));
        for(let j=0;j<3;j++){
          const x=ix[i+j],y=ix[i+(j+1)%3],key=Math.min(x,y)*p.length+Math.max(x,y),prev=adj.get(key);
          if(!prev){adj.set(key,{x,n});boundary++;continue;}
          if(prev.paired||prev.x===x)invalid++;
          prev.paired=true;boundary--;
          const cos=dot(prev.n,n)/(Math.hypot(...prev.n)*area2);
          maxTurn=Math.max(maxTurn,Math.acos(Math.max(-1,Math.min(1,cos)))*180/Math.PI);
        }
      }
      return {turn,edges,triangles:ix.length/3,folds,minQuality,maxTurn,boundary,invalid,ms,
        disk:p.length/3-adj.size+ix.length/3===1};
    },{id:corner.hash,turn,a,b});
    for(const [turn,a,b] of [[0,10,10],[1,10,10],[2,5,5],[3,10,10],[0,5,15],[1,20,10]]){
      const r=await sampleCorner(turn,a,b);
      const perimeter=r.edges.reduce((s,x)=>s+x,0);
      check('CAD graded corner '+turn+' at '+a+'/'+b+' degrees preserves winding and perimeter',
        r.disk&&!r.folds&&!r.invalid&&r.boundary===perimeter&&r.edges.filter(n=>n===1).length===2&&r.ms<2000,r);
      if(a===b)check('CAD grades the straight sides without long fans or sharp ridges at '+a+' degrees',
        r.minQuality>(a===10?.22:.11)&&r.maxTurn<45&&r.triangles<(a===10?140:850)&&perimeter===(a===10?20:46),r);
    }
    await call('scene.new');return {pass:true,checks};
  }catch(error){return {pass:false,checks,error:error.stack};}
}

async function symmetricSweepChecks(page){
  const checks=[],check=(name,ok,detail)=>{assert.ok(ok,name+' '+JSON.stringify(detail));checks.push({name,pass:true});};
  const call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
  try{
    await call('scene.new');
    const result=await page.evaluate(()=>{
      const K=FrameSpline.K();
      function chain(points,closed=false){
        const d=K.createSplineData(),q=K.addSplineSequence(d,closed),ids=points.map(p=>K.addSplineVertex(d,p));
        for(let j=1;j<ids.length+Number(closed);j++)K.addSplineSegment(d,q,ids[j-1],ids[j%ids.length]);
        return d;
      }
      function reverse(data){
        const d=structuredClone(data);
        for(const q of d.sequences){
          q.segments.reverse();
          for(const id of q.segments){
            const e=d.segments[id];[e.a,e.b]=[e.b,e.a];[e.ha,e.hb]=[e.hb,e.ha];
          }
          q.first=d.segments[q.segments[0]].a;
        }
        d.segments=Object.fromEntries(Object.entries(d.segments).reverse());
        return d;
      }
      const digest=d=>Object.values(d.segments).map(e=>{
        const cp=K.segmentPoints(d,e.id).map(p=>p.map(x=>Math.round(x*1e7)).join(','));
        return [cp.join('/'),cp.reverse().join('/')].sort()[0]+' '+!!e.boundary+' '+e.approximation.angle;
      }).sort().join('|');
      const a=chain([[0,0,0],[2,0,0]]),b=chain([[0,0,0],[0,10,0],[10,10,0]]);
      const c=chain([[0,0,0],[10,10,0]]),arc=Object.values(c.segments)[0],handle=40*(Math.SQRT2-1)/3;
      arc.ha=[0,handle,0];arc.hb=[-handle,0,0];
      const spatial=chain([[0,0,0],[0,0,20],[6,-7,38],[12,25,67]]);
      const r=chain([[-3,-1,0],[2,-2,0],[4,1,0],[1,4,0],[-3,2,0]],true);
      const circle=frameWasm.splinePrimitive('circle',{diameter:4},true).data,loop=frameWasm.splinePrimitive('circle',{diameter:40},true).data;
      const build=(a,b,movement='tangent')=>frameWasm.generateSplineCage('sweep',[a,b],{movement}).data;
      const tight=chain([[0,0,0],[0,0,.25],[10,10,.25]]);
      const wire=frameWasm.splinePrimitive('circle',{diameter:2},true).data;
      const failures=[];
      for(const [j,[u,v]] of [[a,b],[a,c],[b,spatial],[r,spatial],[circle,loop],[circle,b],[tight,wire]].entries()){
        for(const mode of ['tangent','parallel']){
          const base=digest(build(u,v,mode));
          for(const [x,y] of [[v,u],[reverse(u),v],[u,reverse(v)],[reverse(v),reverse(u)]]){
            if(base!==digest(build(x,y,mode)))failures.push([j,mode]);
          }
        }
      }
      const corner=build(a,b),curve=build(a,c);
      const has=(d,p)=>Object.values(d.vertices).some(v=>Math.hypot(...p.map((x,i)=>x-v[i]))<1e-8);
      const inside=Object.values(curve.segments).map(e=>K.segmentPoints(curve,e.id)).find(cp=>cp[0][0]===2&&cp[3][0]===10);
      const error=Math.max(...Array.from({length:101},(_,i)=>{
        const [x,y]=K.cubicPoint(inside,i/100);return Math.abs(Math.hypot(x-10,y)-8);
      }));
      const tube=frameWasm.generateSplineCage('sweep',[tight,wire],{movement:'tangent'},null,true);
      const plan=frameWasm.compileFastPatchTopology(tube.data,tube.resolved,{mode:'cad',controls:true});
      const stations=Object.values(tight.vertices),points=Object.values(tube.data.vertices);
      const regular=points.length===12&&points.every((p,j)=>{
        const center=stations[Math.floor(j/4)];
        return Math.abs(Math.hypot(...p.map((x,k)=>x-center[k]))-1)<1e-9;
      });
      const transported=regular&&plan.closed&&has(build(tight,wire,'parallel'),[11,10,.25]);
      const wide=build(chain([[0,0,0],[0,0,37],[12,0,2]]),wire);
      const turn=build(chain([[0,0,0],[0,0,37],[1e-8,0,1]]),wire);
      const miterFits=has(wide,[1,0,31])&&has(wide,[-1,0,43])&&Object.values(turn.vertices).slice(4,8)
        .every(([x,y,z])=>Math.abs(Math.hypot(x,y,z-37)-1)<1e-8);
      return {r,spatial,tight,wire,transported,miterFits,failures,error,miter:has(corner,[2,8,0])&&has(corner,[10,8,0]),
        parallel:has(build(a,b,'parallel'),[2,10,0])};
    });
    check('Swap and reverse reproduce the same cubic rails for open, spatial and closed inputs',!result.failures.length,result.failures);
    check('The inside outline meets both offsets at the miter',result.miter&&result.parallel);
    check('Miter reach follows the available rail length through sharp and near-reversing bends',result.miterFits);
    check('A circular bend retains its offset along the cubic',result.error<.003,result.error);
    const make=async data=>{
      const o=await call('scene.create',{type:'spline'});
      await call('spline.replace',{id:o.hash,data});return o.hash;
    };
    check('A turn tighter than the radius transports the round section without changing parallel movement',result.transported);
    const cable=await call('scene.create',{type:'sweep',inputs:[await make(result.tight),await make(result.wire)]});
    const mesh=await call('diagnostics.mesh',{id:cable.hash,geometry:true});
    check('The tight Sweep publishes a finite capped GPU surface',!cable.buildError&&mesh.finite&&mesh.indicesValid&&
      mesh.triangles>0&&mesh.signedVolume>0,{error:cable.buildError,triangles:mesh.triangles,volume:mesh.signedVolume});
    const first=await make(result.r),second=await make(result.spatial);
    const owner=await call('scene.create',{type:'sweep',inputs:[first,second]});
    const read=()=>page.evaluate(id=>{
      const fp=frameEngine.scene.meshes.find(m=>m.hashId===id)?.fastPatch;
      return fp?Object.keys(fp.data.segments).map(id=>FrameSpline.K().segmentPoints(fp.data,id)):null;
    },owner.hash);
    const before=await read();check('Asymmetric section on a spatial rail publishes a GPU patch',before?.length>0);
    for(const id of [first,second,owner.hash]){
      await call('scene.select',{ids:[id],mode:'object'});
      await call('view.set',{pivot:true});
      await call('transform.set',{channel:'position',axis:0,value:113});
      await call('transform.set',{channel:'rotation',axis:1,value:31});
      await call('view.set',{pivot:false});
      await call('spline.rebuild',{id:owner.hash});
      assert.deepEqual(await read(),before);
    }
    check('Moving and rotating each pivot leaves every rebuilt Sweep control unchanged',true);
    const a=await call('diagnostics.mesh',{id:owner.hash,geometry:true});
    const swapped=await call('scene.create',{type:'sweep',inputs:[await make(result.spatial),await make(result.r)]});
    const b=await call('diagnostics.mesh',{id:swapped.hash,geometry:true});
    check('Swapping inputs publishes a finite mesh with matching volume and tessellation',a.finite&&b.finite&&
      a.indicesValid&&b.indicesValid&&a.triangles===b.triangles&&Math.abs(a.signedVolume-b.signedVolume)<1e-4,
      {triangles:[a.triangles,b.triangles],volumes:[a.signedVolume,b.signedVolume]});
    return {pass:true,checks};
  }catch(e){return {pass:false,checks,error:e.stack};}
}

async function incidentPatchChecks(page) {
  const checks=[],call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
  const check=(name,ok,detail)=>{assert.ok(ok,name+' '+JSON.stringify(detail));checks.push({name,pass:true,detail});};
  try{
    await call('scene.open',{url:'tests/scenes/unique-patches.hash'});
    const patch=(await call('scene.inspect')).objects.find(n=>n.type==='spline_patch'),source=patch.sources[0];
    await call('view.set',{index:2,single:true,mode:'vertex',shading:'solid-isoparms',coordinates:'world',focus:patch.hash});
    const cage=await call('spline.inspect',{id:patch.hash}),key=Object.keys(cage.data.vertices)[1200];
    await call('scene.select',{ids:[source],mode:'vertex',components:[key]});
    const [px,py]=(await call('view.project',{id:source,point:cage.data.vertices[key]})).screen;
    await page.mouse.move(px,py);
    await page.mouse.down();
    // Count browser frames between the incident GPU write and its geometry
    // submission. A wall-clock threshold cannot identify a redundant rAF.
    await page.evaluate(()=>{
      window.patchPresent=new Promise(resolve=>{
        const el=document.querySelector('#frame-engine-canvas');
        let tick=0,raf=0,updated=null;
        const count=()=>{tick++;raf=requestAnimationFrame(count);};
        const finish=result=>{clearTimeout(limit);cancelAnimationFrame(raf);observer.disconnect();resolve(result);};
        const observer=new MutationObserver(rows=>{
          if(rows.some(r=>r.attributeName==='data-spline-build')&&JSON.parse(el.dataset.splineBuild).updatedCells===4)
            updated??=tick;
          if(updated!==null&&rows.some(r=>r.attributeName==='data-hover')&&JSON.parse(el.dataset.gpuPasses).geometry)
            finish(tick-updated);
        });
        const limit=setTimeout(()=>finish(null),2000);
        observer.observe(el,{attributeFilter:['data-hover','data-spline-build']});count();
      });
    });
    await page.mouse.move(px+3,py);
    const missed=await page.evaluate(async()=>{const frames=await window.patchPresent;delete window.patchPresent;return frames;});
    await page.keyboard.press('Escape');
    await page.mouse.up();
    check('A 3 px mouse drag submits the held surface without another animation frame',missed===0,{missed});
    const reverted=(await call('spline.inspect',{id:patch.hash})).data.vertices[key];
    check('Escape restores the pressed control',reverted.every((v,i)=>v===cage.data.vertices[key][i]),{reverted});
    const inspect=id=>call('diagnostics.mesh',{id,geometry:true});
    const move=async (delta,components=[key])=>{
      await call('scene.select',{ids:[source],mode:'vertex',components});
      const live=await page.evaluate(async({id,delta})=>{
        const m=frameEngine.scene.meshes.find(m=>m.hashId===id),fp=m.fastPatch,d=m.gpu.device;
        const read=async()=>{
          const size=m.vertexCount*12,b=d.createBuffer({size,usage:GPUBufferUsage.COPY_DST|GPUBufferUsage.MAP_READ}),cmd=d.createCommandEncoder();
          cmd.copyBufferToBuffer(m.positions,0,b,0,size);d.queue.submit([cmd.finish()]);await b.mapAsync(GPUMapMode.READ);
          const arr=new Uint32Array(b.getMappedRange()).slice();b.unmap();b.destroy();return arr;
        };
        const before=await read(),t=FrameSpline.beginTransform(),at=performance.now();
        for(let j=1;j<=4;j++)FrameSpline.applyTransform(t,[1,0,0,0,0,1,0,0,0,0,1,0,0,delta*j/4,0,1]);
        const stats=JSON.parse(document.querySelector('#frame-engine-canvas').dataset.splineBuild);
        await d.queue.onSubmittedWorkDone();
        const ms=performance.now()-at,after=await read(),allowed=new Set(),lod=fp.lods.get(fp.activeLod);
        const changed=new Set(t.plan.segments);
        for(const v of t.plan.vertices)allowed.add(fp.cageVertIds.indexOf(v));
        for(const id of changed){
          const i=fp.edgeMap.get(id);
          for(let j=0;j<lod.edgeSubdivs[i]-1;j++)allowed.add(lod.edgeVertOffset[i]+j);
        }
        let expectedCells=0;
        fp.resolvedCells.fills.forEach((f,i)=>{
          if(!f.loops[0].some(r=>changed.has(r.edge)))return;
          expectedCells++;
          const [v,n]=lod.cellRanges[i];
          for(let j=0;j<n;j++)allowed.add(v+j);
        });
        let outside=0,inside=0;
        for(let i=0;i<before.length;i++)if(before[i]!==after[i])allowed.has(Math.floor(i/3))?inside++:outside++;
        FrameSpline.finishTransform(t,true);
        return {...stats,ms,outside,inside,expectedCells,expectedEdges:changed.size};
      },{id:patch.hash,delta});
      const mesh=await inspect(patch.hash);
      const settled=await page.evaluate(()=>JSON.parse(document.querySelector('#frame-engine-canvas').dataset.splineBuild));
      const {expectedCells,expectedEdges}=live;
      check('Affected region '+delta,components.length===1?expectedCells===4&&expectedEdges===4:
        expectedCells>256&&expectedCells<2304&&expectedEdges>256,live);
      check('Only incident cells change during drag '+delta,live.updatedCells===expectedCells&&live.updatedEdges===expectedEdges&&
        live.localNormals&&live.outside===0&&live.inside>0&&live.ms<250,live);
      check('Committed drag keeps incident GPU work '+delta,settled.updatedCells===expectedCells&&settled.updatedEdges===expectedEdges,settled);
      return {settled,mesh};
    };
    const seamDigest=id=>page.evaluate(async id=>{
      const fp=frameEngine.scene.meshes.find(m=>m.hashId===id).fastPatch;
      const pairs=fp.lods.get(fp.fullLod).patchHardEdges;
      return Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256',pairs))).join(',');
    },id);
    const small=await move(.4),large=await move(4.4),seams=await seamDigest(patch.hash);
    check('Changed angular counts repack the mesh',small.settled.inPlace&&!large.settled.inPlace&&small.mesh.vertices!==large.mesh.vertices,large.settled);
    const data=await page.evaluate(id=>structuredClone(frameEngine.scene.meshes.find(m=>m.hashId===id).fastPatch.data),patch.hash);
    await move(.16,Object.keys(cage.data.vertices).filter((_,i)=>i%13===0));
    await call('scene.new');
    const fresh=await call('scene.create',{type:'spline_patch'});
    await call('spline.replace',{id:fresh.hash,data});
    const cold=await inspect(fresh.hash);
    check('Relocated seam pairs match a cold build',seams===await seamDigest(fresh.hash),{seams});
    check('Relocated CAD vertices and triangles match an independent cold build',cold.positionsSHA256===large.mesh.positionsSHA256&&cold.indicesSHA256===large.mesh.indicesSHA256,{cold,actual:large.mesh});
    const extent=Object.values(data.vertices).reduce((b,p)=>b.map((r,k)=>[Math.min(r[0],p[k]),Math.max(r[1],p[k])]),
      [[Infinity,-Infinity],[Infinity,-Infinity],[Infinity,-Infinity]]);
    const scale=30000/Math.max(...extent.map(([lo,hi])=>hi-lo));
    for(const p of Object.values(data.vertices))for(let j=0;j<3;j++)p[j]=(p[j]-extent[j][0])*scale+(j?0:1e7);
    for(const e of Object.values(data.segments))for(const h of [e.ha,e.hb])if(h)for(let j=0;j<3;j++)h[j]*=scale;
    await call('spline.replace',{id:fresh.hash,data});
    const far=await page.evaluate(id=>{
      const m=frameEngine.scene.meshes.find(m=>m.hashId===id),fp=m.fastPatch;
      const origin=m.localOrigin||[0,0,0];
      let maxError=0;
      fp.cageVertIds.forEach((k,i)=>{
        const p=fp.data.vertices[k];
        for(let j=0;j<3;j++)maxError=Math.max(maxError,Math.abs(fp.cageVerts[4*i+j]+origin[j]-p[j]));
      });
      return {origin,maxError,count:fp.cageVertIds.length};
    },fresh.hash);
    check('A 30 m cage at 10 km retains millimetre fractions on the GPU',
      far.count>2000&&far.origin[0]>9e6&&far.maxError<0.002,far);
    const narrow=await page.evaluate(async()=>{
      const call=(name,args={})=>frameAI.call(name,args);
      await call('scene.new');
      const K=FrameSpline.K(),data=K.createSplineData(),seq=K.addSplineSequence(data,true);
      const ids=[[860,400,0],[860,400.12,0],[0,400.12,0],[0,400,0]].map(p=>K.addSplineVertex(data,p));
      const curve=K.addSplineSegment(data,seq,ids[0],ids[1],[.002,0,0],[0,-.04,0]);
      data.segments[curve].approximation={angle:8};
      for(let i=1;i<4;i++)K.addSplineSegment(data,seq,ids[i],ids[(i+1)%4]);
      const {hash:id}=await call('scene.create',{type:'spline_patch'});
      const inspect=async()=>{
        const m=await call('mesh.inspect',{id,topology:true});
        const origin=m.localOrigin;
        return {count:m.triangleCount,zero:m.topology.degenerate.length,
          sx:origin[0]+Math.max(...m.vertices.map(v=>v.position[0]))};
      };
      await call('spline.replace',{id,data});
      const before=await inspect();
      for(const id of ids.slice(0,2))data.vertices[id][0]+=.001;
      await call('spline.replace',{id,data});
      const moved=await inspect();
      await call('edit.history',{action:'undo'});
      return {before,moved,undo:await inspect()};
    });
    check('A tight bend on a wide cage keeps each angular knot distinct through edits and Undo',
      Object.values(narrow).every(s=>s.count===13&&s.zero===0)&&
      Math.abs(narrow.moved.sx-narrow.before.sx-.001)<1e-7&&narrow.undo.sx===narrow.before.sx,narrow);
    for(const count of [255,256,257]){
      const {before,cancel,commit,undo}=await page.evaluate(async count=>{
        const call=(n,a={})=>frameAI.call(n,a);
        await call('scene.new');
        const K=FrameSpline.K(),data=K.createSplineData();
        const vertex=(x,y,z=0)=>K.addSplineVertex(data,[x,y,z]);
        const segment=(a,b)=>K.addSplineSegment(data,K.addSplineSequence(data),a,b);
        const V=[vertex(-60,0),vertex(0,0),vertex(60,0),vertex(-60,60),vertex(0,60),vertex(60,60)];
        for(const [a,b] of [[0,1],[1,2],[2,5],[5,4],[4,3],[3,0]])segment(V[a],V[b]);
        const seam=segment(V[1],V[4]);
        let a=V[0],b=V[3];
        for(let i=0;i<count-2;i++){
          const x=-60-(i+1)*.5,c=vertex(x,0),d=vertex(x,60);
          segment(a,c);segment(c,d);segment(d,b);
          a=c;b=d;
        }
        const {hash:id}=await call('scene.create',{type:'spline_patch'});
        await call('spline.replace',{id,data});
        const state=(await call('scene.inspect')).objects.find(n=>n.hash===id);
        const source=state.sources[0]||id;
        await call('view.set',{index:2,single:true,mode:'vertex',shading:'solid',coordinates:'world',focus:id});
        const select=()=>call('scene.select',{ids:[source],mode:'vertex',components:[V[2],V[5]]});
        await select();
        const points=[];
        for(const x of [-18,-8,8,18])points.push((await call('view.project',{id:source,point:[x,21,0]})).screen);
        const inspect=async live=>{
         if(!live)await call('scene.inspect');
         const mesh=frameEngine.scene.meshes.find(m=>m.hashId===id&&!m.replicaMatrix),fp=mesh.fastPatch;
         while(fp?.normalTask)await fp.normalTask;
         const lod=fp.lods.get(fp.activeLod),idx=fp.edgeMap.get(seam);
         const a=fp.edgeEndpoints[idx*2],b=fp.edgeEndpoints[idx*2+1];
         let hard=false;
         for(let i=0;i<lod.patchHardEdges.length;i+=2){
          const A=lod.patchHardEdges[i],B=lod.patchHardEdges[i+1];
          if((A===a&&B===b)||(A===b&&B===a))hard=true;
         }
         const {colors}=await call('diagnostics.pixels',{points});
         if(live){
           const stats=JSON.parse(document.querySelector('#frame-engine-canvas').dataset.splineBuild);
           return {hard,colors,updated:stats.updatedCells,inPlace:stats.inPlace};
         }
         const {positionsSHA256,indicesSHA256}=await call('diagnostics.mesh',{id,geometry:true});
         return {hard,colors,cells:lod.gpuCellCount,positionsSHA256,indicesSHA256};
        };
        const before=await inspect(false);
        async function move(accept){
          await select();
          const t=FrameSpline.beginTransform();
          if(!t)throw Error('Could not begin two-control gesture');
          let held,ms;
          try{
            const start=performance.now();
            for(let j=1;j<=4;j++)FrameSpline.applyTransform(t,[1,0,0,0,0,1,0,0,0,0,1,0,0,0,8*j,1]);
            await frameEngine.renderer.device.queue.onSubmittedWorkDone();
            ms=performance.now()-start;
            held=await inspect(true);
          }finally{FrameSpline.finishTransform(t,accept);}
          return {ms,held,after:await inspect(false)};
        }
        const cancel=await move(false),commit=await move(true);
        await call('edit.history',{action:'undo'});
        const undo=await inspect(false);
        return {before,cancel,commit,undo};
      },count);
      check('Split only the moved cell at '+count,before.cells===count&&!before.hard&&commit.after.hard);
      for(const {ms,held} of [cancel,commit]){
        check('Held CAD seam at '+count,held.hard&&held.inPlace&&held.updated===1&&ms<250,{ms,held});
        assert.deepEqual(held.colors,commit.after.colors,'Held and released CAD shading agree');
      }
      assert.notDeepEqual(before.colors,commit.after.colors,'Bending the second face changes shading');
      assert.deepEqual(cancel.after,before,'Cancel restores fans, pixels and topology');
      assert.deepEqual(undo,before,'Undo restores fans, pixels and topology');
    }
    return {pass:true,checks};
  }catch(error){return {pass:false,checks,error:error.stack};}
}

async function curvedTextSweepChecks(page) {
  const checks=[],call=(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]);
  const check=(name,ok,detail)=>{assert.ok(ok,name+' '+JSON.stringify(detail));checks.push({name,pass:true});};
  try{
    await call('scene.new');
    await call('view.set',{index:2,single:true,mode:'object',shading:'solid'});
    const profile=await call('scene.create',{type:'text',params:{text:'Text','angle approximation':2}});
    const path=await call('scene.create',{type:'spline'});
    const data=await page.evaluate(()=>{
      const K=FrameSpline.K(),d=K.createSplineData(),q=K.addSplineSequence(d,false);
      const v=[[0,0,0],[11,178,-9],[-13,290,-9],[28,467,-9]].map(p=>K.addSplineVertex(d,p));
      K.addSplineSegment(d,q,v[0],v[1],[-2,52,-3],[5,-18,-.4]);
      K.addSplineSegment(d,q,v[1],v[2],[-5,18,.4],[-5,-31,0]);
      K.addSplineSegment(d,q,v[2],v[3],[5,31,0],[3,-36,10]);
      return d;
    });
    await call('spline.replace',{id:path.hash,data});
    const start=performance.now();
    const owner=await call('scene.create',{type:'sweep',inputs:[profile.hash,path.hash],params:{movement:'tangent'}});
    const id=owner.hash,inspect=()=>call('diagnostics.mesh',{id,geometry:true});
    const first=await inspect();
    check('Curved Text Sweep builds a finite mesh within 3 seconds',first.indicesValid&&first.finite&&first.triangles>0&&performance.now()-start<3000,first);
    const boundary=await page.evaluate(async id=>{
      const m=frameEngine.scene.meshes.find(m=>m.hashId===id),fp=m.fastPatch,lod=fp.lods.get(fp.fullLod);
      const {vertices}=await frameEngine.readGeometry(id),K=FrameSpline.K();
      let wrong=0,points=0,maxError=0;
      for(const [key,i] of fp.edgeMap){
        const samples=K.sampleSplineSegment(fp.data,key),n=lod.edgeSubdivs[i];
        if(samples.length!==n+1){wrong++;continue;}
        for(let j=1;j<n;j++){
          const v=3*(lod.edgeVertOffset[i]+j-1);
          maxError=Math.max(maxError,Math.hypot(...samples[j].position.map((x,k)=>x-vertices[v+k])));
          points++;
        }
      }
      return {wrong,points,maxError};
    },id);
    check('CAD GPU boundaries contain exactly the spline knots',boundary.points>100&&!boundary.wrong&&boundary.maxError<.00015,boundary);
    const rails=await page.evaluate(id=>{
      const fp=frameEngine.scene.meshes.find(m=>m.hashId===id).fastPatch,lod=fp.lods.get(fp.fullLod);
      return fp.cageEdgeIds.flatMap((key,i)=>{
        const edge=fp.data.segments[key];
        if(edge?.approximation?.angle!==10)return [];
        const [a,b,c,d]=FrameSpline.K().segmentPoints(fp.data,key);
        const chord=d.map((x,k)=>x-a[k]);
        const projected=p=>chord.reduce((s,x,k)=>s+x*(p[k]-a[k]),0);
        const length2=projected(d);
        return [{start:projected(b)/length2,end:projected(c)/length2,subdiv:lod.edgeSubdivs[i]}];
      });
    },id);
    // Any affine relation in the profile must survive at both cubic controls.
    const residual=await page.evaluate(id=>{
      const fp=frameEngine.scene.meshes.find(m=>m.hashId===id).fastPatch;
      const chains=fp.data.sequences.filter(q=>q.segments.length&&fp.data.segments[q.segments[0]].approximation?.angle===10);
      const sub=(a,b)=>a.map((x,i)=>x-b[i]),dot=(a,b)=>a.reduce((sum,x,i)=>sum+x*b[i],0);
      let error=0;
      for(let j=0;j<chains[0].segments.length;j++){
        const cp=chains.map(q=>FrameSpline.K().segmentPoints(fp.data,q.segments[j]));
        const delta=cp.map(row=>row.map((p,i)=>sub(p,cp[0][i])));
        const [a]=delta[1],aa=dot(a,a);
        const basis=delta.find(([b])=>aa*dot(b,b)-dot(a,b)**2>1e-6);
        const [b]=basis,ab=dot(a,b),bb=dot(b,b),det=aa*bb-ab*ab;
        for(const row of delta){
          const [p]=row,x=(bb*dot(p,a)-ab*dot(p,b))/det,y=(aa*dot(p,b)-ab*dot(p,a))/det;
          for(let k=1;k<=3;k++)for(let i=0;i<3;i++)
            error=Math.max(error,Math.abs(row[k][i]-x*delta[1][k][i]-y*basis[k][i]));
        }
      }
      return error;
    },id);
    check('Sweep preserves section proportions between stations',residual<1e-6,{residual});
    const alignment=await page.evaluate(id=>{
      const {data}=frameEngine.scene.meshes.find(m=>m.hashId===id).fastPatch;
      let min=1,count=0;
      for(const q of data.sequences){
        if(!q.segments.length||data.segments[q.segments[0]].approximation.angle!==10)continue;
        for(let j=1;j<q.segments.length;j++){
          const a=data.segments[q.segments[j-1]].hb,b=data.segments[q.segments[j]].ha;
          min=Math.min(min,-a.reduce((s,x,k)=>s+x*b[k],0)/(Math.hypot(...a)*Math.hypot(...b)));
          count++;
        }
      }
      return {min,count};
    },id);
    check('Smooth input joints retain aligned tangents on every offset',alignment.count>0&&alignment.min>1-1e-8,alignment);
    const folded=rails.filter(r=>!(r.start>=0&&r.start<=1&&r.end>=0&&r.end<=1));
    check('Offset rails retain path accuracy without folding back',rails.length>0&&!folded.length&&rails.every(r=>r.subdiv<18),folded);
    await page.evaluate(id=>{window.__sweepGrid=frameEngine.scene.meshes.find(m=>m.hashId===id).fastPatch.data.vertices;},id);
    await call('scene.update',{id:profile.hash,params:{'angle approximation':5}});
    const resampled=await inspect();
    const reused=await page.evaluate(id=>{
      const same=window.__sweepGrid===frameEngine.scene.meshes.find(m=>m.hashId===id).fastPatch.data.vertices;
      delete window.__sweepGrid;return same;
    },id);
    check('Sweep reuses control points when only one input angle changes',reused&&first.triangles!==resampled.triangles);
    await call('scene.update',{id:profile.hash,params:{'angle approximation':2}});
    const back=await inspect();
    check('Resampling restores both angular partitions exactly',back.positionsSHA256===first.positionsSHA256&&back.indicesSHA256===first.indicesSHA256);
    await call('scene.convert',{id});
    const share=await call('scene.share');
    const encoded=share.url.split('#scene=v1.')[1];
    await call('scene.open',{name:'editable-sweep.hash',base64:gunzipSync(Buffer.from(encoded,'base64url')).toString('base64')});
    for(const mode of ['organic','cad']){
      const patch=await call('scene.update',{id,params:{mode}}),mesh=await inspect();
      check('Shared editable Sweep rebuilds in '+mode,patch.type==='spline_patch'&&!patch.buildError&&mesh.finite&&mesh.indicesValid&&mesh.triangles>0&&
        (mode!=='cad'||mesh.triangles===first.triangles),mesh);
    }
    await call('scene.update',{id,enabled:false});
    check('Disabling the converted patch releases its generated surface',
      await page.evaluate(id=>!frameEngine.scene.meshes.some(m=>m.hashId===id&&m.splineGenerated),id));
    await call('scene.update',{id,enabled:true});
    check('Re-enabling the converted patch restores its triangles',(await inspect()).triangles===first.triangles);
    return {pass:true,checks};
  }catch(error){return {pass:false,checks,error:error.stack};}
}

export const splineSurfacesBrowserStages = [
  {id: "splineCursorZoom", run: splineCursorZoomChecks, isolated: true},
  {id: "surfaceGrid", run: surfaceGridChecks, isolated: true},
  {id: "symmetricSweep", run: symmetricSweepChecks, isolated: true},
  {id: "incidentPatch", run: incidentPatchChecks, isolated: true},
  {id: "curvedTextSweep", run: curvedTextSweepChecks, isolated: true},
  {id: "splineTopologyBrowser", run: splineTopologyBrowserChecks},
  {id: "splineDisplaySamples", run: (page) => splineDisplaySampleChecks(page, {expectReuse: true})},
  {id: "splineModeling", run: splineModelingChecks, isolated: true},
  {id: "planarExtrude", run: planarExtrudeChecks, isolated: true},
  {id: "extrudeMixedChildren", run: extrudeMixedChildrenChecks},
  {id: "extrudePivot", run: extrudePivotBrowserChecks},
  {id: "extrudeCaps", run: extrudeCapsBrowserChecks},
  {id: "splinePatchNormals", run: splinePatchNormalChecks, isolated: true},
  {id: "fastSplinePatch", run: fastSplinePatchChecks, script: true},
  {id: "generatorConstruction", run: generatorConstructionChecks},
  {id: "generatorRevision", run: generatorRevisionChecks},
  {id: "surfaceEfficiency", run: surfaceEfficiencyChecks, isolated: true},
  {id: "surfaceCorrectness", run: surfaceCorrectnessChecks},
  {id: "surfaceRecognition", run: surfaceRecognitionChecks},
  {id: "proceduralTrees", run: proceduralTreesChecks, script: true, isolated: true},
  {id: "hardwareCatalogue", run: hardwareCatalogueChecks},
  {id: "october24Library", run: october24LibraryChecks},
  {id: "october24Stock", run: october24StockChecks, isolated: true},
  {id: "handWorkflow", run: handWorkflowChecks},
  {id: "meltus8Rod", run: meltus8RodChecks, script: true},
];

export const splineSurfacesBrowserChecks = (options = {}) => runBrowserSuite("spline-surfaces-browser", splineSurfacesBrowserStages, options);

if (isMainModule(import.meta.url)) {
  Promise.resolve().then(() => runBrowserSuite("spline-surfaces-browser", splineSurfacesBrowserStages, {cli: true, reportFile: "spline-surfaces-browser.json"}));
}

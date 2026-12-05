#!/usr/bin/env node
/**
 * Behavioral conformance of the real portable C++ CommandBus.
 * Run from the repository root after python3 native/tests/build_cpu.py:
 *   node tests/pro-api-behavior-modeling.mjs
 *   node tests/pro-api-behavior-modeling.mjs --report
 * --filter=<text> selects cases for diagnosis; only a complete --report run writes
 * work/pro-w2a-api-modeling.md. No browser, GPU, mock scene, or fixture writes.
 */
import assert from 'node:assert/strict';
import {readFile, writeFile} from 'node:fs/promises';
import {execFileSync} from 'node:child_process';
import {createHash} from 'node:crypto';
import {connectNativeBridge, decodeNativeEnvelope} from './native-bridge.mjs';

const cases = [];
function test(group, name, tools, run, contract = '') {
  cases.push({group, name, tools, run, contract});
}
const near = (actual, expected, tolerance = 1e-5, message = '') => {
  assert.ok(Number.isFinite(actual), `${message}: non-finite value ${actual}`);
  assert.ok(Math.abs(actual - expected) <= tolerance,
    `${message}: expected ${expected} +/- ${tolerance}, actual ${actual}`);
};
const nearArray = (actual, expected, tolerance = 1e-5, message = '') => {
  assert.equal(actual.length, expected.length, `${message}: array length`);
  actual.forEach((value, i) => near(value, expected[i], tolerance, `${message}[${i}]`));
};

// Every case has a fresh native process. The transport below only records actual
// command envelopes; it never implements or repairs a Frame command.
async function makeContext(bridge, schemas, trace, covered) {
  let observation = false;
  const raw = async (tool, args = {}) => {
    assert.ok(schemas.has(tool), `Tool is not registered: ${tool}`);
    covered.add(tool);
    const entry = {tool, args: structuredClone(args), observation};
    trace.push(entry);
    try {
      const response = await bridge.request({op: 'call', tool, args});
      entry.response = structuredClone(response);
      return response;
    } catch (error) {
      entry.transportError = error.message;
      throw error;
    }
  };
  const call = async (tool, args = {}) => {
    const schema = schemas.get(tool);
    assert.ok(schema, `Tool is not registered: ${tool}`);
    const names = new Set(schema.params.map(p => p.name));
    for (const key of Object.keys(args)) assert.ok(names.has(key), `Unregistered parameter ${tool}.${key}`);
    return decodeNativeEnvelope(tool, await raw(tool, args));
  };
  const scene = () => call('scene.inspect');
  const mesh = id => call('mesh.inspect', {id, topology: true});
  const spline = id => call('spline.inspect', {id});
  const history = (action = 'status') => call('edit.history', {action});
  const snapshot = async () => {
    const prior = observation;
    observation = true;
    try {
      // HASH captures native serialized authoring, geometry, material slots,
      // animation and tags. Case-specific inspections cover state it omits.
      // Selection, history and soft-selection settings are also observable but
      // are not all serialized in HASH, so compare those separately.
      const state = await scene();
      const serialized = await call('scene.share');
      return {scene: state, history: await history(),
        softSelection: state.objects.length
          ? await call('diagnostics.softSelection', {id: state.objects[0].hash, vertices: []}) : null,
        hash: {length: serialized.length,
          sha256: createHash('sha256').update(serialized.url).digest('hex')}};
    } finally { observation = prior; }
  };
  const reject = async (tool, args, extraState) => {
    const before = await snapshot();
    const extraBefore = extraState ? await extraState() : undefined;
    const response = await raw(tool, args);
    const after = await snapshot();
    const extraAfter = extraState ? await extraState() : undefined;
    // Both checks run, even if a buggy command accepted the invalid input.
    const errors = [];
    try { assert.equal(response.ok, false, `${tool} must reject invalid arguments`); }
    catch (error) { errors.push(error.message); }
    try { assert.equal(typeof response.message, 'string'); assert.ok(response.message.trim()); }
    catch (error) { errors.push(`${tool} must return an explanatory error: ${error.message}`); }
    try { assert.deepEqual(after, before, `${tool}: invalid arguments mutated scene/history/settings`); }
    catch (error) { errors.push(error.message); }
    try { assert.deepEqual(extraAfter, extraBefore, `${tool}: invalid arguments mutated inspected state`); }
    catch (error) { errors.push(error.message); }
    assert.equal(errors.length, 0, errors.join('\n'));
    return response;
  };
  return {call, raw, scene, mesh, spline, history, snapshot, reject,
    clearHistory: () => history('clear'), undo: () => history('undo'), redo: () => history('redo')};
}

// BEGIN POLYGON_HIERARCHY_CASES
const phTetra = {
  vertices: [0,0,0, 100,0,0, 0,100,0, 0,0,100],
  indices: [0,2,1, 0,1,3, 0,3,2, 1,2,3]
};
const phSquare = {vertices: [0,0,0, 100,0,0, 100,0,100, 0,0,100], indices: [0,2,1, 0,3,2]};
const phCube = {
  vertices: [0,0,0, 100,0,0, 100,100,0, 0,100,0, 0,0,100, 100,0,100, 100,100,100, 0,100,100],
  indices: [0,2,1, 0,3,2, 4,5,6, 4,6,7, 0,1,5, 0,5,4, 3,7,6, 3,6,2, 0,4,7, 0,7,3, 1,2,6, 1,6,5]
};
const phId = result => result.hash ?? result.guid ?? result.entity ?? result.id;
async function phMesh(t, data = phTetra, name = 'Oracle mesh') {
  return phId(await t.call('mesh.create', {name, ...data, creaseAngle: 180}));
}
const phObject = async (t, id) => (await t.scene()).objects.find(o => o.hash === id || o.id === id);
const phWorld = async (t, id, point = [0,0,0]) => (await t.call('view.project', {id, point})).point;
const phBasis = async (t, id) => {
  const result = [];
  for (const point of [[0,0,0], [100,0,0], [0,100,0], [0,0,100]]) result.push(await phWorld(t, id, point));
  return result;
};
function phTopology(mesh) {
  // Independent logical-position welding removes shading aliases, then measures
  // incidence and area directly from the actual returned triangle stream.
  assert.equal(mesh.vertices.length, mesh.vertexCount, 'Fixture must fit the uncapped inspection range');
  assert.equal(mesh.faces.length, mesh.triangleCount, 'All fixture faces must be observable');
  const unique = new Map(), logical = new Map(), positions = [];
  for (const v of mesh.vertices) {
    assert.ok(v.position.length === 3 && v.position.every(Number.isFinite), 'Every coordinate is finite');
    const key = v.position.join(',');
    if (!unique.has(key)) { unique.set(key, positions.length); positions.push(v.position); }
    logical.set(v.id, unique.get(key));
  }
  const sub = (a,b) => a.map((v,i) => v-b[i]);
  const cross = (a,b) => [a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0]];
  const dot = (a,b) => a.reduce((s,v,i) => s+v*b[i], 0);
  const edges = new Map(), normals = [], faces = [];
  let area = 0, volume = 0;
  for (const face of mesh.faces) {
    const ids = face.vertices.map(v => logical.get(v));
    assert.ok(ids.every(Number.isInteger), 'Every index addresses an actual vertex');
    assert.equal(new Set(ids).size, 3, 'No collapsed triangle');
    const [a,b,c] = ids.map(v => positions[v]), n = cross(sub(b,a), sub(c,a));
    assert.ok(Math.hypot(...n) > 1e-8, 'No zero-area triangle');
    area += Math.hypot(...n)/2; volume += dot(a,cross(b,c))/6;
    faces.push(ids); normals.push(n);
    for (let i=0;i<3;i++) {
      const a=ids[i], b=ids[(i+1)%3], key=[Math.min(a,b),Math.max(a,b)].join(':');
      if (!edges.has(key)) edges.set(key, []);
      edges.get(key).push({face:faces.length-1, direction:a<b?1:-1});
    }
  }
  const incidences = [...edges.values()];
  const paired = new Set(); let quadPairs = 0;
  for (const incidence of incidences) {
    if (incidence.length !== 2) continue;
    const [a,b] = incidence.map(x => x.face), na=normals[a], nb=normals[b];
    if (paired.has(a)||paired.has(b)||new Set([...faces[a],...faces[b]]).size!==4) continue;
    if (dot(na,nb)>0 && Math.hypot(...cross(na,nb))<=Math.hypot(...na)*Math.hypot(...nb)*1e-6) {
      paired.add(a); paired.add(b); quadPairs++;
    }
  }
  return {vertices:positions.length, faces:faces.length, edges:edges.size,
    boundary:incidences.filter(x=>x.length===1).length,
    nonmanifold:incidences.filter(x=>x.length>2).length,
    windingConflicts:incidences.filter(x=>x.length===2&&x[0].direction===x[1].direction).length,
    euler:positions.length-edges.size+faces.length, area, volume, positions, quadPairs};
}
async function phMeshEditHistory(t, id, args) {
  await t.clearHistory(); const before=await t.mesh(id);
  await t.call('mesh.edit', {id,...args}); const after=await t.mesh(id), h=await t.history();
  await t.undo(); const undone=await t.mesh(id), uh=await t.history();
  await t.redo(); const redone=await t.mesh(id), rh=await t.history();
  assert.equal(h.undoDepth,1,'One modeling command creates one Undo entry');
  assert.equal(uh.undoDepth,0); assert.equal(uh.redoDepth,1);
  assert.equal(rh.undoDepth,1); assert.equal(rh.redoDepth,0);
  assert.deepEqual(undone,before,'Undo restores exact vertices, triangle order and topology');
  assert.deepEqual(redone,after,'Redo restores exact edited vertices, triangle order and topology');
  return {before,after};
}
async function phSceneState(t) {
  const objects=(await t.scene()).objects, state=[];
  for (const o of objects) state.push({hash:o.hash,name:o.name,parent:o.parent,type:o.type,
    basis:await phBasis(t,o.hash)});
  return state.sort((a,b)=>a.hash.localeCompare(b.hash));
}
function phAssertScene(actual, expected) {
  assert.deepEqual(actual.map(({basis,...o})=>o),expected.map(({basis,...o})=>o),'Exact hierarchy, identities and types');
  actual.forEach((o,i)=>o.basis.forEach((p,k)=>nearArray(p,expected[i].basis[k],1e-8,'World affine frame')));
}
function phGrid(n=4) {
  const vertices=[], indices=[];
  for(let z=0;z<=n;z++)for(let x=0;x<=n;x++)vertices.push(x*25,0,z*25);
  for(let z=0;z<n;z++)for(let x=0;x<n;x++) {
    const a=z*(n+1)+x,b=a+1,c=a+n+2,d=a+n+1;
    indices.push(a,c,b,a,d,c);
  }
  return {vertices,indices};
}

for (const variant of ['edge','face']) test('Polygon modeling',`addPoint ${variant}: exact topology, analytic position and history`,['mesh.edit'],async t=>{
  const id=await phMesh(t);
  const args=variant==='edge'?{op:'addPoint',edge:'0:1',t:0.25}:{op:'addPoint',face:0,barycentric:[0.2,0.3,0.5]};
  const {before,after}=await phMeshEditHistory(t,id,args), a=phTopology(before), b=phTopology(after);
  assert.equal(b.vertices,a.vertices+1); assert.equal(b.faces,a.faces+2);
  assert.equal(b.boundary,0); assert.equal(b.nonmanifold,0); assert.equal(b.windingConflicts,0); assert.equal(b.euler,2);
  near(b.volume,1000000/6,0.05,'Insertion preserves tetrahedron volume');
  // Crease-normal reconstruction may reorder canonical vertices; edge IDs are
  // logical IDs in the inspected mesh, not the pre-import input-array indices.
  const expected=variant==='edge'?a.positions[0].map((v,k)=>v+0.25*(a.positions[1][k]-v)):[50,30,0];
  const inserted=b.positions.filter(p=>!a.positions.some(v=>v.every((x,k)=>Math.abs(x-p[k])<1e-4)));
  assert.equal(inserted.length,1,'Exactly one new geometric position');
  nearArray(inserted[0],expected,1e-4,'Explicit edge/barycentric position');
},'mesh.edit must insert one shared logical vertex, split each incident triangle, preserve the closed manifold and restore exact geometry in one Undo/Redo.');

test('Polygon modeling','addPoint face centroid: one face becomes three without altering other faces',['mesh.edit'],async t=>{
  const id=await phMesh(t), {before,after}=await phMeshEditHistory(t,id,{op:'addPoint',face:0,barycentric:[1/3,1/3,1/3]});
  const topo=phTopology(after), face=before.faces[0], positions=new Map(before.vertices.map(v=>[v.id,v.position]));
  const expected=[0,1,2].map(k=>face.vertices.reduce((s,v)=>s+positions.get(v)[k],0)/3);
  assert.equal(topo.vertices,5); assert.equal(topo.faces,6); assert.equal(topo.boundary,0); assert.equal(topo.nonmanifold,0);
  assert.ok(topo.positions.some(p=>p.every((v,k)=>Math.abs(v-expected[k])<1e-4)),'Face centroid must retain its analytic position');
  const signature=(m,f)=>f.vertices.map(v=>m.vertices.find(p=>p.id===v).position.join(',')).sort().join(';');
  const afterFaces=new Set(after.faces.map(f=>signature(after,f)));
  for(const untouched of before.faces.slice(1))assert.ok(afterFaces.has(signature(before,untouched)),'Untouched faces retain their vertex positions');
},'Inserting a strictly interior face centroid splits just that triangle into three and preserves other face geometry.');

test('Polygon modeling','lineCut: projected top-view cut preserves sheet area and exact history',['mesh.edit','view.set','view.project'],async t=>{
  const id=await phMesh(t,phSquare); await t.call('view.set',{index:1,focus:id});
  const a=await t.call('view.project',{id,point:[-50,0,50]}), b=await t.call('view.project',{id,point:[150,0,50]});
  assert.ok(a.screen&&b.screen,'Cut endpoints must project into the active orthographic view');
  const {after}=await phMeshEditHistory(t,id,{op:'lineCut',line:[a.screen,b.screen],visibleOnly:false,useSelection:false});
  const topo=phTopology(after);
  assert.equal(topo.vertices,7,'Two boundary intersections and one shared diagonal intersection');
  assert.equal(topo.faces,6); assert.equal(topo.boundary,6); assert.equal(topo.nonmanifold,0); assert.equal(topo.euler,1);
  near(topo.area,10000,0.01,'Line Cut conserves area');
  for(const x of [0,50,100])assert.ok(topo.positions.some(p=>Math.abs(p[0]-x)<0.02&&Math.abs(p[2]-50)<0.02),`Expected cut intersection [${x},0,50], actual positions ${JSON.stringify(topo.positions)}`);
},'Screen Line Cut subdivides only intersected triangles, shares diagonal intersections, preserves sheet area, and is one reversible edit.');

test('Polygon modeling','bridge: joins two boundary edges with one quad and history',['mesh.edit'],async t=>{
  const data={vertices:[0,0,0,40,0,0,40,0,40,60,0,0,100,0,40,60,0,40],indices:[0,1,2,3,4,5]};
  const id=await phMesh(t,data); const {after}=await phMeshEditHistory(t,id,{op:'bridge',mode:'edge',edges:['1:2','3:5']});
  const topo=phTopology(after);
  assert.equal(topo.vertices,6); assert.equal(topo.faces,4); assert.equal(topo.boundary,6);
  assert.equal(topo.nonmanifold,0); assert.equal(topo.windingConflicts,0); assert.equal(topo.euler,1);
  near(topo.area,2400,0.01,'Bridge adds the 20 by 40 mm connecting quad');
},'Bridge is a required polygon operation: two disjoint oriented boundary edges produce two joining triangles with one Undo/Redo.');

test('Polygon modeling','closeHole: closes only the missing tetrahedron face',['mesh.edit'],async t=>{
  const id=await phMesh(t,{...phTetra,indices:phTetra.indices.slice(0,9)});
  const {before,after}=await phMeshEditHistory(t,id,{op:'closeHole'});
  assert.equal(phTopology(before).boundary,3); const topo=phTopology(after);
  assert.equal(topo.vertices,4); assert.equal(topo.faces,4); assert.equal(topo.boundary,0);
  assert.equal(topo.nonmanifold,0); assert.equal(topo.windingConflicts,0); assert.equal(topo.euler,2);
  near(topo.volume,1000000/6,0.1,'The cap has outward winding');
},'Close Hole adds one missing face without duplicating or moving existing geometry and restores it through Undo/Redo.');

for(const spec of [
  {mode:'vertex',args:{vertices:[0]},vertices:3,faces:1,boundary:3},
  {mode:'edge',args:{edges:['0:1']},vertices:4,faces:2,boundary:4},
  {mode:'polygon',args:{faces:[0]},vertices:4,faces:3,boundary:3}
]) test('Polygon modeling',`delete ${spec.mode}: removes incident components and restores geometry`,['mesh.edit'],async t=>{
  const id=await phMesh(t); const {after}=await phMeshEditHistory(t,id,{op:'delete',mode:spec.mode,...spec.args,useSelection:false});
  const topo=phTopology(after);
  assert.equal(topo.faces,spec.faces,`${spec.mode} Delete must remove the addressed incident triangles`);
  assert.equal(topo.vertices,spec.vertices); assert.equal(topo.boundary,spec.boundary); assert.equal(topo.nonmanifold,0);
},'Vertex/edge/face Delete dispatches the requested component mode, removes incident faces, compacts orphan vertices, and records one reversible edit.');

test('Polygon modeling','delete: uses the active polygon selection',['mesh.edit','scene.select'],async t=>{
  const id=await phMesh(t); await t.call('scene.select',{ids:[id],mode:'polygon',components:[0,1]});
  const {after}=await phMeshEditHistory(t,id,{op:'delete',mode:'polygon',useSelection:true});
  assert.equal(after.triangleCount,2,'The two selected faces must be deleted');
},'mesh.edit useSelection:true must apply the selected polygon components rather than silently do nothing.');

test('Polygon modeling','retopologize: finite planar topology, boundary, quad pairs and history',['mesh.retopologize'],async t=>{
  const id=await phMesh(t,phGrid()), before=await t.mesh(id), initial=phTopology(before);
  assert.equal(initial.quadPairs,16,'The input contains sixteen disjoint coplanar triangle pairs');
  await t.clearHistory(); await t.call('mesh.retopologize',{id,angle:45,deviation:0.1,smooth:0,creaseAngle:44});
  const after=await t.mesh(id), h=await t.history(); await t.undo(); const undone=await t.mesh(id); await t.redo(); const redone=await t.mesh(id);
  assert.deepEqual(undone,before); assert.deepEqual(redone,after); assert.equal(h.undoDepth,1);
  const topo=phTopology(after);
  assert.ok(topo.faces>0&&topo.faces<initial.faces,'QEM must reduce the triangulated planar grid');
  assert.equal(topo.boundary,initial.boundary,'Outer boundary segments stay locked');
  assert.equal(topo.nonmanifold,0); assert.equal(topo.windingConflicts,0); assert.equal(topo.euler,1);
  assert.ok(topo.quadPairs>0,'Output has observable coplanar triangle pairs (QEM does not expose a quad face schema)');
  near(topo.area,10000,0.02); for(const p of topo.positions)near(p[1],0,1e-5);
},'Retopology reduces the planar grid while keeping its outer boundary locked, preserving finite manifold coordinates and area, and supporting exact Undo/Redo. Quad count is measured as disjoint coplanar triangle pairs, not an invented native quad field.');

test('Polygon modeling','toSplinePatch: editable six-cell cube and one-step history',['mesh.toSplinePatch'],async t=>{
  const id=await phMesh(t,phCube); await t.call('scene.update',{id,params:{creaseAngle:44}});
  const before=await phSceneState(t); await t.clearHistory(); const result=await t.call('mesh.toSplinePatch',{id}), patch=phId(result);
  const cage=await t.spline(patch), after=await phSceneState(t), h=await t.history();
  await t.undo(); const undone=await phSceneState(t); await t.redo(); const redone=await phSceneState(t);
  assert.deepEqual(undone,before); assert.deepEqual(redone,after); assert.equal(h.undoDepth,1);
  assert.equal(cage.editable,true); assert.equal(cage.isSurfacePatch,true); assert.equal(cage.cells,6,'Cube has six planar quad patches');
  assert.equal(cage.vertices,8); assert.equal(cage.segments,12);
  for(const p of Object.values(cage.data.vertices))assert.ok(p.every(Number.isFinite));
},'To Spline Patch produces a compact editable cage for a cube with six quad cells and reversible conversion.');

test('Polygon modeling','toSplinePatch: conversion preserves a nested source world frame',['mesh.toSplinePatch'],async t=>{
  const parent=phId(await t.call('scene.create',{type:'group',name:'Translated parent'}));
  const id=await phMesh(t,phCube); await t.call('scene.update',{id,parent,params:{creaseAngle:44}});
  await t.call('transform.apply',{ids:[parent],position:[200,30,-40],coordinates:'world'});
  const before=await phBasis(t,id), patch=phId(await t.call('mesh.toSplinePatch',{id})), after=await phBasis(t,patch);
  before.forEach((p,i)=>nearArray(after[i],p,1e-4,'Conversion retains world affine placement'));
},'AGENTS.md Make Editable/Connect contracts retain affine placement. Converting a mesh below a translated parent must preserve the world frame.');

for(const [name,args] of [
  ['missing addPoint target',{op:'addPoint'}],
  ['edge endpoint t=0',{op:'addPoint',edge:'0:1',t:0}],
  ['negative barycentric coordinate',{op:'addPoint',face:0,barycentric:[-0.1,0.5,0.6]}],
  ['non-normalized barycentrics',{op:'addPoint',face:0,barycentric:[1,1,1]}],
  ['out-of-range delete face',{op:'delete',mode:'polygon',faces:[99]}],
  ['fractional delete face',{op:'delete',mode:'polygon',faces:[0.5]}],
  ['malformed lineCut',{op:'lineCut',line:[[10,10]]}]
]) test('Polygon modeling',`validation: ${name}`,['mesh.edit'],async t=>{
  const id=await phMesh(t); await t.reject('mesh.edit',{id,...args});
},'Invalid geometry arguments return ok:false with an explanatory error and preserve exact scene, geometry and Undo/Redo state.');

test('Polygon modeling','validation: retopology faces and selection scopes are exclusive',['mesh.retopologize'],async t=>{
  const id=await phMesh(t); await t.reject('mesh.retopologize',{id,faces:[0],selection:true});
},'Explicit face scope and active-selection scope cannot be combined; validation occurs before mutation.');

test('Selection','loop: selects the returned continuous edge chain on its owner',['selection.loop'],async t=>{
  const id=await phMesh(t,phGrid()); await t.call('scene.select',{ids:[],mode:'edge'});
  const loop=await t.call('selection.loop',{id,edge:'0:1'}), selection=(await t.scene()).selection;
  assert.ok(loop.loopEdges>0,'Known mesh seed has a nonempty loop/chain');
  assert.deepEqual(selection.objects,[id],'Loop must select its editable owner');
  assert.equal(selection.mode,'edge'); assert.equal(selection.components.length,loop.loopEdges,'Returned edge count must reflect actual selection');
  assert.ok(selection.components.includes('0:1'),'Seed edge must be selected');
},'selection.loop is a selection command: the computed chain must be published to component selection, not only reported as a count.');

test('Selection','loop: rejects a nonexistent edge without mutation',['selection.loop'],async t=>{
  const id=await phMesh(t); await t.reject('selection.loop',{id,edge:'0:999'});
},'Loop selection must reject an edge whose endpoint does not exist in the mesh and preserve selection/history.');

test('Selection','soft: valid state round-trip does not edit geometry or history',['selection.soft','diagnostics.softSelection'],async t=>{
  const id=await phMesh(t); const mesh=await t.mesh(id); await t.clearHistory();
  const enabled=await t.call('selection.soft',{enabled:true,radius:150});
  const inspected=await t.call('diagnostics.softSelection',{id,vertices:[0,1]});
  assert.equal(enabled.enabled,true); near(enabled.radius,150); assert.equal(inspected.enabled,true); near(inspected.radius,150);
  await t.call('selection.soft',{enabled:false}); const off=await t.call('diagnostics.softSelection',{id,vertices:[0,1]});
  assert.equal(off.enabled,false); near(off.radius,150); assert.deepEqual(await t.mesh(id),mesh); assert.equal((await t.history()).undoDepth,0);
},'Soft Selection settings are observable independently of canonical geometry and must not create geometry/history changes.');

test('Selection','soft: invalid radius must not change enabled state',['selection.soft','diagnostics.softSelection'],async t=>{
  const id=await phMesh(t); await t.call('selection.soft',{enabled:false,radius:50});
  await t.reject('selection.soft',{enabled:true,radius:-1},()=>t.call('diagnostics.softSelection',{id,vertices:[0,1]}));
},'CommandBus validation-before-mutation: an invalid radius cannot change the Soft Selection enabled flag.');

test('Selection','invert: excludes hidden objects and reverses the visible selection',['selection.invert'],async t=>{
  const a=await phMesh(t,phTetra,'A'),b=await phMesh(t,phTetra,'B'),hidden=await phMesh(t,phTetra,'Hidden');
  await t.call('scene.update',{id:hidden,visible:false}); await t.call('scene.select',{ids:[a]}); await t.clearHistory();
  await t.call('selection.invert'); assert.deepEqual((await t.scene()).selection.objects,[b]);
  await t.call('selection.invert'); assert.deepEqual((await t.scene()).selection.objects,[a]);
  assert.equal((await t.history()).undoDepth,0,'Object inversion does not create modeling history');
},'selection.invert selects precisely unselected effectively visible objects and inverts back without geometry edits.');

test('Selection','topology Undo restores component IDs after selection changed',['mesh.edit','scene.select','edit.history'],async t=>{
  const id=await phMesh(t); await t.call('scene.select',{ids:[id],mode:'polygon',components:[3]});
  const before=await t.mesh(id); await t.clearHistory(); await t.call('mesh.edit',{id,op:'delete',mode:'polygon',faces:[3]});
  const after=await t.mesh(id); await t.call('scene.select',{ids:[id],mode:'polygon',components:[]});
  await t.undo(); const restoredSelection=(await t.scene()).selection, restored=await t.mesh(id);
  await t.redo(); const redone=await t.mesh(id), redoSelection=(await t.scene()).selection;
  assert.deepEqual(restored,before); assert.deepEqual(redone,after);
  assert.deepEqual(restoredSelection.objects,[id]); assert.equal(restoredSelection.mode,'polygon');
  assert.deepEqual(restoredSelection.components,['3'],'Topology Undo must restore the pre-edit selected face');
  assert.deepEqual(redoSelection.components,[],'Redo of Delete must not retain nonexistent deleted face IDs');
},'AGENTS.md requires topology Undo to restore component IDs and owner selection before returning; Redo must restore the post-delete component state.');

test('Hierarchy and clipboard','connect: combines independent mesh geometry in one world frame',['scene.connect'],async t=>{
  const a=await phMesh(t,phTetra,'First'),b=await phMesh(t,phTetra,'Second');
  await t.call('transform.apply',{ids:[a],position:[20,30,40],coordinates:'world'});
  await t.call('transform.apply',{ids:[b],position:[220,30,40],coordinates:'world'});
  const before=await phSceneState(t); await t.clearHistory(); const id=phId(await t.call('scene.connect',{ids:[a,b]}));
  const mesh=await t.mesh(id), after=await phSceneState(t), history=await t.history();
  await t.undo(); const undone=await phSceneState(t); await t.redo(); const redone=await phSceneState(t);
  assert.deepEqual(undone,before); assert.deepEqual(redone,after); assert.equal(history.undoDepth,1);
  const topo=phTopology(mesh); assert.equal(topo.vertices,8); assert.equal(topo.faces,8); assert.equal(topo.boundary,0); assert.equal(topo.nonmanifold,0); assert.equal(topo.euler,4);
  near(topo.volume,2000000/6,0.2);
  const xs=[]; for(const p of topo.positions)xs.push((await phWorld(t,id,p))[0]);
  near(Math.min(...xs),20,1e-4); near(Math.max(...xs),320,1e-3);
},'Connect must independently concatenate both transformed inputs, preserve world placement and closed topology, and reverse in one Undo.');

test('Hierarchy and clipboard','connect: ordinary source meshes are consumed',['scene.connect'],async t=>{
  const a=await phMesh(t,phTetra,'First'),b=await phMesh(t,phTetra,'Second');
  const result=phId(await t.call('scene.connect',{ids:[a,b]})), scene=await t.scene();
  assert.equal(scene.objects.length,1,'Connect replaces its two ordinary independent source meshes');
  assert.ok(scene.objects.some(o=>o.hash===result||o.id===result));
},'AGENTS.md Connect consumes ordinary inputs into one result; preserving consumed sources is reserved for external dependants that need them.');

test('Hierarchy and clipboard','group and ungroup: nested membership, world frames and individual history',['scene.group','scene.ungroup'],async t=>{
  const parent=phId(await t.call('scene.create',{type:'group',name:'Parent'}));
  const a=await phMesh(t,phTetra,'A'),b=await phMesh(t,phSquare,'B');
  await t.call('scene.update',{id:a,parent}); await t.call('scene.update',{id:b,parent});
  await t.call('transform.apply',{ids:[parent],position:[240,-50,60],rotation:[10,25,5],coordinates:'world'});
  const before=await phSceneState(t), wa=await phBasis(t,a), wb=await phBasis(t,b); await t.clearHistory();
  const group=phId(await t.call('scene.group',{ids:[a,b]})); const grouped=await phSceneState(t), h=await t.history();
  assert.equal((await phObject(t,a)).parent,group); assert.equal((await phObject(t,b)).parent,group); assert.equal((await phObject(t,group)).parent,parent);
  (await phBasis(t,a)).forEach((p,i)=>nearArray(p,wa[i],1e-4)); (await phBasis(t,b)).forEach((p,i)=>nearArray(p,wb[i],1e-4));
  await t.undo(); phAssertScene(await phSceneState(t),before); await t.redo(); phAssertScene(await phSceneState(t),grouped); assert.equal(h.undoDepth,1);
  await t.call('scene.select',{ids:[group]}); await t.clearHistory(); await t.call('scene.ungroup'); const ungrouped=await phSceneState(t), uh=await t.history();
  phAssertScene(ungrouped,before); assert.equal(uh.undoDepth,1); await t.undo(); phAssertScene(await phSceneState(t),grouped); await t.redo(); phAssertScene(await phSceneState(t),ungrouped);
},'Grouping wraps selected roots at their parent without changing full world frames. Ungroup restores children at the original parent; each operation is one Undo.');

for(const factor of [10,0.1]) test('Hierarchy and clipboard',`rescale selected roots by ${factor}: individual pivots and one Undo`,['scene.rescale','transform.setPivot'],async t=>{
  const a=await phMesh(t,phTetra,'A'),b=await phMesh(t,phSquare,'B'),ids=[a,b];
  const pivot=[20,30,40], matrix=[1,0,0,0,0,1,0,0,0,0,1,0,0.02,0.03,0.04,1];
  for(const id of ids)await t.call('transform.setPivot',{entity:id,pivot:matrix});
  await t.call('transform.apply',{ids:[a],position:[200,40,-30],coordinates:'world'});
  await t.call('transform.apply',{ids:[b],position:[-300,10,5],coordinates:'world'});
  const before=[], geometry=[];
  for(const id of ids){before.push({pivot:await phWorld(t,id,pivot),basis:await phBasis(t,id)});geometry.push(await t.mesh(id));}
  await t.call('scene.select',{ids}); await t.clearHistory(); await t.call('scene.rescale',{factor}); const h=await t.history(), after=[];
  for(let i=0;i<ids.length;i++){
    const points=await phBasis(t,ids[i]); after.push(points);
    nearArray(await phWorld(t,ids[i],pivot),before[i].pivot,1e-4,'Each object pivot is stationary');
    points.forEach((p,k)=>nearArray(p,before[i].basis[k].map((v,j)=>before[i].pivot[j]+factor*(v-before[i].pivot[j])),1e-3));
    assert.deepEqual(await t.mesh(ids[i]),geometry[i],'Rescale changes frames rather than canonical geometry');
  }
  assert.equal(h.undoDepth,1); await t.undo();
  for(let i=0;i<ids.length;i++)(await phBasis(t,ids[i])).forEach((p,k)=>nearArray(p,before[i].basis[k],1e-4));
  await t.redo(); for(let i=0;i<ids.length;i++)(await phBasis(t,ids[i])).forEach((p,k)=>nearArray(p,after[i][k],1e-4));
},'Rescale multiplies/divides selected roots about each authored pivot, preserves canonical mesh data, and creates exactly one Undo entry.');

test('Hierarchy and clipboard','rescale empty selection: all roots about world zero and no double child scaling',['scene.rescale'],async t=>{
  const parent=phId(await t.call('scene.create',{type:'group',name:'Root'})),a=await phMesh(t),b=await phMesh(t,phSquare,'Other root');
  await t.call('scene.update',{id:a,parent}); await t.call('transform.apply',{ids:[parent],position:[200,40,-30],coordinates:'world'});
  await t.call('transform.apply',{ids:[b],position:[-300,10,5],coordinates:'world'});
  const ids=[parent,a,b], before=[]; for(const id of ids)before.push(await phBasis(t,id));
  await t.call('scene.select',{ids:[]}); await t.clearHistory(); await t.call('scene.rescale',{factor:10}); const after=[];
  for(let i=0;i<ids.length;i++){
    const basis=await phBasis(t,ids[i]); after.push(basis);
    basis.forEach((p,k)=>nearArray(p,before[i][k].map(v=>v*10),1e-3,'World-zero scaling applies once'));
  }
  assert.deepEqual((await t.scene()).selection.objects,[]); assert.equal((await t.history()).undoDepth,1); await t.undo();
  for(let i=0;i<ids.length;i++)(await phBasis(t,ids[i])).forEach((p,k)=>nearArray(p,before[i][k],1e-4));
  await t.redo(); for(let i=0;i<ids.length;i++)(await phBasis(t,ids[i])).forEach((p,k)=>nearArray(p,after[i][k],1e-3));
  assert.deepEqual((await t.scene()).selection.objects,[]);
},'With empty selection, Rescale applies a global world-zero scale to root placements once, retains empty selection, and has one Undo.');

test('Hierarchy and clipboard','rescale ancestor and child selection: transforms the selected root once',['scene.rescale'],async t=>{
  const root=phId(await t.call('scene.create',{type:'group',name:'Selected root'})), child=await phMesh(t);
  await t.call('scene.update',{id:child,parent:root});
  await t.call('transform.apply',{ids:[root],position:[200,30,-40],coordinates:'world'});
  const pivot=await phWorld(t,root), before=await phBasis(t,child);
  await t.call('scene.select',{ids:[root,child]}); await t.clearHistory(); await t.call('scene.rescale',{factor:10});
  const after=await phBasis(t,child); after.forEach((p,k)=>nearArray(p,before[k].map((v,i)=>pivot[i]+10*(v-pivot[i])),1e-3));
  assert.equal((await t.history()).undoDepth,1); await t.undo(); (await phBasis(t,child)).forEach((p,k)=>nearArray(p,before[k],1e-4));
  await t.redo(); (await phBasis(t,child)).forEach((p,k)=>nearArray(p,after[k],1e-3));
},'Selecting an ancestor and its descendant applies world scaling to selected roots once; the child must not receive the scale twice.');

test('Hierarchy and clipboard','copy/paste: independent descendant geometry, hierarchy and exact history',['edit.copy','edit.paste','mesh.edit'],async t=>{
  const root=phId(await t.call('scene.create',{type:'group',name:'Clipboard root'}));
  const branch=phId(await t.call('scene.create',{type:'group',name:'Clipboard branch',parent:root}));
  const a=await phMesh(t,phTetra,'Original tetra'),b=await phMesh(t,phSquare,'Original sheet');
  await t.call('scene.update',{id:a,parent:root}); await t.call('scene.update',{id:b,parent:branch});
  await t.call('transform.apply',{ids:[root],position:[200,30,-40],rotation:[10,20,30],coordinates:'world'});
  const before=await phSceneState(t), oldHashes=new Set(before.map(o=>o.hash)), originalMesh=await t.mesh(a);
  await t.call('scene.select',{ids:[root]}); await t.clearHistory(); await t.call('edit.copy'); assert.equal((await t.history()).undoDepth,0,'Copy does not alter history');
  await t.call('edit.paste'); const pasted=await phSceneState(t), h=await t.history(), copies=pasted.filter(o=>!oldHashes.has(o.hash));
  assert.equal(copies.length,4,'The entire two-level hierarchy is cloned exactly once');
  assert.equal(copies.filter(o=>o.parent===null).length,1); const copyHashes=new Set(copies.map(o=>o.hash));
  assert.ok(copies.every(o=>o.parent===null||copyHashes.has(o.parent)),'All cloned parent links stay within the clone');
  for(const c of copies){const original=before.find(o=>o.name===c.name);assert.ok(original);c.basis.forEach((p,i)=>nearArray(p,original.basis[i],1e-4));}
  assert.equal(h.undoDepth,1); await t.undo(); assert.deepEqual(await phSceneState(t),before); await t.redo(); assert.deepEqual(await phSceneState(t),pasted);
  const copy=copies.find(o=>o.name==='Original tetra'); assert.ok(copy);
  await t.call('mesh.edit',{id:copy.hash,op:'addPoint',edge:'0:1',t:0.5});
  assert.deepEqual(await t.mesh(a),originalMesh,'Editing pasted geometry must never alter its source');
  assert.equal((await t.mesh(copy.hash)).triangleCount,6); await t.undo(); assert.equal((await t.mesh(copy.hash)).triangleCount,4);
  await t.redo(); assert.equal((await t.mesh(copy.hash)).triangleCount,6); assert.deepEqual(await t.mesh(a),originalMesh);
},'Clipboard copies complete hierarchy with fresh identities and independent geometry; Paste is one Undo, and editing its geometry leaves originals unchanged.');

test('Hierarchy and clipboard','copy/paste: captures geometry at Copy time',['edit.copy','edit.paste'],async t=>{
  const source=await phMesh(t); await t.call('scene.select',{ids:[source]}); await t.call('edit.copy');
  await t.call('mesh.replace',{id:source,vertices:phTetra.vertices.map(v=>v*2),indices:phTetra.indices});
  const copied=phId(await t.call('edit.paste')), topo=phTopology(await t.mesh(copied));
  near(topo.volume,1000000/6,0.1,'Clipboard preserves Copy-time geometry rather than future source edits');
},'Copy is a snapshot of the selected hierarchy and geometry; later source edits must not change what Paste produces.');

for(const [tool,args] of [['scene.group',{ids:[]}],['scene.connect',{ids:[]}],['scene.rescale',{factor:0}],['scene.rescale',{factor:-2}],['scene.rescale',{factor:1000001}]])
  test('Hierarchy and clipboard',`validation: ${tool} ${JSON.stringify(args)}`,[tool],async t=>{await phMesh(t);await t.reject(tool,args);},'Invalid hierarchy/scaling arguments return ok:false before modifying authoring, selection or history.');
// END POLYGON_HIERARCHY_CASES

// BEGIN SPLINE_GENERATOR_CASES
const sgCreate = (t, type, name, extra = {}) => t.call('scene.create', {type, name, ...extra});
async function sgEditable(t, shape = 'square') {
  const node = await sgCreate(t, shape, 'Editable ' + shape,
    shape === 'square' ? {params: {'side 1': 100, 'side 2': 100}} : {params: {diameter: 100}});
  const converted = await t.call('scene.convert', {id: node.hash});
  assert.ok(converted.hash, 'Make Editable returns the actual new editable owner');
  const cage = await t.spline(converted.hash);
  assert.equal(cage.editable, true, 'Spline fixture must target the editable result, not its retained disabled source');
  return converted.hash;
}
const sgCage = async (t, id) => (await t.spline(id)).data;
const sgMeshState = mesh => ({vertices: mesh.vertices, faces: mesh.faces,
  vertexCount: mesh.vertexCount, triangleCount: mesh.triangleCount});
async function sgRoundtrip(t, mutate, observe, verify) {
  const before = await observe();
  await t.clearHistory();
  const response = await mutate();
  const after = await observe();
  assert.equal((await t.history()).undoDepth, 1, 'One accepted edit must create exactly one Undo entry');
  await t.undo();
  assert.deepEqual(await observe(), before, 'Undo must restore exact prior authoring/geometry');
  assert.equal((await t.history()).undoDepth, 0, 'One Undo must completely consume this edit');
  await t.redo();
  assert.deepEqual(await observe(), after, 'Redo must restore exact edited authoring/geometry');
  if (verify) await verify(after, before, response);
  return {before, after, response};
}
const sgBox = (min = [0, 0, 0], size = [100, 100, 100]) => ({
  vertices: [[0,0,0],[1,0,0],[1,1,0],[0,1,0],[0,0,1],[1,0,1],[1,1,1],[0,1,1]]
    .flatMap(p => p.map((v, k) => min[k] + size[k] * v)),
  indices: [0,2,1,0,3,2,4,5,6,4,6,7,0,1,5,0,5,4,3,7,6,3,6,2,0,4,7,0,7,3,1,2,6,1,6,5]
});
const sgTetra = {vertices: [0,0,0,100,0,0,0,100,0,0,0,100], indices: [0,2,1,0,1,3,0,3,2,1,2,3]};
async function sgMesh(t, name, data = sgBox()) {
  const result = await t.call('mesh.create', {name, ...data});
  return result.hash ?? result.guid ?? result.entity;
}
function sgBounds(points) {
  assert.ok(points.length, 'Bounds require real vertices');
  for (const p of points) assert.ok(p.length === 3 && p.every(Number.isFinite), 'All coordinates must be finite');
  return {min: [0,1,2].map(k => Math.min(...points.map(p => p[k]))),
    max: [0,1,2].map(k => Math.max(...points.map(p => p[k])))};
}
function sgAnalyze(mesh, {closed = true} = {}) {
  assert.equal(mesh.vertices.length, mesh.vertexCount, 'Fixture must fit the untruncated inspection');
  assert.equal(mesh.faces.length, mesh.triangleCount, 'All output triangles must be inspected');
  const vertices = new Map(mesh.vertices.map(v => [v.id, v.position]));
  const edges = new Map();
  let volume = 0;
  const cross = (a,b) => [a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]];
  const dot = (a,b) => a.reduce((s,v,i) => s+v*b[i],0);
  for (const face of mesh.faces) {
    assert.equal(face.vertices.length, 3);
    const p = face.vertices.map(id => vertices.get(id));
    assert.ok(p.every(v => v?.length === 3 && v.every(Number.isFinite)), 'Valid finite triangle vertices');
    const normal = cross(p[1].map((v,i)=>v-p[0][i]), p[2].map((v,i)=>v-p[0][i]));
    assert.ok(Math.hypot(...normal)>1e-8, 'No zero-area output triangle');
    volume += dot(p[0],cross(p[1],p[2]))/6;
    for(let i=0;i<3;i++) {
      const a=p[i].join(','),b=p[(i+1)%3].join(','),key=a<b?a+'|'+b:b+'|'+a;
      const e=edges.get(key)??{count:0,direction:0};e.count++;e.direction+=a<b?1:-1;edges.set(key,e);
    }
  }
  for(const [key,e] of edges) {
    assert.ok(e.count<=2, 'Non-manifold edge: '+key);
    if(closed) assert.equal(e.count,2,'Closed solid edge has exactly two incident triangles: '+key);
    if(e.count===2) assert.equal(e.direction,0,'Shared edge must have opposite directed incidences: '+key);
  }
  return {volume:Math.abs(volume),bounds:sgBounds([...vertices.values()])};
}
async function sgExportSurface(t) {
  // STL is a real settled occurrence export, not an inference from source-only
  // mesh.inspect. Parsing is entirely in memory and writes no fixture files.
  const out=await t.call('scene.export',{format:'stl',includeData:true});
  const bytes=Buffer.from(out.base64,'base64');
  assert.equal(bytes.length,out.bytes);assert.ok(bytes.length>=84);
  const triangles=bytes.readUInt32LE(80);assert.equal(bytes.length,84+triangles*50);
  const faces=[],points=[];
  for(let f=0;f<triangles;f++) {
    const p=[];
    for(let v=0;v<3;v++) {
      const xyz=[0,1,2].map(k=>bytes.readFloatLE(84+50*f+12+12*v+4*k));
      assert.ok(xyz.every(Number.isFinite),'Exported occurrence contains finite coordinates');
      p.push(xyz);points.push(xyz);
    }
    faces.push(p.map(p=>p.join(',')).sort().join('|'));
  }
  return {triangles,bounds:sgBounds(points),faces:faces.sort()};
}

test('Splines','replace point chain and restore cage history',['spline.replace','spline.inspect'],async t=>{
  const id=await sgEditable(t,'circle'),points=[[0,0,0],[100,0,0],[100,100,0]];
  await sgRoundtrip(t,()=>t.call('spline.replace',{id,data:points}),()=>sgCage(t,id),after=>{
    assert.deepEqual(Object.values(after.vertices),points);
    assert.equal(Object.keys(after.segments).length,2);
    assert.equal(after.sequences.length,1);assert.equal(after.sequences[0].closed,false);
  });
},'spline.replace changes the editable cage in one exact Undo/Redo transaction.');

test('Splines','replace structured cage preserves IDs handles and closed sequence',['spline.replace','spline.inspect'],async t=>{
  const id=await sgEditable(t,'circle'),data=structuredClone(await sgCage(t,id));
  const first=Object.keys(data.vertices)[0];data.vertices[first][0]+=7;
  await sgRoundtrip(t,()=>t.call('spline.replace',{id,data}),()=>sgCage(t,id),after=>{
    assert.deepEqual(after,data,'Structured replacement must preserve supplied graph, handles and sequence closure');
  });
},'frame_ai_tools.cpp advertises replacement from a structured data object; authored vertices, segments, handles and sequence order must survive, rather than flattening every numeric token.');

test('Splines','replace rejects incomplete point tuples without mutation',['spline.replace'],async t=>{
  const id=await sgEditable(t);await t.reject('spline.replace',{id,data:[[0,0,0],[100,0,0],[9]]},()=>sgCage(t,id));
},'Malformed structured/point data must reject before authoring or history changes.');

test('Splines','delete degree-two vertex dissolves closed sequence',['spline.delete','spline.inspect'],async t=>{
  const id=await sgEditable(t),before=await sgCage(t,id),key=Object.keys(before.vertices)[1];
  await sgRoundtrip(t,()=>t.call('spline.delete',{id,vertices:[1]}),()=>sgCage(t,id),after=>{
    assert.equal(Object.keys(after.vertices).length,3);assert.equal(Object.keys(after.segments).length,3);
    assert.ok(!(key in after.vertices));assert.ok(after.sequences.some(s=>s.closed));
  });
},'AGENTS.md Component Delete: degree-two spline vertices dissolve between surviving endpoints and preserve closed sequence order.');

test('Splines','delete one segment opens loop and preserves remaining control positions',['spline.delete'],async t=>{
  const id=await sgEditable(t);
  await sgRoundtrip(t,()=>t.call('spline.delete',{id,segments:[0]}),()=>sgCage(t,id),(after,before)=>{
    assert.equal(Object.keys(after.segments).length,3);
    assert.deepEqual(after.vertices,before.vertices);assert.ok(after.sequences.every(s=>!s.closed));
  });
},'Explicit segment deletion removes only that edge, opens the loop, and restores exactly through history.');

test('Splines','delete last segment removes owner in the same transaction',['spline.delete','spline.replace'],async t=>{
  const id=await sgEditable(t);await t.call('spline.replace',{id,data:[[0,0,0],[100,0,0]]});
  await t.clearHistory();await t.call('spline.delete',{id,segments:[0]});
  assert.ok(!(await t.scene()).objects.some(n=>n.hash===id),'Last-segment deletion must remove the spline source');
  assert.equal((await t.history()).undoDepth,1);await t.undo();assert.equal((await t.spline(id)).segments,1);
  await t.redo();assert.ok(!(await t.scene()).objects.some(n=>n.hash===id));
},'AGENTS.md Component Delete explicitly requires deleting the last spline segment to remove its source in the same transaction.');

for(const named of [false,true]) test('Splines',`border toggles only requested ${named?'named':'numeric'} segment with history`,['spline.border'],async t=>{
  const id=await sgEditable(t),data=await sgCage(t,id),key=Object.keys(data.segments)[0];
  await sgRoundtrip(t,()=>t.call('spline.border',{id,segments:[named?key:0],enabled:true}),()=>sgCage(t,id),(after,before)=>{
    assert.equal(after.segments[key].boundary,true,'Requested segment receives Border');
    for(const k of Object.keys(before.segments).filter(k=>k!==key))assert.deepEqual(after.segments[k],before.segments[k],'Unrequested edge remains unchanged');
    assert.deepEqual(after.vertices,before.vertices);
  });
},'Border affects exactly the requested segment, whether addressed by its registered numeric index or authored string ID.');

test('Splines','border rejects unknown segment rather than modifying every edge',['spline.border'],async t=>{
  const id=await sgEditable(t);await t.reject('spline.border',{id,segments:['missing-edge'],enabled:true},()=>sgCage(t,id));
},'Unknown component references must be rejected before mutation; they cannot mean all components.');

test('Splines','lineCut splits two crossing edges and exact Undo Redo',['spline.lineCut'],async t=>{
  const id=await sgEditable(t);
  await sgRoundtrip(t,()=>t.call('spline.lineCut',{id,line:[[50,-10,0],[50,110,0]],useSelection:false}),()=>sgCage(t,id),(after,before,r)=>{
    assert.equal(r.cuts,2);assert.equal(Object.keys(after.vertices).length,6);assert.equal(Object.keys(after.segments).length,7,'Two subdivided edges and one interior joining segment');
    for(const [k,p] of Object.entries(before.vertices))nearArray(after.vertices[k],p);
    const added=Object.entries(after.vertices).filter(([k])=>!(k in before.vertices)).map(([,v])=>v).sort((a,b)=>a[1]-b[1]);
    // Projected cubic intersections are numerical: require 2 micrometres on
    // this 100 mm profile while preserving every original endpoint exactly.
    nearArray(added[0],[50,0,0],0.002);nearArray(added[1],[50,100,0],0.002);
    const newIds=Object.keys(after.vertices).filter(k=>!(k in before.vertices));
    assert.equal(Object.values(after.segments).filter(s=>newIds.includes(s.a)&&newIds.includes(s.b)).length,1,'One interior segment joins the crossing vertices');
  });
},'Spline Line Cut uses finite projected cubics and preserves existing control positions while introducing exact crossing points.');

test('Splines','lineCut obeys explicit segment restriction',['spline.lineCut'],async t=>{
  const id=await sgEditable(t),before=await sgCage(t,id);
  const segments=Object.values(before.segments),index=segments.findIndex(s=>before.vertices[s.a][1]===0&&before.vertices[s.b][1]===0);
  assert.ok(index>=0);await t.clearHistory();
  const r=await t.call('spline.lineCut',{id,line:[[50,-10,0],[50,110,0]],segments:[index],useSelection:false});
  assert.equal(r.cuts,1,'Only explicitly restricted edge may be split');assert.equal((await t.spline(id)).segments,5);
},'AGENTS.md Spline Line Cut: an edge restriction subdivides those edges only.');

test('Splines','missed lineCut creates no history',['spline.lineCut'],async t=>{
  const id=await sgEditable(t),before=await sgCage(t,id);await t.clearHistory();
  const r=await t.call('spline.lineCut',{id,line:[[150,-10,0],[150,110,0]],useSelection:false});
  assert.equal(r.cuts,0);assert.deepEqual(await sgCage(t,id),before);assert.equal((await t.history()).undoDepth,0,'Missed cut is a no-op');
},'AGENTS.md Spline Line Cut: missed cuts create no history.');

test('Splines','outline one edge adds only its offset copy',['spline.outline'],async t=>{
  const id=await sgEditable(t);
  await sgRoundtrip(t,()=>t.call('spline.outline',{id,distance:10,segments:[0]}),()=>sgCage(t,id),(after,before,r)=>{
    assert.equal(r.addedSegments,1);assert.equal(Object.keys(after.vertices).length,6);assert.equal(Object.keys(after.segments).length,5);
    for(const [k,p] of Object.entries(before.vertices))assert.deepEqual(after.vertices[k],p);
    const original=Object.values(before.segments)[0],p=[before.vertices[original.a],before.vertices[original.b]];
    const added=Object.entries(after.vertices).filter(([k])=>!(k in before.vertices)).map(([,v])=>v);
    for(let i=0;i<2;i++)near(Math.hypot(...added[i].map((v,k)=>v-p[i][k])),10,1e-5,'Offset distance');
  });
},'Outline respects explicit selected edges, preserves unrelated cage geometry and uses the requested physical distance.');

test('Splines','inner outline connects original and offset loops into quad ring',['spline.outline','spline.inspect'],async t=>{
  const id=await sgEditable(t);await t.call('spline.outline',{id,distance:10,segments:[0,1,2,3],inner:true});
  const after=await t.spline(id);assert.equal(after.vertices,8);assert.equal(after.segments,12,'Two loops plus four connecting edges');
  assert.equal(after.cells,4,'Inner outline creates four ring cells');
},'AGENTS.md Outline: Shift/inner adds connecting rings; the native tool description also promises an inner/connect quad ring.');

test('Splines','rebuild refreshes real patch surface without authoring or history changes',['spline.rebuild'],async t=>{
  const id=await sgEditable(t),patch=await sgCreate(t,'spline_patch','Patch',{inputs:[id],params:{subdiv:2}});
  const before=await sgCage(t,id);await t.clearHistory();await t.call('spline.rebuild',{id:patch.hash});
  assert.deepEqual(await sgCage(t,id),before);assert.equal((await t.history()).undoDepth,0);
  const mesh=await t.mesh(patch.hash);assert.ok(mesh.triangleCount>0);sgAnalyze(mesh,{closed:false});
  const b=sgBounds(mesh.vertices.map(v=>v.position));nearArray(b.min,[0,0,0]);nearArray(b.max,[100,100,0]);
},'spline.rebuild evaluates the current cage as a live surface without changing authored controls or creating an edit.');

for(const action of ['hard','soft','smooth'])test('Splines',`tangents ${action} changes only requested star and exact history`,['spline.tangents'],async t=>{
  const id=await sgEditable(t,action==='hard'?'circle':'square'),data=await sgCage(t,id),key=Object.keys(data.vertices)[1];
  await sgRoundtrip(t,()=>t.call('spline.tangents',{id,vertices:[key],action}),()=>sgCage(t,id),(after,before)=>{
    assert.deepEqual(after.vertices,before.vertices);
    const handles=[];
    for(const [k,s] of Object.entries(after.segments)) {
      if(s.a===key)handles.push(s.ha);else assert.deepEqual(s.ha,before.segments[k].ha);
      if(s.b===key)handles.push(s.hb);else assert.deepEqual(s.hb,before.segments[k].hb);
    }
    assert.equal(handles.length,2);
    if(action==='hard')assert.ok(handles.flat().every(v=>v===0));
    else {
      assert.ok(handles.every(v=>Math.hypot(...v)>0));
      near(handles[0].reduce((s,v,i)=>s+v*handles[1][i],0)/(Math.hypot(...handles[0])*Math.hypot(...handles[1])),-1,1e-7,'Automatic opposite tangent alignment');
    }
  });
},'Hard/Soft affect only the chosen vertex star. Native smooth is the supported automatic tangent action; point positions and other incident endpoints stay unchanged.');

for(const action of ['hard','soft'])test('Splines',`repeated ${action} tangent action creates no Undo`,['spline.tangents'],async t=>{
  const id=await sgEditable(t),vertices=Object.keys((await t.spline(id)).data.vertices);
  await t.call('spline.tangents',{id,vertices,action});const before=await sgCage(t,id);await t.clearHistory();
  await t.call('spline.tangents',{id,vertices,action});assert.deepEqual(await sgCage(t,id),before);assert.equal((await t.history()).undoDepth,0);
},'No-op tangent operations must not create chronological history entries.');

test('Splines','unsupported auto action rejects and leaves cage unchanged',['spline.tangents'],async t=>{
  const id=await sgEditable(t);await t.reject('spline.tangents',{id,vertices:[0],action:'auto'},()=>sgCage(t,id));
},'The registered native action enum is equal|hard|smooth|break|soft. Automatic behavior is covered through smooth; auto is not a supported alias and must reject without mutation.');

test('Splines','out-of-range tangent index rejects before changing all stars',['spline.tangents'],async t=>{
  const id=await sgEditable(t);await t.reject('spline.tangents',{id,vertices:[999],action:'soft'},()=>sgCage(t,id));
},'Invalid numeric component references must reject; an empty filtered list cannot silently select every vertex.');

test('CAD generators','bevel one spline corner keeps unrelated corners and exact history',['geometry.bevel'],async t=>{
  const id=await sgEditable(t);
  await sgRoundtrip(t,()=>t.call('geometry.bevel',{id,size:10,vertices:[0],round:true}),()=>sgCage(t,id),(after,before)=>{
    assert.equal(Object.keys(after.vertices).length,5);assert.equal(Object.keys(after.segments).length,5);
    for(const k of Object.keys(before.vertices).slice(1))assert.deepEqual(after.vertices[k],before.vertices[k]);
    const newEdge=Object.entries(after.segments).find(([k])=>!(k in before.segments))?.[1];assert.ok(newEdge);
    assert.ok(Math.hypot(...newEdge.ha)>0&&Math.hypot(...newEdge.hb)>0,'Rounded corner has real nonzero handles');
  });
},'AGENTS.md Bevel uses the selected spline vertex domain, rounds its degree-two corner and preserves unrelated geometry in one Undo.');

test('CAD generators','polygon bevel is unavailable and cannot substitute subdivision',['geometry.bevel'],async t=>{
  const id=await sgMesh(t,'Polygon');await t.reject('geometry.bevel',{id,size:10,edges:[[0,1]],round:true},()=>t.mesh(id));
},'AGENTS.md Bevel explicitly says Polygon Bevel is currently unavailable. A polygon request must reject without replacing the mesh by subdivision.');

test('CAD generators','negative bevel size rejects without changing cage',['geometry.bevel'],async t=>{
  const id=await sgEditable(t);await t.reject('geometry.bevel',{id,size:-1,vertices:[0]},()=>sgCage(t,id));
},'geometry.bevel requires a finite size greater than zero and validates before mutation.');

for(const op of ['union','subtract','intersect'])test('CAD generators',`boolean ${op} has analytic volume and closed manifold topology`,['scene.create','mesh.inspect'],async t=>{
  const a=await sgMesh(t,'Operand A'),b=await sgMesh(t,'Operand B',sgBox([50,25,25]));
  await t.clearHistory();const generator=await sgCreate(t,'boolean','Boolean '+op,{inputs:[a,b],params:{op}});
  const mesh=await t.mesh(generator.hash),overlap=50*75*75;
  assert.ok(mesh.triangleCount>0);const analyzed=sgAnalyze(mesh);
  near(analyzed.volume,op==='union'?2e6-overlap:op==='subtract'?1e6-overlap:overlap,20,'Independent signed tetrahedral volume');
  assert.equal((await t.history()).undoDepth,1);const after=sgMeshState(mesh);
  await t.undo();assert.ok(!(await t.scene()).objects.some(o=>o.hash===generator.hash));
  await t.redo();assert.deepEqual(sgMeshState(await t.mesh(generator.hash)),after,'Boolean Redo restores exact topology and coordinates');
},'Boolean is an ordered live generator. Union/subtraction/intersection must match analytic overlapping boxes and preserve watertight oriented topology; creation is one Undo.');

test('CAD generators','disjoint boolean intersection publishes empty output',['scene.create','mesh.inspect','diagnostics.replicas'],async t=>{
  const a=await sgMesh(t,'Operand A'),b=await sgMesh(t,'Operand B',sgBox([200,0,0]));
  const node=await sgCreate(t,'boolean','Empty intersection',{inputs:[a,b],params:{op:'intersect'}});
  const response=await t.raw('mesh.inspect',{id:node.hash,topology:true});
  // An empty result may retire its mesh allocation. Observe that it emits no
  // occurrences, rather than requiring an artificial zero-sized mesh resource.
  if(response.ok) {
    const mesh=decodeNativeEnvelope('mesh.inspect',response);assert.equal(mesh.triangleCount,0);assert.equal(mesh.vertices.length,0);
  } else assert.equal(response.message,'Entity has no polygon mesh');
  assert.equal((await t.call('diagnostics.replicas',{id:node.hash})).occurrences,0,'Valid empty result consumes operands and emits no geometry');
  assert.equal((await t.scene()).objects.find(o=>o.hash===node.hash)?.enabled,true,'Valid empty result stays an enabled Boolean');
},'A disjoint intersection is a valid empty Boolean, not a stale operand, failed generator, or fallback concatenation.');

test('CAD generators','invalid boolean operation rejects before hierarchy mutation',['scene.create'],async t=>{
  const a=await sgMesh(t,'Operand A'),b=await sgMesh(t,'Operand B',sgBox([50,25,25]));
  await t.reject('scene.create',{type:'boolean',inputs:[a,b],params:{op:'xor'}});
},'Only union/subtract/intersect are supported; unknown API enum values must reject before creating or reparenting nodes.');

test('Live propagation','unite source edit updates volume bounds and exact Undo Redo',['scene.create','mesh.replace','mesh.inspect'],async t=>{
  const source=await sgMesh(t,'Unite source'),node=await sgCreate(t,'unite','Unite',{inputs:[source],params:{resolution:24,smoothing:0,optimize:0,fast:true}});
  const first=await t.mesh(node.hash);assert.ok(first.triangleCount>0);near(sgAnalyze(first).volume,1e6,5e4,'Initial Unite volume');
  await sgRoundtrip(t,()=>t.call('mesh.replace',{id:source,...sgBox([0,0,0],[150,100,100])}),
    async()=>sgMeshState(await t.mesh(node.hash)),async()=>{
      const result=sgAnalyze(await t.mesh(node.hash));near(result.volume,1.5e6,7.5e4,'Updated Unite volume');near(result.bounds.max[0],150,5,'Updated Unite extent');
    });
},'Unite evaluates current enabled child surfaces in owner-local coordinates; source edits and history republish its geometry. A box has analytic closed volume.');

for(const type of ['instance','cloner','symmetry'])test('Live propagation',`${type} republishes source topology and bounds with exact Undo Redo`,['scene.create','mesh.replace','scene.export','diagnostics.replicas'],async t=>{
  const source=await sgMesh(t,'Replica source',sgTetra);
  const options=type==='instance'?{params:{object:source}}:type==='cloner'?
    {inputs:[source],params:{type:'linear',count:3,'count y':1,'count z':1,'spacing x':300}}:
    {inputs:[source],params:{X:true,Y:false,Z:false,weld:false}};
  const node=await sgCreate(t,type,'Replica '+type,options),copies=type==='cloner'?3:2;
  const first=await sgExportSurface(t);assert.equal(first.triangles,4*copies,'Export contains every source/occurrence exactly once');
  const replicas=await t.call('diagnostics.replicas',{id:node.hash});assert.ok(replicas.hasActiveGenerators);
  await sgRoundtrip(t,()=>t.call('mesh.replace',{id:source,...sgBox([0,0,0],[180,100,100])}),()=>sgExportSurface(t),(after,before)=>{
    assert.equal(after.triangles,12*copies,'Every evaluated occurrence must use the new source topology');
    assert.notDeepEqual(after.bounds,before.bounds,'Actual occurrence bounds must respond to source coordinates');
  });
},'AGENTS.md generator/replica publication: Instance, Cloner and Symmetry share source geometry and refresh all occurrences. Independent STL observations verify actual repeated surfaces, topology and bounds after source edit and Undo/Redo.');

for(const type of ['extrude','lathe','sweep','spline_patch'])test('Live propagation',`${type} reevaluates edited profile and restores geometry through history`,['scene.create','scene.update','mesh.inspect'],async t=>{
  const profile=await sgCreate(t,'square','Live profile',{params:{'side 1':100,'side 2':100}}),inputs=[profile.hash];
  if(type==='sweep')inputs.push((await sgCreate(t,'helix','Sweep path',{params:{turns:1,pitch:150,'start diameter':200,'end diameter':200}})).hash);
  const params=type==='extrude'?{offset:30,'start fillet':0,'end fillet':0}:type==='lathe'?{segments:16}:type==='spline_patch'?{subdiv:2}:{};
  const node=await sgCreate(t,type,'Live '+type,{inputs,params});
  const before=await t.mesh(node.hash);assert.ok(before.triangleCount>0,'Generator has real initial surface');
  await sgRoundtrip(t,()=>t.call('scene.update',{id:profile.hash,params:{'side 1':140}}),
    async()=>sgMeshState(await t.mesh(node.hash)),(after,prior)=>{
      assert.ok(after.triangleCount>0);const bounds=sgBounds(after.vertices.map(v=>v.position));
      assert.notDeepEqual(bounds,sgBounds(prior.vertices.map(v=>v.position)),'Edited profile changes actual generated bounds');
      assert.notDeepEqual(after.vertices,prior.vertices,'Generated coordinates must change');
    });
},'Live CAD generators evaluate current profile cages; source parameter edits propagate to output coordinates and bounds, and one Undo restores the prior generated topology.');

test('Live propagation','boolean operand edit refreshes output and exact topology history',['scene.create','mesh.replace','mesh.inspect'],async t=>{
  const a=await sgMesh(t,'Operand A'),b=await sgMesh(t,'Operand B',sgBox([50,25,25]));
  const node=await sgCreate(t,'boolean','Live Boolean',{inputs:[a,b],params:{op:'union'}});
  await sgRoundtrip(t,()=>t.call('mesh.replace',{id:b,...sgBox([200,0,0])}),async()=>sgMeshState(await t.mesh(node.hash)),async(after,before)=>{
    const actual=sgAnalyze(await t.mesh(node.hash));near(actual.volume,2e6,20);
    nearArray(actual.bounds.max,[300,100,100],1e-4);assert.notDeepEqual(after,before);
  });
},'Boolean reads current source geometry on ordinary edits. Moving an operand to disjoint coordinates yields two closed boxes and exact history restoration.');

test('CAD generators','target aims constrained positive X and disable restores authored orientation',['scene.create','scene.update','transform.apply'],async t=>{
  const owner=await sgCreate(t,'group','Constrained owner'),marker=await sgCreate(t,'group','Positive X marker',{parent:owner.hash});
  await t.call('transform.apply',{ids:[marker.hash],position:[100,0,0]});
  await t.call('scene.select',{ids:[],mode:'object'});
  const target=await sgCreate(t,'target','Aim locator',{params:{object:owner.hash}});
  await t.call('transform.apply',{ids:[target.hash],position:[0,100,0]});
  const observe=async()=>{const s=await t.scene();return [owner.hash,marker.hash,target.hash].map(id=>({id,pos:s.objects.find(o=>o.hash===id).pos}));};
  nearArray((await observe())[1].pos,[0,0.1,0],1e-7,'Child on constrained +X aims at target');
  await t.clearHistory();await t.call('scene.update',{id:target.hash,enabled:false});
  nearArray((await observe())[1].pos,[0.1,0,0],1e-7,'Disable immediately restores authored frame');
  assert.equal((await t.history()).undoDepth,1);await t.undo();
  nearArray((await observe())[1].pos,[0,0.1,0],1e-7,'Undo restores constrained orientation');
  await t.redo();nearArray((await observe())[1].pos,[0.1,0,0],1e-7,'Redo restores authored orientation');
},'AGENTS.md Target aligns the constrained object pivot +X by shortest rotation; disabling restores authored orientation. Marker child positions independently expose the evaluated orientation.');

test('CAD generators','target self-cycle rejects before changing reference',['scene.create','scene.update'],async t=>{
  await t.call('scene.select',{ids:[]});const node=await sgCreate(t,'target','Target');
  await t.reject('scene.update',{id:node.hash,params:{object:node.hash}});
},'AGENTS.md Views/selection: reject target and hierarchy cycles before mutation.');

test('CAD generators','quadPatch enable publishes real cage and disabling restores source',['shader.quadPatch','mesh.inspect'],async t=>{
  const id=await sgMesh(t,'Quad source'),before=sgMeshState(await t.mesh(id));
  await t.call('shader.quadPatch',{id,enabled:true,cells:24});
  const status=await t.call('shader.quadPatch',{id});assert.equal(status.enabled,true);assert.equal(status.cells,24);
  assert.ok(status.outCells>0&&status.outVerts>0,'Tag must publish real evaluated cage counts');
  const live=await t.mesh(id);assert.ok(live.triangleCount>0);sgAnalyze(live);
  await t.call('shader.quadPatch',{id,enabled:false});assert.equal((await t.call('shader.quadPatch',{id})).enabled,false);
  assert.deepEqual(sgMeshState(await t.mesh(id)),before,'Removing non-destructive shader restores exact canonical source');
},'shader.quadPatch is a live non-destructive tag with an actual output cage. Disabling restores source geometry without copied scene nodes.');

test('CAD generators','quadPatch tag authoring participates in unified Undo Redo',['shader.quadPatch'],async t=>{
  const id=await sgMesh(t,'Quad history');
  await sgRoundtrip(t,()=>t.call('shader.quadPatch',{id,enabled:true,cells:24}),async()=>{
    const q=await t.call('shader.quadPatch',{id});return {enabled:q.enabled,cells:q.cells,geometry:sgMeshState(await t.mesh(id))};
  });
},'Unified chronological history covers authoring/tag edits. Enabling Quad Patch is one undoable edit and restores the original geometry on Undo.');

test('CAD generators','quadPatch inspection creates no history',['shader.quadPatch'],async t=>{
  const id=await sgMesh(t,'Quad inspect');await t.clearHistory();const first=await t.call('shader.quadPatch',{id}),second=await t.call('shader.quadPatch',{id});
  assert.deepEqual(second,first);assert.equal(first.enabled,false);assert.equal((await t.history()).undoDepth,0);
},'Omitting enabled inspects Quad Patch; repeated read-only inspection has no authoring or history effect.');

test('CAD generators','quadPatch rejects negative cell count before tag creation',['shader.quadPatch'],async t=>{
  const id=await sgMesh(t,'Quad validation');await t.reject('shader.quadPatch',{id,enabled:true,cells:-1});
},'Invalid API numeric domains must reject before mutation; negative cells cannot silently clamp into an authored tag.');
// END SPLINE_GENERATOR_CASES

// BEGIN TAG_APPEARANCE_CASES
const taTriangle = {vertices: [0, 0, 0, 100, 0, 0, 0, 100, 0], indices: [0, 1, 2]};
const taSquare = {vertices: [0, 0, 0, 100, 0, 0, 100, 100, 0, 0, 100, 0], indices: [0, 1, 2, 0, 2, 3]};
const taSquareUvs = [[[0, 0], [1, 0], [1, 1]], [[0, 0], [1, 1], [0, 1]]];
// Valid 1x1 RGBA PNG: filter byte 0 followed by opaque white; all chunk CRCs verified.
const taPixelPng = 'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAAC0lEQVR4nGP4DwQACfsD/fteaysAAAAASUVORK5CYII=';
async function taMesh(t, data = taTriangle) {
  return (await t.call('mesh.create', {name: 'Material and tag fixture', ...data})).id;
}
async function taSpline(t) {
  const id = (await t.call('spline.create', {kind: 'arc'})).entity;
  await t.call('spline.replace', {id, data: [[0, 1000, 0], [1000, 1000, 0], [2000, 1000, 0]]});
  return id;
}
async function taMaterial(t, name = 'Paint') {
  if ((await t.scene()).materialCount === 0) await t.call('material.create', {name: 'Default'});
  return t.call('material.create', {name, params: {h: 190, s: 75, l: 45, rough: 30, metal: 20}});
}
async function taGeometry(t, id) {
  const m = await t.mesh(id);
  return {vertices: m.vertices, faces: m.faces, logicalVertices: m.logicalVertices,
    vertexCount: m.vertexCount, triangleCount: m.triangleCount, topology: m.topology};
}
async function taMorphFixture(t) {
  const id = await taMesh(t);
  await t.call('morph.edit', {id, action: 'create'});
  await t.call('tag.set', {ids: [id], kind: 'morph', enabled: false});
  await t.call('mesh.replace', {id, vertices: [0, 0, 100, 100, 0, 100, 0, 100, 100], indices: [0, 1, 2]});
  await t.call('morph.edit', {id, action: 'addPose', name: 'Lift'});
  await t.call('mesh.replace', {id, vertices: [200, 0, 0, 300, 0, 0, 200, 100, 0], indices: [0, 1, 2]});
  await t.call('morph.edit', {id, action: 'addPose', name: 'Slide'});
  await t.call('tag.set', {ids: [id], kind: 'morph', enabled: true});
  await t.call('morph.edit', {id, action: 'weights', values: {Lift: 0, Slide: 0}});
  return id;
}
async function taPhysicsFixture(t) {
  const id = await taSpline(t);
  await t.call('physics.configure', {id, enabled: true, gravity: [0, -9.81, 0],
    stiffness: 0, bendStiffness: 0, followStiffness: 0});
  return id;
}

test('Tags and morph', 'tag inventory reports the supported kinds and zero initial counts',
  ['tag.list'], async t => {
    const state = await t.call('tag.list');
    assert.deepEqual([...state.kinds].sort(), ['curvature', 'material', 'morph', 'physics']);
    for (const kind of state.kinds) assert.equal(state[kind], 0, `${kind} initial count`);
    assert.equal((await t.history()).undoDepth, 0);
  }, 'tag.list exposes the registered morph, physics, curvature and material tag families without changing history.');

for (const kind of ['morph', 'physics', 'curvature']) {
  test('Tags and morph', `tag.set/read round-trip ${kind} creation, configuration and disabling`,
    ['tag.list', 'tag.set', 'tag.read'], async t => {
      const id = kind === 'physics' ? await taSpline(t) : await taMesh(t);
      assert.equal((await t.call('tag.read', {ids: [id], kind})).items[0].present, false);
      const geometry = kind === 'physics' ? (await t.spline(id)).data : await taGeometry(t, id);
      await t.call('tag.set', {ids: [id], kind, enabled: true, ...(kind === 'curvature' ? {params: {angle: 25}} : {})});
      const item = (await t.call('tag.read', {ids: [id], kind})).items[0];
      assert.equal(item.present, true);
      assert.equal(kind === 'curvature' ? item.retopology : item.enabled, true);
      if (kind === 'curvature') near(item.angleDeg, 25);
      assert.equal((await t.call('tag.list'))[kind], 1);
      await t.call('tag.set', {ids: [id], kind, enabled: false});
      const disabled = (await t.call('tag.read', {ids: [id], kind})).items[0];
      assert.equal(kind === 'curvature' ? disabled.retopology : disabled.enabled, false);
      assert.equal((await t.call('tag.list'))[kind], 1, 'disabling retains the authored tag');
      assert.deepEqual(kind === 'physics' ? (await t.spline(id)).data : await taGeometry(t, id), geometry);
    }, 'All three tag.set/tag.read-supported kinds retain their authored values; disabling does not remove a tag or edit geometry.');

  test('Tags and morph', `tag.set ${kind} participates in unified Undo/Redo`,
    ['tag.set', 'tag.read', 'edit.history'], async t => {
      const id = kind === 'physics' ? await taSpline(t) : await taMesh(t);
      const before = await t.call('tag.read', {ids: [id], kind});
      await t.clearHistory();
      await t.call('tag.set', {ids: [id], kind, enabled: true});
      const after = await t.call('tag.read', {ids: [id], kind});
      assert.equal((await t.history()).undoDepth, 1, 'one authored tag edit must create one history entry');
      await t.undo();
      assert.deepEqual(await t.call('tag.read', {ids: [id], kind}), before);
      await t.redo();
      assert.deepEqual(await t.call('tag.read', {ids: [id], kind}), after);
    }, 'AGENTS.md unified history covers UI authoring and tags; one tag creation must be exactly reversible.');
}

test('Tags and morph', 'tag.set rejects an unknown tag kind atomically', ['tag.set'], async t => {
  const id = await taMesh(t);
  await t.reject('tag.set', {ids: [id], kind: 'not-a-tag', enabled: true});
});
test('Tags and morph', 'tag.set rejects an empty owner list atomically', ['tag.set'], async t => {
  await taMesh(t);
  await t.reject('tag.set', {ids: [], kind: 'morph', enabled: true});
});
test('Tags and morph', 'tag.set validates every owner before creating the first tag', ['tag.set', 'tag.read'], async t => {
  const id = await taMesh(t);
  await t.reject('tag.set', {ids: [id, 999999], kind: 'morph', enabled: true},
    () => t.call('tag.read', {ids: [id], kind: 'morph'}));
}, 'Invalid arguments must return ok:false without mutating earlier valid owners in the same list.');
test('Tags and morph', 'tag.read rejects unsupported kinds without mutation', ['tag.read'], async t => {
  const id = await taMesh(t);
  await t.reject('tag.read', {ids: [id], kind: 'not-a-tag'});
});
test('Tags and morph', 'tag.set physics configuration is observable through tag.read and physics.inspect',
  ['tag.set', 'tag.read', 'physics.inspect'], async t => {
    const id = await taSpline(t);
    await t.call('tag.set', {ids: [id], kind: 'physics', enabled: true, params: {damping: 0.9}});
    near((await t.call('tag.read', {ids: [id], kind: 'physics'})).items[0].damping, 0.9, 1e-8,
      'tag.set params.damping');
    near((await t.call('physics.inspect', {id})).damping, 0.9, 1e-8, 'physics inspector damping');
  }, 'tag.set registers a params object and promises to configure physics tags; an accepted damping edit must take effect.');

test('Tags and morph', 'morph.edit adds and renames independent poses with stable pose identity', ['morph.edit'], async t => {
  const id = await taMorphFixture(t);
  const state = await t.call('morph.edit', {id, action: 'inspect'});
  assert.equal(state.present, true); assert.equal(state.hasReference, true); assert.equal(state.domain, 'polygon');
  assert.deepEqual(state.poses.map(p => p.name), ['Lift', 'Slide']);
  assert.equal(new Set(state.poses.map(p => p.id)).size, 2);
  await t.call('morph.edit', {id, action: 'rename', pose: state.poses[0].id, name: 'Raised'});
  const after = await t.call('morph.edit', {id, action: 'inspect'});
  assert.deepEqual(after.poses.map(p => p.id), state.poses.map(p => p.id));
  assert.deepEqual(after.poses.map(p => p.name), ['Raised', 'Slide']);
});
test('Tags and morph', 'morph.edit blends two captured poses against independent analytic coordinates', ['morph.edit'], async t => {
  const id = await taMorphFixture(t);
  const before = await taGeometry(t, id);
  await t.call('morph.edit', {id, action: 'weights', values: {Lift: 25, Slide: 50}});
  const after = await taGeometry(t, id);
  assert.deepEqual(after.faces, before.faces);
  after.vertices.forEach((v, i) => nearArray(v.position,
    [taTriangle.vertices[i * 3] + 100, taTriangle.vertices[i * 3 + 1], 25], 2e-5, `blended vertex ${i}`));
  assert.deepEqual((await t.call('morph.edit', {id, action: 'inspect'})).poses.map(p => p.weight), [25, 50]);
  await t.call('morph.edit', {id, action: 'weights', values: {Lift: 0, Slide: 0}});
  assert.deepEqual(await taGeometry(t, id), before);
}, 'Linear pose weights evaluate rest + 0.25*(0,0,100) + 0.5*(200,0,0) in millimetres and preserve topology.');

for (const action of ['addPose', 'rename', 'weights']) {
  test('Tags and morph', `morph.edit ${action} restores poses and geometry through Undo/Redo`,
    ['morph.edit', 'edit.history'], async t => {
      const id = await taMorphFixture(t);
      const read = async () => ({tag: await t.call('morph.edit', {id, action: 'inspect'}), geometry: await taGeometry(t, id)});
      const before = await read();
      await t.clearHistory();
      const args = action === 'addPose' ? {name: 'Third'} : action === 'rename' ? {pose: 'Lift', name: 'Raised'} : {values: {Lift: 50, Slide: 25}};
      await t.call('morph.edit', {id, action, ...args});
      const after = await read();
      assert.notDeepEqual(after, before);
      assert.equal((await t.history()).undoDepth, 1, `${action} must be a chronological history operation`);
      await t.undo(); assert.deepEqual(await read(), before);
      await t.redo(); assert.deepEqual(await read(), after);
    }, 'Morph authoring, weight values and evaluated geometry must be restored together by one unified Undo/Redo step.');
}

test('Tags and morph', 'morph.edit rejects an absent pose atomically', ['morph.edit'], async t => {
  const id = await taMorphFixture(t);
  await t.reject('morph.edit', {id, action: 'rename', pose: 'missing-pose', name: 'Changed'},
    () => t.call('morph.edit', {id, action: 'inspect'}));
});
test('Tags and morph', 'morph.edit rejects an unknown mode atomically', ['morph.edit'], async t => {
  const id = await taMorphFixture(t);
  await t.reject('morph.edit', {id, action: 'mode', mode: 'invalid-mode'},
    () => t.call('morph.edit', {id, action: 'inspect'}));
}, 'The documented Morph modes are Solve, Edit and Modelling; unknown enum values must not silently select Solve.');
test('Tags and morph', 'morph.edit rejects nonnumeric pose weights atomically', ['morph.edit'], async t => {
  const id = await taMorphFixture(t);
  await t.reject('morph.edit', {id, action: 'weights', values: {Lift: 'invalid-weight'}},
    () => t.call('morph.edit', {id, action: 'inspect'}));
}, 'The values object represents finite numeric pose weights; malformed values must be rejected before evaluation.');

test('Physics', 'physics.inspect and setMasses expose configured defaults and initialized particles',
  ['physics.inspect', 'physics.setMasses', 'physics.reset'], async t => {
    const id = await taPhysicsFixture(t);
    const geometry = (await t.spline(id)).data;
    await t.call('physics.setMasses', {id, defaultMass: 2.5});
    await t.call('physics.reset', {id});
    const state = await t.call('physics.inspect', {id});
    assert.equal(state.enabled, true); assert.equal(state.initialized, true); assert.equal(state.particles, 3);
    near(state.defaultMass, 2.5); nearArray(state.gravity, [0, -9.81, 0]);
    assert.deepEqual((await t.spline(id)).data, geometry, 'initialization must preserve the authored cage');
  });
test('Physics', 'physics.setMasses pins by stable vertex name and releases pins with replace',
  ['physics.setMasses', 'physics.inspect', 'physics.step'], async t => {
    const id = await taPhysicsFixture(t);
    const cage = (await t.spline(id)).data;
    const keys = Object.keys(cage.vertices);
    await t.call('physics.setMasses', {id, defaultMass: 2, replace: true,
      masses: {[keys[0]]: 0, [keys[1]]: 0, [keys[2]]: 1}});
    await t.call('physics.step', {id, steps: 1, dt: 0.02});
    const posed = (await t.spline(id)).data.vertices;
    nearArray(posed[keys[0]], cage.vertices[keys[0]]);
    nearArray(posed[keys[1]], cage.vertices[keys[1]]);
    nearArray(posed[keys[2]], [2000, 996.076, 0], 1e-5, 'free particle under gravity');
    await t.call('physics.setMasses', {id, replace: true, masses: {[keys[0]]: 0, [keys[1]]: 1, [keys[2]]: 1}});
    await t.call('physics.step', {id, steps: 1, dt: 0.02});
    const released = (await t.spline(id)).data.vertices;
    nearArray(released[keys[0]], cage.vertices[keys[0]]);
    assert.ok(released[keys[1]][1] < posed[keys[1]][1], 'released mass must move');
    near((await t.call('physics.inspect', {id})).defaultMass, 2);
  }, 'AGENTS.md defines mass 0 as pinned and positive masses as dynamic; replacement must remove the previous pin map.');
test('Physics', 'physics.reset restores the rest cage after actual dynamics',
  ['physics.reset', 'physics.setMasses', 'physics.step'], async t => {
    const id = await taPhysicsFixture(t);
    const before = (await t.spline(id)).data.vertices;
    await t.call('physics.setMasses', {id, replace: true, masses: {'0': 0, '1': 1, '2': 1}});
    await t.call('physics.step', {id, steps: 1, dt: 0.02});
    assert.notDeepEqual((await t.spline(id)).data.vertices, before, 'fixture must actually deform');
    await t.call('physics.reset', {id});
    assert.deepEqual((await t.spline(id)).data.vertices, before, 'reset must return particles to their original rest cage');
  }, 'physics.reset is registered as resetting XPBD particles back to the rest spline cage, rather than adopting the deformed cage as a new rest state.');
test('Physics', 'physics.step reports the number of steps that actually moved a spline', ['physics.step'], async t => {
  const id = await taPhysicsFixture(t);
  const before = (await t.spline(id)).data.vertices;
  const result = await t.call('physics.step', {id, steps: 1, dt: 0.02});
  assert.notDeepEqual((await t.spline(id)).data.vertices, before);
  assert.equal(result.steps, 1, 'one successful dynamic step must be reported');
}, 'A completed physics step that changes the cage is a successful step even when no polygon surface was rebuilt.');
test('Physics', 'invalid default mass cannot create a physics tag as a side effect', ['physics.setMasses', 'tag.read'], async t => {
  const id = await taSpline(t);
  await t.reject('physics.setMasses', {id, defaultMass: -1},
    () => t.call('tag.read', {ids: [id], kind: 'physics'}));
}, 'CommandBus validation must precede every mutation, including implicit tag creation.');
test('Physics', 'negative per-vertex mass is rejected without clearing the pin map', ['physics.setMasses'], async t => {
  const id = await taPhysicsFixture(t);
  await t.call('physics.setMasses', {id, replace: true, masses: {'0': 0, '1': 1, '2': 1}});
  await t.reject('physics.setMasses', {id, replace: true, masses: {'0': -1}});
}, 'Per-vertex masses must be finite and nonnegative; validating replacement data must occur before clearing existing masses.');
test('Physics', 'physics.inspect rejects entities without a physics tag', ['physics.inspect'], async t => {
  const id = await taSpline(t);
  await t.reject('physics.inspect', {id});
});

test('Materials', 'material.texture assigns all eight slots with shared geometry and exact Undo/Redo',
  ['material.texture', 'material.assign', 'edit.history'], async t => {
    const id = await taMesh(t, taSquare), mat = await taMaterial(t);
    await t.call('material.assign', {id, material: mat.material});
    const geometry = await taGeometry(t, id), beforeScene = await t.scene();
    for (const slot of ['baseColor', 'roughness', 'metalness', 'normal', 'emissive', 'opacity', 'ao', 'bump']) {
      const before = await t.call('material.texture', {material: mat.material, slot});
      await t.clearHistory();
      await t.call('material.texture', {material: mat.material, slot, base64: taPixelPng, name: `${slot}.png`});
      const after = await t.call('material.texture', {material: mat.material, slot});
      assert.notEqual(after.assetId, before.assetId, `${slot} receives an asset`);
      assert.ok(after.assetId >= 0 && after.assetId < 4294967295);
      assert.equal((await t.history()).undoDepth, 1);
      await t.undo(); assert.deepEqual(await t.call('material.texture', {material: mat.material, slot}), before);
      await t.redo(); assert.deepEqual(await t.call('material.texture', {material: mat.material, slot}), after);
      assert.deepEqual(await taGeometry(t, id), geometry, `${slot}: no geometry changes`);
    }
    const afterScene = await t.scene();
    assert.equal(afterScene.count, beforeScene.count);
    assert.deepEqual(afterScene.stats, beforeScene.stats, 'material edits cannot create geometry owners');
  }, 'All registered texture slots affect appearance only, share the existing geometry, and each assignment creates one history entry.');
test('Materials', 'material.texture instances an asset and removing one slot preserves the other binding',
  ['material.texture'], async t => {
    const id = await taMesh(t), a = await taMaterial(t, 'A'), b = await taMaterial(t, 'B');
    await t.call('material.texture', {material: a.material, slot: 'baseColor', base64: taPixelPng, name: 'shared.png'});
    const source = await t.call('material.texture', {material: a.material, slot: 'baseColor'});
    const assetCount = (await t.call('diagnostics.appearance', {id})).textureAssets;
    await t.call('material.texture', {material: b.material, slot: 'roughness', asset: String(source.assetId)});
    assert.equal((await t.call('material.texture', {material: b.material, slot: 'roughness'})).assetId, source.assetId);
    assert.equal((await t.call('diagnostics.appearance', {id})).textureAssets, assetCount);
    await t.clearHistory();
    await t.call('material.texture', {material: b.material, slot: 'roughness', remove: true});
    assert.equal((await t.call('material.texture', {material: b.material, slot: 'roughness'})).assetId, 4294967295);
    assert.deepEqual(await t.call('material.texture', {material: a.material, slot: 'baseColor'}), source);
    await t.undo();
    assert.equal((await t.call('material.texture', {material: b.material, slot: 'roughness'})).assetId, source.assetId);
    await t.redo();
    assert.equal((await t.call('material.texture', {material: b.material, slot: 'roughness'})).assetId, 4294967295);
  });
test('Materials', 'material.texture identical asset assignment creates no Undo entry', ['material.texture'], async t => {
  const mat = await taMaterial(t);
  await t.call('material.texture', {material: mat.material, slot: 'baseColor', base64: taPixelPng, name: 'same.png'});
  const state = await t.call('material.texture', {material: mat.material, slot: 'baseColor'});
  await t.clearHistory();
  await t.call('material.texture', {material: mat.material, slot: 'baseColor', asset: String(state.assetId)});
  assert.deepEqual(await t.call('material.texture', {material: mat.material, slot: 'baseColor'}), state);
  assert.equal((await t.history()).undoDepth, 0, 'identical binding is a no-op');
}, 'AGENTS.md explicitly states self/identical texture drops are no-ops; unchanged authoring creates no history.');
test('Materials', 'material.texture retains the original embedded image bytes in scene authoring',
  ['material.texture', 'scene.share'], async t => {
    const id = await taMesh(t), mat = await taMaterial(t);
    await t.call('material.assign', {id, material: mat.material});
    await t.call('material.texture', {material: mat.material, slot: 'baseColor', base64: taPixelPng, name: 'pixel.png'});
    const share = await t.call('scene.share');
    const {gunzipSync} = await import('node:zlib');
    const hashBytes = gunzipSync(Buffer.from(share.url.split('#scene=v1.')[1], 'base64url'));
    assert.ok(hashBytes.includes(Buffer.from(taPixelPng, 'base64')), 'embedded image payload must be retained, not just its filename');
  }, 'AGENTS.md texture persistence keeps original encoded bytes. material.texture base64 must retain its payload in authored HASH data.');
test('Materials', 'material.duplicate copies appearance only and preserves object references through Undo/Redo',
  ['material.duplicate', 'material.texture', 'edit.history'], async t => {
    const id = await taMesh(t, taSquare), mat = await taMaterial(t);
    await t.call('material.assign', {id, material: mat.material});
    await t.call('material.texture', {material: mat.material, slot: 'baseColor', base64: taPixelPng, name: 'source.png'});
    const before = await t.scene(), geometry = await taGeometry(t, id);
    const sourceAsset = (await t.call('material.texture', {material: mat.material, slot: 'baseColor'})).assetId;
    await t.clearHistory();
    await t.call('material.duplicate', {materialId: mat.id});
    const after = await t.scene(), duplicate = after.materials.at(-1);
    assert.equal(after.materialCount, before.materialCount + 1);
    assert.notEqual(duplicate.uid, mat.material);
    for (const key of ['h', 's', 'l', 'rough', 'metal', 'opac']) near(duplicate[key], before.materials[mat.id][key]);
    assert.equal((await t.call('material.texture', {material: duplicate.uid, slot: 'baseColor'})).assetId, sourceAsset);
    assert.deepEqual(after.objects, before.objects, 'duplicating a material cannot duplicate or rebind scene objects');
    assert.deepEqual(await taGeometry(t, id), geometry);
    assert.equal((await t.history()).undoDepth, 1);
    await t.undo(); assert.deepEqual((await t.scene()).materials, before.materials);
    await t.redo(); assert.deepEqual((await t.scene()).materials, after.materials);
    assert.deepEqual(await taGeometry(t, id), geometry);
  });
test('Materials', 'material.delete rebases remaining references and restores palette and bindings atomically',
  ['material.delete', 'material.assign', 'edit.history'], async t => {
    const aId = await taMesh(t), bId = await taMesh(t, taSquare);
    const a = await taMaterial(t, 'Delete me'), b = await taMaterial(t, 'Keep me');
    await t.call('material.assign', {id: aId, material: a.material});
    await t.call('material.assign', {id: bId, material: b.material});
    const before = await t.scene(), ga = await taGeometry(t, aId), gb = await taGeometry(t, bId);
    await t.clearHistory();
    await t.call('material.delete', {materialId: a.id});
    const after = await t.scene();
    assert.equal(after.materialCount, before.materialCount - 1);
    const refA = await t.call('diagnostics.appearance', {id: aId}), refB = await t.call('diagnostics.appearance', {id: bId});
    assert.equal(refA.materialId, -1, 'deleted binding becomes unassigned/default');
    assert.equal(after.materials[refB.materialId].uid, b.material, 'index shift cannot retarget the surviving binding');
    assert.equal(refB.materialId, b.id - 1);
    assert.deepEqual(await taGeometry(t, aId), ga); assert.deepEqual(await taGeometry(t, bId), gb);
    assert.equal((await t.history()).undoDepth, 1);
    await t.undo(); assert.deepEqual(await t.scene(), before);
    await t.redo(); assert.deepEqual(await t.scene(), after);
  });
test('Materials', 'material.delete rejects immutable Default atomically', ['material.delete'], async t => {
  await taMaterial(t);
  await t.reject('material.delete', {materialId: 0});
});
test('Materials', 'material.texture rejects immutable Default atomically', ['material.texture'], async t => {
  await taMaterial(t);
  await t.reject('material.texture', {material: '0', slot: 'baseColor', base64: taPixelPng});
});
test('Materials', 'material.texture rejects unsupported slots and absent assets atomically', ['material.texture'], async t => {
  await taMesh(t); const mat = await taMaterial(t);
  await t.reject('material.texture', {material: mat.material, slot: 'not-a-slot', base64: taPixelPng});
  await t.reject('material.texture', {material: mat.material, slot: 'normal', asset: 'missing-asset'});
});

test('UV', 'uv.set and inspect preserve exact per-corner values and geometry through Undo/Redo',
  ['uv.set', 'uv.inspect', 'edit.history'], async t => {
    const id = await taMesh(t, taSquare), before = await t.mesh(id);
    const beforeUv = await t.call('uv.inspect', {id, includeTriangles: true});
    await t.clearHistory();
    await t.call('uv.set', {id, triangles: taSquareUvs});
    const after = await t.call('uv.inspect', {id, includeTriangles: true});
    assert.equal(after.hasAuthoredUv, true); assert.equal(after.triangleCount, 2);
    near(after.uvArea, 1); assert.equal(after.flippedCount, 0);
    assert.deepEqual(after.triangles.map(tri => tri.uv), taSquareUvs);
    const afterMesh = await t.mesh(id);
    const corners = m => m.faces.flatMap(f => f.vertices.map(v => m.vertices.find(p => p.id === v).position));
    assert.deepEqual(corners(afterMesh), corners(before), 'per-corner UV splitting must preserve geometry and winding');
    assert.equal(afterMesh.logicalVertices, before.logicalVertices);
    assert.equal((await t.history()).undoDepth, 1);
    await t.undo(); assert.deepEqual(await t.mesh(id), before);
    assert.deepEqual(await t.call('uv.inspect', {id, includeTriangles: true}), beforeUv);
    await t.redo(); assert.deepEqual(await t.call('uv.inspect', {id, includeTriangles: true}), after);
    assert.deepEqual(await t.mesh(id), afterMesh);
  });
test('UV', 'uv.set remove restores authored UVs with Undo/Redo', ['uv.set', 'uv.inspect'], async t => {
  const id = await taMesh(t, taSquare);
  await t.call('uv.set', {id, triangles: taSquareUvs});
  const before = await t.call('uv.inspect', {id, includeTriangles: true}), geometry = await taGeometry(t, id);
  await t.clearHistory();
  await t.call('uv.set', {id, remove: true});
  const after = await t.call('uv.inspect', {id, includeTriangles: true});
  assert.equal(after.hasUV, false);
  assert.deepEqual(await taGeometry(t, id), geometry);
  assert.equal((await t.history()).undoDepth, 1);
  await t.undo(); assert.deepEqual(await t.call('uv.inspect', {id, includeTriangles: true}), before);
  await t.redo(); assert.deepEqual(await t.call('uv.inspect', {id, includeTriangles: true}), after);
});
test('UV', 'uv.inspect recognizes one continuous island across a shared geometric and UV edge', ['uv.set', 'uv.inspect'], async t => {
  const id = await taMesh(t, taSquare);
  await t.call('uv.set', {id, triangles: taSquareUvs});
  const state = await t.call('uv.inspect', {id, includeTriangles: true});
  assert.deepEqual(state.triangles[0].uv[0], state.triangles[1].uv[0]);
  assert.deepEqual(state.triangles[0].uv[2], state.triangles[1].uv[1]);
  assert.equal(state.islandCount, 1, 'continuous UV edge joins both triangles into one UV island');
}, 'UV islands are connected regions with continuous corner coordinates; shading/UV aliases must not split a continuous island.');
test('UV', 'uv.renderTemplate returns requested CPU raster dimensions without mutating authoring', ['uv.renderTemplate'], async t => {
  const id = await taMesh(t, taSquare);
  await t.call('uv.set', {id, triangles: taSquareUvs});
  const before = await t.snapshot();
  const template = await t.call('uv.renderTemplate', {id, width: 128, height: 64,
    background: '#ffffff', lineColor: '#000000', lineWidth: 1, fillIslands: false, includeTexture: false, labels: false});
  assert.equal(template.width, 128); assert.equal(template.height, 64); assert.equal(template.bytes, 128 * 64 * 4);
  assert.deepEqual(await t.snapshot(), before);
}, 'The portable raster-template operation returns width, height and RGBA8 byte count and changes no scene state.');
test('UV', 'uv.window open/focus/toggle/close expose actual native state without modeling history', ['uv.window'], async t => {
  const id = await taMesh(t), before = await t.snapshot();
  assert.equal((await t.call('uv.window', {action: 'inspect'})).open, false);
  assert.equal((await t.call('uv.window', {action: 'open', id})).open, true);
  assert.equal((await t.call('uv.window', {action: 'focus', id})).open, true);
  assert.equal((await t.call('uv.window', {action: 'toggle'})).open, false);
  assert.equal((await t.call('uv.window', {action: 'toggle'})).open, true);
  assert.equal((await t.call('uv.window', {action: 'close'})).open, false);
  assert.deepEqual(await t.snapshot(), before);
}, 'Only the native UV-window state API is tested; no desktop window or GPU rendering is claimed.');
test('UV', 'uv.window rejects unknown actions without changing open state', ['uv.window'], async t => {
  const id = await taMesh(t);
  await t.call('uv.window', {action: 'open', id});
  await t.reject('uv.window', {action: 'invalid-action'}, () => t.call('uv.window', {action: 'inspect'}));
});
test('UV', 'uv.set rejects incomplete triangle UV data atomically', ['uv.set'], async t => {
  const id = await taMesh(t, taSquare);
  await t.reject('uv.set', {id, triangles: taSquareUvs.slice(0, 1)}, () => t.call('uv.inspect', {id, includeTriangles: true}));
});
test('UV', 'uv.set rejects Float32-overflow UV coordinates atomically', ['uv.set'], async t => {
  const id = await taMesh(t);
  await t.reject('uv.set', {id, triangles: [[[0, 0], [1e100, 0], [0, 1]]]},
    () => t.call('uv.inspect', {id, includeTriangles: true}));
});
// END TAG_APPEARANCE_CASES

// BEGIN ANIMATION_DIAGNOSTIC_CASES
async function adTriangle(t, name = 'Diagnostic triangle') {
  return t.call('mesh.create', {name, vertices: [0, 0, 0, 100, 0, 0, 0, 100, 0], indices: [0, 1, 2]});
}
async function adBox(t, offset = [0, 0, 0], creaseAngle = 44) {
  const vertices = [[0,0,0],[100,0,0],[100,100,0],[0,100,0],
    [0,0,100],[100,0,100],[100,100,100],[0,100,100]]
    .flatMap(p => p.map((v, i) => v + offset[i]));
  const indices = [0,2,1,0,3,2,4,5,6,4,6,7,0,1,5,0,5,4,
    3,7,6,3,6,2,0,4,7,0,7,3,1,2,6,1,6,5];
  return t.call('mesh.create', {name: 'Analytic 100 mm cube', vertices, indices, creaseAngle});
}
async function adAnimated(t, endpoint = [1000, 2000, 3000], interpolation = 'linear') {
  const owner = await adTriangle(t);
  for (const [frame, value] of [[0, [0, 0, 0]], [60, endpoint]]) {
    await t.call('animation.key', {id: owner.hash, path: 'position', frame, value, interpolation});
  }
  return owner;
}
async function adSample(t, id, timeSec) {
  const result = await t.call('animation.sampleTransforms', {ids: [id], timeSec});
  assert.equal(result.items.length, 1);
  return result.items[0];
}

test('Curves and animation', 'Curves open, time/2d/3d modes and close preserve scene geometry',
  ['curves.inspect', 'curves.view', 'animation.key'], async t => {
    const owner = await adAnimated(t);
    const before = await t.mesh(owner.hash), history = await t.history();
    for (const mode of ['time', '2d', '3d']) {
      await t.call('curves.view', {open: true, mode, fit: true});
      const state = await t.call('curves.inspect');
      assert.equal(state.open, true); assert.equal(state.visible, true);
      assert.equal(state.mode, mode); assert.equal(state.tracks, 3);
    }
    await t.call('curves.view', {open: false});
    assert.equal((await t.call('curves.inspect')).open, false);
    assert.deepEqual(await t.mesh(owner.hash), before);
    assert.deepEqual(await t.history(), history);
  }, 'Curves visibility and dependency modes address the shared native animation tracks without rewriting geometry or creating geometry Undo entries.');

test('Curves and animation', 'Curves axis assignment is inspectable', ['curves.view', 'curves.inspect'], async t => {
  await adAnimated(t);
  await t.call('curves.view', {open: true, mode: '3d', axes: [2, 0, 1], fit: true});
  assert.deepEqual((await t.call('curves.inspect')).axes, [2, 0, 1], 'Curves must retain and report the requested dependency axes');
}, 'curves.view declares axes, and AGENTS.md Animation and Morph requires inspectable dependency views with selectable axes.');

for (const [label, args] of [
  ['invalid dependency mode', {open: true, mode: 'four-dimensional'}],
  ['duplicate dependency axes', {open: true, mode: '3d', axes: [0, 0, 1]}],
  ['out-of-range dependency axes', {open: true, mode: '3d', axes: [0, 1, 99]}]
]) test('Curves and animation', `Curves reject ${label} atomically`, ['curves.view', 'curves.inspect'], async t => {
  await adAnimated(t);
  await t.reject('curves.view', args, () => t.call('curves.inspect'));
}, 'Dependency modes are time/2d/3d and axes are distinct valid channel indices; validation precedes view-state mutation.');

test('Curves and animation', '2d dependency mode rejects an empty channel set', ['curves.view', 'curves.inspect'], async t => {
  await adTriangle(t);
  await t.reject('curves.view', {open: true, mode: '2d'}, () => t.call('curves.inspect'));
}, 'A 2d dependency plot requires at least two channels; opening an invalid plot must not mutate native view state.');

test('Curves and animation', 'Physical-second sampling evaluates linear keys and restores the playhead',
  ['animation.sampleTransforms', 'animation.key', 'animation.seek', 'animation.inspect'], async t => {
    const owner = await adAnimated(t);
    await t.call('animation.seek', {frame: 12});
    const before = await t.snapshot(), timeline = await t.call('animation.inspect');
    for (const [time, expectedMetres] of [[0,[0,0,0]],[.25,[.25,.5,.75]],[.5,[.5,1,1.5]],[1,[1,2,3]]]) {
      // The current native serializer labels its metre-valued field `pos`.
      // Full affine response compatibility is asserted separately below.
      nearArray((await adSample(t, owner.hash, time)).pos, expectedMetres, 1e-6, 'native sampled translation');
    }
    assert.deepEqual(await t.call('animation.inspect'), timeline);
    assert.deepEqual(await t.snapshot(), before, 'sampling must not seek, change history, or change the current evaluated scene');
  }, 'animation.sampleTransforms evaluates timeSec * fps, including exact endpoint/interior keys, and restores all scene/time/history observations.');

test('Curves and animation', 'Sampling composes animated parent and local child positions',
  ['animation.sampleTransforms', 'animation.key', 'scene.create', 'scene.update'], async t => {
    const parent = await t.call('scene.create', {type: 'group', name: 'Animated parent'});
    const child = await adTriangle(t);
    await t.call('scene.update', {id: child.hash, parent: parent.hash});
    await t.call('transform.apply', {ids: [child.hash], position: [100, 200, 300], coordinates: 'object'});
    await t.call('animation.key', {id: parent.hash, path: 'position', frame: 0, value: [0,0,0], interpolation: 'linear'});
    await t.call('animation.key', {id: parent.hash, path: 'position', frame: 60, value: [1000,0,0], interpolation: 'linear'});
    const before = await t.snapshot();
    nearArray((await adSample(t, child.hash, .5)).pos, [.6,.2,.3], 1e-6, 'parent plus local');
    assert.deepEqual(await t.snapshot(), before);
  }, 'AGENTS.md world = parentWorld * local applies during sampling as well as ordinary evaluation.');

test('Curves and animation', 'Sampling exposes full affine transforms, including rotation and scale',
  ['animation.sampleTransforms', 'animation.key'], async t => {
    const owner = await adAnimated(t);
    await t.call('animation.key', {id: owner.hash, path: 'rotation', frame: 0, value: [0,0,90], interpolation: 'linear'});
    await t.call('animation.key', {id: owner.hash, path: 'scale', frame: 0, value: [2,3,4], interpolation: 'linear'});
    const sample = await adSample(t, owner.hash, .5);
    const matrix = Object.values(sample).find(value => Array.isArray(value) && value.length === 16);
    assert.ok(matrix, 'World-transform sampling must expose an affine matrix; a translation-only result loses rotation, scale and shear');
    assert.ok(matrix.every(Number.isFinite));
    nearArray(matrix.slice(0, 3), [0,2,0], 1e-5, 'rotated X basis');
    nearArray(matrix.slice(4, 7), [-3,0,0], 1e-5, 'rotated Y basis');
    nearArray(matrix.slice(12, 15), [500,1000,1500], 1e-3, 'canonical world translation in millimetres');
  }, 'The registered tool samples world transforms; the Frame contract is full affine data, not translation alone (AGENTS.md Affine frames; native frame_ai_tools.cpp sampleTransforms handler).');

test('Curves and animation', 'Invalid sampling owner preserves the current evaluated pose',
  ['animation.sampleTransforms', 'animation.seek'], async t => {
    const owner = await adAnimated(t);
    await t.call('animation.seek', {frame: 12});
    await t.reject('animation.sampleTransforms', {ids: [owner.hash, 4294967294], timeSec: .75}, () => t.call('animation.inspect'));
  }, 'Validate every entity before temporarily evaluating another frame; failures restore the original pose and playhead.');

test('Curves and animation', 'Sampling rejects an empty entity list', ['animation.sampleTransforms'], async t => {
  await adAnimated(t); await t.reject('animation.sampleTransforms', {ids: [], timeSec: .5});
}, 'The sampleTransforms handler explicitly requires a nonempty entity list.');

test('Curves and animation', 'Animation key Undo/Redo restores sampled values while preserving current time',
  ['animation.key', 'animation.sampleTransforms', 'edit.history', 'animation.inspect'], async t => {
    const owner = await adAnimated(t, [1000,0,0]);
    await t.call('animation.seek', {frame: 12}); await t.clearHistory();
    const before = await adSample(t, owner.hash, .5);
    await t.call('animation.key', {id: owner.hash, path: 'position', frame: 60, value: [2000,0,0], interpolation: 'linear'});
    assert.equal((await t.history()).undoDepth, 1);
    const after = await adSample(t, owner.hash, .5);
    nearArray(after.pos, [1,0,0]);
    await t.undo(); assert.deepEqual(await adSample(t, owner.hash, .5), before);
    assert.equal((await t.call('animation.inspect')).currentFrame, 12);
    await t.redo(); assert.deepEqual(await adSample(t, owner.hash, .5), after);
    assert.equal((await t.call('animation.inspect')).currentFrame, 12);
  }, 'Unified history restores animation keys and their evaluated values without changing the user playhead.');

test('Curves and animation', 'Spatial tangent Z changes the Z path without cross-axis motion',
  ['animation.tangent', 'animation.sampleTransforms'], async t => {
    const owner = await adAnimated(t, [1000,0,0], 'soft');
    const before = await adSample(t, owner.hash, .5);
    await t.call('animation.tangent', {id: owner.hash, frame: 0, side: 'out', vector: [0,0,200], independent: true});
    const after = await adSample(t, owner.hash, .5);
    assert.ok(after.pos[2] > before.pos[2] + .001, 'A nonzero outgoing Z tangent must bend the trajectory in Z');
    near(after.pos[1], 0, 1e-8, 'Y remains zero');
  }, 'AGENTS.md spatial path handles are XYZ vectors and preserve time handles; all three vector components affect the matching spatial axes.');

test('Curves and animation', 'Tangent edit has one Undo and exact Redo restoration',
  ['animation.tangent', 'animation.sampleTransforms', 'edit.history'], async t => {
    const owner = await adAnimated(t, [1000,0,0], 'soft');
    const before = await adSample(t, owner.hash, .5); await t.clearHistory();
    await t.call('animation.tangent', {id: owner.hash, frame: 0, side: 'out', vector: [20,1,0], independent: true});
    const after = await adSample(t, owner.hash, .5);
    assert.notDeepEqual(after, before, 'The fixture tangent edit changes the path');
    assert.equal((await t.history()).undoDepth, 1, 'Spatial tangent authoring belongs to unified history');
    await t.undo(); assert.deepEqual(await adSample(t, owner.hash, .5), before);
    await t.redo(); assert.deepEqual(await adSample(t, owner.hash, .5), after);
  }, 'Animation/Morph/Curves share keys, tangents and Undo; tangent authoring must be reversible in one history entry.');

for (const [label, args] of [
  ['invalid tangent side', {frame: 0, side: 'sideways', vector: [20,1,0]}],
  ['missing tangent key', {frame: 123, side: 'out', vector: [20,1,0]}]
]) test('Curves and animation', `Animation rejects ${label} atomically`, ['animation.tangent'], async t => {
  const owner = await adAnimated(t); await t.reject('animation.tangent', {id: owner.hash, ...args});
}, 'Tangent edits must address an existing position key and an in/out side; rejection may not alter keys or history.');

test('Curves and animation', 'Trajectory sampling is read-only and has no saved helper object',
  ['animation.trajectory', 'animation.key'], async t => {
    const owner = await adTriangle(t);
    const empty = await t.call('animation.trajectory', {id: owner.hash});
    const count = value => Array.isArray(value) ? value.length : value;
    assert.equal(count(empty.samples), 0); assert.equal(count(empty.keys), 0);
    for (const [frame, value] of [[0,[0,0,0]],[60,[1000,0,0]]]) await t.call('animation.key', {id: owner.hash, path: 'position', frame, value});
    const before = await t.snapshot(), path = await t.call('animation.trajectory', {id: owner.hash, frame: 30});
    assert.ok(count(path.samples) >= 2); assert.equal(count(path.keys), 2);
    assert.deepEqual(await t.snapshot(), before);
  }, 'Motion paths are evaluated helpers and do not create scene objects, change geometry or change history.');

test('Curves and animation', 'Trajectory exposes keyframe and sampled point coordinates',
  ['animation.trajectory'], async t => {
    const owner = await adAnimated(t, [1000,0,0]);
    const result = await t.call('animation.trajectory', {id: owner.hash, frame: 30});
    assert.ok(Array.isArray(result.keys), 'Trajectory must return keyframe points, not only a key count');
    assert.equal(result.keys.length, 2);
    assert.ok(result.sample && Array.isArray(result.sample.world), 'Requested frame must expose its evaluated world point');
    nearArray(result.sample.world, [500,0,0], 1e-3);
  }, 'The registered trajectory command promises a 3D motion path and keyframe points; AGENTS.md path handles need evaluated spatial positions.');

test('Diagnostics and measurement', 'Cube normals retain 8 logical vertices and twelve hard edges',
  ['diagnostics.normals', 'mesh.inspect'], async t => {
    const owner = await adBox(t);
    const mesh = await t.mesh(owner.hash), before = await t.snapshot();
    const normals = await t.call('diagnostics.normals', {id: owner.hash});
    assert.equal(mesh.logicalVertices, 8); assert.equal(normals.logicalVertices, 8);
    assert.equal(normals.hardEdges, 12); assert.equal(normals.softEdges, 6);
    assert.equal(normals.aliasMismatches, 0); assert.equal(normals.invalidNormals, 0); assert.equal(normals.ok, true);
    for (const n of normals.cornerSamples) near(Math.hypot(...n), 1, 1e-6, 'unit normal');
    assert.deepEqual(await t.snapshot(), before);
  }, 'Crease aliases share logical geometry; cube face diagonals are soft and the twelve 90-degree edges are hard at 44 degrees.');

test('Diagnostics and measurement', 'Normal diagnostics obey the requested corner subset', ['diagnostics.normals'], async t => {
  const owner = await adTriangle(t);
  const result = await t.call('diagnostics.normals', {id: owner.hash, corners: [2]});
  assert.equal(result.cornerSamples.length, 1, 'Return exactly the one requested corner, not an unrelated prefix');
  nearArray(result.cornerSamples[0], [0,0,1], 1e-6);
}, 'diagnostics.normals exposes bounded corner samples; the declared corners filter must address the requested corners.');

test('Diagnostics and measurement', 'Normal diagnostics reject out-of-range corners', ['diagnostics.normals'], async t => {
  const owner = await adTriangle(t); await t.reject('diagnostics.normals', {id: owner.hash, corners: [999]});
}, 'Invalid component indices must be rejected before mutation; the triangle has only three corners.');

for (const [angle, hard, soft] of [[44,12,6],[90,0,18],[180,0,18]]) {
  test('Diagnostics and measurement', `Edge-angle diagnostics respect strict crease threshold ${angle}`,
    ['view.edgeAngles'], async t => {
      const owner = await adBox(t, [0,0,0], angle);
      const before = await t.snapshot(), result = await t.call('view.edgeAngles', {id: owner.hash});
      assert.equal(result.creaseAngleDeg, angle); assert.equal(result.hardEdges, hard);
      assert.equal(result.softEdges, soft); assert.equal(result.boundaryEdges, 0);
      near(result.maxDihedralDeg, 90, 1e-4);
      assert.deepEqual(await t.snapshot(), before);
    }, 'Only an edge strictly above the polygon crease angle is hard (AGENTS.md Ownership, GPU data and history).');
}

test('Diagnostics and measurement', 'Edge-angle configuration creates the requested curvature tag',
  ['view.edgeAngles', 'tag.read'], async t => {
    const owner = await adBox(t); await t.clearHistory();
    await t.call('view.edgeAngles', {id: owner.hash, enabled: true, mode: 'Bend', smooth: 2, retopology: false, add: true});
    const object = (await t.scene()).objects.find(x => x.hash === owner.hash);
    assert.ok(object.tags.some(tag => tag.kind === 'curvature'), 'Configuration must create a visible native curvature tag');
    assert.equal((await t.history()).undoDepth, 1);
    await t.undo(); assert.ok(!(await t.scene()).objects.find(x => x.hash === owner.hash).tags.some(tag => tag.kind === 'curvature'));
    await t.redo(); assert.ok((await t.scene()).objects.find(x => x.hash === owner.hash).tags.some(tag => tag.kind === 'curvature'));
  }, 'view.edgeAngles declares configuration as well as diagnostics; enabled/add/smooth must author the native tag with Undo.');

test('Diagnostics and measurement', 'Edge-angle configuration rejects a negative smoothing radius', ['view.edgeAngles'], async t => {
  const owner = await adBox(t); await t.reject('view.edgeAngles', {id: owner.hash, enabled: true, smooth: -1});
}, 'A physical smoothing support radius cannot be negative; API writes reject invalid values before mutation.');

test('Diagnostics and measurement', 'Replica diagnostics are scoped to their requested owner',
  ['diagnostics.replicas', 'scene.create'], async t => {
    const source = await adTriangle(t);
    const instance = await t.call('scene.create', {type: 'instance', params: {object: source.hash}});
    const before = await t.call('diagnostics.replicas', {id: instance.hash});
    const unrelated = await adTriangle(t, 'Unrelated source');
    await t.call('scene.create', {type: 'instance', params: {object: unrelated.hash}});
    const after = await t.call('diagnostics.replicas', {id: instance.hash});
    assert.equal(after.occurrences, before.occurrences, 'Unrelated roots must not enter diagnostics for a specific instance');
  }, 'diagnostics.replicas requires an id, and requested-owner diagnostics must exclude unrelated occurrence families.');

test('Diagnostics and measurement', 'Replica diagnostics count the reflected determinant',
  ['diagnostics.replicas', 'scene.create'], async t => {
    const source = await adBox(t, [50,0,0]);
    const mirror = await t.call('scene.create', {type: 'symmetry', inputs: [source.hash], params: {X: true, Y: false, Z: false}});
    const result = await t.call('diagnostics.replicas', {id: mirror.hash});
    assert.equal(result.occurrences, 2); assert.equal(result.mirrored, 1); assert.equal(result.hasActiveGenerators, true);
  }, 'One-axis Symmetry retains its source and one reflection; exactly one occurrence has a negative determinant.');

test('Diagnostics and measurement', 'Soft-selection diagnostics return actual geodesic weights',
  ['diagnostics.softSelection', 'selection.soft', 'scene.select'], async t => {
    const owner = await t.call('mesh.create', {vertices: [-60,-30,0,-20,-30,0,-60,10,0,40,0,0,60,0,0,40,20,0], indices: [0,1,2,3,4,5]});
    await t.call('scene.select', {ids: [owner.hash], mode: 'vertex', components: [0]});
    await t.call('selection.soft', {enabled: true, radius: 80});
    const weights = await t.call('diagnostics.softSelection', {id: owner.hash, vertices: [0,1,2,3]});
    assert.equal(weights.enabled, true);
    assert.ok(Array.isArray(weights.weights), 'Return the requested actual geodesic weights');
    nearArray(weights.weights, [1,.5,.5,0], 1e-6, 'Selected vertex=1; connected 40 mm vertices=0.5; disconnected island=0');
  }, 'Soft Selection diagnostics expose true geodesic weights (AGENTS.md spline/mesh tools; existing polygon-tool-gestures.mjs analytic fixture).');

test('Diagnostics and measurement', 'Soft-selection diagnostics reject an invalid vertex index', ['diagnostics.softSelection'], async t => {
  const owner = await adTriangle(t); await t.reject('diagnostics.softSelection', {id: owner.hash, vertices: [3]});
}, 'The actual logical vertex range is checked before reporting weights; this triangle has IDs 0 through 2.');

for (const [label, offset, expected, overlap] of [
  ['separated',150,50,false], ['touching',100,0,false], ['overlapping',75,-25,true]
]) test('Diagnostics and measurement', `Directional gap: ${label} 100 mm cubes`, ['measure.gap'], async t => {
  const a = await adBox(t), b = await adBox(t, [offset,0,0]);
  const before = await t.snapshot();
  const result = await t.call('measure.gap', {from: a.hash, to: b.hash, direction: [2,0,0]});
  near(result.gap, expected, 1e-3); near(result.signedGapMm, expected, 1e-3);
  near(result.signedGapMeters, expected / 1000, 1e-6); assert.equal(result.overlap, overlap);
  nearArray(result.intervalA, [0,100], 1e-3); nearArray(result.intervalB, [offset,offset+100], 1e-3);
  nearArray(result.direction, [1,0,0], 1e-6); assert.deepEqual(await t.snapshot(), before);
}, 'Directional gap is min(to) - max(from) along the normalized world direction, in millimetres, and overlap is interval overlap.');

test('Diagnostics and measurement', 'Diagonal interval overlap is distinct from Euclidean clearance', ['measure.gap'], async t => {
  const a = await adBox(t), b = await adBox(t, [150,0,0]);
  const result = await t.call('measure.gap', {from: a.hash, to: b.hash, direction: [1,1,0]});
  near(result.signedGapMm, -50 / Math.sqrt(2), .001);
  assert.equal(result.overlap, true); near(result.distanceMm, 50, .001);
}, 'AGENTS.md defines a signed projection-interval gap; overlapping intervals do not certify a collision.');

test('Diagnostics and measurement', 'Gap evaluates late vertices without a sampling stride', ['measure.gap'], async t => {
  const vertices = [], indices = [];
  for (let i = 0; i < 1367; i++) {
    const start = vertices.length / 3;
    vertices.push(0,i,0, 1,i,0, 0,i,1); indices.push(start,start+1,start+2);
  }
  vertices[vertices.length - 9] = 500;
  const a = await t.call('mesh.create', {vertices, indices}), b = await adBox(t, [600,0,0]);
  const result = await t.call('measure.gap', {from: a.hash, to: b.hash, direction: [1,0,0]});
  near(result.gap, 100, .001); near(result.intervalA[1], 500, .001);
  assert.equal(result.verticesA, 4101, 'Every authored vertex must be considered');
}, 'measure.gap explicitly promises no vertex stride cap; the extreme is in the final triangle beyond 4096 vertices.');

test('Diagnostics and measurement', 'Gap on a group is conservative for its child geometry', ['measure.gap', 'scene.create', 'scene.update'], async t => {
  const a = await adBox(t), b = await adBox(t, [150,0,0]);
  const group = await t.call('scene.create', {type: 'group'});
  await t.call('scene.update', {id: a.hash, parent: group.hash});
  const result = await t.call('measure.gap', {from: group.hash, to: b.hash, direction: [1,0,0]});
  assert.ok(result.gap <= 50.001, `A conservative group bound cannot overstate the actual 50 mm clearance: got ${result.gap}`);
}, 'Non-mesh measurement uses conservative part bounds (AGENTS.md AI); using the group origin alone overstates clearance.');

test('Diagnostics and measurement', 'Gap rejects a zero direction without changing scene or history', ['measure.gap'], async t => {
  const a = await adBox(t), b = await adBox(t, [150,0,0]);
  await t.reject('measure.gap', {from: a.hash, to: b.hash, direction: [0,0,0]});
}, 'The native gap schema requires a finite nonzero direction before evaluation.');
// END ANIMATION_DIAGNOSTIC_CASES

// BEGIN SCHEMA_VALIDATION_CASES
function registerSchemaValidationCases(schemas) {
  const targets = ['mesh.edit','mesh.retopologize','mesh.toSplinePatch','selection.loop','selection.soft','selection.invert',
    'scene.connect','scene.group','scene.ungroup','scene.rescale','edit.copy','edit.paste',
    'spline.replace','spline.delete','spline.border','spline.outline','spline.lineCut','spline.rebuild','spline.tangents',
    'geometry.bevel','scene.create','scene.update','shader.quadPatch','tag.list','tag.read','tag.set','morph.edit',
    'physics.inspect','physics.setMasses','physics.reset','material.texture','material.duplicate','material.delete',
    'uv.renderTemplate','uv.window','uv.set','uv.inspect','curves.inspect','curves.view','animation.sampleTransforms',
    'animation.tangent','animation.trajectory','view.edgeAngles','diagnostics.normals','diagnostics.replicas',
    'diagnostics.softSelection','measure.gap'];
  for (const tool of targets) {
    test('Schema validation', `${tool}: undeclared arguments reject before mutation`, [tool], async t => {
      await adTriangle(t);
      const response = await t.reject(tool, {__undeclared_conformance_argument__: true});
      assert.match(response.message, /Unknown parameter.*__undeclared_conformance_argument__/,
        'The failure must specifically reject the undeclared key, not another missing field');
    }, 'CommandBus::validate rejects undeclared keys before any handler mutation (command_bus.cpp:50-62).');
    const schema = schemas.get(tool);
    assert.ok(schema, `Required registered tool is missing: ${tool}`);
    const required = schema.params.filter(p => p.required);
    if (required.length) test('Schema validation', `${tool}: required fields reject when missing`, [tool], async t => {
      const owner = await adTriangle(t);
      const value = p => ({entity: owner.hash, 'entity[]': [owner.hash], bool: true, int: 1,
        u32: 1, number: 1, string: 'inspect', vec3: [0,0,0], mat4: [1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]})[p.type] ?? [];
      const args = Object.fromEntries(required.map(p => [p.name, value(p)]));
      for (const parameter of required) {
        const missing = {...args}; delete missing[parameter.name];
        const response = await t.reject(tool, missing);
        assert.ok(response.message.includes(`Missing required parameter '${parameter.name}'`),
          `Must reject the targeted missing field ${parameter.name}: ${response.message}`);
      }
    }, 'Missing required fields produce a false error envelope and preserve the complete native state.');
    const typed = schema.params.filter(p => ['bool','int','u32','number','vec3','mat4'].includes(p.type));
    if (typed.length) test('Schema validation', `${tool}: scalar and vector types reject malformed values`, [tool], async t => {
      const owner = await adTriangle(t);
      const value = p => ({entity: owner.hash, 'entity[]': [owner.hash], bool: true, int: 1,
        u32: 1, number: 1, string: 'inspect', vec3: [0,0,0], mat4: [1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]})[p.type] ?? [];
      const args = Object.fromEntries(required.map(p => [p.name, value(p)]));
      for (const parameter of typed) {
        const response = await t.reject(tool, {...args, [parameter.name]: {invalidType: true}});
        assert.ok(response.message.includes(`'${parameter.name}'`) && /[Tt]ype/.test(response.message),
          `Must reject the targeted type ${parameter.name}, not a handler-level enum: ${response.message}`);
      }
    }, 'The registered scalar/vector types are validated at the real JSON bridge/CommandBus boundary before mutation.');
  }
}
// END SCHEMA_VALIDATION_CASES

function shortError(error) {
  return {name: error.name, message: error.message, code: error.code ?? null,
    expected: error.expected, actual: error.actual,
    envelope: error.envelope, stack: error.stack?.split('\n').slice(0, 7).join('\n')};
}

async function sourceLocations(toolNames) {
  const files = ['native/src/editor/frame_ai_tools.cpp', 'native/src/editor/command_bus.cpp'];
  const result = {};
  for (const file of files) {
    const lines = (await readFile(file, 'utf8')).split('\n');
    for (const tool of toolNames) {
      const matches = [];
      for (let i = 0; i < lines.length; i++) {
        if (lines[i].includes(`{"${tool}",`)) matches.push(`${file}:${i + 1}`);
      }
      if (matches.length) (result[tool] ??= []).push(...matches);
    }
  }
  return result;
}

function decodedResponse(entry) {
  if (!entry.response) return {transportError: entry.transportError};
  try { return {ok: entry.response.ok, result: decodeNativeEnvelope(entry.tool, entry.response)}; }
  catch { return entry.response; }
}
function compactReproducer(trace, primaryTools) {
  const calls = trace.filter(entry => !entry.observation);
  const readOnly = entry => /(?:\.inspect|\.read|\.list)$/.test(entry.tool)
    || entry.tool.startsWith('diagnostics.') || ['view.project','scene.share','scene.export','measure.gap',
      'animation.sampleTransforms','animation.trajectory'].includes(entry.tool)
    || (entry.tool === 'edit.history' && ['status','inspect'].includes(entry.args.action))
    || (entry.tool === 'shader.quadPatch' && entry.args.enabled === undefined);
  // Keep the authoring workflow; drop redundant intermediate observations. A
  // final observation per tool/owner remains, including native error envelopes.
  // Assertions still run the complete workflow via the printed --filter command.
  const seen = new Set(), keep = new Set();
  for (let i = calls.length - 1; i >= 0; i--) {
    const entry = calls[i], key = `${entry.tool}:${entry.args.id ?? entry.args.entity ?? ''}`;
    if (!readOnly(entry) || !seen.has(key) || entry.response?.ok === false || entry.transportError) keep.add(i);
    seen.add(key);
  }
  // Preserve any observation that introduced an entity/material identity later
  // used in the workflow (notably children returned by scene.inspect after Paste).
  const referenced = new Set();
  const findIds = value => {
    if (typeof value === 'string' && /^[a-f0-9]{32}$/i.test(value)) referenced.add(value);
    else if (Array.isArray(value)) value.forEach(findIds);
    else if (value && typeof value === 'object') Object.values(value).forEach(findIds);
  };
  calls.forEach(entry => findIds(entry.args));
  const introduced = new Set();
  calls.forEach((entry, i) => {
    const result = decodedResponse(entry);
    const scan = value => {
      if (typeof value === 'string' && referenced.has(value) && !introduced.has(value)) { keep.add(i); introduced.add(value); }
      else if (Array.isArray(value)) value.forEach(scan);
      else if (value && typeof value === 'object') Object.values(value).forEach(scan);
    };
    scan(result);
  });
  const sequence = calls.filter((entry, i) => keep.has(i));
  const identities = new Map();
  sequence.forEach((entry, i) => {
    const scan = (value, path) => {
      if (typeof value === 'string' && referenced.has(value) && !identities.has(value)) identities.set(value, {call: i + 1, path});
      else if (Array.isArray(value)) value.forEach((item, index) => scan(item, `${path}[${index}]`));
      else if (value && typeof value === 'object') Object.entries(value).forEach(([key, item]) => scan(item, `${path}.${key}`));
    };
    scan(decodedResponse(entry), 'response');
  });
  const responses = sequence.map((entry, index) => ({entry, index})).filter(({entry, index}) =>
    primaryTools.includes(entry.tool) || entry.response?.ok === false || entry.transportError || index === sequence.length - 1);
  return {sequence, identities, responses};
}
const jsonSequence = values => '[\n' + values.map(value => '  ' + JSON.stringify(value)).join(',\n') + '\n]';

async function writeReport(summary, results, schemas) {
  const locations = await sourceLocations(summary.coveredTools);
  const lines = [
    '# Native frameAI modeling behavioral conformance', '',
    `- Run: ${summary.startedAt}`, `- Commit: \`${summary.commit}\``,
    `- Node: \`${summary.nodeVersion}\`; suite SHA-256: \`${summary.suiteSha256}\`.`,
    `- Bridge SHA-256: \`${summary.bridgeSha256}\``,
    '- Build: `python3 native/tests/build_cpu.py` (portable C++23 CPU core, Release).',
    '- This environment used `CMAKE=/tmp/frame_io_matrix_cmake/cmake/data/bin/cmake`; meshoptimizer v1.3.',
    '- Run command: `node tests/pro-api-behavior-modeling.mjs --report`.',
    `- Cases: **${summary.total} total; ${summary.passed} passed; ${summary.failed} failed**. Exit code: **${summary.failed ? 1 : 0}**.`,
    `- Behavioral cases: **${summary.behavioral.total} total; ${summary.behavioral.passed} passed; ${summary.behavioral.failed} failed**. Schema-validation cases: **${summary.schemaValidation.total} total; ${summary.schemaValidation.passed} passed; ${summary.schemaValidation.failed} failed**.`,
    '- Failures below are active assertions, never expected failures or skipped coverage.',
    '- Each case starts a separate real native bridge process; process shutdown is checked.',
    '- Invalid-input checks compare the native error envelope, SHA-256 of native HASH authoring serialization, scene/selection, history depths and labels, soft-selection settings, plus case-specific inspections. Schema tests also verify the specific rejected parameter and error category.',
    '- Geometry checks use actual native vertices and indices. Independent JS oracles check coordinates, bounds, triangle areas, volume and edge incidence as applicable.',
    '- This certifies CPU CommandBus behavior only. Window/view commands are checked through their native state API; no rendered pixels, desktop UI, DX12 or GPU behavior is claimed.',
    '- Retopology quad counts mean independent disjoint coplanar triangle pairs: the registered QEM API exposes triangles, not authored quad faces. QuadPatch separately checks its real cage.',
    '- Material tests compare object/geometry identities visible through the API, coordinates, topology, counts and bindings. The API does not expose CPU allocation identities, so hidden duplicate allocations cannot be certified absent.',
    '- UV template checks cover reported dimensions and byte count; the API does not return raster pixels. Native translation-only animation samples are explicitly checked in metres; the separate affine-response assertion enforces the full public matrix and millimetre contract.',
    '- Generator operations are real `scene.create` types. Native automatic spline tangents use `smooth`; unsupported `auto` is checked for clean rejection. Generic tag read/set covers morph/physics/curvature; material tags use the material APIs.',
    '- Scope: only this report and `tests/pro-api-behavior-modeling.mjs` are changed. Production mismatches are preserved for follow-up fixes.', '',
    '## Per-group results', '', '| Group | Total | Passed | Failed |', '| --- | ---: | ---: | ---: |',
    ...summary.groups.map(g => `| ${g.group} | ${g.total} | ${g.passed} | ${g.failed} |`), '',
    '## Native source identity', '',
    'These hashes identify the production command implementation tested, independently of unrelated test commits.', '',
    '| Source | SHA-256 |', '| --- | --- |',
    ...Object.entries(summary.sourceHashes).map(([file, hash]) => `| \`${file}\` | \`${hash}\` |`), '',
    '## Registered tools exercised', '',
    `Observed calls cover **${summary.coveredTools.length}** registered tools out of **${schemas.size}** discovered at runtime. Supporting setup/inspection tools are included; this is not a claim that every tool branch is covered.`, '',
    '| Registered tool | Schema/handler source |', '| --- | --- |',
    ...summary.coveredTools.map(tool => `| \`${tool}\` | ${(locations[tool] ?? []).map(x => `\`${x}\``).join(', ') || 'Native registry'} |`), '',
    '## Behavioral discrepancies and reproducers', '',
    'Each sequence below starts in a fresh bridge process. Execute entries sequentially as `{op:"call", tool, args}` and await each response. Captured GUIDs must be replaced with the identity fields returned in the new run; a per-case mapping identifies their producers (`hash`, `guid`, or inspection fields). Do not combine the sequence into api.batch, which has different completion barriers.', '',
    'Snapshot-only and redundant intermediate reads are removed from the JSON sequences. Essential setup, edits and history workflows remain. Each filtered invocation executes the full case and its assertions with fresh runtime identities, providing an immediately runnable reproducer.', ''
  ];
  const failed = results.filter(r => r.status === 'FAIL');
  if (!failed.length) lines.push('No discrepancies found in the covered cases.', '');
  failed.forEach((r, i) => {
    const {sequence, identities, responses} = compactReproducer(r.trace, r.tools);
    lines.push(`### ${i + 1}. ${r.group}: ${r.name}`, '',
      `**Expected contract:** ${r.contract || 'The named behavior and assertions in this case must hold on the native scene.'}`, '',
      `**Tools:** ${r.tools.map(x => `\`${x}\``).join(', ')}`, '',
      `**Relevant source:** ${[...new Set(r.tools.flatMap(x => locations[x] ?? []))].map(x => `\`${x}\``).join(', ') || '`native/src/editor/command_bus.cpp:42` (validation)'}`, '',
      '**Run this reproducer:**', '', '```bash',
      `node tests/pro-api-behavior-modeling.mjs --filter=${"'" + r.name.replaceAll("'", "'\\''") + "'"}`, '```', '',
      '**Observed assertion/response:**', '', '```text', r.error.message, '```', '',
      ...(r.error.envelope ? ['```json', JSON.stringify(r.error.envelope, null, 2), '```', ''] : []),
      '**Minimal isolated JSON call sequence (setup, edits, final observations):**', '', '```json',
      jsonSequence(sequence.map(x => ({tool: x.tool, args: x.args}))), '```', '',
      ...(identities.size ? ['**Identity substitution map (1-based call numbers; decoded responses):**', '',
        '| Captured identity | Producing call | Response field |', '| --- | ---: | --- |',
        ...[...identities].map(([value, producer]) => `| \`${value}\` | ${producer.call} | \`${producer.path}\` |`), ''] : []),
      '**Actual relevant native responses (JSON messages decoded):**', '', '```json',
      jsonSequence(responses.map(({entry,index}) => ({call: index + 1, tool: entry.tool, response: decodedResponse(entry)}))), '```', '');
  });
  lines.push('## Case inventory', '', '| Group | Case | Result |', '| --- | --- | --- |',
    ...results.map(r => `| ${r.group} | ${r.name.replaceAll('|', '\\|')} | ${r.status} |`), '',
    '## Re-running and fixing', '',
    'Run the suite from the repository root after rebuilding the CPU bridge. `--filter=<text>` isolates a case/group; filtered runs do not overwrite this complete report. A failing assertion always makes the process exit nonzero. `--report` refreshes this file with observed totals, source locations and JSON reproducers.', '',
    'Correct production code in a separate task, then re-run these unchanged assertions. Do not mark the reported failures as expected or relax geometry/history/validation requirements to make this suite green.', '');
  await writeFile('work/pro-w2a-api-modeling.md', lines.join('\n'));
}

async function main() {
  const startedAt = new Date().toISOString();
  const filter = process.argv.find(arg => arg.startsWith('--filter='))?.slice(9);
  const exePath = process.env.FRAME_NATIVE_CORE_BRIDGE || (process.platform === 'win32' ? 'native/build/cpu/frame_core_bridge.exe' : 'native/build/cpu/frame_core_bridge');
  const args = {executable: exePath, repoRoot: process.cwd(), mode: 'cpu-core'};
  const discovery = await connectNativeBridge(args);
  const tools = discovery.listTools();
  const schemas = new Map(tools.map(tool => [tool.name, tool]));
  assert.equal(schemas.size, tools.length, 'Registered tool names must be unique');
  const discoveryExit = await discovery.close();
  assert.equal(discoveryExit.code, 0, 'Registry discovery bridge must exit cleanly');
  assert.ok(!discoveryExit.protocolError, discoveryExit.protocolError);
  registerSchemaValidationCases(schemas);
  const chosen = cases.filter(c => !filter || `${c.group} ${c.name}`.includes(filter));
  assert.ok(chosen.length, `No cases match ${filter ?? '(all)'}`);
  const covered = new Set(), results = [];
  for (const c of chosen) {
    const trace = [], start = performance.now();
    let bridge, error;
    try {
      bridge = await connectNativeBridge(args);
      assert.deepEqual(bridge.listTools(), tools, 'Registry must remain stable across test processes');
      const t = await makeContext(bridge, schemas, trace, covered);
      await c.run(t);
    } catch (e) { error = e; }
    finally {
      if (bridge) {
        const exit = await bridge.close();
        if (!error && (exit.code !== 0 || exit.protocolError)) error = Error(`Bridge shutdown failed: ${JSON.stringify(exit)}`);
      }
    }
    const result = {group: c.group, name: c.name, tools: c.tools, contract: c.contract,
      status: error ? 'FAIL' : 'PASS', durationMs: Math.round(performance.now() - start),
      ...(error ? {error: shortError(error)} : {}), trace};
    results.push(result);
    console.log(JSON.stringify({type: 'case', group: result.group, name: result.name,
      status: result.status, durationMs: result.durationMs,
      ...(error ? {error: error.message.split('\n')[0], errorType: error.name} : {})}));
  }
  const groups = [...new Set(results.map(r => r.group))].map(group => {
    const rows = results.filter(r => r.group === group);
    return {group, total: rows.length, passed: rows.filter(r => r.status === 'PASS').length,
      failed: rows.filter(r => r.status === 'FAIL').length};
  });
  for (const group of groups) console.log(JSON.stringify({type: 'group', ...group}));
  let commit = 'unknown';
  try { commit = execFileSync('git', ['rev-parse', 'HEAD'], {encoding: 'utf8'}).trim(); } catch {}
  const sourceHashes = {};
  for (const file of ['native/src/editor/frame_ai_tools.cpp','native/src/editor/command_bus.cpp',
    'native/src/editor/frame_ai_bridge.cpp','tests/native-bridge.mjs']) {
    sourceHashes[file] = createHash('sha256').update(await readFile(file)).digest('hex');
  }
  const category = predicate => {
    const subset = results.filter(predicate);
    return {total: subset.length, passed: subset.filter(r => r.status === 'PASS').length,
      failed: subset.filter(r => r.status === 'FAIL').length};
  };
  const summary = {type: 'summary', startedAt, commit, nodeVersion: process.version,
    suiteSha256: createHash('sha256').update(await readFile('tests/pro-api-behavior-modeling.mjs')).digest('hex'),
    sourceHashes, behavioral: category(r => r.group !== 'Schema validation'),
    schemaValidation: category(r => r.group === 'Schema validation'),
    bridgeSha256: createHash('sha256').update(await readFile(args.executable)).digest('hex'),
    total: results.length, passed: results.filter(r => r.status === 'PASS').length,
    failed: results.filter(r => r.status === 'FAIL').length, groups,
    registeredTools: schemas.size, coveredTools: [...covered].sort(), filtered: Boolean(filter)};
  if (process.argv.includes('--report') && !filter) await writeReport(summary, results, schemas);
  console.log(JSON.stringify(summary));
  process.exitCode = summary.failed ? 1 : 0;
}
main().catch(error => {
  console.error(JSON.stringify({type: 'fatal', status: 'FAIL', error: shortError(error)}));
  process.exitCode = 1;
});

// Real C++ WASM + shipped JS codec. No DOM/GPU simulation and no implementation
// copies: geometry expectations come from analytic volumes and direct input bytes.
import assert from 'node:assert/strict';
import {readFile, writeFile, mkdir} from 'node:fs/promises';
import {createHash} from 'node:crypto';
import {gzipSync, gunzipSync} from 'node:zlib';
import {fileURLToPath} from 'node:url';
import {loadFrameWasm, WasmBooleanOp} from '../native/wasm/frame_wasm_loader.mjs';
import {sceneCommandPlan,projectView} from './scene-command-plan.mjs';
import {H, codecSource} from './hash-codec-fixture.mjs';
import {printSuiteResult} from './test-policy.mjs';
import {loadActualBrowserFrameWasmBridge, loadActualBrowserFrameWasmCore, measureParts, freshBrowserCore, decodeWorkerGltf, decodeWorkerFile, validatedBooleanVolume} from './wasm-browser-core.mjs';
import {embeddedCore} from '../tools/embedded-core.mjs';
import {extractCommandCatalog} from './source-extract.mjs';

const root = new URL('../', import.meta.url);
const bytesOf = value => new Uint8Array(value.buffer, value.byteOffset, value.byteLength);
const digest = value => createHash('sha256').update(value).digest('hex');
const equalBytes = (a, b, label) => assert.deepEqual(Buffer.from(a), Buffer.from(b), label);

function box(scale = 1, x = 0, y = 0, z = 0) {
  return {
    positions: Float32Array.from([x,y,z, x+scale,y,z, x+scale,y+scale,z, x,y+scale,z,
      x,y,z+scale, x+scale,y,z+scale, x+scale,y+scale,z+scale, x,y+scale,z+scale]),
    indices: Uint32Array.from([0,2,1,0,3,2,4,5,6,4,6,7,0,1,5,0,5,4,3,6,2,3,7,6,0,4,7,0,7,3,1,2,6,1,6,5]),
  };
}

function record(type, raw, flags = 0) {
  const head = new Uint8Array(26), dv = new DataView(head.buffer);
  dv.setUint16(0, type | flags, true);
  head.set(Buffer.from('0123456789abcdef0123456789abcdef', 'hex'), 2);
  dv.setBigUint64(18, BigInt(raw.length), true);
  return new Blob([head, raw]);
}

function runDocumentCommand(core, h, name, args, codec) {
    const step = core.editorSessionExec(h, 0, {name, args}, codec);
    if (step.status === 0) return step;
    assert.equal(name, 'authorData.replace');
    assert.equal(step.requests.length, 1);
    const [{kind, slot, params}] = step.requests;
    assert.equal(kind, 35);
    assert.ok(!Object.hasOwn(params, 'op'));
    assert.equal(params.owner, args.owner);
    return core.editorSessionExec(h, 1, {execId:step.execId, replies:[{kind,slot,ok:true}]}, codec);
}

export async function wasmContractMatrix() {
  const wasmBytes = embeddedCore(await readFile(new URL('index.html', root), 'utf8'));
  const wasmModule = await WebAssembly.compile(wasmBytes);
  const api = await loadFrameWasm(wasmModule);
  const accelerated = Function(codecSource + ';return createFrameHashCodec();')();
  accelerated.attachWasm(api);
  const checks = [], calls = new Map(), started = performance.now();
  const invoke = (name, ...args) => {calls.set(name, (calls.get(name) || 0) + 1); return api[name](...args);};
  const check = async (name, run, budgetMs = 5000) => {
    const at = performance.now();
    try { await run(); const ms = performance.now() - at; assert(ms < budgetMs, `Completed operation took ${ms.toFixed(1)} ms, budget ${budgetMs} ms`); checks.push({name, pass: true, ms, budgetMs}); }
    catch (error) { checks.push({name, pass: false, ms: performance.now() - at, budgetMs, error: error.stack || error.message}); }
  };

  await check('Every Frame WASM export has a production browser or worker binding', async () => {
    const host = await readFile(new URL('index.html', root), 'utf8');
    const references = new Set(Array.from(host.matchAll(/\.(frame_wasm_\w+)\b/g), match => match[1]));
    const exports = WebAssembly.Module.exports(wasmModule)
      .map(item => item.name).filter(name => name.startsWith('frame_wasm_'));
    assert.deepEqual(exports.sort(), [...references].sort());
  });

  await check('DXF Bezier and explicit B-spline retain high degrees', async () => {
    const core = await loadActualBrowserFrameWasmCore(), degree = 64;
    for (const explicit of [false, true]) {
      const fields = ['0', 'SECTION', '2', 'ENTITIES', '0', 'SPLINE', '70', '0'];
      if (explicit) {
        fields.push('71', String(degree));
        for (const knot of ['0', '1']) {
          for (let i = 0; i <= degree; ++i) fields.push('40', knot);
        }
      }
      for (let i = 0; i <= degree; ++i) fields.push('10', String(i), '20', String(2 * i), '30', '0');
      fields.push('0', 'ENDSEC', '0', 'EOF');
      const drawing = await decodeWorkerFile(core,'dxf',Buffer.from(fields.join('\n') + '\n'));
      assert.equal(drawing.importReport.curves, 1);
      const shape = core.decodeSplineShape(drawing.objects[1].spline), {vertices, segments} = shape.data;
      const cubic = Object.values(segments)[0];
      assert.equal(shape.params['angle approximation'], 5);
      assert.deepEqual(vertices[cubic.a], [0, 0, 0]);
      assert.deepEqual(vertices[cubic.b], [64, 0, -128]);
      assert.ok(Math.abs(cubic.ha[0] - degree / 3) < 1e-10);
      equalBytes(core.encodeSplineShape(shape), drawing.objects[1].spline, 'DXF canonical SPL1');
    }
    const svg = '<svg xmlns="http://www.w3.org/2000/svg"><path d="M0 0 C5 0 -5 0 0 0 Z"/></svg>';
    const drawing = await decodeWorkerFile(core, 'svg', Buffer.from(svg), null, 'Closed Ω.svg');
    assert.equal(drawing.objects[0].name, 'Closed Ω');
    const bytes = drawing.objects.find(o => o.spline).spline, shape = core.decodeSplineShape(bytes);
    assert.equal(shape.data.sequences.length, 1);
    assert.ok(shape.data.sequences[0].closed);
    assert.equal(shape.data.sequences[0].segments.length, 4);
    equalBytes(core.encodeSplineShape(shape), bytes, 'SVG coincident-midpoint loop canonical SPL1');
  });

  await check('3MF streaming preserves hierarchy, masks, winding and alpha', async () => {
    const core = await loadActualBrowserFrameWasmCore();
    const materials = [{name:'Alpha&', params:[13,93,57,0,0,0,50]}, {name:'B', params:[211,50,55]}];
    const nodes = new Map([
      ['a', {index:0, name:'A "<&>', parent:'root'}],
      ['b', {index:1, name:'B', parent:'root'}],
      ['root', {index:2, name:'Parent'}]
    ]);
    const world = [1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1], mirrored = world.slice();
    mirrored[0] = -1;
    mirrored[12] = 10;
    const part = {owner:'a', vertices:4, triangles:2, material:0, surface:true, world};
    const parts = [part, {...part, owner:'b', material:1, world:mirrored}];
    const vertices = Float32Array.of(0,0,0, 1,0,0, 1,1,0, 0,1,0), triangles = Uint32Array.of(0,1,2, 0,2,3);
    const writer = core.create3mfWriter(materials, nodes, parts);
    const file = Buffer.concat([
      writer.vertices(vertices.subarray(0, 3)), writer.vertices(vertices.subarray(3)),
      writer.triangles(triangles, Uint32Array.of(1, 0)),
      writer.vertices(vertices), writer.triangles(triangles), writer.finish()
    ]);
    writer.close();
    const model = await decodeWorkerFile(core,'3mf',file);
    assert.equal(model.meshes.length, 2);
    assert.deepEqual(model.objects.map(o => o.name), ['Parent', 'A "<&>', 'B']);
    assert.deepEqual([...model.meshes[1].indices], [0,2,1, 0,3,2]);
    assert.equal(model.meshes[1].vertices[0], 10);
    assert.deepEqual(model.meshes[0].ranges.map(r => r.material), [1, 0]);
    assert.equal(model.materials[0].name, 'Alpha&');
    assert.ok(Math.abs(model.materials[0].opac - 50) < 1);
    assert.equal(model.meshes[1].ranges[0].material, 1);
    const cycle = new Map(nodes);
    cycle.set('root', {index:2, name:'Parent', parent:'a'});
    assert.throws(() => core.create3mfWriter(materials, cycle, parts), /cyclic/);
    const invalid = core.create3mfWriter(materials, nodes, parts);
    assert.throws(() => invalid.triangles(triangles), /Invalid/);
    invalid.close();
    assert.throws(() => invalid.vertices(vertices), /Closed/);
    const outOfBounds = core.create3mfWriter(materials, nodes, parts);
    outOfBounds.vertices(vertices);
    assert.throws(() => outOfBounds.triangles(Uint32Array.of(0,1,5)), /Invalid/);
    outOfBounds.close();
    const incomplete = core.create3mfWriter(materials, nodes, parts);
    assert.throws(() => incomplete.finish(), /incomplete/);
    incomplete.close();
  });

  await check('STL reflected, odd-length and out-of-range blocks', async () => {
    const world = Float64Array.of(-2,0,0,0, 0,3,0,0, 0,0,4,0, 11,12,13,1);
    const count = 4097, vertices = Float32Array.of(0,0,0, 1,0,0, 0,1,0);
    const raw = {vertices, indices:Uint32Array.from({length:count*3},(_,i) => i%3)};
    const expected = new Uint8Array(50);
    new Float32Array(expected.buffer,0,12).set([0,-1,0, 11,-13,12, 11,-13,15, 9,-13,12]);
    for (const core of [api, await loadActualBrowserFrameWasmCore()]) {
      const block = core.stlRecords(raw,world,0,count);
      assert.equal(block.byteLength,count*50);
      assert.deepEqual(core.stlRecords(raw,world,count-1,1),expected);
      assert.deepEqual(block.slice(0,50),expected);
      assert.deepEqual(block.slice(-50),expected);
      const degenerate = {vertices,indices:Uint32Array.of(0,0,0)};
      assert.deepEqual(core.stlRecords(degenerate,world,0,1).slice(0,12),new Uint8Array(12));
      assert.throws(() => core.stlRecords({vertices,indices:Uint32Array.of(0,1,3)},world,0,1),/Float32/);
      const invalid = world.slice();
      invalid[12] = Number.MAX_VALUE;
      assert.throws(() => core.stlRecords(raw,invalid,0,1),/Float32/);
      assert.deepEqual(block.slice(-50),expected);
    }
  });

  await check('GLB shared writer streams packed normals, per-corner UV, repeated nodes, masks and image bytes', async () => {
    const core = await loadActualBrowserFrameWasmCore();
    const matrix = x => Float64Array.of(1,0,0,0,0,1,0,0,0,0,1,0,x,0,0,1);
    const count = 16001, indices = Uint32Array.from({length:count*3}, (_,i) => i%3);
    const geometry = {id:0,points:Float32Array.of(0,0,0, 3000,0,0, 0,4000,0),
      packed:Uint32Array.of(0,0, 1,0x7fff, 2,0x7fff0000),indices};
    const uv = Float32Array.from({length:count*6}, (_,i) => (i%6)/8);
    const faces = Uint32Array.from({length:count}, (_,i) => +(i>0));
    const first = {owner:0,geometry,uv,uvId:1,faces}, second = {...first,owner:1};
    const projected = {owner:2,geometry,material:0,uvId:0,projection:matrix(0)};
    const params = Float64Array.of(180,50,25,0,50,40,25,0,4,0,0,0,2,45,100,0,1,1.72,0,1);
    const input = {
      materials:[
        {name:'Coat μ',params,textures:[0,-1,-1,-1,-1,-1,-1,-1],flags:4},
        {name:'Second',textures:Array(8).fill(-1),flags:0},
        {name:'Unused',textures:Array(8).fill(-1),flags:0}
      ],
      nodes:[{name:'Root "quoted"',parent:-1,local:matrix(1250)},
        {name:'Child',parent:0,local:matrix(-250)},{name:'Projection',parent:-1,local:matrix(0)}],
      meshes:[first,second,projected]
    };
    const picture = JSON.parse(await readFile(new URL('tests/scenes/material-selects.gltf',root),'utf8'));
    const bytes = Buffer.from(picture.images[0].uri.split(',')[1],'base64');
    const build = () => {
      const writer=core.createGlbWriter(input);
      try{
        assert.deepEqual([...writer.recipes],[0,0,-1,-1]);
        assert(writer.image(bytes));
        return writer.finish();
      }finally{writer.close();}
    };
    const glb=Buffer.from(await build().arrayBuffer()),length=glb.readUInt32LE(12),bin=28+length;
    const doc=JSON.parse(glb.subarray(20,20+length));
    const view=i=>{const v=doc.bufferViews[i];return glb.subarray(bin+v.byteOffset,bin+v.byteOffset+v.byteLength);};
    const values=i=>view(doc.accessors[i].bufferView);
    assert.equal(glb.readUInt32LE(8),glb.length);
    assert.equal(bin+doc.buffers[0].byteLength,glb.length);
    assert(doc.bufferViews.every(v=>!(v.byteOffset&3)));
    assert.deepEqual(doc.scenes[0].nodes,[0,2]);assert.deepEqual(doc.nodes[0].children,[1]);
    assert.equal(doc.nodes[0].name,'Root "quoted"');assert.equal(doc.nodes[0].matrix[12],1.25);
    assert.equal(doc.nodes[1].matrix[12],-.25);assert.equal(doc.nodes[0].mesh,doc.nodes[1].mesh);
    assert.equal(doc.meshes.length,2);
    const [a,b]=doc.meshes[0].primitives;
    assert.deepEqual([a.material,b.material],[0,1]);assert.equal(doc.accessors[b.indices].count,indices.length-3);
    assert.equal(values(b.indices).readUInt32LE((indices.length-4)*4),indices.length-1);
    const attrs=a.attributes;
    assert.deepEqual(doc.accessors[attrs.POSITION].max,[3,4,0]);
    equalBytes(values(attrs.NORMAL).subarray(0,36),bytesOf(Float32Array.of(0,0,1,1,0,0,0,1,0)),'octahedral normals');
    equalBytes(values(attrs.TEXCOORD_0),bytesOf(uv),'corner UV stream');
    assert.equal(doc.accessors[doc.meshes[1].primitives[0].attributes.TEXCOORD_0].count,3);
    assert.deepEqual(doc.materials.map(m=>m.name),['Coat μ','Second']);
    assert.equal(doc.materials[0].alphaMode,'MASK');assert.equal(doc.materials[0].alphaCutoff,.45);
    assert.equal(doc.materials[0].extensions.KHR_materials_ior.ior,1.72);
    equalBytes(view(doc.images[0].bufferView),bytes,'preserve original texture bytes');
    const reopened=await decodeWorkerGltf(core,glb,null,{units:1000});
    assert.ok(reopened.objects.some(o=>o.name==='Child'));
    assert.ok(reopened.materials.some(m=>m.name==='Coat μ'));
    indices[0]=3;
    assert.throws(build,/Invalid GLB stream/);
    indices[0]=0;
    equalBytes(new Uint8Array(await build().arrayBuffer()),glb,'a failed stream leaves a fresh export unchanged');
  });

  await check('glTF sparse zero runs, GLTE resources and GLB chunk bounds', async () => {
    const count = 100000002, uri = 'positions-\u03bb\ud83d\udd2c.bin';
    const png = Uint8Array.from(Buffer.from('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAusB9Y9ZlWQAAAAASUVORK5CYII=', 'base64'));
    const bytes = new Uint8Array(32 + png.length);
    bytes.set(png,32);
    new Float32Array(bytes.buffer, 0, 6).set([1,0,0, 0,1,0]);
    new Uint32Array(bytes.buffer, 24, 2).set([count - 2, count - 1]);
    const resources = [{uri, bytes}], doc = {
      asset:{version:'2.0'}, buffers:[{uri,byteLength:bytes.length}],
      bufferViews:[{buffer:0,byteLength:24},{buffer:0,byteOffset:24,byteLength:8},{buffer:0,byteOffset:32,byteLength:png.length}],
      images:[{bufferView:2,mimeType:'image/png'}],
      accessors:[{type:'VEC3',componentType:5126,count,min:[0,0,0],max:[1,1,0],
        sparse:{count:2,indices:{bufferView:1,componentType:5125},values:{bufferView:0}}}],
      meshes:[{primitives:[{attributes:{POSITION:0}}]}],
      nodes:[{name:'Root',children:[2,1]},{name:'A',mesh:0},{name:'B',mesh:0},{name:'C',mesh:0}],
      scenes:[{nodes:[3,0]}],scene:0
    };
    const json = Buffer.from(JSON.stringify(doc).replace('"uri"', '"u\\u0072i"'));
    const glb = Buffer.alloc(20 + Math.ceil(json.length / 4)*4, 32);
    for (const [i,n] of [0x46546c67,2,glb.length,glb.length-20,0x4e4f534a].entries()) glb.writeUInt32LE(n,i*4);
    json.copy(glb,20);
    const browser = await loadActualBrowserFrameWasmCore();
    for (const core of [api, browser]) {
      for (const input of [json,glb]) {
        const out = await decodeWorkerGltf(core,input,resources,{units:1});
        assert.deepEqual(out.objects.map(o => [o.name,o.parentIndex]),[['C',-1],['Root',-1],['B',1],['A',1]]);
        assert.deepEqual([...out.meshes[0].vertices],[0,0,0,1,0,0,0,1,0]);
        assert.deepEqual([...out.meshes[0].indices],[0,1,2]);
        assert.deepEqual(out.images[0],png);
        assert.equal(out.meshes[0].vertices.buffer,out.meshes[0].indices.buffer);
        assert.notEqual(out.images[0].buffer,out.meshes[0].vertices.buffer);
      }
      const short = Buffer.from(glb);
      short.writeUInt32LE(short.length - 4,8);
      await assert.rejects(() => decodeWorkerGltf(core,short,resources),/GLB/);
      const bad = {...doc,accessors:[{type:'VEC3',componentType:5121,count:3,bufferView:0,byteOffset:2**32}]};
      await assert.rejects(() => decodeWorkerGltf(core,Buffer.from(JSON.stringify(bad)),resources),/geometry|accessor/i);
    }

    // Worker requests are single-use. Abandoning one or failing GLTE validation
    // must release its document without affecting any other byte result.
    const {exports:ex,memory} = api, packet = browser.packGlte(resources);
    const alloc = data => {
      const p = ex.frame_wasm_alloc(data.length);
      new Uint8Array(memory.buffer,p,data.length).set(data);
      return p;
    };
    const payload = h => new Uint8Array(memory.buffer,ex.frame_wasm_bytes_ptr(h),ex.frame_wasm_bytes_len(h));
    const p = alloc(glb), q = alloc(packet);
    const open = () => ex.frame_wasm_prepare_gltf(p,glb.length);
    const finish = (h,n=packet.length) => ex.frame_wasm_finish_gltf(h,q,n,1,0);
    const active = open(), cancelled = open(), failed = open();
    let result = 0;
    try {
      assert(active && cancelled && failed);
      ex.frame_wasm_bytes_free(cancelled);
      assert.equal(ex.frame_wasm_bytes_len(cancelled),0);
      assert.equal(finish(cancelled),0);
      assert.equal(finish(failed,3),0);
      assert.equal(finish(failed),0);
      memory.grow(1);
      const uris = payload(active);
      assert.equal(new DataView(uris.buffer,uris.byteOffset).getUint32(0,true),uris.length - 4);
      assert.equal(new TextDecoder().decode(uris.subarray(4)),uri);
      result = finish(active);
      assert(result);
      assert.equal(finish(active),0);
      assert.equal(finish(result),0);
      const owned = browser.unpackGlto(payload(result));
      assert.deepEqual([...owned.meshes[0].indices],[0,1,2]);
      const splitImages = Function(browser.workerRuntimeSource('mesh') + ';return readFrameGltoImages;')();
      const split = splitImages(payload(result),true), view = browser.unpackGlto(split.rawBytes,split);
      assert.equal(view.meshes[0].vertices.buffer,split.rawBytes.buffer);
      assert.equal(view.meshes[0].indices.buffer,split.rawBytes.buffer);
      assert.notEqual(view.images[0].buffer,split.rawBytes.buffer);
      ex.frame_wasm_bytes_free(result);
      result = 0;
      memory.grow(1);
      assert.deepEqual(view,owned);
      assert.deepEqual(view.images[0],png);
    } finally {
      for (const h of [active,failed,result]) ex.frame_wasm_bytes_free(h);
      ex.frame_wasm_free(p);
      ex.frame_wasm_free(q);
    }
  });

  await check('Camera detail uses projected cells across bounded batches, views and visible copies',async()=>{
    const core=await loadActualBrowserFrameWasmCore();
    const view={camPos:[0,0,100],halfH:100,focal:1,ortho:false};
    const target={boundsMin:[0,0,0],boundsMax:[0,0,0]};
    const row=(size,full=8)=>({mesh:{...target,fastPatch:{fullLod:full,avgPatchSize:size}},level:0});
    const cases=[[0,1],[8,1],[8.01,3],[24,3],[24.01,8],[320,8]];
    const owners=Array.from({length:513},(_,i)=>row(cases[i%cases.length][0]));
    core.selectPatchLevels([view],owners);
    owners.forEach(({level},i)=>assert.equal(level,cases[i%cases.length][1]));
    const scale={...target,frameWorld:[1,0,0,0,0,4,0,0,0,0,1,0,0,0,0,1]};
    const span=row(8),hidden=row(8),locked=row(1),edge=row(8);
    span.reps=[...Array(256).fill(target),scale];
    hidden.reps=[{...scale,frameVisible:false}];
    locked.level=8;
    edge.mesh.boundsMin=[-2,0,0];edge.mesh.boundsMax=[2,0,0];
    core.selectPatchLevels([view],[span,hidden,locked,edge]);
    assert.deepEqual([span.level,hidden.level,locked.level,edge.level],[8,1,8,3]);
    const multi=row(1),cap=row(256,256);
    core.selectPatchLevels([view,{...view,ortho:true}],[multi]);
    core.selectPatchLevels([view],[cap]);
    assert.equal(multi.level,8);
    assert.equal(cap.level,41);
    const call=api.exports.frame_wasm_fast_patch_levels_v1,end=api.memory.buffer.byteLength;
    for(const args of [[0,1,1],[end-8,1,1],[end-177,1,1],[end-176,0,1],[end-176,1,0],[end-176,1,0xffffffff]])
      assert.equal(call(...args),0);
  });

  await check('Directional measurement validates its plan, intervals and input ranges',async()=>{
    const {measureClearance: measure} = await loadActualBrowserFrameWasmBridge();
    const {frame_wasm_clearance_plan_v1: begin, frame_wasm_clearance_measure_v1: solve} = api.exports;
    for (const [ptr,n] of [[0,76],[api.memory.buffer.byteLength-72,76],[1,0xffffffff]]) {
      assert.equal(begin(ptr,n),0);
      assert.equal(solve(0,ptr,n),0);
    }
    const plan = measure.plan({mode:'projection',direction:[0,0,-Number.MIN_VALUE]});
    assert.equal(plan.status,0);
    try { assert.deepEqual([plan.projectionMat[0],plan.projectionMat[4],plan.projectionMat[8]],[0,0,-1]); }
    finally { plan.close(); }
    for (const direction of [[0,0,0],[NaN,1,0],[1,Infinity,1]])
      assert.equal(measure.plan({mode:'projection',direction}).status,2);
    for (const [[a,b,c,d],expected] of [
      [[1,1,0,2],[-1,-1,0,-.001,true]],[[2,4,0,2],[-4,0,0,-.004,false]],[[1,4,2,6],[-2,-5,2,-.002,true]]
    ]) {
      const out = measureParts(measure,{mode:'projection',direction:[0,1,0]},
        [{range:{min:a,max:b},vertexCount:2**32+13},{range:{min:c,max:d},vertexCount:4}]);
      assert.deepEqual([out.intervalA,out.intervalB,out.verticesA,out.verticesB],[[a,b],[c,d],2**32+13,4]);
      assert.deepEqual([out.gap,out.reverseGap,out.projectionOverlap,out.signedGapMeters,out.overlap],expected);
      assert.equal(out.signedGapMm,out.gap);
    }
  });

  await check('Projection copies retain translated extremes and distinct Float64 rows',async()=>{
    const core=await loadActualBrowserFrameWasmCore(),identity=[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1];
    const call=api.exports.frame_wasm_measure_geometry_v1,p=api.exports.frame_wasm_alloc(128+7*224);
    try{
      const d=new Float64Array(api.memory.buffer,p,16+23*7),u=new Uint32Array(api.memory.buffer,p,32+46*7);
      const x=1+Number.EPSILON,z=1e12,slots=[{},{}];
      const inputs=[[1,z,-1],[2,5,-1],[1,z+1,0],[2,5,1],[1,z-1,2],[x,z,4],[x,z,5]];
      d.set(identity);
      const meshes=inputs.map(([a,t,prev],i)=>{
        const f=identity.slice();f[0]=a;f[12]=t;
        d.set(f,16+i*23);u[32+i*46+44]=prev;u[32+i*46+45]=0;
        return {frameWorld:f,positions:slots[+(a===2)],vertexCount:10};
      });
      for(const [ptr,n,mode] of [[0,7,2],[p+1,1,2],[p,0,2],[p,0xffffffff,2],[p,1,3],[api.memory.buffer.byteLength-312,1,2]])
        assert.equal(call(ptr,n,mode),0);
      u[32+6*46+44]=6;const before=u.slice();
      assert.equal(call(p,7,2),0);assert.deepEqual(u,before);
      u[32+6*46+44]=5;assert.equal(call(p,7,2),1);
      assert.equal(u[24],4);
      assert.deepEqual(Array.from({length:4},(_,i)=>u[32+20*i+18]),[1,2,4,5]);
      const result=core.measureGeometry(meshes,identity,false,true);
      assert.deepEqual(Array.from(result.meshes,v=>meshes.indexOf(v)),[1,2,4,5]);
      assert.deepEqual(Array.from(result.meshes,(_,i)=>result.values[i*10+8]),[5,z+1,z-1,z]);
      assert.ok(result.meshes.every((_,i)=>result.values[10*i+6]===0));
    }finally{api.exports.frame_wasm_free(p);}
  });

  await check('Bounds prove containment, preserve tiny shear, and never cull dirty or selected vertices',async()=>{
    const core=await loadActualBrowserFrameWasmCore(),identity=[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1];
    const make=(scale=1,shear=0,x=0)=>({positions:{},vertexCount:12,
      frameWorld:[scale,0,0,0,shear,scale,0,0,0,0,scale,0,x,0,0,1],
      localBoundsMin:[-1,-1,-1],localBoundsMax:[1,1,1]});
    const rows=[make(3),make(1,.1),make(1,.3,4),{...make(1),frameConservative:true},
      {...make(),fastPatch:{boundsDirty:true}},{...make(),replicaSource:{fastPatch:{boundsDirty:true}}}];
    const plan=core.measureGeometry(rows,identity);
    assert.deepEqual(Array.from(plan.exact.min),[-3,-3,-3]);
    assert.deepEqual(Array.from(plan.exact.max),[3,3,3]);
    assert.deepEqual(Array.from(plan.meshes,m=>rows.indexOf(m)),[2,3,4,5]);
    assert.equal(plan.preview.max[0],5.3);
    assert.equal(core.measureGeometry(rows,identity,true).meshes.length,rows.length);
    const near=core.measureGeometry([make(1,1e-13)],identity);
    assert.equal(near.exact,null);assert.equal(near.meshes.length,1);
    const all=Array.from({length:1703},(_,i)=>make(1,.25,i===913?1e8:i));
    const extreme=core.measureGeometry(all,identity,false,true);
    assert.deepEqual(Array.from(extreme.meshes,m=>all.indexOf(m)),[0,913]);
    const far=1e12+.25;
    const two=core.measureGeometry([make(-2,0,far)],identity);
    assert.equal(two.meshes.length,0);assert.equal(two.exact.min[0],far-2);assert.equal(two.exact.max[0],far+2);
    assert.equal(new Float32Array(plan.packed.buffer)[12],4,'Further calls do not invalidate a queued GPU packet');
  });

  await check('Spline display rows compare exact controls and preflight the whole page',()=>{
    const {frame_wasm_spline_display_v1:match,frame_wasm_alloc:alloc,frame_wasm_free:free}=api.exports;
    const p=alloc(62*8)>>>0;
    try{
      const f=new Float64Array(api.memory.buffer,p,62);
      f.fill(0);f[28]=f[31+28]=1;f[31+5]=-0;
      f[29]=7;f[31+13]=6;f[31+29]=7;
      const initial=f.slice();
      for(const [start,n,k] of [[0,2,1],[p+2,1,1],[api.memory.buffer.byteLength-8,1,1],[p,2,3],[p,0,2]]){
        assert.equal(match(start,n,k,1,1),0);
        assert.deepEqual(f,initial);
      }
      for(const index of [31+1,31+13,31+29]){
        f[index]=NaN;
        assert.equal(match(p,2,1,1,1),0);
        assert.deepEqual(f.slice(0,31),initial.slice(0,31));
        f.set(initial);
      }
      assert.equal(match(p,2,1,1,1),1);
      assert.equal(f[28],0);assert.ok(f[31+28]>0);
      assert.deepEqual([f[29],f[30],f[31+29],f[31+30]],[7,3,6,1]);
    }finally{free(p);}
  });

  await check('Spline wire buffers reject overlap, invalid slots and short packets',()=>{
    const {frame_wasm_spline_wire_v1:wire,frame_wasm_alloc:alloc,frame_wasm_free:free}=api.exports;
    const p=alloc(256)>>>0;
    try{
      const initial=new Uint32Array(api.memory.buffer,p,64).fill(0);
      initial[3]=0x3f800000;
      const before=initial.slice();
      for(const args of [[p,1,3,0],[p+1,1,2,0],[api.memory.buffer.byteLength-8,1,2,0],
                         [p,1,2,2,p,1],[p,1,2,2,p+64,3],[p,1,2,3]]){
        assert.equal(wire(...args),0);assert.deepEqual(initial,before);
      }
      assert.equal(wire(p,1,2,0),1);
      assert.equal(initial[0],1);assert.equal(initial[6+8+3],1);
    }finally{free(p);}
  });

  await check('Patch links retain authored subedge order and the nearest available span',()=>{
    const {frame_wasm_spline_wire_v1:wire,frame_wasm_alloc:alloc,frame_wasm_free:free}=api.exports;
    const p=alloc(128)>>>0;
    try{
      const f=new Uint32Array(api.memory.buffer,p,32).fill(0);
      // Four subedges, three authored ranges (one empty), five slot IDs.
      f.set([5, 1,1, 0,0xffffffff, 2,0, 1,0, 0,2, 2,3, 0,0, 9,3,5,6,8]);
      const valid=f.slice(),reject=(...args)=>{const before=f.slice();assert.equal(wire(...args),0);assert.deepEqual(f,before);};
      for(const [i,value] of [[0,0xffffffff],[3,3],[10,6],[12,4],[18,16]]){
        f.set(valid);f[i]=value;reject(p,4,16,3,0,3);
      }
      f.set(valid);reject(p+1,4,16,3,0,3);reject(p,0xffffffff,16,3,0,3);reject(p,4,16,3,0,0xffffffff);
      assert.equal(wire(p,4,16,3,0,3),1);
      assert.deepEqual(Array.from(f.subarray(0,5)),[7,4,1,6,15]);
    }finally{free(p);}
  });

  await check('Spline sample pages reject truncated, nonintegral and malformed continuation rows before writing',()=>{
    const {frame_wasm_spline_bounds_v1:bounds,frame_wasm_alloc:alloc,frame_wasm_free:free}=api.exports;
    const p=alloc(256)>>>0;
    try{
      const f=new Float64Array(api.memory.buffer,p,32).fill(17);
      f[12]=1;f[18]=1;
      const reject=(...args)=>{const before=f.slice();assert.equal(bounds(...args)>>>0,0xffffffff);assert.deepEqual(f,before);};
      for(const args of [[p,11,0],[p,12,2],[p+1,12,0],[0,12,0],[api.memory.buffer.byteLength-8,12,0],
                         [p,0xffffffff,0],[p,17,0],[p,23,0]])reject(...args);
      for(const n of [2,2.5,.5,Infinity,-Infinity,NaN,-1]){f[12]=n;reject(p,n===-1?24:18,0);}
      f.set([-1,-0,3,2],12);assert.equal(bounds(p,18,0),0);
      f.set([1,+0,-2,1],12);assert.equal(bounds(p,18,1),1);
      assert.deepEqual(Array.from(f.subarray(0,6)),[-0,-2,1,+0,3,2]);
      assert.deepEqual(f.subarray(12,18),f.subarray(0,6));
    }finally{free(p);}
  });

  await check('Float64 spline poses validate their packet and rebase before narrowing to GPU controls',()=>{
    const {frame_wasm_fast_patch_controls_v1:pack,frame_wasm_alloc:alloc,frame_wasm_free:free}=api.exports;
    const raw=alloc(94*4+7);
    try{
      const p=((raw+7)&~7)>>>0;
      const f=new Float64Array(api.memory.buffer,p,47),w=new Uint32Array(api.memory.buffer,p,94);
      const gpu=new Float32Array(api.memory.buffer,p+78*4,16);
      const setup=()=>{
        f.fill(0);
        f.set([10000000.125,0,0,10000000.375,0,0],9);
        w.set([0,1],42);
        f[22]=8;
        f.set([-1,3,.5,3, 0,3000,0,0, 1,3000,0,0, 3,0,.004,0],23);
        gpu.fill(-17);
      };
      setup();
      assert.equal(pack(p,94,2,1,12),2);
      assert.equal(f[6],10003000.375);
      assert.deepEqual([gpu[0],gpu[4],gpu[13]],[-.25,0,Math.fround(.004)]);
      for(const [index,value] of [[26,-1],[26,1.5],[26,4],[26,NaN],[27,-1],[27,.5],[27,4],[27,NaN],
                                  [25,Infinity],[28,Number.MAX_VALUE]]){
        setup();f[index]=value;
        assert.equal(pack(p,94,2,1,12),0);
        assert.ok(gpu.every(n=>n===-17));
      }
      for(const [n,flags] of [[93,12],[86,12],[94,4],[94,14],[62,12],[94,28]]){
        setup();assert.equal(pack(p,n,2,1,flags),0);
        assert.ok(gpu.every(n=>n===-17));
      }
    }finally{free(raw);}
  });

  await check('Patch control rows reject invalid spans before writing and respect capacity',()=>{
    const {frame_wasm_fast_patch_jobs_v1:jobs,frame_wasm_fast_patch_controls_v1:pack,
      frame_wasm_spline_samples_v1:edge}=api.exports;
    const raw=api.exports.frame_wasm_alloc(576);
    try{
      const p=((raw+7)&~7)>>>0,end=api.memory.buffer.byteLength;
      const words=new Uint32Array(api.memory.buffer,p,64);
      words.fill(0xdeadbeef);
      words.set([2,9,10,1,1,8,12,14,24]);
      const initial=words.slice();
      for(const args of [[p,9,8,2],[p,8,64,2],[p,9,64,1],[p+1,9,64,2],[end-4,9,64,2]]){
        assert.equal(jobs(...args,64),0);assert.deepEqual(words,initial);
      }
      assert.equal(jobs(p,9,64,2,7),0,'A range needs four words beyond the GPU header');
      assert.deepEqual(words,initial);
      assert.equal(jobs(p,9,10,2,8),12,'Sizing preserves all source rows before growth');
      assert.deepEqual(words,initial);
      assert.equal(jobs(p,9,64,2,8),12);
      assert.deepEqual(Array.from(words.slice(0,12)),[1,2,1,6,2,9,10,1,8,6,12,12]);
      assert.deepEqual(words.slice(12),initial.slice(12));
      const controls=new Float64Array(api.memory.buffer,p,14),out=p+128;
      controls.fill(0);controls[3]=5;
      const untouched=words.slice(32);
      assert.equal(pack(end-8,60,2,1,4),0);
      assert.equal(pack(p+1,60,2,1,4),0);
      controls[12]=10;controls[13]=4;
      assert.equal(edge(p,1,1,out,16),5);
      for(const args of [[end-8,1,1,out,16],[p,2,1,out,16],[p,1,6,out,16],[p,1,0,end-8,16],
                          [p,0,1,out,16],[p+1,1,0,out,16],[p,1,0,p+8,16],[p,1,0,out,2]])
        assert.equal(edge(...args),0);
      for(const n of [NaN,1.25,0,1,-1,0xffffffff]){
        controls[13]=n;
        assert.equal(edge(p,1,0,out,16),0);
      }
      controls[13]=0;assert.equal(edge(p,1,2,out,16),0);
      controls[13]=1;assert.equal(edge(p,1,3,out,16),0);
      controls[1]=NaN;
      assert.equal(edge(p,1,1,out,16),0);
      assert.deepEqual(words.slice(32),untouched);
      // Expanding knots in the output buffer must preserve rows not yet read.
      controls[1]=0;controls[13]=2;
      const rows=new Float64Array(api.memory.buffer,out,16);
      rows.fill(-123);
      for(const mode of [3,4]){
        rows.set([0,.25,1]);
        const unexpanded=rows.slice();
        assert.equal(edge(p,1,mode,out,14),3);
        assert.deepEqual(rows,unexpanded,'A short buffer reports the required rows without writing');
        assert.equal(edge(p,1,mode,out,15),3);
        assert.deepEqual(Array.from(rows),[
          0,0,0,0,0, .25,.25,.78125,0,0, 1,1,5,0,0, -123]);
        for(const mid of [0,1,NaN]){
          rows.set([0,mid,1]);
          const prior=rows.slice();
          assert.equal(edge(p,1,mode,out,15),0);
          assert.deepEqual(rows,prior);
        }
      }
      // Interior rows are concatenated directly, with no endpoint padding.
      const second=new Float64Array(api.memory.buffer,p+112,14);
      second.set(controls);second[13]=4;
      const result=new Float64Array(api.memory.buffer,p+224,5);
      result.fill(-123);
      assert.equal(edge(p,2,0,p+224,4),4);
      assert.deepEqual(Array.from(result),[.5,.25,.5,.75,-123]);
      // Two replay rows with different lengths. Validation covers the second
      // row before expanding the first, and exact capacity leaves the tail alone.
      const packetRows=new Float64Array(api.memory.buffer,p+224,43);
      for(const mode of [3,4]){
        packetRows.fill(-123);
        packetRows.set([0,.25,1],2);
        packetRows.set([0,.1,.2,.9,1],17);
        const short=packetRows.slice();
        assert.equal(edge(p,2,mode,p+224,41),8);
        assert.deepEqual(packetRows,short);
        packetRows[19]=.05;
        const invalid=packetRows.slice();
        assert.equal(edge(p,2,mode,p+224,42),0);
        assert.deepEqual(packetRows,invalid);
        packetRows[19]=.2;
        assert.equal(edge(p,2,mode,p+224,42),8);
        assert.deepEqual([...packetRows.slice(0,2)],[3,5]);
        assert.deepEqual(Array.from({length:8},(_,i)=>packetRows[2+5*i]),[0,.25,1,0,.1,.2,.9,1]);
        assert.equal(packetRows[42],-123);
      }
      // Two vertices and one CAD segment. The packet stops before the sentinel.
      words.fill(0); words[62]=0xabcdef01;
      const packet=new Float64Array(api.memory.buffer,p,23);
      packet[9]=21000;packet[12]=21000.1;words[43]=1;packet[22]=8;
      const untouchedPacket=words.slice();
      for(const args of [[61,2,1,4],[63,2,1,4],[62,0xffffffff,1,4],[62,2,1,8],[62,2,1,1]]){
        assert.equal(pack(p,...args),0);
        assert.deepEqual(words,untouchedPacket);
      }
      packet[9]=NaN;assert.equal(pack(p,62,2,1,4),0);packet[9]=21000;
      assert.equal(pack(p,62,2,1,4),2);
      assert.equal(packet[6],21000.05);
      assert.equal(words[57],0);
      assert.equal(words[61],1);
      assert.equal(words[62],0xabcdef01);
      // Count fields cannot reserve storage beyond the packet, including
      // optional rows whose flags are read from the same FPP1 header.
      for(const [flags,slot,len] of [[0,3,48],[0,4,48],[0,5,48],[0,6,48],[4,7,48],[16,16,80]]){
        words.fill(0);words[0]=0x31505046;words[1]=flags;words[slot]=0xffffffff;
        assert.equal(api.exports.frame_wasm_fast_patch_subdiv_key(p,len),0);
      }
    }finally{api.exports.frame_wasm_free(raw);}
  });

  await check('HASH owners preserve exact GUID order and bytes across multiple windows',async()=>{
    const core=await loadActualBrowserFrameWasmCore(),base='fedcba987654321001234567';
    const codec=Function(codecSource+';return createFrameHashCodec();')();
    codec.attachWasm(core);
    const owners=ids=>codec.typed(codec.T.ids,ids);
    const all=Array.from({length:100003},(_,i)=>base+(100003-i).toString(16).padStart(8,'0'));
    for(const count of [0,1,5,4095,4096,4097,all.length]){
      const ids=all.slice(0,count),before=core.diagnostics().stats.hashOwnerBlocks;
      const raw=owners(ids),windows=core.diagnostics().stats.hashIdWindows;
      equalBytes(raw,Buffer.from(ids.join(''),'hex'),'flat owners '+count);
      const restored=await codec.read(null,{type:codec.T.ids,encoding:codec.T.ids,offset:0,length:raw.length},()=>raw);
      assert.deepEqual(restored,ids);
      assert.equal(core.diagnostics().stats.hashIdWindows-windows,count>1?Math.ceil(count/4096):0);
      assert.equal(core.diagnostics().stats.hashOwnerBlocks-before,Math.ceil(count/4096));
    }
    const first=all[0],short=first.slice(1);
    for(const bad of [[short,first+'0'],[first.toUpperCase()],[short+'!'],[short+'é'],[null],[...all.slice(0,4096),short+'g']])
      assert.throws(()=>owners(bad),/Invalid HASH identifier/);
    equalBytes(owners([first]),Buffer.from(first,'hex'),'valid retry');
    const saved=codec.idBytes(first),other=codec.idBytes(all[1]);
    assert.equal(codec.hex(saved),first);
    assert.equal(codec.hex(other),all[1]);
    for(const n of [1,17,32,65535,65536,65539]){
      const a=Uint8Array.from({length:n+1},(_,i)=>i).subarray(1);
      assert.equal(codec.hex(a),Buffer.from(a).toString('hex'));
    }
    const convert=api.exports.frame_wasm_hash_ids_v1,end=api.memory.buffer.byteLength;
    const scratch=convert(0,0,3)>>>0;
    assert.ok(scratch>0&&scratch+32<=end);
    const text=new Uint8Array(api.memory.buffer,scratch,32);
    text.set(new TextEncoder().encode('0123456789abcdef'.repeat(2)));
    assert.equal(convert(scratch,32,0),16);
    assert.equal(convert(scratch,32,2),32);
    assert.equal(new TextDecoder().decode(text),'0123456789abcdef'.repeat(2));
    assert.equal(convert(0,0,3)>>>0,scratch);
    for(const [ptr,len] of [[0,32],[end-32,0],[end-32,31],[end-31,32],[end-32,0xffffffe0]])
      for(const mode of [0,1,2,3])assert.equal(convert(ptr,len,mode),0);
    const ptr=api.exports.frame_wasm_alloc(32)>>>0;
    try{assert.equal(convert(ptr,32,3),0);}finally{api.exports.frame_wasm_free(ptr);}
  });

  await check('HASH owner fields include empty names, exact defaults and every flag combination',async()=>{
    const core=await loadActualBrowserFrameWasmCore(),rows=[],expected=[];
    assert.equal(typeof core.hashOwnerFields,'function','Expected shared owner field decisions');
    for(const type of [0,1,2])for(const flags of [0,1,2,3,4,5,6,7,131])for(const parent of [null,'a'.repeat(32)])
      for(const name of ['','Scene','Mesh','Group','Mesh\0','Scene   ','\u0153cene','\u014desh','\uFEFFScene','Scene'+'x'.repeat(500)]){
        rows.push({name,type,flags,parent});
        expected.push((type!==1?1:0)|(name!==(type===0?'Scene':'Mesh')?2:0)|(parent?4:0)|(flags!==3?8:0));
      }
    const n=rows.length;
    while(rows.length<8193){rows.push(rows[rows.length%n]);expected.push(expected[expected.length%n]);}
    const before=core.diagnostics().stats.hashFieldBatches;
    for(let at=0;at<rows.length;at+=4096)
      assert.deepEqual(Array.from(core.hashOwnerFields(rows,at)),expected.slice(at,at+4096));
    assert.equal(core.diagnostics().stats.hashFieldBatches-before,3);
    const call=api.exports.frame_wasm_hash_owner_fields_v2,end=api.memory.buffer.byteLength;
    for(const [ptr,len,n] of [[0,16,1],[end-16,0,1],[end-16,15,1],[end-15,16,1],[end-16,0xfffffffc,1],[end-16,16,0],[end-16,16,4097]])
      assert.equal(call(ptr,len,n),0);
  });

  await check('HASH ids and field addresses use the shared key table in isolated owner windows',async()=>{
    const fresh=Function('globalThis',codecSource+';return createFrameHashCodec();')({});
    assert.throws(()=>fresh.K,/WASM core not ready/);
    fresh.attachWasm(api);
    assert.equal(digest(Object.entries(fresh.K).flat().join('|')),'80750dd7539f440293ff15c6b4f58133ec6191f89bcbf1322f5c559f8ca11af9');
    assert.equal(fresh.K,api.hashLayout().K);
    assert.ok(Object.isFrozen(fresh.K));
    const ids=Array.from({length:4097},(_,i)=>i.toString(16).padStart(32,'0'));
    const address=fresh.addresses(ids),before=api.diagnostics().stats;
    for(const i of [1,0,4095,4096,0]){
      for(const key of ['matrix','light','spline','tags']){
        const expected=(BigInt('0x'+ids[i])^BigInt('0x'+fresh.K[key])).toString(16).padStart(32,'0');
        assert.equal(address(i,key),expected);assert.equal(address(i,fresh.K[key]),expected);
      }
    }
    const stats=api.diagnostics().stats;
    assert.equal(stats.hashAddressBatches-before.hashAddressBatches,3);
    assert.equal(stats.hashAddresses-before.hashAddresses,(4097+4096)*13);
    for(const bad of ['F'.repeat(32),' '.repeat(32),'z'.repeat(32),'π'.repeat(32),null]){
      assert.throws(()=>fresh.addresses([ids[0],bad])(0,'matrix'),/Invalid HASH identifier/);
      assert.throws(()=>fresh.address(ids[0],bad),/Invalid HASH identifier/);
    }
    assert.equal(fresh.addresses([{hash:ids[0]}])(0,'matrix'),fresh.K.matrix);
    const e=api.exports,call=e.frame_wasm_hash_addresses_v1,end=api.memory.buffer.byteLength;
    for(const p of [[0,1,1],[end-63,1,0],[end-32,1,1],[end-64,0xffffffff,0xffffffff]])
      assert.equal(call(...p),0);
  });

  await check('One HASH layout describes every header and owner sequence',async()=>{
    const core=await loadActualBrowserFrameWasmCore();
    const call=api.exports.frame_wasm_hash_layout_v4,bytes=call(0,0),ptr=api.exports.frame_wasm_alloc(bytes+2);
    assert.ok(bytes>0);
    assert.equal(api.exports.frame_wasm_hash_layout_v3,undefined);
    try{
      const end=api.memory.buffer.byteLength,buf=new Uint8Array(api.memory.buffer,ptr,bytes+2);
      buf.fill(0xa5);
      for(const [where,size] of [[0,bytes],[ptr,bytes-1],[ptr,bytes+1],[end-bytes+1,bytes],[ptr,0xffffffff]])
        assert.equal(call(where,size),0);
      assert.ok(buf.every(x=>x===0xa5));
      assert.equal(call(ptr+1,bytes),bytes);
      assert.equal(buf[0],0xa5);
      assert.equal(buf[bytes+1],0xa5);
    }finally{api.exports.frame_wasm_free(ptr);}
    const layout=core.hashLayout();
    assert.equal(layout,core.hashLayout());
    const {headers,owners,ownerFields,names}=layout;
    assert.ok(Object.isFrozen(names)&&Object.isFrozen(ownerFields));
    assert.deepEqual(names,'spline version all type name parent flags positions indices camera matrix pivot units zero materials assets tags parameters maps path image material faces projection uv light'.split(' '));
    assert.deepEqual(Object.keys(layout.K),names);
    assert.deepEqual(ownerFields,'type name parent flags matrix pivot parameters spline tags positions indices projection light'.split(' '));
    assert.deepEqual(layout.tagFields,['material','faces','uv']);
    assert.deepEqual(layout.materialFields,['name','parameters','maps']);
    assert.deepEqual(layout.assetFields,['image','path']);
    for(const fields of [layout.tagFields,layout.materialFields,layout.assetFields])assert.ok(Object.isFrozen(fields));
    assert.ok(Object.isFrozen(layout)&&Object.isFrozen(owners)&&Object.isFrozen(headers));
    const checkFields=(row,expected)=>{
      assert.ok(Object.isFrozen(row)&&row.every(Object.isFrozen));
      assert.deepEqual(row,expected.map(([key,type])=>({id:H.K[key],key,type})));
    };
    const fields=[['type',0],['name',7],['parent',4],['flags',0],['matrix',6],['pivot',6]];
    assert.equal(headers.length,4);
    for(let mask=0;mask<4;mask++)checkFields(headers[mask],[['version',3],['all',4],
      ...(mask&1?[['units',0]]:[]),...(mask&2?[['camera',6]]:[])]);
    assert.equal(owners.length,64);
    for(let mask=0;mask<64;mask++)checkFields(owners[mask],fields.filter((_,i)=>mask&(1<<i)));
  });

  await check('Target IDs use the shared authoring encoder and have independent byte storage',async()=>{
    const core=await loadActualBrowserFrameWasmCore();
    const target=object=>core.encodeSplineShape({type:'target',params:{object}});
    const id='0123456789abcdef'.repeat(2);
    for(const [object,hex] of [['','534c503119000000'],[id,'534c503119010006006f626a656374012000'+Buffer.from(id).toString('hex')+'00']]){
      const blob=target(object);
      assert.equal(Buffer.from(blob).toString('hex'),hex);
      assert.equal(core.decodeSplineShape(blob.slice()).params.object??'',object);
      blob.fill(0);
      assert.equal(Buffer.from(target(object)).toString('hex'),hex);
    }
    for(const object of [id.slice(1),id+'0','x'.repeat(32),'Ω'.repeat(32)])
      assert.equal(core.decodeSplineShape(target(object).slice()).params.object,object);
    const write=api.exports.frame_wasm_spline_target_v1,p=api.exports.frame_wasm_alloc(53);
    try{
      const b=new Uint8Array(api.memory.buffer,p,53);
      b.fill(57);
      for(const [ptr,size] of [[0,51],[p,0],[p,31],[p,50],[b.buffer.byteLength-32,51],[p,0xffffffff]])
        assert.equal(write(ptr,size),0);
      assert.ok(b.every(v=>v===57));
      assert.equal(write(p+1,51),51);
      assert.equal(b[0],57);assert.equal(b[52],57);
      equalBytes(new Uint8Array(api.memory.buffer,p+1,51),target('9'.repeat(32)),'Bound Target');
    }finally{api.exports.frame_wasm_free(p);}
  });

  await check('New restores the shared world perspective through a bounded output',async()=>{
    const core=await loadActualBrowserFrameWasmCore(),call=api.exports.frame_wasm_empty_perspective_v1;
    const a=-Math.PI/4,b=Math.PI/6,cy=Math.cos(a),sy=Math.sin(a),cx=Math.cos(b),sx=Math.sin(b),s=2/Math.sqrt(30000);
    const expected=[a,b,.4,0,-.4/s,-3/s,0,1.8/s,
      (sx*sy*.4-cx*sy*8.55)/s,(cx*.4+sx*8.55)/s,(sx*cy*.4-cx*cy*8.55)/s,11.4/s];
    const values=core.emptyPerspective();
    assert.deepEqual(Array.from(values),expected);
    values[0]=0;
    assert.deepEqual(Array.from(core.emptyPerspective()),expected);
    const ptr=api.exports.frame_wasm_alloc(104);
    try{
      const end=api.memory.buffer.byteLength;
      const buffer=new Uint8Array(api.memory.buffer,ptr,104);
      buffer.fill(0xa5);
      for(const [where,size] of [[0,96],[ptr,95],[ptr,97],[end-95,96],[ptr,0xffffffff]])
        assert.equal(call(where,size),0);
      assert.ok(buffer.every(v=>v===0xa5));
      assert.equal(call(ptr,96),96);
      assert.deepEqual(Array.from(new Float64Array(api.memory.buffer,ptr,12)),expected);
      assert.ok(buffer.subarray(96).every(v=>v===0xa5));
      const valid=api.exports.frame_wasm_valid_camera_v1;
      assert.equal(valid(ptr,96),1);
      for(const [where,size] of [[0,96],[ptr,95],[ptr,97],[end-95,96],[ptr,0xffffffff]])
        assert.equal(valid(where,size),0);
      assert.equal(core.validCamera(expected),true);
      assert.equal(core.validCamera(expected.with(0,NaN)),false);
      assert.equal(core.validCamera(expected.with(11,0)),false);
    }finally{api.exports.frame_wasm_free(ptr);}
  });

  await check('Navigation selects frontmost projected chords across windows and validates all scratch ranges',async()=>{
    const core=await loadActualBrowserFrameWasmCore();
    const chord=(a,b,x=0,y=0,limit=Infinity)=>core.pickChord(Float64Array.of(...a,...b),x,y,false,0,limit);
    const a=[-1,0,1],b=[1,0,9];
    for(const [p,q,t] of [[a,b,.1],[b,a,.9]]){
      const hit=chord(p,q);
      assert.equal(hit.t,t);assert.equal(hit.distance,0);
      assert.ok(Math.abs(hit.depth-1.8)<1e-14);
      assert.equal(chord(p,q,0,0,hit.depth),null);
    }
    assert.equal(chord([-1,0,1],[3,0,1]).t,.25);
    for(const bad of [0,-1,Infinity,NaN])assert.equal(chord([0,0,bad],b),null);
    assert.equal(chord(a,b,0,8).distance,8);
    assert.equal(chord(a,b,0,8.001),null);
    assert.equal(chord(a,b,NaN,0),null);
    assert.equal(core.pickChord(Float64Array.of(-1,0,-4,1,0,6),0,0,true,-5,10).depth,6);
    const p=new Float64Array(3*1024);
    for(let i=0;i<1024;i++)p.set([20*i,0,i+1],3*i);
    for(const i of [0,83,84,85,167,168,511,1022]){
      const pick=core.pickChord(p,20*i+10,0,true,0,Infinity);
      assert.equal(pick.end,i+1);
      assert.equal(pick.t,.5);
    }
    const choose=core.navigationWinner;
    assert.equal(choose(3,1,2),2);
    assert.equal(choose(2,2,2),2);
    assert.equal(choose(1,2,1),3);
    assert.equal(choose(1,2,3),1);
    assert.equal(choose(Infinity,NaN,-1),0);
    const hit=api.exports.frame_wasm_pick_chord_v1,ptr=api.exports.frame_wasm_alloc(128);
    try{
      const q=new Float64Array(api.memory.buffer,ptr,16),end=api.memory.buffer.byteLength;
      q.fill(-123);q.set([...a,...b]);
      for(const addr of [0,ptr+1,end-16]){
        assert.equal(hit(addr,2,0,0,0,0,10,ptr+48),0);
        assert.equal(hit(ptr,2,0,0,0,0,10,addr),0);
      }
      assert.equal(hit(ptr,0x40000000,0,0,0,0,10,ptr+48),0);
      assert.ok(q.subarray(6).every(v=>v===-123));
      assert.equal(hit(ptr,2,0,0,0,0,10,ptr+48),1);
      assert.equal(q[6],.1);assert.equal(q[8],0);assert.equal(q[9],-123);
    }finally{api.exports.frame_wasm_free(ptr);}
  });

  await check('Cursor zoom and navigation plane keep scalar inputs finite and results within scratch',async()=>{
    const core=await loadActualBrowserFrameWasmCore(),raw=api.exports.frame_wasm_alloc(128);
    try {
      const p=(raw+7)&~7, end=api.memory.buffer.byteLength;
      const zoom=api.exports.frame_wasm_cursor_zoom, plane=api.exports.frame_wasm_navigation_plane_v1;
      const out=new Float64Array(api.memory.buffer,p,12);
      out.fill(17);
      for(const addr of [0,p+2,end-8]){
        assert.equal(zoom(0,20,50,100,100,1,1,2,2,1,2,1,addr),0);
        assert.equal(plane(addr,1,1,p),0);assert.equal(plane(p,1,1,addr),0);
      }
      for(const bad of [0,-1,Infinity,NaN])assert.equal(zoom(0,20,50,100,100,1,1,2,bad,1,2,1,p),0);
      assert.ok(out.every(v=>v===17));
      for (const x of [-1000,1000,1000.001,-1000.001]) {
        const hit=core.navigationPlane([x,10,25],[0,-1,0],null,null,.001);
        assert.deepEqual(hit,Math.abs(x)<=1000?[x,0,25]:null);
      }
      assert.deepEqual(core.navigationPlane([5,100,25],[0,-1,0],[0,1,0],[0,50,0],.001),[5,50,25]);
      assert.equal(core.navigationPlane([5,100,25],[1,0,0],null,null,.001),null);
      assert.equal(core.cursorZoom(false,0,0,100,100,1,2,-1,2,2,1),null);
      assert.deepEqual(core.cursorZoom(false,75,25,100,100,1,2,4,2,2,1),[-.5,-.5,.5,.5,2,2]);
      assert.deepEqual(core.cursorZoom(true,75,25,100,100,1,1,0,2,2,1),[-.25,-.25,0,0,0,2]);
      for(const source of [3,4,0xffffffff])assert.equal(zoom(0,20,50,100,100,1,1,source,2,1,2,1,p),0);
      for(const ortho of [true,false]){
        const wheel=core.cursorZoom(ortho,75,25,100,100,1,2,4,0,-3000);
        const drag=core.cursorZoom(ortho,75,25,100,100,1,2,4,1,23,-10,1.75);
        assert.ok(Math.abs(wheel[5]/Math.exp(3000*(ortho?.004:.0015))-1)<1e-14);
        assert.ok(Math.abs(drag[5]/(1.75*Math.exp(33*(ortho?.03:.007/Math.SQRT2)))-1)<1e-14);
        assert.equal(core.cursorZoom(ortho,75,25,100,100,1,2,4,0,Number.MAX_VALUE),null);
      }
      const uv=api.exports.frame_wasm_uv_view;
      for(const addr of [0,p+1,end-8])assert.equal(uv(1,0,0,1,100,100,50,50,30,addr),0);
      assert.equal(uv(3,0,0,1,100,100,50,50,30,p),0);
      assert.ok(out.every(v=>v===17));
      const fit=core.uvView(0,null,-10000,-400,30000,200);
      assert.equal(fit.cx,10000);assert.equal(fit.cy,-100);assert.equal(fit.scale,.86/40000);
      const moved=core.uvView(2,fit,600,400,43,-7);
      const pin=v=>[v.cx+10/(400*v.scale),v.cy-20/(400*v.scale)];
      const near=core.uvView(1,moved,600,400,310,180,-12000);
      assert.ok(near.scale>128&&pin(near).every((v,i)=>Math.abs(v-pin(moved)[i])<1e-10));
      const back=core.uvView(1,near,600,400,310,180,12000);
      assert.ok(Math.abs(back.scale/fit.scale-1)<1e-14&&Math.abs(back.cx-moved.cx)<1e-9);
      assert.equal(core.uvView(0,null,NaN,0,1,1),null);
      assert.equal(core.uvView(1,fit,600,0,310,180,1),null);
      assert.equal(core.uvView(2,fit,600,400,Infinity,0),null);
    } finally {api.exports.frame_wasm_free(raw);}
  });

  await check('Point projection uses the live command and rejects stale or malformed host views',async()=>{
    const core=await loadActualBrowserFrameWasmCore();
    assert.equal(api.exports.frame_wasm_project_point_v1,undefined);
    const point=[36,12.3456,-3.91],eye=[0,0,-100];
    for(const bytes of [0,1,183,185,312])
      assert.throws(()=>projectView(core,point,{raw:new Uint8Array(bytes)}),{code:'INVALID_ARGUMENT'});
    for(const kind of [-1,1.5,4,NaN])
      assert.throws(()=>projectView(core,point,{kind}),{code:'INVALID_ARGUMENT'});
    const r=projectView(core,point,{eye});
    assert.deepEqual(r.point,point);
    assert.equal(r.visible,true);
    assert.deepEqual(r.viewport,[1280,720]);
    for(const [kind,p] of [[1,[3,0,5]],[2,[3,5,0]],[3,[0,5,3]]])
      assert.deepEqual(projectView(core,p,{kind,rect:[10,20,20,20],zoom:.1}).screen,[23,25]);
  });

  await check('HASH omits only exact identity locals and retains every explicit pivot',async()=>{
    const core=await loadActualBrowserFrameWasmCore();
    const identity=Float64Array.of(1,0,0,0,1,0,0,0,1,0,0,0),rows=[],expected=[];
    for(let i=0;i<8193;i++){
      const matrix=i%5===0?undefined:identity.slice(),pivot=i%3===0?identity:undefined;
      const changed=matrix&&i%4!==0;
      if(changed){
        const at=i%12;
        matrix[at]=identity[at]?1+Number.EPSILON:(i%2?1e-28:-Number.MIN_VALUE);
      }else if(matrix)matrix[10]=-0;
      rows.push({type:0,name:'Scene',flags:3,matrix,pivot});
      expected.push(1|(changed?16:0)|(pivot?32:0));
    }
    for(let at=0;at<rows.length;at+=4096)
      assert.deepEqual(Array.from(core.hashOwnerFields(rows,at)),expected.slice(at,at+4096));
    for(let display=0;display<=6;display++)for(let rescale=0;rescale<=6;rescale++)
      assert.deepEqual({...core.hashWritePlan(display,rescale)},{hasUnits:display!==2||rescale!==2,omitDefault:false});
    const placeholder={name:'Default',parameters:new Float64Array([0,0,50,0,50,0,0,0,4,0,0,0,0,50,100,0,1,1.5,0,1])};
    assert.deepEqual({...core.hashWritePlan(0,2,placeholder)},{hasUnits:true,omitDefault:true});
    for(const extra of [{mapped:true},{referenced:true},{animated:true},{name:'Default\0'},{name:'日本語'},
        {parameters:placeholder.parameters.subarray(1)},{parameters:placeholder.parameters.with(19,1+Number.EPSILON)}])
      assert.deepEqual({...core.hashWritePlan(2,2,{...placeholder,...extra})},{hasUnits:false,omitDefault:false});
    const plan=api.exports.frame_wasm_hash_write_plan_v1;
    for(const args of [[1,0,0,0],[0,1,0,0],[8,0xffffffff,0,0],[8,1,0xffffffff,0],[8,0,1,8]])
      assert.equal(plan(2,2,...args),-1);
    assert.throws(()=>core.hashOwnerFields([{...rows[0],matrix:identity.subarray(1)}]),/Invalid HASH local frame/);
    const call=api.exports.frame_wasm_hash_owner_fields_v2,ptr=api.exports.frame_wasm_alloc(112);
    assert.ok(ptr);
    try{
      const data=new Uint8Array(api.memory.buffer,ptr,112);
      for(const [presence,size,length] of [[8,16,0],[0,16,9],[0,112,0],[2,16,0],[2,111,0]]){
        data.fill(0);
        data[2]=presence;data[3]=length;
        assert.equal(call(ptr,size,1),0);
      }
      data.fill(0);data[2]=6;
      new Float64Array(api.memory.buffer,ptr+16,12).set(identity);
      assert.equal(call(ptr,112,1),1);
      assert.equal(data[0],1|2|8|32);
    }finally{api.exports.frame_wasm_free(ptr);}
  });

  await check('HASH worker runs only the shared block bridge and recovers after bad input',async()=>{
    const {Worker}=await import('node:worker_threads'),{once}=await import('node:events');
    const source=api.workerRuntimeSource('hash');
    assert.doesNotMatch(source,/createFrameHashCodec|frame_wasm_hash_headers|frame_wasm_fv_/);
    const worker=new Worker([
      "const {parentPort}=require('node:worker_threads');globalThis.self=globalThis;",
      "self.postMessage=(...args)=>parentPort.postMessage(...args);",
      "parentPort.on('message',data=>self.onmessage({data}));",source
    ].join('\n'),{eval:true});
    let id=0;
    const run=async(message,transfer=[])=>{
      const sent=++id,result=once(worker,'message');
      worker.postMessage({id:sent,...message},transfer);
      const [reply]=await result;
      assert.equal(reply.id,sent,reply.initError);
      return reply;
    };
    try{
      const type=H.T.uint32,values=Uint32Array.from({length:8192},(_,i)=>i%1234);
      const raw={op:'decode',type,flags:type,blob:new Blob([values]),trackMax:true};
      assert.match((await run(raw)).error,/core not ready/);
      worker.postMessage({op:'init-wasm',module:wasmModule});
      const sample=Uint8Array.of(0xaa,1,0,0,0,2,0,0,0,0xbb).subarray(1,9),copy=sample.slice();
      const partial=await run({...raw,blob:sample},[sample.buffer]);
      assert.equal(sample.buffer.byteLength,0);
      assert.equal(partial.max,2);
      equalBytes(partial.buffer,copy,'no bytes outside the subarray');
      const payload=copy.slice().buffer,plain=await run({op:'encode',type,buffer:payload},[payload]);
      assert.equal(payload.byteLength,0);
      assert.equal(plain.flags,0);
      equalBytes(plain.buffer,copy,'raw ownership returned to the caller');
      const buffer=values.slice().buffer,encoded=await run({op:'encode',type,buffer},[buffer]);
      const inline=await api.hashCodec.runJob({op:'encode',type,buffer:values.buffer});
      assert.equal(buffer.byteLength,0);
      assert.ok(encoded.wasmUsed&&encoded.flags&H.ZIP);
      assert.equal(encoded.flags,inline.flags);
      equalBytes(encoded.buffer,inline.buffer,'worker and inline bytes');
      const packed={...raw,flags:encoded.flags,blob:new Blob([encoded.buffer]),expectedRaw:values.byteLength};
      for(const input of [raw,packed]){
        const decoded=await run(input);
        assert.ok(decoded.wasmUsed);
        assert.equal(decoded.max,1233);
        equalBytes(decoded.buffer,values.buffer,'worker index values');
      }
      const badMessage='Invalid imported UV coordinates';
      const uv={op:'decode',type:H.T.float32,flags:0,blob:new Blob([Float32Array.of(NaN)]),checkFinite:true,badMessage};
      assert.equal((await run(uv)).error,badMessage);
      await assert.rejects(api.hashCodec.runJob(uv),e=>e.message===badMessage);
      assert.match((await run({...packed,expectedRaw:values.byteLength+4})).error,/chunk length/);
      assert.ok((await run({...raw,maxExclusive:1233})).error);
      assert.equal((await run({...packed,maxExclusive:1234})).max,1233);
    }finally{await worker.terminate();}
  });

  await check('Raw HASH blocks borrow exact host views and validate before returning them',async()=>{
    const type=H.T.uint32;
    const raw=Uint8Array.of(0xee,42,0,0,0,0,0,0,0,0xff).subarray(1,9);
    const check={trackMax:true,maxExclusive:43};
    assert.equal(api.hashEncodeBlock(raw,type).bytes,raw);
    assert.equal(api.hashDecodeBlock(raw,type,type,raw.length,check),raw);
    assert.equal(check.max,42);
    assert.throws(()=>api.hashDecodeBlock(raw,type,0,raw.length-1,check));
    assert.throws(()=>api.hashDecodeBlock(raw,type,0,raw.length,{maxExclusive:42}));
    assert.throws(()=>api.hashDecodeBlock(raw.subarray(1),type,0,raw.length));
    const ptr=api.exports.frame_wasm_alloc(raw.length)>>>0;
    try{
      const shared=new Uint8Array(api.memory.buffer,ptr,raw.length);
      shared.set(raw);
      const encoded=api.hashEncodeBlock(shared,type),decoded=api.hashDecodeBlock(shared,type,0,raw.length,check);
      new Uint8Array(api.memory.buffer,ptr,raw.length).fill(0);
      equalBytes(encoded.bytes,raw,'encoded bytes outlive input allocation');
      equalBytes(decoded,raw,'decoded bytes outlive input allocation');
    }finally{api.exports.frame_wasm_free(ptr);}
    const owner='f'.repeat(32),input=Uint8Array.from({length:251},(_,i)=>i),expected=input.slice();
    const packing=accelerated.pack({id:owner,type:H.T.bytes,value:input});
    input.fill(0);
    const {blob}=await packing,reader=accelerated.reader(blob),rows=await reader.index();
    equalBytes(await reader.read(rows.get(owner)),expected,'Blob snapshots the borrowed source');
  });

  await check('Shared record writer preserves header order, typed bytes, compression and short tails',async()=>{
    const core=await loadActualBrowserFrameWasmCore();
    assert.equal(typeof core.hashRecords,'function','The release must expose the shared metadata writer');
    const id=i=>i.toString(16).padStart(32,'0');
    const {T}=H;
    const rows=[
      [T.text,''],[T.bytes,new Uint8Array(1)],[T.text,'\uFEFFFrame'],[T.ids,[id(2),id(1)]],
      [T.float64,new Float64Array([1,0,0,0,1,0,0,0,1,42.25,0,1e-28])],
      [T.text,'y'.repeat(127)],[T.text,'z'.repeat(128)],[T.text,'a'.repeat(65535)],
      [T.uint32,Uint32Array.from({length:2048},(_,i)=>i)],
      [T.float32,Float32Array.from({length:2048},(_,i)=>i*.25)],
      [T.value,{name:'Δ',values:[1,true,null]}],
      [T.bytes,Uint8Array.of(137,80,78,71,13,10,26,10,...new Uint8Array(220))]
    ].map(([type,value],i)=>({record:{id:id(19-i),type,value},raw:H.typed(type,value)}));
    const expected=[];
    for(const {record} of rows)expected.push((await accelerated.pack(record)).blob);
    const bytes=new Uint8Array(await new Blob(expected).arrayBuffer());
    const write=items=>core.hashRecords(items,items.reduce((n,r)=>n+36+r.raw.length,0));
    const before=core.diagnostics().stats.hashRecordBatches;
    const {data,layout}=write(rows);
    equalBytes(data,bytes,'batch agrees with individual records');
    const view=new DataView(data.buffer,data.byteOffset,data.length);
    let cursor=0;
    for(let i=0;i<rows.length;i++){
      assert.equal(layout[2*i],view.getUint16(cursor,true));
      assert.equal(BigInt(layout[2*i+1]),view.getBigUint64(cursor+18,true));
      cursor+=26+layout[2*i+1];
    }
    assert.equal(cursor,data.length);
    assert.equal(core.diagnostics().stats.hashRecordBatches,before+1);
    const {data:combined}=write([...rows,...rows,...rows,...rows]);
    for(let i=0;i<4;i++)equalBytes(combined.subarray(i*bytes.length,(i+1)*bytes.length),bytes,'single large metadata transfer');
    const call=api.exports.frame_wasm_hash_records_v2,end=api.memory.buffer.byteLength;
    for(const [ptr,len] of [[0,36],[end-36,0],[end-35,36],[end-36,0xffffffff]])
      assert.equal(call(ptr,len),0);
    for(const [type,idText,len] of [[T.ids,id(1),15],[T.float64,id(2),9],[T.float32,id(3),3],
      [2,id(4),1],[T.text,id(15).toUpperCase(),1],[T.text,'é'.repeat(32),1],[T.text,id(1),65536]])
      assert.throws(()=>write([rows[0],{record:{type,id:idText},raw:new Uint8Array(len)}]),/Invalid HASH/);
    equalBytes(write(rows).data,bytes,'valid retry after malformed suffix');
  });

  await check('Shared HASH page reads and chunk tables keep exact offsets, flags and raw streaming', async()=>{
    const id='000000000000000000000000000001ff',type=H.T.bytes;
    const {CHUNK_BYTES:size}=H, before=api.diagnostics().stats;
    const raw=new Uint8Array(size+64);
    let seed=13;
    for(let i=0;i<size;i++){seed^=seed<<13;seed^=seed>>>17;seed^=seed<<5;raw[i]=seed;}
    const flat=await accelerated.pack({id,type,value:raw});
    assert.equal(flat.blob.size,raw.length+26);
    assert.equal(flat.type,type);
    equalBytes(new Uint8Array(await flat.blob.slice(26).arrayBuffer()),raw,'all raw blocks omit the table');
    const mixed=await accelerated.pack({id,type,value:raw.fill(0,0,size)});
    const index=await accelerated.index(mixed.blob),meta=index.get(id);
    assert.equal(meta.encoding,H.CHUNKED);
    const plan=await accelerated.chunkedLayout(mixed.blob,meta);
    assert.deepEqual(plan.blocks.map(r=>[r.rawLength,r.flags]),[[size,H.ZIP],[64,0]]);
    equalBytes(await accelerated.read(mixed.blob,meta),raw,'compressed and raw blocks');
    const n=4097,table=new Uint8Array(16+8*n+n),dv=new DataView(table.buffer);
    dv.setBigUint64(0,BigInt(n),true);dv.setUint32(8,1,true);dv.setUint32(12,n,true);
    for(let i=0;i<n;i++)dv.setUint32(16+8*i,1,true);
    const layout=async()=>{
      const blob=record(type,table,H.CHUNKED);
      return accelerated.chunkedLayout(blob,(await accelerated.index(blob)).values().next().value);
    };
    assert.equal((await layout()).blocks.at(-1).offset,26+table.length-1);
    for(const [offset,value,error] of [[8,0,/chunk header/],[12,n-1,/chunk table/],
      [16,2,/chunk length/],[20+8*(n-1),H.ZIP|H.PREDICT,/chunk encoding/]]){
      const old=dv.getUint32(offset,true);
      dv.setUint32(offset,value,true);await assert.rejects(layout(),error);dv.setUint32(offset,old,true);
    }
    const after=api.diagnostics().stats;
    assert.equal(after.hashPrefixesWritten-before.hashPrefixesWritten,2);
    assert.ok(after.hashBlockRows-before.hashBlockRows>=n+4);
    const e=api.exports,end=api.memory.buffer.byteLength;
    assert.equal(e.frame_wasm_hash_headers_v1(end-25,26,26n,end-48),0);
    assert.equal(e.frame_wasm_hash_prefix_v1(end-32,1,type,1n,1),0);
    assert.equal(e.frame_wasm_hash_blocks_v1(H.CHUNKED,16n,end-15,0n,0n,0,end-32),0);
  });

  await check('History byte pressure preserves complete transaction suffixes',async()=>{
    const core=await freshBrowserCore();
    assert.equal(api.exports.frame_wasm_history_cut_v2,undefined,'legacy history_cut_v2 retired');
    const h=core.editorSession();
    {
      const hist=(op,opts)=>core.editorSessionHistory(h,op,opts);
      hist(0,{totalLimit:1024,uiLimit:1024,uiSlot:192,hysteresisDenom:0,exactHostLeaseBytes:true});
      const id1=hist(3,{kind:1,approxBytes:512,uiBytes:512,flags:2,label:'UI'}).leaseId;
      const id2=hist(3,{kind:1,approxBytes:512,uiBytes:512,flags:2,label:'UI'}).leaseId;
      assert.equal(hist(2).undoDepth,2,'exact 1024/1024 limit retains both entries');
      // 1 byte over totalLimit with keepUndo=2 protects suffix and leaves both entries
      const tBlocked=hist(10,{keepUndo:2,keepRedo:0,externalBytes:1,reservedBytes:0});
      assert.deepEqual(tBlocked.evicted,[]);
      assert.equal(hist(2).undoDepth,2);
      // 1 byte over with keepUndo=1 retires oldest undo entry (id1) and keeps suffix (id2)
      const tUndo=hist(10,{keepUndo:1,keepRedo:0,externalBytes:1,reservedBytes:0});
      assert.deepEqual(tUndo.evicted,[id1]);
      assert.equal(hist(2).undoDepth,1);
      // Undo-before-Redo priority when both branches hold entries
      hist(1,{reservedBytes:0,externalBytes:0});
      const tr=hist(12,{isUndo:true});
      assert.equal(tr.kind,2);
      assert.equal(hist(13,{hostOk:true}).kind,1);
      const id3=hist(3,{kind:1,approxBytes:512,uiBytes:512,flags:2,label:'UI'}).leaseId;
      const id4=hist(3,{kind:1,approxBytes:512,uiBytes:512,flags:2,label:'UI'}).leaseId;
      assert.equal(hist(2).undoDepth,2);
      assert.equal(hist(2).redoDepth,0,'new commit drops redo');
      const tr2=hist(12,{isUndo:true});
      assert.equal(hist(13,{hostOk:true}).kind,1);
      assert.equal(hist(2).undoDepth,1);assert.equal(hist(2).redoDepth,1);
      // Protect undo suffix (keepUndo=1), force redo eviction via externalBytes=1
      const tRedo=hist(10,{keepUndo:1,keepRedo:0,externalBytes:1,reservedBytes:0});
      assert.deepEqual(tRedo.evicted,[id4]);
      assert.equal(hist(2).undoDepth,1);assert.equal(hist(2).redoDepth,0);
      assert.ok(id3>id2 && id4>id3);
      // Large 2^40 boundary works in 64-bit without float truncation
      hist(8);
      hist(1,{reservedBytes:0,externalBytes:0});
      hist(0,{totalLimit:2**40,uiLimit:2**40,uiSlot:192,hysteresisDenom:0,exactHostLeaseBytes:true});
      const big=hist(3,{kind:2,approxBytes:2**40,uiBytes:0,flags:2,label:'Transform'}).leaseId;
      assert.equal(hist(2).undoDepth,1);
      assert.deepEqual(hist(10,{keepUndo:0,keepRedo:0,externalBytes:0,reservedBytes:1}).evicted,[big]);
      assert.equal(hist(2).undoDepth,0);
    }
  });

  await check('One journal owns staging, order, byte budgets, transfer identity and cancellation across all resource layouts', async () => {
    const core=await freshBrowserCore();
    assert.equal(api.exports.frame_wasm_journal_v1,undefined,'legacy journal v1 retired');
    assert.equal(api.exports.frame_wasm_journal_v2,undefined,'legacy journal v2 retired');
    const raw=api.exports.frame_wasm_doc_session_history_v1;
    const h=core.editorSession();
    const hist=(op,opts)=>core.editorSessionHistory(h,op,opts);
    const kindOf=label=>label==='UI'?1:label==='Geometry'?5:label==='Copy'?4:label==='Position'?3:2;
    const status=()=>{const s=hist(2);return [s.undoDepth,s.redoDepth,s.lastUndo,s.lastRedo];};
    let cases=0;
    const origParse=JSON.parse,origStringify=JSON.stringify;
    JSON.parse=()=>{throw Error('JSON.parse forbidden on WasmDocumentSession history path');};
    JSON.stringify=()=>{throw Error('JSON.stringify forbidden on WasmDocumentSession history path');};
    try{
    const labels=['UI','Transform','Geometry'];
    hist(0,{totalLimit:null,uiLimit:null,uiSlot:192,hysteresisDenom:0,exactHostLeaseBytes:true});
    for(let value=0;value<3**6;value++){
      hist(8);
      const steps=Array.from({length:6},(_,i)=>{
        const label=labels[Math.floor(value/3**i)%3];
        if(i===1)assert.equal(hist(17,{calls:4,extraReserve:0}).value,true);
        const sequence=hist(3,{kind:kindOf(label),approxBytes:0,uiBytes:0,flags:2,label}).leaseId;
        if(i===4)assert.equal(hist(18).committed,true);
        return {sequence,label,kind:kindOf(label)};
      });
      assert.deepEqual(status(),[3,0,steps[5].label,'']);
      for(const back of [true,false]){
        const rows=back?[...steps].reverse():steps;
        for(const expected of [rows.slice(0,1),rows.slice(1,5),rows.slice(5)]){
          const original=status();
          assert.equal(original[back?2:3],expected.length>1?'Atomic Batch':expected[0].label);
          // Test prefix recovery at failure position mid-group without mutating branch
          if(expected.length>1){
            const failAt=Math.min(2,expected.length-1);
            let rs=hist(12,{isUndo:back});
            assert.equal(rs.kind,2);
            assert.equal(rs.groupLeases.length,expected.length);
            const applied=[];
            for(let k=0;k<failAt;k++){
              assert.equal(rs.lease.leaseId,expected[k].sequence);
              applied.push(rs.lease.leaseId);
              rs=hist(13,{hostOk:true});
              assert.equal(rs.kind,2);
            }
            // Fail at failAt -> C++ drives exact reverse prefix recovery!
            rs=hist(13,{hostOk:false,hostError:'injected'});
            const recovered=[];
            while(rs.kind===2){
              assert.equal(rs.isRecovery,true);
              assert.equal(rs.isUndo,!back);
              recovered.push(rs.lease.leaseId);
              rs=hist(13,{hostOk:true});
            }
            assert.equal(rs.kind,3);
            assert.deepEqual(recovered,applied.slice().reverse());
            assert.deepEqual(status(),original,'failed group recovery preserves branches');
          }
          // Complete the full stepped transfer
          let st=hist(12,{isUndo:back});
          assert.equal(st.kind,2);
          assert.equal(st.isGroup,expected.length>1);
          assert.equal(st.groupLeases.length,expected.length);
          for(let i=0;i<expected.length;i++){
            assert.equal(st.kind,2);
            assert.equal(st.lease.leaseId,expected[i].sequence);
            assert.equal(st.lease.kind,expected[i].kind);
            st=hist(13,{hostOk:true});
          }
          assert.equal(st.kind,1);
          ++cases;
        }
      }
    }
    assert.equal(cases,4374);
    assert.equal(hist(17,{calls:100001,extraReserve:0}).value,true);
    assert.equal(hist(18).committed,true);
    // Malformed / bounds-rejected raw packets return 0 handle
    const end=api.memory.buffer.byteLength;
    for(const [sess,cmd,ptr,len] of [[0,2,0,0],[999999,2,0,0],[h,99,0,0],[h,0,0,4],[h,1,0,4],[h,2,0,1],[h,3,0,8],[h,5,0,4],[h,10,0,4],[h,0,end-4,32]])
      assert.equal(raw(sess,cmd,ptr,len),0);
    // Empty atomic commit preserves Redo; failed rollback preserves Redo; monotonic serials across cancel/clear
    hist(8);
    const old=hist(3,{kind:1,approxBytes:0,uiBytes:0,flags:2,label:'UI'}).leaseId;
    let st=hist(12,{isUndo:true});
    assert.equal(hist(13,{hostOk:true}).kind,1);
    assert.equal(hist(17,{calls:1,extraReserve:0}).value,true);
    const emptyCommit=hist(18);
    assert.equal(emptyCommit.committed,true);assert.equal(emptyCommit.pendingCount,0);
    assert.deepEqual(status(),[0,1,'','UI']);
    assert.equal(hist(17,{calls:2,extraReserve:0}).value,true);
    const first=hist(3,{kind:4,approxBytes:0,uiBytes:0,flags:2,label:'Copy'}).leaseId;
    const second=hist(3,{kind:1,approxBytes:0,uiBytes:0,flags:2,label:'UI'}).leaseId;
    assert.equal(hist(2).pendingCount,2);
    assert.equal(hist(17,{calls:1,extraReserve:0}).value,false,'nested atomic begin refused');
    let rb=hist(19);
    assert.equal(rb.kind,2);assert.equal(rb.isRollback,true);
    assert.deepEqual(rb.groupLeases.map(l=>l.leaseId),[second,first]);
    assert.equal(rb.lease.leaseId,second);
    rb=hist(13,{hostOk:true});
    assert.equal(rb.lease.leaseId,first);
    rb=hist(13,{hostOk:true});
    assert.equal(rb.kind,1);
    assert.deepEqual(new Set(rb.evicted),new Set([first,second]));
    assert.deepEqual(status(),[0,1,'','UI']);
    assert.equal(hist(22,{branchKind:0}).rows[0].leaseId,old);
    // Monotonic serials & JoinUiLeases
    const id=hist(3,{kind:1,approxBytes:0,uiBytes:0,flags:2,label:'UI'}).leaseId;
    assert.ok(id>second);
    assert.deepEqual(status(),[1,0,'UI','']);
    const idNext=hist(3,{kind:1,approxBytes:0,uiBytes:0,flags:2,label:'UI'}).leaseId;
    const joined=hist(9,{firstLeaseId:id});
    assert.equal(joined.value,true);
    assert.deepEqual(joined.evicted,[idNext]);
    assert.equal(hist(2).undoDepth,1);
    hist(8);
    const afterClear=hist(3,{kind:3,approxBytes:0,uiBytes:0,flags:2,label:'Position'}).leaseId;
    assert.ok(afterClear>idNext);
    // keepRedoUiCount + RetireLease across group
    assert.equal(hist(17,{calls:3,extraReserve:0}).value,true);
    const keys=['UI','Copy','UI'].map(label=>hist(3,{kind:kindOf(label),approxBytes:0,uiBytes:0,flags:2,label}).leaseId);
    assert.equal(hist(18).committed,true);
    assert.equal(hist(9,{firstLeaseId:keys[1]}).value,false);
    st=hist(12,{isUndo:true});
    while(st.kind===2)st=hist(13,{hostOk:true});
    assert.equal(st.kind,1);
    assert.equal(hist(2).keepRedoUiCount,2);
    const ret=hist(5,{fromUndo:false,leaseId:keys[1]});
    assert.equal(ret.value,true);
    assert.deepEqual(new Set(ret.evicted),new Set(keys));
    assert.deepEqual(status(),[1,0,'Position','']);
    // 503-op atomic batch
    assert.equal(hist(17,{calls:503,extraReserve:0}).value,true);
    const ids=Array.from({length:503},(_,i)=>hist(3,{kind:i%2?1:2,approxBytes:0,uiBytes:0,flags:2,label:i%2?'UI':'Transform'}).leaseId);
    assert.equal(hist(18).committed,true);
    assert.equal(hist(2).undoDepth,2);
    assert.equal(hist(5,{fromUndo:true,leaseId:afterClear}).value,true);
    assert.equal(hist(2).undoDepth,1);
    st=hist(12,{isUndo:true});
    assert.equal(st.groupLeases.length,503);
    while(st.kind===2)st=hist(13,{hostOk:true});
    assert.equal(st.kind,1);
    assert.equal(hist(2).redoDepth,1);
    assert.equal(hist(5,{fromUndo:false,leaseId:ids.at(-1)}).value,true);
    hist(8);
    // Byte-budget accounting, admitTransfer, trim and atomic overflow
    hist(0,{totalLimit:1000,uiLimit:400,uiSlot:192,hysteresisDenom:0,exactHostLeaseBytes:true});
    const b1=hist(3,{kind:1,approxBytes:200,uiBytes:200,flags:2,label:'UI'}).leaseId;
    const b2=hist(3,{kind:1,approxBytes:200,uiBytes:200,flags:2,label:'UI'}).leaseId;
    assert.equal(hist(11,{isUndo:true,incomingUiBytes:400,fixedBytes:600}).value,true);
    assert.equal(hist(11,{isUndo:true,incomingUiBytes:401,fixedBytes:600}).value,false);
    assert.equal(hist(11,{isUndo:true,incomingUiBytes:400,fixedBytes:601}).value,false);
    // Third 100B UI entry triggers auto-eviction of oldest b1 -> 300B retained
    const b3Res=hist(3,{kind:1,approxBytes:100,uiBytes:100,flags:2,label:'UI'});
    assert.deepEqual(b3Res.evicted,[b1]);
    assert.equal(hist(2).uiBytes,300);
    st=hist(12,{isUndo:true});
    while(st.kind===2)st=hist(13,{hostOk:true});
    assert.equal(st.kind,1);
    assert.equal(hist(17,{calls:2,extraReserve:0}).value,true);
    const p1=hist(3,{kind:1,approxBytes:50,uiBytes:50,flags:2,label:'UI'}).leaseId;
    assert.equal(hist(2).failed,false);
    const p2=hist(3,{kind:1,approxBytes:200,uiBytes:200,flags:2,label:'UI'}).leaseId;
    assert.equal(hist(2).failed,true);
    assert.equal(hist(18).committed,false);
    const canc=hist(20);
    assert.equal(canc.value,true);
    assert.deepEqual(new Set(canc.evicted),new Set([p1,p2]));
    assert.equal(hist(2).undoDepth,1);
    assert.equal(hist(2).redoDepth,1);
    assert.equal(hist(2).historyBytes,300);
    assert.ok(b2>b1);
    hist(8);
    }finally{JSON.parse=origParse;JSON.stringify=origStringify;}
  });

  await check('Group inspection, geometry propagation, indirect inputs, cycles and scratch bounds', async () => {
    const core=await loadActualBrowserFrameWasmCore();
    const leaf={nativeHash:'leaf',parent:2,kind:1,origin:[42.25,0,0],scale:.25};
    const other={parent:3,kind:0,box:{min:[10,20,30],max:[40,50,60]}};
    const root={kind:1,origin:[0,0,0],scale:1};
    const excluded={parent:2,kind:0};
    const shape={nativeHash:'shape',parent:2,kind:2};
    const rows=[leaf,other,root,excluded,shape];
    const plan=core.inspectGroups(rows,n=>n);
    assert.equal(plan.size,2);
    assert.deepEqual(plan.get(leaf),{sources:[],bounds:{min:[39.25,-3,-3],max:[45.25,3,3],center:[42.25,0,0]}});
    assert.deepEqual(plan.get(root),{sources:['leaf','shape'],bounds:{min:[10,20,30],max:[40,50,60],center:[25,35,45]}});
    assert.throws(()=>core.inspectGroups([{...root,parent:0}],n=>n),/Invalid inspection/);
    assert.throws(()=>core.inspectGroups([{...root,parent:2}],n=>n),/Invalid inspection/);
    assert.throws(()=>core.inspectGroups([{...other,parent:null,box:{min:[0,0,0],max:[1,-1,2]}}],n=>n),/Invalid inspection/);
    const end=api.memory.buffer.byteLength;
    for(const [ptr,n] of [[0,1],[end-8,0],[end-73,1],[end-64,1],[end-72,0xffffffff]])
      assert.equal(api.exports.frame_wasm_inspect_groups_v1(ptr,n),0);
  });

  await check('Target inspection, source filtering and propagation through helpers',async()=>{
    const core=await loadActualBrowserFrameWasmCore();
    const root={kind:1,origin:[0,0,0],scale:1};
    const target={kind:4,nativeHash:'target',parent:0,origin:[42.25,0,0],scale:.25};
    const group={...root,parent:1,nativeHash:'group'};
    const helper={...target,parent:1,nativeHash:'nested'};
    const cube={kind:2,parent:1,nativeHash:'cube',box:{min:[0,0,0],max:[100,100,100]}};
    const plan=core.inspectGroups([root,target,group,helper,cube],n=>n);
    const bounds={...cube.box,center:[50,50,50]};
    assert.equal(plan.size,4);
    assert.deepEqual(plan.get(root),{sources:[],bounds});
    assert.deepEqual(plan.get(target),{sources:['group','cube'],bounds});
    assert.deepEqual(plan.get(helper),{sources:[],bounds:{min:[39.25,-3,-3],max:[45.25,3,3],center:[42.25,0,0]}});
    for(const invalid of [{kind:5},{scale:Infinity},{origin:[0,NaN,0]},{parent:1}])
      assert.throws(()=>core.inspectGroups([root,{...target,...invalid}],n=>n),/Invalid inspection/);
  });

  await check('Scene documentation ranges preserve UTF-16 units and exact reference lines', async () => {
    const core=await freshBrowserCore(),id='A2'.repeat(16);
    const source='\ud800\n  OBJECT:\t'+id+'\r\nObject: '+'\u0141'.repeat(32)+'\nobject: bad\n\udfff';
    const rows=core.documentation(2,source);
    assert.equal(api.exports.frame_wasm_doc_status_v1,undefined);
    assert.equal(api.exports.frame_wasm_place_spline_v1,undefined);
    assert.equal(api.exports.frame_wasm_author_plan_replace_v1,undefined);
    const dh=core.editorSession();
    {
      core.editorSessionHost(dh,2,{text:source},H.values);
      core.editorSessionHost(dh,1,{owners:[{hash:id,parentHash:''}]},H.values);
      const ins=runDocumentCommand(core, dh,'docs.inspect',{},H.values);
      assert.equal(ins.ok,true);
      assert.deepEqual(ins.data.references.map(r=>r.status),['present','invalid','invalid']);
    }
    assert.deepEqual([...rows].filter((_,i)=>i%4===3),[1,0,0]);
    assert.equal(source.slice(rows[1],rows[2]),id);
    assert.deepEqual([...core.documentation(1,source,'\udfff')],[0,source.length-1]);
    assert.deepEqual([...core.documentation(1,'aba'.repeat(5000),'baaba')].slice(0,4),[0,1,7,13]);
    assert.equal(core.documentation(0,'\ud800x','Q',0,1,1)[0],0);
    assert.equal(core.documentation(0,'\ud800x','\ud800',0,1,1)[0],1);
    assert.equal(core.documentation(0,'\ud800\udc00','\ud800',0,1,1)[0],2);
    assert.equal(core.documentation(0,'ab','b',1,2,1048576)[0],1);
    assert.equal(core.documentation(0,'ab','b',1,2,0xffffffff)[0],3);
    const prefix=core.documentation(3,source,'',1);
    assert.deepEqual([...prefix.subarray(1+prefix[0])],[source.indexOf(id)]);
    assert.deepEqual(core.documentation(3,source,'',1048576),prefix);
    assert.throws(()=>core.documentation(3,source,'',0xfffffffe));
    for (const args of [[4,0,0],[0,1,2],[2,8,0x80000000],[3,0xfffffff8,6]])
      assert.equal(api.exports.frame_wasm_doc_v1(...args,0,0,0,0),0);
  });

  await check('Portable admission covers each command and rejects malformed vector members without copying payloads', async () => {
    const html = await readFile(new URL('index.html', root), 'utf8');
    const tables = extractCommandCatalog(html);
    const {catalog,flags} = tables, core = await loadActualBrowserFrameWasmCore();
    const plan = (name,input,refs=false) => {
      const [op,,schema] = catalog[name];
      return core.commandAdmission(op,schema,input,refs);
    };
    const invalid = (name,input) => assert.throws(()=>plan(name,input),{code:'INVALID_ARGUMENT'});
    let queued = 0;
    for (const [name,[op,,,,details]] of Object.entries(catalog)) {
      invalid(name,{unknownField:true});
      const ticket = core.openCommand(op,1,false,false,false);
      if (details?.coordination) assert.equal(ticket,0,name);
      else {
        queued++;
        assert.ok(ticket,name);
        assert.equal(core.openCommand(catalog['docs.get'][0],1,false,false,false),0);
        assert.equal(core.commandStep(ticket,true),2);
        assert.deepEqual(core.closeCommand(ticket),{completed:1,failedIndex:-1});
      }
    }
    assert.equal(queued,141);
    assert(plan('api.batch',{commands:[{name:'scene.file.reload'}]}) & flags.Replace);
    assert(plan('api.batch',{commands:[{name:'scene.inspect'}]}) & flags.Save);
    assert(plan('view.window',{action:'close',index:1}) & flags.DuringGesture);
    assert(!(plan('scene.export',{}) & flags.DuringGesture));
    assert(plan('scene.open',{base64:'a'.repeat(4*1024*1024)}) & flags.Reset);
    assert(plan('transform.set',{channel:'position',value:{$ref:'a.x'},axis:0},true));
    invalid('transform.set',{channel:'position',value:{$ref:'a.x'},axis:0});
    invalid('transform.set',{channel:'position',value:NaN,axis:0});
    invalid('transform.set',{channel:'position',value:3,axis:3});
    invalid('programs.panel',{width:'AUTO'});
    assert(plan('programs.panel',{width:'auto',height:null}));
    assert(plan('programs.invoke',{owner:'scene',id:'a'.repeat(32),method:'ping',args:[1,null,{id:'x'}]}));
    assert(plan('authorData.replace',{owner:'scene',expected:{epoch:'a',revision:1},records:[{id:'x'}]}));
    const key={id:'a',path:'tx',frame:0};
    assert(plan('animation.key',{...key,value:42.25}));
    assert(plan('animation.key',{...key,value:[42.25,0,0]}));
    invalid('animation.key',{...key,value:[1,2,3,4]});
    const vertices=Array(150000).fill(1),indices=Array(150000).fill(0);
    const memory=api.memory.buffer.byteLength;
    assert(plan('mesh.create',{vertices,indices}));
    for(const value of [-1,0.5,2**53,NaN,Infinity,null,undefined,{},'0']){
      indices[127]=value;
      invalid('mesh.create',{vertices,indices});
    }
    const owners=Array(30000).fill('o');
    assert(plan('scene.select',{ids:owners}));
    owners[2048]='😀'.repeat(2049);
    assert(plan('scene.select',{ids:owners}));
    owners[2048]=true;
    invalid('scene.select',{ids:owners});
    const check=api.exports.frame_wasm_command_validate_v1;
    for(const [id,offset,n,mode] of [[1,0,0,0],[0,0,3,0],[2,memory-4,3,0],[9,4,0xffffffff,0]])
      assert.equal(check(id,offset,n,mode),0);
  });

  await check('OBJ bridged holes preserve signed area, library names and continuations', async () => {
    const core = await loadActualBrowserFrameWasmCore();
    const corners = [[0,0],[10,0],[10,10],[0,10],[3,3],[3,7],[7,7],[7,3]];
    const face = [1,5,6,7,8,5,1,2,3,4];
    const parse = ids => decodeWorkerFile(core,'obj',Buffer.from([
      'mtllib "mat files/colours.mtl" # path with spaces',
      ...corners.map(([x,y]) => 'v ' + x + ' ' + y + ' 0'),
      'usemtl joined\\', 'name', 'f ' + ids.join(' ')
    ].join('\r\n')), uri => {
      assert.equal(uri, 'mat files/colours.mtl');
      return Buffer.from('newmtl joined name\nKd .2 .4 .6\n');
    });
    for (const sign of [1, -1]) {
      const {raw:mesh,materials} = await parse(sign === 1 ? face : [...face].reverse());
      assert.equal(mesh.baseMaterial,0);
      assert.equal(materials[0].name,'joined name');
      const {vertices:v, indices:t} = mesh;
      assert.equal(t.length, 24);
      let area = 0;
      for (let i=0; i<t.length; i+=3) {
        const a=t[i]*3, b=t[i+1]*3, c=t[i+2]*3;
        const cross=(v[b]-v[a])*(v[c+1]-v[a+1])-(v[c]-v[a])*(v[b+1]-v[a+1]);
        assert(cross*sign > 0);
        area += cross/2;
      }
      assert.equal(area, sign*84);
    }
    await assert.rejects(parse([1,3,2,4]), /polygon/i);
  });

  await check('glTF indexed zero rows and complete hierarchy validation', async () => {
    const core = await loadActualBrowserFrameWasmCore();
    const uri = 'indices.bin', bytes = Uint8Array.of(0,1,2,0);
    const parse = nodes => decodeWorkerGltf(core, Buffer.from(JSON.stringify({
      asset:{version:'2.0'}, buffers:[{uri,byteLength:4}], bufferViews:[{buffer:0,byteLength:3}],
      accessors:[{type:'VEC3',componentType:5126,count:100000002,min:[0,0,0],max:[0,0,0]},
        {type:'SCALAR',componentType:5121,bufferView:0,count:3}],
      meshes:[{primitives:[{attributes:{POSITION:0},indices:1}]}], nodes, scenes:[{nodes:[0]}]
    })), [{uri,bytes}], {units:1});
    for (const extra of [[{children:[1]}], [{children:[2]},{children:[1]}], [{children:[2]}], [{children:[2,2]},{}]])
      await assert.rejects(() => parse([{mesh:0},...extra]), /cyclic|child/i);
    const {meshes} = await parse([{mesh:0}]);
    assert.deepEqual([...meshes[0].vertices], Array(9).fill(0));
    assert.deepEqual([...meshes[0].indices], [0,1,2]);
  });

  await check('Shared color conversion and part tints retain low chroma and Unicode occurrence keys', async () => {
    const core = await loadActualBrowserFrameWasmCore();
    for(const [r,g,b] of [[0,0,0],[1,1,1],[.25,.250000000001,.25],[.9,.8,.7],[.42,.91,.01],[.12,.12,.79]]){
      const hsl=core.materialHsl(r,g,b),rgb=core.materialRgb(...hsl);
      assert.ok(rgb.every((x,i)=>Math.abs(x-[r,g,b][i])<2e-15));
    }
    assert.deepEqual(core.materialRgb(-120,100,50),[0,0,1]);
    assert.deepEqual(core.materialHsl(1,1-Number.EPSILON/2,1),[300,100,100]);
    const red=core.lineTints('A',[0,100,50]);
    const luma=([r,g,b])=>r*.2126+g*.7152+b*.0722;
    assert.ok(Math.abs(luma(red.normal)-(.28*20/29+.09))<1e-14);
    assert.ok(Math.abs(luma(red.selected)-luma(red.normal)-.28)<1e-14);
    const packed=c=>c.slice(0,3).reduce((n,v,i)=>n|(Math.round(v*255)<<(8*i)),0);
    assert.equal(red.rgb,packed(red.normal));assert.equal(red.highlight,packed(red.selected));
    assert.deepEqual(core.lineTints('B',[0,100,50]),red);
    const key='panel/日/𠀋', muted=core.lineTints(key,[220,0,80]);
    assert.notDeepEqual(muted.normal,core.lineTints('panel/日/𠀌',[220,0,80]).normal);
    core.lineTints('longer'.repeat(8000),[320,0,20]);
    assert.deepEqual(muted,core.lineTints(key,[30,0,10]));
    assert.deepEqual(core.lineTints(null).normal,[.18095,.3542,.4158,1]);
    const {materials}=await decodeWorkerFile(core,'obj',Buffer.from(
      'mtllib tint.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nusemtl Pearl\nf 1 2 3\n'),
      ()=>Buffer.from('newmtl Pearl\nKd 0.25 0.250000000001 0.25\n'));
    assert.equal(materials[0].h,120);
    assert.ok(materials[0].s>0&&materials[0].s<1e-8);
  });

  await check('Wavefront material discovery stays inside the OBJ project and preserves source spans', async () => {
    const core = await loadActualBrowserFrameWasmCore(), calls=[];
    const obj=Buffer.from([
      '\uFEFFmtllib shaders/名%20α.mtl', 'mtllib ../outside.mtl', 'mtllib file:///private.mtl', 'mtllib optional.mtl', 'mtllib later.mtl',
      'v 0 0 0','v 1 0 0','v 1 1 0','v 0 1 0',
      'usemtl missing','f 1 2 3','usemtl coat','f 1 3 4','usemtl trim','f 4 3 2','usemtl coat','f 1 2 4'
    ].join('\n'));
    const {raw,materials,paths}=await decodeWorkerFile(core,'obj',obj,uri=>{
      calls.push(uri);
      if(uri==='later.mtl')return Buffer.from('\uFEFFnewmtl coat\nd 1\nnewmtl trim\nmap_Kd textures/é.png\n');
      if(uri==='shaders/名 α.mtl')return Buffer.from([
        'newmtl unused','map_Kd private.png','newmtl coat','d 0.95','newmtl coat','d 0.25',
        'map_Kd ../textures/é.png','map_Pr -clamp on rough.png','map_Pm ../../outside.png',
        'map_d https://blocked.invalid/transparent.png','map_AO %2e%2e/%2e%2e/forbidden.png'
      ].join('\n'));
      return null;
    });
    assert.deepEqual(calls,['shaders/名 α.mtl','optional.mtl','later.mtl']);
    assert.deepEqual(paths,['textures/é.png','shaders/rough.png']);
    assert.deepEqual(materials.map(m=>m.name),['coat','trim']);
    assert.equal(materials[0].opac,75);
    assert.equal(materials[0].alphaMode,3);
    assert.deepEqual(materials[0].mapIndices,[0,undefined,undefined,undefined,1,undefined,undefined,undefined]);
    assert.equal(materials[1].mapIndices[0],0);
    assert.equal(raw.baseMaterial,undefined);
    assert.deepEqual(raw.ranges,[{start:1,count:1,material:0},{start:2,count:1,material:1},{start:3,count:1,material:0}]);
    const absent=await decodeWorkerFile(core,'obj',obj);
    assert.deepEqual(absent.materials,[]);
    assert.deepEqual(absent.raw.indices,raw.indices);
    assert.deepEqual(absent.raw.vertices,raw.vertices);
  });

  await check('Typed catalogue, OBJ and Boolean projections require no JSON transport', async () => {
    const core=await loadActualBrowserFrameWasmCore(), name='\ufeffМ6 ⚙';
    const obj=Buffer.from('mtllib '+name+'.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nusemtl '+name+'\nf 1 2 3\n');
    const {parse,stringify}=JSON;
    let views, result;
    try {
      JSON.parse=JSON.stringify=()=>{throw Error('Unexpected JSON conversion');};
      views=await Promise.all([api,core].map(async host=>({
        hardware:host.hardwareCatalogue(), options:host.nativeFieldOptions(), presets:Array.from({length:32}, (_,i) => host.normalMapSettings('textures/tex-'+String(i+1).padStart(2,'0')+'.webp')),
        mesh:await decodeWorkerFile(host,'obj',obj,uri=>{
          assert.equal(uri,name+'.mtl');
          return Buffer.from('newmtl '+name+'\nKd 1 1 0\n');
        }), nut:host.hardwareSelection(6,'unknown','',0),
        bolt:host.hardwareSelection(8,'DIN 912','M6',21),
        warning:host.hardwareSelection(8,'DIN 7985','M3',20,true),
        alias:host.hardwareSelection(8,'DIN7985','M3',20,true),
        swivel:host.hardwareSelection(6,'T-slot swivel','M3',0,true),
        washer:host.hardwareSelection(7,'DIN 7985','M3',0,true)
      })));
      result=await api.booleanRun(0,box(),box(1,0.5));
    } finally { JSON.parse=parse; JSON.stringify=stringify; }
    assert.deepEqual(views[1],views[0]);
    const {hardware,options,presets,mesh,nut,bolt}=views[0];
    assert.equal(nut.size,'M6');
    assert.equal(bolt.dimensions.d,6);
    assert.equal(bolt.length,20,'tie uses the first listed length');
    assert.deepEqual(views[0].warning,{unrecognizedType:'DIN 7985',effectiveType:'DIN 912',effectiveSize:'M3',effectiveLength:20});
    assert.deepEqual(views[0].washer,{unrecognizedType:'DIN 7985',effectiveType:'DIN 125',effectiveSize:'M3'});
    assert.equal(views[0].alias,null);
    assert.equal(views[0].swivel,null);
    assert.deepEqual(presets.map(p=>p.presetIndex),Array.from({length:32},(_,i)=>i+1));
    assert(options.mesh && hardware.nutTypes.length && hardware.washerTypes.length);
    assert.equal(mesh.materials[0].name,name);
    assert.equal(mesh.raw.baseMaterial,0);
    assert.equal(result.report.postTransfer.triangles,result.indices.length/3);
    assert.equal(result.report.watertight,true);
    assert.equal(result.report.splitFailure,null);
    assert.equal(Object.hasOwn(result.report,'gpuFilter'),false);
    assert.notEqual(hardware.nutTypes,views[1].hardware.nutTypes,'independent editors do not share catalogue arrays');
    assert.equal(api.hardwareCatalogue(),hardware,'a single editor reuses its catalogue');
    const choose=api.exports.frame_wasm_hardware_choice_v1,end=api.memory.buffer.byteLength;
    for(const args of [[0,0,0,0,0],[6,end-1,2,0,0],[8,0,0,1,0xffffffff]])assert.equal(choose(...args,0),0);
  });

  await check('Command admission, stale completions and journal acknowledgments', async () => {
    const core=await loadActualBrowserFrameWasmCore();
    for(const [op,count,flags] of [[0,1,0],[1,0,0],[1,2,0],[2,0,0],[2,1,3],[1,1,4],[2,1,8]])
      assert.equal(api.exports.frame_wasm_command_open_v1(op,count,flags),0);
    const many=core.openCommand(2,65539,false,true,false);
    assert.ok(many);
    for(let i=0;i<65539;i++)assert.equal(core.commandStep(many,i!==65537),i===65538?2:1);
    assert.deepEqual(core.closeCommand(many),{completed:65538,failedIndex:65537});
    const inspection=core.openCommand(9,1,false,false,true);
    assert.ok(inspection);
    assert.equal(core.openCommand(9,1,false,false,true),0);
    assert.equal(core.commandStep(inspection,true),2);
    assert.deepEqual(core.closeCommand(inspection),{completed:1,failedIndex:-1});
    for(const operation of [10,11,12]) {
      assert.equal(core.openCommand(operation,1,false,false,true),0);
      const ticket=core.openCommand(operation,1,false,false,false);
      assert.ok(ticket);
      assert.equal(core.commandStep(ticket,true),2);
      assert.deepEqual(core.closeCommand(ticket),{completed:1,failedIndex:-1});
    }
    const tx=core.openCommand(2,2,true,false,false);
    assert.ok(tx);
    assert.equal(core.openCommand(1,1,false,false,false),0);
    assert.equal(core.commandStep(tx+1,true),0);
    core.closeCommand(tx+1);
    assert.equal(core.commandStep(tx,true),1);
    assert.equal(core.commandStep(tx,false),4);
    assert.equal(core.commandStep(tx,true),0);
    assert.deepEqual(core.closeCommand(tx,true),{completed:0,failedIndex:1});
    const next=core.openCommand(2,3,false,true,false);
    assert.ok(next && next!==tx);
    assert.equal(core.commandStep(tx,true),0);
    assert.equal(core.commandStep(next,false),1);
    assert.equal(core.commandStep(next,true),1);
    assert.equal(core.commandStep(next,false),2);
    assert.deepEqual(core.closeCommand(next),{completed:1,failedIndex:0});
    const final=core.openCommand(2,1,true,false,false);
    assert.equal(core.commandStep(final,true),3);
    assert.deepEqual(core.closeCommand(final),{completed:1,failedIndex:-1});
  });

  await check('Batch symbol span validation, compiled paths, commitFailed and FHB1 compact history', async () => {
    const core=await freshBrowserCore();
    for(const retired of ['frame_wasm_batch_plan_v3','frame_wasm_batch_plan_v4','frame_wasm_command_commit_failed_v1',
      'frame_wasm_history_pack_v1','frame_wasm_history_replay_v1'])
      assert.equal(api.exports[retired],undefined,retired+' retired');
    const {FrameValue}=await import('./hash-codec-fixture.mjs');
    const h=core.editorSession();
    const beginBatch=(commands,atomic)=>{
      const step=core.editorSessionBatch(h,0,{commands,atomic},FrameValue);
      if(step.kind===4)core.editorSessionBatch(h,3,{},FrameValue);
      return step;
    };
    const accepted=(commands,atomic)=>beginBatch(commands,atomic).kind!==0;
    {
      const mk=(name,args={},as)=>({name,args,...(as!==undefined?{as}:{})});
      const create=mk('scene.create',{type:'group'},'parent');
      const projection=(commands,atomic=true)=>{
        const step=beginBatch(commands,atomic);
        assert.ok(step.ok&&step.kind,step.errorMessage);
        return [step.namesOnly,step.groupPresentation,step.literalSplineSuffix,step.hasSolo];
      };
      const id='a'.repeat(32),spline=mk('spline.replace',{id,data:{}});
      const move=mk('transform.apply',{ids:[id],position:[1,2,3]});
      assert.deepEqual(projection([move,spline,spline]),[false,true,2,false]);
      assert.deepEqual(projection([move,spline,spline],false),[false,false,0,false]);
      assert.deepEqual(projection([move,spline,mk('spline.replace',{id:{$ref:'0.hash'},data:{}}),spline]),
        [false,true,1,false]);
      assert.deepEqual(projection([mk('scene.update',{id,name:'A'})]),[true,false,0,false]);
      assert.deepEqual(projection([mk('scene.update',{id,name:'A',visible:false})]),[false,false,0,false]);
      assert.deepEqual(projection([create,spline,spline]),[false,false,2,false]);
      // Valid compiled nested path & array index reference
      assert.equal(accepted([create,mk('scene.update',{id:{$ref:'parent.objects.0.hash'},name:'X'})],true),true);
      assert.equal(accepted([create,mk('scene.update',{id:{$ref:'0.hash'},name:'Y'})],true),true);
      // Duplicate alias, forward ref, malformed refs, ineligible atomic commands rejected
      for(const bad of [
        [create,mk('scene.create',{type:'group'},'parent')],
        [mk('scene.update',{id:{$ref:'0.hash'}})],
        [create,mk('scene.update',{id:{$ref:'00.hash'}})],
        [create,mk('scene.update',{id:{$ref:'0..hash'}})],
        [mk('collab.join',{name:'X'})],
        [mk('api.batch',{commands:[create]})],
        [mk('scene.file.wait',{})],
        [mk('scene.new',{})],
        ...['.name','0x0','+0','-0','00','4294967296','0.','nope.hash'].map(r=>[create,mk('scene.update',{id:{$ref:r}})])
      ])assert.equal(accepted(bad,true),false);
      assert.equal(accepted([mk('scene.new',{})],false),true);
      // Live stepped BatchSession: $ref resolution + atomic budget commit-failure rollback receipt
      core.editorSessionHistory(h,0,{totalLimit:1000,uiLimit:1000,uiSlot:192,hysteresisDenom:0,exactHostLeaseBytes:true});
      let bs=core.editorSessionBatch(h,0,{commands:[
        mk('scene.create',{type:'camera',name:'A'},'g'),
        mk('scene.update',{id:{$ref:'g.hash'},name:'B',params:{samples:129}})
      ],stopOnError:true,atomic:true},FrameValue);
      assert.equal(bs.kind,4);assert.equal(bs.index,0);assert.equal(bs.name,'scene.create');
      assert.equal(bs.requests[0].kind,4);
      assert.equal(bs.requests[0].access,1);
      const answer=(step,data)=>step.requests.map(({slot,kind})=>({slot,kind,ok:true,data}));
      const resume=replies=>core.editorSessionBatch(h,5,{replies},FrameValue);
      const guid='a'.repeat(32);
      const first=answer(bs,{hash:guid});
      for(const replies of [[],[...first,...first],[{...first[0],slot:27}],[{...first[0],kind:33}],[{...first[0],kind:first[0].kind+256}]])
        assert.throws(()=>resume(replies),/pending effects/);
      const l1=core.editorSessionHistory(h,3,{kind:1,approxBytes:200,uiBytes:200,flags:2,label:'UI'}).leaseId;
      const cameraKind=core.creationCatalog().sessionKinds.get('camera');
      core.editorSessionHost(h,10,{sectionMask:4,entities:[{guid,name:'A',kind:cameraKind}]},FrameValue);
      bs=resume(first);
      assert.equal(bs.kind,4);assert.equal(bs.index,1);
      const [read]=bs.requests;
      assert.equal(read.params,guid);assert.equal(read.access,3);
      // The resolved owner is read after creation. This never publishes or charges history.
      bs=resume(answer(bs,{type:'camera',params:{samples:64}}));
      const [publish]=bs.requests;
      assert.equal(bs.index,1);assert.equal(publish.access,1);
      assert.notEqual(publish.slot,read.slot);
      assert.equal(publish.params.id,guid);assert.equal(publish.params.params.samples,129);
      assert.equal(publish.kind,5);
      // Overflow the atomic history budget after the update and replay both host leases.
      const l2=core.editorSessionHistory(h,3,{kind:1,approxBytes:900,uiBytes:900,flags:2,label:'UI'}).leaseId;
      bs=resume(answer(bs,{ok:true}));
      assert.equal(bs.kind,2,'overflow triggers NeedRollback');
      assert.deepEqual(bs.rollbackStep.groupLeases.map(l=>l.leaseId),[l2,l1]);
      bs=core.editorSessionBatch(h,2,{hostOk:true},FrameValue);
      assert.equal(bs.kind,2);assert.equal(bs.rollbackStep.lease.leaseId,l1);
      bs=core.editorSessionBatch(h,2,{hostOk:true},FrameValue);
      assert.equal(bs.kind,3);
      assert.equal(bs.receipt.ok,false);assert.equal(bs.receipt.atomic,true);
      assert.equal(bs.receipt.rolledBack,true);assert.equal(bs.receipt.completed,0);
      assert.equal(bs.receipt.failedIndex,1);
      assert.deepEqual(new Set(bs.evicted),new Set([l1,l2]));
      // Bounds/corrupt checks on frame_wasm_doc_session_batch_v1
      const batchRaw=api.exports.frame_wasm_doc_session_batch_v1, end=api.memory.buffer.byteLength;
      for(const [sess,op,ptr,len] of [[0,0,0,0],[h,99,0,0],[h,0,0,2],[h,0,end-1,5],[h,4,0,1]])
        assert.equal(batchRaw(sess,op,ptr,len),0);
      // Zero-JSON FHB1 pack & bidirectional replay across all 4 record kinds via editorSessionHistory
      const origParse=JSON.parse,origStringify=JSON.stringify;
      JSON.parse=()=>{throw Error('JSON.parse forbidden on FHB1 path');};
      JSON.stringify=()=>{throw Error('JSON.stringify forbidden on FHB1 path');};
      try{
        const gA='1'.repeat(32),gM='a'.repeat(32);
        const rename=targetGuid=>core.packHistoryBatch(4,{opKind:1,targetGuid,beforeName:'MatA',afterName:'MatB'});
        equalBytes(rename(gM.toUpperCase()),rename(gM),'Editor GUID case');
        assert.throws(()=>rename(gM.slice(0,-1)+'x'),/Invalid GUID/);
        assert.equal(core.packHistoryBatch(4,{opKind:1,targetGuid:gM,beforeName:'Same',afterName:'Same'}),null);
        const blob=core.packHistoryBatch(0,[
          {kind:1,modeFlags:3,beforeOrdered:[gA],beforePrimary:gA,afterOrdered:[],afterPrimary:'0'.repeat(32)},
          {kind:2,flags:5,keys:[{owner:gA,before:0,after:16}]},
          {kind:3,owner:gA,flags:3,beforeType:1,afterType:1,beforeName:'Old',afterName:'New',
           beforeParamsFv:new Uint8Array([1,2]),afterParamsFv:new Uint8Array([1,3])},
          {kind:4,opKind:1,targetGuid:gM,beforeName:'MatA',afterName:'MatB'}
        ]);
        assert.ok(blob instanceof Uint8Array && blob.byteLength>=16 && blob.byteLength%8===0);
        const undoActs=core.replayHistoryBatch(blob,(okind,g)=>
          okind===1?{exists:true,type:1,name:'New'}:{exists:true,type:0,name:'MatB'},true);
        assert.equal(undoActs.length,4);
        assert.equal(undoActs[0].kind,4);assert.equal(undoActs[0].name,'MatA');
        assert.equal(undoActs[1].kind,3);assert.equal(undoActs[1].name,'Old');
        assert.deepEqual(Array.from(undoActs[1].paramsFv),[1,2]);
        const redoActs=core.replayHistoryBatch(blob,(okind,g)=>
          okind===1?{exists:true,type:1,name:'Old'}:{exists:true,type:0,name:'MatA'},false);
        assert.equal(redoActs[2].name,'New');assert.equal(redoActs[3].name,'MatB');
        assert.throws(()=>core.replayHistoryBatch(blob,()=>({exists:true,type:1,name:'Wrong'}),true),{code:'HISTORY_CONFLICT'});
      }finally{JSON.parse=origParse;JSON.stringify=origStringify;}
    }
  });

  await check('Mesh incidence keeps authored winding warnings and uses physical folds',async()=>{
    const core=await freshBrowserCore(),h=core.editorSession(),kinds=core.creationCatalog().sessionKinds;
    const mGuid='42'.repeat(16);
    assert.equal(core.editorSessionHost(h,10,{sectionMask:4,entities:[{guid:mGuid,kind:kinds.get('mesh'),name:'Fold'}]},H.values).ok,true);
    const inspectTopo=(p,ix,angle,hard=null)=>{
      const pf=Float32Array.from(p),ixf=Uint32Array.from(ix),hf=hard?Uint32Array.from(hard):new Uint32Array(0);
      const packed=new Uint8Array(pf.byteLength+ixf.byteLength+hf.byteLength);
      packed.set(new Uint8Array(pf.buffer,pf.byteOffset,pf.byteLength),0);
      packed.set(new Uint8Array(ixf.buffer,ixf.byteOffset,ixf.byteLength),pf.byteLength);
      if(hf.byteLength)packed.set(new Uint8Array(hf.buffer,hf.byteOffset,hf.byteLength),pf.byteLength+ixf.byteLength);
      const args={id:mGuid,topology:true,...(angle!=null?{angle}:{})};
      let step=core.editorSessionExec(h,0,{name:'mesh.inspect',args},H.values);
      while(step.status===1){
        step=core.editorSessionExec(h,1,{execId:step.execId,replies:step.requests.map(({slot,kind})=>({
          slot,kind,ok:true,blob:packed,data:{
            vertexCount:pf.length/3,triangleCount:ixf.length/3,readVertices:pf.length/3,readIndices:ixf.length,
            hardWords:hf.length,subset:false,localOrigin:[0,0,0],patch:angle==null,creaseAngleDeg:angle??44,completedMs:0
          }
        }))},H.values);
      }
      return step;
    };
    const p=[-1,0,0, 1,0,0, -1,1,0, 1,-1,0, -1,-0,0, 0,0,1],ix=[0,1,2,4,1,3];
    const flatStep=inspectTopo(p,ix,44);
    assert.equal(flatStep.ok,true,flatStep.message);
    const flat=flatStep.data.topology;
    assert.equal(flat.uniqueVertices,5);assert.equal(flat.orientationWarnings,1);
    assert.equal(flat.maxAngle,0);assert.deepEqual(flat.creases,[]);
    const patchStep=inspectTopo(p,ix,null,[1,4]);
    assert.equal(patchStep.ok,true,patchStep.message);
    assert.deepEqual(patchStep.data.topology.creases,[{vertices:[0,1],faces:[0,1],angle:0}]);
    const triple=inspectTopo(p,[...ix,1,4,5],44);
    assert.equal(triple.ok,true,triple.message);
    assert.deepEqual(triple.data.topology.nonmanifold,[[0,1]]);assert.equal(triple.data.topology.edges,7);
    assert.deepEqual(inspectTopo(p,[1,4,0],44).data.topology.degenerate,[0]);
    assert.equal(inspectTopo(p,[0,1,6],44).ok,false);
    assert.equal(inspectTopo(p,ix,-1).ok,false);
    assert.equal(inspectTopo(p,ix,181).ok,false);
  });

  await check('Relative extent keys compare every occurrence at a large origin',async()=>{
    const core=await loadActualBrowserFrameWasmCore();
    const frame=x=>[0,1,0,0,1,0,0,0,0,0,-2,0,x,-1e11,3,1],inverse=frame(45);
    const list=Array.from({length:1001},(_,i)=>({frameWorld:frame(1e12+i*.125)})),owner=frame(1e12);
    const a=core.measureRelative(inverse,[owner],list);
    assert.equal(a.length,1002*12);
    assert.equal(a[12*11+10],1.25);
    for(const m of list)m.frameWorld[12]+=12.5;
    owner[12]+=12.5;
    assert.equal(core.measureRelative(inverse,[owner],list,a),a);
    list[513].frameWorld[12]+=.125;
    const b=core.measureRelative(inverse,[owner],list,a);
    assert.notEqual(b,a);
    assert.equal(b[514*12+10],514*.125);
    const check=api.exports.frame_wasm_measure_relative_v1;
    for(const args of [[0,1,0],[8,0,0],[8,0xffffffff,1],[8,1,2],[api.memory.buffer.byteLength-256,1,1]])
      assert.equal(check(...args),0);
  });

  await check('Display bounds use full precision placements and shared point spans',async()=>{
    const core=await loadActualBrowserFrameWasmCore();
    const points=Float32Array.of(1,2,3, -2,4,5),x=1e9+.125;
    const matrix=[0,1,0,0, -1,0,0,0, 0,0,-2,0, x,12,-3,1];
    const second=matrix.slice();second[12]+=9;second[13]-=3;
    const result=core.measureDisplays([{points,matrix},{points,matrix:second}]);
    assert.deepEqual(Array.from(result.min),[x-4,7,-13]);
    assert.deepEqual(Array.from(result.max),[x+7,13,-9]);
    const end=api.memory.buffer.byteLength,measure=api.exports.frame_wasm_measure_points_v1;
    for(const ptr of [0,end-136,end-1])assert.equal(measure(ptr,1,2),0);
    assert.equal(measure(8,0xffffffff,0xffffffff),0);
  });

  await check('Objects reveal and CAD source paths keep deep authored chains',async()=>{
    const core=await loadActualBrowserFrameWasmCore(),none=0xffffffff;
    const nodes=Array.from({length:65540},(_,i)=>({id:i,parent:i?i-1:null,folded:true}));
    const selected=nodes.at(-1);
    assert.equal(core.browserRows(nodes,id=>id,null).rows.length,1);
    const {rows,opened}=core.browserRows(nodes,id=>id,new Set([selected.id]));
    assert.ok(opened&&nodes.every(n=>n.folded===(n===selected)));
    assert.equal(rows.at(-1).depth,selected.id);
    assert.equal(rows.at(-1).n,selected);
    const project=flag=>core.visibility(nodes,id=>id,n=>n===nodes[0]?flag:3);
    assert.equal(project(11).at(-1),30);
    assert.equal(project(10).at(-1),10);
    assert.equal(project(9).at(-1),8);
    assert.equal(project(13).at(-1),28);
    assert.equal(project(13)[0],12,'Disabled Patch passes its own cage and descendants');
    assert.throws(()=>core.visibility([{parent:1},{parent:0}],id=>id,()=>11),/hierarchy/);
    assert.equal(core.revealRow(10,100,40,16),10);
    assert.equal(core.revealRow(400,100,40,16),40);
    assert.equal(core.revealRow(10,100,400,16),316);
    const rootApi=api.exports.frame_wasm_selection_roots_v1;
    const depth=65540,request=new Set([depth+1,depth+2,1,depth+3,depth]);
    const parents=i=>i===depth+2||i===depth+3?null:i-1;
    assert.deepEqual(core.selectionRoots(request,i=>i?parents(i):null),[depth+2,1,depth+3]);
    assert.deepEqual(core.selectionRoots(new Set([0,2]),i=>i===0?1:i===1?0:null),[2]);
    assert.equal(rootApi(0,1,1)>>>0,none);
    assert.equal(rootApi(4,1,2)>>>0,none);
    assert.equal(rootApi(4,0xffffffff,1)>>>0,none);
    assert.equal(rootApi(api.memory.buffer.byteLength-8,1,1)>>>0,none);
    const direct={type:'spline'},chain=[direct];
    for(let i=0;i<512;i++)chain.push({type:'instance',params:{object:i}});
    const resolve=()=>core.profilePaths([chain.at(-1)],false,o=>o===direct,i=>chain[i],()=>[]);
    assert.deepEqual(resolve(),[{node:direct,instances:chain.slice(1).reverse()}]);
    chain[1].params.object=chain.length-1;
    assert.throws(resolve,/cycle/);
    const end=api.memory.buffer.byteLength,rowsApi=api.exports.frame_wasm_browser_rows_v1;
    for(const p of [0,end-24,end-3])assert.equal(rowsApi(p,1)>>>0,none);
    assert.equal(api.exports.frame_wasm_properties_v1,undefined);
    for(const p of [0,end-2,end-1]){
      assert.equal(api.exports.frame_wasm_property_plan_v1(p,4)>>>0,0);
      assert.equal(api.exports.frame_wasm_property_replay_v1(p,4,0)>>>0,0);
    }
    assert.equal(api.exports.frame_wasm_property_replay_v1(0,0,2)>>>0,0);
    assert.equal(api.exports.frame_wasm_property_paint_v1,undefined);
    const ha='a'.repeat(32),hb='b'.repeat(32),hc='c'.repeat(32);
    const a={nativeHash:ha,type:'render',name:'CamA',visible:true,enabled:true};
    const b={nativeHash:hb,type:'render',name:'CamB',visible:true,enabled:false};
    const c={nativeHash:hc.toUpperCase(),type:'cube',name:'Cube',visible:true,enabled:true};
    const unsaved={type:'cube',visible:true},draft=core.planProperties([[unsaved,{visible:false}]]);
    assert.deepEqual(draft.changes,[[unsaved,{visible:false}]]);
    assert.throws(()=>core.planProperties([[{...unsaved,nativeHash:'0Z'.repeat(16)},{visible:false}]]),/Invalid GUID/);
    const planned=core.planProperties([[a,{name:'CamA',enabled:true}],[b,{enabled:true}],[c,{visible:false}],[c,{name:'Болт 🔩'}]]);
    assert.ok(planned.blob instanceof Uint8Array&&planned.blob.byteLength>12);
    assert.deepEqual(planned.changes,[[a,{enabled:false}],[b,{enabled:true}],[c,{visible:false,name:'Болт 🔩'}]]);
    assert.deepEqual(core.planProperties([[a,{name:'CamA',enabled:true}]]),{blob:null,changes:[]});
    assert.deepEqual(core.planProperties([[c,{visible:false}],[c,{visible:true}]]),{blob:null,changes:[]});
    assert.throws(()=>core.planProperties([[c,{name:'bad\0name'}]]),e=>e.code==='INVALID_ARGUMENT');
    assert.throws(()=>core.planProperties([[c,{name:'bad\ud800'}]]),e=>e.code==='INVALID_ARGUMENT');
    for(const [owner,patch] of planned.changes)Object.assign(owner,patch);
    const map=new Map([[ha,a],[hb,b],[hc,c]]);
    const undoWrites=core.replayProperties(planned.blob,h=>map.get(h),true);
    assert.deepEqual(undoWrites,[
      {hash:ha,mask:2,patch:{enabled:true}},
      {hash:hb,mask:2,patch:{enabled:false}},
      {hash:hc,mask:5,patch:{visible:true,name:'Cube'}},
    ]);
    for(const {hash,patch} of undoWrites)Object.assign(map.get(hash),patch);
    const redoWrites=core.replayProperties(planned.blob,h=>map.get(h),false);
    assert.deepEqual(redoWrites,[
      {hash:ha,mask:2,patch:{enabled:false}},
      {hash:hb,mask:2,patch:{enabled:true}},
      {hash:hc,mask:5,patch:{visible:false,name:'Болт 🔩'}},
    ]);
    // Stale live state or missing owner or corrupted blob must throw HISTORY_CONFLICT.
    c.name='Drifted';
    assert.throws(()=>core.replayProperties(planned.blob,h=>map.get(h),false),e=>e.code==='HISTORY_CONFLICT');
    c.name='Cube';
    assert.throws(()=>core.replayProperties(planned.blob,h=>h===hc?null:map.get(h),false),e=>e.code==='HISTORY_CONFLICT');
    const badBlob=planned.blob.slice();badBlob[4]^=1;
    assert.throws(()=>core.replayProperties(badBlob,h=>map.get(h),false),e=>e.code==='HISTORY_CONFLICT');
    // Regression: competing camera C enabled, A/B off, batch [A on, B on, B off, C({})] must
    // displace C (never leave A and C enabled together) and round-trip Undo/Redo and reverse order.
    const camA={nativeHash:ha,type:'render',name:'CamA',visible:true,enabled:false};
    const camB={nativeHash:hb,type:'render',name:'CamB',visible:true,enabled:false};
    const camC={nativeHash:hc,type:'render',name:'CamC',visible:true,enabled:true};
    const dupCamPlan=core.planProperties([[camA,{enabled:true}],[camB,{enabled:true}],[camB,{enabled:false}],[camC,{}]]);
    assert.ok(dupCamPlan.blob instanceof Uint8Array);
    assert.deepEqual(dupCamPlan.changes,[[camA,{enabled:true}],[camC,{enabled:false}]]);
    for(const [owner,patch] of dupCamPlan.changes)Object.assign(owner,patch);
    assert.deepEqual([camA.enabled,camB.enabled,camC.enabled],[true,false,false]);
    const camMap=new Map([[ha,camA],[hb,camB],[hc,camC]]);
    const camUndo=core.replayProperties(dupCamPlan.blob,h=>camMap.get(h),true);
    assert.deepEqual(camUndo,[{hash:ha,mask:2,patch:{enabled:false}},{hash:hc,mask:2,patch:{enabled:true}}]);
    for(const {hash,patch} of camUndo)Object.assign(camMap.get(hash),patch);
    assert.deepEqual([camA.enabled,camB.enabled,camC.enabled],[false,false,true]);
    const camRedo=core.replayProperties(dupCamPlan.blob,h=>camMap.get(h),false);
    assert.deepEqual(camRedo,[{hash:ha,mask:2,patch:{enabled:true}},{hash:hc,mask:2,patch:{enabled:false}}]);
    for(const {hash,patch} of camRedo)Object.assign(camMap.get(hash),patch);
    const revPlan=core.planProperties([[camC,{enabled:true}],[camB,{enabled:true}],[camB,{enabled:false}],[camA,{}]]);
    assert.deepEqual(revPlan.changes,[[camC,{enabled:true}],[camA,{enabled:false}]]);
    for(const [owner,patch] of revPlan.changes)Object.assign(owner,patch);
    assert.deepEqual(core.planProperties([[camB,{enabled:true}],[camA,{enabled:true}],[camA,{enabled:false}],[camC,{}]]).changes,
      [[camB,{enabled:true}],[camC,{enabled:false}]]);
    assert.deepEqual(core.planProperties([[camA,{enabled:true}],[camB,{enabled:true}],[camA,{enabled:true}],[camC,{}]]).changes,
      [[camA,{enabled:true}],[camC,{enabled:false}]]);
    assert.deepEqual(core.planProperties([[camA,{enabled:true}],[camB,{enabled:true}],[camB,{enabled:false}],[camA,{enabled:false}],[camC,{}]]),
      {blob:null,changes:[]});
    // Duplicate JS owners without nativeHash still coalesce identically through synthetic GUIDs.
    const nhA={type:'render',name:'CamA',visible:true,enabled:false};
    const nhB={type:'render',name:'CamB',visible:true,enabled:false};
    const nhC={type:'render',name:'CamC',visible:true,enabled:true};
    assert.deepEqual(core.planProperties([[nhA,{enabled:true}],[nhB,{enabled:true}],[nhB,{enabled:false}],[nhC,{}]]).changes,
      [[nhA,{enabled:true}],[nhC,{enabled:false}]]);
    const path=api.exports.frame_wasm_profile_paths_v1;
    for(const p of [0,end-8,end-3])assert.equal(path(p,1,0,1,0),0);
  });

  await check('Stock layout projects deep sheets and resolves Instance suffixes without recursion',async()=>{
    const bridge=await freshBrowserCore(),kinds=bridge.creationCatalog().sessionKinds;
    const guidOf=i=>(i+1).toString(16).padStart(32,'0');
    const sq={version:2,next:5,approximation:{angle:10},
      vertices:{v0:[0,0,0],v1:[100,0,0],v2:[100,0,100],v3:[0,0,100]},
      segments:{s0:{id:'s0',a:'v0',b:'v1',ha:[0,0,0],hb:[0,0,0]},s1:{id:'s1',a:'v1',b:'v2',ha:[0,0,0],hb:[0,0,0]},
        s2:{id:'s2',a:'v2',b:'v3',ha:[0,0,0],hb:[0,0,0]},s3:{id:'s3',a:'v3',b:'v0',ha:[0,0,0],hb:[0,0,0]}},
      sequences:[{id:'q0',closed:true,first:'v0',segments:['s0','s1','s2','s3']}],freeHandles:{}};
    const sqBlob=bridge.encodeSplineShape({type:'spline',params:{},data:sq});
    const runAudit=(entities,args={})=>{
      const h=bridge.editorSession();
      assert.equal(bridge.editorSessionHost(h,10,{sectionMask:4,flags:1,entities},H.values).ok,true);
      let step=bridge.editorSessionExec(h,0,{name:'stock.audit',args},H.values);
      while(step.status===1){
        step=bridge.editorSessionExec(h,1,{execId:step.execId,replies:step.requests.map(({slot,kind,params})=>({
          slot,kind,ok:true,data:{
            cages:(params?.cageIds||[]).map(()=>sqBlob),
            occurrences:(params?.occurrenceIds||[]).map(()=>0)
          }
        }))},H.values);
      }
      return step;
    };
    const count=4096;
    const deep=Array.from({length:count},(_,i)=>({
      guid:guidOf(i),parentGuid:i?guidOf(i-1):'',
      kind:i>=count-2?kinds.get('spline'):kinds.get('group'),
      name:i>=count-2?'Sheet'+i:'Grp'+i
    }));
    const dAll=runAudit(deep);
    assert.equal(dAll.ok,true,dAll.message);
    assert.deepEqual(dAll.data.sheets.map(s=>s.id),[guidOf(count-2)]);
    const dRoot=runAudit(deep,{sheets:[guidOf(0)]});
    assert.equal(dRoot.ok,true,dRoot.message);
    assert.deepEqual(dRoot.data.sheets.map(s=>s.id),[guidOf(count-2)]);
    assert.equal(runAudit(deep,{sheets:['missing-sheet']}).ok,false);
    // Deep Instance suffix chain without cycle resolves cleanly without recursion overflow.
    const chain=Array.from({length:count},(_,i)=>({
      guid:guidOf(i),parentGuid:'',
      kind:i<count-1?kinds.get('instance'):kinds.get('group'),
      sourceGuid:i<count-1?guidOf(i+1):'',name:'N'+i
    }));
    const cRes=runAudit(chain);
    assert.equal(cRes.ok,true,cRes.message);
    assert.equal(cRes.data.sheets.length,0);
    // Cyclic Instance references reject cleanly.
    const cyc=[
      {guid:guidOf(0),parentGuid:'',kind:kinds.get('instance'),sourceGuid:guidOf(1),name:'I0'},
      {guid:guidOf(1),parentGuid:'',kind:kinds.get('instance'),sourceGuid:guidOf(0),name:'I1'}
    ];
    assert.equal(runAudit(cyc).ok,false);
    assert.equal(runAudit(deep,{cutterAllowance:-1}).code,'INVALID_ARGUMENT');
    assert.equal(api.exports.frame_wasm_doc_session_exec_v1(0,0,0,0),0);
  });

  await check('Replica proposals use bounded caller scratch and follow every adopted source',async()=>{
    const count=100003,none=0xffffffff,check=api.exports.frame_wasm_replica_links_v1;
    const p=api.exports.frame_wasm_alloc(24*(count+1));
    assert.ok(p);
    try{
      const rows=new Uint32Array(api.memory.buffer,p,(count+1)*6),end=api.memory.buffer.byteLength;
      const set=(i,parent=none,source=none,flags=0)=>{rows[6*i]=parent;rows[6*i+1]=source;rows[6*i+2]=flags;};
      rows.fill(0xa5a5a5a5);
      for(const [ptr,n] of [[0,1],[p,0],[p+1,1],[end-20,1],[p,0x0aaaaaab],[p,none]])
        assert.equal(check(ptr,n),0);
      assert(rows.every(n=>n===0xa5a5a5a5));
      for(const bad of [[1],[none,1],[0],[none,0],[none,none,8]]){
        set(0,...bad);
        assert.equal(check(p,1),0);
      }
      const chain=()=>{for(let i=0;i<count;i++)set(i,i?i-1:none)};
      chain();assert.equal(check(p,count),1);
      chain();set(count-1,count-2,0,4);assert.equal(check(p,count),0);
      chain();set(0,none,count-1,4);assert.equal(check(p,count),1,'leave an existing dormant branch repairable');
      chain();set(0,none,count-1,6);assert.equal(check(p,count),0,'new binding inside a deep branch');
      chain();set(0,none,count-1,4);set(1,0,none,1);
      assert.equal(check(p,count),0,'newly adopted path');
      for(let i=0;i<count;i++)set(i,none,i?i-1:none,4);
      assert.equal(check(p,count),1,'deep alias chain');
      set(0,count-1,none,1);
      assert.equal(check(p,count),0,'chain reaches an adopted source');
      set(0);for(let i=1;i<count;i++)set(i,none,0,4);
      assert.equal(check(p,count),1,'wide fanout');
      assert(rows.subarray(6*count).every(n=>n===0xa5a5a5a5));
    }finally{api.exports.frame_wasm_free(p);}
  });

  await check('Target graphs cover both edge directions and long paths in caller scratch',async()=>{
    const core=await loadActualBrowserFrameWasmCore();
    const none=0xffffffff,unbound=none-1;
    const row=(parent=none,object=none)=>({parent,object});
    assert.equal(core.targetLinks([row(),row(),row(0,1),row(0,1)]),true);
    assert.equal(core.targetLinks([row(),row(),row(0,1),row(1,0)]),false);
    assert.equal(core.targetLinks([row(),row(0,unbound),row(none,1)]),false);
    for(const bad of [row(1),row(none,1),row(0),row(none,0)])assert.equal(core.targetLinks([bad]),false);
    const chain=Array.from({length:100003},(_,i)=>row(i?i-1:none));
    chain[0].object=unbound;
    assert.equal(core.targetLinks(chain),true);
    chain[0].object=chain.length-1;
    assert.equal(core.targetLinks(chain),true);
    chain[0].object=none;
    chain.at(-1).object=0;
    assert.equal(core.targetLinks(chain),false);
    const check=api.exports.frame_wasm_target_links_v1,p=api.exports.frame_wasm_alloc(32);
    try{
      const end=api.memory.buffer.byteLength,raw=new Uint32Array(api.memory.buffer,p,8);
      raw.fill(none);
      for(const [ptr,count] of [[0,1],[p,0],[p+1,1],[end-12,1],[p,0x10000000],[p,none]])
        assert.equal(check(ptr,count),0);
      assert.ok(raw.every(n=>n===none));
      assert.equal(check(p,1),1);
      assert.ok(raw.slice(4).every(n=>n===none));
    }finally{api.exports.frame_wasm_free(p);}
  });

  await check('Freezing the active Target keeps the parent-space pivot and the authored origin',async()=>{
    const core=await loadActualBrowserFrameWasmCore();
    const shifted=[1,0,0,0,1,0,0,0,1,42.25,1,2];
    const parent=[-2,0,0,.5,1,0,0,0,1,2**54,0,0];
    const world=[.5,1,0,2,0,0,0,0,1,2**54+44,0,0];
    const row=pivot=>({object:{},local:shifted,parent,world,pivot});
    const a=row([0,0,0]),b=row([2,3,4]);
    core.freezeTargets([a,b]);
    assert.deepEqual([...a.object.matrix.slice(9)],[42.25,1,2]);
    assert.deepEqual([...b.object.matrix.slice(9)],[47.25,2,2]);
    for(const r of [a,b])assert.ok([0,1,0,-1,0,0,0,0,1].every((x,i)=>r.object.matrix[i]===x));
    const c=row([0,0,0]);
    assert.throws(()=>core.freezeTargets([c,{...b,parent:Array(12).fill(0)}]),/Invalid Target frame/);
    assert.equal(c.object.matrix,undefined);
    assert.throws(()=>core.freezeTargets([row([NaN,0,0])]),/Invalid Target frame/);
    const freeze=api.exports.frame_wasm_freeze_targets_v1,p=api.exports.frame_wasm_alloc(320);
    try{
      const end=api.memory.buffer.byteLength;
      for(const args of [[0,1],[p,0],[p+1,1],[end-304,1],[p,0xffffffff]])assert.equal(freeze(...args),0);
      const data=new Float64Array(api.memory.buffer,p,40);
      data.set([...shifted,...parent,...world,2,3,4,123]);
      assert.equal(freeze(p,1),1);
      assert.deepEqual([...data.subarray(9,12)],[47.25,2,2]);
      assert.equal(data[39],123);
    }finally{api.exports.frame_wasm_free(p);}
  });
  await check('Target evaluation puts dependencies first and selects the last active binding',async()=>{
    const core=await loadActualBrowserFrameWasmCore();
    const none=0xffffffff,row=(parent=none,object=none)=>({parent,object});
    const rows=[row(none,3),row(none,2),row(),row(2),row(2,3)];
    function sequence(list){
      const head=core.targetLinks(list,true);
      const positions=new Map();
      for(let i=head;i!==none;i=list[i].next){
        assert.ok(i<list.length&&!positions.has(i));
        positions.set(i,positions.size);
      }
      assert.equal(positions.size,list.length);
      for(const [i,r] of list.entries()){
        if(r.parent!==none)assert.ok(positions.get(r.parent)<positions.get(i));
        if(r.aim!==none)assert.ok(positions.get(r.aim)<positions.get(i));
      }
    }
    sequence(rows);
    assert.deepEqual(rows.map(r=>r.aim),[none,none,1,4,none]);
    rows.camera=3;
    sequence(rows);
    assert.deepEqual(rows.map(r=>r.driver),[false,true,true,true,true]);
    rows.camera=1;
    assert.equal(core.targetLinks(rows,true),none);
    rows.camera=5;
    assert.equal(core.targetLinks(rows,true),none);
    assert.equal(core.targetLinks([row(1,1),row()],true),none);
    assert.equal(core.targetLinks([row(1),row(0)],true),none);
    assert.equal(core.targetLinks([],true),none);
    const deep=Array.from({length:100003},(_,i)=>row(i?i-1:none));
    deep.camera=deep.length-1;
    sequence(deep);
    assert.ok(deep.every(r=>r.driver));
    const order=api.exports.frame_wasm_target_order_v2,p=api.exports.frame_wasm_alloc(32);
    try{
      const end=api.memory.buffer.byteLength,raw=new Uint32Array(api.memory.buffer,p,8);
      raw.fill(none);
      for(const [ptr,count]of [[0,1],[p,0],[p+1,1],[end-12,1],[p,0x10000000],[p,none]])
        assert.equal(order(ptr,count,none)>>>0,none);
      assert.ok(raw.every(n=>n===none));
      assert.equal(order(p,1,1)>>>0,none);
      assert.equal(order(p,1,none),0);
      assert.ok(raw.slice(4).every(n=>n===none));
    }finally{api.exports.frame_wasm_free(p);}
  });
  await check('Restore interleaved motion rows through one in-place slot projection',async()=>{
    const core=await loadActualBrowserFrameWasmCore();
    for(let n=1;n<=8;n++)for(let mask=1;mask<1<<n;mask++){
      const original=Array.from({length:n},(_,i)=>i);
      const saved=original.filter(i=>mask>>i&1),live=original.filter(i=>!(mask>>i&1));
      const entries=[...live,...saved];
      assert.deepEqual(core.restoreSlots(Uint32Array.from(saved),entries),original);
    }
    assert.deepEqual(core.restoreSlots(Uint32Array.of(1,2,9),[0,1,2,3,4,5]),[0,3,4,1,2,5]);
    const restore=api.exports.frame_wasm_restore_slots_v1,p=api.exports.frame_wasm_alloc(16);
    try{
      const rows=new Uint32Array(api.memory.buffer,p,4);
      rows.set([1,1,2,3]);
      for(const args of [[0,1,4],[p+1,1,3],[api.memory.buffer.byteLength-4,1,4],[p,3,2],
                         [p,0,2],[p,2,4],[p,1,0x40000000]])assert.equal(restore(...args),0);
      assert.deepEqual([...rows],[1,1,2,3]);
      rows.set([1,0]);
      assert.equal(restore(p,2,4),0);
      assert.deepEqual([...rows],[1,0,2,3]);
    }finally{api.exports.frame_wasm_free(p);}
  });
  await check('Transfer one active camera and rebind only channel identifiers',async()=>{
    const core=await loadActualBrowserFrameWasmCore();
    const rows=()=>[0,1,7,2,3].map(flags=>({spline:{type:'render'},flags})).concat({flags:7});
    let calls=0;
    const empty=rows(),live=rows();
    core.transferCameras(empty,()=>{calls++;return null;});
    core.transferCameras(live,()=>{calls++;return {};});
    core.transferCameras([{flags:7}],()=>{throw Error('consulted current camera for ordinary objects');});
    assert.equal(calls,2);
    assert.deepEqual(empty.map(o=>o.flags),[0,1,7,0,1,7]);
    assert.deepEqual(live.map(o=>o.flags),[0,1,5,0,1,7]);
    const ids=new Map([['abc','def'],['é','other']]);
    for(const [path,want] of [['tag:abc:pose:abc','tag:def:pose:abc'],['pose:é','pose:other'],
      ['mat:abc','mat:def'],['param:abc','param:abc'],['position','position'],['tag::abc','tag::abc'],
      ['opaque:tag:abc','opaque:tag:abc'],['tag:missing:abc','tag:missing:abc']])
      assert.equal(core.channelPath(path,ids),want);
    assert.equal(core.channelPath('tag:abc:jaw',ids,new Map([['abc','fresh']])),'tag:fresh:jaw');
    const ref=api.exports.frame_wasm_channel_reference_v1;
    assert.equal(ref(0,1),0);
    assert.equal(ref(api.memory.buffer.byteLength-1,4),0);
  });
  await check('Group property batches preserve explicit names, live flags and optional authored frames',async()=>{
    const core=await loadActualBrowserFrameWasmCore();
    const matrix=x=>new Float64Array([1,0,0,2**-42,1,0,0,0,1,x,0,0]);
    const birth=[{}, {name:''},{name:'\ufeffGroup \u{1f642}',creationFrame:matrix(42.25)}];
    const targets=[{type:'target'},{type:'target',name:''},{type:'target',name:'Goal'}];
    assert.ok(core.ownerPayload(targets,0));
    assert.deepEqual(targets.map(row=>[row.name,row.enabled,row.visible]),[
      ['Target',true,true],['',true,true],['Goal',true,true]]);
    assert.equal(core.ownerPayload([{type:'target',creationFrame:matrix(42.25)}],0),null);
    assert.equal(core.ownerPayload(targets,1),null);
    assert.ok(core.ownerPayload(birth,0));
    assert.deepEqual(birth.map(row=>[row.name,row.enabled,row.visible]),[
      ['Group',true,true],['',true,true],['\ufeffGroup \u{1f642}',true,true]]);
    birth[0].creationPivot=matrix(-13.5);
    birth[1].visible=false;
    birth[2].enabled=false;
    const data=core.ownerPayload(birth,1);
    const out=[{},{},{}];
    assert.ok(core.ownerPayload(out,2,data));
    const values=rows=>rows.map(r=>[r.name,r.visible,r.enabled,
      r.creationFrame&&Array.from(r.creationFrame),r.creationPivot&&Array.from(r.creationPivot)]);
    assert.deepEqual(values(out),values(birth));
    assert.equal(core.ownerPayload([{},{},{}],2,data.subarray(0,data.length-8)),null);
    assert.equal(core.ownerPayload([{name:'bad',creationFrame:matrix(Infinity)}],1),null);
  });

  await check('Group and promotion local frames round-trip through the shared pose span', async () => {
    const core=await loadActualBrowserFrameWasmCore();
    const a={id:'A',parent:'P',x:.25},b={id:'B',parent:'P',x:42.25},p={id:'P',parent:null,x:2**54};
    const rows=[b,a,p];
    for(const row of rows)row.type='group';
    const lookup=(id,field)=>field==='slot'?rows.findIndex(r=>r.id===id):rows.find(r=>r.id===id);
    const matrix=(x,scale=1)=>[scale,0,0,0,1,0,0,0,1,x,0,0];
    const read=r=>({basis:r.basis??0,local:matrix(r.x,r.scale)});
    const edit=(op,ids)=>core.editHierarchy(op,ids,lookup,id=>rows.filter(n=>n.parent===id),read);
    const group=edit(2,['A','B']);
    assert.deepEqual(group.map(w=>[w.node?.id??null,...w.local]),[
      [null,...matrix(42.25)],['B',...matrix(0)],['A',...matrix(-42)]
    ]);
    b.scale=0;
    assert.equal(edit(2,['A','B']),null);
    b.scale=.5;
    b.x=Number.MAX_VALUE;
    assert.equal(edit(2,['B']),null);
    b.scale=1;
    b.x=42.25;
    assert.equal(core.editHierarchy(2,['A','B'],lookup,null,r=>({
      basis:r===b?2:0,local:matrix(r.x)
    })),null,'Missing authored frame of a resolved anchor');
    p.x=15;
    const resolved=core.editHierarchy(2,['A','B'],lookup,null,(r,anchor)=>({
      basis:r===b?2:0,local:matrix(r===b?22:r.x),authored:anchor?matrix(5):null
    }));
    assert.deepEqual(resolved.map(w=>w.local[9]),[5,2,-4.75]);
    p.x=2**54;
    a.parent='B';
    a.x=-42;
    const adopt=(dest,cut=false)=>core.editHierarchy(4,['B','A'],lookup,null,read,dest,cut);
    const adopted=adopt(p);
    assert.deepEqual(adopted.map(w=>w.node?.id),[undefined,'A','B']);
    assert.deepEqual(adopted.map(w=>w.local[9]),[0,.25,42.25],'Both explicit inputs keep their own offsets below a distant parent');
    assert.equal(adopt(a),null,'A generator cannot be placed under an input');
    p.x=32;
    assert.deepEqual(adopt(p,true).map(w=>w.local[9]),[0,32.25,74.25],'Cloner cuts inheritance for all inputs');
    p.x=2**54;
    const promote=edit(1,['B']);
    assert.equal(promote[1].node,a);
    assert.equal(promote[1].parent,p);
    assert.deepEqual([...promote[1].local],matrix(.25));
    a.x=Infinity;
    assert.equal(edit(1,['B']),null);
    a.x=2;
    b.scale=Number.MAX_VALUE;
    assert.equal(edit(1,['B']),null);
    b.scale=1;
    a.basis=4;
    assert.equal(edit(1,['B']),null);
    const apply=api.exports.frame_wasm_place_hierarchy_v1,end=api.memory.buffer.byteLength;
    for(const [ptr,n,writes] of [[0,2,2],[end-392,2,2],[end-440,0,1],[end-440,2,0],
      [end-440,2,4],[end-440,0xffffffff,2],[end-439,2,2],[end-8,0x40000000,2]])
      assert.equal(apply(ptr,n,writes),0);
  });

  await check('Portable ungroup selection and caller-owned WASM bounds', async () => {
    const core = await loadActualBrowserFrameWasmCore();
    const rows = [
      {id:'leaf',parent:'outer',type:'group'}, {id:'first',parent:null,type:'group'},
      {id:'outer',parent:null,type:'group'}, {id:'other',parent:'outer',type:'cube'}
    ];
    const lookup = (id,field) => field==='slot' ? rows.findIndex(r=>r.id===id) : rows.find(r=>r.id===id);
    const plan=(op,ids)=>core.editHierarchy(op,ids,lookup,id=>rows.filter(n=>n.parent===id));
    const [leaf,first,outer,other]=rows;
    const ungroup=ids=>plan(1,ids);
    assert.deepEqual(ungroup(['leaf','outer','first','outer']),[
      {node:first,parent:null,anchor:first},{node:outer,parent:null,anchor:outer},
      {node:leaf,parent:null,anchor:outer},{node:other,parent:null,anchor:outer}
    ]);
    assert.deepEqual(ungroup(['leaf','first']).map(w=>w.node),[first,leaf]);
    assert.deepEqual(plan(2,['other','first','other']),[
      {node:undefined,parent:null,anchor:first},{node:first,parent:undefined,anchor:null},
      {node:other,parent:undefined,anchor:null}
    ]);
    assert.deepEqual(plan(3,['leaf']),[{node:undefined,parent:leaf,anchor:null}]);
    assert.deepEqual(plan(3,[]),[{node:undefined,parent:null,anchor:null}]);
    assert.equal(plan(3,['first','leaf']),null);
    for(const ids of [[],['outer','other'],['first','missing']])assert.equal(ungroup(ids),null);
    const move=(ids,target,zone)=>core.moveRows(rows,ids,target,zone,lookup);
    assert.deepEqual(move(['leaf','outer'],first,'child'),{
      order:[first,leaf,outer,other],roots:[{node:outer,parent:'first'}],primary:outer,moving:[leaf,outer,other]
    });
    assert.deepEqual(move(['outer'],first,'before').order,[leaf,outer,other,first]);
    assert.deepEqual(move(['leaf'],null,'end'),{
      order:[first,outer,other,leaf],roots:[{node:leaf,parent:null}],primary:leaf,moving:[leaf]
    });
    assert.equal(move(['first','first','leaf'],outer,'after').primary,first);
    assert.equal(move(['leaf','first'],outer,'after').primary,leaf);
    assert.equal(move(['leaf','missing'],outer,'after'),null);
    assert.equal(move(['first'],outer,'before'),null);
    assert.equal(move(['outer'],other,'after'),null);
    assert.equal(move(['missing'],first,'child'),null);
    assert.equal(move(['leaf'],first,'unknown'),null);
    const mkHash = n => n.toString(16).padStart(32, '0');
    const hLeaf = mkHash(1), hFirst = mkHash(2), hOuter = mkHash(3), hOther = mkHash(4);
    const poses = [
      { hash: hLeaf, parent: hOuter, flags: 3 },
      { hash: hFirst, parent: null, flags: 3 },
      { hash: hOuter, parent: null, flags: 3 },
      { hash: hOther, parent: hOuter, flags: 3 },
    ];
    // U4j: clipboardCapture, planCopy (duplicate & drop), planPaste
    const emptyCap = core.clipboardCapture(poses, []);
    assert.equal(emptyCap.status, 1);
    const cap = core.clipboardCapture(poses, [hLeaf, hOuter]);
    assert.equal(cap.status, 0);
    assert.deepEqual(cap.roots, [2]);
    assert.deepEqual(cap.authoredOrder, [0, 2, 3]);
    assert.equal(cap.installOrder[0], 2);
    assert.equal(cap.isRootMask[0], 1);

    const dup1 = core.planCopy('duplicate', poses, [hLeaf, hOuter, hFirst, hFirst]);
    assert.equal(dup1.status, 0);
    assert.equal(dup1.cut, 0);
    assert.deepEqual(dup1.selectedMemberIdx.map(mi => poses[dup1.members[mi].sourceSlot].hash), [hOuter, hFirst]);
    assert.deepEqual(dup1.authoredMembers.map(mi => poses[dup1.members[mi].sourceSlot].hash), [hLeaf, hFirst, hOuter, hOther]);
    const dup2 = core.planCopy('duplicate', poses, [hOther, hLeaf]);
    assert.equal(dup2.status, 0);
    assert.deepEqual(dup2.selectedMemberIdx.map(mi => poses[dup2.members[mi].sourceSlot].hash), [hOther, hLeaf]);
    assert.deepEqual(dup2.authoredMembers.map(mi => poses[dup2.members[mi].sourceSlot].hash), [hLeaf, hOther]);
    assert.equal(core.planCopy('duplicate', poses, [mkHash(99)]).status, 2);
    assert.equal(core.planCopy('duplicate', poses, []).status, 2);
    {
      const mixed=['00aF','F9bA','eD0A','0bCa'].map(x=>x.repeat(8));
      const objects=poses.map((o,i)=>({...o,hash:mixed[i],parent:o.parent&&mixed[2]}));
      const chosen=new Set([mixed[0],mixed[2],mixed[1]]);
      const freshGuids=['D1','c2','E3','a4'].map(x=>x.repeat(16));
      objects[0].spline={type:'instance',params:{object:mixed[3]}};
      objects[2].authoring={tags:[{kind:'physics',colliders:['0x'.repeat(16),mixed[1]]}]};
      const local=new Float64Array([1,0,0,0,1,0,0,0,1,0.125,-22,3.5]);
      const dup=core.planCopy('duplicate',objects,chosen,null,{freshGuids,resolveWorld:()=>({local,resolvedWorld:true})});
      assert.equal(dup.status,0);
      assert.deepEqual(dup.authoredMembers.map(i=>dup.members[i].sourceGuid),mixed.map(s=>s.toLowerCase()));
      assert.deepEqual(dup.selectedMemberIdx.map(i=>dup.members[i].sourceSlot),[2,1]);
      assert.deepEqual(dup.resolvedRefs.map(r=>r.refIndex),[0,1]);
      assert.deepEqual(dup.members.map(m=>m.destGuid).sort(),freshGuids.map(s=>s.toLowerCase()).sort());
      const paste=core.planPaste([],[],objects,{freshGuids});
      assert.equal(paste.status,0);
      assert.deepEqual(paste.authoredMembers.map(i=>paste.members[i].sourceSlot),[0,1,2,3]);
      assert.deepEqual(paste.resolvedRefs.map(r=>r.refIndex),[0,1]);
      assert.deepEqual(core.clipboardCapture(objects,[mixed[0],mixed[2]]),cap);
    }
    assert.equal(core.planCopy('duplicate', poses.map(p => ({ ...p, parent: p.hash })), [hFirst]).status, 2);

    for (const [mode, cut, parent] of [['before', 1, null], ['child', 2, hFirst], ['after', 2, null]]) {
      const dr = core.planCopy('drop', poses, [hLeaf, hOuter, hOuter], { target: hFirst, mode });
      assert.equal(dr.status, 0);
      assert.equal(dr.cut, cut);
      assert.equal(dr.selectedMemberIdx.length, 1);
      assert.equal(dr.members[dr.selectedMemberIdx[0]].sourceSlot, 2);
      assert.equal(dr.members[dr.selectedMemberIdx[0]].destParent, parent);
      assert.deepEqual(dr.authoredMembers.map(mi => dr.members[mi].sourceSlot), [0, 2, 3]);
    }
    const dropEnd = core.planCopy('drop', poses, [hOuter, hFirst], { target: null, mode: 'end' });
    assert.equal(dropEnd.status, 0);
    assert.equal(dropEnd.cut, 0);
    assert.equal(dropEnd.members[dropEnd.primaryMemberIdx].sourceSlot, 1);
    assert.equal(core.planCopy('drop', poses, [hOuter], { target: hLeaf, mode: 'child' }).status, 3);
    assert.equal(core.planCopy('drop', poses, [hOuter, mkHash(99)], { target: hFirst, mode: 'before' }).status, 2);

    // U4j cycle rejection on BrowserDrop & Unite paste + NOT_FOUND on missing external Instance
    const hUnite = mkHash(50), hInst = mkHash(51), hMiss = mkHash(52);
    const destWithUnite = [
      { hash: hUnite, parent: null, flags: 3, spline: { type: 'unite', params: {} }, matrix: [1,0,0,0,1,0,0,0,1,100,0,0] },
      { hash: hFirst, parent: null, flags: 3, matrix: [1,0,0,0,1,0,0,0,1,0,0,0] },
    ];
    const clipMissInst = [{ hash: hInst, parent: null, flags: 3, spline: { type: 'instance', params: { object: hMiss } }, matrix: [1,0,0,0,1,0,0,0,1,125,0,0] }];
    assert.equal(core.planPaste(destWithUnite, [hUnite], []).status, 1);
    assert.equal(core.planPaste(destWithUnite, [hUnite], []).unitePasteParent, 0);
    assert.equal(core.planPaste(destWithUnite, [hUnite], clipMissInst).status, 5);
    const clipCube = [{ hash: hInst, parent: null, flags: 3, matrix: [1,0,0,0,1,0,0,0,1,125,0,0] }];
    const pUnite = core.planPaste(destWithUnite, [hUnite], clipCube, { uniteParentWorldMm: [1,0,0,0,1,0,0,0,1,100,0,0] });
    assert.equal(pUnite.status, 0);
    assert.equal(pUnite.unitePasteParent, 0);
    assert.equal(pUnite.members[0].destParent, hUnite);
    assert.equal(pUnite.members[0].overrideLocal, true);
    assert.ok(Math.abs(pUnite.members[0].destLocal[9] - 25) < 1e-9);
    const pSing = core.planPaste(destWithUnite, [hUnite], clipCube, { uniteParentWorldMm: [0,0,0,0,0,0,0,0,0,10,0,0] });
    assert.equal(pSing.status, 0);
    assert.equal(pSing.uniteParentFellBack, true);
    assert.equal(pSing.members[0].destParent, null);
    assert.deepEqual(core.orderSelection(rows,[other,first,other,leaf],lookup),{objects:[leaf,first,other],primary:other});
    assert.deepEqual(core.orderSelection(rows,[],lookup),{objects:[],primary:null});
    assert.deepEqual(core.orderSelection(rows,[first],lookup),{objects:[first],primary:first});
    assert.deepEqual(core.orderSelection(rows,[first,first],lookup,true),{objects:[],primary:null});
    assert.deepEqual(core.orderSelection(rows,[other,leaf,first],lookup,true),{objects:[leaf,first,other],primary:other});
    assert.deepEqual(core.orderSelection(rows,[first,other,first,leaf],lookup,true),{objects:[leaf,other],primary:leaf});
    {
      const closed=rows.map(r=>({...r,folded:r===outer,browserHidden:r===other}));
      assert.deepEqual(core.browserRows(closed,lookup,null).rows.map(r=>r.n.id),['first','outer']);
      assert.deepEqual(core.browserRows(closed,lookup,null,true),['first','outer','leaf','other']);
      const w=core.browserRows(rows,lookup,null),base=new Set(['leaf']);
      const click=(target,anchor,event)=>core.browserClick(rows,w,target,base,anchor,lookup,event);
      assert.deepEqual(click(first,'leaf',{shiftKey:true}),{objects:[leaf,first,outer],primary:first,setAnchor:false});
      assert.deepEqual(click(other,'missing',{shiftKey:true}),{objects:[leaf,other],primary:other,setAnchor:false});
      assert.deepEqual(click(leaf,'outer',{shiftKey:true,ctrlKey:true}),{objects:[],primary:null,setAnchor:false});
      assert.deepEqual(click(first,'leaf',{metaKey:true}),{objects:[leaf,first],primary:first,setAnchor:true});
      assert.equal(core.browserNavigation(1,null,4,false,false).row,0);
      assert.equal(core.browserNavigation(5,1,4,true,true).action,'fold');
      assert.deepEqual(core.browserNavigation(5,1,4,true,false),{action:'child',row:2});
      assert.equal(core.browserNavigation(4,2,4,false,false).action,'parent');
      assert.equal(core.browserDropZone(7.99,34,false),'before');
      assert.equal(core.browserDropZone(8,34,false),'child');
      assert.equal(core.browserDropZone(24,34,false),'after');
      assert.equal(core.browserDropZone(24,34,true),'child');
      const edge=(exit,px,py,x,y,t,top=25,max=5000)=>core.browserScroll(exit,px,py,x,y,100,100,t,top,max);
      const side=edge(0,5,40,-50,120,0.5),held=edge(side.exit,-50,120,80,120,0.5);
      assert.deepEqual(side,{position:25,exit:1,active:false});
      assert.deepEqual(held,side);
      assert.deepEqual(edge(held.exit,80,120,80,95,0.5),{position:139,exit:0,active:true});
      const bottom=edge(0,50,90,120,300,0.5);
      assert.deepEqual(bottom,{position:1369,exit:2,active:true});
      assert.deepEqual(edge(bottom.exit,120,300,120,300,1,bottom.position,2000),{position:2000,exit:2,active:false});
      const half=edge(0,50,90,120,300,0.25);
      assert.deepEqual(edge(half.exit,120,300,120,300,0.25,half.position),bottom);
      const mounted=new Map();
      for(let i=0;i<w.rows.length;i++){
        w.rows[i].n={id:w.rows[i].n.id,tags:Array(3)};
        mounted.set(i,{layout:{tagWidth:34,tagPan:-17}});
      }
      Object.assign(w,{mounted,start:0,end:w.rows.length});
      const box=(x,y,px,py,shift,ctrl)=>core.browserMarquee(w,x,y,px,py,200,34,0,shift,ctrl,(id,i)=>id+':'+i);
      assert.deepEqual(box(133,1,169,16,false,true),{tags:true,hits:['first:1','first:2'],operation:'add'});
      assert.deepEqual(box(175,1,1,32,false,true),{tags:false,hits:['first','outer'],operation:'toggle'});
      assert.deepEqual(box(1,20,110,30,true,false),{tags:false,hits:['outer'],operation:'add'});
      assert.deepEqual(box(20,-22,25,-1,false,false),{tags:false,hits:[],operation:'replace'});
      assert.equal(api.exports.frame_wasm_browser_marquee_v1(1,1,20,5,200,34,0,0,0,0,1)>>>0,0xffffffff);
    }
    const frame=(slot,x)=>({slot,local:[1,0,0,0,1,0,0,0,1,x,0,0]});
    const far=frame(3,2**54),a=frame(0,0.25),b=frame(1,42.25);
    const identity=frame(0,0).local,pivot=[0,0,0];
    const set=(x,parent=identity)=>core.position(far.local,parent,pivot,0,x,false);
    const placed=set(42.25);
    assert.deepEqual([...placed.local],b.local);
    assert.deepEqual([...placed.edit],[2**54,0,0,42.25,0,0]);
    assert.deepEqual([...core.replayPosition(placed.local,placed.edit,true)],far.local);
    assert.deepEqual([...core.replayPosition(far.local,placed.edit,false)],b.local);
    assert.deepEqual(set(2**54),{changed:false});
    assert.deepEqual([...core.position(a.local,far.local,pivot,0,42.25,true).local],b.local);
    assert.throws(()=>set(Infinity),/Invalid position/);
    assert.throws(()=>set(2,identity.map(()=>0)),/Invalid position/);
    assert.throws(()=>core.replayPosition(identity,[],true),/Invalid position/);
    assert.deepEqual(core.changeParent([a,far],[b,far]),{
      changed:true,before:3,after:1,local:new Float64Array(frame(0,-42).local)
    });
    assert.deepEqual(core.changeParent([a,far],[far]),{changed:false});
    assert.equal(core.changeParent([a],[b,a]),null);
    assert.equal(core.changeParent([a],[frame(2,NaN)]),null);
    rows[2].parent='leaf';
    assert.equal(move(['first'],null,'end'),null);
    assert.equal(ungroup(['first','leaf']),null);
    const edit=api.exports.frame_wasm_edit_hierarchy_v1, end=api.memory.buffer.byteLength;
    for(const [ptr,n] of [[0,1],[end-1,1],[end-44,1],[end-48,0xffffffff],[end-49,1],[end-8,0]])
      assert.equal(edit(1,ptr,n),0);
    const drop=api.exports.frame_wasm_move_rows_v1;
    // Compare the sparse writes with a small independent list splice.
    // Cover every moving subset and every choice of anchor for five rows.
    const none=0xffffffff,live=[0,1,2,3,4];
    for(let mask=1;mask<32;mask++){
      const moving=live.filter(i=>mask>>i&1).reverse();
      const fixed=live.filter(i=>!(mask>>i&1)),anchors=[...fixed,none];
      for(let sample=0;sample<anchors.length**moving.length;sample++){
        let choice=sample;
        const links=moving.flatMap(source=>{
          const target=anchors[choice%anchors.length];
          choice=Math.floor(choice/anchors.length);
          return [source,target];
        });
        const plan=core.writeRowOrder(new Uint32Array(links),live.length);
        const expected=[...fixed];
        for(let i=0;i<links.length;i+=2){
          const at=links[i+1]===none?expected.length:expected.indexOf(links[i+1]);
          expected.splice(at,0,links[i]);
        }
        const actual=[...fixed];
        for(let i=0;i<plan.writes.length;i+=3)actual.splice(plan.writes[i+1],0,plan.writes[i]);
        assert.deepEqual(actual,expected);
        assert.deepEqual([...plan.prior],moving.slice().reverse().flatMap(i=>[i,fixed.find(j=>j>i)??none]));
      }
    }
    for(const invalid of [[],[1],[0,1,0,2],[0,0],[1,2,2,none],[5,none],[0,5]])
      assert.equal(core.writeRowOrder(new Uint32Array(invalid),live.length),null);
    const restoreOrder=api.exports.frame_wasm_write_row_order_v1;
    for(const [p,n,c] of [[0,1,1],[end-20,0,1],[end-21,1,1],[end-16,1,1],[end-20,2,1],
      [end-20,0xffffffff,0xffffffff],[end-20,1,0xffffffff],[end-20,0x10000000,0x10000000]])
      assert.equal(restoreOrder(p,n,c),0);
    for(const [ptr,n] of [[0,1],[end-12,0],[end-13,1],[end-8,1],[end-12,0xffffffff]]){
      assert.equal(drop(ptr,n,0,0),0);
    }
    for(const fn of [api.exports.frame_wasm_clipboard_capture_v1, api.exports.frame_wasm_copy_plan_v1, api.exports.frame_wasm_paste_plan_v1,
      api.exports.frame_wasm_plan_convert_v1, api.exports.frame_wasm_plan_connect_v1, api.exports.frame_wasm_bake_local_origin_v1]){
      assert.equal(fn(0, 16) >>> 0, 0);
      assert.equal(fn(end - 8, 16) >>> 0, 0);
      assert.equal(fn(end - 16, 4) >>> 0, 0);
    }
    const place=api.exports.frame_wasm_position_v1,replay=api.exports.frame_wasm_replay_position_v1;
    const mixed=[1e200,0,0,0,0,1,0,0,0,0,-1e-200,0,0,0,0,1];
    const inverse=core.inverseAffine(mixed);
    assert.equal(inverse[0],1e-200);
    assert.equal(inverse[10],-1e200);
    mixed[14]=1e200;
    assert.equal(core.inverseAffine(mixed,true),false);
    assert.throws(()=>core.inverseAffine(mixed),/Singular transformation/);
    mixed[14]=mixed[10]=0;
    assert.equal(core.inverseAffine(mixed,true),false);
    assert.equal(inverse[10],-1e200);
    for(const ptr of [0,end-265,end-256,0xfffffff8])assert.equal(place(ptr,0,42.25,0),0);
    for(const ptr of [0,end-145,end-136,0xfffffff8])assert.equal(replay(ptr,1),0);
    assert.equal(place(end-264,7,1,0),0);
    assert.equal(place(end-264,0,1,2),0);
    assert.equal(replay(end-144,2),0);
    // Omitting a source leaves it alone. An explicit clear never clears its peer.
    for(const patch of [{},{object:''},{file:''},{object:'',file:''}])
      assert.deepEqual({...core.instanceSource({...patch})},patch);
    for(const patch of [{object:'owner'},{object:'owner',file:''}])
      assert.deepEqual({...core.instanceSource(patch)},{object:'owner',file:''});
    for(const patch of [{file:'part.hash'},{object:'',file:'part.hash'}])
      assert.deepEqual({...core.instanceSource(patch)},{object:'',file:'part.hash'});
    assert.throws(()=>core.instanceSource({object:'owner',file:'part.hash'}),/Object or File/);
    for(const bad of [-2,2,0x7fffffff]){
      assert.equal(api.exports.frame_wasm_instance_source_v1(bad,-1),4);
      assert.equal(api.exports.frame_wasm_instance_source_v1(0,bad),4);
    }
    for(const ptr of [0,end-129,end-120,0xfffffff8])assert.equal(api.exports.frame_wasm_instance_local_v1(ptr),0);
    const sourcePivot=[-2,0,0,0, 1,2,0,0, 0,0,4,0, 14,-4,12,1];
    assert.deepEqual(Array.from(core.instanceLocal(sourcePivot),v=>v||0),[-.5,0,0,.25,.5,0,0,0,.25,8,2,-3]);
    for(const [word,value] of [[0,0],[1,NaN],[3,1],[12,Infinity],[15,0]])
      assert.throws(()=>core.instanceLocal(sourcePivot.with(word,value)),/pivot/);
    const rescale=api.exports.frame_wasm_plan_rescale_v1;
    for(const [p,n,f] of [[0,1,10],[end-129,1,10],[end-124,1,10],[end-128,0,10],[end-128,0xffffffff,10],
      [end-128,1,0],[end-128,1,-10],[end-128,1,1],[end-128,1,NaN],[end-128,1,Infinity]])
      assert.equal(rescale(p,n,f),0);
    {
      const rp=api.exports.frame_wasm_alloc(384);
      try{
        const ru=new Uint32Array(api.memory.buffer,rp,96),rf=new Float64Array(api.memory.buffer,rp,48);
        const setRow=(i,txP,sel,tx,pv)=>{
          ru[i*32]=txP>>>0;ru[i*32+1]=sel?1:0;
          rf.set([1,0,0,0,1,0,0,0,1,tx,0,0],i*16+1);
          rf[i*16+13]=pv;rf[i*16+14]=0;rf[i*16+15]=0;
        };
        // Cycle detection (0 <-> 1)
        setRow(0,1,true,0,0);setRow(1,0,false,0,0);
        assert.equal(rescale(rp,2,10),0);
        // Invalid flag bit
        setRow(0,0xffffffff,false,0,0);ru[1]=2;
        assert.equal(rescale(rp,1,10),0);
        // R07 analog: G(0) selected, D(1) independent (txParent=none, Cloner stopped) selected, pivot 10mm
        setRow(0,0xffffffff,true,0,0);
        setRow(1,0xffffffff,true,50,10);
        assert.equal(rescale(rp,2,10),2);
        assert.equal(ru[1]&256,256);assert.equal(ru[33]&256,256);
        assert.equal(rf[1+0],10);assert.equal(rf[17+0],10);
        assert.equal(rf[17+9],-40);
        // R15a descendant overflow: P(0) scale 1e155 selected, K(1) child of P scale 1e153
        setRow(0,0xffffffff,true,0,0);rf[1]=1e155;rf[5]=1e155;rf[9]=1e155;
        setRow(1,0,false,0,0);rf[17]=1e153;rf[21]=1e153;rf[25]=1e153;
        assert.equal(rescale(rp,2,10),0);
        assert.equal(rf[1],1e155);
      }finally{api.exports.frame_wasm_free(rp);}
    }
    // Portable numeric scrub ABI matrix (48B align 8 state, args by value)
    {
      const step=api.exports.frame_wasm_numeric_step_v1, edit=api.exports.frame_wasm_numeric_edit_v1;
      assert.equal(step(1000,1,0,1e-6,0,0,0,1,1),100);
      assert.equal(step(1000,1,0,1e-6,0,0,1,0,0),1);
      assert.equal(step(1000,1,0,1e-6,0,1,1,0,1),1);
      assert.equal(step(1000,10,.5,1e-6,1,4,1,1,1),.5);
      assert.equal(edit(-1.5,1,-Infinity,Infinity,0,1,0),-1);
      assert.equal(edit(10.6,1,0,10.5,0,1,1),10);
      assert.ok(Number.isNaN(step(1,0,1,0,0,4,0,0,0))&&Number.isNaN(edit(1,1,5,1,0,0,0)));
      const scrub=api.exports.frame_wasm_numeric_scrub_step_v2;
      assert.equal(typeof scrub,'function');
      assert.equal(scrub(0,6,0,1,-Infinity,Infinity,0,1e-6,0,0),-1);
      assert.equal(scrub(end-40,6,0,1,-Infinity,Infinity,0,1e-6,0,0),-1); // partial packet
      assert.equal(scrub(end-44,6,0,1,-Infinity,Infinity,0,1e-6,0,0),-1); // unaligned (8-byte alignment required)
      const sp=api.exports.frame_wasm_alloc(48);
      assert.ok(sp);
      try{
        const sf=new Float64Array(api.memory.buffer,sp,6);
        const setState=(opts={})=>{
          sf[0]=opts.value??0;sf[1]=opts.accum??0;sf[2]=opts.crossing??1;
          sf[3]=opts.origin??0;sf[4]=opts.originStep??1;sf[5]=opts.travel??0;
        };
        const runScrub=(opts={})=>scrub(
          sp,opts.dx??0,opts.dy??0,opts.unit??1,opts.minVal??-Infinity,opts.maxVal??Infinity,
          opts.stepFixed??0,opts.minStep??1e-6,opts.prec??0,opts.flags??0);
        // Invalid unit / NaN / min>max reject without mutating state
        setState({value:7,accum:2,crossing:0.5});
        assert.equal(runScrub({unit:0,dx:6}),-1);assert.deepEqual([...sf.slice(0,3)],[7,2,0.5]);
        assert.equal(runScrub({minVal:5,maxVal:1,dx:6}),-1);assert.deepEqual([...sf.slice(0,3)],[7,2,0.5]);
        assert.equal(runScrub({dx:NaN}),-1);assert.deepEqual([...sf.slice(0,3)],[7,2,0.5]);
        // Zero displacement returns 0 without mutating state
        setState({value:1.234567891234567,accum:0,crossing:0.1});
        assert.equal(runScrub({dx:0,dy:0}),0);assert.equal(sf[0],1.234567891234567);
        // Sub-6-DIP accumulation returns 0 without stepping
        setState({value:1,crossing:0.1});
        assert.equal(runScrub({dx:4}),0);assert.equal(sf[0],1);assert.equal(sf[1],4);
        // 0.1 + 0.1 + 0.1 === 0.3 exact without precision12
        setState({value:0,crossing:0.1});
        assert.equal(runScrub({dx:18,stepFixed:0.1,flags:4}),1);assert.equal(sf[0],0.3);
        // Exact 2275800000000 + 17, one move vs 102 x 1px, and reversal
        setState({value:2275800000000,crossing:1});
        assert.equal(runScrub({dx:102,stepFixed:1,flags:4}),1);assert.equal(sf[0],2275800000017);assert.equal(sf[1],0);
        setState({value:2275800000000,crossing:1});
        for(let i=0;i<102;i++)assert.ok(runScrub({dx:1,stepFixed:1,flags:4})>=0);
        assert.equal(sf[0],2275800000017);assert.equal(sf[1],0);
        assert.equal(runScrub({dx:-12,stepFixed:1,flags:4}),1);assert.equal(sf[0],2275800000015);
        // +1e9 px fixed 0.1 -> 16666666.6 remainder 4 (no notch cap)
        setState({value:0,crossing:0.1});
        assert.equal(runScrub({dx:1e9,stepFixed:0.1,flags:4}),1);assert.equal(sf[0],16666666.6);assert.equal(sf[1],4);
        // Zero-crossing retains crossing step
        setState({value:0,crossing:0.05});
        assert.equal(runScrub({dx:6}),1);assert.equal(sf[0],0.05);
        // Overflow stops cleanly without clamping to minVal (-1.797e308)
        setState({value:1e308,crossing:1e308});
        assert.equal(runScrub({minVal:-1e308,maxVal:1e308,dx:6,stepFixed:1e308,flags:4}),1);assert.equal(sf[0],1e308);
        // Precision floor near 1e-5
        setState({value:1e-5,crossing:1e-4});
        assert.equal(runScrub({dx:6,prec:4,flags:8}),1);assert.equal(sf[0],0.0001);
        // C3-DELTA 6c: crossing <= 0 rejected; post-round clamp; Sterbenz 0.49999999999999994
        setState({value:1,crossing:0});assert.equal(runScrub({dx:6}),-1);
        setState({value:1,crossing:-1});assert.equal(runScrub({dx:6}),-1);
        setState({value:1e-5,crossing:1e-4});
        assert.equal(runScrub({minVal:1e-6,maxVal:1e7,dx:-6,prec:4,flags:8}),1);assert.equal(sf[0],1e-6);
        setState({value:10,crossing:1});
        assert.equal(runScrub({minVal:1,maxVal:10.5,dx:6,stepFixed:1,flags:5}),1);assert.equal(sf[0],10);
        setState({value:0.49999999999999994,crossing:1});
        assert.equal(runScrub({dx:6,stepFixed:0,flags:5}),1);assert.equal(sf[0],0);
      }finally{api.exports.frame_wasm_free(sp);}
    }
    const change=api.exports.frame_wasm_change_parent_v1,order=api.exports.frame_wasm_order_selection_v1;
    for(const [ptr,m,n] of [[0,1,0],[end-208,0,1],[end-209,1,0],[end-200,1,0],
      [end-208,1,1],[end-208,0xffffffff,2],[end-208,1,0xffffffff]])
      assert.equal(change(ptr,m,n),0);
    const write=api.exports.frame_wasm_write_parents_v1;
    for(const [ptr,n,d] of [[0,1,0],[end-352,0,0],[end-353,1,0],[end-344,1,1],
      [end-352,0xffffffff,1],[end-352,1,2]])assert.equal(write(ptr,n,d),0);
    const ptr=api.exports.frame_wasm_alloc(704);
    try{
      const ids=new Uint8Array(api.memory.buffer,ptr,704),coords=new Float64Array(api.memory.buffer,ptr,88);
      {
        const bind=api.exports.frame_wasm_write_instance_v1;
        for(const [p,dir] of [[0,0],[ptr+1,0],[end-56,0],[ptr,2]])assert.equal(bind(p,dir),0);
        for(const [before,after] of [[2,3],[0,3],[2,0],[2,2],[0,0],[1,3],[2,1]]){
          ids.fill(0);ids[0]=1;ids[16]=before;ids[32]=after;ids[48]=before;ids[64]=71;
          const original=ids.slice(),ok=before!==after&&before!==1&&after!==1;
          assert.equal(bind(ptr,0),+ok);
          assert.equal(ids[48],ok?after:before);
          const changed=ids.slice();
          assert.equal(bind(ptr,0),0,'Do not overwrite a mismatched live binding');
          assert.deepEqual(ids,changed);
          assert.equal(bind(ptr,1),+ok);
          assert.deepEqual(ids,original,'Exchange preserves edit bytes and guard');
          ids[0]=0;assert.equal(bind(ptr,0),0);
        }
      }
      {
        const payload=api.exports.frame_wasm_write_owner_payload_v1;
        for(const [p,size,n,mode] of [[0,8,1,0],[ptr+1,8,1,0],[ptr,0,1,0],[ptr,8,0,1],
          [end-8,16,1,0],[ptr,9,1,0],[ptr,8,0xffffffff,0],[ptr,8,1,3]])
          assert.equal(payload(p,size,n,mode),0);
        const head=new Uint32Array(ids.buffer,ptr,176);
        ids.fill(0);head[0]=16;
        assert.equal(payload(ptr,8,1,0),0,'No room for the default name');
        assert.equal(payload(ptr,16,1,0),1);
        assert.deepEqual([...head.slice(0,2)],[3,5]);
        assert.equal(new TextDecoder().decode(ids.slice(8,13)),'Group');
        ids.fill(0);
        assert.equal(payload(ptr,8,1,0),1);
        assert.deepEqual([...head.slice(0,2)],[3,0],'Explicit empty name');
        ids.fill(0);head[0]=48;
        assert.equal(payload(ptr,16,1,0),1);
        assert.deepEqual([...head.slice(0,2)],[3,6]);
        assert.equal(new TextDecoder().decode(ids.slice(8,14)),'Target');
        for(const [flags,size,mode] of [[64,8,0],[32,8,1],[32,8,2],[36,104,0],[16,16,2],[8,104,0],[4,96,1]]){
          ids.fill(0);head[0]=flags;
          assert.equal(payload(ptr,size,1,mode),0);
      }
        ids.fill(0);head[1]=0xffffffff;
        assert.equal(payload(ptr,8,1,1),0);
        ids.fill(0);head[0]=13;head[1]=4;
        coords[4]=2**-42;coords[10]=42.25;coords[23]=-13.5;
        ids.set([240,159,153,130],200);
        head[52]=2;
        const expected=ids.slice(0,216);
        assert.equal(payload(ptr,216,2,1),1);
        assert.equal(payload(ptr,216,2,2),1);
        assert.deepEqual(ids.slice(0,216),expected);
        coords[23]=Infinity;
        assert.equal(payload(ptr,216,2,2),0);
      }
      const lifetime=api.exports.frame_wasm_write_owner_links_v1;
      for(const [p,n,d] of [[0,1,0],[ptr,0,0],[ptr+1,1,0],[end-48,1,0],[ptr,0xffffffff,0],[ptr,1,2]])
        assert.equal(lifetime(p,n,d),0);
      ids.fill(0);
      ids[0]=1;ids[16]=3;ids[32]=2;
      assert.equal(lifetime(ptr,2,1),0,'Missing destination parent');
      ids[84]=1;
      assert.equal(lifetime(ptr,2,1),1,'Create a nested row and a root');
      assert.deepEqual([ids[64],ids[80],ids[88],ids[104]],[3,1,0,1]);
      assert.equal(lifetime(ptr,2,1),0,'Occupied GUID');
      ids[64]=4;
      assert.equal(lifetime(ptr,2,0),0,'Reject a stale parent');
      ids[64]=3;
      assert.equal(lifetime(ptr,2,0),1);
      assert.deepEqual([ids[64],ids[80],ids[88],ids[104]],[0,0,0,0]);
      assert.equal(lifetime(ptr,2,0),0,'Missing owner');
      ids[16]=1;
      assert.equal(lifetime(ptr,2,1),0,'Self parent');
      ids[16]=0;ids[84]=2;
      assert.equal(lifetime(ptr,2,1),0,'Unknown presence flag');
      ids[84]=0;ids[0]=0;
      assert.equal(lifetime(ptr,2,1),0,'Zero owner');
      const restore=api.exports.frame_wasm_write_selection_v1;
      for(const [p,n,cap] of [[0,0,0],[ptr+1,1,1],[end-8,0,0],[end-48,2,2],[ptr,2,1],
        [ptr,0x40000000,0x40000000],[ptr,1,0xffffffff]])assert.equal(restore(p,n,cap),0);
      ids.fill(0);
      assert.equal(restore(ptr,0,0)>>>0,0xffffffff);
      ids[0]=2;ids[16]=1;ids[32]=2;
      const handles=new Uint32Array(api.memory.buffer,ptr+48,2);
      handles.set([4,0]);
      assert.equal(restore(ptr,2,5),1,'Focus a resolved slot at zero, independent of membership order');
      assert.deepEqual([...handles],[4,0]);
      ids[0]=1;
      assert.equal(restore(ptr,2,5),5);
      handles[1]=5;
      assert.equal(restore(ptr,2,5),0,'Unresolved second member');
      handles[1]=0;ids[0]=3;
      assert.equal(restore(ptr,2,5),0,'Unknown primary');
      ids[0]=ids[32]=1;
      assert.equal(restore(ptr,2,5),0,'Ambiguous primary');
      ids[32]=0;
      assert.equal(restore(ptr,2,5),0,'Missing member GUID');
      assert.equal(restore(ptr,0,0),0,'Empty selection with a primary');
      ids.fill(0);
      for(let i=0;i<2;i++){
        ids[240*i]=i+1;ids[240*i+32]=3;
        coords.set([1,0,0,0,1,0,0,0,1,.25,0,0],30*i+6);
        coords.set([1,0,0,0,1,0,0,0,1,-42,0,0],30*i+18);
      }
      const original=ids.slice(0,480);
      assert.equal(write(ptr,2,0),1);
      assert.equal(write(ptr,2,0),0,'Refuse duplicate forward');
      assert.deepEqual([ids[480],ids[592],coords[71],coords[85]],[3,3,-42,-42]);
      assert.equal(write(ptr,2,1),1);
      assert.deepEqual([ids[480],ids[592],coords[71],coords[85]],[0,0,.25,.25]);
      assert.deepEqual(ids.slice(0,480),original);
      ids[592]=2;
      assert.equal(write(ptr,2,0),0,'Reject stale second source');
      ids[480]=0;ids[592]=0;coords[57]=Infinity;
      assert.equal(write(ptr,2,0),0,'Reject non-finite second target');
      ids.set(original);ids[240]=0;ids[32]=1;
      assert.equal(write(ptr,1,0),0,'Reject self-parent');
    }finally{api.exports.frame_wasm_free(ptr);}
    for(const [ptr,n] of [[0,1],[end-8,0],[end-9,1],[end-4,1],[end-8,0xffffffff]])
      for(const toggle of [0,1])assert.equal(order(ptr,n,toggle),0);
    assert.equal(edit(3,end-8,0),0);
    assert.equal(edit(99,end-12,0),0);
  });

  // Every integer/floating word boundary, both byte alignments and raw bit patterns.
  const lengths = [0, 1, 2, 3, 7, 31, 32, 33, 1023, 1024, 1025];
  for (const [label, type] of [['uint32', H.T.uint32], ['float32', H.T.float32]]) {
    for (const length of lengths) for (const offset of [0, 1, 3]) {
      await check(`HASH prediction ${label} words=${length} byteOffset=${offset}`, () => {
        const storage = new Uint8Array(length * 4 + offset + 5), raw = storage.subarray(offset, offset + length * 4);
        const view = new DataView(raw.buffer, raw.byteOffset, raw.byteLength);
        const words = [0, 0x80000000, 0xffffffff, 1, 0x7f7fffff, 0x7f800000, 0x7fc01234, 0xff800000, 0x12345678];
        for (let i = 0; i < length; i++) view.setUint32(i * 4, words[i % words.length], true);
        const before = raw.slice(), encoded = invoke('hashEncodeBlock', raw, type);
        const packed = new Uint8Array(encoded.bytes.length + offset);
        packed.set(encoded.bytes, offset);
        equalBytes(invoke('hashDecodeBlock', packed.subarray(offset), type, encoded.flags, raw.length), raw,
          'HASH block preserves exact word bits at unaligned inputs');
        equalBytes(raw, before, 'Inputs are not mutated');
      });
    }
  }

  // Bidirectional compression/record decoding for all seven on-disk value types.
  const values = [
    ['bytes', H.T.bytes, Uint8Array.from({length: 8197}, (_, i) => (i * 13) & 255)],
    ['uint32', H.T.uint32, Uint32Array.from({length: 2051}, (_, i) => (i * 104729) >>> 0)],
    ['float32', H.T.float32, Float32Array.from({length: 2051}, (_, i) => i % 17 ? Math.sin(i) : -0)],
    ['float64', H.T.float64, Float64Array.from({length: 1031}, (_, i) => i % 19 ? Math.PI * i : -0)],
    ['text', H.T.text, 'Frame / Кириллица / Ω / 😀 / \u0000\n'.repeat(101)],
    ['ids', H.T.ids, Array.from({length: 257}, (_, i) => i.toString(16).padStart(32, '0'))],
    ['value', H.T.value, {name: 'Frame Ω 😀', empty: [], nested: {a: true, b: null, c: [-0, 1 / 3, 42]}, bytes: new Uint8Array([0, 127, 255])}],
  ];
  for (const [label, type, value] of values) {
    const raw = type === H.T.text ? new TextEncoder().encode(value) : type === H.T.ids ? Buffer.concat(value.map(id => Buffer.from(id, 'hex'))) : type === H.T.value ? H.values.encode(value) : bytesOf(value);
    for (const compression of ['raw', 'gzip', 'core-choice']) {
      await check(`HASH ${label} encoding=${compression} both readers`, async () => {
        let packed = raw, flags = 0;
        if (compression === 'gzip') {packed = gzipSync(raw); flags = H.ZIP;}
        if (compression === 'core-choice') ({bytes: packed, flags} = invoke('hashEncodeBlock', raw, type));
        equalBytes(invoke('hashDecodeBlock', packed, type, flags, raw.length), raw, 'Native decoded bytes equal original input');
        const file = record(type, packed, flags);
        for (const codec of [H, accelerated]) {
          const reader = codec.reader(file), index = await reader.index();
          assert.equal(index.size, 1);
          const actual = await reader.read([...index.values()][0]);
          if (ArrayBuffer.isView(value)) equalBytes(bytesOf(actual), raw, 'Exact typed values including signed zero');
          else assert.deepEqual(actual, value);
        }
      });
    }
  }

  for (const length of [0, 1, 127, 128, 4095, 4096, 65535, 65536, 65537]) {
    for (const pattern of ['zero', 'seeded']) await check(`gzip length=${length} pattern=${pattern}`, () => {
      let state = 0x5eed1234;
      const raw = Uint8Array.from({length}, () => {state = (Math.imul(state, 1664525) + 1013904223) >>> 0; return pattern === 'zero' ? 0 : state >>> 24;});
      const encoded = invoke('hashEncodeBlock', raw, H.T.bytes);
      equalBytes(encoded.flags & H.ZIP ? gunzipSync(encoded.bytes) : encoded.bytes, raw,
        'Independent decoder reads native HASH compression');
      for (const level of [0, 1, 9])
        equalBytes(invoke('hashDecodeBlock', gzipSync(raw, {level}), H.T.bytes, H.ZIP, length), raw,
          'Native HASH reads stored, fixed and dynamic streams');
    });
  }

  await check('gzip corruption, truncation and decoded-size limit reject, then recover', () => {
    const raw = Uint8Array.from({length: 4096}, (_, i) => i & 255), valid = gzipSync(raw);
    for (const length of [0, 1, 9, valid.length - 1]) assert.throws(() => invoke('hashDecodeBlock', valid.subarray(0, length), H.T.bytes, H.ZIP, raw.length));
    const corrupt = Uint8Array.from(valid); corrupt[corrupt.length - 8] ^= 0x40;
    assert.throws(() => invoke('hashDecodeBlock', corrupt, H.T.bytes, H.ZIP, raw.length), 'CRC corruption is rejected');
    assert.throws(() => invoke('hashDecodeBlock', valid, H.T.bytes, H.ZIP, raw.length - 1), 'Decoded-size cap is enforced');
    equalBytes(invoke('hashDecodeBlock', valid, H.T.bytes, H.ZIP, raw.length), raw, 'A rejected request does not poison the next call');
  });
  // Golden v1 prediction packets are independent of the current encoder's compression decision.
  const predicted = (hex, type, options) => invoke('hashDecodeBlock', gzipSync(Buffer.from(hex, 'hex')), type, H.ZIP | H.PREDICT, 16, options);
  for (const [type, hex] of [[H.T.uint32, '0400000000020401'], [H.T.float32, '04000000000102ff000000ff000000ff000000ff']]) {
    await check('HASH predicted wire bytes and malformed variants, type=' + type, () => {
      for (const bad of [hex.slice(0, 6), hex.slice(0, -2), hex + '00']) assert.throws(() => predicted(bad, type));
      equalBytes(predicted(hex, type), bytesOf(new Uint32Array([0, 1, 2, 0xffffffff])));
    });
  }
  await check('HASH fused validation checks finite geometry and maximum vertex index', () => {
    for (const hex of ['030000000000000000008000803f407f', '030000000000000000008000803f40ff', '030000000000000000008000c03f407f']) {
      assert.throws(() => predicted(hex, H.T.float32, {checkFinite: true}), /Invalid HASH geometry/);
    }
    const options = {trackMax: true, maxExclusive: 8};
    predicted('03000000000e04', H.T.uint32, options);
    assert.equal(options.max, 7);
    assert.throws(() => predicted('03000000000e04', H.T.uint32, {maxExclusive: 7}), /Invalid HASH geometry/);
  });

  // Analytic CSG matrix: every operation, input order, scale and overlap class.
  for (const scale of [0.001, 1, 1000]) for (const shift of [0, 0.5, 1, 2, -0.5]) {
    for (const [name, op] of Object.entries(WasmBooleanOp)) for (const reversed of [false, true]) {
      await check(`Boolean ${name} scale=${scale} shift=${shift} reversed=${reversed}`, async () => {
        const a = box(scale), b = box(scale, shift * scale), beforeA = digest(a.positions), beforeB = digest(b.positions);
        const intersection = Math.max(0, 1 - Math.abs(shift)) * scale ** 3;
        const expected = name === 'UNION' ? 2 * scale ** 3 - intersection : name === 'SUBTRACT' ? scale ** 3 - intersection : intersection;
        const output = await invoke('booleanRun', op, reversed ? b : a, reversed ? a : b);
        assert.equal(output.report.trusted, true);
        const volume = validatedBooleanVolume(output, {empty: expected === 0});
        if (expected === 0) assert.equal(output.indices.length, 0, 'An empty solid must contain no triangles, including cancelling or degenerate faces');
        assert(Math.abs(volume - expected) <= Math.max(scale ** 3 * 2e-5, 1e-14), `Independent volume ${volume}, expected ${expected}`);
        assert.equal(digest(a.positions), beforeA); assert.equal(digest(b.positions), beforeB);
      });
    }
  }
  await check('Author reference facts select the same status before any field observation', async () => {
    const core=await loadActualBrowserFrameWasmCore();
    const read=api.exports.frame_wasm_author_reference_status_v1;
    for(const bad of [12,96,128,-1])assert.equal(read(bad),0);
    const kinds=['object','record','field'];
    for(const unresolved of [false,true])for(const owner of ['scene','1'.repeat(32)])
      for(const kind of kinds)for(const count of [0,1,2,10000])for(const present of [false,true]){
        const observed=core.authorReferenceStatus({unresolved,owner,kind},count,present);
        const record=present?'available':'missing-record';
        const expected=unresolved?'unresolved-reference':
          owner==='scene'?(kind==='record'?record:'invalid-reference'):
          !count?'missing-owner':count>1?'ambiguous-owner':
          kind==='record'?record:kind==='object'?'available':'';
        assert.equal(observed,expected);
      }
  });
  await check('Portable authorData WASM contract validates, transforms and plans CAS', async () => {
    const core = await freshBrowserCore();
    const fvEnc = v => H.values.encode(v);
    const fvDec = b => H.values.decode(b);
    const a = 'a'.repeat(32), b = 'b'.repeat(32), r1 = '1'.repeat(32), r2 = '2'.repeat(32), r3 = '3'.repeat(32), r4 = '4'.repeat(32);
    const refObj = {kind:'object', owner:a};
    const rec1 = {id:r1, revision:0, name:'Src', kind:'source', refs:[{kind:'record', owner:'scene', id:r2}], payload:{language:'text', text:'hi'}};
    const rec2 = {id:r2, revision:0, name:'Dep', kind:'source', refs:[], payload:{language:'text', text:'dep'}};
    const env = {version:1, revision:1, records:[rec1, rec2]};
    assert.equal(invoke('authorValidate', 1, fvEnc(refObj)), '');
    assert.equal(invoke('authorValidate', 2, fvEnc(rec1)), '');
    assert.equal(invoke('authorValidate', 3, fvEnc(env)), '');
    assert.notEqual(invoke('authorValidate', 1, fvEnc({kind:'object', owner:'scene'})), '');
    assert.notEqual(invoke('authorValidate', 2, fvEnc({...rec1, kind:'binding', payload:{target:0}})), '');
    const remapped = fvDec(invoke('authorTransform', 0, fvEnc({
      input:{version:1, revision:1, records:[{...rec1, refs:[{kind:'record', owner:'scene', id:r2}, {kind:'record', owner:'scene', id:r3}, {kind:'object', owner:a}]}]},
      ownerMap:[[a, b]], rootMap:[[r2, r4]], hasRootMap:true,
    })));
    assert.equal(remapped.ok, true);
    assert.equal(remapped.value.records[0].refs[0].id, r4);
    assert.equal(remapped.value.records[0].refs[1].unresolved, true);
    assert.equal(remapped.value.records[0].refs[2].owner, b);
    const sourceText='я'.repeat(16*1024*1024);
    const largeSource=fvDec(invoke('authorTransform',0,fvEnc({
      input:{version:1,revision:1,records:[{...rec1,refs:[refObj],payload:{language:'text',text:sourceText}}]},
      ownerMap:[[a,b]],rootMap:[],hasRootMap:false
    })));
    assert.equal(largeSource.ok,true);
    assert.equal(largeSource.value.records[0].payload.text,sourceText);
    assert.equal(largeSource.value.records[0].refs[0].owner,b);
    const merged = fvDec(invoke('authorTransform', 1, fvEnc({
      current:{version:1, revision:2, records:[rec2]},
      incoming:{version:1, revision:1, records:[{...rec1, refs:[]}]},
      ownerMap:[], rootMap:[[r1, r3]],
    })));
    assert.equal(merged.ok, true);
    assert.equal(merged.value.revision, 3);
    assert.equal(merged.value.records.length, 2);
    assert.equal(merged.value.records[1].id, r3);
    const closed = fvDec(invoke('authorTransform', 2, fvEnc({
      root:{version:1, revision:1, records:[rec1, rec2, {...rec2, id:r3, refs:[{kind:'object', owner:a}]}]},
      objectEnvelopes:[{version:1, revision:1, records:[{...rec2, id:r4, refs:[{kind:'record', owner:'scene', id:r1}]}]}],
    })));
    assert.equal(closed.ok, true);
    assert.deepEqual(closed.value.records.map(r => r.id).sort(), [r1, r2]);
    // U14b: frame_wasm_author_plan_replace_v1 retired; verify live WasmDocumentSession authorData.replace.
    assert.equal(api.exports.frame_wasm_author_plan_replace_v1, undefined);
    const ah = core.editorSession();
    {
      core.editorSessionHost(ah, 0, {document:{id:'doc1', epoch:'ep1', revision:1, ready:true}, nowMs:1}, H.values);
      core.editorSessionHost(ah, 3, {present:[], absent:[], ambiguous:[], envelopes:[['scene', env]], allocations:[['scene', [r1, r2]]]}, H.values);
      for(const [revision,records] of [[0,[rec1,rec2]], [1,[rec1,rec2,{...rec2,id:r3,revision:1}]], [1,[{...rec1,name:'Updated',revision:2},rec2]]]) {
        const conflict=runDocumentCommand(core, ah,'authorData.replace',{owner:'scene',expected:{epoch:'ep1',revision},records},H.values);
        assert.equal(conflict.ok,false);
      }
      const noopPlan = runDocumentCommand(core, ah, 'authorData.replace', {owner:'scene', expected:{epoch:'ep1', revision:1}, records:[rec1, rec2]}, H.values);
      assert.equal(noopPlan.ok, true);
      assert.equal(noopPlan.data.data.revision, 1);
      const addPlan = runDocumentCommand(core, ah, 'authorData.replace', {owner:'scene', expected:{epoch:'ep1', revision:1}, records:[rec1, rec2, {...rec2, id:r3}]}, H.values);
      assert.equal(addPlan.ok, true);
      assert.equal(addPlan.data.data.revision, 2);
      const conflictEp = runDocumentCommand(core, ah, 'authorData.replace', {owner:'scene', expected:{epoch:'ep0', revision:2}, records:[]}, H.values);
      assert.equal(conflictEp.ok, false);
      assert.equal(conflictEp.code, 'CONFLICT');
      core.editorSessionHost(ah, 3, {present:[], absent:[], ambiguous:[], envelopes:[['scene', {version:1, revision:2, records:[], retired:[r3]}]], allocations:[['scene', [r3]]]}, H.values);
      const retiredRe = runDocumentCommand(core, ah, 'authorData.replace', {owner:'scene', expected:{epoch:'ep1', revision:2}, records:[{...rec2, id:r3}]}, H.values);
      assert.equal(retiredRe.ok, false);
      assert.equal(retiredRe.code, 'CONFLICT');
      // G5-04: authorData.replace strictly rejects invalid expected.revision without silent coercion.
      for (const badRev of [-1, Number.NaN, 1.5, 'bad', null, false]) {
        const r = runDocumentCommand(core, ah, 'authorData.replace', {owner:'scene', expected:{epoch:'ep1', revision:badRev}, records:[]}, H.values);
        assert.equal(r.ok, false, 'Expected rejection for expectedRevision=' + String(badRev));
      }
    }
    // G5-03 rejects NaN and prototype keys and keeps deep opaque values.
    const badOpaqueNan = {id:r1, revision:0, name:'Nan', kind:'opaque', refs:[], payload:{format:'test.fmt', version:1, data:Number.NaN}};
    assert.notEqual(invoke('authorValidate', 2, fvEnc(badOpaqueNan)), '');
    const protoObj = Object.defineProperty({}, '__proto__', {value:1, enumerable:true});
    const badProto = {id:r1, revision:0, name:'Proto', kind:'opaque', refs:[], payload:{format:'test.fmt', version:1, data:protoObj}};
    assert.notEqual(invoke('authorValidate', 2, fvEnc(badProto)), '');
    let deep = 0; for (let i = 0; i < 26; i++) deep = {a: deep};
    assert.equal(invoke('authorValidate', 2, fvEnc({id:r1, revision:0, name:'Deep', kind:'opaque', refs:[], payload:{format:'test.fmt', version:1, data:deep}})), '');
  });

  await check('U4g portable transform math, coordPose, delta, liveBatch, autoPivot and FTB\\x01 history WASM ABI', async () => {
    const core = await freshBrowserCore();
    // 1. rigidFrame extreme anisotropic (1, 1e-200, 1e-200) & reflection sign fix.
    const aniso = new Float64Array([1,0,0,0, 0,1e-200,0,0, 0,0,1e-200,0, 42.5,-7,3.25,1]);
    const rf = core.rigidFrame(aniso);
    assert.ok(Math.abs(rf[0] - 1) < 1e-12 && Math.abs(rf[5] - 1) < 1e-12 && Math.abs(rf[10] - 1) < 1e-12);
    assert.deepEqual([...rf.slice(12, 15)], [42.5, -7, 3.25]);
    const refl = new Float64Array([-1,0,0,0, 0,1,0,0, 0,0,1,0, 1,2,3,1]);
    const rfRefl = core.rigidFrame(refl);
    assert.ok(rfRefl[0] > 0.999999999999);

    // 2. Euler, matrix, vector and bulk point operations including extreme scales.
    const rot = core.fromEulerXYZ([0.3, -0.4, 0.5]);
    const eul = core.extractEulerXYZ(rot);
    assert.ok(Math.abs(eul[0] - 0.3) < 1e-12 && Math.abs(eul[1] + 0.4) < 1e-12 && Math.abs(eul[2] - 0.5) < 1e-12);
    assert.equal(api.exports.frame_wasm_euler_xyz_v1(2, 0,0,0, 0,0,0, 0,0,0), 0);
    const tinyM = new Float64Array([1e-200,1e-200,0,0, 0,1e-200,0,0, 0,0,1e-200,0, 0,0,0,1]);
    const fm = core.affine;
    const stretched = fm.mul(new Float64Array([1e160,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1]), tinyM);
    assert.ok(Number.isFinite(stretched[0]) && Math.abs(stretched[0] - 1e-40) < 1e-50);
    const center = [80, -21, 3.5], spin = fm.rotation([0,0,13], Math.PI / 2, center);
    assert.ok(fm.equal(fm.point(spin, center), center));
    assert.ok(fm.equal(fm.point(spin, [81, -21, 3.5]), [80, -20, 3.5]));
    assert.ok(fm.equal(fm.point(spin, [1, 0, 0], 0), [0, 1, 0]));
    assert.deepEqual(fm.sub([99,70],[4,5]), [95,65]);
    assert.deepEqual([...fm.add(new Float32Array([1,2,3]),[4,5,6])], [5,7,9]);
    assert.deepEqual(fm.cross([1,0,0],[0,1,0]),[0,0,1]);
    assert.deepEqual(fm.scale([3,5,7],2),[6,10,14]);
    assert.equal(fm.dot([5,2],[9,-2]),41);
    assert.equal(fm.determinant(refl),-1);
    assert.ok(fm.equal(fm.unit([3e-200,4e-200,0]),[0.6,0.8,0]));
    assert.deepEqual(fm.unit([0,0,0]),[0,0,0]);
    assert.equal(fm.equal([1],[1,2]),false);
    assert.equal(fm.equal([1],[1.001]),false);
    assert.equal(api.exports.frame_wasm_values_equal_v1(0,1,0),0);
    assert.equal(api.exports.frame_wasm_affine_transform(0,1,0),0);
    const points64 = Float64Array.from({length:4096*3}, (_,i)=>i + 0.000000001);
    const expected64 = Float64Array.from(points64,(v,i)=>i%3===0 ? 1-v : i%3===1 ? 2+v : 3+v);
    assert.equal(core.affineTransform(points64, refl, true, points64),points64);
    assert.deepEqual([...points64],[...expected64]);

    // 3. roundoffTolerance & minScaleSize.
    const tol = core.roundoffTolerance([1e-6, 0, 0]);
    assert.ok(tol > 0 && tol < 1e-18);
    assert.equal(core.roundoffTolerance([]), 0);
    assert.ok(Number.isNaN(api.exports.frame_wasm_roundoff_tolerance_v1(0, 1)));
    assert.equal(core.minScaleSize(10, 20), 20 * 2 ** -20);

    // 4. coordPose cancellation-free at 2^54 mm + +-180 wrap no-op + Overflow vs BelowMinimumScale.
    const farMm = 2 ** 54;
    const rot180 = core.fromEulerXYZ([0, 0, Math.PI]);
    rot180[12] = farMm;
    const refFar = new Float64Array([1,0,0,0, 0,1,0,0, 0,0,1,0, farMm,0,0,1]);
    const cp = core.coordPose({ explicitFrame: rot180, refWorld: refFar, worldSpace: false });
    assert.equal(cp.status, 0);
    assert.equal(cp.position[0], 0);
    assert.equal(cp.basis[12], farMm);
    const opp180 = cp.rotation[2] >= 0 ? -180 : 180;
    const tdNoop = core.transformDelta({
      selectionFrame: cp.selectionFrame, referenceFrame: cp.referenceFrame, basis: cp.basis,
      position: cp.position, rotation: cp.rotation, currentSize: [10, 10, 10],
      minScaleFloor: 1e-5, channel: 1, axis: 2, value: opp180, editPivot: false, strictSize: false
    }, 0);
    assert.equal(tdNoop.status, 1);
    const tdOverflow = core.transformDelta({
      selectionFrame: cp.selectionFrame, referenceFrame: cp.referenceFrame, basis: cp.basis,
      position: cp.position, rotation: cp.rotation, currentSize: [1e-200, 10, 10],
      sizeTarget: [1e200, 10, 10], minScaleFloor: 1e-300, editPivot: false, strictSize: true
    }, 1);
    assert.equal(tdOverflow.status, 4);

    // 5. applyObjectDelta identity no-op, descendant overflow (C-135), nested kRootTarget rejection.
    const id16 = new Float64Array([1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1]);
    const r0 = { txParent: 0xffffffff, isRoot: true, local: [1,0,0,0,1,0,0,0,1,10,0,0], pivot: [1,0,0,0,1,0,0,0,1,0,0,0], world: [1,0,0,0,1,0,0,0,1,10,0,0] };
    const r1 = { txParent: 0, isRoot: false, local: [1,0,0,0,1,0,0,0,1,1e307,0,0], pivot: [1,0,0,0,1,0,0,0,1,0,0,0], world: [1,0,0,0,1,0,0,0,1,1e307,0,0] };
    assert.equal(core.applyObjectDelta(id16, [r0, r1], {}).status, 1);
    const bigScale = new Float64Array([1e5,0,0,0, 0,1e5,0,0, 0,0,1e5,0, 0,0,0,1]);
    bigScale._stretch = { uniform: true, k: 1e5, pivot: [0,0,0] };
    assert.equal(core.applyObjectDelta(bigScale, [r0, r1], { checkInvert: true }).status, 4);
    const shift = new Float64Array([1,0,0,0, 0,1,0,0, 0,0,1,0, 5,0,0,1]);
    assert.equal(core.applyObjectDelta(shift, [r0, { ...r1, isRoot: true }], {}).status, 2);

    // 6. transform.setLiveBatch via live WasmDocumentSession (frame_wasm_plan_live_batch_v1 retired in U14b):
    //    order-independence + scale-only preserves tiny angle without Euler loss.
    assert.equal(api.exports.frame_wasm_plan_live_batch_v1, undefined);
    const tinyAngle = core.fromEulerXYZ([0, 0, 5e-13]);
    const tiny12 = [tinyAngle[0],tinyAngle[1],tinyAngle[2], tinyAngle[4],tinyAngle[5],tinyAngle[6],
                    tinyAngle[8],tinyAngle[9],tinyAngle[10], tinyAngle[12],tinyAngle[13],tinyAngle[14]];
    const id12Lb = [1,0,0, 0,1,0, 0,0,1, 0,0,0];
    const runLiveBatchViaSession = async (orderItems) => {
      const core = await freshBrowserCore();
      const sh = core.editorSession();
      {
        const gp = '01010101010101010101010101010101', gc = '02020202020202020202020202020202';
        const sync = core.editorSessionHost(sh, 10, {
          sectionMask: 4, flags: 0, deletedGuids: [],
          entities: [
            { guid: gp, parentGuid: '', kind: 0, siblingOrder: 0, flags: 33, folded: false, hasExplicitPivot: false, meshIndex: 0xffffffff, materialId: 0xffffffff, sphere: [0,0,0,1], local: id12Lb, pivot: id12Lb, name: 'P' },
            { guid: gc, parentGuid: gp, kind: 0, siblingOrder: 1, flags: 33, folded: false, hasExplicitPivot: false, meshIndex: 0xffffffff, materialId: 0xffffffff, sphere: [0,0,0,1], local: tiny12, pivot: id12Lb, name: 'C' }
          ]
        }, H.values);
        assert.equal(sync.ok, true);
        const execRes = core.editorSessionExec(sh, 0, {
          name: 'transform.setLiveBatch',
          args: { coordinates: 'world', items: orderItems(gp, gc) }
        }, H.values);
        assert.equal(execRes.status, 0);
        assert.equal(execRes.ok, true);
        const proj = core.editorSessionHost(sh, 9, { domainMask: 0, flags: 1, slots: [] }, H.values);
        assert.equal(proj.ok, true);
        const cRow = proj.slots.find(s => s.guid === gc);
        assert.ok(cRow);
        return Array.from(cRow.local);
      }
    };
    const lbA = await runLiveBatchViaSession((gp, gc) => [{ id: gp, position: [100, 0, 0] }, { id: gc, scale: [2, 1, 1] }]);
    const lbB = await runLiveBatchViaSession((gp, gc) => [{ id: gc, scale: [2, 1, 1] }, { id: gp, position: [100, 0, 0] }]);
    assert.deepEqual(lbA, lbB);
    assert.ok(Math.abs(lbA[1] - 1e-12) < 1e-18);

    // 7. autoPivot at 2^54 mm and 1e200 mm.
    const ap = core.autoPivot({
      refOrigin: [farMm, 0, 0], boxMinRel: [0, 0, 0], boxMaxRel: [10, 20, 30], eyeWorld: [farMm - 100, -50, -50]
    }, [{ world: refFar, pivot: id16 }]);
    assert.equal(ap.status, 0);
    assert.deepEqual([...ap.updated[0].pivot.slice(12, 15)], [10, 20, 30]);
    const apHuge = core.autoPivot({
      refOrigin: [0, 0, 0], boxMinRel: [0, 0, 0], boxMaxRel: [1e200, 0, 0], eyeWorld: [-1e200, 0, 0]
    }, []);
    assert.equal(apHuge.status, 0);
    assert.equal(apHuge.bestWorld[0], 1e200);

    // 8. planTransformBatch / replayTransformBatch ("FTB\x01") including frozenPivots + stale vs AllowLocalDrift.
    const gA = 'a'.repeat(32), gB = 'b'.repeat(32);
    const id12 = [1,0,0,0,1,0,0,0,1,0,0,0];
    const moved12 = [1,0,0,0,1,0,0,0,1,12.5,-3,4];
    const piv12 = [1,0,0,0,1,0,0,0,1,1,2,3];
    const blob = core.planTransformBatch(
      [{ owner: gA, mask: 1, beforeLocal: id12, afterLocal: moved12 }],
      [{ owner: gB, frame: piv12 }]
    );
    assert.ok(blob instanceof Uint8Array && blob.byteLength > 16);
    assert.equal(new DataView(blob.buffer, blob.byteOffset, blob.byteLength).getUint32(0, true), 0x01425446);
    const undoW = core.replayTransformBatch(blob, () => ({ local: moved12, pivot: null, projection: null, allowLocalDrift: false }), true);
    assert.equal(undoW.edits.length, 1);
    assert.deepEqual([...undoW.edits[0].local], id12);
    assert.equal(undoW.frozenPivots.length, 1);
    assert.equal(undoW.frozenPivots[0].owner, gB);
    assert.deepEqual([...undoW.frozenPivots[0].frame], piv12);
    assert.throws(() => core.replayTransformBatch(blob, () => ({ local: [1,0,0,0,1,0,0,0,1,99,0,0], pivot: null, projection: null, allowLocalDrift: false }), true),
      err => err?.code === 'HISTORY_CONFLICT');
    const driftW = core.replayTransformBatch(blob, () => ({ local: [1,0,0,0,1,0,0,0,1,99,0,0], pivot: null, projection: null, allowLocalDrift: true }), true);
    assert.deepEqual([...driftW.edits[0].local], id12);
    const corrupt = blob.slice(); corrupt[0] ^= 0xff;
    assert.throws(() => core.replayTransformBatch(corrupt, () => ({ local: moved12 }), true), err => err?.code === 'HISTORY_CONFLICT');
  });

  await check('U4h portable SoloState, dynamic visibility and iterative delete planner WASM ABI', async () => {
    const core = await loadActualBrowserFrameWasmCore();
    core.solo.clear();
    assert.equal(core.solo.active(), false);
    assert.equal(core.solo.clear(), false);
    // Empty enable returns EmptySelection (2) without activating Solo.
    assert.equal(core.solo.set(true, []), 2);
    assert.equal(core.solo.active(), false);
    const gA = '0000000000000000000000000000000a', gB = '0000000000000000000000000000000b',
      gC = '0000000000000000000000000000000c', gD = '0000000000000000000000000000000d';
    assert.equal(core.solo.set(true, [null, '0'.repeat(31)+'x']), 2);
    assert.equal(core.solo.set(true, [gB, gA.toUpperCase(), gB, null, 'z'.repeat(32)]), 0);
    assert.equal(core.solo.active(), true);
    assert.equal(core.solo.set(true, [gA, gB]), 1); // Unchanged
    // Empty enable while already active returns EmptySelection without mutating active Solo!
    assert.equal(core.solo.set(true, []), 2);
    assert.equal(core.solo.active(), true);

    // Dynamic Solo visibility: child gD under solo root gA inherits Solo; peer gC hidden.
    const visNodes = [
      { id: 0, parent: null, nativeHash: gA },
      { id: 1, parent: 0, nativeHash: gD },
      { id: 2, parent: null, nativeHash: gC },
      { id: 3, parent: null, nativeHash: gB },
      { id: 4, parent: null, nativeHash: '?'.repeat(32) }
    ];
    const visLookup = id => (id == null ? null : id);
    const visFlags = core.visibility(visNodes, visLookup, () => 3, true);
    assert.equal((visFlags[0] & 24) === 24, true);
    assert.equal((visFlags[1] & 24) === 24, true);
    assert.equal((visFlags[2] & 24) === 24, false);
    assert.equal((visFlags[3] & 24) === 24, true);
    assert.equal((visFlags[4] & 24) === 24, false);

    // C-26 prune retains gA while gB survives; exits when 0 live.
    assert.equal(core.solo.prune([gC, gB]), false);
    assert.equal(core.solo.active(), true);
    assert.deepEqual(core.visibility(visNodes, visLookup, () => 3, true), visFlags, 'Retain both roots on Undo');
    assert.equal(core.solo.prune([gA, gC]), false);
    assert.equal(core.solo.prune([gC]), true);
    assert.equal(core.solo.active(), false);

    // Toggle + invalid action / bounds guards on raw WASM exports.
    assert.equal(core.solo.toggle([]), false);
    assert.equal(core.solo.toggle([gA]), true);
    assert.equal(core.solo.toggle([]), false);
    assert.equal(api.exports.frame_wasm_solo_v1(99, 0, 0) >>> 0, 0xffffffff);
    assert.equal(api.exports.frame_wasm_solo_v1(0, 0, 1) >>> 0, 0xffffffff);
    assert.equal(api.exports.frame_wasm_solo_v1(1, 0, 1) >>> 0, 0xffffffff);
    assert.equal(api.exports.frame_wasm_solo_v1(4, 0, 1) >>> 0, 0xffffffff);
    assert.equal(api.exports.frame_wasm_solo_v1(4, 8, 0) >>> 0, 0xffffffff);
    assert.equal(api.exports.frame_wasm_solo_visibility_v1(0, 0, 1, 0), 0);
    assert.equal(api.exports.frame_wasm_solo_visibility_v1(8, 0, 1, 2), 0);
    assert.equal(api.exports.frame_wasm_plan_delete_v1(0, 24), 0);

    // planDelete: post-order [Branch, Root] -> [Leaf, ChildA, Branch, Root], focus recovery & C-26 Solo exit.
    core.solo.set(true, [gA]);
    const delNodes = [
      { id: 'r', parent: null, nativeHash: gA },
      { id: 'b', parent: 'r', nativeHash: gB },
      { id: 'l', parent: 'b', nativeHash: gC },
      { id: 'p', parent: null, nativeHash: gD }
    ];
    const slotMap = new Map(delNodes.map((n, i) => [n.id, i]));
    const dl = id => slotMap.get(id) ?? null;
    const noop = core.planDelete(delNodes, [], ['p', 'b'], 'b', dl);
    assert.equal(noop.status, 1);
    assert.equal(noop.selectionChanged, false);
    assert.equal(noop.soloExited, false);
    const plan = core.planDelete(delNodes, ['b', 'r', 'b'], ['p', 'b'], 'b', dl);
    assert.equal(plan.status, 0);
    assert.deepEqual(plan.requestedUnique, [1, 0]);
    assert.deepEqual(plan.deleteOrder, [2, 1, 0]);
    assert.deepEqual(plan.afterSelection, [3]);
    assert.equal(plan.afterPrimary, 3);
    assert.equal(plan.selectionChanged, true);
    assert.equal(plan.soloExited, true);
    assert.equal(core.solo.clear(), true);
    assert.equal(core.solo.set(false), 1);
    assert.equal(core.solo.toggle([gA]), true);
    assert.equal(core.solo.prune([]), true);
    assert.equal(core.solo.active(), false);
  });

  await check('U4i portable creation catalog, parameter validation, placement and create-input WASM ABI', async () => {
    const core = await loadActualBrowserFrameWasmCore();
    const ex = api.exports;
    const cat = core.creationCatalog();
    assert.equal(cat.list.length, 33);
    assert.equal(cat.primitivePivotSet.size, 20);
    const keys = ('group mesh cube cylinder tube sphere capsule nut washer bolt spline square circle polyhedron ' +
      'text helix gear pulley spline_patch extrude lathe sweep unite boolean symmetry cloner instance car tree human render target infinite').split(' ');
    const kinds = [0,1,15,15,15,15,15,15,15,15,7,16,16,16,16,16,16,16,12,8,9,10,14,11,3,4,2,18,17,18,6,13,5];
    for (const [id,key] of keys.entries()) {
      const row = cat.list[id];
      assert.equal(row.key,key);
      assert.equal(row.typeId,id,key + ' preserves its creation ID');
      assert.equal(row.kind,kinds[id],key + ' preserves its entity kind');
      assert.equal(cat.sessionKinds.get(key),kinds[id],key + ' uses the same session kind');
      if (row.kind === 15 || row.kind === 16) {
        const n = {id:'n1',type:key,enabled:true};
        const plan = core.planConvert([n],n);
        assert.equal(plan.status,0,key);
        assert.equal(plan.action,row.kind === 16 ? 4 : 5,key + ' uses the corresponding conversion');
      }
    }
    const aliases = {plane:1,beveledbox:1,point:5,cone:15,torus:15,pyramid:15,prism:15,bearing:15,
      line:16,rectangle:16,arc:16,ngon:16,star:16};
    assert.equal(cat.sessionKinds.size,keys.length + Object.keys(aliases).length);
    for (const [name,kind] of Object.entries(aliases)) {
      assert.equal(cat.sessionKinds.get(name),kind,name);
      assert.equal(cat.byKey.has(name),false,name + ' is a session alias only');
    }
    assert.equal(cat.byKey.get('cloner').defaults.type, 'matrix');
    assert.equal(cat.byKey.get('sweep').defaults.movement, 'tangent');
    assert.equal(cat.byKey.get('render').defaults.environment, 'default');
    for (const {key,defaults,hashDefaults} of cat.list) {
      assert.deepEqual(hashDefaults, key === 'render' ? {...defaults,environment:'off'} : defaults,
        key + ' preserves omitted SPL1 fields');
    }
    const session = await freshBrowserCore(), handle = session.editorSession();
    for (const kind of [19,255]) {
      assert.throws(() => session.editorSessionHost(handle,10,{sectionMask:4,
        entities:[{guid:'a1'.repeat(16),kind,name:'Invalid type'}]},H.values), /invalid entity kind/);
    }
    assert.equal(cat.byKey.get('cylinder').defaults['angle approximation'], 10);

    const {sync,create,update} = sceneCommandPlan(session);
    const bolt = 'aa'.repeat(16), tree = 'bb'.repeat(16), render = 'cc'.repeat(16);
    sync([{type:'bolt',guid:bolt,name:'Bolt'},{type:'tree',guid:tree,name:'Tree'},{type:'render',guid:render,name:'Camera'}]);
    const invalid = {code:'INVALID_ARGUMENT'};
    assert.throws(()=>create({type:'tube',params:{'outer diameter':50,'inner diameter':80}}),invalid);
    const hw = update({id:bolt,params:{type:'ISO 7380-1'}},{type:'bolt',params:{type:'DIN 912',size:'M20',length:30}});
    assert.equal(hw.params.type,'ISO 7380-1');
    assert.notEqual(hw.params.size,'M20');
    assert.throws(()=>create({type:'bolt',params:{type:'ISO 7380-1',size:'M20'}}),invalid);
    assert.throws(()=>create({type:'instance',params:{object:'Cube',file:'part.hash'}}),
      {...invalid,message:'Choose either Object or File'});
    const planted = create({type:'tree',params:{type:'birch'}});
    assert.equal(planted.params.seed,75);
    assert.equal(planted.params.height,13000);
    const edited = update({id:tree,params:{type:'birch'}},{type:'tree',params:{type:'oak',seed:999}});
    assert.equal(({seed:999,...edited.params}).seed,999);
    assert.equal(edited.params.height,13000);
    const cam = update({id:render,params:{'rays per pixel':8,samples:32}},{type:'render',params:{}});
    assert.deepEqual(cam.params,{samples:32});
    assert.throws(()=>update({id:render,params:{samples:32}},{type:'bolt',params:{}}),{code:'NOT_READY'});

    const instPlaced = core.planCreationPlacement({
      type: 'instance', hasBoundSource: true,
      parentWorldMm: [2,0,0, 0,2,0, 0,0,2, 100,200,300],
      sourceOrPlaneOrCamMm: [1,0,0, 0,1,0, 0,0,1, 120,240,360],
      sourcePivotMm: [1,0,0, 0,1,0, 0,0,1, 10,0,0]
    });
    assert.ok(instPlaced && Math.abs(instPlaced.local[9] - 15) < 1e-12 && Math.abs(instPlaced.local[10] - 20) < 1e-12);
    const clonerPlaced = core.planCreationPlacement({
      type: 'instance', hasBoundSource: true, parentIsCloner: true,
      parentWorldMm: [2,0,0, 0,2,0, 0,0,2, 100,200,300],
      sourceOrPlaneOrCamMm: [1,0,0, 0,1,0, 0,0,1, 120,240,360],
      sourcePivotMm: [1,0,0, 0,1,0, 0,0,1, 10,0,0]
    });
    assert.ok(clonerPlaced && Math.abs(clonerPlaced.local[9] - 130) < 1e-12);
    assert.equal(core.planCreationPlacement({
      type: 'instance', hasBoundSource: true,
      parentWorldMm: [0,0,0, 0,0,0, 0,0,0, 0,0,0],
      sourceOrPlaneOrCamMm: [1,0,0, 0,1,0, 0,0,1, 0,0,0],
      sourcePivotMm: [1,0,0, 0,1,0, 0,0,1, 0,0,0]
    }), null);
    const l0 = core.planCreationPlacement({ type: 'infinite', existingDirLights: 0 });
    const l1 = core.planCreationPlacement({ type: 'infinite', existingDirLights: 1 });
    assert.ok(l0 && l1 && l0.local[0] !== l1.local[0]);

    assert.throws(()=>create({type:'boolean',inputs:[bolt,bolt]}),invalid);
    assert.throws(()=>create({type:'cube',inputs:[bolt]}),invalid);
    assert.throws(()=>create({type:'spline_patch',inputs:[render]}),invalid);
    assert.deepEqual(create({type:'unite',inputs:[render]}).inputs,[render]);
    const source = 'dd'.repeat(16), alias = 'ee'.repeat(16);
    sync([{type:'instance',guid:alias,name:'Copy',sourceGuid:source},
          {type:'mesh',guid:source,name:'Source',siblingOrder:8}]);
    assert.throws(()=>create({type:'lathe',inputs:[alias]}),invalid);
    sync([{type:'square',guid:source,name:'Source',siblingOrder:8}]);
    assert.deepEqual(create({type:'lathe',inputs:[alias]}).inputs,[alias]);
    sync([{type:'instance',guid:alias,name:'Copy',sourceGuid:render}]);
    assert.throws(()=>create({type:'lathe',inputs:[alias]}),invalid);
    sync([{type:'cube',guid:bolt,name:'Source',siblingOrder:5}]);
    const instance = () => create({type:'instance',params:{object:'Source'}});
    assert.equal(instance().params.object,bolt);
    assert.equal(instance().name,'Source');
    sync([{type:'cube',guid:bolt,name:'Source',siblingOrder:9}]);
    assert.equal(instance().params.object,source);
    assert.equal(ex.frame_wasm_plan_creation_placement_v1(0, 0, 0, 0), 0);
    assert.equal('frame_wasm_validate_params_v1' in ex,false);
    assert.equal('frame_wasm_validate_create_inputs_v1' in ex,false);
    return { types: cat.list.length, primitivePivots: cat.primitivePivotSet.size };
  });

  await check('U4k portable convert/connect planner & localOrigin bake ABI', async () => {
    const core = await loadActualBrowserFrameWasmCore(), ex = api.exports;
    const prevObjRef = globalThis.objectReference;
    try {
      const n0 = { id: 'n0', nativeHash: '0'.repeat(31) + '1', parent: null, type: 'boolean', enabled: true, engineIndex: 0, params: {}, tags: [] };
      const n1 = { id: 'n1', nativeHash: '0'.repeat(31) + '2', parent: 'n0', type: 'instance', enabled: true, params: { object: n0.nativeHash }, tags: [] };
      const n2 = { id: 'n2', nativeHash: '0'.repeat(31) + '3', parent: 'n0', type: 'mesh', enabled: true, engineIndex: 1, params: {}, tags: [] };
      const n3 = { id: 'n3', nativeHash: '0'.repeat(31) + '4', parent: 'n0', type: 'mesh', enabled: true, engineIndex: 2, params: {}, tags: [] };
      const n4 = { id: 'n4', nativeHash: '0'.repeat(31) + '5', parent: null, type: 'instance', enabled: true, params: { object: n1.nativeHash }, tags: [] };
      const n5 = { id: 'n5', nativeHash: '0'.repeat(31) + '6', parent: null, type: 'target', enabled: true, params: { object: n3.nativeHash }, tags: [] };
      const n6 = { id: 'n6', nativeHash: '0'.repeat(31) + '7', parent: 'n0', type: 'mesh', enabled: true, engineIndex: 3, params: {}, tags: [] };
      n1.params.object = n2.nativeHash;
      const list = [n0, n1, n2, n3, n4, n5, n6];
      globalThis.objectReference = ref => list.find(x => x.nativeHash === ref) || null;

      const conv = core.planConvert(list, n0, {
        ownerNode: n0, liftExternalDestNode: null, liftNestedDestNode: n0, removeAllDescendants: true,
        soloActive: true, soloLiveNodes: [n6]
      });
      assert.equal(conv.status, 0);
      assert.equal(conv.action, 7); // BooleanToMesh
      assert.deepEqual(conv.deleteOrder, [6]);
      assert.equal(conv.soloExited, true);
      assert.equal(conv.liftOps.length, 3);
      assert.equal(conv.keepExternalMask[1], 1);
      assert.equal(conv.keepExternalMask[2], 1);
      assert.equal(conv.keepExternalMask[3], 1);
      assert.equal(conv.keepExternalMask[6], 0);

      const g0 = { id: 'g0', nativeHash: 'a'.repeat(32), parent: null, type: 'group', enabled: true, params: {}, tags: [] };
      const g1 = { id: 'g1', nativeHash: 'b'.repeat(32), parent: 'g0', type: 'mesh', enabled: true, engineIndex: 0, params: {}, tags: [] };
      const p0 = { id: 'p0', nativeHash: 'c'.repeat(32), parent: null, type: 'spline_patch', enabled: true, params: {}, tags: [] };
      const p1 = { id: 'p1', nativeHash: 'd'.repeat(32), parent: null, type: 'spline_patch', enabled: true, params: {}, tags: [] };
      const lt = { id: 'lt', nativeHash: 'e'.repeat(32), parent: null, type: 'infinite', enabled: true, params: {}, tags: [] };
      const camInG = { id: 'cam', nativeHash: 'f'.repeat(32), parent: 'g0', type: 'render', enabled: true, params: {}, tags: [] };
      const conn = core.planConnect([g0, g1, p0, p1, lt, camInG], [g0, g1, camInG, p0, p1]);
      assert.equal(conn.status, 0);
      assert.deepEqual(conn.roots, [0, 2, 3]);
      assert.equal(conn.steps.length, 2);
      assert.equal(conn.steps[0].kind, 1); // ConnectReplicaGroup
      assert.equal(conn.steps[1].kind, 7); // MergePatches
      assert.equal(core.planConnect([g0, g1, p0, p1, lt], [lt]).status, 3); // Unsupported
      // C2: default planConvert without soloLiveNodes must NOT falsely set soloExited!
      const noSoloConv = core.planConvert(list, n0, {
        ownerNode: n0, liftExternalDestNode: null, liftNestedDestNode: n0, removeAllDescendants: true
      });
      assert.equal(noSoloConv.status, 0);
      assert.equal(noSoloConv.soloExited, false);
      // M6: Group with enabled errored child rejects planConnect
      const errChild = { ...g1, splineError: 'Broken child' };
      assert.equal(core.planConnect([g0, errChild], [g0]).status, 5); // RejectError
      p1.tags = [{ kind: 'morph' }];
      assert.equal(core.planConnect([g0, g1, p0, p1, lt], [p0, p1]).status, 4); // RejectMorph

      const baked = core.bakeLocalOrigin(
        [2,0,0, 0,3,0, 0,0,4, 100,200,300],
        [1,0,0, 0,1,0, 0,0,1, 10,20,30],
        [5,-10,2.5],
        [[1,0,0, 0,1,0, 0,0,1, 50,60,70]]
      );
      assert.equal(baked.status, 0);
      assert.ok(Math.abs(baked.ownerLocalMm[9] - 110) < 1e-12 && Math.abs(baked.ownerLocalMm[10] - 170) < 1e-12);
      assert.ok(Math.abs(baked.ownerPivotMm[9] - 5) < 1e-12 && Math.abs(baked.childLocalsMm[0][9] - 45) < 1e-12);
      assert.equal(core.bakeLocalOrigin([1,0,0,0,1,0,0,0,1,0,0,0],[1,0,0,0,1,0,0,0,1,0,0,0],[NaN,0,0],[]).status, 2);
      assert.equal(ex.frame_wasm_plan_convert_v1(0, 0), 0);
      assert.equal(ex.frame_wasm_plan_connect_v1(0, 0), 0);
      assert.equal(ex.frame_wasm_bake_local_origin_v1(0, 0), 0);
      return { convertAction: conv.action, connectSteps: conn.steps.length };
    } finally {
      globalThis.objectReference = prevObjRef;
    }
  });

  await check('Unite relaxation shares ordered topology and constrained vertex state', async () => {
    const core = await loadActualBrowserFrameWasmCore();
    const tris = Uint32Array.of(0,1,2, 2,1,3, 2,4,3, 2,2,0);
    const edge = { indices:[0,1, 1,2, 2,0, 3,4], flags:[1,1,1,8] };
    const caps = Float32Array.of(.125,.25,.5,1,2);
    let uploads = 0;
    const classes = core.uniteRelaxInput(5,tris,null,[0,0,1,0,0],edge,caps,(state,reference,adj) => {
      ++uploads;
      assert.deepEqual([...state], [33,33,32,16,16]);
      assert.deepEqual([...reference], [...caps].flatMap(x => [0,0,0,x]));
      assert.deepEqual([...adj], [16,18,21,25,28,30, 1,2,0,2,1,0,4,0xffffffff,3,0xffffffff,
                                  1,2, 0,2,3, 0,1,3,4, 1,2,4, 2,3]);
    });
    assert.equal(uploads,1);
    assert.deepEqual([...classes], [1,1,0,0,0]);
    assert.throws(() => core.uniteRelaxInput(4,tris), /index outside/);
    assert.throws(() => core.uniteRelaxInput(5,tris,[2,2,3,2,2]), /constraint class/);
    assert.throws(() => core.uniteRelaxInput(5,tris,null,null,{indices:[3,5],flags:[1]}), /constrained edge/);
    return { uploads };
  });

  await check('U4m component selection, mode switch, set ops and viewport/gizmo policy ABI', async () => {
    const core = await loadActualBrowserFrameWasmCore(), ex = api.exports;
    assert.deepEqual(Array.from(core.selectionIndices(new Uint32Array([0x80000001, 3, 0xffffffff]), 65)),
      [0, 31, 32, 33, 64], 'The shared selection bitset ignores tail padding');
    const dense = core.selectionIndices(new Uint32Array(13109).fill(0xffffffff), 419467);
    assert.equal(dense.length, 419467);
    assert.ok(dense.every((v,i)=>v===i), 'Dense selection above the old capture cutoff retains exact IDs');
    assert.throws(()=>core.selectionIndices(new Uint32Array(1), 33), /Invalid selection mask/);
    assert.equal(ex.frame_wasm_selection_indices_v1(0, 1, 1)>>>0, 0xffffffff);
    // 1. scene.select component validation via WasmDocumentSession (mesh + spline + colon IDs + empty components:[] + negative guards)
    const spData = {
      vertices: { v0: [0, 0, 0], 'v:c': [1, 0, 0], v2: [2, 0, 0], v3: [1, 1, 0], v4: [1, -1, 0] },
      segments: {
        'seg:0': { id: 'seg:0', a: 'v0', b: 'v:c', ha: [0, 0, 0], hb: [0, 0, 0] },
        'seg:1': { id: 'seg:1', a: 'v:c', b: 'v2', ha: [0, 0, 0], hb: [0, 0, 0] },
        sUp:     { id: 'sUp',   a: 'v:c', b: 'v3', ha: [0, 0, 0], hb: [0, 0, 0] },
        sDn:     { id: 'sDn',   a: 'v:c', b: 'v4', ha: [0, 0, 0], hb: [0, 0, 0] },
      },
      freeHandles: { 'v:c': { in: [-1, 0, 0], out: [1, 0, 0] } },
    };
    const selSession = await freshBrowserCore(), selKinds = selSession.creationCatalog().sessionKinds;
    const selComp = (mode, targetKind, components, spObj, meshMeta) => {
      const h = selSession.editorSession(), g = 'ab'.repeat(16);
      const kindId = targetKind === 'none' ? selKinds.get('group') : selKinds.get(targetKind);
      assert.equal(selSession.editorSessionHost(h, 10, {
        sectionMask: 4, flags: 1,
        entities: [{ guid: g, kind: kindId, name: 'Target', meshIndex: meshMeta ? 0 : null }]
      }, H.values).ok, true);
      if (meshMeta) {
        selSession.editorSessionMeshMeta(h, 0, [{ meshIndex: 0, vertexCount: meshMeta.vertexCount, triCount: meshMeta.triangleCount }]);
      }
      let step = selSession.editorSessionExec(h, 0, { name: 'scene.select', args: { ids: [g], mode, components } }, H.values);
      let applied = null;
      while (step.status === 1) {
        const replies = step.requests.map(({ slot, kind, access, params }) => {
          if (access === 3) {
            return {
              slot, kind, ok: true,
              data: {
                editable: true, sourceId: g, cellsOk: true, cellCount: spObj.cellCount,
                vertices: Object.keys(spObj.data.vertices),
                segments: Object.keys(spObj.data.segments),
                freeHandles: Object.keys(spObj.data.freeHandles || {})
              }
            };
          }
          applied = params;
          return { slot, kind, ok: true, data: { ok: true } };
        });
        step = selSession.editorSessionExec(h, 1, { execId: step.execId, replies }, H.values);
      }
      return { ok: step.ok, applied };
    };
    const sv = selComp('vertex', 'spline', ['v0', 'h:seg:0:ha', 'free:v:c:in', 'v0'], { data: spData, cellCount: 0 }, null);
    assert.equal(sv.ok, true);
    assert.deepEqual(sv.applied.components, ['v0', 'h:seg:0:ha', 'free:v:c:in']);
    assert.equal(selComp('vertex', 'spline', ['v0', 'v:v0'], { data: spData, cellCount: 0 }, null).ok, false);
    const scOk = selComp('polygon', 'spline_patch', ['cell:1', 'cell:0'], { data: spData, cellCount: 2 }, null);
    assert.equal(scOk.ok, true);
    assert.deepEqual(scOk.applied.components, ['cell:1', 'cell:0']);
    assert.equal(selComp('polygon', 'spline_patch', ['cell:+0'], { data: spData, cellCount: 2 }, null).ok, false);
    assert.equal(selComp('vertex', 'none', [], null, null).ok, false);
    assert.equal(selComp('edge', 'mesh', [], null, { vertexCount: 4, triangleCount: 2 }).ok, false);
    const mv = selComp('vertex', 'mesh', [3, 0, 3], null, { vertexCount: 4, triangleCount: 2 });
    assert.equal(mv.ok, true);
    assert.deepEqual(mv.applied.components, [3, 0]);
    assert.equal(selComp('vertex', 'mesh', [1, -1], null, { vertexCount: 4, triangleCount: 2 }).ok, false);

    // 2. planModeSwitch (spline Edge->Vertex endpoint conversion, zero bounds flash)
    const sw = core.planModeSwitch('edge', 'vertex', 'components', 'spline', true, false, true, spData, new Set(['seg:0', 'seg:1']));
    assert.equal(sw.nextMode, 'vertex');
    assert.equal(sw.convertSplineEdgeToVerts, true);
    assert.equal(sw.flashObjectBounds, false);
    assert.deepEqual(sw.vertices, ['v0', 'v:c', 'v2']);

    // 3. mergeSelectionKeys, invertSelectionIndices, splineConnected, splineLoop
    assert.deepEqual([...core.mergeSelectionKeys(['a', 'b', 'c'], ['b', 'd'], 'toggle')], ['a', 'c', 'd']);
    assert.deepEqual([...core.mergeSelectionKeys(['a', 'b'], ['b', 'b'], 'toggle')], ['a', 'b']);
    assert.equal(core.invertSelectionIndices('object', 4, [0]).applied, false);
    const inv = core.invertSelectionIndices('vertex', 4, [1, 3]);
    assert.equal(inv.applied, true);
    assert.deepEqual(inv.indices, [0, 2]);
    const conn = core.splineConnected('edge', spData, [], ['v0']);
    assert.deepEqual([...conn], ['seg:0', 'seg:1', 'sUp', 'sDn']);
    const loop = core.splineLoop(spData, 'seg:0');
    assert.deepEqual(loop.edges, ['seg:0', 'seg:1']);
    assert.deepEqual(loop.vertices, ['v0', 'v:c', 'v2']);
    // 4. viewportSelPolicy (gizmoEligibility, gizmoPress, clickStackAndMiss, validateSelectionRect)
    const gHard = core.gizmoEligibility({ mode: 'vertex', scope: 'components', hasBounds: true, boundsDegenerate: true, isSpline: true, selectedControlCount: 1, loneSplineHasTangents: false, lastGizmoOp: 2 });
    assert.equal(gHard.visible, true);
    assert.equal(gHard.singleControl, true);
    assert.equal(gHard.allowScale, false);
    assert.equal(gHard.resolvedViewDragOp, 0);
    const gTan = core.gizmoEligibility({ mode: 'vertex', scope: 'components', hasBounds: true, boundsDegenerate: true, isSpline: true, selectedControlCount: 1, loneSplineHasTangents: true, lastGizmoOp: 2 });
    assert.equal(gTan.singleControl, false);
    assert.equal(gTan.allowScale, true);
    assert.equal(gTan.resolvedViewDragOp, 2);
    assert.equal(core.gizmoPress('scale0', false, false), 'scale');
    assert.equal(core.gizmoPress('move01', false, false), 'controls');
    assert.equal(core.clickStackAndMiss({ x: 100, y: 100, prevX: 106, prevY: 105, hasPrev: true, cameraSame: true, sceneSame: true, selectionSame: true, objectMode: true, isReplaceOp: true }).advanceClickStack, true);
    assert.equal(core.clickStackAndMiss({ x: 100, y: 100, prevX: 110, prevY: 105, hasPrev: true, cameraSame: true, sceneSame: true, selectionSame: true, objectMode: true, isReplaceOp: true }).advanceClickStack, false);
    assert.equal(core.validateSelectionRect(10, 20, 100, 200, 0, 0, 500, 500), 0);
    assert.equal(core.validateSelectionRect(100, 20, 10, 200, 0, 0, 500, 500), 10);
    assert.equal(core.validateSelectionRect(-1, 20, 100, 200, 0, 0, 500, 500), 11);

    // 5. Raw ABI malformed/null guards
    assert.equal(ex.frame_wasm_comp_mode_switch_v1(0, 0), 0);
    assert.equal(ex.frame_wasm_comp_set_op_v1(0, 99, 0, 0), 0);
    const ids = new Uint32Array([0xffffffff, 1, 0, 0, 1, 0xfffffffe, 3, 0xfffffffe]);
    const p = ex.frame_wasm_alloc(ids.byteLength);
    try {
      new Uint32Array(api.memory.buffer, p, ids.length).set(ids);
      const h = ex.frame_wasm_comp_set_op_v1(1, 2, p, ids.byteLength);
      assert.ok(h, 'sparse connected selection accepts the full ID range');
      try {
        assert.equal(ex.frame_wasm_bytes_len(h), 16);
        assert.deepEqual([...new Uint32Array(api.memory.buffer, ex.frame_wasm_bytes_ptr(h), 4)], [1, 2, 3, 0xfffffffe]);
      } finally { ex.frame_wasm_bytes_free(h); }
      assert.equal(ex.frame_wasm_comp_set_op_v1(1, 2, p, ids.byteLength - 4), 0, 'truncated adjacency');
      new Uint32Array(api.memory.buffer, p, 2).set([0xffffffff, 0]);
      assert.equal(ex.frame_wasm_comp_set_op_v1(1, 1, p, 8), 0, 'inversion exceeding the WASM address space');
      assert.equal(ex.frame_wasm_comp_set_op_v1(0, 3, p, 8), 0, 'truncated loop positions');
    } finally { ex.frame_wasm_free(p); }
    assert.equal(ex.frame_wasm_viewport_sel_policy_v1(99, 0, 0) >>> 0, 0xffffffff);
    return { loopEdges: loop.edges.length, resolvedVerts: sv.applied.components.length };
  });

  await check('U5a portable materials, appearance, patch surfaces, UV and normal-map WASM ABI', async () => {
    const core = await loadActualBrowserFrameWasmCore(), ex = api.exports;
    {
      const click=(base,slot,shift=false,ctrl=false)=>core.materialSelection(8,0,new Set(base),3,3,slot,shift,ctrl);
      const added=click([0,3],5,true,true);
      assert.deepEqual([...added.members],[3,4,5]);
      assert.deepEqual([added.active,added.anchor],[5,5]);
      const toggled=click([3,5],5,false,true);
      assert.deepEqual([...toggled.members],[3]);
      assert.deepEqual([toggled.active,toggled.anchor],[5,5]);
      const grid={columns:3,left:2,top:-80,cardWidth:63,cardHeight:82,x:1,y:5,px:160,py:104,width:193,height:166};
      const many=core.materialSelection(8,0,added.members,5,5,null,false,true,grid);
      assert.deepEqual([...many.members],[3,4,5,6,7]);
      assert.deepEqual([many.active,many.anchor],[3,5]);
      const zero=core.materialSelection(8,-1,new Set(),3,3,0,false,false);
      assert.deepEqual([...zero.members],[0]);
      assert.throws(()=>click([],0),/Invalid material selection/);
      assert.throws(()=>core.materialSelection(1,-1,[0,0],0,0,0,false,false),/Invalid material selection/);
      assert.deepEqual([...core.materialSelection(1,-1,new Set(),0,0,null,false,false,{...grid,top:1}).members],[0]);
      assert.throws(()=>core.materialSelection(8,0,new Set(),1,1,null,false,false,{...grid,left:Infinity}),/Invalid material selection/);
      assert.equal(ex.frame_wasm_material_select_v1(0,1,0,0,1)>>>0,0xffffffff);
      const wide=core.materialSelection(8195,0,new Set([3]),3,3,8194,true,false);
      assert.equal(wide.members.size,8192);
      assert.deepEqual([[...wide.members][0],wide.active],[3,8194]);
      const scope=mode=>[...core.materialSelection(6,0,new Set([4,0,2,99]),3,3,null,false,false,null,mode).members];
      assert.deepEqual(scope('all'),[1,2,3,4,5]);
      assert.deepEqual(scope('selected'),[2,4]);
      for(const [key,command] of [['c','copy'],['v','paste'],['d','duplicate'],['a','all']]){
        assert.equal(core.materialShortcut(key,true,true,false),command);
        assert.equal(core.materialShortcut(key,true,false,false),null);
      }
      assert.equal(core.materialShortcut('delete',false,false,true),'delete');
      assert.equal(core.materialShortcut('backspace',false,true,false),null);
      assert.equal(core.materialShortcut('.',false,true,true),null);
      assert.deepEqual(core.materialInsert(9,null,8,3),{first:1,names:['mat9','mat10','mat11']});
      assert.deepEqual(core.materialInsert(9,5,4294967296,1),{first:5,names:['mat4294967297']});
      assert.deepEqual(core.materialInsert(0,null,0,1),{first:0,names:['mat1']});
      assert.equal(ex.frame_wasm_material_insert_v1(0,0,0,0,2)>>>0,0xffffffff);
    }

    // 0. Legacy U5 exports retired
    assert.equal(ex.frame_wasm_material_texture, undefined, 'legacy frame_wasm_material_texture retired');
    assert.equal(ex.frame_wasm_material_aliases, undefined, 'legacy frame_wasm_material_aliases retired');

    // 1. materialNumericOptions, material.create, validateMaterialRename, material.texture, materialTexture
    const iorOpt = core.materialNumericOptions('ior');
    assert.equal(iorOpt.valid, true);
    assert.equal(iorOpt.min, 1);
    assert.equal(iorOpt.max, 4);
    assert.equal(core.materialNumericOptions('nonexistent').valid, false);
    const matBridge = await freshBrowserCore(), matH = matBridge.editorSession();
    const runMatCreate = args => {
      let step = matBridge.editorSessionExec(matH, 0, { name: 'material.create', args }, H.values), applied = null;
      while (step.status === 1) {
        step = matBridge.editorSessionExec(matH, 1, {
          execId: step.execId,
          replies: step.requests.map(({ slot, kind, params }) => {
            applied = params;
            return { slot, kind, ok: true, data: { id: 1, uid: 'm'.repeat(32), name: params.name } };
          })
        }, H.values);
      }
      return { ok: step.ok, error: step.message || '', applied };
    };
    const mcApi = runMatCreate({ params: { roughness: 42, metallic: 75 } });
    assert.equal(mcApi.ok, true);
    assert.equal(mcApi.applied.name, 'Material');
    assert.equal(mcApi.applied.values[4], 42);
    assert.equal(mcApi.applied.values[5], 75);
    assert.equal(runMatCreate({ name: 'Bad', params: { rough: 500 } }).ok, false);
    const mrOk = core.validateMaterialRename('  Chrome  ', false);
    assert.equal(mrOk.status, 0);
    assert.equal(mrOk.name, 'Chrome');
    assert.equal(core.validateMaterialRename('Default2', true).status, 3);
    assert.equal(core.validateMaterialRename('   ', false).status, 1);
    assert.equal(core.validateMaterialRename('\u00A0\u2003', false).status, 1);
    assert.equal(core.validateMaterialRename('bad\ud800', false).status, 1);
    assert.equal(runMatCreate({ name: 'bad\ud800' }).ok, false);
    const runMatTex = (slotName, channel) => {
      const mUid = 'a'.repeat(32), aUid = 'b'.repeat(32);
      const args = channel !== undefined
        ? { material: mUid, slot: slotName, asset: aUid, channel }
        : { material: mUid, slot: slotName, remove: true };
      let step = matBridge.editorSessionExec(matH, 0, { name: 'material.texture', args }, H.values), applied = null;
      while (step.status === 1) {
        step = matBridge.editorSessionExec(matH, 1, {
          execId: step.execId,
          replies: step.requests.map(({ slot, kind, params }) => {
            if (params?.phase === 'query') {
              return { slot, kind, ok: true, data: { materials: [{ uid: mUid, name: 'M', isDefault: false, hasUv: true }], assetExists: true } };
            }
            applied = params;
            return { slot, kind, ok: true, data: { material: mUid, assets: Array(8).fill(null) } };
          })
        }, H.values);
      }
      return { ok: step.ok, applied };
    };
    assert.equal(runMatTex('roughness').applied.slotIndex, 4);
    assert.equal(runMatTex('4').applied.slotIndex, 4);
    assert.equal(runMatTex('color').applied.slotIndex, 0);
    assert.equal(runMatTex('bad').ok, false);
    assert.equal(runMatTex('roughness', 'g').applied.channel, 1);
    assert.equal(runMatTex('roughness', 'z').ok, false);

    const m0 = {};
    core.materialTexture(m0, 'normalAsset', 'texNorm', null, 0);
    assert.equal(m0.normalAsset, 'texNorm');
    assert.equal(m0.bump, 100);
    core.materialTexture(m0, 'normalAsset', null, null, 0);
    assert.equal(m0.normalAsset, undefined);

    // The registered validator normalizes typed material rows in borrowed batches.
    {
      const defaults=runMatCreate({name:'Hash'}).applied.values;
      const row=(...tail)=>({value:Float64Array.from([...defaults.slice(0,17),...tail])});
      const unchanged=row(1.5,27,3),original=unchanged.value;
      const rows=Array.from({length:3073},(_,i)=>i%2?row(2,1.5,2,4):row(20,1.7,20,4));
      core.normalizeHashMaterials([unchanged,...rows]);
      assert.equal(unchanged.value,original);
      for(let i=0;i<rows.length;i++)assert.deepEqual([...rows[i].value.slice(17)],i%2?[2,1.5,2]:[1.7,40,4]);
      for(const [index,invalid] of [[0,361],[1,NaN],[3,-1],[7,Infinity],[8,1.5],[12,4],[16,0],[17,0],[19,0]]){
        const bad=row(1.5,0,1);bad.value[index]=invalid;
        assert.throws(()=>core.normalizeHashMaterials([unchanged,bad]),/Invalid HASH material parameters/);
      }
      const extremes=row(4,100,2**-149);
      extremes.value[3]=100*3.4028234663852886e38;extremes.value[15]=-extremes.value[3];
      core.normalizeHashMaterials([extremes]);
      assert.equal(ex.frame_wasm_material_validate_v1(5,0,176),0);
      assert.equal(ex.frame_wasm_material_validate_v1(5,0,0),0);
    }
    // Long but structurally complete packets reach ordinary field validation.
    {
      const unknown=Object.fromEntries(Array.from({length:257},(_,i)=>['unused'+i,1]));
      const rejected=runMatCreate({name:'Fields',params:unknown});
      assert.equal(rejected.ok,false);
      assert.match(rejected.error,/Invalid material parameter: unused0/);
      const invalid=runMatCreate({name:'Partial',params:{roughness:35,metallic:80,ior:true,rough:92,ignored:1}});
      assert.equal(invalid.ok,false);
      assert.equal(invalid.error,'Invalid material parameter: ior');
      const clean=runMatCreate({name:'Clean'});
      assert.equal(clean.ok,true);assert.equal(clean.error,'');
      assert.equal(clean.applied.values[4],50);assert.equal(clean.applied.values[5],0);
    }
    // The session transfers the HASH fields grouped as Float64 then u32.
    {
      const bridge=await freshBrowserCore(),handle=bridge.editorSession();
      const full={uid:'a'.repeat(32),name:'Mø',h:220.125,s:3,l:10,emm:300,rough:46,metal:22,opac:17.5,bump:35,
        alphaCutoff:55,aoStrength:12.5,heightBump:-15,normalY:-1,ior:2.42,sss:37,sssRadius:.001,
        opacityChannel:3,roughChannel:1,metalChannel:2,aoChannel:0,alphaMode:2,isRuntimeExternal:true};
      const sparse={uid:'b'.repeat(32),name:'Default'};
      const sent=bridge.editorSessionHost(handle,10,{sectionMask:16,materials:[full,sparse]},H.values);
      assert.equal(sent.ok,true);
      const out=bridge.editorSessionHost(handle,9,{domainMask:32,flags:1,slots:[]},H.values);
      assert.equal(out.ok,true);assert.equal(out.materials.length,2);
      const [first,last]=out.materials;
      for(const [key,value] of Object.entries(full))assert.equal(first[key],value,key);
      assert.equal(first.mapAssets.length,8);assert.equal(first.mapGuids.length,8);
      assert.equal(last.uid,sparse.uid);assert.equal(last.isDefault,false);
      assert.equal(last.l,50);assert.equal(last.rough,50);assert.equal(last.opacityChannel,4);
      assert.equal(last.ior,1.5);assert.equal(last.sssRadius,1);
    }
    // 2. Shelf aliases, auto-split, cleanup plan & effective material chains
    const mats = [{ l: 20 }, { l: 20 }, { l: 90 }];
    for (const name of ['ARM.png','tile.ORM-2.jpg','rock_Arm_ao','a ORM b','石_oRm.jpeg']) assert(core.packedMaterialName(name));
    for (const name of ['', 'warm.png','normal.dds','armature.png','xORM.png']) assert(!core.packedMaterialName(name));
    const {remap:aliases} = core.materialCleanupPlan(mats, 0xffffffff, null, () => '', [0, 1, 2]);
    const late = core.materialCleanupPlan([...mats,mats[1]],3,new Set([1,2]),()=>0);
    assert.deepEqual([...late.remap],[[0,3],[1,3]]);
    assert.deepEqual([...late.toDelete],[0,1]);
    const live = core.materialCleanupPlan(mats,0xffffffff,new Set([1,2]),()=>0);
    assert.deepEqual([...live.remap],[[0,1]]);
    assert.deepEqual([...live.toDelete],[0]);
    assert.equal(aliases.get(1), 0);
    assert.equal(core.materialShouldAutoSplit({ isDefault: true, hasTargetOwner: true, hasTargetTag: true, userCount: 1, targetCount: 1 }), true);
    assert.equal(core.materialShouldAutoSplit({ isDefault: false, hasTargetOwner: true, hasTargetTag: true, userCount: 2, targetCount: 1 }), true);
    assert.equal(core.materialShouldAutoSplit({ isDefault: false, ongoingEdit: true, hasTargetOwner: true, hasTargetTag: true, userCount: 2, targetCount: 1 }), false);
    const cleanup = core.materialCleanupPlan(mats, 0, new Set([0, 1]), () => '');
    assert.equal(cleanup.remap.get(1), 0);
    assert.equal(cleanup.toDelete.has(1), true);
    assert.equal(cleanup.toDelete.has(2), true);
    assert.equal(cleanup.toDelete.has(0), false);
    const eff = core.resolveEffectiveMaterials([
      { parentIdx: null, replicaSourceIdx: null, hasOwn: true, hasUnmasked: true },
      { parentIdx: 0, replicaSourceIdx: null, hasOwn: false, hasUnmasked: false },
      { parentIdx: null, replicaSourceIdx: 0, hasOwn: false, hasUnmasked: false },
      { parentIdx: 4, replicaSourceIdx: null, hasOwn: false, hasUnmasked: false },
      { parentIdx: 3, replicaSourceIdx: null, hasOwn: false, hasUnmasked: false },
    ]);
    assert.deepEqual(eff.map(r => [r.kind, r.sourceRow]), [[1, 0], [3, 0], [2, 0], [0, 0xffffffff], [0, 0xffffffff]]);

    // 3. Patch cell keys, tag resolution, cells arg, prototype guard & diagnoseMaterials
    assert.deepEqual(core.canonicalPatchCellKeys([['s2', 's0', 's1']]), ['s0,s1,s2']);
    const cKeys = ['instA|e0,instA|e1', 'instB|e0,instB|e1', 'src|u0,src|u1'];
    const tagRes = core.resolvePatchTagCells(cKeys, { Top: { cells: [0], cellKeys: [] } }, { surface: 'Top', surfaces: ['MissingS'], cells: [], cellKeys: ['missing,k'] });
    assert.deepEqual(tagRes.cellIndices, [0]);
    assert.deepEqual(tagRes.missingSurfaces, ['MissingS']);
    assert.deepEqual(tagRes.missingKeys, ['missing,k']);
    const tagOob = core.resolvePatchTagCells(cKeys, {}, { surface: '', surfaces: [], cells: [99], cellKeys: [] });
    assert.deepEqual(tagOob.outOfRangeCells, [99]);
    const patchGuid = 'c1'.repeat(16), matKinds = matBridge.creationCatalog().sessionKinds;
    assert.equal(matBridge.editorSessionHost(matH, 10, {
      sectionMask: 4, flags: 1,
      entities: [{ guid: patchGuid, kind: matKinds.get('spline_patch'), name: 'PatchA' }]
    }, H.values).ok, true);
    const runMatSurfaceSet = (name, cells, keys = cKeys) => {
      let step = matBridge.editorSessionExec(matH, 0, {
        name: 'material.surfaces', args: { id: patchGuid, action: 'set', name, cells }
      }, H.values), applied = null;
      while (step.status === 1) {
        step = matBridge.editorSessionExec(matH, 1, {
          execId: step.execId,
          replies: step.requests.map(({ slot, kind, params }) => {
            if (params?.phase === 'query') {
              return { slot, kind, ok: true, data: { cellKeys: keys, ranges: keys.map((_, i) => [i * 2, 2]), namedSurfaces: [] } };
            }
            applied = params;
            return { slot, kind, ok: true, data: { ok: true } };
          })
        }, H.values);
      }
      return { ok: step.ok, applied };
    };
    const argRes = runMatSurfaceSet('Shell Cap', [2, 'instA|e0,instA|e1']);
    assert.equal(argRes.ok, true);
    assert.deepEqual(argRes.applied.cells, [0, 2]);
    for (const badName of ['bad\ud800', '__proto__', 'constructor', 'prototype', '   ']) {
      assert.equal(runMatSurfaceSet(badName, [0]).ok, false);
    }
    assert.equal(runMatSurfaceSet('Overflow', [2 ** 64], ['a,b']).ok, false);
    const diag = core.diagnoseMaterials([{
      hash: '1'.repeat(32), name: 'PatchA', hasMesh: true, triangleCount: 4, cellKeys: cKeys,
      surfaces: [{ name: 'Top', cells: [0], cellKeys: [] }],
      tags: [
        { uid: 't0', validMaterial: false, hasPersistentCells: false, surface: '', surfaces: [], cells: [], cellKeys: [], hasFaceMask: false, stalePatch: false, anyFaceOob: false, maskActualBytes: 0, maskTriangleCount: 0 },
        { uid: 't1', validMaterial: true, hasPersistentCells: true, surface: '', surfaces: ['MissingS'], cells: [], cellKeys: ['bad,k'], hasFaceMask: false, stalePatch: false, anyFaceOob: false, maskActualBytes: 0, maskTriangleCount: 0 },
        { uid: 't2', validMaterial: true, hasPersistentCells: false, surface: '', surfaces: [], cells: [], cellKeys: [], hasFaceMask: true, stalePatch: true, anyFaceOob: false, maskActualBytes: 4, maskTriangleCount: 4 }
      ]
    }]);
    assert.equal(diag.ok, false);
    assert.equal(diag.warningCount, 4);

    // 4. diagnostics.appearance via WasmDocumentSession (tail-bit masking + SHA-256 + samples)
    const runAppDiag = (args, queryReply) => {
      let step = matBridge.editorSessionExec(matH, 0, {
        name: 'diagnostics.appearance', args: { id: patchGuid, ...args }
      }, H.values);
      while (step.status === 1) {
        step = matBridge.editorSessionExec(matH, 1, {
          execId: step.execId,
          replies: step.requests.map(({ slot, kind }) => ({ slot, kind, ok: true, data: queryReply }))
        }, H.values);
      }
      return step;
    };
    const uvArr = Float32Array.of(0, 0, 1, 0, 0.5, 1, 0.25, 0.25, 0.75, 0.25, 0.5, 0.75);
    const appStep = runAppDiag({ corners: [0, 5], faces: [0, 1] }, {
      cornerCount: 6, triangleCount: 2, uv: uvArr,
      tags: [
        { tagUid: 'tA', materialUid: 'mA', hasMask: true, words: Uint32Array.of(0xffffffff) },
        { tagUid: 'tB', materialUid: 'mB', hasMask: false, words: new Uint32Array(0) }
      ]
    });
    assert.equal(appStep.ok, true, appStep.message);
    const app = appStep.data;
    assert.equal(app.uv.corners, 6);
    assert.equal(app.uv.sha256.length, 64);
    assert.deepEqual(app.uv.samples[1], { corner: 5, value: [0.5, 0.75] });
    assert.equal(app.materials[0].triangles, 2);
    assert.equal(app.materials[1].triangles, 2);

    // 5. UV plans & CSS template colors (via uv.renderTemplate) & normalMapSettings
    const uvPositions=Float32Array.of(0,0,0,1,0,0,0,1,0),uvIndices=Uint32Array.of(0,1,2);
    const uw=core.uvUnwrapMesh(uvPositions,uvIndices,'planar','z',.02,2);
    assert.deepEqual(uw.uv,Float32Array.of(.02,.98,1.94,.98,.02,-.94));
    assert.deepEqual(core.uvUnwrapMesh(uvPositions,uvIndices,' Planar ','Z',.02,2),uw);
    assert.throws(()=>core.uvUnwrapMesh(uvPositions,uvIndices,'invalid','z',.02,2),/projection/);
    const uvProbe = Float64Array.of(0,0,1,1);
    core.uvTransform(uvProbe, {translate:[.1,-.2],scale:2,flipU:true,rotate:30,pivot:[.5,.5]});
    const halfRoot = Math.sqrt(3)/2;
    [.6+halfRoot+.5, .3+.5-halfRoot, .6-halfRoot-.5, .3-.5+halfRoot].forEach((value,i)=>
        assert.ok(Math.abs(uvProbe[i]-value)<1e-14,'Scalar UV scale, flip, pivot, rotation and translation'));
    const runUvTpl = args => {
      const step = matBridge.editorSessionExec(matH, 0, {
        name: 'uv.renderTemplate', args: { id: patchGuid, ...args }
      }, H.values);
      if (step.status === 1) {
        const q = step.requests[0].params;
        matBridge.editorSessionExec(matH, 2, { execId: step.execId }, H.values);
        return { ok: true, params: q };
      }
      return { ok: step.ok, params: null };
    };
    const tpl = runUvTpl({ width: 512, height: 512, lineWidth: 1.5, background: 'rgb(10 20 30 / 50%)', lineColor: '#0f8' });
    assert.equal(tpl.ok, true);
    assert.equal(tpl.params.lineColorRgba >>> 0, 0xff88ff00);
    assert.equal(tpl.params.backgroundRgba & 0xff, 10);
    assert.equal(runUvTpl({ width: 512, height: 512, background: 'not-a-color', lineColor: '#fff' }).ok, false);
    const patchFill = [{sides:4}, {sides:4}], patchLoop = [[0,0],[1,0],[1,1],[0,1]];
    const patchMask = (next, previous, explicit = true) =>
      core.uvPatchChanges(patchFill, [0,1], next, previous, explicit);
    assert.equal(patchMask([patchLoop, patchLoop], [patchLoop, patchLoop]), null);
    assert.deepEqual(Array.from(patchMask([patchLoop, patchLoop], [patchLoop, null])), [0,1]);
    assert.equal(patchMask([patchLoop, null], [patchLoop, null], false), null);
    assert.throws(() => patchMask([patchLoop, []], [null, null]), /corner count/);
    assert.throws(() => patchMask([patchLoop, [[1e40,0], ...patchLoop.slice(1)]], [null, null]), /Float32/);
    const nmPreset = core.normalMapSettings('textures/tex-01.png', null, 0, 0);
    assert.equal(nmPreset.presetIndex, 1);
    const ramp = new Uint8Array(128 * 128 * 4);
    for (let y = 0; y < 128; y++) for (let x = 0; x < 128; x++) {
      const v = Math.round((x * 255) / 127), o = (y * 128 + x) * 4;
      ramp[o] = v; ramp[o + 1] = v; ramp[o + 2] = v; ramp[o + 3] = 255;
    }
    const nmRamp = core.normalMapSettings('custom/ramp.png', ramp, 128, 128);
    assert.ok(nmRamp.range[0] > 0 && nmRamp.range[0] < 0.05 && nmRamp.range[1] > 0.95 && nmRamp.range[1] <= 1);

    assert.equal(runAppDiag({ corners: [0xfffffffe], faces: [0] }, {
      cornerCount: 0xffffffff, triangleCount: 1, uv: null, tags: []
    }).ok, true);
    const materialPacket = ex.frame_wasm_alloc(64);
    try {
      const packet = new Uint32Array(api.memory.buffer, materialPacket, 16);
      assert.equal(ex.frame_wasm_color(2, 0, 0, 0, materialPacket, 0x80000000), 0);
      assert.equal(ex.frame_wasm_color(3, 0, 0, 0, materialPacket + 1, 0), 0);
      assert.equal(ex.frame_wasm_color(4, 0, 0, 0, materialPacket, 0), 0);
      packet.set([4, 4, 0x10000000, 0, 0, 0]);
      assert.equal(ex.frame_wasm_uv_patch(materialPacket, 24, 1, 1), 0);
      assert.equal(ex.frame_wasm_uv_patch(materialPacket + 4, 24, 1, 1), 0);
      assert.equal(ex.frame_wasm_uv_patch(materialPacket, 24, 0xffffffff, 1), 0);
      packet.set([0xffffffff, 0]);
      assert.equal(ex.frame_wasm_material_shelf_plan_v1(2, materialPacket, 8), 0);
      packet.set([0,0,0,0]);
      assert.equal(ex.frame_wasm_material_shelf_plan_v1(0, materialPacket, 12), 0);
      assert.equal(ex.frame_wasm_material_shelf_plan_v1(2, materialPacket + 1, 8), 0);
      packet.set([0xffffffff, 0]);
      assert.equal(ex.frame_wasm_material_tags_plan_v1(4, materialPacket, 8), 0);
      assert.equal(ex.frame_wasm_normal_map_settings_v1(0, 0, materialPacket, 0xffffffff, 0xffffffff, materialPacket), -1);
    } finally { ex.frame_wasm_free(materialPacket); }

    // 6. Malformed/null guards on U5a exports
    assert.equal(ex.frame_wasm_material_validate_v1(99, 0, 0), 0);
    assert.equal(ex.frame_wasm_material_tags_plan_v1(99, 0, 0), 0);
    assert.equal(ex.frame_wasm_material_shelf_plan_v1(99, 0, 0), 0);
    assert.equal(ex.frame_wasm_uv_patch(0, 0, 0, 0), 0);
    assert.equal(ex.frame_wasm_normal_map_settings_v1(0, 0, 0, 0, 0, 0), -1);
    return { warnings: diag.warningCount, uvSha256: app.uv.sha256.slice(0, 12), preset: nmPreset.presetIndex };
  });

  await check('U4n portable replica graph, relative frames, cofactor measure, dirty closure, batch ObjectFrame & pick ABI', async () => {
    const core = await loadActualBrowserFrameWasmCore(), ex = api.exports;
    for (const name of [
      'frame_wasm_relative_frame_v1',
      'frame_wasm_surface_cofactor_v1',
      'frame_wasm_replica_dirty_v1',
      'frame_wasm_replica_plan_v1',
      'frame_wasm_symmetry_placements',
      'frame_wasm_pack_object_frames_v1',
      'frame_wasm_replica_pick_v1'
    ]) assert.equal(typeof ex[name], 'function', 'Missing U4n WASM export ' + name);

    const T = (x, y, z) => Float64Array.of(1,0,0,0, 0,1,0,0, 0,0,1,0, x,y,z,1);
    const tiny = 2 ** -30;
    // 1. Batched LCA-cancelling relativeFrames at 10 km + Cloner parent boundary
    const rels = core.relativeFrames([
      { parent: 0xffffffff, type: "group", flags: 0, local: T(1e7, -2e7, 3e7), world: T(1e7, -2e7, 3e7) },
      { parent: 0, type: "mesh", flags: 0, local: T(10 + tiny, 0, 0), world: T(1e7 + 10 + tiny, -2e7, 3e7) },
      { parent: 0, type: "mesh", flags: 0, local: T(10, 0, 0), world: T(1e7 + 10, -2e7, 3e7) },
      { parent: 0, type: "cloner", flags: 0, local: T(500, 0, 0), world: T(1e7 + 500, -2e7, 3e7) },
      { parent: 3, type: "mesh", flags: 0, local: T(7, 8, 9), world: T(7, 8, 9) }
    ], [[1, 2], [4, 0xffffffff]]);
    assert.equal(rels.length, 2);
    assert.ok(Math.abs(rels[0][12] - tiny) < 1e-12, '10 km LCA cancellation failed: ' + rels[0][12]);
    assert.deepEqual([rels[1][12], rels[1][13], rels[1][14]], [7, 8, 9]);

    const pending = [{type:"render"}, {parent:0,local:T(10+tiny,0,0)}, {parent:0,local:T(10,0,0)},
      {parent:0,flags:32,sourceSlot:4}, {pivot:T(5,0,0)}, {type:"render",parent:4}];
    const reads = [], world = i => {
      reads.push(i);
      core.surfaceCofactor(T(7,8,9)); // World evaluation can reuse the host scratch.
      return T(i*10,0,0);
    };
    const constrained = core.relativeFrames(pending, [[1,2],[5,2,[3]]], true, world);
    assert.equal(constrained[0][12], tiny);
    assert.equal(constrained[1][12], (30-20)-5+(50-40));
    assert.deepEqual(reads.sort(), [2,3,4,5]);
    assert.ok(pending.every(row=>!row.world), 'Deferred evaluation leaves authoritative host rows untouched');
    const chain = Array.from({length:321}, (_,i)=>({sourceSlot:i+1,local:T(1,0,0),pivot:T(.25,0,0)}));
    const nested = core.relativeFrames(chain, [[320,null,Array.from({length:320},(_,i)=>i)]], true);
    assert.equal(nested[0][12], 1-320*.25, 'Remove all 320 nested source pivots once');
    assert.throws(()=>core.relativeFrames([{parent:1},{parent:0}], [[1,null]]), /Invalid affine parent/);
    assert.throws(()=>core.relativeFrames([{parent:1}], [[0,null]]), /Invalid affine parent/);

    // 2. surfaceCofactor at 1e160, 1e-160 and singular rejection
    const cHuge = core.surfaceCofactor(Float64Array.of(1e160,0,0,0, 0,2e160,0,0, 0,0,1e160,0, 0,0,0,1));
    assert.equal(cHuge.valid, true);
    assert.ok(Math.abs(cHuge.invariants[0] - 1) < 1e-12 && Math.abs(cHuge.invariants[1] - 0.5) < 1e-12);
    const cTiny = core.surfaceCofactor(Float64Array.of(1e-160,0,0,0, 0,1e-160,0,0, 0,0,2e-160,0, 0,0,0,1));
    assert.equal(cTiny.valid, true);
    assert.ok(Math.abs(cTiny.invariants[2] - 0.5) < 1e-12);
    assert.equal(core.surfaceCofactor(Float64Array.of(1,0,0,0, 0,0,0,0, 0,0,1,0, 0,0,0,1)).valid, true);
    assert.equal(core.surfaceCofactor(Float64Array.of(1,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,1)).valid, false);

    // 3. Production visibility transport, source independence and nested Cloner families.
    const fan = [{id:0,type:'group'},{id:1,type:'mesh',parent:0}];
    for (let id=2;id<5002;id++) fan.push({id,type:'instance',params:{object:0}});
    const affected = (rows,ids,transforms=false) => core.replicaDirtyOwners(rows,ids.map(id=>rows[id]),id=>id,id=>rows[id],transforms);
    const groupScope=affected(fan,[0]), leafScope=affected(fan,[1]);
    assert.deepEqual(Array.from(groupScope.slice(0,2)), [1,1]);
    assert.equal(groupScope.slice(2).every(v=>v===0),true);
    assert.deepEqual(Array.from(leafScope.slice(0,2)), [2,1]);
    assert.equal(leafScope.slice(2).every(v=>v===4),true);
    const tree = [
      {id:0,type:'cloner'}, {id:1,type:'group',parent:0}, {id:2,type:'mesh',parent:1}, {id:3,type:'mesh',parent:0},
      {id:4,type:'cloner',params:{type:'object',object:2}},
      {id:5,type:'cloner',params:{type:'object',object:1}}
    ];
    assert.deepEqual(Array.from(affected(tree,[1])), [2,1,1,0,4,4]);
    assert.deepEqual(Array.from(affected(tree,[2])), [6,2,1,0,4,4]);
    assert.deepEqual(Array.from(affected(tree,[1,2])), [6,3,1,0,4,4]);
    assert.deepEqual(Array.from(affected(tree,[3])), [2,0,0,1,0,0]);
    const shapeRows=[
      {type:'group'}, {type:'spline',parent:0}, {type:'square',parent:0}, {type:'instance',params:{object:0}},
      {type:'spline_patch'}, {type:'instance',parent:4,params:{object:3}},
      {type:'instance',params:{object:4}}, {type:'sweep'}, {type:'instance',parent:7,params:{object:0}},
      {type:'extrude'}, {type:'instance',parent:9,params:{object:1}}, {type:'boolean'}
    ].map((r,id)=>({...r,id}));
    const changedShapes=()=>affected(shapeRows,[1],2);
    let shape=changedShapes();
    assert.equal(shape.firstPatch[1],4);
    assert.equal(shape.firstPatch[2],4);
    assert.deepEqual([1,2,4,6,7,9].map(i=>shape.scope[i]),[1,0,8,4,0,8]);
    const candidates=ids=>Array.from(affected(shapeRows,ids,true)).flatMap((v,i)=>v&24?[i]:[]);
    assert.deepEqual(candidates([0]),[4,9]);
    assert.deepEqual(candidates([3]),[4]);
    assert.deepEqual(candidates([6]),[]);
    assert.deepEqual(candidates([7]),[7]);
    shapeRows[3].enabled=false;
    shapeRows[9].parent=11;
    assert.deepEqual(candidates([0]),[9,11]);
    shape=changedShapes();
    assert.equal(shape.firstPatch[1],0xffffffff);
    assert.equal(shape.scope[4],0);
    assert.equal(shape.scope[11],16);
    shapeRows[3].enabled=true;
    shapeRows[3].params.object=5;
    assert.throws(changedShapes,/Invalid replica dependencies/);
    const movedFan=affected(fan,[0],true);
    assert.deepEqual(Array.from(movedFan.slice(0,2)),[1,1]);
    assert.equal(movedFan.slice(2).every(v=>v===4),true);
    assert.deepEqual(Array.from(affected(tree,[1],true)),[4,1,1,0,4,4]);
    tree.push({id:6,type:'symmetry'},{id:7,type:'instance',params:{object:0},parent:6});
    assert.deepEqual(Array.from(affected(tree,[2],true)),[4,0,1,0,4,4,4,4]);

    // 4. Production Symmetry expansion and a 250,500-placement Grid tail.
    const gridParams = { type:'matrix', 'spacing x':3, 'spacing y':0, 'spacing z':4 };
    const distribution = { grid:[501,1,500] };
    const family = { meshes:1, curves:0, faces:12, world:T(90000,40,-20), pivot:T(7,-9,2) };
    const empty = { meshes:0, curves:0, faces:0 };
    const layout = core.replicaPlan(empty, [family], distribution, gridParams);
    assert.equal(distribution.length, 250500);
    assert.deepEqual(layout, { meshes:250500, curves:0, faces:3006000 });
    assert.deepEqual(Array.from(family.basis.slice(12,15)), [-7,9,-2]);
    const other = { meshes:0, curves:1, faces:0, world:T(-1,2,3), pivot:T(-1,2,3) };
    other.world[0] = -2;
    const existing = { meshes:1, curves:3, faces:5 };
    assert.deepEqual(core.replicaPlan(existing,[family,other],{length:7},{type:'object'}),
        { meshes:5, curves:6, faces:53 });
    assert.deepEqual(Array.from(other.basis.slice(12,15)), [-2,-2,-3]);
    assert.throws(() => core.replicaPlan(empty,[family],{grid:[0xffffffff,2,1]},gridParams), /array length/);
    assert.throws(() => core.replicaPlan(empty,[family],{grid:[0xffffffff,1,1]},gridParams), /32-bit viewport IDs/);
    assert.throws(() => core.replicaPlan(empty,[family],{grid:[501,1,500]},
        {...gridParams,'spacing x':1e308}), /not finite/);
    assert.throws(() => core.replicaPlan(empty,[family],{length:11},{type:'radial', angle:1e308}), /not finite/);
    const next = core.clonerPlacements(gridParams, distribution, 250496, 1);
    const tail = Array.from({length:4}, () => next());
    assert.deepEqual(tail.map(m => m[12]), [741,744,747,750]);
    assert.ok(tail.every(m => m[14] === 998));
    const from = T(7,-11,23);
    from[0]=-2; from[4]=.375;
    const fused = core.clonerPlacements(gridParams, distribution, 250496, 1, from);
    for(const prior of tail){
      const composed = fused();
      assert.deepEqual(Array.from(composed.slice(12,15)),[prior[12]+7,prior[13]-11,prior[14]+23]);
      assert.equal(composed[0],-2);
      assert.equal(composed[4],.375);
    }
    from[12]=Infinity;
    assert.throws(()=>core.clonerPlacements(gridParams,distribution,250496,1,from)(),/not finite/);
    const symmetry = core.symmetryPlacements(3);
    assert.deepEqual(Array.from(symmetry, m => [m[0],m[5],m[10]]), [[1,1,1],[1,-1,1],[-1,1,1],[-1,-1,1]]);
    assert.equal(core.symmetryPlacements(0).length, 1);
    assert.equal(core.symmetryPlacements(7).length, 8);

    // 5. Actual ObjectFrame path, including identity, reflection, shear, display flags and reuse.
    const center = [1e7,-5e6,2.5e6], moved = T(1e7+0.25,-5e6-0.5,2.5e6+0.75);
    const first = {splineGenerated:true}, second = {splineHighlightActive:true}, reflected = T(0,0,0);
    reflected[0]=-2;
    reflected[4]=0.375;
    core.replicaPackObjectFrames(center, [[first,moved,0xffa34411],[second,reflected,0xff010203]]);
    assert.deepEqual(Array.from(first.frameFloats.slice(12,15)), [0.25,-0.5,0.75]);
    assert.deepEqual(Array.from(first.frameWords.slice(28)), [3,1,0,0]);
    assert.deepEqual(Array.from(second.frameWords.slice(28)), [3,0,0,1]);
    assert.equal(first.frameWords[19], 0xffa34411);
    assert.equal(second.frameWords[19], 0xff010203);
    assert.equal(second.frameInverse[4], 0.1875);
    assert.equal(second.frameFloats[16], 0.5);
    assert.equal(second.frameFloats[17], -0.1875);
    const previous = first.frameWorld, words = first.frameWords;
    core.replicaPackObjectFrames([0,0,0], [[first,T(0,0,0),0]]);
    assert.equal(first.posed, false);
    assert.equal(first.frameWords[28], 2);
    assert.equal(first.frameWords, words);
    assert.notEqual(first.frameWorld, previous);
    assert.equal(previous[12], moved[12]);
    const occW = Float64Array.of(-1,0,0,0, 0,1,0,0, 0,0,1,0, -20,30,0,1);
    const srcW = T(20, 30, 0);
    const pk = core.replicaPick(1, 2, occW, srcW);
    assert.equal(core.replicaPick(1, 2, occW, new Float64Array(16)), null);
    assert.equal(core.replicaPick(7, 0xffffffff, occW, srcW).selectedSlot, 7);
    assert.equal(pk.isSymmetry, true);
    assert.equal(pk.selectedSlot, 2);
    assert.equal(pk.matrix[0], -1);
    assert.ok(Math.abs(pk.matrix[12]) < 1e-12);

    // 6. Malformed/null guards on the replica ABI
    assert.equal(ex.frame_wasm_relative_frame_v1(0, 0, 0, 0) >>> 0, 0xffffffff);
    assert.equal(ex.frame_wasm_surface_cofactor_v1(0, 0), 0);
    assert.equal(ex.frame_wasm_replica_dirty_v1(0, 1, 1), 0);
    assert.equal(ex.frame_wasm_replica_dirty_v1(8, 0xffffffff, 1), 0);
    assert.equal(ex.frame_wasm_replica_plan_v1(0, 0, 0), 0);
    assert.equal(ex.frame_wasm_replica_plan_v1(8, 0xffffffff, 0), 0);
    assert.equal(ex.frame_wasm_replica_plan_v1(api.memory.buffer.byteLength - 12*8, 1, 2), 0);
    assert.equal(ex.frame_wasm_replica_pick_v1(api.memory.buffer.byteLength - 31*8, 1, 2), 0);
    assert.equal(ex.frame_wasm_symmetry_placements(3, 0), 0);
    assert.equal(ex.frame_wasm_pack_object_frames_v1(0, 1), 0);
    assert.equal(ex.frame_wasm_pack_object_frames_v1(8, 0xffffffff), 0);
    assert.equal(ex.frame_wasm_replica_pick_v1(0, 0, 0), 0);
    const unpublished={};
    assert.throws(() => core.replicaPackObjectFrames([0,0,0], [[unpublished,moved,0],[{},new Float64Array(16),0]]), /Singular|non-finite/i);
    assert.equal(unpublished.frameWorld, undefined);
    assert.throws(() => core.replicaPackObjectFrames([NaN,0,0], [[{},moved,0]]), /non-finite/i);
    return { clonerCopies:distribution.length, lastX:tail[3][12], lastZ:tail[3][14] };
  });

  await check('U4o portable spline ops, extrude, patch remap, mesh ops, clearance plan, stock batch & SOX1 inner ABI', async () => {
    const core = await loadActualBrowserFrameWasmCore(), ex = api.exports;
    for (const name of [
      'frame_wasm_spline_edit_plan_v1',
      'frame_wasm_spline_extrude_v1',
      'frame_wasm_patch_remap_v1',
      'frame_wasm_mesh_edit_plan_v1',
      'frame_wasm_clearance_plan_v1',
      'frame_wasm_clearance_measure_v1',
      'frame_wasm_doc_session_exec_v1'
    ]) assert.equal(typeof ex[name], 'function', 'Missing U4o WASM export ' + name);

    // 1. splineEditPlan: bevel, outline, tangents, tangentMenu, delete, lineCut, border
    const sq = {
      version: 4, next: 20, approximation: { angle: 10 },
      vertices: { v0: [0,0,0], v1: [100,0,0], v2: [100,0,100], v3: [0,0,100] },
      segments: {
        s0: { id: 's0', a: 'v0', b: 'v1', ha: [10,0,0], hb: [-10,0,0], sequence: 'q0' },
        s1: { id: 's1', a: 'v1', b: 'v2', ha: [0,0,0], hb: [0,0,0], sequence: 'q0' },
        s2: { id: 's2', a: 'v2', b: 'v3', ha: [0,0,0], hb: [0,0,0], sequence: 'q0' },
        s3: { id: 's3', a: 'v3', b: 'v0', ha: [0,0,0], hb: [0,0,0], sequence: 'q0' }
      },
      sequences: [{ id: 'q0', closed: true, first: 'v0', segments: ['s0','s1','s2','s3'] }],
      freeHandles: {},
      sourceCells: [{ loops: [[{ edge: 's0', reversed: false }, { edge: 's1', reversed: false }, { edge: 's2', reversed: false }, { edge: 's3', reversed: false }]] }]
    };
    assert.equal(core.splineEditPlan(sq, { op: 'bevel', size: 5, hasExplicitVertices: true, vertices: ['v0'], hasExplicitEdges: true, edges: ['s0'] }).status, 2);
    const bevPatch = core.splineEditPlan(sq, { op: 'bevel', size: 5, isPatchSurface: true });
    assert.equal(bevPatch.status, 0);
    assert.equal(bevPatch.curve, false);
    assert.equal(bevPatch.segments.length, 4);
    const bevSpline = core.splineEditPlan(sq, { op: 'bevel', size: 5, isPatchSurface: false, parentIsPatch: false });
    assert.equal(bevSpline.status, 0);
    assert.equal(bevSpline.curve, true);
    const outPlan = core.splineEditPlan(sq, { op: 'outline', distance: 10, selection: ['v0', 'v1'] });
    assert.equal(outPlan.status, 0);
    assert.deepEqual(outPlan.segments, ['s0']);
    const tanBad = core.splineEditPlan(sq, { op: 'tangents', action: 'smooth', vertices: ['v0'] });
    assert.equal(tanBad.status, 2);
    const tanMenu = core.splineEditPlan(sq, { op: 'tangentMenu', vertices: ['v0'], chosenVertices: ['v0'] });
    assert.equal(tanMenu.showSoft, true);
    assert.equal(tanMenu.showEqual, true);
    {
      const line = {vertices:{a:[0,0,0],b:[1,0,0]},segments:{edge:{a:'a',b:'b',ha:[1,0,0],boundary:true}},
        freeHandles:{a:{in:[0,1e-12,0],out:[0,0,0]}}};
      const menu = () => core.splineEditPlan(line, {op:'tangentMenu',vertices:['a'],chosenVertices:['a']});
      assert.equal(menu().showSoft, true);
      line.freeHandles.a.in[1] = 1e-12 * (1 + Number.EPSILON);
      assert.equal(menu().showHard, true);
      line.segments.edge.ha[0] = 0;
      assert.equal(menu().showEqual, true);
      line.freeHandles.a.in[1] = 0;
      assert.equal(menu().showEqual, false);
      const first={splineData:line},other={splineData:{...line,segments:{edge:{a:'a',b:'b'}}}};
      const target={n:first,segments:['edge','edge']},pair=[target,{n:other,segments:['edge']}];
      const border=(targets=[target],opts={})=>core.splineEditPlan(targets,{op:'border',...opts});
      Object.defineProperty(line.segments.edge,'ha',{get(){throw Error('unexpected tangent access');}});
      Object.defineProperty(line,'freeHandles',{get(){throw Error('unexpected free handle access');}});
      assert.equal(border().borderEnabled,false);
      assert.equal(border().segments.length,1);
      const mixed=border(pair);
      assert.equal(mixed.borderEnabled,true);
      assert.deepEqual(mixed.segments.map(r=>r.n),[other]);
      const noChange=border([target],{hasExplicitEnable:true,enabled:true});
      assert.equal(noChange.segments.length,0);
      assert.equal(noChange.clearSourceCells,false);
      assert.equal(border(pair,{morphLocked:true}).status,4);
      assert.equal(border([{n:first,segments:['edge','missing']}]).status,2);
      line.segments.edge.boundary=false;
      assert.equal(border().borderEnabled,true);
      const tangents=core.splineEditPlan(line,{op:'tangents',action:'equal',keys:['b','h:edge:ha','b']});
      assert.deepEqual(tangents.vertices,['b','a']);
      line.segments.edge.a='missing';
      assert.equal(border().status,2);
    }
    const cellDelete=core.splineDeleteElements(sq,{keys:['cell:0','h:s0:ha'],ownerSelected:true,elemMode:'polygon'});
    // An explicitly empty display must never pick a hidden authored cell.
    assert.throws(()=>core.splineDeleteElements(sq,{keys:['cell:0'],cells:()=>[]}),{code:'INVALID_ARGUMENT'});
    const visible=core.splineDeleteElements({...sq,version:2},{keys:['cell:0'],cells:()=>sq.sourceCells});
    assert.equal(visible.removeOwner,true);
    const collision=structuredClone(sq);
    delete collision.sourceCells;
    collision.segments.v0=collision.segments.s0;delete collision.segments.s0;
    collision.segments.v0.id=collision.sequences[0].segments[0]='v0';
    const cut=core.splineDeleteElements(collision,{segments:['v0']});
    assert.equal(cut.vertices.length,0);
    assert.equal(cut.segments.length,1);
    assert.equal(Object.keys(cut.data.vertices).length,4);
    assert.equal(cellDelete.clearSelection,true);
    assert.equal(cellDelete.removeOwner,true);
    assert.equal(cellDelete.segments.length,4);
    assert.equal(Object.keys(cellDelete.data.segments).length,0);
    assert.throws(()=>core.splineDeleteElements(sq,{vertices:['v0','missing']}),{code:'INVALID_ARGUMENT'});
    assert.throws(()=>core.splineDeleteElements(sq,{segments:['s0'],morphLocked:true}),{code:'UNSUPPORTED'});
    const ends=structuredClone(sq);
    ends.segments.s0.ha=[1,2,3];
    ends.freeHandles={v0:{in:[-1,2,3],out:[4,5,6]}};
    const cleared=core.splineDeleteElements(ends,{keys:['h:s0:ha','free:v0:in']});
    assert.deepEqual(cleared.data.segments.s0.ha,[0,0,0]);
    assert.deepEqual(cleared.data.freeHandles.v0,{in:[0,0,0],out:[4,5,6]});
    assert.deepEqual(ends.segments.s0.ha,[1,2,3]);
    assert.equal(cleared.clearSelection,false);

    // 2. Reuse the same prepared handle for inner=true & inner=false on version=4 cage both clear sourceCells and set version=2
    const outlineHandle=core.splineOutlinePrepare(sq,Object.keys(sq.segments));
    const outlined = core.splineOutlineApply(outlineHandle, { distance: -10, inner: true });
    assert.equal(Object.keys(outlined.data.segments).length, 12);
    assert.equal(outlined.data.version, 2);
    assert.equal(outlined.data.sourceCells, undefined);
    const outlinedOuter = core.splineOutlineApply(outlineHandle, { distance: -10, inner: false });
    assert.equal(outlinedOuter.data.version, 2);
    assert.equal(outlinedOuter.data.sourceCells, undefined);
    assert.ok(core.splineOutlineFree(outlineHandle));

    // 3. splineExtrude (version=4 AND version=2 without sourceCells both resolve cells, build 4 rails, clear sourceCells)
    const ext = core.splineExtrude(sq, { extrude: true, selCells: [0], shift: [0, 50, 0] });
    assert.equal(ext.status, 0);
    assert.equal(ext.changed, true);
    assert.equal(ext.railCount, 4);
    assert.equal(ext.data.sourceCells, undefined);
    assert.equal(ext.data.version, 2);
    assert.equal(ext.capEdges.length, 4);
    const sqV2 = { ...sq, version: 2 };
    delete sqV2.sourceCells;
    const extV2 = core.splineExtrude(sqV2, { extrude: true, selCells: [0], shift: [0, 50, 0] });
    assert.equal(extV2.status, 0);
    assert.equal(extV2.changed, true);
    assert.equal(extV2.railCount, 4);
    assert.equal(extV2.data.sourceCells, undefined);
    assert.equal(extV2.data.version, 2);
    assert.equal(extV2.capEdges.length, 4);

    // 4. patchMaterialRemap
    const remap = core.patchMaterialRemap(
      { edges: [['s0','s1','s2','s3'], ['s4','s5','s6']], ranges: [[0, 6], [6, 4]] },
      { edges: [['s4','s5','s6'], ['s0_n','s1','s2','s3']], ranges: [[10, 4], [0, 10]] },
      [['s0_n', 's0']]
    );
    assert.deepEqual([...remap], [0, 10, 0, 0, 10, 4, 6, 3]);

    // 5. meshEditPlan and meshRemapMasks
    assert.equal(core.meshEditPlan({ op: 'lineCut', vertexCount: 4, triangleCount: 2, faces: [0], edges: ['0:1'] }).status, 2);
    assert.equal(core.meshEditPlan({ op: 'addPoint', vertexCount: 4, triangleCount: 2, edge: '1:0', t: 0.25, elemMode: 'object', ownerSelected: true }).selectCreatedVertex, false);
    assert.equal(core.meshEditPlan({ op: 'addPoint', vertexCount: 4, triangleCount: 2, edge: '1:0', t: 0.25, elemMode: 'vertex', ownerSelected: true }).selectCreatedVertex, true);
    const remapped = core.meshRemapMasks(Int32Array.of(64, 32, 31, 0, 1), [Uint32Array.of((1 << 0) | (1 << 31), (1 << 0), (1 << 0))]);
    assert.equal(remapped.length, 1);
    assert.equal(remapped[0][0], 0b01111);

    // 6. Clearance plan normalization and control bounds flow into the measured result.
    const {measureClearance: measure} = await loadActualBrowserFrameWasmBridge();
    const cp = measureParts(measure, {
      mode: 'swept', direction: [3, 4, 0], hasSweep: true, travelMin: 0, travelMax: 20, clearanceMargin: -2,
      excludedPairTuples: [['b', 'a']], excludedPairRaw: ['a|b']
    }, [{boxes:[{world:[1,0,0,0, 0,1,0,0, 0,0,1,0, 1e11,0,0,1], min:[-10,0,0], max:[10,0,0]}]},
        {range:{min:0,max:1}}]);
    assert.ok(Math.abs(cp.direction[0] - 0.6) < 1e-12 && cp.sweep.clearanceMargin === 0);
    assert.equal(cp.from.conservative, true);
    assert.equal(cp.to.conservative, false);
    assert.ok(Math.abs(cp.from.min - (1e11 - 10)*.6) < 1e-4);
    assert.ok(Math.abs(cp.from.max - (1e11 + 10)*.6) < 1e-4);
    const stockSession = await freshBrowserCore(), stockH = stockSession.editorSession();
    const sheetGuid = '51'.repeat(16), stockKinds = stockSession.creationCatalog().sessionKinds;
    assert.equal(stockSession.editorSessionHost(stockH, 10, {
      sectionMask: 4, flags: 1,
      entities: [{ guid: sheetGuid, kind: stockKinds.get('spline'), name: 'Sheet1' }]
    }, H.values).ok, true);
    const badStock = stockSession.editorSessionExec(stockH, 0, { name: 'stock.audit', args: { cutterAllowance: -1 } }, H.values);
    assert.equal(badStock.ok, false);
    assert.match(badStock.message, /nonnegative/);
    let stockStep = stockSession.editorSessionExec(stockH, 0, {
      name: 'stock.audit', args: { sheets: [sheetGuid], cutterAllowance: 2, edgeAllowance: 1 }
    }, H.values);
    while (stockStep.status === 1) {
      stockStep = stockSession.editorSessionExec(stockH, 1, {
        execId: stockStep.execId,
        replies: stockStep.requests.map(({ slot, kind, params }) => ({
          slot, kind, ok: true,
          data: {
            cages: (params?.cageIds || []).map(() => stockSession.encodeSplineShape({ type: 'spline', params: {}, data: sq })),
            occurrences: (params?.occurrenceIds || []).map(() => 0)
          }
        }))
      }, H.values);
    }
    assert.equal(stockStep.ok, true, stockStep.message);
    assert.equal(stockStep.data.ok, true);
    assert.equal(stockStep.data.summary.sheetCount, 1);

    // 7. Malformed/null/truncated guards on all 7 U4o exports (including truncated SEP2 topology and tangent handles)
    assert.equal(ex.frame_wasm_spline_edit_plan_v1(0, 0), 0);
    const pOob = ex.frame_wasm_alloc(38);
    try {
      const u8Oob = new Uint8Array(api.memory.buffer, pOob, 38);
      u8Oob.fill(0);
      u8Oob.set([0x53, 0x45, 0x50, 0x32]);
      const dvOob = new DataView(api.memory.buffer, pOob, 38);
      dvOob.setUint32(16, 10, true);
      dvOob.setUint32(20, 2, true);
      dvOob.setUint32(24, 0, true);
      assert.equal(ex.frame_wasm_spline_edit_plan_v1(pOob, 38), 0);
      u8Oob[4]=2;
      dvOob.setUint32(20,0,true);
      u8Oob[28]=1;
      assert.equal(ex.frame_wasm_spline_edit_plan_v1(pOob, 38), 0);
    } finally {
      ex.frame_wasm_free(pOob);
    }
    assert.equal(ex.frame_wasm_spline_extrude_v1(0, 0), 0);
    assert.equal(ex.frame_wasm_patch_remap_v1(0, 0), 0);
    assert.equal(ex.frame_wasm_mesh_edit_plan_v1(0, 0), 0);
    assert.equal(ex.frame_wasm_clearance_plan_v1(0, 0), 0);
    assert.equal(ex.frame_wasm_clearance_measure_v1(0, 0, 0), 0);
    assert.equal(ex.frame_wasm_doc_session_exec_v1(0, 0, 0, 0), 0);
    return { outlinedSegs: Object.keys(outlined.data.segments).length, extrudeRails: ext.railCount, remapLen: remap.length };
  });

  await check('U6a portable animation, timeline, curves, morph & physics WASM ABI', async () => {
    const core = await loadActualBrowserFrameWasmCore(), ex = api.exports;
    const u6Exports = [
      'frame_wasm_anim_plan_key_v1',
      'frame_wasm_anim_timeline_v1',
      'frame_wasm_anim_frame_v1',
      'frame_wasm_anim_timed_graph_v1',
      'frame_wasm_curves_fit',
      'frame_wasm_curves_grid',
      'frame_wasm_curves_motion',
      'frame_wasm_curves_view_v1',
      'frame_wasm_physics_bind',
      'frame_wasm_physics_create',
      'frame_wasm_physics_run',
      'frame_wasm_physics_end',
      'frame_wasm_morph_plan_v1',
      'frame_wasm_morph_sync_tracks_v1',
      'frame_wasm_morph_skeleton_plan_v1'
    ];
    for (const name of u6Exports) assert.equal(typeof ex[name], 'function', 'Missing U6a WASM export ' + name);

    // 1. animTimeline: seek, Morph Edit 0..100 isolation, playback physics step/reset
    const clk = Float64Array.of(60, 0, 120, 10, 0, 2, 0, 0, 120, 0, 0, 0);
    const s1 = core.animTimeline(0, clk, 45, 0, 0);
    assert.equal(s1.status, 0);
    assert.equal(clk[3], 45);
    assert.equal(s1.physicsAction, 0);
    const s0 = core.animTimeline(0, clk, 0, 0, 0);
    assert.equal(s0.status, 0);
    assert.equal(s0.physicsAction, 1); // ResetAtZero
    assert.equal(core.animTimeline(0, clk, 10, 5, 1).status, 4); // StaleFrame
    assert.equal(core.animTimeline(0, clk, 45.5, 0, 2).status, 0);
    assert.equal(clk[3], 46);
    assert.equal(core.animTimeline(0, clk, 999, 0, 2).status, 0);
    assert.equal(clk[3], 120);
    assert.equal(clk[2], 120);
    assert.equal(core.animTimeline(0, clk, -7, 0, 2).physicsAction, 1);
    assert.equal(clk[3], 0);
    assert.equal(core.animTimeline(0, clk, NaN, 0, 2).status, 2);
    assert.equal(core.animTimeline(7, clk, 0, 0, 1).physicsAction, 1);
    assert.equal(core.animTimeline(7, clk, 8.25, 0, 0).physicsAction, 0);
    assert.equal(core.animTimeline(7, clk, 8, 0, 1).physicsAction, 2);
    assert.equal(clk[3], 0);
    const clkM = Float64Array.of(60, 0, 240, 45, 0, 3, 0, 0, 240, 0, 0, 0);
    const me = core.animTimeline(5, clkM, 0, 0, 0);
    assert.equal(me.status, 0);
    assert.equal(clkM[2], 100);
    assert.equal(clkM[5], 4);
    assert.equal(core.animTimeline(7, clkM, 0, 0, 1).physicsAction, 0);
    assert.equal(core.animTimeline(7, clkM, 8, 0, 1).physicsAction, 0);
    assert.equal(core.animTimeline(0, clkM, 101, 0, 0).status, 2); // InvalidArgument (>100)
    const exm = core.animTimeline(6, clkM, 0, 0, 0);
    assert.equal(exm.status, 0);
    assert.equal(clkM[3], 45);
    assert.equal(clkM[2], 240);
    assert.equal(clkM[5], 2);
    const clkPlay = Float64Array.of(60, 0, 120, 119, 0, 3, 0, 0, 120, 0, 0, 0);
    const playStep = core.animTimeline(1, clkPlay, 1 / 60, 0, 0);
    assert.equal(playStep.status, 0);
    assert.equal(clkPlay[3], 120);
    assert.equal(playStep.physicsAction, 2); // StepOne

    // 2. The shipped seek path uses one typed key-window batch for every
    // channel, including exact direct restores and independent curve readouts.
    {
      const matrix = [2,0,0,0, .5,3,0,0, 0,0,4,0, 10,20,30,1];
      const affine = m => Float64Array.from([0,1,2,4,5,6,8,9,10,12,13,14], i => m[i]);
      const local = affine(matrix);
      assert.deepEqual(core.animSetTransform(local,0,[100,-50,25]), Float64Array.of(2,0,0,.5,3,0,0,0,4,100,-50,25));
      assert.throws(() => core.animSetTransform(local,2,[0,1,1]), /Invalid animated transform/);
      assert.throws(() => core.animSetTransform(local,0,[0,NaN,1]), /Invalid animated transform/);
      assert.equal(core.animSetTransform(null,0,[1e-13,0,0]),null);
      assert.equal(core.animSetTransform(null,0,[2e-12,0,0])[9],2e-12);
      const frames=[0,4,8,12,16], fields=['position','rotation','scale'];
      const make=(fn,kind='number')=>({kind,keys:new Map(frames.map(f=>[f,{v:fn(f),interp:'soft',auto:[true,true,true]}]))});
      const p=make(f=>[f,f*f-2,-f]), r=make(f=>[15,2*f-1,80-f]), s=make(f=>[2+f/10,3-f/10,5]);
      const count=256, sampleFrame=6.25;
      const held=make(f=>f,'discrete'), integer=Object.assign(make(f=>f+.6,'integer'),{max:5});
      const samples=new Map(Array.from({length:count},(_,i)=>['o'+i,new Map([
        ['param:integer',integer],['scale',s],['param:hold',held],['position',p],['rotation',r],['pose:defer',held]
      ])]));
      const got=[],writes=[];
      const bridge={
        fields, target:nativeHash=>({nativeHash}), readLocal:()=>local,
        dimensions:t=>Array.isArray(t.keys.get(0).v)?3:1,sorted:()=>frames,baseNumbers:()=>[0],
        publish:(h,m)=>got.push([h,m]),
        write:(h,path,value)=>{
          if(!writes.length)core.animSetTransform(null,0,[111,222,333]); // overwrite all scratch regions
          writes.push([h,path,value]);
        }
      };
      const pre=core.diagnostics().stats.pureAnimOps;
      core.animPlayback(sampleFrame,samples,bridge);
      assert.ok(core.diagnostics().stats.pureAnimOps-pre<count,'packed multiple owners in each seek batch');
      assert.equal(got.length,count);assert.equal(writes.length,count*2);
      const tracks=[p,r,s].flatMap((track,g)=>[0,1,2].map(a=>({track,frames,nodeSlot:0,psrAxis:3*g+a})));
      const graph=core.animTimedGraph({mode:'author',timeSecOrFrame:sampleFrame,nodes:[{localMm:matrix}],requestedSlots:[0],tracks});
      assert.equal(graph.status,0);
      const expected=affine(graph.localMm);
      for(let i=0;i<count;i++){
        assert.deepEqual(got[i],['o'+i,expected]);
        assert.deepEqual(writes[2*i],['o'+i,'param:integer',5]);
        assert.deepEqual(writes[2*i+1],['o'+i,'param:hold',4]);
      }
      assert.deepEqual(local,affine(matrix));
      const one=new Map([['b',new Map([['scale',make(()=>[1,0,2])]])]]);
      assert.throws(()=>core.animPlayback(1,one,bridge),/Invalid animated transform/);
      assert.equal(got.length,count,'rejected matrix was never published');
    }

    const origin = 2**52, editorTimes = [origin,origin+4,origin+8];
    const editorTrack = {keys:new Map(editorTimes.map((f,i)=>[f,{
      v:i,interp:'soft',tin:.25,tout:.5,hin:[-2],hout:[4]
    }]))};
    const handle = (...a) => core.animCurveHandles(editorTrack,editorTimes,1,0,...a);
    assert.deepEqual(handle().in,[-.25,-2]);
    assert.deepEqual(handle().out,[.5,4]);
    const independent = handle('drag','out',[.025,4],true,{fx:2,fy:3});
    assert.deepEqual(independent.in,[-.25,-2]);
    assert.equal(independent.out[0],.025);
    const coupled = handle('drag','out',[1,8],false,{fx:2,fy:3});
    assert.ok(Math.abs(coupled.in[0]+.5)<1e-12 && Math.abs(coupled.in[1]+4)<1e-12);
    const clipped = handle('drag','out',[6,4],true,{fx:2,fy:3});
    assert.equal(clipped.out[0],3.75);
    assert.ok(Math.abs(Math.hypot(2*clipped.out[0],3*clipped.out[1])-Math.hypot(12,12))<1e-10);
    const equal = handle('equal');
    assert.deepEqual(equal.in,equal.out.map(v=>-v));
    assert.equal(handle('hard').mode,'hard');
    assert.equal(handle('soft').auto,true);

    // 3. animPlanKey: put, no-op, de Casteljau insert, spatial tangent ratio
    const put1 = core.animPlanKey({ op: 'put', dims: 3, isPsr: true, psrGroup: 'position', axisMask: 7, frame: 0, endFrame: 120, values: [10, 20, 30], axes: [[], [], []] });
    assert.equal(put1.status, 0);
    assert.equal(put1.changedMask, 7);
    const putNoop = core.animPlanKey({ op: 'put', dims: 3, isPsr: true, psrGroup: 'position', axisMask: 7, frame: 0, endFrame: 120, values: [10, 20, 30], axes: put1.axes });
    assert.equal(putNoop.status, 1); // NoOp
    const put2 = core.animPlanKey({ op: 'put', dims: 3, isPsr: true, psrGroup: 'position', axisMask: 7, frame: 30, endFrame: 120, values: [100, 20, 30], axes: put1.axes });
    assert.equal(put2.status, 0);
    const ins = core.animPlanKey({ op: 'insert', dims: 3, axisMask: 1, frame: 15, axes: put2.axes });
    assert.equal(ins.status, 0);
    assert.equal(ins.axes[0].length, 3);
    const tan = core.animPlanKey({ op: 'editSpatialTangent', dims: 3, frame: 15, side: 'out', independent: false, values: [25, 0, 0], axes: [ins.axes[0], put2.axes[1], put2.axes[2]] });
    assert.equal(tan.status, 0);
    assert.equal(put1.axes[0].length, 1);
    assert.equal(put2.axes[0].length, 2);

    // 4. animTimedGraph: CameraLock + SampleTransforms + MorphEdit BUSY + Trajectory
    const I16 = Float64Array.of(1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1);
    const camM = Float64Array.of(1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,100,1);
    const gNodes = [
      { parent: 0xffffffff, targetSlot: 0xffffffff, flags: 1, localMm: camM, pivotMm: I16 },
      { parent: 2, targetSlot: 0, flags: 2, localMm: I16, pivotMm: I16 },
      { parent: 0xffffffff, targetSlot: 0xffffffff, flags: 0, localMm: I16, pivotMm: I16 }
    ];
    const aim = {nodeSlot:2,psrAxis:0,frames:[0,60],track:{keys:new Map([
      [0,{v:[0,0,0],interp:'hard'}],[60,{v:[200,0,0],interp:'hard'}]
    ])}};
    const lockRes = core.animTimedGraph({ mode: 'cameraLock', cameraSlot: 0, nodes: gNodes, tracks: [aim] });
    assert.equal(lockRes.status, 0);
    assert.equal(lockRes.cameraOwned, true);
    const busyRes = core.animTimedGraph({ mode: 'sampleTransforms', morphEditActive: true, nodes: gNodes, requestedSlots: [0], tracks: [] });
    assert.equal(busyRes.status, 3); // Busy
    const sampRes = core.animTimedGraph({ mode: 'sampleTransforms', timeSecOrFrame: 0.5, fps: 60, nodes: gNodes, requestedSlots: [0], tracks: [aim] });
    assert.equal(sampRes.status, 0);
    assert.ok(Math.abs(sampRes.evaluatedFrame - 30) < 1e-12 && sampRes.worlds[0][0] > 0.5 && sampRes.worlds[0][2] < -0.5);

    // 5. curvesView: normalize & plan
    const cvSt = Uint32Array.of(1, 1, 1, 1, 2, 2, 0, 0);
    const cvNorm = core.curvesView(cvSt, 3, 0, null);
    assert.equal(cvNorm.status, 0);
    assert.deepEqual([cvSt[2], cvSt[3]], [1, 0]);
    const cvBadSt = Uint32Array.of(1, 0, 0, 1, 2, 0, 0, 0);
    assert.equal(core.curvesView(cvBadSt, 3, 4 | (1 << 3) | 32, [0, 0]).status, 2);
    const cvOkSt = Uint32Array.of(0, 0, 0, 1, 2, 0, 0, 0);
    const cvOk = core.curvesView(cvOkSt, 3, 1 | 2 | 4 | (1 << 3) | 32 | 64, [0, 2]);
    assert.equal(cvOk.status, 0);
    assert.deepEqual([cvOkSt[2], cvOkSt[3]], [0, 2]);

    // 6. Physics settings and transactional cage lifetime
    const physicsConfig=await (async()=>{
      const session=await freshBrowserCore(),h=session.editorSession(),values=H.values;
      const id='5f'.repeat(16),vertices=['v0','v1','v2','v3'];
      session.editorSessionHost(h,10,{sectionMask:4,entities:[{guid:id,name:'Physics cage'}]},values);
      const begin=(op,args)=>session.editorSessionExec(h,0,{name:'physics.'+op,args:{id,...args}},values);
      const resume=(step,data)=>session.editorSessionExec(h,1,{execId:step.execId,
        replies:step.requests.map(({slot,kind})=>({slot,kind,ok:true,data}))},values);
      let config=null;
      const prepare=(op,args,state={config,vertices})=>{
        const read=begin(op,args);
        assert.equal(read.status,1,read.message);
        assert.equal(read.requests.length,1);
        assert.equal(read.requests[0].access,3);
        assert.equal(read.requests[0].params,id);
        return resume(read,state);
      };
      const apply=(op,args,changed=true)=>{
        const step=prepare(op,args);
        assert.equal(step.status,1,step.message);
        assert.equal(step.requests.length,1);
        const [{params,access}]=step.requests;
        assert.equal(access,changed?1:0);
        assert.equal(params.id,id);
        assert.deepEqual(Object.keys(params).sort(),changed?['config','id']:['id']);
        if(changed)config=params.config;
        const done=resume(step,{id,config});
        assert.equal(done.ok,true,done.message);
        assert.deepEqual(done.data,{id,config});
      };
      apply('configure',{remove:true},false);
      apply('configure',{enabled:true,defaultMass:1.5,substeps:8});
      assert.deepEqual(config,{version:1,enabled:true,defaultMass:1.5,gravity:[0,-9810,0],
        damping:.04,stiffness:.9,bendStiffness:.25,followStiffness:0,substeps:8,groundY:null,colliders:[],masses:{}});
      apply('configure',{enabled:true,defaultMass:1.5,substeps:8},false);
      assert.equal(prepare('setMasses',{masses:{badVert:1}}).code,'INVALID_ARGUMENT');
      assert.equal(prepare('setMasses',{masses:{v0:'1'}}).code,'INVALID_ARGUMENT');
      assert.equal(prepare('setMasses',{masses:{v0:1}},{config,vertices:['v0',1]}).code,'INVALID_ARGUMENT');
      assert.equal(prepare('configure',{enabled:false},{config:{...config,substeps:0}}).code,'INVALID_ARGUMENT');
      apply('setMasses',{replace:true,masses:{v0:1,v1:2}});
      assert.deepEqual(config.masses,{v0:1,v1:2});
      apply('setMasses',{replace:true,masses:{v1:2,v0:1}},false);
      const keep=config,colliders=[{type:'sphere',center:[1,2,3],radius:.125},
        {type:'capsule',a:[1,0,-3],b:[4,5,6],radius:1.5}];
      apply('configure',{colliders,groundY:.3,gravity:[0,-98.25,0]});
      assert.deepEqual(config,{...keep,colliders,groundY:.3,gravity:[0,-98.25,0]});
      apply('configure',{groundY:null});
      assert.equal(config.groundY,null);
      apply('configure',{remove:true});
      assert.equal(config,null);
      const step=begin('step',{});
      assert.deepEqual(step.requests[0].params,{id,steps:1,dt:1/60});
      assert.equal(resume(step,{step:1}).ok,true);
      return keep;
    })();
    for(const bad of [null,{}, {...physicsConfig,enabled:1}, {...physicsConfig,substeps:1.1},
        {...physicsConfig,masses:{v1:-1}}, {...physicsConfig,gravity:[0,1]},
        {...physicsConfig,colliders:[{type:'sphere',center:[0,1],radius:1}]}])
      assert.throws(()=>core.bindPhysics(bad));
    assert.deepEqual(core.bindPhysics({version:1,enabled:true,masses:{['__proto__']:1}},['__proto__','v0']),
      {vertexCount:2,dynamicVertices:1,pinnedVertices:1});
    const fork=()=>core.createPhysicsCage(Float64Array.of(0,0,0, 10,0,0, 20,0,0, 10,10,0),
      Uint32Array.of(0,1, 1,2, 1,3),new Float64Array(18));
    const first=fork(), second=fork();
    const attach=st=>core.bindPhysics(physicsConfig,['v0','v1','v2','v3'],st.handle);
    assert.equal(attach(first).vertexCount,4);
    assert.equal(attach(second).vertexCount,4);
    const interrupted={steps:24,advance:[],release:[],resumeAt:0,pause:async()=>{throw Error('cancelled');}};
    core.splinePhysicsStep(first,1/60,interrupted);
    assert.throws(()=>attach(first),/binding/);
    await assert.rejects(interrupted.advance[0](),/cancelled/);
    for(const drop of interrupted.release)drop();
    assert.equal(first.step,0);
    const work={steps:6,advance:[],release:[],resumeAt:Infinity};
    const publish=core.splinePhysicsStep(first,1/60,work);
    assert.equal(first.step,0);
    await work.advance[0]();
    assert.equal(first.step,0);
    for(let j=0;j<6;j++)core.splinePhysicsStep(second,1/60);
    publish();
    for(const drop of work.release)drop();
    assert.equal(first.step,6);
    assert.throws(()=>core.splinePhysicsStep(first,1/60,{steps:Number.MAX_SAFE_INTEGER}),/precision/);
    assert.equal(first.step,6);
    assert.deepEqual(first.outPos,second.outPos);
    assert.deepEqual(first.outHandles,second.outHandles);
    assert.equal(first.kineticEnergy,second.kineticEnergy);
    core.resetPhysicsCage(first);
    assert.equal(first.step,0);
    assert.deepEqual([...first.outPos],[0,0,0,10,0,0,20,0,0,10,10,0]);
    const inactive=first.handle;
    core.releasePhysicsCage(first);
    core.releasePhysicsCage(second);
    assert.throws(()=>core.splinePhysicsStep(first,1/60));
    assert.throws(()=>core.createPhysicsCage(Float64Array.of(NaN,0,0, 10,0,0), Uint32Array.of(0,1),new Float64Array(6)));
    assert.throws(()=>core.createPhysicsCage(Float64Array.of(0,0,0),Uint32Array.of(0,1),new Float64Array(6)));
    assert.throws(()=>core.createPhysicsCage(Float64Array.of(0,0),new Uint32Array(),new Float64Array()));

    // 7. morphPlan + morphSyncTracks + morphSkeletonPlan
    const mpBad = core.morphPlan({
      action: 'options', supportedOwner: true,
      snapshot: { exists: true, mode: 'Modelling', poses: [{ id: 'p0', name: 'P0', min: 0, max: 1, weight: 0 }] },
      hasMin: true, min: 2, hasMax: true, max: 1
    });
    assert.equal(mpBad.status, 2);
    assert.equal(core.morphPlan({
      action: 'bogus', supportedOwner: true,
      snapshot: { exists: true, mode: 'Modelling', poses: [] }
    }).status, 2);
    assert.equal(core.morphPlan({
      action: 'options', supportedOwner: true,
      snapshot: { exists: true, mode: 'Modelling', activeId: 'p0', poses: [{ id: 'p0', name: 'P0', min: 0, max: 1, weight: 0 }] },
      hasInterp: true, interp: 'BogusInterp'
    }).status, 2);
    const skPlan = core.morphSkeletonPlan({ poseCount: 3, frames: [0, 20, 40], clipPrefix: 'Clip', existingNames: ['Clip_0'], clearExisting: false, keyframes: true, currentTimelineTotal: 30 });
    assert.equal(skPlan.status, 0);
    assert.equal(skPlan.poseNames[0], 'Clip_0_1');
    assert.equal(skPlan.nextTimelineTotal, 40);
    // Non-keyframe mode: "poses" with empty frames must succeed
    const skPoses = core.morphSkeletonPlan({ poseCount: 2, frames: [], clipPrefix: 'Pose', existingNames: [], clearExisting: false, keyframes: false, currentTimelineTotal: 120 });
    assert.equal(skPoses.status, 0);
    assert.equal(skPoses.poseNames.length, 2);
    assert.equal(skPoses.tentKeys.length, 0);
    const syncModel = {
      reference: { vertices: { v0: [0, 0, 0], v1: [10, 0, 0], v2: [0, 10, 0], v3: [0, 0, 10] } },
      morphs: [{ id: 'p0', name: 'P0', min: 0, max: 1, interpolation: 'Arc', keys: [], transformGroups: [] }]
    };
    // Unsorted Map key order (100 before 0 and 50) must still sort & evaluate cleanly
    const syncOut = core.morphSyncTracks(
      syncModel,
      0,
      [['point:v0', { base: [0, 0, 0], keys: new Map([[100, { v: [12, 0, 0], axes: [0, 1, 2], interp: 'hard' }], [0, { v: [0, 0, 0], axes: [0, 1, 2], interp: 'hard' }], [50, { v: [6, 0, 0], axes: [0, 1, 2], interp: 'hard' }]]) }]]
    );
    assert.ok(syncOut && syncOut.keys.length === 3);
    syncModel.morphs[0].keys = syncOut.keys;
    const evSync = core.morphEvaluate(syncModel, [1]);
    assert.ok(Math.abs(evSync.v0[0] - 12) < 1e-6);

    // 8. Malformed / null / OOB / bad-opcode fuzz guards on all 11 U6a exports
    assert.equal(ex.frame_wasm_anim_plan_key_v1(0, 0), 0);
    assert.equal(ex.frame_wasm_anim_timeline_v1(99, 0, 0, 0, 0), 2);
    assert.equal(ex.frame_wasm_anim_frame_v1(0, 0, 0, 1, 0, 0, 0), 0);
    {
      const p=ex.frame_wasm_alloc(256)>>>0;
      try {
        const a=new Uint8Array(api.memory.buffer,p,256);a.fill(0);
        const sample=(n=2,local=p+64)=>ex.frame_wasm_anim_frame_v1(0,0,p,n,local,1,0);
        a[29]=a[61]=1;a[62]=1;
        assert.equal(sample(),0,'repeated pose component');
        a[61]=2;
        assert.equal(sample(1),0,'unterminated owner');
        assert.equal(sample(2,p),0,'overlapping spans');
        a[24]=1;assert.equal(sample(),0,'truncated key window');a[24]=0;
        a[28]=3;assert.equal(sample(),0,'unknown kind');a[28]=0;
        assert.equal(sample(),1);
      }finally{ex.frame_wasm_free(p);}
    }
    assert.equal(ex.frame_wasm_anim_timed_graph_v1(0, 0), 0);
    assert.equal(ex.frame_wasm_curves_view_v1(0, 0, 0, 0, 0), 2);
    assert.equal(ex.frame_wasm_curves_fit(0,0,1,0),0);
    assert.equal(ex.frame_wasm_curves_motion(2,1,0,1,1,0,0,1,1,0,0),0);
    assert.equal(ex.frame_wasm_curves_grid(1,0,1,1000,0,0,0),-1);
    const {checkCurveViewport}=await import('./curves-dependency.mjs');
    checkCurveViewport(core);
    assert.equal(ex.frame_wasm_physics_bind(0, 0, 0), 0);
    assert.equal(ex.frame_wasm_physics_create(0,1,0,0,0),0);
    assert.equal(ex.frame_wasm_physics_create(8,0x20000000,0,0,0),0,'Float64 position layout overflows wasm32');
    assert.equal(ex.frame_wasm_physics_create(0,0,8,0x20000000,8),0,'endpoint layout overflows wasm32');
    assert.equal(ex.frame_wasm_physics_run(inactive,2,0,0,0),0);
    assert.equal(ex.frame_wasm_physics_end(inactive,1),0);
    for(const removed of ['frame_wasm_physics_plan_v1','frame_wasm_physics_topology_v1','frame_wasm_spline_physics_step'])
      assert.equal(ex[removed],undefined);
    assert.equal(ex.frame_wasm_morph_plan_v1(0, 0), 0);
    assert.equal(ex.frame_wasm_morph_sync_tracks_v1(0, 0), 0);
    assert.equal(ex.frame_wasm_morph_skeleton_plan_v1(0, 0), 0);
    return { u6Exports: u6Exports.length, physicsSteps: second.step, tentKeys: skPlan.tentKeys.length };
  });

  await check('U7a portable HASH validation/index/subset/share, file policy & player assets WASM ABI (7 exports + fuzz)', async () => {
    const core = await loadActualBrowserFrameWasmCore(), ex = api.exports;
    const u7Exports = [
      'frame_wasm_hash_validate_plan_v2', 'frame_wasm_hash_mesh_v1',
      'frame_wasm_hash_index_diff_v1',
      'frame_wasm_export_subset_plan_v1',
      'frame_wasm_share_link_v1',
      'frame_wasm_file_policy_v1',
      'frame_wasm_player_assets_v1'
    ];
    for (const name of u7Exports) assert.equal(typeof ex[name], 'function', 'Missing U7a WASM export ' + name);

    const g1 = '01'.repeat(16), g2 = '02'.repeat(16), gMat = '03'.repeat(16);
    const I12 = [1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0];

    // 1. hashValidatePlan: valid doc, schema v2 reject, singular matrix reject, cycle reject, XOR overlap reject
    const vOk = core.hashValidatePlan({
      global: { hasSchemaVersion: true, schemaVersion: 1 },
      objects: [
        { id: g1, parent: '00'.repeat(16), rawType: 1, flags: 3, bits: 1 | 4 | 8 | 128 | 256, matrix: I12 },
        { id: g2, parent: g1, rawType: 99, flags: 3, bits: 1 | 2 | 4 | 8, matrix: I12 }
      ],
      materials: [{uid:gMat}],
      tags: [{uid:'04'.repeat(16),owner:0,refs:[gMat],mask:new Uint8Array([0,5])}]
    });
    assert.equal(vOk.status, 0);
    assert.deepEqual([...vOk.resolvedTypes], [1, 0]);
    assert.equal(vOk.ignoredFeatures.length, 1);
    assert.deepEqual([...vOk.tagRoles],[2]);
    assert.deepEqual(vOk.requiredTriangles,[11,0]);
    assert.equal(core.hashMesh({maskTriangles:11},36,132,264,2).triangleCount,11);
    assert.throws(()=>core.hashMesh({maskTriangles:11},36,120,-1,2),/polygon selection/);
    assert.throws(()=>core.hashMesh({},36,132,260,2),/UV coordinates/);
    assert.throws(()=>core.hashMesh({},36,132,-1,3),/geometry/);
    const lightStatus = (intensity, kelvin = 6500, angle = 30) => core.hashValidatePlan({
      objects: [{id: g1, rawType: 2, bits: 1 | 64, lightCount: 3, light: [intensity, kelvin, angle]}]
    }).status;
    assert.equal(lightStatus(100000000000003.125), 0);
    for (const invalid of [[Number.MAX_VALUE], [NaN], [-1], [100, 999], [100, 6500, 181]])
      assert.equal(lightStatus(...invalid), 4);
    assert.equal(core.hashValidatePlan({ global: { hasSchemaVersion: true, schemaVersion: 2 }, objects: [] }).status, 2);
    assert.equal(core.hashValidatePlan({
      global: { hasSchemaVersion: true, schemaVersion: 1 },
      objects: [{ id: g1, parent: '00'.repeat(16), rawType: 0, flags: 3, bits: 1 | 4 | 8, matrix: [0,0,0,0,0,0,0,0,0,0,0,0] }]
    }).status, 5);
    assert.equal(core.hashValidatePlan({
      global: { hasSchemaVersion: true, schemaVersion: 1 },
      objects: [
        { id: g1, parent: g2, rawType: 0, flags: 3, bits: 1 | 2 | 4 },
        { id: g2, parent: g1, rawType: 0, flags: 3, bits: 1 | 2 | 4 }
      ]
    }).status, 6);

    // 2. hashIndexVersion & hashIndexDiff
    const kName = 'a11b9816f756a800d1fcbc6a5f4a7ff1';
    const xorHex = (a, b) => {
      let s = '';
      for (let i = 0; i < 32; i += 2) s += (parseInt(a.slice(i, i + 2), 16) ^ parseInt(b.slice(i, i + 2), 16)).toString(16).padStart(2, '0');
      return s;
    };
    const rBefore = [[xorHex(g1, kName), 'n1']];
    const rAfter = [[xorHex(g1, kName), 'n2'], [xorHex(g2, kName), 'b1']];
    const verA = core.hashIndexVersion(rAfter);
    const verB = core.hashIndexVersion([rAfter[1], rAfter[0]]);
    assert.equal(verA.length, 64);
    assert.equal(verA, verB);
    const diffRows = core.hashIndexDiff(rBefore, [g1], rAfter, [g1, g2]);
    assert.ok(diffRows.some(r => r.id === g1 && r.action === 'modified' && r.fieldMask === 2));
    assert.ok(diffRows.some(r => r.id === g2 && r.action === 'added'));
    const upper=new Map(rAfter.map(([id,sig])=>[id.toUpperCase(),sig]));
    assert.equal(core.hashIndexVersion(upper),verA);
    assert.deepEqual(core.hashIndexDiff(new Map(rBefore),new Set([g1]),upper,new Set([g1,g2])),diffRows);
    const mixed='00aF'.repeat(8),ignored=core.hashValidatePlan({objects:[{id:mixed,bits:1,rawType:99}]});
    assert.equal(ignored.status,0);
    assert.equal(ignored.ignoredFeatures[0].owner,mixed.toLowerCase());
    const {names,ownerFields,K}=core.hashLayout();
    const records=names.map(name=>[K[name],'value']);
    records.push([mixed,'unknown']);
    const globalRows=core.hashIndexDiff([],[],records,[]);
    assert.deepEqual(globalRows.map(row=>row.globalFieldIdx),[...names.keys(),255]);
    assert.ok(globalRows.every(row=>row.action==='record'&&!row.fieldMask));
    const owners=ownerFields.map((_,i)=>(i+13).toString(16).padStart(32,'0'));
    const owned=owners.map((id,i)=>[xorHex(id,K[ownerFields[i]]),'value']);
    const byOwner=core.hashIndexDiff([],owners,[...owned,...records],owners);
    assert.deepEqual(byOwner.slice(owners.length),globalRows);
    assert.deepEqual(byOwner.slice(0,owners.length).map(row=>[row.id,row.action,row.fieldMask]),
      owners.map((id,i)=>[id,'modified',1<<i]));

    // 3. exportSubsetPlan: promoted root + Instance dep + BFS vs authored order + author closure + retired tombstones
    const sub = core.exportSubsetPlan({
      nodes: [
        { id: g1, parent: 0xffffffff, instanceSource: 0xffffffff, targetRef: 0xffffffff, clonerTarget: 0xffffffff, flags: 2 },
        { id: gMat, parent: 0xffffffff, instanceSource: 0xffffffff, targetRef: 0xffffffff, clonerTarget: 0xffffffff, flags: 2 },
        { id: g2, parent: 1, instanceSource: 0, targetRef: 0xffffffff, clonerTarget: 0xffffffff, flags: 0 }
      ],
      requestedSlots: [2],
      rootAuthor: { records: [{ id: 'r1', refs: [{ owner: 'scene', id: 'ret1' }] }], retired: ['ret1'] },
      objectAuthors: [{ slot: 2, envelope: { records: [{ id: 'c1', refs: [{ owner: 'scene', id: 'r1' }] }] } }]
    });
    assert.equal(sub.status, 0);
    assert.deepEqual(sub.keptSlots, [0, 2]);
    assert.deepEqual(sub.visitOrder, [2, 0]);
    assert.deepEqual(sub.promotedRoots, [2]);
    assert.deepEqual(sub.inheritMatFor, [2]);
    assert.deepEqual(sub.keptRootAuthorRecordIds, ['r1']);
    assert.deepEqual(sub.keptRootRetiredIds, ['ret1']);

    // 4. shareEncode & shareDecode (modes 0/1/2 + strict validation)
    const sampleHash = Uint8Array.of(0x03, 0x00, 0x63, 0x05, 0x01, 0x02, 0x03, 0x04);
    const enc = core.shareEncode(sampleHash, 'https://mozg4d.github.io/frame/');
    assert.equal(enc.status, 0);
    assert.ok(enc.url.startsWith('https://mozg4d.github.io/frame/#scene=v1.'));
    const dec0 = core.shareDecode(enc.url, 0);
    assert.equal(dec0.status, 0);
    assert.deepEqual([...dec0.bytes], [...sampleHash]);
    const v1Tok = enc.url.split('#scene=')[1];
    const dec2 = core.shareDecode(v1Tok, 2);
    assert.equal(dec2.status, 0);
    assert.deepEqual([...dec2.bytes], [...sampleHash]);
    assert.equal(core.shareDecode(v1Tok + '=', 2).status, 8);
    assert.equal(core.shareDecode(enc.url + '&scene=' + v1Tok, 0).status, 8);

    // 5. filePolicy (all 8 ops)
    assert.equal(core.filePolicy('normalizePath', { rel: 'a\\./b/../c.hash', allowUp: false }).normalized, 'a/c.hash');
    assert.equal(core.filePolicy('normalizePath', { rel: '../escape.hash', allowUp: false }).status, 2);
    assert.equal(core.filePolicy('normalizePath', { rel: 'sub/CON.hash', allowUp: true }).status, 3);
    const suffixes = core.filePolicy('modelExtensions').extensions;
    assert.deepEqual(suffixes, ['.hash','.stl','.obj','.gltf','.glb','.ply','.vtk','.3mf','.svg','.step','.stp','.dxf']);
    for (const ext of suffixes) {
      const filename = 'folder/part' + ext.toUpperCase() + '?q=1#top';
      const parsed = core.filePolicy('isModelExt', {filename});
      assert.equal(parsed.status, 0);
      assert.equal(parsed.parser, ({'.glb':'gltf','.stp':'step'})[ext] ?? ext.slice(1));
    }
    for(const filename of ['bad.exe','bad.exe?ok.hash','bad\0name.hash'])
      assert.equal(core.filePolicy('isModelExt',{filename}).status,5);
    assert.equal(core.filePolicy('isModelExt',{filename:'nested/'.repeat(1024)+'model.STP?x=1'}).parser,'step');
    const d1 = core.filePolicy('dependencyDigest', { pairs: [['b.hash', '2'], ['a.hash', '1']] }).digest;
    const d2 = core.filePolicy('dependencyDigest', { pairs: [['a.hash', '1'], ['b.hash', '2']] }).digest;
    assert.ok(d1 === d2 && d1.startsWith('dependencies:'));
    assert.equal(core.filePolicy('checkCycles', { nodeCount: 3, edges: [[0, 1], [1, 2], [2, 0]] }).status, 6);
    assert.equal(core.filePolicy('checkCycles', { nodeCount: 0x10000000, edges: [] }).status, 0);
    assert.equal(core.filePolicy('checkCycles', { nodeCount: 0x10000000, edges: [[0, 1]] }).status, 0);
    const sparseEdges = [[0, 0xfffffffd], [0xfffffffd, 0xfffffffe]];
    assert.equal(core.filePolicy('checkCycles', { nodeCount: 0xffffffff, edges: sparseEdges }).status, 0);
    assert.equal(core.filePolicy('checkCycles', { nodeCount: 0xffffffff, edges: [...sparseEdges, [0xfffffffe, 0]] }).status, 6);
    assert.equal(core.filePolicy('checkCycles', { nodeCount: 0xffffffff, edges: [[0, 0xffffffff]] }).status, 1);
    assert.equal(core.filePolicy('validateExport', { format: 'glb', hasIds: true, allowNonHashPartExport: false }).status, 1);
    assert.equal(core.filePolicy('validateExport', { format: 'hash', strictMaterials: true, materialWarningCount: 1 }).status, 11);
    const rd = core.filePolicy('validateExportRead', { totalBytes: 100, offset: 90, length: 50 });
    assert.equal(rd.status, 0);
    assert.equal(rd.end, 100);
    assert.equal(core.filePolicy('validateExportRead', { totalBytes: 100, offset: 101, length: 1 }).status, 1);
    assert.equal(core.filePolicy('validateFileRequest', { action: 'saveAs' }).status, 0);
    assert.equal(core.filePolicy('validateFileRequest', { action: 'bogus' }).status, 1);
    const sy = core.filePolicy('evaluateSync', { bound: true, localDirty: true, externalDirty: true, isReload: false });
    assert.equal(sy.status, 9);
    assert.equal(sy.isConflict, true);
    assert.equal(sy.diskChanged,true);
    const versions={bound:true,openBaseVer:'v1',diskVer:'v2'};
    assert(core.filePolicy('evaluateSync',versions).shouldReload);
    assert(core.filePolicy('evaluateSync',{...versions,localDirty:true}).isConflict);
    assert(core.filePolicy('evaluateSync',{...versions,isReload:true,reqBaseVer:'v0',reqDiskVer:'v2'}).isConflict);

    // 6. playerAssets: valid v1 & invalid version
    const fvOk = H.values.encode({ resources: ['tex/a.png', 'tex/a.png'], plugins: ['demo-plug'], stock: ['car'] });
    const pa = core.playerAssets([{ name: 'p1', version: 1, fvBytes: fvOk }]);
    assert.equal(pa.status, 0);
    assert.deepEqual(pa.resources, ['tex/a.png']);
    assert.deepEqual(pa.plugins, ['demo-plug']);
    assert.equal(pa.needCar, true);
    assert.equal(pa.needHuman, false);
    assert.equal(core.playerAssets([{ name: 'p1', version: 2, fvBytes: fvOk }]).status, 12);

    // 7. Malformed / null / bad-opcode fuzz guards on all 6 U7a exports
    assert.equal(ex.frame_wasm_hash_validate_plan_v2(0, 0), 0);
    assert.equal(ex.frame_wasm_hash_index_diff_v1(0, 0, 0), 0);
    assert.equal(ex.frame_wasm_hash_index_diff_v1(99, 0, 0), 0);
    assert.equal(ex.frame_wasm_export_subset_plan_v1(0, 0), 0);
    assert.equal(ex.frame_wasm_share_link_v1(0, 0, 0), 0);
    assert.equal(ex.frame_wasm_share_link_v1(99, 0, 0), 0);
    assert.equal(ex.frame_wasm_file_policy_v1(0, 0, 0), 0);
    assert.equal(ex.frame_wasm_file_policy_v1(99, 0, 0), 0);
    assert.equal(ex.frame_wasm_player_assets_v1(0, 0), 0);
    // Fuzz ESP1 crafted objAuthorCount = 0x10000000 (must fail closed without OOM)
    const pEsp = ex.frame_wasm_alloc(24);
    try {
      const u8E = new Uint8Array(api.memory.buffer, pEsp, 24);
      u8E.fill(0); u8E.set([0x45, 0x53, 0x50, 0x31]);
      new DataView(api.memory.buffer, pEsp, 24).setUint32(20, 0x10000000, true);
      assert.equal(ex.frame_wasm_export_subset_plan_v1(pEsp, 24), 0);
    } finally { ex.frame_wasm_free(pEsp); }
    return { u7Exports: u7Exports.length, diffCount: diffRows.length, shareUrlLen: enc.url.length };
  });

  await check('U9a portable Doc session/barrier/OT, plugin contract, Scene Control & field descriptor ABI', async () => {
    const core = await loadActualBrowserFrameWasmCore(), ex = api.exports;
    const u9Exports = [
      'frame_wasm_doc_session_v1',
      'frame_wasm_plugin_contract_v1',
      'frame_wasm_scene_control_v1',
      'frame_wasm_field_descriptor_batch_v1'
    ];
    for (const name of u9Exports) assert.equal(typeof ex[name], 'function', 'Missing U9a export ' + name);

    // 1. docSession: UTF-16 whitespace, <epoch>:<revision>, barrier state machine & batch OT
    assert.equal(core.docSession(0, ' \t\r\n\u00a0\u2003\u3000\ufeff'), true);
    assert.equal(core.docSession(0, ' \u00a0ok'), false);
    const parsed = core.docSession(1, { subOp: 0, a: 'ep-1:7', b: '' });
    assert.deepEqual(parsed, { ok: true, epoch: 'ep-1', revision: 7 });
    assert.equal(core.docSession(1, { subOp: 0, a: '0', b: '' }).ok, false);
    assert.equal(core.docSession(1, { subOp: 1, a: 'ep-1:8', b: 'ep-1:7' }), true);
    assert.equal(core.docSession(1, { subOp: 1, a: 'ep-2:0', b: 'ep-1:99' }), true);
    assert.equal(core.docSession(2, { action: 0, childOpen: false, expectedEpoch: 'ep-1' }).status, 1);
    const b1 = core.docSession(2, { action: 0, childOpen: true, portReady: true, expectedEpoch: 'ep-1' });
    assert.equal(b1.status, 0);
    assert.equal(b1.sealId, 1);
    const b2 = core.docSession(2, { ...b1, action: 1, reqSealId: b1.sealId, ackOk: true, ackVer: 'ep-1:2', liveVer: 'ep-1:2', liveEpochOrReason: 'ep-1' });
    assert.equal(b2.status, 0);
    assert.equal(core.docSession(2, { ...b2, action: 2, reqSealId: b1.sealId, ackVer: b2.ackVersion, liveVer: 'ep-1:2' }).status, 0);
    assert.equal(core.docSession(2, { ...b2, action: 2, reqSealId: b1.sealId, ackVer: b2.ackVersion, liveVer: 'ep-1:3' }).status, 3);
    const ot = core.docSession(3, { remoteOffset: 0, remoteRemoved: 1, remoteInserted: 3, spans: [{ offset: 10, removedLen: 2, insertedLen: 4 }] });
    assert.equal(ot.kept.length, 1);
    assert.equal(ot.kept[0].offset, 12);
    const otAmb = core.docSession(3, { remoteOffset: 5, remoteRemoved: 0, remoteInserted: 2, spans: [{ offset: 5, removedLen: 0, insertedLen: 1 }] });
    assert.equal(otAmb.kept.length, 0);

    // 2. pluginContract: manifest, tag declaration/params/plan, record value, catalogue, iconCatalogue, remap
    const mfOk = core.pluginContract(0, {
      manifest: { id: 'demo-kit', name: 'Demo', module: 'demo.js', icon: 'demo.svg', objects: [{ type: 'demo_box', name: 'Box', fields: { Size: 10 } }] },
      expectedDirId: 'demo-kit', existingObjectTypes: ['cube'], existingTagKinds: []
    });
    assert.equal(mfOk.status, 0);
    assert.notEqual(core.pluginContract(0, {
      manifest: { id: 'demo-kit', name: 'Demo', module: 'demo.js', icon: 'demo.svg', objects: [{ type: 'cube', name: 'Dup', fields: { Size: 10 } }] },
      expectedDirId: 'demo-kit', existingObjectTypes: ['cube'], existingTagKinds: []
    }).status, 0);
    const tagMeta = core.pluginContract(1, { tag: { fields: { Force: 10, Mode: ['A', 'B'] }, fieldOptions: { Force: { unit: 'N', minimum: 0 } }, multiple: true, inherit: 'additive' } });
    assert.equal(tagMeta.status, 0);
    assert.equal(tagMeta.meta.units.Force, 'N');
    assert.equal(core.pluginContract(2, { decl: tagMeta.meta, values: { Force: 25, Mode: 'B' }, bestEffort: false }).params.Force, 25);
    assert.notEqual(core.pluginContract(2, { decl: tagMeta.meta, values: { Force: -1 }, bestEffort: false }).status, 0);
    assert.equal(core.pluginContract(3, { key: 'a'.repeat(32), type: 3, recordTypes: { ['a'.repeat(32)]: 3 }, value: [1, 2, 3] }).status, 0);
    assert.equal(core.pluginContract(3, { key: 'a'.repeat(32), type: 5, recordTypes: { ['a'.repeat(32)]: 3 }, value: [1] }).status, 3);
    const tp = core.pluginContract(4, { decl: tagMeta.meta, kind: 'force', targetCount: 1, enabled: true, add: true, changes: { Force: 50 }, existing: [] });
    assert.equal(tp.status, 0);
    assert.equal(tp.plan[0].action, 1);
    {
      const label='Температура 🔧', alternate='Δ̈';
      const decl=core.pluginContract(1,{tag:{fields:{Force:10,Label:[label,alternate]}}}).meta;
      const common={Force:10,Label:label}, special={Force:-0,Label:alternate};
      const existing=[{targetIndex:1,kind:'force',params:special},{targetIndex:1,kind:'force',params:common},
        {targetIndex:2,kind:'force',params:{}},{targetIndex:3,kind:'force'}];
      const request={decl,kind:'force',targetCount:5,enabled:true,existing};
      const rows=[common,special,common,common,common].map((params,targetIndex)=>({
        targetIndex,action:[1,0,2,2,1][targetIndex],matchedTag:[-1,0,2,3,-1][targetIndex],params
      }));
      const output=core.pluginContract(4,H.values.encode(request));
      equalBytes(output,H.values.encode({status:0,error:'',plan:rows}),'projected tag rows preserve exact bytes');
      const removed=core.pluginContract(4,{...request,enabled:false});
      assert.deepEqual(removed.plan.map(r=>r.action),[0,3,3,3,0]);
      assert.ok(removed.plan.every(r=>r.params===null));
      assert.equal(core.pluginContract(4,{...request,targetCount:1000001,uid:'a'.repeat(32)}).status,8);
      for(const targetCount of [1.5,0xffffffff,0x100000000])
        assert.equal(core.pluginContract(4,{...request,targetCount}).status,6);
    }
    assert.equal(core.pluginContract(6, ['demo-kit/plugin.json']).status, 0);
    assert.notEqual(core.pluginContract(6, ['../bad/plugin.json']).status, 0);
    assert.equal(core.pluginContract(7, [{ id: 'demo-kit', name: 'Demo', icon: 'demo-kit/icon.svg' }]).status, 0);
    const rem = core.pluginContract(5, {
      authoring: { plugin: { id: 'p', type: 't', params: { Target: 'a'.repeat(32) } }, instanceCloud: [{ source: 'a'.repeat(32) }] },
      idMap: [['a'.repeat(32), 'b'.repeat(32)]], authorOwnerMap: [], rootRecordMap: [], hasRootMap: false, tagIdMap: [],
      availablePluginRefFields: ['Target'], pluginAvailable: true, availableTagKinds: []
    });
    assert.equal(rem.status, 0);
    assert.equal(rem.authoring.plugin.params.Target, 'b'.repeat(32));
    assert.equal(rem.authoring.instanceCloud[0].source, 'b'.repeat(32));

    // Commands validate before a panel or surface operation can reach the UI.
    const control = await freshBrowserCore(), handle = control.editorSession();
    for (const [name,action] of [['programs.panel','invalid'],['programs.surfaces','update'],['programs.surfaces','invalid']]) {
      const rejected = control.editorSessionExec(handle,0,{name,args:{action}},H.values);
      assert.equal(rejected.status,0);
      assert.equal(rejected.code,'INVALID_ARGUMENT');
      assert.equal(rejected.requests,undefined);
    }
    for (const op of ['panel','surfaces']) {
      const cmd = control.editorSessionExec(handle,0,{name:'programs.'+op,args:{}},H.values);
      assert.equal(cmd.status,1);
      assert.equal(cmd.requests.length,1);
      assert.equal(cmd.requests[0].kind,op==='panel'?25:26);
      assert.ok(!Object.hasOwn(cmd.requests[0].params,'op'));
      control.editorSessionExec(handle,2,{execId:cmd.execId},H.values);
    }
    // Surface layout and descriptor data are checked by the same contract as WebView2.
    const optsOk = core.sceneControl(1, { opts: { id: 'hud-1', anchor: 'center', width: 200, height: 100, background: '#202020' }, isPatch: false });
    assert.equal(optsOk.status, 0);
    assert.notEqual(core.sceneControl(1, { opts: { background: '#000;evil{}' }, isPatch: false }).status, 0);
    const rect = core.sceneControl(2, { cfg: { anchor: 'center', x: 10, y: -5, width: 200, height: 100 }, vpW: 801, vpH: 601, autoW: 0, autoH: 0 });
    assert.deepEqual(rect, { x: 311, y: 246, width: 200, height: 100 });
    function startupPlan(bridge,data,external=false){
      const rows = [['scene',true,external,[
        {kind:'source',id:'src',revision:0,name:'Source',payload:{language:'javascript',text:7}},
        {kind:'opaque',id:'program',revision:1,name:'Run',refs:[{kind:'record',owner:'scene',id:'src'}],
          payload:{format:'frame.scene-control',version:1,data}}
      ]]];
      return bridge.sceneControl(3,rows);
    }
    const startup = startupPlan(core,{source:0,context:'main',start:'ready',imports:{lib:0}});
    assert.equal(startup.ready,true);
    assert.equal(startup.plans[0].context,'main');
    assert.equal(startup.plans[0].ready,true);
    assert.equal(startup.plans[0].source,0);
    assert.equal(startup.plans[0].imports.lib,0);
    assert.equal(startup.sources.length,1);
    assert.equal(startup.sources[0].text,7);
    assert.equal(startupPlan(core,{source:0}).ready,false);
    assert.equal(startupPlan(core,{source:0,start:'ready'},true).plans.length,0);
    assert.equal(startupPlan(core,{source:0,start:'ready',bindings:[]}).ready,false);
    assert.equal(startupPlan(core,{source:0,context:'worker:w'}).plans[0].context,'worker:w');
    assert.equal(startupPlan(core,{source:-1}).plans[0].error.code,'INVALID_DESCRIPTOR');
    assert.equal(startupPlan(core,{source:1}).plans[0].error.code,'INVALID_DESCRIPTOR');
    assert.throws(()=>core.sceneControl(3,[['scene']]),/SC03|program table/);
    assert.notEqual(core.pluginContract(0, { manifest: { id: 'demo-kit' }, canonical: true }).status, 0);
    assert.notEqual(core.pluginContract(3, { key: 'a'.repeat(32), type: 1e30, value: [1] }).status, 0);
    assert.notEqual(core.pluginContract(4, { decl: tagMeta.meta, kind: 'force', targetCount: 1, enabled: true, existing: [{ targetIndex: -1, kind: 'force' }] }).status, 0);

    // 4. fieldDescriptorBatch & authorHistoryUnion
    const fd = core.fieldDescriptorBatch(0, [
      { minVal: 0, maxVal: 180, flags: 8 | 16 | 64 | 128 | 256 | 512 | 2048 | 4096, valueKind: 0 },
      { minVal: 0, maxVal: 180, flags: 8 | 16 | 32 | 64 | 2048 | 4096, valueKind: 0 },
      { minVal: 0, maxVal: 0, flags: 1, valueKind: 0 }
    ]);
    assert.equal(fd[0].access, 'read-write');
    assert.equal(fd[1].writeUnavailable, 'animated-field');
    assert.equal(fd[2].availability, 'missing-owner');
    const hu = core.fieldDescriptorBatch(1, { target: null, current: null, allocated: ['1'.repeat(32)] });
    assert.equal(hu.status, 0);
    assert.equal(hu.hasEnvelope, true);
    assert.deepEqual(hu.envelope.retired, ['1'.repeat(32)]);

    // 5. Loader parity + malformed/null fuzz guards on all 4 U9a exports
    assert.equal(api.docSession(0, '   \u3000'), true);
    assert.deepEqual(startupPlan(api,{source:0,context:'main',start:'ready',imports:{lib:0}}),startup);
    assert.equal(api.fieldDescriptorBatch(0, [{ minVal: 0, maxVal: 0, flags: 1, valueKind: 0 }])[0].availability, 'missing-owner');
    assert.equal(ex.frame_wasm_doc_session_v1(0, 0, 0), 0);
    assert.equal(ex.frame_wasm_doc_session_v1(99, 0, 0), 0);
    assert.equal(ex.frame_wasm_plugin_contract_v1(0, 0, 0), 0);
    assert.equal(ex.frame_wasm_plugin_contract_v1(99, 0, 0), 0);
    assert.equal(ex.frame_wasm_scene_control_v1(3, 0, 0), 0);
    assert.equal(ex.frame_wasm_scene_control_v1(99, 0, 0), 0);
    assert.equal(ex.frame_wasm_field_descriptor_batch_v1(0, 0, 0), 0);
    assert.equal(ex.frame_wasm_field_descriptor_batch_v1(99, 0, 0), 0);
    return { u9Exports: u9Exports.length, rectX: rect.x };
  });

  await check('U8a portable view shading, camera basis/framing/clips, Floating Origin, view.set, render & diagnostics ABI', async () => {
    const core = await loadActualBrowserFrameWasmCore(), ex = api.exports;
    const u8Exports = [
      'frame_wasm_shading_flags',
      'frame_wasm_view_camera_math_v1',
      'frame_wasm_needs_rebase',
      'frame_wasm_view_tools','frame_wasm_open_view','frame_wasm_close_view',
      'frame_wasm_render_settings_v1',
      'frame_wasm_doc_session_exec_v1'
    ];
    for (const name of u8Exports) assert.equal(typeof ex[name], 'function', 'Missing U8a export ' + name);

    // One metadata row per HASH ordinal, including renderer pipeline and transitions.
    const pipelines=[1,0,2,0,3,0,1,2,3];
    for(let h=0;h<pipelines.length;h++){
      const info=core.viewShading(h);
      assert.equal((info>>4)&3,pipelines[h]);
      assert.equal((info>>8)&15,[6,1,7,3,8,5,6,7,8][h]);
      assert.equal((info>>12)&15,[0,1,2,3,4,5,0,2,4][h]);
    }
    assert.equal(core.viewShading(9),0xffffffff);

    // 2. Basis, framing & clip planes
    const topBasis = core.viewCameraMath(0, [1, 0, Math.PI / 2, 0, 45]);
    assert.deepEqual(topBasis.slice(0, 9), [1, 0, 0, 0, 0, 1, 0, -1, 0]);
    for (const adapter of [core,api]) {
      for (const fov of [.01,45,179.97]) {
        const [focal,tan]=adapter.viewCameraMath(0,[0,.3,.4,.1,fov]).slice(10);
        assert.ok(Math.abs(tan/Math.tan(fov*Math.PI/360)-1)<1e-10);
        assert.ok(Math.abs(focal*tan-1)<2e-15);
      }
      assert.throws(()=>adapter.viewCameraMath(0,[1.5,0,0,0,45]));
      assert.throws(()=>adapter.viewCameraMath(0,[0,0,0,0,180]));
      assert.throws(()=>adapter.viewCameraMath(6,[1]));
      for (const state of [[0,.5,.4,.6],[0,-1.5,Math.PI/2,-.21],
               [1,0,Math.PI/2,0],[2,0,0,0],[3,Math.PI/2,0,0]]) {
        const p=[13.5,-8,.014],q=adapter.viewVector(false,...state,p);
        adapter.viewVector(false,0,.1,-.3,0,p);
        const back=adapter.viewVector(true,...state,q);
        assert.ok(back.every((x,j)=>Math.abs(x-p[j])<1e-13));
        const camera=[...state,.3,-.8,-.2,1,2.5,1.23];
        const [left,top,w,h]=[.6,-4,902.375,513],px=153.75,py=372;
        const ray=adapter.viewCameraMath(6,[...camera,px,py,w,h,.2,130]);
        const at=ray.slice(0,3).map((x,j)=>x+ray[3+j]*4);
        const [x,y,vis]=adapter.viewCameraMath(7,[...camera,...at,left,top,w,h]);
        assert.ok(Math.abs(x-left-px)<1e-9 && Math.abs(y-top-py)<1e-9 && vis===1,'Pick and projection ' + state);
        assert.deepEqual(ray.slice(6),state[0]?[0,129.8]:[.2,130]);
        const frame=adapter.viewCameraMath(5,[...camera.slice(0,9),200,40,999,2]);
        assert.equal(frame[12],state[0]<2?-1:1);
        assert.deepEqual(frame.slice(3,12),adapter.viewCameraMath(0,[...state,45]).slice(0,9));
      }
    }
    for(const adapter of [api,core]){
      const center=[15,23,100.1],scale=.23,roll=.27;
      const poses=Array.from({length:4},(_,k)=>adapter.viewCameraMath(8,[k]));
      const modes=[4,3,3,3];
      const encode=(separate=false,exact=false)=>adapter.storeViews(poses,modes,0,true,separate,exact,center,scale,roll);
      assert.equal(encode().length,12);
      poses[1][4]=31.9;
      const three=encode();
      assert.equal(three.length,23);
      const decoded=adapter.restoreViews(three,center,scale,roll);
      assert.equal(decoded.length,4);
      decoded.forEach((v,i)=>v.forEach((x,k)=>assert.ok(Math.abs(x-poses[i][k])<1e-12)));
      poses[0]=Array.from(three.subarray(0,12));
      assert.deepEqual(Array.from(encode(true,true)),[...three,...modes]);
      modes[1]=2.5;
      assert.throws(()=>encode());
      assert.throws(()=>adapter.restoreViews(three.subarray(0,22),center,scale,roll));
      assert.throws(()=>adapter.restoreViews(three,center,0,roll));
    }
    const frameOut = core.viewCameraMath(1, [0, 0, 0, 0, 100, 100, 100, -Math.PI / 4, Math.PI / 6, 0, 45, 0.01, 0, 0, 0]);
    assert.ok(frameOut && Math.abs(frameOut[0] - 50) < 1e-9 && frameOut[10] > 200);
    const clips = core.viewCameraMath(2, [0, 0, 0, 0, 0, 0, 3.19, 0, 0, 0, 0.001, 1, -1, -1, -1, 1, 1, 1, 0]);
    assert.ok(clips && clips[0] < 0.02 && clips[1] > 1.0);

    // The same decision is evaluated against independent host-owned origins.
    const anchor=[12000000,0,0];
    assert.equal(core.needsRebase([0,0,0],[128000,0,0]),false);
    assert.equal(core.needsRebase([0,0,0],anchor,true),false);
    assert.equal(core.needsRebase([0,0,0],anchor),true);
    assert.equal(core.needsRebase(anchor,anchor),false);
    assert.equal(core.needsRebase([0,0,0],[NaN,0,0]),false);

    // A single live state read supplies both admission and publication.
    // No model of the complete set of detached windows crosses this boundary.
    {
      const session=await freshBrowserCore(),h=session.editorSession(),values=H.values;
      const guid='ef'.repeat(16),camera=[0,0,1,0,0,0,0,0,0,0,-5,5];
      session.editorSessionHost(h,10,{sectionMask:4,entities:[{guid,name:'Target'}]},values);
      const begin=args=>session.editorSessionExec(h,0,{name:'view.set',args},values);
      const resume=(step,data)=>session.editorSessionExec(h,1,{
        execId:step.execId,replies:step.requests.map(({slot,kind})=>({slot,kind,ok:true,data}))
      },values);
      const plan=(args,state={})=>{
        const step=begin(args);
        if(step.status!==1)return step;
        assert.equal(step.requests.length,1);
        const [read]=step.requests;
        assert.equal(read.access,4);
        assert.equal(read.params,args.index??-1);
        return resume(step,{index:0,...state});
      };
      const apply=(args,state={})=>{
        const step=plan(args,state);
        assert.equal(step.status,1,step.message);
        assert.equal(step.requests.length,1);
        const [{params,access}]=step.requests;
        assert.equal(access,0);
        assert.equal(resume(step,{index:params.index??0}).ok,true);
        return params;
      };
      assert.deepEqual(apply({snap:true,quantize:true,pivot:true,uv:true}),
                       {snap:true,quantize:false,pivot:false,uv:true});
      assert.deepEqual(apply({quantize:true},{snap:true}),{snap:false,quantize:true});
      assert.deepEqual(apply({focus:'Target',mode:'edge',shading:'render-wire'}),
                       {focus:guid,mode:'edge',shading:'render-wire'});
      assert.equal(plan({focusSelection:true},{locked:true}).code,'INVALID_ARGUMENT');
      assert.equal(plan({focusSelection:true,focus:guid}).code,'INVALID_ARGUMENT');
      assert.equal(plan({focus:'not-found'}).code,'NOT_FOUND');
      assert.equal(plan({camera},{locked:true}).code,'INVALID_ARGUMENT');
      assert.equal(plan({index:4100}).code,'INVALID_ARGUMENT');
      assert.deepEqual(apply({index:4100,camera},{open:true,locked:true}),
                       {index:4100,camera,detached:4100});
      assert.equal(plan({camera:Array(65).fill(1)}).ok,false);
      assert.equal(plan({camera:[0,0,0,...camera.slice(3)]}).code,'INVALID_ARGUMENT');
      assert.equal(apply({index:1,focusSelection:true},{locked:true}).index,1);
      const tools=core.viewTools(0,15,15);
      assert.equal(tools,9);
      assert.equal(core.viewTools(tools,2,2),10);

      const count=1025,phaseInput=new Float64Array(15+6*count);
      phaseInput.set([1,0,0,0,0,0,64,1,0,0,0,0,0,count-1,count]);
      for(let i=0;i<count;i++)phaseInput.set([i,1,32,0,0,0],15+i*6);
      const phases=core.renderSettings(1,phaseInput,9+count);
      assert.equal(phases.status,0);
      assert.equal(phases.values.at(-1),3);
      assert.notEqual(core.renderSettings(1,phaseInput,9+count-1).status,0);
      phaseInput[14]=0xffffffff;
      assert.notEqual(core.renderSettings(1,phaseInput,9+count).status,0);

      const partCount=65537,part={cornerStart:0,cornerCount:1,normalCount:1,
        renderIndices:Uint32Array.of(0),normalRecords:Uint32Array.of(0,0)};
      const parts=Array.from({length:partCount},(_,cornerStart)=>({...part,cornerStart}));
      let nStep=session.editorSessionExec(h,0,{name:'diagnostics.normals',args:{id:guid,corners:[partCount-1]}},values);
      while(nStep.status===1){
        nStep=resume(nStep,{totalNormals:partCount,indices:new Uint32Array(partCount),parts});
      }
      assert.equal(nStep.ok,true,nStep.message);
      assert.equal(nStep.data.samples[0].corner,partCount-1);
      assert.equal(nStep.data.logicalVertexMismatches,0);
    }

    // 5. Render settings, phase & export preflight
    assert.equal(core.renderSettings(0, [NaN], 1).values[0], 64);
    for (const n of [1, 0x80000001, 0xffffffff]) assert.equal(core.renderSettings(0, [n], 1).values[0], n);
    const phase = core.renderSettings(1, [1, 0, 0, 0, 0, 0, 64, 1, 0, 0, 0, 0, 0, 0, 1, 0, 1, 32, 0, 0, 0], 10).values;
    assert.equal(phase[0], 3);
    assert.equal(phase[2], 0.5);
    assert.equal(core.renderSettings(2, [1, 0, 0, 0, 5, 60, 1920, 1080, 4096], 3).status, 1);
    assert.equal(core.renderSettings(2, [1, 1, 0, 0, 5, 60, 1920, 1080, 4096], 3).values[2], 6);
    const large = core.renderSettings(2, [1, 1, 0, 1, 2 ** 32 + 10, 2 ** 32 + 11, 1920, 1080, 4096], 3);
    assert.deepEqual(Array.from(large.values), [1, 2 ** 32 + 10, 2 ** 32 + 10]);
    assert.match(core.renderSettings(2, [1, 1, 0, 0, 1, 1, 4097, 1080, 4096], 3).error, /resolution/);

    // 6. Diagnostics (diagnostics.normals, diagnostics.pixels) & window reservations + fuzz guards
    {
      const ds = await freshBrowserCore(), dh = ds.editorSession(), dGuid = 'd1'.repeat(16);
      ds.editorSessionHost(dh, 10, { sectionMask: 4, entities: [{ guid: dGuid, name: 'NormMesh' }] }, H.values);
      let nStep = ds.editorSessionExec(dh, 0, { name: 'diagnostics.normals', args: { id: dGuid, corners: [0] } }, H.values);
      while (nStep.status === 1) {
        nStep = ds.editorSessionExec(dh, 1, {
          execId: nStep.execId,
          replies: nStep.requests.map(({ slot, kind }) => ({
            slot, kind, ok: true,
            data: {
              totalNormals: 1, indices: new Uint32Array([0, 0, 0]),
              parts: [{ cornerStart: 0, cornerCount: 3, normalCount: 1,
                renderIndices: new Uint32Array([0, 0, 9]), normalRecords: new Uint32Array([0, 0]) }]
            }
          }))
        }, H.values);
      }
      assert.equal(nStep.ok, true, nStep.message);
      assert.equal(nStep.data.invalidAliases, 1);
      assert.equal(nStep.data.samples.length, 1);
      let pStep = ds.editorSessionExec(dh, 0, { name: 'diagnostics.pixels', args: { points: [[0, 0], [1, 0]] } }, H.values);
      while (pStep.status === 1) {
        pStep = ds.editorSessionExec(dh, 1, {
          execId: pStep.execId,
          replies: pStep.requests.map(({ slot, kind }) => ({
            slot, kind, ok: true,
            data: { width: 10, height: 10, rect: [0, 0, 10, 10], xs: Uint32Array.of(0, 1), ys: Uint32Array.of(0, 0), rgba: Uint8Array.of(16, 16, 16, 255, 200, 10, 10, 255) }
          }))
        }, H.values);
      }
      assert.equal(pStep.ok, true, pStep.message);
      assert.equal(pStep.data.nonBackgroundPixels, 1);
    }
    const a=core.reserveView(1),b=core.reserveView(1),p=core.reserveView(0);
    assert.equal(a.index,a.panes[1]);
    assert.equal(p.index,p.panes[0]);
    assert.deepEqual([a.slot,b.slot,p.slot],[0,1,0]);
    assert.equal(new Set([...a.panes,...b.panes,...p.panes]).size,12);
    assert.equal(core.releaseView(a.panes[2]),false);
    assert.equal(core.releaseView(a.index),true);
    assert.equal(core.releaseView(a.index),false);
    assert.throws(()=>core.reserveView(4),/Invalid viewport reservation/);
    const again=core.reserveView(1);
    assert.deepEqual(again,a);
    for(const v of [again,b,p])assert.equal(core.releaseView(v.index),true);

    // Loader parity + malformed/null bounds guards
    assert.equal(api.viewShading(8) & 3, 3);
    assert.equal(ex.frame_wasm_view_camera_math_v1(0, 0, 0), 0);
    assert.equal(ex.frame_wasm_needs_rebase(0, 0, 0, Infinity, 1, 1, 0), 0);
    assert.equal(typeof ex.frame_wasm_plan_view_set_v1,'undefined');
    assert.equal(ex.frame_wasm_render_settings_v1(0, 0, 0, 0, 0), 1);
    assert.equal(ex.frame_wasm_doc_session_exec_v1(0, 0, 0, 0), 0);
    return { u8Exports: u8Exports.length, pipelines, clips };
  });

  await check('Numeric transform commands validate before touching selection or GPU state', async () => {
    const core = await freshBrowserCore(), h = core.editorSession(), values = H.values;
    const guid = 'af'.repeat(16);
    core.editorSessionHost(h, 10, {sectionMask:4, entities:[{guid,name:'Target'}]}, values);
    const begin = args => core.editorSessionExec(h, 0, {
      name: args.channel ? 'transform.set' : 'transform.apply', args
    }, values);
    const single = {channel:'position',axis:1,value:4};
    for (const args of [{position:[1,2,3]}, single]) {
      assert.equal(begin(args).code, 'NO_SELECTION');
      assert.equal(begin({...args,ids:[guid,guid]}).code, 'INVALID_ARGUMENT');
      for (const coordinates of [undefined, 'object']) {
        const step = begin({...args,ids:[guid],...(coordinates ? {coordinates} : {})});
        assert.equal(step.status, 1);
        assert.equal(step.requests.length, 1);
        const [{kind,params,access:publish}] = step.requests;
        assert.equal(kind, args.channel ? 7 : 109);
        assert.equal(publish, 1);
        assert.equal(params.coordinates, coordinates || 'world');
        assert.deepEqual(params.ids, [guid]);
        core.editorSessionExec(h, 2, {execId:step.execId}, values);
      }
    }
    assert.equal(begin({ids:[guid]}).code, 'INVALID_ARGUMENT');
    assert.equal(begin({ids:[guid],size:[0,-1,3]}).code, 'INVALID_ARGUMENT');
  });

  await check('Timed commands borrow live PSR intervals and return one ordered graph result', async () => {
    const core = await freshBrowserCore(), h = core.editorSession(), values = H.values;
    const parent = 'd1'.repeat(16), child = 'e2'.repeat(16);
    const local = [1,0,0,0,1,0,0,0,1,7,2,3], ids = [child,parent];
    const sync = core.editorSessionHost(h,10,{sectionMask:4|32,animation:{fps:60,endFrame:120},
      entities:[{guid:parent,name:'Parent'},{guid:child,parentGuid:parent,name:'Child',local}]},values);
    assert.ok(sync.ok);
    const frames = Array.from({length:4096},(_,i)=>i);
    const full = frames.map(frame=>({frame,value:Math.sin(frame*.1)*900,mode:'soft',auto:true}));
    const track = {keys:new Map(full.map(k=>[k.frame,{v:[k.value,0,0],interp:k.mode,auto:[true]}]))};
    const query = (frame,{morph=false,end=4095,damage}={})=>{
      const step = core.editorSessionExec(h,0,{name:'animation.sampleTransforms',args:{ids,timeSec:frame/60}},values);
      assert.equal(step.status,1,step.message);
      assert.equal(step.requests.length,1);
      const [read] = step.requests;
      assert.equal(read.params,frame);
      assert.equal(read.blob.length,34);
      assert.equal(H.hex(read.blob.subarray(0,16)),child);
      assert.equal(H.hex(read.blob.subarray(17,33)),parent);
      assert.equal(read.blob[16] | read.blob[33],0);
      const blob = core.timedChannelBytes(read.params,end,morph,[{nodeSlot:1,psrAxis:0,track,frames}],[]);
      assert.ok(blob.length <= 32+4*64);
      return core.editorSessionExec(h,1,{execId:step.execId,replies:[{
        kind:read.kind,slot:read.slot,ok:true,blob:damage?damage(blob):blob
      }]},values);
    };
    for(const frame of [0,127.5,4095]){
      const reply = query(frame);
      assert.ok(reply.ok,reply.message);
      assert.deepEqual(Object.keys(reply.data),['timeSec','frame','fps','objects']);
      assert.equal(reply.data.frame,frame);
      assert.deepEqual(reply.data.objects.map(row=>row.id),ids);
      const fullGraph = core.animTimedGraph({mode:'sampleTransforms',timeSecOrFrame:frame/60,endFrame:4095,
        requestedSlots:[0],nodes:[{}],tracks:[{nodeSlot:0,psrAxis:0,track,frames}]});
      assert.equal(fullGraph.status,0);
      const x = fullGraph.worlds[0][12];
      assert.deepEqual(reply.data.objects.map(row=>row.world.slice(12,15)),[[x+7,2,3],[x,0,0]]);
    }
    assert.equal(query(0,{morph:true}).code,'BUSY');
    assert.equal(query(127.5,{end:120}).code,'INVALID_ARGUMENT');
    assert.equal(query(0,{damage:b=>b.subarray(0,b.length-1)}).code,'INVALID_ARGUMENT');
    assert.equal(query(0,{damage:b=>{b[16]=2;return b;}}).code,'INVALID_ARGUMENT');
    assert.ok(query(0).ok);

    const keys=Array.from({length:17},(_,i)=>({frame:i*5,value:i*10,mode:'hard'}));
    const owner={keys:new Map(keys.map(k=>[k.frame,{v:[k.value,2,3],interp:k.mode}]))};
    const times=keys.map(k=>k.frame);
    const trajectory=(args,{empty=false,morph=false,damage=false}={})=>{
      const step=core.editorSessionExec(h,0,{name:'animation.trajectory',args:{id:child,...args}},values);
      assert.equal(step.status,1,step.message);
      const [read]=step.requests;
      assert.equal(read.params,null);
      assert.equal(read.blob.length,34);
      assert.equal(H.hex(read.blob.subarray(0,16)),child);
      assert.equal(H.hex(read.blob.subarray(17,33)),parent);
      const tracks=[{nodeSlot:1,psrAxis:0,track:owner,frames:times}];
      if(!empty)tracks.push({nodeSlot:0,psrAxis:0,track:owner,frames:times});
      const blob=core.timedChannelBytes(read.params,120,morph,tracks,[]);
      assert.equal(blob.length,16+tracks.length*(16+keys.length*64));
      return core.editorSessionExec(h,1,{execId:step.execId,replies:[{
        kind:read.kind,slot:read.slot,ok:true,blob:damage?blob.subarray(0,blob.length-1):blob
      }]},values);
    };
    const path=trajectory({frame:27});
    assert.ok(path.ok,path.message);
    assert.deepEqual(Object.keys(path.data),['id','keys','sample']);
    assert.equal(path.data.id,child);
    assert.deepEqual(path.data.keys.map(k=>k.frame),times);
    assert.deepEqual(path.data.keys[16].world,[320,2,3]);
    assert.deepEqual(path.data.sample,{frame:27,position:[54,2,3],world:[108,2,3]});
    assert.deepEqual(trajectory({}).data,{id:child,keys:path.data.keys});
    assert.deepEqual(trajectory({frame:27},{empty:true}).data,{id:child,keys:[]});
    assert.deepEqual(trajectory({frame:27},{morph:true}).data,{id:child,keys:[]});
    assert.equal(trajectory({frame:27},{damage:true}).code,'INVALID_ARGUMENT');
    for(const sampleCount of [0,1,513]){
      const result=core.animTimedGraph({mode:'trajectory',sampleCount,nodes:[{}],requestedSlots:[0],
        tracks:[{nodeSlot:0,psrAxis:0,track:owner,frames:times}]});
      assert.equal(result.samples.length,sampleCount?sampleCount+1:0);
      assert.equal(result.keys.length,keys.length);
    }
    const x={nodeSlot:0,psrAxis:0,track:owner,frames:times};
    const context={nodes:[{parent:1},{}],requestedSlots:[0],tracks:[x,{...x,nodeSlot:1}]};
    const pose=core.animTimedGraph({...context,mode:'author',timeSecOrFrame:27});
    assert.equal(pose.status,0);
    assert.equal(pose.localMm[12],54);
    assert.equal(pose.parentWorldMm[12],54);
    const controls=core.animTimedGraph({...context,mode:'motion',sampleCount:0});
    assert.equal(controls.status,0);
    assert.deepEqual(controls.samples,[]);
    assert.deepEqual(controls.ticks,[]);
    assert.equal(controls.keys[16].parent[12],160);
    assert.deepEqual(controls.keys[16].world,[320,0,0]);
    const peak=5e9+1,dates=[0,peak-1,peak,peak+1,1e10];
    const pulse={keys:new Map(dates.map(f=>[f,{v:[f===peak?0.5:0,0,0],interp:'hard'}]))};
    const motion=core.animTimedGraph({mode:'motion',sampleCount:16,nodes:[{}],requestedSlots:[0],
      tracks:[{nodeSlot:0,psrAxis:0,track:pulse,frames:dates}],endFrame:dates.at(-1),
      viewport:[2,0,0,0,0,0,0,0,0,1,0,0,0,1,100,100]});
    assert.equal(motion.status,0);
    assert.deepEqual(motion.keys.map(k=>k.frame),dates);
    assert.equal(motion.samples.length,65);
    assert.deepEqual(motion.ticks,[[50,50,0],[75,50,peak]]);

    const linear=(nodeSlot,psrAxis,span,value)=>({nodeSlot,psrAxis,frames:[0,span],
      track:{keys:new Map([0,span].map(t=>[t,{v:[value(t),value(t),value(t)],interp:'hard'}]))}});
    const viewport=[2,0,0,0,0,0,0,0,0,1,0,0,0,1,100,100];
    const parentPulse=core.animTimedGraph({mode:'motion',sampleCount:16,nodes:[{parent:1},{}],requestedSlots:[0],
      tracks:[linear(0,0,dates.at(-1),()=>0),{nodeSlot:1,psrAxis:0,track:pulse,frames:dates}],
      endFrame:dates.at(-1),viewport});
    assert.equal(parentPulse.keys.length,2,'Parent samples never become child keys');
    assert.deepEqual(parentPulse.ticks,motion.ticks);
    assert.ok(parentPulse.samples.some(p=>p[0]===.5),'Preserve a one-frame parent pulse on a long child span');
    const turns=core.animTimedGraph({mode:'motion',sampleCount:16,nodes:[{parent:1},{}],requestedSlots:[0],
      tracks:[linear(0,0,1024,()=>.6),linear(1,5,1024,f=>f*360/16)],endFrame:1024,viewport});
    assert.deepEqual(turns.ticks.map(t=>t[2]),Array.from({length:16},(_,i)=>i),
      'Coincident endpoints and midpoints cannot hide 64 parent revolutions');
    const skew=Float64Array.of(1,0,0,0, .5,1,0,0, 0,0,1,0, 10,20,30,1);
    const handleTrack={nodeSlot:0,psrAxis:1,frames:[0,60],track:{keys:new Map([
      [0,{v:[0,10,0],interp:'soft',tout:[null,20],hout:[null,8]}],
      [60,{v:[0,20,0],interp:'hard'}]
    ])}};
    const controls2=core.animTimedGraph({mode:'motion',sampleCount:0,nodes:[{parent:1},{localMm:skew}],
      tracks:[handleTrack],requestedSlots:[0]});
    assert.deepEqual(controls2.keys[0].world,[15,30,30]);
    assert.deepEqual(controls2.keys[0].outWorld,[19,38,30]);
    const allControls=core.animTimedGraph({mode:'motion',sampleCount:0,nodes:[{}],requestedSlots:[0],
      tracks:[{nodeSlot:0,psrAxis:0,track,frames}]});
    for(const controlFrame of [0,1,879,4094,4095]){
      const selected=core.animTimedGraph({mode:'motion',sampleCount:0,nodes:[{}],requestedSlots:[0],
        controlFrame,tracks:[{nodeSlot:0,psrAxis:0,track,frames}]});
      assert.deepEqual(selected.keys,[allControls.keys[controlFrame]],'Auto handles must preserve both neighboring intervals');
    }
    const future=core.animTimedGraph({mode:'author',nodes:[{}],requestedSlots:[0],timeSecOrFrame:500,
      tracks:[linear(0,0,60,()=>1.1e308)]});
    assert.equal(future.localMm[12],1.1e308,'An authoring pose can extend the timeline and preserve finite Float64');
  });

  await check('Suspended commands keep their own pending host requests, tickets and dirty slots', async () => {
    const core = await freshBrowserCore(), h = core.editorSession(), values = H.values;
    const begin = (name, args = {}) => core.editorSessionExec(h, 0, {name, args}, values);
    const resume = (step, data) => core.editorSessionExec(h, 1, {
      execId: step.execId, replies: step.requests.map(({slot, kind}) => ({slot, kind, ok: true, data})),
    }, values);
    core.editorSessionHost(h, 0, {document:{id:'d',epoch:'e',revision:0,ready:true},nowMs:1}, values);
    const active = begin('scene.new');
    assert.equal(active.status, 1);
    assert.equal(active.requests.length, 1);
    assert.equal(begin('docs.get').data.text, '');
    const join = begin('collab.join', {name:'Author'});
    assert.equal(join.data.participant.name, 'Author');
    assert.equal(join.diff, null);
    assert.equal(begin('scene.new').code, 'BUSY');
    const busy = core.editorSessionBatch(h, 0, {commands:[{name:'scene.new',args:{}}]}, values);
    assert.equal(busy.code, 'BUSY');
    assert.deepEqual(busy.evicted, []);
    const done = resume(active, {created:true});
    assert.equal(done.ok, true);
    assert.equal(done.data.created, true);
    assert.ok(done.diff);
    assert.throws(() => resume(active, {}), /no matching suspended execution/);
    const cancel = begin('scene.new');
    assert.equal(cancel.status, 1);
    assert.notEqual(cancel.execId, active.execId);
    assert.equal(core.editorSessionExec(h, 2, {execId: cancel.execId}, values).status, 2);
    assert.equal(begin('app.describe').ok, true);
  });

  await check('U13a live WasmDocumentSession collab, app.describe, docs and authorData (U10a stateless ABI retired)', async () => {
    const core = await freshBrowserCore(), ex = api.exports, values = H.values;
    assert.equal(ex.frame_wasm_collab_v1, undefined, 'frame_wasm_collab_v1 must be retired');
    assert.equal(ex.frame_wasm_app_describe_v1, undefined, 'frame_wasm_app_describe_v1 must be retired');
    assert.equal(typeof ex.frame_wasm_doc_session_host_v1, 'function', 'Missing frame_wasm_doc_session_host_v1');

    const h = core.editorSession();
    assert.ok(h > 0);
    {
      // 1. Canonical app.describe via live WasmDocumentSession
      const descRes = runDocumentCommand(core, h, 'app.describe', {}, values);
      assert.equal(descRes.ok, true);
      assert.equal(descRes.data.version, '1.3.0');
      assert.equal(descRes.data.units, 'millimetres; rotation degrees; screen CSS pixels');
      assert.equal(descRes.data.notes.length, 11);

      // 2. Full CollabStore lifecycle + Pending receipt state + 4 MiB eviction via WasmDocumentSession
      const doc1 = { id: 'doc-1', epoch: 'ep-1', revision: 0, ready: true };
      const sync = (nowMs) => core.editorSessionHost(h, 0, { document: doc1, nowMs }, values);
      assert.equal(sync(1000).ok, true);
      assert.equal(runDocumentCommand(core, h, 'collab.join', { name: '\u3000', task: '', ttlSeconds: 1800 }, values).ok, false);
      const jA = runDocumentCommand(core, h, 'collab.join', { name: 'Alice', task: 'cad', ttlSeconds: 60 }, values);
      const jB = runDocumentCommand(core, h, 'collab.join', { name: 'Bob', task: 'uv', ttlSeconds: 60 }, values);
      assert.equal(jA.ok, true);
      assert.equal(jB.ok, true);
      const sA = jA.data.participant.id, sB = jB.data.participant.id;

      const rootGuid = '11111111111111111111111111111111', childGuid = '22222222222222222222222222222222';
      assert.equal(core.editorSessionHost(h, 1, { owners: [{ hash: rootGuid, parentHash: '' }, { hash: childGuid, parentHash: rootGuid }] }, values).ok, true);
      assert.equal(sync(1100).ok, true);
      assert.equal(runDocumentCommand(core, h, 'collab.claim', { session: sA, ids: ['missing', 'missing'] }, values).code, 'INVALID_ARGUMENT');
      assert.equal(runDocumentCommand(core, h, 'collab.claim', { session: sA, ids: ['missing'] }, values).code, 'NOT_FOUND');
      const cA = runDocumentCommand(core, h, 'collab.claim', { session: sA, ids: [rootGuid] }, values);
      assert.equal(cA.ok, true);
      assert.equal(sync(1200).ok, true);
      const cB = runDocumentCommand(core, h, 'collab.claim', { session: sB, ids: [childGuid] }, values);
      assert.equal(cB.ok, true);
      assert.equal(cB.data.overlaps.length, 1);
      assert.equal(cB.data.overlaps[0].id, cA.data.claim.id);
      assert.equal(sync(1300).ok, true);
      assert.equal(runDocumentCommand(core, h, 'collab.release', { session: sB, claim: cA.data.claim.id }, values).code, 'NOT_OWNER');

      const key1 = new Uint8Array([1, 2, 3, 4]);
      const key2 = new Uint8Array([5, 6, 7, 8]);
      assert.equal(sync(1400).ok, true);
      const b1 = core.editorSessionHost(h, 4, { sessionId: sA, requestId: 'req1', name: 'scene.create', keyBytes: key1 }, values);
      assert.equal(b1.ok, true);
      assert.equal(b1.kind, 0);
      // Verify fixed Pending receipt state while in flight!
      const pend = runDocumentCommand(core, h, 'collab.request', { session: sA, requestId: 'req1' }, values);
      assert.equal(pend.ok, true);
      assert.equal(pend.data.state, 'pending');
      assert.equal(sync(1500).ok, true);
      const reuse = core.editorSessionHost(h, 4, { sessionId: sA, requestId: 'req1', name: 'scene.create', keyBytes: key2 }, values);
      assert.equal(reuse.ok, false);
      assert.equal(reuse.code, 'REQUEST_ID_REUSED');
      assert.equal(sync(1600).ok, true);
      const f1 = core.editorSessionHost(h, 6, { sessionId: sA, requestId: 'req1', ok: true, hasPayload: true, payload: { a: "a".repeat(3000000) } }, values);
      assert.equal(f1.ok, true);
      assert.equal(f1.receipt.state, 'complete');
      assert.equal(f1.receipt.result.a,"a".repeat(3000000));
      assert.equal(sync(1700).ok, true);
      core.editorSessionHost(h, 4, { sessionId: sA, requestId: 'req2', name: 'scene.create', keyBytes: key2 }, values);
      assert.equal(sync(1800).ok, true);
      const f2 = core.editorSessionHost(h, 6, { sessionId: sA, requestId: 'req2', ok: true, hasPayload: true, payload: { b: "b".repeat(2000000) } }, values);
      assert.equal(f2.ok, true);
      assert.equal(sync(1900).ok, true);
      const r1 = runDocumentCommand(core, h, 'collab.request', { session: sA, requestId: 'req1' }, values);
      assert.equal(r1.ok, true);
      assert.equal(r1.data.resultAvailable, false);

      // 3. Docs SyncDocLoad + surrogate split rejection
      const dl = core.editorSessionHost(h, 2, { text: 'Hello 😀\nWorld' }, values);
      assert.equal(dl.ok, true);
      const splitRes = runDocumentCommand(core, h, 'docs.replace', { start: 7, end: 8, expected: 'Hello 😀\nWorld'.slice(7, 8), text: 'x', version: dl.data.version }, values);
      assert.equal(splitRes.ok, false);
      assert.match(splitRes.message, /surrogate/);

      // 4. Loader parity & malformed/null guards
      const lh = api.editorSession();
      assert.ok(lh > 0);
      assert.equal(runDocumentCommand(api, lh, 'app.describe', {}, values).data.version, '1.3.0');
        assert.equal(ex.frame_wasm_doc_session_host_v1(0, 0, 0, 0), 0);
      assert.equal(ex.frame_wasm_doc_session_host_v1(h, 99, 0, 0), 0);
    }
    return { retiredExports: 2, liveSessionOps: 8 };
  });

  await check('U11 portable mesh.create, diagnostics.mesh DMSH, timeline transport and physics counts ABI', async () => {
    const core = await loadActualBrowserFrameWasmCore();
    // Exercise the same validated upload requests that reach WebGPU.
    {
      const host = await freshBrowserCore(), h = host.editorSession(), values = H.values;
      const begin = (name, args) => host.editorSessionExec(h, 0, {name,args}, values);
      const abort = step => host.editorSessionExec(h, 2, {execId:step.execId}, values);
      const geometry = {vertices:[0,0,0,10,0,0,0,10,0],indices:[0,1,2]};
      const checkUpload = (step, kind, expected) => {
        assert.equal(step.status, 1, step.message);
        const [{kind:actual,params,blob,access:publish}] = step.requests;
        assert.equal(actual,kind);
        assert.equal(publish,1);
        assert.equal(params.vertexCount,3);
        assert.equal(params.indexCount,3);
        assert.deepEqual([...new Float32Array(blob.buffer,blob.byteOffset,9)],geometry.vertices);
        assert.deepEqual([...new Uint32Array(blob.buffer,blob.byteOffset+36,3)],geometry.indices);
        assert.equal(blob.byteLength,expected);
        abort(step);
        return params;
      };
      const ok = checkUpload(begin('mesh.create',{...geometry,storage:'texture',creaseAngle:30}),140,48);
      assert.equal(ok.storage,'texture');
      assert.equal(ok.creaseAngle,30);
      for (const bad of [{indices:[0,1,9]},{storage:'bogus'},{creaseAngle:200}])
        assert.equal(begin('mesh.create',{...geometry,...bad}).code,'INVALID_ARGUMENT');
      const id = 'c7'.repeat(16), kind = host.creationCatalog().sessionKinds.get('mesh');
      const target = flags => {
        host.editorSessionMeshMeta(h,0,[{meshIndex:0,vertexCount:3,triCount:1,flags}]);
        host.editorSessionHost(h,10,{sectionMask:4,entities:[{guid:id,kind,name:'Target',meshIndex:0}]},values);
      };
      const replace = extra => begin('mesh.replace',{...geometry,id,...extra});
      target(1<<11);
      assert.equal(replace().code,'UNSUPPORTED');
      target(1<<12);
      assert.match(replace().message,/sourceFaces/);
      target(2);
      assert.match(replace().message,/UVs/);
      const req = {sourceFaces:[0],uv:[0,0,1,0,0,1]};
      const packed = checkUpload(replace(req),92,76);
      assert.equal(packed.sourceFaceCount,1);
      assert.equal(packed.uvFloatCount,6);

      for(const frames of [undefined,1025]){
        const step=begin('diagnostics.frame',frames?{frames}:{});
        assert.equal(step.status,1);
        assert.equal(step.requests[0].params.frames,frames??3);
        assert.equal(step.requests[0].access,0);
        abort(step);
      }
    }

    // 2. diagnostics.mesh via WasmDocumentSession
    const cubeVerts = new Float32Array([
      0, 0, 0, 10, 0, 0, 10, 10, 0, 0, 10, 0,
      0, 0, 10, 10, 0, 10, 10, 10, 10, 0, 10, 10
    ]);
    const cubeIdx = new Uint32Array([
      0, 2, 1, 0, 3, 2, 4, 5, 6, 4, 6, 7,
      0, 1, 5, 0, 5, 4, 2, 3, 7, 2, 7, 6,
      0, 4, 7, 0, 7, 3, 1, 2, 6, 1, 6, 5
    ]);
    const dmSession = await freshBrowserCore(), dmH = dmSession.editorSession(), dmGuid = 'd2'.repeat(16);
    dmSession.editorSessionHost(dmH, 10, { sectionMask: 4, entities: [{ guid: dmGuid, name: 'Cube' }] }, H.values);
    const runDiagMesh = (cells, cellRanges) => {
      let step = dmSession.editorSessionExec(dmH, 0, {
        name: 'diagnostics.mesh', args: { id: dmGuid, geometry: true, cells }
      }, H.values);
      while (step.status === 1) {
        step = dmSession.editorSessionExec(dmH, 1, {
          execId: step.execId,
          replies: step.requests.map(({ slot, kind }) => ({
            slot, kind, ok: true,
            data: {
              vertices: 8, triangles: 12, storage: 'buffer', generated: true, visible: true,
              boundsMin: [0, 0, 0], boundsMax: [10, 10, 10],
              positions: cubeVerts, indices: cubeIdx, cellRanges
            }
          }))
        }, H.values);
      }
      return step;
    };
    const dmStep = runDiagMesh([3], [{ id: 3, start: 0, count: 4 }]);
    assert.equal(dmStep.ok, true, dmStep.message);
    const dm = dmStep.data;
    assert.equal(dm.finite, true);
    assert.equal(dm.indicesValid, true);
    assert.ok(Math.abs(dm.signedVolume - 1000.0) < 1e-9);
    assert.equal(dm.positionsSHA256.length, 64);
    assert.equal(dm.indicesSHA256.length, 64);
    assert.equal(dm.cells.length, 1);
    assert.equal(dm.cells[0].id, 3);
    assert.equal(dm.cells[0].vertices, 4);
    assert.equal(dm.cells[0].positionsSHA256.length, 64);
    assert.equal(runDiagMesh([0], [{ id: 0, start: 6, count: 5 }]).ok, false);

    // 3. animTimeline transport ops (2=Play, 3=Pause, 4=SetLoop)
    const st12 = new Float64Array([60, 0, 120, 0, 0.5, 0, 0, 0, 0, 0, 0, 0]);
    assert.equal(core.animTimeline(2, st12, 0, 0, 0).status, 0);
    assert.equal((st12[5] & 1), 1);
    assert.equal(st12[4], 0);
    assert.equal(core.animTimeline(4, st12, 0, 0, 1).status, 0);
    assert.equal((st12[5] & 2), 2);
    assert.equal(core.animTimeline(3, st12, 0, 0, 0).status, 0);
    assert.equal((st12[5] & 1), 0);
    assert.equal((st12[5] & 2), 2);

    // 4. Ordered physics mass binding, including removal of every override
    const cage=core.createPhysicsCage(new Float64Array(12),new Uint32Array(),new Float64Array());
    const pc = core.bindPhysics({ version: 1, enabled: true, defaultMass: 0, gravity: [0, -9810, 0], damping: 0.04, stiffness: 0.9, bendStiffness: 0.25, followStiffness: 0, substeps: 4, groundY: null, colliders: [], masses: { v1: 1.5, v2: 0.25 } },
      ['v0', 'v1', 'v2', 'v3'], cage.handle);
    assert.equal(pc.vertexCount, 4);
    assert.equal(pc.dynamicVertices, 2);
    assert.equal(pc.pinnedVertices, 2);
    core.splinePhysicsStep(cage,1/60);
    assert.ok(cage.outPos[1]===0 && cage.outPos[4]<0 && cage.outPos[7]===cage.outPos[4] && cage.outPos[10]===0);
    core.bindPhysics(null,['v1','v2','v3','v0'],cage.handle);
    core.splinePhysicsStep(cage,1/60);
    assert.deepEqual(Array.from(cage.outPos),new Array(12).fill(0));
    core.releasePhysicsCage(cage);

    return { signedVolume: dm.signedVolume, dynamicVertices: pc.dynamicVertices };
  });

  await check('U12a live WASM FrameWasmDocument (SceneStore + CommandBus + zero-JSON FrameValue dispatch)', async () => {
    const core = await freshBrowserCore();
    const values = H.values;

    const defH = core.editorSession();
    assert.ok(defH > 0);
    assert.equal(core.editorSession(), defH);
    for (const retired of ['create','reset','destroy','dispatch'])
      assert.equal(api.exports['frame_wasm_doc_session_'+retired+'_v1'], undefined);

    const h = core.editorSession();
    assert.ok(h > 0);
    {
      const desc = runDocumentCommand(core, h, 'app.describe', {}, values);
      assert.equal(desc.ok, true);
      assert.ok(desc.data.toolCount >= 35);
      assert.equal(desc.data.units, 'millimetres; rotation degrees; screen CSS pixels');

      // scene.catalogue (strict FrameValue decode catches duplicate keys!)
      const boltCat = runDocumentCommand(core, h, 'scene.catalogue', { type: 'bolt', params: { type: 'DIN 912', size: 'M3' } }, values);
      assert.equal(boltCat.ok, true);
      assert.equal(boltCat.data.type, 'bolt');
      assert.equal(boltCat.data.size, 'M3');
      assert.ok(Array.isArray(boltCat.data.choices.size) && boltCat.data.choices.size.includes('M3'));
      assert.ok(Array.isArray(boltCat.data.choices.length) && boltCat.data.choices.length.length > 0);
      const badCat = runDocumentCommand(core, h, 'scene.catalogue', { type: 'unknown_u12a_type' }, values);
      assert.equal(badCat.ok, false);

      // docs.* lifecycle on live WASM SceneStore::documentation()
      const d0 = runDocumentCommand(core, h, 'docs.get', {}, values);
      assert.equal(d0.ok, true);
      assert.equal(d0.data.text, '');
      const d1 = runDocumentCommand(core, h, 'docs.create', { text: 'Live WASM SceneStore doc', version: d0.data.version }, values);
      assert.equal(d1.ok, true);
      assert.equal(d1.data.text, 'Live WASM SceneStore doc');
      const dSearch = runDocumentCommand(core, h, 'docs.search', { query: 'SceneStore' }, values);
      assert.equal(dSearch.ok, true);
      assert.equal(dSearch.data.matches.length, 1);
      assert.equal(dSearch.data.matches[0].start, 10);
      const dStale = runDocumentCommand(core, h, 'docs.update', { text: 'stale', version: d0.data.version }, values);
      assert.equal(dStale.ok, false);
      assert.equal(dStale.code, 'CONFLICT');

      // collab.* on live WASM FrameAiSessionState
      const cj = runDocumentCommand(core, h, 'collab.join', { name: 'U12aWasm', task: 'verify' }, values);
      assert.equal(cj.ok, true);
      const sid = cj.data.participant.id;
      const cm = runDocumentCommand(core, h, 'collab.message', { session: sid, text: 'hello live bus' }, values);
      assert.equal(cm.ok, true);
      const ce = runDocumentCommand(core, h, 'collab.events', { session: sid, after: 0 }, values);
      assert.equal(ce.ok, true);
      assert.ok(ce.data.events.some(e => e.type === 'message' && e.text === 'hello live bus'));

      // authorData.* on live WASM SceneStore::authorData()
      const a0 = runDocumentCommand(core, h, 'authorData.get', { owner: 'scene' }, values);
      assert.equal(a0.ok, true);
      assert.equal(a0.data.data.revision, 0);

      // api.batch on live WASM CommandBus
      const bat = core.editorSessionBatch(h, 0, {commands:[
        { name: 'docs.get', args: {} },
        { name: 'scene.catalogue', args: { type: 'cube' } }
      ]}, values);
      assert.equal(bat.ok, true);
      assert.equal(bat.receipt.results.length, 2);
      assert.equal(bat.receipt.results[1].result.type, 'cube');
      const next = await freshBrowserCore();
      const pristine = runDocumentCommand(next, next.editorSession(), 'docs.get', {}, values);
      assert.equal(pristine.ok, true);
      assert.equal(pristine.data.text, '');
      assert.notEqual(runDocumentCommand(core, h, 'docs.get', {}, values).data.text, '');
    }
    return { liveCommandBusVerified: true };
  });

  await check('U12b unified portable Gizmo Math & Gesture Policy (zero-JSON WASM parity)', async () => {
    const core = await loadActualBrowserFrameWasmCore();
    const tables = core.gizmoCanonicalTables();
    assert.equal(tables.three.length, 13);
    assert.equal(Object.keys(tables.curve).length, 7);
    assert.equal(tables.curve.RZ.length, 33);
    assert.strictEqual(core.gizmoCanonicalTables(), tables, 'Decode static gizmo geometry once per instance');
    assert.deepEqual(tables.views.map(v => v.length), [13, 7, 7, 7]);
    assert.deepEqual([tables.armDip, tables.extent, tables.flatExtent], [75, 10, 3.35]);
    // The 00692c0c0c4e PWA published its handles in this order, including the YZ axis swap.
    const handles = createHash('sha256');
    for (const view of tables.views) {
      for (const p of view) handles.update(p.handle).update(Uint32Array.of(p.hex))
        .update(p.positions).update(Uint8Array.from(p.indices));
    }
    for (const [name, points] of Object.entries(tables.curve))
      handles.update(name).update(Float64Array.from(points.flat()));
    assert.equal(handles.digest('hex'), '915a5c2f51268d4099766fd1a8bb7c73b2e1d7a2f9c454a32834414802813889');

    // D2 signs use the same normalized ray as picks, even in Object-space ortho.
    for (const kind of [0, 1, 2, 3]) for (const scale of [0.0007, 1, 200]) {
      const record = [kind, .3, -.7, -.1, .25, -.125, .5, .75, .625, 1.1, 327.5, 241.5, 853, 492, -.1, 20];
      const center = [128000.5, -333000.75, 456000.625];
      const eye = core.viewCameraMath(6, record).slice(0, 3).map((v, i) => v / scale + center[i]);
      const basis = [[0, -1, 0], [.8, 0, -.6], [.6, 0, .8]];
      for (const offset of [[0, 0, 0], [-2, 1, 5], [3, -4, 1]]) {
        const pivot = eye.map((x, i) => x + offset[i]);
        const expected = basis.map(a => a.reduce((s, x, i) => s + x * (eye[i] - pivot[i]), 0) >= 0 ? 1 : -1);
        assert.deepEqual(core.viewCameraMath(13, [...record, ...center, scale, ...pivot, ...basis.flat()]), expected);
      }
    }
    assert.throws(() => core.viewCameraMath(13, Array(31).fill(0)), /Invalid camera record/);
    assert.throws(() => core.viewCameraMath(13, Array(32).fill(0)), /Invalid camera normalization/);

    // Quant / Snap / Radial rotate steps
    assert.equal(core.gizmoStep(3, 100, 1), 10);
    assert.equal(core.gizmoStep(3, 250, 1), 5);
    assert.equal(core.gizmoStep(3, 450, 1), 1);
    assert.ok(Math.abs(core.gizmoStep(0, 0.5) - 10) < 1e-9);

    // D10 Skew with 0.1 quant
    const sk = core.gizmoSkewDelta([0, 0, 0], [1, 0, 0], [0, 1, 0], [0, 0, 0], [0.27, 0, 0], 1.0, true);
    assert.equal(sk.valid, true);
    assert.ok(Math.abs(sk.amount - 0.3) < 1e-12);
    assert.ok(Math.abs(sk.delta[4] - 0.3) < 1e-12);

    // D11 world-proportional uniform scale + zero-deadzone floor
    const sc1 = core.gizmoScaleDelta(true, false, false, false, [0, 0, 0], [1, 0, 0], [0, 0, 0], [0, 0, 0], 10, 2, 0.01, 0, 10, 0, 0, 0, 0, -Math.SQRT2 * 2.5, 1.0);
    assert.equal(sc1.valid, true);
    assert.ok(Math.abs(sc1.factor - 1.5) < 1e-9);

    // D13 drag threshold (2px plain mouse spline vs 6px other)
    assert.equal(core.gestureDragThreshold(1, true, false, false, false, 0, 1), 2);
    assert.equal(core.gestureDragThreshold(1, true, false, true, false, 0, 1), 6);
    assert.equal(core.gestureDragThreshold(0, false, false, false, false, 0, 1), 6);
    const travel=(use,type,ctrl=false,scale=1)=>core.gestureDragThreshold(1,true,false,ctrl,false,type,scale,use);
    assert.equal(travel('control','mouse'),2);
    assert.equal(travel('control','mouse',true),4);
    assert.equal(travel('control','touch'),4);
    assert.equal(travel('click','touch'),6);
    assert.equal(travel('click','mouse'),4);
    assert.equal(travel('click','pen',true,1.5),6);

    for (const part of ['scale0', 'scale1', 'scale2']) {
      assert.equal(core.gizmoPress(part, true, false), 'skew');
      assert.equal(core.gizmoPress(part, true, true), 'marquee');
    }
    assert.equal(core.gizmoPress('scale', true, false), 'marquee');
    assert.equal(api.exports.frame_wasm_viewport_sel_policy_v1(1, 8, 0) >>> 0, 0xffffffff);

    // D15 PivotKey focusLost rollback
    const p1 = core.gesturePivotKey(0, false, false, null, 1.0);
    assert.equal(p1.pivotEdit, true);
    assert.equal(p1.held, true);
    const p2 = core.gesturePivotKey(4, p1.pivotEdit, false, p1, 2.0);
    assert.equal(p2.pivotEdit, false);
    assert.equal(p2.held, false);

    // D19 6-plane homogeneous marquee clip & native helper wireframe & bounds flash clip
    const planes = [[1,0,0,1],[-1,0,0,1],[0,1,0,1],[0,-1,0,1],[0,0,1,-0.1],[0,0,-1,10]];
    assert.equal(core.marqueeClip6P([-2,0,1,1],[2,0,1,1],planes), true);
    assert.equal(core.marqueeClip6P([-2,2,1,1],[2,2,1,1],planes), false);
    const light = core.nativeHelperShape(3, [1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1], 1.0, 16, 9);
    assert.equal(light.points.length, 4);
    assert.equal(light.edges.length, 3);
    assert.ok(Math.abs(light.points[1][0] - 62) < 1e-9);
    const box = {min:[-.4,-.3,2],max:[.4,.3,3]};
    const camera = [0,0,0,0,0,0,0,0,3.2,2,0,0,0,1,400,200,.1,10];
    const flash = core.boundsFlash([box],camera);
    const back=core.setViewVolume(camera);
    assert.ok(back[0]===0&&back[1]===0&&back[2]===-1);
    assert.equal(core.viewBox(box.min,box.max,true),2);
    assert.equal(core.viewBox([-1,-1,-1],[1,1,1],true),1);
    assert.equal(core.viewBox([-1,-1,-2],[1,1,-1]),0);
    assert.equal(core.viewBox([2.01,0,1],[3,1,2]),0);
    assert.equal(core.viewBox([2,0,1],[3,1,2]),1);
    assert.equal(core.viewBox([0,0,10],[0,0,10]),1);
    assert.equal(core.viewBox([0,0,11],[0,0,12]),0);
    // A roll changes the short side. The near plane stays in camera space.
    assert.equal(core.viewBox([1.5,0,2],[1.6,0,2.2]),1);
    core.setViewVolume(camera.with(3,Math.PI/2));
    assert.equal(core.viewBox([1.5,0,2],[1.6,0,2.2]),0);
    for(const kind of [0,1,2,3]){
      const origin=[2**39,-(2**35),1000],zoom=1.6;
      const test=[kind,.49,-.9,1.35,.2,-.4,.3,.1,.37,zoom,...origin,.003,571,247,.61,9];
      core.setViewVolume(test);
      const axes=[[1,0,0],[0,1,0],[0,0,1]].map(a=>core.viewVector(true,kind,...test.slice(1,4),a));
      const expected=(a,b)=>{
        let all=true,mask=63;
        for(let i=0;i<8;i++){
          const p=origin.map((c,k)=>(((i>>k)&1?b:a)[k]-c)*test[13]);
          const [x,y,z]=axes.map(axis=>axis.reduce((v,q,k)=>v+q*p[k],0));
          const d=3.2-z-test[8],h=(kind?1:d)/zoom,w=h*571/247;
          const ds=[w+x+.5,w-x-.5,h+y-.3,h-y+.3,d-test[16],test[17]-d];
          ds.forEach((v,k)=>{if(v>=0)mask&=~(1<<k);else all=false;});
        }
        return mask?0:all?2:1;
      };
      const counts=[0,0,0];
      for(let j=0;j<1200;j++){
        const lo=origin.map((v,k)=>v+1800*Math.sin(j*(k+1.5)*.138)-120);
        const hi=lo.map((v,k)=>v+(j%13)*32+k*7);
        const value=expected(lo,hi);counts[value]++;
        assert.equal(core.viewBox(lo,hi,true),value);
        assert.equal(core.viewBox(lo,hi),Number(value>0));
      }
      assert.ok(counts.every(Boolean),String(counts));
    }
    assert.equal((flash.match(/M/g) || []).length, 12);
    assert.equal(core.boundsFlash(Array(321).fill(box),camera),flash.repeat(321));
    assert.equal(core.boundsFlash([box],camera,[1,0,0,0,0,1,0,0,0,0,1,0,100,0,0,1]),'');
    return { u12bVerified: true };
  });

  await check('U14a unified C++23 FrameValue, Plant Foliage, MTL & Indexed Mesh Writers', async () => {
    const core = await loadActualBrowserFrameWasmCore();
    // 1. FrameValue parity: deep nesting, -0, lone surrogates, typed arrays, CommandKey ordering & error guards
    const sample = {
      z: 1, a: -0, str: '\ufeffРусский 😀\n\t', lone: '\ud800x\udfff',
      nil: null, undef: undefined, bools: [true, false],
      nums: [0, -0, 1.5, Number.MAX_SAFE_INTEGER, -Number.MAX_SAFE_INTEGER, Infinity, -Infinity, NaN],
      u8: new Uint8Array([0, 13, 255]), f64: new Float64Array([0, -0, Math.PI]),
      nested: [{ str: '\ufeffРусский 😀\n\t' }]
    };
    for (const codec of [H.values, accelerated.values]) {
      const wire = codec.encode(sample);
      const back = codec.decode(wire);
      assert.deepEqual(back, sample);
      assert.ok(Object.is(back.a, -0));
      assert.ok(Object.is(back.nums[1], -0));
      const strs = codec.strings(wire);
      assert.ok(strs.has(sample.str) && strs.has(sample.lone) && strs.has('nested'));
      // Replacers marshal individual number tokens, plain arrays use packed Float64 blocks.
      for (const numbers of [[1, -2, 3], [0, 2147483647, -2147483648], [1, 5, 2147483648], [1, 2, -0], sample.nums]) {
        const packed = codec.encode(numbers);
        assert.deepEqual(codec.encode(numbers, (_key, value) => value), packed);
        assert.deepEqual(codec.decode(packed), numbers);
      }
      const mixed = [1, 2, 3, { [sample.lone]: sample.str, again: sample.lone }, sample.f64.subarray(1)];
      assert.deepEqual(codec.decode(codec.encode(mixed)), mixed);
      // CommandKey canonical ordering (including UTF-8 supplementary scalar order) & root[3] undefined rule
      const k1 = codec.encode(['scene.update', { '\u{10000}': 1, '\uffff': 2, b: 1, a: 2 }, null, undefined], null, true);
      const k2 = codec.encode(['scene.update', { a: 2, b: 1, '\uffff': 2, '\u{10000}': 1 }, null, undefined], null, true);
      assert.deepEqual(k1, k2);
      assert.throws(() => codec.encode(['x', { a: undefined }, null, undefined], null, true), /Undefined command input/);
      assert.throws(() => codec.encode(['x', { a: NaN }, null, undefined], null, true), /Nonfinite command input/);
      assert.throws(() => codec.encode(['x', { a: new Uint8Array([1]) }, null, undefined], null, true), /Unsupported command view/);
    }
    // A lone surrogate encoded as UTF-16 must not legitimize an ill-formed UTF-8 reference.
    const utf16 = [6, 1, 0, 0, 0, 0, 0xd8];
    const badUtf8 = [5, 3, 0, 0, 0, 0xed, 0xa0, 0x80];
    assert.throws(() => core.fvEncode(0, Uint8Array.of(8, 2, 0, 0, 0, ...utf16, ...badUtf8)), /Invalid FrameValue string/);
    assert.throws(() => core.fvEncode(0, Uint8Array.of(7, 7, 7, 0, 0, 0)), /Unsupported HASH typed value/);
    assert.throws(() => core.fvEncode(0, Uint8Array.of(3, 0)), /Trailing FrameValue stream bytes/);
    assert.deepEqual(core.fvEncode(0, Uint8Array.of(3)), Uint8Array.of(3));
    // Raw WASM ABI bounds/empty rejection
    const end = api.memory.buffer.byteLength;
    assert.equal(api.exports.frame_wasm_fv_encode_v1(2, 0, 1), 0);
    assert.equal(api.exports.frame_wasm_fv_encode_v1(0, 0, 0), 0);
    assert.equal(api.exports.frame_wasm_fv_decode_v1(0, 0), 0);
    assert.equal(api.exports.frame_wasm_fv_decode_v1(end - 1, 8), 0);
    assert.equal(api.exports.frame_wasm_fv_strings_v1(0, 0), 0);

    // 2. Shared C++23 plant canopy shapes & garden PNGs (all presets valid)
    const oakShapes = core.plantFoliageShapes(2, 172, 0, 88, 40, 43);
    assert.ok(oakShapes instanceof Float32Array && oakShapes.length > 0 && oakShapes.length % 16 === 0);
    const pineShapes = core.plantFoliageShapes(4, 172, 100, 88, 40, 43);
    assert.ok(pineShapes instanceof Float32Array && pineShapes.length > 0 && pineShapes.length % 16 === 0);
    for (const [idx, minBytes] of [[6, 512], [8, 512], [12, 1024]]) {
      const png = core.plantGardenPng(idx, 172, 88);
      assert.ok(png instanceof Uint8Array && png.byteLength >= minBytes);
      assert.deepEqual(Array.from(png.subarray(0, 8)), [0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]);
    }
    assert.equal(api.exports.frame_wasm_plant_foliage_shapes_v1(99, 172, 0, 88, 40, 43), 0);
    assert.equal(api.exports.frame_wasm_plant_garden_png_v1(99, 172, 88), 0);

    // 3. Shared C++23 MTL parser (comments, Ke, Ns, Pr/Pm, d/Tr, Ni, alphaMode)
    const colors = Buffer.from('mtllib colors.mtl\nv 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\nusemtl Glass\nf 1 2 3\nusemtl Metal\nf 1 3 4\n');
    const {materials:mtl} = await decodeWorkerFile(core,'obj',colors,()=>Buffer.from('newmtl Glass # comment\nKd 0.2 0.4 0.8\nKe 0.5 0.1 0.0\nNs 100\nd 0.4\nNi 1.52\nnewmtl Metal\nKd 0.9 0.8 0.7\nPr 0.15\nPm 1.0\n'));
    assert.equal(mtl.length, 2);
    assert.equal(mtl[0].name, 'Glass');
    assert.equal(mtl[0].alphaMode, 3);
    assert.ok(Math.abs(mtl[0].opac - 60) < 1e-6);
    assert.ok(Math.abs(mtl[0].emm - 50) < 1e-6);
    assert.ok(Math.abs(mtl[0].ior - 1.52) < 1e-6);
    assert.equal(mtl[1].name, 'Metal');
    assert.equal(mtl[1].alphaMode, 1);
    assert.ok(Math.abs(mtl[1].rough - 15) < 1e-6 && Math.abs(mtl[1].metal - 100) < 1e-6);

    // 4. Shared C++23 PLY (LE) & VTK (BE) indexed mesh streaming writers
    const hdrBuf = new Uint8Array(16);
    const hdrDv = new DataView(hdrBuf.buffer);
    hdrDv.setBigUint64(0, 3n, true); hdrDv.setBigUint64(8, 1n, true);
    const plyHdr = new TextDecoder().decode(core.writeIndexedMesh(0, false, hdrBuf));
    const vtkHdr = new TextDecoder().decode(core.writeIndexedMesh(0, true, hdrBuf));
    assert.ok(plyHdr.includes('comment Frame millimeters Y-up') && plyHdr.includes('element vertex 3') && plyHdr.includes('element face 1'));
    assert.ok(vtkHdr.includes('# vtk DataFile Version 3.0') && vtkHdr.includes('BINARY') && vtkHdr.includes('POINTS 3 float'));
    const polyBuf = new Uint8Array(4); new DataView(polyBuf.buffer).setUint32(0, 1, true);
    assert.equal(new TextDecoder().decode(core.writeIndexedMesh(1, true, polyBuf)), '\nPOLYGONS 1 4\n');
    const faceBuf = new Uint8Array(21);
    const fDv = new DataView(faceBuf.buffer);
    fDv.setUint32(0, 10, true); faceBuf[4] = 1; fDv.setUint32(5, 1, true);
    fDv.setUint32(9, 0, true); fDv.setUint32(13, 1, true); fDv.setUint32(17, 2, true);
    const plyFace = core.writeIndexedMesh(3, false, faceBuf);
    const vtkFace = core.writeIndexedMesh(3, true, faceBuf);
    assert.equal(plyFace.byteLength, 13);
    assert.equal(plyFace[0], 3);
    const pfDv = new DataView(plyFace.buffer, plyFace.byteOffset, 13);
    assert.deepEqual([pfDv.getUint32(1, true), pfDv.getUint32(5, true), pfDv.getUint32(9, true)], [10, 12, 11]);
    assert.equal(vtkFace.byteLength, 16);
    const vfDv = new DataView(vtkFace.buffer, vtkFace.byteOffset, 16);
    assert.deepEqual([vfDv.getUint32(0, false), vfDv.getUint32(4, false), vfDv.getUint32(8, false), vfDv.getUint32(12, false)], [3, 10, 12, 11]);
    return { u14aVerified: true };
  });

  const report = {pass: checks.every(c => c.pass), scope: 'JS codec and committed C++ WASM; no DX12/WebGPU/Windows UI',
    sourceSHA256: digest(await readFile(new URL('index.html', root))), wasmSHA256: digest(wasmBytes),
    nativeSourceRebuilt: false, elapsedMs: performance.now() - started,
    declaredAxes: {prediction: {types: 2, lengths, byteOffsets: [0,1,3]}, recordTypes: values.map(v => v[0]), compression: ['raw','gzip','native-choice','js-choice'],
      boolean: {operations: Object.keys(WasmBooleanOp), scales: [0.001,1,1000], relativeOffsets: [0,0.5,1,2,-0.5], inputOrders: 2}},
    calls: Object.fromEntries([...calls].sort()), checks};
  return report;
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  const started = performance.now();
  try {
    const report = await wasmContractMatrix();
    await mkdir(new URL('results/', import.meta.url), {recursive: true});
    await writeFile(new URL('results/wasm-contract-matrix.json', import.meta.url), JSON.stringify(report, null, 2));
    printSuiteResult('wasm-contract-matrix', report, report.elapsedMs);
  } catch (error) {
    printSuiteResult('wasm-contract-matrix', {pass: false, error: error.stack || String(error)}, performance.now() - started);
  }
}

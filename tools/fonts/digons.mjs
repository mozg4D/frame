// Exercise each digon alone, including both offset signs and editable cages.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {loadFrameWasm} from '../../native/wasm/frame_wasm_loader.mjs';

const core = await loadFrameWasm(readFileSync(process.argv[2]));
const input = readFileSync(0);
const record = 4 + 12 * 8;
assert.ok(input.length && input.length % record === 0);
let checked = 0, plans = 0;

function topology(data, cells, closed, label) {
  assert.ok(cells.fills.length && !cells.unusedEdges?.length, label + ' unresolved cell');
  let cad;
  for (const mode of ['cad', 'organic']) {
    const plan = core.compileFastPatchTopology(data, cells, {mode, subdiv:6});
    assert.ok(plan.triangleCount > 0 && plan.gpuCellCount > 0, label + ' empty ' + mode);
    assert.equal(plan.closed, closed, label + ' closure in ' + mode);
    if (mode === 'cad') cad = plan;
    plans++;
  }
  return cad;
}

function generators(profile, label, isolated) {
  // Clear the Y revolution axis. Start the straight sweep at the first knot.
  for (const p of Object.values(profile.vertices)) p[0] += 300;
  const first = Object.values(profile.vertices)[0];
  const rail = {
    version:2, next:5, approximation:{angle:10}, freeHandles:{},
    vertices:{v1:first, v2:[first[0], first[1], 50]},
    segments:{s4:{id:'s4', sequence:'q3', a:'v1', b:'v2', ha:[0,0,0], hb:[0,0,0]}},
    sequences:[{id:'q3',closed:false,first:'v1',segments:['s4']}]
  };
  for (const kind of ['spline_patch','sweep','lathe','extrude']) {
    const inputs = kind === 'sweep' ? [profile,rail] : [profile];
    const {data, resolved} = core.generateSplineCage(kind,inputs,{angle:360,offset:3});
    const cells = resolved || core.resolveCage(data);
    if (isolated && kind === 'spline_patch') {
      assert.deepEqual(cells.fills.map(f=>f.loops.map(l=>l.length)), [[2]], label);
      assert.ok(core.buildSplineSurface(data,{cells}).indices.length, label + ' empty fill');
    }
    const cad = topology(data,cells,kind !== 'spline_patch',label + ' ' + kind);
    if (kind === 'lathe' && ['O','0','.','S'].includes(label)) {
      // Only the four deliberate turns of S produce 36-piece rings.
      assert.equal(cad.patchHardEdges.length, label === 'S' ? 4*36*2 : 0, label + ' creases');
    }
  }
}

function lens(levels) {
  const data = {version:2,next:10,approximation:{angle:10},vertices:{a:[-40,0,0],b:[40,0,0]},
                segments:{},sequences:[],freeHandles:{}};
  for (const [i,y] of levels.entries()) {
    const id='s'+i, sequence='q'+i, [a,b]=i%2 ? ['b','a'] : ['a','b'];
    data.segments[id]={id,sequence,a,b,ha:[0,y,0],hb:[0,y,0],soft:true};
    data.sequences.push({id:sequence,closed:false,first:a,segments:[id]});
  }
  return data;
}

const adjacent = lens([55,25,-25,-55]);
const pairs = core.resolveCage(adjacent);
assert.deepEqual(pairs.fills.map(f=>f.loops[0].map(e=>e.edge).sort().join()).sort(),
                 ['s0,s1','s1,s2','s2,s3']);
topology(adjacent,pairs,false,'adjacent arcs');
const hole = lens([55,-55]);
hole.vertices.c=[-20,0,0];
hole.vertices.d=[20,0,0];
hole.segments.s2={id:'s2',a:'c',b:'d',sequence:'q2',ha:[0,-28,0],hb:[0,-28,0],soft:true};
hole.segments.s3={id:'s3',a:'d',b:'c',sequence:'q2',ha:[0,28,0],hb:[0,28,0],soft:true};
hole.sequences.push({id:'q2',closed:true,first:'c',segments:['s2','s3']});
const rings = core.resolveCage(hole);
assert.deepEqual(rings.fills.map(f=>f.loops.map(l=>l.length)), [[2,2]]);
topology(hole,rings,false,'hole');

for (let start = 0; start < input.length; start += record) {
  const cp = input.readUInt32LE(start);
  const label = 'U+' + cp.toString(16).toUpperCase();
  const xy = i => [input.readDoubleLE(start + 4 + 16*i), input.readDoubleLE(start + 12 + 16*i), 0];
  const data = {
    version: 2, next: 6, approximation: {angle: 10},
    vertices: {v2: xy(0), v3: xy(3)}, freeHandles: {},
    segments: {
      s4: {id:'s4', sequence:'q1', a:'v2', b:'v3', ha:xy(1), hb:xy(2), soft:true},
      s5: {id:'s5', sequence:'q1', a:'v3', b:'v2', ha:xy(4), hb:xy(5), soft:true}
    },
    sequences: [{id:'q1', closed:true, first:'v2', segments:['s4','s5']}]
  };
  for (const offset of [-3, 3]) {
    const direct = core.planarExtrusion(data, {offset});
    assert.ok(direct?.surface, label + ' planar Extrude');
    const cage = core.generateSplineCage('extrude', [data], {offset}, null, false);
    const editable = core.buildSplineSurface(cage.data);
    for (const mesh of [direct.surface, editable]) {
      const points = mesh.vertices || mesh.positions, indices = mesh.indices;
      assert.ok(points.length && indices.length && indices.length % 3 === 0, label);
      const edges = new Map();
      let bottom = 0, top = 0, walls = 0;
      for (let i = 0; i < indices.length; i += 3) {
        const [a,b,c] = indices.subarray(i, i+3);
        const z = [a,b,c].map(idx => points[3*idx+2]);
        assert.ok(z.every(x => x === 0 || x === offset), label + ' offset direction');
        if (z.every(x => x === 0)) bottom++;
        else if (z.every(x => x === offset)) top++;
        else walls++;
        for (const [s,t] of [[a,b],[b,c],[c,a]]) {
          const key = Math.min(s,t) + '/' + Math.max(s,t);
          assert.ok(s !== t && s*3 < points.length && t*3 < points.length, label);
          edges.set(key, (edges.get(key) || 0) + 1);
        }
      }
      assert.ok(bottom && top && walls, label + ' cap or wall missing');
      assert.ok([...edges.values()].every(n => n === 2), label + ' non-manifold mesh');
      checked++;
    }
    core.extrusionPlanFree(direct.profileToken);
  }
  generators(data,label,true);
}
console.log('PASS', input.length / record, 'two-arc loops,', checked, 'capped Extrude meshes');

const controls = Buffer.from(core.splineFontControlBytes());
let at=0, total=0, nonempty=0;
while (at < controls.length) {
  const text = String.fromCodePoint(controls.readUInt32LE(at));
  const count = controls.readUInt32LE(at+12);
  at += 16;
  for (let i=0;i<count;i++) at += 4 + 73*controls.readUInt32LE(at);
  const profile = core.splinePrimitive('text',{text}).data;
  assert.equal(profile.sequences.length,count,text);
  total++;
  if (count) {
    generators(profile,text,false);
    nonempty++;
  }
}
assert.equal(at,controls.length);
assert.equal(total,812);
assert.equal(nonempty,797);
console.log('PASS', nonempty, 'complete profiles,', plans, 'CAD and Organic topology plans');

// Large planar Text builds the editable cage without splitting construction
// spans. Use the actual host builder, including its vertex and sequence IDs.
const html = readFileSync(new URL('../../index.html',import.meta.url),'utf8');
const kernel = html.match(/<script id="frame-spline-kernel" type="text\/plain">([\s\S]*?)<\/script>/)[1];
const K = Function('return ('+kernel.trim()+')')()();
for (const offset of [-13, 13]) {
  const profile = core.splinePrimitive('text',{text:'.'.repeat(512)}).data;
  const dense = K.extrusionCage(profile,{},[0,0,offset]);
  const rings = core.translatedRingCells(dense);
  assert.ok(rings?.diagnostics?.translatedRings,'dense dot fast path');
  assert.equal(rings.diagnostics.components,512);
  assert.equal(rings.diagnostics.genus,0);
  assert.equal(rings.fills.filter(f=>f.loops[0].length===2).length,1024);
  assert.equal(rings.fills.filter(f=>f.loops[0].length===4).length,1024);
  for (const prefix of ['bottom:', 'top:']) {
    const [a,b] = profile.sequences[0].segments.map(id=>dense.segments[prefix+id]);
    b.ha = a.hb.slice();
    b.hb = a.ha.slice();
    b.approximation = {angle:7};
  }
  assert.equal(core.translatedRingCells(dense),null,'retraced arcs');
}
console.log('PASS dense two-arc rings and coincident span rejection');

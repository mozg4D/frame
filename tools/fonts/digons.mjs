// Exercise each digon alone, including both offset signs and editable cages.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {loadFrameWasm} from '../../native/wasm/frame_wasm_loader.mjs';

const core = await loadFrameWasm(readFileSync(process.argv[2]));
const input = readFileSync(0);
const record = 4 + 12 * 8;
assert.ok(input.length && input.length % record === 0);
let checked = 0;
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
}
console.log('PASS', input.length / record, 'two-arc loops,', checked, 'capped Extrude meshes');

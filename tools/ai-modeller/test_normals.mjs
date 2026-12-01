import assert from 'node:assert/strict';
import {test} from 'node:test';
import {loadKernel, canonicalCage} from './kernel.mjs';
import {createShoe} from './examples/shoe.mjs';
import {createSplineNormalBuilder, splineCornerFans} from './normals.mjs';

const {K, html} = await loadKernel(), build = createSplineNormalBuilder(K, html);

test('native spline normals retain every shoe position, index and source control', async () => {
  const project = await createShoe(K);
  for (const component of project.components) {
    const data = canonicalCage(component.cage), before = structuredClone(data);
    const ordinary = K.buildSplineSurface(data), shaded = build(data);
    assert.deepEqual(shaded.positions, ordinary.positions, component.id + ': exact Float32 positions');
    assert.deepEqual(shaded.indices, ordinary.indices, component.id + ': exact index order');
    assert.deepEqual(data, before, component.id + ': source must remain unchanged');
    assert.equal(shaded.cornerNormals.length, shaded.indices.length * 3);
    assert.equal(shaded.normalReport.zeroFans, 0);
    assert.equal(shaded.normalReport.polygonAngleRule, false);
    for (let i = 0; i < shaded.cornerNormals.length; i += 3) {
      assert(Math.abs(Math.hypot(...shaded.cornerNormals.subarray(i, i + 3)) - 1) < 1e-7, component.id + ': finite unit normal');
    }
  }
});

function nativeFixture(kind) {
  // The independent authored cases from tests/spline-patch-normals.mjs:
  // a shallow kink must split, a translated cubic strip must remain smooth.
  const data = K.createSplineData({angle: kind === 'ribbon' ? 32 : 10}), z = kind === 'ribbon' ? 0 : 1;
  const vertices = [[0, 0, 0], [100, 0, 0], [0, 70, 0], [0, -70, z], [100, 70, 0], [100, -70, z]].map(p => K.addSplineVertex(data, p));
  const edge = (a, b) => K.addSplineSegment(data, K.addSplineSequence(data), vertices[a], vertices[b]);
  const seam = edge(0, 1), a = [edge(1, 4), edge(4, 2), edge(2, 0)], b = [edge(0, 3), edge(3, 5), edge(5, 1)];
  if (kind === 'ribbon') for (const [id, direction] of [[seam, 1], [a[1], -1], [b[1], 1]]) {
    Object.assign(data.segments[id], {ha: [30 * direction, 0, 26], hb: [-30 * direction, 0, 26], soft: true});
  }
  return data;
}

test('actual native cross fields split a sub-degree kink and retain the translated ribbon', () => {
  const shallow = build(nativeFixture('shallow')), ribbon = build(nativeFixture('ribbon'));
  assert.equal(shallow.cells.length, 2); assert.equal(ribbon.cells.length, 2);
  assert.equal(shallow.normalReport.analyticQuadCells, 2);
  assert.equal(shallow.patchHardEdges.length, 2);
  assert.equal(shallow.normalReport.splitLogicalVertices, 2);
  const vertex = shallow.patchHardEdges[0];
  const corners = Array.from(shallow.indices, (id, corner) => id === vertex ? corner : -1).filter(id => id >= 0);
  const normals = corners.map(c => Array.from(shallow.cornerNormals.subarray(c * 3, c * 3 + 3)));
  const distinct = normals.find(n => n.some((v, i) => Math.abs(v - normals[0][i]) > 1e-4));
  assert(distinct, 'The same logical point has distinct normals on either side of the shallow seam');
  const angle = Math.acos(Math.max(-1, Math.min(1, distinct.reduce((sum, v, i) => sum + v * normals[0][i], 0)))) * 180 / Math.PI;
  assert(angle > .5 && angle < 1, 'A polygon 44-degree rule would incorrectly smooth this seam');
  assert.equal(ribbon.patchHardEdges.length, 0);
  assert.equal(ribbon.normalReport.splitLogicalVertices, 0);
  assert.equal(ribbon.normalReport.maxFansAtVertex, 1);
  const draft = K.createSplineData(); K.addSplineVertex(draft, [0, 0, 0]);
  assert.throws(() => build(draft), /cells unresolved/);
});

test('connected corner fans preserve a bow-tie vertex and use no angle cutoff inside a cell', () => {
  const p = Float32Array.from([0, 0, 0, 1, 0, 0, 0, 1, 0, -1, 0, 0, 0, 0, 1]);
  const bowTie = splineCornerFans(p, Uint32Array.from([0, 1, 2, 0, 3, 4]), new Uint32Array());
  assert.equal(bowTie.report.shadingFans, 6);
  assert.equal(bowTie.report.splitLogicalVertices, 1);
  assert.notEqual(bowTie.aliases[0], bowTie.aliases[3]);
  assert.deepEqual(Array.from(bowTie.cornerNormals.subarray(0, 3)), [0, 0, 1]);
  assert.deepEqual(Array.from(bowTie.cornerNormals.subarray(9, 12)), [0, 1, 0]);
  // A deliberately coarse 90-degree interior triangulation remains one fan
  // unless the native differential classifier explicitly marks its seam.
  const fold = Uint32Array.from([0, 1, 2, 1, 0, 4]);
  const smooth = splineCornerFans(p, fold, new Uint32Array());
  const split = splineCornerFans(p, fold, Uint32Array.from([0, 1]));
  assert.equal(smooth.aliases[0], smooth.aliases[4]);
  assert.notEqual(split.aliases[0], split.aliases[4]);
  assert.equal(smooth.report.shadingFans, 4); assert.equal(split.report.shadingFans, 6);
});

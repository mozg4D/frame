import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {fileURLToPath} from 'node:url';

function loadKernel(html) {
  const match = html.match(/<script id="frame-spline-kernel"[^>]*>([\s\S]*?)<\/script>/);
  assert.ok(match, 'Missing frame-spline-kernel in index.html');
  return Function('return (' + match[1] + ')')()();
}

function makeCage(K, points, edges) {
  const data = K.createSplineData({angle: 10});
  const vids = points.map(p => K.addSplineVertex(data, p));
  const sids = [];
  for (const spec of edges) {
    const [a, b, ha = [0, 0, 0], hb = [0, 0, 0]] = spec;
    const q = K.addSplineSequence(data, false);
    const sid = K.addSplineSegment(data, q, vids[a], vids[b], ha, hb);
    sids.push(sid);
  }
  return {data, vids, sids};
}

// Non-planar shoe-sole trough: 12-vertex open top rim, 12-vertex bottom rim,
// 12 vertical curved ribs, and 5 underside cross-bars (2 end triangles + 4 quads + 12 side quads = 18 cells).
// Both end degree-3 vertices induce chordless 5-sided cycles over the rim.
function makeShoeSoleTrough(K) {
  const top = [
    [0.5, 19.7, 138.2], [31.5, 17.7, 129.2], [46.5, 14.7, 90.2], [41.5, 15.7, 32.2],
    [29.5, 38.7, -36.8], [31.5, 52.7, -92.8], [0.5, 54.7, -121.8], [-30.5, 52.7, -92.8],
    [-27.5, 38.7, -36.8], [-37.5, 15.7, 32.2], [-42.5, 14.7, 90.2], [-28.5, 17.7, 129.2]
  ];
  const bot = [
    [0.5, 12.7, 138.2], [31.1, 10.7, 129.2], [46.0, 7.7, 90.2], [41.0, 8.7, 32.2],
    [29.2, 34.7, -36.8], [31.1, 50.7, -92.8], [0.5, 52.7, -121.8], [-30.2, 50.7, -92.8],
    [-27.3, 34.7, -36.8], [-37.2, 8.7, 32.2], [-42.1, 7.7, 90.2], [-28.3, 10.7, 129.2]
  ];
  const pts = [...top, ...bot];
  const edges = [];
  // Top rim (indices 0..11) — curved slightly so no planar shortcut hides the spatial topology
  for (let i = 0; i < 12; i++) {
    const j = (i + 1) % 12;
    const mid = top[i].map((v, k) => (top[j][k] - v) * 0.25);
    edges.push([i, j, [mid[0], mid[1] + 0.5, mid[2]], [-mid[0], -mid[1] + 0.5, -mid[2]]]);
  }
  // Bottom rim (indices 12..23)
  for (let i = 0; i < 12; i++) {
    const j = (i + 1) % 12;
    const mid = bot[i].map((v, k) => (bot[j][k] - v) * 0.25);
    edges.push([12 + i, 12 + j, [mid[0], mid[1] - 0.3, mid[2]], [-mid[0], -mid[1] - 0.3, -mid[2]]]);
  }
  // 12 vertical ribs (24..35)
  for (let i = 0; i < 12; i++) {
    edges.push([i, 12 + i, [0.4, -2.0, 0.2], [0.2, 2.0, 0.1]]);
  }
  // 5 underside cross-bars (36..40)
  for (const [a, b] of [[13, 23], [14, 22], [15, 21], [16, 20], [17, 19]]) {
    edges.push([a, b]);
  }
  const cage = makeCage(K, pts, edges);
  return { ...cage, topRim: cage.sids.slice(0, 12), crossBars: cage.sids.slice(36) };
}

// Open 2x1x1 tunnel with a non-planar middle divider ring (cost 16) competing
// against 4 left quads (cost 16) and 4 right quads (cost 16), plus a closed left cap
// and an open 6-sided non-planar right rim.
function makeOpenTwoBayBox(K) {
  const pts = [
    // Left ring 0..3
    [0, 0, 0], [10, 0, 1], [10, 10, 0], [0, 10, 1],
    // Middle ring 4..7 (non-planar so internalPlanarPartitionsSkipped does not fire)
    [0, 0, 20], [10, 0, 22], [10, 10, 20], [0, 10, 22],
    // Right open rim 8..13 (6 vertices so right end is open!)
    [0, 0, 40], [5, -1, 41], [10, 0, 40], [10, 10, 41], [5, 11, 40], [0, 10, 41]
  ];
  const edges = [
    // Left ring
    [0, 1], [1, 2], [2, 3], [3, 0],
    // Middle ring
    [4, 5], [5, 6], [6, 7], [7, 4],
    // Left side ribs
    [0, 4], [1, 5], [2, 6], [3, 7],
    // Right open 6-rim
    [8, 9], [9, 10], [10, 11], [11, 12], [12, 13], [13, 8],
    // Right side ribs (4 ribs connecting middle 4..7 to 8, 10, 11, 13 -> 2 quads + 2 pentagons)
    [4, 8], [5, 10], [6, 11], [7, 13]
  ];
  return makeCage(K, pts, edges);
}

// Open surface with a (3,3,3) degree-3 corner whose spurious tent cycle is a 3-gon (cost 9),
// surrounded by 3 real neighbor quads (cost 16 each).
function makeTriCornerWithQuads(K) {
  const pts = [
    [0, 0, 8], // 0: apex
    [10, 0, 0], [-5, 9, 1], [-5, -9, -1], // 1,2,3: inner ring
    [22, 5, -3], [10, 20, -2], [-16, 18, -3], [-22, 0, -2], [-15, -19, -3], [12, -20, -2] // 4..9: outer 6-ring (Wait: connect 2 outer verts per inner edge -> 3 quads!)
  ];
  // Inner 3 triangles around 0: (0,1,2), (0,2,3), (0,3,1)
  // 3 neighbor quads on (1,2), (2,3), (3,1) using distinct outer edges so outer perimeter is 9 edges (open)
  const pts2 = [
    [0, 0, 8], // 0: apex
    [10, 0, 0], [-5, 9, 1], [-5, -9, -1], // 1,2,3
    [18, 8, -4], [4, 18, -3], // 4,5 for quad on 1-2
    [-16, 14, -4], [-16, -14, -3], // 6,7 for quad on 2-3
    [4, -18, -4], [18, -8, -3] // 8,9 for quad on 3-1
  ];
  const edges = [
    [0, 1], [0, 2], [0, 3],
    [1, 2], [2, 3], [3, 1],
    [1, 4], [4, 5], [5, 2],
    [2, 6], [6, 7], [7, 3],
    [3, 8], [8, 9], [9, 1]
  ];
  return makeCage(K, pts2, edges);
}

// Open surface with a (4,3,3) corner whose spurious tent cycle is a 4-gon (cost 16),
// adjacent to a real 5-sided face (cost 25) and two real quads (cost 16).
function makeQuadTriTriCornerWithPentagon(K) {
  const pts = [
    [0, 0, 6], // 0: degree-3 apex
    [10, 0, 0], [0, 10, 1], [-10, 0, -1], [0, -10, 1], // 1,2,3,4 (Wait: apex connects to 1,2,3; 0-1-4-3 is quad, 0-1-2 tri, 0-2-3 tri)
    // Quad on (1,2): 1-5-6-2
    [16, 4, -3], [6, 16, -2],
    // Pentagon on (2,3): 2-7-8-9-3 (5-sided, cost 25 > tent cost 16!)
    [-4, 18, -3], [-14, 14, -4], [-18, 4, -3],
    // Quad on (3,4): 3-10-11-4
    [-16, -6, -3], [-6, -16, -2],
    // Quad on (4,1): 4-12-13-1
    [6, -16, -3], [16, -6, -2]
  ];
  const edges = [
    // Spokes from apex 0: (0,1), (0,2), (0,3)
    [0, 1], [0, 2], [0, 3],
    // Rim around apex: (1,2), (2,3), (3,4), (4,1) -> faces (0,1,2)[3], (0,2,3)[3], (0,3,4,1)[4], spurious tent (1,2,3,4)[4]
    [1, 2], [2, 3], [3, 4], [4, 1],
    // Neighbor quad on 1-2
    [1, 5], [5, 6], [6, 2],
    // Neighbor PENTAGON on 2-3 (cost 25 > tent cost 16!)
    [2, 7], [7, 8], [8, 9], [9, 3],
    // Neighbor quad on 3-4
    [3, 10], [10, 11], [11, 4],
    // Neighbor quad on 4-1
    [4, 12], [12, 13], [13, 1]
  ];
  return makeCage(K, pts, edges);
}

// Subdivided non-planar quad (4 triangles meeting at raised center M) surrounded by 4 neighbor quads.
// Spurious outer quad ABCD (cost 16) ties with all 4 neighbor quads (cost 16).
function makeSubdividedQuadInSheet(K) {
  const pts = [
    [0, 0, 5], // 0: center M
    [-10, -10, 0], [10, -10, 1], [10, 10, 0], [-10, 10, 1], // 1..4: A,B,C,D
    [-10, -25, -2], [10, -25, -1], // 5,6: bottom neighbor
    [25, -10, -2], [25, 10, -1], // 7,8: right neighbor
    [10, 25, -2], [-10, 25, -1], // 9,10: top neighbor
    [-25, 10, -2], [-25, -10, -1] // 11,12: left neighbor
  ];
  const edges = [
    [0, 1], [0, 2], [0, 3], [0, 4],
    [1, 2], [2, 3], [3, 4], [4, 1],
    [1, 5], [5, 6], [6, 2],
    [2, 7], [7, 8], [8, 3],
    [3, 9], [9, 10], [10, 4],
    [4, 11], [11, 12], [12, 1]
  ];
  return makeCage(K, pts, edges);
}

// Toe + single forefoot quad (no side neighbors): spurious 5-gon could swap 1-for-1 with the 3-gon
// while keeping U=0 and |F|=4, so cost C(F) must pick the 3-gon (cost 57 < 73).
function makeToePlusForefootOnly(K) {
  const pts = [
    [0, 20, 138], [31, 18, 129], [-28, 18, 129], // 0:v2, 1:v3, 2:vd
    [0, 13, 138], [31, 11, 129], [-28, 11, 129], // 3:vr, 4:vs, 5:v12
    [46, 8, 90], [-42, 8, 90] // 6:vt, 7:v11
  ];
  const edges = [
    [0, 1], [0, 2], [0, 3], [1, 4], [2, 5],
    [3, 4], [3, 5], [4, 5],
    [4, 6], [6, 7], [7, 5]
  ];
  return makeCage(K, pts, edges);
}

// Non-orientable Mobius strip of 6 cells (asymmetric collapses one rim edge on cell 0
// into a triangle with only 1 rim edge so dropping it minimizes unused edges uniquely).
function makeMobiusStrip(K, asymmetric = true) {
  const n = 6, R = 40, w = 10, pts = [];
  for (let i = 0; i < n; i++) {
    const a = 2 * Math.PI * i / n, half = a / 2;
    const ca = Math.cos(a), sa = Math.sin(a), ch = Math.cos(half), sh = Math.sin(half);
    pts.push([(R + w * ch) * ca, (R + w * ch) * sa, w * sh]);
    pts.push([(R - w * ch) * ca, (R - w * ch) * sa, -w * sh]);
  }
  const edges = [];
  if (asymmetric) {
    // Merge vertex 2 into vertex 0 (collapsing one rim edge of cell 0 into a triangle)
    const mapV = v => v === 2 ? 0 : v;
    const seen = new Set();
    const addEdge = (a, b) => {
      a = mapV(a); b = mapV(b);
      if (a === b) return;
      const key = Math.min(a, b) + ':' + Math.max(a, b);
      if (!seen.has(key)) { seen.add(key); edges.push([a, b]); }
    };
    for (let i = 0; i < n; i++) addEdge(2 * i, 2 * i + 1);
    for (let i = 0; i < n; i++) {
      const j = (i + 1) % n;
      const a0 = 2 * i, a1 = 2 * i + 1;
      const b0 = j === 0 ? 1 : 2 * j, b1 = j === 0 ? 0 : 2 * j + 1;
      addEdge(a0, b0); addEdge(a1, b1);
    }
    return makeCage(K, pts, edges);
  }
  for (let i = 0; i < n; i++) edges.push([2 * i, 2 * i + 1]);
  for (let i = 0; i < n; i++) {
    const j = (i + 1) % n;
    const a0 = 2 * i, a1 = 2 * i + 1;
    const b0 = j === 0 ? 1 : 2 * j, b1 = j === 0 ? 0 : 2 * j + 1; // half-twist on closing seam!
    edges.push([a0, b0], [a1, b1]);
  }
  return makeCage(K, pts, edges);
}

// Symmetric Y-fin: 3 identical quads sharing one spine edge (non-manifold 3-way junction).
function makeSymmetricYFin(K) {
  const pts = [
    [0, 0, 0], [0, 0, 20],
    [20, 0, 0], [20, 0, 20],
    [-10, 17, 0], [-10, 17, 20],
    [-10, -17, 0], [-10, -17, 20]
  ];
  const edges = [
    [0, 1],
    [0, 2], [2, 3], [3, 1],
    [0, 4], [4, 5], [5, 1],
    [0, 6], [6, 7], [7, 1]
  ];
  return makeCage(K, pts, edges);
}

// Closed 2x1x1 double cube (10 outer faces + 1 internal divider wall).
function makeClosedDoubleCube(K, offsetX = 200) {
  const pts = [];
  for (const z of [0, 20, 40]) {
    for (const [x, y] of [[0, 0], [20, 0], [20, 20], [0, 20]]) {
      pts.push([offsetX + x, y, z]);
    }
  }
  const edges = [];
  for (let ring = 0; ring < 3; ring++) {
    const b = ring * 4;
    for (let i = 0; i < 4; i++) edges.push([b + i, b + (i + 1) % 4]);
  }
  for (let ring = 0; ring < 2; ring++) {
    const b = ring * 4;
    for (let i = 0; i < 4; i++) edges.push([b + i, b + 4 + i]);
  }
  return makeCage(K, pts, edges);
}

// Large 40-section open shoe-like trough (80+ cells, 2 end conflict clusters) for latency scaling check.
function makeLongOpenTrough(K, sections = 40) {
  const nRing = 2 * sections + 2;
  const pts = [];
  // Top ring 0..nRing-1, bottom ring nRing..2*nRing-1
  for (let layer = 0; layer < 2; layer++) {
    const yOff = layer ? 0 : 8;
    for (let i = 0; i < nRing; i++) {
      let x, z;
      if (i === 0) { x = 0; z = 0; }
      else if (i <= sections) { x = 20; z = i * 10; }
      else if (i === sections + 1) { x = 0; z = (sections + 1) * 10; }
      else { x = -20; z = (nRing - i) * 10; }
      const wave = 3 * Math.sin(z * 0.05) + 0.5 * Math.cos(x * 0.1);
      pts.push([x * (layer ? 0.98 : 1), yOff + wave, z]);
    }
  }
  const edges = [];
  for (let layer = 0; layer < 2; layer++) {
    const base = layer * nRing;
    for (let i = 0; i < nRing; i++) {
      const a = base + i, b = base + (i + 1) % nRing;
      edges.push([a, b, [0, 0.2, 0], [0, -0.2, 0]]);
    }
  }
  for (let i = 0; i < nRing; i++) edges.push([i, nRing + i]);
  for (let k = 1; k <= sections; k++) edges.push([nRing + k, nRing + (nRing - k)]);
  return makeCage(K, pts, edges);
}

export async function openCellDetectionChecks() {
  const html = await readFile(new URL('../index.html', import.meta.url), 'utf8');
  const K = loadKernel(html);
  const checks = [], timings = [];
  const check = (name, fn) => {
    const t0 = performance.now();
    fn();
    const ms = performance.now() - t0;
    checks.push({name, pass: true, ms: Number(ms.toFixed(2))});
    timings.push({name, ms});
  };

  check('Shoe-sole open trough fills all 18 exterior + underside cells without spurious 5-gons', () => {
    const {data, topRim, crossBars} = makeShoeSoleTrough(K);
    const res = K.buildSplineSurface.resolve(data);
    assert.equal(res.status, 'surface-open');
    assert.equal(res.sourceClosed, false);
    assert.equal(res.fills.length, 18);
    assert.deepEqual(res.boundaryEdges.slice().sort(), topRim.slice().sort());
    assert.deepEqual(res.unusedEdges, []);
    assert.equal(res.diagnostics.ambiguousSelection, false);
    assert.equal(res.diagnostics.selectionSearchComplete, true);
    assert.equal(res.diagnostics.pinchedVertices, 0);
    assert.equal(res.diagnostics.vertexManifold, true);
    assert.ok(res.diagnostics.searchNodes <= 32, 'searchNodes=' + res.diagnostics.searchNodes);
    const surf = K.buildSplineSurface(data);
    assert.equal(surf.cells.length, 18);
    assert.equal(surf.report.meshValidation.nonManifoldEdges, 0);
    assert.equal(surf.report.meshValidation.windingErrors, 0);
    assert.equal(surf.report.meshValidation.degenerate, 0);

    // Toggle Border on one forefoot underside quad removes only that cell (17 remain)
    const forefoot = res.fills.find(f => f.sides === 4 && f.loops[0].some(r => r.edge === crossBars[0]));
    assert.ok(forefoot, 'Forefoot quad should be resolved');
    for (const ref of forefoot.loops[0]) data.segments[ref.edge].boundary = true;
    const bordered = K.buildSplineSurface.resolve(data);
    assert.equal(bordered.fills.length, 17);
    assert.equal(bordered.discarded.length, 1);
  });

  check('Open 2x1x1 box excludes non-planar internal divider wall and keeps all 9 outer faces', () => {
    const {data} = makeOpenTwoBayBox(K);
    const res = K.buildSplineSurface.resolve(data);
    assert.equal(res.fills.length, 9);
    assert.equal(res.unusedEdges.length, 0);
    assert.equal(res.boundaryEdges.length, 6);
    assert.equal(res.diagnostics.ambiguousSelection, false);
    const surf = K.buildSplineSurface(data);
    assert.equal(surf.report.meshValidation.nonManifoldEdges, 0);
    assert.equal(surf.report.meshValidation.windingErrors, 0);
  });

  check('Open (3,3,3) corner keeps all 3 triangles + 3 quads despite cheaper spurious 3-gon tent', () => {
    const {data} = makeTriCornerWithQuads(K);
    const res = K.buildSplineSurface.resolve(data);
    assert.equal(res.fills.length, 6);
    assert.equal(res.unusedEdges.length, 0);
    assert.equal(res.diagnostics.ambiguousSelection, false);
    const surf = K.buildSplineSurface(data);
    assert.equal(surf.report.meshValidation.nonManifoldEdges, 0);
    assert.equal(surf.report.meshValidation.windingErrors, 0);
  });

  check('Open (4,3,3) corner keeps real adjacent 5-gon despite cheaper spurious 4-gon tent', () => {
    const {data} = makeQuadTriTriCornerWithPentagon(K);
    const res = K.buildSplineSurface.resolve(data);
    assert.equal(res.fills.length, 7);
    assert.ok(res.fills.some(f => f.sides === 5), 'Real 5-gon must survive');
    assert.equal(res.unusedEdges.length, 0);
    assert.equal(res.diagnostics.ambiguousSelection, false);
    const surf = K.buildSplineSurface(data);
    assert.equal(surf.report.meshValidation.nonManifoldEdges, 0);
    assert.equal(surf.report.meshValidation.windingErrors, 0);
  });

  check('Subdivided quad inside open sheet keeps 4 triangles + 4 neighbor quads and rejects spanning quad', () => {
    const {data} = makeSubdividedQuadInSheet(K);
    const res = K.buildSplineSurface.resolve(data);
    assert.equal(res.fills.length, 8);
    assert.equal(res.fills.filter(f => f.sides === 3).length, 4);
    assert.equal(res.fills.filter(f => f.sides === 4).length, 4);
    assert.equal(res.unusedEdges.length, 0);
    assert.equal(res.diagnostics.ambiguousSelection, false);
  });

  check('Toe plus lone forefoot quad prefers the 3-gon over a 1-for-1 spurious 5-gon swap', () => {
    const {data} = makeToePlusForefootOnly(K);
    const res = K.buildSplineSurface.resolve(data);
    assert.equal(res.fills.length, 4);
    assert.deepEqual(res.fills.map(f => f.sides).sort((a, b) => a - b), [3, 4, 4, 4]);
    assert.equal(res.unusedEdges.length, 0);
    assert.equal(res.diagnostics.ambiguousSelection, false);
  });

  check('Mixed disconnected cage solves closed 2x1x1 cube and open shoe-sole trough independently', () => {
    const sole = makeShoeSoleTrough(K).data;
    const box = makeClosedDoubleCube(K, 200).data;
    const merged = K.merge([sole, box]);
    const res = K.buildSplineSurface.resolve(merged);
    assert.equal(res.sourceClosed, false);
    assert.equal(res.fills.length, 18 + 10);
    assert.equal(res.unusedEdges.length, 0);
    assert.equal(res.boundaryEdges.length, 12);
    assert.equal(res.diagnostics.ambiguousSelection, false);
    const surf = K.buildSplineSurface(merged);
    assert.equal(surf.report.meshValidation.nonManifoldEdges, 0);
    assert.equal(surf.report.meshValidation.windingErrors, 0);
  });

  check('Symmetric Y-fin reports ambiguity cleanly and never emits non-manifold edges', () => {
    const {data} = makeSymmetricYFin(K);
    const res = K.buildSplineSurface.resolve(data);
    assert.equal(res.diagnostics.ambiguousSelection, true);
    assert.equal(res.fills.length, 0);
    assert.equal(res.diagnostics.ignoredAmbiguousCells, 2);
  });

  check('Non-orientable Mobius strip breaks the twist into a conforming orientable open strip', () => {
    const {data: asym} = makeMobiusStrip(K, true);
    const res = K.buildSplineSurface.resolve(asym);
    assert.equal(res.fills.length, 5);
    assert.ok(res.fills.every(f => f.sides === 4), 'Drops the 1-rim-edge triangle to break the Mobius twist with minimal unused edges');
    assert.equal(res.diagnostics.ambiguousSelection, false);
    const surf = K.buildSplineSurface(asym);
    assert.equal(surf.report.meshValidation.windingErrors, 0);
    assert.equal(surf.report.meshValidation.nonManifoldEdges, 0);

    const {data: sym} = makeMobiusStrip(K, false);
    const symRes = K.buildSplineSurface.resolve(sym);
    assert.equal(symRes.diagnostics.ambiguousSelection, true);
    assert.equal(symRes.fills.length, 0);
  });

  check('40-section open trough (~123 cells, 2 conflict clusters) resolves fast within budget', () => {
    const {data} = makeLongOpenTrough(K, 40);
    const t0 = performance.now();
    const res = K.buildSplineSurface.resolve(data);
    const ms = performance.now() - t0;
    assert.equal(res.fills.length, 82 + 41); // 82 side quads + 2 end tris + 39 middle quads = 123
    assert.equal(res.unusedEdges.length, 0);
    assert.equal(res.boundaryEdges.length, 82);
    assert.equal(res.diagnostics.ambiguousSelection, false);
    assert.ok(res.diagnostics.searchNodes <= 32, 'searchNodes=' + res.diagnostics.searchNodes);
    assert.ok(ms < 250, '40-section trough resolve took ' + ms.toFixed(1) + ' ms');
  });

  return {pass: true, checks, timings};
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  const result = await openCellDetectionChecks();
  console.log(JSON.stringify(result, null, 2));
}

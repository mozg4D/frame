import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import vm from 'node:vm';

const html = await readFile(new URL('../index.html', import.meta.url), 'utf8');
const match = html.match(/<script id="frame-spline-kernel" type="text\/plain">([\s\S]*?)<\/script>/);
assert.ok(match, 'Missing frame-spline-kernel in index.html');

const sandbox = {
  console, performance, Math, Float64Array, Float32Array, Uint32Array, Int32Array, Uint8Array, Int8Array,
  Map, Set, WeakMap, WeakSet, Array, Object, Number, String, Boolean, Error, RangeError, Symbol
};
vm.createContext(sandbox);
vm.runInContext(match[1] + '; globalThis.K = FrameSplineKernel();', sandbox);
const K = sandbox.K;
const SB = K.SurfaceBuilder;
const SP = SB.SurfacePatch;

const {add, sub, mul, dot, cross, len, unit, mix, angular} = SP;
const clamp = (x, lo, hi) => Math.max(lo, Math.min(hi, x));

function fitCubic(fn, t0 = 0, t1 = 1) {
  const dt = t1 - t0, h = 1e-6 * dt;
  const p0 = fn(t0), p3 = fn(t1), pm = fn(0.5 * (t0 + t1));
  const d0 = mul(sub(fn(t0 + h), p0), 1 / h);
  const d1 = mul(sub(p3, fn(t1 - h)), 1 / h);
  const u0 = unit(d0), u1 = unit(d1);
  const rhs = mul(sub(pm, mix(p0, p3, 0.5)), 8 / 3);
  const du = dot(u0, u1), det = 1 - du * du;
  let a = len(d0) * dt / 3, b = len(d1) * dt / 3;
  if (det > 1e-6) {
    const r0 = dot(rhs, u0), r1 = -dot(rhs, u1);
    const aFit = (r0 + du * r1) / det, bFit = (r1 + du * r0) / det;
    if (aFit > 1e-6 && bFit > 1e-6 && aFit < 2 * len(sub(p3, p0)) && bFit < 2 * len(sub(p3, p0))) { a = aFit; b = bFit; }
  } else if (du < -0.999) {
    const sym = 0.5 * dot(rhs, u0);
    if (sym > 1e-6) a = b = sym;
  }
  return [p0, add(p0, mul(u0, a)), sub(p3, mul(u1, b)), p3];
}
const greatArc = (R, A, B) => fitCubic(t => mul(angular(unit(A), unit(B), t), R));
const quadOn = (fn, p00, p10, p11, p01) => [
  fitCubic(t => fn(p00[0]+(p10[0]-p00[0])*t, p00[1]+(p10[1]-p00[1])*t)),
  fitCubic(t => fn(p10[0]+(p11[0]-p10[0])*t, p10[1]+(p11[1]-p10[1])*t)),
  fitCubic(t => fn(p11[0]+(p01[0]-p11[0])*t, p11[1]+(p01[1]-p11[1])*t)),
  fitCubic(t => fn(p01[0]+(p00[0]-p01[0])*t, p01[1]+(p00[1]-p01[1])*t))
];
const polyOn = (fn, pts) => pts.map((A, i) => {
  const B = pts[(i + 1) % pts.length];
  return fitCubic(t => fn(A[0]+(B[0]-A[0])*t, A[1]+(B[1]-A[1])*t));
});

const checks = [];
function checkShape(name, rawEdges, distFn, normalFn, {maxErr, maxNorm = 10, angle = 8} = {}) {
  const edges = rawEdges.map(e => e.map(p => p.slice()));
  for (let i = 0; i < edges.length; i++) edges[(i + 1) % edges.length][0] = edges[i][3].slice();
  const res = SB.buildCell({edges, angleMax: angle, probes: 64});
  const {positions: pos, uv, indices: ix, boundaryCount: B} = res;
  const kernel = res.prepared.surface.kernel;
  const enc = kernel.enclosure();
  assert.ok(enc, `${name}: missing enclosure`);
  let err = 0, normErr = 0, encOut = 0, negUV = 0, folds60 = 0;
  for (let i = 0; i < pos.length / 3; i++) {
    const p = [pos[3*i], pos[3*i+1], pos[3*i+2]];
    err = Math.max(err, Math.abs(distFn(p)));
    if (p[0]<enc.min[0]||p[0]>enc.max[0]||p[1]<enc.min[1]||p[1]>enc.max[1]||p[2]<enc.min[2]||p[2]>enc.max[2]) encOut++;
    if (i < B) {
      for (let k = 0; k < 3; k++) assert.equal(pos[3*i+k], res.prepared.positions[3*i+k], `${name}: boundary vertex altered`);
    }
  }
  const fns = [], em = new Map();
  for (let t = 0; t < ix.length; t += 3) {
    const a = ix[t], b = ix[t+1], c = ix[t+2];
    const crUV = (uv[2*b]-uv[2*a])*(uv[2*c+1]-uv[2*a+1]) - (uv[2*b+1]-uv[2*a+1])*(uv[2*c]-uv[2*a]);
    if (crUV <= 0) negUV++;
    const pa = pos.subarray(3*a, 3*a+3), pb = pos.subarray(3*b, 3*b+3), pc = pos.subarray(3*c, 3*c+3);
    const fn = unit(cross(sub(pb, pa), sub(pc, pa)));
    fns.push(fn);
    if (normalFn) {
      const mid = [(pa[0]+pb[0]+pc[0])/3, (pa[1]+pb[1]+pc[1])/3, (pa[2]+pb[2]+pc[2])/3];
      const deg = Math.acos(clamp(Math.abs(dot(fn, unit(normalFn(mid)))), 0, 1)) * 180 / Math.PI;
      if (deg > normErr) normErr = deg;
    }
    for (let k = 0; k < 3; k++) {
      const u = ix[t+k], v = ix[t+(k+1)%3], key = Math.min(u, v) + ':' + Math.max(u, v);
      if (!em.has(key)) em.set(key, []);
      em.get(key).push(t / 3);
    }
  }
  for (const fs of em.values()) {
    assert.ok(fs.length <= 2, `${name}: non-manifold edge`);
    if (fs.length === 2) {
      const deg = Math.acos(clamp(dot(fns[fs[0]], fns[fs[1]]), -1, 1)) * 180 / Math.PI;
      if (deg > 60) folds60++;
    }
  }
  assert.equal(encOut, 0, `${name}: ${encOut} points outside enclosure`);
  assert.equal(negUV, 0, `${name}: ${negUV} inverted UV triangles`);
  assert.equal(folds60, 0, `${name}: ${folds60} fold edges (>60 deg)`);
  assert.ok(err <= maxErr, `${name}: error ${err.toFixed(4)} > ${maxErr}`);
  if (normalFn) assert.ok(normErr <= maxNorm, `${name}: normal error ${normErr.toFixed(2)}° > ${maxNorm}°`);
  checks.push({name, method: res.meta.method, tris: ix.length / 3, err: Number(err.toFixed(4)), normErr: Number(normErr.toFixed(2)), pass: true});
}

const tStart = performance.now();
const R = 50, Rt = 60, rt = 20;
const sphPt = (th, ph) => [R*Math.cos(ph)*Math.cos(th), R*Math.cos(ph)*Math.sin(th), R*Math.sin(ph)];
const sphDist = p => len(p) - R, sphNorm = p => unit(p);
const cylPt = (th, z) => [R*Math.cos(th), R*Math.sin(th), z];
const cylDist = p => Math.hypot(p[0], p[1]) - R, cylNorm = p => unit([p[0], p[1], 0]);
const torPt = (u, v) => [(Rt + rt*Math.cos(v))*Math.cos(u), (Rt + rt*Math.cos(v))*Math.sin(u), rt*Math.sin(v)];
const torDist = p => Math.hypot(Math.hypot(p[0], p[1]) - Rt, p[2]) - rt;
const torNorm = p => { const rxy = Math.hypot(p[0], p[1]) || 1; return unit([p[0] - Rt*p[0]/rxy, p[1] - Rt*p[1]/rxy, p[2]]); };

// 1. SPHERE (2, 3, 4, 5-sided)
checkShape('Sphere octant (3-sided)', [greatArc(R,[R,0,0],[0,R,0]), greatArc(R,[0,R,0],[0,0,R]), greatArc(R,[0,0,R],[R,0,0])], sphDist, sphNorm, {maxErr: 0.1, maxNorm: 3});
checkShape('Sphere lat/lon 90x45 (4)', quadOn(sphPt, [0,0],[Math.PI/2,0],[Math.PI/2,Math.PI/4],[0,Math.PI/4]), sphDist, sphNorm, {maxErr: 0.05, maxNorm: 3});
{
  const proj = (x, y) => mul(unit([x, y, 1]), R);
  checkShape('Sphere cube-face 120deg (4)', [greatArc(R,proj(-1,-1),proj(1,-1)), greatArc(R,proj(1,-1),proj(1,1)), greatArc(R,proj(1,1),proj(-1,1)), greatArc(R,proj(-1,1),proj(-1,-1))], sphDist, sphNorm, {maxErr: 0.05, maxNorm: 4});
}
checkShape('Sphere lune 90deg (2-sided)', [fitCubic(t => sphPt(0, -Math.PI/2 + Math.PI*t)), fitCubic(t => sphPt(Math.PI/2, Math.PI/2 - Math.PI*t))], sphDist, sphNorm, {maxErr: 1.1, maxNorm: 6});
checkShape('Sphere lune 120deg (2-sided)', [fitCubic(t => sphPt(0, -Math.PI/2 + Math.PI*t)), fitCubic(t => sphPt(2*Math.PI/3, Math.PI/2 - Math.PI*t))], sphDist, sphNorm, {maxErr: 1.3, maxNorm: 9});
{
  const capVerts = Array.from({length: 5}, (_, i) => sphPt(2*Math.PI*i/5, Math.PI/4));
  checkShape('Sphere pentagon cap 45deg (5)', capVerts.map((A, i) => greatArc(R, A, capVerts[(i+1)%5])), sphDist, sphNorm, {maxErr: 0.2, maxNorm: 3});
  const dodecVerts = Array.from({length: 5}, (_, i) => { const a = 2*Math.PI*i/5, r = 0.607062; return mul(unit([r*Math.cos(a), r*Math.sin(a), Math.sqrt(1-r*r)]), R); });
  checkShape('Sphere dodecahedron face (5)', dodecVerts.map((A, i) => greatArc(R, A, dodecVerts[(i+1)%5])), sphDist, sphNorm, {maxErr: 0.15, maxNorm: 3});
}

// 2. CYLINDER
checkShape('Cylinder 90deg std (4)', quadOn(cylPt, [0,0],[Math.PI/2,0],[Math.PI/2,80],[0,80]), cylDist, cylNorm, {maxErr: 0.05, maxNorm: 3});
checkShape('Cylinder 120deg wide (4)', quadOn(cylPt, [0,0],[2*Math.PI/3,0],[2*Math.PI/3,80],[0,80]), cylDist, cylNorm, {maxErr: 0.12, maxNorm: 3});
checkShape('Cylinder oblique 45deg cut (4)', [
  fitCubic(t => { const th = Math.PI/2*t; return [R*Math.cos(th), R*Math.sin(th), 0]; }),
  fitCubic(t => [0, R, 80*t]),
  fitCubic(t => { const th = Math.PI/2*(1-t); return [R*Math.cos(th), R*Math.sin(th), 80 + 35*Math.cos(th)]; }),
  fitCubic(t => [R, 0, 115*(1-t)])
], cylDist, cylNorm, {maxErr: 0.08, maxNorm: 3});

// 3. TORUS (ANY DESCRIPTION!)
checkShape('Torus outer 90x90', quadOn(torPt, [0,-Math.PI/4],[Math.PI/2,-Math.PI/4],[Math.PI/2,Math.PI/4],[0,Math.PI/4]), torDist, torNorm, {maxErr: 0.05, maxNorm: 3});
checkShape('Torus top 90x90', quadOn(torPt, [0,Math.PI/4],[Math.PI/2,Math.PI/4],[Math.PI/2,3*Math.PI/4],[0,3*Math.PI/4]), torDist, torNorm, {maxErr: 0.05, maxNorm: 3});
checkShape('Torus inner/saddle 90x90', quadOn(torPt, [0,3*Math.PI/4],[Math.PI/2,3*Math.PI/4],[Math.PI/2,5*Math.PI/4],[0,5*Math.PI/4]), torDist, torNorm, {maxErr: 0.05, maxNorm: 3});
checkShape('Torus 120x120 outer', quadOn(torPt, [0,-Math.PI/3],[2*Math.PI/3,-Math.PI/3],[2*Math.PI/3,Math.PI/3],[0,Math.PI/3]), torDist, torNorm, {maxErr: 0.2, maxNorm: 4});
checkShape('Torus 45deg diagonal outer', quadOn(torPt, [0,0],[Math.PI/4,Math.PI/4],[0,Math.PI/2],[-Math.PI/4,Math.PI/4]), torDist, torNorm, {maxErr: 0.25, maxNorm: 3});
checkShape('Torus 45deg diagonal saddle', quadOn(torPt, [0,Math.PI],[Math.PI/4,5*Math.PI/4],[0,3*Math.PI/2],[-Math.PI/4,5*Math.PI/4]), torDist, torNorm, {maxErr: 0.3, maxNorm: 8});
checkShape('Torus skewed arbitrary', quadOn(torPt, [0.1,-0.3],[1.2,0.2],[0.9,1.3],[-0.2,0.7]), torDist, torNorm, {maxErr: 0.15, maxNorm: 6});
checkShape('Torus big outer-to-inner', quadOn(torPt, [0,0],[2*Math.PI/3,0],[2*Math.PI/3,Math.PI],[0,Math.PI]), torDist, torNorm, {maxErr: 0.6, maxNorm: 6});
checkShape('Torus 3-sided outer', polyOn(torPt, [[0,-0.4],[1.1,-0.3],[0.5,0.9]]), torDist, torNorm, {maxErr: 0.4, maxNorm: 7});
checkShape('Torus 5-sided outer', polyOn(torPt, [[0,-0.5],[0.7,-0.4],[0.9,0.2],[0.3,0.7],[-0.3,0.2]]), torDist, torNorm, {maxErr: 0.3, maxNorm: 9});

// 4. LATHE / EXTRUDE / SWEEP
{
  const conePt = (th, s) => [(40 - 20*s)*Math.cos(th), (40 - 20*s)*Math.sin(th), 60*s];
  const coneDist = p => (Math.hypot(p[0], p[1]) - (40 - 20*(p[2]/60))) / Math.hypot(1, 20/60);
  checkShape('Lathe cone 90deg (4)', quadOn(conePt, [0,0],[Math.PI/2,0],[Math.PI/2,1],[0,1]), coneDist, null, {maxErr: 0.05});
  const gobletPt = (th, s) => { const r = 20 + 12*Math.sin(Math.PI*s); return [r*Math.cos(th), r*Math.sin(th), 60*s]; };
  const gobletDist = p => Math.hypot(p[0], p[1]) - (20 + 12*Math.sin(Math.PI * p[2] / 60));
  checkShape('Lathe goblet 90deg (4)', quadOn(gobletPt, [0,0],[Math.PI/2,0],[Math.PI/2,1],[0,1]), gobletDist, null, {maxErr: 0.25});
  // Oblique 170deg rolled arch extrude (like shoe collar!)
  const archR = 1.0, extDir = [0.3, 1.0, 0.2];
  const archPt = (u, v) => { const th = (Math.PI * 0.94) * v; return [archR * Math.cos(th) + 50*u*extDir[0], 50*u*extDir[1], archR * Math.sin(th) + 50*u*extDir[2]]; };
  const archDist = p => { const u = p[1] / (50*extDir[1]); const rx = p[0] - 50*u*extDir[0], rz = p[2] - 50*u*extDir[2]; return Math.hypot(rx, rz) - archR; };
  checkShape('Extrude oblique 170deg rim (4)', quadOn(archPt, [0,0],[1,0],[1,1],[0,1]), archDist, null, {maxErr: 0.05, angle: 4});
  // 3D Helix Sweep
  const helix = s => [40*Math.cos(s*1.2), 40*Math.sin(s*1.2), 30*s];
  const hT = s => unit([-40*1.2*Math.sin(s*1.2), 40*1.2*Math.cos(s*1.2), 30]);
  const hN = s => [-Math.cos(s*1.2), -Math.sin(s*1.2), 0];
  const hB = s => cross(hT(s), hN(s));
  const swPt = (s, a) => { const c = helix(s), N = hN(s), B = hB(s); return add(c, add(mul(N, 10*Math.cos(a)), mul(B, 10*Math.sin(a)))); };
  const swDist = p => { let best = Infinity; for (let k = 0; k <= 120; k++) best = Math.min(best, len(sub(p, helix(k/120)))); return best - 10; };
  checkShape('Sweep 3D helix tube 90deg (4)', quadOn(swPt, [0,0],[1,0],[1,Math.PI/2],[0,Math.PI/2]), swDist, null, {maxErr: 0.05});
}

// 5. RIGID-MOTION + SCALE + PERMUTATION + REVERSAL INVARIANCE
{
  const torSkew = quadOn(torPt, [0.1,-0.3],[1.2,0.2],[0.9,1.3],[-0.2,0.7]);
  const sBase = SP.make(torSkew);
  const rot = ([x, y, z]) => {
    const c1=Math.cos(0.73), s1=Math.sin(0.73), c2=Math.cos(-1.12), s2=Math.sin(-1.12), c3=Math.cos(2.41), s3=Math.sin(2.41);
    const x1 = c1*x - s1*y, y1 = s1*x + c1*y, z1 = z;
    const x2 = c2*x1 + s2*z1, y2 = y1, z2 = -s2*x1 + c2*z1;
    return [x2, c3*y2 - s3*z2, s3*y2 + c3*z2];
  };
  const xform = p => add(mul(rot(p), 3.7), [1234.5, -678.9, 420.1]);
  const sRig = SP.make(torSkew.map(e => e.map(xform)));
  const sPerm = SP.make([torSkew[1], torSkew[2], torSkew[3], torSkew[0]]);
  const sRev = SP.make(torSkew.slice().reverse().map(e => e.slice().reverse()));
  let maxRig = 0, maxPerm = 0, maxRev = 0;
  for (let i = 1; i <= 7; i++) for (let j = 1; j <= 7; j++) {
    const u = i/8, v = j/8, p0 = sBase.evaluate(u, v);
    maxRig = Math.max(maxRig, len(sub(sRig.evaluate(u, v), xform(p0))));
    maxPerm = Math.max(maxPerm, len(sub(sPerm.evaluate(v, 1 - u), p0)));
    maxRev = Math.max(maxRev, len(sub(sRev.evaluate(v, u), p0)));
  }
  assert.ok(maxRig < 1e-10, `Rigid+Scale invariance failed: ${maxRig}`);
  assert.ok(maxPerm < 1e-10, `Cyclic permutation invariance failed: ${maxPerm}`);
  assert.ok(maxRev < 1e-10, `Loop reversal invariance failed: ${maxRev}`);
  checks.push({name: 'Rigid+Scale/Cyclic/Reversal invariance', maxRig, maxPerm, maxRev, pass: true});
}

// 6. EXACT CREASE / G1 CONTINUITY (CREASE ONLY ON NON-COLLINEAR CROSS-TANGENTS!)
function checkSeam(name, sA, kA, revA, sB, kB, revB, expectSmooth) {
  let maxCr = 0;
  for (let i = 1; i <= 9; i++) {
    const t = i / 10;
    const rA = sA.boundaryTransverse(kA, revA ? 1 - t : t);
    const rB = sB.boundaryTransverse(kB, revB ? 1 - t : t);
    maxCr = Math.max(maxCr, len(cross(rA, rB)));
  }
  const smooth = maxCr <= 1e-5;
  assert.equal(smooth, expectSmooth, `${name}: expected ${expectSmooth ? 'SMOOTH' : 'HARD'}, got maxCr=${maxCr}`);
  checks.push({name, maxCr: Number(maxCr.toExponential(2)), smooth, pass: true});
}
{
  const q1 = SP.make(quadOn(torPt, [0,-Math.PI/4],[Math.PI/2,-Math.PI/4],[Math.PI/2,Math.PI/4],[0,Math.PI/4]));
  const q2 = SP.make(quadOn(torPt, [Math.PI/2,-Math.PI/4],[Math.PI,-Math.PI/4],[Math.PI,Math.PI/4],[Math.PI/2,Math.PI/4]));
  checkSeam('Crease: Torus 4+4 collinear seam', q1, 1, false, q2, 3, true, true);

  const sp4 = SP.make(quadOn(sphPt, [0,0],[Math.PI/2,0],[Math.PI/2,Math.PI/4],[0,Math.PI/4]));
  const sp3 = SP.make([
    fitCubic(t => sphPt(Math.PI/2*t, Math.PI/4)),
    greatArc(R, sphPt(Math.PI/2, Math.PI/4), sphPt(0.3, 1.3)),
    greatArc(R, sphPt(0.3, 1.3), sphPt(0, Math.PI/4))
  ]);
  checkSeam('Crease: Sphere 4+3 coplanar (different corner angles)', sp4, 2, true, sp3, 0, false, true);

  const cyl1 = SP.make([
    fitCubic(t => { const th = Math.PI/2*t; return [R*Math.cos(th), R*Math.sin(th), 0]; }),
    fitCubic(t => [0, R, 60*t]),
    fitCubic(t => { const th = Math.PI/2*(1-t); return [R*Math.cos(th), R*Math.sin(th), 60 + 25*Math.cos(th)]; }),
    fitCubic(t => [R, 0, 85*(1-t)])
  ]);
  const cyl2 = SP.make([
    fitCubic(t => { const th = Math.PI/2*t; return [R*Math.cos(th), R*Math.sin(th), 60 + 25*Math.cos(th)]; }),
    fitCubic(t => [0, R, 60 + 70*t]),
    fitCubic(t => { const th = Math.PI/2*(1-t); return [R*Math.cos(th), R*Math.sin(th), 120 + 10*Math.sin(th)]; }),
    fitCubic(t => [R, 0, 85 + 35*(1-t)])
  ]);
  checkSeam('Crease: Oblique cylinder continuation', cyl1, 2, true, cyl2, 0, false, true);

  const k1 = SP.make(quadOn(cylPt, [0,0],[Math.PI/2,0],[Math.PI/2,50],[0,50]));
  const k2 = SP.make([
    fitCubic(t => cylPt(Math.PI/2*t, 50)),
    fitCubic(t => [0, R - 50*Math.sin(0.5*Math.PI/180)*t, 50 + 50*Math.cos(0.5*Math.PI/180)*t]),
    fitCubic(t => { const th = Math.PI/2*(1-t); return [(R - 50*Math.sin(0.5*Math.PI/180))*Math.cos(th), (R - 50*Math.sin(0.5*Math.PI/180))*Math.sin(th), 50 + 50*Math.cos(0.5*Math.PI/180)]; }),
    fitCubic(t => [R - 50*Math.sin(0.5*Math.PI/180)*(1-t), 0, 50 + 50*Math.cos(0.5*Math.PI/180)*(1-t)])
  ]);
  checkSeam('Crease: 0.5 deg cone kink must be HARD', k1, 2, true, k2, 0, false, false);
}

// 7. STRETCHED SPHERE CAP, LONG & NARROW RIMS, TWISTED STRIPS, NARROW WEDGES, AND EXACT BOUNDARY NORMALS
{
  // 7a. Stretched 8-octant sphere (pole pulled 3x up with original horizontal handles)
  const k = 27.61423749153968;
  const v2 = [50, 0, 0], v3 = [2.5030771548446116, 162.37557933432515, -2.896803192006569];
  const v4 = [-50, 0, 0], v5 = [0, -50, 0], vc = [0, 0, 50], ve = [0, 0, -50];
  const seg = (a, ha, hb, b) => [a, add(a, ha), add(b, hb), b];
  const rev = cp => cp.slice().reverse();
  const s6 = seg(v2, [0, k, 0], [k, 0, 0], v3);
  const s7 = seg(v3, [-k, 0, 0], [0, k, 0], v4);
  const s8 = seg(v4, [0, -k, 0], [-k, 0, 0], v5);
  const s9 = seg(v5, [k, 0, 0], [0, -k, 0], v2);
  const sf = seg(v2, [0, 0, k], [k, 0, 0], vc);
  const sg = seg(vc, [-k, 0, 0], [0, 0, k], v4);
  const sh = seg(v4, [0, 0, -k], [-k, 0, 0], ve);
  const si = seg(ve, [k, 0, 0], [0, 0, -k], v2);
  const so = seg(v3, [0, 0, k], [0, k, 0], vc);
  const sp = seg(vc, [0, -k, 0], [0, 0, k], v5);
  const sq = seg(v5, [0, 0, -k], [0, -k, 0], ve);
  const sr = seg(ve, [0, k, 0], [0, 0, -k], v3);
  const octants = [
    [sf, rev(so), rev(s6)],
    [sg, rev(s7), so],
    [sh, sr, s7],
    [si, s6, rev(sr)],
    [rev(sf), rev(s9), rev(sp)],
    [rev(sg), sp, rev(s8)],
    [rev(sh), s8, sq],
    [rev(si), rev(sq), s9]
  ];
  const allPos = [], allIdx = [], vMap = new Map();
  const patches = [];
  for (const edges of octants) {
    const built = SB.buildCell({edges, angleMax: 10, probes: 64});
    patches.push(built.prepared.surface.kernel);
    const {positions: pos, uv, indices: ix, boundaryCount: B} = built;
    for (let t = 0; t < ix.length; t += 3) {
      const a = ix[t], b = ix[t+1], c = ix[t+2];
      const cr = (uv[2*b]-uv[2*a])*(uv[2*c+1]-uv[2*a+1]) - (uv[2*b+1]-uv[2*a+1])*(uv[2*c]-uv[2*a]);
      assert.ok(cr > 0, 'Stretched sphere inverted UV');
    }
    const l2g = new Uint32Array(pos.length / 3);
    for (let i = 0; i < pos.length / 3; i++) {
      const key = `${pos[3*i].toFixed(6)},${pos[3*i+1].toFixed(6)},${pos[3*i+2].toFixed(6)}`;
      if (i < B && vMap.has(key)) l2g[i] = vMap.get(key);
      else { const gid = allPos.length / 3; allPos.push(pos[3*i], pos[3*i+1], pos[3*i+2]); if (i < B) vMap.set(key, gid); l2g[i] = gid; }
    }
    for (let t = 0; t < ix.length; t += 3) allIdx.push(l2g[ix[t]], l2g[ix[t+1]], l2g[ix[t+2]]);
  }
  const edgeN = new Map();
  let maxDih = 0, folds60 = 0;
  for (let t = 0; t < allIdx.length; t += 3) {
    const a = allIdx[t], b = allIdx[t+1], c = allIdx[t+2];
    const pA = [allPos[3*a], allPos[3*a+1], allPos[3*a+2]], pB = [allPos[3*b], allPos[3*b+1], allPos[3*b+2]], pC = [allPos[3*c], allPos[3*c+1], allPos[3*c+2]];
    const fn = unit(cross(sub(pB, pA), sub(pC, pA)));
    for (let s = 0; s < 3; s++) {
      const u = allIdx[t+s], v = allIdx[t+(s+1)%3], key = Math.min(u, v) + ':' + Math.max(u, v);
      if (!edgeN.has(key)) edgeN.set(key, fn);
      else {
        const d = Math.acos(clamp(dot(edgeN.get(key), fn), -1, 1)) * 180 / Math.PI;
        if (d > maxDih) maxDih = d;
        if (d > 60) folds60++;
      }
    }
  }
  assert.equal(folds60, 0, `Stretched sphere has ${folds60} folds`);
  assert.ok(maxDih < 20, `Stretched sphere max dihedral ${maxDih.toFixed(1)}° >= 20°`);
  checkSeam('Stretched sphere top meridian G1 seam', patches[0], 1, false, patches[1], 2, true, true);
  // Check top cap normal continuity near b_apex = 0.99 (no coarse table kink)
  let maxCapStep = 0, prevN = null;
  for (let i = 1; i <= 9; i++) {
    const df = patches[0].differential(0.01 * (i / 10), 0.99);
    const n = unit(cross(df.du, df.dv));
    if (prevN) maxCapStep = Math.max(maxCapStep, Math.acos(clamp(dot(prevN, n), -1, 1)) * 180 / Math.PI);
    prevN = n;
  }
  assert.ok(maxCapStep < 5, `Stretched sphere top cap kink: ${maxCapStep.toFixed(2)}°`);
  checks.push({name: 'Stretched 8-octant sphere (zero cap crease)', maxDih: Number(maxDih.toFixed(1)), maxCapStep: Number(maxCapStep.toFixed(2)), pass: true});

  // 7b. Long narrow curved rim (48mm x 1.7mm from Upper) at both angle=10 and angle=2
  const vt = [35, 44, 40], vu = [33, 52, -7], v26 = [33.65848898180109, 43.6, 39.84884382893534], v27 = [31.65456805793241, 51.6, -6.889036540860404];
  const rimEdges = [
    seg(vt, [2.8357279561649746, -0.17899916038919778, -15.973346745726282], [1.191296259609619, -5.61039273331006, 15.176478728607032], vu),
    seg(vu, [-0.30661606134992486, 0.581040149647501, 0.0065112419000936264], [0.2392733168897557, 0.5500000000000028, -0.0598183292224399], v27),
    rev(seg(v26, [2.792692557544264, -0.22809516208386318, -15.891239770181295], [1.1873092829365717, -5.588584476028853, 15.09107951003714], v27)),
    rev(seg(vt, [-0.3701586297397744, 0.2707342306169285, -0.09318216162650983], [0, 0.55, 0], v26))
  ];
  for (const ang of [10, 2]) {
    const res = SB.buildCell({edges: rimEdges, angleMax: ang, probes: 64});
    const {positions: pos, uv, indices: ix} = res;
    const enc = res.prepared.surface.kernel.enclosure();
    assert.ok(enc.max[0] - enc.min[0] < 10, `Long narrow rim enclosure bloated in X: ${enc.max[0] - enc.min[0]}`);
    const eN = new Map();
    let maxD = 0, f60 = 0;
    for (let t = 0; t < ix.length; t += 3) {
      const a = ix[t], b = ix[t+1], c = ix[t+2];
      const cr = (uv[2*b]-uv[2*a])*(uv[2*c+1]-uv[2*a+1]) - (uv[2*b+1]-uv[2*a+1])*(uv[2*c]-uv[2*a]);
      assert.ok(cr > 0, `Long narrow rim (a=${ang}) inverted UV`);
      const pA = pos.subarray(3*a, 3*a+3), pB = pos.subarray(3*b, 3*b+3), pC = pos.subarray(3*c, 3*c+3);
      const fn = unit(cross(sub(pB, pA), sub(pC, pA)));
      for (let s = 0; s < 3; s++) {
        const u = ix[t+s], v = ix[t+(s+1)%3], key = Math.min(u, v) + ':' + Math.max(u, v);
        if (!eN.has(key)) eN.set(key, fn);
        else { const d = Math.acos(clamp(dot(eN.get(key), fn), -1, 1))*180/Math.PI; if (d > maxD) maxD = d; if (d > 60) f60++; }
      }
    }
    assert.equal(f60, 0, `Long narrow rim (a=${ang}) has ${f60} folds`);
    assert.ok(maxD < Math.max(ang * 1.5, 6), `Long narrow rim (a=${ang}) maxDih ${maxD.toFixed(1)}°`);
    checks.push({name: `Long narrow rim 48x1.7 (angle=${ang})`, method: res.meta.method, tris: res.triangleCount, maxDih: Number(maxD.toFixed(1)), pass: true});
  }
  // Exact boundary normals at u=0 and u=1 (no coarse table chord-sag flip)
  const rimPatch = SP.make(rimEdges);
  for (const u of [0, 1]) {
    const dEdge = rimPatch.differential(u, 0.05);
    const dNear = rimPatch.differential(u === 0 ? 0.01 : 0.99, 0.05);
    const ang = Math.acos(clamp(dot(unit(cross(dEdge.du, dEdge.dv)), unit(cross(dNear.du, dNear.dv))), -1, 1)) * 180 / Math.PI;
    assert.ok(ang < 5, `Long narrow rim boundary normal flip at u=${u}: ${ang.toFixed(1)}°`);
  }
  checks.push({name: 'Long narrow rim exact boundary normals', pass: true});

  // 7c. Straight-edged 100x2 twisted strip (45 deg & 90 deg must subdivide, zero folds)
  for (const twDeg of [45, 90]) {
    const th = twDeg * Math.PI / 180;
    const straight = (a, b) => [a, mix(a, b, 1/3), mix(a, b, 2/3), b];
    const twEdges = [
      straight([0, -1, 0], [100, -Math.cos(th), -Math.sin(th)]),
      straight([100, -Math.cos(th), -Math.sin(th)], [100, Math.cos(th), Math.sin(th)]),
      straight([100, Math.cos(th), Math.sin(th)], [0, 1, 0]),
      straight([0, 1, 0], [0, -1, 0])
    ];
    const res = SB.buildCell({edges: twEdges, angleMax: 10, probes: 64});
    assert.ok(res.triangleCount >= 6, `Twisted ${twDeg}deg strip failed to subdivide: ${res.triangleCount} tris`);
    const eN = new Map(); let f60 = 0;
    for (let t = 0; t < res.indices.length; t += 3) {
      const a = res.indices[t], b = res.indices[t+1], c = res.indices[t+2];
      const pA = res.positions.subarray(3*a, 3*a+3), pB = res.positions.subarray(3*b, 3*b+3), pC = res.positions.subarray(3*c, 3*c+3);
      const fn = unit(cross(sub(pB, pA), sub(pC, pA)));
      for (let s = 0; s < 3; s++) {
        const u = res.indices[t+s], v = res.indices[t+(s+1)%3], key = Math.min(u, v) + ':' + Math.max(u, v);
        if (!eN.has(key)) eN.set(key, fn);
        else if (Math.acos(clamp(dot(eN.get(key), fn), -1, 1)) * 180 / Math.PI > 60) f60++;
      }
    }
    assert.equal(f60, 0, `Twisted ${twDeg}deg strip has ${f60} folds`);
    checks.push({name: `Twisted 100x2 straight strip ${twDeg}deg`, method: res.meta.method, tris: res.triangleCount, pass: true});
  }

  // 7d. Narrow 10x90deg 3-sided sphere lune & 100:1 thin torus
  checkShape('Narrow 10x90deg sphere triangle', [
    fitCubic(t => sphPt(0.18 * t, 0)),
    fitCubic(t => sphPt(0.18, Math.PI / 2 * t)),
    fitCubic(t => sphPt(0, Math.PI / 2 * (1 - t)))
  ], sphDist, sphNorm, {maxErr: 0.35, maxNorm: 8, angle: 10});
  {
    const Rt2 = 100, rt2 = 1;
    const tPt = (u, v) => [(Rt2 + rt2 * Math.cos(v)) * Math.cos(u), (Rt2 + rt2 * Math.cos(v)) * Math.sin(u), rt2 * Math.sin(v)];
    const tDist = p => Math.hypot(Math.hypot(p[0], p[1]) - Rt2, p[2]) - rt2;
    const tNorm = p => { const rxy = Math.hypot(p[0], p[1]) || 1; return unit([p[0] - Rt2*p[0]/rxy, p[1] - Rt2*p[1]/rxy, p[2]]); };
    const tEdges = quadOn(tPt, [0, 0], [Math.PI/3, 0], [Math.PI/3, 5*Math.PI/6], [0, 5*Math.PI/6]);
    checkShape('Thin torus 100:1 (60x150deg)', tEdges, tDist, null, {maxErr: 0.02, angle: 10});
    const tPatch = SP.make(tEdges);
    let maxAnaNorm = 0;
    for (let i = 1; i <= 7; i++) for (let j = 1; j <= 7; j++) {
      const df = tPatch.differential(i / 8, j / 8);
      const deg = Math.acos(clamp(Math.abs(dot(unit(cross(df.du, df.dv)), tNorm(df.p))), 0, 1)) * 180 / Math.PI;
      if (deg > maxAnaNorm) maxAnaNorm = deg;
    }
    assert.ok(maxAnaNorm < 1.5, `Thin torus 100:1 analytic normal error ${maxAnaNorm.toFixed(2)}° >= 1.5°`);
    checks.push({name: 'Thin torus 100:1 analytic normal accuracy', maxAnaNorm: Number(maxAnaNorm.toFixed(2)), pass: true});
  }

  // 7e. Inverted-pole 8-octant sphere bowl (top pole pushed below equator to Y=-26.457, angle=10)
  // Verifies radial-fraction polar rings prevent 180deg rim-lip chord-sag folds and stays fast for live vertex drag.
  {
    const R = 50, h = R * 0.5522847498307936;
    const eq = [[R,0,0],[0,0,R],[-R,0,0],[0,0,-R]];
    const topPole = [0, -26.457, 0], botPole = [0, -R, 0];
    const eqSegs = [
      seg(eq[0],[0,0,h],[h,0,0],eq[1]),
      seg(eq[1],[-h,0,0],[0,0,h],eq[2]),
      seg(eq[2],[0,0,-h],[-h,0,0],eq[3]),
      seg(eq[3],[h,0,0],[0,0,-h],eq[0])
    ];
    const topM = [
      seg(eq[0],[0,h,0],[h,0,0],topPole),
      seg(eq[1],[0,h,0],[0,0,h],topPole),
      seg(eq[2],[0,h,0],[-h,0,0],topPole),
      seg(eq[3],[0,h,0],[0,0,-h],topPole)
    ];
    const botM = [
      seg(eq[0],[0,-h,0],[h,0,0],botPole),
      seg(eq[1],[0,-h,0],[0,0,h],botPole),
      seg(eq[2],[0,-h,0],[-h,0,0],botPole),
      seg(eq[3],[0,-h,0],[0,0,-h],botPole)
    ];
    const bowlOctants = [
      [eqSegs[0], topM[1], rev(topM[0])],
      [eqSegs[1], topM[2], rev(topM[1])],
      [eqSegs[2], topM[3], rev(topM[2])],
      [eqSegs[3], topM[0], rev(topM[3])],
      [rev(eqSegs[0]), botM[0], rev(botM[1])],
      [rev(eqSegs[1]), botM[1], rev(botM[2])],
      [rev(eqSegs[2]), botM[2], rev(botM[3])],
      [rev(eqSegs[3]), botM[3], rev(botM[0])]
    ];
    const allP = [], allI = [], vM = new Map(), bPatches = [];
    for (const edges of bowlOctants) {
      const built = SB.buildCell({edges, angleMax: 10, probes: 64});
      bPatches.push(built.prepared.surface.kernel);
      const {positions: pos, uv, indices: ix, boundaryCount: B} = built;
      for (let t = 0; t < ix.length; t += 3) {
        const a = ix[t], b = ix[t+1], c = ix[t+2];
        const cr = (uv[2*b]-uv[2*a])*(uv[2*c+1]-uv[2*a+1]) - (uv[2*b+1]-uv[2*a+1])*(uv[2*c]-uv[2*a]);
        assert.ok(cr > 0, 'Inverted-pole sphere inverted UV');
      }
      const l2g = new Uint32Array(pos.length / 3);
      for (let i = 0; i < pos.length / 3; i++) {
        const key = `${pos[3*i].toFixed(6)},${pos[3*i+1].toFixed(6)},${pos[3*i+2].toFixed(6)}`;
        if (i < B && vM.has(key)) l2g[i] = vM.get(key);
        else { const gid = allP.length / 3; allP.push(pos[3*i], pos[3*i+1], pos[3*i+2]); if (i < B) vM.set(key, gid); l2g[i] = gid; }
      }
      for (let t = 0; t < ix.length; t += 3) allI.push(l2g[ix[t]], l2g[ix[t+1]], l2g[ix[t+2]]);
    }
    const eN = new Map();
    let maxD = 0, f60 = 0;
    for (let t = 0; t < allI.length; t += 3) {
      const a = allI[t], b = allI[t+1], c = allI[t+2];
      const pA = [allP[3*a], allP[3*a+1], allP[3*a+2]], pB = [allP[3*b], allP[3*b+1], allP[3*b+2]], pC = [allP[3*c], allP[3*c+1], allP[3*c+2]];
      const fn = unit(cross(sub(pB, pA), sub(pC, pA)));
      for (let s = 0; s < 3; s++) {
        const u = allI[t+s], v = allI[t+(s+1)%3], key = Math.min(u, v) + ':' + Math.max(u, v);
        if (!eN.has(key)) eN.set(key, fn);
        else { const d = Math.acos(clamp(dot(eN.get(key), fn), -1, 1)) * 180 / Math.PI; if (d > maxD) maxD = d; if (d > 60) f60++; }
      }
    }
    assert.equal(f60, 0, `Inverted-pole sphere bowl has ${f60} folds > 60°`);
    assert.ok(maxD < 28, `Inverted-pole sphere bowl max dihedral ${maxD.toFixed(1)}° >= 28°`);
    checkSeam('Inverted-pole sphere upper meridian G1 seam', bPatches[0], 1, false, bPatches[1], 2, true, true);
    checkSeam('Inverted-pole sphere equator G1 seam', bPatches[0], 0, false, bPatches[4], 0, true, true);
    // Warm 4-cell drag rebuild speed budget (zero-allocation scalar SurfacePatch)
    const sd = K.createSplineData({angle: 10});
    const vid = [eq[0],eq[1],eq[2],eq[3],topPole,botPole].map(p => K.addSplineVertex(sd, p));
    const q0 = K.addSplineSequence(sd);
    const addE = (a, b, ha, hb) => K.addSplineSegment(sd, q0, vid[a], vid[b], ha, hb);
    addE(0,1,[0,0,h],[h,0,0]); addE(1,2,[-h,0,0],[0,0,h]); addE(2,3,[0,0,-h],[-h,0,0]); addE(3,0,[h,0,0],[0,0,-h]);
    addE(0,4,[0,h,0],[h,0,0]); addE(1,4,[0,h,0],[0,0,h]); addE(2,4,[0,h,0],[-h,0,0]); addE(3,4,[0,h,0],[0,0,-h]);
    addE(0,5,[0,-h,0],[h,0,0]); addE(1,5,[0,-h,0],[0,0,h]); addE(2,5,[0,-h,0],[-h,0,0]); addE(3,5,[0,-h,0],[0,0,-h]);
    const res = K.buildSplineSurface.resolve(sd);
    const sMap = new Map(Object.keys(sd.segments).map(id => [id, K.sampleSplineSegment(sd, id)]));
    const seamMap = new Map(Object.keys(sd.segments).map(id => [id, [0, 1]]));
    for (let w = 0; w < 5; w++) for (let c = 0; c < 4; c++) K.buildSplineSurface.cell(sd, res.fills[c], 10, id => sMap.get(id), false, seamMap);
    const tDrag0 = performance.now();
    for (let r = 0; r < 5; r++) for (let c = 0; c < 4; c++) K.buildSplineSurface.cell(sd, res.fills[c], 10, id => sMap.get(id), false, seamMap);
    const drag4CellsMs = (performance.now() - tDrag0) / 5;
    assert.ok(drag4CellsMs < 25, `4-cell inverted sphere rebuild too slow: ${drag4CellsMs.toFixed(1)} ms`);
    checks.push({name: 'Inverted-pole 8-octant sphere bowl (zero rim fold + fast drag)', maxDih: Number(maxD.toFixed(1)), drag4CellsMs: Number(drag4CellsMs.toFixed(2)), pass: true});
  }
}

const totalMs = performance.now() - tStart;
assert.ok(totalMs < 2000, `Suite exceeded speed budget: ${totalMs.toFixed(1)} ms`);
console.log(JSON.stringify({pass: true, checks: checks.length, totalMs: Number(totalMs.toFixed(1))}, null, 2));

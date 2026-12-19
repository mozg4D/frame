// Compare public output from two real hosts. The desktop runs the PWA CAD
// planner. The portable CPU bridge only participates in the cage checks.
import assert from 'node:assert/strict';
import {resolve} from 'node:path';
import {pathToFileURL} from 'node:url';
import {launch, ready} from '../tools/browser.mjs';
import {connectNativeBridge, option, repoRoot} from './native-test-harness.mjs';

const cases = [
  ['extrude', 'square', {offset:-20}],
  ['extrude', 'circle', {offset:20, 'end cap':false}],
  ['extrude', 'square', {offset:40, 'start fillet':4, 'start fillet type':'round', 'end fillet':3}],
  ['extrude', 'circle', {offset:20}, 'square'],
  ['lathe', 'square', {angle:90}], // Degenerate in the default drawing plane. The cage remains inspectable.
  ['lathe', 'circle', {angle:360}],
  ['lathe', 'helix', {angle:180}],
  ['sweep', 'circle', {movement:'tangent'}, 'helix'],
  ['sweep', 'helix', {movement:'tangent'}, 'circle'],
  ['sweep', 'square', {movement:'parallel'}, 'helix'],
  ['sweep', 'polyhedron', {movement:'tangent'}, 'helix'],
];

async function generate(call, [type, first, params, second]) {
  await call('scene.new');
  const inputs = [];
  for (const shape of [first, second].filter(Boolean)) {
    const options = shape === 'helix' ? {params:{turns:1, pitch:10}} : {};
    inputs.push((await call('scene.create', {type:shape, ...options})).hash);
  }
  const {hash:id} = await call('scene.create', {type, inputs, params});
  const {data} = await call('spline.inspect', {id, cells:true});
  const preview = (await call('scene.inspect')).objects.find(o => o.hash === id).mesh;
  const mesh = preview?.triangles ? await call('diagnostics.mesh', {id,geometry:true,volumeOrigin:[0,0,0]}) : null;
  // Disregard dictionary order and generated names. Keep both endpoints with
  // their own relative handles so an incorrect connection fails the comparison.
  const edges = Object.values(data.segments).map(e =>
    [...data.vertices[e.a], ...e.ha, ...e.hb, ...data.vertices[e.b]]);
  if (mesh) {
    assert.ok(mesh.finite && mesh.indicesValid, type+' produced invalid geometry');
  }
  return {points:Object.values(data.vertices), edges, triangles:mesh?.triangles || 0,
    bounds:mesh ? [...mesh.bounds.min, ...mesh.bounds.max] : [], volume:mesh?.signedVolume};
}

function compareRows(a, b, label) {
  const compare = (x, y) => {
    for (let k = 0; k < x.length; k++) {
      const delta = Math.round(x[k] * 1e6) - Math.round(y[k] * 1e6);
      if (delta) return delta;
    }
    return 0;
  };
  assert.ok(a.length > 0, label);
  assert.equal(a.length, b.length, label);
  a.sort(compare);
  b.sort(compare);
  let error = 0;
  for (const [i, row] of a.entries()) {
    assert.equal(row.length, b[i].length, label);
    for (let j = 0; j < row.length; ++j) error = Math.max(error, Math.abs(row[j] - b[i][j]));
  }
  assert.ok(error <= 1e-7, label + ' maximum error ' + error + ' mm');
  return error;
}

// Exercise the shipping exporter, including triangle order, winding and seams.
// Skip the stored face normal, which can be derived differently on thin faces.
async function exportTriangles(call, count) {
  const file = await call('scene.export', {format:'stl', includeData:true});
  if (file.transfer) await call('scene.export.release', {id:file.transfer.id});
  const bytes = Buffer.from(file.base64, 'base64');
  assert.equal(bytes.length, 84 + count * 50);
  assert.equal(bytes.readUInt32LE(80), count);
  return bytes;
}

function compareTriangles(a, b) {
  let error = 0;
  for (let p = 84; p < a.length; p += 50) {
    for (let i = p + 12; i < p + 48; i += 4)
      error = Math.max(error, Math.abs(a.readFloatLE(i) - b.readFloatLE(i)));
  }
  return error;
}

export async function compareGeneratorCages(browser, nativeCall, {desktop=true}={}) {
  let maxError = 0, maxVertexError = 0;
  for (const spec of cases) {
    const label = JSON.stringify(spec);
    const [web, native] = await Promise.all([generate(browser, spec), generate(nativeCall, spec)]);
    assert.equal(!!native.triangles, !!web.triangles, label + ' surface presence');
    if (desktop || (spec[0] === 'extrude' && !spec[2]['start fillet'])) assert.equal(native.triangles, web.triangles, label);
    maxError = Math.max(maxError, compareRows(web.points, native.points, label), compareRows(web.edges, native.edges, label));
    const deviation = Math.max(0,...web.bounds.map((value,i)=>Math.abs(value-native.bounds[i])));
    if (desktop && web.triangles) {
      const [a,b] = await Promise.all([exportTriangles(browser, web.triangles), exportTriangles(nativeCall, native.triangles)]);
      const vertexError = compareTriangles(a, b);
      maxVertexError = Math.max(maxVertexError, vertexError);
      assert.ok(vertexError <= 0.001, label + ' maximum STL vertex error ' + vertexError + ' mm');
      assert.ok(deviation <= 0.001, label + ' bounds delta ' + deviation + ' mm');
      // Compare the same oriented integral even for open surfaces.
      assert.ok(Math.abs(web.volume-native.volume) <= Math.max(0.001, Math.abs(web.volume)*5e-5),
        label + ' signed volumes ' + web.volume + ', ' + native.volume);
    }
    console.log(label, web.points.length, 'points', web.edges.length, 'spans', web.triangles, native.triangles,
      'triangles, bounds delta',deviation,'mm, volumes',web.volume,native.volume);
  }
  if (desktop) console.log('PASS ordered STL triangles, maximum coordinate error', maxVertexError, 'mm');
  console.log('PASS', cases.length, 'generator comparisons, maximum cage error', maxError, 'mm');
}

async function main() {
  const desktop = process.argv.includes('--desktop');
  const binary = desktop ? 'Frame.exe' : 'native/build/cpu/frame_core_bridge' + (process.platform === 'win32' ? '.exe' : '');
  const executable = resolve(repoRoot, option('binary', binary));
  const session = await launch({headless:true});
  let api;
  try {
    await ready(session.page);
    const adapter = await session.page.evaluate(() => {
      const a = frameEngine.renderer.device.adapterInfo;
      return {vendor:a.vendor, description:a.description, fallback:a.isFallbackAdapter};
    });
    assert.ok(adapter.vendor && !adapter.fallback && !/swiftshader|llvmpipe|software/i.test(JSON.stringify(adapter)),
      'A hardware WebGPU device is required');
    api = await connectNativeBridge({executable, repoRoot, mode:desktop ? 'desktop' : 'cpu-core'});
    const browser = (name, args) => session.page.evaluate(([n, a]) => frameAI.call(n, a), [name, args]);
    await compareGeneratorCages(browser, (n,a) => api.call(n,a), {desktop});
  } finally {
    try { await api?.close(); } finally { await session.close(); }
  }
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) await main();

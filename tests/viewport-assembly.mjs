// Synthetic fixtures for viewport-profile.mjs. Create once, replay identical bytes in each checkout.
import {H} from './hash-codec-fixture.mjs';

export async function assembly(page, distant) {
  return page.evaluate(async far => {
    const call = (name, args = {}) => frameAI.call(name, args);
    await call('scene.new');
    const root = (await call('scene.create', {type: 'group', name: 'Instrument rack'})).hash;
    const steel = (await call('material.create', {name: 'Steel', params: {h: 207, s: 14, l: 65, metal: 90, rough: 32}})).uid;
    const create = async (type, params, position, inputs) => {
      const {hash} = await call('scene.create', {type, params, parent: root, ...(inputs ? {inputs} : {})});
      if (position) await call('transform.apply', {ids: [hash], position});
      return hash;
    };
    const panel = async (x, y, z, position) => create('cube', {'size x': x, 'size y': y, 'size z': z}, position);
    const base = await panel(360, 6, 240, [-180, -6, -120]);
    await call('material.assign', {id: base, material: steel});
    // Keep separate authors, including narrow planar fins and persistent CAD cages.
    for (let i = 0; i < 32; i++) {
      const id = await panel(3, 32 + i % 4 * 3, 144, [i * 10 - 156, 0, -72]);
      if (i % 8 === 0) {
        const patch = await call('scene.convert', {id});
        await call('scene.update', {id: patch.hash, params: {mode: 'cad', 'auto lod': true}});
      }
    }
    for (let i = 0; i < 4; i++) {
      const x = i % 2 ? 160 : -160, z = i < 2 ? -100 : 100;
      await create('washer', {}, [x, 0, z]);
      const bolt = await create('bolt', {}, [x, 2, z]);
      await call('material.assign', {id: bolt, material: steel});
      await create('nut', {}, [x, -12, z]);
    }
    // Cloner source frames stay in world space. The distant control keeps all owners local to the rack.
    if (!far) {
      const rib = await panel(6, 10, 10, [0, 0, 0]);
      const grid = await create('cloner', {type: 'matrix', 'count x': 24, 'count y': 1, 'count z': 3,
        'spacing x': 12, 'spacing y': 0, 'spacing z': 12, seed: 27}, [0, 0, -96], [rib]);
      await create('instance', {object: grid}, [0, 0, 94]);
    }
    const cover = await panel(300, 3, 152, [-150, 55, -76]);
    const {hash: lod} = await call('scene.convert', {id: cover});
    await call('scene.update', {id: lod, params: {mode: 'organic', subdivision: 16, 'auto lod': true}});
    if (far) await call('transform.apply', {ids: [root], position: [10000000.125, 0, -2000000.625]});
    await call('view.set', {index: 0, single: true, shading: 'solid-isoparms', focus: root});
    const data = await call('scene.export', {format: 'hash', includeData: true});
    try { return {root, lod, base64: data.base64}; }
    finally { if (data.transfer) await call('scene.export.release', {id: data.transfer.id}); }
  }, distant);
}

// One continuous corrugated panel, identical connectivity on every run.
// Use the project codec directly to avoid JSON expansion or external assets.
export async function plate(n) {
  const {K, T} = H, root = '27'.repeat(16), parts = [];
  async function push(id, type, value) {
    const {blob} = await H.pack({id, type, value});
    parts.push(blob);
  }
  const vertices = new Float32Array((n + 1) ** 2 * 3), indices = new Uint32Array(n * n * 6);
  for (let z = 0, v = 0, k = 0; z <= n; z++) for (let x = 0; x <= n; x++) {
    const i = z * (n + 1) + x;
    vertices[v++] = 240 * (x / n - .5);
    vertices[v++] = 3 * Math.cos(x * Math.PI * 20 / n) * Math.sin(z * Math.PI * 8 / n);
    vertices[v++] = 240 * (z / n - .5);
    if (x < n && z < n) {
      indices[k++] = i; indices[k++] = i + n + 1; indices[k++] = i + 1;
      indices[k++] = i + 1; indices[k++] = i + n + 1; indices[k++] = i + n + 2;
    }
  }
  await push(K.version, T.uint32, new Uint32Array([1]));
  await push(K.all, T.ids, [root]);
  await push(H.address(root, 'name'), T.text, 'Panel');
  await push(H.address(root, 'matrix'), T.float64, Float64Array.from([1,0,0,0,1,0,0,0,1,0,0,0]));
  await push(H.address(root, 'positions'), T.float32, vertices);
  await push(H.address(root, 'indices'), T.uint32, indices);
  return {root, bytes: Buffer.from(await new Blob(parts).arrayBuffer())};
}

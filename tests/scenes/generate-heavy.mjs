import {launch, ready, hardwareAdapter} from '../../tools/browser.mjs';
import {open, readFile, stat, unlink} from 'node:fs/promises';
import {H} from '../hash-codec-fixture.mjs';
import {replaceCode} from '../source-extract.mjs';
import {isMainModule, localSceneFixture} from '../test-policy.mjs';

async function exists(url) {
  try { return (await stat(url)).isFile(); }
  catch (error) { if (error.code !== 'ENOENT') throw error; }
  return false;
}

async function importMesh() {
  const source = await exists(new URL('tst.stl', import.meta.url)) ? 'tst.stl' : 'test.stl';
  if (!await exists(new URL(source, import.meta.url))) {
    throw Error('Place tst.stl or test.stl in tests/scenes to build the 64-copy fixture');
  }
  const session = await launch({headless: !process.argv.includes('--visible'), isolated: true});
  try {
    // The saved benchmark uses the GPU's 10-ULP weld. Production STL import
    // now keeps exact WASM output. Enable the original pass only on this page.
    const editor = await readFile(new URL('../../index.html', import.meta.url), 'utf8');
    const parse = "let input=await parseInWorker('stl',raw);";
    const body = replaceCode(editor, parse, parse + 'input.nativeExact=false;');
    await session.page.route('**/index.html', route => route.fulfill({contentType: 'text/html', body}));
    await session.page.reload();
    await ready(session.page);
    await hardwareAdapter(session.page);
    await session.page.evaluate(url => frameAI.call('scene.open', {url}), 'tests/scenes/' + source);
    const [download] = await Promise.all([
      session.page.waitForEvent('download', {timeout: 120000}),
      session.page.evaluate(async () => {
        const mesh = (await frameAI.call('scene.inspect')).objects.find(n => n.mesh);
        const cleanup = frameEngine.scene.meshes.find(n => n.hashId === mesh.hash)?.cleanup;
        if (cleanup?.maxCoordinateULP !== 10 || cleanup.mergedVertices !== 41 || cleanup.removedTriangles !== 82 ||
            mesh.mesh.vertices !== 785493 || mesh.mesh.triangles !== 1571067) {
          throw Error('Unexpected stress mesh after GPU cleanup: ' + JSON.stringify(cleanup));
        }
        const {vertices, indices} = await frameEngine.readGeometry(mesh.hash);
        const header = new Uint32Array([vertices.length, indices.length]);
        const link = document.createElement('a');
        link.href = URL.createObjectURL(new Blob([header, vertices, indices]));
        link.download = 'heavy-source.bin';
        link.click();
      }),
    ]);
    // Playwright removes the private download on close.
    const raw = await readFile(await download.path());
    const [nv, ni] = new Uint32Array(raw.buffer, raw.byteOffset, 2);
    if (!nv || !ni || nv % 3 || ni % 3 || raw.length !== 8 + 4 * (nv + ni)) throw Error('Invalid heavy mesh');
    const vertices = new Float32Array(raw.buffer, raw.byteOffset + 8, nv);
    const indices = new Uint32Array(raw.buffer, raw.byteOffset + 8 + 4 * nv, ni);
    for (let i = 0; i < nv; i++) vertices[i] *= 1000;
    return {vertices, indices};
  } finally {
    await session.close();
  }
}

export async function ensureHeavyScene({output} = {}) {
  const fixture = await localSceneFixture('stress-mesh-100m.hash', output);
  if (fixture.existing) return fixture;
  const {path} = fixture;
  const {vertices, indices} = await importMesh();
  const {K, T} = H, ids = Array.from({length: 64}, () => H.newId());
  const pack = async (id, type, value) => new Uint8Array(await (await H.pack({id, type, value})).blob.arrayBuffer());
  // Each copy owns independent HASH records. Only the 16-byte ID following
  // the type differs, so compress the two large payloads once.
  const positions = await pack(H.address(ids[0], 'positions'), T.float32, vertices);
  const triangles = await pack(H.address(ids[0], 'indices'), T.uint32, indices);
  const file = await open(path, 'wx');
  try {
    await file.writeFile(await pack(K.version, T.uint32, new Uint32Array([1])));
    await file.writeFile(await pack(K.all, T.ids, ids));
    for (const [i, id] of ids.entries()) {
      const matrix = [1,0,0,0,1,0,0,0,1, (i%8-3.5)*4000, 0, (Math.floor(i/8)-3.5)*4000];
      await file.writeFile(await pack(H.address(id, 'name'), T.text, 'STL copy ' + String(i + 1).padStart(2, '0')));
      await file.writeFile(await pack(H.address(id, 'matrix'), T.float64, Float64Array.from(matrix)));
      positions.set(H.idBytes(H.address(id, 'positions')), 2);
      triangles.set(H.idBytes(H.address(id, 'indices')), 2);
      await file.writeFile(positions);
      await file.writeFile(triangles);
      if (i % 8 === 7) console.log('[heavy fixture] ' + (i + 1) + ' / 64 independent copies');
    }
  } catch (error) {
    await file.close();
    await unlink(path);
    throw error;
  }
  await file.close();
  return {...fixture, objects: ids.length, scale: 1000, triangles: indices.length / 3 * ids.length, bytes: (await stat(path)).size};
}

if (isMainModule(import.meta.url)) console.log(await ensureHeavyScene());

import {createHash} from 'node:crypto';
import {open, readFile, stat, unlink} from 'node:fs/promises';
import {H} from '../hash-codec-fixture.mjs';
import {loadActualBrowserFrameWasmCore, decodeWorkerFile} from '../wasm-browser-core.mjs';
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
  const core = await loadActualBrowserFrameWasmCore();
  const {vertices, indices} = await decodeWorkerFile(core,'stl', await readFile(new URL(source, import.meta.url)));
  const sha = data => createHash('sha256').update(data).digest('hex');
  if (sha(vertices) !== '2bdaa90a17701bb862292373343379d81bf96f4bb217991d5bceed24015e800f' ||
      sha(indices) !== '340a224f78769b95834233e567b83eae7d1895739596e9e39c59face0b71af4e') {
    throw Error('Unexpected STL geometry for the 100M reference fixture');
  }
  // The reference mesh predates exact STL import. Preserve its 41 merged
  // vertices here as source-to-owner IDs. Production uploads keep every ID.
  const aliases = new Map([
    [605123,605122],[583839,583840],[583838,583840],[589363,589360],[588923,588925],
    [588996,588998],[589024,589001],[589321,589320],[589313,589325],[584922,584923],
    [584920,584919],[584961,584966],[594046,594057],[594047,594057],[594064,594017],
    [599156,599157],[599155,599148],[599145,721454],[599181,599180],[599190,599192],
    [478590,478573],[723819,723813],[723840,723817],[723632,721782],[723675,721782],
    [723688,721782],[723720,721782],[723687,721782],[443724,443725],[721793,721794],
    [784510,784489],[785312,784313],[783895,759947],[288853,288598],[437255,437245],
    [233785,236779],[437355,439164],[233684,233683],[233664,233662],[233663,233662],
    [233661,233662]
  ]);
  const ids = new Uint32Array(vertices.length / 3);
  let nv = 0, ni = 0;
  for (let i = 0; i < ids.length; i++) {
    if (aliases.has(i)) continue;
    ids[i] = nv++;
    for (let k = 0; k < 3; k++) vertices[ids[i]*3+k] = vertices[i*3+k] * 1000;
  }
  for (const [from, to] of aliases) ids[from] = ids[to];
  for (let i = 0; i < indices.length; i += 3) {
    const a = ids[indices[i]], b = ids[indices[i+1]], c = ids[indices[i+2]];
    if (a === b || b === c || a === c) continue;
    indices[ni++] = a;
    indices[ni++] = b;
    indices[ni++] = c;
  }
  if (nv !== 785493 || ni / 3 !== 1571067) throw Error('Unexpected 100M fixture topology');
  return {vertices: vertices.subarray(0, 3*nv), indices: indices.subarray(0, ni)};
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

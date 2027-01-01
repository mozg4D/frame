import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import vm from 'node:vm';
import {extractFunction} from './source-extract.mjs';
import {isMainModule} from './test-policy.mjs';

// Simulate the GPU queue, including copy offsets and storage capacity. Check
// all addresses read by the packed surface/line shaders against the originals.
export async function navigationAtlasCPU() {
  const html = await readFile(new URL('../index.html', import.meta.url), 'utf8');
  const code = ['navigationAtlas', 'retireNavigationAtlas', 'syncFastPatchLodScene']
    .map(name => extractFunction(html, name)).join('\n');
  const checks = [];
  function fixture(count = 516) {
    const made = [], copied = [], released = [], writes = [];
    const usage = {COPY_SRC: 1, COPY_DST: 2, STORAGE: 4};
    let serial = 0;
    const source = n => ({size: n * 4, usage: 1, words: Uint32Array.from({length: n}, () => ++serial)});
    const alloc = (_, descriptor) => {
      const b = {...descriptor, words: new Uint32Array(descriptor.size / 4)};
      made.push(b);
      return b;
    };
    const device = {
      limits: {maxStorageBufferBindingSize: 1 << 26},
      createCommandEncoder() {
        const commands = [];
        return {
          copyBufferToBuffer(src, start, dst, at, bytes) {
            assert.ok(src.usage & usage.COPY_SRC);
            assert.ok(dst.usage & usage.COPY_DST);
            assert.ok(start + bytes <= src.size && at + bytes <= dst.size);
            commands.push(() => {
              assert.ok(!released.includes(dst));
              dst.words.set(src.words.subarray(start / 4, (start + bytes) / 4), at / 4);
              copied.push([src, bytes]);
            });
          },
          finish: () => commands
        };
      },
      queue: {
        submit(commands) { for (const list of commands) for (const copy of list) copy(); },
        writeBuffer(b, offset, data) {
          assert.ok(!released.includes(b));
          b.words.set(data, offset / 4);
          writes.push([b, data.byteLength]);
        }
      },
      createBindGroup: ({entries}) => entries.map(e => e.resource.buffer)
    };
    const gpu = {device, materialState: {group: {}}, navigationPipelines: {packed: {}}};
    const tier = n => ({
      positions: source(3 * (n + 2)), normals: source(6 * n), renderIndices: source(3 * n),
      splineWireEdges: source(1 + n + Math.ceil((n + 2) / 32)), lines: source(2 * (n + 2)),
      vertexCount: n + 2, triangleCount: n, count: 3 * n, edgeCounts: [n + 2]
    });
    const full = tier(36), small = tier(3), common = tier(4);
    const meshes = Array.from({length: count}, (_, i) => ({
      ...((i === 7 || i === 213) ? full : i < 128 ? tier(5) : common),
      version: 1, wireDisplayVersion: 2, posed: !!(i % 2),
      materialBindings: {base: i, grouped: i === 45, uv: i === 10 ? {} : null},
      frameWords: source(32).words, mappingWords: source(32).words
    }));
    meshes[1].transparent = true;
    meshes[2].positions.usage = 0;
    meshes[3].splineHighlightActive = true;
    meshes[4].parts = [{}];
    meshes[5].splineWireEdges = null;
    const scene = {meshes};
    const env = {
      GPUBufferUsage: usage, makeGPUBuffer: alloc, scene, navigationRevision: 0, floatingOriginRebases: 0,
      materialTransparent: m => m.transparent, frameNavigation: null, navigationScene: null,
      releaseGPU(b) { assert.ok(!released.includes(b), 'One release per buffer'); released.push(b); },
      retireOrderedReplicas() {}, publishTopology() {}, syncReplicas() {}
    };
    vm.runInNewContext(code, env);
    function index() {
      let base = 0;
      for (const m of meshes) { m.faceBase = base; base += m.triangleCount; }
    }
    function bind() {
      index();
      const plan = {scene, geometry: [{rows: meshes.map(mesh => ({mesh}))}]};
      const atlas = env.navigationAtlas(gpu, plan);
      assert.equal(env.navigationAtlas(gpu, plan), atlas);
      plan.ready = true;
      env.frameNavigation = env.navigationScene = plan;
      return atlas;
    }
    function change(next = small, camera = true) {
      for (const i of [7, 213]) {
        Object.assign(meshes[i], next);
        meshes[i].version++;
      }
      env.syncFastPatchLodScene(gpu, true, false, camera);
    }
    function check(atlas, previous) {
      const {heap, draws, owners} = atlas;
      assert.equal(atlas.group[0], heap);
      assert.equal(atlas.group[1], draws);
      assert.equal(atlas.group[2], owners);
      let faces = 0, id = 0, end = 0;
      const prior = previous && Array.from(previous.packed.values());
      for (const m of meshes) {
        const row = atlas.packed.get(m);
        if (m.transparent || m.splineHighlightActive || m.parts || !m.positions.usage) {
          assert.equal(row, undefined);
          continue;
        }
        assert.equal(row.id, id);
        assert.equal(row.surface, !m.materialBindings.grouped && !m.materialBindings.uv);
        const first = prior ? prior[id].first : faces;
        assert.equal(row.first, first);
        assert.ok(first >= end && first + row.count <= owners.size / 4);
        end = first + row.count;
        assert.equal(row.count, m.triangleCount);
        const d = draws.words.subarray(76 * id, 76 * (id + 1));
        assert.deepEqual(d.subarray(0, 32), m.frameWords);
        assert.deepEqual(d.subarray(32, 64), m.mappingWords);
        const wire = !!m.splineWireEdges;
        for (const [slot, buffer] of [[64, m.positions], [65, m.normals], [66, m.renderIndices],
          [67, m.splineWireEdges], [72, wire ? m.lines : null]]) {
          if (!buffer) { assert.equal(d[slot], 0); continue; }
          assert.deepEqual(heap.words.subarray(d[slot], d[slot] + buffer.words.length), buffer.words);
        }
        assert.deepEqual([...d.subarray(68, 72)], [first, m.faceBase + 1, m.materialBindings.base, +m.posed + 2 * wire]);
        assert.deepEqual([...d.subarray(73)], [m.edgeCounts[0], m.triangleCount, 0]);
        assert.ok(owners.words.subarray(first, first + m.triangleCount).every(v => v === id));
        faces += m.triangleCount;
        id++;
      }
      assert.equal(faces, atlas.faces);
      assert.equal(id, atlas.packed.size);
    }
    return {gpu, env, meshes, bind, check, change, full, small, tier, made, copied, writes, released, alloc};
  }
  {
    const f = fixture(), first = f.bind();
    f.check(first);
    assert.equal(f.bind(), first);
    const lines = [f.alloc(null, {size: 16}), f.alloc(null, {size: 32})];
    first.buffers.push(...lines);
    first.lineBuffers = lines;
    first.lineProof = [{}];
    const initialCopies = f.copied.length, initialBuffers = f.made.length;
    for (const tier of [f.small, f.full, f.small]) {
      f.copied.length = 0;
      f.change(tier);
      const next = f.bind();
      f.check(next);
      assert.notEqual(next, first, 'A new plan must not inherit command bundles');
      assert.equal(next.lineProof, undefined);
      assert.equal(next.heap === first.heap, true, 'Keep geometry capacity on a returning tier');
      assert.equal(next.group, first.group);
      assert.equal(f.copied.length, 5, 'One upload for each of the five shared tier resources');
      assert.equal(f.made.length, initialBuffers);
    }
    assert.deepEqual(f.released, lines);
    assert.ok(initialCopies > 600);
    checks.push({name: 'Keep unaffected buffers, refresh exact ranges, retire old line jobs', pass: true, initialCopies});
  }
  {
    const f = fixture(), first = f.bind();
    const scene = f.env.scene;
    for (const tier of [f.small, f.full, f.small]) {
      f.copied.length = f.writes.length = 0;
      for (const i of [7, 213]) f.meshes[i] = {...f.meshes[i], ...tier};
      scene.topologyRevision = (scene.topologyRevision || 0) + 1;
      const next = f.bind();
      f.check(next, first);
      assert.equal(next.heap, first.heap);
      assert.equal(next.owners, first.owners);
      assert.equal(f.copied.length, 5);
      assert.equal(f.writes.length, 1);
      assert.equal(f.writes[0][0], first.draws);
    }
    for (const i of [7, 213]) Object.assign(f.meshes[i], f.tier(77));
    scene.topologyRevision++;
    const large = f.bind();
    assert.notEqual(large.heap, first.heap);
    f.check(large);
    checks.push({name: 'Changing a repeated part reuses capacities, preserves face IDs and grows on demand', pass:true});
  }
  {
    const f = fixture(1600), scene = f.env.scene;
    scene.topologyRevision = 1;
    const first = f.bind(), allocated = f.made.length, initial = f.copied.length;
    f.check(first);
    f.copied.length = f.writes.length = 0;
    const affected = new Set();
    for (const i of [7, 10, 45, 213]) {
      const m = f.meshes[i];
      m.positions.words[0] += i;
      m.frameWords[12] += i;
      m.posed = !m.posed;
      m.version++;
      for (const b of [m.positions, m.normals, m.renderIndices, m.splineWireEdges, m.lines]) affected.add(b);
    }
    const moved = f.bind();
    f.check(moved, first);
    assert.notEqual(moved, first, 'Edited rows cannot keep stale command bundles');
    assert.equal(moved.heap, first.heap);
    assert.equal(moved.group, first.group);
    assert.equal(f.made.length, allocated);
    assert.equal(f.copied.length, affected.size);
    assert.deepEqual(new Set(f.copied.map(([src]) => src)), affected);
    assert.deepEqual(f.writes, [[first.draws, first.table.byteLength]]);
    const refreshed = f.copied.length;
    f.copied.length = f.writes.length = 0;
    f.meshes[50].mappingWords = f.meshes[51].mappingWords.slice();
    f.meshes[100].materialBindings.base++;
    f.meshes[10].materialBindings.uv = null;
    f.meshes[45].materialBindings.grouped = false;
    const changed = f.bind();
    f.check(changed, moved);
    assert.equal(changed.heap, first.heap);
    assert.equal(f.copied.length, 0, 'Material-only changes keep geometry intact');
    assert.equal(f.writes.length, 1);
    assert.equal(f.bind(), changed);
    assert.equal(f.writes.length, 1, 'An unchanged frame performs no upload');
    checks.push({name: 'Four edits in a 1600-row scene retain unchanged geometry, masks and UV routing', pass:true, initial, refreshed});
  }
  for (const interrupted of [false, true]) {
    const f = fixture(), first = f.bind();
    f.env.scene.topologyRevision = 1;
    for (const i of [7, 213]) f.meshes[i] = {...f.meshes[i]};
    f.change(f.small);
    if (interrupted) f.env.navigationRevision++;
    f.copied.length = f.writes.length = 0;
    const next = f.bind(); // LOD creates a fresh plan after replacing the part.
    if (interrupted) {
      f.check(next);
      assert.notEqual(next.heap, first.heap);
    } else {
      f.check(next, first);
      assert.equal(next.heap, first.heap);
      assert.equal(f.copied.length, 5);
      assert.equal(f.writes.length, 1);
    }
    checks.push({name: 'Replacement during LOD ' + (interrupted ? 'expires on edit' : 'keeps valid slots'), pass: true});
  }
  for (const cause of ['larger', 'replacement', 'origin', 'edit', 'device', 'pipeline',
    'interrupted', 'reorder', 'aliased', 'unretained', 'extra']) {
    const f = fixture(), first = f.bind();
    if (cause === 'unretained') f.env.frameNavigation = null;
    f.change(cause === 'larger' ? f.tier(37) : f.small, cause !== 'edit');
    if (cause === 'device') f.gpu.device = {...f.gpu.device};
    if (cause === 'aliased') f.meshes[55].positions = f.meshes[56].positions;
    if (cause === 'extra') f.meshes[2].positions.usage = 1;
    if (cause === 'replacement') f.meshes[11] = {...f.meshes[11]};
    if (cause === 'origin') f.env.floatingOriginRebases++;
    if (cause === 'pipeline') f.gpu.navigationPipelines = {packed: {}};
    if (cause === 'interrupted') f.env.navigationRevision++;
    if (cause === 'reorder') f.meshes.reverse();
    const next = f.bind();
    f.check(next);
    assert.equal(next.heap !== first.heap, true, cause);
    for (const b of first.buffers) assert.ok(f.released.includes(b));
    checks.push({name: 'Repack when slot reuse is unsafe after ' + cause, pass: true});
  }
  {
    const f = fixture(), first = f.bind();
    f.change();
    f.meshes[127].positions.words[0]++;
    f.meshes[127].version++;
    f.meshes[515].splineWireEdges.words[2]++;
    f.meshes[515].wireDisplayVersion++;
    f.meshes[50].frameWords[19]++;
    f.meshes[52].materialBindings.base++;
    const next = f.bind();
    assert.equal(next.heap === first.heap, true);
    f.check(next);
    checks.push({name: 'In-place geometry, shared late wire updates, selection and material IDs stay current', pass: true});
  }
  {
    const f = fixture(), old = f.bind();
    f.change();
    Object.assign(f.env, {
      renderer: f.gpu, single: false, frameReadHierarchy: read => read(), renderClipCache: null,
      withRenderMaterials: run => run(), renderFrameNow() {}
    });
    vm.runInContext(extractFunction(html, 'renderFrame', html.indexOf('function createNavigationPlan(')), f.env);
    f.env.renderFrame();
    assert.equal(f.gpu.navigationAtlas, null);
    assert.equal(f.released.length, old.buffers.length);
    checks.push({name: 'A frame falling back to sparse drawing releases unused atlas storage', pass: true});
  }
  for (const phase of ['upload', 'submit']) {
    const f = fixture(), first = f.bind();
    f.change();
    const queue = f.gpu.device.queue;
    const method = phase === 'upload' ? 'writeBuffer' : 'submit', previous = queue[method];
    queue[method] = () => { throw Error('Simulated queue failure'); };
    assert.throws(f.bind, /Simulated queue failure/);
    assert.equal(f.gpu.navigationAtlas, null);
    assert.equal(f.released.length, first.buffers.length);
    for (const b of first.buffers) assert.ok(f.released.includes(b));
    queue[method] = previous;
    f.check(f.bind());
    checks.push({name: 'Failed ' + phase + ' cannot leave a reusable partial atlas', pass: true});
  }
  return {pass: true, checks};
}

if (isMainModule(import.meta.url)) {
  const {checks} = await navigationAtlasCPU();
  console.log('PASS navigation-atlas-cpu (' + checks.length + ' checks, ' + checks[0].initialCopies + ' initial copies)');
}

// Explicit refresh only: node tests/scenes/fetch-corpora.mjs <dxf|obj|ply|print-formats|step|svg|all>
// Normal tests never require the network or Python.
import {mkdir, readFile, writeFile} from 'node:fs/promises';
import {createHash} from 'node:crypto';
import {spawnSync} from 'node:child_process';

const scenesRoot = new URL('./', import.meta.url);
const sha256 = bytes => createHash('sha256').update(bytes).digest('hex');

function gitRevision(repo) {
  const r = spawnSync('git', ['ls-remote', 'https://github.com/' + repo + '.git', 'HEAD'], {encoding: 'utf8'});
  const rev = r.stdout?.split(/\s+/)[0];
  if (r.status || !/^\w{40}$/.test(rev)) throw Error('Cannot resolve ' + repo);
  return rev;
}

const tasks = {
  async dxf() {
    const dir = new URL('dxf/', scenesRoot), files = JSON.parse(await readFile(new URL('sources.json', dir), 'utf8'));
    for (const f of files) {
      const response = await fetch(f.url);
      if (!response.ok) throw Error(f.name + ': HTTP ' + response.status);
      const bytes = Buffer.from(await response.arrayBuffer());
      if (sha256(bytes) !== f.sha256) throw Error(f.name + ': upstream digest changed');
      await writeFile(new URL(f.name, dir), bytes);
      console.log('dxf:', f.name);
    }
  },
  async obj() {
    const dir = new URL('obj-import/', scenesRoot), repo = 'mikedh/trimesh', rev = gitRevision(repo), sources = [];
    await mkdir(dir, {recursive: true});
    for (const name of ['box', 'capsule', 'chair_model', 'fandisk', 'fuze', 'ico4uv', 'negative_indices', 'polygonfaces', 'quadknot', 'rabbit', 'textured_tetrahedron', 'wallhole']) {
      const url = `https://raw.githubusercontent.com/${repo}/${rev}/models/${name}.obj`, r = await fetch(url);
      if (!r.ok) throw Error(url);
      const bytes = Buffer.from(await r.arrayBuffer());
      await writeFile(new URL(name + '.obj', dir), bytes);
      sources.push({name: name + '.obj', url, bytes: bytes.length, sha256: sha256(bytes)});
    }
    const license = await fetch(`https://raw.githubusercontent.com/${repo}/${rev}/LICENSE.md`);
    if (!license.ok) throw Error('License');
    await writeFile(new URL('TRIMESH-LICENSE.md', dir), await license.text());
    await writeFile(new URL('sources.json', dir), JSON.stringify(sources, null, 2) + '\n');
    console.log('Downloaded ' + sources.length + ' pinned OBJ fixtures');
  },
  async ply() {
    const dir = new URL('ply/', scenesRoot), repo = 'mikedh/trimesh', rev = gitRevision(repo), entries = [];
    await mkdir(dir, {recursive: true});
    for (const name of ['bunny', 'cycloidal', 'featuretype', 'fixed_top', 'fuze', 'mirror', 'octagonal_pocket', 'sphere', 'suzanne', 'tet']) {
      const url = `https://raw.githubusercontent.com/${repo}/${rev}/models/${name}.ply`, r = await fetch(url);
      if (!r.ok) throw Error(url);
      const b = Buffer.from(await r.arrayBuffer());
      await writeFile(new URL(name + '.ply', dir), b);
      entries.push({name: name + '.ply', url, bytes: b.length, sha256: sha256(b)});
    }
    for (const [name, path] of [['dolphins', 'ascii/dolphins.ply'], ['lucy', 'binary/Lucy100k.ply'], ['dolphins-be', 'binary/dolphins_be.ply']]) {
      const url = `https://raw.githubusercontent.com/mrdoob/three.js/dev/examples/models/ply/${path}`, r = await fetch(url);
      if (!r.ok) throw Error(url);
      const b = Buffer.from(await r.arrayBuffer());
      await writeFile(new URL(name + '.ply', dir), b);
      entries.push({name: name + '.ply', url, bytes: b.length, sha256: sha256(b)});
    }
    await writeFile(new URL('sources.json', dir), JSON.stringify(entries, null, 2) + '\n');
    for (const [rRepo, path, name] of [['mikedh/trimesh', 'LICENSE.md', 'TRIMESH-LICENSE.md'], ['mrdoob/three.js', 'LICENSE', 'THREE-LICENSE']]) {
      const r = await fetch(`https://raw.githubusercontent.com/${rRepo}/${rRepo.includes('three') ? 'dev' : 'main'}/${path}`);
      if (!r.ok) throw Error('License ' + rRepo);
      await writeFile(new URL(name, dir), await r.text());
    }
    console.log('Downloaded ' + entries.length + ' PLY fixtures');
  },
  async 'print-formats'() {
    const base = new URL('print-formats/', scenesRoot), sources = [], revisions = new Map();
    const rev = repo => { if (!revisions.has(repo)) revisions.set(repo, gitRevision(repo)); return revisions.get(repo); };
    const download = async (repo, path, format, name = path.split('/').pop()) => {
      const url = `https://raw.githubusercontent.com/${repo}/${rev(repo)}/${path.split('/').map(encodeURIComponent).join('/')}`, r = await fetch(url);
      if (!r.ok) throw Error(url + ' ' + r.status);
      const bytes = Buffer.from(await r.arrayBuffer());
      await mkdir(new URL(format + '/', base), {recursive: true});
      await writeFile(new URL(format + '/' + name, base), bytes);
      sources.push({format, name: format + '/' + name, url, bytes: bytes.length, sha256: sha256(bytes)});
    };
    await mkdir(base, {recursive: true});
    for (const name of ['250', 'brainImageSmooth', 'fran_cut', 'k', 'opal_mound_fault', 'plate', 'polyEx', 't', 'usa', 'v']) await download('pyvista/data', 'Data/' + name + '.vtk', 'vtk');
    for (const name of ['box', 'cube_gears', 'cylinder', 'dodeca_chain_loop', 'heartgears', 'multiple_cylinders', 'sphere', 'torus']) await download('3MFConsortium/3mf-samples', 'examples/core/' + name + '.3mf', '3mf');
    await download('3MFConsortium/lib3mf', 'SDK/Examples/Files/Helix.3mf', '3mf');
    await download('3MFConsortium/lib3mf', 'Tests/TestFiles/BuildItems/WagonWithWheels.3mf', '3mf');
    for (const name of ['pyramids', 'featuretype']) await download('mikedh/trimesh', 'models/' + name + (name === 'featuretype' ? '.3MF' : '.3mf'), '3mf', name + '.3mf');
    await download('3MFConsortium/3mf-samples', 'examples/production/box_prod.3mf', '3mf');
    for (const [repo, path, name] of [['pyvista/data', 'LICENSE', 'VTK-LICENSE'], ['pyvista/data', 'VTKData.readme', 'VTKData.readme'], ['3MFConsortium/3mf-samples', 'LICENSE', '3MF-SAMPLES-LICENSE'], ['3MFConsortium/lib3mf', 'LICENSE', 'LIB3MF-LICENSE'], ['mikedh/trimesh', 'LICENSE.md', 'TRIMESH-LICENSE.md']]) {
      const r = await fetch(`https://raw.githubusercontent.com/${repo}/${rev(repo)}/${path}`);
      if (!r.ok) throw Error('Attribution ' + repo + ' ' + r.status);
      await writeFile(new URL(name, base), await r.text());
    }
    await writeFile(new URL('sources.json', base), JSON.stringify(sources, null, 2) + '\n');
    console.log('Downloaded ' + sources.length + ' print-format fixtures');
  },
  async step() {
    const dir = new URL('step/', scenesRoot), repo = 'kovacsv/occt-import-js', revision = '41e470890ae0f9dc69ac50ffd5fc73e03576f4eb', sources = [];
    await mkdir(dir, {recursive: true});
    for (const path of ['simple-basic-cube/cube.stp', 'cube-10x10mm/Cube 10x10.stp', 'cube-fcstd/cube.step', 'cube-fcstd/cube2.step', 'cube-fcstd/cube3.step', 'cube-units/cube-in.step', 'cube-units/cube-m.step', 'cube-units/cube-mm.step', 'conical-surface/conical-surface.step', 'rounded-cube/rounded-cube.step', 'cax-if/io1-cm-214.stp', 'cax-if/io1-tu-203.stp', 'cax-if/sg1-c5-214.stp']) {
      const name = path.replaceAll('/', '-').replaceAll(' ', '-'), url = `https://raw.githubusercontent.com/${repo}/${revision}/test/testfiles/${path.split('/').map(encodeURIComponent).join('/')}`, r = await fetch(url);
      if (!r.ok) throw Error(url + ': ' + r.status);
      const bytes = Buffer.from(await r.arrayBuffer());
      await writeFile(new URL(name, dir), bytes);
      sources.push({name, url, ...(/io1-tu/.test(name) ? {expected: 'reject'} : {}), bytes: bytes.length, sha256: sha256(bytes)});
    }
    const license = await fetch(`https://raw.githubusercontent.com/${repo}/${revision}/LICENSE.md`);
    if (!license.ok) throw Error('License');
    await writeFile(new URL('LICENSE.md', dir), await license.text());
    await writeFile(new URL('sources.json', dir), JSON.stringify(sources, null, 2) + '\n');
    console.log('Downloaded ' + sources.length + ' STEP fixtures');
  },
  async svg() {
    const repo = 'feathericons/feather', rev = gitRevision(repo), dir = new URL('svg/', scenesRoot), sources = [];
    await mkdir(dir, {recursive: true});
    for (const name of ['activity', 'anchor', 'aperture', 'cloud', 'codepen', 'command', 'heart', 'image', 'map', 'octagon', 'settings', 'slack']) {
      const url = `https://raw.githubusercontent.com/${repo}/${rev}/icons/${name}.svg`, r = await fetch(url);
      if (!r.ok) throw Error(url);
      const bytes = Buffer.from(await r.arrayBuffer());
      await writeFile(new URL(name + '.svg', dir), bytes);
      sources.push({name: name + '.svg', url, bytes: bytes.length, sha256: sha256(bytes)});
    }
    const license = await fetch(`https://raw.githubusercontent.com/${repo}/${rev}/LICENSE`);
    if (!license.ok) throw Error('SVG attribution');
    await writeFile(new URL('LICENSE', dir), await license.text());
    await writeFile(new URL('sources.json', dir), JSON.stringify(sources, null, 2) + '\n');
    console.log('Downloaded ' + sources.length + ' SVG fixtures');
  },
};

const target = process.argv[2] || 'all';
const keys = target === 'all' ? Object.keys(tasks) : [target];
for (const key of keys) {
  if (!tasks[key]) throw Error(`Unknown corpus: ${key}. Use ${Object.keys(tasks).join('|')}|all`);
  await tasks[key]();
}

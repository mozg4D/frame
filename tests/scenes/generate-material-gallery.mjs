import {constants, copyFile, mkdir, readFile, unlink, writeFile} from 'node:fs/promises';
import {fileURLToPath} from 'node:url';
import {launch, ready, hardwareAdapter} from '../../tools/browser.mjs';
import {isMainModule, localSceneFixture} from '../test-policy.mjs';

const names=['Avocado','BoomBox','DamagedHelmet','Duck','Lantern','WaterBottle','BarramundiFish','AntiqueCamera','BoxTextured','MetalRoughSpheres','AlphaBlendModeTest','NormalTangentMirrorTest'],base=new URL('./material-models/',import.meta.url),tmp=new URL('../results/material-gallery-import.glb',import.meta.url);

async function buildGalleryGLB() {
  const doc={asset:{version:'2.0',generator:'Frame material regression gallery'},scene:0,scenes:[{nodes:[0]}],nodes:[{name:'Textured models',children:[]}],meshes:[],materials:[],accessors:[],bufferViews:[],images:[],textures:[],samplers:[],buffers:[]},parts=[];let byteLength=0;
  const I=()=>[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1],mul=(a,b)=>Array.from({length:16},(_,i)=>{const r=i%4,c=Math.floor(i/4);return a[r]*b[c*4]+a[4+r]*b[c*4+1]+a[8+r]*b[c*4+2]+a[12+r]*b[c*4+3];}),point=(m,p)=>[0,1,2].map(i=>m[i]*p[0]+m[4+i]*p[1]+m[8+i]*p[2]+m[12+i]);
  const matrix=n=>{if(n.matrix)return n.matrix;const [x,y,z,w]=n.rotation||[0,0,0,1],m=[1-2*(y*y+z*z),2*(x*y+z*w),2*(x*z-y*w),0,2*(x*y-z*w),1-2*(x*x+z*z),2*(y*z+x*w),0,2*(x*z+y*w),2*(y*z-x*w),1-2*(x*x+y*y),0,...n.translation||[0,0,0],1],scale=n.scale||[1,1,1];for(let c=0;c<3;c++)for(let r=0;r<3;r++)m[c*4+r]*=scale[c];return m;};
  for(const [i,name]of names.entries()){
   const file=await readFile(new URL(name+'.glb',base)),jsonLength=file.readUInt32LE(12),j=JSON.parse(file.subarray(20,20+jsonLength).toString()),bin=file.subarray(28+jsonLength),views=doc.bufferViews.length,acc=doc.accessors.length,images=doc.images.length,textures=doc.textures.length,samplers=doc.samplers.length,materials=doc.materials.length,meshes=doc.meshes.length,nodes=doc.nodes.length;
   const roots=j.scenes[j.scene||0].nodes,lo=[Infinity,Infinity,Infinity],hi=[-Infinity,-Infinity,-Infinity],visit=(id,parent)=>{const n=j.nodes[id],m=mul(parent,matrix(n));for(const p of j.meshes?.[n.mesh]?.primitives||[]){const a=j.accessors[p.attributes.POSITION];for(let b=0;b<8;b++){const q=point(m,a.min.map((x,k)=>b>>k&1?a.max[k]:x));for(let k=0;k<3;k++){lo[k]=Math.min(lo[k],q[k]);hi[k]=Math.max(hi[k],q[k]);}}}for(const c of n.children||[])visit(c,m);};roots.forEach(id=>visit(id,I()));const scale=2.2/Math.max(...hi.map((x,k)=>x-lo[k]));
   for(const v of j.bufferViews||[])doc.bufferViews.push({...v,buffer:0,byteOffset:byteLength+(v.byteOffset||0)});
   for(const a of j.accessors||[]){const copy=structuredClone(a);if(copy.bufferView!==undefined)copy.bufferView+=views;if(copy.sparse){copy.sparse.indices.bufferView+=views;copy.sparse.values.bufferView+=views;}doc.accessors.push(copy);}
   for(const image of j.images||[])doc.images.push({...image,...image.bufferView===undefined?{}:{bufferView:image.bufferView+views}});
   doc.samplers.push(...j.samplers||[]);for(const t of j.textures||[])doc.textures.push({...t,source:t.source+images,...t.sampler===undefined?{}:{sampler:t.sampler+samplers}});
   const remapTextures=o=>{for(const [k,v]of Object.entries(o||{}))if(v&&typeof v==='object'){if(k.endsWith('Texture')&&v.index!==undefined)v.index+=textures;else remapTextures(v);}};
   for(const m of j.materials||[]){const copy=structuredClone(m);copy.name=name+' · '+(copy.name||'Material');remapTextures(copy);doc.materials.push(copy);}
   for(const m of j.meshes||[])doc.meshes.push({...m,primitives:m.primitives.map(p=>({...p,attributes:Object.fromEntries(Object.entries(p.attributes).map(([k,v])=>[k,v+acc])),...p.indices===undefined?{}:{indices:p.indices+acc},...p.material===undefined?{}:{material:p.material+materials},...p.targets?{targets:p.targets.map(t=>Object.fromEntries(Object.entries(t).map(([k,v])=>[k,v+acc])))}:{}}))});
   for(const n of j.nodes||[])doc.nodes.push({...n,...n.children?{children:n.children.map(id=>id+nodes)}:{},...n.mesh===undefined?{}:{mesh:n.mesh+meshes}});
   const wrapper=doc.nodes.length;doc.nodes.push({name,children:roots.map(id=>id+nodes),scale:[scale,scale,scale],translation:[(i%4-1.5)*3.2-(lo[0]+hi[0])*.5*scale,-lo[1]*scale,(Math.floor(i/4)-1)*3.2-(lo[2]+hi[2])*.5*scale]});doc.nodes[0].children.push(wrapper);
   doc.extensionsUsed=[...new Set([...doc.extensionsUsed||[],...j.extensionsUsed||[]])];parts.push(bin);byteLength+=bin.length;if(byteLength%4){parts.push(Buffer.alloc(4-byteLength%4));byteLength+=4-byteLength%4;}
  }
  doc.buffers = [{byteLength}];
  let json = Buffer.from(JSON.stringify(doc));
  if (json.length % 4) json = Buffer.concat([json, Buffer.alloc(4 - json.length % 4, 32)]);
  const header = Buffer.alloc(20), binHeader = Buffer.alloc(8);
  header.writeUInt32LE(0x46546c67);
  header.writeUInt32LE(2, 4);
  header.writeUInt32LE(28 + json.length + byteLength, 8);
  header.writeUInt32LE(json.length, 12);
  header.writeUInt32LE(0x4e4f534a, 16);
  binHeader.writeUInt32LE(byteLength);
  binHeader.writeUInt32LE(0x004e4942, 4);
  return Buffer.concat([header, json, binHeader, ...parts]);
}

export async function ensureMaterialGallery({output} = {}) {
  const fixture = await localSceneFixture('material-gallery.hash', output);
  if (fixture.existing) return fixture;
  // Loading through the test server avoids CDP's 100 MiB message limit.
  const name = 'material-gallery-' + process.pid + '.glb';
  const file = new URL('../results/' + name, import.meta.url);
  await mkdir(new URL('.', file), {recursive: true});
  await writeFile(file, await buildGalleryGLB(), {flag: 'wx'});
  let session;
  try {
    session = await launch({headless: !process.argv.includes('--visible'), isolated: true});
    const {page} = session;
    await ready(page);
    await hardwareAdapter(page);
    const call = (n, a = {}) => page.evaluate(([n, a]) => frameAI.call(n, a), [n, a]);
    await call('scene.open', {url: 'tests/results/' + name});
    const root = (await call('scene.inspect')).objects.find(n => n.name === 'Textured models');
    await call('view.set', {index: 0, single: true, mode: 'object', shading: 'solid', focus: root.hash});
    await call('scene.create', {type: 'render', name: 'Gallery camera', params: {'resolution x': 1280, 'resolution y': 720}});
    await call('scene.select', {ids: []});
    const [download] = await Promise.all([
      page.waitForEvent('download', {timeout: 120000}),
      page.locator('#btnDownload').click(),
    ]);
    const state = await call('scene.inspect');
    await copyFile(await download.path(), fixture.path, constants.COPYFILE_EXCL);
    return {...fixture, objects: state.objects.length, triangles: state.stats.triangles, materials: state.materials.length};
  } finally {
    try { await session?.close(); } finally { await unlink(file); }
  }
}

if (isMainModule(import.meta.url)) {
  if (process.argv.includes('--prepare')) {
    const glb = await buildGalleryGLB();
    await mkdir(new URL('.', tmp), {recursive: true});
    await writeFile(tmp, glb);
    console.log({path: fileURLToPath(tmp), bytes: glb.byteLength});
  } else {
    console.log(await ensureMaterialGallery());
  }
}

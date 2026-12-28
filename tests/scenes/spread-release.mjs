import {mkdir, readFile, writeFile} from 'node:fs/promises';
import {H as codec} from '../hash-codec-fixture.mjs';
import {isMainModule} from '../test-policy.mjs';
export function spreadStress(H,records,summary){
 const {K,T}=H,ids=records.get(K.all).value,known=new Map(summary.objects.map(n=>[n.hash,n])),get=(h,f)=>records.get(H.address(h,f))?.value,put=(h,f,type,value)=>{const id=H.address(h,f);records.set(id,{id,type,value});},identity=[1,0,0,0,1,0,0,0,1,0,0,0],unpack=a=>[a[0],a[1],a[2],0,a[3],a[4],a[5],0,a[6],a[7],a[8],0,a[9],a[10],a[11],1],mul=(a,b)=>Array.from({length:16},(_,i)=>{const row=i%4,col=Math.floor(i/4);return a[row]*b[col*4]+a[row+4]*b[col*4+1]+a[row+8]*b[col*4+2]+a[row+12]*b[col*4+3];}),world=h=>h?mul(world(get(h,'parent')?.[0]),unpack(get(h,'matrix')||identity)):unpack(identity),old=new Map(ids.map(h=>[h,world(h)])),compound=new Set(['spline_patch','extrude','sweep','lathe','boolean','cloner','symmetry','instance']);
 const units=ids.filter(h=>{const n=known.get(h);if(n&&['group','infinite','render','target'].includes(n.type))return false;for(let p=get(h,'parent')?.[0];p;p=get(p,'parent')?.[0])if(compound.has(known.get(p)?.type))return false;return !!get(h,'positions')||n&&compound.has(n.type)||n?.spline;});
 // Parent-first order keeps nested mesh rows in their own grid slots.
 const depth=h=>get(h,'parent')?.[0]?1+depth(get(h,'parent')[0]):0;units.sort((a,b)=>depth(a)-depth(b));
 units.forEach((h,i)=>{const desired=[(i%32-15.5)*550,0,(Math.floor(i/32)-15)*550],parent=get(h,'parent')?.[0],parentWorld=world(parent),m=Float64Array.from(get(h,'matrix')||identity),before=world(h);const delta=desired.map((v,k)=>v-before[12+k]);const a=parentWorld,det=a[0]*(a[5]*a[10]-a[6]*a[9])-a[4]*(a[1]*a[10]-a[2]*a[9])+a[8]*(a[1]*a[6]-a[2]*a[5]);const inv=[(a[5]*a[10]-a[6]*a[9])/det,(a[6]*a[8]-a[4]*a[10])/det,(a[4]*a[9]-a[5]*a[8])/det,(a[2]*a[9]-a[1]*a[10])/det,(a[0]*a[10]-a[2]*a[8])/det,(a[1]*a[8]-a[0]*a[9])/det,(a[1]*a[6]-a[2]*a[5])/det,(a[2]*a[4]-a[0]*a[6])/det,(a[0]*a[5]-a[1]*a[4])/det];for(let k=0;k<3;k++)m[9+k]+=inv[k*3]*delta[0]+inv[k*3+1]*delta[1]+inv[k*3+2]*delta[2];put(h,'matrix',T.float64,m);});
 for(const n of summary.objects.filter(n=>n.type==='target')){const ref=known.get(n.params.object)||summary.objects.find(o=>o.name===n.params.object);if(!ref)continue;const delta=world(ref.hash).slice(12,15).map((v,k)=>v-old.get(ref.hash)[12+k]),m=Float64Array.from(get(n.hash,'matrix')||identity);for(let k=0;k<3;k++)m[9+k]+=delta[k];put(n.hash,'matrix',T.float64,m);}
 return {units:units.length,spacing:550};
}

if (isMainModule(import.meta.url) && process.argv.includes('--existing')) {
  const {launch, ready} = await import('../../tools/browser.mjs');
  const session = await launch({headless: true, isolated: true});
  let summary;
  try {
    await ready(session.page);
    await session.page.evaluate(() => frameAI.call('scene.open', {url: 'tests/scenes/release-1000-10m.hash'}));
    summary = await session.page.evaluate(() => frameAI.call('scene.inspect'));
  } finally {
    await session.close();
  }

  const original = new URL('release-1000-10m.hash', import.meta.url);
  const file = new Blob([await readFile(original)]);
  const records = new Map();
  for (const [id, row] of await codec.index(file)) {
    records.set(id, {id, type: row.type, value: await codec.read(file, row)});
  }
  console.log(spreadStress(codec, records, summary));
  const parts = [];
  for (const record of records.values()) parts.push((await codec.pack(record)).blob);
  const results = new URL('../results/', import.meta.url);
  await mkdir(results, {recursive: true});
  await writeFile(new URL('release-1000-spread.hash', results), new Uint8Array(await new Blob(parts).arrayBuffer()));
}

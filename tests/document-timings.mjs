// Measure assignment, grouping and the corresponding inspection results.
// Use the release hosts and their actual API transports, never a trace build.
import assert from 'node:assert/strict';
import {readFileSync,writeFileSync} from 'node:fs';
import {join} from 'node:path';
import {cpus,release,totalmem} from 'node:os';
import {counterReader,desktopHost,digest,driver,output,webHost,withBuilds} from './ungroup-baseline-hosts.mjs';

const warmup=2, samples=10;
const ms=x=>Number(x.toFixed(4));
const bytes=x=>Buffer.byteLength(JSON.stringify(x??null));
function stats(raw) {
  const sorted=raw.toSorted((a,b)=>a-b),n=raw.length;
  return {n,median:ms((sorted[Math.floor((n-1)/2)]+sorted[Math.floor(n/2)])/2),
    p95:sorted[Math.ceil(.95*n)-1],worst:sorted.at(-1)};
}
async function replay(call) {
  await call('scene.new');
  const create=async(name,parent)=>(await call('scene.create',{type:'group',name,...parent&&{parent}})).hash;
  const p=await create('P'),a=await create('A',p),b=await create('B');
  const durations={},sizes={};
  async function time(name,args,key=name) {
    const start=performance.now();
    const result=await call(name,args);
    durations[key]=ms(performance.now()-start);
    sizes[key]={request:bytes([name,args]),reply:bytes(result)};
    return result;
  }
  await time('scene.update',{id:b,parent:p});
  const adopted=await time('scene.inspect',{},'inspect.adopted');
  assert.equal(adopted.objects.find(o=>o.hash===b).parent,p);
  const result=await time('scene.group',{ids:[a,b]});
  const grouped=await time('scene.inspect',{},'inspect.grouped');
  const wrap=grouped.objects.find(o=>![a,b,p].includes(o.hash));
  assert.equal(grouped.objects.length,4);
  assert.equal(wrap.parent,p);
  assert.deepEqual(grouped.selection.objects,[wrap.hash]);
  const names=new Map([[a,'A'],[b,'B'],[p,'P'],[wrap.hash,'Group']]);
  for(const id of [a,b]){
    const object=grouped.objects.find(o=>o.hash===id);
    assert.equal(object.parent,wrap.hash);
    assert.deepEqual(object.worldMatrix,adopted.objects.find(o=>o.hash===id).worldMatrix);
  }
  const order=s=>s.objects.map(o=>names.get(o.hash));
  const inputs=(s,h)=>s.objects.find(o=>o.hash===h).sources.map(id=>names.get(id));
  const fixture={direct:inputs(adopted,p),nested:inputs(grouped,wrap.hash),
    helpers:grouped.objects.every(o=>o.bounds?.center?.length===3),
    before:order(adopted),after:order(grouped),returnedHash:result?.hash===wrap.hash,
    camera:digest(JSON.stringify(adopted.view.camera))};
  return {durations,sizes,fixture};
}
async function measure(build,backend,counters) {
  const host=await (backend==='web'?webHost:desktopHost)(build.dir);
  try {
    assert.equal((await host.call('diagnostics.frame')).coreSourceId,build.coreSourceId);
    const {fixture,durations:coldMs}=await replay(host.call);
    if(build.label==='current'){
      assert.deepEqual(fixture.before,['B','A','P']);
      assert.deepEqual(fixture.after,['Group','B','A','P']);
      assert.ok(fixture.returnedHash && fixture.helpers);
      assert.deepEqual(fixture.direct,['B','A']);
      assert.deepEqual(fixture.nested,['B','A']);
    }
    for(let i=0;i<warmup;i++)await replay(host.call);
    const ids=await host.pids(),before=await counters.read(ids);
    const raw=Object.fromEntries(Object.keys(coldMs).map(k=>[k,[]])),sizes=[];
    for(let i=0;i<samples;i++){
      const sample=await replay(host.call);
      assert.deepEqual(sample.fixture,fixture);
      sizes.push(sample.sizes);
      for(const name in raw)raw[name].push(sample.durations[name]);
    }
    const after=await counters.read(ids);
    assert.deepEqual(await host.pids(),ids,'Process set changed during measurement');
    const cpuCycles=after.cpuCycles-before.cpuCycles;
    assert.ok(Number.isSafeInteger(cpuCycles) && cpuCycles>0);
    const block={cpuCycles,cpuMs:ms(after.cpuMs-before.cpuMs),gpuEngineMs:ms(after.gpuEngineMs-before.gpuEngineMs),before,after};
    const summary=Object.fromEntries(Object.entries(raw).map(([name,r])=>[name,stats(r)]));
    console.log(build.label,backend,'group median',summary['scene.group'].median,'ms');
    return {build:build.label,backend,adapter:host.adapter,launchMs:ms(host.startup),fixture,coldMs,raw,summary,sizes,block};
  }finally{await host.close();}
}
const machine={cpu:cpus()[0].model,threads:cpus().length,ram:totalmem(),windows:release(),node:process.version,gpu:driver()};
const source=digest(readFileSync(new URL(import.meta.url),'utf8').replaceAll('\r\n','\n'));
await withBuilds(async builds=>{
  const counters=counterReader(),runs=[],review=[];
  try {
    for(const build of [...builds,...builds.toReversed()])for(const backend of ['web','desktop'])
      runs.push(await measure(build,backend,counters));
    for(const backend of ['web','desktop']){
      const side=runs.filter(r=>r.backend===backend);
      for(const r of side){
        assert.deepEqual(r.adapter,side[0].adapter);
        assert.equal(r.fixture.camera,side[0].fixture.camera);
        assert.deepEqual(r.fixture,side.find(s=>s.build===r.build).fixture);
      }
      for(const name of Object.keys(side[0].raw))for(const metric of ['median','p95','worst']){
        const values=build=>side.filter(s=>s.build===build).map(s=>s.summary[name][metric]);
        const old=values('accepted'),next=values('current');
        assert.equal(next.length,2);
        if(old.length && Math.min(...next)>Math.max(...old))
          review.push({backend,name,metric,previousHigh:Math.max(...old),currentLow:Math.min(...next)});
      }
    }
    const report={machine,source,warmup,samples,builds:builds.map(({dir,...b})=>b),runs,review};
    writeFileSync(join(output,'document-timings.json'),JSON.stringify(report,null,2)+'\n');
    console.log('PASS ordered reparent and group replay, timing signals for review',review.length);
  }finally{counters.close();}
});

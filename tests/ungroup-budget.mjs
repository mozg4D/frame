// Compare two matched releases measured with the same test code and hardware.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {isMainModule} from './test-policy.mjs';

function series(report) {
  const groups=new Map();
  for (const run of report.runs.filter(run=>run.build==='current')) {
    for (const [scenario,block] of Object.entries(run.blocks)) {
      for (const [op,samples] of Object.entries(block.raw)) {
        const name=[run.backend,scenario,op].join('.');
        if (!groups.has(name)) groups.set(name,[]);
        groups.get(name).push({adapter:run.adapter,fixture:block.fixture,samples});
      }
    }
  }
  return groups;
}

function latency(samples) {
  const s=[...samples].sort((a,b)=>a-b), n=s.length;
  assert.ok(n && s.every(x=>Number.isFinite(x) && x>=0));
  return {median:(s[Math.floor((n-1)/2)]+s[Math.floor(n/2)])/2,
    p95:s[Math.ceil(n*.95)-1],worst:s.at(-1)};
}

export function compare(baseline,run) {
  assert.deepEqual(run.machine,baseline.machine,'Hardware, OS, driver or Node changed');
  assert.deepEqual(run.sources,baseline.sources,'Review changed fixtures or test harness first');
  assert.equal(run.warmup,baseline.warmup);
  assert.equal(run.samples,baseline.samples);
  const before=series(baseline),after=series(run);
  assert.ok(before.size>0);
  assert.deepEqual([...after.keys()].sort(),[...before.keys()].sort(),'Missing or unexpected operations');
  const review=[];
  for (const [name,prior] of before) {
    const current=after.get(name);
    assert.equal(prior.length,2);
    assert.equal(current.length,prior.length);
    for (const [i,s] of current.entries()) {
      assert.deepEqual(s.adapter,prior[i].adapter);
      assert.deepEqual(s.fixture,prior[i].fixture,name+' replay differs');
      assert.equal(s.samples.length,prior[i].samples.length);
    }
    // Flag a sustained shift beyond both reference launches. The observed
    // range is a review signal with only two independent launches.
    const old=prior.map(s=>latency(s.samples)), next=current.map(s=>latency(s.samples));
    for (const metric of ['median','p95','worst']) {
      const ceiling=Math.max(...old.map(x=>x[metric]));
      const floor=Math.min(...next.map(x=>x[metric]));
      if (floor>ceiling) review.push({name,metric,previousHigh:ceiling,currentLow:floor});
    }
  }
  return {operations:before.size,review};
}

if (isMainModule(import.meta.url)) {
  const json=path=>JSON.parse(readFileSync(new URL(path,import.meta.url),'utf8'));
  if (process.argv.includes('--self-test')) {
    const baseline={machine:{gpu:'same'},sources:{'native-test-harness.mjs':'tested'},samples:3,warmup:1,
      runs:['desktop','web','web','desktop'].map(backend=>({build:'current',backend,adapter:{backend},
        blocks:{expanded:{fixture:{camera:'startup',order:['B','A'],state:'ok'},raw:{explicit:[1,3,2]}}}}))};
    const control=structuredClone(baseline);
    const blocks=control.runs.filter(r=>r.build==='current' && r.backend==='web').map(r=>r.blocks.expanded);
    assert.deepEqual(compare(baseline,control).review,[]);
    const changed=structuredClone(control);
    changed.sources['native-test-harness.mjs']='unreviewed';
    assert.throws(()=>compare(baseline,changed),/test harness/);
    const wrongCamera=structuredClone(baseline);
    wrongCamera.runs[0].blocks.expanded.fixture.camera='corrupt';
    assert.throws(()=>compare(baseline,wrongCamera),/replay differs/);
    const ordered=structuredClone(baseline);
    ordered.runs[0].blocks.expanded.fixture.order=['A','B'];
    assert.throws(()=>compare(baseline,ordered),/replay differs/);
    const missing=structuredClone(baseline);
    missing.runs.pop();
    assert.throws(()=>compare(baseline,missing));
    blocks[0].raw.explicit.fill(1000);
    assert.deepEqual(compare(baseline,control).review,[]);
    blocks[1].raw.explicit.fill(1000);
    assert.deepEqual(compare(baseline,control).review.map(r=>r.metric),['median','p95','worst']);
    blocks[0].fixture.state='corrupt';
    assert.throws(()=>compare(baseline,control),/replay differs/);
    control.machine.gpu='different';
    assert.throws(()=>compare(baseline,control),/Hardware/);
    console.log('PASS timing, state and hardware controls');
    process.exit(0);
  }
  const report=json('./results/unified-core/ungroup-baseline.json');
  const accepted=report.runs.filter(run=>run.build==='accepted');
  const path=process.argv.find(arg=>arg.startsWith('--reference='))?.slice('--reference='.length);
  assert.ok(path || accepted.length,'Measure with FRAME_BASELINE_DIR or supply --reference=<report.json>');
  const baseline=path?JSON.parse(readFileSync(path,'utf8')):
    {...report,runs:accepted.map(r=>({...r,build:'current'}))};
  const result=compare(baseline,report);
  console.log(JSON.stringify(result,null,2));
  if(result.review.length)process.exitCode=1;
}

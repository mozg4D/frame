// Compare the current pair with the reviewed, uninstrumented U2.2e sample.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {isMainModule} from './test-policy.mjs';

const reviewedHostSource='2bca773f2e497c78ee0f778c566bc8781d6eae298ca41d69965557260c9a7494';

const reviewedReplaySource='fdf48620dd33947f7a69643fba12f99791bf05ba758c96a17ff0913fe2c6ea43';
const formerDesktopCamera='f706c9ec1ca6b1308f4293abf2970df8cfd8a19f446771541cfbd43fa2932813';
const sharedPerspective='ed3733e717ffb66f8c668c94e3fd57fadb01e37ffaa119a5e3b1397790d17379';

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
  const sources={...baseline.sources};
  // U2.3g pins the old and new default camera independently of the operation
  // results. The replay inputs, measurement loops and counters are unchanged.
  const hosts='ungroup-baseline-hosts.mjs';
  const replay='ungroup-baseline.mjs';
  const sharedView=run.sources[replay]===reviewedReplaySource && run.sources[hosts]===reviewedHostSource;
  if (sharedView && sources[replay]==='7020c884cc4cf8baef88eced5c1fbf34ef3bef894deb3abd6d2e41c78d578ff6')
    sources[replay]=reviewedReplaySource;
  if (sources[hosts]==='50d6537c28db07b835ca07783251824727d7ec19fbc6c51059434e271f00404b' &&
      run.sources[hosts]===reviewedHostSource)
    sources[hosts]=run.sources[hosts];
  assert.deepEqual(run.sources,sources,'Review changed fixtures or test harness first');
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
      const expected={...prior[i].fixture};
      if (sharedView && name.startsWith('desktop.') && expected.camera===formerDesktopCamera)
        expected.camera=sharedPerspective;
      assert.deepEqual(s.fixture,expected,name+' replay differs');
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
  const baseline=json('../native/evidence/U2.2e.json').measurements[0].report;
  if (process.argv.includes('--self-test')) {
    const control=structuredClone(baseline);
    const blocks=control.runs.filter(r=>r.build==='current' && r.backend==='web').map(r=>r.blocks.expanded);
    assert.deepEqual(compare(baseline,control).review,[]);
    const changed=structuredClone(control);
    changed.sources['native-test-harness.mjs']='unreviewed';
    assert.throws(()=>compare(baseline,changed),/test harness/);
    const ordered=structuredClone(baseline);
    ordered.sources['ungroup-baseline-hosts.mjs']=reviewedHostSource;
    assert.deepEqual(compare(baseline,ordered).review,[]);
    const corrected=structuredClone(ordered);
    corrected.sources['ungroup-baseline.mjs']=reviewedReplaySource;
    assert.throws(()=>compare(baseline,corrected),/replay differs/);
    for(const r of corrected.runs.filter(r=>r.backend==='desktop'&&r.build==='current'))
      for(const b of Object.values(r.blocks))b.fixture.camera=sharedPerspective;
    assert.deepEqual(compare(baseline,corrected).review,[]);
    corrected.runs.find(r=>r.build==='current'&&r.backend==='desktop').blocks.common.fixture.camera='corrupt';
    assert.throws(()=>compare(baseline,corrected),/replay differs/);
    ordered.runs.find(r=>r.build==='current'&&r.backend==='desktop').blocks.expanded.fixture.order=['A','B'];
    assert.throws(()=>compare(baseline,ordered),/replay differs/);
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
  const result=compare(baseline,report);
  const accepted=report.runs.filter(run=>run.build==='accepted');
  const paired=accepted.length ? compare({...report,runs:accepted.map(r=>({...r,build:'current'}))},report) : null;
  console.log(JSON.stringify({historical:result,paired},null,2));
  if (result.review.length || paired?.review.length) process.exitCode=1;
}

// Compare the current pair with the reviewed, uninstrumented U1.4 sample.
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
  const sources={...baseline.sources};
  // U2.1 reads the typed success payload and error code from the pipe.
  // Pin this exact decoder change. Fixture, transport, timing and counters
  // stay byte-identical. Re-run the accepted pair with the new decoder too.
  const decoder='native-test-harness.mjs';
  if (sources[decoder]==='1045dd08a54557690debe422d6551071186d1e863e2609ea456d7a6933b1fb7a' &&
      run.sources[decoder]==='c188544c1d4c654025be1b5cb79a008a483ab09066a101fb4d82c66f16c2f937')
    sources[decoder]=run.sources[decoder];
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
  const baseline=json('../native/evidence/U1.4.json').measurement;
  if (process.argv.includes('--self-test')) {
    const control=structuredClone(baseline);
    const blocks=control.runs.filter(r=>r.build==='current' && r.backend==='web').map(r=>r.blocks.expanded);
    assert.deepEqual(compare(baseline,control).review,[]);
    const changed=structuredClone(control);
    changed.sources['native-test-harness.mjs']='unreviewed';
    assert.throws(()=>compare(baseline,changed),/test harness/);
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

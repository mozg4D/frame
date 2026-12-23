// Compare the current pair with the reviewed, uninstrumented U2.1 sample.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {isMainModule} from './test-policy.mjs';

const orderedHarness='7020c884cc4cf8baef88eced5c1fbf34ef3bef894deb3abd6d2e41c78d578ff6';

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
  // Pin the archived pair change and the additional ordered state digest.
  // The measured requests, timing loop and machine counters stay unchanged.
  const harness='ungroup-baseline.mjs';
  if (sources[harness]==='b7c40ce6b520510f8ecf694ff07ae5aef20e01062dbe8449aacba30ccde7a3d1' &&
      run.sources[harness]===orderedHarness)
    sources[harness]=run.sources[harness];
  const hosts='ungroup-baseline-hosts.mjs';
  if (sources[hosts]==='44e6d8613f984abd00ad7f9d5cbdcd025a342f525f303dba68605d47ac8af1c3' &&
      run.sources[hosts]==='0dcfe9e95fbfea5bf0a4d0a868d85a548e41e9ec624382380c0e0c5fe094017f')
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
      if (run.sources[harness]===orderedHarness) {
        const key=name.replace(/^desktop\./,'web.');
        const web=after.get(key)[i].fixture,ref=before.get(key)[i].fixture;
        assert.equal(web.state,ref.state,'Reference web replay differs');
        assert.match(web.document,/^[a-f0-9]{64}$/);
        // U2.1 desktop returned rows in a different order. Require the
        // complete browser sequence, including Undo, Redo and rollback,
        // while retaining each host's camera, byte counts and effects.
        expected.document=web.document;
        if (name.startsWith('desktop.'))
          Object.assign(expected,{state:web.document,order:ref.order,selected:ref.selected});
      }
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
  const baseline=json('../native/evidence/U2.1.json').measurements[0].report;
  if (process.argv.includes('--self-test')) {
    const control=structuredClone(baseline);
    const blocks=control.runs.filter(r=>r.build==='current' && r.backend==='web').map(r=>r.blocks.expanded);
    assert.deepEqual(compare(baseline,control).review,[]);
    const changed=structuredClone(control);
    changed.sources['native-test-harness.mjs']='unreviewed';
    assert.throws(()=>compare(baseline,changed),/test harness/);
    const ordered=structuredClone(baseline);
    ordered.sources['ungroup-baseline.mjs']=orderedHarness;
    for(const r of ordered.runs.filter(r=>r.build==='current')) {
      for(const [name,block] of Object.entries(r.blocks)) {
        const web=ordered.runs.find(v=>v.build==='current'&&v.backend==='web').blocks[name].fixture;
        block.fixture.document=web.state;
        if(r.backend==='desktop')Object.assign(block.fixture,{state:web.state,order:web.order,selected:web.selected});
      }
    }
    assert.deepEqual(compare(baseline,ordered).review,[]);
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

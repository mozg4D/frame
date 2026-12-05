import test from 'node:test';
import assert from 'node:assert/strict';
import {parseNativeSuiteCatalog, verifyNativeBuildReceipt} from './native-test-environment.mjs';
import {mkdtemp, mkdir, writeFile, rm} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {createHash} from 'node:crypto';

test('Empty, truncated and duplicate suite catalogs cannot silently omit native tests', () => {
  for (const listing of ['', 'CoreMath\tcpu\tavailable', 'CoreMath\tcpu\tavailable\nCoreMath\tcpu\tavailable', 'CoreMath\tunknown\tavailable']) {
    assert.throws(() => parseNativeSuiteCatalog(listing, ['CoreMath', 'SurfaceCoverage']));
  }
  const rows = parseNativeSuiteCatalog('CoreMath\tcpu\tavailable\nSurfaceCoverage\tmixed\tavailable\nDx12Hardware500k\thardware\tunavailable', ['CoreMath','SurfaceCoverage']);
  assert.equal(rows.length, 3); assert.equal(rows[2].availability, 'unavailable');
});

test('Build provenance rejects changed sources and swapped executables', async () => {
  const root = await mkdtemp(join(tmpdir(), 'frame-build-receipt-test-'));
  try {
    const sources = ['native/CMakeLists.txt', 'native/tests/CMakeLists.txt', 'native/tests/build_cpu.py', 'native/src/core/test.cpp', 'native/third_party/meshoptimizer/test.cpp', 'native/tests/check_runner.py', 'native/third_party/meshoptimizer/tools/build.py'];
    const hashes = {};
    const hash = value => createHash('sha256').update(value).digest('hex');
    for (const path of sources) {await mkdir(join(root, path, '..'), {recursive: true}); await writeFile(join(root, path), path); hashes[path] = hash(path);}
    const executable = join(root, 'test-executable'), receiptPath = join(root, 'receipt.json');
    await writeFile(executable, 'receipt-only fixture; never executed');
    const receipt = {status: 'PASS', kind: 'native-cpu-build', configuration: {cleanBuild: true}, sources: hashes,
      binaries: {frame_core_tests: {path: executable, sha256: hash('receipt-only fixture; never executed')}}};
    await writeFile(receiptPath, JSON.stringify(receipt));
    const inspect = () => verifyNativeBuildReceipt({root, receiptPath, binaries: {frame_core_tests: executable}});
    assert.equal((await inspect()).pass, true);
    await writeFile(join(root, sources[3]), 'changed source');
    assert.match((await inspect()).error, /Changed or unbound source/);
    await writeFile(join(root, sources[3]), sources[3]);
    await writeFile(executable, 'different executable');
    assert.match((await inspect()).error, /Executable does not match/);
    await rm(receiptPath);
    assert.equal((await inspect()).status, 'blocked');
  } finally {await rm(root, {recursive: true, force: true});}
});

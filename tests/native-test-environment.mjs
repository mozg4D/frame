import {readFile, readdir} from 'node:fs/promises';
import {resolve, join, relative, sep} from 'node:path';
import {createHash} from 'node:crypto';

const digest = bytes => createHash('sha256').update(bytes).digest('hex');

export function parseNativeSuiteCatalog(listing, expectedCPU) {
  if (!expectedCPU.length || !listing.trim()) throw Error('The native suite catalog must not be empty');
  const rows = listing.trim().split(/\r?\n/).map(line => {
    const [name, kind, availability, extra] = line.split('\t');
    if (!/^[A-Za-z][A-Za-z0-9]+$/.test(name) || !['cpu','mixed','hardware'].includes(kind)
      || !['available','unavailable'].includes(availability) || extra !== undefined) throw Error('Malformed native suite entry: ' + line);
    return {name, kind, availability};
  });
  if (new Set(rows.map(row => row.name)).size !== rows.length) throw Error('Duplicate native suite catalog entry');
  for (const name of expectedCPU) {
    const row = rows.find(row => row.name === name);
    if (!row || row.kind === 'hardware' || row.availability !== 'available') throw Error('Expected CPU suite is unavailable: ' + name);
  }
  return rows;
}

export async function nativeBuildSources(root) {
  const paths = new Set(['native/CMakeLists.txt', 'native/tests/CMakeLists.txt', 'native/tests/build_cpu.py']);
  async function walk(directory) {
    for (const entry of await readdir(directory, {withFileTypes: true})) {
      if (entry.name === '.git') continue;
      const path = join(directory, entry.name);
      if (entry.isDirectory()) await walk(path);
      else if (entry.isFile() && (/\.(?:cpp|hpp|h|c|cmake|py)$/.test(entry.name) || entry.name === 'CMakeLists.txt')) paths.add(relative(root, path).split(sep).join('/'));
    }
  }
  for (const directory of ['native/src', 'native/tests', 'native/third_party/meshoptimizer']) await walk(join(root, directory));
  return [...paths].sort();
}

export async function verifyNativeBuildReceipt({root, receiptPath, binaries}) {
  let bytes;
  try {bytes = await readFile(receiptPath);} catch (error) {
    if (error.code !== 'ENOENT') throw error;
    return {pass: false, status: 'blocked', error: 'A source-bound native build receipt is required; run python3 native/tests/build_cpu.py', receipt: receiptPath};
  }
  const receipt = JSON.parse(bytes);
  const problems = [];
  if (receipt.status !== 'PASS' || receipt.kind !== 'native-cpu-build' || !receipt.configuration?.cleanBuild) problems.push('Receipt does not describe a completed clean CPU build');
  const expectedSources = await nativeBuildSources(root);
  for (const path of expectedSources) {
    if (receipt.sources?.[path] !== digest(await readFile(join(root, path)))) problems.push('Changed or unbound source: ' + path);
  }
  for (const path of Object.keys(receipt.sources || {})) if (!expectedSources.includes(path)) problems.push('Removed or unexpected build input: ' + path);
  const verifiedBinaries = {};
  for (const [name, path] of Object.entries(binaries)) {
    const sha256 = digest(await readFile(path));
    verifiedBinaries[name] = {path, sha256};
    if (receipt.binaries?.[name]?.sha256 !== sha256 || resolve(receipt.binaries?.[name]?.path || '') !== resolve(path)) problems.push('Executable does not match the clean build receipt: ' + name);
  }
  return {pass: !problems.length, status: problems.length ? 'failed' : 'passed',
    ...(problems.length ? {error: problems.join('; ')} : {}), receipt: receiptPath, receiptSHA256: digest(bytes),
    sourceFiles: expectedSources.length, binaries: verifiedBinaries, configuration: receipt.configuration,
    qualification: 'Current sources and executable bytes match a completed clean build; test results are separate'};
}

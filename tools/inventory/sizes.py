"""Compare Git blobs from two release revisions. Use the inventory venv from the repo root.

python tools/inventory/sizes.py 4be5fe92 1cdcd5bf [--brotli]
All size triples are [before, after, delta] in bytes. Exported function bodies
exclude callees and may alias. Source bytes do not measure linked contribution.
Identical artifact blobs can indicate a source-only revision. No build or freshness check.
"""
import argparse
import base64
import gzip
import re
import json
import subprocess
import sys
from typing import NamedTuple

from links import pe_layout, wasm_layout


HOSTED = ['index.html', 'frame-sw.js', 'wasm/frame-core.wasm']
ARTIFACTS = HOSTED + ['Frame.exe', 'Frame.html']
SECTION = ['custom', 'type', 'import', 'function', 'table', 'memory', 'global', 'export',
           'start', 'element', 'code', 'data', 'dataCount', 'tag']
COMPRESS = """
const z = require('node:zlib'), bytes = require('node:fs').readFileSync(0);
const sizes = {gzip9: z.gzipSync(bytes, {level: 9}).length};
if (process.argv[1] === 'br') sizes.br11 = z.brotliCompressSync(bytes, {
    params: {[z.constants.BROTLI_PARAM_QUALITY]: 11}
}).length;
console.log(JSON.stringify(sizes));
"""


class Measurement(NamedTuple):
    commit: str
    counts: dict
    sizes: dict
    source: dict
    api: dict
    blobs: dict


def git(*args):
    return subprocess.check_output(['git', *args])


def measure(ref, brotli):
    commit = git('rev-parse', '--verify', '--end-of-options', ref + '^{commit}').decode().strip()
    tree = git('ls-tree', '-r', '-l', commit, '--', *ARTIFACTS, 'native/src', 'native/wasm')
    blobs = {}
    source = {}
    for line in tree.decode().splitlines():
        _, kind, blob, length, name = line.split(None, 4)
        if kind != 'blob':
            continue
        if name in ARTIFACTS:
            blobs[name] = blob
        elif name.endswith(('.cpp', '.hpp', '.h')) and '/tests/' not in name:
            source[name] = int(length)
    required = {'index.html', 'frame-sw.js'}
    if missing := required - blobs.keys():
        raise ValueError(f'Missing release files at {commit}: {sorted(missing)}')
    sizes = {}
    for name in ARTIFACTS:
        if name not in blobs:
            continue
        print(commit[:12], name, file=sys.stderr, flush=True)
        data = git('cat-file', 'blob', blobs[name])
        mode = 'br' if brotli and name in HOSTED else 'gz'
        packed = json.loads(subprocess.check_output(['node', '-e', COMPRESS, mode], input=data))
        sizes[name] = len(data)
        for codec, count in packed.items():
            sizes[name + '.' + codec] = count
        if name == 'index.html' and 'wasm/frame-core.wasm' not in blobs:
            payload = re.search(rb'<script id="frame-core" type="text/plain">([^<]+)</script>', data)
            wasm = wasm_layout(gzip.decompress(base64.b64decode(payload[1])))
            for key, length in wasm['sections'].items():
                sizes['WASM ' + (SECTION[key] if key < len(SECTION) else str(key))] = length
        if name == 'Frame.exe':
            _, sections, end = pe_layout(data)
            if end > len(data):
                raise ValueError(f'Truncated PE at {commit}')
            sizes.update({'PE ' + key.decode(): length for key, (_, length) in sections.items()})
            sizes['PE overlay'] = len(data) - end
        elif name.endswith('.wasm'):
            wasm = wasm_layout(data)
            for key, length in wasm['sections'].items():
                sizes['WASM ' + (SECTION[key] if key < len(SECTION) else str(key))] = length
    api = {name: wasm['bodies'].get(index, 0) for name, index in wasm['exports'].items()
           if name.startswith('frame_wasm_')}
    counts = dict(exports=wasm['exportCount'], functionExports=len(wasm['exports']),
                  frameExports=len(api), functions=wasm['functions'])
    return Measurement(commit, counts, sizes, source, api, blobs)


def changes(a, b):
    for key in sorted(a.keys() | b.keys()):
        yield key, [a.get(key), b.get(key), b.get(key, 0) - a.get(key, 0)]


def compare(before, after, brotli=False):
    left, right = [measure(ref, brotli) for ref in (before, after)]
    bodies = [(k, v) for k, v in changes(left.api, right.api) if v[2]]
    return dict(before=left.commit, after=right.commit,
                node=subprocess.check_output(['node', '-v'], text=True).strip(),
                columns=['before', 'after', 'delta'], counts=dict(changes(left.counts, right.counts)),
                identicalBlobs=[k for k, v in left.blobs.items() if right.blobs.get(k) == v],
                bytes=dict(changes(left.sizes, right.sizes)),
                cppSourceBytes={k: v for k, v in changes(left.source, right.source) if v[2]},
                addedExports=sorted(right.api.keys() - left.api.keys()),
                removedExports=sorted(left.api.keys() - right.api.keys()),
                largestDirectExportChanges=sorted(bodies, key=lambda pair: -abs(pair[1][2]))[:12])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('before')
    parser.add_argument('after')
    parser.add_argument('--brotli', action='store_true', help='Include quality 11 for hosted files')
    print(json.dumps(compare(**vars(parser.parse_args())), indent=2))

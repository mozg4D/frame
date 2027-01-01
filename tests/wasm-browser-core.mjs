import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {extractBetween, extractFunction} from './source-extract.mjs';
import {createActualBrowserFrameWasmBridge} from '../native/wasm/frame_wasm_loader.mjs';
export {createActualBrowserFrameWasmBridge};

let cachedBridge;

export function loadActualBrowserFrameWasmBridge() {
    return cachedBridge ??= createActualBrowserFrameWasmBridge();
}

export async function loadActualBrowserFrameWasmCore() {
    return (await loadActualBrowserFrameWasmBridge()).core;
}

// The editor retains the plan during asynchronous host readback.
export function measureParts(measure, options, parts, projectReadback = false) {
    const plan = measure.plan(options);
    assert.equal(plan.status, 0, plan.error);
    try { return measure(plan, parts, projectReadback); }
    finally { plan.close(); }
}

export function loadSplineCodec(html, frameWasm) {
    const defaults = frameWasm.creationCatalog().byKey.get('spline').defaults;
    const source = extractBetween(html,'function frameCellLoops(','// The cubic kernel');
    return Function('globalThis', 'defaults', 'definitions', source + ';return createFrameSplineCodec(["spline"]);')(
        {frameWasm}, () => ({...defaults}), {spline:['Spline', '', defaults]});
}

// Keep unrelated document fixtures in separate instances of one compiled binary.
export async function freshBrowserCore() {
    const module = (await loadActualBrowserFrameWasmCore()).compiledModule();
    return instantiateBrowserFrameWasmCore(undefined, module);
}

// Instantiate an explicit HTML + WASM pair without replacing the cached editor.
export async function instantiateBrowserFrameWasmCore(html, bytes) {
    return (await createActualBrowserFrameWasmBridge(WebAssembly, html, bytes)).core;
}


// Exercise URI resolution, single-use preparation and image transfer through
// the shipped worker. The fixture supplies the file bytes requested by URI.
let fileWorker;
export function decodeWorkerGltf(core, bytes, resources, options) {
    return decodeWorkerFile(core, 'gltf', bytes, resources, options);
}

export async function decodeWorkerFile(core, kind, bytes, resources, options) {
    fileWorker ??= readFile(new URL('../index.html', import.meta.url), 'utf8')
        .then(html => extractFunction(html, 'parseFileWorker'));
    const self = {};
    let result;
    const send = data => {
        if (!data.uris) { result = data; return; }
        const entries = data.uris.map(uri => {
            if (typeof resources !== 'function') return resources?.find(r => r.uri === uri) ?? {uri,missing:true};
            const value = resources(uri);
            return value ? {uri, bytes:value} : {uri, missing:true};
        });
        self.onmessage({data:core.packGlte(entries).buffer});
    };
    const run = Function('self', 'postMessage', core.workerRuntimeSource('mesh') + ';return (' + await fileWorker + ');')(self, send);
    await run({data:{module:core.compiledModule(),kind,buffer:new Uint8Array(bytes).buffer,extra:options}});
    if (result.error) throw Error(result.error);
    return core.unpackFile(kind,result);
}

export function validatedBooleanVolume(mesh, {empty = false} = {}) {
  assert.equal(mesh.positions.length % 3, 0);
  assert.equal(mesh.indices.length % 3, 0);
  assert(mesh.positions.every(Number.isFinite), 'All output coordinates are finite');
  assert(mesh.indices.every(i => i < mesh.positions.length / 3), 'Every index addresses an output vertex');
  if (!empty) assert(mesh.indices.length > 0, 'Expected a nonempty surface');
  // Independent oriented-tetrahedra volume.
  let volume6 = 0;
  for (let t = 0; t < mesh.indices.length; t += 3) {
    const [ia, ib, ic] = Array.from(mesh.indices.slice(t, t + 3), i => i * 3);
    const p = mesh.positions;
    volume6 += p[ia] * (p[ib+1]*p[ic+2] - p[ib+2]*p[ic+1])
      + p[ia+1] * (p[ib+2]*p[ic] - p[ib]*p[ic+2])
      + p[ia+2] * (p[ib]*p[ic+1] - p[ib+1]*p[ic]);
  }
  return volume6 / 6;
}

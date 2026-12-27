import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {extractBetween} from './source-extract.mjs';

let cachedCorePromise = null;

export function loadActualBrowserFrameWasmCore() {
    return cachedCorePromise ??= createActualBrowserFrameWasmBridge().then(({core}) => core);
}

// Instantiate an explicit HTML + WASM pair without replacing the cached editor.
export async function instantiateBrowserFrameWasmCore(html, bytes) {
    return (await createActualBrowserFrameWasmBridge(WebAssembly, html, bytes)).core;
}

// A fresh runtime permits isolated allocator faults on the shipping adapters.
export async function createActualBrowserFrameWasmBridge(runtime = WebAssembly, html, bytes) {
    html ??= await readFile(new URL('../index.html', import.meta.url), 'utf8');
    bytes ??= await readFile(new URL('../wasm/frame-core.wasm', import.meta.url));
    const entry = 'const {FrameWasmCore,measureClearance}=(()=>{';
    const src = extractBetween(html, html.includes(entry) ? entry : 'const FrameWasmCore=(()=>{', '// A directional solid field');
    const start = new Function('WebAssembly','globalThis','FrameHash','fetch',src + '\nreturn {core:FrameWasmCore,measureClearance:typeof measureClearance === "function" ? measureClearance : undefined};');
    const codec = extractBetween(html, 'function createFrameHashCodec(){', 'const FrameHash=createFrameHashCodec();');
    const frameHash = new Function(codec + '\nreturn createFrameHashCodec();')();
    const bridge = start(runtime, {}, frameHash, async () => new Response(bytes, {
        headers: {'Content-Type': 'application/wasm'}
    }));
    assert.equal(await bridge.core.ready, true, 'Actual FrameWasmCore failed to initialize');
    return bridge;
}

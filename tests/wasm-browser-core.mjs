import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {extractBetween} from './source-extract.mjs';

let cachedCorePromise = null;

export function loadActualBrowserFrameWasmCore() {
    return cachedCorePromise ??= createActualBrowserFrameWasmCore();
}

// Instantiate an explicit HTML + WASM pair without replacing the cached editor.
export async function instantiateBrowserFrameWasmCore(html, bytes) {
    return createActualBrowserFrameWasmCore(WebAssembly, html, bytes);
}

// A fresh runtime permits isolated allocator faults on the shipping adapters.
export async function createActualBrowserFrameWasmCore(runtime = WebAssembly, html, bytes) {
    html ??= await readFile(new URL('../index.html', import.meta.url), 'utf8');
    bytes ??= await readFile(new URL('../wasm/frame-core.wasm', import.meta.url));
    const src = extractBetween(html, 'const FrameWasmCore=(()=>{', '// A directional solid field');
    const start = new Function('WebAssembly','globalThis','FrameHash','fetch',src + '\nreturn FrameWasmCore;');
    const codec = extractBetween(html, 'function createFrameHashCodec(){', 'const FrameHash=createFrameHashCodec();');
    const frameHash = new Function(codec + '\nreturn createFrameHashCodec();')();
    const core = start(runtime, {}, frameHash, async () => new Response(bytes, {
        headers: {'Content-Type': 'application/wasm'}
    }));
    assert.equal(await core.ready, true, 'Actual FrameWasmCore failed to initialize');
    return core;
}

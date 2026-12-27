import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {extractBetween} from './source-extract.mjs';

let cachedCorePromise = null;

// Instantiate a specific HTML + WASM pair without changing the cached editor.
export async function instantiateBrowserFrameWasmCore(html, bytes) {
    const src = extractBetween(html, 'const FrameWasmCore=(()=>{', '// A directional solid field');
    const start = new Function('globalThis','FrameHash','fetch',src + '\nreturn FrameWasmCore;');
    const codec = extractBetween(html, 'function createFrameHashCodec(){', 'const FrameHash=createFrameHashCodec();');
    const frameHash = new Function(codec + '\nreturn createFrameHashCodec();')();
    const core = start({}, frameHash, async () => new Response(bytes, {
        headers: {'Content-Type': 'application/wasm'}
    }));
    assert.equal(await core.ready, true, 'Actual FrameWasmCore failed to initialize');
    return core;
}

export function loadActualBrowserFrameWasmCore() {
    if (!cachedCorePromise) {
        cachedCorePromise = (async () => {
            const html = await readFile(new URL('../index.html', import.meta.url), 'utf8');
            const bytes = await readFile(new URL('../wasm/frame-core.wasm', import.meta.url));
            return instantiateBrowserFrameWasmCore(html, bytes);
        })();
    }
    return cachedCorePromise;
}

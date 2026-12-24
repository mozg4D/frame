import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {extractBetween} from './source-extract.mjs';

let cachedCorePromise = null;

// Instantiate the actual FrameWasmCore IIFE from index.html with an isolated global object
export function loadActualBrowserFrameWasmCore() {
    if (!cachedCorePromise) {
        cachedCorePromise = (async () => {
            const html = await readFile(new URL('../index.html', import.meta.url), 'utf8');
            const WASM_BYTES = await readFile(new URL('../wasm/frame-core.wasm', import.meta.url));
            const src = extractBetween(html, 'const FrameWasmCore=(()=>{', '// A directional solid field');
            const start = new Function('globalThis','FrameHash','fetch',src + '\nreturn FrameWasmCore;');
            const codec = extractBetween(html, 'function createFrameHashCodec(){', 'const FrameHash=createFrameHashCodec();');
            const frameHash = new Function(codec + '\nreturn createFrameHashCodec();')();
            const core = start({}, frameHash, async () => new Response(WASM_BYTES, {
                headers: {'Content-Type': 'application/wasm'}
            }));
            assert.equal(await core.ready, true, 'Actual FrameWasmCore failed to initialize');
            return core;
        })();
    }
    return cachedCorePromise;
}

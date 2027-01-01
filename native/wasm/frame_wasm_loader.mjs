// Node entry for the local build tools and CPU fixtures. Execute the shipped JS
// adapters verbatim, including the worker bindings. No second ABI implementation.
import {readFile} from 'node:fs/promises';
import {embeddedCore} from '../../tools/embedded-core.mjs';

export const WasmBooleanOp = Object.freeze({UNION:0, SUBTRACT:1, INTERSECT:2});

function section(source, start, end, from=0) {
  const i=source.indexOf(start,from), j=source.indexOf(end,i+start.length);
  if(i<0||j<0||source.indexOf('</script>',i)>=0&&source.indexOf('</script>',i)<j)
    throw Error('Missing Frame source section '+start);
  return source.slice(i,j);
}

let local;
const localSource=()=>local??=readFile(new URL('../../index.html',import.meta.url),'utf8');
export async function createActualBrowserFrameWasmBridge(runtime=WebAssembly, html, bytes) {
  html??=await localSource();
  const source=section(html,'const {FrameWasmCore,measureClearance}=(()=>{','// A directional solid field');
  const codec=section(html,'function createFrameHashCodec(){','const FrameHash=createFrameHashCodec();');
  const materials=section(html,'// generated material bindings','// end material bindings');
  const start=new Function('WebAssembly','globalThis','capture',materials+codec+
    '\nconst hash=createFrameHashCodec();\n'+
    'const FrameHash={...hash,attachWasm(ops){capture(ops);hash.attachWasm(ops);}};\n'+source+
    '\nreturn {core:FrameWasmCore,measureClearance};');
  const module=bytes instanceof WebAssembly.Module?bytes:runtime.compile(bytes??embeddedCore(html));
  let hash, instance;
  const wasm=Object.create(runtime);
  wasm.instantiate=async(...args)=>instance=await runtime.instantiate(...args);
  const bridge=start(wasm,{frameStartupModule:module},ops=>{hash=ops;});
  if(!await bridge.core.ready)throw Error('Frame WASM initialization failed');
  return {...bridge,hash,exports:instance.exports};
}

function workerApi(html,mod) {
  const factory=section(html,'function createWorkerWasmRuntime(mod)','function createSplineEditorHelpers');
  const worker=section(html,'function requireWasm()','self.onmessage =',html.indexOf('<script id="frame-boolean-worker"'));
  const run=new Function('mod','postMessage',factory+'\nconst rt=createWorkerWasmRuntime(mod);\n'+worker+
    '\nreturn {handleRun,runPlanarBoolean,prepareOperandWasm};');
  return run(mod,()=>{});
}

export async function loadFrameWasm(bytes) {
  const html=await localSource();
  const {core,hash,exports:ex}=await createActualBrowserFrameWasmBridge(WebAssembly,html,bytes);
  const parts=items=>Array.isArray(items)?items:[items];
  let worker, unite;
  const boolean=()=>worker??=workerApi(html,core.compiledModule());
  return {
    ...core,...hash,exports:ex,memory:ex.memory,abiVersion:ex.frame_wasm_abi_version,
    uniteKernel(){
      const api=section(html,'api = {\n        memory: ex.memory, malloc: ex.frame_wasm_alloc',';\n      const value = prepare(data.parts',html.indexOf('<script id="frame-unite-worker"'));
      return unite??=new Function('ex','let api;'+api+';return api;')(ex);
    },
    booleanPrepareOperand:data=>boolean().prepareOperandWasm(parts(data)),
    booleanPlanar:(...args)=>boolean().runPlanarBoolean(...args),
    async booleanRun(op, a, b, {prepreparedB}={}) {
      const parallelPreparation=prepreparedB?{side:'B',ready:prepreparedB}:null;
      return (await boolean().handleRun({op,partsA:parts(a),partsB:parts(b),parallelPreparation})).message;
    }
  };
}

import {readFile} from 'node:fs/promises';
import {extractBetween,extractFunction} from './source-extract.mjs';
import {loadFrameWasm} from '../native/wasm/frame_wasm_loader.mjs';

const html=await readFile(new URL('../index.html',import.meta.url),'utf8');
const wasmBytes=await readFile(new URL('../wasm/frame-core.wasm',import.meta.url));
export const fvWasm=await loadFrameWasm(wasmBytes);
if(!globalThis.frameWasm)globalThis.frameWasm=fvWasm;
else if(!globalThis.frameWasm.fvEncode)Object.assign(globalThis.frameWasm,{fvEncode:fvWasm.fvEncode,fvDecode:fvWasm.fvDecode,fvStrings:fvWasm.fvStrings});
export const codecSource=extractBetween(html,'function createFrameHashCodec(){','const FrameHash=createFrameHashCodec();');
export const H=Function(codecSource+'\nreturn createFrameHashCodec();')();
H.attachWasm(fvWasm);
export const FrameValue=H.values;
export const keySource=extractFunction(html,'frameValueKey')+'\n'+extractFunction(html,'frameSplineControlKey')+'\n'+extractFunction(html,'frameSplineSegmentKey')+'\n';

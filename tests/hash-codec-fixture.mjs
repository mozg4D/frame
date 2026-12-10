import {readFile} from 'node:fs/promises';
import {extractBetween,findCode} from './source-extract.mjs';

const html=await readFile(new URL('../index.html',import.meta.url),'utf8');
export const codecSource=extractBetween(html,'function createFrameHashCodec(){','const FrameHash=createFrameHashCodec();');
export const H=Function(codecSource+'\nreturn createFrameHashCodec();')();
export const FrameValue=H.values;
const afterCodec=findCode(html,'const FrameHash=createFrameHashCodec();').end;
export const keySource=extractBetween(html,'function frameValueKey(input){','// Derived normal images',afterCodec);

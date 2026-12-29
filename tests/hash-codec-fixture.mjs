import {readFile} from 'node:fs/promises';
import {extractBetween,extractFunction} from './source-extract.mjs';

const html=await readFile(new URL('../index.html',import.meta.url),'utf8');
export const codecSource=extractBetween(html,'function createFrameHashCodec(){','const FrameHash=createFrameHashCodec();');
export const H=Function(codecSource+'\nreturn createFrameHashCodec();')();
export const FrameValue=H.values;
export const keySource=extractFunction(html,'frameValueKey')+'\n'+extractFunction(html,'frameSplineControlKey')+'\n'+extractFunction(html,'frameSplineSegmentKey')+'\n';

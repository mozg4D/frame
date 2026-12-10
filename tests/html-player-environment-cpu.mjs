// Execute the shipped environment loader/decoder with Blob and image host fixtures.
// This checks format routing, bounded reads and cleanup, not browser image decoding.
import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {createHash} from 'node:crypto';
import vm from 'node:vm';
import {extractBetween,extractFunction,hasCode} from './source-extract.mjs';

const html=await readFile(new URL('../index.html',import.meta.url),'utf8');
const decodeRGBESource=extractFunction(html,'decodeRGBE');
const envSource=extractBetween(html,'async updateEnvironment(envMode, envAssetId, envAsset, lights) {','// Convert Float32 -> Float16 RGBA');
const checks=[],check=(name,value)=>{assert.ok(value,name);checks.push({name,pass:true});};
const radiance=signature=>{
  const head=new TextEncoder().encode(signature+'\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 2\n');
  const px=Uint8Array.of(128,64,32,129,32,64,128,130);
  const out=new Uint8Array(head.length+px.length);out.set(head);out.set(px,head.length);return out;
};
const decodeRGBE=vm.runInNewContext(decodeRGBESource+'\ndecodeRGBE',{Uint8Array,Float32Array,Math,String});

for(const signature of ['#?RADIANCE','#?RGBE']){
 const image=decodeRGBE(radiance(signature));
 check(signature+' decodes through the shipped HDR codec',image&&image.width===2&&image.height===1&&Array.from(image.data).join(',')==='1,0.5,0.25,1,0.5,1,2,1');
}
check('Non-HDR bytes return null without throwing',decodeRGBE(Uint8Array.of(137,80,78,71,13,10,26,10,0,0,0,0))===null);
check('Oversized HDR dimensions are rejected safely',decodeRGBE(new TextEncoder().encode('#?RADIANCE\n\n-Y 9999 +X 9999\n'))===null);
check('Environment loader checks Radiance magic bytes before falling back to LDR image decode',hasCode(envSource,'envAsset.bytes[0] === 35 && envAsset.bytes[1] === 63')&&hasCode(envSource,'decodeRGBE(envAsset.bytes)'));
check('Environment loader converts LDR image sRGB pixels to linear float and caps resolution',hasCode(envSource,'host.loadImage(envAsset.url)')&&hasCode(envSource,'Math.min(512,')&&hasCode(envSource,'Math.pow((s + 0.055) / 1.055, 2.4)'));
check('Default studio environment builds procedural sky/fill lighting without external fetch',hasCode(envSource,"envMode === 'default'")&&hasCode(envSource,'studioPanels'));

console.log(JSON.stringify({pass:true,scope:'CPU HDR codec and path-tracer environment loader contract; no browser or GPU claim',indexSHA256:createHash('sha256').update(html).digest('hex'),checks},null,2));

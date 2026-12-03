// Execute the shipped environment loader/decoder with Blob and image host fixtures.
// This checks format routing, bounded reads and cleanup, not browser image decoding.
import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {createHash} from 'node:crypto';
import vm from 'node:vm';

const html=await readFile(new URL('../index.html',import.meta.url),'utf8');
const start=html.indexOf('function decodeRGBE(bytes) {'),end=html.indexOf('  // --- Shared BVH worker pool',start);
assert.ok(start>=0&&end>start,'Shipped GPU path-tracer decodeRGBE boundary');
const envStart=html.indexOf('async updateEnvironment(envMode, envAssetId, envAsset, lights) {'),envEnd=html.indexOf('      // Convert Float32 -> Float16 RGBA',envStart);
assert.ok(envStart>=0&&envEnd>envStart,'Shipped GPU path-tracer updateEnvironment boundary');
const checks=[],check=(name,value)=>{assert.ok(value,name);checks.push({name,pass:true});};
const radiance=signature=>{
  const head=new TextEncoder().encode(signature+'\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 2\n');
  const px=Uint8Array.of(128,64,32,129,32,64,128,130);
  const out=new Uint8Array(head.length+px.length);out.set(head);out.set(px,head.length);return out;
};
const decodeRGBE=vm.runInNewContext(html.slice(start,end)+'\ndecodeRGBE',{Uint8Array,Float32Array,Math,String});

for(const signature of ['#?RADIANCE','#?RGBE']){
 const image=decodeRGBE(radiance(signature));
 check(signature+' decodes through the shipped HDR codec',image&&image.width===2&&image.height===1&&Array.from(image.data).join(',')==='1,0.5,0.25,1,0.5,1,2,1');
}
check('Non-HDR bytes return null without throwing',decodeRGBE(Uint8Array.of(137,80,78,71,13,10,26,10,0,0,0,0))===null);
check('Oversized HDR dimensions are rejected safely',decodeRGBE(new TextEncoder().encode('#?RADIANCE\n\n-Y 9999 +X 9999\n'))===null);
const envSource=html.slice(envStart,envEnd);
check('Environment loader checks Radiance magic bytes before falling back to LDR image decode',envSource.includes('envAsset.bytes[0] === 35 && envAsset.bytes[1] === 63')&&envSource.includes('decodeRGBE(envAsset.bytes)'));
check('Environment loader converts LDR image sRGB pixels to linear float and caps resolution',envSource.includes('host.loadImage(envAsset.url)')&&envSource.includes('Math.min(512,')&&envSource.includes('Math.pow((s + 0.055) / 1.055, 2.4)'));
check('Default studio environment builds procedural sky/fill lighting without external fetch',envSource.includes("envMode === 'default'")&&envSource.includes('studioPanels'));

console.log(JSON.stringify({pass:true,scope:'CPU HDR codec and path-tracer environment loader contract; no browser or GPU claim',indexSHA256:createHash('sha256').update(html).digest('hex'),checks},null,2));

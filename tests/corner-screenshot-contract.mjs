import assert from 'node:assert/strict';
import {fileURLToPath} from 'node:url';
import {resolve} from 'node:path';
import {representativeCorner,cornerScreenshotName,captureCornerEvidence} from './corner-screenshot-evidence.mjs';

export async function cornerScreenshotContractChecks(){
 const checks=[],check=async(name,fn)=>{await fn();checks.push({name,pass:true});};
 await check('Exactly the declared representative case is eligible, at actual DPR 1 and 2',async()=>{for(const dpr of [1,2]){const requests=[],page={evaluate:async()=>({dpr,backing:[1000*dpr,760*dpr],frameId:12})};for(const distance of [400,1000,2500])for(const yaw of [-.3,0,.3])for(const phase of [0,.5])for(const visibility of ['uncovered','covered'])await captureCornerEvidence(page,async info=>{requests.push(info);return {file:cornerScreenshotName(info),bytes:10,sha256:'mock'};},{distance,yaw,pitch:0,phase},visibility);assert.equal(requests.length,2);assert.deepEqual(requests.map(r=>r.visibility),['uncovered','covered']);assert.ok(requests.every(r=>r.dpr===dpr&&representativeCorner(r)));assert.equal(requests[0].backing[0],1000*dpr);}});
 await check('Evidence duration is explicit and measured independently of surrounding work',async()=>{let time=100;const r=await captureCornerEvidence({evaluate:async()=>({dpr:2})},async()=>{time+=73;return {file:'mock.png'};},{distance:1000,yaw:0,phase:0},'uncovered',()=>time);assert.equal(r.elapsedMs,73);assert.equal(r.file,'mock.png');});
 await check('Disabled capture does no page work; capture failure remains a failure',async()=>{assert.equal(await captureCornerEvidence({evaluate:()=>{throw Error('unexpected read');}},null,{distance:1000,yaw:0,phase:0},'uncovered'),null);await assert.rejects(captureCornerEvidence({evaluate:async()=>({dpr:1})},async()=>{throw Error('capture failed');},{distance:1000,yaw:0,phase:0},'uncovered'),/capture failed/);});
 await check('Naming rejects wrong case, unknown phase and invalid DPR',()=>{for(const c of [{distance:400,yaw:0,phase:0,visibility:'uncovered',dpr:1},{distance:1000,yaw:0,phase:.5,visibility:'covered',dpr:2},{distance:1000,yaw:0,phase:0,visibility:'other',dpr:1},{distance:1000,yaw:0,phase:0,visibility:'covered',dpr:NaN}])assert.throws(()=>cornerScreenshotName(c));assert.equal(cornerScreenshotName({distance:1000,yaw:0,phase:0,visibility:'covered',dpr:2}),'spline-corner-dpr2-d1000-yaw0-phase0-covered.png');});
 return {pass:true,checks,native:false,note:'Behavioral helper contract only. No screenshot or GPU run was performed.'};
}
if(process.argv[1]&&resolve(process.argv[1])===fileURLToPath(import.meta.url))console.log(JSON.stringify(await cornerScreenshotContractChecks(),null,2));

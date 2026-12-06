// Isolate each existing exported CPU suite without copying its assertions or
// executing its browser CLI branch. Invoked only with a reviewed catalog entry.
import {webCPUStages} from './cpu-catalog.mjs';
const id = process.argv[2];
const stage = webCPUStages.find(stage => stage.id === id);
if (!stage) throw Error('Unknown CPU stage: ' + id);
const module = await import(stage.module);
let result = await module[stage.exportName]();
if (stage.id === 'syntax') {
  // syntax() throws on any parser failure and returns parsed script counts.
  if (result?.scripts !== 3 || !Number.isInteger(result.lazyScripts)) throw Error('Invalid syntax-check receipt');
  result = {pass: true, scope: 'JavaScript parsing only', ...result};
}
if (!result || typeof result.pass !== 'boolean') throw Error('CPU stage must return an explicit pass result: ' + id);
console.log(JSON.stringify(result, null, 2));
process.exitCode = result.pass ? 0 : 1;

import {access} from 'node:fs/promises';
import {resolve} from 'node:path';
import {connectNativeBridge} from './native-bridge.mjs';
import {runSharedContractSuite} from './shared-contract-suite.mjs';
import {repoRoot,option,errorInfo,sourceIdentity,saveReport,nativeFailureStatus} from './shared-contract-report.mjs';

const desktop=process.argv.includes('--desktop'),mode=desktop?'desktop':'cpu-core';
const executable=resolve(repoRoot,option('binary',desktop?process.env.FRAME_NATIVE_DESKTOP||'native/build/RelWithDebInfo/frame_native.exe':process.env.FRAME_NATIVE_CORE_BRIDGE||'native/build/cpu/frame_core_bridge'+(process.platform==='win32'?'.exe':'')));
const report={schemaVersion:1,engine:desktop?'native-windows-desktop':'native-cpp-commandbus',mode,runtime:{node:process.version,platform:process.platform,arch:process.arch},qualification:desktop?'Actual Windows desktop host and DX12 initialization; shared API scenarios do not certify every native input, rendered pixel, shader or hardware timing path':'CPU core; no Windows input, DX12 rendering or hardware performance qualification',status:'BLOCKED',started:new Date().toISOString(),executable,processRestarts:[],desktopDiagnostics:[]};
const connect=()=>connectNativeBridge({executable,repoRoot,mode,onStderr:chunk=>process.stderr.write(chunk),onDiagnostic:line=>{report.desktopDiagnostics.push(line);console.log('[desktop] '+line);}});
let api,phase='environment-check';
try{
  if(desktop&&process.platform!=='win32')throw Object.assign(Error('Desktop transport requires Windows and the real DX12 application build'),{code:'HARDWARE_UNAVAILABLE'});
  phase='binary-check';
  await access(executable);
  phase='source-identity';
  report.sourcesBefore=await sourceIdentity({native:true,executable});
  phase='bridge-startup';
  api=await connect();
  if(desktop)report.hardware={adapterStartupDiagnostic:report.desktopDiagnostics.find(line=>line.startsWith('[DX12] Adapter:'))||null,source:'Real desktop stdout; no substitute adapter identity'};
  phase='suite';
  const liveApi={ready:Promise.resolve(),listTools:()=>api.listTools(),call:(name,args)=>api.call(name,args)};
  if(!process.argv.includes('--legacy-only'))report.shared=await runSharedContractSuite(liveApi,{
    filter:option('filter',''),schemaChecks:!process.argv.includes('--no-schema'),nativeExtensions:true,
    beforeCase:async nextCase=>{
      if(api.healthy())return;
      report.processRestarts.push({beforeCase:nextCase,previousExit:await api.close()});
      api=await connect();
    },
    progress:r=>console.log(`[shared/native] ${r.status} ${r.id} (${r.ms.toFixed(1)} ms, ${r.checks} assertions)`)
  });
  if(process.argv.includes('--legacy-suite')||process.argv.includes('--legacy-only')){
    // Execute the current JS suite verbatim. Missing native response fields stay
    // visible failures; this adapter never fills them with expected values.
    try{
      await api.call('scene.new');
      const {runSuite}=await import('./suite.js');
      const result=await runSuite(api,{progress:name=>console.log('[legacy/native] '+name)});
      report.legacy={status:result.pass?'PASS':'FAIL',...result};
    }catch(error){report.legacy={status:'FAIL',pass:false,error:errorInfo(error)};}
  }
  report.status=report.shared?.status==='BLOCKED'?'BLOCKED':(!report.shared||report.shared.pass)&&(!report.legacy||report.legacy.pass)?'PASS':'FAIL';
}catch(error){report.error=errorInfo(error);report.failurePhase=phase;report.status=nativeFailureStatus(error,{phase});}
finally{
  try{
    if(api){report.cleanup=await api.close();if(report.cleanup.code!==0||report.cleanup.protocolError||desktop&&!report.cleanup.quitAcknowledged){report.status='FAIL';report.cleanupFailed=true;}}
    if(report.sourcesBefore){
      report.sourcesAfter=await sourceIdentity({native:true,executable});
      if(JSON.stringify(report.sourcesBefore)!==JSON.stringify(report.sourcesAfter)){report.status='FAIL';report.sourceDrift=true;}
    }
  }catch(error){report.cleanupError=errorInfo(error);report.status='FAIL';}
  report.finished=new Date().toISOString();
  await saveReport(report,desktop?'native-desktop-shared.json':'native-shared.json');
  process.exitCode=report.status==='PASS'?0:report.status==='BLOCKED'?2:1;
}

import {spawn} from 'node:child_process';
import {createInterface} from 'node:readline';
import {resolve} from 'node:path';

// Pure wire decoding is tested separately as runner infrastructure. Those
// protocol controls are never observations of Frame scene behavior.
export function decodeNativeEnvelope(tool,envelope){
  if(!envelope.ok){
    const error=Error(envelope.message||`Native command failed: ${tool}`);
    error.code='NATIVE_COMMAND_ERROR';error.envelope=envelope;throw error;
  }
  if(typeof envelope.message==='string'&&/^[\[{]/.test(envelope.message.trim())){
    try{return JSON.parse(envelope.message);}
    catch(error){throw Error(`Native ${tool} returned malformed JSON data: ${envelope.message.slice(0,400)}`,{cause:error});}
  }
  return {message:envelope.message,...envelope.entity===undefined?{}:{entity:envelope.entity},...envelope.guid===undefined?{}:{guid:envelope.guid}};
}

export function parseNativeProtocolLine(line,{mode='cpu-core'}={}){
  // These are the production desktop logger tags, not an allowance for arbitrary
  // broken JSON. They may also appear during an import or GPU resource upload.
  if(mode==='desktop'&&/^\[(?:FrameNative|DX12|Streamline|DXR|VisBuf|HASH|IO|Scene)\](?:\s|$)/.test(line))return {kind:'diagnostic',line};
  let envelope;
  try{envelope=JSON.parse(line);}
  catch(error){throw Error('Native bridge emitted invalid JSON: '+line.slice(0,400),{cause:error});}
  if(!envelope||Array.isArray(envelope)||typeof envelope!=='object'||typeof envelope.ok!=='boolean')throw Error('Invalid native protocol envelope: '+line.slice(0,400));
  return {kind:'response',envelope};
}

/** Real C++ CommandBus transport. It only decodes the wire envelope; it does not
 * manufacture web-shaped scene, geometry, material, or rendering observations. */
export async function connectNativeBridge({executable,repoRoot,mode='cpu-core',timeoutMs=65000,onStderr=()=>{},onDiagnostic=()=>{}}){
  if(!executable)throw Error('Provide --binary=<frame_core_bridge> or FRAME_NATIVE_CORE_BRIDGE');
  if(!['cpu-core','desktop'].includes(mode))throw Error('Native bridge mode must be cpu-core or desktop');
  const child=spawn(resolve(executable),mode==='desktop'?['--ai-pipe']:['--repo-root='+resolve(repoRoot)],{
    cwd:repoRoot,stdio:['pipe','pipe','pipe'],windowsHide:true
  });
  const waiting=[];
  let failure=null,closed=false,closePromise;
  const fail=error=>{
    failure??=error;
    for(const entry of waiting.splice(0)){clearTimeout(entry.timer);entry.reject(error);}
  };
  const exited=new Promise(resolveExit=>{
    child.once('error',error=>{fail(error);resolveExit({error:error.message});});
    child.once('exit',(code,signal)=>{
      closed=true;
      if(waiting.length||code!==0)fail(Error(`Native bridge exited: code=${code}, signal=${signal}`));
      resolveExit({code,signal});
    });
  });
  child.stderr.setEncoding('utf8');child.stderr.on('data',onStderr);
  const lines=createInterface({input:child.stdout,crlfDelay:Infinity});
  lines.on('line',line=>{
    let parsed;
    try{parsed=parseNativeProtocolLine(line,{mode});}
    catch(error){fail(error);child.kill();return;}
    if(parsed.kind==='diagnostic'){onDiagnostic(parsed.line);return;}
    const entry=waiting.shift();
    if(!entry){fail(Error('Unsolicited output on native JSON protocol'));child.kill();return;}
    clearTimeout(entry.timer);
    entry.resolve(parsed.envelope);
  });
  await new Promise((ok,no)=>{child.once('spawn',ok);child.once('error',no);});
  const request=(requestObject,requestTimeoutMs=timeoutMs)=>new Promise((resolveResponse,reject)=>{
    if(failure||closed){reject(failure||Error('Native bridge is closed'));return;}
    let payload;
    try{payload=JSON.stringify(requestObject)+'\n';}catch(error){reject(error);return;}
    const entry={resolve:resolveResponse,reject,timer:null};
    entry.timer=setTimeout(()=>{
      fail(Error(`Native command timed out after ${requestTimeoutMs} ms: ${requestObject.tool||requestObject.op}`));
      child.kill();
    },requestTimeoutMs);
    waiting.push(entry);
    child.stdin.write(payload,error=>{if(error){fail(error);child.kill();}});
  });
  let wireTools;
  try{
    wireTools=await request({op:'listTools'});
    if(!wireTools.ok||!Array.isArray(wireTools.tools))throw Error('Native listTools failed: '+JSON.stringify(wireTools));
  }catch(error){child.kill();await exited;lines.close();throw error;}
  return {
    ready:Promise.resolve(),
    // Keep the native schema representation intact. Conformance tests can see it.
    listTools:()=>wireTools.tools,
    healthy:()=>!failure&&!closed,
    request,
    async call(tool,args={}){
      const envelope=await request({op:'call',tool,args});
      // These values came from the C++ envelope, not from assumptions about state.
      return decodeNativeEnvelope(tool,envelope);
    },
    close(){
      closePromise??=(async()=>{
        let quitAcknowledged=false;
        if(!closed&&mode==='desktop'&&!failure){
          try{const response=await request({op:'quit'},10000);if(!response.ok||response.message!=='bye')throw Error('Desktop quit was not acknowledged');quitAcknowledged=true;}
          catch(error){fail(error);child.kill();}
        }
        if(!closed)child.stdin.end();
        const timer=setTimeout(()=>{if(!closed)child.kill();},mode==='desktop'?10000:3000);
        try{return {...await exited,...failure?{protocolError:failure.message}:{},...mode==='desktop'?{quitAcknowledged}:{}};}
        finally{clearTimeout(timer);lines.close();}
      })();
      return closePromise;
    }
  };
}

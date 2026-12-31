// Inspect the actual publication request from the shipping command bus.
// A host acknowledgment closes the ticket without simulating scene changes.
import assert from 'node:assert/strict';
import {H} from './hash-codec-fixture.mjs';

export function sceneCommandPlan(core) {
  const h = core.editorSession(), kinds = core.creationCatalog().sessionKinds;
  function sync(entities) {
    const rows = entities.map(({type, ...row}, i) => ({kind:kinds.get(type), siblingOrder:i, ...row}));
    const res = core.editorSessionHost(h,10,{sectionMask:4,entities:rows},H.values);
    assert.equal(res.ok,true,res.message);
  }
  function run(name, args, updateOwner) {
    let step = core.editorSessionExec(h,0,{name,args},H.values);
    if (step.requests?.[0].access === 3) {
      const [{kind,slot,params}] = step.requests;
      assert.equal(params,args.id);
      step = core.editorSessionExec(h,1,{execId:step.execId,
        replies:[{kind,slot,ok:true,data:updateOwner}]},H.values);
    }
    if (step.status === 0) {
      assert.equal(step.ok,false,'successful edit requires a publication');
      throw Object.assign(new Error(step.message),{code:step.code});
    }
    assert.equal(step.status,1);
    assert.equal(step.requests.length,1);
    const [{kind,slot,params,access}] = step.requests;
    assert.equal(access,1);
    const result = core.editorSessionExec(h,1,{execId:step.execId,
      replies:[{kind,slot,ok:true,data:{accepted:true}}]},H.values);
    assert.equal(result.status,0);
    assert.equal(result.ok,true,result.message);
    assert.equal(result.data.accepted,true);
    return params;
  }
  return {sync, create:args=>run('scene.create',args), update:(args,owner)=>run('scene.update',args,owner)};
}

// Supply the input bytes of one canvas observation. The production session
// owns the local-to-world transform, lens, depth and screen projection.
export function projectView(core,point,{kind=0,yaw,pitch,roll=0,fov=45,zoom=1,
  center=[0,0,0],scale=1,rect=[0,0,1280,720],eye=[0,0,0],raw}={}){
  const initial=Number.isInteger(kind)&&kind>0&&kind<4?core.viewCameraMath(8,[kind]):[0,0];
  if(yaw===undefined)yaw=initial[0];
  if(pitch===undefined)pitch=initial[1];
  const h=core.editorSession();
  const start=core.editorSessionExec(h,0,{name:'view.project',args:{point}},H.values);
  assert.equal(start.status,1,start.message);
  const [{kind:op,slot,params}]=start.requests;
  assert.equal(params,null,'The host must not receive a point to project');
  const view=new Float64Array([kind,yaw,pitch,roll,fov,zoom,0,0,0,0,0,...center,scale,...rect,1,...eye]);
  const end=core.editorSessionExec(h,1,{execId:start.execId,
    replies:[{kind:op,slot,ok:true,blob:raw??new Uint8Array(view.buffer)}]},H.values);
  assert.equal(end.status,0);
  if(!end.ok)throw Object.assign(Error(end.message),{code:end.code});
  return end.data;
}

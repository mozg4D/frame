import {launch,ready} from '../tools/browser.mjs';

const headless=process.env.FRAME_HEADLESS!=='0';
const checks=[];
const check=(name,pass,detail)=>{
  checks.push({name,pass:!!pass,...detail!==undefined?{detail}:{}});
  console.log((pass?'PASS':'FAIL')+' '+name+(detail!==undefined&&!pass?' '+JSON.stringify(detail):''));
};

// Helper: build a valid binary GLB 2.0 with a 2-bone skinned limb + 90-degree bend animation!
function buildSkinnedBendGLB(){
  // Simple 2-segment vertical bar from y=0..0.2m (0..200mm in Frame!)
  // Vertices at y=0 (joint 0), y=0.1 (50/50 joint 0/1), y=0.2 (joint 1)
  const pos=new Float32Array([
    -0.02,0,-0.02,  0.02,0,-0.02,  0.02,0,0.02,  -0.02,0,0.02,
    -0.02,0.1,-0.02, 0.02,0.1,-0.02, 0.02,0.1,0.02, -0.02,0.1,0.02,
    -0.02,0.2,-0.02, 0.02,0.2,-0.02, 0.02,0.2,0.02, -0.02,0.2,0.02
  ]);
  const idx=new Uint16Array([
    0,1,5, 0,5,4,  1,2,6, 1,6,5,  2,3,7, 2,7,6,  3,0,4, 3,4,7,
    4,5,9, 4,9,8,  5,6,10,5,10,9, 6,7,11,6,11,10,7,4,8, 7,8,11,
    8,9,10, 8,10,11
  ]);
  const joints=new Uint16Array(12*4);
  const weights=new Float32Array(12*4);
  for(let i=0;i<12;i++){
    if(i<4){joints[i*4]=0;weights[i*4]=1;}
    else if(i<8){joints[i*4]=0;joints[i*4+1]=1;weights[i*4]=0.5;weights[i*4+1]=0.5;}
    else{joints[i*4]=1;weights[i*4]=1;}
  }
  // Inverse bind matrices: Joint 0 at (0,0,0), Joint 1 at (0,0.1,0)
  const ibms=new Float32Array([
    1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1,
    1,0,0,0, 0,1,0,0, 0,0,1,0, 0,-0.1,0,1
  ]);
  // Animation: Joint 1 rotates 90 deg around Z from t=0 to t=1.0
  const times=new Float32Array([0,1]);
  const s45=Math.sin(Math.PI/4),c45=Math.cos(Math.PI/4);
  const rots=new Float32Array([0,0,0,1, 0,0,s45,c45]);

  const chunks=[pos,idx,joints,weights,ibms,times,rots];
  const views=[];let byteOffset=0;
  for(const arr of chunks){
    const pad=(4-(byteOffset%4))%4;byteOffset+=pad;
    views.push({buffer:0,byteOffset,byteLength:arr.byteLength});
    byteOffset+=arr.byteLength;
  }
  const bin=new Uint8Array(byteOffset+((4-(byteOffset%4))%4));
  for(let i=0;i<chunks.length;i++)bin.set(new Uint8Array(chunks[i].buffer),views[i].byteOffset);

  const doc={
    asset:{version:'2.0'},
    scene:0,
    scenes:[{nodes:[0,1]}],
    nodes:[
      {name:'SkinnedLimb',mesh:0,skin:0},
      {name:'BoneRoot',translation:[0,0,0],children:[2]},
      {name:'BoneTip',translation:[0,0.1,0]}
    ],
    skins:[{name:'LimbSkin',joints:[1,2],inverseBindMatrices:4}],
    animations:[{
      name:'Bend90',
      samplers:[{input:5,output:6,interpolation:'LINEAR'}],
      channels:[{sampler:0,target:{node:2,path:'rotation'}}]
    }],
    meshes:[{name:'LimbMesh',primitives:[{attributes:{POSITION:0,JOINTS_0:2,WEIGHTS_0:3},indices:1}]}],
    buffers:[{byteLength:bin.byteLength}],
    bufferViews:views,
    accessors:[
      {bufferView:0,componentType:5126,count:12,type:'VEC3',min:[-0.02,0,-0.02],max:[0.02,0.2,0.02]},
      {bufferView:1,componentType:5123,count:idx.length,type:'SCALAR'},
      {bufferView:2,componentType:5123,count:12,type:'VEC4'},
      {bufferView:3,componentType:5126,count:12,type:'VEC4'},
      {bufferView:4,componentType:5126,count:2,type:'MAT4'},
      {bufferView:5,componentType:5126,count:2,type:'SCALAR',min:[0],max:[1]},
      {bufferView:6,componentType:5126,count:2,type:'VEC4'}
    ]
  };
  const jsonBytes=new TextEncoder().encode(JSON.stringify(doc));
  const jsonPad=(4-(jsonBytes.length%4))%4;
  const total=12+8+jsonBytes.length+jsonPad+8+bin.byteLength;
  const out=new Uint8Array(total),dv=new DataView(out.buffer);
  dv.setUint32(0,0x46546c67,true);dv.setUint32(4,2,true);dv.setUint32(8,total,true);
  dv.setUint32(12,jsonBytes.length+jsonPad,true);dv.setUint32(16,0x4e4f534a,true);
  out.set(jsonBytes,20);for(let i=0;i<jsonPad;i++)out[20+jsonBytes.length+i]=0x20;
  const binOff=20+jsonBytes.length+jsonPad;
  dv.setUint32(binOff,bin.byteLength,true);dv.setUint32(binOff+4,0x004e4942,true);
  out.set(bin,binOff+8);
  return Buffer.from(out).toString('base64');
}

const session=await launch({headless});
const {page}=session;
const errors=[];
page.on('pageerror',e=>errors.push(e.stack||e.message));
try{
  await ready(page);
  await page.evaluate(()=>{
    window.__gpuErrors=[];
    frameEngine.renderer.device.addEventListener('uncapturederror',e=>__gpuErrors.push(e.error.message));
    frameEngine.renderer.device.pushErrorScope('validation');
  });
  const glbB64=buildSkinnedBendGLB();

  // 1. glTF Skeletal inspect + bake into Morph Tag on imported polygon mesh
  const skelMeshRes=await page.evaluate(async(b64)=>{
    await frameAI.call('scene.new');
    const info=await frameAI.call('morph.importSkeleton',{base64:b64,name:'bend.glb',inspectOnly:true});
    const baked=await frameAI.call('morph.importSkeleton',{base64:b64,name:'bend.glb',samples:5,frameStart:0,frameEnd:40,mode:'keyframes'});
    // Frame 0: straight vertical (top around x=0, y=200)
    await frameAI.call('animation.seek',{frame:0});
    const m0=await frameAI.call('mesh.inspect',{id:baked.id});
    const topY0=Math.max(...m0.vertices.map(v=>v.position[1]));
    const minX0=Math.min(...m0.vertices.map(v=>v.position[0]));
    // Frame 40: bent 90 degrees around +Z -> tip moves to x ≈ -100, y ≈ 100!
    await frameAI.call('animation.seek',{frame:40});
    const m40=await frameAI.call('mesh.inspect',{id:baked.id});
    const topY40=Math.max(...m40.vertices.map(v=>v.position[1]));
    const minX40=Math.min(...m40.vertices.map(v=>v.position[0]));
    // Frame 20: midpoint interpolation
    await frameAI.call('animation.seek',{frame:20});
    const m20=await frameAI.call('mesh.inspect',{id:baked.id});
    const minX20=Math.min(...m20.vertices.map(v=>v.position[0]));
    return {info,baked,topY0,minX0,topY40,minX40,minX20};
  },glbB64);
  check('morph.importSkeleton inspects glTF skins & animations accurately',
    skelMeshRes.info.skins.length===1&&skelMeshRes.info.skins[0].jointCount===2&&skelMeshRes.info.animations[0].name==='Bend90',skelMeshRes.info);
  check('morph.importSkeleton bakes skeletal animation into polygon Morph Tag + timeline keyframes',
    skelMeshRes.baked.poseCount===5&&skelMeshRes.topY0>195&&skelMeshRes.minX40<-90&&skelMeshRes.topY40<135&&skelMeshRes.minX20<skelMeshRes.minX0-20&&skelMeshRes.minX20>skelMeshRes.minX40+10,skelMeshRes);

  // 2. Skeletal animation re-baking onto a curved fast spline_patch (vertex skinning + 3x3 polar handle rotation + in-place GPU Morph!)
  const skelPatchRes=await page.evaluate(async(b64)=>{
    await frameAI.call('scene.new');
    const sp=await frameAI.call('scene.create',{type:'spline',name:'LimbPatchCage'});
    // Curved ribbon from y=0..200mm with curved cubic handles!
    const data={
      version:2,approximation:{angle:10},next:20,freeHandles:{},
      vertices:{v0:[-20,0,0],v1:[20,0,0],v2:[-20,100,0],v3:[20,100,0],v4:[-20,200,0],v5:[20,200,0]},
      segments:{
        s0:{id:'s0',a:'v0',b:'v1',ha:[0,0,0],hb:[0,0,0],sequence:'q0'},
        s1:{id:'s1',a:'v2',b:'v3',ha:[0,0,0],hb:[0,0,0],sequence:'q1'},
        s2:{id:'s2',a:'v4',b:'v5',ha:[0,0,0],hb:[0,0,0],sequence:'q2'},
        s3:{id:'s3',a:'v0',b:'v2',ha:[0,33,8],hb:[0,-33,8],sequence:'q3'},
        s4:{id:'s4',a:'v1',b:'v3',ha:[0,33,8],hb:[0,-33,8],sequence:'q4'},
        s5:{id:'s5',a:'v2',b:'v4',ha:[0,33,8],hb:[0,-33,8],sequence:'q5'},
        s6:{id:'s6',a:'v3',b:'v5',ha:[0,33,8],hb:[0,-33,8],sequence:'q6'}
      },
      sequences:['s0','s1','s2','s3','s4','s5','s6'].map((s,i)=>({id:'q'+i,closed:false,first:({s0:'v0',s1:'v2',s2:'v4',s3:'v0',s4:'v1',s5:'v2',s6:'v3'})[s],segments:[s]}))
    };
    await frameAI.call('spline.replace',{id:sp.hash,data});
    const patch=await frameAI.call('scene.create',{type:'spline_patch',name:'FastLimb',inputs:[sp.hash],params:{fsubdivision:6,'fast surface':true}});
    const baked=await frameAI.call('morph.importSkeleton',{id:patch.hash,base64:b64,name:'bend.glb',samples:5,frameStart:0,frameEnd:40,mode:'keyframes'});
    await frameAI.call('animation.seek',{frame:40});
    const after=await frameAI.call('spline.inspect',{id:sp.hash});
    const bi=JSON.parse(document.querySelector('#frame-engine-canvas').dataset.splineBuild||'{}');
    // At frame 40, v4/v5 should bend strongly to negative X AND handle s5.hb (originally [0,-33,8]) must rotate to positive X (+33, 0, 8)!
    return {
      poseCount:baked.poseCount,domain:baked.domain,
      v4:after.data.vertices.v4,s5_hb:after.data.segments.s5.hb,
      inPlace:bi.inPlace===true,backend:bi.backend
    };
  },glbB64);
  check('Skeletal GLB bakes onto fast spline_patch with rotated cubic handles & synchronous in-place GPU Morph',
    skelPatchRes.domain==='spline'&&skelPatchRes.v4[0]<-80&&skelPatchRes.s5_hb[0]>20&&skelPatchRes.inPlace&&skelPatchRes.backend==='gpu-fast-patch',skelPatchRes);

  // 3. Spline Cage Vertex-Mass Physics + Handle Rotation + Ground/Collider + HASH Round-trip
  const physRes=await page.evaluate(async()=>{
    await frameAI.call('scene.new');
    const sp=await frameAI.call('scene.create',{type:'spline',name:'ClothCage'});
    // Horizontal 2x2 curved quad sheet at y=100; pin top row (z=0), let bottom rows (z=60,120) hang under gravity!
    const vertices={},segments={},sequences=[];
    const vid=(r,c)=>'v'+r+'_'+c;
    for(let r=0;r<=2;r++)for(let c=0;c<=2;c++)vertices[vid(r,c)]=[c*60,100,r*60];
    let next=1;
    const addE=(a,b)=>{
      const id='s'+(next++),qid='q'+next;
      const pa=vertices[a],pb=vertices[b];
      segments[id]={id,a,b,ha:[(pb[0]-pa[0])/3,8,(pb[2]-pa[2])/3],hb:[(pa[0]-pb[0])/3,8,(pa[2]-pb[2])/3],sequence:qid};
      sequences.push({id:qid,closed:false,first:a,segments:[id]});
    };
    for(let r=0;r<=2;r++)for(let c=0;c<2;c++)addE(vid(r,c),vid(r,c+1));
    for(let r=0;r<2;r++)for(let c=0;c<=2;c++)addE(vid(r,c),vid(r+1,c));
    await frameAI.call('spline.replace',{id:sp.hash,data:{version:2,approximation:{angle:10},next,vertices,segments,sequences,freeHandles:{}}});
    const patch=await frameAI.call('scene.create',{type:'spline_patch',name:'ClothPatch',inputs:[sp.hash],params:{fsubdivision:6,'fast surface':true}});
    await frameAI.call('physics.configure',{id:patch.hash,enabled:true,defaultMass:1.0,gravity:[0,-9810,0],damping:0.05,stiffness:0.95,bendStiffness:0.2,substeps:6,groundY:10});
    await frameAI.call('physics.setMasses',{id:patch.hash,masses:{v0_0:0,v0_1:0,v0_2:0}});
    const beforeInsp=await frameAI.call('physics.inspect',{id:patch.hash});
    const stepOut=await frameAI.call('physics.step',{id:patch.hash,steps:45,dt:1/60});
    const afterData=(await frameAI.call('spline.inspect',{id:sp.hash})).data;
    const bi=JSON.parse(document.querySelector('#frame-engine-canvas').dataset.splineBuild||'{}');
    // Verify HASH round-trip preserves physics config & masses!
    const exp=await frameAI.call('scene.export',{includeData:true});
    await frameAI.call('scene.open',{name:'phys-roundtrip.hash',base64:exp.base64});
    const reloaded=await frameAI.call('physics.inspect',{id:patch.hash});
    return {
      pinned:beforeInsp.pinnedVertices,dynamic:beforeInsp.dynamicVertices,
      v0_1_y:afterData.vertices.v0_1[1],
      v2_1_y:afterData.vertices.v2_1[1],
      allAboveGround:Object.values(afterData.vertices).every(p=>p[1]>=9.99),
      maxDisp:stepOut.maxDisplacement,inPlace:bi.inPlace===true,
      reloadedOk:reloaded.enabled&&reloaded.pinnedVertices===3&&reloaded.dynamicVertices===6&&reloaded.config.groundY===10
    };
  });
  check('Spline cage vertex-mass physics pins mass=0, drops dynamic vertices with groundY clamping & GPU in-place update',
    physRes.pinned===3&&physRes.dynamic===6&&Math.abs(physRes.v0_1_y-100)<1e-4&&physRes.v2_1_y<70&&physRes.allAboveGround&&physRes.inPlace,physRes);
  check('Physics config & vertex masses persist cleanly across HASH save/reload',physRes.reloadedOk,physRes);

  // 4. Path Tracer GPU BLAS Refit on live deforming fast spline_patch!
  const ptRefitRes=await page.evaluate(async()=>{
    await frameAI.call('scene.new');
    const cube=await frameAI.call('scene.create',{type:'cube',params:{'size x':120,'size y':120,'size z':120}});
    const patch=await frameAI.call('scene.convert',{id:cube.hash});
    await frameAI.call('scene.update',{id:patch.hash,params:{fsubdivision:4,'fast surface':true}});
    const mat=await frameAI.call('material.create',{name:'RefitRed',params:{h:0,s:90,l:50}});
    await frameAI.call('material.assign',{id:patch.hash,material:mat.uid});
    await frameAI.call('view.set',{index:0,single:true,mode:'object',shading:'solid-isoparms',focus:patch.hash});
    await frameAI.call('scene.create',{type:'render',name:'RefitCam',params:{samples:8,renderer:'Path tracer',realtime:'on'}});
    await frameAI.call('render.start');
    for(let i=0;i<60;i++){const rs=frameEngine.renderState();if(rs.hasImage&&rs.samples>=2)break;await new Promise(r=>setTimeout(r,100));}
    const stBefore=await frameAI.call('render.inspect');
    const pxBefore=await frameAI.call('render.pixels',{points:[[0.5,0.5]]});

    // Deform the fast spline patch in-place on GPU (translate all cage vertices far off-center!)
    const mesh=frameEngine.scene.meshes.find(m=>m.hashId===patch.hash&&!m.replicaMatrix);
    const fp=mesh.fastPatch;
    const flatPos=new Float32Array(fp.cageVertIds.length*3),flatHandles=new Float32Array(fp.cageEdgeIds.length*6);
    for(let i=0;i<fp.cageVertIds.length;i++){
      const p=fp.data.vertices[fp.cageVertIds[i]];
      flatPos[i*3]=p[0]+450;flatPos[i*3+1]=p[1];flatPos[i*3+2]=p[2];
    }
    for(let i=0;i<fp.cageEdgeIds.length;i++){
      const e=fp.data.segments[fp.cageEdgeIds[i]];
      flatHandles.set(e.ha,i*6);flatHandles.set(e.hb,i*6+3);
    }
    frameEngine.updateFastPatchInPlace(null,mesh,null,{flatPositions:flatPos,flatHandles});
    for(let i=0;i<60;i++){const rs=frameEngine.renderState();if(rs.blasRefits>=1&&rs.samples>=2)break;await new Promise(r=>setTimeout(r,100));}
    const stAfter=await frameAI.call('render.inspect');
    const pxAfter=await frameAI.call('render.pixels',{points:[[0.5,0.5]]});
    await frameAI.call('render.stop');
    const diff=Math.abs(pxAfter.colors[0][0]-pxBefore.colors[0][0])+Math.abs(pxAfter.colors[0][1]-pxBefore.colors[0][1])+Math.abs(pxAfter.colors[0][2]-pxBefore.colors[0][2]);
    return {
      beforeRefits:stBefore.blasRefits,afterRefits:stAfter.blasRefits,refitMs:stAfter.refitMs,
      errors:stAfter.errors,pxBefore:pxBefore.colors[0],pxAfter:pxAfter.colors[0],diff
    };
  });
  check('Path Tracer runs GPU BLAS Refit (zero CPU BVH rebuild) and reflects deformed geometry in rendered pixels',
    ptRefitRes.afterRefits>=1&&ptRefitRes.errors.length===0&&ptRefitRes.diff>30,ptRefitRes);

  const gpu=await page.evaluate(async()=>({validation:(await frameEngine.renderer.device.popErrorScope())?.message||null,uncaptured:window.__gpuErrors}));
  check('Zero JS or WebGPU validation errors',!errors.length&&!gpu.validation&&!gpu.uncaptured.length,{errors,gpu});

  const pass=checks.every(c=>c.pass);
  console.log(JSON.stringify({pass,passed:checks.filter(c=>c.pass).length,total:checks.length,gpu},null,2));
  process.exitCode=pass?0:1;
}finally{
  await session.close();
}

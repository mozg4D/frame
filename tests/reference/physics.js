// Frozen JS oracle from 99c68fe. Tests only. Runtime changes belong in the C++ core.
window.FrameSplinePhysics=(()=>{
  const states=new WeakMap();
  let lastTimelineFrame=0;
  function defaults(){
    return {version:1,enabled:true,masses:{},defaultMass:0,gravity:[0,-9810,0],damping:0.04,stiffness:0.9,bendStiffness:0.25,followStiffness:0,substeps:4,groundY:null,colliders:[]};
  }
  function cageOf(n){
    if(!n)return null;
    const src=FrameSpline.sourceNode(n)||n;
    return src?.splineData?{owner:n,source:src,data:src.splineData}:null;
  }
  function topoKey(data){
    return frameValueKey([Object.keys(data.vertices),Object.entries(data.segments).map(([id,e])=>[id,e.a,e.b])]);
  }
  function polarSO3(s00,s10,s20,s01,s11,s21,s02,s12,s22){
    let r00=s00,r10=s10,r20=s20,r01=s01,r11=s11,r21=s21,r02=s02,r12=s12,r22=s22;
    let det=r00*(r11*r22-r12*r21)-r01*(r10*r22-r12*r20)+r02*(r10*r21-r11*r20);
    if(!Number.isFinite(det)||Math.abs(det)<1e-12)return [1,0,0,0,1,0,0,0,1];
    if(det<0){r00=-r00;r10=-r10;r20=-r20;r01=-r01;r11=-r11;r21=-r21;r02=-r02;r12=-r12;r22=-r22;}
    for(let it=0;it<5;it++){
      const c00=r11*r22-r12*r21,c01=r12*r20-r10*r22,c02=r10*r21-r11*r20;
      const c10=r02*r21-r01*r22,c11=r00*r22-r02*r20,c12=r01*r20-r00*r21;
      const c20=r01*r12-r02*r11,c21=r02*r10-r00*r12,c22=r00*r11-r01*r10;
      const d=r00*c00+r01*c01+r02*c02;
      if(!Number.isFinite(d)||Math.abs(d)<1e-12)break;
      const inv=0.5/d;
      r00=0.5*r00+c00*inv;r01=0.5*r01+c01*inv;r02=0.5*r02+c02*inv;
      r10=0.5*r10+c10*inv;r11=0.5*r11+c11*inv;r12=0.5*r12+c12*inv;
      r20=0.5*r20+c20*inv;r21=0.5*r21+c21*inv;r22=0.5*r22+c22*inv;
    }
    return [r00,r10,r20,r01,r11,r21,r02,r12,r22];
  }
  function vecToVecRot(ax,ay,az,bx,by,bz){
    const al=Math.hypot(ax,ay,az),bl=Math.hypot(bx,by,bz);
    if(al<1e-10||bl<1e-10)return [1,0,0,0,1,0,0,0,1];
    ax/=al;ay/=al;az/=al;bx/=bl;by/=bl;bz/=bl;
    const vx=ay*bz-az*by,vy=az*bx-ax*bz,vz=ax*by-ay*bx,c=ax*bx+ay*by+az*bz;
    if(c<-0.999999){
      let px=Math.abs(ax)<0.9?1:0,py=Math.abs(ax)<0.9?0:1,pz=0;
      let kx=ay*pz-az*py,ky=az*px-ax*pz,kz=ax*py-ay*px,kl=Math.hypot(kx,ky,kz)||1;
      kx/=kl;ky/=kl;kz/=kl;
      return [2*kx*kx-1,2*kx*ky,2*kx*kz,2*kx*ky,2*ky*ky-1,2*ky*kz,2*kx*kz,2*ky*kz,2*kz*kz-1];
    }
    const k=1/(1+c);
    return [
      1-(vy*vy+vz*vz)*k, vz+vx*vy*k, -vy+vx*vz*k,
      -vz+vx*vy*k, 1-(vx*vx+vz*vz)*k, vx+vy*vz*k,
      vy+vx*vz*k, -vx+vy*vz*k, 1-(vx*vx+vy*vy)*k
    ];
  }
  function buildState(n){
    const info=cageOf(n);if(!info)return null;
    const {data}=info,mesh=n.type==='spline_patch'?window.frameEngine?.scene?.meshes?.find(m=>m.hashId===n.nativeHash&&!m.replicaMatrix):null;
    const fp=mesh?.fastPatch;
    const vIds=fp?fp.cageVertIds.slice():Object.keys(data.vertices);
    const eIds=fp?fp.cageEdgeIds.slice():Object.keys(data.segments);
    const vCount=vIds.length,eCount=eIds.length;
    const vMap=new Map(vIds.map((id,i)=>[id,i]));
    const restPos=new Float64Array(vCount*3),pos=new Float64Array(vCount*3),prevPos=new Float64Array(vCount*3),vel=new Float64Array(vCount*3),targetPos=new Float64Array(vCount*3);
    for(let i=0;i<vCount;i++){
      const p=data.vertices[vIds[i]]||[0,0,0];
      restPos[i*3]=pos[i*3]=prevPos[i*3]=targetPos[i*3]=p[0];
      restPos[i*3+1]=pos[i*3+1]=prevPos[i*3+1]=targetPos[i*3+1]=p[1];
      restPos[i*3+2]=pos[i*3+2]=prevPos[i*3+2]=targetPos[i*3+2]=p[2];
    }
    const edges=new Int32Array(eCount*2),restEdgeLen=new Float64Array(eCount),restHandles=new Float64Array(eCount*6);
    const adj=Array.from({length:vCount},()=>[]);
    for(let i=0;i<eCount;i++){
      const e=data.segments[eIds[i]],ai=vMap.get(e.a)??0,bi=vMap.get(e.b)??0;
      edges[i*2]=ai;edges[i*2+1]=bi;
      const dx=restPos[bi*3]-restPos[ai*3],dy=restPos[bi*3+1]-restPos[ai*3+1],dz=restPos[bi*3+2]-restPos[ai*3+2];
      restEdgeLen[i]=Math.hypot(dx,dy,dz);
      const ha=e.ha||[0,0,0],hb=e.hb||[0,0,0];
      restHandles[i*6]=ha[0];restHandles[i*6+1]=ha[1];restHandles[i*6+2]=ha[2];
      restHandles[i*6+3]=hb[0];restHandles[i*6+4]=hb[1];restHandles[i*6+5]=hb[2];
      if(ai!==bi){adj[ai].push(bi);adj[bi].push(ai);}
    }
    // 2-ring bend pairs across shared vertex (opposite edges)
    const bendList=[],bendSeen=new Set();
    for(let i=0;i<vCount;i++){
      const nb=adj[i];if(nb.length<2)continue;
      for(let a=0;a<nb.length;a++)for(let b=a+1;b<nb.length;b++){
        const u=nb[a],v=nb[b],lo=Math.min(u,v),hi=Math.max(u,v),key=lo*vCount+hi;
        if(bendSeen.has(key))continue;bendSeen.add(key);
        const ax=restPos[u*3]-restPos[i*3],ay=restPos[u*3+1]-restPos[i*3+1],az=restPos[u*3+2]-restPos[i*3+2];
        const bx=restPos[v*3]-restPos[i*3],by=restPos[v*3+1]-restPos[i*3+1],bz=restPos[v*3+2]-restPos[i*3+2];
        const al=Math.hypot(ax,ay,az),bl=Math.hypot(bx,by,bz);
        if(al>1e-8&&bl>1e-8&&(ax*bx+ay*by+az*bz)/(al*bl)<-0.25){
          bendList.push(lo,hi,Math.hypot(restPos[hi*3]-restPos[lo*3],restPos[hi*3+1]-restPos[lo*3+1],restPos[hi*3+2]-restPos[lo*3+2]));
        }
      }
    }
    const bendCount=bendList.length/3,bendPairs=new Int32Array(bendCount*2),bendRestLen=new Float64Array(bendCount);
    for(let i=0;i<bendCount;i++){bendPairs[i*2]=bendList[i*3];bendPairs[i*2+1]=bendList[i*3+1];bendRestLen[i]=bendList[i*3+2];}
    // Precompute best non-collinear pair per vertex for planar rank-2 covariance completion
    const starPairs=adj.map((nb,i)=>{
      if(nb.length<2)return null;
      let bestA=0,bestB=1,bestArea=0;
      for(let a=0;a<nb.length;a++)for(let b=a+1;b<nb.length;b++){
        const u=nb[a],v=nb[b];
        const ax=restPos[u*3]-restPos[i*3],ay=restPos[u*3+1]-restPos[i*3+1],az=restPos[u*3+2]-restPos[i*3+2];
        const bx=restPos[v*3]-restPos[i*3],by=restPos[v*3+1]-restPos[i*3+1],bz=restPos[v*3+2]-restPos[i*3+2];
        const cx=ay*bz-az*by,cy=az*bx-ax*bz,cz=ax*by-ay*bx,area=cx*cx+cy*cy+cz*cz;
        if(area>bestArea){bestArea=area;bestA=u;bestB=v;}
      }
      return bestArea>1e-12?[bestA,bestB]:null;
    });
    const adjOffsets=new Uint32Array(vCount+1);
    let totalAdj=0;for(let i=0;i<vCount;i++){adjOffsets[i]=totalAdj;totalAdj+=adj[i].length;}
    adjOffsets[vCount]=totalAdj;
    const adjData=new Uint32Array(totalAdj);
    for(let i=0,at=0;i<vCount;i++)for(let k=0;k<adj[i].length;k++)adjData[at++]=adj[i][k];
    const starPairsFlat=new Int32Array(vCount*2);
    for(let i=0;i<vCount;i++){const sp=starPairs[i];starPairsFlat[i*2]=sp?sp[0]:-1;starPairsFlat[i*2+1]=sp?sp[1]:-1;}
    const st={
      topoKey:topoKey(data),fp:fp||null,vIds,eIds,vCount,eCount,
      restPos,restHandles,restEdgeLen,pos,prevPos,vel,targetPos,
      invMass:new Float64Array(vCount),edges,bendPairs,bendRestLen,adj,starPairs,
      adjOffsets,adjData,starPairsFlat,
      outPos:new Float32Array(vCount*3),outHandles:new Float32Array(eCount*6),
      rotMats:new Float64Array(vCount*9),simStep:0,lastKinetic:0,lastMaxDisp:0
    };
    states.set(n,st);
    return st;
  }
  function ensureState(n){
    const info=cageOf(n);if(!info)return null;
    const mesh=n.type==='spline_patch'?window.frameEngine?.scene?.meshes?.find(m=>m.hashId===n.nativeHash&&!m.replicaMatrix):null;
    const fp=mesh?.fastPatch||null;
    let st=states.get(n);
    if(st&&st.topoKey===topoKey(info.data)){
      if(st.fp===fp)return st;
      const sameOrder=fp?(fp.cageVertIds.length===st.vCount&&fp.cageEdgeIds.length===st.eCount&&fp.cageVertIds.every((id,i)=>id===st.vIds[i])&&fp.cageEdgeIds.every((id,i)=>id===st.eIds[i])):true;
      if(sameOrder){st.fp=fp;return st;}
    }
    st=buildState(n);
    return st;
  }
  function syncMasses(n,st){
    const cfg=n.physics,defM=Math.max(0,+(cfg?.defaultMass??0)),map=cfg?.masses||{};
    let dynamic=0,pinned=0;
    for(let i=0;i<st.vCount;i++){
      const id=st.vIds[i],m=Object.hasOwn(map,id)?Math.max(0,+map[id]||0):defM;
      st.invMass[i]=m>1e-9?1/m:0;
      if(m>1e-9)dynamic++;else pinned++;
    }
    return {dynamic,pinned};
  }
  function solveConstraint(pos,invMass,a,b,restLen,compliance){
    const wa=invMass[a],wb=invMass[b],wSum=wa+wb;if(wSum<=0)return;
    const ax=pos[a*3],ay=pos[a*3+1],az=pos[a*3+2],bx=pos[b*3],by=pos[b*3+1],bz=pos[b*3+2];
    const dx=bx-ax,dy=by-ay,dz=bz-az,dist=Math.hypot(dx,dy,dz);
    if(dist<1e-12)return;
    const diff=(dist-restLen)/(dist*(wSum+compliance));
    if(wa>0){pos[a*3]+=dx*wa*diff;pos[a*3+1]+=dy*wa*diff;pos[a*3+2]+=dz*wa*diff;}
    if(wb>0){pos[b*3]-=dx*wb*diff;pos[b*3+1]-=dy*wb*diff;pos[b*3+2]-=dz*wb*diff;}
  }
  function applyColliders(pos,invMass,vCount,cfg){
    const groundY=cfg.groundY,cols=cfg.colliders||[];
    if(groundY==null&&!cols.length)return;
    for(let i=0;i<vCount;i++){
      if(invMass[i]<=0)continue;
      let px=pos[i*3],py=pos[i*3+1],pz=pos[i*3+2];
      if(groundY!=null&&py<groundY)py=groundY;
      for(const c of cols){
        if(c.type==='sphere'){
          const dx=px-c.center[0],dy=py-c.center[1],dz=pz-c.center[2],d=Math.hypot(dx,dy,dz);
          if(d<c.radius){const s=d>1e-9?c.radius/d:1;px=c.center[0]+(d>1e-9?dx*s:0);py=c.center[1]+(d>1e-9?dy*s:c.radius);pz=c.center[2]+(d>1e-9?dz*s:0);}
        }else if(c.type==='capsule'){
          const abx=c.b[0]-c.a[0],aby=c.b[1]-c.a[1],abz=c.b[2]-c.a[2],ab2=abx*abx+aby*aby+abz*abz;
          const t=ab2>1e-12?Math.max(0,Math.min(1,((px-c.a[0])*abx+(py-c.a[1])*aby+(pz-c.a[2])*abz)/ab2)):0;
          const qx=c.a[0]+abx*t,qy=c.a[1]+aby*t,qz=c.a[2]+abz*t;
          const dx=px-qx,dy=py-qy,dz=pz-qz,d=Math.hypot(dx,dy,dz);
          if(d<c.radius){const s=d>1e-9?c.radius/d:1;px=qx+(d>1e-9?dx*s:0);py=qy+(d>1e-9?dy*s:c.radius);pz=qz+(d>1e-9?dz*s:0);}
        }
      }
      pos[i*3]=px;pos[i*3+1]=py;pos[i*3+2]=pz;
    }
  }
  function computeStarRotationsAndHandles(st){
    const {vCount,eCount,restPos,pos,adj,starPairs,edges,restEdgeLen,restHandles,outPos,outHandles,rotMats}=st;
    for(let i=0;i<vCount;i++){
      outPos[i*3]=pos[i*3];outPos[i*3+1]=pos[i*3+1];outPos[i*3+2]=pos[i*3+2];
      const nb=adj[i],o=i*9;
      if(!nb.length){rotMats.set([1,0,0,0,1,0,0,0,1],o);continue;}
      if(nb.length===1){
        const j=nb[0];
        const R=vecToVecRot(restPos[j*3]-restPos[i*3],restPos[j*3+1]-restPos[i*3+1],restPos[j*3+2]-restPos[i*3+2],pos[j*3]-pos[i*3],pos[j*3+1]-pos[i*3+1],pos[j*3+2]-pos[i*3+2]);
        rotMats.set(R,o);continue;
      }
      let s00=0,s10=0,s20=0,s01=0,s11=0,s21=0,s02=0,s12=0,s22=0,lSum=0;
      const rx=restPos[i*3],ry=restPos[i*3+1],rz=restPos[i*3+2],px=pos[i*3],py=pos[i*3+1],pz=pos[i*3+2];
      for(let k=0;k<nb.length;k++){
        const j=nb[k];
        const d0x=restPos[j*3]-rx,d0y=restPos[j*3+1]-ry,d0z=restPos[j*3+2]-rz;
        const d1x=pos[j*3]-px,d1y=pos[j*3+1]-py,d1z=pos[j*3+2]-pz;
        lSum+=d0x*d0x+d0y*d0y+d0z*d0z;
        s00+=d1x*d0x;s10+=d1y*d0x;s20+=d1z*d0x;
        s01+=d1x*d0y;s11+=d1y*d0y;s21+=d1z*d0y;
        s02+=d1x*d0z;s12+=d1y*d0z;s22+=d1z*d0z;
      }
      const sp=starPairs[i];
      if(sp){
        const u=sp[0],v=sp[1];
        const a0x=restPos[u*3]-rx,a0y=restPos[u*3+1]-ry,a0z=restPos[u*3+2]-rz;
        const b0x=restPos[v*3]-rx,b0y=restPos[v*3+1]-ry,b0z=restPos[v*3+2]-rz;
        let n0x=a0y*b0z-a0z*b0y,n0y=a0z*b0x-a0x*b0z,n0z=a0x*b0y-a0y*b0x,n0l=Math.hypot(n0x,n0y,n0z);
        const a1x=pos[u*3]-px,a1y=pos[u*3+1]-py,a1z=pos[u*3+2]-pz;
        const b1x=pos[v*3]-px,b1y=pos[v*3+1]-py,b1z=pos[v*3+2]-pz;
        let n1x=a1y*b1z-a1z*b1y,n1y=a1z*b1x-a1x*b1z,n1z=a1x*b1y-a1y*b1x,n1l=Math.hypot(n1x,n1y,n1z);
        if(n0l>1e-10&&n1l>1e-10){
          const scale=(lSum/nb.length)/(n0l*n1l);
          s00+=n1x*n0x*scale;s10+=n1y*n0x*scale;s20+=n1z*n0x*scale;
          s01+=n1x*n0y*scale;s11+=n1y*n0y*scale;s21+=n1z*n0y*scale;
          s02+=n1x*n0z*scale;s12+=n1y*n0z*scale;s22+=n1z*n0z*scale;
        }
      }
      const R=polarSO3(s00,s10,s20,s01,s11,s21,s02,s12,s22);
      rotMats.set(R,o);
    }
    for(let e=0;e<eCount;e++){
      const a=edges[e*2],b=edges[e*2+1],l0=restEdgeLen[e];
      const l1=Math.hypot(pos[b*3]-pos[a*3],pos[b*3+1]-pos[a*3+1],pos[b*3+2]-pos[a*3+2]);
      const sc=l0>1e-8?l1/l0:1,ho=e*6;
      const hax=restHandles[ho],hay=restHandles[ho+1],haz=restHandles[ho+2];
      if(hax*hax+hay*hay+haz*haz>1e-18){
        const ra=a*9;
        outHandles[ho]=(rotMats[ra]*hax+rotMats[ra+3]*hay+rotMats[ra+6]*haz)*sc;
        outHandles[ho+1]=(rotMats[ra+1]*hax+rotMats[ra+4]*hay+rotMats[ra+7]*haz)*sc;
        outHandles[ho+2]=(rotMats[ra+2]*hax+rotMats[ra+5]*hay+rotMats[ra+8]*haz)*sc;
      }else{outHandles[ho]=outHandles[ho+1]=outHandles[ho+2]=0;}
      const hbx=restHandles[ho+3],hby=restHandles[ho+4],hbz=restHandles[ho+5];
      if(hbx*hbx+hby*hby+hbz*hbz>1e-18){
        const rb=b*9;
        outHandles[ho+3]=(rotMats[rb]*hbx+rotMats[rb+3]*hby+rotMats[rb+6]*hbz)*sc;
        outHandles[ho+4]=(rotMats[rb+1]*hbx+rotMats[rb+4]*hby+rotMats[rb+7]*hbz)*sc;
        outHandles[ho+5]=(rotMats[rb+2]*hbx+rotMats[rb+5]*hby+rotMats[rb+8]*hbz)*sc;
      }else{outHandles[ho+3]=outHandles[ho+4]=outHandles[ho+5]=0;}
    }
  }
  function pushToSurface(n,st,info){
    const {data,source}=info,{vIds,eIds,outPos,outHandles}=st;
    for(let i=0;i<vIds.length;i++){const p=data.vertices[vIds[i]];if(p){p[0]=outPos[i*3];p[1]=outPos[i*3+1];p[2]=outPos[i*3+2];}}
    for (let i = 0; i < eIds.length; i++) {
      const e = data.segments[eIds[i]];
      if (e) {
        e.ha[0] = outHandles[i * 6];
        e.ha[1] = outHandles[i * 6 + 1];
        e.ha[2] = outHandles[i * 6 + 2];
        e.hb[0] = outHandles[i * 6 + 3];
        e.hb[1] = outHandles[i * 6 + 4];
        e.hb[2] = outHandles[i * 6 + 5];
      }
    }
    const mesh=n.type==='spline_patch'?window.frameEngine?.scene?.meshes?.find(m=>m.hashId===n.nativeHash&&!m.replicaMatrix):null;
    if(mesh?.fastPatch){
      window.frameEngine.updateFastPatchInPlace(n,mesh,null,{flatPositions:outPos,flatHandles:outHandles});
      if(FrameSpline.isActive(source)&&window.frameEngine.splineDisplays?.has(source.nativeHash)){
        window.frameEngine.previewSplineData(source.nativeHash,data,eIds,vIds);
      }
    }else{
      FrameSpline.request();
      if(window.frameEngine?.splineDisplays?.has(source.nativeHash))window.frameEngine.previewSplineData(source.nativeHash,data,eIds,vIds);
    }
  }
  function stepNode(n,dt=1/60){
    const cfg=n?.physics;if(!cfg?.enabled)return null;
    const info=cageOf(n),st=ensureState(n);if(!info||!st)return null;
    const {dynamic,pinned}=syncMasses(n,st);
    const {vCount,eCount,pos,prevPos,vel,invMass,targetPos,restPos,edges,restEdgeLen,bendPairs,bendRestLen}=st;
    // Capture current kinematic/animated target pose before stepping
    const hasMorph=n.tags?.some(t=>t.kind==='morph'&&t.params.mode==='Solve');
    for(let i=0;i<vCount;i++){
      if(hasMorph){
        const p=info.data.vertices[st.vIds[i]];
        targetPos[i*3]=p[0];targetPos[i*3+1]=p[1];targetPos[i*3+2]=p[2];
      }else{
        targetPos[i*3]=restPos[i*3];targetPos[i*3+1]=restPos[i*3+1];targetPos[i*3+2]=restPos[i*3+2];
      }
    }
    const substeps=Math.max(1,Math.min(32,Math.round(cfg.substeps??4)));
    const h=dt/substeps,g=cfg.gravity||[0,-9810,0];
    const dampFactor=Math.pow(Math.max(0,1-(cfg.damping??0.04)),1/substeps);
    const stiff=Math.max(0,Math.min(1,cfg.stiffness??0.9));
    const stretchComp=stiff>=0.999?0:(1-stiff)*1e-3/(h*h);
    const bendStiff=Math.max(0,Math.min(1,cfg.bendStiffness??0.25));
    const bendComp=bendStiff>=0.999?0:(1-bendStiff)*5e-3/(h*h);
    const follow=Math.max(0,Math.min(1,cfg.followStiffness??0));
    const followStep=follow>0?1-Math.pow(1-follow,1/substeps):0;
    for(let s=0;s<substeps;s++){
      for(let i=0;i<vCount;i++){
        const o=i*3;
        if(invMass[i]<=0){
          pos[o]=prevPos[o]=targetPos[o];pos[o+1]=prevPos[o+1]=targetPos[o+1];pos[o+2]=prevPos[o+2]=targetPos[o+2];
          vel[o]=vel[o+1]=vel[o+2]=0;continue;
        }
        prevPos[o]=pos[o];prevPos[o+1]=pos[o+1];prevPos[o+2]=pos[o+2];
        vel[o]=(vel[o]+g[0]*h)*dampFactor;vel[o+1]=(vel[o+1]+g[1]*h)*dampFactor;vel[o+2]=(vel[o+2]+g[2]*h)*dampFactor;
        pos[o]+=vel[o]*h;pos[o+1]+=vel[o+1]*h;pos[o+2]+=vel[o+2]*h;
      }
      if(stiff>0)for(let e=0;e<eCount;e++)solveConstraint(pos,invMass,edges[e*2],edges[e*2+1],restEdgeLen[e],stretchComp);
      if(bendStiff>0)for(let b=0;b<bendRestLen.length;b++)solveConstraint(pos,invMass,bendPairs[b*2],bendPairs[b*2+1],bendRestLen[b],bendComp);
      if(followStep>0)for(let i=0;i<vCount;i++){
        if(invMass[i]<=0)continue;const o=i*3;
        pos[o]+=(targetPos[o]-pos[o])*followStep;pos[o+1]+=(targetPos[o+1]-pos[o+1])*followStep;pos[o+2]+=(targetPos[o+2]-pos[o+2])*followStep;
      }
      applyColliders(pos,invMass,vCount,cfg);
      for(let i=0;i<vCount;i++){
        if(invMass[i]<=0)continue;const o=i*3;
        vel[o]=(pos[o]-prevPos[o])/h;vel[o+1]=(pos[o+1]-prevPos[o+1])/h;vel[o+2]=(pos[o+2]-prevPos[o+2])/h;
      }
    }
    let ke=0,maxDisp=0;
    for(let i=0;i<vCount;i++){
      const o=i*3;
      if(invMass[i]>0){const m=1/invMass[i];ke+=0.5*m*(vel[o]*vel[o]+vel[o+1]*vel[o+1]+vel[o+2]*vel[o+2]);}
      const d=Math.hypot(pos[o]-restPos[o],pos[o+1]-restPos[o+1],pos[o+2]-restPos[o+2]);
      if(d>maxDisp)maxDisp=d;
    }
    st.simStep++;st.lastKinetic=ke;st.lastMaxDisp=maxDisp;
    computeStarRotationsAndHandles(st);
    pushToSurface(n,st,info);
    return {step:st.simStep,dynamicVertices:dynamic,pinnedVertices:pinned,kineticEnergy:ke,maxDisplacement:maxDisp};
  }
  return {stepNode};
})();
